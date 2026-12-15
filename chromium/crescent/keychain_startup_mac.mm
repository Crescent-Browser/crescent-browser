// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/keychain_startup.h"

#import <AppKit/AppKit.h>

#include <optional>
#include <string>
#include <vector>

#include "base/apple/foundation_util.h"
#include "base/base_switches.h"
#include "base/command_line.h"
#include "base/feature_list.h"
#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/logging.h"
#include "base/process/process.h"
#include "base/strings/sys_string_conversions.h"
#include "chrome/common/chrome_features.h"
#include "chrome/common/chrome_paths_internal.h"
#include "chrome/common/chrome_result_codes.h"
#include "components/os_crypt/common/keychain_password_mac.h"
#include "components/os_crypt/common/os_crypt_switches.h"
#include "components/prefs/pref_service.h"
#include "crescent/keychain_files.h"
#include "crescent/keychain_namespace.h"

namespace crescent::keychain {
namespace {

// R3: only as good as Local State's own read.
Record ReadLocalStateRecord(PrefService* local_state) {
  switch (local_state->GetInitializationStatus()) {
    case PrefService::INITIALIZATION_STATUS_SUCCESS: {
      const std::string& json = local_state->GetString(kRecordPref);
      return json.empty() ? AbsentRecord() : ParseRecord(json);
    }
    case PrefService::INITIALIZATION_STATUS_CREATED_NEW_PREF_STORE:
      return AbsentRecord();
    default:
      return UnknownRecord();
  }
}

bool IsDefaultDirectory(const base::FilePath& dir) {
  base::FilePath default_dir;
  return chrome::GetDefaultUserDataDirectory(&default_dir) && default_dir == dir;
}

int ResultCode(Stop reason) {
  switch (reason) {
    case Stop::kConflict:
      return CHROME_RESULT_CODE_KEYCHAIN_CONFLICT;
    case Stop::kUnrecorded:
      return CHROME_RESULT_CODE_KEYCHAIN_UNRECORDED;
    case Stop::kUnknownBuild:
      return CHROME_RESULT_CODE_KEYCHAIN_UNKNOWN_BUILD;
  }
  return CHROME_RESULT_CODE_KEYCHAIN_CONFLICT;
}

const char* ReasonName(Stop reason) {
  switch (reason) {
    case Stop::kConflict:
      return "conflict";
    case Stop::kUnrecorded:
      return "unrecorded";
    case Stop::kUnknownBuild:
      return "unknown build";
  }
  return "conflict";
}

// A stop ends the process here with its result code, as Chromium does after
// its own dialog in ChromeMainDelegate::OnResourceExhausted. Returning the code
// would take content's early exit from EarlyInitialization: the thread pool,
// still fenced until CreateThreads, is never shut down; the main parts are
// destroyed; and only then does ~BrowserMainLoop lift the fence. The tasks it
// held then run as the process exits: CodeSignCloneManager's Clone, bound with
// base::Unretained to the destroyed manager, and Local State's last write
// (which could also create a Local State a stop must not leave). The crash
// loses the result code. Ending here runs neither: a stop has nothing to save
// (records are written directly, and Local State gets the record only on
// success), and no clone is made.
[[noreturn]] void StopStartup(int result_code) {
  base::Process::TerminateCurrentProcessImmediately(result_code);
}

bool HasNoUI() {
  const auto* command_line = base::CommandLine::ForCurrentProcess();
  return command_line->HasSwitch("headless") || command_line->HasSwitch(switches::kNoErrorDialogs);
}

NSString* Text(const std::string& text) {
  return base::SysUTF8ToNSString(text);
}

// The modal alert, before any window exists. Quit is the default (Return and
// Esc). Returns the chosen item, if any.
std::optional<Item> Ask(const std::string& title, const std::string& body, const std::vector<Item>& choices,
                        const std::vector<std::string>& labels) {
  if (!NSApp) return std::nullopt;
  NSAlert* alert = [[NSAlert alloc] init];
  alert.alertStyle = NSAlertStyleCritical;
  alert.messageText = Text(title);
  alert.informativeText = Text(body);
  [alert addButtonWithTitle:@"Quit"];  // The first button takes Return.
  for (const std::string& label : labels) {
    NSButton* button = [alert addButtonWithTitle:Text(label)];
    button.keyEquivalent = @"";
  }
  // Esc quits too.
  id escape = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                                    handler:^NSEvent*(NSEvent* event) {
                                                      if (event.keyCode != 53) return event;
                                                      [NSApp stopModalWithCode:NSAlertFirstButtonReturn];
                                                      return nil;
                                                    }];
  [NSApp activateIgnoringOtherApps:YES];
  // macOS may refuse the activation (a launch from a background process): the
  // alert then opens behind other windows, so the Dock icon bounces until the
  // app is active. No effect when it already is.
  [NSApp requestUserAttention:NSCriticalRequest];
  const NSModalResponse response = [alert runModal];
  [NSEvent removeMonitor:escape];
  const long index = static_cast<long>(response - NSAlertFirstButtonReturn) - 1;
  if (index < 0 || index >= static_cast<long>(choices.size())) return std::nullopt;
  return choices[index];
}

std::optional<Item> AskAboutStop(Stop reason, const std::vector<Item>& choices, const base::FilePath& dir) {
  const std::string where = "“" + dir.value() + "”";
  const std::string harm =
      "Opening this data with the wrong keychain item would sign you out of sites and lose saved passwords.";
  switch (reason) {
    case Stop::kConflict: {
      std::vector<std::string> labels;
      for (const Item& item : choices) labels.push_back("Use “" + item.service + "”");
      return Ask("Crescent can't tell which keychain item protects this data",
                 "The records in " + where + " name different keychain items, or one of them can't be read. " +
                     harm + " Choose the item this folder used, or quit and repair the records.",
                 choices, labels);
    }
    case Stop::kUnrecorded: {
      std::vector<std::string> labels;
      for (const Item& item : choices)
        labels.push_back(item.ns == Namespace::kLegacy ? "Use the shared Chromium item" : "Use Crescent's own item");
      std::string body = where + " was used by a Crescent build that didn't record its keychain item. " + harm +
                         " “Use the shared Chromium item” is the item earlier Crescent builds used: this folder's "
                         "sign-ins and passwords open with it.";
      if (choices.size() > 1)
        body += " “Use Crescent's own item” is new: it won't open anything already saved in this folder.";
      return Ask("This folder has no keychain record", body, choices, labels);
    }
    case Stop::kUnknownBuild:
      Ask("This build has no keychain names",
          "This copy of Crescent doesn't have its own keychain item names, so it won't set up " + where + ".", {},
          {});
      return std::nullopt;
  }
  return std::nullopt;
}

bool Write(const base::FilePath& path, const Item& item) {
  return base::ImportantFileWriter::WriteFileAtomically(path, SerializeRecord(item));
}

}  // namespace

void DecideAtStartup(PrefService* local_state, const base::FilePath& dir) {
  if (!base::FeatureList::IsEnabled(features::kUseKeychainKeyProvider)) return;
  const auto* command_line = base::CommandLine::ForCurrentProcess();
  // The mock keychain never reads or writes a real item (stock behaviour).
  if (command_line->HasSwitch(os_crypt::switches::kUseMockKeychain) && !command_line->HasSwitch(kTestRecordsSwitch))
    return;
  const base::FilePath primary_path = dir.Append(kPrimaryFile);
  const base::FilePath backup_path = dir.Append(kBackupFile);
  const Record primary = ReadRecordFile(primary_path);
  const Record backup = ReadRecordFile(backup_path);
  Backups backups;
  if (NeedsBackups(primary, backup)) {
    backups.local_state = ReadLocalStateRecord(local_state);
    ReadProfileRecords(dir, backups.profiles);
  }
  bool fresh = false;
  if (primary.read == Read::kAbsent && backup.read == Read::kAbsent && backups.local_state.read == Read::kAbsent &&
      backups.profiles.empty()) {
    fresh = IsFresh(local_state->GetInitializationStatus() == PrefService::INITIALIZATION_STATUS_CREATED_NEW_PREF_STORE,
                    ListDirectory(dir), IsDefaultDirectory(dir));
  }
  std::optional<std::string> switch_value;
  if (command_line->HasSwitch(kNamespaceSwitch)) switch_value = command_line->GetSwitchValueASCII(kNamespaceSwitch);
  Decision decision = Decide(primary, backup, backups, fresh, NamesForBundle(base::apple::BaseBundleID()),
                             switch_value ? std::optional<std::string_view>(*switch_value) : std::nullopt);
  if (switch_value && !decision.used_switch)
    LOG(WARNING) << "--" << kNamespaceSwitch << " ignored: it applies only to a folder without keychain records.";
  if (decision.stop) {
    LOG(ERROR) << "Keychain item not chosen (" << ReasonName(decision.reason) << ") for " << dir.value();
    if (HasNoUI()) StopStartup(ResultCode(decision.reason));
    const auto choice = AskAboutStop(decision.reason, decision.choices, dir);
    if (!choice) StopStartup(ResultCode(decision.reason));
    decision.stop = false;
    decision.item = *choice;
    decision.write_primary = decision.write_backup_primary = true;
  }
  if ((decision.write_primary && !Write(primary_path, decision.item)) ||
      (decision.write_backup_primary && !Write(backup_path, decision.item))) {
    const base::File::Error error = base::File::GetLastFileError();
    LOG(ERROR) << "Couldn't write the keychain record in " << dir.value() << ": " << base::File::ErrorToString(error);
    if (!HasNoUI()) {
      Ask("Crescent couldn't save its keychain record",
          "Writing to “" + dir.value() + "” failed (" + base::File::ErrorToString(error) +
              "). Crescent won't open this folder without it.",
          {}, {});
    }
    StopStartup(CHROME_RESULT_CODE_KEYCHAIN_WRITE_FAILED);
  }
  KeychainPassword::GetServiceName() = decision.item.service;
  KeychainPassword::GetAccountName() = decision.item.account;
  // R3, written with Local State's next save.
  const std::string record = SerializeRecord(decision.item);
  if (local_state->GetString(kRecordPref) != record) local_state->SetString(kRecordPref, record);
  LOG(INFO) << "Keychain item: " << decision.item.service << " / " << decision.item.account;
}

}  // namespace crescent::keychain
