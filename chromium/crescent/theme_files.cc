// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/theme_files.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/threading/scoped_blocking_call.h"
#include "build/build_config.h"
#include "crescent/read_regular_file.h"

#if BUILDFLAG(IS_POSIX)
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#else
#include <windows.h>

#include "base/files/file_enumerator.h"
#include "base/win/scoped_handle.h"
#endif

namespace crescent {

namespace {

#if BUILDFLAG(IS_WIN)
// A link or a junction whose target cannot be reached. It has a folder's attributes all the same, so only following it tells.
bool LeadsNowhere(const base::FilePath& path) {
  return base::IsLink(path) &&
         !base::win::ScopedHandle(::CreateFileW(path.value().c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr))
              .is_valid();
}
#endif

void Warn(config::ThemeStatus* status, std::string line) {
  if (status->warnings.size() < config::kMaxThemeWarnings) {
    status->warnings.push_back(std::move(line));
  } else {
    ++status->more_warnings;
  }
}

const char* WhyNotRead(ReadOutcome read) {
  switch (read) {
    case ReadOutcome::kAbsent: return "its file is missing";
    case ReadOutcome::kTooLarge: return "its file is larger than 64 KiB";
    case ReadOutcome::kNotRegular:
    case ReadOutcome::kFailed:
    case ReadOutcome::kOk: break;
  }
  return "its file cannot be read";
}

// Turns what the file says into the theme's data. `data` holds the theme as nothing says, whose name and label stay where the file has none.
void Fill(const config::ThemeFile& file, ThemeDefinition* data) {
  data->loaded = true;
  if (!file.name.empty()) data->name = base::UTF8ToUTF16(file.name);
  data->summary = base::UTF8ToUTF16(file.summary);
  if (!file.shade_label.empty()) data->shade_label = base::UTF8ToUTF16(file.shade_label);
  if (!file.scheme.empty()) data->scheme = ParseThemeScheme(file.scheme);
  if (!file.texture.empty()) data->texture = ParseSidebarTexture(file.texture);
  if (file.grain) data->grain = *file.grain;
  if (file.glow) data->glow = *file.glow;
  for (const config::ThemeShade& shade : file.shades) {
    data->presets.push_back({shade.id, base::UTF8ToUTF16(shade.name), shade.primary.value_or(0), shade.secondary.value_or(0), shade.accent.value_or(0),
                             shade.shipped == ThemeId(Theme::kEclipse) && shade.id == "pixel", shade.tertiary.value_or(0)});
  }
  data->default_preset = file.default_shade;
  data->tokens = file.tokens;
  data->dark_tokens = file.dark_tokens;
  data->light_tokens = file.light_tokens;
}

// What a shipped file may not leave out or write.
void CheckShipped(const config::ThemeFile& file, Theme theme, config::ThemeStatus* status) {
  if (!file.base.empty() || !file.base_error.empty()) Warn(status, "base is not supported in the themes that come with Crescent and is ignored; the rule set is written as rules");
  if (file.name.empty()) Warn(status, "there is no name");
  if (file.shades.empty() && theme != Theme::kPrism) Warn(status, "there are no shades");
  if (!file.default_shade.empty() &&
      std::none_of(file.shades.begin(), file.shades.end(), [&](const config::ThemeShade& shade) { return shade.id == file.default_shade; })) {
    Warn(status, "default_shade names no shade");
  }
}

// A theme as ResolveUserThemes gave it, which loaded.
UserTheme ToUserTheme(const config::UserThemeResult& resolved) {
  UserTheme theme;
  theme.id = resolved.status.id;
  theme.rules = ParseThemeRules(resolved.theme.rules).value_or(Theme::kPrism);
  // The picker label, where the files give none. The palette rules have no theme of their own in the catalog.
  theme.data = theme.rules == Theme::kPalette ? ThemeData(theme.rules) : UnreadThemeCatalog()[static_cast<size_t>(theme.rules)];
  Fill(resolved.theme, &theme.data);
  theme.data.palette = resolved.palette;
  return theme;
}

// Says where a theme's bar_outline does not show on its own sidebar, so that the rules' outline is drawn there (ResolveBarLook). Looked at in every shade and mode, in both of
// Prism's colours, and with Reduce Transparency where it shows without; said once. Asks no catalog, as ReadOneTheme runs on any thread: a theme that loaded has what its rules need.
void CheckBarOutline(const UserTheme& theme, config::ThemeStatus* status) {
  std::vector<ThemePreset> shades = theme.data.presets;
  if (shades.empty()) shades.push_back(DefaultPresetOf(theme.data, theme.rules));
  std::string first;
  size_t others = 0;
  for (const ThemePreset& shade : shades) {
    for (const bool dark : {true, false}) {
      const std::optional<PrismColor> outline = WrittenBarOutline(theme.data, dark);
      if (!outline) continue;
      ThemeSettings settings = DefaultThemeSettings(theme.Ref());
      if (ThemeHasScheme(theme.rules)) settings.chosen_scheme = dark ? ThemeScheme::kDark : ThemeScheme::kLight;
      for (const AppearanceMode mode : {AppearanceMode::kSpectrum, AppearanceMode::kMono}) {
        const bool prism = theme.rules == Theme::kPrism;
        if (mode == AppearanceMode::kMono && !prism) continue;
        settings.prism_mode = mode;
        ThemeTokens tokens = ResolveThemeWith(theme.data, shade, settings, dark);
        if (tokens.dark != dark) continue;
        const bool reduced = tokens.bar_outline_from != BarOutlineFrom::kRefused;
        if (reduced) tokens = AdjustThemeForAccessibility(tokens, /*reduce_transparency=*/true, /*increase_contrast=*/false);
        if (tokens.bar_outline_from != BarOutlineFrom::kRefused) continue;
        if (!first.empty()) {
          ++others;
          continue;
        }
        first = "bar_outline stands out from the sidebar by only " + themecolor::RatioText(BarOutlineContrast(*outline, tokens)) + " to 1 (at least " +
                themecolor::RatioText(kBarOutlineContrast) + " is needed)";
        if (!theme.data.presets.empty()) first += " in the shade " + config::QuoteThemeText(base::UTF16ToUTF8(shade.name));
        if (ThemeHasScheme(theme.rules)) first += dark ? ", dark" : ", light";
        if (prism) first += mode == AppearanceMode::kMono ? " in Mono" : " in Spectrum";
        if (reduced) first += " with Reduce transparency";
      }
    }
  }
  if (first.empty()) return;
  if (others) first += ", and too little in " + std::to_string(others) + (others == 1 ? " other look" : " other looks");
  Warn(status, first + ": the theme's default outline is drawn there");
}

const UserTheme* FindIn(const std::vector<UserTheme>& themes, const std::string& id) {
  for (const UserTheme& theme : themes)
    if (theme.id == id) return &theme;
  return nullptr;
}

// `status` is of a theme that did not load: where it did before, that version stays in use.
void KeepLastGood(const LoadedThemes& before, config::ThemeStatus* status, LoadedThemes* now) {
  const UserTheme* good = FindIn(before.themes, status->id);
  if (!good) return;
  status->kept = true;
  status->name = base::UTF16ToUTF8(good->data.name);
  now->themes.push_back(*good);
}

// Which folder is there now: a theme that was swapped for another is another.
std::string FolderIdentity(const base::FilePath& folder) {
#if BUILDFLAG(IS_POSIX)
  base::stat_wrapper_t info;
  if (base::File::Stat(folder, &info) != 0) return std::string();
  return std::to_string(static_cast<uint64_t>(info.st_dev)) + ":" + std::to_string(static_cast<uint64_t>(info.st_ino));
#else
  base::File::Info info;
  if (!base::GetFileInfo(folder, &info)) return std::string();
  return std::to_string(info.creation_time.ToDeltaSinceWindowsEpoch().InMicroseconds());
#endif
}

// What the folder of one theme holds. None when `go_on` (theme_files.h, ReadOneTheme) said no.
std::optional<config::ThemeSource> ReadThemeSource(const base::FilePath& folder, const std::string& id, base::FunctionRef<bool(const base::FilePath&)> go_on) {
  config::ThemeSource source;
  source.id = id;
  const base::FilePath file = folder.AppendASCII(config::kThemeFileName), palette_file = folder.AppendASCII(config::kThemePaletteFileName);
  if (!go_on(file)) return std::nullopt;
  const ReadOutcome read = ReadRegularFile(file, config::kMaxThemeFileBytes, &source.text);
  if (!go_on(palette_file)) return std::nullopt;
  std::string colors;
  const ReadOutcome palette = ReadRegularFile(palette_file, config::kMaxThemeFileBytes, &colors);
  if (palette == ReadOutcome::kOk) {
    const base::FilePath light_mode = folder.AppendASCII(config::kLightModeFileName);
    if (!go_on(light_mode)) return std::nullopt;
    source.palette = std::move(colors);
    source.light_mode_file = base::PathExists(light_mode);
  } else if (palette != ReadOutcome::kAbsent) {
    source.palette_error = palette == ReadOutcome::kTooLarge ? "larger than 64 KiB" : "it cannot be read";
  }
  // A colors.toml may stand alone.
  if (read != ReadOutcome::kOk && (read != ReadOutcome::kAbsent || palette == ReadOutcome::kAbsent)) {
    source.error = WhyNotRead(read);
  }
  if (read != ReadOutcome::kOk) source.text.clear();
  return source;
}

// The names in themes/, without a look at where any of them leads.
struct ThemeNames {
  std::vector<std::string> all;
  std::vector<std::string> folders;  // those that are folders themselves, and no links
  bool cut_short = false;            // there are more than kMaxThemeFolderEntries
  bool unreadable = false;           // the folder is there and cannot be listed
};
ThemeNames ListThemeNames(const base::FilePath& themes) {
  ThemeNames names;
#if BUILDFLAG(IS_POSIX)
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const std::unique_ptr<DIR, int (*)(DIR*)> folder(opendir(themes.value().c_str()), &closedir);
  if (!folder) {
    names.unreadable = (errno != ENOENT && errno != ENOTDIR) || base::IsLink(themes);
    return names;
  }
  while (const dirent* entry = readdir(folder.get())) {
    const std::string name(entry->d_name);
    if (name == "." || name == "..") continue;
    if (names.all.size() == config::kMaxThemeFolderEntries) {
      names.cut_short = true;
      break;
    }
    names.all.push_back(name);
    if (IsFolderItself(dirfd(folder.get()), entry->d_name, entry->d_type)) names.folders.push_back(name);
  }
#else
  // This one looks at no target either.
  names.folders = ListThemeFolders(themes, &names.cut_short, &names.unreadable);
  names.all = names.folders;
#endif
  return names;
}

// Follow Omarchy, added to `now`. Nothing is once `go_on` (theme_files.h, ReadOneTheme) said no.
void LoadOmarchy(const base::FilePath& omarchy_folder, const std::map<std::string, config::ThemeFile, std::less<>>& shipped, const LoadedThemes& before,
                 bool wait_for_swap, base::FunctionRef<bool(const base::FilePath&)> go_on, LoadedThemes* now) {
  if (omarchy_folder.empty() || !go_on(omarchy_folder) || !base::DirectoryExists(omarchy_folder)) return;
  const base::FilePath current = omarchy_folder.AppendASCII("current");
  const base::FilePath theme_folder = current.AppendASCII("theme");
  const base::FilePath generation_file = current.AppendASCII("theme.generation"), palette_file = theme_folder.AppendASCII(config::kThemePaletteFileName),
                       light_mode = theme_folder.AppendASCII(config::kLightModeFileName);
  // Which theme is there: what Omarchy counts up, and which folder it is.
  struct Current {
    std::string token, folder;
    bool operator==(const Current&) const = default;
  };
  const auto look = [&]() -> std::optional<Current> {
    Current is;
    if (!go_on(generation_file)) return std::nullopt;
    if (ReadRegularFile(generation_file, 256, &is.token) != ReadOutcome::kOk) is.token.clear();
    if (!go_on(theme_folder)) return std::nullopt;
    is.folder = FolderIdentity(theme_folder);
    return is;
  };
  config::ThemeSource source;
  source.id = config::kOmarchyThemeId;
  source.text = config::kOmarchyThemeFile;
  const std::optional<Current> first = look();
  if (!first || !go_on(palette_file)) return;
  std::string colors;
  const ReadOutcome read = ReadRegularFile(palette_file, config::kMaxThemeFileBytes, &colors);
  if (!go_on(light_mode)) return;
  source.light_mode_file = base::PathExists(light_mode);
  // With no colours and none from before, there is nothing to offer and nothing to complain of: the watcher says when they appear.
  if (read == ReadOutcome::kAbsent && !FindIn(before.themes, source.id)) return;
  const std::optional<Current> last = look();
  if (!last) return;
  if (*last != *first || (read == ReadOutcome::kAbsent && wait_for_swap)) {
    now->swapping = true;
    if (const UserTheme* good = FindIn(before.themes, source.id)) now->themes.push_back(*good);
    for (const config::ThemeStatus& status : before.statuses) {
      if (status.followed) now->statuses.push_back(status);
    }
    return;
  }
  // What Follow Omarchy makes of the colours (shared with the command-line tool, native/core/config/theme_files.h).
  config::UserThemeResult resolved = config::ResolveOmarchyTheme(
      read == ReadOutcome::kOk ? config::OmarchyPaletteRead::kOk
      : read == ReadOutcome::kAbsent ? config::OmarchyPaletteRead::kAbsent
      : read == ReadOutcome::kTooLarge ? config::OmarchyPaletteRead::kTooLarge
                                       : config::OmarchyPaletteRead::kUnreadable,
      std::move(colors), source.light_mode_file, shipped);
  if (resolved.status.error.empty()) now->themes.push_back(ToUserTheme(resolved));
  config::ThemeStatus status = std::move(resolved.status);
  status.user = false;
  status.followed = true;
  if (!status.error.empty()) KeepLastGood(before, &status, now);
  now->statuses.push_back(std::move(status));
}

}  // namespace

#if BUILDFLAG(IS_POSIX)
bool IsFolderItself(int folder, const char* name, unsigned char type) {
  if (type != DT_UNKNOWN) return type == DT_DIR;
  struct stat info;
  return fstatat(folder, name, &info, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(info.st_mode);
}
#endif

// The names of the folders in `themes` (a link to a folder is one, as in the rest of the config folder), looking at no more than kMaxThemeFolderEntries entries;
// `cut_short` where there are more, `unreadable` where the folder is there and cannot be listed, `dangling` where an entry is a link that points nowhere.
// The Windows branch, and LinkedThemeTargets below, need checking with the Windows port (#264).
std::vector<std::string> ListThemeFolders(const base::FilePath& themes, bool* cut_short, bool* unreadable, bool* dangling, size_t max_entries) {
  std::vector<std::string> names;
  size_t entries = 0;
#if BUILDFLAG(IS_POSIX)
  // Not base::FileEnumerator, which reads and stats a whole folder before it gives the first name.
  base::ScopedBlockingCall blocking(FROM_HERE, base::BlockingType::MAY_BLOCK);
  const std::unique_ptr<DIR, int (*)(DIR*)> folder(opendir(themes.value().c_str()), &closedir);
  if (!folder) {
    // Not there is "no themes"; anything else, a link to nowhere included, cannot be told from a folder that holds some.
    if (unreadable) *unreadable = (errno != ENOENT && errno != ENOTDIR) || base::IsLink(themes);
    return names;
  }
  while (const dirent* entry = readdir(folder.get())) {
    const std::string name(entry->d_name);
    if (name == "." || name == "..") continue;
    if (++entries > max_entries) {
      *cut_short = true;
      break;
    }
    if (base::DirectoryExists(themes.Append(name))) {
      names.push_back(name);
    } else if (dangling && base::IsLink(themes.Append(name)) && !base::PathExists(themes.Append(name))) {
      *dangling = true;
    }
  }
#else
  // Stops at the first error and says which it was: a folder that cannot be listed is not one with nothing in it.
  // As on POSIX above: not there is "no themes"; a link to nowhere, and a folder that cannot be listed, may hold some.
  if (LeadsNowhere(themes)) {
    if (unreadable) *unreadable = true;
    return names;
  }
  base::FileEnumerator folder(themes, /*recursive=*/false, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES, base::FilePath::StringType(),
                              base::FileEnumerator::FolderSearchPolicy::MATCH_ONLY, base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
  for (base::FilePath path = folder.Next(); !path.empty(); path = folder.Next()) {
    if (++entries > max_entries) {
      *cut_short = true;
      break;
    }
    if (!folder.GetInfo().IsDirectory()) continue;
    if (!LeadsNowhere(path)) {
      names.push_back(path.BaseName().AsUTF8Unsafe());
    } else if (dangling) {
      *dangling = true;
    }
  }
  // A file where the folder should be holds no themes (FILE_ERROR_FAILED, as POSIX has ENOTDIR).
  const base::File::Error error = folder.GetError();
  if (unreadable) *unreadable = error != base::File::FILE_OK && error != base::File::FILE_ERROR_NOT_FOUND && base::DirectoryExists(themes);
#endif
  return names;
}

ShippedThemes ReadShippedThemes(const base::FilePath& defaults_folder) {
  ShippedThemes result;
  result.catalog = UnreadThemeCatalog();
  const base::FilePath themes = defaults_folder.empty() ? base::FilePath() : defaults_folder.AppendASCII(config::kThemesFolderName);
  for (Theme theme : kAllThemes) {
    ThemeDefinition& data = result.catalog[static_cast<size_t>(theme)];
    config::ThemeStatus status;
    status.id = ThemeId(theme);
    status.name = base::UTF16ToUTF8(data.name);
    std::string text;
    const ReadOutcome read = themes.empty() ? ReadOutcome::kAbsent
                                            : ReadRegularFile(themes.AppendASCII(status.id).AppendASCII(config::kThemeFileName), config::kMaxThemeFileBytes, &text);
    if (read != ReadOutcome::kOk) {
      status.error = WhyNotRead(read);
    } else {
      config::ThemeFile file = config::ReadThemeFile(text);
      status.warnings = file.warnings;
      status.more_warnings = file.more_warnings;
      if (!file.ok) {
        status.error = file.error;
      } else if (file.rules != status.id) {
        // A built-in theme is its rule set: a file that names another is not this theme's.
        status.error = "its rules must be \"" + status.id + "\"";
      } else {
        // A shipped file is right or it is not used: a part of it left out would drop the shades people have chosen. (A person's own themes warn and go on.)
        CheckShipped(file, theme, &status);
        if (status.warnings.empty()) {
          for (config::ThemeShade& shade : file.shades) shade.shipped = status.id;
          Fill(file, &data);
          result.files.emplace(status.id, std::move(file));
        } else {
          status.error = "its file has a mistake (" + status.warnings.front() + ")";
        }
      }
    }
    result.statuses.push_back(std::move(status));
  }
  return result;
}

size_t CountThemeFolders(const base::FilePath& config_folder) {
  if (config_folder.empty()) return 0;
  bool cut_short = false;
  std::vector<std::string> names = ListThemeFolders(config_folder.AppendASCII(config::kThemesFolderName), &cut_short);
  const config::ThemeFolders folders = config::SelectThemeFolders(std::move(names), cut_short);
  return folders.read.size() + folders.over.size();
}

UserThemeFiles ReadUserThemes(const base::FilePath& config_folder, const std::map<std::string, config::ThemeFile, std::less<>>& shipped) {
  UserThemeFiles result;
  if (config_folder.empty()) return result;
  const base::FilePath themes = config_folder.AppendASCII(config::kThemesFolderName);
  bool cut_short = false;
  std::vector<std::string> names = ListThemeFolders(themes, &cut_short, &result.unreadable);
  // The config folder itself may be the link that leads nowhere.
#if BUILDFLAG(IS_WIN)
  // Or a folder around it, Crescent's own in %APPDATA%: up to the nearest one that is there, as config_service.cc looks for the files.
  for (base::FilePath folder = config_folder; !result.unreadable; folder = folder.DirName()) {
    result.unreadable = LeadsNowhere(folder);
    if (base::PathExists(folder) || folder.DirName() == folder) break;
  }
#else
  result.unreadable = result.unreadable || (base::IsLink(config_folder) && !base::DirectoryExists(config_folder));
#endif
  config::ThemeFolders chosen = config::SelectThemeFolders(std::move(names), cut_short);

  std::vector<config::ThemeSource> sources;
  for (const std::string& id : chosen.read) {
    sources.push_back(*ReadThemeSource(themes.AppendASCII(id), id, [](const base::FilePath&) { return true; }));
  }
  for (config::UserThemeResult& resolved : config::ResolveUserThemes(sources, shipped, chosen.over)) {
    if (resolved.status.error.empty()) {
      result.themes.push_back(ToUserTheme(resolved));
      CheckBarOutline(result.themes.back(), &resolved.status);
    }
    result.statuses.push_back(std::move(resolved.status));
  }
  for (config::ThemeStatus& skipped : chosen.skipped) result.statuses.push_back(std::move(skipped));
  std::sort(result.statuses.begin(), result.statuses.end(), [](const config::ThemeStatus& a, const config::ThemeStatus& b) { return a.id < b.id; });
  return result;
}

LoadedThemes LoadThemes(const base::FilePath& config_folder, const base::FilePath& omarchy_folder,
                        const std::map<std::string, config::ThemeFile, std::less<>>& shipped, const LoadedThemes& before, bool wait_for_swap) {
  LoadedThemes now;
  UserThemeFiles own = ReadUserThemes(config_folder, shipped);
  if (own.unreadable) {
    // Nothing says these were removed.
    for (const UserTheme& theme : before.themes) {
      if (theme.id == config::kOmarchyThemeId) continue;
      config::ThemeStatus status;
      status.id = theme.id;
      status.user = true;
      status.error = "your themes folder can't be read";
      KeepLastGood(before, &status, &now);
      now.statuses.push_back(std::move(status));
    }
  } else {
    now.themes = std::move(own.themes);
    for (config::ThemeStatus& status : own.statuses) {
      if (!status.error.empty() && !status.skipped) KeepLastGood(before, &status, &now);
      now.statuses.push_back(std::move(status));
    }
  }
  LoadOmarchy(omarchy_folder, shipped, before, wait_for_swap, [](const base::FilePath&) { return true; }, &now);
  std::sort(now.themes.begin(), now.themes.end(), [](const UserTheme& a, const UserTheme& b) { return a.id < b.id; });
  return now;
}

OneTheme::OneTheme() = default;
OneTheme::OneTheme(OneTheme&&) = default;
OneTheme& OneTheme::operator=(OneTheme&&) = default;
OneTheme::~OneTheme() = default;

OneTheme ReadOneTheme(const base::FilePath& config_folder, const base::FilePath& omarchy_folder,
                      const std::map<std::string, config::ThemeFile, std::less<>>& shipped, const std::string& id,
                      base::FunctionRef<bool(const base::FilePath&)> go_on) {
  OneTheme one;
  if (!config::IsThemeId(id)) return one;
  const auto because = [&id](std::string why) {
    OneTheme none;
    none.status.id = id;
    none.status.error = std::move(why);
    return none;
  };
  bool stopped = false;
  const auto ask = [&](const base::FilePath& path) {
    stopped = stopped || !go_on(path);
    return !stopped;
  };
  if (id == config::kOmarchyThemeId) {
    LoadedThemes now;
    LoadOmarchy(omarchy_folder, shipped, LoadedThemes(), /*wait_for_swap=*/false, ask, &now);
    if (now.swapping) return because("Omarchy is changing its theme now; try again");
    if (!now.statuses.empty()) one.status = std::move(now.statuses.front());
    if (!now.themes.empty()) one.theme = std::move(now.themes.front());
    return one;
  }
  const base::FilePath themes = config_folder.AppendASCII(config::kThemesFolderName);
  if (config_folder.empty() || !ask(themes)) return one;
  const ThemeNames names = ListThemeNames(themes);
  // The config folder itself may be the link that leads nowhere.
  if (names.unreadable || (base::IsLink(config_folder) && !base::DirectoryExists(config_folder))) return because("your themes folder can't be read");
  // By the names that are there, not by whether the path leads somewhere: where case does not count, "harbor" would lead to a folder named Harbor.
  const auto is_listed = [&](const std::string& theme) { return std::find(names.all.begin(), names.all.end(), theme) != names.all.end(); };
  const auto is_folder = [&](const std::string& theme) { return ask(themes.AppendASCII(theme)) && base::DirectoryExists(themes.AppendASCII(theme)); };
  if (!is_listed(id)) {
    if (!names.cut_short || !is_folder(id)) return one;
    return because("it is past the first " + std::to_string(config::kMaxThemeFolderEntries) + " entries of the themes folder, which are all that Crescent looks at");
  }
  if (config::IsReservedThemeId(id)) return is_folder(id) ? because("a theme that comes with Crescent has its name") : std::move(one);
  const std::vector<std::string> over = config::SelectThemeFolders(names.folders, names.cut_short).over;
  const auto is_over = [&over](const std::string& theme) { return std::find(over.begin(), over.end(), theme) != over.end(); };
  if (is_over(id)) return because("it is past the first " + std::to_string(config::kMaxUserThemes) + " theme folders, which are all that Crescent reads");
  const std::vector<config::ThemeSource> chain = config::ReadThemeChain(id, [&](const std::string& theme) -> std::optional<config::ThemeSource> {
    if (config::IsReservedThemeId(theme) || is_over(theme) || !is_listed(theme) || !is_folder(theme)) return std::nullopt;
    return ReadThemeSource(themes.AppendASCII(theme), theme, ask);
  });
  if (stopped || chain.empty()) return one;
  config::UserThemeResult resolved = std::move(config::ResolveUserThemes(chain, shipped, over).front());
  if (resolved.status.error.empty()) {
    one.theme = ToUserTheme(resolved);
    CheckBarOutline(*one.theme, &resolved.status);
  }
  one.status = std::move(resolved.status);
  return one;
}

std::vector<base::FilePath> LinkedThemeTargets(const base::FilePath& config_folder, bool* dangling) {
  std::vector<base::FilePath> targets;
  if (config_folder.empty()) return targets;
  auto add = [&targets, dangling](const base::FilePath& link) {
    if (!base::IsLink(link)) return;
#if BUILDFLAG(IS_WIN)
    // MakeAbsoluteFilePath does not follow links here: the path stays the link's own, which the watcher opens through it.
    if (LeadsNowhere(link)) {
      *dangling = true;
      return;
    }
#endif
    const base::FilePath target = base::MakeAbsoluteFilePath(link);
    // Only folders and regular files: a watcher opens what it watches, and a pipe would hold it for ever.
    if (target.empty()) {
      *dangling = true;
      return;
    }
#if BUILDFLAG(IS_POSIX)
    base::stat_wrapper_t info;
    if (base::File::Stat(target, &info) != 0 || (!S_ISDIR(info.st_mode) && !S_ISREG(info.st_mode))) return;
#endif
    if (std::find(targets.begin(), targets.end(), target) == targets.end()) targets.push_back(target);
  };
  const base::FilePath themes = config_folder.AppendASCII(config::kThemesFolderName);
  add(themes);
  bool cut_short = false;
  std::vector<std::string> names = ListThemeFolders(themes, &cut_short, /*unreadable=*/nullptr, dangling);
  for (const std::string& id : config::SelectThemeFolders(std::move(names), cut_short).read) {
    const base::FilePath folder = themes.AppendASCII(id);
    add(folder);
    add(folder.AppendASCII(config::kThemeFileName));
    add(folder.AppendASCII(config::kThemePaletteFileName));
  }
  return targets;
}

}  // namespace crescent
