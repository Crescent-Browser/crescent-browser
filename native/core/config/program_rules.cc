// Copyright 2026 Crescent Authors. MIT License.
// Program rules: see program_rules.h.
#include "native/core/config/program_rules.h"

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

}  // namespace

const char* ScriptKindName(ScriptKind kind) {
  switch (kind) {
    case ScriptKind::kCommand: return "command";
    case ScriptKind::kProvider: return "provider";
    case ScriptKind::kLiveFolder: return "live_folder";
    case ScriptKind::kWidget: return "widget";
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

std::string OpenedProgramSkipReason(const HookFileFacts& facts, uint32_t user) {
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
  const std::string by_folder = HookFolderSkipReason(facts.folders, user);
  if (!by_folder.empty()) return by_folder;
  if (facts.type == HookFileType::kRegular && !facts.readable) return "it can't be read";
  return std::string();
}

std::string DeclaringFileRefusal(std::string_view file_name, const HookFileFacts& facts, uint32_t user) {
  if (!OwnershipFails(facts, user)) return std::string();
  std::string message(file_name);
  message += " can be changed by other users of this computer, so its programs do not run";
  return message;
}

bool OpensAsProgram(std::string_view name, bool folder, bool executable) {
  // A name the system reads by its end, whatever the case it was written in.
  const auto ends = [name](std::string_view suffix) {
    if (name.size() < suffix.size()) return false;
    const std::string_view tail = name.substr(name.size() - suffix.size());
    for (size_t i = 0; i < suffix.size(); ++i) {
      const char c = tail[i] >= 'A' && tail[i] <= 'Z' ? static_cast<char>(tail[i] - 'A' + 'a') : tail[i];
      if (c != suffix[i]) return false;
    }
    return true;
  };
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
  return base == "commands.jsonc" || base == "live-folders.toml" || base == "layout.toml";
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
