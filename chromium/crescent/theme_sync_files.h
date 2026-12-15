// Copyright 2026 Crescent Authors. MIT License.
// The files of theme sync (issue #281; the rules are native/core/sync/theme_sync.h and theme_host.h): reads the person's theme folders as the plan is to see
// them, writes what it asks for, and keeps a copy of everything it replaces or removes in <config folder>/theme-backups/<id>/<time>/. Every function may block;
// the browser calls them on the config folder's own file sequence (ConfigService::file_runner), so nothing else of Crescent's writes there meanwhile.
// Nothing is read for sending, written or removed through a symbolic link: not the config folder, its themes or theme-backups folder, a theme's folder or a
// theme's file.
#ifndef CRESCENT_THEME_SYNC_FILES_H_
#define CRESCENT_THEME_SYNC_FILES_H_

#include <atomic>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/time/time.h"
#include <native/core/config/theme_files.h>
#include <native/core/sync/theme_host.h>

namespace crescent {

inline constexpr char kThemeBackupsFolderName[] = "theme-backups";
inline constexpr size_t kThemeBackupsKept = 10;  // of each theme, the newest

using ShippedThemeFiles = std::map<std::string, config::ThemeFile, std::less<>>;

struct ThemeSnapshot {
  sync::ThemesDir themes = sync::ThemesDir::kUnusable;
  std::map<std::string, sync::ThemeFolder> folders;  // those that may be synced by their names
  std::optional<sync::ThemeMarker> marker;  // none when the folder has none; a marker that cannot be read makes the whole snapshot unusable
  // The snapshot is unusable because the marker could not be read (an error, not "absent"): which folder this is cannot be told, and the host ends the pass without saving.
  bool marker_unknown = false;
};
// `known`: themes the memory or the vault has. One of them with something at its name that is not a folder here (a link that points nowhere, a file) is held, not
// taken to have been removed; one that could not be looked at is also `unlooked`. A themes folder that could not be listed whole (an error, or more than
// kMaxThemeFolderEntries entries) has no snapshot.
ThemeSnapshot ReadThemeSnapshot(const base::FilePath& config_folder, const ShippedThemeFiles& shipped, const std::set<std::string>& known);

enum class ThemeWrite {
  kDone,
  kChanged,     // the folder is not what the plan saw: nothing was done, and the next look says what is there
  kFailed,      // it could not be written; the theme is as it was
  kUnfinished,  // TakeTheme only: some files were replaced and could not be put back (FinishInterruptedTake)
};
// For the callbacks that are asked before a change: nothing to do first.
inline bool NothingFirst() { return true; }
// Makes the theme folder `id` whole at once. kChanged when anything is already there. Files and folders are made 0644 and 0755, less the umask, as are those
// TakeTheme writes. `before_change` is asked once the folder is staged whole and the next thing done is to give it its name (nothing in themes/ shows it before): the caller
// records what must be recorded first (the marker, the download's own record). False from it stops the download (kFailed, nothing left behind).
ThemeWrite DownloadTheme(const base::FilePath& config_folder, const std::string& id, const sync::ThemeContent& content, base::FunctionRef<bool()> before_change = &NothingFirst);
// Copies the theme's files to the backups (unless the newest copy there holds them), then gives the folder `content`; its other files stay. kChanged when it is no
// longer the version `expected` names (sync::ThemeHash), or when the folder is held, has a new file waiting or cannot be read whole: it is read once, and that read is what the
// copy is made from and what a put-back restores, so nothing is copied or replaced from a read that failed. `record` is given the copy's name once every new file is written and before any is replaced: the caller
// saves it, and may drop it again once this answers anything but kUnfinished. False from it stops the take. A take that fails leaves no new copy behind.
ThemeWrite TakeTheme(const base::FilePath& config_folder, const sync::Crypto& crypto, const std::string& id, const std::string& expected,
                     const sync::ThemeContent& content, base::Time now, base::FunctionRef<bool(const std::string& backup)> record);
// A recorded take that was cut short: true once the folder holds one version again (the copy is put back, with what was there kept too) or is gone.
// `version_now`, when given: the ThemeHash of what the folder holds once this answers true, so that the caller can tell a take that went through (`taking.to`) from one that was
// put back (`taking.from`) or a folder the person changed since. Empty when nothing was read (the folder is gone, a link, or another one than it was).
// A record with no copy (`taking.backup` empty) is a download's: nothing was replaced, so nothing is put back or removed, and only `version_now` is told.
bool FinishInterruptedTake(const base::FilePath& config_folder, const sync::Crypto& crypto, const std::string& id, const sync::ThemeTaking& taking,
                           base::Time now, std::string* version_now = nullptr);
// Removes what earlier runs left: folders a download was made in (those older than `older_than`) and new files of takes that replaced nothing (every theme but
// `unfinished`).
void SweepThemeLeftovers(const base::FilePath& config_folder, const std::set<std::string>& unfinished, base::Time older_than);
// Moves the whole theme folder to the backups with a rename, never a copy (a rename that fails, as to another file system, is kFailed with the folder where it was).
// kChanged when it is no longer the version `expected` names.
// `cancel`: when set (by the pass that asked for the removal), nothing is removed; it is looked at once more right before the folder is moved.
// `before_change` is asked right before the folder is moved, when everything that can be checked has been: False from it stops the removal (kFailed, the folder where it was).
ThemeWrite RemoveTheme(const base::FilePath& config_folder, const sync::Crypto& crypto, const std::string& id, const std::string& expected, base::Time now,
                       const std::atomic<bool>* cancel = nullptr, base::FunctionRef<bool()> before_change = &NothingFirst);
// The marker of the themes folder, with the four answers of docs/plans/v0.2/sync-phase-1.md 3.2. It is read as the file itself: a link, a file with more than one name, a
// file that is not a regular file or one over 128 bytes cannot say which folder this is.
struct ThemeMarkerRead {
  enum class Kind {
    kPresent,      // a marker
    kAbsent,       // not there (ENOENT or ENOTDIR, and nothing else)
    kNotAMarker,   // a regular file that does not parse: as absent
    kError,        // anything else: unknown. The pass plans nothing and forgets nothing
  };
  Kind kind = Kind::kAbsent;
  sync::ThemeMarker marker;  // kPresent only
  int error = 0;             // kError, when the file system gave an errno
  // What the plan is given: the marker, or none for a folder that has none (absent, or not a marker). Meaningless for kError.
  std::optional<sync::ThemeMarker> Found() const { return kind == Kind::kPresent ? std::optional<sync::ThemeMarker>(marker) : std::nullopt; }
};
ThemeMarkerRead ReadThemeMarker(const base::FilePath& config_folder);
// False when there is no themes folder to put it in.
bool WriteThemeMarker(const base::FilePath& config_folder, const sync::ThemeMarker& marker);

}  // namespace crescent

#endif  // CRESCENT_THEME_SYNC_FILES_H_
