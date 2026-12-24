// Copyright 2026 Crescent Authors. MIT License.
// The browser half of theme folders (issue #281; the portable half is native/core/config/theme_files.h): reads the themes Crescent ships,
// <defaults>/themes/<id>/crescent.toml, and the person's own, <config folder>/themes/<id>/crescent.toml, into the catalogs every surface draws from (themes.h),
// and "Follow Omarchy" from Omarchy's current colors.toml.
#ifndef CRESCENT_THEME_FILES_H_
#define CRESCENT_THEME_FILES_H_

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/function_ref.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "crescent/themes.h"
#include <native/core/config/theme_files.h>

namespace crescent {

struct ShippedThemes {
  ThemeCatalog catalog;
  std::vector<config::ThemeStatus> statuses;  // one for each built-in theme, for config-status.json and Settings
  std::map<std::string, config::ThemeFile, std::less<>> files;  // what each theme that loaded says, for the person's themes to be based on
};

// Reads the five built-in themes from `defaults_folder`/themes. Never fails: a theme whose file is missing, cannot be read, does not parse or has anything
// the reader warns about (a damaged install) stays as its name and rules, with the reason and the warnings in its status. The result is not installed:
// SetThemeCatalog does that. May block.
ShippedThemes ReadShippedThemes(const base::FilePath& defaults_folder);

struct UserThemeFiles {
  std::vector<UserTheme> themes;              // those that loaded
  std::vector<config::ThemeStatus> statuses;  // every folder, loaded or not, in byte order of their names
  bool unreadable = false;                    // the themes folder is there and cannot be listed (permissions, a link to a volume that is not mounted)
};

// Reads the person's themes from `config_folder`/themes (nothing when it is empty or has none). Never writes there. A link to a folder or a file is followed;
// anything but a regular file is never waited on. `shipped`: ShippedThemes::files. SetUserThemes installs the result. May block.
UserThemeFiles ReadUserThemes(const base::FilePath& config_folder, const std::map<std::string, config::ThemeFile, std::less<>>& shipped);

// The names of the folders in `themes` (a link to a folder is one, as in the rest of the config folder), looking at no more than kMaxThemeFolderEntries entries;
// `cut_short` where there are more (than `max_entries`, which the SuperBoost reader gives its own), `unreadable` where the folder is there and cannot be listed, `dangling` where an entry is a link that points nowhere. May block.
std::vector<std::string> ListThemeFolders(const base::FilePath& themes, bool* cut_short, bool* unreadable = nullptr, bool* dangling = nullptr,
                                          size_t max_entries = config::kMaxThemeFolderEntries);

// What SetUserThemes is to install and what config-status.json says of it.
struct LoadedThemes {
  std::vector<UserTheme> themes;              // in byte order of their ids
  std::vector<config::ThemeStatus> statuses;  // the person's folders, then Follow Omarchy where Omarchy is installed
  bool swapping = false;                      // Omarchy's theme was being replaced: `themes` has what it had before; read again shortly
};

// Reads the person's themes and, where `omarchy_folder` (Omarchy's state folder; empty: none) is there, Follow Omarchy. `before` is the last answer: a theme in
// it that no longer loads stays as it was, with the reason in its status (`kept`); one whose folder is gone, or Follow Omarchy once Omarchy's folder is, is left
// out. Follow Omarchy is also left out, with nothing said of it, while it has no colors.toml and `before` does not have it. Only <omarchy_folder>/current/theme/colors.toml is drawn (and light.mode beside it, as in any palette theme's folder); nothing there is written or run.
// Omarchy switches a theme by replacing current/theme and then writing current/theme.generation: a read that either changed under, or that finds no colors.toml
// while `wait_for_swap`, reports `swapping` and keeps what `before` had. May block.
LoadedThemes LoadThemes(const base::FilePath& config_folder, const base::FilePath& omarchy_folder,
                        const std::map<std::string, config::ThemeFile, std::less<>>& shipped, const LoadedThemes& before, bool wait_for_swap);

// One of the person's themes, or Follow Omarchy, as its files are now, for `crescent theme look`. Nothing is installed or remembered, and nobody is told.
struct OneTheme {
  OneTheme();
  OneTheme(OneTheme&&);
  OneTheme& operator=(OneTheme&&);
  ~OneTheme();
  std::optional<UserTheme> theme;  // empty: it is not there, or it does not load
  config::ThemeStatus status;      // its id is empty when there is no such theme; its error says why one that is there does not load
};
// `id` is a theme's folder name (config::IsThemeId); any other finds nothing. The version that last loaded is never given for one that no longer does. Only the theme's own
// folder and those of the themes it is based on are opened, so another theme that does not answer (a link to a volume that is gone) holds nothing up. The other names in themes/
// are read, for the limit of kMaxUserThemes, but not where they lead: a link counts for none there. `go_on` is asked before each file and folder that is
// opened or looked for, in Omarchy's folder too, with its path; once it says no, nothing more is read and there is no theme. `shipped`: ShippedThemes::files. May block.
OneTheme ReadOneTheme(const base::FilePath& config_folder, const base::FilePath& omarchy_folder,
                      const std::map<std::string, config::ThemeFile, std::less<>>& shipped, const std::string& id,
                      base::FunctionRef<bool(const base::FilePath&)> go_on);

#if BUILDFLAG(IS_POSIX)
// Whether the entry `name` of the open folder `folder` is a folder itself, and no link to one. `type` is what the listing says of it (d_type): on some disks it says
// DT_UNKNOWN, and the entry is then looked at, without following it. May block.
bool IsFolderItself(int folder, const char* name, unsigned char type);
#endif

// How long until a link that points nowhere (a volume that is not mounted yet) is looked at again: `first`, then twice as long each time up to
// kLongestLinkWait, and from `first` again after Reset (something changed).
inline constexpr base::TimeDelta kFirstLinkWait = base::Seconds(5);
inline constexpr base::TimeDelta kLongestLinkWait = base::Minutes(5);
class LinkRetryWaits {
 public:
  explicit LinkRetryWaits(base::TimeDelta first = kFirstLinkWait) : first_(first), next_(first) {}
  base::TimeDelta Next() {
    const base::TimeDelta wait = next_;
    next_ = std::min(next_ * 2, kLongestLinkWait);
    return wait;
  }
  void Reset() { next_ = first_; }

 private:
  base::TimeDelta first_;
  base::TimeDelta next_;
};

// What the config folder's own watcher does not see and must be watched too: the target of a themes folder that is a symbolic link, of a theme folder in it
// that is one, and of a theme's file that is one. `dangling` says that one of those links points nowhere now: there is nothing to watch for it, so it is looked
// at again later. May block.
std::vector<base::FilePath> LinkedThemeTargets(const base::FilePath& config_folder, bool* dangling);

// How many folders of `config_folder`/themes take one of the config::kMaxUserThemes places ReadUserThemes reads: those with a usable name, whether they load
// or not, and those left out for being past the limit. May block.
size_t CountThemeFolders(const base::FilePath& config_folder);

}  // namespace crescent

#endif  // CRESCENT_THEME_FILES_H_
