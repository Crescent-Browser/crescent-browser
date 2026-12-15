// Copyright 2026 Crescent Authors. MIT License.
// The files of theme sync (issue #281; the rules are native/core/sync/theme_sync.h and theme_host.h): reads the person's theme folders as the plan is to see
// them, writes what it asks for, and keeps a copy of everything it replaces or removes in <config folder>/theme-backups/<id>/<time>/. Every function may block;
// the browser calls them on the config folder's own file sequence (ConfigService::file_runner), so nothing else of Crescent's writes there meanwhile.
// Nothing is read for sending, written or removed through a symbolic link: not the config folder, its themes or theme-backups folder, a theme's folder or a
// theme's file.
#ifndef CRESCENT_THEME_SYNC_FILES_H_
#define CRESCENT_THEME_SYNC_FILES_H_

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
  std::optional<sync::ThemeMarker> marker;
};
// `known`: themes the memory or the vault has. One of them with something at its name that is not a folder here (a link that points nowhere, a file) is held, not
// taken to have been removed.
ThemeSnapshot ReadThemeSnapshot(const base::FilePath& config_folder, const ShippedThemeFiles& shipped, const std::set<std::string>& known);

enum class ThemeWrite {
  kDone,
  kChanged,     // the folder is not what the plan saw: nothing was done, and the next look says what is there
  kFailed,      // it could not be written; the theme is as it was
  kUnfinished,  // TakeTheme only: some files were replaced and could not be put back (FinishInterruptedTake)
};
// Makes the theme folder `id` whole at once. kChanged when anything is already there. Files and folders are made 0644 and 0755, less the umask, as are those
// TakeTheme writes.
ThemeWrite DownloadTheme(const base::FilePath& config_folder, const std::string& id, const sync::ThemeContent& content);
// Copies the theme's files to the backups (unless the newest copy there holds them), then gives the folder `content`; its other files stay. kChanged when it is no
// longer the version `expected` names (sync::ThemeHash). `record` is given the copy's name once every new file is written and before any is replaced: the caller
// saves it, and may drop it again once this answers anything but kUnfinished. False from it stops the take. A take that fails leaves no new copy behind.
ThemeWrite TakeTheme(const base::FilePath& config_folder, const sync::Crypto& crypto, const std::string& id, const std::string& expected,
                     const sync::ThemeContent& content, base::Time now, base::FunctionRef<bool(const std::string& backup)> record);
// A recorded take that was cut short: true once the folder holds one version again (the copy is put back, with what was there kept too) or is gone.
bool FinishInterruptedTake(const base::FilePath& config_folder, const sync::Crypto& crypto, const std::string& id, const sync::ThemeTaking& taking,
                           base::Time now);
// Removes what earlier runs left: folders a download was made in (those older than `older_than`) and new files of takes that replaced nothing (every theme but
// `unfinished`).
void SweepThemeLeftovers(const base::FilePath& config_folder, const std::set<std::string>& unfinished, base::Time older_than);
// Moves the whole theme folder to the backups. kChanged when it is no longer the version `expected` names; kFailed when it cannot be moved.
ThemeWrite RemoveTheme(const base::FilePath& config_folder, const sync::Crypto& crypto, const std::string& id, const std::string& expected, base::Time now);
std::optional<sync::ThemeMarker> ReadThemeMarker(const base::FilePath& config_folder);
// False when there is no themes folder to put it in.
bool WriteThemeMarker(const base::FilePath& config_folder, const sync::ThemeMarker& marker);

}  // namespace crescent

#endif  // CRESCENT_THEME_SYNC_FILES_H_
