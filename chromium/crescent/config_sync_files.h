// Copyright 2026 Crescent Authors. MIT License.
// The files of config sync that this step adds (docs/plans/v0.2/sync-phase-1.md 3.2 and 3.3, PR 5): the config folder's own marker, `<config folder>/.sync-marker`, and the
// copies of what a synced change replaces or removes, `<config folder>/config-backups/<item>/<UTC time>[-n]/<last name of the item>`.
//
// The writers are entry sync (config_entries.h) and step 7 (`crescent mods remove`).
//
// Every function may block; the browser calls them on the config folder's own file sequence (ConfigService::file_runner). Nothing is read or written through a symbolic
// link: not the config folder, not `config-backups` or the folder of an item, not the item itself or the folder above it. An error of the file system is never read as
// "not there" (only ENOENT and ENOTDIR are). The names and the number of copies kept are native/core/sync/record_host.h's (kConfigMarkerName, kConfigBackupsFolderName,
// kConfigBackupsKept).
#ifndef CRESCENT_CONFIG_SYNC_FILES_H_
#define CRESCENT_CONFIG_SYNC_FILES_H_

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/time/time.h"
#include <native/core/sync/record_host.h>

namespace crescent {

namespace fs {
class Folder;
}

// ---- The root marker ----
// With the four answers of docs/plans/v0.2/sync-phase-1.md 3.2. It is read as the file itself: a link, a file with more than one name, a file that is not a regular file, one over
// 128 bytes, or anything the file system fails at other than "not there" cannot say which folder this is. Neither can a config folder that is itself a link.
struct FolderMarkerRead {
  enum class Kind {
    kPresent,      // a marker
    kAbsent,       // not there (ENOENT or ENOTDIR, and nothing else)
    kNotAMarker,   // a regular file that does not parse: as absent
    kError,        // anything else: unknown. The pass plans nothing and forgets nothing
  };
  Kind kind = Kind::kAbsent;
  sync::RecordMarker marker;  // kPresent only
  int error = 0;              // kError, when the file system gave an errno
  // What the plan is given: the marker, or none for a folder that has none (absent, or not a marker). Meaningless for kError.
  std::optional<sync::RecordMarker> Found() const { return kind == Kind::kPresent ? std::optional<sync::RecordMarker>(marker) : std::nullopt; }
};
FolderMarkerRead ReadFolderMarker(const base::FilePath& config_folder);
// The same from the open folder itself, whatever has its path by now.
FolderMarkerRead ReadFolderMarker(const fs::Folder& folder);
// Writes `marker` whole and at once (a file made beside it under a name of this call's own, `.sync-marker.new-` and 16 random hex digits, then one rename). False, with nothing
// changed, when there is no folder to put it in, when the folder is a link, when `.sync-marker` is there and is not a regular file with one name (a link or a second name is what
// ReadFolderMarker calls an error, and is not written over), or when the marker would not be read back as itself (a generation of 16 digits or more). Only the file this call made is
// ever removed: a `.sync-marker.new-*` that a crash or another writer left stays there, is never renamed into place, and is not read by anything (the manual says so).
bool WriteFolderMarker(const base::FilePath& config_folder, const sync::RecordMarker& marker);
// The same in the open folder itself, whatever has its path by now: written beside the name, flushed, and renamed over it, all below `folder`.
bool WriteFolderMarker(const fs::Folder& folder, const sync::RecordMarker& marker);
// `folder` is the one at the path now.
bool FolderIsAt(const fs::Folder& folder, const base::FilePath& path);
// Renews the marker: reads it again, and only if the folder still answers as `found` did (no marker, or a file that is no marker, for none; the same marker for one: not an error,
// not another folder's, not another generation) writes the next one (sync::NextRecordMarker over `found` and the memory's) and, only when the write is done, puts it in `memory`. False,
// with `memory` and the file as they were, when the folder answers otherwise now, when it could not be read, when the generation has no next one, or when the write failed.
// `fresh_id`: 32 random lower-case hex digits, for a folder that has no marker.
bool RenewFolderMarker(const base::FilePath& config_folder, const std::optional<sync::RecordMarker>& found, const std::string& fresh_id, sync::RecordMemory* memory);

// ---- config-backups/ ----
struct ConfigCopy {
  enum class Kind {
    kMade,           // a new copy was made
    kAlreadyKept,    // the newest copy holds the same bytes: nothing was made, and `name` is that copy
    kNothingToKeep,  // the item is not there (ENOENT or ENOTDIR): nothing to keep, and the change may be made
    kFailed,         // no copy could be made, or it could not be told that none is needed: the change that wanted it must not be made
  };
  Kind kind = Kind::kFailed;
  std::string name;  // kMade and kAlreadyKept: the copy's folder under config-backups/<item>/
  // The change may go on: a copy is kept, or there is nothing to keep.
  bool Ok() const { return kind != Kind::kFailed; }
};
// Keeps a copy of `item` (as it is in the config folder now) before a change replaces or removes it. `item` is one name of the config folder (a root file such as
// `settings.toml`) or one entry of a folder kind (`mods/reader`, `scripts/ci-status`), never deeper: one or two names of ASCII letters, digits, `.`, `_` and `-`, none starting
// with a dot, and not `config-backups`. Anything else is kFailed. The item is a regular file with one name, or a folder of regular files and folders (not more than 8 deep, 2000
// entries, 16 MiB a file and 64 MiB in all); a link, a second name or a special file anywhere in it is kFailed. It is read once, and that one read is what is compared with the
// newest copy and what is written.
//
// The copy is made whole in a folder that is no copy (`.keep-xxxxxx`) and given its name with one rename, so a copy that was cut short is never listed as one. Folders are made 0700
// and files 0600. Afterwards the newest kConfigBackupsKept copies of the item are kept: only folders named exactly as these are, and the one just made, are counted or removed
// (anything else a person put there stays), and of those only the ones that hold what the item is now, a file or a folder: an older copy of a folder where a file is now stays.
// Nothing is removed when the folder could not be listed whole or when the newest copy could not be compared with the item.
// A copy that fails leaves nothing of its own behind.
//
// `in` (may be null): the config folder as the caller opened it, which the item was read from. It has to be the one at the path before the item is read, again before anything is made, and again
// before an old copy goes; else kFailed: another folder has its place, whose files are none of the caller's.
ConfigCopy KeepConfigCopy(const base::FilePath& config_folder, const std::string& item, base::Time now, const fs::Folder* in = nullptr);
// Moves the entry `name` of the config folder (one name, of a file beside the item, whatever it is by now: a link is moved as a link) out of it, by one rename: it is the same file, and a
// program that has it open still writes into it. It becomes `config-backups/<place>/<item>/<UTC time>[-n]/<last name of the item>`, and is not one of the copies counted above. The new
// folders are flushed before the rename, and the last of them after it. Returns its path below the config folder; empty when it was not moved, or when the disk could not say that it
// has the new name. Then the entry is where it was; only if it could not be renamed back either it is where it was moved to, and that is still no answer.
//
// All of it goes from the open config folder: `in`, or without one the folder at the path, opened once. A folder that takes its place meanwhile gets nothing and gives nothing, and when it has it
// already nothing is moved. (Where the file system has no rename that never replaces, the rename goes by the path, right after the two were compared again.)
enum class ConfigMoved {
  // In `replaced/`: it was replaced by a change that arrived. The newest kConfigReplacedKept stay (a folder that a stop left without the file is not one; one with a link or a folder
  // of that name is not one either, and stays), and every one that is younger than kConfigReplacedDays days, by the clock at the move: one that was set forward for a time makes them
  // older than they are.
  kReplaced,
  kSave,      // in `saves/`: a save of the person's that is not in place. Crescent never removes one
};
inline constexpr size_t kConfigReplacedKept = 10;
inline constexpr int kConfigReplacedDays = 30;
//
// `from` (may be null, and only with `in`): the open folder above an `item` of two names (modes/ for `modes/focus.toml`). Then `name` is in that one, and all else is as above.
std::string MoveToConfigBackups(const base::FilePath& config_folder, const std::string& name, const std::string& item, ConfigMoved what, base::Time now,
                                const fs::Folder* in = nullptr, const fs::Folder* from = nullptr);
// The saves of an item that are kept there (ConfigMoved::kSave), for one that asks again and again: the folder is read only when it is another one or changed since, or one of the folders of
// the saves did, so a save that the person took is not listed any more. A name that has nothing to list (an empty folder, a file) is remembered like the others. Of the names that are dates the newest
// kConfigSavesLookedAt are looked at and remembered, and no more, whatever is there: a save that is older than that many is not listed. (The names themselves are read only when the folder changed, or
// while one of those cannot be looked into.)
inline constexpr size_t kConfigSavesListed = 20;
inline constexpr size_t kConfigSavesLookedAt = 60;
class ConfigSaves {
 public:
  ConfigSaves();
  ConfigSaves(const ConfigSaves&) = delete;
  ConfigSaves& operator=(const ConfigSaves&) = delete;
  ~ConfigSaves();

  // The newest kConfigSavesListed, the newest first, each by its path below the config folder. Empty when there is none, or when it cannot be looked at.
  std::vector<std::string> List(const base::FilePath& config_folder, const std::string& item);
  // The same of every item of a folder kind together (`modes`), the newest first. Of the items, the first kConfigSavesLookedAt by name are looked at.
  std::vector<std::string> ListOfFolder(const base::FilePath& config_folder, const std::string& kind);
  int reads() const { return reads_; }  // how often a folder of saves was read

 private:
  struct Item {
    Item();
    Item(const Item&);
    Item& operator=(const Item&);
    ~Item();

    std::string folder;  // the one that was read; empty: none, or it could not be told what is in it
    std::string stamp;   // of `folder`, from before it was read
    std::vector<std::pair<std::string, std::string>> looked;  // the names that were looked at, each with its stamp from before that
    std::vector<std::string> saves;
  };
  std::map<std::string, Item> items_;
  int reads_ = 0;
};

}  // namespace crescent

#endif  // CRESCENT_CONFIG_SYNC_FILES_H_
