// Copyright 2026 Crescent Authors. MIT License.
// Undo for the config folder. See config_undo.h.
#include "native/core/config/config_undo.h"

#include <algorithm>
#include <cerrno>
#include <ctime>
#include <iterator>
#include <map>
#include <set>
#include <string_view>
#include <utility>

#include "native/core/config/boost_files.h"
#include "native/core/config/commands_map.h"
#include "native/core/config/downloads_map.h"
#include "native/core/config/hooks.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/keybindings_map.h"
#include "native/core/config/layout_map.h"
#include "native/core/config/live_folders_map.h"
#include "native/core/config/loader.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/migrations.h"
#include "native/core/config/modes_map.h"
#include "native/core/config/pages_map.h"
#include "native/core/config/program_check.h"
#include "native/core/config/rules_map.h"
#include "native/core/config/theme_files.h"
#include "native/core/config/theme_template.h"
#include "native/core/config/toml.h"
#include "native/core/config/unicode_normalize.h"
#include "native/core/fs/publish.h"

namespace crescent::config {

UndoStep::UndoStep() = default;
UndoStep::UndoStep(const UndoStep&) = default;
UndoStep::UndoStep(UndoStep&&) noexcept = default;
UndoStep& UndoStep::operator=(const UndoStep&) = default;
UndoStep& UndoStep::operator=(UndoStep&&) noexcept = default;
UndoStep::~UndoStep() = default;

UndoPlan::UndoPlan() = default;
UndoPlan::UndoPlan(UndoPlan&&) noexcept = default;
UndoPlan& UndoPlan::operator=(UndoPlan&&) noexcept = default;
UndoPlan::~UndoPlan() = default;

UndoDone::UndoDone() = default;
UndoDone::UndoDone(const UndoDone&) = default;
UndoDone::UndoDone(UndoDone&&) noexcept = default;
UndoDone& UndoDone::operator=(const UndoDone&) = default;
UndoDone& UndoDone::operator=(UndoDone&&) noexcept = default;
UndoDone::~UndoDone() = default;

namespace {

using Kind = HistoryVersion::Kind;

constexpr int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr unsigned kBackupFolderMode = 0700;
constexpr char kScriptsFolder[] = "scripts";

std::vector<std::string> Parts(std::string_view path) {
  std::vector<std::string> parts;
  for (size_t begin = 0;;) {
    const size_t slash = path.find('/', begin);
    parts.emplace_back(path.substr(begin, slash == std::string_view::npos ? slash : slash - begin));
    if (slash == std::string_view::npos) return parts;
    begin = slash + 1;
  }
}

HistoryVersion VersionIn(const HistoryState& state, std::string_view path) {
  const auto found = state.find(path);
  return found == state.end() ? HistoryVersion() : found->second;
}

// Whether a file system that takes two spellings for one name takes `name` for `wanted`. The loaders ask such a file system for "script.js" and get SCRIPT.JS.
bool IsNamed(std::string_view name, std::string_view wanted) {
  const std::optional<std::string> a = CaselessKey(name), b = CaselessKey(wanted);
  return a && b && *a == *b;
}

// ---- What can run something ----

// The entries that a name in another file may mean: of commands.jsonc and local/commands.jsonc, as they are now and as they would be. Two entries with one id are both looked at. If one of
// these texts cannot be read whole there are none: then every id that is not Crescent's own is one of which nothing is known.
struct CommandTexts {
  std::vector<CommandEntry> entries;
  CommandKeyIds ids;
  bool sure = true;
};

bool MayRun(const CommandTexts& commands, std::string_view id) { return MayStartProgram(CheckCommandId(id, commands.entries)); }

// Whether a data file at `parts`, with this text, names something that can run. Whatever its reader does not take cleanly may be meant for it: then it is so.
bool NamesProgram(const std::vector<std::string>& parts, const std::string& text, const CommandTexts& commands) {
  const std::string& name = parts.back();
  if (parts.front() == kPagesFolderName) {
    if (!IsNamed(name, "page.toml")) return false;  // an html file of a page: its frame runs no script (pages_map.h)
    const PageFile page = ReadPageFile(parts.size() == 3 ? parts[1] : std::string("page"), text);
    const PageNeeds needs = PageNeedsOf(page);
    return !page.ok || !page.warnings.empty() || !needs.scripts.empty() || !needs.mods.empty();
  }
  if (parts.front() == kModesFolderName) {  // whatever it is called: a mode may be called "menus"
    const ParseResult parsed = Parse(text);
    const Mode mode = ResolveMode("mode", parsed.ok ? parsed.value : Value());
    return !parsed.ok || !mode.warnings.empty() || !mode.widgets.empty() || std::ranges::any_of(mode.rules, [](const Rule& rule) { return MayStartProgram(CheckRule(rule)); });
  }
  if (name == kCommandsFileName) {
    const ParseResult parsed = ParseJsonc(text);
    if (!parsed.ok) return true;
    const CommandsResolved resolved = ResolveCommands(parsed.value);
    return !resolved.diagnostics.empty() || std::ranges::any_of(resolved.entries, [&](const CommandEntry& entry) { return MayRun(commands, entry.id); });
  }
  if (name == kKeybindingsFileName) {
    if (!Parse(text).ok) return true;
    for (const Os os : {Os::kMac, Os::kLinux, Os::kWindows}) {
      const KeybindingsReading read = ReadKeybindings(text, os, commands.ids.runs, commands.ids.waits);
      if (!read.warnings.empty() || !read.resolved.warnings.empty() || !read.past_keys.empty() || !read.past_sequences.empty()) return true;
      // A mode is one of the things of which CheckCommandId knows nothing: what it brings is in another file.
      if (std::ranges::any_of(read.rows, [&](const KeybindingsRow& row) { return row.binding.target != KeyTarget::kNone && (row.binding.target == KeyTarget::kMode || MayRun(commands, row.binding.id)); })) return true;
    }
    return false;
  }
  const ParseResult parsed = Parse(text);
  if (!parsed.ok) return true;
  const Value& root = parsed.value;
  if (name == kMenusFileName) {
    const MenusResolved menus = ResolveMenus(root, commands.ids.runs, commands.ids.waits);
    return !menus.diagnostics.empty() || std::ranges::any_of(menus.nodes, [&](const MenuNode& node) { return MayStartProgram(CheckMenuNode(node, commands.entries)); });
  }
  if (name == kLayoutFileName) {
    const LayoutResolved layout = ResolveLayout(root, commands.ids.runs, commands.ids.waits);
    return !layout.warnings.empty() || !layout.panels.empty() || std::ranges::any_of(layout.widgets, [&](const WidgetEntry& widget) {
             return !widget.argv.empty() || !widget.mod_id.empty() || (widget.click == WidgetClick::kCommand && MayRun(commands, widget.on_click));
           });
  }
  if (name == kLiveFoldersFileName) {
    const LiveFoldersResolved folders = ResolveLiveFolders(root);
    return !folders.entries.empty() || !folders.warnings.empty();
  }
  if (name == kDownloadsFileName) {
    const DownloadsResolved downloads = ResolveDownloads(root);
    return !downloads.warnings.empty() || !downloads.dropped.empty() || std::ranges::any_of(downloads.rules, [](const DownloadRule& rule) { return !rule.open_with.empty(); });
  }
  if (name == "rules.toml") {
    const RulesResolved rules = ResolveRules(root);
    return !rules.warnings.empty() || std::ranges::any_of(rules.rules, [](const Rule& rule) { return MayStartProgram(CheckRule(rule)); });
  }
  if (name == "settings.toml") return root.Find("scripts") != nullptr;  // the control channel of the `crescent` tool
  if (parts.size() == 2 && name == "paths.toml") return root.size() != 0;  // {path:name} is a program too
  return false;
}

// What the file at `path` is, with this text (none: its text cannot be had).
UndoRuns RunsOf(const std::string& path, const std::optional<std::string>& text, const CommandTexts& commands) {
  const std::vector<std::string> parts = Parts(path);
  const std::string& first = parts.front();
  if (first == kHooksFolderName || first == kScriptsFolder) return UndoRuns::kCode;
  if (first == kSuperBoostsFolderName) {
    const bool boost = parts.size() == 3 && IsNamed(parts.back(), kBoostFileName);
    if (!boost && !(parts.size() == 3 && (IsNamed(parts.back(), kBoostStyleFileName) || IsNamed(parts.back(), kBoostZapFileName)))) return UndoRuns::kCode;
    if (!text) return UndoRuns::kCode;
    if (!boost) {
      const BoostCssCheck check = CheckBoostCss(*text);
      return !check.problem.empty() || check.loads_from_network() ? UndoRuns::kCode : UndoRuns::kNothing;
    }
    const BoostFile file = ReadBoostFile(parts[1], *text, Os::kMac, nullptr);
    if (!file.var_loads.empty()) return UndoRuns::kCode;
    return UndoRuns::kNamesProgram;  // it says where the scripts and styles beside it run, the ones there now and any that is put there later
  }
  if (first == kThemeTemplatesFolderName) return UndoRuns::kNamesProgram;  // what is made of it is another program's config
  if (first == kThemesFolderName || (first != kModesFolderName && first != kPagesFolderName && parts.back() == kLinksFileName)) return UndoRuns::kNothing;
  return !text || NamesProgram(parts, *text, commands) ? UndoRuns::kNamesProgram : UndoRuns::kNothing;
}

std::string LeaveSentence(const UndoStep& step, const std::string& reason) {
  const std::string& path = step.path;
  switch (step.why) {
    case UndoWhy::kNone: break;
    case UndoWhy::kAlready: return path + " is as it was already.";
    case UndoWhy::kNotInChange: return path + " is not one of the files of this change.";
    case UndoWhy::kEditedSince: return path + " was edited since, and is left as it is.";
    case UndoWhy::kNotRecorded: return path + " has a change that is not in the history yet, and is left as it is.";
    case UndoWhy::kNotKept: return path + " is left as it is: " + reason + ".";
    case UndoWhy::kHeldThen: return path + " is left as it is: the version from then was not kept (" + HistoryHeldText(step.then.held) + ").";
    case UndoWhy::kHeldNow: return path + " is left as it is: " + reason + ", so what would be replaced is not known.";
    case UndoWhy::kMod: return path + " is a mod, and mods are not put back from here.";
    case UndoWhy::kUnknown: return path + " could not be looked at, and is left as it is: " + reason + ".";
    case UndoWhy::kInTheWay: return path + " is left as it is: something else is in its place now.";
    case UndoWhy::kOtherCase: return path + " is left as it is: something there has the same name but for capital letters or accents.";
    case UndoWhy::kNotOurs: return path + " is not a file that the history keeps, and is left as it is.";
  }
  return std::string();
}

void Leave(UndoStep* step, UndoWhy why, const std::string& reason = std::string()) {
  step->action = UndoAction::kLeave;
  step->why = why;
  step->text.clear();
  step->sentence = LeaveSentence(*step, reason);
}

// Every path of `files` and every folder above one.
std::set<std::string> WithFolders(const HistoryState& files) {
  std::set<std::string> all;
  for (const auto& [path, version] : files) {
    for (size_t end = path.find('/'); end != std::string::npos; end = path.find('/', end + 1)) all.insert(path.substr(0, end));
    all.insert(path);
  }
  return all;
}

// What `look` says of a file that others are judged by. None: it could not be looked at.
std::optional<HistoryVersion> StateIn(const HistoryLook& look, const std::string& path) {
  HistoryVersion version = VersionIn(look.files, path);
  if (version.kind != Kind::kAbsent) return version;
  if (look.WhyUnknown(path) != nullptr) return std::nullopt;
  // Its folder is a link, or no folder: held, with everything in it.
  if (const size_t slash = path.find('/'); slash != std::string::npos) return VersionIn(look.files, path.substr(0, slash));
  return version;
}

}  // namespace

UndoPlan PlanUndo(const HistoryIndex& index, uint64_t n, UndoKind kind, const std::string& config_folder, const HistoryLook& look, const HistoryTextReader& read, const std::string& only) {
  UndoPlan plan;
  const HistoryLine* change = index.Change(n);
  if (change == nullptr) {
    plan.why = "there is no change " + std::to_string(n) + ", or it is not kept any more";
    return plan;
  }
  if (index.folder() != fs::DisplayName(config_folder) || !index.InNewestFolder(n)) {
    plan.why = "change " + std::to_string(n) + " was made in another config folder";
    return plan;
  }
  if (look.folder != HistoryLook::Folder::kThere) {
    plan.why = look.folder == HistoryLook::Folder::kMissing ? "the config folder is not there" : look.why;
    return plan;
  }
  const std::optional<HistoryState> before = index.StateAfter(n - 1);
  const std::optional<HistoryState> recorded = index.StateAfter(index.last_n());
  if (!before || !recorded) {  // cannot be: the first line is a base
    plan.why = "what was before change " + std::to_string(n) + " is not kept any more";
    return plan;
  }
  plan.ok = true;
  plan.identity = look.identity;

  // Which files it is about, and what the change made of each.
  std::map<std::string, HistoryVersion> made;
  std::set<std::string> touched;
  std::set<std::string> paths;
  for (const HistoryFile& file : change->files) made[file.path] = file.after;
  if (!only.empty()) {
    paths.insert(only);
  } else if (kind == UndoKind::kThisChange) {
    for (const auto& [path, version] : made) paths.insert(path);
  } else {
    for (const auto& [path, version] : *before) paths.insert(path);
    for (const auto& [path, version] : look.files) paths.insert(path);
  }
  for (const HistoryLine& line : index.lines()) {
    if (line.n < n) continue;
    for (const HistoryFile& file : line.files) touched.insert(file.path);
  }

  const auto is_kept_or_absent = [](const HistoryVersion& version) { return version.kind == Kind::kKept || version.kind == Kind::kAbsent; };
  for (const std::string& path : paths) {
    UndoStep step;
    step.path = path;
    step.now = VersionIn(look.files, path);
    step.then = VersionIn(*before, path);
    const std::string* unknown = step.now.kind == Kind::kAbsent ? look.WhyUnknown(path) : nullptr;
    const bool same = unknown == nullptr && step.now == step.then;
    // Of a file that is as it was there is nothing to say, unless somebody asked for it. Two held versions may be two texts.
    if (kind == UndoKind::kBackToBefore && only.empty() && same && (is_kept_or_absent(step.now) || !touched.contains(path))) continue;

    if (step.now.kind == Kind::kMod || step.then.kind == Kind::kMod) {
      Leave(&step, UndoWhy::kMod);
    } else if (unknown != nullptr) {
      Leave(&step, UndoWhy::kUnknown, *unknown);
    } else if (step.then.kind == Kind::kHeld) {
      Leave(&step, UndoWhy::kHeldThen);
    } else if (step.now.kind == Kind::kHeld) {
      Leave(&step, UndoWhy::kHeldNow, HistoryHeldText(step.now.held));
    } else if (!IsHistoryPath(path)) {
      Leave(&step, UndoWhy::kNotOurs);
    } else if (kind == UndoKind::kThisChange && !made.contains(path)) {
      Leave(&step, UndoWhy::kNotInChange);
    } else if (same) {
      Leave(&step, UndoWhy::kAlready);
    } else if (!(VersionIn(*recorded, path) == step.now)) {
      Leave(&step, UndoWhy::kNotRecorded);
    } else if (kind == UndoKind::kThisChange && !(made[path] == step.now)) {
      Leave(&step, UndoWhy::kEditedSince);
    } else if (step.then.kind == Kind::kAbsent) {
      step.action = UndoAction::kRemove;
    } else {
      HistoryText text = read(step.then);
      // The reader is the caller's: what is written is what the line names, or nothing.
      if (text.status == HistoryText::Status::kOk && Sha256Hex(text.text) == step.then.id) {
        step.action = UndoAction::kWrite;
        step.text = std::move(text.text);
      } else {
        Leave(&step, UndoWhy::kNotKept, text.why.empty() ? "the version from then is not kept any more" : text.why);
      }
    }
    plan.steps.push_back(std::move(step));
  }

  // A new file whose place, or whose folder's, is taken; and one of which something is there already, itself or a folder above it, under another spelling that a disk may take for the
  // same. Then neither goes: not the new file, and none of the spellings that are there, however many a disk that tells them apart has.
  std::map<std::string, std::vector<std::string>> spelled;  // the caseless key, and every spelling that is there
  for (const std::string& path : WithFolders(look.files)) {
    if (const std::optional<std::string> key = CaselessKey(path)) spelled[*key].push_back(path);
  }
  std::set<std::string> other_case;
  for (UndoStep& step : plan.steps) {
    if (step.action != UndoAction::kWrite || step.now.kind != Kind::kAbsent) continue;
    const std::string below = step.path + "/";
    const auto inside = look.files.lower_bound(below);
    bool taken = inside != look.files.end() && inside->first.starts_with(below);
    bool twin = false;
    for (size_t end = step.path.find('/');; end = step.path.find('/', end + 1)) {
      const std::string part = step.path.substr(0, end);
      if (end != std::string::npos) taken = taken || look.files.contains(part);
      const std::optional<std::string> key = CaselessKey(part);
      if (const auto found = key ? spelled.find(*key) : spelled.end(); found != spelled.end() && std::ranges::find(found->second, part) == found->second.end()) {
        for (const std::string& there : found->second) {
          twin = true;
          other_case.insert(there);
        }
      }
      if (end == std::string::npos) break;
    }
    if (taken) {
      Leave(&step, UndoWhy::kInTheWay);
    } else if (twin) {
      Leave(&step, UndoWhy::kOtherCase);
    }
  }
  for (UndoStep& step : plan.steps) {
    if (step.action != UndoAction::kRemove) continue;
    for (size_t end = step.path.find('/');; end = step.path.find('/', end + 1)) {
      if (other_case.contains(step.path.substr(0, end))) {
        Leave(&step, UndoWhy::kOtherCase);
        break;
      }
      if (end == std::string::npos) break;
    }
  }

  // What can run something, by what is there now and by what would be.
  const auto text_now = [&](const std::string& path, const HistoryVersion& version) -> std::optional<std::string> {
    if (version.kind == Kind::kAbsent && look.WhyUnknown(path) == nullptr) return std::string();
    if (version.kind != Kind::kKept) return std::nullopt;
    HistoryText text = read(version);
    if (text.status != HistoryText::Status::kOk) return std::nullopt;  // not recorded yet, or not kept any more
    return std::move(text.text);
  };
  CommandTexts commands;
  for (const char* file : {kCommandsFileName, "local/commands.jsonc"}) {
    const std::optional<HistoryVersion> judged = StateIn(look, file);
    plan.judged_by.emplace(file, judged);
    std::vector<std::optional<std::string>> texts = {judged ? text_now(file, *judged) : std::nullopt};
    for (const UndoStep& step : plan.steps) {
      if (step.path == file && step.action == UndoAction::kWrite) texts.push_back(step.text);
    }
    for (const std::optional<std::string>& text : texts) {
      if (text && text->empty()) continue;
      const ParseResult parsed = text ? ParseJsonc(*text) : ParseResult();
      CommandsResolved resolved = parsed.ok ? ResolveCommands(parsed.value) : CommandsResolved();
      if (!parsed.ok || !resolved.diagnostics.empty()) commands.sure = false;
      std::ranges::move(resolved.entries, std::back_inserter(commands.entries));
    }
  }
  if (!commands.sure) commands.entries.clear();
  commands.ids = KeyIdsOf(commands.entries);

  for (UndoStep& step : plan.steps) {
    if (step.now.kind == Kind::kMod || step.then.kind == Kind::kMod) {
      step.runs = UndoRuns::kCode;
      continue;
    }
    const std::optional<std::string> now = text_now(step.path, step.now);
    step.runs = RunsOf(step.path, now, commands);
    if (step.now.kind == Kind::kAbsent && now && step.runs != UndoRuns::kCode) step.runs = UndoRuns::kNothing;  // there is no file whose text could name one
    if (step.action == UndoAction::kWrite) step.runs = std::max(step.runs, RunsOf(step.path, step.text, commands));
    if (step.then.kind == Kind::kHeld) step.runs = std::max(step.runs, RunsOf(step.path, std::nullopt, commands));
  }
  std::ranges::stable_sort(plan.steps, [](const UndoStep& a, const UndoStep& b) { return a.runs < b.runs; });
  return plan;
}

void NoteUndo(HistoryRecorder* recorder, const UndoPlan& plan) {
  for (const UndoStep& step : plan.steps) {
    if (step.action == UndoAction::kWrite) recorder->NoteWrite(step.path, step.text, HistorySource::kUndo);
    if (step.action == UndoAction::kRemove) recorder->NoteWrite(step.path, std::nullopt, HistorySource::kUndo);
  }
}

// ---- Doing it ----

namespace {

// Folders opened one below the other, from one that is not this one's.
class Chain {
 public:
  explicit Chain(const fs::Folder* top) : top_(top) {}
  const fs::Folder& last() const { return folders_.empty() ? *top_ : folders_.back(); }

  // Opens the folder `name` of the last one, no link followed, and makes it when `mode` is given and nothing is there. 0 or the errno; *result says what is in the way.
  int Down(const std::string& name, std::optional<unsigned> mode, fs::OpenResult* result) {
    int error = 0;
    fs::Folder next = last().OpenChild(name, result, &error);
    bool made = false;
    if (!next.ok() && *result == fs::OpenResult::kMissing && mode) {
      error = last().MakeFolder(name, *mode);
      if (error != 0 && error != EEXIST) return error;
      made = error == 0;
      next = last().OpenChild(name, result, &error);
    }
    if (!next.ok()) {
      if (made) last().RemoveFolder(name);
      return error != 0 ? error : EIO;
    }
    folders_.push_back(std::move(next));
    names_.push_back(name);
    made_.push_back(made);
    return 0;
  }
  // Every folder from the last one to the first, and the one they are below. 0 or the errno of the first that is not on the disk.
  int Flush() const {
    for (size_t i = folders_.size(); i > 0; --i) {
      if (const int error = folders_[i - 1].Flush(); error != 0) return error;
    }
    return top_->Flush();
  }
  // Takes the folders away that this one made, as long as they are empty.
  void Unmake() {
    while (!folders_.empty()) {
      const bool made = made_.back();
      const std::string name = names_.back();
      folders_.pop_back();
      names_.pop_back();
      made_.pop_back();
      if (made) last().RemoveFolder(name);
    }
  }
  bool made_any() const { return std::ranges::find(made_, true) != made_.end(); }

 private:
  const fs::Folder* top_;
  std::vector<fs::Folder> folders_;
  std::vector<std::string> names_;
  std::vector<bool> made_;
};

// ---- Names of copies ----

// "20261213-101500-123", UTC, and "-2" and so on for a second one of that moment: as sync names its copies in config-backups/ (chromium/crescent/sync_backups.h).
struct CopyName {
  std::string time;
  int n = 1;
  auto operator<=>(const CopyName&) const = default;
  std::string text() const { return n == 1 ? time : time + "-" + std::to_string(n); }
};

constexpr size_t kStampChars = 19;

std::string Digits(int64_t value, size_t width) {
  std::string text = std::to_string(value);
  return text.size() < width ? std::string(width - text.size(), '0') + text : text;
}

std::string Stamp(int64_t ms) {
  ms = std::clamp<int64_t>(ms, 0, 253402300799999);  // to the end of the year 9999
  const std::time_t seconds = static_cast<std::time_t>(ms / 1000);
  std::tm at = {};
  gmtime_r(&seconds, &at);
  return Digits(at.tm_year + 1900, 4) + Digits(at.tm_mon + 1, 2) + Digits(at.tm_mday, 2) + "-" + Digits(at.tm_hour, 2) + Digits(at.tm_min, 2) + Digits(at.tm_sec, 2) + "-" + Digits(ms % 1000, 3);
}

std::optional<CopyName> ParseCopyName(const std::string& text) {
  if (text.size() < kStampChars) return std::nullopt;
  CopyName name;
  name.time = text.substr(0, kStampChars);
  for (size_t i = 0; i < kStampChars; ++i) {
    if (i == 8 || i == 15 ? text[i] != '-' : (text[i] < '0' || text[i] > '9')) return std::nullopt;
  }
  if (text.size() == kStampChars) return name;
  const std::string rest = text.substr(kStampChars);
  if (rest.size() < 2 || rest.size() > 9 || rest[0] != '-' || rest.find_first_not_of("0123456789", 1) != std::string::npos) return std::nullopt;
  name.n = 0;
  for (size_t i = 1; i < rest.size(); ++i) name.n = name.n * 10 + (rest[i] - '0');
  return name.n >= 2 && name.text() == text ? std::optional<CopyName>(std::move(name)) : std::nullopt;
}

std::vector<CopyName> CopiesIn(const fs::Folder& item, int* error) {
  std::vector<CopyName> names;
  for (const std::string& entry : item.Names(error)) {
    if (std::optional<CopyName> name = ParseCopyName(entry); name && item.Kind(entry) == fs::PathKind::kFolder) names.push_back(std::move(*name));
  }
  std::ranges::sort(names);
  return names;
}

// A new, empty folder for one copy, config-backups/<place>/<path>/<time>/, that is on the disk with every folder above it.
class Copy {
 public:
  Copy(const fs::Folder* backups, const char* place, const std::string& path) : chain_(backups), place_(place), path_(path) {}
  // Empty, or why there is none: nothing is left of it then but empty folders.
  std::string Make(int64_t now_ms) {
    std::vector<std::string> names = Parts(path_);
    names.insert(names.begin(), place_);
    fs::OpenResult result = fs::OpenResult::kFailed;
    for (const std::string& name : names) {
      if (const int error = chain_.Down(name, kBackupFolderMode, &result); error != 0) return Say(error);
    }
    int error = 0;
    const std::vector<CopyName> there = CopiesIn(chain_.last(), &error);
    if (error != 0) return Say(error);
    CopyName next;
    next.time = Stamp(now_ms);
    if (!there.empty() && there.back().time >= next.time) {
      next = there.back();
      ++next.n;
    }
    // Made new and not only opened: nothing is in it.
    for (int attempt = 0; attempt < 100; ++attempt, ++next.n) {
      error = chain_.last().MakeFolder(next.text(), kBackupFolderMode);
      if (error != EEXIST) break;
    }
    if (error != 0) return Say(error);
    name_ = next.text();
    folder_ = chain_.last().OpenChild(name_, &result, &error);
    if (folder_.ok()) error = chain_.Flush();
    if (folder_.ok() && error == 0) return std::string();
    Drop();
    return Say(error);
  }
  // Removes the folder of this copy, if nothing is in it.
  void Drop() {
    folder_ = fs::Folder();
    chain_.last().RemoveFolder(name_);
  }
  const fs::Folder& folder() const { return folder_; }
  std::string Shown(const std::string& name) const { return std::string(kUndoBackupsFolderName) + "/" + place_ + "/" + path_ + "/" + name_ + "/" + name; }

  // Removes old copies of the same file: all but the newest kUndoCopiesKept, and but every one that is younger than kUndoCopyDays. Of a folder that is named as one and holds the file only
  // that file goes, and then the folder if it is empty: whatever else is in it is not ours.
  // A program that had the file open when it was displaced can still save into it: the copy is then as young as that save.
  void Prune(const std::string& last_name, int64_t now_ms) const {
    int error = 0;
    std::vector<std::pair<std::string, CopyName>> copies;  // with the time of the last change of each
    for (CopyName& name : CopiesIn(chain_.last(), &error)) {
      fs::OpenResult result = fs::OpenResult::kFailed;
      const fs::Folder copy = chain_.last().OpenChild(name.text(), &result);
      fs::EntryStat stat;
      if (!copy.ok() || copy.StatOfEntry(last_name, &stat) != fs::PathKind::kFile) continue;
      std::string changed = std::max(name.time, Stamp(std::max(stat.modified_ns, stat.changed_ns) / 1000000));
      copies.emplace_back(std::move(changed), std::move(name));
    }
    if (error != 0) return;
    std::ranges::sort(copies);
    const std::string oldest = Stamp(now_ms - kUndoCopyDays * kDayMs);
    for (size_t i = 0; i + kUndoCopiesKept < copies.size() && copies[i].first < oldest; ++i) {
      const std::string name = copies[i].second.text();
      if (name == name_) continue;
      fs::OpenResult result = fs::OpenResult::kFailed;
      if (const fs::Folder copy = chain_.last().OpenChild(name, &result); !copy.ok() || copy.Unlink(last_name) != 0) continue;
      chain_.last().RemoveFolder(name);
    }
  }

 private:
  static std::string Say(int error) { return "the version that is there now could not be kept: " + fs::ErrnoText(error); }

  Chain chain_;
  const std::string place_;
  const std::string path_;
  std::string name_;
  fs::Folder folder_;
};

// A save of the person's that is in `folder` as `name`, where nobody looks for it: it goes to config-backups/saves/. Where it is then.
std::string SetAside(const fs::Folder& backups, const std::string& path, const std::string& last_name, const fs::Folder& folder, const std::string& name, const std::string& shown, int64_t now_ms) {
  Copy saves(&backups, kUndoSavesFolderName, path);
  if (!saves.Make(now_ms).empty()) return shown;
  if (folder.MoveEntryTo(name, saves.folder(), last_name) != 0) {
    saves.Drop();
    return shown;
  }
  saves.folder().Flush();  // it was on the disk where it was, and is there or here
  return saves.Shown(last_name);
}

// ---- One step ----

std::string WhyNot(const fs::PublishResult& result) {
  switch (result.verdict) {
    case fs::PublishVerdict::kWritten: break;
    case fs::PublishVerdict::kChanged: return "it was changed at the last moment";
    case fs::PublishVerdict::kRefused:
      switch (result.why) {
        case fs::PublishWhy::kReadOnly: return "it is read-only";
        case fs::PublishWhy::kOtherOwner: return "it belongs to somebody else";
        case fs::PublishWhy::kNone:
        case fs::PublishWhy::kNotRegular:
        case fs::PublishWhy::kUnknownType:
        case fs::PublishWhy::kSpecialBits: break;
      }
      return "it is not an ordinary file now";
    case fs::PublishVerdict::kBackupExists: return "the version that is there now could not be kept";
    case fs::PublishVerdict::kNoExchange: return "this disk cannot swap a file in one step";
    case fs::PublishVerdict::kFailed: break;
  }
  return result.detail + (result.error != 0 ? ": " + fs::ErrnoText(result.error) : std::string());
}

class Carrier {
 public:
  Carrier(const fs::Folder* root, const fs::Folder* backups, const UndoPlan& plan, int64_t now_ms) : root_(root), backups_(backups), judged_by_(plan.judged_by), now_ms_(now_ms) {}

  // Why nothing more is done, because one of the files that the plan was judged by is another now, or empty.
  std::string Changed() const {
    for (const auto& [path, state] : judged_by_) {
      if (StateIn(LookAtConfigFile(*root_, path), path) != state) return path + ", which says what a command does, was changed since this undo was shown";
    }
    return std::string();
  }

  UndoDone Do(const UndoStep& step) {
    UndoDone done = Put(step);
    if (const auto judged = judged_by_.find(step.path); judged != judged_by_.end() && done.what != UndoDone::What::kLeft) judged->second = step.then;
    return done;
  }

 private:
  UndoDone Put(const UndoStep& step) {
    UndoDone done;
    done.path = step.path;
    std::vector<std::string> folders = Parts(step.path);
    const std::string name = folders.back();
    folders.pop_back();
    const bool write = step.action == UndoAction::kWrite;
    const bool fresh = step.now.kind == Kind::kAbsent;
    const auto left = [&done](const std::string& why) {
      done.what = UndoDone::What::kLeft;
      done.sentence = done.path + " is left as it is: " + why + ".";
      return done;
    };
    // The plan is the caller's to hold. What cannot come from PlanUndo is not done.
    if (!IsHistoryPath(step.path) || (step.now.kind != Kind::kAbsent && step.now.kind != Kind::kKept) || (write ? step.then.kind != Kind::kKept || Sha256Hex(step.text) != step.then.id : fresh)) {
      return left("the plan does not say clearly what to do");
    }

    Chain place(root_);
    for (const std::string& folder : folders) {
      fs::OpenResult result = fs::OpenResult::kFailed;
      const int error = place.Down(folder, write && fresh ? std::optional<unsigned>(0755) : std::nullopt, &result);
      if (error == 0) continue;
      place.Unmake();
      if (result == fs::OpenResult::kLink) return left("a folder above it is a link now, which is not followed");
      if (result == fs::OpenResult::kNotFolder) return left("a file is where its folder was");
      if (result == fs::OpenResult::kMissing && !fresh) return left("it is gone");
      return left("its folder could not be opened or made: " + fs::ErrnoText(error));
    }

    // The last question, when the new file is written beside: whether the path still leads to the folder that is open, and what a command does is what it was.
    bool moved = false;
    std::string changed;
    const auto still_there = [&](const std::string&) {
      Chain again(root_);
      fs::OpenResult result = fs::OpenResult::kFailed;
      for (const std::string& folder : folders) moved = moved || again.Down(folder, std::nullopt, &result) != 0;
      const std::optional<fs::Identity> here = place.last().Id(), there = again.last().Id();
      moved = moved || !here || !there || !(*here == *there);
      changed = Changed();
      return !moved && changed.empty();
    };

    fs::PublishRequest request;
    request.name = name;
    request.text = step.text;
    request.refuse_read_only = true;
    request.flush_to_drive = true;
    request.may_link = false;
    request.max_old_bytes = kMaxHistoryFileBytes;
    request.before_rename = still_there;

    if (fresh) {
      request.expect_absent = true;
      const fs::PublishResult put = fs::PublishFile(place.last(), request, *backups_);
      if (put.verdict != fs::PublishVerdict::kWritten) {
        place.Unmake();
        return left(moved ? "its folder was moved at the last moment" : !changed.empty() ? changed : put.verdict == fs::PublishVerdict::kRefused || put.verdict == fs::PublishVerdict::kChanged ? "something has its name now" : WhyNot(put));
      }
      done.what = UndoDone::What::kWritten;
      FlushPlace(place.made_any() ? place.Flush() : place.last().Flush(), &done);
      return done;
    }

    Copy copy(backups_, kUndoReplacedFolderName, step.path);
    if (const std::string why = copy.Make(now_ms_); !why.empty()) return left(why);
    request.expects = [&step](const std::string& bytes) { return Sha256Hex(bytes) == step.now.id; };
    request.back_up = true;
    request.backup_name = name;
    request.keep_withdrawn = true;
    const fs::PublishResult put = write ? fs::PublishFile(place.last(), request, copy.folder()) : fs::TakeFileAway(place.last(), request, copy.folder());
    if (put.verdict == fs::PublishVerdict::kWritten) {
      done.what = write ? UndoDone::What::kWritten : UndoDone::What::kRemoved;
      done.kept_as = copy.Shown(name);
      FlushPlace(place.last().Flush(), &done);
      copy.Prune(name, now_ms_);
      return done;
    }
    left(moved ? "its folder was moved at the last moment" : !changed.empty() ? changed : WhyNot(put));
    if (put.done_anyway) {
      done.what = write ? UndoDone::What::kWritten : UndoDone::What::kRemoved;
      done.sentence = done.path + (write ? " was put back" : " was removed") + ". What was there " + (put.verdict == fs::PublishVerdict::kChanged ? "was changed at the last moment, and " : "") + "is kept beside.";
    }
    if (!put.leftover.empty()) {
      // What is left over is a save of the person's; or our own new file. If that had the name for a moment, a program may have it open and save into it later. If it never had, it only
      // could not be removed, and says nothing that the history does not have.
      const fs::Existing what = fs::LookAtEntry(copy.folder(), put.leftover, step.text.size());
      if (!write || put.withdrawn || !what.readable || what.bytes != step.text) {
        done.set_aside = SetAside(*backups_, step.path, name, copy.folder(), put.leftover, copy.Shown(put.leftover), now_ms_);
        if (put.withdrawn) {
          done.sentence += " The older version had its place for a moment, and is kept beside.";
        } else if (!put.done_anyway) {
          done.sentence = done.path + " was saved twice at the last moment, and is left as it is. The other save is kept beside.";
        }
      }
      place.last().Flush();
    }
    copy.Drop();
    return done;
  }

  static void FlushPlace(int error, UndoDone* done) {
    if (error != 0) done->sentence = done->path + " is as it was then, and the disk could not say that it is on it: " + fs::ErrnoText(error) + ".";
  }

  const fs::Folder* root_;
  const fs::Folder* backups_;
  std::map<std::string, std::optional<HistoryVersion>, std::less<>> judged_by_;  // what the undo itself puts there counted in
  const int64_t now_ms_;
};

}  // namespace

fs::Folder OpenConfigBackups(const fs::Folder& root, std::string* why) {
  fs::OpenResult result = fs::OpenResult::kFailed;
  Chain chain(&root);
  int error = chain.Down(kUndoBackupsFolderName, kBackupFolderMode, &result);
  if (error == 0 && chain.made_any()) error = chain.Flush();
  fs::Folder folder;
  if (error == 0) folder = root.OpenChild(kUndoBackupsFolderName, &result, &error);
  if (folder.ok()) return folder;
  *why = result == fs::OpenResult::kLink        ? "config-backups is a link, which is not followed, so nothing can be kept there"
         : result == fs::OpenResult::kNotFolder ? "a file is where config-backups should be, so nothing can be kept there"
                                                : "config-backups could not be made or opened: " + fs::ErrnoText(error);
  return folder;
}

std::string MoveFolderToConfigBackups(const fs::Folder& root, const std::string& place, const fs::Folder& from, const std::string& name, const fs::Identity& seen, int64_t now_ms,
                                      std::string* kept) {
  std::string why;
  const fs::Folder backups = OpenConfigBackups(root, &why);
  if (!backups.ok()) return why;
  Copy copy(&backups, place.c_str(), name);
  if (why = copy.Make(now_ms); !why.empty()) return why;
  // Right before the rename, which moves whatever has the name.
  if (fs::EntryStat there; from.StatOfEntry(name, &there) != fs::PathKind::kFolder || !(fs::Identity{there.device, there.inode} == seen)) {
    copy.Drop();
    return "it changed while it was looked at";
  }
  if (const int error = from.MoveEntryTo(name, copy.folder(), name); error != 0) {
    copy.Drop();
    return error == EXDEV ? std::string("config-backups is on another disk") : "it could not be moved: " + fs::ErrnoText(error);
  }
  *kept = copy.Shown(name);
  // It is in the one place or in the other, whatever the disk has of it.
  copy.folder().Flush();
  from.Flush();
  return std::string();
}

std::vector<UndoDone> CarryOutUndo(const fs::Folder& root, const UndoPlan& plan, const fs::Folder& backups, UndoBy by, int64_t now_ms) {
  std::vector<UndoDone> all;
  std::string none;  // why nothing at all is done
  if (const std::optional<fs::Identity> here = root.Id(); !plan.identity || !here || !(*here == *plan.identity)) {
    none = "the config folder is not the one that was looked at";
  } else if (!backups.ok()) {
    none = "config-backups could not be opened";
  } else {
    fs::EntryStat there;
    const std::optional<fs::Identity> open = backups.Id();
    if (root.StatOfEntry(kUndoBackupsFolderName, &there) != fs::PathKind::kFolder || !open || !(*open == fs::Identity{there.device, there.inode})) {
      none = "config-backups is not the folder that was opened, so nothing can be kept there";
    }
  }
  Carrier carrier(&root, &backups, plan, now_ms);
  for (const UndoStep& step : plan.steps) {
    if (step.action != UndoAction::kLeave && none.empty()) none = carrier.Changed();
    UndoDone done;
    done.path = step.path;
    if (step.action == UndoAction::kLeave) {
      done.sentence = step.sentence;
    } else if (!none.empty()) {
      done.sentence = step.path + " is left as it is: " + none + ".";
    } else if (by == UndoBy::kCommandLine && step.runs == UndoRuns::kCode) {
      done.sentence = step.path + " is code, which is put back in Settings only. It is left as it is.";
    } else if (by == UndoBy::kCommandLine && step.action == UndoAction::kRemove) {
      done.sentence = step.path + " is left as it is. There was no such file then: delete it yourself.";
    } else {
      done = carrier.Do(step);
    }
    all.push_back(std::move(done));
  }
  return all;
}

}  // namespace crescent::config
