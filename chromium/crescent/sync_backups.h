// Copyright 2026 Crescent Authors. MIT License.
// What the file code of theme sync (theme_sync_files.h) and of config sync (config_sync_files.h) have in common (docs/plans/v0.2/sync-phase-1.md 3.3 and section 8): the
// questions to the file system with three answers, and the folders that hold copies of what a synced change replaces or removes, named by the time they were made
// (`20261208-153012-123`, with `-2` and so on for more of one time).
//
// Moved out of theme_sync_files.cc unchanged, so that both call the same code. The rules did not change: a listing that cannot be made whole, or an entry of it that cannot be looked
// at, is no list at all (a shorter one would make a copy that is there look missing); only a folder named exactly as these functions name them is a copy or is removed; the
// copy just made is never dropped. Newer: an entry is a copy only when it is what the caller copies, a file or a folder, and of an old copy only that goes, and its folder only when nothing
// else is in it. Every function may block, and answers "cannot tell" where there is no file layer (not POSIX; the Windows half comes later, design question 6).
#ifndef CRESCENT_SYNC_BACKUPS_H_
#define CRESCENT_SYNC_BACKUPS_H_

#include <compare>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/time/time.h"

namespace crescent::fs {
class Folder;
}

namespace crescent::sync_files {

// ---- Every question this code asks of the file system ----
// Three answers (docs/plans/v0.2/sync-phase-1.md, rule 1 of section 8): it is there, it is not there (ENOENT or ENOTDIR and nothing else), or it could not be told
// (kUnknown: any other error). The question is asked without following a link at the end, so a link is a link. They go through native/core/fs, which tests make fail on purpose
// (fs::ScopedFaults).
enum class Is { kAbsent, kFile, kFolder, kLink, kOther, kUnknown };
struct Looked {
  Is is = Is::kUnknown;
  unsigned long names = 0;  // a file's number of names
};
Looked Look(const base::FilePath& path);
// Something is at the path, or it cannot be told that nothing is. For a name that is to be taken, a folder to be left alone or a leftover that holds something back: "cannot
// tell" counts as there, because the other way a file or folder is written or replaced over something that was not looked at.
bool Present(const base::FilePath& path);
// A link, or a path that could not be looked at: neither is written through or read as the person's folder.
bool LinkOrUnknown(const base::FilePath& path);
// The config folder may be written in: it is named, and is not a link or something that cannot be looked at. (A folder that is not there yet is usable: it can be made.)
bool UsableConfigFolder(const base::FilePath& config_folder);

// ---- The folders of copies ----
// A name of a backup: the time in UTC, "20261208-153012-123", with "-2" and so on for more of one time. The newest is the greatest (time, n), whatever the clock did: a copy made
// now is never named below one that is there.
struct BackupName {
  std::string time;
  int n = 1;
  auto operator<=>(const BackupName&) const = default;
  std::string text() const { return n == 1 ? time : time + "-" + std::to_string(n); }
};
std::string Stamp(base::Time now);
// Only a name written exactly as this code writes them: a person's own folder beside them is never taken for one.
std::optional<BackupName> ParseBackupName(const std::string& name);
// The backups there are in `backups`, the oldest first; none (not an empty list) when the folder could not be listed whole or an entry named as a backup could not be looked at.
std::optional<std::vector<BackupName>> ListBackups(const base::FilePath& backups);
// A path in `backups` for a copy made at `now`, named above every copy there; empty when the folder could not be listed whole or no free name was found.
base::FilePath NewBackupPath(const base::FilePath& backups, base::Time now);
// Keeps the newest `kept`, and always `made`. Only folders named as backups are looked at; anything else a person put there stays. A folder that could not be listed whole drops
// nothing. `holds` are the names that a copy can have in it: the item's own, or a theme's files. `kind` is what the caller copies under them, Is::kFile or Is::kFolder. Only a folder
// with one of them of that kind counts, and only such a one is dropped: one that a stop left empty is no copy, and neither is a folder or a link called settings.toml. If that cannot
// be told of one, nothing is dropped. With `before`, one made at that time or later stays too, however many there are.
// Of a copy that is dropped only those entries are removed (of an item that is a folder, that folder with all that is in it), and then its own folder when it is empty. What else
// is there stays, in the folder it is in. All of it goes from the open folder of copies, so no link is followed on the way. `of` (may be null) is that folder, when the caller has it open: nothing
// is dropped when another one is at the path once the copies there were looked at.
void DropOldBackups(const base::FilePath& backups, const base::FilePath& made, size_t kept, Is kind, const std::vector<std::string>& holds,
                    std::optional<base::Time> before = std::nullopt, const fs::Folder* of = nullptr);

}  // namespace crescent::sync_files

#endif  // CRESCENT_SYNC_BACKUPS_H_
