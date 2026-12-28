// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/phone_sync.h"
#include "crescent/archive_elsewhere.h"
#include "crescent/look_sync_browser.h"
#include "crescent/mac_sync.h"
#include "crescent/prefs_on_disk.h"
#include "crescent/removal_ledger.h"
#include "crescent/removal_prefs.h"
#include "crescent/site_icon_sync.h"
#include "crescent/recovery_kit_file.h"
#include "crescent/recovery_kit_name.h"

#include "chrome/browser/download/download_prefs.h"
#include "chrome/browser/ui/select_file_policy/chrome_select_file_policy.h"
#include "content/public/browser/web_contents.h"
#include "ui/shell_dialogs/select_file_dialog.h"
#include "ui/shell_dialogs/selected_file_info.h"

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <utility>

#include "base/barrier_closure.h"
#include "base/power_monitor/power_monitor.h"
#include "base/synchronization/lock.h"
#include "base/thread_annotations.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/json/values_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/path_service.h"
#include "base/memory/scoped_refptr.h"
#include "base/functional/callback_helpers.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/time/time.h"
#include "base/threading/thread_restrictions.h"
#include "base/uuid.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/values.h"
#include "build/build_config.h"
#if BUILDFLAG(IS_POSIX)
#include <signal.h>
#include <unistd.h>
#endif
#include "chrome/browser/browser_process.h"
#include "chrome/common/chrome_constants.h"
#include "chrome/common/pref_names.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/profiles/nuke_profile_directory_utils.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_metrics.h"
#include "chrome/browser/ui/webui/profile_helper.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "chrome/browser/profiles/profile_avatar_icon_util.h"
#include "chrome/browser/profiles/profile_window.h"
#endif
#include "chrome/common/chrome_paths.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "components/prefs/pref_service.h"
#include "crescent/workspace_registry.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/cloud_account.h"
#include "crescent/computer_word.h"
#include "crescent/cloud_account_policy.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "crescent/desktop_sync_join.h"
#include "crescent/join_prompt.h"
#include "crescent/wifi_info.h"
#else
#include "chrome/browser/ui/simple_message_box.h"
#endif
#if BUILDFLAG(IS_MAC)
#include "crescent/hub_move.h"
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "chrome/browser/ui/profiles/profile_picker.h"
#include "crescent/profile_handoff.h"
#endif
#include "crescent/sync_qa_folder.h"
#include "crescent/sync_qa_run.h"
#if BUILDFLAG(IS_WIN)
#include "crescent/private_folder.h"
#include "crescent/windows_firewall.h"
#endif
#include "crescent/keychain_retry.h"
#include "crescent/phone_sync_qa.h"
#include "crescent/browser_import.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "crescent/mac_sync.h"
#endif
#include "crescent/mac_sync_policy.h"
#include "crescent/folder_registry.h"
#include "crescent/held_folders.h"
#include "crescent/space_icon_policy.h"
#include "crescent/settings_actions.h"
#include "crescent/workspace_prefs.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/space_delete_policy.h"
#include "crescent/other_computers.h"
#include "crescent/phone_sync_apply.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/profile_id_service.h"
#include "crescent/phone_sync_files.h"
#include "crescent/sync_hub_service.h"
#include "crescent/synced_accounts.h"
#include "crescent/user_file_save.h"
#include "crescent/window_pins.h"
#include "crescent/profile_delete.h"
#include "crescent/profile_delete_policy.h"
#include "crescent/profile_id_file.h"
#include "crescent/profile_restoring.h"

namespace crescent::phone_sync {
namespace {

constexpr char kDirectoryName[] = "Crescent Sync";
constexpr char kEnabledFile[] = "enabled";
constexpr char kVaultFile[] = "hub.sqlite";  // the Hub's vault: a Hub that has been founded here
constexpr char kPublishedFile[] = "published.json";  // what the Hub was last told about the browser (native/core/sync/publisher.h: Published)
constexpr char kProfilesFile[] = "profiles.json";    // {"profiles": {Profile id: its folder's name}}: every Profile read for the Hub (phone_sync_collect.h)
constexpr char kDeletedFile[] = "deleted-profiles.json";  // the host's list of the Profiles the person deleted, apart from published.json (profile_delete_policy.h)
constexpr char kAskedFile[] = "asked-deletions.json";  // {"deletions": [{"id","folder"}]}: the Profiles the person asked to delete, until the host's list of deleted Profiles has them (PhoneSync::OnProfileDeletionAsked)
constexpr char kIdsFile[] = "ids.json";              // the Hub's ids of what a phone made (phone_sync_collect.h: NodeIds)
constexpr char kCompactionFile[] = "compaction.json";  // {"checkpoint": unix seconds of the last compaction that worked}: the age the schedule starts from after a restart (CompactionClock)
constexpr char kPortFile[] = "port";  // the port the phones were last given: a restart tries it first, so a phone that finds this Mac by address (a tailnet) still does
constexpr char kQaSwitch[] = "crescent-phone-sync-qa";  // QA only: the trace (crescent/phone_sync_qa.h; never set in normal use)
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
constexpr char kQaEditsSwitch[] = "crescent-phone-sync-qa-edits";  // QA only, the same
constexpr char kQaStateSwitch[] = "crescent-phone-sync-qa-state";
#endif
#if BUILDFLAG(IS_WIN)
constexpr char kOtherDevices[] = "your phones or other computers";  // where what did not arrive came from (mac_sync_policy.h: UnplacedText)
#else
constexpr char kOtherDevices[] = "your phones or other Macs";  // where what did not arrive came from (mac_sync_policy.h: UnplacedText)
#endif
constexpr base::TimeDelta kPairingCodeLife = base::Minutes(10);
constexpr base::TimeDelta kPurgeEvery = base::Hours(1);       // PurgeNow, while the Hub runs

std::string Json(base::DictValue dict) {
  return base::WriteJson(dict).value_or("{}");
}

// A number of a Hub's answer (the journal's head can pass what an int holds, so it is read as a double); nullopt when the answer is not one.
std::optional<int64_t> NumberOfAnswer(const std::string& answer, const char* key) {
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(answer, base::JSON_PARSE_RFC);
  const std::optional<double> value = parsed ? parsed->FindDouble(key) : std::nullopt;
  return value ? std::optional<int64_t>(static_cast<int64_t>(*value)) : std::nullopt;
}

#if BUILDFLAG(IS_MAC)
// On a Mac: whether the switches ask for such a Hub and the data folder was made for a test (sync_qa_folder.h: it edits the library that is open and writes what is in it to a file). The folder is
// looked at once, before phone sync starts (StartIfEnabled); unknown until then, and never set without the switches.
std::optional<bool>& MarkedForQaHub() {
  static std::optional<bool> marked;
  return marked;
}
#endif

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
// Whether this is the Hub of a test with two browsers (tools/windows-sync-qa.mjs). A Mac's other tests set the trace switch alone, sign in and are looked for on the network: nothing changes for them.
bool QaTwoBrowserHub() {
#if BUILDFLAG(IS_WIN)
  return SyncQaRun(kQaSwitch);
#else
  return MarkedForQaHub().value_or(false);
#endif
}

// The Profile that hosts the Hub of a test run, where no Profile is signed in to an account: the one the browser opened on. Null outside a test run.
Profile* QaHubProfile() {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager || !QaTwoBrowserHub()) return nullptr;
  for (Profile* profile : manager->GetLoadedProfiles()) {
    if (profile->IsRegularProfile() && profile->GetPath().BaseName().AsUTF8Unsafe() == "Default") return profile;
  }
  return nullptr;
}
#endif

// One line added to a QA file; with `owner_only`, only when the file can be made readable by its owner alone.
void AppendQaLine(base::FilePath path, std::string line, bool owner_only) {
  base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock(), base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
                             base::BindOnce(
                                 [](base::FilePath path, std::string line, bool owner_only) {
                                   base::File file(path, base::File::FLAG_OPEN_ALWAYS | base::File::FLAG_APPEND);
                                   if (!file.IsValid()) {
                                     return;
                                   }
#if BUILDFLAG(IS_POSIX)
                                   if (owner_only && !base::SetPosixFilePermissions(path, base::FILE_PERMISSION_READ_BY_USER | base::FILE_PERMISSION_WRITE_BY_USER)) {
                                     return;
                                   }
#elif BUILDFLAG(IS_WIN)
                                   if (owner_only && !MakePrivateFile(path)) return;
#endif
                                   const std::string text = line + "\n";
                                   file.WriteAtCurrentPos(base::as_byte_span(text));
                                 },
                                 std::move(path), std::move(line), owner_only));
}

}  // namespace

bool PhoneSyncAvailable() {
  return true;
}

// Used on the service's task runner only.
struct PhoneSync::Holder {
  std::unique_ptr<SyncHubService> service;
};

struct PhoneSync::PublishOutcome {
  std::string error;  // "" when every command went through
  bool left_out = false;  // a Profile whose files could not be written was not sent: it is owed, whatever became of the others
  size_t ops = 0;     // the ops the Hub took
  size_t skipped = 0;
  size_t tabs = 0;          // the open tabs the snapshot of this send held (a count, for the trace)
  bool sharing = false;     // the send spoke for this computer's open tabs
  bool apply_owed = false;  // the Hub holds something the browser has not taken: an apply round now (PublishResult::apply_owed)
  std::vector<std::string> purged_profiles, purged_ids;  // nodes of what was sent whose ids the Hub has purged: they get new ids
  std::map<std::string, std::string> profile_of;         // each node of what was sent -> its Profile, for telling whose a purged one was
  std::map<std::string, uint64_t> library_keys;          // the library of each Profile this send spoke for (LibraryKeys)
  std::map<std::string, std::string> made_with;          // the marks of the record as it is written now (NoteRecordWritten)
  std::map<std::string, std::string> marker_refused;     // marker id -> why the plan left it (PublishResult::refused): it stays and is tried again; BAD_MARKER is a fault of ours
  size_t markers_open = 0;                               // the markers of what was sent that have not ended (not carried out, not kept): the gate sends again, later
  std::set<std::string> carried_out;                     // the markers this send's deletions came to (the Hub has the thing in the Trash or purged), and the ones the Hub kept: both end (crescent/removal_prefs.h)
  std::set<std::string> spoken_for, waiting;             // the Profiles (the Hub's ids) this send spoke for, and those with a change that waits for a window (PublishResult::waiting)
};

// What an operation on the record answered (ForgetDeletedProfile, UnmarkDeletedProfile, PurgeNow).
struct PhoneSync::RecordOutcome {
  std::string error;
  bool replaced = false, marks_lost = false, changed = false, wrote = true, apply_owed = false;
  bool truncate_asked = false, truncate_failed = false;  // the stores' logs were truncated after a purge (or again after one that failed), and a store refused
  std::vector<std::string> purged;
  std::vector<PurgeHold> waiting;  // one per Profile still waiting, whole (reason, the devices and the nodes that hold it): the status keeps it
};

struct PhoneSync::ApplyRead {
  uint64_t hub_generation = 0;  // the Hub service this was read from (PhoneSync::claim_gate_)
  std::string record;        // the publisher's record, as text ("" before the first send)
  bool record_read = false;  // false: it is there and could not be read
  bool tree_read = false;    // the Hub answered with its tree
  std::string device;        // this computer's own device id on the Hub (its "status"), "" when it could not be read
  std::map<std::string, crescent::sync::HubNode> hub;  // that tree (empty in a new vault, or when it was not read)
  crescent::sync::RemovalEvidence evidence;            // what the confirmed state shows of removals (the same answer): a node of the browser is removed only on this (ApplyOptions::evidence)
  std::map<std::string, std::string> trashed_by;       // the device that put each Space in the Hub's Trash (for a notice that says which device deleted it)
  // The open tabs of the other devices (the sidebar's "On your other computers"), read from the same tree, and the active members they are shown for (every member but this computer): nullopt
  // when the Hub's status could not be read, so that nothing is shown for a device not known to belong.
  std::vector<crescent::sync::OtherSpaceTabs> other_tabs;
  std::optional<std::set<std::string>> other_members;
};

struct PhoneSync::StartResult {
  int port = -1;
  std::string error;        // the service's code when it did not start
  std::string open_result;  // DesktopHub::Open's answer
  bool advertising = false;
  int bonjour_error = 0;    // the responder's code when the advertisement was refused
};

struct PhoneSync::LabelBox {
  base::Lock lock;
  std::map<std::string, std::string> json GUARDED_BY(lock);  // device id -> {"name","platform"}
};

PhoneSync* PhoneSync::Get() {
  static base::NoDestructor<PhoneSync> instance;
  return instance.get();
}

PhoneSync::PhoneSync()
    : runner_(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::WithBaseSyncPrimitives(), base::TaskPriority::USER_VISIBLE,
                                                           base::TaskShutdownBehavior::BLOCK_SHUTDOWN})),
      holder_(nullptr, base::OnTaskRunnerDeleter(runner_)) {
  label_box_ = std::make_shared<LabelBox>();
  share_subscription_ = ShareStore::Get()->Subscribe(base::BindRepeating(&PhoneSync::OnShareChanged, base::Unretained(this)));
  other_feed_ = std::make_unique<crescent::OtherComputersFeed>(
      crescent::OtherComputersSource::kHub, base::BindRepeating(
                                                [](PhoneSync* self) {
                                                  // The sections are for the one folder each Hub Profile is read in (a restored copy of a Profile has the same id and Spaces and shows nothing); an id that two
                                                  // folders claim is bound to neither (crescent/other_computers_policy.h: HostLinks).
                                                  crescent::OtherComputersMapping mapping;
                                                  mapping.ids = self->node_ids_;
                                                  // Nothing is shown until the first claim scan of all Profile folders has finished and every folder's claim is known: a folder whose Preferences could not be read may be a second
                                                  // claimant (other_computers_rules.h: ClaimsKnown).
                                                  const ProfileClaims claims = ProfileIdClaims();
                                                  mapping.links = crescent::other_computers::HostLinksOnceScanned(crescent::other_computers::ClaimsKnown(self->claims_scanned_, claims.unknown), self->profile_folders_, claims.ids);
                                                  mapping.ready = mapping.links.has_value();
                                                  return mapping;
                                                },
                                                base::Unretained(this)));
  SetProfileDeletionObserver(this);
  {
    // What the person asked to delete before the last quit or kill (a small file, read once).
    std::string text;
    if (base::ReadFileToStringWithMaxSize(Directory().AppendASCII(kAskedFile), &text, 1 << 20)) {
      asked_at_start_ = ParseAsked(text);
      asked_ = asked_at_start_;
    }
  }
  // Chromium completes a deletion that survived a crash at the next start and then forgets it; what it names now is the only word the host gets of one it was not told of.
  if (PrefService* local_state = g_browser_process ? g_browser_process->local_state() : nullptr) {
    for (const base::Value& value : local_state->GetList(prefs::kProfilesDeleted)) {
      if (std::optional<base::FilePath> folder = base::ValueToFilePath(value)) {
        chromium_deleted_at_start_.push_back(folder->BaseName().AsUTF8Unsafe());
      }
    }
  }
}

PhoneSync::~PhoneSync() = default;

base::FilePath PhoneSync::Directory() const {
  base::FilePath user_data;
  base::PathService::Get(chrome::DIR_USER_DATA, &user_data);
  return user_data.AppendASCII(kDirectoryName);
}

namespace {
// What only a test does (the extra rounds that look at the Hub for the trace): never in an official (release) build, and only with --use-mock-keychain, like the other QA switches.
bool QaBehaviourOn() {
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  return command_line->HasSwitch(kQaSwitch) && command_line->HasSwitch("use-mock-keychain");
#else
  return false;
#endif
}
}  // namespace

void PhoneSync::Qa(base::DictValue event) {
  const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  if (!command_line->HasSwitch(kQaSwitch)) {
    return;
  }
  base::DictValue traced;
  for (const auto [key, value] : event) {
    if (IsQaTraceField(key)) {
      traced.Set(key, value.Clone());
    }
  }
  const base::FilePath file = SyncQaFile(kQaSwitch, "hub-trace.jsonl");
  if (!file.empty()) AppendQaLine(file, Json(std::move(traced)), /*owner_only=*/false);
}

// The Recovery Kit or a pairing code, for a test that plays the phone (crescent/phone_sync_qa.h): compiled into nothing but a Mac or Windows build that is not released.
void PhoneSync::QaSecret(base::DictValue secret) {
#if (BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)) && !defined(OFFICIAL_BUILD)
  constexpr char kSecretsSwitch[] = "crescent-phone-sync-qa-secrets";
  if (!SyncQaRun(kSecretsSwitch)) {
    return;
  }
  AppendQaLine(SyncQaFile(kSecretsSwitch, "hub-secrets.jsonl"), Json(std::move(secret)), /*owner_only=*/true);
#endif
}

namespace {
// Tests cannot press the buttons that delete a Profile: --crescent-profile-deletion-qa=<file> names a file of lines {"folder":"Profile 2","how":"settings"}, read and removed once a second, and each line
// presses what the person's button presses (webui::DeleteProfileAtPath, with the source that button gives, or one of the sources of a deletion nobody asked for: "policy", "creating"; "dialog" is the yes
// of Crescent's own dialog, with its typed name taken as given; "settings-and-die" is the settings page's press followed at once by a kill of the browser). Like the other QA switches, never in an official (release) build, and only with --use-mock-keychain.
std::optional<base::FilePath> QaDeletionFile() {
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine& command = *base::CommandLine::ForCurrentProcess();
  if (command.HasSwitch("use-mock-keychain") && command.HasSwitch("crescent-profile-deletion-qa")) return command.GetSwitchValuePath("crescent-profile-deletion-qa");
#endif
  return std::nullopt;
}
}  // namespace

namespace {
// Tests cannot press what deletes a Space, a folder or a pin, and must not write the notes of a deletion into the files themselves (that would test nothing of the code that writes them):
// --crescent-host-qa-edits=<file> names a file of lines {"op":"remove","type":"space"|"folder"|"pin","raw":"<the browser's own id of it>"}, read and removed once a second, and each is deleted by the browser's
// own executor of removals (phone_sync_apply.cc: the code a deletion runs, with the person's reason, so the markers and notes are the ones a click leaves). Like the other QA switches, never in an official
// (release) build, and only with --use-mock-keychain.
std::optional<base::FilePath> QaEditsFile() {
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine& command = *base::CommandLine::ForCurrentProcess();
  if (command.HasSwitch("use-mock-keychain") && command.HasSwitch("crescent-host-qa-edits")) return command.GetSwitchValuePath("crescent-host-qa-edits");
#endif
  return std::nullopt;
}
}  // namespace

void PhoneSync::RunQaEdits() {
  const std::optional<base::FilePath> file = QaEditsFile();
  if (!file || !node_ids_loaded_ || !base::PathExists(*file)) return;  // (the ids are read first: the file waits)
  std::string text;
  if (!base::ReadFileToStringWithMaxSize(*file, &text, 1 << 20)) return;
  base::DeleteFile(*file);
  const std::set<std::string> excluded = ExcludedFolders();
  const crescent::sync::PublishSnapshot snapshot = CollectPublishSnapshot(nullptr, &node_ids_, nullptr, &excluded);
  const std::map<std::string, std::string> profile_of = ProfilesOfNodes(snapshot);
  crescent::sync::ApplyPlan plan;
  for (const std::string_view line : base::SplitStringPiece(text, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    const std::optional<base::DictValue> edit = base::JSONReader::ReadDict(line, base::JSON_PARSE_RFC);
    const std::string* type = edit ? edit->FindString("type") : nullptr;
    const std::string* raw = edit ? edit->FindString("raw") : nullptr;
    const std::string* op = edit ? edit->FindString("op") : nullptr;
    if (!op || *op != "remove" || !type || !raw) continue;
    for (const crescent::sync::PublishNode& node : snapshot.nodes) {
      const auto owner = profile_of.find(node.id);
      if (node.type != *type || owner == profile_of.end() || node_ids_.RawId(owner->second, node.id) != std::optional<std::string>(*raw)) continue;
      crescent::sync::ApplyAction action;
      action.kind = crescent::sync::ApplyAction::Kind::kRemove;
      action.id = node.id;
      action.type = node.type;
      action.profile = owner->second;
      plan.actions.push_back(std::move(action));
      break;
    }
  }
  const uint64_t ids_before = node_ids_.revision();
  size_t refused = 0;
  const std::vector<bool> done = ApplyToBrowser(plan, snapshot, &node_ids_, &excluded, &refused, nullptr, static_cast<size_t>(-1), removals::Why::kPersonDeleted);
  if (node_ids_.revision() != ids_before) SaveNodeIds();
  if (std::find(done.begin(), done.end(), true) != done.end()) {
    FlushPinSync();
    publish_gate_.Invalidate();
  }
  Qa(base::DictValue().Set("event", "qa-edits").Set("edits", static_cast<int>(plan.actions.size())).Set("made", static_cast<int>(std::count(done.begin(), done.end(), true))));
}

void PhoneSync::RunQaDeletions() {
  RunQaEdits();
  const std::optional<base::FilePath> file = QaDeletionFile();
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!file || !manager) return;
  std::string text;
  if (!base::ReadFileToStringWithMaxSize(*file, &text, 1 << 20)) return;
  base::DeleteFile(*file);
  for (const std::string_view line : base::SplitStringPiece(text, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    const std::optional<base::DictValue> command = base::JSONReader::ReadDict(line, base::JSON_PARSE_RFC);
    const std::string* folder = command ? command->FindString("folder") : nullptr;
    const std::string* how = command ? command->FindString("how") : nullptr;
    if (!folder || !how || !IsPlainFolderName(*folder)) continue;
    const base::FilePath path = manager->user_data_dir().AppendASCII(*folder);
    if (*how == "dialog") crescent::DeleteProfileAfterConfirmation(gfx::NativeWindow(), path, base::DoNothing());
    else if (*how == "settings") webui::DeleteProfileAtPath(path, ProfileMetrics::DELETE_PROFILE_SETTINGS);
#if BUILDFLAG(IS_POSIX)
    else if (*how == "settings-and-die") {
      // The press, and the browser killed at once (nothing the deletion would write later is written).
      webui::DeleteProfileAtPath(path, ProfileMetrics::DELETE_PROFILE_SETTINGS);
      ::kill(::getpid(), SIGKILL);
    }
#endif
    else if (*how == "manager") webui::DeleteProfileAtPath(path, ProfileMetrics::DELETE_PROFILE_USER_MANAGER);
    else if (*how == "policy") webui::DeleteProfileAtPath(path, ProfileMetrics::DELETE_PROFILE_PRIMARY_ACCOUNT_NOT_ALLOWED);
    else if (*how == "creating") webui::DeleteProfileAtPath(path, ProfileMetrics::DELETE_PROFILE_ACCOUNT_REMOVED_WHILE_CREATING);
  }
}

void PhoneSync::StartIfEnabled() {
#if BUILDFLAG(IS_MAC)
  if (!MarkedForQaHub() && SyncQaRun(kQaSwitch) && SyncQaRun(kQaEditsSwitch)) {
    runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&HasSyncQaMark, base::PathService::CheckedGet(chrome::DIR_USER_DATA)),
                                        base::BindOnce(
                                            [](base::WeakPtr<PhoneSync> self, bool marked) {
                                              MarkedForQaHub() = marked;
                                              if (self) self->StartIfEnabled();
                                            },
                                            weak_factory_.GetWeakPtr()));
    return;
  }
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  StartQaHub();  // (nothing outside a test run)
#endif
  if (checked_at_launch_ || holder_ || view_.kind != View::Kind::kOff) {
    return;
  }
  checked_at_launch_ = true;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  mac_sync::MacSync::Get()->LearnSyncedAccounts();  // (every start, so that what a Hub or a pairing here synced is written down while its owner is still recorded)
  if (DesktopSyncJoin::QaEnabled()) {
    DesktopSyncJoin::Get()->StartIfEnabled();
    return;
  }
#endif
  const base::FilePath enabled = Directory().AppendASCII(kEnabledFile);
  const base::FilePath vault = Directory().AppendASCII(kVaultFile);
  // An account's Hub is on this Mac (Local State names its owner): an earlier build's Turn Off may have left it off, with its vault on disk. It starts again (mac_sync_policy.h: StartsHubAtLaunch).
  PrefService* local_state = g_browser_process ? g_browser_process->local_state() : nullptr;
  const bool hub_owner_here = local_state && !local_state->GetString(kHubOwnerPref).empty();
  enum class Start { kOff, kOn, kResume };
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce([](base::FilePath path, base::FilePath vault, bool hub_owner_here) -> std::optional<Start> {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
        if (DesktopSyncJoin::BlocksHosting()) return std::nullopt;
#endif
        const bool mark = base::PathExists(path);
        if (mark) return Start::kOn;
        return crescent::mac_sync::StartsHubAtLaunch(false, hub_owner_here, base::PathExists(vault)) ? Start::kResume : Start::kOff;
      }, enabled, vault, hub_owner_here),
      base::BindOnce([](base::WeakPtr<PhoneSync> self, std::optional<Start> start) {
        if (!self || self->shut_down_) return;
        if (QaDeletionFile() || QaEditsFile()) self->qa_deletion_timer_.Start(FROM_HERE, base::Seconds(1), base::BindRepeating(&PhoneSync::RunQaDeletions, self));  // (on a joined computer too)
        if (!start.has_value()) {
          self->view_.kind = View::Kind::kError;
          self->view_.error = "CLIENT_DIRECTORY";
          self->Notify();
          return;
        }
        // Ordinary host directories also reconcile local Profile deletions while hosting is off.
        self->reconcile_timer_.Start(FROM_HERE, base::Seconds(2),
            base::BindRepeating(&PhoneSync::ReconcileTick, self));
        // A resumed Hub writes its mark again (the same as a Turn On), so that the next start does not depend on the owner record.
        if (*start != Start::kOff) self->Begin(/*turned_on_by_person=*/*start == Start::kResume, keychain_retry::Ask::kQuietly);
      }, weak_factory_.GetWeakPtr()));
}

void PhoneSync::TurnOn() {
  TurnOnAs(keychain_retry::Ask::kAgain);
}

void PhoneSync::TurnOnQuietly() {
  TurnOnAs(keychain_retry::Ask::kQuietly);
}

void PhoneSync::TurnOnAs(keychain_retry::Ask ask) {
  if (!PhoneSyncAvailable()) return;
  if (stopping_ || view_.kind == View::Kind::kStarting || view_.kind == View::Kind::kOn) {
    return;  // (a start must not overtake a stop that is still being carried out; a second click while the first start waits for the Keychain adds no second prompt)
  }
  view_ = View();
  view_.message = std::exchange(carried_note_, std::u16string());
  other_feed_->Clear();
  claims_scanned_ = false;  // each run reads the Profile folders afresh before it shows another computer's tabs
  ids_checked_ = false;
  claims_known_ = false;
  Begin(/*turned_on_by_person=*/true, ask);
}

void PhoneSync::Begin(bool turned_on_by_person, keychain_retry::Ask ask) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (DesktopSyncJoin::QaEnabled()) return;
#endif
  if (shut_down_ || stopping_ || view_.kind == View::Kind::kStarting || view_.kind == View::Kind::kOn) {
    return;
  }
  NoteSyncInUse();  // (this computer hosts a Hub: deletions are errands for it)
  // A Hub that is being set aside for Crescent Cloud is not started again, at a launch or by anyone.
  if (cloud::CloudAccount::HostedMoveSetsHubAside()) return;
  // From the first start on, the Hub is stopped as the browser quits (a no-op while it is off).
  if (!on_terminating_) {
    on_terminating_ = browser_shutdown::AddAppTerminatingCallback(base::BindOnce(&PhoneSync::Shutdown, weak_factory_.GetWeakPtr()));
  }
  // The list of deleted Profiles is read again from the Hub's folder as it is now: after a Hub move this process may hold the list of the Hub it had before, and writing that over the carried one would
  // lose deletions. A read of the old folder that is still in flight is dropped (its reply carries an older generation), and what waited for it waits for the new read.
  ++deleted_generation_;
  deleted_.clear();
  deleted_loaded_ = false;
  deleted_loading_ = false;
  deleted_unreadable_ = false;
  // The devices' names likewise: those of a Hub that was set aside are not written into the one that follows it.
  device_labels_.clear();
  device_labels_loaded_ = false;
  labelling_.clear();
  PublishLabels();
  {
    std::vector<base::OnceClosure> waiting = std::move(after_deleted_loaded_);
    after_deleted_loaded_.clear();
    for (base::OnceClosure& then : waiting) WithDeletedList(std::move(then));
  }
  view_.kind = View::Kind::kStarting;
  view_.error.clear();
  Notify();
  // The key comes from the Keychain: asked again, when a person is waiting and the browser's own answer was a refusal (keychain_retry.h), so a retry shows macOS's prompt again.
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), ask,
                               base::BindOnce(&PhoneSync::OnEncryptor, weak_factory_.GetWeakPtr(), turned_on_by_person, ++start_));
}

bool PhoneSync::CancelStart() {
  if (shut_down_ || stopping_ || view_.kind != View::Kind::kStarting) {
    return false;
  }
  ++start_;  // the key's answer and the service's answer of the start being let go now mean nothing
  if (holder_) {
    // The start may be (or about to be) running on the Hub's sequence: what it opens is stopped right after it, as Shutdown() does.
    Holder* holder = holder_.get();
    runner_->PostTask(FROM_HERE, base::BindOnce(
                                     [](Holder* holder) {
                                       if (holder->service) {
                                         holder->service->Stop();
                                         holder->service.reset();
                                       }
                                     },
                                     holder));
    holder_.reset();  // deleted on the runner, after that task
  }
  view_ = View();
  other_feed_->Clear();
  Qa(base::DictValue().Set("event", "start-cancelled"));
  Notify();
  return true;
}

void PhoneSync::OnEncryptor(bool turned_on_by_person, uint64_t start, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
  if (shut_down_ || start != start_) {
    return;  // the browser started quitting while the key was being read, or this start was let go
  }
  holder_.reset(new Holder());
  claim_gate_.Renew();  // an apply read still under way was asked of a Hub that is gone
  SyncHubServiceOptions options;
  options.directory = Directory();
  options.encryptor = std::move(encryptor);
  // (A Hub that a person runs for a manual test says so, and the QA enrollment may then edit it: tools/multi-mac-hub-qa.sh, mac_sync_policy.h: IsTestHub.)
  options.software = SyncQaRun("crescent-test-hub-qa") ? sync::kTestHubSoftware : "Crescent Browser";
  options.bonjour_name = "Crescent Browser";
#if BUILDFLAG(IS_WIN)
  options.hands_over = false;  // a move is signed by hub_move.h, which is the Mac's
  // mDNSResponder gives a second Mac's "Crescent Browser" a number of its own; here the computer's name keeps two Hubs apart.
  options.bonjour_computer = crescent::ComputerName();
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // A test run's Hub listens on this computer only, and its codes say 127.0.0.1: nothing outside reaches it, Windows Firewall has nothing to ask, and it is not announced
  // (tools/windows-sync-qa.mjs).
  if (QaTwoBrowserHub()) {
    options.bind_address = "127.0.0.1";
    options.bonjour_name.clear();
  }
#endif
  options.device_label = [box = label_box_](const std::string& device) {
    base::AutoLock lock(box->lock);
    const auto found = box->json.find(device);
    return found == box->json.end() ? std::string() : found->second;
  };
  // The service's events come from its own thread: they are posted to this one.
  scoped_refptr<base::SequencedTaskRunner> ui = base::SequencedTaskRunner::GetCurrentDefault();
  base::WeakPtr<PhoneSync> weak = weak_factory_.GetWeakPtr();
  auto sink = [ui, weak](const std::string& kind, const std::string& json) {
    ui->PostTask(FROM_HERE, base::BindOnce(&PhoneSync::OnEvent, weak, kind, json));
  };
  Holder* holder = holder_.get();
  const base::FilePath enabled_file = options.directory.AppendASCII(kEnabledFile);
  const base::FilePath port_file = options.directory.AppendASCII(kPortFile);
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](Holder* holder, SyncHubServiceOptions options, SyncHubService::EventSink sink, base::FilePath enabled_file, base::FilePath port_file, bool turned_on_by_person) {
            StartResult result;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
            if (DesktopSyncJoin::BlocksHosting()) {
              result.error = "CLIENT_DIRECTORY";
              return result;
            }
#endif
            // Phones that were given this Mac's address (not found by Bonjour) keep reaching it only if the port stays the same: the last one is tried first. A port that another
            // program has taken since is not an error: any free port is used, and phones on the same network find it again by Bonjour.
            std::string remembered_text;
            base::ReadFileToString(port_file, &remembered_text);  // none on a first run
            const std::optional<int> remembered = ParseRememberedPort(remembered_text);
            SyncHubServiceOptions any_port = options;
            base::DeleteFile(options.directory.AppendASCII(mac_sync::kSetAsideFile));  // (a Hub that runs is not set aside: a record an earlier try left is of no use)
            if (remembered) {
              options.port = *remembered;
            }
            holder->service = std::make_unique<SyncHubService>(std::move(options), sink);
            result.port = holder->service->Start();
            if (result.port < 0 && remembered && holder->service->last_error() == "LISTEN_FAILED") {
              holder->service.reset();
              holder->service = std::make_unique<SyncHubService>(std::move(any_port), std::move(sink));
              result.port = holder->service->Start();
            }
            if (result.port < 0) {
              result.error = holder->service->last_error();
              holder->service.reset();
              return result;
            }
            result.open_result = holder->service->open_result();
            result.advertising = holder->service->advertising();
            result.bonjour_error = holder->service->bonjour().error();
            if (turned_on_by_person && !base::WriteFile(enabled_file, "1")) {  // from now on it starts with the browser
              // A setting that would be forgotten at the next launch is not a setting: sync stays off, and the person is told.
              holder->service->Stop();
              holder->service.reset();
              result.port = -1;
              result.error = "SETTINGS_NOT_SAVED";
              return result;
            }
            if (result.port != remembered.value_or(0) && !base::WriteFile(port_file, base::NumberToString(result.port))) {
              LOG(WARNING) << "phone sync: the port could not be kept; phones that reach this Mac by address may need a new code after a restart";
            }
            return result;
          },
          holder, std::move(options), SyncHubService::EventSink(sink), enabled_file, port_file, turned_on_by_person),
      base::BindOnce(&PhoneSync::OnStarted, weak_factory_.GetWeakPtr(), start));
}

void PhoneSync::OnStarted(uint64_t start, StartResult result) {
  if (shut_down_ || start != start_) {
    return;  // (a start let go by CancelStart() had its service stopped there, after the start on the Hub's sequence)  // Shutdown() already stopped what this start opened (its stop ran after the start, on the Hub's sequence)
  }
  if (result.port < 0) {
    holder_.reset();
    view_.kind = View::Kind::kError;
    view_.error = result.error.empty() ? "INTERNAL" : result.error;
    Qa(base::DictValue().Set("event", "error").Set("error", view_.error));
    Notify();
    return;
  }
  const Opened opened = ParseOpened(result.open_result);
  view_.kind = View::Kind::kOn;
  view_.port = result.port;
  view_.advertising = false;  // not until the responder says so (RefreshBonjour)
  view_.bonjour_error = result.bonjour_error;
  ForgetFirewall();  // (a reading under way was of the Hub before this one, and its port)
  view_.kit = opened.kit;
  view_.recovery_kit_saved = opened.recovery_kit_saved;
  Qa(base::DictValue().Set("event", "started").Set("port", result.port).Set("state", opened.state).Set("advertising", result.advertising).Set("bonjourError", result.bonjour_error));
  if (!opened.kit.empty()) {
    Qa(base::DictValue().Set("event", "kit"));
    QaSecret(base::DictValue().Set("event", "kit").Set("code", opened.kit));
  }
  Notify();
  RefreshStatus();
#if BUILDFLAG(IS_MAC)
  crescent::hub_move::HubMove::Get()->OnHubStarted();  // a move that froze this Hub before it stopped: its rounds stay quiet, and its state is read back from the Hub's store
#endif
  // The responder confirms (or refuses) a moment after the request.
  bonjour_check_.Start(FROM_HERE, base::Seconds(10), base::BindRepeating(&PhoneSync::RefreshBonjour, base::Unretained(this)));
  WatchNetwork(true);
  publish_gate_.Reset();
  apply_coverage_.Reset();
  // Which Mac hosts the Hub is said again by each start: another computer may have hosted it since this process last did (a Hub moved away and back), and its
  // hub.mac would stay, naming that computer as the Hub on every joined Mac (found on two real Macs 2026-12-08, F11).
  hub_mac_written_.clear();
  hub_mac_looks_ = 0;
  profile_folders_loaded_ = false;
  profile_folders_loading_ = false;
  LoadProfileFolders();
  node_ids_loaded_ = false;
  node_ids_.set_lost(false);
  node_ids_loading_ = false;
  compaction_looks_ = 0;
  compaction_ = CompactionClock();  // (the baselines are read again from the file and the Hub: a restart does not start the day over)
  compaction_restoring_ = false;
  compaction_file_ = CompactionFile::kMissing;
  file_sweep_.Start((base::TimeTicks::Now() - base::TimeTicks()).InSeconds());  // the Hub's files nothing names: first looked at a few minutes from now, then every few hours
  own_tabs_queued_ = own_forget_done_ = false;
  own_close_done_.clear();
  record_unreadable_ = false;
  applying_ = false;
  apply_again_ = false;
  // A link step of an earlier run (a stop, a move, a start that was let go) is not this run's: its answers are dropped, and the flag it set is freed.
  ++link_generation_;
  link_running_ = false;
  link_due_ = true;
  link_retry_at_ = base::TimeTicks();
  link_skipped_.clear();
  ShareStore::Get()->EnsureLoaded();
  LoadNodeIds();
  publish_check_.Start(FROM_HERE, base::Seconds(5), base::BindRepeating(&PhoneSync::PublishTick, base::Unretained(this)));
  purge_due_ = true;  // PurgeNow at the first look, and then once an hour
  purge_timer_.Start(FROM_HERE, kPurgeEvery, base::BindRepeating([](PhoneSync* self) { self->purge_due_ = true; self->link_due_ = true; self->reconciled_ = false; self->reconcile_wait_ = 1; self->reconcile_countdown_ = 0; }, base::Unretained(this)));
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&PhoneSync::RefreshBonjour, weak_factory_.GetWeakPtr()), base::Seconds(2));
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&PhoneSync::CheckFirewall, weak_factory_.GetWeakPtr()), base::Seconds(2));
}

// Which folder was which Profile, as the host last read them (kept between runs). Read when phone sync starts and, when it is off, when the start's settling of the list of deleted Profiles needs
// them (phone sync does not start by itself).
void PhoneSync::LoadProfileFolders(bool held_only) {
  if ((profile_folders_loaded_ && !held_only) || profile_folders_loading_) {
    return;
  }
  profile_folders_loading_ = true;
  const uint64_t generation = ++profile_folders_generation_;
  struct Loaded {
    KnownProfiles known;
    std::optional<crescent::mac_sync::HeldFolders> held;  // nullopt: a list that is there could not be read, or is damaged
    std::optional<crescent::hub_link::State> link;        // nullopt: hub-link.json is there and cannot be read, or is damaged
  };
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](base::FilePath dir) {
            Loaded out;
            std::string text;
            if (base::ReadFileToString(dir.AppendASCII(kProfilesFile), &text)) {
              out.known = ParseKnownProfiles(text);  // (a file of an earlier build has no "present": none seen yet)
            }  // else: none yet
            // A Hub promoted before the lists travelled has none: once, the pairs its retired client folder held that still describe a held folder are carried (held_folders.h: CarryFromRetiredClient;
            // it reads profiles.json itself and carries only on a Hub that came from a promotion). A carry that could not be made leaves the lists unread (nullopt) and is tried again.
            if (crescent::mac_sync::CarryFromRetiredClient(dir.DirName(), dir)) {
              out.held = crescent::mac_sync::ReadHeldFolders(dir);
            }
            out.link = crescent::hub_link::ReadState(dir);
            return out;
          },
          Directory()),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, uint64_t generation, bool held_only, Loaded loaded) {
            // A reply of a load that a later one has replaced (a restart of phone sync asked again) is dropped: it must not install the held folders of an older look.
            if (!self || generation != self->profile_folders_generation_) return;
            self->profile_folders_loading_ = false;
            if (!held_only) {
              self->profile_folders_ = std::move(loaded.known.folders);
              self->profiles_present_ = std::move(loaded.known.present);
            }
            if (loaded.held) {
              self->held_lists_ = *loaded.held;
              self->held_folders_ = loaded.held->Folders();
              self->held_remotes_ = loaded.held->Remotes();
              self->kept_folders_ = loaded.held->kept;
              self->pending_pairs_ = loaded.held->pending;
              self->held_unreadable_ = false;
            } else {
              // A list that is there cannot be read (or is damaged): the narrowest safe thing is to hold every folder this Hub does not know and publish the ones it does (ExcludedFolders), and to look
              // again in half a minute (PublishTick). What was read last (none, at the start) is kept.
              LOG(WARNING) << "phone sync: the lists of held Profile folders cannot be read; Profiles this Hub does not know yet wait until they can";
              self->held_unreadable_ = true;
              self->next_held_retry_ = base::TimeTicks::Now() + base::Seconds(30);
            }
            if (loaded.link) {
              self->hub_link_state_ = *loaded.link;
              self->link_unreadable_ = false;
            } else {
              LOG(WARNING) << "phone sync: the Hub's link state cannot be read; Profiles this Hub does not know yet wait until it can";
              self->link_unreadable_ = true;
              self->next_held_retry_ = base::TimeTicks::Now() + base::Seconds(30);
            }
            self->link_due_ = true;
            const bool first = !self->profile_folders_loaded_;
            self->profile_folders_loaded_ = true;
            if (first) {
              std::vector<base::OnceClosure> waiting = std::move(self->after_folders_loaded_);
              self->after_folders_loaded_.clear();
              for (base::OnceClosure& run : waiting) std::move(run).Run();
            }
          },
          weak_factory_.GetWeakPtr(), generation, held_only));
}

void PhoneSync::WhenFoldersLoaded(base::OnceClosure then) {
  if (profile_folders_loaded_) {
    std::move(then).Run();
    return;
  }
  after_folders_loaded_.push_back(std::move(then));
  LoadProfileFolders();
}

std::set<std::string> PhoneSync::FoldersOfAnotherAccount() const {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  std::set<std::string> published;
  for (const auto& [id, folder] : profile_folders_) published.insert(folder);
  return mac_sync::MacSync::Get()->FoldersKeptFromHub(published);
#else
  return {};
#endif
}

bool PhoneSync::OwnershipKnown() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  PrefService* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local || local->GetString(kHubOwnerPref).empty() || mac_sync::MacSync::Get()->SyncedAccountsKnown()) return true;
  mac_sync::MacSync::Get()->LearnSyncedAccounts();  // (a Hub turned on before anything else asked)
  return false;
#else
  return true;
#endif
}

std::set<std::string> PhoneSync::ExcludedFolders() const {
  std::set<std::string> out = held_folders_;
  out.merge(cloud::CloudAccount::FoldersNeverSynced(/*host=*/true));  // (managed by an organization, or signed in to another account than the Hub's)
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  // The Hub is its account's: a Profile that holds another account's library is not the Hub's to read or to write, however it came to be here.
  for (const std::string& folder : FoldersOfAnotherAccount()) out.insert(folder);
  for (const std::string& folder : crescent::hub_link::HeldByState(hub_link_state_)) out.insert(folder);
  if ((held_unreadable_ || link_unreadable_) && manager) {
    // Every Profile folder of the browser that profiles.json does not name (not linked, not published before) is held until the lists can be read.
    std::set<std::string> known;
    for (const auto& entry : profile_folders_) known.insert(entry.second);
    for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
      const std::string folder = entry->GetPath().BaseName().AsUTF8Unsafe();
      if (!known.contains(folder)) out.insert(folder);
    }
  }
  std::set<std::string> deleted_ids;  // the ids in the Hub's Trash (not waiting for a yes, not purged): a folder that holds one is not published under it
  for (const DeletedProfile& listed : deleted_) {
    if (!listed.waiting && !listed.purged) deleted_ids.insert(listed.id);
  }
  const bool guard_kept = !kept_folders_.empty() && !held_remotes_.empty();
  if (guard_kept || !deleted_ids.empty()) {
    const ProfileClaims claims = ProfileIdClaims();
    if (guard_kept) {
      // A kept-apart folder is collected like the Hub's own Profiles (owner decision D4), unless it holds the id of a held pair (or its id is not known yet): that would be a second claim of a Hub Profile
      // that a pending or rejoin pair owns.
      for (const std::string& folder : crescent::mac_sync::GuardedKeptFolders(kept_folders_, held_remotes_, claims.ids, claims.unknown)) out.insert(folder);
    }
    // A folder that holds an id the Hub deleted (a kept-apart folder the Hub's deletion left with its old id) is never collected under it: that would put the deleted Profile back.
    // (claims.unknown needs no exclusion here: an unloaded folder is listed only from the same cache of disk reads that fills claims.ids, so one whose id is not known yet is not collected either, and a
    // loaded one is read from its prefs, never unknown. The deleted id cannot be published from a folder before it shows in claims.ids.)
    for (const std::string& folder : crescent::mac_sync::FoldersHoldingDeletedIds(deleted_ids, claims.ids)) out.insert(folder);
  }
  return out;
}

bool PhoneSync::IsHeldFolder(const std::string& folder) const {
  return ExcludedFolders().contains(folder);
}

void PhoneSync::LoadNodeIds() {
  node_ids_loading_ = true;
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](base::FilePath dir) {
            std::optional<std::string> ids = ReadIdsFile(dir.AppendASCII(kIdsFile));
            return std::make_pair(std::move(ids), ReadSyncFile(dir.AppendASCII(kPublishedFile)).value_or(std::string()));
          },
          Directory()),
      base::BindOnce([](base::WeakPtr<PhoneSync> self, std::pair<std::optional<std::string>, std::string> read) {
        if (self) self->OnNodeIdsRead(std::move(read.first), std::move(read.second));
      }, weak_factory_.GetWeakPtr()));
}

void PhoneSync::OnNodeIdsRead(std::optional<std::string> text, std::string record) {
  node_ids_loading_ = false;
  std::optional<NodeIds> ids = text ? NodeIds::Read(*text) : std::nullopt;
  // Neither copy is there, or neither can be read, or it is an old one: the ids are lost. They are made again from the Hub and the record (RecoverLostIds, in the first apply round) and nothing is sent until
  // then. A file that cannot be read with no record of things stays a wait, as before. (Lost with the record too: the first apply round sees that the Hub has the Profiles.)
  const bool lost = IdsAreLost(ids ? &*ids : nullptr, text && text->empty(), record, /*linked=*/false);
  if (lost) {
    Qa(base::DictValue().Set("event", "ids-lost").Set("reason", !ids ? "unreadable" : text->empty() ? "empty" : "old"));
    if (!ids) ids = NodeIds();
  }
  if (!ids) {
    NoteRecordReadable(false);  // nothing is sent or brought in without them; the next look reads again
    ApplyMovedSpaces(/*ids_unreadable=*/true);  // a move that waits for them does not wait for that
    return;
  }
  node_ids_ = std::move(*ids);
  node_ids_.set_lost(lost);
  node_ids_loaded_ = true;
  ids_file_missing_ = text && text->empty();
  ApplyMovedSpaces();  // Spaces moved while these were not read keep their Hub ids
  ApplyRound();  // what a phone sent before the browser last quit, and was not brought in yet
}

// ---- Sharing this computer's open tabs (docs/device-open-tabs.md) ----
ShareStore* ShareStore::Get() {
  static base::NoDestructor<ShareStore> instance;
  return instance.get();
}

ShareStore::ShareStore()
    : runner_(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN})) {}
ShareStore::~ShareStore() = default;

namespace {
base::FilePath ShareFile() {
  base::FilePath user_data;
  base::PathService::Get(chrome::DIR_USER_DATA, &user_data);
  return user_data.AppendASCII(kShareFolder).AppendASCII(kShareFile);
}
}  // namespace

// Nothing is sent or brought in until it is read: a send that did not know it would publish tabs once. A file that is there and cannot be read leaves sharing off for this run (what the person
// chose is not known) and is not written over until they choose again.
void ShareStore::EnsureLoaded() {
  if (state_.loaded() || loading_) return;
  loading_ = true;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  system_name_ = ComputerName();
#endif
  runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadSyncFile, ShareFile()), base::BindOnce(&ShareStore::OnRead, weak_.GetWeakPtr()));
}

void ShareStore::OnRead(std::optional<std::string> text) {
  loading_ = false;
  if (state_.OnRead(text)) callbacks_.Notify(Change::kLoaded);
}

void ShareStore::Write(const std::string& text) {
  const uint64_t write = ++writes_;
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](base::FilePath file, std::string text) {
            base::CreateDirectory(file.DirName());
            return base::ImportantFileWriter::WriteFileAtomically(file, text, "CrescentShare");
          },
          ShareFile(), text),
      base::BindOnce(&ShareStore::OnWritten, weak_.GetWeakPtr(), write));
}

void ShareStore::OnWritten(uint64_t write, bool ok) {
  if (write != writes_) return;  // (a later choice has been written since: its outcome is the file's)
  if (!ok) LOG(WARNING) << "sharing: the choice could not be kept";
  state_.OnWritten(ok);
  callbacks_.Notify(Change::kSaved);
}

void ShareStore::SetOpenTabs(bool share) {
  const std::optional<std::string> text = state_.ChooseOpenTabs(share);
  if (!text) return;
  Write(*text);
  callbacks_.Notify(Change::kChosen);
}

void ShareStore::SetName(const std::string& name) {
  const std::optional<std::string> text = state_.ChooseName(name);
  if (!text) return;
  Write(*text);
  callbacks_.Notify(Change::kChosen);
}

void PhoneSync::OnShareChanged(ShareStore::Change change) {
  const ShareSettings share = ShareStore::Get()->settings();
  switch (change) {
    case ShareStore::Change::kLoaded:
      Qa(base::DictValue().Set("event", "share-read").Set("sharing", share.open_tabs));
      Notify();
      ApplyRound();  // (what a phone sent before the browser last quit: it waits for this and for the ids)
      break;
    case ShareStore::Change::kChosen:
      publish_gate_.Reset();  // the next look sends what that means: this computer's tabs, or the one forget
      own_forget_done_ = false;  // what the Hub holds of this computer is looked at again
      own_close_done_.clear();
      Qa(base::DictValue().Set("event", "share").Set("sharing", share.open_tabs));
      Notify();
      break;
    case ShareStore::Change::kSaved:
      Notify();
      break;
  }
}

// The Hub is asked to take a snapshot and compact its journal once 500 entries have come since the last time, or a day has passed with changes (design section 5). The answer to "compact" is the Hub's
// own: it does nothing when nothing can be dropped yet (a device in use has still to read that far). The schedule is phone_sync_collect.h: CompactionClock, which counts only a compaction that worked
// (the Hub's compactedThrough in its answer), asks again for what failed or went only part of the way, and starts from the age in Crescent Sync/compaction.json and the Hub's own compactedThrough.
void PhoneSync::CheckCompaction() {
  if (compaction_.restored()) {
    AskCompaction();
    return;
  }
  if (compaction_restoring_) return;
  compaction_restoring_ = true;
  runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadSyncFile, Directory().AppendASCII(kCompactionFile)),
                                      base::BindOnce(&PhoneSync::OnCompactionRead, weak_factory_.GetWeakPtr()));
}

void PhoneSync::OnCompactionRead(std::optional<std::string> text) {
  Call("moveStatus", "{}", base::BindOnce(
                               [](base::WeakPtr<PhoneSync> self, std::optional<std::string> text, std::string answer) {
                                 if (!self) return;
                                 self->compaction_restoring_ = false;
                                 if (self->view_.kind != View::Kind::kOn) return;
                                 const std::optional<int64_t> through = NumberOfAnswer(answer, "compactedThrough");
                                 if (!through) return;  // the Hub did not say: asked again next look
                                 const int64_t now = static_cast<int64_t>(base::Time::Now().InSecondsFSinceUnixEpoch());
                                 // What the file was decides whether it is ever written (phone_sync_collect.h: CompactionFile). A file that is not there is the only one given a baseline at once: a Hub
                                 // that is restarted more often than daily is otherwise never "a day since the last compaction". One that cannot be read is left alone, and read again at the next start.
                                 const CompactionBaseline baseline = ReadCompactionBaseline(text, now);
                                 self->compaction_file_ = baseline.file;
                                 self->compaction_.Restore(baseline.checkpoint_s, *through, now);
                                 if (WriteCompactionBaselineAtStart(baseline.file)) self->WriteCompactionCheckpoint(self->compaction_.checkpoint_s());
                               },
                               weak_factory_.GetWeakPtr(), std::move(text)));
}

// compaction.json: the unix time the schedule counts the day from. Written when a compaction worked, and when a start had no baseline yet. A failed write only means the next run counts the day
// from its own start.
void PhoneSync::WriteCompactionCheckpoint(int64_t checkpoint_s) {
  base::DictValue file;
  file.Set("checkpoint", static_cast<double>(checkpoint_s));
  std::string text;
  base::JSONWriter::Write(file, &text);
  runner_->PostTask(FROM_HERE, base::BindOnce([](base::FilePath path, std::string text) { base::ImportantFileWriter::WriteFileAtomically(path, text, "CrescentSyncCompaction"); },
                                              Directory().AppendASCII(kCompactionFile), std::move(text)));
}

void PhoneSync::AskCompaction() {
  Call("moveStatus", "{}", base::BindOnce(
                               [](base::WeakPtr<PhoneSync> self, std::string answer) {
                                 if (!self || self->view_.kind != View::Kind::kOn) {
                                   return;
                                 }
                                 const std::optional<int64_t> head = NumberOfAnswer(answer, "head");
                                 const int64_t now = static_cast<int64_t>(base::Time::Now().InSecondsFSinceUnixEpoch());
                                 if (!head || !self->compaction_.Due(*head, now)) {
                                   return;
                                 }
                                 self->compaction_.Asked(*head, now);
                                 self->Call("compact", "{\"through\":" + std::to_string(*head) + "}", base::BindOnce(
                                                                                                     [](base::WeakPtr<PhoneSync> self, std::string answer) {
                                                                                                       if (!self) return;
                                                                                                       const std::string error = ErrorOf(answer);
                                                                                                       const int64_t now = static_cast<int64_t>(base::Time::Now().InSecondsFSinceUnixEpoch());
                                                                                                       const bool moved = self->compaction_.Answered(error.empty(), error.empty() ? NumberOfAnswer(answer, "compactedThrough") : std::nullopt, now);
                                                                                                       self->Qa(base::DictValue().Set("event", "compacted").Set("error", error).Set("full", moved));
                                                                                                       if (!moved) return;
                                                                                                       // The age of this compaction is kept for the next run (a failed write only means the next run counts the day from its own start), but never over a file that could not be read.
                                                                                                       if (WriteCompactionBaselineAfterSuccess(self->compaction_file_)) self->WriteCompactionCheckpoint(now);
                                                                                                     },
                                                                                                     self->weak_factory_.GetWeakPtr()));
                               },
                               weak_factory_.GetWeakPtr()));
}

// The Hub deletes a saved page's file once no node of the tree has named it for 30 days (SPEC 8.8). The Hub does it all (it reads the tree at its own journal head and keeps its own durable notes of
// when each file was found unnamed): the host only says when, with the pure schedule of phone_sync_collect.h (FileSweepClock). Nothing is sent to the Hub's tree, and what is traced is counts.
void PhoneSync::CheckFileSweep() {
  const int64_t now = (base::TimeTicks::Now() - base::TimeTicks()).InSeconds();
  if (!file_sweep_.Due(now, view_.kind == View::Kind::kOn && holder_, Resting())) {
    return;
  }
  const uint64_t generation = file_sweep_.Asked();
  Call("sweepFiles", "{}", base::BindOnce(
                               [](base::WeakPtr<PhoneSync> self, uint64_t generation, std::string answer) {
                                 if (!self) return;
                                 const std::string error = ErrorOf(answer);
                                 // An answer to an ask from before the Hub started again says nothing about this run's schedule.
                                 if (!self->file_sweep_.Answered(generation, error.empty(), (base::TimeTicks::Now() - base::TimeTicks()).InSeconds())) return;
                                 self->Qa(base::DictValue()
                                              .Set("event", "swept")
                                              .Set("error", error)
                                              .Set("deleted", static_cast<int>(NumberOfAnswer(answer, "deleted").value_or(0)))
                                              .Set("unnamed", static_cast<int>(NumberOfAnswer(answer, "unnamed").value_or(0))));
                               },
                               weak_factory_.GetWeakPtr(), generation));
}

// The person is told once while the record of what was sent (or the ids that go with it) cannot be read, and the line goes when it can be.
void PhoneSync::NoteRecordReadable(bool readable) {
  if (view_.kind != View::Kind::kOn || record_unreadable_ == !readable) {
    return;  // (an answer that arrives after Turn Off changes nothing the person sees)
  }
  record_unreadable_ = !readable;
  if (!readable) {
    view_.message = ErrorText("RECORD_UNREADABLE");
  } else if (view_.message == ErrorText("RECORD_UNREADABLE")) {
    view_.message.clear();
  }
  Notify();
}

// What the browser has is looked at every few seconds, and what the gate (phone_sync_gate.h) says is the time to send is sent. Profiles with no window open are listed with their Spaces and
// not covered (the collector), so closing every window does not drop anything.
// removals.json, beside the sync data, is read for this Hub's vault before anything is sent or applied: the markers it names as finished do nothing, and nothing is taken for lost that the person deleted. False while it is
// being read (the next look asks again).
bool PhoneSync::EnsureRemovalLedger() {
  RemovalLedger* ledger = RemovalLedger::Get();
  if (ledger->ready()) return true;
  if (ledger_reading_ || !holder_) return false;
  ledger_reading_ = true;
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](Holder* holder) {
            if (!holder->service) return std::string();
            const std::optional<base::DictValue> status = base::JSONReader::ReadDict(holder->service->Call("status", "{}"), base::JSON_PARSE_RFC);
            const std::string* vault = status ? status->FindString("vault") : nullptr;
            return vault ? *vault : std::string();
          },
          holder_.get()),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, base::FilePath file, std::string vault) {
            if (!self) return;
            self->ledger_reading_ = false;
            RemovalLedger::Get()->Bind(file, vault);
          },
          weak_factory_.GetWeakPtr(), Directory().AppendASCII(kRemovalsFile)));
  return false;
}

void PhoneSync::PublishTick() {
  if (view_.kind == View::Kind::kOn && holder_ && (held_unreadable_ || link_unreadable_) && !Resting() && !profile_folders_loading_ && base::TimeTicks::Now() >= next_held_retry_) {
    next_held_retry_ = base::TimeTicks::Now() + base::Seconds(30);
    LoadProfileFolders(/*held_only=*/true);  // (a list of held folders that could not be read is read again: until it is, the folders this Hub does not know stay out)
  }
  if (view_.kind != View::Kind::kOn || !holder_ || !profile_folders_loaded_ || Resting() || !OwnershipKnown()) {
    return;
  }
  // A link step whose answer never came (a Profile load or a pref commit that was lost) is given up on: its job stays held, and is tried again in half a minute. Its late answer, if it comes, is dropped.
  if (link_running_ && crescent::hub_link::StepStuck(base::TimeTicks::Now() - link_started_)) {
    LOG(WARNING) << "phone sync: a step of linking a held Profile did not finish in time; it stays held and is tried again";
    ++link_generation_;
    link_running_ = false;
    link_due_ = true;
    link_retry_at_ = base::TimeTicks::Now() + base::Seconds(30);
  }
  RefreshWindowless();
  NoteClaims(/*scan_finished=*/false);  // a Profile that was loaded, made or deleted since the last look changes who claims an id
  if (++hub_mac_looks_ % 12 == 1) PublishHubMac();  // at the first look, then about once a minute
  if (hub_mac_looks_ % 6 == 3 && QaBehaviourOn()) apply_again_ = true;  // (QA only: the trace looks at the Hub about every half minute)
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (QaBehaviourOn()) if (std::optional<base::DictValue> lines = crescent::mac_sync::MacSync::Get()->QaProfileLines(/*host=*/true)) Qa(std::move(*lines));
#endif
  DrainRecordOps();  // what waited for a send, an apply round or a Space move
  if (publish_gate_.in_flight() || applying_ || link_running_ || RecordBusy() || !record_ops_.empty()) {
    return;
  }
  if (!node_ids_loaded_) {
    if (!node_ids_loading_) {
      LoadNodeIds();
    }
    return;
  }
  if (!deleted_loaded_) {
    WithDeletedList(base::DoNothing());  // (the list of deleted Profiles keeps some folders out of a look: ExcludedFolders; it is loaded whether it is readable or not)
    return;
  }
  if (!ShareStore::Get()->loaded()) {
    ShareStore::Get()->EnsureLoaded();
    return;
  }
  if (!EnsureRemovalLedger()) return;
  if (node_ids_.lost()) {  // nothing is sent while the ids are being made again: a round that looks at them comes first
    apply_again_ = true;
    ApplyRound();
    return;
  }
  if (++compaction_looks_ % 12 == 0) CheckCompaction();  // about once a minute
  CheckFileSweep();
  if (apply_again_) {
    ApplyRound();  // a phone's changes that are waiting come in before the browser's state is sent
    return;
  }
  if (!ids_checked_) {  // nothing at all is sent before a round has looked at the ids with every Profile that can be read: a Space that went to one that was not read yet would look gone
    ApplyRound();
    return;
  }
  if (link_due_ && !link_unreadable_ && !held_unreadable_ && base::TimeTicks::Now() >= link_retry_at_) {
    link_due_ = false;
    BeginHubLink();
    if (link_running_) return;  // this look must not publish a folder the step is about to hold
  }
  if (base::TimeTicks::Now() < next_look_) return;
  const base::ThreadTicks began = base::ThreadTicks::Now();
  std::map<std::string, std::string> seen;
  const std::set<std::string> excluded = ExcludedFolders();
  PrepareLibraryWindow(excluded);
  crescent::sync::PublishSnapshot snapshot = CollectPublishSnapshot(&seen, &node_ids_, nullptr, &excluded, /*windowless=*/true);
  SetOpenTabFields(ShareStore::Get()->settings(), &snapshot, &open_tab_saved_);  // (a look counts a row's saved title and page in its size, as the plan does)
  NoteProfilesSeen(seen);
  // A Profile that was closed (or being restored) when a phone's change arrived gets it when it can be read, before anything of its is sent. (One read from its preferences with no window is not
  // read for this: it is applied to when a window opens.)
  if (apply_coverage_.Due(WindowedCovered(snapshot))) {
    ApplyRound();
    return;
  }
  if (CloseTabsLeftOut()) return;
  // PurgeNow once an hour and at the start, and after each send that went through while a deleted Profile is waiting (AfterSend).
  if (purge_due_) {
    purge_due_ = false;
    RunRecordOp(base::BindOnce(&PhoneSync::PurgeOp, weak_factory_.GetWeakPtr()));
  }
  // The record says something the publisher has to answer, whatever the browser's snapshot is (a Profile taken off the list of deleted ones; a record that now keeps a node the browser has).
  AddGoneAndDeleted(&snapshot, seen);
  QueueSendOwed(!snapshot.covered.empty());
  if (snapshot.covered.empty()) {
    CleanOwnTabs(snapshot);  // no window open: nothing is known of the browser's state, but a closed last window and a turned-off switch are
    return;
  }
  own_close_done_.clear();  // a Profile has a window again: what it had closed is no longer settled
  const uint64_t key = SnapshotKey(snapshot);
  // What has to hold still is the structure: a page title may change at every look (an inbox's count), and must not keep a pin that was just made, or a Space, from being sent.
  const uint64_t structure = SnapshotKey(snapshot, /*with_pin_titles=*/false), library = SnapshotKey(snapshot, /*with_pin_titles=*/false, /*with_open_tabs=*/false);
  library_keys_ = LibraryKeys(snapshot);
  NoteUnsent();
  const int64_t micros = (base::ThreadTicks::Now() - began).InMicroseconds();
  // (Half the timer's own interval less, so that no tick of it is skipped after a look that was cheap; as on a joined computer.)
  next_look_ = base::TimeTicks::Now() + base::Milliseconds(crescent::mac_sync::LookGapMs((micros + 999) / 1000) - crescent::mac_sync::kLookEveryMs / 2);
  if (crescent::RemovalLedger::Get()->TakeBound()) publish_gate_.Urge();  // (a deletion in a Profile that is not loaded has just been bound to its id: it goes now)
  if (publish_gate_.Observe(key, structure, library, (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds()) != crescent::phone_sync::PublishGate::Look::kSend) {
    return;
  }
  PostSend(std::move(snapshot), base::BindOnce(&PhoneSync::OnPublished, weak_factory_.GetWeakPtr()));
}

void PhoneSync::PrepareLibraryWindow([[maybe_unused]] const std::set<std::string>& excluded) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager || window_step_ || ProfilePicker::IsFirstRunOpen() || BrowserIsQuitting()) return;
  for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
    const base::FilePath path = entry->GetPath();
    const std::string folder = path.BaseName().AsUTF8Unsafe();
    // (An import's unfinished Profile is omitted and ephemeral. An organization's Profile is read only once the person opens it.)
    if (window_settled_.contains(folder) || excluded.contains(folder) || entry->IsOmitted() || entry->IsEphemeral() || IsProfileDirectoryMarkedForDeletion(path) ||
        entry->UserAcceptedAccountManagement() || entry->GetIsManaged() == signin::Tribool::kTrue) continue;
    // (One that was just made may be about to get its window: at the next look.)
    if (base::TimeTicks::Now() < window_after_.try_emplace(folder, base::TimeTicks::Now() + base::Seconds(4)).first->second) continue;
    window_step_ = true;
    crescent::GiveNeverShownWindow(path, base::BindOnce([](base::WeakPtr<PhoneSync> self, std::string folder, crescent::NeverShown result) {
      if (!self) return;
      self->window_step_ = false;
      if (result == crescent::NeverShown::kFailed) self->window_after_[folder] = base::TimeTicks::Now() + base::Seconds(30);
      else self->window_settled_.insert(folder);
      if (result == crescent::NeverShown::kMade) self->Qa(base::DictValue().Set("event", "library-window").Set("folder", folder));
    }, weak_factory_.GetWeakPtr(), folder));
    return;
  }
#endif
}

// A look with no Profile covered sends nothing of the browser's state, and the two things that are known anyway used to go with it: the person closed the last window of a Profile (the Hub's rows
// for it were left, and showed as open tabs on every other device until a window opened again), and the person turned sharing off (the forget was never sent). Both are this computer's own open
// tabs only: nothing else is read, written or planned (publisher.h: CloseProfileTabs, ForgetThisDevice), and the pure rule says when (phone_sync_collect.h: OwnTabsWithoutCoverage).
void PhoneSync::CleanOwnTabs(const crescent::sync::PublishSnapshot& snapshot) {
  if (own_tabs_queued_ || view_.kind != View::Kind::kOn || !holder_) return;
  std::set<std::string> closed;
  for (const std::string& id : snapshot.no_open_tabs) {
    if (!own_close_done_.contains(id)) closed.insert(id);
  }
  const OwnTabsAction action = OwnTabsWithoutCoverage(ShareStore::Get()->loaded(), ShareStore::Get()->settings().open_tabs, !closed.empty(), BrowserIsQuitting(), AnyProfileRestoring());
  if (action == OwnTabsAction::kNone || (action == OwnTabsAction::kForget && own_forget_done_)) return;
  own_tabs_queued_ = true;
  RunRecordOp(base::BindOnce(&PhoneSync::OwnTabsOp, weak_factory_.GetWeakPtr(), action, std::move(closed)));
}

// A Profile that is left out for its account (or because an organization manages it) is not read any more, so nothing would say that its open tabs are closed: the rows this computer has for them on the Hub would be
// listed on every other device for good. They are closed once. True when that was asked for.
bool PhoneSync::CloseTabsLeftOut() {
  const std::set<std::string> never = cloud::CloudAccount::FoldersNeverSynced(/*host=*/true);
  std::set<std::string> open;
  for (const auto& [id, folder] : profile_folders_) {
    if (!never.contains(folder)) left_out_closed_.erase(id);
    else if (!left_out_closed_.contains(id)) open.insert(id);
  }
  if (open.empty() || own_tabs_queued_ || view_.kind != View::Kind::kOn || !holder_) return false;
  own_tabs_queued_ = left_out_closing_ = true;
  RunRecordOp(base::BindOnce(&PhoneSync::OwnTabsOp, weak_factory_.GetWeakPtr(), OwnTabsAction::kCloseClosed, std::move(open)));
  return true;
}

void PhoneSync::OwnTabsOp(OwnTabsAction action, std::set<std::string> profiles) {
  if (view_.kind != View::Kind::kOn || !holder_) {
    own_tabs_queued_ = left_out_closing_ = false;
    FinishRecordOp();
    return;
  }
  struct Outcome {
    bool ok = false;
    std::string error;
  };
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](Holder* holder, OwnTabsAction action, std::set<std::string> profiles, base::FilePath file) {
            Outcome out;
            if (!holder->service) {
              out.error = "NOT_RUNNING";
              return out;
            }
            // "" when no record was ever written. That is not "nothing of this computer's is on the Hub": a first send can reach the Hub and the browser quit before the record was saved, so the
            // Hub is asked for this device's rows (ForgetThisDevice and CloseProfileTabs take an empty record, and send nothing when the Hub shows none of them).
            const std::optional<std::string> text = ReadSyncFile(file);
            if (!text) {
              out.error = "RECORD_UNREADABLE";
              return out;
            }
            SyncHubService* service = holder->service.get();
            const crescent::sync::HubCall call = [service](const std::string& a, const std::string& b) { return service->Call(a, b); };
            const int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
            std::string record = *text;
            bool changed = false;
            if (action == OwnTabsAction::kForget) {
              const crescent::sync::TabsResult r = crescent::sync::ForgetThisDevice(record, call, now);
              out.error = r.error;
              if (r.error.empty() && r.changed) {
                record = r.record;
                changed = true;
              }
            } else {
              for (const std::string& profile : profiles) {
                const crescent::sync::TabsResult r = crescent::sync::CloseProfileTabs(record, profile, call, now);
                if (!r.error.empty()) {
                  out.error = r.error;
                  break;
                }
                if (r.changed) {
                  record = r.record;
                  changed = true;
                }
              }
            }
            if (changed) {  // (also after an error part of the way: what did go through is in it)
              base::CreateDirectory(file.DirName());
              if (!base::ImportantFileWriter::WriteFileAtomically(file, record, "CrescentSyncPublished") && out.error.empty()) out.error = "RECORD_NOT_SAVED";
            }
            out.ok = out.error.empty();
            return out;
          },
          holder_.get(), action, profiles, Directory().AppendASCII(kPublishedFile)),
      base::BindOnce([](base::WeakPtr<PhoneSync> self, OwnTabsAction action, std::set<std::string> profiles, Outcome out) { if (self) self->OnOwnTabs(action, std::move(profiles), out.ok, out.error); },
                     weak_factory_.GetWeakPtr(), action, profiles));
}

void PhoneSync::OnOwnTabs(OwnTabsAction action, std::set<std::string> profiles, bool ok, std::string error) {
  own_tabs_queued_ = false;
  if (std::exchange(left_out_closing_, false)) {
    if (ok) left_out_closed_.insert(profiles.begin(), profiles.end());
  } else if (ok) {
    if (action == OwnTabsAction::kForget) own_forget_done_ = true;
    else own_close_done_.insert(profiles.begin(), profiles.end());
  }
  Qa(base::DictValue().Set("event", "own-tabs").Set("action", action == OwnTabsAction::kForget ? "forget" : "close").Set("profiles", static_cast<int>(profiles.size())).Set("error", error));
  FinishRecordOp();
}

// A Profile that was deleted is covered with nothing in it: the Hub moves it, and all it held, to the Trash. So is each one on the host's list until PurgeNow has purged it (GoneProfiles
// knows only the Profiles that were read, and a marked Profile that is not covered is never trashed, so never purged).
void PhoneSync::AddGoneAndDeleted(crescent::sync::PublishSnapshot* snapshot, const std::map<std::string, std::string>& seen) {
  if (ProfileManager* manager = g_browser_process->profile_manager()) {
    const auto exists = [manager](const std::string& folder) {
      const base::FilePath path = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder));
      return manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path) && !IsProfileDirectoryMarkedForDeletion(path);
    };
    // A Profile whose folder is gone, or whose id changed, is no deletion anyone asked for: the record lets go of it and the Hub keeps it (it is no longer covered with nothing in it, which would trash it).
    for (const std::string& id : GoneProfiles(profile_folders_, seen, exists)) {
      if (!AskedFor(id)) LetGo(id);
    }
  }
  for (const std::string& id : DeletedToCover(CoverableDeletedIds(deleted_), *snapshot)) {
    snapshot->covered.insert(id);  // not one the browser lists: a Profile it lists exists, and the list is walked at the next look
  }
}

crescent::sync::PublishSnapshot PhoneSync::BuildSnapshot(std::map<std::string, std::string>* seen_out, const NodeIds* ids, bool* read_any, bool windowless) {
  std::map<std::string, std::string> seen;
  const std::set<std::string> excluded = ExcludedFolders();
  crescent::sync::PublishSnapshot snapshot = CollectPublishSnapshot(&seen, ids ? ids : &node_ids_, nullptr, &excluded, windowless);
  if (read_any) *read_any = SomethingWasRead(snapshot);  // before the gone and deleted Profiles are covered with nothing in them
  NoteProfilesSeen(seen);
  AddGoneAndDeleted(&snapshot, seen);
  // A Profile whose link is still being made: what was moved into it is told once it is there.
  for (const std::string& folder : crescent::hub_link::HeldByState(hub_link_state_)) {
    auto* manager = g_browser_process->profile_manager();
    Profile* linking = manager ? manager->GetProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder))) : nullptr;
    if (const std::string id = linking ? ProfileSyncIdOf(linking->GetPrefs()) : std::string(); !id.empty()) snapshot.library.insert(id);
  }
  if (seen_out) {
    *seen_out = std::move(seen);
  }
  return snapshot;
}

// Reads the Preferences files of the Profiles that are not loaded, off the UI thread, for what the snapshot lists of them.
void PhoneSync::RefreshWindowless() {
  if (refreshing_windowless_) {
    return;
  }
  refreshing_windowless_ = true;
  RefreshWindowlessProfiles(base::BindOnce(
      [](base::WeakPtr<PhoneSync> self) {
        if (!self) return;
        self->refreshing_windowless_ = false;
        const bool first = !self->claims_scanned_;
        self->NoteClaims(/*scan_finished=*/true);
        if (first) self->ApplyRound();  // (the first round of a run waits for it)
      },
      weak_factory_.GetWeakPtr()));
}

// Looks at who claims each Hub Profile id and shows the other computers' rows again when that changed, or when this is the first scan of all Profile folders to finish (until then none are shown).
void PhoneSync::NoteClaims(bool scan_finished) {
  ProfileClaims claims = ProfileIdClaims();
  const bool scanned = claims_scanned_ || scan_finished;
  const bool known_before = claims_known_;
  const bool known_now = crescent::other_computers::ClaimsKnown(scanned, claims.unknown);
  const bool reproject = crescent::other_computers::ReprojectOnClaims(known_before, known_now, last_claims_, claims.ids);
  claims_scanned_ = scanned;
  claims_known_ = known_now;
  last_claims_ = std::move(claims.ids);
  if (reproject) other_feed_->Project();
}

// The nodes of what is sent and the Profile each belongs to, for telling whose a purged id was.
void PhoneSync::PostSend(crescent::sync::PublishSnapshot snapshot, base::OnceCallback<void(PublishOutcome)> done) {
  if (!ShareStore::Get()->loaded()) {
    // Not known yet whether this computer shares its tabs: a send that took sharing for off would take the tabs off the Hub, and one that took it for on would publish them.
    PublishOutcome unread;
    unread.error = "NOT_READY";
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(done), std::move(unread)));
    return;
  }
  if (!EnsureRemovalLedger() || !ids_checked_) {
    // What the person deleted here is not known yet: a send that took a deleted thing for a lost one would let it go. The gate asks again. (Nor whether the ids are sound: PublishTick.)
    PublishOutcome unread;
    unread.error = "NOT_READY";
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(done), std::move(unread)));
    return;
  }
  SetOpenTabFields(ShareStore::Get()->settings(), &snapshot);
  // What the record may say was sent is on disk first: a pin, Space or folder the record names and the next start lacks reads as removed (publisher.h: PublishSnapshot::pins_kept).
  FlushPinSync();
  CommitProfilePrefs(base::BindOnce(&PhoneSync::SendCommitted, weak_factory_.GetWeakPtr(), claim_gate_.generation(), SpaceMovesBegun(), std::move(snapshot), std::move(done)));
}

void PhoneSync::SendCommitted(uint64_t hub_generation, uint64_t moves_begun, crescent::sync::PublishSnapshot snapshot, base::OnceCallback<void(PublishOutcome)> done, std::set<std::string> unwritten_profiles) {
  // Asked again now that the writes are done: whose a folder is may have changed.
  for (const std::string& folder : cloud::CloudAccount::FoldersNeverSynced(/*host=*/true)) {
    for (const auto& [id, known] : profile_folders_) {
      if (known == folder && std::ranges::any_of(snapshot.nodes, [&](const crescent::sync::PublishNode& node) { return node.id == id; })) unwritten_profiles.insert(id);
    }
  }
  if (!unwritten_profiles.empty()) LOG(WARNING) << "phone sync: " << unwritten_profiles.size() << " Profile(s) are left out (not written, or not this account's); nothing of theirs is sent";
  if (SpaceMoveUnderWay() || SpaceMovesBegun() != moves_begun) {  // (a Space or row move began while the files were written, and may be over: the gate asks again)
    PublishOutcome moving;
    moving.error = "NOT_READY";
    std::move(done).Run(std::move(moving));
    return;
  }
  if (!mass_removal::LeaveOut(&snapshot, unwritten_profiles)) {  // nothing is left to send: it waits, and the gate asks again
    PublishOutcome unwritten;
    unwritten.error = "PREFS_NOT_SAVED";
    std::move(done).Run(std::move(unwritten));
    return;
  }
  if (!unwritten_profiles.empty()) {  // the others are sent now, and the gate asks again for these after its wait
    done = base::BindOnce(
        [](base::OnceCallback<void(PublishOutcome)> done, PublishOutcome outcome) {
          outcome.left_out = true;
          std::move(done).Run(std::move(outcome));
        },
        std::move(done));
  }
  if (!holder_ || !claim_gate_.MaySend(hub_generation)) {  // the Hub this send was for has stopped meanwhile, or was looked into for an account
    PublishOutcome stopped;
    stopped.error = "NOT_RUNNING";
    std::move(done).Run(std::move(stopped));
    return;
  }
  const base::FilePath file = Directory().AppendASCII(kPublishedFile);
  std::map<std::string, std::string> profile_of = ProfilesOfNodes(snapshot);
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](Holder* holder, crescent::sync::PublishSnapshot snapshot, base::FilePath file, std::map<std::string, std::string> profile_of) {
            PublishOutcome outcome;
            outcome.profile_of = std::move(profile_of);
            outcome.sharing = snapshot.open_tabs;
            outcome.tabs = static_cast<size_t>(std::count_if(snapshot.nodes.begin(), snapshot.nodes.end(), [](const crescent::sync::PublishNode& n) { return n.type == "tab"; }));
            if (!holder->service) {
              outcome.error = "NOT_RUNNING";
              return outcome;
            }
            const std::optional<std::string> record = ReadSyncFile(file);  // "" the first time
            if (!record) {
              outcome.error = "RECORD_UNREADABLE";  // sent without it, the browser's state would undo what phones have changed
              return outcome;
            }
            // (What the person deleted here goes at once, of any size: it has a marker. What is merely missing is brought back, and asks nothing.)
            std::string record_text = *record;
            SyncHubService* service = holder->service.get();
            const crescent::sync::HubCall call = [service](const std::string& action, const std::string& args) { return service->Call(action, args); };
            const crescent::sync::PublishResult result = crescent::sync::PublishNow(snapshot, record_text, std::string(), call, nullptr, base::Time::Now().InMillisecondsSinceUnixEpoch());
            if (result.changed && !base::ImportantFileWriter::WriteFileAtomically(file, result.record, "CrescentSyncPublished")) {
              outcome.error = "RECORD_NOT_SAVED";  // the Hub has it, the next run will find it already there and set what stands
            } else {
              outcome.error = result.error;
              outcome.made_with = RecordMarks(result.record);
            }
            outcome.ops = result.ops;
            outcome.spoken_for = snapshot.covered;
            outcome.library_keys = LibraryKeys(snapshot);
            outcome.waiting = result.waiting;
            outcome.skipped = result.skipped;
            outcome.apply_owed = result.apply_owed;
            outcome.purged_profiles = result.purged_profiles;
            outcome.purged_ids = result.purged_ids;
            outcome.carried_out = result.carried_out;
            outcome.carried_out.insert(result.kept.begin(), result.kept.end());
            outcome.marker_refused = result.refused;
            for (const auto& [thing, removal] : snapshot.removals) outcome.markers_open += outcome.carried_out.contains(removal.marker) || result.held_back.contains(removal.marker) ? 0 : 1;
            return outcome;
          },
          holder_.get(), std::move(snapshot), file, std::move(profile_of)),
      std::move(done));
}

void PhoneSync::NoteProfilesSeen(const std::map<std::string, std::string>& seen) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (view_.recovery_kit_saved) mac_sync::MacSync::Get()->NoteHubRead(seen);  // (a Hub nobody has finished setting up is nobody's library yet: it can still be released)
#endif
  bool changed = NoteProfileFolders(&profile_folders_, seen);
  for (const auto& [id, folder] : seen) changed = profiles_present_.insert(id).second || changed;  // a Profile that is read is present
  if (changed) SaveProfileFolders();
}

void PhoneSync::SaveProfileFolders() {
  const std::string text = SerializeKnownProfiles({profile_folders_, profiles_present_});
  runner_->PostTask(FROM_HERE, base::BindOnce(
                                   [](base::FilePath file, std::string text) {
                                     base::CreateDirectory(file.DirName());
                                     base::ImportantFileWriter::WriteFileAtomically(file, text, "CrescentSyncProfiles");
                                   },
                                   Directory().AppendASCII(kProfilesFile), std::move(text)));
}

void PhoneSync::NoteUnsent() {
  std::set<std::string> unsent = UnsentLibraries(library_keys_, sent_library_keys_);
  if (unsent == unsent_profiles_) return;
  unsent_profiles_ = std::move(unsent);
  Notify();
}

void PhoneSync::OnPublished(PublishOutcome outcome) {
  // Ops that were sent may not all have been taken: the next pass says (it has none when they were). The gate counts the passes, so one the Hub keeps refusing is not sent for ever.
  publish_gate_.Done(!outcome.error.empty() || outcome.left_out, outcome.ops, outcome.markers_open > 0);
  if (outcome.error.empty()) {
    const std::set<std::string> held = held_profiles_, sent = sent_profiles_;
    for (const std::string& profile : outcome.spoken_for) {
      sent_profiles_.insert(profile);
      held_profiles_.erase(profile);
      if (const auto key = outcome.library_keys.find(profile); key != outcome.library_keys.end()) sent_library_keys_[profile] = key->second;
    }
    held_profiles_.insert(outcome.waiting.begin(), outcome.waiting.end());
    NoteUnsent();
    if (held != held_profiles_ || sent != sent_profiles_) Notify();  // (what Settings says of each Profile)
  }
  AfterSend(outcome);
  if (outcome.ops > 0 && QaBehaviourOn()) apply_again_ = true;  // (QA only: a look at what the Hub holds after every send that sent something, for the trace)
  if (apply_again_) {
    ApplyRound();
  }
  DrainRecordOps();
}

// What every send leaves to do, whoever made it: the trace, the person's line, an apply round the Hub's contents ask for, new ids for what the Hub has purged, and PurgeNow while a deleted
// Profile is waiting.
void PhoneSync::AfterSend(const PublishOutcome& outcome) {
  NoteRecordWritten(outcome.made_with);
  Qa(base::DictValue()
         .Set("event", "published")
         .Set("ops", static_cast<int>(outcome.ops))
         .Set("skipped", static_cast<int>(outcome.skipped))
         .Set("tabs", static_cast<int>(outcome.tabs))
         .Set("sharing", outcome.sharing)
         .Set("ended", static_cast<int>(outcome.carried_out.size()))
         .Set("undeclared", UndeclaredDropCount())  // (ids that left a list with no marker and no named reason: always 0 when the check is off)
         .Set("error", outcome.error));
  NoteRecordReadable(outcome.error != "RECORD_UNREADABLE");
  for (const auto& [marker, why] : outcome.marker_refused) {
    Qa(base::DictValue().Set("event", "marker-refused").Set("reason", why));
    if (why == "BAD_MARKER") LOG(ERROR) << "phone sync: a deletion marker is not valid (BAD_MARKER): it is kept";
  }
  // What the markers came to (the file first, then the preferences; docs/plans/removals-without-questions.md, 7.2).
  RemovalLedger* ledger = RemovalLedger::Get();
  ledger->Ended(outcome.carried_out);
  if (outcome.apply_owed) {
    apply_again_ = true;  // PublishResult::apply_owed: no event from the Hub will ask for the round
  }
  if (!outcome.purged_profiles.empty() || !outcome.purged_ids.empty()) {
    // An id the Hub has purged can never be used again. A Profile that was purged itself (a restored folder) gets a new id, and so every node made from it; any other node (a pin restored after
    // it was purged, a folder, a Space) gets a new Hub id of its own: its Profile stays live on the Hub with everything else in it and its ids.
    const PurgedReissue reissue = ReissuePurged(outcome.purged_profiles, outcome.purged_ids, outcome.profile_of, &node_ids_, [] { return base::Uuid::GenerateRandomV4().AsLowercaseString(); });
    if (reissue.nodes > 0) {
      SaveNodeIds();
    }
    if (reissue.unplaced > 0) {
      LOG(WARNING) << "phone sync: " << reissue.unplaced << " purged id(s) could not be given a new one; they are not sent";
    }
    RegenerateProfileIds(reissue.profiles);
  }
  if (outcome.error.empty() && !deleted_.empty()) {
    RunRecordOp(base::BindOnce(&PhoneSync::PurgeOp, weak_factory_.GetWeakPtr()));
  }
}

// A purged id is never sent again: the Profile loaded with that `crescent.profile_id` is given a new one, and every Space, folder and pin of it takes its id from the Profile's. (A Profile
// that is not loaded is left until it is: it is not sent meanwhile.)
void PhoneSync::RegenerateProfileIds(const std::set<std::string>& profile_ids) {
  auto* manager = g_browser_process->profile_manager();
  if (!manager || profile_ids.empty()) {
    return;
  }
  for (Profile* profile : manager->GetLoadedProfiles()) {
    PrefService* prefs = profile->GetPrefs();
    if (profile_ids.contains(prefs->GetString(kProfileSyncIdPref))) {
      prefs->SetString(kProfileSyncIdPref, base::Uuid::GenerateRandomV4().AsLowercaseString());
      Qa(base::DictValue().Set("event", "new-profile-id"));
    }
  }
}

void PhoneSync::ApplyRound() {
  if (view_.kind != View::Kind::kOn || !holder_ || !node_ids_loaded_ || !ShareStore::Get()->loaded() || Resting()) {
    return;
  }
  if (!profile_folders_loaded_ || !OwnershipKnown() || !claims_scanned_) {
    apply_again_ = true;  // the folders kept out of it are not known yet, or whose library each holds, or the Profiles that are not loaded have not been read once: the look that finds them read makes the round
    return;
  }
  if (!EnsureRemovalLedger()) {
    apply_again_ = true;  // what the person deleted here is not known yet (removals.json): a round now could bring a deleted thing back
    return;
  }
  if (applying_ || publish_gate_.in_flight() || record_commit_pending_ || record_op_running_ || !space_moves_.empty()) {
    apply_again_ = true;  // after the one under way (or the send, the operation on the record, the Space move)
    return;
  }
  applying_ = true;
  apply_again_ = false;
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](Holder* holder, uint64_t hub_generation, base::FilePath file) {
            ApplyRead read;
            read.hub_generation = hub_generation;
            if (std::optional<std::string> record = ReadSyncFile(file)) {  // "" before the first send
              read.record = std::move(*record);
              read.record_read = true;
            }
            if (holder->service) {
              // This computer's own device id and the active members, from one call of the Hub's status (in process, as the send makes): publishing and the sidebar use the same answer. The rule for who
              // counts is the core's (OtherWritersOfStatus: the active founder and ordinary members, not the Recovery Kit's key, not this computer), the same a joined computer reads by; `read.device`
              // is "" when the status could not be read.
              read.other_members = crescent::sync::OtherWritersOfStatus(holder->service->Call("status", "{}"), &read.device);
              const std::string tree = holder->service->Call("tree", "{}");
              read.tree_read = ErrorOf(tree).empty();
              read.evidence = crescent::sync::RemovalEvidenceOfAnswer(tree);
              // The open tabs of the others are read from the tree already in hand.
              read.hub = crescent::sync::HubNodesOfAnswer(tree, read.device, &read.other_tabs);
              // Which device put each trashed Space there: the notice that tells the person it went from here too names it.
              base::ListValue ids;
              for (const auto& [id, node] : read.hub) {
                if (node.type == "space" && node.parent == "trash" && ids.size() < 200) ids.Append(id);
              }
              if (!ids.empty()) {
                const std::optional<base::DictValue> answer = base::JSONReader::ReadDict(holder->service->Call("placedBy", Json(base::DictValue().Set("ids", std::move(ids)))), base::JSON_PARSE_RFC);
                if (const base::DictValue* by = answer ? answer->FindDict("by") : nullptr) {
                  for (const auto [id, device] : *by) {
                    if (device.is_string()) read.trashed_by[id] = device.GetString();
                  }
                }
              }
            }
            return read;
          },
          holder_.get(), claim_gate_.generation(), Directory().AppendASCII(kPublishedFile)),
      base::BindOnce(&PhoneSync::OnApplyRead, weak_factory_.GetWeakPtr()));
}

void PhoneSync::RescueRound() {
  // Not while a round's record is waiting for the Profiles' files (record_commit_pending_): it would read the record from before that round (the commit asks again when it is written).
  // Nor while the Hub is looked into for an account: nothing may be written to it then (the round after it asks again).
  if (view_.kind != View::Kind::kOn || !holder_ || !mass_removal::RescueMayStart(rescue_running_, record_commit_pending_) || move_hold_ || claim_gate_.resting() || !profile_folders_loaded_ || base::TimeTicks::Now() < rescue_next_) return;
  rescue_next_ = base::TimeTicks::Now() + base::Seconds(mass_removal::kRescueThrottleSeconds);  // (not after every look: the orphans wait a minute anyway)
  // The Profiles this computer holds NOW: loaded, with the id the Hub knows them by, in the folder it was published from. A Profile that was let go of or deleted (profile_folders_ remembers them) is not
  // this computer's to rescue anything for.
  std::vector<mass_removal::LoadedProfile> loaded;
  if (auto* manager = g_browser_process->profile_manager()) {
    for (Profile* profile : manager->GetLoadedProfiles())
      if (profile->IsRegularProfile()) loaded.push_back({profile->GetPrefs()->GetString(kProfileSyncIdPref), profile->GetPath().BaseName().AsUTF8Unsafe()});
  }
  const std::set<std::string> profiles = mass_removal::RescueProfiles(loaded, profile_folders_, ExcludedFolders());
  if (profiles.empty()) return;
  rescue_running_ = true;
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](Holder* holder, base::FilePath file, std::set<std::string> profiles, crescent::sync::RescueState state) {
            RescueRun run;
            run.state = std::move(state);
            if (!holder || !holder->service) {
              run.error = "NOT_RUNNING";  // (told, and tried again)
              return run;
            }
            const std::optional<std::string> record = ReadSyncFile(file);
            if (!record) {
              run.error = "RECORD_UNREADABLE";
              return run;
            }
            SyncHubService* service = holder->service.get();
            return RescueOrphansNow([service](const std::string& action, const std::string& args) { return service->Call(action, args); }, *record, profiles, std::move(run.state));
          },
          holder_.get(), Directory().AppendASCII(kPublishedFile), std::move(profiles), rescue_state_),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, RescueRun run) {
            if (!self) return;
            self->rescue_running_ = false;
            self->rescue_state_ = std::move(run.state);
            if (run.commands > 0) self->Qa(base::DictValue().Set("event", "orphans-moved").Set("count", static_cast<int>(run.commands)));
            if (!run.error.empty()) self->Qa(base::DictValue().Set("event", "orphans-refused").Set("error", run.error));
            if (run.commands > 0) self->apply_again_ = true;  // what moved is the browser's to take
            if (const int again = mass_removal::RescueAgainInSeconds(run.commands, run.waiting, !run.error.empty())) {  // (a refusal or a sync that did not go through is tried again: nothing else would ask)
              // The rescue asks for itself, at the later of the wanted time and the throttle (the apply round it follows would not run it before the throttle has passed).
              base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce([](base::WeakPtr<PhoneSync> self) {
                if (self) self->RescueRound();
              }, self), base::Seconds(mass_removal::RescueDelaySeconds(again)));
            }
          },
          weak_factory_.GetWeakPtr()));
}

// The plan is made here, on the UI thread, from what the browser has at this moment: nothing can change between reading the browser and changing it.
void PhoneSync::OnApplyRead(ApplyRead read) {
  applying_ = false;
  base::ScopedClosureRunner rescue(base::BindOnce([](base::WeakPtr<PhoneSync> self) { if (self) self->RescueRound(); }, weak_factory_.GetWeakPtr()));  // (whichever way this round ends)
  // What waited for this round (an operation on the record, a send) goes on when the record's write below has been handed to the sequence, whatever way this ends.
  base::ScopedClosureRunner drain(base::BindOnce([](base::WeakPtr<PhoneSync> self) {
    if (self) base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PhoneSync::DrainRecordOps, self));
  }, weak_factory_.GetWeakPtr()));
  if (view_.kind != View::Kind::kOn || !holder_) {
    return;
  }
  if (claim_gate_.resting()) {
    apply_again_ = true;  // (nothing of it is written while the Hub is looked into)
    return;
  }
  // The sidebar's "On your other computers" shows what the Hub's tree says the other devices have open, whatever this round does to the browser (crescent/other_computers_policy.h). The
  // membership of EVERY completed read of this Hub is applied, whether or not the tree can be applied below (the tree could not be read, or a Space is being moved): a membership that could not
  // be read hides the rows. The rows are kept as read; they are projected through node_ids_ when this round ends, AFTER it has adopted the Hub's Spaces (a Space made now is mapped by then).
  const crescent::other_computers::FeedUpdate feed_update =
      crescent::other_computers::FeedUpdateOf(read.hub_generation == claim_gate_.generation(), read.tree_read, space_moves_.empty());
  base::ScopedClosureRunner project_other_computers;
  switch (feed_update) {
    case crescent::other_computers::FeedUpdate::kNothing:
      apply_again_ = true;  // a read of a Hub that has been replaced: nothing of it is shown or applied, and a round of the one that is open comes again
      return;
    case crescent::other_computers::FeedUpdate::kMembersOnly:
      other_feed_->SetMembers(std::move(read.other_members));
      break;
    case crescent::other_computers::FeedUpdate::kRowsAndMembers:
      if (device_labels_loaded_) {  // Settings lists a computer by the name it has now (the next look at the members shows it)
        std::map<std::string, std::string> said;
        for (const crescent::sync::OtherSpaceTabs& space : read.other_tabs) {
          for (const crescent::sync::OtherDevice& one : space.devices) said[one.device] = one.name;
        }
        if (TakeNewNames(&device_labels_, said)) SaveDeviceLabels();
      }
      other_feed_->Read(std::move(read.other_tabs), std::move(read.other_members));
      project_other_computers = base::ScopedClosureRunner(base::BindOnce(&crescent::OtherComputersFeed::Project, base::Unretained(other_feed_.get())));
      break;
  }
  // A Space that is being moved is in two registries: no snapshot is taken now, and the round comes again.
  if (!space_moves_.empty()) {
    apply_again_ = true;
    return;
  }
  // Against a record that cannot be read nothing is brought in, and nothing is written over it: the round waits (PublishTick) and nothing is sent meanwhile.
  if (!read.record_read || !crescent::sync::Published::Readable(read.record)) {
    apply_again_ = true;
    NoteRecordReadable(false);
    return;
  }
  NoteRecordReadable(true);
  if (!read.tree_read) {
    return;  // the next look asks again, for the Profiles that are owed a round
  }
  // For the damage tests (QA only): what the Hub has, counted, and how many of its live nodes are somewhere else than at the last look. Nothing of it is a name or an address.
  if (QaBehaviourOn()) {
    int spaces = 0, folders = 0, pins = 0, trashed = 0, duplicates = 0, moved = 0;
    std::set<std::string> seen_spaces;
    std::map<std::string, std::string> places;
    for (const auto& [id, node] : read.hub) {
      if (node.type != "space" && node.type != "folder" && node.type != "pin") continue;
      if (node.parent == "trash") {
        ++trashed;
        continue;
      }
      ++(node.type == "space" ? spaces : node.type == "folder" ? folders : pins);
      if (node.type == "space" && !seen_spaces.insert(node.parent + node.meta).second) ++duplicates;
      places[id] = node.parent;
    }
    for (const auto& [id, parent] : places) {
      const auto before = qa_places_.find(id);
      if (before != qa_places_.end() && before->second != parent) ++moved;
    }
    qa_places_ = std::move(places);
    Qa(base::DictValue().Set("event", "hub-look").Set("hubSpaces", spaces).Set("hubFolders", folders).Set("hubPins", pins).Set("hubTrashed", trashed).Set("hubDuplicateSpaces", duplicates).Set("hubMoved", moved));
  }
  // A Profile that lost its Spaces has a stand-in Home: it becomes the first Space the Hub has for the Profile, before anything is planned or sent, as on a joined computer (BindStandIns). The ids, then the record, are
  // saved and the round comes again, with nothing changed in the browser and nothing sent.
  {
    std::vector<StandInProfile> profiles;
    const std::set<std::string> kept_out = ExcludedFolders();
    for (const auto& [id, folder] : profile_folders_) {
      if (!kept_out.contains(folder)) profiles.push_back({folder, id});
    }
    std::string bound_record = read.record;
    if (BindStandIns(profiles, node_ids_, read.hub, bound_record, [this](base::DictValue event) { Qa(std::move(event)); })) {
      SaveNodeIds();
      runner_->PostTask(FROM_HERE, base::BindOnce(
                                       [](base::FilePath file, std::string text) {
                                         if (!base::ImportantFileWriter::WriteFileAtomically(file, text, "CrescentSyncPublished")) LOG(WARNING) << "phone sync: the record could not be kept; the next round binds again";
                                       },
                                       Directory().AppendASCII(kPublishedFile), std::move(bound_record)));
      apply_again_ = true;
      publish_gate_.Invalidate();
      return;
    }
  }
  open_tab_saved_ = crescent::sync::OpenTabSavedRows(crescent::sync::Published::Parse(read.record), read.hub, read.device);  // (the tree was read: this is what the Hub shows now)
  const std::set<std::string> excluded = ExcludedFolders();
  crescent::sync::PublishSnapshot snapshot = CollectPublishSnapshot(nullptr, &node_ids_, nullptr, &excluded);
  SetOpenTabFields(ShareStore::Get()->settings(), &snapshot);  // (with the open tabs in it, the plan knows which of this computer's pages another computer holds as an open tab: ApplyOptions::device)
  apply_coverage_.Done(snapshot.covered);
  // Things the record says this computer has on the Hub, which the browser has under other ids (ids.json lost, or a day old): matched with the browser's own, the ids saved, nothing sent meanwhile. Over
  // everything that can be read, with a window or not: the Profiles that are not loaded have been read by then.
  if (ids_file_missing_ && !node_ids_.lost()) {
    // No ids and no record of anything, and the Hub has Profiles of this browser: both were lost.
    for (const crescent::sync::PublishNode& node : snapshot.nodes) {
      const auto there = node.type == "profile" ? read.hub.find(node.id) : read.hub.end();
      if (there == read.hub.end() || there->second.parent != "root") continue;
      node_ids_.set_lost(true);
      Qa(base::DictValue().Set("event", "ids-lost").Set("reason", "with the record"));
      break;
    }
  }
  {
    // (Every Profile of this browser, also one that profiles.json does not name: that file may be lost with the ids.)
    std::set<std::string> speaks_for;
    for (const auto& [id, folder] : profile_folders_) speaks_for.insert(id);
    for (const crescent::sync::PublishNode& node : snapshot.nodes) if (node.type == "profile") speaks_for.insert(node.id);
    const bool restored = node_ids_.lost() && RestoreSpaceBindings(node_ids_, read.hub);  // (a Space's own record names the Hub's Space it was bound to)
    const bool everything = node_ids_.lost() || !node_ids_.unrecovered().empty() || !ids_checked_;
    const crescent::sync::PublishSnapshot all = everything ? LookPublishSnapshot(nullptr, &node_ids_, nullptr, &excluded, /*windowless=*/true) : crescent::sync::PublishSnapshot();
    ids_checked_ = true;
    if (RecoverIdsByProfile(everything ? all : snapshot, snapshot.covered, everything ? speaks_for : snapshot.covered, node_ids_, read.hub, read.record, UnboundMarkedThings(), [this](base::DictValue event) { Qa(std::move(event)); }) || restored) {
      node_ids_.set_lost(false);
      SaveNodeIds();
      apply_again_ = true;
      publish_gate_.Invalidate();
      return;
    }
    node_ids_.set_lost(false);
    if (ids_file_missing_) SaveNodeIds();
  }
  // With no window open the browser read none of its Profiles (`covered` is empty, which the plan reads as "every Profile it lists"): no round is made. A page made in a Profile with no window
  // has nowhere to show, and a Profile that is owed a round is not reached by one that read nothing (the core keeps it owed). The window that opens covers a Profile that was not covered before
  // and the next look makes the round (ApplyCoverage::Due), so nothing is asked for again here.
  if (!ApplyRoundMayRun(snapshot)) {
    apply_again_ = false;
    Qa(base::DictValue().Set("event", "apply-skipped").Set("reason", "no-window"));
    return;
  }
  // A Space another device deleted goes from here too (Delete Space: its pages are in the Archive of the Profile's main Space), and a removal of most of a Profile waits for the person (mass_removal_policy.h).
  crescent::sync::ApplyOptions options;
  options.spaces_follow_trash = true;
  options.profile_names = true;  // a rename of a Profile on a joined Mac or a phone reaches this Mac's own name for it (docs/design/mac-to-mac-sync.md section 5); this Mac's own renames have always been sent
  options.hold_mass_removals = true;
  options.device = read.device;  // a pin another computer unpinned is unpinned here too, and stays open (owner decision 2026-12-09)
  options.last_space_follows_trash = true;  // a Profile's last Space deleted on another computer is deleted here too (Delete Space, the pages in the Archive)
  options.evidence = read.evidence;  // a node is removed here only on evidence in the confirmed state; one that is merely absent is kept and sent again (7.7)
  options.confirmed_removals = answers_.apply_remove;
  options.keep_profiles = answers_.apply_keep;
  const crescent::sync::ApplyPlan plan = crescent::sync::PlanApply(snapshot, crescent::sync::Published::Parse(read.record), read.hub, options);
  {
    std::vector<mass_removal::Held> fresh;
    for (const auto& held : plan.held) fresh.push_back(mass_removal::HeldApply(snapshot, held));
    if (fresh != view_.held) {
      view_.held = std::move(fresh);
      Notify();
    }
    if (plan.error.empty()) mass_removal::UseApplyAnswers(&answers_, plan.reached);  // the answers were used by this round
  }
  {
    // What the plan could not place (a page under a Space this Mac does not have): said in Settings, never silent.
    std::vector<crescent::mac_sync::SkippedThing> skipped;
    for (const crescent::sync::ApplySkip& skip : plan.skipped) {
      const auto node = read.hub.find(skip.id);
      if (node == read.hub.end()) continue;
      std::string at = skip.id, profile;
      for (size_t step = 0; step <= read.hub.size() + 2 && profile.empty(); ++step) {
        const auto here = read.hub.find(at);
        if (here == read.hub.end()) break;
        if (here->second.type == "profile") { profile = here->second.parent == "root" ? at : std::string(); break; }
        at = here->second.parent;
        for (const char* prefix : {"fav:", "today:", "archive:"}) {
          const std::string p(prefix);
          if (at.compare(0, p.size(), p) == 0) at = at.substr(p.size());
        }
      }
      if (!profile.empty()) skipped.push_back({profile, node->second.type, skip.reason});
    }
    std::vector<std::string> lines;
    for (const auto& [profile, count] : crescent::mac_sync::UpdateUnplaced(&unplaced_rounds_, crescent::mac_sync::CountUnplaced(skipped))) {
      lines.push_back(crescent::mac_sync::UnplacedText(mass_removal::NameIn(snapshot, profile), count, kOtherDevices));
    }
    if (lines != view_.unplaced) {
      view_.unplaced = std::move(lines);
      Notify();
    }
  }
  const uint64_t ids_before = node_ids_.revision();
  size_t refused = 0;
  mass_removal::ArchivedSpaces archived;  // (where the pages of the Spaces that go are put)
  const std::vector<bool> done = ApplyToBrowser(plan, snapshot, &node_ids_, &excluded, &refused, &archived, static_cast<size_t>(-1), removals::Why::kApplied);
  if (node_ids_.revision() != ids_before) {
    SaveNodeIds();  // before the record: a record that names a phone's node is never kept without the browser's id for it
  }
  // What the browser made of the changes is read now, in the task that made them, so that nothing the person does comes between: read any later, a change of theirs to the same
  // thing would be taken for the browser's form of the phone's and never sent (apply.h). The pin sync and the Profiles' kept pins, which follow a moment later, run first.
  if (plan.publish_owed) {
    send_owed_ = true;  // the record now says what the publisher has to answer: sent now, whatever the gate says (the snapshot may be unchanged)
  }
  const bool changed_browser = std::find(done.begin(), done.end(), true) != done.end();
  if (changed_browser) {
    FlushPinSync();
    publish_gate_.Invalidate();  // what the browser is later changed back to is not "the snapshot that was sent": the Hub changed it
  }
  // A Space that went because another device deleted it: the person is told, and where its pages are.
  {
    std::vector<std::string> gone, gone_by, ids;
    for (size_t i = 0; i < plan.actions.size() && i < done.size(); ++i) {
      if (!done[i] || !mass_removal::SpacesGone::IsSpaceRemoval(plan.actions[i])) continue;
      for (const crescent::sync::PublishNode& node : snapshot.nodes) {
        if (node.id != plan.actions[i].id) continue;
        gone.push_back(node.name);
        ids.push_back(node.id);
        const auto by = read.trashed_by.find(node.id);
        gone_by.push_back(by == read.trashed_by.end() ? std::string() : by->second);
      }
    }
    // Their pages are in the Archive of the Profile's main Space (owner decision 2026-12-06).
    std::vector<std::string> archive_of;
    for (const std::string& id : ids) archive_of.push_back(archived[id].name);
    if (!gone.empty()) SetNotice(base::UTF8ToUTF16(mass_removal::SpacesRemovedText(gone, WhoRemoved(gone_by, device_labels_), archive_of)));
  }
  const std::string record = crescent::sync::RecordTextAfterApply(plan, read.record, done, changed_browser ? CollectPublishSnapshot(nullptr, &node_ids_, nullptr, &excluded) : snapshot);
  if (record != read.record) {
    const bool commit_first = changed_browser || prefs_unverified_ || !plan.settled.empty();  // (an earlier round's write may have failed and this one find nothing to make)
    // The order of writes is ids, the Profiles' own files, and last the record. The record says "the browser has this", so it must never reach the disk ahead of what it describes: Chromium keeps
    // preferences in memory and writes them every ten seconds or so, and a crash in between would leave a record that names pages the Profile's files lack, which the next send reads as the
    // person having deleted them and trashes on every device. When the browser was changed here, the Profiles are committed first and the record is written when they are.
    const uint64_t generation = ++commit_generation_;
    auto write = base::BindOnce(
        [](base::WeakPtr<PhoneSync> self, uint64_t generation, uint64_t read_from, base::FilePath file, std::string text, std::set<std::string> unwritten) {
          if (!self || self->commit_generation_ != generation) {
            return;  // (the watchdog let go of this commit: a record written now would go over what was written since)
          }
          // The vault this record was planned from may have been looked into for an account, or set aside and a new one made, while the Profiles were being written: a record of
          // the old one in the new one would say its Profiles were sent already, and they never would be.
          const hub_claim::Record judged = hub_claim::JudgeRecordWrite(self->claim_gate_, read_from, unwritten.empty());
          if (judged == hub_claim::Record::kOtherHub) {
            self->prefs_unverified_ = !unwritten.empty();
            ++self->commit_generation_;
            self->record_commit_pending_ = false;
            self->apply_again_ = true;
            self->DrainRecordOps();
            return;
          }
          if (judged == hub_claim::Record::kNotOnDisk) {
            // The record must not name what the Profiles' files lack. The hold is let go of without it: the next round plans the same actions and finds them made.
            LOG(WARNING) << "phone sync: what a phone changed could not be written; the record stays as it was";
            self->prefs_unverified_ = true;
            ++self->commit_generation_;
            self->record_commit_pending_ = false;
            self->DrainRecordOps();
            return;
          }
          self->prefs_unverified_ = false;
          self->runner_->PostTaskAndReplyWithResult(FROM_HERE,
                                                    base::BindOnce(
                                                        [](base::FilePath file, std::string text) {
                                                          if (base::ImportantFileWriter::WriteFileAtomically(file, text, "CrescentSyncPublished")) return RecordMarks(text);
                                                          LOG(WARNING) << "phone sync: the record could not be kept; the next send repeats what is already there";
                                                          return std::map<std::string, std::string>();
                                                        },
                                                        std::move(file), std::move(text)),
                                                    base::BindOnce(&NoteRecordWritten));
          if (self->record_commit_pending_) {
            ++self->commit_generation_;  // (the watchdog of this commit has nothing left to do)
            self->record_commit_pending_ = false;
            base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PhoneSync::DrainRecordOps, self));
            base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PhoneSync::RescueRound, self));  // (the record is written: the orphans are looked for against it)
            if (self->apply_again_) base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PhoneSync::ApplyRound, self));
          }
        },
        weak_factory_.GetWeakPtr(), generation, claim_gate_.generation(), Directory().AppendASCII(kPublishedFile), record);
    if (commit_first) {
      record_commit_pending_ = true;  // nothing reads or writes the record, or plans another round, until it is written
      // If a Profile's commit never answers (it went away meanwhile) the hold is let go of after 20 s, without the record: the next round plans the same actions and finds them made.
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce([](base::WeakPtr<PhoneSync> self, uint64_t generation) {
        if (self && self->record_commit_pending_ && self->commit_generation_ == generation) {
          ++self->commit_generation_;  // the commit's late answer is then dropped
          self->record_commit_pending_ = false;
          self->DrainRecordOps();
          self->RescueRound();
          if (self->apply_again_) self->ApplyRound();
        }
      }, weak_factory_.GetWeakPtr(), generation), base::Seconds(20));
      CommitProfilePrefs(std::move(write));
    } else {
      std::move(write).Run(/*unwritten=*/{});  // nothing of the browser's changed
    }
  }
  if (!plan.actions.empty() || !plan.error.empty() || record != read.record) {
    const int made = static_cast<int>(std::count(done.begin(), done.end(), true));
    Qa(base::DictValue()
           .Set("event", "applied")
           .Set("actions", static_cast<int>(plan.actions.size()))
           .Set("made", made)
           .Set("refused", static_cast<int>(refused))
           .Set("reached", static_cast<int>(plan.reached.size()))
           .Set("skipped", static_cast<int>(plan.skipped.size()))
           .Set("recordChanged", record != read.record)
           .Set("unpinned", static_cast<int>(std::count_if(plan.actions.begin(), plan.actions.end(), [](const crescent::sync::ApplyAction& action) { return action.kind == crescent::sync::ApplyAction::Kind::kUnpin; })))
           .Set("error", plan.error));
  }
  // The Hub computer's own apply path: what the Hub's journal brought is in the browser now, a settings-only round included, so site icon records the vault holds are given to pages that have none
  // and icons this computer has that the vault lacks are written (crescent/site_icon_sync.h).
  crescent::SiteIconSyncRoundApplied();
  crescent::LookSyncRoundApplied();
  crescent::ArchiveElsewhereRoundApplied();
  // A Space another computer deleted that is still here (refused: a page the Archive cannot hold, no Archive, no other Profile to take the window; or the window is moving): a Profile's last one is tried once in
  // five minutes (space_delete_policy.h), and nothing else asks for another round, so one is scheduled for when the wait is over. Closing the page that held it back lets the deletion finish on that round.
  if (!last_space_retry_scheduled_) {
    for (size_t i = 0; i < plan.actions.size() && i < done.size(); ++i) {
      const crescent::sync::ApplyAction& action = plan.actions[i];
      if (!crescent::SyncDeletionWaits(action.kind == crescent::sync::ApplyAction::Kind::kRemove && action.type == "space", action.kind == crescent::sync::ApplyAction::Kind::kRemoveEmpty, done[i])) continue;
      last_space_retry_scheduled_ = true;
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce([](base::WeakPtr<PhoneSync> self) {
        if (!self) return;
        self->last_space_retry_scheduled_ = false;
        self->ApplyRound();
      }, weak_factory_.GetWeakPtr()), base::Milliseconds(crescent::kSyncDeletionRetryMs + 1000));
      break;
    }
  }
  if (apply_again_ && !record_commit_pending_) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PhoneSync::ApplyRound, weak_factory_.GetWeakPtr()));
  }
}

// Every loaded Profile's preferences are written (the browser keeps them in memory and writes them now and then); `then` gets the Profiles (their node ids) whose files do not hold what sync
// reads of them.
void PhoneSync::CommitProfilePrefs(base::OnceCallback<void(std::set<std::string>)> then) {
  std::vector<StoredPrefs> stores;
  std::map<base::FilePath, std::string> profile_of;
  if (ProfileManager* manager = g_browser_process->profile_manager()) {
    for (Profile* profile : manager->GetLoadedProfiles()) {
      if (!profile->IsRegularProfile()) continue;
      stores.push_back({profile->GetPrefs(), profile->GetPath().Append(chrome::kPreferencesFilename)});
      profile_of[stores.back().file] = ProfileSyncIdOf(profile->GetPrefs());
    }
  }
  if (stores.empty()) {
    std::move(then).Run({});
    return;
  }
  CommitAndCheckOnDisk(stores, {kWorkspaceRegistryPref, kSidebarFoldersPref, kImportedLibraryPref, kKeptPinsPref, kRemovedPinsPref, kRemovalMarkersPref, kProfileTrashedSpacePref, kProfileSpacesRemovedPref, kProfileSyncIdPref}, base::BindOnce(
      [](std::map<base::FilePath, std::string> profile_of, base::OnceCallback<void(std::set<std::string>)> then, std::set<base::FilePath> missing) {
        std::set<std::string> profiles;
        for (const base::FilePath& file : missing) {
          if (const std::string& id = profile_of[file]; !id.empty()) profiles.insert(id);  // (a Profile whose id is not settled yet has nothing sync reads)
        }
        std::move(then).Run(std::move(profiles));
      },
      std::move(profile_of), std::move(then)));
}

void PhoneSync::SaveNodeIds() {
  ++ids_writes_;
  ids_file_missing_ = false;
  runner_->PostTask(FROM_HERE, base::BindOnce(
                                   [](base::FilePath file, std::string text) {
                                     if (!WriteIdsFile(file, text)) {
                                       LOG(WARNING) << "phone sync: the ids of what a phone made could not be kept";
                                     }
                                   },
                                   Directory().AppendASCII(kIdsFile), node_ids_.Serialize()));
}

// ---------------------------------------------------------------- the record's operations --
// Everything that reads or writes published.json is done on the sequence, but an apply round reads on it, plans on the UI thread and writes later: another reader in between would write a
// stale record over it, and a stale write brings deleted text back. So a send, an apply round, ForgetDeletedProfile, UnmarkDeletedProfile and PurgeNow never overlap, and none runs while a Space
// is being moved (it is in two Profiles' registries for a moment, and no snapshot may be taken then).

bool PhoneSync::RecordWorkBesidesLink() const {
  return publish_gate_.in_flight() || applying_ || record_commit_pending_ || record_op_running_ || !space_moves_.empty();
}

// A link step in hand counts as busy: an apply round or a record operation that began between its look and its write would read what the step is about to change. The step's own seed asks
// RecordWorkBesidesLink, and its write is read and made in one task on the sequence, so it never works from text that a round or an operation has since replaced.
bool PhoneSync::RecordBusy() const {
  return RecordWorkBesidesLink() || link_running_;
}

void PhoneSync::RunRecordOp(base::OnceClosure op) {
  record_ops_.push_back(std::move(op));
  DrainRecordOps();
}

void PhoneSync::DrainRecordOps() {
  if (draining_) {
    return;
  }
  draining_ = true;
  while (!claim_gate_.resting() && !record_ops_.empty() && !RecordBusy()) {
    base::OnceClosure op = std::move(record_ops_.front());
    record_ops_.pop_front();
    record_op_running_ = true;
    std::move(op).Run();  // ends with FinishRecordOp, at once or later
  }
  draining_ = false;
}

void PhoneSync::FinishRecordOp() {
  record_op_running_ = false;
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<PhoneSync> self) {
                       if (!self) return;
                       self->DrainRecordOps();
                       if (self->apply_again_ && !self->RecordBusy() && !self->applying_) self->ApplyRound();
                     },
                     weak_factory_.GetWeakPtr()));
}

void PhoneSync::CopyPairingCode() {
  if (view_.pairing_url.empty()) return;
  code_copy_.Write(base::UTF8ToUTF16(view_.pairing_url));
  copied_code_ = view_.pairing_url;
  Tell(u"Code copied. Paste it on the other PC.");
}

void PhoneSync::RemoveEndedCode() {
  if (copied_code_.empty() || view_.pairing_url == copied_code_) return;
  if (code_copy_.Remove()) copied_code_.clear();  // (a clipboard another program has just then is asked for again at the next look)
}

void PhoneSync::Tell(const std::u16string& message) {
  view_.message = message;
  Notify();
}

void PhoneSync::SetNotice(const std::u16string& notice) {
  view_.notice = notice;
  Notify();
}

void PhoneSync::DismissNotice() {
  if (view_.notice.empty()) {
    return;
  }
  view_.notice.clear();
  Notify();
}

void PhoneSync::AnswerHeld(mass_removal::Held shown, bool remove) {  // (by value: it may be one of view_.held)
  mass_removal::Answer(&answers_, shown, remove);
  view_.held.erase(std::remove_if(view_.held.begin(), view_.held.end(), [&](const mass_removal::Held& held) { return held.profile == shown.profile; }), view_.held.end());
  apply_again_ = true;
  ApplyRound();
  Notify();
}

uint64_t PhoneSync::BeginSpaceMove() {
  const uint64_t token = ++last_move_token_;
  space_moves_[token] = base::TimeTicks::Now();
  if (!space_move_expiry_.IsRunning()) {
    space_move_expiry_.Start(FROM_HERE, base::Seconds(5), base::BindRepeating(&PhoneSync::ExpireMoveHolds, base::Unretained(this)));
  }
  return token;
}

void PhoneSync::EndSpaceMove(uint64_t token) {
  if (space_moves_.erase(token) == 0) {
    return;
  }
  if (space_moves_.empty()) {
    space_move_expiry_.Stop();
    if (space_moves_ended_) space_moves_ended_.Run();
    DrainRecordOps();
    if (apply_again_ && !RecordBusy()) {
      ApplyRound();
    }
  }
}

// A token that no one gave back (the move was lost without a word) is let go after kMoveHoldLimit (profile_delete_policy.h), for that move alone.
void PhoneSync::ExpireMoveHolds() {
  std::erase_if(move_claims_, [](const std::shared_ptr<MoveClaim>& claim) { return claim->given_up(); });
  // The ids of one are being written (a slow disk): sync waits for that, or it would look at the browser with the Space in both Profiles and the ids on their way.
  if (std::ranges::any_of(move_claims_, [](const std::shared_ptr<MoveClaim>& claim) { return claim->begun(); })) return;
  const base::TimeTicks now = base::TimeTicks::Now();
  std::vector<uint64_t> expired;
  for (const auto& [token, since] : space_moves_) {
    if (now - since >= kMoveHoldLimit) expired.push_back(token);
  }
  for (uint64_t token : expired) {
    LOG(WARNING) << "phone sync: a Space move did not report; its hold is let go";
    EndSpaceMove(token);
  }
}

// ---------------------------------------------------------------- Spaces moved --

void PhoneSync::InTheRoleOfTheIds(base::OnceClosure hub, base::OnceClosure joined) {
  if (view_.kind == View::Kind::kOn) return std::move(hub).Run();  // (only a running Hub says so by itself: a computer that joined one shows the error CLIENT_DIRECTORY here from its start on)
  runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&crescent::DesktopSyncJoin::BlocksHosting),
                                      base::BindOnce([](base::OnceClosure hub, base::OnceClosure joined, bool is_joined) { std::move(is_joined ? joined : hub).Run(); }, std::move(hub), std::move(joined)));
}

void PhoneSync::NoteMovedSpace(MovedSpace moved, base::OnceCallback<void(IdsTransfer)> done, std::shared_ptr<MoveClaim> claim) {
  if (!done) done = base::DoNothing();
  if (claim) {
    move_claims_.push_back(claim);
    done = base::BindOnce(
        [](base::WeakPtr<PhoneSync> self, std::shared_ptr<MoveClaim> claim, base::OnceCallback<void(IdsTransfer)> done, IdsTransfer result) {
          if (self && std::erase(self->move_claims_, claim) > 0 && claim->begun()) {
            for (auto& [token, since] : self->space_moves_) since = base::TimeTicks::Now();  // (however long that took, the rest of the move has its time)
          }
          std::move(done).Run(result);
        },
        weak_factory_.GetWeakPtr(), claim, std::move(done));
  }
  auto [here, there] = base::SplitOnceCallback(std::move(done));
  InTheRoleOfTheIds(base::BindOnce(
                        [](base::WeakPtr<PhoneSync> self, MovedSpace moved, base::OnceCallback<void(IdsTransfer)> done, std::shared_ptr<MoveClaim> claim) {
                          if (!self) return;
                          self->pending_moves_.push_back({std::move(moved), std::move(done), std::move(claim)});
                          self->ApplyMovedSpaces();
                        },
                        weak_factory_.GetWeakPtr(), moved, std::move(here), claim),
                    base::BindOnce([](MovedSpace moved, base::OnceCallback<void(IdsTransfer)> done, std::shared_ptr<MoveClaim> claim) { mac_sync::MacSync::Get()->NoteMovedSpace(std::move(moved), std::move(done), std::move(claim)); }, moved, std::move(there), claim));
}

void PhoneSync::ResolveMovedSpace(MovedSpace moved, base::OnceCallback<void(MovedSpace)> then) {
  auto [here, there] = base::SplitOnceCallback(std::move(then));
  InTheRoleOfTheIds(base::BindOnce(&PhoneSync::ResolveInHubIds, weak_factory_.GetWeakPtr(), moved, std::move(here)),
                    base::BindOnce([](MovedSpace moved, base::OnceCallback<void(MovedSpace)> then) { mac_sync::MacSync::Get()->ResolveMovedSpace(std::move(moved), std::move(then)); }, moved, std::move(there)));
}

void PhoneSync::ResolveInHubIds(MovedSpace moved, base::OnceCallback<void(MovedSpace)> then) {
  if (node_ids_loaded_) {
    if (!node_ids_.lost()) ResolveMovedHubs(&moved, node_ids_);  // (ids being made again say nothing yet: the transfer looks at them when they are there)
    std::move(then).Run(std::move(moved));
    return;
  }
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](base::FilePath dir, MovedSpace moved) {
            ResolveMovedHubsIn(dir.AppendASCII(kIdsFile), dir.AppendASCII(kPublishedFile), &moved);
            return moved;
          },
          Directory(), std::move(moved)),
      std::move(then));
}

namespace {
// How the ids file, read back, answers for the moves: the answer a move's entry waits for before it is cleared.
IdsTransfer SavedMoves(const base::FilePath& file, const std::vector<MovedSpace>& moves) { return IdsFileHolds(file, moves) ? IdsTransfer::kSaved : IdsTransfer::kNotSaved; }
// The moves put into the ids file while phone sync is off. Ids that no copy gives, or that are lost, are left as they are; the move goes on without them (profile_delete_policy.h: AfterIdsTransfer), since phone
// sync may never be on again to make them.
IdsTransfer SaveMovesInFile(const base::FilePath& dir, std::vector<MovedSpace> asked, std::vector<std::shared_ptr<MoveClaim>> claims) {
  std::vector<MovedSpace> moves;
  for (size_t i = 0; i < asked.size(); ++i) {
    if (!claims[i] || claims[i]->begun() || claims[i]->Begin()) moves.push_back(std::move(asked[i]));  // (one given up while this waited is not written: who gave it up has its answer)
  }
  if (moves.empty()) return IdsTransfer::kNoAnswer;
  switch (KeepMovedSpacesIn(dir.AppendASCII(kIdsFile), dir.AppendASCII(kPublishedFile), moves)) {
    case KeptMoves::kKept: return IdsTransfer::kSaved;
    case KeptMoves::kNotKept: return IdsTransfer::kNotSaved;
    case KeptMoves::kLost:
    case KeptMoves::kUnreadable: return IdsTransfer::kUnreadable;
  }
}
void RunAll(std::vector<base::OnceCallback<void(IdsTransfer)>> dones, IdsTransfer result) {
  for (base::OnceCallback<void(IdsTransfer)>& done : dones) {
    if (done) std::move(done).Run(result);
  }
}
}  // namespace

void PhoneSync::ApplyMovedSpaces(bool ids_unreadable) {
  if (pending_moves_.empty()) {
    return;
  }
  if (ids_unreadable) {
    // Those who wait are told, and go on without the ids. The moves stay queued: a later read that works binds them.
    std::vector<base::OnceCallback<void(IdsTransfer)>> dones;
    for (PendingMove& pending : pending_moves_) dones.push_back(std::move(pending.done));
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&RunAll, std::move(dones), IdsTransfer::kUnreadable));
    return;
  }
  if (node_ids_loaded_ && node_ids_.lost()) {
    // The ids are being made again from what the browser and the Hub have (RecoverLostIds): a move put into them now would be taken for what they were. Its entry stays, and the next start finishes it.
    std::vector<base::OnceCallback<void(IdsTransfer)>> dones;
    for (PendingMove& pending : pending_moves_) dones.push_back(std::move(pending.done));
    pending_moves_.clear();
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&RunAll, std::move(dones), IdsTransfer::kNoAnswer));
    return;
  }
  std::erase_if(pending_moves_, [](const PendingMove& pending) { return pending.claim && pending.claim->given_up(); });
  if (node_ids_loaded_) {
    if (writing_moves_ || pending_moves_.empty()) return;
    // Claimed and written in one task on the sequence, when it gets there: one that is stuck lets the move be given up in time, and nothing of it is written later. The ids in memory take the moves once
    // the file has them (nothing is sent or applied meanwhile: a Space moves).
    writing_moves_ = true;
    std::vector<MovedSpace> moves;
    std::vector<std::shared_ptr<MoveClaim>> claims;
    std::vector<base::OnceCallback<void(IdsTransfer)>> dones;
    for (PendingMove& pending : std::exchange(pending_moves_, {})) {
      moves.push_back(std::move(pending.moved));
      claims.push_back(std::move(pending.claim));
      dones.push_back(std::move(pending.done));
    }
    runner_->PostTaskAndReplyWithResult(
        FROM_HERE, base::BindOnce(&WriteMovedSpaces, Directory().AppendASCII(kIdsFile), node_ids_.Serialize(), moves, std::move(claims)),
        base::BindOnce(
            [](base::WeakPtr<PhoneSync> self, uint64_t revision, uint64_t writes, std::vector<MovedSpace> moves, std::vector<base::OnceCallback<void(IdsTransfer)>> dones, WrittenMoves written) {
              if (!self) return;
              self->writing_moves_ = false;
              std::vector<MovedSpace> kept;
              std::vector<base::OnceCallback<void(IdsTransfer)>> waiting;  // (of one given up, nobody waits)
              for (size_t i = 0; i < moves.size(); ++i) {
                if (!written.begun[i]) continue;
                kept.push_back(std::move(moves[i]));
                waiting.push_back(std::move(dones[i]));
              }
              // (a link of a Profile writes the ids once its Profile is on disk: the text it asked for while the move was being written lacks the move)
              const bool as_written = self->node_ids_loaded_ && self->node_ids_.revision() == revision && self->ids_writes_ == writes;
              if (written.saved && self->node_ids_loaded_) {
                for (const MovedSpace& moved : kept) KeepMovedSpace(moved, &self->node_ids_);
              }
              if (!written.saved || as_written || !self->node_ids_loaded_) {
                RunAll(std::move(waiting), written.saved ? IdsTransfer::kSaved : IdsTransfer::kNotSaved);
              } else {
                // Something else was bound meanwhile, and may have been written over it: both are written, and read back.
                self->SaveNodeIds();
                self->runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&SavedMoves, self->Directory().AppendASCII(kIdsFile), std::move(kept)), base::BindOnce(&RunAll, std::move(waiting)));
              }
              self->ApplyMovedSpaces();  // (those that came meanwhile)
            },
            weak_factory_.GetWeakPtr(), node_ids_.revision(), ids_writes_, moves, std::move(dones)));
    return;
  }
  if (view_.kind == View::Kind::kOff || view_.kind == View::Kind::kError) {
    // Phone sync is off: the ids are in their file, which is read when it starts. Written there, on the sequence, so that they are bound whenever it does, and read back.
    std::vector<MovedSpace> moves;
    std::vector<std::shared_ptr<MoveClaim>> claims;
    std::vector<base::OnceCallback<void(IdsTransfer)>> dones;
    for (PendingMove& pending : std::exchange(pending_moves_, {})) {
      moves.push_back(std::move(pending.moved));
      claims.push_back(std::move(pending.claim));
      dones.push_back(std::move(pending.done));
    }
    if (moves.empty()) return;
    runner_->PostTaskAndReplyWithResult(
        FROM_HERE,
        base::BindOnce(&SaveMovesInFile, Directory(), std::move(moves), std::move(claims)),
        base::BindOnce(&RunAll, std::move(dones)));
  }
  // Else the ids are being read (phone sync is starting): OnNodeIdsRead binds them. With phone sync running, a read that failed is tried again now: the looks wait while a Space moves.
  if (view_.kind == View::Kind::kOn && !node_ids_loading_) LoadNodeIds();
}

// ---------------------------------------------------------------- the host's list of deleted Profiles --

void PhoneSync::WithDeletedList(base::OnceClosure then) {
  if (deleted_loaded_) {
    std::move(then).Run();
    return;
  }
  after_deleted_loaded_.push_back(std::move(then));
  if (deleted_loading_) {
    return;
  }
  deleted_loading_ = true;
  const uint64_t generation = ++deleted_generation_;
  struct Loaded {
    DeletedList list;
    bool damaged = false;
  };
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](base::FilePath file) {
            Loaded out;
            std::string text;
            if (!base::PathExists(file)) {
              return out;
            }
            std::optional<DeletedList> list = base::ReadFileToString(file, &text) ? ParseDeletedList(text) : std::nullopt;
            if (list) {
              out.list = std::move(*list);
              return out;
            }
            // A list that cannot be read is put aside, not written over: the Profiles on it are then never purged, which is the safe way for it to fail.
            out.damaged = true;
            base::Move(file, file.AddExtensionASCII("damaged"));
            return out;
          },
          Directory().AppendASCII(kDeletedFile)),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, uint64_t generation, Loaded loaded) {
            if (!self || generation != self->deleted_generation_) return;  // the list of a folder a later read has replaced (a Hub move): not installed
            self->deleted_ = std::move(loaded.list);
            self->acknowledged_ = self->deleted_;
            self->deleted_loaded_ = true;
            self->deleted_loading_ = false;
            self->deleted_unreadable_ = loaded.damaged;
            if (loaded.damaged) {
              LOG(WARNING) << "phone sync: the list of deleted Profiles could not be read and was put aside";
            }
            std::vector<base::OnceClosure> waiting = std::move(self->after_deleted_loaded_);
            self->after_deleted_loaded_.clear();
            for (base::OnceClosure& then : waiting) std::move(then).Run();
          },
          weak_factory_.GetWeakPtr(), generation));
}

void PhoneSync::SaveDeletedList() {
  if (!deleted_loaded_) return;  // never write what was not read from the Hub's folder (a Hub move empties it until it is read again)
  runner_->PostTask(FROM_HERE, base::BindOnce(
                                   [](base::FilePath file, std::string text) {
                                     base::CreateDirectory(file.DirName());
                                     if (!base::ImportantFileWriter::WriteFileAtomically(file, text, "CrescentSyncDeleted")) {
                                       LOG(WARNING) << "phone sync: the list of deleted Profiles could not be kept";
                                     }
                                   },
                                   Directory().AppendASCII(kDeletedFile), SerializeDeletedList(deleted_)));
}

namespace {

// The text of the record for an operation that is given it as it is, damaged or not (the core replaces one that cannot be read): "" when there is none; nullopt when it is there and cannot
// even be opened, which is not decided and is tried again.
std::optional<std::string> ReadRecordText(const base::FilePath& file) {
  if (!base::PathExists(file)) {
    return std::string();
  }
  std::string text;
  if (!base::ReadFileToString(file, &text)) {
    return std::nullopt;
  }
  return text;
}

// The list of deleted Profiles on disk, with these Profiles marked as purged (read, marked and written on the host's sequence).
bool MarkPurgedOnDisk(const base::FilePath& file, const std::vector<std::string>& ids) {
  DeletedList list;
  std::string text;
  if (base::PathExists(file)) {
    std::optional<DeletedList> parsed = base::ReadFileToString(file, &text) ? ParseDeletedList(text) : std::nullopt;
    if (!parsed) return false;
    list = std::move(*parsed);
  }
  MarkPurged(&list, ids);
  base::CreateDirectory(file.DirName());
  return base::ImportantFileWriter::WriteFileAtomically(file, SerializeDeletedList(list), "CrescentSyncDeleted");
}

}  // namespace

// ---------------------------------------------------------------- a deletion becomes certain --

void PhoneSync::ExpectDeletion(Deletion deletion, base::OnceCallback<void(bool)> outcome) {
  // A held folder's id is never sent to the Hub's list of deleted Profiles (mac_sync_policy.h: the invariant). Whether this one is held was decided, once, before the delete was started
  // (NoteDeletionBeforeIt); that decision is used here and not made again.
  // (The decision stays in held_deletions_ until the deletion is judged or called off: it is kept in one place only, and no copy of it is made that could be filled in wrong.)
  if (held_deletions_.contains(deletion.path)) deletion.id.clear();
  const base::FilePath path = deletion.path;
  Pending pending;
  pending.deletion = std::move(deletion);
  pending.outcome = std::move(outcome);
  pending_deletions_[path] = std::move(pending);
}

// Puts the Profile on the host's list of deleted ones, on disk (on this sequence, merged with what the file holds), and runs `then` when it is there. The UI thread does not wait for the disk: what
// is ordered is that this is done BEFORE the deletion can be recorded by Chromium: for the person's own, the delete is not started until `then`; for any other, this is posted from the first line
// of Chromium's hook, a few milliseconds before Chromium's own record reaches Local State (a write that waits its timer), and the start reads Chromium's list for what a crash still lost.
void PhoneSync::NoteDeleted(const DeletedProfile& profile, base::OnceCallback<void(bool)> then) {
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](base::FilePath file, DeletedProfile profile) {
            DeletedList list;
            std::string text;
            if (base::PathExists(file)) {
              std::optional<DeletedList> parsed = base::ReadFileToString(file, &text) ? ParseDeletedList(text) : std::nullopt;
              if (parsed) {
                list = std::move(*parsed);
              } else {
                base::Move(file, file.AddExtensionASCII("damaged"));  // put aside, not written over (as WithDeletedList does)
              }
            }
            AddDeleted(&list, profile);
            base::CreateDirectory(file.DirName());
            const bool written = base::ImportantFileWriter::WriteFileAtomically(file, SerializeDeletedList(list), "CrescentSyncDeleted");
            if (!written) LOG(ERROR) << "phone sync: a deleted Profile could not be put on the list";
            return written;
          },
          Directory().AppendASCII(kDeletedFile), profile),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, DeletedProfile profile, base::OnceCallback<void(bool)> then, bool written) {
            if (self && written && self->deleted_loaded_) AddDeleted(&self->deleted_, profile);
            if (self && written) AddDeleted(&self->acknowledged_, profile);
            if (then) std::move(then).Run(written);
          },
          weak_factory_.GetWeakPtr(), profile, std::move(then)));
}

// The person's own deletion, before it starts: the list has the Profile (durably) before `then` runs the delete, so that no crash can leave Chromium's record of a deletion that the host's list
// does not have. If the deletion is called off ("Leave site?" answered Stay) the entry comes off again; one a crash leaves behind is a Profile that still exists, and the start drops it.
void PhoneSync::NoteDeletionBeforeIt(Deletion deletion, base::OnceCallback<void(bool)> then) {
  if (!profile_folders_loaded_) {
    // Which folders are held is not known yet (the lists are being read): no id is put on the list of deleted Profiles on a guess. The deletion waits for them; the delete is not started before `then`.
    WhenFoldersLoaded(base::BindOnce(&PhoneSync::NoteDeletionBeforeIt, weak_factory_.GetWeakPtr(), std::move(deletion), std::move(then)));
    return;
  }
  // Whether another folder holds the id (a copy): known now, or not yet (a folder not read): then the press waits, a look at a time, and goes on only when every other folder has been read.
  const crescent::other_computers::IdHeld elsewhere = deletion.id.empty() ? crescent::other_computers::IdHeld::kNo : IdHeldElsewhere(deletion.id, deletion.folder);
  if (elsewhere == crescent::other_computers::IdHeld::kUnknown && ++claim_tries_[deletion.path] <= kClaimTries) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&PhoneSync::NoteDeletionBeforeIt, weak_factory_.GetWeakPtr(), std::move(deletion), std::move(then)), base::Seconds(2));
    return;
  }
  claim_tries_.erase(deletion.path);
  if (IsHeldFolder(deletion.folder) || elsewhere != crescent::other_computers::IdHeld::kNo) {
    held_deletions_.insert(deletion.path);  // (a folder that holds a Hub Profile's id and is not linked, or whose id another folder holds too: a copy. The Profile lives on in the other folder)  // decided here, once: ExpectDeletion and AbandonDeletion go by this, whatever the lists say later
    deletion.id.clear();
  }
  if (deletion.id.empty()) {
    std::move(then).Run(true);  // a Profile phone sync never read: nothing of it was sent
    return;
  }
  DeletedProfile waiting;
  waiting.id = deletion.id;
  waiting.folder = deletion.folder;
  waiting.waiting = true;  // not a deleted Profile until the deletion is certain
  NoteDeleted(waiting, std::move(then));
}

void PhoneSync::AbandonDeletion(const Deletion& deletion) {
  send_owed_ = true;  // what was moved or sent for the delete is sent again as it is
  // (A folder decided held put nothing on the list: the decision of NoteDeletionBeforeIt, not asked again.)
  const bool held = held_deletions_.erase(deletion.path) > 0;
  if (deletion.id.empty() || held) return;
  WithDeletedList(base::BindOnce(
      [](base::WeakPtr<PhoneSync> self, std::string id) {
        if (self && DropDeleted(&self->deleted_, id)) self->SaveDeletedList();
      },
      weak_factory_.GetWeakPtr(), deletion.id));
}

// The id a Profile has, from what is read of the Profile itself: the loaded preference, its Preferences file, its id file (profile_delete_policy.h: VerifiedProfileId). Small files, read where they are asked.
std::string PhoneSync::VerifiedIdOf(const base::FilePath& path) const {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  Profile* loaded = manager ? manager->GetProfileByPath(path) : nullptr;
  std::string text, from_prefs, from_file;
  if (base::ReadFileToStringWithMaxSize(path.AppendASCII("Preferences"), &text, 16 * 1024 * 1024)) from_prefs = ParseProfileSyncId(text).value_or(std::string());
  if (base::ReadFileToStringWithMaxSize(path.AppendASCII(kProfileIdFile), &text, 4096)) from_file = ParseProfileId(text).value_or(std::string());
  return VerifiedProfileId(loaded ? loaded->GetPrefs()->GetString(kProfileSyncIdPref) : std::string(), from_prefs, from_file);
}

// Whether this host keeps the folder out of the shared library, or cannot say yet (the lists are not read, or cannot be read): then nothing of the Hub is its to delete. One question, asked by the press, the
// certainty and the start alike.
bool PhoneSync::HeldOrUnknown(const std::string& folder) const {
  return !profile_folders_loaded_ || held_unreadable_ || link_unreadable_ || IsHeldFolder(folder);
}

void PhoneSync::OnProfileDeletionAsked(const base::FilePath& path, bool by_person) {
  if (!by_person) return;
  AskedDeletion entry;
  entry.folder = path.BaseName().AsUTF8Unsafe();
  entry.id = HeldOrUnknown(entry.folder) ? std::string() : VerifiedIdOf(path);  // (a held folder, or a Profile nothing names for certain, leaves no intent: nothing of the shared library is its)
  asked_deletions_[path] = entry;
  if (entry.id.empty()) return;
  // On disk before anything else of the deletion happens (this is called as soon as Chromium has scheduled it): if the browser is killed from here, the next start still knows the person asked.
  if (std::find(asked_.begin(), asked_.end(), entry) == asked_.end()) {
    asked_.push_back(std::move(entry));
    KeepAskedFolders();
  }
}

void PhoneSync::KeepAskedFolders() {
  const base::FilePath directory = Directory();
  // (A few bytes, written on this thread: it must be on disk before the deletion begins.)
  const base::FilePath file = directory.AppendASCII(kAskedFile);
  if (asked_.empty()) {
    base::DeleteFile(file);
    return;
  }
  if (!base::DirectoryExists(directory)) return;  // no Hub is kept here: nothing of a deleted Profile could be trashed
  base::ImportantFileWriter::WriteFileAtomically(file, SerializeAsked(asked_), "CrescentSyncAsked");
}

void PhoneSync::ForgetAsked(const AskedDeletion& entry) {
  const size_t before = asked_.size();
  std::erase(asked_, entry);
  std::erase(asked_at_start_, entry);
  if (asked_.size() != before) KeepAskedFolders();
}

base::OnceCallback<void(bool)> PhoneSync::ForgetAskedWhenWritten(AskedDeletion entry) {
  return base::BindOnce([](base::WeakPtr<PhoneSync> self, AskedDeletion entry, bool written) {
    if (self && written) self->ForgetAsked(entry);  // (only once the list of deleted Profiles is on disk with the Profile)
  }, weak_factory_.GetWeakPtr(), std::move(entry));
}

// A Profile found gone at the start. When the person had asked to delete its folder (asked-deletions.json) it is theirs: on the list of deleted Profiles and forgotten in the record, as the deletion would have
// done had the browser not been killed. Otherwise nobody is known to have asked for it, and the Hub keeps it (7.5).
crescent::other_computers::IdHeld PhoneSync::IdHeldElsewhere(const std::string& id, const std::string& folder) {
  const ProfileClaims claims = ProfileIdClaims();
  return crescent::other_computers::HeldByAnotherFolder(claims.ids, claims.unknown, id, folder);
}

void PhoneSync::GoneAtStart(const DeletedProfile& profile) {
  if (HeldOrUnknown(profile.folder)) return;
  // The same question as at the press and when the deletion is certain: another folder holds the id (a copy), or one is not read yet and may. Nothing is deleted then; the intent stays, and is asked again at the next start.
  if (IdHeldElsewhere(profile.id, profile.folder) != crescent::other_computers::IdHeld::kNo) return;  // (the same question as at the press: a held folder's Profile is not this host's to delete, and an unreadable list says nothing)
  // The person asked for THIS Profile (its id and its folder): not any other Profile a folder of that name held.
  const std::optional<AskedDeletion> asked = AskedEntryFor(asked_at_start_, profile.id, profile.folder);
  if (!asked) {
    LetGo(profile.id);
    return;
  }
  AddDeleted(&deleted_, profile);
  NoteDeleted(profile, ForgetAskedWhenWritten(*asked));  // the intent goes when the list is on disk, not before
  if (forgotten_.insert(profile.id).second) RunRecordOp(base::BindOnce(&PhoneSync::ForgetOp, weak_factory_.GetWeakPtr(), profile.id));
}

// Whether the person asked to delete the Profile `id`, as far as is known now: it is on the host's list of deleted Profiles, or its folder is one whose deletion the person pressed. Such a Profile is never let go of
// (that would take its text out of the record before the deletion has trashed it); the list of deleted Profiles has to be loaded to say no, so until it is the answer is "yes, maybe" and the look is made again.
bool PhoneSync::AskedFor(const std::string& id) const {
  if (!deleted_loaded_) return true;
  if (std::any_of(deleted_.begin(), deleted_.end(), [&](const DeletedProfile& profile) { return profile.id == id; })) return true;
  const auto folder = profile_folders_.find(id);
  return folder != profile_folders_.end() && AskedEntryFor(asked_, id, folder->second).has_value();
}

void PhoneSync::LetGo(const std::string& id) {
  if (id.empty() || !released_.insert(id).second) return;
  RunRecordOp(base::BindOnce(&PhoneSync::ReleaseOp, weak_factory_.GetWeakPtr(), id));
}

void PhoneSync::ReleaseOp(std::string id) {
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](base::FilePath file, std::string id) {
            RecordOutcome out;
            const std::optional<std::string> text = ReadRecordText(file);
            if (!text) {
              out.error = "RECORD_NOT_OPENED";
              return out;
            }
            const crescent::sync::ReleaseResult result = crescent::sync::ReleaseProfile(*text, id);
            out.error = result.error;
            out.changed = result.changed;
            if (result.error.empty() && result.changed) {
              base::CreateDirectory(file.DirName());
              out.wrote = base::ImportantFileWriter::WriteFileAtomically(file, result.record, "CrescentSyncPublished");
            }
            return out;
          },
          Directory().AppendASCII(kPublishedFile), id),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, std::string id, RecordOutcome outcome) {
            if (!self) return;
            if (!outcome.error.empty() || !outcome.wrote) self->released_.erase(id);  // (asked again at the next look)
            self->FinishRecordOp();
          },
          weak_factory_.GetWeakPtr(), id));
}

void PhoneSync::OnProfileDeletionScheduled(const base::FilePath& path) {
  // A deletion of Chromium's own (an account policy that forbids the signed-in account, a failed sign-in) never passes through Crescent's dialog: it takes the Profile's place among the deletions in
  // progress now, so that no Space is moved into it before it is deleted (profile_delete.h).
  NoteChromiumDeletionScheduled(path);
}

void PhoneSync::OnProfileDeletionCertain(const base::FilePath& path) {
  NoteChromiumDeletionEnded(path);  // (the Profile is marked for deletion from here: IsProfileBeingDeleted asks that too)
  // Which folders are held must be known before an id is judged: with the lists not read yet this waits for them (a few milliseconds of a file read), and the rest runs as it always did. A deletion
  // that a crash catches meanwhile is found at the next start from Chromium's own list (CoverLostProfiles).
  WhenFoldersLoaded(base::BindOnce(&PhoneSync::JudgeDeletionCertain, weak_factory_.GetWeakPtr(), path));
}

void PhoneSync::JudgeDeletionCertain(const base::FilePath& path) {
  // Every deletion is handled here, the person's through Crescent's dialog and any other (a policy that forbids the signed-in account, a failed sign-in): no text of a deleted Profile may stay
  // in the record, whoever decided. Which Profile it is: the one handed over by the dialog, else the one this folder is.
  Pending pending;
  const auto found = pending_deletions_.find(path);
  const bool from_dialog = found != pending_deletions_.end();
  if (from_dialog) {
    pending = std::move(found->second);
    pending_deletions_.erase(found);
  } else {
    pending.deletion.path = path;
  }
  if (pending.deletion.folder.empty()) {
    pending.deletion.folder = path.BaseName().AsUTF8Unsafe();
  }
  // Only a deletion the person asked for is theirs: Crescent's dialog, or the press of Chromium's own delete button (OnProfileDeletionAsked). Any other (a policy that forbids the signed-in account, a failed sign-in,
  // Chromium itself) lets go of the Profile: its text leaves the record, nothing is marked deleted, nothing is purged, and the Hub keeps it.
  std::optional<AskedDeletion> asked;
  if (const auto it = asked_deletions_.find(path); it != asked_deletions_.end()) {
    asked = it->second;
    asked_deletions_.erase(it);
  }
  pending.let_go = !from_dialog && !asked;
  // The dialog's deletion was judged once, before it started (NoteDeletionBeforeIt); that answer stands and is not asked again. Any other deletion is judged here.
  const bool decided_held = held_deletions_.erase(path) > 0;
  if (from_dialog ? decided_held : IsHeldFolder(pending.deletion.folder)) {
    // A folder that holds a Hub Profile's id and is neither linked nor Hub-owned (a pending or rejoin pair, or a guarded kept-apart folder): its id is never put on the list of deleted Profiles and nothing is forgotten in the record for it,
    // whoever decided the deletion. The Hub's Profile of that id is not this folder's to delete (mac_sync_policy.h: the invariant).
    pending.deletion.id.clear();
    if (asked) ForgetAsked(*asked);  // (the deletion is done and nothing is listed for it)
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PhoneSync::OnDeletionCertain, weak_factory_.GetWeakPtr(), std::move(pending)));
    return;
  }
  // Which Profile: the one the press read (or, for a deletion nobody asked for, the one the folder holds now), and only if the Profile itself still says so (the dialog's own id, the loaded preference). A
  // folder's history never names one. With no certain id the Hub keeps it: nothing is listed, nothing is forgotten.
  std::string id = asked ? asked->id : from_dialog ? pending.deletion.id : VerifiedIdOf(path);
  if (from_dialog && !pending.deletion.id.empty() && pending.deletion.id != id) id.clear();
  // Another folder holds the same id (a copy of a Profile folder, registered as a Profile): the Profile is not gone, and nothing of it is deleted on the Hub. Looked at when the deletion is certain, as at the press.
  const crescent::other_computers::IdHeld elsewhere = id.empty() ? crescent::other_computers::IdHeld::kNo : IdHeldElsewhere(id, pending.deletion.folder);
  if (elsewhere == crescent::other_computers::IdHeld::kUnknown && ++claim_tries_[path] <= kClaimTries) {
    // A folder that has not been read (or cannot be read just now) may hold the id: nothing is sent yet. The deletion is judged again at the next look, with everything it was given and the intent kept.
    if (from_dialog) pending_deletions_[path] = std::move(pending);
    if (asked) asked_deletions_[path] = *asked;
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&PhoneSync::JudgeDeletionCertain, weak_factory_.GetWeakPtr(), path), base::Seconds(2));
    return;
  }
  claim_tries_.erase(path);
  if (elsewhere != crescent::other_computers::IdHeld::kNo) {  // (another folder holds it, or one stays unread for good: the Profile is not deleted, and the intent is kept for a start that can tell when it is not settled)
    pending.deletion.id.clear();
    if (asked && elsewhere == crescent::other_computers::IdHeld::kYes) ForgetAsked(*asked);
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PhoneSync::OnDeletionCertain, weak_factory_.GetWeakPtr(), std::move(pending)));
    return;
  }
  if (auto* manager = g_browser_process->profile_manager()) {
    if (Profile* loaded = manager->GetProfileByPath(path)) {
      const std::string now = loaded->GetPrefs()->GetString(kProfileSyncIdPref);
      if (!now.empty() && now != id) id.clear();
    }
  }
  pending.deletion.id = id;
  if (id.empty()) pending.let_go = true;
  // Posted from the first line of Chromium's hook (it records the deletion in Local State right after this returns): a person's own deletion was put on the list before it started.
  if (!pending.let_go) NoteDeleted({.id = pending.deletion.id, .folder = pending.deletion.folder}, asked ? ForgetAskedWhenWritten(*asked) : base::OnceCallback<void(bool)>());
  // The rest is not inside Chromium's deletion: after it, on this sequence.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PhoneSync::OnDeletionCertain, weak_factory_.GetWeakPtr(), std::move(pending)));
}

void PhoneSync::OnProfileDeletionCalledOff(const base::FilePath& path) {
  NoteChromiumDeletionEnded(path);
  held_deletions_.erase(path);  // (what NoteDeletionBeforeIt decided for a deletion that did not happen)
  if (const auto it = asked_deletions_.find(path); it != asked_deletions_.end()) {
    const AskedDeletion entry = it->second;
    asked_deletions_.erase(it);
    ForgetAsked(entry);  // (the deletion did not happen: certain, Chromium called it off)
  }
  const auto found = pending_deletions_.find(path);
  if (found == pending_deletions_.end()) {
    return;
  }
  Pending pending = std::move(found->second);
  pending_deletions_.erase(found);
  send_owed_ = true;  // what was moved or sent for the delete is sent again as it is
  if (!pending.deletion.id.empty()) {
    // The entry put on the list before the delete started comes off: the Profile is still there.
    WithDeletedList(base::BindOnce(
        [](base::WeakPtr<PhoneSync> self, std::string id) {
          if (self && DropDeleted(&self->deleted_, id)) self->SaveDeletedList();
        },
        weak_factory_.GetWeakPtr(), pending.deletion.id));
  }
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce([](base::OnceCallback<void(bool)> outcome) { if (outcome) std::move(outcome).Run(false); }, std::move(pending.outcome)));
}

// The deletion cannot be cancelled any more: the id goes on the list first (kept apart from published.json), and only then is it forgotten in the record.
void PhoneSync::OnDeletionCertain(Pending pending) {
  if (pending.let_go) {
    LetGo(pending.deletion.id);  // (nobody asked for it: the Hub keeps the Profile)
    if (pending.outcome) std::move(pending.outcome).Run(true);
    return;
  }
  if (!pending.deletion.id.empty()) {
    WithDeletedList(base::BindOnce(
        [](base::WeakPtr<PhoneSync> self, Deletion deletion) {
          if (!self) return;
          if (AddDeleted(&self->deleted_, {deletion.id, deletion.folder})) {
            self->SaveDeletedList();
          }
          self->forgotten_.insert(deletion.id);
          self->RunRecordOp(base::BindOnce(&PhoneSync::ForgetOp, self, deletion.id));
        },
        weak_factory_.GetWeakPtr(), pending.deletion));
  }
  if (pending.outcome) {
    std::move(pending.outcome).Run(true);
  }
}

void PhoneSync::ForgetOp(std::string id) {
  // The ids of what a phone made are needed to name the pages the browser has: while phone sync is off they are not loaded, and are read from their file.
  if (node_ids_loaded_) {
    ForgetWithIds(std::move(id), std::nullopt);
    return;
  }
  runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadIdsFile, Directory().AppendASCII(kIdsFile)),
                                      base::BindOnce(&PhoneSync::ForgetWithIds, weak_factory_.GetWeakPtr(), id));
}

void PhoneSync::ForgetWithIds(std::string id, std::optional<std::string> ids_text) {
  // The ids were read (or not) a moment ago, on another sequence; a Space may have started to move since, and is in two registries until it has finished: no snapshot is taken then.
  if (!space_moves_.empty()) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&PhoneSync::ForgetWithIds, weak_factory_.GetWeakPtr(), std::move(id), std::move(ids_text)), base::Seconds(1));
    return;
  }
  // `remaining` is what the browser has now (the Profile is marked, so no snapshot lists it).
  if (!profile_folders_loaded_) {
    // The folders kept out of the snapshot are not known yet: read them, and look again.
    LoadProfileFolders();
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&PhoneSync::ForgetWithIds, weak_factory_.GetWeakPtr(), std::move(id), std::move(ids_text)), base::Seconds(1));
    return;
  }
  const NodeIds from_file = ids_text ? NodeIds::Parse(*ids_text) : NodeIds();
  crescent::sync::PublishSnapshot remaining = BuildSnapshot(nullptr, node_ids_loaded_ ? &node_ids_ : &from_file);
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](base::FilePath file, std::string id, crescent::sync::PublishSnapshot remaining) {
            RecordOutcome out;
            const std::optional<std::string> text = ReadRecordText(file);
            if (!text) {
              out.error = "RECORD_NOT_OPENED";
              return out;
            }
            const crescent::sync::ForgetResult result = crescent::sync::ForgetDeletedProfile(*text, id, remaining);
            out.error = result.error;
            out.replaced = result.replaced;
            out.marks_lost = result.marks_lost;
            out.changed = result.changed;
            if (result.error.empty() && result.changed) {
              base::CreateDirectory(file.DirName());
              out.wrote = base::ImportantFileWriter::WriteFileAtomically(file, result.record, "CrescentSyncPublished");
            }
            return out;
          },
          Directory().AppendASCII(kPublishedFile), id, std::move(remaining)),
      base::BindOnce(&PhoneSync::OnForgot, weak_factory_.GetWeakPtr(), id));
}

void PhoneSync::OnForgot(std::string id, RecordOutcome outcome) {
  Qa(base::DictValue().Set("event", "forgot").Set("error", outcome.error));
  if (!outcome.error.empty() || !outcome.wrote) {
    // The id stays on the list: the next walk of it (at every start, and every hour) calls this again, which changes nothing where the mark is there.
    LOG(WARNING) << "phone sync: a deleted Profile could not be forgotten in the record yet: " << (outcome.error.empty() ? "RECORD_NOT_SAVED" : outcome.error);
    forgotten_.erase(id);
    RetryReconcile();
  }
  if (outcome.replaced) {
    // The record could not be read, so it was replaced by one that holds only the deleted Profiles' ids: the next send sets what this computer has over the Hub's.
    view_.message = u"Phone sync’s record on this computer could not be read, so it was replaced. Changes you made on your phone recently may be replaced by what this computer has.";
    Notify();
  }
  if (outcome.marks_lost) {
    // A deleted Profile's mark may have been lost with the part of the record that could not be read: every one on the list is forgotten again (it changes nothing where the mark is there).
    forgotten_.clear();
    for (const DeletedProfile& listed : deleted_) {
      if (listed.id != id) RunRecordOp(base::BindOnce(&PhoneSync::ForgetOp, weak_factory_.GetWeakPtr(), listed.id));
    }
  }
  FinishRecordOp();
}

// The deletion did not happen (the Profile is still there): the mark and the notes are taken off, and one send puts the Profile back out of the Hub's Trash.
void PhoneSync::UnmarkOp(DeletedProfile profile) {
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](base::FilePath file, std::string id) {
            RecordOutcome out;
            const std::optional<std::string> text = ReadRecordText(file);
            if (!text) {
              out.error = "RECORD_NOT_OPENED";
              return out;
            }
            const crescent::sync::ForgetResult result = crescent::sync::UnmarkDeletedProfile(*text, id);
            out.error = result.error;
            out.replaced = result.replaced;
            out.marks_lost = result.marks_lost;
            out.changed = result.changed;
            if (result.error.empty() && result.changed) {
              base::CreateDirectory(file.DirName());
              out.wrote = base::ImportantFileWriter::WriteFileAtomically(file, result.record, "CrescentSyncPublished");
            }
            return out;
          },
          Directory().AppendASCII(kPublishedFile), profile.id),
      base::BindOnce(&PhoneSync::OnUnmarked, weak_factory_.GetWeakPtr(), profile));
}

void PhoneSync::OnUnmarked(DeletedProfile profile, RecordOutcome outcome) {
  Qa(base::DictValue().Set("event", "unmarked").Set("error", outcome.error));
  if (outcome.error == "PURGED") {
    // The Hub purged it already and its ids are tombstoned: the Profile, and what is in it, get new ids.
    RegenerateProfileIds({profile.id});
    send_owed_ = true;
  } else if (!outcome.error.empty() || !outcome.wrote) {
    // Not done: it goes back on the list, so that the next walk of it finds the Profile still there and unmarks it again.
    LOG(WARNING) << "phone sync: a deletion called off could not be taken off the record yet: " << (outcome.error.empty() ? "RECORD_NOT_SAVED" : outcome.error);
    WithDeletedList(base::BindOnce(
        [](base::WeakPtr<PhoneSync> self, DeletedProfile profile) {
          if (self && AddDeleted(&self->deleted_, profile)) self->SaveDeletedList();
          if (self) self->RetryReconcile();
        },
        weak_factory_.GetWeakPtr(), profile));
  } else {
    send_owed_ = true;  // what the browser dropped stays dropped until a send lists the Profile
  }
  if (outcome.replaced) {
    view_.message = u"Phone sync’s record on this computer could not be read, so it was replaced. Changes you made on your phone recently may be replaced by what this computer has.";
    Notify();
  }
  FinishRecordOp();
}

// ---------------------------------------------------------------- walking the list --

// A walk that could not decide everything (a listed Profile whose id cannot be read) or whose forgetting failed is tried again after a growing wait, not every look.
void PhoneSync::RetryReconcile() {
  reconciled_ = false;
  reconcile_countdown_ = reconcile_wait_;
  reconcile_wait_ = std::min(reconcile_wait_ * 2, 900);
  if (!reconcile_logged_) {
    reconcile_logged_ = true;
    LOG(WARNING) << "phone sync: the list of deleted Profiles could not all be settled; it is looked at again after a growing wait";
  }
}

void PhoneSync::ReconcileTick() {
  if (shut_down_ || reconciled_ || Resting()) {
    return;
  }
  if (reconcile_countdown_ > 0) {
    --reconcile_countdown_;
    return;
  }
  ++reconcile_ticks_;
  // The browser can be read once a few ticks have passed and phone sync, if it is on, has its ids and Profiles (nothing is sent over a browser that cannot be read).
  const bool ready = view_.kind == View::Kind::kOn ? (node_ids_loaded_ && profile_folders_loaded_) : view_.kind != View::Kind::kStarting;
  if (reconcile_ticks_ < 3 || !ready || !g_browser_process || !g_browser_process->profile_manager()) {
    return;
  }
  reconciled_ = true;
  ReconcileDeletedProfiles();
}

// At every start (and every hour): first every Profile on the list that still exists comes off it and is unmarked (its deletion did not happen: a crash or a cancel after the id was added),
// before anything is forgotten or covered; then every one that is gone is forgotten in the record again (it changes nothing where the mark is there).
// A deletion Chromium recorded and the host's list never got, and a Profile that was removed without a word (a temporary Profile Chromium's own cleanup nuked after a crash, a policy, a picker):
// found at the start from two sources that do not depend on the order Chromium and the host wrote in. Chromium's own list names the folder (taken before Chromium erases it, at construction);
// and any Profile the record knows whose folder has gone from the disk and from the browser's list is a deleted one. Both are put on the list and forgotten, which scrubs their text.
void PhoneSync::CoverLostProfiles() {
  if (nuked_covered_) {
    return;
  }
  nuked_covered_ = true;
  for (const DeletedProfile& profile : UnlistedNukedProfiles(chromium_deleted_at_start_, profile_folders_, deleted_)) {
    GoneAtStart(profile);
  }
  struct Absent {
    std::set<std::string> record_profiles;
    std::set<std::string> folders_missing_on_disk;
    std::set<std::string> folders_on_disk;
    bool record_readable = false;
    std::map<std::string, std::optional<std::string>> asked_ids;  // for each asked folder that is on disk: the id its Preferences hold (nullopt: cannot be read)
  };
  base::FilePath user_data_dir;
  if (auto* manager = g_browser_process->profile_manager()) user_data_dir = manager->user_data_dir();
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](base::FilePath record_file, base::FilePath user_data_dir, std::map<std::string, std::string> folders, std::vector<AskedDeletion> asked) {
            Absent out;
            if (const std::optional<std::string> text = ReadRecordText(record_file)) {
              out.record_profiles = RecordProfileIds(*text);
              out.record_readable = true;
            }
            for (const AskedDeletion& one : asked) {
              if (user_data_dir.empty() || !base::DirectoryExists(user_data_dir.AppendASCII(one.folder))) continue;
              std::string text;
              out.asked_ids[one.folder] = base::ReadFileToStringWithMaxSize(user_data_dir.AppendASCII(one.folder).AppendASCII("Preferences"), &text, 16 * 1024 * 1024) ? ParseProfileSyncId(text) : std::nullopt;
            }
            for (const auto& [id, folder] : folders) {
              if (user_data_dir.empty() || !IsPlainFolderName(folder)) continue;
              (base::DirectoryExists(user_data_dir.AppendASCII(folder)) ? out.folders_on_disk : out.folders_missing_on_disk).insert(folder);
            }
            return out;
          },
          Directory().AppendASCII(kPublishedFile), user_data_dir, profile_folders_, asked_at_start_),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, base::FilePath user_data_dir, Absent absent) {
            if (!self || user_data_dir.empty()) return;
            auto* manager = g_browser_process->profile_manager();
            if (!manager) return;
            // Every Profile whose folder is a Profile of the browser's now has been seen present under this build, before anything is taken: one that is not in this set was already gone when this build
            // first ran (deleted before it shipped) and is left alone, whatever the record says of it.
            if (NoteProfilesPresent(&self->profiles_present_, self->profile_folders_, [&](const std::string& folder) {
                  const base::FilePath path = user_data_dir.AppendASCII(folder);
                  return absent.folders_on_disk.count(folder) > 0 && manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path) && !IsProfileDirectoryMarkedForDeletion(path);
                })) {
              self->SaveProfileFolders();
            }
            const DeletedList lost = DeletedByAbsence(absent.record_profiles, self->profile_folders_, self->profiles_present_, self->deleted_, [&](const std::string& folder) {
              return absent.folders_missing_on_disk.count(folder) > 0 && !manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(user_data_dir.AppendASCII(folder));
            });
            for (const DeletedProfile& profile : lost) self->GoneAtStart(profile);
            // An intent that GoneAtStart took goes when the list of deleted Profiles is on disk with the Profile (ForgetAskedWhenWritten). An intent nothing was found for goes only when it is settled for certain: its
            // Profile is still there (the deletion did not start), or the host never knew such a Profile there. Any other stays in the file for the next start (never cleared on a guess, nor while the record could not be read).
            for (const AskedDeletion& entry : std::vector<AskedDeletion>(self->asked_at_start_)) {
              const base::FilePath path = user_data_dir.AppendASCII(entry.folder);
              const auto on_disk = absent.asked_ids.find(entry.folder);
              const bool still_a_profile = on_disk != absent.asked_ids.end() && manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path) && !IsProfileDirectoryMarkedForDeletion(path) &&
                                           std::ranges::find(self->chromium_deleted_at_start_, entry.folder) == self->chromium_deleted_at_start_.end() && on_disk->second == entry.id;
              if (AskedEntryIsSettled(entry, still_a_profile, on_disk != absent.asked_ids.end(), absent.record_readable, self->profile_folders_, self->acknowledged_)) self->ForgetAsked(entry);
            }
            self->asked_at_start_.clear();  // (what is left is looked at again at the next start, from the file)
          },
          weak_factory_.GetWeakPtr(), user_data_dir));
}

void PhoneSync::ReconcileDeletedProfiles() {
  WithDeletedList(base::BindOnce(
      [](base::WeakPtr<PhoneSync> self) {
        if (!self) return;
        // The list is settled whenever it is loaded, whether phone sync is on or not; what Chromium's list and the record say waits for the folders the host has read (loaded here when phone sync
        // is off: it does not load them by itself).
        const ReconcileStart start = WhatAStartDoes(/*list_loaded=*/true, self->profile_folders_loaded_, self->profile_folders_loading_);
        if (start.load_folders) self->LoadProfileFolders();
        if (start.cover_lost) self->CoverLostProfiles();
        // The list itself is settled whenever it is loaded (`settle_list`): the ones that still exist come off it and are unmarked, the ones that are gone are forgotten.
        if (!start.settle_list) return;
        if (self->deleted_.empty()) {
          if (start.try_again) self->RetryReconcile();
          return;
        }
        auto* manager = g_browser_process->profile_manager();
        if (!manager) return;
        struct Probe {
          DeletedProfile listed;
          base::FilePath path;
          bool is_profile = false;
          std::optional<std::string> id;  // "" for a Profile with none; nullopt when it cannot be read
          bool needs_disk = false;
        };
        std::vector<Probe> probes;
        for (const DeletedProfile& listed : self->deleted_) {
          Probe probe;
          probe.listed = listed;
          probe.path = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(listed.folder));
          ProfileAttributesEntry* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(probe.path);
          probe.is_profile = entry && !entry->IsEphemeral() && !IsProfileDirectoryMarkedForDeletion(probe.path);
          if (probe.is_profile) {
            if (Profile* loaded = manager->GetProfileByPath(probe.path)) {
              probe.id = loaded->GetPrefs()->GetString(kProfileSyncIdPref);
            } else {
              probe.needs_disk = true;
            }
          }
          probes.push_back(std::move(probe));
        }
        std::vector<base::FilePath> unloaded;
        for (const Probe& probe : probes) {
          if (probe.needs_disk) unloaded.push_back(probe.path);
        }
        auto decide = [](base::WeakPtr<PhoneSync> self, std::vector<Probe> probes, std::map<base::FilePath, std::optional<std::string>> from_disk) {
          if (!self) return;
          for (Probe& probe : probes) {
            if (probe.needs_disk) probe.id = from_disk[probe.path];
          }
          const ReconcilePlan plan = PlanReconcile(self->deleted_, [&](const DeletedProfile& listed) {
            for (const Probe& probe : probes) {
              // Still there only when the Hub's own list links this id to this folder: a kept-apart folder of the same name ("Profile 3") is not the Profile that was deleted.
              if (probe.listed.id == listed.id) return ExistenceOf(listed, probe.is_profile, probe.id, LinkOf(listed, self->profile_folders_loaded_, self->profile_folders_));
            }
            return Existence::kUnknown;
          });
          // The ones that still exist come off the list at once and are unmarked first; then the others are forgotten.
          bool changed = false;
          for (const DeletedProfile& listed : plan.unmark) changed = DropDeleted(&self->deleted_, listed.id) || changed;
          if (changed) self->SaveDeletedList();
          for (const DeletedProfile& listed : plan.unmark) self->RunRecordOp(base::BindOnce(&PhoneSync::UnmarkOp, self, listed));
          // A Profile that is gone is passed to the core once at this start (again only if that failed, or a result asks for it): the walk may come round many times.
          for (const DeletedProfile& listed : plan.forget) {
            if (listed.waiting) {
              // Put on the list at the person's yes, and the browser died before the deletion was made certain: the Profile is gone, so it was certain. It is made certain on disk first (so that it is covered and trashed),
              // and only for a Profile the person's intent names (this id, this folder), and not a held folder's. Otherwise nobody is known to have asked: it comes off and the Hub keeps it.
              const std::optional<AskedDeletion> asked = AskedEntryFor(self->asked_, listed.id, listed.folder);
              if (!asked || self->HeldOrUnknown(listed.folder)) {
                if (DropDeleted(&self->deleted_, listed.id)) self->SaveDeletedList();
                self->LetGo(listed.id);
                continue;
              }
              DeletedProfile certain = listed;
              certain.waiting = false;
              AddDeleted(&self->deleted_, certain);
              self->NoteDeleted(certain, self->ForgetAskedWhenWritten(*asked));
            }
            if (self->forgotten_.insert(listed.id).second) self->RunRecordOp(base::BindOnce(&PhoneSync::ForgetOp, self, listed.id));
          }
          if (!plan.later.empty() || !self->profile_folders_loaded_) {
            self->RetryReconcile();  // one whose id cannot be read, or folders not read yet, is looked at again, after a growing wait
          } else {
            self->reconcile_wait_ = 1;
          }
        };
        if (unloaded.empty()) {
          decide(self, std::move(probes), {});
          return;
        }
        // The id of a Profile that is not loaded is read from its Preferences file, off the UI thread.
        base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
            base::BindOnce(
                [](std::vector<base::FilePath> paths) {
                  std::map<base::FilePath, std::optional<std::string>> out;
                  for (const base::FilePath& path : paths) {
                    std::string text;
                    out[path] = base::ReadFileToStringWithMaxSize(path.AppendASCII("Preferences"), &text, 16 * 1024 * 1024) ? ParseProfileSyncId(text) : std::nullopt;
                  }
                  return out;
                },
                std::move(unloaded)),
            base::BindOnce(decide, self, std::move(probes)));
      },
      weak_factory_.GetWeakPtr()));
}

// ---------------------------------------------------------------- sending, for the delete and for what is owed --

void PhoneSync::QueueSendOwed(bool something_to_send_from) {
  if (send_owed_ && something_to_send_from && !send_op_queued_ && view_.kind == View::Kind::kOn && holder_) {
    send_op_queued_ = true;
    RunRecordOp(base::BindOnce(&PhoneSync::SendOp, weak_factory_.GetWeakPtr(), 0, 0, base::FilePath(), SendDone()));
  }
}

void PhoneSync::SendBeforeDeletion(base::FilePath deleted, SendDone done) {
  SyncStepBeforeDelete(std::move(deleted), std::move(done), 0);
}

// What phone sync is at the delete (profile_delete_policy.h: SyncStateBeforeDelete): off is silent, running sends, starting is waited for, one that did not start is a send that failed.
void PhoneSync::SyncStepBeforeDelete(base::FilePath deleted, SendDone done, int waits) {
  runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce([](base::FilePath file) { return base::PathExists(file); }, Directory().AppendASCII(kEnabledFile)),
                                      base::BindOnce(&PhoneSync::OnTurnedOn, weak_factory_.GetWeakPtr(), std::move(deleted), std::move(done), waits));
}

void PhoneSync::OnTurnedOn(base::FilePath deleted, SendDone done, int waits, bool turned_on) {
  // The line that says the delete is waiting for phone sync goes as soon as the wait is over, however it ends (a send, a failed one, or phone sync off).
  const std::u16string waiting = u"Waiting for phone sync to start before the Profile is deleted…";
  const SyncView view = view_.kind == View::Kind::kOn ? SyncView::kOn : view_.kind == View::Kind::kStarting ? SyncView::kStarting : view_.kind == View::Kind::kError ? SyncView::kError : SyncView::kOff;
  const SyncBeforeDelete step = SyncStateBeforeDelete(view, turned_on || view_.kind != View::Kind::kOff, waits);
  if (step != SyncBeforeDelete::kWait && view_.message == waiting) {
    view_.message.clear();
    Notify();
  }
  switch (step) {
    case SyncBeforeDelete::kOff:
      std::move(done).Run(BeforeDelete::kGoOn, std::string());  // phone sync is off: nothing is sent, and nothing to say
      return;
    case SyncBeforeDelete::kSend:
      if (!holder_) {
        std::move(done).Run(BeforeDelete::kGoOnBehind, "NOT_RUNNING");
        return;
      }
      RunRecordOp(base::BindOnce(&PhoneSync::SendOp, weak_factory_.GetWeakPtr(), 0, 0, std::move(deleted), std::move(done)));
      return;
    case SyncBeforeDelete::kBehind:
      // Turned on and not running (it did not start, or took too long): the same as a send that failed.
      std::move(done).Run(BeforeDelete::kGoOnBehind, view_.error.empty() ? std::string("NOT_RUNNING") : view_.error);
      return;
    case SyncBeforeDelete::kWait:
      if (waits == 0) {
        Tell(waiting);
      }
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce(&PhoneSync::SyncStepBeforeDelete, weak_factory_.GetWeakPtr(), std::move(deleted), std::move(done), waits + 1), base::Milliseconds(kStartWaitMs));
      return;
  }
}

// One pass of a send that does not wait for the gate: the browser's state as it is now, the passes the publisher needs (the Hub may not take every op at once), a few tries.
// `deleted`: the Profile this send is made before the delete of; empty otherwise.
void PhoneSync::SendOp(int tries, int pass, base::FilePath deleted, SendDone done) {
  if (!done) {
    send_op_queued_ = false;
  }
  auto finish = [this](SendDone done, BeforeDelete what, const std::string& error) {
    if (done) std::move(done).Run(what, error);
    FinishRecordOp();
  };
  // No snapshot while a Space is being moved, or while the Hub is looked into for an account: this waits (it is not a try that failed).
  if (!space_moves_.empty() || claim_gate_.resting()) {
    send_op_queued_ = send_op_queued_ || !done;
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&PhoneSync::SendOp, weak_factory_.GetWeakPtr(), tries, pass, std::move(deleted), std::move(done)), base::Seconds(1));
    return;
  }
  if (view_.kind != View::Kind::kOn || !holder_) {
    send_owed_ = false;
    finish(std::move(done), BeforeDelete::kGoOn, std::string());
    return;
  }
  // A Profile whose session is still being restored is left out of the snapshot: the one to be deleted may have begun to while this send waited for its turn.
  Profile* const going = deleted.empty() ? nullptr : g_browser_process->profile_manager()->GetProfileByPath(deleted);
  if (!profile_folders_loaded_ || !node_ids_loaded_ || !OwnershipKnown() || node_ids_.lost() || (going && crescent::ProfileIsRestoring(going))) {
    // Not ready (ids that were lost are made again by the next look first): counts as a try that did not go through.
    const BeforeDelete next = AfterSendBeforeDelete(true, "NOT_READY", tries + 1);
    if (next == BeforeDelete::kTryAgain) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&PhoneSync::SendOp, weak_factory_.GetWeakPtr(), tries + 1, 0, std::move(deleted), std::move(done)), base::Seconds(1));
      return;
    }
    finish(std::move(done), next, "NOT_READY");
    return;
  }
  bool read_any = false;
  crescent::sync::PublishSnapshot snapshot = BuildSnapshot(nullptr, nullptr, &read_any, /*windowless=*/true);
  ReadAsWithNoWindow(&snapshot, apply_coverage_.reached());
  if (!read_any) {
    // No Profile was read (no window open; a Profile that is gone is covered with nothing in it, which reads nothing): nothing is known, so nothing can be sent. That is not a send that went through: the step before a delete is one that failed (the person is told phone sync is behind),
    // and a send that was owed stays owed until one really happens.
    const SendWithNoWindowRule rule = SendWithNoWindow();
    Qa(base::DictValue().Set("event", "send-skipped").Set("reason", "no-window").Set("beforeDelete", done ? 1 : 0));
    if (!rule.owed_send_stays) send_owed_ = false;
    finish(std::move(done), rule.before_delete, "NO_WINDOW");
    return;
  }
  PostSend(std::move(snapshot), base::BindOnce(&PhoneSync::OnSendOp, weak_factory_.GetWeakPtr(), tries, pass, std::move(deleted), std::move(done)));
}

void PhoneSync::OnSendOp(int tries, int pass, base::FilePath deleted, SendDone done, PublishOutcome outcome) {
  AfterSend(outcome);
  auto finish = [this](SendDone done, BeforeDelete what, const std::string& error) {
    if (done) std::move(done).Run(what, error);
    FinishRecordOp();
  };
  if (outcome.left_out && outcome.error.empty()) {
    if (done) {
      outcome.error = "PREFS_NOT_SAVED";  // a deletion waits for all of it
    } else {
      publish_gate_.Invalidate();  // the gate asks again for what was left out, at its own pace
    }
  }
  if (outcome.error.empty()) {
    if (outcome.ops > 0 && pass + 1 < crescent::phone_sync::PublishGate::kPasses) {
      SendOp(tries, pass + 1, std::move(deleted), std::move(done));  // the Hub may not have taken every op: another pass says
      return;
    }
    send_owed_ = false;
    finish(std::move(done), BeforeDelete::kGoOn, std::string());
    return;
  }
  const BeforeDelete next = AfterSendBeforeDelete(true, outcome.error, tries + 1);
  if (next == BeforeDelete::kTryAgain) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&PhoneSync::SendOp, weak_factory_.GetWeakPtr(), tries + 1, 0, std::move(deleted), std::move(done)), base::Seconds(1));
    return;
  }
  finish(std::move(done), next, outcome.error);
}

// ---------------------------------------------------------------- the purge --

// PurgeNow on the sequence, with the Hub: after each send that went through while a deleted Profile waits, at the start and once an hour. Its record is written if it changed, also when it failed.
void PhoneSync::PurgeOp() {
  if (view_.kind != View::Kind::kOn || !holder_) {
    FinishRecordOp();
    return;
  }
  Holder* holder = holder_.get();
  // A Profile the Hub purged whose stores' logs are still owed a truncation is tried again, after a wait that grows while it keeps failing.
  const bool first_look = !truncated_since_start_, purged_waiting = AnyPurgedWaiting(deleted_), after_wait = base::TimeTicks::Now() >= next_truncate_try_;
  const base::FilePath deleted_file = Directory().AppendASCII(kDeletedFile);
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](Holder* holder, bool first_look, bool purged_waiting, bool after_wait, base::FilePath deleted_file, base::FilePath file) {
            RecordOutcome out;
            if (!holder->service) {
              out.error = "NOT_RUNNING";
              return out;
            }
            const std::optional<std::string> text = ReadRecordText(file);
            if (!text) {
              out.error = "RECORD_NOT_OPENED";
              return out;
            }
            SyncHubService* service = holder->service.get();
            const crescent::sync::HubCall call = [service](const std::string& action, const std::string& args) { return service->Call(action, args); };
            const crescent::sync::PurgeResult result = crescent::sync::PurgeNow(*text, base::Time::Now().InMillisecondsSinceUnixEpoch(), call);
            out.error = result.error;
            out.changed = result.changed;
            out.purged = result.purged;
            out.apply_owed = result.apply_owed;
            for (const crescent::sync::PurgeWait& wait : result.waiting) {
              out.waiting.push_back({wait.profile, wait.reason, wait.devices, wait.nodes});
            }
            out.truncate_asked = TruncateLogsNow(first_look, purged_waiting, !result.purged.empty(), after_wait);
            // The writes are made in the order PurgeWrites() gives (profile_delete_policy.h): the marker that says these Profiles' logs are owed a truncation BEFORE the record (the record is what tells the
            // core they are purged, and nothing reports them again, so a crash between the two must leave the marker), then the record, then the truncation. The truncation runs once at every start in
            // any case.
            for (const PurgeStep step : PurgeWrites()) {
              switch (step) {
                case PurgeStep::kMarkerWritten:
                  if (!result.purged.empty() && !MarkPurgedOnDisk(deleted_file, result.purged)) {
                    LOG(ERROR) << "phone sync: the marker of a purge's logs could not be written; the logs are truncated at the next start";
                  }
                  break;
                case PurgeStep::kRecordWritten:
                  // Written if it changed, also when it failed: what did go through is in it.
                  if (result.changed) {
                    base::CreateDirectory(file.DirName());
                    out.wrote = base::ImportantFileWriter::WriteFileAtomically(file, result.record, "CrescentSyncPublished");
                  }
                  break;
                case PurgeStep::kLogsTruncated:
                  if (out.truncate_asked) {
                    // The bytes a purge removed are in the stores' free pages and write-ahead logs: the logs are truncated now (secure_delete is on for the files). Either store can refuse
                    // (TRUNCATE_FAILED): then the old frames are still in them, and the Profile stays on the host's list until both have said yes (tried again, after a wait).
                    out.truncate_failed = !ErrorOf(service->Call("truncateLogs", "{}")).empty();
                  }
                  break;
                case PurgeStep::kMarkerCleared:
                  break;  // the marker comes off the host's list in OnPurged, once both stores have said yes (CleanUpPurged)
              }
            }
            return out;
          },
          holder, first_look, purged_waiting, after_wait, deleted_file, Directory().AppendASCII(kPublishedFile)),
      base::BindOnce(&PhoneSync::OnPurged, weak_factory_.GetWeakPtr()));
}

void PhoneSync::OnPurged(RecordOutcome outcome) {
  Qa(base::DictValue().Set("event", "purge").Set("error", outcome.error));
  for (const PurgeHold& hold : outcome.waiting) {
    VLOG(1) << "phone sync: a deleted Profile is waiting: " << hold.reason << " (" << hold.devices.size() << " device(s), " << hold.nodes.size() << " node(s))";
  }
  if (!outcome.error.empty()) {
    LOG(WARNING) << "phone sync: the purge did not finish: " << outcome.error;
  } else if (view_.purge_holds != outcome.waiting) {
    // Kept whole in the status (the Profile, the reason, the devices and the tabs that hold it) so that Settings can name the computer or phone a purge waits for. Stored only.
    view_.purge_holds = outcome.waiting;
    Notify();
  }
  if (!outcome.purged.empty() || outcome.truncate_asked) {
    // A purged Profile is marked on the list and comes off it only when both stores have truncated their logs (a failed truncation leaves the old encrypted frames in them).
    bool changed = MarkPurged(&deleted_, outcome.purged);
    if (outcome.truncate_asked) {
      if (outcome.truncate_failed) {
        truncate_failures_ = std::min(truncate_failures_ + 1, 6);
        next_truncate_try_ = base::TimeTicks::Now() + base::Seconds(30) * (1 << truncate_failures_);
        LOG(WARNING) << "phone sync: a store's log could not be truncated after a purge; the Profile stays on the list and it is tried again";
      } else {
        truncate_failures_ = 0;
        truncated_since_start_ = true;
        changed = CleanUpPurged(&deleted_, true) || changed;
      }
    }
    if (changed) SaveDeletedList();
  }
  // A purge that moved a page of a kept Profile out of a deleted one asks for an apply round (no event from the Hub will); so does any error of a purge, since the page may have moved
  // before the answer was lost.
  if (outcome.apply_owed || !outcome.error.empty()) {
    apply_again_ = true;
  }
  FinishRecordOp();
}

void PhoneSync::Call(const std::string& action, const std::string& args_json, base::OnceCallback<void(std::string)> reply) {
  if (!holder_) {
    std::move(reply).Run("{\"error\":\"NOT_RUNNING\",\"ok\":false}");
    return;
  }
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](Holder* holder, std::string action, std::string args) { return holder->service ? holder->service->Call(action, args) : std::string("{\"error\":\"NOT_RUNNING\",\"ok\":false}"); },
                     holder_.get(), action, args_json),
      std::move(reply));
}

struct PhoneSync::BonjourState {
  bool registered = false;
  int error = 0;
};

void PhoneSync::RefreshBonjour() {
  if (!holder_) {
    return;
  }
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](Holder* holder) {
            BonjourState state;
            if (holder->service) {
              state.registered = holder->service->bonjour().registered();
              state.error = holder->service->bonjour().error();
            }
            return state;
          },
          holder_.get()),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, BonjourState state) {
            if (!self || self->view_.kind != View::Kind::kOn) {
              return;
            }
            if (self->view_.advertising != state.registered || self->view_.bonjour_error != state.error) {
              self->view_.advertising = state.registered;
              self->view_.bonjour_error = state.error;
              self->Notify();
            }
          },
          weak_factory_.GetWeakPtr()));
}

void PhoneSync::WatchNetwork(bool watch) {
  if (watch == watching_network_) return;
  watching_network_ = watch;
  if (watch) {
    net::NetworkChangeNotifier::AddNetworkChangeObserver(this);
    base::PowerMonitor::GetInstance()->AddPowerSuspendObserver(this);
    bonjour_retry_.Start(FROM_HERE, base::Minutes(5), base::BindRepeating(&PhoneSync::RetryBonjour, base::Unretained(this)));
    return;
  }
  net::NetworkChangeNotifier::RemoveNetworkChangeObserver(this);
  base::PowerMonitor::GetInstance()->RemovePowerSuspendObserver(this);
  bonjour_retry_.Stop();
}

void PhoneSync::RetryBonjour() {
  if (!holder_ || view_.kind != View::Kind::kOn) return;
  runner_->PostTask(FROM_HERE, base::BindOnce(
                                   [](Holder* holder) {
                                     if (holder->service) holder->service->RetryBonjour();
                                   },
                                   holder_.get()));
}

void PhoneSync::OnNetworkChanged(net::NetworkChangeNotifier::ConnectionType type) {
  ForgetFirewall();
  if (type == net::NetworkChangeNotifier::CONNECTION_NONE) return;
  CheckFirewall();
  RetryBonjour();
}

void PhoneSync::OnResume() {
  RetryBonjour();
}

void PhoneSync::Refresh() {
  if (view_.kind == View::Kind::kOn) {
    RefreshStatus();
    CheckFirewall();
  }
}

void PhoneSync::CheckFirewall() {
#if BUILDFLAG(IS_WIN)
  if (view_.kind != View::Kind::kOn || SyncQaRun(kQaSwitch)) {  // (a test run listens on this computer only)
    return;
  }
  base::ThreadPool::CreateCOMSTATaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN})
      ->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&firewall::CheckHub, view_.port),
                                   base::BindOnce(
                                       [](base::WeakPtr<PhoneSync> self, uint64_t number, firewall::Verdict verdict) {
                                         if (!self || self->view_.kind != View::Kind::kOn || !self->firewall_gate_.Current(number)) {
                                           return;
                                         }
                                         std::u16string line = firewall::Line(verdict);
                                         if (self->view_.firewall != line) {
                                           self->view_.firewall = std::move(line);
                                           self->Notify();
                                         }
                                       },
                                       weak_factory_.GetWeakPtr(), firewall_gate_.Begin()));
#endif
}

// The Hub or the network is another now: what was read of the firewall no longer says anything, and is not shown until it has been read again.
void PhoneSync::ForgetFirewall() {
#if BUILDFLAG(IS_WIN)
  firewall_gate_.Changed();
  if (view_.firewall.empty()) return;
  view_.firewall.clear();
  Notify();
#endif
}

void PhoneSync::RefreshStatus() {
  RefreshBonjour();  // the responder answers a moment after the request, and may change its mind later: this is read again when Settings opens and every ten seconds
  if (!device_labels_loaded_) {
    LoadDeviceLabels(base::BindOnce(&PhoneSync::RefreshStatus, weak_factory_.GetWeakPtr()));
    return;
  }
  Call("status", "{}", base::BindOnce(
                           [](base::WeakPtr<PhoneSync> self, std::string answer) {
                             if (!self) {
                               return;
                             }
                             // Who the Hub's members are now: a device that was removed leaves the sidebar's list at once, whatever the tree did (a revocation changes no tab).
                             // A status that could not be read (nullopt) hides the rows until the members are verified again: a device that may have been removed is not shown on a guess.
                             self->other_feed_->SetMembers(crescent::sync::OtherWritersOfStatus(answer, nullptr));
                             if (std::optional<Status> status = ParseStatus(answer)) {
                               // An approval's new device is named by what it said when it asked to join (phone_sync_model.h: NewDeviceAfterApproval); a device that left loses its name.
                               bool labels_changed = false;
                               for (auto it = self->labelling_.begin(); it != self->labelling_.end();) {
                                 const std::string id = NewDeviceAfterApproval(it->before, status->phones, self->device_labels_);
                                 if (!id.empty()) {
                                   // The order the devices joined in is kept with the name, so "iPhone (2)" is always the later one (phone_sync_model.h: DeviceLabel::joined).
                                   DeviceLabel label = it->label;
                                   label.joined = NextJoinedNumber(self->device_labels_);
                                   self->device_labels_[id] = std::move(label);
                                   labels_changed = true;
                                   it = self->labelling_.erase(it);
                                 } else if (++it->looks > 12) {
                                   it = self->labelling_.erase(it);
                                 } else {
                                   ++it;
                                 }
                               }
                               std::set<std::string> present;
                               for (const Device& device : status->phones) present.insert(device.id);
                               for (auto it = self->device_labels_.begin(); it != self->device_labels_.end();) {
                                 if (present.contains(it->first) || !self->labelling_.empty()) {
                                   ++it;
                                 } else {
                                   it = self->device_labels_.erase(it);
                                   labels_changed = true;
                                 }
                               }
                               if (labels_changed) self->SaveDeviceLabels();
                               LabelDevices(&status->phones, self->device_labels_);
                               bool same = self->view_.phones.size() == status->phones.size();
                               for (size_t i = 0; same && i < status->phones.size(); ++i) {
                                 same = self->view_.phones[i].id == status->phones[i].id && self->view_.phones[i].name == status->phones[i].name && self->view_.phones[i].platform == status->phones[i].platform && self->view_.phones[i].joined == status->phones[i].joined;
                               }
                               if (!same) {
                                 self->view_.phones = status->phones;
                                 self->Notify();
                               }
                             }
                           },
                           weak_factory_.GetWeakPtr()));
}

void PhoneSync::NoteApproved(const Request& request) {
  Approved approved;
  for (const Device& device : view_.phones) approved.before.insert(device.id);
  approved.label = {request.name, request.platform};
  labelling_.push_back(std::move(approved));
}

void PhoneSync::LoadDeviceLabels(base::OnceClosure then) {
  after_device_labels_.push_back(std::move(then));
  if (device_labels_loading_) {
    return;
  }
  device_labels_loading_ = true;
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce([](base::FilePath file) { return ReadSyncFile(file); }, Directory().AppendASCII("devices.json")),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, std::optional<std::string> text) {
            if (!self) {
              return;
            }
            self->device_labels_loading_ = false;
            self->device_labels_loaded_ = true;  // (a file that cannot be read gives a list with no names: the devices are then shown by their ids, as before)
            self->device_labels_ = text ? ParseDeviceLabels(*text) : DeviceLabels();
            self->PublishLabels();
            std::vector<base::OnceClosure> waiting = std::move(self->after_device_labels_);
            self->after_device_labels_.clear();
            for (base::OnceClosure& next : waiting) std::move(next).Run();
          },
          weak_factory_.GetWeakPtr()));
}

void PhoneSync::PublishLabels() {
  std::map<std::string, std::string> copy;
  for (const auto& [id, label] : device_labels_) copy[id] = Json(base::DictValue().Set("name", label.name).Set("platform", label.platform));
  base::AutoLock lock(label_box_->lock);
  label_box_->json = std::move(copy);
}

void PhoneSync::SaveDeviceLabels() {
  PublishLabels();
  runner_->PostTask(FROM_HERE, base::BindOnce(
                                   [](base::FilePath file, std::string text) {
                                     base::CreateDirectory(file.DirName());
                                     base::ImportantFileWriter::WriteFileAtomically(file, text, "CrescentSyncDevices");
                                   },
                                   Directory().AppendASCII("devices.json"), SerializeDeviceLabels(device_labels_)));
}

void PhoneSync::OnEvent(const std::string& kind, const std::string& json) {
  if (kind == "pairing" && link_state_ == LinkState::kWaiting) {
    // A request on the code made for a device of the same account (MintLinkCode; the Hub binds the code to the first device that uses it): the person is asked, in a window that opens by itself.
    if (std::optional<Request> request = ParseRequest(json)) {
      bool one_account = cloud::CloudAccount::SignedInProfilesShareOneAccount();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
      one_account = one_account || (QaTwoBrowserHub() && cloud::CloudAccount::SignedInPaths().empty());  // (a test run: nobody is signed in at all)
#endif
      if (!one_account) {
        // A Profile of another account signed in since the code was made: the Hub is the whole browser's, so this phone is not let in without the person. (Two Profiles signed in to the same account are fine.)
        ClearLink();
        view_.message = u"A phone signed in to your Crescent account asked to join, but a Profile here is signed in to another Crescent Cloud account. Sign out of Crescent Cloud in that Profile (nothing is deleted), then try again on the phone.";
        Qa(base::DictValue().Set("event", "link-refused"));
        if (PersonCodeIdle()) {
          Call("cancelPairing", "{}", base::BindOnce([](std::string) {}));
        }
        Notify();
        return;
      }
      link_device_ = request->device;
      if (TurnedAway(request->device)) {
        // The person turned it away: asking again does not bring the question back. (Which device it is is known only now: every Mac asks for its code under the same name.)
        Qa(base::DictValue().Set("event", "link-denied-again"));
        ClearLink();
        Notify();
        Call("deny", Json(base::DictValue().Set("pairingId", request->id)), base::BindOnce([](std::string) {}));
        return;
      }
      link_state_ = LinkState::kAsking;
      Qa(base::DictValue().Set("event", "link-asked"));
      view_.request = std::move(request);
      view_.message.clear();
      Notify();
    }
    return;
  }
  if (kind == "pairing") {
    // A request belongs to the code on screen. One that arrives after the code ended (a Cancel that the phone's request raced with) is for a pairing the Hub has dropped:
    // showing it would leave a prompt that can only fail.
    if (view_.pairing_url.empty()) {
      return;
    }
    if (std::optional<Request> request = ParseRequest(json)) {
      Qa(base::DictValue().Set("event", "request"));
      view_.request = std::move(request);
      Notify();
    }
  } else if (kind == "move") {
#if BUILDFLAG(IS_MAC)
    crescent::hub_move::HubMove::Get()->OnHubMoveEvent(json);  // a device of the account began, froze or ended a move of this Hub (SPEC 8.9)
#endif
  } else if (kind == "changed") {
    Qa(base::DictValue().Set("event", "changed"));
    ApplyRound();
  } else if (kind == "log") {
    VLOG(1) << "phone sync: " << json;
  }
}

void PhoneSync::NewPairingCode() {
  if (view_.kind != View::Kind::kOn || claim_gate_.resting()) {
    return;
  }
  // The Hub has one code at a time: the person's replaces a link code, and what is still on its way for that one changes nothing.
  if (link_state_ != LinkState::kNone) {
    replaced_link_ = true;
  }
  if (link_state_ == LinkState::kAsking) view_.request.reset();
  ClearLink();
  person_code_requested_ = true;
  const uint64_t generation = ++person_code_generation_;
  Call("pairingCode", "{}", base::BindOnce(
                                [](base::WeakPtr<PhoneSync> self, uint64_t generation, std::string answer) {
                                  if (!self) {
                                    return;
                                  }
                                  // A later click asked for another code (the Hub runs the calls in order, so that one is the Hub's): this
                                  // answer is shown nowhere and ends nothing.
                                  if (generation != self->person_code_generation_) {
                                    return;
                                  }
                                  self->person_code_requested_ = false;
                                  if (std::optional<std::string> url = ParsePairingUrl(answer)) {
                                    self->replaced_link_ = false;  // the person's code is the Hub's now
                                    self->view_.pairing_url = *url;
                                    self->view_.message.clear();
                                    self->Qa(base::DictValue().Set("event", "pairing-url"));
                                    self->QaSecret(base::DictValue().Set("event", "pairing-url").Set("url", *url));
                                    // The code ends at the Hub's wall-clock deadline. The timer only wakes this up to look: a Mac that slept through the deadline is caught when it wakes.
                                    const std::optional<int64_t> expires = ParsePairingExpiry(answer);
                                    self->pairing_expires_ = expires ? base::Time::FromMillisecondsSinceUnixEpoch(*expires) : base::Time::Now() + kPairingCodeLife;
                                    self->pairing_expiry_.Start(FROM_HERE, base::Seconds(5), base::BindRepeating(&PhoneSync::CheckPairingExpiry, base::Unretained(self.get())));
                                  } else {
                                    self->view_.message = ErrorText(ErrorOf(answer));
                                    // No code of the person's came: a link code it was meant to replace may still be the Hub's. End it.
                                    if (self->replaced_link_ && self->PersonCodeIdle()) {
                                      self->Call("cancelPairing", "{}", base::BindOnce([](std::string) {}));
                                    }
                                    self->replaced_link_ = false;
                                  }
                                  self->Notify();
                                },
                                weak_factory_.GetWeakPtr(), generation));
}

void PhoneSync::CheckPairingExpiry() {
  const base::Time now = base::Time::Now();
  if (link_state_ == LinkState::kWaiting && now >= link_expires_) {
    EndLinkCode(link_attempt_);
  }
  if (link_state_ == LinkState::kAsking && now >= link_asks_until_) {
    // The Hub would refuse it by now; the device asks again by itself.
    WithdrawLinkRequest();
  }
  if (!view_.pairing_url.empty() && now >= pairing_expires_) {
    view_.message = ErrorText("CODE_EXPIRED");
    CancelPairing();
  }
  if (view_.pairing_url.empty() && link_state_ == LinkState::kNone) {
    pairing_expiry_.Stop();
  }
}

void PhoneSync::MintLinkCode(const std::string& phone_name, base::OnceCallback<void(uint64_t, std::optional<std::string>)> done) {
  if (view_.kind != View::Kind::kOn || !PersonCodeIdle() || link_state_ != LinkState::kNone || Resting()) {
    std::move(done).Run(0, std::nullopt);
    return;
  }
  if (!view_.kit.empty()) {
    // The vault takes no second device before its Recovery Kit is saved (SPEC 9.4).
    view_.message = base::UTF8ToUTF16(phone_name) + u", signed in to your Crescent account, wants to sync. Save the Recovery Kit first.";
    Notify();
    std::move(done).Run(0, std::nullopt);
    return;
  }
  const uint64_t attempt = ++last_link_attempt_;
  link_attempt_ = attempt;
  link_state_ = LinkState::kMinting;  // held from now, so a second look cannot make another
  Call("pairingCode", "{}", base::BindOnce(
                                [](base::WeakPtr<PhoneSync> self, uint64_t attempt, base::OnceCallback<void(uint64_t, std::optional<std::string>)> done, std::string answer) {
                                  if (!self) {
                                    std::move(done).Run(attempt, std::nullopt);
                                    return;
                                  }
                                  std::optional<std::string> url = ParsePairingUrl(answer);
                                  if (self->link_attempt_ != attempt) {
                                    // The person asked for a code of their own meanwhile (it came after this one, so it is the Hub's now), or phone
                                    // sync stopped. Nothing to hand out.
                                    std::move(done).Run(attempt, std::nullopt);
                                    return;
                                  }
                                  if (!url) {
                                    self->ClearLink();
                                    std::move(done).Run(attempt, std::nullopt);
                                    return;
                                  }
                                  self->link_state_ = LinkState::kWaiting;
                                  self->link_expires_ = base::Time::Now() + cloud::kLinkCodeLife;
                                  const std::optional<int64_t> ends = ParsePairingExpiry(answer);
                                  self->link_asks_until_ = ends ? base::Time::FromMillisecondsSinceUnixEpoch(*ends) : base::Time::Now() + kPairingCodeLife;
                                  self->Qa(base::DictValue().Set("event", "link-code"));
                                  if (!self->pairing_expiry_.IsRunning()) {
                                    self->pairing_expiry_.Start(FROM_HERE, base::Seconds(5), base::BindRepeating(&PhoneSync::CheckPairingExpiry, base::Unretained(self.get())));
                                  }
                                  std::move(done).Run(attempt, std::move(url));
                                },
                                weak_factory_.GetWeakPtr(), attempt, std::move(done)));
}

void PhoneSync::EndLinkCode(uint64_t attempt) {
  if (attempt == 0 || attempt != link_attempt_ || link_state_ == LinkState::kApproving) {
    return;  // another attempt's, already ended, or a phone is being approved on it (it proved it had the code)
  }
  if (link_state_ == LinkState::kAsking) {
    WithdrawLinkRequest();
    return;
  }
  const bool handed_out = link_state_ == LinkState::kWaiting;
  ClearLink();
  if (handed_out && PersonCodeIdle()) {
    Qa(base::DictValue().Set("event", "link-code-ended"));
    Call("cancelPairing", "{}", base::BindOnce([](std::string) {}));
  }
}

void PhoneSync::ClearLink() {
  link_state_ = LinkState::kNone;
  link_attempt_ = 0;
}

void PhoneSync::WithdrawLinkRequest() {
  if (link_state_ != LinkState::kAsking) return;
  ClearLink();
  view_.request.reset();
  Qa(base::DictValue().Set("event", "link-withdrawn"));
  Notify();
  if (PersonCodeIdle()) Call("cancelPairing", "{}", base::BindOnce([](std::string) {}));
}

namespace {
// Tests with two browsers on one computer have no hand to press the window's buttons: --crescent-join-prompt-qa=allow (or deny) answers it a moment after it opens. On Windows the window is made as always and
// its own button is pressed, and the trace says whether that could be done; on a Mac the answer is given without the window. Like the other QA switches, never in an official (release) build, and only with
// --use-mock-keychain, under which no vault made with the real Keychain opens.
std::optional<bool> QaJoinAnswer() {
  if (!SyncQaRun("crescent-join-prompt-qa")) return std::nullopt;
  return base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII("crescent-join-prompt-qa") == "allow";
}
}  // namespace

void PhoneSync::UpdateJoinPrompt() {
  const std::string wanted = link_state_ == LinkState::kAsking && view_.request && !shut_down_ ? view_.request->id : std::string();
  if (wanted == prompt_shown_) return;
  prompt_shown_ = wanted;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  CloseJoinPrompt();
#endif
  if (wanted.empty()) return;
  const std::optional<bool> qa = QaJoinAnswer();
#if !BUILDFLAG(IS_WIN)
  if (qa) base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&PhoneSync::AnswerJoinPrompt, weak_factory_.GetWeakPtr(), wanted, *qa), base::Seconds(1));
#endif
  const AskToJoin ask = AskToJoinText(*view_.request);
  auto answer = base::BindOnce(&PhoneSync::AnswerJoinPrompt, weak_factory_.GetWeakPtr(), wanted);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  ShowJoinPrompt(ask.title, ask.text, std::move(answer));
#if BUILDFLAG(IS_WIN)
  if (qa) {
    // (Two seconds: a dialog takes no press in the first moment it is on screen.)
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(
                                                                           [](base::WeakPtr<PhoneSync> self, std::string id, bool allow) {
                                                                             if (!self || self->prompt_shown_ != id) return;
                                                                             self->Qa(base::DictValue().Set("event", "join-prompt").Set("made", PressJoinPromptButton(allow) ? 1 : 0));
                                                                           },
                                                                           weak_factory_.GetWeakPtr(), wanted, *qa), base::Seconds(2));
  }
#endif
#else
  chrome::ShowQuestionMessageBoxAsync(gfx::NativeWindow(), ask.title, ask.text + u"\n\nAllow it?",
                                      base::BindOnce([](base::OnceCallback<void(bool)> answer, chrome::MessageBoxResult result) {
                                        std::move(answer).Run(result == chrome::MESSAGE_BOX_RESULT_YES);
                                      }, std::move(answer)));
#endif
}

void PhoneSync::AnswerJoinPrompt(std::string id, bool allow) {
  // (Settings may have answered it, or the request may have ended, while the window was on screen.)
  if (link_state_ != LinkState::kAsking || !view_.request || view_.request->id != id) return;
  if (allow) Approve();
  else Deny();
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
// ---- The Hub of a test with two browsers (phone_sync_qa.h) ----

void PhoneSync::StartQaHub() {
  if (qa_hub_timer_.IsRunning() || !QaTwoBrowserHub() || !SyncQaRun(kQaEditsSwitch)) return;
  qa_hub_timer_.Start(FROM_HERE, base::Seconds(1), base::BindRepeating(&PhoneSync::QaHubStep, base::Unretained(this)));
}

void PhoneSync::QaHubStep() {
  if (shut_down_ || qa_hub_reading_) return;
  if (view_.kind == View::Kind::kOn && holder_ && !labelling_.empty()) RefreshStatus();  // (nothing here opens Settings, which would look for the new device's name)
  qa_hub_reading_ = true;
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](base::FilePath file) {
            std::string text;
            if (!base::ReadFileToString(file, &text) || !base::DeleteFile(file)) return std::string();
            return text;
          },
          SyncQaFile(kQaEditsSwitch, "hub-edits.json")),
      base::BindOnce(&PhoneSync::OnQaHubEdits, weak_factory_.GetWeakPtr()));
}

void PhoneSync::OnQaHubEdits(std::string text) {
  qa_hub_reading_ = false;
  if (shut_down_) return;
  if (std::optional<base::Value> read = base::JSONReader::Read(text, base::JSON_PARSE_RFC); read && read->is_list()) {
    for (base::Value& edit : read->GetList()) qa_hub_edits_.Append(std::move(edit));
  }
  // In order: one that cannot be made yet holds the rest back until the next look.
  while (!qa_hub_edits_.empty()) {
    const base::DictValue* edit = qa_hub_edits_[0].GetIfDict();
    if (edit && !MakeQaHubEdit(*edit)) break;
    qa_hub_edits_.erase(qa_hub_edits_.begin());
  }
  WriteQaHubState();
}

// False: it cannot be made yet.
bool PhoneSync::MakeQaHubEdit(const base::DictValue& edit) {
  const auto text = [&edit](const char* key) {
    const std::string* value = edit.FindString(key);
    return value ? *value : std::string();
  };
  const std::string op = text("op");
  if (op == "turn-on") {
    if (view_.kind == View::Kind::kOff) TurnOn();
    return true;
  }
  if (view_.kind != View::Kind::kOn || !holder_) return false;
  if (op == "answer") {
    // What the person does in Settings with a held removal.
    for (const mass_removal::Held& held : std::vector<mass_removal::Held>(view_.held)) {
      if (held.profile == text("profile")) AnswerHeld(held, edit.FindBool("remove").value_or(false));
    }
    return true;
  }
  if (op == "new-profile") {
    ProfileManager::CreateMultiProfileAsync(u"QA second Profile", profiles::GetPlaceholderAvatarIndex(), /*is_hidden=*/false, base::BindOnce([](Profile* profile) {
      if (profile) profiles::OpenBrowserWindowForProfile(base::DoNothing(), /*always_create=*/false, /*is_new_profile=*/false, /*open_command_line_urls=*/false, profile);
    }));
    return true;
  }
  if (op == "confirm-kit") {
    if (!view_.kit.empty()) ConfirmKit();
    return true;
  }
  if (!view_.kit.empty()) return false;
  if (op == "pair") {
    MintLinkCode("Test computer", base::BindOnce(
                                      [](base::WeakPtr<PhoneSync> self, uint64_t, std::optional<std::string> url) {
                                        if (self && url) self->QaSecret(base::DictValue().Set("event", "pairing-url").Set("url", *url));
                                      },
                                      weak_factory_.GetWeakPtr()));
    return true;
  }
  // A change to the library, made when nothing else reads or writes it.
  if (!profile_folders_loaded_ || !node_ids_loaded_ || applying_ || record_commit_pending_) return false;
  const std::set<std::string> excluded = ExcludedFolders();
  std::map<std::string, std::string> seen;
  const crescent::sync::PublishSnapshot snapshot = CollectPublishSnapshot(&seen, &node_ids_, nullptr, &excluded);
  if (op == "move-space") {
    if (!QaMoveSpace(edit, node_ids_, profile_folders_)) LOG(WARNING) << "phone sync QA: a Space could not be moved";
    return true;
  }
  crescent::sync::ApplyAction action = QaEditAction(edit);
  // In the Profile the change names, else the first.
  for (const auto& node : snapshot.nodes) {
    if (action.profile.empty() && node.type == "profile") action.profile = node.id;
  }
  if (action.profile.empty()) return false;
  crescent::sync::ApplyPlan plan;
  plan.actions.push_back(std::move(action));
  size_t refused = 0;
  const std::vector<bool> done = ApplyToBrowser(plan, snapshot, &node_ids_, &excluded, &refused, nullptr, static_cast<size_t>(-1), removals::Why::kPersonDeleted);  // (the QA edits stand for the person: a removal is a deletion with a marker)
  if (std::find(done.begin(), done.end(), true) != done.end()) FlushPinSync();
  else LOG(WARNING) << "phone sync QA: a change could not be made: " << op;
  SaveNodeIds();
  return true;
}

void PhoneSync::WriteQaHubState() {
  if (!base::CommandLine::ForCurrentProcess()->HasSwitch(kQaStateSwitch)) return;
  const base::FilePath file = SyncQaFile(kQaStateSwitch, "hub-state.json");
  if (file.empty() || view_.kind != View::Kind::kOn || !profile_folders_loaded_ || !node_ids_loaded_ || applying_ || record_commit_pending_) return;
  const std::set<std::string> excluded = ExcludedFolders();
  std::map<std::string, std::string> seen;
  const crescent::sync::PublishSnapshot snapshot = CollectPublishSnapshot(&seen, &node_ids_, nullptr, &excluded);
  base::ListValue nodes;
  for (const auto& node : snapshot.nodes) {
    if (!IsQaTracedNode(node.type)) continue;
    nodes.Append(base::DictValue().Set("id", node.id).Set("type", node.type).Set("parent", node.parent).Set("name", node.name).Set("url", node.url).Set("title", node.title));
  }
  base::ListValue devices;
  for (const Device& device : view_.phones) devices.Append(base::DictValue().Set("name", device.name).Set("platform", device.platform));
  base::ListValue held;
  for (const mass_removal::Held& one : view_.held) {
    held.Append(base::DictValue().Set("profile", one.profile).Set("removed", static_cast<int>(one.removed)));
  }
  std::string state = Json(base::DictValue().Set("nodes", std::move(nodes)).Set("devices", std::move(devices)).Set("held", std::move(held)));
  if (state == qa_hub_state_) return;
  qa_hub_state_ = state;
  runner_->PostTask(FROM_HERE, base::BindOnce(
                                   [](base::FilePath file, std::string state) { base::ImportantFileWriter::WriteFileAtomically(file, state, "CrescentSyncQa"); }, file,
                                   std::move(state)));
}
#endif

bool PhoneSync::TurnedAway(const std::string& device) const {
  const auto away = turned_away_.find(device);
  return away != turned_away_.end() && base::TimeTicks::Now() < away->second.until;
}

bool PhoneSync::AnyTurnedAway() const {
  return std::ranges::any_of(turned_away_, [](const auto& entry) { return base::TimeTicks::Now() < entry.second.until; });
}

void PhoneSync::LetTurnedAwayAsk() {
  turned_away_.clear();
  view_.message.clear();
  Notify();
}

void PhoneSync::AutoApprove(Request request, uint64_t attempt, int tries) {
  if (claim_gate_.resting()) {  // nobody is enrolled while the Hub is looked into: a moment later
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&PhoneSync::AutoApprove, weak_factory_.GetWeakPtr(), std::move(request), attempt, tries), base::Seconds(2));
    return;
  }
  const std::string args = Json(base::DictValue().Set("pairingId", request.id));
  Call("approve", args, base::BindOnce(
                            [](base::WeakPtr<PhoneSync> self, Request request, uint64_t attempt, int tries, std::string answer) {
                              // Only for the attempt still in hand: once the person showed a code of their own, or phone sync stopped, nothing here
                              // may retry, cancel or report.
                              if (!self || self->link_attempt_ != attempt || self->link_state_ != LinkState::kApproving) {
                                return;
                              }
                              const std::string error = ErrorOf(answer);
                              if (!error.empty() && IsRetryable(error) && tries < 3) {
                                // Only for the moment (the journal was busy): the pairing is unchanged in the Hub, so try again shortly.
                                base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
                                    FROM_HERE, base::BindOnce(&PhoneSync::AutoApprove, self, std::move(request), attempt, tries + 1), base::Seconds(2));
                                return;
                              }
                              self->ClearLink();
                              const std::u16string name = request.name.empty() ? u"A phone" : base::UTF8ToUTF16(request.name);
                              if (error.empty()) {
                                self->NoteApproved(request);
                                self->view_.message = name + u" joined.";
                                self->Qa(base::DictValue().Set("event", "linked"));
                                self->RefreshStatus();
                              } else {
                                self->view_.message = ErrorText(error);
                                self->Qa(base::DictValue().Set("event", "link-failed").Set("error", error));
                                if (self->PersonCodeIdle()) {
                                  self->Call("cancelPairing", "{}", base::BindOnce([](std::string) {}));
                                }
                              }
                              self->Notify();
                            },
                            weak_factory_.GetWeakPtr(), std::move(request), attempt, tries));
}

void PhoneSync::CancelPairing() {
  pairing_expiry_.Stop();
  const bool had_code = !view_.pairing_url.empty() || view_.request;
  if (link_state_ == LinkState::kAsking) ClearLink();
  view_.pairing_url.clear();
  view_.request.reset();
  Notify();
  if (had_code) {
    // The code ends in the Hub as well, so a phone that scanned or copied it is refused and a request nobody decided is dropped.
    Call("cancelPairing", "{}", base::BindOnce([](std::string) {}));
  }
}

void PhoneSync::Approve() {
  if (!view_.request || claim_gate_.resting()) {  // (the request stays, to be allowed a moment later)
    return;
  }
  if (link_state_ == LinkState::kAsking) {
    link_state_ = LinkState::kApproving;
    turned_away_.erase(link_device_);
    Request allowed = std::move(*view_.request);
    view_.request.reset();
    Notify();
    AutoApprove(std::move(allowed), link_attempt_, 0);
    return;
  }
  const std::u16string name = base::UTF8ToUTF16(view_.request->name);
  const Request request = *view_.request;
  const std::string args = Json(base::DictValue().Set("pairingId", view_.request->id));
  Call("approve", args, base::BindOnce(
                            [](base::WeakPtr<PhoneSync> self, std::u16string name, Request request, std::string answer) {
                              if (!self) {
                                return;
                              }
                              const std::string error = ErrorOf(answer);
                              // A failure that is only for the moment (the journal was busy, the Hub could not be reached) leaves the pairing as it was in the Hub: its request stays here, to approve again.
                              // A failure to save may have reset the pairing (the store is read again), and nothing says which: that ends the code, and the person makes a new one.
                              if (!error.empty() && IsRetryable(error)) {
                                self->view_.message = ErrorText(error);
                                self->Notify();
                                return;
                              }
                              self->view_.request.reset();
                              if (error.empty()) {
                                self->view_.pairing_url.clear();
                                self->pairing_expiry_.Stop();
                                self->view_.message = (name.empty() ? u"Phone" : name) + u" is paired.";
                                self->NoteApproved(request);
                                self->Qa(base::DictValue().Set("event", "approved"));
                                self->RefreshStatus();
                              } else {
                                // The Hub drops the pairing when an approval fails for good, so the code on screen would be one no phone can use: it ends here as well.
                                self->view_.message = ErrorText(error) + u" That pairing code has ended; show a new one.";
                                self->Qa(base::DictValue().Set("event", "approve-failed").Set("error", error));
                                self->CancelPairing();
                                return;
                              }
                              self->Notify();
                            },
                            weak_factory_.GetWeakPtr(), name, request));
}

void PhoneSync::Deny() {
  if (!view_.request) {
    return;
  }
  const std::string args = Json(base::DictValue().Set("pairingId", view_.request->id));
  if (link_state_ == LinkState::kAsking) {
    AwayDevice& away = turned_away_[link_device_];
    away.until = base::TimeTicks::Now() + TurnedAwayFor(++away.times);
    ClearLink();
    Qa(base::DictValue().Set("event", "link-denied"));
  }
  view_.request.reset();
  view_.pairing_url.clear();  // a denial ends the code in the Hub: the QR code would show something no phone can use
  pairing_expiry_.Stop();
  view_.message = u"The device was turned away.";
  Notify();
  Call("deny", args, base::BindOnce([](std::string) {}));
}

namespace {
class KitFileSaver final : public ui::SelectFileDialog::Listener {
 public:
  KitFileSaver(content::WebContents* contents, std::string kit,
               base::RepeatingCallback<std::string()> read_kit,
               base::OnceCallback<bool()> still_authorized,
               base::OnceCallback<void(KitFileResult)> done)
      : contents_(contents->GetWeakPtr()), kit_(std::move(kit)), read_kit_(std::move(read_kit)),
        still_authorized_(std::move(still_authorized)), done_(std::move(done)),
        dialog_(ui::SelectFileDialog::Create(this, std::make_unique<ChromeSelectFilePolicy>(contents))) {}

  void Show(gfx::NativeWindow parent) {
    if (!dialog_) return Finish(KitFileResult::kFailed);
    ui::SelectFileDialog::FileTypeInfo type;
    type.extensions = {{FILE_PATH_LITERAL("txt")}};
    type.include_all_files = false;
    const auto path = DownloadPrefs::FromBrowserContext(contents_->GetBrowserContext())->SaveFilePath()
                          .AppendASCII("Crescent Recovery Kit.txt");
    dialog_->SelectFile(ui::SelectFileDialog::SELECT_SAVEAS_FILE, u"Save Recovery Kit",
                        path, &type, 1, FILE_PATH_LITERAL("txt"), parent);
  }

 private:
  ~KitFileSaver() override {
    if (dialog_) dialog_->ListenerDestroyed();
  }
  void FileSelectionCanceled() override { Finish(KitFileResult::kCancelled); }
  void FileSelected(const ui::SelectedFileInfo& file, int) override {
    if (!contents_ || !std::move(still_authorized_).Run() ||
        read_kit_.Run() != kit_) return Finish(KitFileResult::kFailed);
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
        base::BindOnce([](base::FilePath path, std::string kit) {
          // An owner-only temporary file of its own, replaced onto the chosen path.
          return crescent::SaveToUserPath(path, kit)
                     ? KitFileResult::kSaved : KitFileResult::kFailed;
        }, file.file_path, std::move(kit_)),
        base::BindOnce(&KitFileSaver::Finish, base::Unretained(this)));
  }
  void Finish(KitFileResult result) {
    auto done = std::move(done_);
    delete this;
    std::move(done).Run(result);
  }
  base::WeakPtr<content::WebContents> contents_;
  std::string kit_;
  base::RepeatingCallback<std::string()> read_kit_;
  base::OnceCallback<bool()> still_authorized_;
  base::OnceCallback<void(KitFileResult)> done_;
  scoped_refptr<ui::SelectFileDialog> dialog_;
};
}  // namespace

void SaveRecoveryKitFile(content::WebContents* contents, gfx::NativeWindow parent,
                         base::OnceCallback<bool()> still_authorized,
                         base::OnceCallback<void(KitFileResult)> done) {
  SaveRecoveryKitFile(contents, parent, base::BindRepeating([]() {
    auto host = PhoneSync::Get()->view();
    return host.kind == View::Kind::kOn ? std::move(host.kit) : std::string();
  }), std::move(still_authorized), std::move(done));
}

void SaveRecoveryKitFile(content::WebContents* contents, gfx::NativeWindow parent,
                         base::RepeatingCallback<std::string()> read_kit,
                         base::OnceCallback<bool()> still_authorized,
                         base::OnceCallback<void(KitFileResult)> done) {
  static bool saving = false;  // UI sequence, one panel for this browser.
  std::string kit = read_kit.Run();
  if (saving || !contents || !parent || kit.empty()) {
    std::move(done).Run(KitFileResult::kFailed);
    return;
  }
  saving = true;
  auto* saver = new KitFileSaver(contents, std::move(kit), std::move(read_kit), std::move(still_authorized),
      base::BindOnce([](base::OnceCallback<void(KitFileResult)> done, KitFileResult result) {
        saving = false;
        std::move(done).Run(result);
      }, std::move(done)));
  saver->Show(parent);
}

namespace {
// The kit written into `folder` under the first name nothing has (recovery_kit_name.h). The name is reserved first by creating the file exclusively (it fails when anything is there, a
// symbolic link included, so no file of the person's is ever replaced), then the kit takes the reserved file's place whole through the temporary file of crescent::SaveToUserPath, which
// makes it owner-only. On any failure the empty file this call reserved is removed again. Empty when nothing was written (the folder is not there or cannot be written to).
base::FilePath WriteKitToFolder(const base::FilePath& folder, const std::string& kit) {
  for (int attempt = 1; attempt <= kKitDownloadAttempts; ++attempt) {
    const base::FilePath path = folder.AppendASCII(KitDownloadName(attempt));
    base::File reserved(path, base::File::FLAG_CREATE | base::File::FLAG_WRITE);
    if (!reserved.IsValid()) {
      if (reserved.error_details() == base::File::FILE_ERROR_EXISTS) continue;
      return base::FilePath();
    }
    reserved.Close();
    if (crescent::SaveToUserPath(path, kit)) return path;
    base::DeleteFile(path);
    return base::FilePath();
  }
  return base::FilePath();
}
}  // namespace

void DownloadRecoveryKitFile(content::WebContents* contents,
                             base::OnceCallback<bool()> still_authorized,
                             base::OnceCallback<void(KitFileResult, base::FilePath)> done) {
  DownloadRecoveryKitFile(contents, base::BindRepeating([]() {
    auto host = PhoneSync::Get()->view();
    return host.kind == View::Kind::kOn ? std::move(host.kit) : std::string();
  }), std::move(still_authorized), std::move(done));
}

void DownloadRecoveryKitFile(content::WebContents* contents,
                             base::RepeatingCallback<std::string()> read_kit,
                             base::OnceCallback<bool()> still_authorized,
                             base::OnceCallback<void(KitFileResult, base::FilePath)> done) {
  std::string kit = read_kit.Run();
  if (!contents || kit.empty() || !std::move(still_authorized).Run()) {
    std::move(done).Run(KitFileResult::kFailed, base::FilePath());
    return;
  }
  const base::FilePath folder = DownloadPrefs::FromBrowserContext(contents->GetBrowserContext())->DownloadPath();
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
      base::BindOnce(&WriteKitToFolder, folder, std::move(kit)),
      base::BindOnce([](base::OnceCallback<void(KitFileResult, base::FilePath)> done, base::FilePath path) {
        std::move(done).Run(path.empty() ? KitFileResult::kFailed : KitFileResult::kSaved, path);
      }, std::move(done)));
}

void PhoneSync::ConfirmKit() {
  ConfirmKitWithReply({});
}

void PhoneSync::ConfirmKitWithReply(base::OnceCallback<void(bool)> done) {
  if (confirming_kit_ && !stopping_) {
    // A second confirmation (Welcome and Settings, or a double click) waits for the first one's outcome instead of being told "not saved" now.
    if (done) kit_waiters_.push_back(std::move(done));
    return;
  }
  if (stopping_ || view_.kind != View::Kind::kOn || view_.kit.empty()) {
    if (done) std::move(done).Run(view_.kind == View::Kind::kOn && view_.recovery_kit_saved);
    return;
  }
  confirming_kit_ = true;
  Call("confirmKit", "{}", base::BindOnce(
                               [](base::WeakPtr<PhoneSync> self, base::OnceCallback<void(bool)> done,
                                  std::string answer) {
                                 if (!self) {
                                   return;
                                 }
                                 self->confirming_kit_ = false;
                                 const bool saved = ErrorOf(answer).empty();
                                 if (saved) {
                                   self->view_.kit.clear();
                                   self->view_.recovery_kit_saved = true;
                                 } else {
                                   self->view_.message = ErrorText(ErrorOf(answer));
                                 }
                                 self->Notify();
                                 std::vector<base::OnceCallback<void(bool)>> waiters;
                                 waiters.swap(self->kit_waiters_);
                                 if (done) std::move(done).Run(saved);
                                 for (auto& waiter : waiters) std::move(waiter).Run(saved);
                               },
                               weak_factory_.GetWeakPtr(), std::move(done)));
}

namespace {
// One command on the Hub's journal: `op` made by the person (their VPN choice), with the answer's success handed on.
std::string SettingsCommand(base::DictValue op, const char* surface = "hub-route") {
  base::ListValue ops;
  ops.Append(std::move(op));
  return Json(base::DictValue().Set("command", base::DictValue().Set("actor", base::DictValue().Set("type", "user").Set("name", surface)).Set("ops", std::move(ops))));
}
void ReplyWithSuccess(base::OnceCallback<void(bool)> done, std::string answer) {
  std::move(done).Run(ErrorOf(answer).empty());
}
}  // namespace

void PhoneSync::PublishVpnRoute(const std::string& provider, const std::string& host, base::OnceCallback<void(bool)> done) {
  if (view_.kind != View::Kind::kOn) {
    std::move(done).Run(false);
    return;
  }
  Call("command",
       SettingsCommand(base::DictValue()
                           .Set("op", "collection.put")
                           .Set("collection", "settings")
                           .Set("key", "hub.vpn")
                           .Set("value", base::DictValue().Set("v", 1).Set("provider", provider).Set("host", host))
                           .Set("scope", "all")),
       base::BindOnce(&ReplyWithSuccess, std::move(done)));
}

void PhoneSync::PublishHubMac() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (view_.kind != View::Kind::kOn || hub_mac_publishing_ || !holder_ || claim_gate_.resting()) return;
  Profile* profile = nullptr;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  profile = QaHubProfile();  // (a test run, where nobody is signed in)
#endif
  // The Profile that hosts the Hub is the one the account is signed in on; with none signed in, or Profiles of different accounts, nothing is said (a joined Mac then does not link by itself).
  // Two Profiles signed in to the same account: the account's Profile when it hosts the Hub, else the first by folder name that the Hub publishes and has.
  // A Profile the Hub leaves out (another account's library, a held pair) is never named: a joined computer could not link to it.
  std::map<std::string, std::string> hosts;  // folder -> Hub id
  if (profile) {
    hosts[profile->GetPath().BaseName().AsUTF8Unsafe()] = ProfileSyncIdOf(profile->GetPrefs());
  } else {
    if (!cloud::CloudAccount::SignedInProfilesShareOneAccount()) return;
    auto* manager = g_browser_process->profile_manager();
    if (!manager) return;
    for (const base::FilePath& path : cloud::CloudAccount::SignedInPaths(/*include_signing_out=*/false)) {
      Profile* candidate = manager->GetProfileByPath(path);
      auto* candidate_account = candidate ? cloud::CloudAccount::ForProfile(candidate) : nullptr;
      if (!candidate_account || !candidate_account->IsOnboardingHost()) continue;
      hosts[candidate->GetPath().BaseName().AsUTF8Unsafe()] = ProfileSyncIdOf(candidate->GetPrefs());
    }
  }
  std::vector<std::string> candidates = crescent::mac_sync::HubMacCandidates(hosts, ExcludedFolders());
  // The account's Profile (cloud_account_policy.h: AccountProfileFolder), the same one sync uses, comes before the others that may stand in for it.
  if (const auto first = hosts.find(cloud::CloudAccount::AccountProfilePath().BaseName().AsUTF8Unsafe()); first != hosts.end()) {
    std::ranges::stable_partition(candidates, [&first](const std::string& id) { return id == first->second; });
  }
  if (candidates.empty()) return;
  const std::string name = crescent::ComputerName();
  // (the first one that could be named is named already: there is nothing to look for in the tree)
  if (const auto first = crescent::mac_sync::MakeHubMacValue(candidates.front(), name); first && first->profile + "\n" + first->name == hub_mac_written_) return;
  hub_mac_publishing_ = true;
  // Named only once the Hub's tree has it: a Profile that has not been sent yet is one a joined computer cannot link to.
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](Holder* holder, std::vector<std::string> candidates) {
        if (!holder->service) return std::string();
        return crescent::mac_sync::HubMacProfile(candidates, crescent::sync::HubNodesOfAnswer(holder->service->Call("tree", "{}")));
      }, holder_.get(), candidates),
      base::BindOnce(&PhoneSync::WriteHubMac, weak_factory_.GetWeakPtr(), claim_gate_.generation(), name));
#endif
}

void PhoneSync::WriteHubMac(uint64_t hub_generation, std::string name, std::string profile) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (profile.empty() || view_.kind != View::Kind::kOn || !holder_ || hub_generation != claim_gate_.generation()) {
    hub_mac_publishing_ = false;
    hub_mac_looks_ = 0;  // (asked again at the next look)
    return;
  }
  const auto value = crescent::mac_sync::MakeHubMacValue(profile, name);
  if (!value || value->profile + "\n" + value->name == hub_mac_written_) {
    hub_mac_publishing_ = false;
    return;
  }
  std::string wanted = value->profile + "\n" + value->name;
  Call("command",
       SettingsCommand(base::DictValue()
                           .Set("op", "collection.put")
                           .Set("collection", "settings")
                           .Set("key", "hub.mac")
                           .Set("value", base::DictValue().Set("v", 1).Set("profile", value->profile).Set("name", value->name))
                           .Set("scope", "all"),
                       "hub-mac"),
       base::BindOnce(
           [](base::WeakPtr<PhoneSync> self, std::string wanted, std::string answer) {
             if (!self) return;
             self->hub_mac_publishing_ = false;
             if (ErrorOf(answer).empty()) {
               self->hub_mac_written_ = std::move(wanted);
               self->Qa(base::DictValue().Set("event", "hub-mac").Set("state", "written"));
             }
           },
           weak_factory_.GetWeakPtr(), std::move(wanted)));
#endif
}

void PhoneSync::RetractVpnRoute(base::OnceCallback<void(bool)> done) {
  if (view_.kind != View::Kind::kOn) {
    std::move(done).Run(false);
    return;
  }
  Call("command", SettingsCommand(base::DictValue().Set("op", "collection.delete").Set("collection", "settings").Set("key", "hub.vpn")),
       base::BindOnce(&ReplyWithSuccess, std::move(done)));
}

void PhoneSync::Revoke(const std::string& device) {
  // Which device is said by name: the list is read now, before the Hub's answer takes it out of the list.
  Device removed{.id = device};
  for (const Device& listed : view_.phones) {
    if (listed.id == device) removed = listed;
  }
  Call("revoke", Json(base::DictValue().Set("device", device)), base::BindOnce(
                                                                  [](base::WeakPtr<PhoneSync> self, Device removed, std::vector<Device> listed, std::string answer) {
                                                                    if (!self) {
                                                                      return;
                                                                    }
                                                                    const std::string error = ErrorOf(answer);
                                                                    self->view_.message = error.empty() ? RemovedDeviceText(removed, listed) : ErrorText(error);
                                                                    self->RefreshStatus();
                                                                    self->Notify();
                                                                    if (error.empty()) {
                                                                      // What the removed device held as open tabs leaves the other devices' lists (tab.forget, with its label).
                                                                      const crescent::sync::Json forget = crescent::sync::ForgetDeviceCommand(removed.id, base::Time::Now().InMillisecondsSinceUnixEpoch());
                                                                      if (!forget.is_null()) {
                                                                        self->Call("command", "{\"command\":" + crescent::sync::CanonicalJson(forget) + "}",
                                                                                   base::BindOnce([](base::WeakPtr<PhoneSync> self, std::string answer) { if (self) self->Qa(base::DictValue().Set("event", "forgot").Set("error", ErrorOf(answer))); },
                                                                                                  self->weak_factory_.GetWeakPtr()));
                                                                      }
                                                                    }
                                                                  },
                                                                  weak_factory_.GetWeakPtr(), std::move(removed), view_.phones));
}

void PhoneSync::TurnOff() {
  // A Hub that belongs to an account is not turned off (mac_sync_policy.h: OffersTurnOff): every device of the account syncs through it. Settings does not offer the button there; this keeps
  // any other caller from doing what the button no longer can. Undo Hub setup and retiring an old Hub stop the Hub through ParkUnfinishedHost and RetireHub.
  PrefService* local_state = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!crescent::mac_sync::OffersTurnOff(/*hosts_hub_here=*/false, local_state && !local_state->GetString(kHubOwnerPref).empty())) return;
  StopHost({}, {});
}

void PhoneSync::ParkUnfinishedHost(std::string relationship, base::OnceCallback<void(bool)> done) {
  if (!base::Uuid::ParseLowercase(relationship).is_valid() || shut_down_ || stopping_ || cloud::CloudAccount::HostedMoveUnderWay() ||
      confirming_kit_ || view_.kind == View::Kind::kStarting || view_.recovery_kit_saved ||
      !view_.phones.empty() || (view_.kind == View::Kind::kOn && view_.kit.empty())) {
    std::move(done).Run(false);
    return;
  }
  auto archive = Directory().DirName().AppendASCII("Crescent Unfinished Hub " + relationship);
  if (view_.kind == View::Kind::kOn) {
    StopHost(std::move(archive), std::move(done));
    return;
  }
  stopping_ = true;
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), keychain_retry::Ask::kQuietly, base::BindOnce(
      [](base::WeakPtr<PhoneSync> self, base::FilePath archive, base::OnceCallback<void(bool)> done,
         scoped_refptr<os_crypt_async::Encryptor> encryptor) {
        if (!self) return;
        self->stopping_ = false;
        self->StopHost(std::move(archive), std::move(done), std::move(encryptor));
      }, weak_factory_.GetWeakPtr(), std::move(archive), std::move(done)));
}

void PhoneSync::RetireHub(base::OnceCallback<void(bool)> done, std::string record) {
  if (shut_down_ || stopping_ || confirming_kit_ || view_.kind == View::Kind::kStarting || cloud::CloudAccount::HostedMoveUnderWay()) {
    std::move(done).Run(false);
    return;
  }
  base::Time::Exploded now;
  base::Time::Now().UTCExplode(&now);
  const std::string stamp = base::StringPrintf("%04d%02d%02d-%02d%02d%02d", now.year, now.month, now.day_of_month, now.hour, now.minute, now.second);
  StopHost(Directory().DirName().AppendASCII("Crescent Retired Hub " + stamp), std::move(done), nullptr, /*retire=*/true, std::move(record));
}

void PhoneSync::StopHost(base::FilePath archive, base::OnceCallback<void(bool)> done,
                         scoped_refptr<os_crypt_async::Encryptor> encryptor, bool retire, std::string record) {
  if (stopping_ || shut_down_) {
    if (done) std::move(done).Run(false);
    return;
  }
  struct StopResult { bool stopped; bool complete; bool had_hub = false; bool resume = false; };
  stopping_ = true;
  RemovalLedger::Get()->Unbind();  // (it is read again for whatever Hub runs next: another vault, another folder)
  if (!archive.empty()) claim_gate_.Renew();  // the vault goes: nothing still waiting to be written for it is written (hub_claim.h)
  Holder* holder = holder_.get();
  const bool active = view_.kind == View::Kind::kOn;
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(
          [](Holder* holder, bool active, base::FilePath dir, base::FilePath archive,
             scoped_refptr<os_crypt_async::Encryptor> encryptor, bool retire, std::string record) -> StopResult {
            // Only a Mac that hosted phone sync has a Hub, paired phones or a Recovery Kit to keep; a Mac that joined another Mac's Hub never did.
            const bool had_hub = archive.empty() && (base::PathExists(dir.AppendASCII("hub.sqlite")) ||
                                                     base::PathExists(dir.AppendASCII("device.sqlite")));
            if (!archive.empty() && retire) {
              // The person gave this Hub up on purpose: a finished one too. It is only ever moved, whole; a name that exists or a folder that is a link is never touched.
              if (base::IsLink(dir) || base::PathExists(archive)) return {false, false};
              if (!base::PathExists(dir)) return {true, true};  // nothing there to move
              const bool on = active || base::PathExists(dir.AppendASCII(kEnabledFile));
              if (holder && holder->service) {
                holder->service->Stop();
                holder->service.reset();  // close SQLite handles before the same-volume rename
              }
              const bool moved = mac_sync::SetAsideFolder(dir, archive, record);
              return {true, moved, true, !moved && on};
            }
            if (!archive.empty()) {
              if (base::IsLink(dir)) return {false, false};
              std::optional<Status> status;
              if (active && holder && holder->service) {
                status = ParseStatus(holder->service->Call("status", "{}"));
              } else if (!active) {
                bool empty = true;
                for (const char* name : {kEnabledFile, "hub.sqlite", "device.sqlite"}) {
                  base::File file(dir.AppendASCII(name), base::File::FLAG_OPEN | base::File::FLAG_READ);
                  if (file.IsValid()) empty = false;
                  else if (file.error_details() != base::File::FILE_ERROR_NOT_FOUND) return {false, false};
                }
                if (empty) return {true, true};  // Already parked, or never founded.
                SyncHubServiceOptions options;
                options.directory = dir;
                options.encryptor = std::move(encryptor);
                SyncHubService inspector(std::move(options));
                status = ParseStatus(inspector.InspectExistingStatus());
              }
              if (!status || !status->kit_unconfirmed || !status->phones.empty() || base::PathExists(archive))
                return {false, false};
            } else if (!base::DeleteFile(dir.AppendASCII(kEnabledFile))) {
              return {false, false};
            }
            if (holder && holder->service) {
              holder->service->Stop();
              holder->service.reset();  // close SQLite handles before the same-volume rename
            }
            return {true, archive.empty() || base::ReplaceFile(dir, archive, nullptr), had_hub};
          }, holder, active, Directory(), std::move(archive), std::move(encryptor), retire, std::move(record)),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, bool retire, base::OnceCallback<void(bool)> done, StopResult result) {
            if (!self) return;
            self->stopping_ = false;
            if (!result.stopped) {
              self->view_.message = ErrorText("SETTINGS_NOT_CLEARED");
              self->Notify();
              if (done) std::move(done).Run(false);
              return;
            }
            self->pairing_expiry_.Stop();
            self->bonjour_check_.Stop();
            self->WatchNetwork(false);
            self->ForgetFirewall();
            self->publish_check_.Stop();
            self->purge_timer_.Stop();
            self->ClearLink();  // the Hub and its code are gone; a link starts afresh at the next Turn On
            self->person_code_requested_ = false;
            self->replaced_link_ = false;
            self->holder_.reset();  // deleted on the runner, after the task that stopped it
            ++self->link_generation_;  // a link step that was under way finds the Hub gone, and writes nothing
            self->link_running_ = false;
            self->view_ = View();
            self->other_feed_->Clear();
            if (!result.complete) self->view_.message = ErrorText("SETTINGS_NOT_CLEARED");
            else if (retire) self->view_.message = u"This " CRESCENT_COMPUTER "’s old Hub was retired. Its files are kept in the folder “Crescent Retired Hub …” in the browser’s data folder.";
            else self->view_.message = TurnedOffNote(result.had_hub);
            self->Notify();
            if (result.resume) {
              self->CarryNoteToNextStart();  // (what did not go is still said)
              self->TurnOnQuietly();         // a file another program held kept the Hub where it was: it goes on as it was
            }
            if (done) std::move(done).Run(result.complete);
          },
          weak_factory_.GetWeakPtr(), retire, std::move(done)));
}

void PhoneSync::LendHub(base::OnceCallback<void(scoped_refptr<HubLoan>)> reply) {
  if (!holder_) {
    std::move(reply).Run(nullptr);
    return;
  }
  runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce([](Holder* holder) { return holder->service ? holder->service->Loan() : nullptr; }, holder_.get()),
                                      std::move(reply));
}

void PhoneSync::SetMoveHold(bool hold) {
  if (move_hold_ == hold) return;
  move_hold_ = hold;
  if (!hold && view_.kind == View::Kind::kOn) {
    publish_gate_.Reset();  // what changed while it rested is looked at again
    apply_again_ = true;    // and what the devices did meanwhile comes in first
  }
  Notify();
}

base::ScopedClosureRunner PhoneSync::RestForClaim() {
  claim_gate_.Rest();
  ++link_generation_;  // a link step under way writes nothing more, and is made again afterwards
  link_running_ = false;
  link_due_ = true;
  return base::ScopedClosureRunner(base::BindOnce(&PhoneSync::WakeAfterClaim, weak_factory_.GetWeakPtr()));
}

void PhoneSync::WakeAfterClaim() {
  claim_gate_.Wake();
  if (claim_gate_.resting()) return;
  apply_again_ = true;  // what the devices did meanwhile comes in first
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PhoneSync::DrainRecordOps, weak_factory_.GetWeakPtr()));
}

void PhoneSync::JudgeOnHubSequence(base::OnceCallback<mac_sync::HubClaim()> look, base::OnceCallback<void(mac_sync::HubClaim)> done) {
  runner_->PostTaskAndReplyWithResult(FROM_HERE, std::move(look), std::move(done));
}

bool PhoneSync::IdleForMove() const {
  // (An operation that is only queued has written nothing, and waits for the hold to end: it does not keep the checkpoint from being made.)
  return !RecordBusy() && !hub_mac_publishing_;
}

void PhoneSync::StopForMove(base::OnceCallback<void(bool)> done) {
  if (view_.kind == View::Kind::kOff || (!holder_ && view_.kind != View::Kind::kStarting)) {
    std::move(done).Run(true);
    return;
  }
  if (view_.kind == View::Kind::kStarting) CancelStart();
  if (!holder_) {
    std::move(done).Run(true);
    return;
  }
  StopHost({}, std::move(done));
}

void PhoneSync::Shutdown() {
  if (shut_down_) {
    return;
  }
  shut_down_ = true;
  ++link_generation_;
  link_running_ = false;
  ClearLink();
  UpdateJoinPrompt();  // (a question still on screen goes with it)
  pairing_expiry_.Stop();
  copied_code_.clear();
  code_copy_.Remove();  // (quitting ends the Hub, and with it the code)
  bonjour_check_.Stop();
  WatchNetwork(false);
  publish_check_.Stop();
  purge_timer_.Stop();
  reconcile_timer_.Stop();
  qa_deletion_timer_.Stop();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  qa_hub_timer_.Stop();
#endif
  if (!holder_) {
    return;
  }
  Qa(base::DictValue().Set("event", "shutdown"));
  Holder* holder = holder_.get();
  runner_->PostTask(FROM_HERE, base::BindOnce(
                                   [](Holder* holder) {
                                     if (holder->service) {
                                       holder->service->Stop();
                                     }
                                   },
                                   holder));
  holder_.reset();
}

namespace {

crescent::hub_link::State WithJob(crescent::hub_link::State state, const crescent::hub_link::Job& job, bool drop) {
  std::erase_if(state.jobs, [&](const crescent::hub_link::Job& have) { return have.folder == job.folder; });
  if (!drop && job.phase != crescent::hub_link::Phase::kNone) state.jobs.push_back(job);
  return state;
}

std::map<std::string, crescent::hub_link::TreeNode> TreeOf(const std::map<std::string, crescent::sync::HubNode>& hub) {
  std::map<std::string, crescent::hub_link::TreeNode> tree;
  for (const auto& [id, node] : hub) {
    crescent::hub_link::TreeNode one;
    one.id = id;
    one.type = node.type;
    one.parent = node.parent;
    one.pos = node.pos;
    one.held_device = node.held_device;
    crescent::hub_link::ReadMeta(node.meta, &one.name, &one.icon);
    tree.emplace(id, std::move(one));
  }
  return tree;
}

// What a Profile's pins are, for judging whether its library is empty. `known` false: they could not be counted, and that is not zero.
struct PinsRead {
  bool known = false;
  int count = 0;
};
// A loaded Profile counts its pins as the browser has them (windows, or the list it kept from its last window). With neither, a Profile that never had a window has no session files and no
// pins; one with session files may have pins that only opening it would show, so they are unknown.
PinsRead ReadPins(Profile* profile, bool session_may_hold_pins) {
  if (const std::optional<PinCounts> pins = CountProfilePins(profile)) return {true, static_cast<int>(pins->pins + pins->favorites)};
  return {!session_may_hold_pins, 0};
}

struct HubLinkLook {
  bool tree_ok = false;
  std::map<std::string, crescent::sync::HubNode> hub;
  std::string record;
  bool record_ok = false;
  std::vector<crescent::mac_sync::LinkPair> retired;
  std::map<std::string, std::string> preferences;
  std::set<std::string> sessions;  // the folders whose session files may hold pins (SessionMayHoldPins)
};

}  // namespace

void PhoneSync::PersistLinkJob(crescent::hub_link::State state, std::string ids_text, std::optional<crescent::mac_sync::HeldFolders> lists, base::OnceCallback<void(bool)> then) {
  if (!ids_text.empty()) ++ids_writes_;
  std::optional<crescent::mac_sync::HeldFolders> remembered = lists;
  const crescent::hub_link::State for_disk = state;  // (a copy of its own: the two Binds below are not evaluated in any order)
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](Holder* holder, base::FilePath dir, crescent::hub_link::State state, std::string ids_text, std::optional<crescent::mac_sync::HeldFolders> lists) {
            // A Hub that was stopped or moved has no folder here any more, and a step that comes late must not make it again (WriteState would).
            if (!holder || !holder->service || !base::DirectoryExists(dir)) return false;
            if (!ids_text.empty() && !WriteIdsFile(dir.AppendASCII(kIdsFile), ids_text)) return false;
            if (lists) {
              if (!base::ImportantFileWriter::WriteFileAtomically(dir.AppendASCII(crescent::mac_sync::kPendingFile), crescent::mac_sync::SerializePairs(lists->pending), "CrescentHeldFolders")) return false;
              if (!base::ImportantFileWriter::WriteFileAtomically(dir.AppendASCII(crescent::mac_sync::kRelinkFile), crescent::mac_sync::SerializePairs(lists->relink), "CrescentHeldFolders")) return false;
            }
            return crescent::hub_link::WriteStateIfPresent(dir, state);
          },
          holder_.get(), Directory(), for_disk, std::move(ids_text), std::move(lists)),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, uint64_t step, crescent::hub_link::State state, std::optional<crescent::mac_sync::HeldFolders> lists, base::OnceCallback<void(bool)> then, bool ok) {
            if (!self || step != self->link_generation_) return;  // another run of the Hub: this answer is not its own
            if (ok) {
              self->hub_link_state_ = std::move(state);
              if (lists) {
                self->held_lists_ = *lists;
                self->held_folders_ = lists->Folders();
                self->held_remotes_ = lists->Remotes();
                self->kept_folders_ = lists->kept;
                self->pending_pairs_ = lists->pending;
              }
            }
            std::move(then).Run(ok);
          },
          weak_factory_.GetWeakPtr(), link_generation_, std::move(state), std::move(remembered), std::move(then)));
}

void PhoneSync::LinkStepDone(bool always_wait, bool ok) {
  link_running_ = false;
  link_due_ = true;
  if (always_wait || !ok) link_retry_at_ = base::TimeTicks::Now() + base::Seconds(30);
}

bool PhoneSync::StepMayAct(uint64_t generation) {
  switch (crescent::hub_link::GateStep(generation, link_generation_, view_.kind == View::Kind::kOn && holder_ && !shut_down_, stopping_)) {
    case crescent::hub_link::StepGate::kAct:
      return true;
    case crescent::hub_link::StepGate::kDrop:
      return false;  // another run owns the flag now
    case crescent::hub_link::StepGate::kResetAndStop:
      link_running_ = false;
      link_due_ = true;
      link_retry_at_ = base::TimeTicks::Now() + base::Seconds(30);
      return false;
  }
  return false;
}

void PhoneSync::StartMintedForget(const crescent::hub_link::Job& job) {
  LetGo(job.minted);  // (a repaired identity is no deletion anyone asked for)
  apply_again_ = true;
}

namespace {
// What the Hub's own sequence made of looking at the minted id again.
struct MintedDecision {
  bool tree_ok = false;
  bool wrote = false;
  crescent::hub_link::Action action = crescent::hub_link::Action::kNone;
  crescent::hub_link::State state;
};
}  // namespace

// The minted id's tree is read again here, on the Hub's own sequence, and the decision is written to hub-link.json in the same task: no pin a phone adds after that read can be missed by anything
// but the time it takes to write one small file. Only after kMintedGone is on disk is the id put on the deleted list and forgotten (StartMintedForget), so a crash cannot run it twice from a state
// that does not say it was begun.
void PhoneSync::DecideMinted(crescent::hub_link::Job job) {
  const uint64_t generation = link_generation_;
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](Holder* holder, base::FilePath dir, crescent::hub_link::State state, crescent::hub_link::Job job) {
            MintedDecision out;
            if (!holder || !holder->service) return out;
            const std::string answer = holder->service->Call("tree", "{}");
            if (!ErrorOf(answer).empty()) return out;
            out.tree_ok = true;
            const std::map<std::string, crescent::hub_link::TreeNode> tree = TreeOf(crescent::sync::HubNodesOfAnswer(answer));
            out.action = crescent::hub_link::MintedAction(job, tree);
            out.state = WithJob(std::move(state), crescent::hub_link::Advance(job, out.action, true, true), false);
            out.wrote = crescent::hub_link::WriteStateIfPresent(dir, out.state);
            return out;
          },
          holder_.get(), Directory(), hub_link_state_, job),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, uint64_t step, crescent::hub_link::Job job, MintedDecision decided) {
            if (!self || step != self->link_generation_) return;
            self->link_running_ = false;
            self->link_due_ = true;
            self->link_retry_at_ = base::TimeTicks::Now() + base::Seconds(30);  // the next look checks that the record forgot it
            if (!decided.tree_ok || !decided.wrote || (decided.action != crescent::hub_link::Action::kForgetMinted && decided.action != crescent::hub_link::Action::kKeepMinted)) return;
            self->hub_link_state_ = std::move(decided.state);
            if (decided.action == crescent::hub_link::Action::kKeepMinted) {
              LOG(WARNING) << "phone sync: a Profile that was repaired gained pins, folders or tabs under its old id before that id was forgotten; the old id is kept and the repair is finished";
              return;
            }
            self->StartMintedForget(job);
          },
          weak_factory_.GetWeakPtr(), generation, job));
}

void PhoneSync::BeginHubLink() {
  if (link_running_ || !holder_ || !profile_folders_loaded_ || link_unreadable_ || held_unreadable_) return;
  link_running_ = true;
  link_started_ = base::TimeTicks::Now();
  const uint64_t generation = link_generation_;
  std::vector<std::string> folders;
  for (const crescent::mac_sync::LinkPair& pair : pending_pairs_) folders.push_back(pair.folder);
  for (const crescent::hub_link::Job& job : hub_link_state_.jobs) folders.push_back(job.folder);
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](Holder* holder, base::FilePath dir, base::FilePath root, std::vector<std::string> folders) {
            HubLinkLook look;
            if (std::optional<std::string> record = ReadSyncFile(dir.AppendASCII(kPublishedFile))) {
              look.record = std::move(*record);
              look.record_ok = true;
            }
            if (holder->service) {
              const std::string tree = holder->service->Call("tree", "{}");
              look.tree_ok = ErrorOf(tree).empty();
              if (look.tree_ok) look.hub = crescent::sync::HubNodesOfAnswer(tree);
            }
            base::FileEnumerator dirs(root, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
            for (base::FilePath retired = dirs.Next(); !retired.empty(); retired = dirs.Next()) {
              if (!retired.BaseName().AsUTF8Unsafe().starts_with(crescent::mac_sync::kRetiredClientPrefix)) continue;
              const std::optional<crescent::mac_sync::HeldFolders> held = crescent::mac_sync::ReadHeldFolders(retired);
              if (!held) continue;
              look.retired.insert(look.retired.end(), held->pending.begin(), held->pending.end());
              look.retired.insert(look.retired.end(), held->relink.begin(), held->relink.end());
              for (const crescent::mac_sync::LinkPair& pair : held->pending) folders.push_back(pair.folder);
              for (const crescent::mac_sync::LinkPair& pair : held->relink) folders.push_back(pair.folder);
            }
            for (const std::string& folder : folders) {
              if (!crescent::mac_sync::IsPlainHeldFolderName(folder) || look.preferences.contains(folder)) continue;
              if (crescent::hub_link::SessionMayHoldPins(root.AppendASCII(folder))) look.sessions.insert(folder);
              const base::FilePath file = root.AppendASCII(folder).AppendASCII("Preferences");
              std::string text;
              if (!base::PathExists(file)) look.preferences.emplace(folder, std::string());
              else if (base::ReadFileToString(file, &text)) look.preferences.emplace(folder, std::move(text));
            }
            return look;
          },
          holder_.get(), Directory(), Directory().DirName(), std::move(folders)),
      base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, uint64_t step, HubLinkLook look) {
            if (!self || step != self->link_generation_) return;  // the Hub was stopped, moved or restarted meanwhile: the flag is not this look's to free
            self->OnHubLinkLook(look.tree_ok, std::move(look.hub), std::move(look.record), look.record_ok, std::move(look.retired), std::move(look.preferences), std::move(look.sessions));
          },
          weak_factory_.GetWeakPtr(), generation));
}

void PhoneSync::OnHubLinkLook(bool tree_ok, std::map<std::string, crescent::sync::HubNode> hub, std::string record, bool record_ok, std::vector<crescent::mac_sync::LinkPair> retired,
                              std::map<std::string, std::string> preferences, std::set<std::string> sessions) {
  auto finish = [this](bool again, bool soon) {
    link_running_ = false;
    if (again) {
      link_due_ = true;
      if (!soon) link_retry_at_ = base::TimeTicks::Now() + base::Seconds(30);
    }
  };
  if (view_.kind != View::Kind::kOn || !holder_) {
    finish(false, true);
    return;
  }
  if (stopping_) {
    finish(true, false);
    return;
  }
  if (SpaceMoveUnderWay()) {  // (it began while this looked: no step of a link is made until it has ended)
    finish(true, true);
    return;
  }
  if (!tree_ok) {
    finish(true, false);
    return;
  }
  const std::map<std::string, crescent::hub_link::TreeNode> tree = TreeOf(hub);
  const bool readable = record_ok && crescent::sync::Published::Readable(record);
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) {
    finish(true, false);
    return;
  }
  // A folder whose Preferences have not been read (or cannot be) might already hold a Hub Profile's id. That matters only to a step that gives a folder such an id (ActionNeedsClaims): it is checked
  // below, where one is chosen. Nothing else waits for it, so a file that can never be read does not stop the Hub's sends.
  const ProfileClaims claims = ProfileIdClaims();
  auto facts_of = [&](const std::string& folder, const std::string& remote, const std::string& minted) {
    crescent::hub_link::Facts facts;
    if (!crescent::mac_sync::IsPlainHeldFolderName(folder)) return facts;
    const base::FilePath path = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder));
    ProfileAttributesEntry* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path);
    facts.folder_exists = entry && !entry->IsOmitted() && !entry->IsEphemeral() && !IsProfileDirectoryMarkedForDeletion(path);
    if (!facts.folder_exists) return facts;
    if (Profile* loaded = manager->GetProfileByPath(path)) {
      if (!loaded->IsRegularProfile()) {
        facts.folder_exists = false;
        return facts;
      }
      facts.id_known = true;
      facts.current_id = ProfileSyncIdOf(loaded->GetPrefs());
      const base::DictValue& registry = loaded->GetPrefs()->GetDict(kWorkspaceRegistryPref);
      if (const base::ListValue* spaces = registry.FindList("spaces")) facts.spaces = static_cast<int>(spaces->size());
      const base::DictValue& sidebar = loaded->GetPrefs()->GetDict(kSidebarFoldersPref);
      if (const base::ListValue* list = sidebar.FindList("folders")) facts.folders = static_cast<int>(list->size());
      facts.imports = crescent::hub_link::ImportedNodes(loaded->GetPrefs()->GetDict(kImportedLibraryPref));
      const PinsRead pins = ReadPins(loaded, sessions.contains(folder));
      facts.pins_known = pins.known;
      facts.pins = pins.count;
    } else if (const auto found = preferences.find(folder); found != preferences.end()) {
      const crescent::hub_link::LocalLibrary library = crescent::hub_link::ReadLocalLibrary(found->second);
      facts.id_known = library.known;
      facts.current_id = library.id;
      facts.spaces = library.spaces;
      facts.folders = library.folders;
      facts.imports = library.imports;
      facts.pins_known = !sessions.contains(folder);  // not loaded: no kept list of pins, so only a folder that never had a session is known to have none
    }
    facts.remote_live = crescent::hub_link::RemoteIsLive(remote, tree);
    for (const auto& [id, known] : profile_folders_) {
      if (id == remote && known != folder) facts.remote_taken = true;
    }
    if (const auto claimants = claims.ids.find(remote); claimants != claims.ids.end()) {
      for (const std::string& claimant : claimants->second) {
        if (claimant != folder) facts.remote_taken = true;
      }
    }
    if (!minted.empty()) {
      facts.minted_untouched = crescent::hub_link::MintedSubtreeUntouched(minted, tree);
      // The folder is the one published under the minted id when profiles.json says so, or when its own id is the minted one, the Hub has that Profile live, and no other folder is recorded for it or
      // claims it (profiles.json alone is a fragile thing to rest the repair on).
      const auto published = profile_folders_.find(minted);
      bool claimed_by_other = false;
      if (const auto claimants = claims.ids.find(minted); claimants != claims.ids.end()) {
        for (const std::string& claimant : claimants->second) {
          if (claimant != folder) claimed_by_other = true;
        }
      }
      facts.collected = crescent::hub_link::CollectedUnderMinted(folder, facts.current_id, minted, published != profile_folders_.end() ? published->second : std::string(), crescent::hub_link::RemoteIsLive(minted, tree),
                                                                 claimed_by_other);
    }
    return facts;
  };

  // A minted id that is recorded as gone: the record forgets it, once per start, and once the record has it that is final (kMintedForgotten). Nothing re-runs the delete or the forget at a start for
  // an id the record already has marked, or one the Hub no longer has live.
  bool wait_again = false;
  for (const crescent::hub_link::Job& job : hub_link_state_.jobs) {
    if (job.phase != crescent::hub_link::Phase::kMintedGone) continue;
    switch (crescent::hub_link::NextForgetStep(job, tree, record, readable, forgotten_.contains(job.minted))) {
      case crescent::hub_link::ForgetStep::kWait:
        wait_again = true;
        break;
      case crescent::hub_link::ForgetStep::kDone:
        PersistLinkJob(WithJob(hub_link_state_, crescent::hub_link::Advance(job, crescent::hub_link::Action::kFinishForget, true, true), false), std::string(), std::nullopt,
                       base::BindOnce(&PhoneSync::LinkStepDone, weak_factory_.GetWeakPtr(), /*always_wait=*/false));
        return;
      case crescent::hub_link::ForgetStep::kRun: {
        // The id was recorded as gone, and has not been put on the deleted list yet (a crash between the two, or a failed forget). It is looked at once more in this look's tree: a pin, folder or tab
        // added to it since is kept, as long as the list does not have it already (then the deletion has begun and is not called off here).
        const bool listed = std::any_of(deleted_.begin(), deleted_.end(), [&](const crescent::DeletedProfile& one) { return one.id == job.minted; });
        if (!listed && crescent::hub_link::RemoteIsLive(job.minted, tree) && !crescent::hub_link::MintedSubtreeUntouched(job.minted, tree)) {
          LOG(WARNING) << "phone sync: a Profile that was repaired gained pins, folders or tabs under its old id before that id was forgotten; the old id is kept and the repair is finished";
          PersistLinkJob(WithJob(hub_link_state_, crescent::hub_link::Advance(job, crescent::hub_link::Action::kKeepMinted, true, true), false), std::string(), std::nullopt,
                         base::BindOnce(&PhoneSync::LinkStepDone, weak_factory_.GetWeakPtr(), /*always_wait=*/false));
          return;
        }
        StartMintedForget(job);
        finish(true, false);  // the next look finds the record marked
        return;
      }
    }
  }

  std::optional<crescent::hub_link::Job> chosen;
  crescent::hub_link::Action action = crescent::hub_link::Action::kNone;
  for (const crescent::hub_link::Job& job : hub_link_state_.jobs) {
    if (job.phase == crescent::hub_link::Phase::kMintedGone || link_skipped_.contains(job.folder)) continue;  // (the first is above; the second is a folder left aside at this start)
    const bool remote_live = crescent::hub_link::RemoteIsLive(job.remote, tree);
    if (crescent::hub_link::WaitsForRecord(job, remote_live, readable)) wait_again = true;  // looked at again in half a minute, not at the hourly look
    const crescent::hub_link::Action next = crescent::hub_link::Next(job, remote_live, readable);
    if (next == crescent::hub_link::Action::kNone) continue;
    chosen = job;
    action = next;
    break;
  }
  if (!chosen) {
    std::vector<crescent::hub_link::Candidate> candidates;
    for (const crescent::mac_sync::LinkPair& pair : crescent::hub_link::UniquePairs(retired)) {
      const crescent::hub_link::Facts facts = facts_of(pair.folder, pair.remote, pair.remote);
      if (!facts.current_id.empty() && facts.current_id != pair.remote) candidates.push_back({pair.folder, pair.remote, facts.current_id});
    }
    for (const crescent::mac_sync::LinkPair& pair : pending_pairs_) candidates.push_back({pair.folder, pair.remote, std::string()});
    for (const crescent::hub_link::Candidate& candidate : candidates) {
      if (link_skipped_.contains(candidate.folder)) continue;
      if (const std::optional<crescent::hub_link::Job> begun = crescent::hub_link::Begin(candidate, facts_of(candidate.folder, candidate.remote, candidate.minted), hub_link_state_)) {
        chosen = *begun;
        action = crescent::hub_link::Action::kHold;
        break;
      }
    }
  }
  if (!chosen || action == crescent::hub_link::Action::kNone) {
    finish(wait_again, false);
    return;
  }
  if (crescent::hub_link::ClaimsBlockStep(!claims.unknown.empty(), action)) {
    static bool told_claims = false;
    if (!told_claims) {
      told_claims = true;
      LOG(WARNING) << "phone sync: a Profile folder's Preferences could not be read, so a held folder is not given a Hub Profile's id yet; nothing else waits for it";
    }
    finish(true, false);  // half a minute, and the Hub's sends go on meanwhile
    return;
  }
  const crescent::hub_link::Job job = *chosen;
  const bool remote_live = crescent::hub_link::RemoteIsLive(job.remote, tree);
  auto advance = crescent::hub_link::Advance(job, action, remote_live, readable);
  if (action == crescent::hub_link::Action::kHold) {
    PersistLinkJob(WithJob(hub_link_state_, advance, false), std::string(), std::nullopt,
                   base::BindOnce(
                       [](base::WeakPtr<PhoneSync> self, bool ok) {
                         if (!self) return;
                         self->link_running_ = false;
                         self->link_due_ = true;
                         if (!ok) self->link_retry_at_ = base::TimeTicks::Now() + base::Seconds(30);
                       },
                       weak_factory_.GetWeakPtr()));
    return;
  }
  if (action == crescent::hub_link::Action::kForgetMinted) {
    DecideMinted(job);
    return;
  }
  if (action == crescent::hub_link::Action::kRollback && !facts_of(job.folder, job.remote, std::string()).folder_exists) {
    // The folder is gone: there is no id to give back, and nothing to hold.
    PersistLinkJob(WithJob(hub_link_state_, job, true), std::string(), std::nullopt, base::BindOnce(&PhoneSync::LinkStepDone, weak_factory_.GetWeakPtr(), /*always_wait=*/true));
    return;
  }

  const crescent::hub_link::LibraryPlan plan = crescent::hub_link::PlanLibrary(job.remote, tree);
  const bool session_may_hold_pins = sessions.contains(job.folder);
  auto with_profile = [this, job, action, advance, plan, hub, session_may_hold_pins, generation = link_generation_](Profile* profile) {
    // The Hub may have been stopped, moved or restarted while the Profile was loading: then nothing here is this run's to do.
    if (!StepMayAct(generation)) return;
    // A Space began to move to another Profile while this looked or the Profile loaded: the move goes by the ids and Spaces both Profiles had then. The step is made when it has ended.
    if (SpaceMoveUnderWay()) {
      link_running_ = false;
      link_due_ = true;
      return;
    }
    auto fail = [this](bool soon) {
      link_running_ = false;
      link_due_ = true;
      if (!soon) link_retry_at_ = base::TimeTicks::Now() + base::Seconds(30);
      static base::NoDestructor<std::set<std::string>> told;
      if (told->insert("link").second) LOG(WARNING) << "phone sync: a held Profile could not be linked; it stays held";
    };
    if (!profile || !profile->IsRegularProfile() || !profile->GetPrefs()) {
      fail(false);
      return;
    }
    PrefService* prefs = profile->GetPrefs();
    // Puts the id the folder had back (none, if it had none) and drops the job, so the folder is what it was before the link was tried. Only for a library the plan did not produce (nothing of the Hub
    // Profile was written). At any phase: a crash after the id was committed and before the job said so leaves the folder holding the Hub Profile's id, and dropping the job alone would let it
    // publish that id with no library. Tried again no sooner than 30 seconds later: Begin judges the same facts, and a folder that rolled back must not be begun again at once.
    auto roll_back = [this, job, prefs, generation]() {
      if (const std::optional<std::string> restore = crescent::hub_link::IdAfterRollback(job, ProfileSyncIdOf(prefs))) {
        if (restore->empty()) prefs->ClearPref(kProfileSyncIdPref);
        else prefs->SetString(kProfileSyncIdPref, *restore);
      }
      prefs->CommitPendingWrite(base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, uint64_t step, crescent::hub_link::State state) {
            if (!self || !self->StepMayAct(step)) return;
            self->PersistLinkJob(std::move(state), std::string(), std::nullopt, base::BindOnce(&PhoneSync::LinkStepDone, self, /*always_wait=*/true));
          },
          weak_factory_.GetWeakPtr(), generation, WithJob(hub_link_state_, job, true)));
    };
    // Gives the folder the name and emoji the Hub has for X now, so what the browser collects of it is the Hub Profile's own text (the write step does it, and the seed does it again: a phone may
    // have renamed X since). Returns the folder's name and emoji as they stand afterwards, as the collector reports them (what could not be written is what the folder has), and whether either changed.
    struct WrittenText {
      std::string name, icon;
      bool changed = false;
    };
    auto write_hub_text = [profile, prefs, &hub, &job]() {
      WrittenText out;
      const std::string name_before = prefs->GetString(::prefs::kProfileName);
      const std::string icon_before = prefs->GetString(kProfileEmojiPref);
      const crescent::phone_sync::ProfileForm form_before = crescent::phone_sync::CollectedProfileForm(profile);
      if (const auto shown = hub.find(job.remote); shown != hub.end()) {
        const crescent::hub_link::ProfileText text = crescent::hub_link::TextToWrite(shown->second.meta);
        if (!text.name.empty()) SetProfileDisplayName(prefs, ::prefs::kProfileName, ::prefs::kProfileUsingDefaultName, base::UTF8ToUTF16(text.name));
        if (!text.icon.empty() && IsSpaceIcon(base::UTF8ToUTF16(text.icon)) && WritableSetting(prefs, kProfileEmojiPref, base::Value::Type::STRING)) prefs->SetString(kProfileEmojiPref, text.icon);
      }
      // What the folder holds is what the collector will report of it (CollectedProfileForm: its own name source, its own stand-in for a blank name, its own emoji pref), not the pref read here: the
      // two can differ where nothing was written, and the first send is the collector's.
      const crescent::phone_sync::ProfileForm form_after = crescent::phone_sync::CollectedProfileForm(profile);
      out.name = form_after.name;
      out.icon = form_after.icon;
      out.changed = prefs->GetString(::prefs::kProfileName) != name_before || prefs->GetString(kProfileEmojiPref) != icon_before || form_after.name != form_before.name || form_after.icon != form_before.icon;
      return out;
    };
    if (action == crescent::hub_link::Action::kRollback) {
      roll_back();
      return;
    }
    if (action == crescent::hub_link::Action::kSetPref) {
      if (ProfileSyncIdOf(prefs) != job.remote) {
        bool taken = false;
        const ProfileClaims now = ProfileIdClaims();
        if (const auto claimants = now.ids.find(job.remote); claimants != now.ids.end()) {
          for (const std::string& claimant : claimants->second) {
            if (claimant != job.folder) taken = true;
          }
        }
        if (taken || !now.unknown.empty()) {  // (a folder that cannot be read might hold it: not now)
          fail(false);
          return;
        }
        prefs->SetString(kProfileSyncIdPref, job.remote);
      }
      prefs->CommitPendingWrite(base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, uint64_t step, crescent::hub_link::State state) {
            if (!self || !self->StepMayAct(step)) return;
            self->PersistLinkJob(std::move(state), std::string(), std::nullopt, base::BindOnce([](base::WeakPtr<PhoneSync> self, bool ok) {
              if (!self) return;
              self->link_running_ = false;
              self->link_due_ = true;
              if (!ok) self->link_retry_at_ = base::TimeTicks::Now() + base::Seconds(30);
            }, self));
          },
          weak_factory_.GetWeakPtr(), generation, WithJob(hub_link_state_, advance, false)));
      return;
    }
    if (action == crescent::hub_link::Action::kPlanLibrary || action == crescent::hub_link::Action::kWriteLibrary) {
      // What the folder holds now, judged against the ids this job has on record (ClassifyLibrary). The ids are recorded before the registry is written, so a library that is the plan's, or part of
      // it, is the write of an earlier run that was cut short: it is finished, never rolled back (rolling back would give the folder its old id again with the Hub Profile's Spaces in it).
      crescent::hub_link::FoundLibrary found;
      crescent::hub_link::ReadLibraryIds(prefs->GetDict(kWorkspaceRegistryPref), prefs->GetDict(kSidebarFoldersPref), &found);
      found.imports = crescent::hub_link::ImportedNodes(prefs->GetDict(kImportedLibraryPref));
      const PinsRead pins = ReadPins(profile, session_may_hold_pins);
      found.pins_known = pins.known;
      found.pins = pins.count;
      switch (crescent::hub_link::ClassifyLibrary(job, found)) {
        case crescent::hub_link::LibraryKind::kForeign:
        case crescent::hub_link::LibraryKind::kUnknown:
          roll_back();  // something is there that this job did not write, or what is there cannot be told: the Hub Profile's library is not written over it
          return;
        case crescent::hub_link::LibraryKind::kMixed:
          static bool told_mixed = false;
          if (!told_mixed) {
            told_mixed = true;
            LOG(WARNING) << "phone sync: a held Profile holds some of the Hub Profile's Spaces and others; it stays held";
          }
          link_skipped_.insert(job.folder);  // it stays held, and does not stand in the way of the other folders (until the next start)
          fail(false);
          return;
        case crescent::hub_link::LibraryKind::kEmpty:
        case crescent::hub_link::LibraryKind::kOurs:
          break;
      }
      if (!plan.ok) {
        fail(false);
        return;
      }
      // The ids to be written are on record before any is written. The plan is made again on every run, so one that names more than the record has (the Hub changed in between) is recorded first.
      crescent::hub_link::Job recorded = action == crescent::hub_link::Action::kPlanLibrary ? advance : job;
      const bool record_changed = crescent::hub_link::RecordPlan(&recorded, plan);
      if (action == crescent::hub_link::Action::kPlanLibrary || record_changed) {
        PersistLinkJob(WithJob(hub_link_state_, recorded, false), std::string(), std::nullopt, base::BindOnce(&PhoneSync::LinkStepDone, weak_factory_.GetWeakPtr(), /*always_wait=*/false));
        return;
      }
      if (!plan.nodes.empty()) {
        if ((plan.spaces > 0 && !HasWritableWorkspaceRegistry(prefs)) || (plan.folders > 0 && !HasWritableSidebarFolders(prefs))) {
          fail(false);
          return;
        }
        base::DictValue registry;
        registry.Set("version", 1);
        base::ListValue spaces;
        bool named = true;
        for (const crescent::hub_link::LibraryNode& node : plan.nodes) {
          if (node.type != "space") continue;
          const std::optional<std::u16string> name = NormalizeSpaceName(base::UTF8ToUTF16(node.name));
          if (!name || base::UTF16ToUTF8(*name) != node.name) named = false;
          base::DictValue space;
          space.Set("id", node.raw);
          space.Set("name", node.name);
          spaces.Append(std::move(space));
        }
        registry.Set("spaces", std::move(spaces));
        for (const crescent::hub_link::LibraryNode& node : plan.nodes) {
          if (node.type == "space" && !node.icon.empty()) SetSpaceIcon(registry, node.raw, base::UTF8ToUTF16(node.icon));
        }
        base::DictValue sidebar;
        sidebar.Set("version", 1);
        base::ListValue folder_list;
        for (const crescent::hub_link::LibraryNode& node : plan.nodes) {
          if (node.type != "folder") continue;
          const std::optional<std::u16string> name = NormalizeSpaceName(base::UTF8ToUTF16(node.name));
          if (!name || base::UTF16ToUTF8(*name) != node.name) named = false;
          // A new one starts shut, as an import's folders do (NewSyncedSidebarFolder): whether a folder is open is this computer's own and sync does not carry it. A link write run
          // again after its first try was saved finds its folders here already: they keep the open or shut the person has given them since.
          base::DictValue folder = NewSyncedSidebarFolderKeeping(prefs->GetDict(kSidebarFoldersPref), node.raw, node.name, node.space_raw, node.parent_raw);
          folder_list.Append(std::move(folder));
        }
        sidebar.Set("folders", std::move(folder_list));
        if (!named || !IsValidWorkspaceRegistry(registry) || (plan.folders > 0 && !IsValidSidebarFolders(sidebar, registry))) {
          fail(false);
          return;
        }
        if (plan.spaces > 0) SetSpaceRegistry(prefs, std::move(registry), removals::Why::kLinking);  // (linking: the Hub's Spaces take the place of the starter ones, which is no deletion)
        if (plan.folders > 0) SetSidebarFolders(prefs, std::move(sidebar), removals::Why::kLinking);
      }
      // The Hub Profile's own name and emoji go into the folder, so that what the browser collects of it is the Hub Profile's text and the first send has none of its own to put over it. (Its theme is not
      // a thing this browser keeps: the seed gives X's record entry the browser's form of the text, SeedBrowserText, so the Hub's theme is never written over either.)
      write_hub_text();
      for (const crescent::hub_link::Binding& binding : plan.bindings) node_ids_.Keep(job.remote, binding.raw, binding.hub_id);
      const std::string ids_text = plan.bindings.empty() ? std::string() : node_ids_.Serialize();
      prefs->CommitPendingWrite(base::BindOnce(
          [](base::WeakPtr<PhoneSync> self, uint64_t step, crescent::hub_link::State state, std::string ids_text) {
            if (!self || !self->StepMayAct(step)) return;
            if (!ids_text.empty()) ids_text = self->node_ids_.Serialize();  // (as they are now: a Space may have moved since)
            self->PersistLinkJob(std::move(state), std::move(ids_text), std::nullopt, base::BindOnce([](base::WeakPtr<PhoneSync> self, bool ok) {
              if (!self) return;
              self->link_running_ = false;
              self->link_due_ = true;
              if (!ok) self->link_retry_at_ = base::TimeTicks::Now() + base::Seconds(30);
            }, self));
          },
          weak_factory_.GetWeakPtr(), generation, WithJob(hub_link_state_, advance, false), ids_text));
      return;
    }
    if (action == crescent::hub_link::Action::kSeed) {
      // The record is read and written in one task on the sequence, as a record operation is, so a seed never works from text that an apply round or a forget has replaced since the look. While
      // something else has the record in hand the seed does not begin (and nothing else begins while this step is under way: RecordBusy).
      if (RecordWorkBesidesLink()) {
        link_running_ = false;
        link_due_ = true;
        return;
      }
      // The folder has the Hub's text for X as of now before the seed reads it: a phone may have renamed X since the write step, and the form the record keeps for the folder must be exactly what the
      // folder holds when the seed is made. If that needed a write, it is committed and the seed looks again (a form kept for text that was not on disk could be lost in a crash).
      const WrittenText form = write_hub_text();
      if (form.changed) {
        prefs->CommitPendingWrite(base::BindOnce(
            [](base::WeakPtr<PhoneSync> self, uint64_t step) {
              if (!self || !self->StepMayAct(step)) return;
              self->link_running_ = false;
              self->link_due_ = true;
            },
            weak_factory_.GetWeakPtr(), generation));
        return;
      }
      crescent::sync::PublishSnapshot snapshot;
      crescent::sync::PublishNode profile_node;
      profile_node.id = job.remote;
      profile_node.type = "profile";
      profile_node.parent = "root";
      profile_node.name = crescent::phone_sync::ProfileNodeName(form.name);
      profile_node.icon = form.icon;
      snapshot.nodes.push_back(profile_node);
      snapshot.stamps[job.remote] = StampFromPref(prefs->GetDict(kSyncMarksPref));  // (what the write step made is on the disk, with its mark)
      MarkMayBeRecorded(prefs);
      for (const crescent::hub_link::LibraryNode& node : plan.nodes) {
        crescent::sync::PublishNode one;
        one.id = node.hub_id;
        one.type = node.type;
        one.parent = node.parent_hub;
        one.name = node.name;
        one.icon = node.icon;
        snapshot.nodes.push_back(std::move(one));
      }
      runner_->PostTaskAndReplyWithResult(
          FROM_HERE,
          base::BindOnce(
              [](Holder* holder, base::FilePath file, std::string remote, std::string form_name, std::string form_icon, crescent::sync::PublishSnapshot snapshot, std::map<std::string, crescent::sync::HubNode> hub) {
                if (!holder || !holder->service || !base::DirectoryExists(file.DirName())) return false;  // a Hub that was stopped or moved: nothing is written
                const std::optional<std::string> text = ReadSyncFile(file);  // read now, not at the look
                if (!text) return false;
                const crescent::sync::LinkResult baseline = crescent::sync::LinkBaseline(*text, remote, snapshot, hub);
                if (!baseline.error.empty()) return false;
                // X's entry gets the browser's form of the Hub's text, exactly what the folder holds now (SeedBrowserText): the first send has no name, emoji or theme of its own to put over the Hub
                // Profile's, a rename on this computer after the link is sent, and one a phone made is taken.
                const std::string seeded = crescent::hub_link::SeedBrowserText(baseline.changed ? baseline.record : *text, remote, form_name, form_icon);
                return seeded == *text || base::ImportantFileWriter::WriteFileAtomically(file, seeded, "CrescentSyncPublished");
              },
              holder_.get(), Directory().AppendASCII(kPublishedFile), job.remote, form.name, form.icon, std::move(snapshot), hub),
          base::BindOnce(
              [](base::WeakPtr<PhoneSync> self, uint64_t step, crescent::hub_link::State state, bool wrote) {
                if (!self || step != self->link_generation_) return;
                if (!wrote) {
                  self->link_running_ = false;
                  self->link_due_ = true;
                  self->link_retry_at_ = base::TimeTicks::Now() + base::Seconds(30);
                  return;
                }
                self->PersistLinkJob(std::move(state), std::string(), std::nullopt, base::BindOnce(&PhoneSync::LinkStepDone, self, /*always_wait=*/false));
              },
              weak_factory_.GetWeakPtr(), generation, WithJob(hub_link_state_, advance, false)));
      return;
    }
    if (action == crescent::hub_link::Action::kLink) {
      if (!job.minted.empty()) {
        const auto published = profile_folders_.find(job.minted);
        if (published != profile_folders_.end() && published->second == job.folder) profile_folders_.erase(published);
        profiles_present_.erase(job.minted);
      }
      profile_folders_[job.remote] = job.folder;
      profiles_present_.insert(job.remote);
      SaveProfileFolders();
      crescent::mac_sync::HeldFolders lists = held_lists_;
      const auto drop_pair = [&](std::vector<crescent::mac_sync::LinkPair>* pairs) {
        pairs->erase(std::remove_if(pairs->begin(), pairs->end(), [&](const crescent::mac_sync::LinkPair& pair) { return pair.folder == job.folder; }), pairs->end());
      };
      drop_pair(&lists.pending);
      drop_pair(&lists.relink);
      apply_again_ = true;
      PersistLinkJob(WithJob(hub_link_state_, advance, false), std::string(), std::move(lists), base::BindOnce([](base::WeakPtr<PhoneSync> self, bool ok) {
        if (!self) return;
        self->link_running_ = false;
        self->link_due_ = true;
        if (!ok) self->link_retry_at_ = base::TimeTicks::Now() + base::Seconds(30);
      }, weak_factory_.GetWeakPtr()));
      return;
    }
    fail(false);
  };
  if (Profile* loaded = manager->GetProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(job.folder)))) {
    with_profile(loaded);
    return;
  }
  if (!crescent::mac_sync::IsPlainHeldFolderName(job.folder)) {
    link_running_ = false;
    return;
  }
  // (base::BindOnce does not take a lambda that captures, so the capturing one is held by a shared pointer and a non-capturing lambda calls it, if this object is still there when the Profile is loaded.
  // `with_profile` checks the run it began under before it does anything: a load that comes in after a stop does nothing.)
  auto run_with_profile = std::make_shared<std::function<void(Profile*)>>(std::move(with_profile));
  manager->LoadProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(job.folder)), /*incognito=*/false,
                             base::BindOnce([](base::WeakPtr<PhoneSync> self, std::shared_ptr<std::function<void(Profile*)>> run, Profile* loaded) {
                               if (!self) return;
                               (*run)(loaded);
                             }, weak_factory_.GetWeakPtr(), std::move(run_with_profile)));
}

}  // namespace crescent::phone_sync
