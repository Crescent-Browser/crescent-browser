// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/crash_note.h"

#include <algorithm>
#include <array>
#include <set>
#include <utility>

#include "native/core/config/loader.h"
#include "native/core/config/themed.h"

namespace crescent::config {

namespace {

constexpr std::string_view kNotKnown = "not known";
constexpr size_t kMostVersionBytes = 32;

constexpr std::array<std::string_view, 12> kMonths = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

// Where the systems keep an app's data and reports, below the home folder, and the names that Crescent, Chromium and the systems give to the folders in there.
constexpr std::array<std::string_view, 4> kUsualFolders = {"Library/Application Support/", "Library/Logs/", ".config/", "AppData/Local/"};
constexpr std::array<std::string_view, 9> kOwnFolders = {"Crescent", "Crescent Dev", "Chromium", "chromium", "crescent-browser", "User Data", "Crashpad", "Crash Reports", "DiagnosticReports"};

struct FolderKind {
  std::string_view folder;
  std::string_view one;
  std::string_view many;
};
constexpr std::array<FolderKind, 8> kFolderKinds = {{{"themes/", "theme", "themes"},
                                                     {"themed/", "theme template", "theme templates"},
                                                     {"mods/", "mod", "mods"},
                                                     {"superboosts/", "SuperBoost", "SuperBoosts"},
                                                     {"hooks/", "hook", "hooks"},
                                                     {"scripts/", "script", "scripts"},
                                                     {"modes/", "mode", "modes"},
                                                     {"pages/", "page", "pages"}}};

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }

std::string Two(int number) { return (number < 10 ? "0" : "") + std::to_string(number); }

std::string Counted(size_t count, std::string_view one, std::string_view many) {
  if (count == 0) return "no " + std::string(many);
  return std::to_string(count) + " " + std::string(count == 1 ? one : many);
}

std::string CountedOrNot(const std::optional<int>& count, std::string_view one, std::string_view many) {
  if (!count || *count < 0) return std::string(many) + " " + std::string(kNotKnown);
  return Counted(static_cast<size_t>(*count), one, many);
}

std::string OnOff(const std::optional<bool>& on) { return std::string(!on ? kNotKnown : *on ? "on" : "off"); }

// A version as builds have them: it begins with a digit, and has nothing but digits, letters, ".", "-" and "+".
std::string VersionText(const std::optional<std::string>& version) {
  const auto allowed = [](char c) { return IsDigit(c) || (Lower(c) >= 'a' && Lower(c) <= 'z') || c == '.' || c == '-' || c == '+'; };
  if (!version || version->empty() || version->size() > kMostVersionBytes || !IsDigit(version->front()) || !std::all_of(version->begin(), version->end(), allowed)) {
    return std::string(kNotKnown);
  }
  return *version;
}

// Only the numbers at the front: a system that somebody built themselves can carry their name after them ("6.8.0-ada").
std::string NumbersText(const std::optional<std::string>& version) {
  if (!version) return std::string();
  size_t end = 0;
  while (end < version->size() && end < kMostVersionBytes && (IsDigit((*version)[end]) || (*version)[end] == '.')) ++end;
  while (end > 0 && (*version)[end - 1] == '.') --end;
  return version->substr(0, end);
}

std::string SystemText(const std::optional<std::string>& system, const std::optional<std::string>& version) {
  std::string name;
  if (system == "macOS" || system == "Mac OS X") name = "macOS";
  else if (system == "Linux") name = "Linux";
  else if (system == "Windows" || system == "Windows NT") name = "Windows";
  if (name.empty()) return "system " + std::string(kNotKnown);
  const std::string numbers = NumbersText(version);
  return numbers.empty() ? name : name + " " + numbers;
}

std::string ArchitectureText(const std::optional<std::string>& architecture) {
  constexpr std::array<std::string_view, 6> kKnown = {"arm64", "ARM_64", "aarch64", "x86_64", "x86", "arm"};
  for (std::string_view known : kKnown) {
    if (architecture == known) return std::string(known);
  }
  return "processor " + std::string(kNotKnown);
}

bool IsTime(const CrashNoteTime& time) {
  return time.year >= 1970 && time.year <= 9999 && time.month >= 1 && time.month <= 12 && time.day >= 1 && time.day <= 31 && time.hour >= 0 && time.hour <= 23 &&
         time.minute >= 0 && time.minute <= 59;
}

std::string CrashFilesText(const CrashNoteFacts& facts) {
  if (!facts.crash_files) return "Crash files: " + std::string(kNotKnown) + ".";
  const std::vector<CrashNoteTime>& files = *facts.crash_files;
  // Only a stop that was one can lack its file: after a normal end there is nothing to miss. And only a whole list can say that one is missing.
  const bool may_lack = facts.stopped_unexpectedly.value_or(false) && !facts.crash_files_incomplete;
  std::string out;
  if (files.empty()) {
    out = "No crash files found.";
    if (may_lack) out += " Crescent may have been stopped from outside.";
  } else {
    // A person can come back days after a crash, so an old file may still be the one: the times are said, and nothing is claimed.
    if (may_lack && facts.crash_files_old) out = "No crash file from the day before this start. Crescent may have been stopped from outside.";
    out += out.empty() ? "Crash files: " : " Older crash files: ";
    for (size_t i = 0; i < files.size() && i < kCrashNoteFiles; ++i) out += (i > 0 ? ", " : "") + CrashNoteTimeText(files[i], facts.now);
    if (files.size() > kCrashNoteFiles) out += " and " + std::to_string(files.size() - kCrashNoteFiles) + " more";
    out += ".";
  }
  if (facts.crash_files_incomplete) out += " The list is not complete.";
  return out;
}

std::string SafeModeText(const CrashNoteFacts& facts) {
  std::string out = OnOff(facts.safe_mode);
  if (!facts.safe_mode.value_or(false)) return out;
  switch (facts.safe_mode_reason) {
    case SafeModeReason::kNone: break;
    case SafeModeReason::kSwitch: out += ", asked for at the start"; break;
    case SafeModeReason::kOption: out += ", the Option key was held"; break;
    case SafeModeReason::kEarlyExits: out += ", after early stops"; break;
  }
  return out;
}

// The name of a file that Crescent itself knows; empty for any other.
std::string KnownName(std::string_view file) {
  if (IsKnownFile(file) || file == kThemedFileName) return std::string(file);
  if (file.starts_with(kLocalFolderPrefix)) {
    const std::string_view shared = file.substr(kLocalFolderPrefix.size());
    if (IsKnownFile(shared) && HasLocalOverlay(shared)) return std::string(file);
  }
  return std::string();
}

std::string ProblemText(const CrashNoteProblem& problem) {
  std::string out = KnownName(problem.file);
  if (out.empty()) out = "another file";
  switch (problem.kind) {
    case CrashNoteProblem::Kind::kMistake:
      if (problem.line == 0) return out + " has a mistake";
      out += " line " + std::to_string(problem.line);
      return problem.column == 0 ? out : out + ", column " + std::to_string(problem.column);
    case CrashNoteProblem::Kind::kUnreadable: return out + " cannot be read";
    case CrashNoteProblem::Kind::kTooLarge: return out + " is too large";
  }
  return out;
}

std::string ProblemsText(const CrashNoteFacts& facts) {
  if (!facts.problems) return std::string(kNotKnown) + (facts.safe_mode.value_or(false) ? ", the config folder is not read in safe mode" : "");
  const std::vector<CrashNoteProblem>& problems = *facts.problems;
  std::string out;
  for (size_t i = 0; i < problems.size() && i < kCrashNoteProblems; ++i) out += (i > 0 ? "; " : "") + ProblemText(problems[i]);
  if (problems.size() > kCrashNoteProblems) out += "; and " + std::to_string(problems.size() - kCrashNoteProblems) + " more";
  if (facts.theme_problems > 0) out += (out.empty() ? "" : "; ") + Counted(facts.theme_problems, "theme", "themes");
  return out.empty() ? "none" : out;
}

std::string_view SourceText(CrashNoteSource source) {
  switch (source) {
    case CrashNoteSource::kFileEdit: return "a file edit";
    case CrashNoteSource::kSettings: return "Settings";
    case CrashNoteSource::kSync: return "sync";
    case CrashNoteSource::kApproval: return "approval";
    case CrashNoteSource::kUpdate: return "update";
    case CrashNoteSource::kUndo: return "undo";
    case CrashNoteSource::kSharedFile: return "shared file";
    case CrashNoteSource::kWhileClosed: return "while Crescent was closed";
  }
  return kNotKnown;
}

std::string ChangesText(const CrashNoteFacts& facts) {
  if (!facts.changes) return "Changed before it: " + std::string(kNotKnown) + "\n";
  if (facts.changes->empty()) return "Changed before it: nothing that Crescent recorded\n";
  std::string out = "Changed before it:\n";
  for (size_t i = 0; i < facts.changes->size() && i < kCrashNoteChanges; ++i) {
    const CrashNoteChange& change = (*facts.changes)[i];
    out += "  " + CrashNoteTimeText(change.when, facts.now) + "  " + std::string(SourceText(change.source)) + "  " + CrashNoteFilesText(change.files) + "\n";
  }
  if (facts.changes->size() > kCrashNoteChanges) out += "  and " + std::to_string(facts.changes->size() - kCrashNoteChanges) + " earlier\n";
  return out;
}

}  // namespace

bool CrashFilesAreOld(int64_t newest, int64_t started) { return newest < started - kCrashFileOldSeconds; }

std::optional<int> CrashNoteModsOn(const std::vector<std::optional<std::set<std::string>>>& profiles) {
  if (profiles.empty()) return std::nullopt;
  std::set<std::string> on;
  for (const std::optional<std::set<std::string>>& profile : profiles) {
    if (!profile) return std::nullopt;
    on.insert(profile->begin(), profile->end());
  }
  return static_cast<int>(on.size());
}

std::string CrashNoteTimeText(const CrashNoteTime& time, const std::optional<CrashNoteTime>& now) {
  if (!IsTime(time)) return "at a time that is " + std::string(kNotKnown);
  std::string out = std::to_string(time.day) + " " + std::string(kMonths[static_cast<size_t>(time.month - 1)]);
  if (!now || now->year != time.year) out += " " + std::to_string(time.year);
  return out + " " + Two(time.hour) + ":" + Two(time.minute);
}

std::string CrashNoteFilesText(const std::vector<std::string>& files) {
  std::set<std::string> known;
  std::array<std::set<std::string_view>, kFolderKinds.size()> items;
  std::set<std::string_view> others;
  for (const std::string& file : files) {
    if (std::string name = KnownName(file); !name.empty()) {
      known.insert(std::move(name));
      continue;
    }
    bool counted = false;
    for (size_t i = 0; i < kFolderKinds.size() && !counted; ++i) {
      const std::string_view folder = kFolderKinds[i].folder;
      if (!std::string_view(file).starts_with(folder) || file.size() == folder.size()) continue;
      const std::string_view rest = std::string_view(file).substr(folder.size());
      items[i].insert(rest.substr(0, rest.find('/')));  // the files of one theme are one theme
      counted = true;
    }
    if (!counted) others.insert(file);
  }
  std::string out;
  const auto add = [&out](const std::string& part) { out += (out.empty() ? "" : ", ") + part; };
  for (const std::string& name : known) add(name);
  for (size_t i = 0; i < kFolderKinds.size(); ++i) {
    if (!items[i].empty()) add(Counted(items[i].size(), kFolderKinds[i].one, kFolderKinds[i].many));
  }
  if (!others.empty()) add(Counted(others.size(), "other file", "other files"));
  return out.empty() ? "files " + std::string(kNotKnown) : out;
}

std::optional<std::string> CrashNoteFolderText(std::string_view folder, std::string_view home) {
  const auto is_separator = [](char c) { return c == '/' || c == '\\'; };
  while (!home.empty() && is_separator(home.back())) home.remove_suffix(1);
  if (home.empty() || !folder.starts_with(home)) return std::nullopt;
  const std::string rest(folder.substr(home.size()));
  if (rest.empty() || !is_separator(rest.front())) return std::nullopt;  // /home/ada2 is not in /home/ada
  std::string plain = rest.substr(1);
  std::replace(plain.begin(), plain.end(), '\\', '/');
  const auto usual = std::find_if(kUsualFolders.begin(), kUsualFolders.end(), [&plain](std::string_view start) { return plain.starts_with(start); });
  if (usual == kUsualFolders.end()) return std::nullopt;
  for (std::string_view left = std::string_view(plain).substr(usual->size());;) {
    const size_t end = left.find('/');
    if (std::find(kOwnFolders.begin(), kOwnFolders.end(), left.substr(0, end)) == kOwnFolders.end()) return std::nullopt;
    if (end == std::string_view::npos) break;
    left.remove_prefix(end + 1);
  }
  return "~" + rest;
}

std::string CrashNoteText(const CrashNoteFacts& facts) {
  std::string out;
  if (!facts.stopped_unexpectedly) out = "It is not known how Crescent stopped the last time.";
  else out = *facts.stopped_unexpectedly ? "Crescent stopped unexpectedly." : "Crescent closed normally the last time.";
  out += facts.session_to_restore ? " A session is still to be restored.\n" : "\n";

  out += "Version " + VersionText(facts.version) + " (build " + VersionText(facts.build) + "), Chromium " + VersionText(facts.chromium) + ", " +
         SystemText(facts.system, facts.system_version) + ", " + ArchitectureText(facts.architecture) + "\n";
  out += CrashFilesText(facts) + " Early stops in a row: " + (facts.early_stops && *facts.early_stops >= 0 ? std::to_string(*facts.early_stops) : std::string(kNotKnown)) +
         ". Safe mode: " + SafeModeText(facts) + ".\n";
  out += "Config problems: " + ProblemsText(facts) + ".\n";
  out += "On: " + CountedOrNot(facts.mods, "mod", "mods") + ", " + CountedOrNot(facts.boosts, "SuperBoost", "SuperBoosts") + ", " + CountedOrNot(facts.hooks, "hook", "hooks") +
         ". Run my programs: " + OnOff(facts.programs) + ".\n";
  out += ChangesText(facts);

  if (facts.system_reports) {
    const std::optional<std::string> folder = CrashNoteFolderText(*facts.system_reports, facts.home);
    out += "System report, if there is one: " + (folder ? "in " + *folder : std::string(kNotKnown)) + "\n";
  }
  const std::optional<std::string> folder = facts.crash_folder ? CrashNoteFolderText(*facts.crash_folder, facts.home) : std::nullopt;
  out += "Crash files are in: " + folder.value_or(facts.crash_folder ? "a folder that is not named here. Show crash files opens it" : std::string(kNotKnown)) + "\n";
  out +=
      "A crash file holds parts of Crescent's memory: addresses, text, maybe passwords.\n"
      "Do not send one to anybody you would not show those.\n"
      "To let an agent look: the skill crescent-diagnose-crash says how.\n";
  return out;
}

}  // namespace crescent::config
