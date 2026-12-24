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
#include <array>
#include <cerrno>
#include <map>
#include <optional>
#include <ostream>
#include <set>

#include "native/core/cli/cli.h"
#include "native/core/cli/commands.h"
#include "native/core/fs/fs.h"
#include "native/core/config/boost_files.h"
#include "native/core/config/commands_map.h"
#include "native/core/config/downloads_map.h"
#include "native/core/config/live_folders_map.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/modes_map.h"
#include "native/core/config/keybindings_map.h"
#include "native/core/config/layout_map.h"
#include "native/core/config/links_map.h"
#include "native/core/config/loader.h"
#include "native/core/config/pages_map.h"
#include "native/core/config/pages_schedule.h"
#include "native/core/config/places.h"
#include "native/core/config/rules_map.h"
#include "native/core/config/secret_scan.h"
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

// What looks like a secret in a file the person wrote: the line and the kind, never the text. Said after what the file's reader says.
std::vector<std::string> SecretWarnings(std::string_view text) {
  std::vector<std::string> lines;
  for (const SecretFinding& finding : LooksLikeSecret(text)) lines.push_back(SecretFindingText(finding));
  return lines;
}

void AddLines(const std::vector<std::string>& lines, std::vector<std::string>* warnings) { warnings->insert(warnings->end(), lines.begin(), lines.end()); }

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
  std::vector<std::string> secret_warnings;  // of the person's own file, added once the two files are combined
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
  loaded.secret_warnings = SecretWarnings(input.user.text);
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

// ---- Modes ----

// modes/<id>.toml, as the browser reads each one (modes_map.h). Sites in a mode's rules are read without the browser's own normalizer, as rules.toml's are here.
std::vector<FileStatus> ReadModes(const std::string& config_folder) {
  std::vector<FileStatus> statuses;
  if (config_folder.empty()) return statuses;
  const std::string folder = Join(config_folder, kModesFolderName);
  constexpr size_t kMostNames = 1000;
  Listing listing = ListEntries(folder, kMostNames);
  FileStatus of_folder;
  of_folder.name = kModesFolderName;
  if (listing.error != 0 || listing.cut_short) {
    of_folder.state = FileState::kUnreadable;
    statuses.push_back(std::move(of_folder));
    return statuses;
  }
  ModeFiles files = SelectModeFiles(listing.names);
  if (!files.warnings.empty()) {
    of_folder.state = FileState::kOk;
    of_folder.warnings = std::move(files.warnings);
    statuses.push_back(std::move(of_folder));
  }
  for (const std::string& id : files.ids) {
    FileStatus status;
    status.name = ModeFileName(id);
    std::string text;
    switch (ReadRegularFile(Join(folder, id + ".toml"), kMaxModeFileBytes, &text)) {
      case ReadOutcome::kOk: {
        const ParseResult parsed = Parse(text);
        if (parsed.ok) {
          status.state = FileState::kOk;
          Mode mode = ResolveMode(id, parsed.value);
          status.warnings = std::move(mode.warnings);
          status.more_warnings = mode.more_warnings;
        } else {
          status.state = FileState::kError;
          status.error = parsed.error;
        }
        AddLines(SecretWarnings(text), &status.warnings);
        break;
      }
      case ReadOutcome::kTooLarge:
        status.state = FileState::kError;
        status.error.line = 1;
        status.error.column = 1;
        status.error.message = "larger than 64 KiB, not read";
        break;
      case ReadOutcome::kAbsent:
      case ReadOutcome::kNotRegular:
      case ReadOutcome::kFailed:
        status.state = FileState::kUnreadable;
        break;
    }
    statuses.push_back(std::move(status));
  }
  return statuses;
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

// ---- Pages: pages.toml and pages/<name>/page.toml ----

struct PageStatus {
  std::string id;  // the folder's name, which is a page id (it was checked before the folder was read)
  bool ok = false;
  std::string error;
  size_t error_line = 0;
  size_t error_column = 0;
  size_t sections = 0;
  std::string needs;  // what the page loads or runs, in counts (PageNeedsSummary); empty when nothing
  std::vector<std::string> warnings;
  size_t more_warnings = 0;
};

struct PagesStatus {
  bool schedule_present = false;
  bool schedule_ok = false;
  std::string schedule_error;
  size_t schedule_error_line = 0;
  size_t schedule_error_column = 0;
  bool tz_named = false;       // tz names a zone (else "local"); the name itself is never shown
  bool default_named = false;  // default names a page or a mod's start page (else Crescent's own); the name itself is never shown
  size_t entries = 0;
  std::vector<std::string> schedule_warnings;
  size_t schedule_more_warnings = 0;
  std::string folder_error;                 // pages/ could not be listed
  std::vector<PageStatus> pages;            // in byte order of the id
  std::vector<PageFolderSkip> skipped;      // folders in pages/ that are not read, with the reason
  std::vector<std::string> unread_pages;    // page ids left out only because at most 16 pages are read
  bool listing_cut_short = false;           // pages/ has more entries than were looked at
  bool Any() const { return schedule_present || !folder_error.empty() || !pages.empty() || !skipped.empty(); }
  size_t WarningCount() const {
    size_t count = schedule_warnings.size() + schedule_more_warnings + skipped.size();
    for (const PageStatus& page : pages) count += page.warnings.size() + page.more_warnings;
    return count;
  }
};

// Whether this computer has a zone of that name. Where no zone database is found at all, every name of the right shape is taken: the check then says nothing it does not know.
bool ZoneKnownHere(std::string_view name) {
  static constexpr std::array<std::string_view, 3> kRoots = {"/usr/share/zoneinfo", "/var/db/timezone/zoneinfo", "/usr/share/lib/zoneinfo"};
  bool any_root = false;
  for (const std::string_view root : kRoots) {
    if (FollowedKindOf(std::string(root)) != PathKind::kFolder) continue;
    any_root = true;
    if (FollowedKindOf(Join(std::string(root), std::string(name))) == PathKind::kFile) return true;
  }
  return !any_root;
}

// Why a file of a page could not be read, when it is a link (never followed) or has more than one name.
std::string OwnReadWhy(int error) {
  if (error == ELOOP) return " (it is a link, which is not followed)";
  if (error == 0) return " (it must be a file with one name)";
  return " (" + ErrnoText(error) + ")";
}

std::string PositionedError(const std::string& error, size_t line, size_t column) {
  if (line == 0) return error;
  return "line " + std::to_string(line) + ", column " + std::to_string(column) + ": " + error;
}

void ReadPagesFolder(const std::string& config_folder, PagesStatus* status, std::vector<std::string>* notes) {
  // pages.toml is read from the config folder's descriptor and never through a link or a second name, as a page's own files are: a link would take its reading to a file
  // that is not the person's pages.toml. The config folder itself may be a link (it is the folder the person named).
  std::string text;
  ReadOutcome schedule_read = ReadOutcome::kAbsent;
  int schedule_errno = 0;
  {
    OpenResult config_result = OpenResult::kOk;
    size_t config_failed_at = 0;
    int config_error = 0;
    const Folder config = Folder::OpenBelow(config_folder, {}, false, &config_result, &config_failed_at, 0755, &config_error);
    if (config_result == OpenResult::kOk) {
      Ownership owner;
      schedule_read = config.ReadOwnFile(kPagesFileName, kMaxPagesFileBytes, &text, &schedule_errno, &owner);
    } else if (config_result != OpenResult::kMissing && config_result != OpenResult::kNotFolder) {
      // A folder that is not there, or is a file, is said elsewhere. One that could not be opened for another reason is why pages.toml could not be looked at.
      schedule_read = ReadOutcome::kFailed;
      schedule_errno = config_error;
    }
  }
  std::vector<std::pair<std::string, std::string>> named;
  if (schedule_read != ReadOutcome::kAbsent) {
    status->schedule_present = true;
    if (schedule_read != ReadOutcome::kOk) {
      status->schedule_error = schedule_read == ReadOutcome::kTooLarge ? std::string(kPagesFileName) + " is larger than 64 KiB" : std::string(kPagesFileName) + " cannot be read" + OwnReadWhy(schedule_errno);
    } else {
      const PagesSchedule schedule = ReadPagesFile(text, &ZoneKnownHere);
      status->schedule_ok = schedule.ok;
      status->schedule_error = schedule.error;
      status->schedule_error_line = schedule.error_line;
      status->schedule_error_column = schedule.error_column;
      status->tz_named = schedule.tz != kLocalZone;
      status->default_named = !schedule.default_page.empty();
      status->entries = schedule.entries.size();
      status->schedule_warnings = schedule.warnings;
      status->schedule_more_warnings = schedule.more_warnings;
      AddLines(SecretWarnings(text), &status->schedule_warnings);
      if (schedule.ok) {
        for (const OpenEntry& entry : schedule.entries) named.emplace_back(entry.page, entry.Label());
        named.emplace_back(schedule.default_page, "default");
      }
    }
  }

  // The pages folder, the page folders and their files are read below descriptors that were opened without following a link, so a link cannot take a page's reading
  // out of the config folder (to another folder's page.toml, or to a file of the person's that is not a page's).
  OpenResult pages_result = OpenResult::kOk;
  size_t failed_at = 0;
  int pages_error = 0;
  Folder pages = Folder::OpenBelow(config_folder, {kPagesFolderName}, false, &pages_result, &failed_at, 0755, &pages_error);
  if (pages_result == OpenResult::kMissing || pages_result == OpenResult::kNotFolder) {
    // No pages folder (or a file where it would be): no pages.
  } else if (pages_result == OpenResult::kLink) {
    status->folder_error = "your pages folder is a link, which is not followed: a page is read from the folder itself";
    return;
  } else if (pages_result != OpenResult::kOk) {
    status->folder_error = "your pages folder can't be read (" + ErrnoText(pages_error) + ")";
    return;
  } else {
    // The listing stops after kMaxPageFolderEntries names, so a folder of a million entries costs that many reads, not a million.
    int names_error = 0;
    bool cut_short = false;
    const std::vector<std::string> entries = pages.NamesUpTo(kMaxPageFolderEntries, &cut_short, &names_error);
    if (names_error != 0) {
      status->folder_error = "your pages folder can't be read (" + ErrnoText(names_error) + ")";
      return;
    }
    std::vector<std::string> folders;
    std::vector<size_t> positions;
    std::vector<PageFolderSkip> links;
    for (size_t i = 0; i < entries.size(); ++i) {
      const std::string& name = entries[i];
      int kind_error = 0;
      const PathKind kind = pages.Kind(name, &kind_error);
      // A name that is not a page id is never shown (it is text the person did not write for this): the entry is told by its place in the listing.
      const std::string shown_name = IsPageId(name) ? name : std::string();
      if (kind == PathKind::kFolder) {
        folders.push_back(name);
        positions.push_back(i + 1);
      } else if (kind == PathKind::kLink) {
        if (name.rfind('.', 0) != 0) links.push_back({shown_name, i + 1, "a link is not followed: a page is a folder of its own"});
      } else if (kind == PathKind::kInaccessible) {
        links.push_back({shown_name, i + 1, "cannot be looked at (" + ErrnoText(kind_error) + ")"});
      }
    }
    PageFolders chosen = SelectPageFolders(std::move(folders), cut_short, std::move(positions));
    status->skipped = std::move(chosen.skipped);
    status->unread_pages = std::move(chosen.unread);
    status->listing_cut_short = cut_short;
    for (PageFolderSkip& skip : links) status->skipped.push_back(std::move(skip));
    for (const std::string& id : chosen.read) {
      PageStatus page;
      page.id = id;
      OpenResult open_result = OpenResult::kOk;
      int open_error = 0;
      Folder folder = Folder::OpenBelow(config_folder, {kPagesFolderName, id}, false, &open_result, &failed_at, 0755, &open_error);
      PageFile file;
      std::string page_text;
      if (open_result != OpenResult::kOk) {
        file.id = id;
        file.error = open_result == OpenResult::kLink ? "the folder is a link, which is not followed" : "the folder cannot be opened (" + ErrnoText(open_error) + ")";
      } else {
        int read_error = 0;
        Ownership owner;
        const ReadOutcome read = folder.ReadOwnFile(kPageFileName, kMaxPageFileBytes, &page_text, &read_error, &owner);
        std::optional<std::string_view> source;
        if (read == ReadOutcome::kOk) source = page_text;
        file = ReadPageFile(id, source);
        if (read != ReadOutcome::kOk && read != ReadOutcome::kAbsent) {
          file = PageFile();
          file.id = id;
          file.error = read == ReadOutcome::kTooLarge ? std::string(kPageFileName) + " is larger than 64 KiB" : std::string(kPageFileName) + " cannot be read" + OwnReadWhy(read_error);
        }
      }
      page.ok = file.ok;
      page.error = file.error;
      page.error_line = file.error_line;
      page.error_column = file.error_column;
      page.sections = file.sections.size();
      page.warnings = file.warnings;
      page.more_warnings = file.more_warnings;
      if (file.ok) {
        page.needs = PageNeedsSummary(PageNeedsOf(file));
        // An html section's file is read here, with the same check the browser makes before it shows it.
        for (const PageSection& section : file.sections) {
          if (section.kind != SectionKind::kHtml) continue;
          std::string html;
          int html_error = 0;
          Ownership owner;
          const ReadOutcome html_read = folder.ReadOwnFile(section.file, kMaxPageHtmlBytes, &html, &html_error, &owner);
          std::string why;
          // The section is told by its number and the file by "its html file": neither the id nor the file's name is text this report repeats.
          if (html_read == ReadOutcome::kAbsent) why = "its html file is not in the page's folder";
          else if (html_read == ReadOutcome::kTooLarge) why = "its html file is larger than 256 KiB";
          else if (html_read != ReadOutcome::kOk) why = "its html file cannot be read" + OwnReadWhy(html_error);
          else if (const std::string checked = CheckHtmlSection(html); !checked.empty()) why = "its html file " + checked;
          if (why.empty()) continue;
          if (page.warnings.size() < kMaxPageWarnings) page.warnings.push_back("section " + std::to_string(section.number) + ": " + why);
          else ++page.more_warnings;
        }
      }
      AddLines(SecretWarnings(page_text), &page.warnings);
      status->pages.push_back(std::move(page));
    }
  }
  // A schedule that names a page that is not here: not an error (the page may be on its way), but it is said, once for each page.
  std::set<std::string> said;
  for (const auto& [page, label] : named) {
    if (page.empty() || page.rfind("mod:", 0) == 0) continue;
    const auto found = std::find_if(status->pages.begin(), status->pages.end(), [&](const PageStatus& candidate) { return candidate.id == page; });
    if (found != status->pages.end() && found->ok) continue;
    if (!said.insert(page).second) continue;
    // The page's name is not repeated: it is a value in pages.toml, and the entry is told by its place in the file.
    std::string why = "did not load";
    if (found == status->pages.end()) {
      if (std::ranges::find(status->unread_pages, page) != status->unread_pages.end()) why = "is skipped because at most " + std::to_string(kMaxPages) + " pages are read";
      else if (status->listing_cut_short) why = "was not found in the " + std::to_string(kMaxPageFolderEntries) + " entries of pages/ that were looked at, which are not all of them";
      else why = "is not in pages/";
    }
    notes->push_back(std::string(kPagesFileName) + ": " + label + " opens a page that " + why + ", so it is skipped");
  }
}

std::string JsonStringList(const std::vector<std::string>& items) {
  std::string out = "[";
  for (size_t i = 0; i < items.size(); ++i) out += (i ? ", " : "") + JsonString(items[i]);
  return out + "]";
}

std::string BuildPagesJson(const PagesStatus& pages) {
  std::string out = "{\n    \"schedule\": ";
  if (!pages.schedule_present) {
    out += "null";
  } else {
    out += "{\"state\": " + JsonString(pages.schedule_ok ? "ok" : "error");
    out += ", \"error\": " + (pages.schedule_error.empty() ? std::string("null") : JsonString(pages.schedule_error));
    out += ", \"line\": " + (pages.schedule_error_line ? std::to_string(pages.schedule_error_line) : std::string("null"));
    out += ", \"column\": " + (pages.schedule_error_line ? std::to_string(pages.schedule_error_column) : std::string("null"));
    out += ", \"tz\": " + (pages.schedule_ok ? JsonString(pages.tz_named ? "named" : "local") : std::string("null"));
    out += ", \"default\": " + (pages.schedule_ok ? JsonString(pages.default_named ? "page" : "start") : std::string("null"));
    out += ", \"entries\": " + std::to_string(pages.entries);
    out += ", \"warnings\": " + JsonStringList(pages.schedule_warnings) + ", \"moreWarnings\": " + std::to_string(pages.schedule_more_warnings) + "}";
  }
  out += ",\n    \"folderError\": " + (pages.folder_error.empty() ? std::string("null") : JsonString(pages.folder_error));
  out += ",\n    \"pages\": [";
  for (size_t i = 0; i < pages.pages.size(); ++i) {
    const PageStatus& page = pages.pages[i];
    out += std::string(i ? ",\n      " : "\n      ") + "{\"id\": " + JsonString(page.id) + ", \"state\": " + JsonString(page.ok ? "ok" : "error");
    out += ", \"error\": " + (page.error.empty() ? std::string("null") : JsonString(page.error));
    out += ", \"line\": " + (page.error_line ? std::to_string(page.error_line) : std::string("null"));
    out += ", \"column\": " + (page.error_line ? std::to_string(page.error_column) : std::string("null"));
    out += ", \"sections\": " + std::to_string(page.sections) + ", \"needs\": " + JsonString(page.needs);
    out += ", \"warnings\": " + JsonStringList(page.warnings) + ", \"moreWarnings\": " + std::to_string(page.more_warnings) + "}";
  }
  out += pages.pages.empty() ? "]" : "\n    ]";
  out += ",\n    \"skipped\": [";
  for (size_t i = 0; i < pages.skipped.size(); ++i) {
    const PageFolderSkip& skip = pages.skipped[i];
    out += (i ? ", " : "") + std::string("{\"name\": ") + (skip.name.empty() ? std::string("null") : JsonString(skip.name)) + ", \"position\": " + (skip.position ? std::to_string(skip.position) : std::string("null")) +
           ", \"reason\": " + JsonString(skip.reason) + "}";
  }
  out += "]\n  }";
  return out;
}

// ---- SuperBoosts: superboosts/<id>/boost.toml, style.css and zap.css ----

struct SuperBoostCheck {
  std::string id;  // the folder's name, which is a boost id
  bool ok = false;
  std::string error;
  bool enabled = true;
  std::string loads;  // where its CSS loads from (config::BoostLoadsText); empty when nothing
  std::vector<std::string> warnings;
  size_t more_warnings = 0;
};

struct SuperBoostsStatus {
  std::string folder_error;                  // superboosts/ could not be listed
  std::vector<SuperBoostCheck> boosts;       // in byte order of the id
  std::vector<BoostFolderSkip> skipped;      // folders that are not read, with the reason
  bool listing_cut_short = false;
  bool Any() const { return !folder_error.empty() || !boosts.empty() || !skipped.empty(); }
  size_t WarningCount() const {
    size_t count = skipped.size();
    for (const SuperBoostCheck& boost : boosts) count += boost.warnings.size() + boost.more_warnings;
    return count;
  }
};

constexpr size_t kMaxLoadWarningsPerFile = 5;

// One line for what a stylesheet would fetch, naming the file and the line, and for a var() what to do about it.
std::string LoadWarning(const std::string& file, const CssLoad& load) {
  std::string out = file + (load.line ? " line " + std::to_string(load.line) : std::string()) + ": ";
  const std::string property = load.property.empty() ? std::string("a rule") : load.property;
  switch (load.kind) {
    case CssLoadKind::kVariable:
      out += property + " takes var(), env() or attr(), which the page can point at an image or another resource. ";
      out += property == "background" ? "Use background-color for a colour, or put the address in the CSS itself." : "Put the address in the CSS itself.";
      return out;
    case CssLoadKind::kProperty:
      return out + property + " holds a web address as text, which another rule's image-set() can load.";
    case CssLoadKind::kUrl:
    case CssLoadKind::kImport:
    case CssLoadKind::kImageSet:
      break;
  }
  if (load.host.empty()) return out + "loads from the page's own site.";
  if (load.host == "?") return out + "loads an address that is made from a variable.";
  return out + "loads from " + load.host + ".";
}

// Reads one file of a boost's folder as the browser does (a link is followed). A file that is there and cannot be read is a problem of the boost, and a link that leads
// nowhere is one too: it is never "no file", which would give a boost.toml's defaults, the whole host, to a boost that has lost its file.
ReadOutcome ReadBoostText(const std::string& folder, const char* name, size_t max_bytes, std::optional<std::string>* out, std::string* problem) {
  std::string text;
  const std::string path = Join(folder, name);
  const ReadOutcome outcome = ReadRegularFile(path, max_bytes, &text);
  switch (outcome) {
    case ReadOutcome::kOk: *out = std::move(text); break;
    case ReadOutcome::kAbsent:
      if (KindOf(path) == PathKind::kLink && problem->empty()) *problem = std::string(name) + " is a link that leads nowhere";
      break;
    case ReadOutcome::kNotRegular:
      if (problem->empty()) *problem = std::string(name) + " is not a regular file";
      break;
    case ReadOutcome::kTooLarge:
      if (problem->empty()) *problem = std::string(name) + " is larger than " + std::to_string(max_bytes / 1024) + " KiB";
      break;
    case ReadOutcome::kFailed:
      if (problem->empty()) *problem = std::string(name) + " cannot be read";
      break;
  }
  return outcome;
}

void ReadSuperBoostsFolder(const std::string& config_folder, Os os, SuperBoostsStatus* status) {
  const std::string root = Join(config_folder, kSuperBoostsFolderName);
  Listing listing = ListFolders(root, kMaxSuperBoostFolderEntries);
  if (listing.error != 0) {
    status->folder_error = "your superboosts folder can't be read (" + ErrnoText(listing.error) + ")";
    return;
  }
  status->listing_cut_short = listing.cut_short;
  BoostFolders chosen = SelectBoostFolders(std::move(listing.names), listing.cut_short);
  for (const std::string& id : chosen.read) {
    SuperBoostCheck check;
    check.id = id;
    const std::string folder = Join(root, id);
    std::optional<std::string> toml;
    std::optional<std::string> style;
    std::optional<std::string> zap;
    std::string problem;
    ReadBoostText(folder, kBoostFileName, kMaxBoostFileBytes, &toml, &problem);
    ReadBoostText(folder, kBoostStyleFileName, kMaxBoostCssBytes, &style, &problem);
    ReadBoostText(folder, kBoostZapFileName, kMaxBoostCssBytes, &zap, &problem);
    if (!problem.empty()) {
      check.error = problem;
      status->boosts.push_back(std::move(check));
      continue;
    }
    // No public suffix list here: a site with "*." is told to be checked by the browser.
    std::optional<std::string_view> toml_view;
    if (toml) toml_view = std::string_view(*toml);
    const BoostFile file = ReadBoostFile(id, toml_view, os, nullptr);
    if (!file.ok) {
      check.error = "boost.toml: " + file.error;
      status->boosts.push_back(std::move(check));
      continue;
    }
    check.enabled = file.enabled;
    check.warnings = file.warnings;
    check.more_warnings = file.more_warnings;
    // What the CSS would fetch, from style.css, zap.css and the variables: a stylesheet that loads from a host is code, and the person is told where from, and which line.
    BoostCssCheck all;
    std::vector<std::string> load_lines;
    const auto note = [&](const char* name, const std::optional<std::string>& text) {
      if (!text) return true;
      const BoostCssCheck one = CheckBoostCss(*text);
      if (!one.problem.empty()) {
        check.error = std::string(name) + " is " + one.problem;
        return false;
      }
      size_t shown = 0;
      for (const CssLoad& load : one.loads) {
        if (++shown > kMaxLoadWarningsPerFile) break;
        load_lines.push_back(LoadWarning(name, load));
      }
      if (one.loads.size() + one.more_loads > kMaxLoadWarningsPerFile) load_lines.push_back(std::string(name) + ": and " + std::to_string(one.loads.size() + one.more_loads - kMaxLoadWarningsPerFile) + " more loads");
      for (const std::string& host : one.hosts) {
        if (std::find(all.hosts.begin(), all.hosts.end(), host) == all.hosts.end() && all.hosts.size() < kMaxBoostCssLoads) all.hosts.push_back(host);
      }
      return true;
    };
    if (!note(kBoostStyleFileName, style) || !note(kBoostZapFileName, zap)) {
      status->boosts.push_back(std::move(check));
      continue;
    }
    size_t shown_vars = 0;
    for (const CssLoad& load : file.var_loads) {
      if (++shown_vars > kMaxLoadWarningsPerFile) break;
      load_lines.push_back(std::string("boost.toml [vars]: ") + LoadWarning(kBoostFileName, load).substr(std::string(kBoostFileName).size() + 2));
      if (std::find(all.hosts.begin(), all.hosts.end(), load.host) == all.hosts.end() && all.hosts.size() < kMaxBoostCssLoads) all.hosts.push_back(load.host);
    }
    check.loads = BoostLoadsText(all);
    if (!check.loads.empty()) {
      // First, so that the summary of a boost is what matters most about it.
      check.warnings.insert(check.warnings.begin(), "Its CSS " + check.loads + ". CSS that loads from a host is code: that host can tell which page of yours it was used on.");
    }
    for (std::string& line : load_lines) check.warnings.push_back(std::move(line));
    check.ok = true;
    status->boosts.push_back(std::move(check));
  }
  status->skipped = std::move(chosen.skipped);
}

std::string BuildSuperBoostsJson(const SuperBoostsStatus& boosts) {
  std::string out = "{\n    \"folderError\": " + (boosts.folder_error.empty() ? std::string("null") : JsonString(boosts.folder_error));
  out += ",\n    \"boosts\": [";
  for (size_t i = 0; i < boosts.boosts.size(); ++i) {
    const SuperBoostCheck& boost = boosts.boosts[i];
    out += std::string(i ? ",\n      " : "\n      ") + "{\"id\": " + JsonString(boost.id) + ", \"state\": " + JsonString(!boost.ok ? "error" : boost.enabled ? "on" : "off");
    out += ", \"error\": " + (boost.error.empty() ? std::string("null") : JsonString(boost.error));
    out += ", \"loads\": " + (boost.loads.empty() ? std::string("null") : JsonString(boost.loads));
    out += ", \"warnings\": " + JsonStringList(boost.warnings) + ", \"moreWarnings\": " + std::to_string(boost.more_warnings) + "}";
  }
  out += boosts.boosts.empty() ? "]" : "\n    ]";
  out += ",\n    \"skipped\": [";
  for (size_t i = 0; i < boosts.skipped.size(); ++i) {
    out += (i ? ", " : "") + std::string("{\"name\": ") + (boosts.skipped[i].name.empty() ? std::string("null") : JsonString(boosts.skipped[i].name)) + ", \"reason\": " + JsonString(boosts.skipped[i].reason) + "}";
  }
  out += "]\n  }";
  return out;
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
  PagesStatus pages;
  SuperBoostsStatus superboosts;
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
  out += ",\n  \"status\": " + Indented(status, "  ");
  out += ",\n  \"pages\": " + BuildPagesJson(report.pages);
  out += ",\n  \"superboosts\": " + BuildSuperBoostsJson(report.superboosts) + "\n}\n";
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
  if (report.pages.Any()) {
    const PagesStatus& pages = report.pages;
    out << "\nPages\n";
    const auto warnings_of = [&](const std::vector<std::string>& warnings, size_t more) {
      for (const std::string& warning : warnings) out << "      warning: " << shown(warning) << "\n";
      if (more > 0) out << "      warning: and " << more << " more\n";
    };
    if (pages.schedule_present) {
      if (pages.schedule_ok) out << "  " << kPagesFileName << "  ok (" << pages.entries << (pages.entries == 1 ? " entry" : " entries") << ", " << (pages.tz_named ? "a named time zone" : "local time") << ")\n";
      else out << "  " << kPagesFileName << "  ERROR: " << shown(PositionedError(pages.schedule_error, pages.schedule_error_line, pages.schedule_error_column)) << "\n";
      warnings_of(pages.schedule_warnings, pages.schedule_more_warnings);
    }
    if (!pages.folder_error.empty()) out << "  pages/  ERROR: " << shown(pages.folder_error) << "\n";
    for (const PageStatus& page : pages.pages) {
      if (page.ok) {
        out << "  " << page.id << "  ok (" << page.sections << (page.sections == 1 ? " section" : " sections") << (page.needs.empty() ? std::string() : "; " + shown(page.needs)) << ")\n";
      } else {
        out << "  " << page.id << "  ERROR: " << shown(PositionedError(page.error, page.error_line, page.error_column)) << "\n";
      }
      warnings_of(page.warnings, page.more_warnings);
    }
    for (const PageFolderSkip& skip : pages.skipped) out << "  " << PageFolderSkipLabel(skip) << "  skipped: " << shown(skip.reason) << "\n";
  }
  if (report.superboosts.Any()) {
    const SuperBoostsStatus& boosts = report.superboosts;
    out << "\nSuperBoosts\n";
    if (!boosts.folder_error.empty()) out << "  superboosts/  ERROR: " << shown(boosts.folder_error) << "\n";
    for (const SuperBoostCheck& boost : boosts.boosts) {
      if (boost.ok) out << "  " << shown(boost.id) << "  " << (boost.enabled ? "ok" : "ok (switched off)") << "\n";
      else out << "  " << shown(boost.id) << "  ERROR: " << shown(boost.error) << "\n";
      for (const std::string& warning : boost.warnings) out << "      warning: " << shown(warning) << "\n";
      if (boost.more_warnings > 0) out << "      warning: and " << boost.more_warnings << " more\n";
    }
    for (const BoostFolderSkip& skip : boosts.skipped) out << "  " << shown(skip.name.empty() ? std::string("superboosts/") : skip.name) << "  skipped: " << shown(skip.reason) << "\n";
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
        // No shipped default. A missing local file is not listed, so a folder without one reads as it did before. Nor is one that the browser reads, behind a
        // local/ that cannot be reached and that local/paths.toml has said: the browser keeps a status of its own for such a file only once it has seen it.
        const std::vector<std::string>* shipped = name == kCommandsFileName ? &loaded.shipped_command_ids : nullptr;
        LoadedFile local = LoadFile(LocalFileName(name), document.folder, "", env.os, {}, shipped, commands);
        const bool browser_reads = name == kLayoutFileName || name == kMenusFileName || name == kRulesFileName;
        const bool said_already = browser_reads && local.folder_unreachable && local_folder_said;
        if (local.status.state != FileState::kMissing && !said_already) {
          if (!local.fs_problem.empty()) fs_problems.push_back(local.fs_problem);
          if (name == kCommandsFileName) CombineCommands(&loaded, &local, &key_ids, commands);
          else if (name == kMenusFileName) CombineMenus(&loaded, &local, key_ids);
          else if (name == kRulesFileName) CombineRules(&loaded, &local);
          else if (name == kDownloadsFileName) CombineDownloads(&loaded, &local);
          else if (name == kLayoutFileName) CombineLayout(&loaded, &local, key_ids, commands);
          const std::string local_name = local.status.name;
          AddLines(local.secret_warnings, &local.status.warnings);
          by_name[local_name] = std::move(local.status);
        } else if (name == kCommandsFileName) {
          key_ids = std::move(loaded.key_ids);
        }
      } else if (name == kCommandsFileName) {
        key_ids = std::move(loaded.key_ids);
      }
      AddLines(loaded.secret_warnings, &loaded.status.warnings);
      by_name[name] = std::move(loaded.status);
    }
    for (const char* name : kKnownFiles) {
      document.files.push_back(by_name[name]);
      const std::string local_name = LocalFileName(name);
      const auto local = by_name.find(local_name);
      if (local != by_name.end()) document.files.push_back(local->second);
    }

    for (FileStatus& mode : ReadModes(document.folder)) document.files.push_back(std::move(mode));

    std::map<std::string, ThemeFile, std::less<>> shipped_files;
    document.themes = ReadShipped(report.defaults_folder, &shipped_files);
    for (ThemeStatus& theme : ReadUserThemeFolders(document.folder, shipped_files)) document.themes.push_back(std::move(theme));
    ReadOmarchy(env, shipped_files, &document.themes, &report.notes);

    ReadPagesFolder(document.folder, &report.pages, &report.notes);
    ReadSuperBoostsFolder(document.folder, env.os, &report.superboosts);

    report.summary = SummarizeStatus(document.files, document.themes);
    // Pages and pages.toml are files of the folder too: a folder with only those is not "no files", and their warnings are the summary when nothing before them is.
    if (report.pages.Any() && (report.summary.kind == StatusLine::Kind::kNoFiles || report.summary.kind == StatusLine::Kind::kAllLoaded)) {
      const PagesStatus& pages = report.pages;
      const size_t count = pages.WarningCount();
      std::string first;
      if (!pages.schedule_warnings.empty()) first = std::string(kPagesFileName) + ": " + pages.schedule_warnings.front();
      for (const PageStatus& page : pages.pages) {
        if (first.empty() && !page.warnings.empty()) first = "pages/" + page.id + ": " + page.warnings.front();
      }
      if (first.empty() && !pages.skipped.empty()) first = "pages/" + (pages.skipped.front().name.empty() ? std::string() : pages.skipped.front().name + ": ") + pages.skipped.front().reason;
      if (count > 0 && !first.empty()) {
        report.summary.kind = StatusLine::Kind::kWarning;
        report.summary.text = first + (count > 1 ? " (and " + std::to_string(count - 1) + " more)" : std::string());
      } else {
        report.summary.kind = StatusLine::Kind::kAllLoaded;
        report.summary.text = "All config files loaded";
      }
    }
    // Boosts are files of the folder too: a folder with only those is not "no files", and their warnings are the summary when nothing before them is.
    if (report.superboosts.Any() && (report.summary.kind == StatusLine::Kind::kNoFiles || report.summary.kind == StatusLine::Kind::kAllLoaded)) {
      const SuperBoostsStatus& boosts = report.superboosts;
      const size_t count = boosts.WarningCount();
      std::string first;
      for (const SuperBoostCheck& boost : boosts.boosts) {
        if (first.empty() && !boost.warnings.empty()) first = "superboosts/" + boost.id + ": " + boost.warnings.front();
      }
      if (first.empty() && !boosts.skipped.empty()) first = "superboosts/" + (boosts.skipped.front().name.empty() ? std::string() : boosts.skipped.front().name + ": ") + boosts.skipped.front().reason;
      if (count > 0 && !first.empty()) {
        report.summary.kind = StatusLine::Kind::kWarning;
        report.summary.text = first + (count > 1 ? " (and " + std::to_string(count - 1) + " more)" : std::string());
      } else {
        report.summary.kind = StatusLine::Kind::kAllLoaded;
        report.summary.text = "All config files loaded";
      }
    }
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
    {
      const PagesStatus& pages = report.pages;
      if (pages.schedule_present && !pages.schedule_ok) report.problems.push_back(std::string(kPagesFileName) + ": " + PositionedError(pages.schedule_error, pages.schedule_error_line, pages.schedule_error_column));
      if (!pages.folder_error.empty()) report.problems.push_back(pages.folder_error);
      for (const PageStatus& page : pages.pages) {
        if (!page.ok) report.problems.push_back("pages/" + page.id + ": " + PositionedError(page.error, page.error_line, page.error_column));
      }
      report.warning_count += pages.WarningCount();
    }
    {
      const SuperBoostsStatus& boosts = report.superboosts;
      if (!boosts.folder_error.empty()) report.problems.push_back(boosts.folder_error);
      for (const SuperBoostCheck& boost : boosts.boosts) {
        if (!boost.ok) report.problems.push_back("superboosts/" + boost.id + ": " + boost.error);
      }
      report.warning_count += boosts.WarningCount();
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
