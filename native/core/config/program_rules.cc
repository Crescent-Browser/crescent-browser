// Copyright 2026 Crescent Authors. MIT License.
// Program rules: see program_rules.h.
#include "native/core/config/program_rules.h"

#include <array>
#include <utility>

namespace crescent::config {

namespace {

std::string_view BaseName(std::string_view name) {
  constexpr std::string_view kPrefix = "local/";
  return name.starts_with(kPrefix) ? name.substr(kPrefix.size()) : name;
}

// Who besides its owner can change the file, in the words every refusal of it uses. Empty when nobody can.
std::string OthersWriteReason(const HookFileFacts& facts) {
  if ((facts.mode & 0022) != 0) return "others can write to it (chmod go-w)";
  if (facts.acl_writable) return "an access list lets others write to it (ls -le)";
  return std::string();
}

bool OwnershipFails(const HookFileFacts& facts, uint32_t user) {
  if (facts.type != HookFileType::kRegular) return true;
  if (facts.owner != user && facts.owner != 0) return true;
  if ((facts.mode & 0022) != 0) return true;
  if (facts.acl_writable) return true;
  if (!facts.readable) return true;
  return !HookFolderSkipReason(facts.folders, user).empty();
}

// A name the system reads by its end, whatever the case it was written in. `suffix` is written in small letters.
bool EndsInAnyCase(std::string_view name, std::string_view suffix) {
  if (name.size() < suffix.size()) return false;
  const std::string_view tail = name.substr(name.size() - suffix.size());
  for (size_t i = 0; i < suffix.size(); ++i) {
    const char c = tail[i] >= 'A' && tail[i] <= 'Z' ? static_cast<char>(tail[i] - 'A' + 'a') : tail[i];
    if (c != suffix[i]) return false;
  }
  return true;
}

// Whether `path` is somewhere under `folder`: whole names only, so /Applications2 is not under /Applications.
bool IsUnder(std::string_view path, std::string_view folder) {
  if (folder == "/") return path.size() > 1 && path.starts_with('/');
  return path.size() > folder.size() + 1 && path.starts_with(folder) && path[folder.size()] == '/';
}

// The app folder `path` is under, or empty.
std::string AppFolderOf(std::string_view path) {
  for (std::string& folder : AppFolders()) {
    if (IsUnder(path, folder)) return std::move(folder);
  }
  return std::string();
}

// The folders above one path of an app bundle. Under an app folder, that folder and what is above it are not looked at, and what is between it and the bundle is held
// to the bundle's rules, which know no sticky bit. Every folder outside is held to HookFolderSkipReason.
std::string AppBundleFolderSkipReason(const std::vector<HookFolderFacts>& folders, std::string_view path, uint32_t user) {
  const std::string app_folder = AppFolderOf(path);
  for (const HookFolderFacts& folder : folders) {
    HookFolderFacts held = folder;
    if (!app_folder.empty()) {
      if (folder.path == app_folder || IsUnder(app_folder, folder.path)) continue;
      if (IsUnder(folder.path, app_folder)) held.mode &= ~01000u;
    }
    if (std::string why = HookFolderSkipReason({held}, user); !why.empty()) return why;
  }
  return std::string();
}

}  // namespace

const char* ScriptKindName(ScriptKind kind) {
  switch (kind) {
    case ScriptKind::kCommand: return "command";
    case ScriptKind::kProvider: return "provider";
    case ScriptKind::kLiveFolder: return "live_folder";
    case ScriptKind::kWidget: return "widget";
    case ScriptKind::kPage: return "page";
  }
  return "command";
}

ProgramLimits LimitsFor(ScriptKind kind) {
  ProgramLimits limits;
  switch (kind) {
    case ScriptKind::kCommand:
      limits.timeout_ms = 30000;
      limits.min_timeout_ms = 1000;
      limits.max_timeout_ms = 300000;
      limits.keep_bytes = 64u * 1024u;
      limits.keep_head = false;
      limits.at_once = 4;
      limits.at_once_all = 4;
      limits.waiting = 16;
      break;
    case ScriptKind::kProvider:
      limits.timeout_ms = 2000;
      limits.min_timeout_ms = 200;
      limits.max_timeout_ms = 10000;
      limits.keep_bytes = 64u * 1024u;
      limits.keep_head = true;
      limits.at_once = 1;
      limits.at_once_all = 2;
      limits.waiting = 0;
      break;
    case ScriptKind::kLiveFolder:
      limits.timeout_ms = 30000;
      limits.min_timeout_ms = 30000;
      limits.max_timeout_ms = 30000;
      limits.keep_bytes = 256u * 1024u;
      limits.keep_head = true;
      limits.at_once = 1;
      limits.at_once_all = 1;
      limits.waiting = 0;
      break;
    case ScriptKind::kWidget:
      limits.timeout_ms = 10000;
      limits.min_timeout_ms = 10000;
      limits.max_timeout_ms = 10000;
      limits.keep_bytes = 8u * 1024u;
      limits.keep_head = true;
      limits.at_once = 2;
      limits.at_once_all = 2;
      limits.waiting = 0;
      break;
    case ScriptKind::kPage:
      // A section of one of the person's pages. It keeps as much as a section's data may hold (kMaxSectionDataBytes), so output over that is told as too much.
      limits.timeout_ms = 30000;
      limits.min_timeout_ms = 30000;
      limits.max_timeout_ms = 30000;
      limits.keep_bytes = 64u * 1024u;
      limits.keep_head = true;
      limits.at_once = 2;
      limits.at_once_all = 2;
      limits.waiting = kMaxWaitingPageRuns;
      break;
  }
  return limits;
}

std::string ProgramOverLimitText(ScriptKind kind) {
  const size_t kib = LimitsFor(kind).keep_bytes / 1024u;
  return "printed more than " + std::to_string(kib) + " KiB";
}

std::string ProgramSkipReason(const ProgramFacts& facts, uint32_t user) {
  if (facts.under_scripts) {
    const std::string by_name = HookNameSkipReason(facts.name);
    if (!by_name.empty()) return by_name;
  }
  const HookFileFacts& file = facts.file;
  switch (file.type) {
    case HookFileType::kRegular: break;
    case HookFileType::kFolder: return "it is a folder";
    case HookFileType::kOther: return "it is not a regular file";
    case HookFileType::kBrokenLink: return "it is a link to nothing";
    case HookFileType::kUnreadable: return "it cannot be looked at";
  }
  if (file.owner != user && file.owner != 0) {
    return file.link ? "it is a link to a file that belongs to another user" : "it is not owned by you";
  }
  if ((file.mode & (file.owner == user ? 0100 : 0001)) == 0) return "it is not executable (chmod +x)";
  if (std::string by_others = OthersWriteReason(file); !by_others.empty()) return by_others;
  const std::string by_folder = HookFolderSkipReason(file.folders, user);
  if (!by_folder.empty()) return by_folder;
  if (!file.readable) return "it can't be read";
  if (!LooksLikeProgram(file.head)) return "it does not start with #! and is not a program";
  return std::string();
}

std::vector<std::string> AppFolders() {
  return {"/Applications", "/System/Applications", "/System/Volumes/Preboot/Cryptexes/App/System/Applications"};
}

WrittenPath WalkWrittenPath(std::string_view written, const std::function<bool(const std::string&)>& is_link, const std::function<std::string(const std::string&)>& on_disk) {
  WrittenPath walked;
  walked.path = "/";
  size_t at = 0;
  while (at < written.size()) {
    size_t slash = written.find('/', at);
    if (slash == std::string_view::npos) slash = written.size();
    const std::string_view part = written.substr(at, slash - at);
    at = slash + 1;
    if (part.empty() || part == ".") continue;
    if (walked.path.back() != '/') walked.path += '/';
    walked.path += part;
    if (walked.link) continue;
    if (is_link(walked.path)) {
      walked.link = true;
    } else if (std::string spelled = on_disk(walked.path); !spelled.empty()) {
      walked.path = std::move(spelled);
    }
  }
  return walked;
}

bool IsFileLocation(std::string_view name) {
  return EndsInAnyCase(name, ".fileloc");
}

bool IsAddressLocation(std::string_view name) {
  return EndsInAnyCase(name, ".webloc") || EndsInAnyCase(name, ".inetloc");
}

std::string LocationAddressRefusal(const std::optional<std::string>& address) {
  if (!address) return "the address in this location file cannot be read";
  const size_t colon = address->find(':');
  std::string scheme = address->substr(0, colon == std::string::npos ? 0 : colon);
  for (char& c : scheme) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  if (scheme == "http" || scheme == "https" || scheme == "mailto") return std::string();
  return "this location file does not point at a web page or a mail address";
}

std::string PointedAtReason(std::string_view reason, std::string_view target) {
  // Each reason about the file itself, and the same said of what is pointed at.
  static constexpr auto kAboutTheFile = std::to_array<std::pair<std::string_view, std::string_view>>({
      {"it is not a regular file", "that is not a regular file"},
      {"it is a link to nothing", "that is a link to nothing"},
      {"it cannot be looked at", "that cannot be looked at"},
      {"it is a link to a file that belongs to another user", "that belongs to another user"},
      {"it is not owned by you", "that is not owned by you"},
      {"others can write to it (chmod go-w)", "others can write to that (chmod go-w)"},
      {"an access list lets others write to it (ls -le)", "an access list lets others write to that (ls -le)"},
      {"it can't be read", "that can't be read"},
      {"it is an alias whose target cannot be found", "that is an alias whose target cannot be found"},
      {kFileLocationRefusal, "that points at another file; name that file in the entry"},
      {kAliasOfAliasRefusal, "that is an alias to another alias; name the file it ends at in the entry"},
      {"the address in this location file cannot be read", "the address in that location file cannot be read"},
      {"this location file does not point at a web page or a mail address", "that location file does not point at a web page or a mail address"},
  });
  for (const auto& [about_it, about_that] : kAboutTheFile) {
    if (reason != about_it) continue;
    std::string said = "it points at ";
    said += target;
    said += " and ";
    said += about_that;
    return said;
  }
  return std::string(reason);
}

std::string ShortenedPath(std::string_view path, size_t limit) {
  std::vector<size_t> starts;  // where each character begins, so none is cut in two
  for (size_t i = 0; i < path.size(); ++i) {
    if ((static_cast<unsigned char>(path[i]) & 0xC0) != 0x80) starts.push_back(i);
  }
  if (starts.size() <= limit || limit < 4) return std::string(path);
  const size_t head = (limit - 1) / 3;
  const size_t tail = limit - 1 - head;
  std::string shortened(path.substr(0, starts[head]));
  shortened += "\xE2\x80\xA6";  // …
  shortened += path.substr(starts[starts.size() - tail]);
  return shortened;
}

std::string WithShortFolder(std::string_view reason) {
  constexpr std::string_view kBefore = "the folder /";
  const size_t found = reason.find(kBefore);
  if (found == std::string_view::npos) return std::string(reason);
  const size_t start = found + kBefore.size() - 1;
  // HookFolderSkipReason's three endings. A folder's own name can hold " (", so the whole ending is matched.
  for (std::string_view ending : {" belongs to another user", " (chmod go-w)", " (ls -lde)"}) {
    if (!reason.ends_with(ending) || reason.size() - ending.size() < start) continue;
    std::string shortened(reason.substr(0, start));
    shortened += ShortenedPath(reason.substr(start, reason.size() - ending.size() - start));
    shortened += ending;
    return shortened;
  }
  return std::string(reason);
}

std::string OpenedProgramSkipReason(const OpenedPath& opened, uint32_t user) {
  const HookFileFacts& facts = opened.file;
  switch (facts.type) {
    case HookFileType::kRegular: break;
    case HookFileType::kFolder: break;  // an app or an installer is a folder
    case HookFileType::kOther: return "it is not a regular file";
    case HookFileType::kBrokenLink: return "it is a link to nothing";
    case HookFileType::kUnreadable: return "it cannot be looked at";
  }
  if (facts.owner != user && facts.owner != 0) {
    return facts.link ? "it is a link to a file that belongs to another user" : "it is not owned by you";
  }
  if (std::string by_others = OthersWriteReason(facts); !by_others.empty()) return by_others;
  if (facts.type == HookFileType::kFolder && EndsInAnyCase(opened.real, ".app") && !AppFolderOf(opened.real).empty()) {
    if (std::string why = AppBundleFolderSkipReason(facts.folders, opened.real, user); !why.empty()) return why;
    return AppBundleFolderSkipReason(opened.written_folders, opened.written, user);
  }
  if (std::string why = HookFolderSkipReason(facts.folders, user); !why.empty()) return why;
  if (std::string why = HookFolderSkipReason(opened.written_folders, user); !why.empty()) return why;
  if (facts.type == HookFileType::kRegular && !facts.readable) return "it can't be read";
  return std::string();
}

std::string AppPartSkipReason(std::string_view part, std::string_view app, std::string_view real, const HookFileFacts& file, uint32_t user) {
  const std::string its = "its " + std::string(part);
  if (file.link) return its + " is behind a link";
  if (file.type != HookFileType::kRegular || !IsUnder(real, app)) return its + " is not a file inside it";
  if (file.owner != user && file.owner != 0) return its + " is not owned by you";
  if (!OthersWriteReason(file).empty()) return "others can write to " + its + " (chmod go-w)";
  return AppBundleFolderSkipReason(file.folders, real, user);
}

std::string DeclaringFileRefusal(std::string_view file_name, const HookFileFacts& facts, uint32_t user) {
  if (!OwnershipFails(facts, user)) return std::string();
  std::string message(file_name);
  message += " can be changed by other users of this computer, so its programs do not run";
  return message;
}

bool OpensAsProgram(std::string_view name, bool folder, bool executable) {
  const auto ends = [name](std::string_view suffix) { return EndsInAnyCase(name, suffix); };
  // Bundles the system runs or installs are folders on macOS.
  for (std::string_view suffix : {".app", ".pkg", ".mpkg", ".workflow", ".action"}) {
    if (folder && ends(suffix)) return true;
  }
  if (folder) return false;
  if (executable) return true;
  // Files that run, or that send the system to something that runs, whatever their mode: Terminal's and the installer's own, location files, and scripts that an
  // interpreter or a launcher takes on open.
  for (std::string_view suffix : {".command", ".tool", ".terminal", ".pkg", ".mpkg", ".webloc", ".fileloc", ".inetloc", ".jar", ".desktop", ".py", ".sh", ".zsh",
                                  ".bash", ".pl", ".rb", ".applescript", ".scpt", ".workflow", ".action"}) {
    if (ends(suffix)) return true;
  }
  return false;
}

bool DeclaresPrograms(std::string_view file_name) {
  const std::string_view base = BaseName(file_name);
  return base == "commands.jsonc" || base == "live-folders.toml" || base == "layout.toml" || base == "downloads.toml";
}

std::string ProgramStartRefusal(Os os, bool allowed) {
  if (os == Os::kWindows) return kProgramsPlatformMessage;
  if (!allowed) return kProgramsSwitchMessage;
  return std::string();
}

std::map<std::string, std::string> ProgramEnvironment(const std::map<std::string, std::string>& browser, std::string_view config_folder, ScriptKind kind, std::string_view id,
                                                      bool linux_desktop) {
  std::map<std::string, std::string> environment = InheritedProgramEnvironment(browser, config_folder, linux_desktop);
  environment[kProgramEnvKind] = ScriptKindName(kind);
  environment[kProgramEnvId] = std::string(id.substr(0, id.find('\0')));
  return environment;
}

std::string ProgramEndText(const HookRun& run) {
  return run.outcome == HookRun::Outcome::kUnknown ? std::string(kProgramEndUnreadableMessage) : HookRunText(run);
}

std::string ProgramRunText(ScriptKind kind, const HookRun& run, bool over_limit) {
  if (over_limit) return ProgramOverLimitText(kind);
  return run.failed() ? ProgramEndText(run) : std::string();
}

}  // namespace crescent::config
