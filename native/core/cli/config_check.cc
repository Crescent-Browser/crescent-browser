// Copyright 2026 Crescent Authors. MIT License.
// `crescent config check`: the browser's own reading of the config folder, run without the browser.
//
// Nothing here decides what is right. The folder is found by config::ResolveConfigFolder, each file goes through config::LoadLayer and the file's own checks
// (ResolveSettings, ResolveLinks, ResolveCommands, ResolveKeybindings, ResolveRules, ResolveDownloads and the others), and each theme folder through config::ResolveUserThemes, exactly as
// chromium/crescent/config_service.cc and theme_files.cc call them; the words of every error and warning are theirs. What is left to this file is the file system
// (reading the files, listing the themes) and the report. It never writes anything.
//
// What it cannot know, because only the running browser has it: the names of the Profiles and their Spaces (a link rule that names a Profile that does not exist),
// the shortcuts saved in Settings (a line of keybindings.toml that one of them keeps from doing anything), and the browser's URL parser (a site or a `contains` it
// refuses). Those warnings are in config-status.json, in the browser's data folder, once the browser has read the file.
#include <algorithm>
#include <map>
#include <ostream>
#include <set>

#include "native/core/cli/cli.h"
#include "native/core/cli/commands.h"
#include "native/core/fs/fs.h"
#include "native/core/config/commands_map.h"
#include "native/core/config/downloads_map.h"
#include "native/core/config/live_folders_map.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/keybindings_map.h"
#include "native/core/config/layout_map.h"
#include "native/core/config/links_map.h"
#include "native/core/config/loader.h"
#include "native/core/config/places.h"
#include "native/core/config/rules_map.h"
#include "native/core/config/settings_map.h"
#include "native/core/config/theme_files.h"
#include "native/core/config/theme_palette.h"

namespace crescent::cli {

using namespace crescent::fs;  // the file layer moved to native/core/fs (namespace crescent::fs); the tool uses it unqualified

namespace {

using namespace crescent::config;

// The themes that come with Crescent, as IsShippedThemeId has them.
constexpr const char* kShippedThemeIds[] = {"prism", "afterglow", "lumen", "eclipse", "meridian"};

const char* SourceName(FolderSource source) {
  switch (source) {
    case FolderSource::kSwitch: return "switch";
    case FolderSource::kEnvironment: return "environment";
    case FolderSource::kXdgConfigHome: return "xdg_config_home";
    case FolderSource::kHome: return "home";
    case FolderSource::kAppData: return "appdata";
  }
  return "home";
}

const char* SourceText(FolderSource source) {
  switch (source) {
    case FolderSource::kSwitch: return "--dir";
    case FolderSource::kEnvironment: return "CRESCENT_CONFIG_DIR";
    case FolderSource::kXdgConfigHome: return "XDG_CONFIG_HOME";
    case FolderSource::kHome: return "your home folder";
    case FolderSource::kAppData: return "APPDATA";
  }
  return "";
}

// ---- The files ----

std::string ParentPath(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  if (slash == std::string::npos) return {};
  if (slash == 0) return "/";
  return path.substr(0, slash);
}

// lstat said the path is not there. That is "missing" only when the folder around it is a real folder, or is not made yet. A folder that is a link to
// nowhere, or not a folder, or that cannot be looked at, is the problem config_service.cc reports (AbsentOrProblem), not a file the person deleted.
bool ParentSaysMissing(const std::string& path) {
  std::string folder = ParentPath(path);
  while (!folder.empty()) {
    const PathKind kind = KindOf(folder);
    if (kind == PathKind::kAbsent) {
      const std::string parent = ParentPath(folder);
      if (parent == folder) break;
      folder = parent;
      continue;
    }
    if (kind == PathKind::kInaccessible) return false;
    return FollowedKindOf(folder) == PathKind::kFolder;
  }
  return true;
}

// As config_service.cc's ReadUserFile: a link is read like a file, and what cannot be read says so.
UserRead ReadUser(const std::string& path, PathKind* kind_out) {
  UserRead read;
  const PathKind kind = KindOf(path);
  *kind_out = kind;
  read.symlink = kind == PathKind::kLink;
  if (kind == PathKind::kAbsent) {
    if (!ParentSaysMissing(path)) read.kind = UserRead::Kind::kUnreadable;
    return read;
  }
  if (kind == PathKind::kInaccessible) {  // something in the way keeps it from being looked at: not "missing"
    read.kind = UserRead::Kind::kUnreadable;
    return read;
  }
  std::string text;
  switch (ReadRegularFile(path, kMaxUserFileBytes + 1, &text)) {
    case ReadOutcome::kOk:
      if (text.size() > kMaxUserFileBytes) {
        read.kind = UserRead::Kind::kTooLarge;
      } else {
        read.kind = UserRead::Kind::kContent;
        read.text = std::move(text);
      }
      break;
    case ReadOutcome::kTooLarge:
      read.kind = UserRead::Kind::kTooLarge;
      break;
    case ReadOutcome::kAbsent:  // a link that leads nowhere
    case ReadOutcome::kNotRegular:
    case ReadOutcome::kFailed:
      read.kind = UserRead::Kind::kUnreadable;
      break;
  }
  return read;
}

struct Defaults {
  std::optional<std::string> text;
  bool unreadable = false;
};

// A build that ships no default for a file is fine; one that does and cannot be read is a bad build.
Defaults ReadDefaults(const std::string& folder, const std::string& name) {
  Defaults defaults;
  if (folder.empty()) return defaults;
  std::string text;
  switch (ReadRegularFile(Join(folder, name), kMaxUserFileBytes, &text)) {
    case ReadOutcome::kOk: defaults.text = std::move(text); break;
    case ReadOutcome::kAbsent: break;
    case ReadOutcome::kNotRegular:
    case ReadOutcome::kTooLarge:
    case ReadOutcome::kFailed: defaults.unreadable = true; break;
  }
  return defaults;
}

struct LoadedFile {
  FileStatus status;
  std::string fs_problem;  // the file system would not say (could this file be written?): a problem of its own, never a guess
  // The folder around the file leads nowhere (a local/ on a volume that is not mounted, or that links to itself) or cannot be looked at, so nothing is known of the
  // file: config_service.cc's Fingerprint::folder_unreachable. The folder is asked about apart from the file: a failure of the file alone is the file's own problem.
  bool folder_unreachable = false;
  CommandKeyIds key_ids;  // commands.jsonc: the ids of the entries that read cleanly, before the local file is laid over: the ones a key runs, and the ones it does not yet
  Value merged;
  std::vector<CommandOrigin> origins;
  std::vector<std::string> shipped_command_ids;
};

// local/commands.jsonc is checked as commands.jsonc. local/paths.toml is the places file itself, not an overlay of paths.toml.
std::string ResolverName(const std::string& name) {
  if (name == kPathsFileName) return name;
  if (name.starts_with(kLocalFolderPrefix)) {
    const std::string base = name.substr(kLocalFolderPrefix.size());
    if (HasLocalOverlay(base)) return base;
  }
  return name;
}

// What LoadOne in config_service.cc does for one file, with no last good layer (this is a first load) and without what only the browser knows.
// `shipped_command_ids` is for local/commands.jsonc: the ids the shipped file defines.
LoadedFile LoadFile(const std::string& name, const std::string& config_folder, const std::string& defaults_folder, Os os, const CommandKeyIds& key_ids,
                    const std::vector<std::string>* shipped_command_ids = nullptr, const CommandContext* commands = nullptr) {
  const std::string path = Join(config_folder, name);
  const Defaults defaults = ReadDefaults(defaults_folder, name);
  LayerInput input;
  input.name = name;
  input.defaults_text = defaults.text;
  input.defaults_unreadable = defaults.unreadable;
  input.shipped_command_ids = shipped_command_ids;
  PathKind kind = PathKind::kAbsent;
  input.user = ReadUser(path, &kind);
  const std::string text = name == kKeybindingsFileName ? input.user.text : std::string();
  LoadedFile loaded;
  loaded.folder_unreachable = input.user.kind == UserRead::Kind::kUnreadable && (kind == PathKind::kAbsent || kind == PathKind::kInaccessible) && !ParentSaysMissing(path);
  LayerOutput output = LoadLayer(input);
  int write_error = 0;
  output.status.read_only = (kind == PathKind::kFile || kind == PathKind::kFolder || kind == PathKind::kOther) && !IsWritable(path, &write_error);
  if (write_error != 0) loaded.fs_problem = path + " could not be checked for writing: " + ErrnoText(write_error);
  const std::string resolved_name = ResolverName(name);
  if (resolved_name == kSettingsFileName) {
    SettingsResolved resolved = ResolveSettings(output.merged);
    output.status.warnings = std::move(resolved.warnings);
    output.status.more_warnings = resolved.more_warnings;
  } else if (resolved_name == kLinksFileName) {
    LinksResolved resolved = ResolveLinks(output.merged);
    output.status.warnings = std::move(resolved.warnings);
    output.status.more_warnings = resolved.more_warnings;
  } else if (resolved_name == kCommandsFileName) {
    CommandsResolved resolved = ResolveCommands(output.merged, SiteNormalizer(), &output.command_origins, commands);
    output.status.warnings = resolved.warnings;
    output.status.more_warnings = resolved.more_warnings;
    loaded.key_ids = KeyIdsOf(resolved.entries);
  } else if (resolved_name == kMenusFileName) {
    // The entries of commands.jsonc come from the file read before this one (the order in main): the rows may name them.
    MenusResolved resolved = ResolveMenus(output.merged, key_ids.runs, key_ids.waits);
    output.status.warnings = std::move(resolved.warnings);
    output.status.more_warnings = resolved.more_warnings;
  } else if (resolved_name == kLiveFoldersFileName) {
    // Each file says what is wrong with its own tables; a table of local/live-folders.toml that has a shared table's id replaces it, and the shared one is still read.
    LiveFoldersResolved resolved = ResolveLiveFolders(output.merged, commands);
    output.status.warnings = std::move(resolved.warnings);
    output.status.more_warnings = resolved.more_warnings;
  } else if (resolved_name == kRulesFileName) {
    RulesResolved resolved = ResolveRules(output.merged);
    output.status.warnings = std::move(resolved.warnings);
    output.status.more_warnings = resolved.more_warnings;
  } else if (resolved_name == kDownloadsFileName) {
    // This computer's places, so that a folder it does not know or would refuse is said. The tool knows no Downloads, Documents or Desktop folder, so a folder
    // that starts with one of those words is not looked at.
    PlaceInputs places;
    places.os = os;
    if (commands != nullptr) {
      places.home = commands->home;
      places.config_folder = commands->config_folder;
      places.paths = commands->paths;
    }
    DownloadsResolved resolved = ResolveDownloads(output.merged, PatternNormalizer(), commands != nullptr ? &places : nullptr);
    output.status.warnings = std::move(resolved.warnings);
    output.status.more_warnings = resolved.more_warnings;
  } else if (resolved_name == kLayoutFileName) {
    // A widget's click may name an entry of commands.jsonc, read before this file.
    LayoutResolved resolved = ResolveLayout(output.merged, key_ids.runs, key_ids.waits, commands);
    output.status.warnings = std::move(resolved.warnings);
    output.status.more_warnings = resolved.more_warnings;
  } else if (resolved_name == kPathsFileName) {
    PathsResolved resolved = ResolvePaths(output.merged, os);
    output.status.warnings = std::move(resolved.warnings);
    output.status.more_warnings = resolved.more_warnings;
  } else if (resolved_name == kKeybindingsFileName) {
    // Resolved from the text, as the browser does: the warnings name lines. A file that does not read gives the defaults alone.
    const bool read = output.status.state == FileState::kOk || output.status.state == FileState::kSymlink;
    KeybindingsResolved resolved = ResolveKeybindings(read ? text : std::string(), os, key_ids.runs, key_ids.waits);
    output.status.warnings = resolved.warnings;
    output.status.more_warnings = resolved.more_warnings;
    for (const KeyNote& note : resolved.notes) output.status.notes.push_back("line " + std::to_string(note.line) + ": " + note.text);
  }
  loaded.merged = std::move(output.merged);
  loaded.origins = std::move(output.command_origins);
  loaded.shipped_command_ids = std::move(output.shipped_command_ids);
  loaded.status = std::move(output.status);
  return loaded;
}

// The shared file and local/commands.jsonc, read together by the one rule in CombineCommandFiles (loader.h). Keybindings see the entries that result, and each file
// says what the rule gives it.
void CombineCommands(LoadedFile* shared, LoadedFile* local, CommandKeyIds* key_ids, const CommandContext* commands) {
  CombinedCommands combined = CombineCommandFiles(shared->merged, shared->origins, local->merged, local->origins, SiteNormalizer(), commands);
  *key_ids = KeyIdsOf(combined.resolved.entries);
  shared->status.warnings = std::move(combined.shared.warnings);
  shared->status.more_warnings = combined.shared.more_warnings;
  local->status.warnings = std::move(combined.local.warnings);
  local->status.more_warnings = combined.local.more_warnings;
}

// The shared menus.toml and local/menus.toml, read together by the one rule in CombineMenuFiles (menus_map.h): each file says what is wrong with its own nodes.
void CombineMenus(LoadedFile* shared, LoadedFile* local, const CommandKeyIds& key_ids) {
  CombinedMenus combined = CombineMenuFiles(shared->merged, local->merged, key_ids.runs, key_ids.waits);
  shared->status.warnings = std::move(combined.shared.warnings);
  shared->status.more_warnings = combined.shared.more_warnings;
  local->status.warnings = std::move(combined.local.warnings);
  local->status.more_warnings = combined.local.more_warnings;
}

// The shared rules.toml and local/rules.toml, read together by the one rule in CombineRuleFiles (rules_map.h).
void CombineRules(LoadedFile* shared, LoadedFile* local) {
  CombinedRules combined = CombineRuleFiles(shared->merged, local->merged);
  shared->status.warnings = std::move(combined.shared.warnings);
  shared->status.more_warnings = combined.shared.more_warnings;
  local->status.warnings = std::move(combined.local.warnings);
  local->status.more_warnings = combined.local.more_warnings;
}

// downloads.toml with local/downloads.toml: each file keeps what was said about its own tables. What the cap on rules does to the two together can differ from what
// it does to either one (a local table with a new id is one more, and one that replaces a shared table moves to the end). A file whose ignored rules differ, and a
// local file with an ignored table that replaces a shared one, has its own count of them taken back and is told their ids, first.
void CombineDownloads(LoadedFile* shared, LoadedFile* local) {
  constexpr size_t kMaxNamed = 20;
  const std::vector<std::string> together = ResolveDownloads(OverlayEntries(shared->merged, local->merged, OverlayKindKey(kDownloadsFileName)).merged).dropped;
  const Value* shared_rules = shared->merged.Find("download");
  const Value* local_rules = local->merged.Find("download");
  const auto in = [](const Value* rules, const std::string& id) { return rules != nullptr && rules->IsTable() && rules->Find(id) != nullptr; };
  for (LoadedFile* file : {shared, local}) {
    const std::vector<std::string> alone = ResolveDownloads(file->merged).dropped;
    std::vector<std::string> here;  // the ignored rules that come from this file
    for (const std::string& id : together) {
      if (in(local_rules, id) == (file == local)) here.push_back(id);
    }
    // Someone who wrote a replacement has to learn that it does nothing, even when the local file is over the cap by itself.
    const auto replaces = [&](const std::string& id) { return file == local && in(shared_rules, id); };
    const bool override_ignored = std::any_of(here.begin(), here.end(), replaces);
    if (!override_ignored && std::is_permutation(here.begin(), here.end(), alone.begin(), alone.end())) continue;
    std::vector<std::string>& warnings = file->status.warnings;
    if (!alone.empty()) {
      const auto own = std::find(warnings.begin(), warnings.end(), DownloadsCapWarning(alone.size()));
      if (own != warnings.end()) {
        warnings.erase(own);
      } else if (file->status.more_warnings > 0) {
        --file->status.more_warnings;
      }
    }
    if (here.empty()) continue;
    // Every ignored replacement is named. Of the other ids the first kMaxNamed are, and the rest are counted.
    std::string named;
    size_t others = 0;
    for (const std::string& id : here) {
      if (!replaces(id) && ++others > kMaxNamed) continue;
      named += (named.empty() ? "" : ", ") + id;
    }
    if (others > kMaxNamed) named += " and " + std::to_string(others - kMaxNamed) + " more";
    warnings.insert(warnings.begin(), std::string(kDownloadsFileName) + " and " + LocalFileName(kDownloadsFileName) + " together have more than " +
                                          std::to_string(kMaxDownloadRules) + " rules; ignored from this file: " + named);
    if (warnings.size() > kMaxDownloadsWarnings) {
      warnings.pop_back();
      ++file->status.more_warnings;
    }
  }
}

// The shared layout.toml and local/layout.toml, read together by the one rule in CombineLayoutFiles (layout_map.h).
void CombineLayout(LoadedFile* shared, LoadedFile* local, const CommandKeyIds& key_ids, const CommandContext* commands) {
  CombinedLayout combined = CombineLayoutFiles(shared->merged, local->merged, key_ids.runs, key_ids.waits, commands);
  shared->status.warnings = std::move(combined.shared.warnings);
  shared->status.more_warnings = combined.shared.more_warnings;
  local->status.warnings = std::move(combined.local.warnings);
  local->status.more_warnings = combined.local.more_warnings;
}

// ---- The themes ----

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

void Warn(ThemeStatus* status, std::string line) {
  if (status->warnings.size() < kMaxThemeWarnings) {
    status->warnings.push_back(std::move(line));
  } else {
    ++status->more_warnings;
  }
}

// What a shipped file may not leave out or write (theme_files.cc, CheckShipped).
void CheckShipped(const ThemeFile& file, const std::string& id, ThemeStatus* status) {
  if (!file.base.empty() || !file.base_error.empty()) Warn(status, "base is not supported in the themes that come with Crescent and is ignored; the rule set is written as rules");
  if (file.name.empty()) Warn(status, "there is no name");
  if (file.shades.empty() && id != "prism") Warn(status, "there are no shades");
  if (!file.default_shade.empty() &&
      std::none_of(file.shades.begin(), file.shades.end(), [&](const ThemeShade& shade) { return shade.id == file.default_shade; })) {
    Warn(status, "default_shade names no shade");
  }
}

// The five themes that come with Crescent, read as ReadShippedThemes does. `files` gets those that loaded, by id.
std::vector<ThemeStatus> ReadShipped(const std::string& defaults_folder, std::map<std::string, ThemeFile, std::less<>>* files) {
  std::vector<ThemeStatus> statuses;
  for (const char* id : kShippedThemeIds) {
    ThemeStatus status;
    status.id = id;
    std::string text;
    const ReadOutcome read = defaults_folder.empty() ? ReadOutcome::kAbsent
                                                     : ReadRegularFile(Join(Join(Join(defaults_folder, kThemesFolderName), id), kThemeFileName), kMaxThemeFileBytes, &text);
    if (read != ReadOutcome::kOk) {
      status.error = WhyNotRead(read);
    } else {
      ThemeFile file = ReadThemeFile(text);
      status.warnings = file.warnings;
      status.more_warnings = file.more_warnings;
      if (!file.ok) {
        status.error = file.error;
      } else if (file.rules != status.id) {
        status.error = "its rules must be \"" + status.id + "\"";
      } else {
        CheckShipped(file, status.id, &status);
        if (status.warnings.empty()) {
          for (ThemeShade& shade : file.shades) shade.shipped = status.id;
          files->emplace(status.id, std::move(file));
        } else {
          status.error = "its file has a mistake (" + status.warnings.front() + ")";
        }
      }
    }
    statuses.push_back(std::move(status));
  }
  return statuses;
}

// The person's own themes, as ReadUserThemes does.
std::vector<ThemeStatus> ReadUserThemeFolders(const std::string& config_folder, const std::map<std::string, ThemeFile, std::less<>>& shipped) {
  std::vector<ThemeStatus> statuses;
  const std::string themes = Join(config_folder, kThemesFolderName);
  Listing listing = ListFolders(themes, kMaxThemeFolderEntries);
  // Not listed whole (the folder, or an entry in it, could not be looked at): no themes are read, and the person is told.
  if (listing.error != 0) {
    ThemeStatus status;
    status.user = true;
    status.error = "your themes folder can't be read (" + ErrnoText(listing.error) + ")";
    statuses.push_back(std::move(status));
    return statuses;
  }
  ThemeFolders chosen = SelectThemeFolders(std::move(listing.names), listing.cut_short);
  std::vector<ThemeSource> sources;
  for (const std::string& id : chosen.read) {
    ThemeSource source;
    source.id = id;
    const std::string folder = Join(themes, id);
    const ReadOutcome read = ReadRegularFile(Join(folder, kThemeFileName), kMaxThemeFileBytes, &source.text);
    std::string colors;
    const ReadOutcome palette = ReadRegularFile(Join(folder, kThemePaletteFileName), kMaxThemeFileBytes, &colors);
    if (palette == ReadOutcome::kOk) {
      source.palette = std::move(colors);
      int light_error = 0;
      const PathKind light = KindOf(Join(folder, kLightModeFileName), &light_error);
      if (light == PathKind::kInaccessible) source.palette_error = "its light.mode cannot be looked at (" + ErrnoText(light_error) + ")";
      source.light_mode_file = light != PathKind::kAbsent && light != PathKind::kInaccessible;
    } else if (palette != ReadOutcome::kAbsent) {
      source.palette_error = palette == ReadOutcome::kTooLarge ? "larger than 64 KiB" : "it cannot be read";
    }
    // A colors.toml may stand alone.
    if (read != ReadOutcome::kOk && (read != ReadOutcome::kAbsent || palette == ReadOutcome::kAbsent)) source.error = WhyNotRead(read);
    if (read != ReadOutcome::kOk) source.text.clear();
    sources.push_back(std::move(source));
  }
  for (UserThemeResult& resolved : ResolveUserThemes(sources, shipped, chosen.over)) statuses.push_back(std::move(resolved.status));
  for (ThemeStatus& skipped : chosen.skipped) statuses.push_back(std::move(skipped));
  std::sort(statuses.begin(), statuses.end(), [](const ThemeStatus& a, const ThemeStatus& b) { return a.id < b.id; });
  return statuses;
}

// Follow Omarchy, as LoadOmarchy in chromium/crescent/theme_files.cc does on a first load: Omarchy's state folder, if it is there, and the colours of its current theme,
// checked by the same code (config::ResolveOmarchyTheme). Nothing is said when there is no colors.toml, as there. Omarchy swaps the theme folder while it switches, so the
// folder is looked at before and after; if it changed, the check says so and asks to be run again.
void ReadOmarchy(const Environment& env, const std::map<std::string, ThemeFile, std::less<>>& shipped, std::vector<ThemeStatus>* statuses, std::vector<std::string>* notes) {
  OmarchyInputs inputs;
  inputs.os = env.os;
  inputs.xdg_state_home = env.Var("XDG_STATE_HOME");
  inputs.home = env.Var("HOME");
  const FolderResult folder = ResolveOmarchyFolder(inputs);
  if (!folder.ok) return;
  // What cannot be looked at is a problem of Follow Omarchy, said with the path and the reason; it is never taken for "no Omarchy" or "no colours".
  auto problem = [&](const std::string& path, int why) {
    ThemeStatus status;
    status.id = kOmarchyThemeId;
    status.name = "Follow Omarchy";
    status.followed = true;
    status.error = path + " cannot be looked at (" + ErrnoText(why) + ")";
    statuses->push_back(std::move(status));
  };
  int why = 0;
  const PathKind state = FollowedKindOf(folder.path, &why);
  if (state == PathKind::kInaccessible) return problem(folder.path, why);
  if (state != PathKind::kFolder) return;
  const std::string current = Join(folder.path, "current");
  const std::string theme_folder = Join(current, "theme");
  const std::string generation_file = Join(current, "theme.generation");
  int generation_error = 0;
  auto generation = [&] {
    std::string token;
    if (ReadRegularFile(generation_file, 256, &token, &generation_error) != ReadOutcome::kOk) token.clear();
    return token;
  };
  const std::string token = generation();
  if (generation_error != 0) return problem(generation_file, generation_error);
  int identity_error = 0;
  const std::string identity = FolderIdentity(theme_folder, &identity_error);
  if (identity_error != 0 && identity_error != ENOENT && identity_error != ENOTDIR) return problem(theme_folder, identity_error);
  std::string colors;
  int read_error = 0;
  const std::string colors_file = Join(theme_folder, kThemePaletteFileName);
  const ReadOutcome read = ReadRegularFile(colors_file, kMaxThemeFileBytes, &colors, &read_error);
  if (read == ReadOutcome::kAbsent) return;
  int light_error = 0;
  const PathKind light = KindOf(Join(theme_folder, kLightModeFileName), &light_error);
  if (light == PathKind::kInaccessible) return problem(Join(theme_folder, kLightModeFileName), light_error);
  const std::string token_after = generation();
  if (generation_error != 0) return problem(generation_file, generation_error);
  int identity_after_error = 0;
  const std::string identity_after = FolderIdentity(theme_folder, &identity_after_error);
  if (identity_after_error != 0 && identity_after_error != ENOENT && identity_after_error != ENOTDIR) return problem(theme_folder, identity_after_error);
  if (token_after != token || identity_after != identity) {
    notes->push_back("Omarchy was switching its theme while this ran, so Follow Omarchy was not checked. Run the check again.");
    return;
  }
  const OmarchyPaletteRead outcome = read == ReadOutcome::kOk ? OmarchyPaletteRead::kOk : read == ReadOutcome::kTooLarge ? OmarchyPaletteRead::kTooLarge : OmarchyPaletteRead::kUnreadable;
  ThemeStatus resolved = ResolveOmarchyTheme(outcome, std::move(colors), light != PathKind::kAbsent, shipped).status;
  if (read == ReadOutcome::kFailed && !resolved.error.empty() && read_error != 0) resolved.error += " (" + ErrnoText(read_error) + ")";
  statuses->push_back(std::move(resolved));
}

// ---- The report ----

std::string Indented(const std::string& text, const std::string& prefix) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    out += text[i];
    if (text[i] == '\n' && i + 1 < text.size()) out += prefix;
  }
  return out;
}

std::string StateText(const FileStatus& file) {
  switch (file.state) {
    case FileState::kOk: return "ok";
    case FileState::kSymlink: return "ok (a link)";
    case FileState::kMissing: return file.name == kPathsFileName ? "not there" : "not there; Crescent's defaults apply";
    case FileState::kError: return "ERROR, line " + std::to_string(file.error.line) + ", column " + std::to_string(file.error.column) + ": " + file.error.message;
    case FileState::kUnreadable: return "ERROR: cannot be read";
    case FileState::kTooLarge: return "ERROR: larger than 1 MiB, not read";
  }
  return "";
}

bool IsFileProblem(const FileStatus& file) {
  return file.state == FileState::kError || file.state == FileState::kUnreadable || file.state == FileState::kTooLarge;
}

struct Report {
  int exit_code = kExitOk;
  std::string folder_source;                 // "" when no folder was chosen
  std::string defaults_folder;               // "" when none was found
  StatusDocument document;
  std::vector<std::string> problems;         // one sentence for each error, the same words Settings uses
  std::vector<std::string> fs_problems;      // what the file system would not say (a path and a reason): also in `problems`, and shown in the text
  std::string folder_exists_error;           // when whether the config folder exists could not be found out
  size_t warning_count = 0;
  StatusLine summary;
  std::vector<std::string> notes;
};

const char* SummaryKind(StatusLine::Kind kind) {
  switch (kind) {
    case StatusLine::Kind::kNoFiles: return "no_files";
    case StatusLine::Kind::kAllLoaded: return "all_loaded";
    case StatusLine::Kind::kProblem: return "problem";
    case StatusLine::Kind::kWarning: return "warning";
  }
  return "no_files";
}

std::string BuildJson(const Report& report) {
  std::string out = "{\n  \"version\": 1,\n  \"command\": \"config check\",\n";
  out += std::string("  \"ok\": ") + (report.exit_code == kExitOk ? "true" : "false") + ",\n  \"exitCode\": " + std::to_string(report.exit_code) + ",\n";
  out += "  \"summary\": {\"kind\": " + JsonString(SummaryKind(report.summary.kind)) + ", \"text\": " + JsonString(report.summary.text) + "},\n";
  out += "  \"problems\": [";
  for (size_t i = 0; i < report.problems.size(); ++i) out += (i ? ", " : "") + JsonString(report.problems[i]);
  out += "],\n  \"warningCount\": " + std::to_string(report.warning_count) + ",\n  \"notes\": [";
  for (size_t i = 0; i < report.notes.size(); ++i) out += (i ? ", " : "") + JsonString(report.notes[i]);
  out += "],\n  \"folderSource\": " + (report.folder_source.empty() ? std::string("null") : JsonString(report.folder_source));
  out += ",\n  \"defaultsFolder\": " + (report.defaults_folder.empty() ? std::string("null") : JsonString(report.defaults_folder));
  std::string status = BuildStatusJson(report.document);
  while (!status.empty() && status.back() == '\n') status.pop_back();
  out += ",\n  \"status\": " + Indented(status, "  ") + "\n}\n";
  return out;
}

// Each piece that comes from the person or the file system is escaped on its own (ShownName) before the report's own line breaks are added, so a newline in a
// path is shown as \x0a and cannot start a line of its own.
void WriteText(const Report& report, std::ostream& out) {
  const StatusDocument& document = report.document;
  const auto shown = [](const std::string& text) { return ShownName(text); };
  if (document.folder.empty()) {
    out << "No config folder: " << shown(document.folder_error) << "\n";
  } else {
    out << "Config folder: " << shown(document.folder) << " (from " << SourceText(report.folder_source == "switch" ? FolderSource::kSwitch
                                                                         : report.folder_source == "environment" ? FolderSource::kEnvironment
                                                                         : report.folder_source == "xdg_config_home" ? FolderSource::kXdgConfigHome
                                                                         : report.folder_source == "appdata" ? FolderSource::kAppData
                                                                                                             : FolderSource::kHome)
        << ")\n";
    if (document.folder_exists_unknown) out << "Whether it exists could not be found out" << (report.folder_exists_error.empty() ? std::string() : " (" + shown(report.folder_exists_error) + ")") << ".\n";
    else if (!document.folder_exists) out << "It does not exist yet.\n";
  }
  for (const std::string& note : report.notes) out << "Note: " << shown(note) << "\n";
  if (!document.files.empty()) out << "\nFiles\n";
  size_t width = 0;
  for (const FileStatus& file : document.files) width = std::max(width, file.name.size());
  for (const FileStatus& file : document.files) {
    out << "  " << file.name << std::string(width - file.name.size() + 2, ' ') << shown(StateText(file));
    if (!file.defaults_error.empty()) out << " (Crescent's own default could not be read: " << shown(file.defaults_error) << ")";
    out << "\n";
    for (const std::string& warning : file.warnings) out << "      warning: " << shown(warning) << "\n";
    if (file.more_warnings > 0) out << "      warning: and " << file.more_warnings << " more\n";
    for (const std::string& note : file.notes) out << "      note: " << shown(note) << "\n";
  }
  bool any_user = false;
  for (const ThemeStatus& theme : document.themes) any_user = any_user || theme.user;
  if (any_user) out << "\nYour themes\n";
  for (const ThemeStatus& theme : document.themes) {
    if (!theme.user) continue;
    const std::string label = theme.id.empty() ? "themes/" : theme.id;
    out << "  " << shown(label) << "  " << (theme.error.empty() ? "ok" : "ERROR: " + shown(theme.error)) << "\n";
    for (const std::string& warning : theme.warnings) out << "      warning: " << shown(warning) << "\n";
    if (theme.more_warnings > 0) out << "      warning: and " << theme.more_warnings << " more\n";
  }
  for (const ThemeStatus& theme : document.themes) {
    if (theme.followed) {
      out << "\nFollow Omarchy  " << (theme.error.empty() ? "ok" : "ERROR: " + shown(theme.error)) << "\n";
      for (const std::string& warning : theme.warnings) out << "      warning: " << shown(warning) << "\n";
      if (theme.more_warnings > 0) out << "      warning: and " << theme.more_warnings << " more\n";
    } else if (!theme.user && !theme.error.empty()) {
      out << "\nCrescent's own " << shown(theme.id) << " theme could not be read: " << theme.error << "\n";
    }
  }
  if (!report.fs_problems.empty()) out << "\nCould not be checked\n";
  for (const std::string& line : report.fs_problems) out << "  " << shown(line) << "\n";
  out << "\nResult: " << shown(report.summary.text) << "\n";
}

}  // namespace

int RunConfigCheck(const Invocation& invocation, Context& context) {
  const Environment& env = context.env;
  Report report;

  FolderInputs inputs;
  inputs.os = env.os;
  inputs.switch_dir = invocation.Option("dir");
  inputs.env_dir = env.Var("CRESCENT_CONFIG_DIR");
  inputs.xdg_config_home = env.Var("XDG_CONFIG_HOME");
  inputs.home = env.Var("HOME");
  inputs.appdata = env.Var("APPDATA");
  const FolderResult folder = ResolveConfigFolder(inputs);

  StatusDocument& document = report.document;
  if (!folder.ok) {
    document.folder_error = folder.error;
    report.summary.kind = StatusLine::Kind::kProblem;
    report.summary.text = NoFolderStatusLine(folder.error, {});
    report.exit_code = kExitNoFolder;
  } else {
    document.folder = folder.path;
    report.folder_source = SourceName(folder.source);
    // Whether it can be listed, not only whether it is there: a folder that cannot be searched would show every file as "not there".
    int probe_error = 0;
    const FolderAccess access = ProbeFolder(folder.path, &probe_error);
    document.folder_exists = access == FolderAccess::kOk || access == FolderAccess::kNotFolder;
    if (access == FolderAccess::kNotFolder) {
      // ENOTDIR comes both from the path itself being a file and from a file in place of a parent (~/.config a file): only the first means it is there.
      int exists_error = 0;
      const PathKind there = KindOf(folder.path, &exists_error);
      document.folder_exists = there != PathKind::kAbsent && there != PathKind::kInaccessible;
      if (there == PathKind::kInaccessible) {
        document.folder_exists_unknown = true;
        report.folder_exists_error = ErrnoText(exists_error);
      }
    }
    if (access == FolderAccess::kDenied || access == FolderAccess::kFailed) {
      // It could not be opened: that does not say whether it is there (a parent that cannot be searched hides it). Look at it itself.
      int exists_error = 0;
      const PathKind there = KindOf(folder.path, &exists_error);
      document.folder_exists = there != PathKind::kAbsent && there != PathKind::kInaccessible;
      if (there == PathKind::kInaccessible) {
        document.folder_exists_unknown = true;
        report.folder_exists_error = ErrnoText(exists_error);
      }
    }
    std::string why;
    switch (access) {
      case FolderAccess::kOk: break;
      case FolderAccess::kMissing:
        why = KindOf(folder.path) == PathKind::kLink ? "The config folder " + folder.path + " is a link that leads nowhere." : "The config folder " + folder.path + " does not exist.";
        break;
      case FolderAccess::kNotFolder: {
        // ENOTDIR also comes from a file standing where a parent folder should be (~/.config a file): then the folder itself does not exist, and the
        // summary names what is in the way.
        if (KindOf(folder.path) == PathKind::kAbsent) {
          std::string blocker = folder.path;
          while (true) {
            const size_t slash = blocker.find_last_of('/');
            if (slash == std::string::npos || slash == 0) break;
            blocker = blocker.substr(0, slash);
            const PathKind kind = KindOf(blocker);
            if (kind == PathKind::kAbsent) continue;
            if (kind != PathKind::kFolder) {
              why = "The config folder " + folder.path + " does not exist: " + blocker + " is a file, not a folder.";
            }
            break;
          }
          if (why.empty()) why = "The config folder " + folder.path + " does not exist.";
        } else {
          why = "The config folder " + folder.path + " is not a folder.";
        }
        break;
      }
      case FolderAccess::kDenied: why = "The config folder " + folder.path + " cannot be read (permission denied)."; break;
      case FolderAccess::kFailed: why = "The config folder " + folder.path + " cannot be read (" + ErrnoText(probe_error) + ")."; break;
    }
    if (!why.empty()) {
      document.folder_error = why;
      report.summary.kind = StatusLine::Kind::kProblem;
      report.summary.text = why;
      report.exit_code = kExitNoFolder;
    }
  }

  if (report.exit_code == kExitOk) {
    const DefaultsLocation located = FindDefaults(env);
    report.defaults_folder = located.folder;
    int defaults_error = 0;
    const PathKind defaults_kind = report.defaults_folder.empty() ? PathKind::kFolder : FollowedKindOf(report.defaults_folder, &defaults_error);
    std::vector<std::string>& fs_problems = report.fs_problems;
    if (!located.error.empty()) fs_problems.push_back(located.error);
    if (defaults_kind == PathKind::kInaccessible) {
      // Not "no defaults": the folder is there and cannot be looked at. It is kept, so that every file read in it says why it failed.
      fs_problems.push_back("The defaults folder " + report.defaults_folder + " cannot be looked at (" + ErrnoText(defaults_error) + ")");
    } else if (defaults_kind != PathKind::kFolder) {
      report.notes.push_back("The defaults folder " + report.defaults_folder + (defaults_kind == PathKind::kAbsent ? " does not exist." : " is not a folder."));
      report.defaults_folder.clear();
    } else if (report.defaults_folder.empty()) {
      report.notes.push_back("Crescent's shipped defaults were not found next to this program. Run crescent from inside Crescent Browser.app, or through a link to it.");
    }

    // commands.jsonc first, then local/commands.jsonc laid over it: keybindings.toml names an id from that result, not from either file alone.
    // Places are read first so a {path:name} in a command can be checked against this computer.
    CommandContext command_context;
    command_context.check_places = true;
    command_context.windows = env.os == Os::kWindows;
    command_context.home = env.Var("HOME").value_or("");
    command_context.config_folder = document.folder;
    LoadedFile paths_loaded = LoadFile(kPathsFileName, document.folder, report.defaults_folder, env.os, {});
    command_context.paths = ResolvePaths(paths_loaded.merged, env.os).paths;
    const bool local_folder_said = paths_loaded.folder_unreachable;  // by local/paths.toml, which is always listed
    std::map<std::string, FileStatus> by_name;
    CommandKeyIds key_ids;
    std::vector<std::string> order = {kCommandsFileName};
    for (const char* known : kKnownFiles) {
      if (std::string(known) != kCommandsFileName) order.push_back(known);
    }
    for (const std::string& name : order) {
      // The programs of a Live Folder and of a widget are read like the program of a command: a {path:name} is checked against the places of this computer. So are a
      // download rule's.
      const CommandContext* commands =
          name == kCommandsFileName || name == kLiveFoldersFileName || name == kDownloadsFileName || name == kLayoutFileName ? &command_context : nullptr;
      LoadedFile loaded = name == kPathsFileName ? std::move(paths_loaded) : LoadFile(name, document.folder, report.defaults_folder, env.os, key_ids, nullptr, commands);
      if (!loaded.fs_problem.empty()) fs_problems.push_back(loaded.fs_problem);
      if (HasLocalOverlay(name)) {
        // No shipped default. A missing local file is not listed, so a folder without one reads as it did before. Nor is local/layout.toml behind a local/ that
        // cannot be reached and that local/paths.toml has said: the browser keeps a status of its own for local/layout.toml only once it has seen it.
        const std::vector<std::string>* shipped = name == kCommandsFileName ? &loaded.shipped_command_ids : nullptr;
        LoadedFile local = LoadFile(LocalFileName(name), document.folder, "", env.os, {}, shipped, commands);
        const bool said_already = name == kLayoutFileName && local.folder_unreachable && local_folder_said;
        if (local.status.state != FileState::kMissing && !said_already) {
          if (!local.fs_problem.empty()) fs_problems.push_back(local.fs_problem);
          if (name == kCommandsFileName) CombineCommands(&loaded, &local, &key_ids, commands);
          else if (name == kMenusFileName) CombineMenus(&loaded, &local, key_ids);
          else if (name == kRulesFileName) CombineRules(&loaded, &local);
          else if (name == kDownloadsFileName) CombineDownloads(&loaded, &local);
          else if (name == kLayoutFileName) CombineLayout(&loaded, &local, key_ids, commands);
          const std::string local_name = local.status.name;
          by_name[local_name] = std::move(local.status);
        } else if (name == kCommandsFileName) {
          key_ids = std::move(loaded.key_ids);
        }
      } else if (name == kCommandsFileName) {
        key_ids = std::move(loaded.key_ids);
      }
      by_name[name] = std::move(loaded.status);
    }
    for (const char* name : kKnownFiles) {
      document.files.push_back(by_name[name]);
      const std::string local_name = LocalFileName(name);
      const auto local = by_name.find(local_name);
      if (local != by_name.end()) document.files.push_back(local->second);
    }

    std::map<std::string, ThemeFile, std::less<>> shipped_files;
    document.themes = ReadShipped(report.defaults_folder, &shipped_files);
    for (ThemeStatus& theme : ReadUserThemeFolders(document.folder, shipped_files)) document.themes.push_back(std::move(theme));
    ReadOmarchy(env, shipped_files, &document.themes, &report.notes);

    report.summary = SummarizeStatus(document.files, document.themes);
    for (const FileStatus& file : document.files) {
      if (IsFileProblem(file)) report.problems.push_back(SummarizeStatus({file}).text);
      if (!file.defaults_error.empty()) report.problems.push_back("Crescent's own defaults could not be read (" + file.name + ")");
      report.warning_count += file.warnings.size() + file.more_warnings;
    }
    for (const ThemeStatus& theme : document.themes) {
      if (!theme.error.empty()) {
        report.problems.push_back(theme.user ? FindUserThemeProblem({theme}).text : ThemeProblemLine({theme}));
      }
      report.warning_count += theme.warnings.size() + theme.more_warnings;
    }
    for (const std::string& line : fs_problems) report.problems.push_back(line);
    if (report.defaults_folder.empty() && located.error.empty()) report.problems.push_back("Crescent's shipped defaults were not found, so the themes that come with Crescent could not be read");
    if (document.folder_exists_unknown) report.problems.push_back("Whether the config folder exists could not be found out (" + report.folder_exists_error + ")");
    if (!report.problems.empty()) report.exit_code = kExitProblem;
    // The summary never says everything is fine while a problem is listed: the first problem is the summary.
    if (!report.problems.empty() && report.summary.kind != StatusLine::Kind::kProblem) {
      report.summary.kind = StatusLine::Kind::kProblem;
      report.summary.text = report.problems.front() + (report.problems.size() > 1 ? " (and " + std::to_string(report.problems.size() - 1) + " more)" : std::string());
    }
  }

  // Paths come from the person (--dir, CRESCENT_CONFIG_DIR) and from the file system: a character a terminal does not show as itself is escaped, in the JSON as
  // \uXXXX (decoded the same) and in the text as \xNN, so no printed path can reorder or hide what follows it.
  if (invocation.Flag("json")) {
    context.out << EscapeJsonFormatChars(BuildJson(report));
  } else {
    WriteText(report, context.out);
  }
  return report.exit_code;
}

}  // namespace crescent::cli
