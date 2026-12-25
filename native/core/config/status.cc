// Copyright 2026 Crescent Authors. MIT License.
// config-status.json and the one-line summary (see loader.h).
#include "native/core/config/loader.h"
#include "native/core/config/program_rules.h"

#include <algorithm>
#include <cstdint>

namespace crescent::config {

std::string StatusDeviceName(std::string_view name) {
  // An "@" is how an email address is written, and a computer's name is shown in a file that must not hold one. The whole name goes: the part before the "@" can be the account.
  if (name.empty() || name.find('@') != std::string_view::npos) return "Computer";
  return std::string(name);
}

namespace {

// The length of the valid UTF-8 sequence at s[i], or 0.
size_t Utf8Length(std::string_view s, size_t i) {
  const unsigned char c = static_cast<unsigned char>(s[i]);
  auto cont = [&](size_t k) { return i + k < s.size() && (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80; };
  if (c < 0x80) return 1;
  if (c >= 0xC2 && c <= 0xDF) return cont(1) ? 2 : 0;
  if (c >= 0xE0 && c <= 0xEF) {
    if (!cont(1) || !cont(2)) return 0;
    const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
    if (c == 0xE0 && c1 < 0xA0) return 0;  // overlong
    if (c == 0xED && c1 >= 0xA0) return 0;  // surrogate
    return 3;
  }
  if (c >= 0xF0 && c <= 0xF4) {
    if (!cont(1) || !cont(2) || !cont(3)) return 0;
    const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
    if (c == 0xF0 && c1 < 0x90) return 0;   // overlong
    if (c == 0xF4 && c1 >= 0x90) return 0;  // past U+10FFFF
    return 4;
  }
  return 0;
}

void AppendEscaped(std::string* out, std::string_view text) {
  static const char kHex[] = "0123456789abcdef";
  out->push_back('"');
  for (size_t i = 0; i < text.size();) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c == '"') { out->append("\\\""); ++i; continue; }
    if (c == '\\') { out->append("\\\\"); ++i; continue; }
    if (c == '\n') { out->append("\\n"); ++i; continue; }
    if (c == '\r') { out->append("\\r"); ++i; continue; }
    if (c == '\t') { out->append("\\t"); ++i; continue; }
    if (c < 0x20 || c == 0x7F) {
      out->append("\\u00");
      out->push_back(kHex[c >> 4]);
      out->push_back(kHex[c & 0xF]);
      ++i;
      continue;
    }
    if (c < 0x80) { out->push_back(static_cast<char>(c)); ++i; continue; }
    const size_t n = Utf8Length(text, i);
    if (n == 0) {
      out->append("\\ufffd");
      ++i;
    } else {
      out->append(text.substr(i, n));
      i += n;
    }
  }
  out->push_back('"');
}

std::string BuildConfigSyncJson(const ConfigSyncReport& report) {
  std::string out = "{\"link\": ";
  AppendEscaped(&out, report.link);
  if (!report.devices.empty()) {
    out += ", \"devices\": [";
    for (size_t i = 0; i < report.devices.size(); ++i) {
      const ConfigSyncReport::Device& device = report.devices[i];
      if (i > 0) out += ", ";
      out += "{\"device\": ";
      AppendEscaped(&out, device.device);
      out += ", \"os\": ";
      AppendEscaped(&out, device.os);
      out += ", \"name\": ";
      AppendEscaped(&out, StatusDeviceName(device.name));
      out += ", \"cfg\": " + std::to_string(device.cfg) + ", \"on\": [";
      for (size_t j = 0; j < device.on.size(); ++j) {
        if (j > 0) out += ", ";
        AppendEscaped(&out, device.on[j]);
      }
      out += "]}";
    }
    out += "]";
  }
  out += "}";
  return out;
}

std::string BuildThemeSyncJson(const ThemeSyncReport& report) {
  std::string out = "{\"themes\": [";
  for (size_t i = 0; i < report.themes.size(); ++i) {
    const ThemeSyncReport::Theme& theme = report.themes[i];
    if (i > 0) out += ", ";
    out += "{\"id\": ";
    AppendEscaped(&out, theme.id);
    out += ", \"synced\": ";
    out += theme.synced ? "true" : "false";
    if (!theme.reason.empty()) {
      out += ", \"reason\": ";
      AppendEscaped(&out, theme.reason);
    }
    if (!theme.message.empty()) {
      out += ", \"message\": ";
      AppendEscaped(&out, theme.message);
    }
    out += "}";
  }
  out += "]";
  if (!report.deletion_waiting.empty()) {
    out += ", \"deletionWaiting\": [";
    for (size_t i = 0; i < report.deletion_waiting.size(); ++i) {
      if (i > 0) out += ", ";
      AppendEscaped(&out, report.deletion_waiting[i]);
    }
    out += "]";
  }
  if (!report.problem.empty()) {
    out += ", \"problem\": ";
    AppendEscaped(&out, report.problem);
  }
  out += "}";
  return out;
}

std::string BuildEntrySyncJson(const EntrySyncReport& report) {
  std::string out = "{\"entries\": [";
  for (size_t i = 0; i < report.entries.size(); ++i) {
    const EntrySyncReport::Entry& entry = report.entries[i];
    if (i > 0) out += ", ";
    out += "{\"id\": ";
    AppendEscaped(&out, entry.id);
    out += ", \"synced\": ";
    out += entry.synced ? "true" : "false";
    if (!entry.reason.empty()) {
      out += ", \"reason\": ";
      AppendEscaped(&out, entry.reason);
    }
    if (!entry.message.empty()) {
      out += ", \"message\": ";
      AppendEscaped(&out, entry.message);
    }
    out += "}";
  }
  out += "]";
  auto ids = [&out](const char* name, const std::vector<std::string>& all) {
    if (all.empty()) return;
    out += std::string(", \"") + name + "\": [";
    for (size_t i = 0; i < all.size(); ++i) {
      if (i > 0) out += ", ";
      AppendEscaped(&out, all[i]);
    }
    out += "]";
  };
  ids("differs", report.differs);
  ids("gone", report.gone);
  ids("arrived", report.arrived);
  if (!report.problem.empty()) {
    out += ", \"problem\": ";
    AppendEscaped(&out, report.problem);
  }
  out += "}";
  return out;
}

}  // namespace

std::string JsonString(std::string_view text) {
  std::string out;
  AppendEscaped(&out, text);
  return out;
}

bool LastRunIsOf(const ProgramLastRun& last, const ProgramEntry& entry) {
  return last.kind == entry.kind && last.id == entry.id && last.file == entry.file && !entry.real.empty() && last.real == entry.real;
}

std::string BuildProgramsJson(const std::vector<ProgramEntry>& programs) {
  if (programs.empty()) return "[]";
  std::string out = "[";
  for (size_t i = 0; i < programs.size(); ++i) {
    const ProgramEntry& program = programs[i];
    out += i == 0 ? "\n    {" : ",\n    {";
    out += "\"kind\": " + JsonString(program.kind) + ", \"id\": " + JsonString(program.id) + ", \"file\": " + JsonString(program.file) +
           ", \"program\": " + JsonString(program.program);
    if (!program.skipped.empty()) out += ", \"skipped\": " + JsonString(program.skipped);
    if (program.last_run.has_value()) {
      const HookRun& run = *program.last_run;
      out += ", \"lastRun\": {\"time\": " + JsonString(run.time) + ", \"exit\": ";
      if (!program.over_limit.empty()) {
        out += JsonString(program.over_limit);
      } else {
        out += run.outcome == HookRun::Outcome::kExited ? std::to_string(run.code) : JsonString(ProgramEndText(run));
      }
      out += ", \"stderr\": " + JsonString(run.last_error_line) + "}";
    }
    out += "}";
  }
  out += "\n  ]";
  return out;
}

std::string BuildLiveFoldersJson(const std::vector<LiveFolderStatus>& folders) {
  if (folders.empty()) return "[]";
  std::string out = "[";
  for (size_t i = 0; i < folders.size(); ++i) {
    const LiveFolderStatus& folder = folders[i];
    out += i == 0 ? "\n    {" : ",\n    {";
    out += "\"id\": " + JsonString(folder.id);
    if (!folder.profile.empty()) out += ", \"profile\": " + JsonString(folder.profile);
    if (!folder.last_run.empty()) out += ", \"lastRun\": " + JsonString(folder.last_run);
    if (!folder.last_ok.empty()) out += ", \"lastOk\": " + JsonString(folder.last_ok);
    out += ", \"items\": " + std::to_string(folder.items) + ", \"skipped\": " + std::to_string(folder.skipped);
    if (!folder.problem.empty()) out += ", \"problem\": " + JsonString(folder.problem);
    out += "}";
  }
  out += "\n  ]";
  return out;
}

std::string BuildModsJson(const std::vector<ModStatusEntry>& mods) {
  std::string out = "[";
  for (size_t i = 0; i < mods.size(); ++i) {
    const ModStatusEntry& mod = mods[i];
    out += i == 0 ? "\n    {" : ",\n    {";
    out += "\"id\": " + JsonString(mod.id) + ", \"profile\": " + JsonString(mod.profile) + ", \"state\": " + JsonString(mod.state) + ", \"on\": " + (mod.on ? "true" : "false") +
           ", \"running\": " + (mod.running ? "true" : "false") + ", \"problems\": [";
    for (size_t p = 0; p < mod.problems.size(); ++p) out += (p ? ", " : "") + JsonString(mod.problems[p]);
    out += "], \"refused\": [";
    for (size_t r = 0; r < mod.refused.size(); ++r) {
      const ModStatusRefusal& refusal = mod.refused[r];
      out += std::string(r ? ", " : "") + "{\"method\": " + JsonString(refusal.method) + ", \"code\": " + JsonString(refusal.code);
      if (!refusal.permission.empty()) out += ", \"permission\": " + JsonString(refusal.permission);
      out += ", \"time\": " + JsonString(refusal.time) + "}";
    }
    out += "]";
    if (!mod.widgets.empty()) {
      out += ", \"widgets\": [";
      for (size_t w = 0; w < mod.widgets.size(); ++w) {
        out += std::string(w ? ", " : "") + "{\"id\": " + JsonString(mod.widgets[w].id) + ", \"text\": " + JsonString(mod.widgets[w].text) + ", \"badge\": " + JsonString(mod.widgets[w].badge) + "}";
      }
      out += "]";
    }
    out += "}";
  }
  out += "\n  ]";
  return out;
}

std::optional<PagesScheduleStatus> MergePagesSchedule(const std::map<std::string, PagesScheduleStatus>& profiles) {
  if (profiles.empty()) return std::nullopt;
  PagesScheduleStatus merged;
  const auto add = [](std::vector<std::string>& to, const std::vector<std::string>& from) {
    for (const std::string& line : from) {
      if (std::find(to.begin(), to.end(), line) == to.end()) to.push_back(line);
    }
  };
  for (const auto& [profile, status] : profiles) {
    if (merged.error.empty()) merged.error = status.error;
    add(merged.warnings, status.warnings);
    add(merged.problems, status.problems);
  }
  return merged;
}

std::string BuildStatusJson(const StatusDocument& document) {
  std::string out = "{\n  \"version\": " + std::to_string(kStatusVersion) + ",\n  \"folder\": ";
  if (document.folder.empty()) {
    out += "null";
  } else {
    AppendEscaped(&out, document.folder);
  }
  out += ",\n  \"folderExists\": ";
  out += document.folder_exists_unknown ? "null" : document.folder_exists ? "true" : "false";
  if (!document.folder_error.empty()) {
    out += ",\n  \"folderError\": ";
    AppendEscaped(&out, document.folder_error);
  }
  out += ",\n  \"files\": [";
  for (size_t i = 0; i < document.files.size(); ++i) {
    const FileStatus& file = document.files[i];
    out += i == 0 ? "\n    {" : ",\n    {";
    out += "\"name\": ";
    AppendEscaped(&out, file.name);
    out += ", \"state\": ";
    AppendEscaped(&out, FileStateName(file.state));
    out += ", \"symlink\": ";
    out += file.symlink ? "true" : "false";
    out += ", \"readOnly\": ";
    out += file.read_only ? "true" : "false";
    if (file.state == FileState::kError) {
      out += ", \"error\": {\"line\": " + std::to_string(file.error.line) + ", \"column\": " + std::to_string(file.error.column) + ", \"message\": ";
      AppendEscaped(&out, file.error.message);
      out += "}";
    }
    if (!file.defaults_error.empty()) {
      out += ", \"defaultsError\": ";
      AppendEscaped(&out, file.defaults_error);
    }
    out += ", \"warnings\": [";
    for (size_t w = 0; w < file.warnings.size(); ++w) {
      if (w > 0) out += ", ";
      AppendEscaped(&out, file.warnings[w]);
    }
    out += "]";
    if (file.more_warnings > 0) out += ", \"moreWarnings\": " + std::to_string(file.more_warnings);
    if (!file.notes.empty()) {
      out += ", \"notes\": [";
      for (size_t n = 0; n < file.notes.size(); ++n) {
        if (n > 0) out += ", ";
        AppendEscaped(&out, file.notes[n]);
      }
      out += "]";
    }
    out += "}";
  }
  out += document.files.empty() ? "]" : "\n  ]";
  if (document.hooks.has_value()) out += ",\n  \"hooks\": " + BuildHooksJson(*document.hooks);
  if (!document.programs.empty()) out += ",\n  \"programs\": " + BuildProgramsJson(document.programs);
  if (!document.live_folders.empty()) out += ",\n  \"liveFolders\": " + BuildLiveFoldersJson(document.live_folders);
  if (!document.migrations.empty()) out += ",\n  \"migrations\": " + BuildMigrationsJson(document.migrations);
  if (!document.themes.empty()) out += ",\n  \"themes\": " + BuildThemesJson(document.themes);
  if (document.theme_sync.has_value()) out += ",\n  \"themeSync\": " + BuildThemeSyncJson(*document.theme_sync);
  if (document.entry_sync.has_value()) out += ",\n  \"entrySync\": " + BuildEntrySyncJson(*document.entry_sync);
  if (document.config_sync.has_value()) out += ",\n  \"configSync\": " + BuildConfigSyncJson(*document.config_sync);
  if (document.themed.has_value()) out += ",\n  \"themed\": " + BuildThemedJson(*document.themed, 2);
  if (document.safe_mode.has_value() && document.safe_mode->on) out += ",\n  \"safeMode\": " + BuildSafeModeJson(*document.safe_mode);
  if (document.mode.has_value()) {
    out += ",\n  \"mode\": {\"selected\": ";
    AppendEscaped(&out, document.mode->selected);
    out += ", \"on\": ";
    out += document.mode->on ? "true" : "false";
    if (!document.mode->title.empty()) {
      out += ", \"title\": ";
      AppendEscaped(&out, document.mode->title);
    }
    if (!document.mode->problem.empty()) {
      out += ", \"problem\": ";
      AppendEscaped(&out, document.mode->problem);
    }
    out += "}";
  }
  if (!document.mods.empty()) out += ",\n  \"mods\": " + BuildModsJson(document.mods);
  if (document.pages_schedule.has_value() && !(*document.pages_schedule == PagesScheduleStatus())) {
    const PagesScheduleStatus& pages = *document.pages_schedule;
    auto list = [&out](const std::vector<std::string>& values) {
      out += "[";
      for (size_t i = 0; i < values.size(); ++i) out += (i ? ", " : "") + JsonString(values[i]);
      out += "]";
    };
    out += ",\n  \"pagesSchedule\": {\n    \"ok\": ";
    out += pages.error.empty() ? "true" : "false";
    if (!pages.error.empty()) out += ",\n    \"error\": " + JsonString(pages.error);
    out += ",\n    \"warnings\": ";
    list(pages.warnings);
    out += ",\n    \"problems\": ";
    list(pages.problems);
    out += "\n  }";
  }
  out += "\n}\n";
  return out;
}

ExampleRow ExampleRowFor(const FileStatus& status, bool folder_linked) {
  if (status.symlink) return ExampleRow::kLinked;
  if (status.state == FileState::kMissing) return ExampleRow::kNotCreated;
  if (folder_linked || status.hard_linked) return ExampleRow::kLinked;
  if (status.state == FileState::kUnreadable || status.state == FileState::kTooLarge) return ExampleRow::kCannotRead;
  if (status.read_only) return ExampleRow::kReadOnly;
  return ExampleRow::kSetInFile;
}

const char* ExampleRowText(ExampleRow row) {
  switch (row) {
    case ExampleRow::kNotCreated: return "Not created";
    case ExampleRow::kSetInFile: return "Set in file";
    case ExampleRow::kLinked: return "Linked (managed elsewhere)";
    case ExampleRow::kReadOnly: return "Read-only";
    case ExampleRow::kCannotRead: return "Can't be read";
  }
  return "Can't be read";
}

void ExampleNote::Set(std::string file, std::string text, const FileStatus* status, bool folder_linked, const Value* merged) {
  file_ = std::move(file);
  text_ = std::move(text);
  status_ = status ? std::optional<FileStatus>(*status) : std::nullopt;
  folder_linked_ = folder_linked;
  merged_ = merged ? *merged : Value::MakeTable();
}

void ExampleNote::Look(const FileStatus* status, bool folder_linked, const Value* merged) {
  if (file_.empty()) return;
  const bool same = (status != nullptr) == status_.has_value() && (!status || *status == *status_) && folder_linked == folder_linked_ &&
                    Equivalent(merged ? *merged : Value::MakeTable(), merged_);
  if (!same) Clear();
}

void ExampleNote::Clear() {
  file_.clear();
  text_.clear();
  status_.reset();
}

std::string NoFolderStatusLine(const std::string& folder_error, const std::vector<ThemeStatus>& themes) {
  std::string line = folder_error.empty() ? "No config folder is available on this computer." : folder_error;
  if (const std::string theme = ThemeProblemLine(themes); !theme.empty()) line += (line.back() == '.' ? " " : ". ") + theme;
  return line;
}

StatusLine SummarizeStatus(const std::vector<FileStatus>& files, const std::vector<ThemeStatus>& themes) {
  StatusLine line;
  bool any_present = false;
  std::string broken_defaults;
  const FileStatus* warned = nullptr;
  for (const FileStatus& file : files) {
    if (!file.defaults_error.empty() && broken_defaults.empty()) broken_defaults = file.name;
    if (!file.warnings.empty() && !warned) warned = &file;
    switch (file.state) {
      case FileState::kError:
        line.kind = StatusLine::Kind::kProblem;
        line.text = file.name + ", line " + std::to_string(file.error.line) + ": " + file.error.message;
        return line;
      case FileState::kUnreadable:
        line.kind = StatusLine::Kind::kProblem;
        line.text = file.name + (file.folder_unreachable ? ": the folder it is in cannot be reached" : ": cannot be read");
        return line;
      case FileState::kTooLarge:
        line.kind = StatusLine::Kind::kProblem;
        line.text = file.name + ": larger than 1 MiB, not read";
        return line;
      case FileState::kOk:
      case FileState::kSymlink:
        any_present = true;
        break;
      case FileState::kMissing:
        break;
    }
  }
  if (!broken_defaults.empty()) {  // a person's own problem is shown first (it is theirs to fix); this one is ours, but "all loaded" would be untrue
    line.kind = StatusLine::Kind::kProblem;
    line.text = "Crescent's own defaults could not be read (" + broken_defaults + ")";
    return line;
  }
  if (std::string theme = ThemeProblemLine(themes); !theme.empty()) {
    line.kind = StatusLine::Kind::kProblem;
    line.text = std::move(theme);
    return line;
  }
  if (warned) {
    line.kind = StatusLine::Kind::kWarning;
    line.text = warned->name + ": " + warned->warnings.front();
    const size_t more = warned->warnings.size() - 1 + warned->more_warnings;
    if (more > 0) line.text += " (and " + std::to_string(more) + " more)";
    return line;
  }
  // The person's own themes, after their own files.
  if (UserThemeProblem theme = FindUserThemeProblem(themes); !theme.text.empty()) {
    line.kind = theme.failed ? StatusLine::Kind::kProblem : StatusLine::Kind::kWarning;
    line.text = std::move(theme.text);
    return line;
  }
  for (const ThemeStatus& theme : themes) any_present = any_present || theme.user;
  line.kind = any_present ? StatusLine::Kind::kAllLoaded : StatusLine::Kind::kNoFiles;
  line.text = any_present ? "All config files loaded" : "No config files yet";
  return line;
}

}  // namespace crescent::config
