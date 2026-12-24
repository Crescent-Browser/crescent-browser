// Copyright 2026 Crescent Authors. MIT License.
// `crescent config history`, `config diff` and `config restore`: the changes of the config folder that Crescent recorded (native/core/config/config_history.h), what one of them did, and one
// file put back as it was (config_undo.h). Design: docs/plans/v0.2/step-8.md, sections 1 and 2.
//
// `history` and `diff` only read, and may run while the browser records. `restore` decides nothing about files itself: PlanUndo and CarryOutUndo do.
//
// RESTORE WORKS ONLY WHILE CRESCENT IS CLOSED. There may be one recorder at a time for a data folder, and the recorder has no lock of its own. So:
//   1. `restore` looks at Chromium's SingletonLock, the link that a browser makes before it does anything else in a data folder and removes at its end. No link, or one that names a
//      process of this computer that is surely gone: no browser. Everything else is refused, also an answer that cannot be had.
//   2. It takes the lock of the data folder (flock on the folder itself), and keeps it to its end. The browser takes the same lock for as long as its recorder lives.
//   3. With the lock, it looks at SingletonLock again, and once more just before it writes. A browser that starts after that waits for the lock before it records.
// SingletonLock is never made or changed here: Chromium takes a lock that no browser holds for a stale one and removes it, so it would keep nobody out.
//
// WHICH FOLDERS. The data folder and the config folder are each opened once. What the store calls its config folder is always where that folder really is, with no link in it
// (Folder::PathNow), here as in the browser: a link that leads elsewhere now is another config folder. The core opens them by that path; before a record and before the write both paths,
// the one that was chosen and the real one, have to lead to the folders that are open.
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <limits>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include <unistd.h>

#include "native/core/cli/cli.h"
#include "native/core/cli/commands.h"
#include "native/core/cli/control_client.h"
#include "native/core/config/config_history.h"
#include "native/core/config/config_undo.h"
#include "native/core/config/loader.h"
#include "native/core/config/reset.h"
#include "native/core/control/run_dir.h"
#include "native/core/fs/fs.h"

namespace crescent::cli {

namespace {

using config::HistoryFile;
using config::HistoryHeld;
using config::HistoryIndex;
using config::HistoryLine;
using config::HistoryLook;
using config::HistoryRead;
using config::HistoryState;
using config::HistoryText;
using config::HistoryVersion;
using config::JsonString;
using Kind = config::HistoryVersion::Kind;

constexpr char kSingletonLockName[] = "SingletonLock";      // chrome/common/chrome_constants.h
constexpr size_t kNamesShown = 10;
constexpr int64_t kDaySeconds = 24 * 60 * 60;

// ---- Words ----

int64_t NowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

std::string Time(int64_t seconds, bool utc) {
  const std::time_t at = static_cast<std::time_t>(seconds);
  std::tm parts = {};
  if ((utc ? gmtime_r(&at, &parts) : localtime_r(&at, &parts)) == nullptr) return "?";
  std::string text(32, '\0');
  text.resize(std::strftime(text.data(), text.size(), utc ? "%Y-%m-%dT%H:%M:%SZ" : "%Y-%m-%d %H:%M", &parts));
  return text;
}

std::string Count(size_t count, const char* one, const char* many) { return std::to_string(count) + " " + (count == 1 ? one : many); }

// A sentence of the core, which begins with a small letter and has no full stop.
std::string Sentence(std::string text) {
  if (text.empty()) return text;
  if (text[0] >= 'a' && text[0] <= 'z') text[0] = static_cast<char>(text[0] - 'a' + 'A');
  if (!text.ends_with('.')) text += '.';
  return text;
}

// A text of a file, for a terminal: every character that does something there is written \xNN, but for line ends and tabs.
std::string ShownText(const std::string& text) {
  std::string out;
  size_t start = 0;
  while (start <= text.size()) {
    const size_t end = std::min(text.find_first_of("\n\t", start), text.size());
    out += fs::ShownName(text.substr(start, end - start));
    if (end < text.size()) out += text[end];
    start = end + 1;
  }
  return out;
}

std::string Names(const std::vector<std::string>& names) {
  std::string out;
  for (size_t i = 0; i < names.size() && i < kNamesShown; ++i) out += (i ? ", " : "") + names[i];
  if (names.size() > kNamesShown) out += " and " + std::to_string(names.size() - kNamesShown) + " more";
  return out;
}

// A word for a shell, as it is when it is plain.
std::string Quoted(const std::string& word) {
  const bool plain = std::ranges::all_of(word, [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-' || c == '/'; });
  if (plain && !word.starts_with('-')) return word;
  std::string out = "'";
  for (const char c : word) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
  return out + "'";
}

std::string NamesJson(const std::vector<std::string>& names) {
  std::string out = "[";
  for (size_t i = 0; i < names.size(); ++i) out += (i ? ", " : "") + JsonString(names[i]);
  return out + "]";
}

const char* Verb(const HistoryFile& file) { return file.before.kind == Kind::kAbsent ? "added" : file.after.kind == Kind::kAbsent ? "removed" : "changed"; }

// The word of the index (config_history.cc) for why a version is held.
const char* HeldName(HistoryHeld held) {
  switch (held) {
    case HistoryHeld::kSecret: return "secret";
    case HistoryHeld::kBinary: return "binary";
    case HistoryHeld::kSize: return "size";
    case HistoryHeld::kLink: return "link";
  }
  return "";
}

std::string VersionJson(const HistoryVersion& version) {
  switch (version.kind) {
    case Kind::kAbsent: return "{\"state\": \"absent\"}";
    case Kind::kKept: return "{\"state\": \"kept\"}";
    case Kind::kHeld: return std::string("{\"state\": \"held\", \"why\": \"") + HeldName(version.held) + "\"}";
    case Kind::kMod: return "{\"state\": \"mod\"}";
  }
  return "null";
}

// What is not kept of a file of a change, in words. Empty when all is.
std::string NotKept(const HistoryFile& file) {
  if (file.before.kind == Kind::kMod || file.after.kind == Kind::kMod) return "a mod: its files are not kept";
  const bool before = file.before.kind == Kind::kHeld, after = file.after.kind == Kind::kHeld;
  if (before && after && file.before.held == file.after.held) return std::string("neither version is kept: ") + config::HistoryHeldText(file.after.held);
  std::string out;
  if (before) out = std::string("the version before is not kept: ") + config::HistoryHeldText(file.before.held);
  if (after) out += std::string(before ? "; " : "") + "the new version is not kept: " + config::HistoryHeldText(file.after.held);
  return out;
}

// ---- Answers ----

class Answer {
 public:
  Answer(const char* route, const Invocation& invocation, Context& context) : route_(route), json_(invocation.Flag("json")), context_(context) {}
  bool json() const { return json_; }

  // `more`: members for --json, each ",\n  "name": value".
  int Refuse(int code, const std::string& why, const std::string& more = std::string()) const {
    if (json_) {
      Document(false, code, more + ",\n  \"error\": " + JsonString(fs::DisplayName(why)));
    } else {
      context_.err << "crescent " << route_ << ": " << fs::ShownName(why) << "\n";
    }
    return code;
  }
  void Document(bool ok, int code, const std::string& members) const {
    Part(std::string("{\n  \"version\": 1,\n  \"command\": \"") + route_ + "\"" + Verdict(ok, code) + members + "\n}\n");
  }
  // A document that is written as it is made: its beginning, then Part, then its end with the members that are known only then.
  void Begin(const std::string& members) const { Part(std::string("{\n  \"version\": 1,\n  \"command\": \"") + route_ + "\"" + members); }
  void Part(const std::string& json) const { context_.out << fs::EscapeJsonFormatChars(json); }
  void End(bool ok, int code, const std::string& members) const { Part(Verdict(ok, code) + members + "\n}\n"); }
  void Line(const std::string& text) const { context_.out << fs::ShownName(text) << "\n"; }

 private:
  static std::string Verdict(bool ok, int code) { return std::string(",\n  \"ok\": ") + (ok ? "true" : "false") + ",\n  \"exitCode\": " + std::to_string(code); }

  const char* const route_;
  const bool json_;
  Context& context_;
};

// The number of a change as it is written in the list; none when it is no such number.
std::optional<uint64_t> Number(const std::string& text, uint64_t most) {
  if (text.empty() || text.size() > 16 || text.find_first_not_of("0123456789") != std::string::npos) return std::nullopt;
  uint64_t value = 0;
  for (const char digit : text) value = value * 10 + static_cast<uint64_t>(digit - '0');
  return value >= 1 && value <= most ? std::optional<uint64_t>(value) : std::nullopt;
}

// ---- The store ----

// A folder that was chosen, open.
struct Place {
  std::string given;  // the path that it was chosen by
  std::string real;   // where it is, with no link in it
  fs::Folder folder;

  // Whether both paths lead to the open folder still.
  bool Still() const {
    const std::optional<fs::Identity> own = folder.Id();
    fs::Identity by_given, by_real;
    return own && fs::IdentityOf(given, &by_given) && by_given == *own && fs::IdentityOf(real, &by_real) && by_real == *own;
  }
};

struct Store {
  Place data;
  Place config;
  HistoryIndex index;
};

// Reads the index again. Why it cannot be used, or nothing.
std::string ReadIndex(Store* store) {
  HistoryRead read = config::ReadHistory(store->data.real);
  const std::string where = "The history in " + store->data.given;
  switch (read.status) {
    case HistoryRead::Status::kOk:
      break;
    case HistoryRead::Status::kNone:
      return store->data.folder.Kind(config::kHistoryFolderName) == fs::PathKind::kAbsent ? "There is no history in " + store->data.given + " yet. Crescent begins one when it starts."
                                                                                         : where + " is empty: nothing was recorded in it yet.";
    case HistoryRead::Status::kDamaged:
      return where + " is damaged (" + read.why + "). Crescent puts it aside when it starts, and begins a new one.";
    case HistoryRead::Status::kNewer:
      return where + " was written by a later version of Crescent. Use the crescent of that version.";
    case HistoryRead::Status::kFailed:
      return where + " could not be read: " + read.why + ".";
  }
  store->index = std::move(read.index);
  if (store->index.folder() != fs::DisplayName(store->config.real)) {
    return where + " is of another config folder, " + store->index.folder() + ", and not of " + fs::DisplayName(store->config.real) +
           ". Set CRESCENT_CONFIG_DIR to that folder, or name another data folder with --user-data-dir.";
  }
  return std::string();
}

std::optional<int> OpenStore(const Answer& answer, const Invocation& invocation, const Context& context, Store* store) {
  const control::Target target = ChooseBrowserTarget(invocation.Option("user-data-dir"), context.env);
  if (!target.error.empty()) return answer.Refuse(kExitUsage, target.error);
  if (!target.unusable.empty()) return answer.Refuse(kExitNoFolder, target.unusable);
  Place& data = store->data;
  data.given = target.user_data_dir;
  if (target.source == control::TargetSource::kEnvEndpoint) {
    // The endpoint file is in a folder of the data folder.
    const std::string end = std::string("/") + control::kControlFolderName + "/" + control::kEndpointFileName;
    if (target.endpoint_path.size() <= end.size() || !target.endpoint_path.ends_with(end)) {
      return answer.Refuse(kExitUsage, "CRESCENT_CONTROL_ENDPOINT does not say which data folder is meant: give --user-data-dir <folder>.");
    }
    data.given = target.endpoint_path.substr(0, target.endpoint_path.size() - end.size());
  }
  if (data.given.empty()) {
    return answer.Refuse(kExitNoFolder, "This crescent is not inside the Crescent app, so it has no data folder of its own: give --user-data-dir <folder> or set CRESCENT_USER_DATA_DIR.");
  }

  Place& config = store->config;
  std::string why;
  config.folder = OpenConfigFolder(invocation, context.env, &config.given, &why);
  if (config.given.empty()) return answer.Refuse(kExitNoFolder, "There is no config folder: " + why + ".");
  if (!config.folder.ok()) {
    const bool gone = fs::KindOf(config.given) == fs::PathKind::kAbsent;
    return answer.Refuse(kExitNoFolder, why + (gone ? " Its history can be read when the folder is there again, also an empty one." : ""));
  }

  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  data.folder = fs::Folder::Open(data.given, &opened, &error, /*follow_link=*/true);
  if (!data.folder.ok()) {
    return answer.Refuse(kExitProblem, opened == fs::OpenResult::kMissing ? "There is no history in " + data.given + " yet. Crescent begins one when it starts."
                                                                         : "The data folder " + data.given + " could not be opened (" + fs::ErrnoText(error) + ").");
  }
  for (Place* place : {&config, &data}) {
    place->real = place->folder.PathNow();
    if (place->real.empty()) return answer.Refuse(kExitProblem, "It cannot be told where " + place->given + " really is, so nothing was done.");
  }
  if (const std::string unusable = ReadIndex(store); !unusable.empty()) return answer.Refuse(kExitProblem, unusable);
  return std::nullopt;
}

// Null, with the sentence that says why, when `n` is no change of this config folder.
const HistoryLine* FindChange(const HistoryIndex& index, uint64_t n, std::string* why) {
  const HistoryLine* change = index.Change(n);
  if (change != nullptr && index.InNewestFolder(n)) return change;
  const std::string number = std::to_string(n);
  if (change != nullptr) {
    *why = "Change " + number + " is from before the history began for this config folder, when it was of another one.";
  } else if (std::ranges::any_of(index.lines(), [n](const HistoryLine& line) { return line.n == n; })) {
    *why = "Number " + number + " is where the history begins, and not a change.";
  } else if (n < index.lines().front().n) {
    *why = "Change " + number + " is not kept any more.";
  } else {
    *why = "There is no change " + number + ". \"crescent config history\" lists the ones there are.";
  }
  return nullptr;
}

// ---- What the files are now ----

struct Unrecorded {
  std::string not_looked;               // why the config folder could not be looked at
  std::vector<std::string> files;       // different from what was recorded last
  std::vector<std::string> not_known;   // "themes/x: Permission denied"
  size_t left_out = 0;                  // names that look like they hold a secret
};

Unrecorded CompareNow(const Store& store) {
  Unrecorded out;
  const HistoryLook look = config::LookAtConfigFolder(store.config.real);
  if (look.folder != HistoryLook::Folder::kThere) {
    out.not_looked = look.folder == HistoryLook::Folder::kMissing ? "it is not there" : look.why;
    return out;
  }
  const HistoryState recorded = store.index.StateAfter(store.index.last_n()).value_or(HistoryState());
  for (const auto& [path, version] : look.files) {
    const auto found = recorded.find(path);
    if (found == recorded.end() || !(found->second == version)) out.files.push_back(path);
  }
  for (const auto& [path, version] : recorded) {
    if (!look.files.contains(path) && look.WhyUnknown(path) == nullptr) out.files.push_back(path);
  }
  std::ranges::sort(out.files);
  for (const auto& [path, why] : look.unknown) out.not_known.push_back(path + ": " + why);
  out.left_out = look.left_out;
  return out;
}

// ---- Whether a browser runs ----

struct Running {
  enum class State { kNo, kYes, kNotKnown };
  State state = State::kNotKnown;
  std::string process;  // kYes: its process id
  std::string why;      // kNotKnown
};

// Who has the data folder, from the link that a browser makes there: "<name of the computer>-<process id>" (pristine process_singleton_posix.cc).
Running LookForBrowser(const fs::Folder& data) {
  Running out;
  int error = 0;
  const fs::PathKind kind = data.Kind(kSingletonLockName, &error);
  if (kind == fs::PathKind::kAbsent) {
    out.state = Running::State::kNo;
    return out;
  }
  const std::optional<std::string> text = kind == fs::PathKind::kLink ? data.ReadLink(kSingletonLockName, &error) : std::nullopt;
  if (!text) {
    // It was removed since: that is an answer too.
    if (error == ENOENT) out.state = Running::State::kNo;
    out.why = std::string(kSingletonLockName) + (error != 0 ? " could not be read (" + fs::ErrnoText(error) + ")" : " is not a link");
    return out;
  }
  const size_t dash = text->rfind('-');
  const std::optional<uint64_t> pid = dash == std::string::npos ? std::nullopt : Number(text->substr(dash + 1), std::numeric_limits<int>::max());
  if (!pid) {
    out.why = std::string(kSingletonLockName) + " does not name a process";
    return out;
  }
  // The name of a computer can change while the browser runs, so a process that is there counts whatever the name.
  switch (control::StateOfProcess(static_cast<long>(*pid))) {
    case control::ProcessState::kThere:
      out.state = Running::State::kYes;
      out.process = std::to_string(*pid);
      return out;
    case control::ProcessState::kNotKnown:
      out.why = std::string(kSingletonLockName) + " names process " + std::to_string(*pid) + ", which is another user's";
      return out;
    case control::ProcessState::kGone:
      break;
  }
  std::string host(256, '\0');
  if (gethostname(host.data(), host.size() - 1) != 0) host.clear();
  host = host.c_str();
  if (!host.empty() && text->substr(0, dash) == host) {
    out.state = Running::State::kNo;  // what a crash left
  } else {
    out.why = std::string(kSingletonLockName) + " names another computer, \"" + text->substr(0, dash) + "\"";
  }
  return out;
}

// ---- A diff ----

// A unified diff in which each difference can be seen. DiffLines compares and shows lines without their ends, so what matters of an end is put into the line for it: a CR before a line end,
// and a last line that has no end (marked with a NUL, which no kept version has).
config::LineDiff WholeDiff(const std::string& before, const std::string& after, const std::string& before_name, const std::string& after_name) {
  const auto seen = [](const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '\r' && (i + 1 == text.size() || text[i + 1] == '\n')) out += '\r';  // DiffLines takes one away
      out += text[i];
    }
    if (!out.empty() && out.back() != '\n') out += '\0';
    return out;
  };
  // Every line: a person can page, and a program has to have all of it.
  config::LineDiff diff = config::DiffLines(seen(before), seen(after), before_name, after_name, std::numeric_limits<size_t>::max());
  if (diff.text.empty()) diff.text = "--- " + before_name + "\n+++ " + after_name + "\n";  // an empty file that is new or gone
  for (size_t at = diff.text.find('\0'); at != std::string::npos; at = diff.text.find('\0', at)) diff.text.replace(at, 1, "\n\\ No newline at end of file");
  return diff;
}

}  // namespace

// ---- crescent config history ----

int RunConfigHistory(const Invocation& invocation, Context& context) {
  const Answer answer("config history", invocation, context);
  std::optional<uint64_t> days;
  if (const std::optional<std::string> given = invocation.Option("days")) {
    days = Number(*given, 100000);
    if (!days) return answer.Refuse(kExitUsage, "--days takes a whole number of days, 1 or more.");
  }
  Store store;
  if (const std::optional<int> failed = OpenStore(answer, invocation, context, &store)) return *failed;

  const std::vector<HistoryLine>& lines = store.index.lines();
  const int64_t since = days ? NowMs() / 1000 - static_cast<int64_t>(*days) * kDaySeconds : std::numeric_limits<int64_t>::min();
  std::vector<const HistoryLine*> changes;  // the newest first
  const HistoryLine* begins = nullptr;      // the newest base, which the changes of this folder stand on
  size_t older = 0, earlier = 0;
  for (size_t i = lines.size(); i > 0; --i) {
    const HistoryLine& line = lines[i - 1];
    if (line.base) {
      if (begins == nullptr) begins = &line;
    } else if (begins != nullptr) {
      ++earlier;
    } else if (line.at < since) {
      ++older;
    } else {
      changes.push_back(&line);
    }
  }
  const Unrecorded now = CompareNow(store);

  if (answer.json()) {
    std::string out = ",\n  \"configFolder\": " + JsonString(fs::DisplayName(store.config.real)) + ",\n  \"changes\": [";
    for (size_t i = 0; i < changes.size(); ++i) {
      const HistoryLine& line = *changes[i];
      out += std::string(i ? "," : "") + "\n    {\"n\": " + std::to_string(line.n) + ", \"at\": " + std::to_string(line.at) + ", \"time\": \"" + Time(line.at, true) + "\", \"source\": \"" +
             config::HistorySourceName(line.source) + "\", \"files\": [";
      for (size_t f = 0; f < line.files.size(); ++f) {
        const HistoryFile& file = line.files[f];
        out += std::string(f ? ", " : "") + "{\"path\": " + JsonString(file.path) + ", \"change\": \"" + Verb(file) + "\", \"before\": " + VersionJson(file.before) + ", \"after\": " + VersionJson(file.after) + "}";
      }
      out += "]}";
    }
    out += std::string(changes.empty() ? "" : "\n  ") + "],\n  \"begins\": " +
           (begins ? "{\"n\": " + std::to_string(begins->n) + ", \"at\": " + std::to_string(begins->at) + ", \"time\": \"" + Time(begins->at, true) + "\", \"files\": " + std::to_string(begins->files.size()) + "}" : std::string("null")) +
           ",\n  \"olderChanges\": " + std::to_string(older) + ",\n  \"earlierChanges\": " + std::to_string(earlier) + ",\n  \"notRecorded\": " + NamesJson(now.files) + ",\n  \"notLookedAt\": " +
           NamesJson(now.not_looked.empty() ? now.not_known : std::vector<std::string>{"the config folder: " + now.not_looked}) + ",\n  \"namesLeftOut\": " + std::to_string(now.left_out);
    answer.Document(true, kExitOk, out);
    return kExitOk;
  }

  answer.Line("Changes of " + store.config.real + ", the newest first");
  for (const HistoryLine* line : changes) {
    answer.Line(std::to_string(line->n) + "  " + Time(line->at, false) + "  " + config::HistorySourceText(line->source));
    for (const HistoryFile& file : line->files) {
      const std::string not_kept = NotKept(file);
      answer.Line("      " + std::string(Verb(file)) + "  " + file.path + (not_kept.empty() ? "" : " (" + not_kept + ")"));
    }
  }
  if (changes.empty()) answer.Line(older > 0 ? "None in the last " + Count(static_cast<size_t>(*days), "day", "days") + "." : "None yet.");
  if (older > 0) answer.Line(Count(older, "older change is", "older changes are") + " not listed.");
  if (begins) answer.Line("The history begins " + Time(begins->at, false) + ", with " + Count(begins->files.size(), "file", "files") + " as they were then.");
  if (earlier > 0) answer.Line(Count(earlier, "change is", "changes are") + " from before that, when the history was of another config folder, and cannot be put back.");
  if (!now.not_looked.empty()) answer.Line("The config folder could not be compared with the history: " + now.not_looked + ".");
  if (!now.files.empty()) answer.Line("Not recorded yet: " + Names(now.files) + ". Crescent records a change soon after it is made, or when it starts, but not in safe mode.");
  if (!now.not_known.empty()) answer.Line("Could not be looked at: " + Names(now.not_known) + ".");
  if (now.left_out > 0) answer.Line(Count(now.left_out, "file or folder is", "files or folders are") + " never recorded, because the name looks like it holds a secret.");
  return kExitOk;
}

// ---- crescent config diff ----

int RunConfigDiff(const Invocation& invocation, Context& context) {
  const Answer answer("config diff", invocation, context);
  const std::optional<uint64_t> n = Number(invocation.positionals.empty() ? std::string() : invocation.positionals[0], config::kMaxHistoryNumber);
  if (!n) return answer.Refuse(kExitUsage, "<n> is the number of a change, as \"crescent config history\" lists it.");
  Store store;
  if (const std::optional<int> failed = OpenStore(answer, invocation, context, &store)) return *failed;
  std::string why;
  const HistoryLine* change = FindChange(store.index, *n, &why);
  if (change == nullptr) return answer.Refuse(kExitProblem, why);

  if (answer.json()) {
    answer.Begin(",\n  \"configFolder\": " + JsonString(fs::DisplayName(store.config.real)) + ",\n  \"n\": " + std::to_string(change->n) + ",\n  \"at\": " + std::to_string(change->at) + ",\n  \"time\": \"" +
                 Time(change->at, true) + "\",\n  \"source\": \"" + config::HistorySourceName(change->source) + "\",\n  \"files\": [");
  } else {
    answer.Line("Change " + std::to_string(change->n) + ", " + Time(change->at, false) + ", " + config::HistorySourceText(change->source));
  }
  // One file at a time: a change can have thousands of them.
  int code = kExitOk;
  bool first = true;
  for (const HistoryFile& file : change->files) {
    std::string not_shown = NotKept(file);
    config::LineDiff diff;
    bool empty = false;  // an empty file that is new or gone: there is no line to show
    if (not_shown.empty()) {
      const HistoryText before = config::ReadHistoryVersion(store.data.real, file.before), after = config::ReadHistoryVersion(store.data.real, file.after);
      for (const auto& [text, side] : {std::pair(&before, "the version before"), std::pair(&after, "the new version")}) {
        if (text->status == HistoryText::Status::kOk || text->status == HistoryText::Status::kNoFile) continue;
        if (text->status == HistoryText::Status::kFailed) code = kExitProblem;
        not_shown += std::string(not_shown.empty() ? "" : "; ") + side + ": " + text->why;
      }
      if (not_shown.empty()) {
        diff = WholeDiff(before.text, after.text, file.before.kind == Kind::kAbsent ? "/dev/null" : "a/" + file.path, file.after.kind == Kind::kAbsent ? "/dev/null" : "b/" + file.path);
        empty = before.text.empty() && after.text.empty();
      }
    }
    if (answer.json()) {
      answer.Part(std::string(first ? "" : ",") + "\n    {\"path\": " + JsonString(file.path) + ", \"change\": \"" + Verb(file) + "\", \"before\": " + VersionJson(file.before) + ", \"after\": " +
                  VersionJson(file.after) + ", \"diff\": " + (not_shown.empty() ? JsonString(diff.text) : "null") + ", \"linesRemoved\": " + std::to_string(diff.removed) + ", \"linesAdded\": " +
                  std::to_string(diff.added) + ", \"emptyFile\": " + (empty ? "true" : "false") + ", \"notShown\": " + (not_shown.empty() ? "null" : JsonString(not_shown)) + "}");
    } else {
      context.out << "\n" << Verb(file) << "  " << fs::ShownName(file.path) << "\n";
      if (not_shown.empty()) {
        context.out << ShownText(diff.text) << (empty ? "  an empty file\n" : "");
      } else {
        context.out << "  not shown: " << fs::ShownName(not_shown) << "\n";
      }
    }
    first = false;
  }
  if (answer.json()) {
    answer.Part("\n  ]");
    answer.End(code == kExitOk, code, code == kExitOk ? "" : ",\n  \"error\": \"A version that the history has could not be read.\"");
  }
  return code;
}

// ---- crescent config restore ----

int RunConfigRestore(const Invocation& invocation, Context& context) {
  const Answer answer("config restore", invocation, context);
  const std::optional<uint64_t> n = Number(invocation.Option("before").value_or(std::string()), config::kMaxHistoryNumber);
  if (!n) return answer.Refuse(kExitUsage, "--before takes the number of a change, as \"crescent config history\" lists it.");
  const std::string number = std::to_string(*n);
  Store store;
  if (const std::optional<int> failed = OpenStore(answer, invocation, context, &store)) return *failed;

  // The file, below the config folder. Its whole path is taken too. Until the history's own rule for names took it, it is in no answer: a name can be a secret itself.
  std::string file = invocation.positionals.empty() ? std::string() : invocation.positionals[0];
  for (const std::string& folder : {store.config.given, store.config.real}) {
    if (file.starts_with(folder + "/")) file.erase(0, folder.size() + 1);
  }
  if (file.empty() || file.starts_with("/")) return answer.Refuse(kExitUsage, "<file> is a file of the config folder, such as rules.toml, and none elsewhere.");
  if (file == "mods" || file.starts_with("mods/")) {
    return answer.Refuse(kExitProblem, "That belongs to the mods. The history says only that a mod changed and does not keep its files, so nothing can be put back.");
  }
  if (!config::IsHistoryPath(file)) {
    return answer.Refuse(kExitProblem, "That is not a file that the history keeps. \"crescent config history\" lists the files of each change by their names. One whose name looks like it holds a secret is never kept.");
  }
  std::string why;
  if (FindChange(store.index, *n, &why) == nullptr) return answer.Refuse(kExitProblem, why);

  std::vector<uint64_t> recorded;
  const auto members = [&] {
    std::string numbers;
    for (const uint64_t change : recorded) numbers += (numbers.empty() ? "" : ", ") + std::to_string(change);
    return ",\n  \"configFolder\": " + JsonString(fs::DisplayName(store.config.real)) + ",\n  \"file\": " + JsonString(file) + ",\n  \"before\": " + number + ",\n  \"recorded\": [" + numbers + "]";
  };
  const auto say_recorded = [&] {
    if (recorded.empty() || answer.json()) return;
    std::vector<std::string> numbers;
    for (const uint64_t change : recorded) numbers.push_back(std::to_string(change));
    answer.Line("Recorded first, what was changed while Crescent was closed: change " + Names(numbers) + ".");
  };
  // The file was not put back. What was recorded before that is said too.
  const auto left = [&](const std::string& sentence, const std::string& more = std::string()) {
    say_recorded();
    return answer.Refuse(kExitProblem, sentence, members() + ",\n  \"result\": \"left\"" + more);
  };

  // ---- Is Crescent closed? ----
  // What to do instead. The change to look at is the first one from `n` on that has the file: what it had before is what was asked for.
  std::string instead = "put " + file + " back in Settings > Advanced > Changes";
  const auto& lines = store.index.lines();
  const auto shows = std::ranges::find_if(lines, [&](const HistoryLine& line) { return line.n >= *n && !line.base && std::ranges::any_of(line.files, [&](const HistoryFile& one) { return one.path == file; }); });
  if (shows != lines.end()) instead += ", or read the old text with \"crescent config diff " + std::to_string(shows->n) + "\" and edit the file";
  const auto not_closed = [&](const Running& running, bool meanwhile) {
    if (running.state == Running::State::kYes) {
      return left("Crescent " + std::string(meanwhile ? "was started meanwhile" : "is open") + " with this data folder (process " + running.process + "), and this works only while it is closed. " + file +
                  " was not put back. Quit Crescent and run this again, or " + instead + ". If that process is not Crescent, open Crescent and quit it once.");
    }
    return left("It cannot be told that Crescent is closed: " + running.why + " in " + store.data.given + ". This works only while it is closed, so " + file +
                " was not put back. Open Crescent, quit it and run this again, or " + instead + ".");
  };
  const auto moved = [&] { return left("The config folder or the data folder is not where it was any more. " + file + " was not put back: run this again."); };
  Running running = LookForBrowser(store.data.folder);
  if (running.state != Running::State::kNo) return not_closed(running, false);
  if (context.before_change) context.before_change(fs::Join(store.data.real, kSingletonLockName));
  if (const int locked = store.data.folder.TryLock(); locked == EWOULDBLOCK) {
    return left("The history in " + store.data.given + " is in use, by Crescent or by another \"crescent config restore\". " + file + " was not put back. Quit Crescent and run this again, or " + instead + ".");
  } else if (locked != 0) {
    return left("The disk of " + store.data.given + " cannot lock a folder (" + fs::ErrnoText(locked) + "), as some network disks cannot. So it cannot be made sure that nothing else works on the history, and " + file +
                " was not put back. Instead, " + instead + ".");
  }
  running = LookForBrowser(store.data.folder);
  if (running.state != Running::State::kNo) return not_closed(running, true);

  // ---- What is there now goes into the history ----
  if (const std::string unusable = ReadIndex(&store); !unusable.empty()) return left(unusable);  // another `restore` may have written since
  if (!store.data.Still() || !store.config.Still()) return moved();
  config::HistoryRecorder recorder(store.data.real, store.config.real);
  const config::HistoryRecorded first = recorder.Record(config::HistoryMoment::kStart, NowMs() / 1000);
  recorded = first.changes;
  if (!first.recorded) return left("What the files are now could not be recorded, so " + file + " was not put back: " + first.why + ".");
  if (const std::string unusable = ReadIndex(&store); !unusable.empty()) return left(unusable);

  // ---- What would be done ----
  const auto read = [&store](const HistoryVersion& version) { return config::ReadHistoryVersion(store.data.real, version); };
  config::UndoPlan plan = config::PlanUndo(store.index, *n, config::UndoKind::kBackToBefore, store.config.real, config::LookAtConfigFolder(store.config.real), read, file);
  if (!plan.ok || plan.steps.size() != 1) return left(Sentence(plan.why));
  const config::UndoStep& step = plan.steps.front();
  const bool code_file = step.runs == config::UndoRuns::kCode;

  if (step.why == config::UndoWhy::kAlready) {
    if (step.now.kind == Kind::kAbsent) return left("There is no file " + file + ", and there was none before change " + number + ".");
    say_recorded();
    if (answer.json()) {
      answer.Document(true, kExitOk, members() + ",\n  \"result\": \"unchanged\"");
    } else {
      answer.Line(file + " is already as it was before change " + number + ".");
    }
    return kExitOk;
  }
  if (step.then.kind == Kind::kAbsent && (code_file || step.action == config::UndoAction::kRemove)) {
    return left(file + " is left as it is. There was no such file before change " + number + ": delete it yourself.");
  }
  if (code_file) {
    // Code is never written here. The text is for the person to read, and to put back in Settings.
    const HistoryText then = read(step.then);
    if (then.status != HistoryText::Status::kOk) {
      return left(file + " is code, and is left as it is. The text from before change " + number + " cannot be shown: " + then.why + ".");
    }
    const int code = left(file + " is code, which is put back in Settings only (Settings > Advanced > Changes). It is left as it is. Its text from before change " + number + (answer.json() ? " is in oldText." : ":"),
                          ",\n  \"oldText\": " + JsonString(then.text));
    if (!answer.json()) context.out << ShownText(then.text) << (then.text.empty() || then.text.ends_with('\n') ? "" : "\n");
    return code;
  }

  // ---- Doing it ----
  if (context.before_change) context.before_change(fs::Join(store.config.real, file));
  config::NoteUndo(&recorder, plan);
  fs::Folder backups;
  if (step.action != config::UndoAction::kLeave) {
    running = LookForBrowser(store.data.folder);
    if (running.state != Running::State::kNo) return not_closed(running, true);
    if (!store.data.Still() || !store.config.Still()) return moved();
    backups = config::OpenConfigBackups(store.config.folder, &why);
    if (!backups.ok()) return left(file + " is left as it is: " + why + ".");
  }
  const config::UndoDone done = config::CarryOutUndo(store.config.folder, plan, backups, config::UndoBy::kCommandLine, NowMs()).front();
  const auto place = [&store](const std::string& below) { return below.empty() ? std::string() : fs::Join(store.config.real, below); };
  const auto place_json = [&place](const std::string& below) { return below.empty() ? std::string("null") : JsonString(fs::DisplayName(place(below))); };
  const std::string places = ",\n  \"keptAs\": " + place_json(done.kept_as) + ",\n  \"setAside\": " + place_json(done.set_aside);
  const std::string aside = done.set_aside.empty() ? std::string() : " It is " + place(done.set_aside) + ".";
  if (done.what != config::UndoDone::What::kWritten) return left(done.sentence + aside, places);

  // The change that was just made is an undo, and no edit that somebody made while Crescent was closed. Its number is given only when that is what the history has now: this file, from
  // what was there to what was put back.
  std::string own;
  const config::HistoryRecorded after = recorder.Record(config::HistoryMoment::kReload, NowMs() / 1000);
  if (after.recorded && ReadIndex(&store).empty()) {
    for (const uint64_t change : after.changes) {
      const HistoryLine* line = store.index.Change(change);
      if (line != nullptr && line->source == config::HistorySource::kUndo && line->files == std::vector<HistoryFile>{{file, step.now, step.then}}) own = std::to_string(change);
    }
  }
  const bool names_program = step.runs == config::UndoRuns::kNamesProgram;
  say_recorded();
  if (answer.json()) {
    answer.Document(true, kExitOk, members() + places + ",\n  \"result\": \"restored\",\n  \"change\": " + (own.empty() ? "null" : own) + ",\n  \"namesProgram\": " + (names_program ? "true" : "false") +
                                       ",\n  \"note\": " + (done.sentence.empty() ? "null" : JsonString(done.sentence)));
    return kExitOk;
  }
  answer.Line(file + " is as it was before change " + number + ".");
  if (!done.kept_as.empty()) answer.Line("The file that was there is now " + place(done.kept_as) + ".");
  if (!done.sentence.empty()) answer.Line(done.sentence + aside);
  if (names_program) answer.Line("It can name a program, a mod or a script: look at it before you use it.");
  if (own.empty()) {
    answer.Line("The history does not have this as an undo yet: \"crescent config history\" lists what it has.");
    return kExitOk;
  }
  // With both folders in it, so that it does the same in another terminal. A command that a terminal could not show as it is would do something else when it is copied.
  const std::string back = "CRESCENT_CONFIG_DIR=" + Quoted(store.config.real) + " crescent config restore " + Quoted(file) + " --before " + own + " --user-data-dir " + Quoted(store.data.real);
  answer.Line("This is change " + own + "." + (fs::ShownName(back) == back ? " To take it back: " + back : ""));
  return kExitOk;
}

}  // namespace crescent::cli
