// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/crash_recovery.h"

#include <algorithm>
#include <string>

#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "components/sessions/core/session_types.h"
#include "crescent/archive_keys.h"
#include "crescent/pin_state.h"

namespace crescent {

RecoveryTab::RecoveryTab() = default;
RecoveryTab::RecoveryTab(const RecoveryTab&) = default;
RecoveryTab& RecoveryTab::operator=(const RecoveryTab&) = default;
RecoveryTab::~RecoveryTab() = default;

PresentPins::PresentPins() = default;
PresentPins::~PresentPins() = default;

CrashPinsGuard::CrashPinsGuard() = default;
CrashPinsGuard::~CrashPinsGuard() = default;

RestoredWindows::RestoredWindows() = default;
RestoredWindows::~RestoredWindows() = default;

void MakeUnpinned(sessions::SessionWindow& window, const PresentPins& present) {
  std::set<split_tabs::SplitTabId> parted;  // the split views one of whose pages is made ordinary
  for (const auto& tab : window.tabs) {
    auto& data = tab->extra_data;
    const auto identity = data.find(kArchiveTabIdentityKey);
    // (One the pins-only start of this run put back was unpinned since, in front of the person: its tab is open, or they closed it. Left a removed pin, it is not restored.)
    if (!tab->pinned || identity == data.end() || present.WasPutBack(tab->tab_id.id()) || !present.WasUnpinned(identity->second, tab->tab_id.id())) continue;
    tab->pinned = false;
    if (tab->split_id) parted.insert(*tab->split_id);
    data.erase(identity);
    PinState state;
    state.saved_url = ReadSavedAddress(data[kRecoverySavedURLKey]);
    std::optional<KeptPin> kept = ReadKeptPin(data[kRecoveryKeptPinKey]);
    state.LeavePins(kept);
    data[kRecoveryKeptPinKey] = WriteKeptPin(kept);
    data[kRecoverySavedURLKey] = std::string();
    data[kRecoveryStashedKey] = "0";
    data[kRecoveryFavoriteKey] = "0";
    data[kRecoveryFolderKey] = std::string();
    data[kRecoverySnoozeKey] = "0";
    data[kRecoveryPinAddedKey] = "0";
    data[kRecoveryPinOpenedKey] = "0";
  }
  // A split view is pinned or not as a whole. One with a page still pinned was taken apart before the unpin: none of its pages is in it any more, or the page left
  // as a pin would answer for the ordinary one too (TabsToRestore) and that one would not come back.
  for (const split_tabs::SplitTabId& split : parted) {
    if (std::ranges::none_of(window.tabs, [&](const auto& tab) { return tab->pinned && tab->split_id == split; })) continue;
    for (const auto& tab : window.tabs)
      if (tab->split_id == split) tab->split_id.reset();
  }
}

CrashPinsGuard& CrashPins() {
  static base::NoDestructor<CrashPinsGuard> guard;
  return *guard;
}

RestoredWindows& CrashPinWindows() {
  static base::NoDestructor<RestoredWindows> windows;
  return *windows;
}

base::FilePath BackUpLastSession(const base::FilePath& profile_dir,
                                 const base::FilePath& sessions_dir_name,
                                 const std::vector<base::FilePath>& source_dir_names,
                                 base::Time now,
                                 size_t keep) {
  const base::FilePath root = profile_dir.Append(sessions_dir_name);
  const base::FilePath copy = root.AppendASCII("crescent-crash-" + std::to_string(now.InMillisecondsSinceUnixEpoch()));
  bool copied = false;
  for (const base::FilePath& name : source_dir_names) {
    base::FileEnumerator files(profile_dir.Append(name), false, base::FileEnumerator::FILES);
    for (base::FilePath file = files.Next(); !file.empty(); file = files.Next()) {
      const base::FilePath to = copy.Append(name).Append(file.BaseName());
      if (base::CreateDirectory(to.DirName()) && base::CopyFile(file, to)) copied = true;
    }
  }
  std::vector<base::FilePath> copies;
  base::FileEnumerator folders(root, false, base::FileEnumerator::DIRECTORIES, FILE_PATH_LITERAL("crescent-crash-*"));
  for (base::FilePath folder = folders.Next(); !folder.empty(); folder = folders.Next()) copies.push_back(folder);
  // The names end in milliseconds since 1970, all of one length for centuries.
  std::ranges::sort(copies, [](const base::FilePath& a, const base::FilePath& b) { return a.value() > b.value(); });
  for (size_t i = keep; i < copies.size(); ++i) base::DeletePathRecursively(copies[i]);
  return copied ? copy : base::FilePath();
}

}  // namespace crescent
