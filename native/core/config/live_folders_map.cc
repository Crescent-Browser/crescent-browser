// Copyright 2026 Crescent Authors. MIT License.
// live-folders.toml and what a Live Folder's program prints: see live_folders_map.h.
#include "native/core/config/live_folders_map.h"

#include <algorithm>
#include <utility>

#include "native/core/config/durations.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/program_queue.h"
#include "native/core/config/program_rules.h"
#include "native/core/config/templates.h"

namespace crescent::config {

namespace {

// ---- Warnings ----

class Warnings {
 public:
  void Add(std::string line) {
    if (lines_.size() < kMaxLiveFoldersWarnings) {
      lines_.push_back(std::move(line));
    } else {
      ++more_;
    }
  }
  std::vector<std::string> lines_;
  size_t more_ = 0;
};

std::string Quoted(std::string_view text) { return "\"" + ShownText(text) + "\""; }

// ---- Small text helpers ----

bool IsBlank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

std::string_view TrimBlank(std::string_view text) {
  while (!text.empty() && IsBlank(text.front())) text.remove_prefix(1);
  while (!text.empty() && IsBlank(text.back())) text.remove_suffix(1);
  return text;
}

bool StartsWithNoCase(std::string_view text, std::string_view prefix) {
  if (text.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    char c = text[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    if (c != prefix[i]) return false;
  }
  return true;
}

// Cuts `text` to at most `max` bytes, never in the middle of a character (the text is valid UTF-8: the parser refuses anything else).
std::string CutUtf8(std::string text, size_t max) {
  if (text.size() <= max) return text;
  size_t keep = max;
  while (keep > 0 && (static_cast<unsigned char>(text[keep]) & 0xC0) == 0x80) --keep;
  text.resize(keep);
  return text;
}

// A title as the folder shows it: white space and ASCII controls are one space each run, the ends are trimmed, it is cut at kMaxLiveItemTitleBytes. A title with any other
// control character (a C1 control, a line or paragraph separator, a bidirectional control) is none: the site's name is shown instead.
std::string CleanTitle(std::string_view text) {
  std::string spaced;
  spaced.reserve(text.size());
  bool pending_space = false;
  for (const char c : text) {
    const unsigned char byte = static_cast<unsigned char>(c);
    if (byte < 0x20 || byte == 0x7F || c == ' ') {
      pending_space = !spaced.empty();
      continue;
    }
    if (pending_space) spaced.push_back(' ');
    pending_space = false;
    spaced.push_back(c);
  }
  if (HasControlCharacter(spaced)) return std::string();
  std::string cut = CutUtf8(std::move(spaced), kMaxLiveItemTitleBytes);
  while (!cut.empty() && cut.back() == ' ') cut.pop_back();
  return cut;
}

// ---- The entries ----

// What may follow argv[0]: plain text, no placeholder at all. (argv[0] takes a leading {path:name}, as FillArguments says.)
TemplateAllow LiveRunAllow() { return TemplateAllow(); }

// The scanner's sentence, with a name the person wrote shown as every warning shows it.
std::string TemplateSentence(const FilledArgs& filled) {
  switch (filled.kind) {
    case TemplateProblemKind::kNotAPlaceholder: return "{" + ShownText(filled.name) + "} is not a placeholder";
    case TemplateProblemKind::kNotHere: return "{" + ShownText(filled.name) + "} is not a placeholder here; the arguments of run are plain text";
    case TemplateProblemKind::kPlaceName: return "{" + ShownText(filled.name) + "} is not a place name";
    case TemplateProblemKind::kNone:
    case TemplateProblemKind::kHostBrace:
    case TemplateProblemKind::kStrayClose:
    case TemplateProblemKind::kUnclosed:
    case TemplateProblemKind::kSecret:
    case TemplateProblemKind::kPlaceAtStart: break;
  }
  return filled.problem;
}

// A text key: false (with `problem` set) when it is there and not a good text; true with `*present` false when it is not there.
bool ReadText(const Value& table, const char* key, size_t max_bytes, std::string* out, bool* present, std::string* problem) {
  *present = false;
  const Value* value = table.Find(key);
  if (value == nullptr) return true;
  if (!value->IsString()) {
    *problem = std::string(key) + " must be text in quotes";
    return false;
  }
  const std::string_view trimmed = TrimTitleText(value->string_value());
  if (trimmed.empty()) {
    *problem = std::string(key) + " is empty";
    return false;
  }
  if (trimmed.size() > max_bytes) {
    *problem = std::string(key) + " is longer than " + std::to_string(max_bytes) + " bytes";
    return false;
  }
  if (HasControlCharacter(trimmed)) {
    *problem = std::string(key) + " has a line break or another control character";
    return false;
  }
  *present = true;
  *out = std::string(trimmed);
  return true;
}

// `run`: a list of 1 to kMaxTemplateArgs arguments in quotes; the first is the program.
bool ReadRun(const Value& list, const CommandContext* context, LiveFolderEntry* entry, std::string* warn, std::string* problem) {
  if (!list.IsArray()) {
    *problem = "run must be a list of arguments in quotes, such as [\"scripts/prs-to-review\"]";
    return false;
  }
  if (list.size() == 0) {
    *problem = "run needs a program";
    return false;
  }
  std::vector<std::string> words;
  for (size_t i = 0; i < list.size(); ++i) {
    if (!list.item(i).IsString()) {
      *problem = "run must be a list of arguments in quotes";
      return false;
    }
    words.push_back(list.item(i).string_value());
  }
  // The program is trimmed once, here, and every check reads the bytes that are kept. An argument is kept as it was written.
  words[0] = std::string(TrimBlank(words[0]));
  const FilledArgs filled = FillArguments(words, TemplateValues(), LiveRunAllow());
  if (!filled.ok) {
    *problem = TemplateSentence(filled);
    return false;
  }
  const ProgramNameRead program = ReadProgramName(words[0], context);
  if (!program.ok) {
    *problem = program.problem;
    return false;
  }
  entry->local_only = program.local_only;
  entry->inert = program.inert;
  entry->inert_code = program.inert_code;
  entry->status = program.status;
  *warn = program.warn;
  entry->argv = std::move(words);
  return true;
}

// `every`: text such as "10m", from 5m to 24h.
bool ReadEvery(const Value& value, int64_t* seconds, std::string* problem) {
  if (!value.IsString()) {
    *problem = "every must be a length of time in quotes, such as \"10m\" or \"2h\"";
    return false;
  }
  const std::optional<int64_t> parsed = ParseDuration(value.string_value());
  if (!parsed) {
    *problem = "every must be a length of time in quotes, such as \"10m\" or \"2h\" (s, m, h, d or w after a whole number)";
    return false;
  }
  if (*parsed < kMinLiveEverySeconds || *parsed > kMaxLiveEverySeconds) {
    *problem = "every must be from 5m to 24h";
    return false;
  }
  *seconds = *parsed;
  return true;
}

// `max_items`: a whole number from 1 to 50.
bool ReadMaxItems(const Value& value, size_t* count, std::string* problem) {
  if (!value.IsInteger() || value.integer_value() < static_cast<int64_t>(kMinLiveItems) || value.integer_value() > static_cast<int64_t>(kMaxLiveItems)) {
    *problem = "max_items must be a whole number from " + std::to_string(kMinLiveItems) + " to " + std::to_string(kMaxLiveItems);
    return false;
  }
  *count = static_cast<size_t>(value.integer_value());
  return true;
}

}  // namespace

const LiveFolderEntry* LiveFoldersResolved::Find(std::string_view id) const {
  for (const LiveFolderEntry& entry : entries) {
    if (entry.id == id) return &entry;
  }
  return nullptr;
}

LiveFoldersResolved ResolveLiveFolders(const Value& merged, const CommandContext* context) {
  LiveFoldersResolved result;
  Warnings warnings;
  const auto finish = [&]() {
    result.warnings = std::move(warnings.lines_);
    result.more_warnings = warnings.more_;
    return std::move(result);
  };
  if (!merged.IsTable()) return finish();
  for (size_t k = 0; k < merged.size(); ++k) {
    if (merged.key(k) != "live") warnings.Add("unknown key " + Quoted(merged.key(k)) + "; live-folders.toml has [live.<id>] tables only");
  }
  const Value* live = merged.Find("live");
  if (live == nullptr) return finish();
  if (!live->IsTable()) {
    warnings.Add("live must be a table of folders, such as [live.review]");
    return finish();
  }
  for (size_t i = 0; i < live->size(); ++i) {
    const std::string& id = live->key(i);
    const std::string where = "live." + ShownText(id);
    const auto warn = [&](const std::string& text) { warnings.Add(where + ": " + text); };
    const Value& table = live->item(i);
    if (!IsEntryId(id)) {
      warn("an id has a-z, 0-9, _ and - only, starts with a letter or a digit, and is at most " + std::to_string(kMaxEntryIdBytes) + " bytes");
      continue;
    }
    if (!table.IsTable()) {
      warn("must be a table, such as [live." + id + "]");
      continue;
    }
    // An unknown key: the whole table is ignored (a misspelled "evry" would otherwise lose the interval without a word).
    bool unknown_key = false;
    for (size_t k = 0; k < table.size() && !unknown_key; ++k) {
      const std::string& key = table.key(k);
      if (key == kReservedSecretsKey) {
        warn(kSecretsMessage);
        unknown_key = true;
      } else if (key != "name" && key != "space" && key != "profile" && key != "run" && key != "every" && key != "max_items") {
        warn("unknown key " + Quoted(key) + "; use " + kLiveEntryKeys);
        unknown_key = true;
      }
    }
    if (unknown_key) continue;

    LiveFolderEntry entry;
    entry.id = id;
    std::string problem;
    bool present = false;
    if (!ReadText(table, "name", kMaxLiveFolderNameBytes, &entry.name, &present, &problem)) {
      warn(problem);
      continue;
    }
    if (!present) {
      warn("needs a name, the folder's name: name = \"Review\"");
      continue;
    }
    if (!ReadText(table, "space", kMaxLiveSpaceNameBytes, &entry.space, &present, &problem)) {
      warn(problem);
      continue;
    }
    if (!present) {
      warn("needs a space, the name of a Space: space = \"Work\"");
      continue;
    }
    if (!ReadText(table, "profile", kMaxLiveSpaceNameBytes, &entry.profile, &present, &problem)) {
      warn(problem);
      continue;
    }
    const Value* run = table.Find("run");
    if (run == nullptr) {
      warn("needs run, the program to run: run = [\"scripts/prs-to-review\"]");
      continue;
    }
    std::string place_warning;
    if (!ReadRun(*run, context, &entry, &place_warning, &problem)) {
      warn(problem);
      continue;
    }
    if (const Value* every = table.Find("every"); every != nullptr && !ReadEvery(*every, &entry.every_seconds, &problem)) {
      warn(problem);
      continue;
    }
    if (const Value* max_items = table.Find("max_items"); max_items != nullptr && !ReadMaxItems(*max_items, &entry.max_items, &problem)) {
      warn(problem);
      continue;
    }
    if (!place_warning.empty()) warn(place_warning);
    if (result.entries.size() >= kMaxLiveFolders) {
      warn("more than " + std::to_string(kMaxLiveFolders) + " live folders are read; this one is ignored");
      continue;
    }
    result.entries.push_back(std::move(entry));
  }
  return finish();
}

// ---- What a program prints ----

bool IsLiveItemUrl(std::string_view url, std::string* kept) {
  const std::string_view text = TrimBlank(url);
  if (text.empty() || text.size() > kMaxLiveItemUrlBytes) return false;
  for (const char c : text) {
    const unsigned char byte = static_cast<unsigned char>(c);
    if (byte <= 0x20 || byte == 0x7F) return false;
  }
  size_t scheme = 0;
  if (StartsWithNoCase(text, "https://")) {
    scheme = 8;
  } else if (StartsWithNoCase(text, "http://")) {
    scheme = 7;
  } else {
    return false;
  }
  const std::string_view after = text.substr(scheme);
  const std::string_view authority = after.substr(0, after.find_first_of("/?#"));
  if (authority.empty() || authority.find('@') != std::string_view::npos) return false;
  if (kept != nullptr) *kept = std::string(text);
  return true;
}

std::optional<std::vector<LiveItem>> ReadLiveItems(const Value& root, size_t max_items, size_t* skipped) {
  const Value* list = nullptr;
  if (root.IsArray()) {
    list = &root;
  } else if (root.IsTable()) {
    list = root.Find("items");
    if (list != nullptr && !list->IsArray()) list = nullptr;
  }
  if (list == nullptr) return std::nullopt;
  std::vector<LiveItem> items;
  std::set<std::string> seen;
  size_t bad = 0;
  for (size_t i = 0; i < list->size(); ++i) {
    const Value& item = list->item(i);
    if (!item.IsTable()) {
      ++bad;
      continue;
    }
    const Value* url = item.Find("url");
    LiveItem read;
    if (url == nullptr || !url->IsString() || !IsLiveItemUrl(url->string_value(), &read.url)) {
      ++bad;
      continue;
    }
    if (const Value* title = item.Find("title"); title != nullptr && title->IsString()) read.title = CleanTitle(title->string_value());
    if (items.size() >= max_items || !seen.insert(read.url).second) continue;
    items.push_back(std::move(read));
  }
  if (skipped != nullptr) *skipped = bad;
  return items;
}

LiveOutput ReadLiveOutput(std::string_view text, size_t max_items) {
  LiveOutput output;
  ParseOptions options;
  options.json_array_root = true;
  options.max_bytes = kMaxLiveOutputBytes;
  const ParseResult parsed = ParseJsonc(text, options);
  if (!parsed.ok) {
    output.problem = "printed text that is not JSON (line " + std::to_string(parsed.error.line) + ", column " + std::to_string(parsed.error.column) + ": " +
                     ShownText(parsed.error.message) + ")";
    return output;
  }
  std::optional<std::vector<LiveItem>> items = ReadLiveItems(parsed.value, max_items, &output.skipped);
  if (!items) {
    output.problem = "printed JSON that is not a list of items";
    return output;
  }
  output.ok = true;
  output.items = std::move(*items);
  return output;
}

// ---- Time ----

int64_t LiveRetrySeconds(int failures_before, int64_t every_seconds) {
  int64_t wait = every_seconds;
  if (failures_before >= 0 && failures_before < 3) wait = (5 * 60) << failures_before;
  return std::min(wait, every_seconds);
}

// ---- The failure mark ----

bool ShowsLiveFailureMark(bool ever_loaded, int failures_in_a_row) { return failures_in_a_row >= 3 || (failures_in_a_row >= 1 && !ever_loaded); }

std::string LiveFailureText(const LiveFailure& failure) {
  std::string text = failure.folder + ": ";
  if (failure.started) {
    if (!failure.program.empty()) text += failure.program + " ";
    text += failure.what;
    if (!failure.at.empty()) text += " at " + failure.at;
  } else {
    text += failure.what;
  }
  text += ".";
  if (!failure.updated.empty()) text += " Last updated " + failure.updated + ".";
  return text;
}

// ---- What an answer does to a folder ----

LivePlan PlanLiveAnswer(const std::vector<LiveStoredItem>& stored, const std::vector<LiveItem>& answer, const std::set<std::string>& own_urls,
                        const std::function<std::string(const std::string& url)>& identity_for, const std::set<std::string>& held) {
  LivePlan plan;
  std::map<std::string, const LiveStoredItem*> by_url;
  std::set<std::string> previous;
  for (const LiveStoredItem& item : stored) {
    previous.insert(item.identity);
    if (!item.url.empty()) by_url.emplace(item.url, &item);
  }
  std::set<std::string> current;
  std::set<std::string> urls;
  for (const LiveItem& item : answer) {
    if (!urls.insert(item.url).second) continue;
    const auto known = by_url.find(item.url);
    LiveStoredItem next;
    next.url = item.url;
    next.title = item.title;
    next.identity = known != by_url.end() ? known->second->identity : identity_for(item.url);
    // The person has a tab or pin of this identity elsewhere: the address is theirs, whether it was stored or not.
    if (held.contains(next.identity)) {
      plan.held.push_back(next.identity);
      // A stored one stays stored: a folder that has a new id would make another identity of the address, one that nobody holds, and add it again.
      if (known == by_url.end()) {
        ++plan.own;
      } else if (current.insert(next.identity).second) {
        plan.items.push_back(std::move(next));
      }
      continue;
    }
    // The person's own pin has this address already: the item is not added (a stored item is never taken away by it).
    if (known == by_url.end() && own_urls.contains(item.url)) {
      ++plan.own;
      continue;
    }
    if (!current.insert(next.identity).second) continue;
    if (!previous.contains(next.identity)) {
      plan.added.push_back(next);
    } else if (known != by_url.end() && known->second->title != next.title) {
      plan.retitled.push_back(next);
    }
    plan.items.push_back(std::move(next));
  }
  for (const LiveStoredItem& item : stored) {
    if (!current.contains(item.identity)) plan.removed.push_back(item.identity);
  }
  return plan;
}

// ---- When a folder runs ----

bool BeginLiveSchedule(LiveSchedule& schedule, bool force, int64_t now_ms, int64_t every_ms) {
  if (schedule.running) return false;
  if (!force && schedule.from_ms && now_ms - *schedule.from_ms < std::min(schedule.wait_ms.value_or(every_ms), every_ms)) return false;
  schedule.running = true;
  schedule.before_ms = schedule.from_ms;
  schedule.started_ms = now_ms;
  schedule.from_ms = now_ms;
  return true;
}

void EndLiveSchedule(LiveSchedule& schedule, bool ok, int64_t now_ms, int64_t every_ms) {
  schedule.running = false;
  schedule.from_ms = schedule.started_ms.value_or(now_ms);
  if (ok) {
    schedule.failures = 0;
    schedule.wait_ms.reset();
    return;
  }
  schedule.wait_ms = LiveRetrySeconds(schedule.failures, every_ms / 1000) * 1000;
  ++schedule.failures;
}

void AbandonLiveSchedule(LiveSchedule& schedule) {
  if (!schedule.running) return;
  schedule.running = false;
  schedule.from_ms = schedule.before_ms;
}

void MakeLiveScheduleDue(LiveSchedule& schedule) {
  schedule.from_ms.reset();
  schedule.before_ms.reset();
}

bool SetLiveScheduleInput(LiveSchedule& schedule, std::string input) {
  const bool changed = !schedule.input.empty() && schedule.input != input;
  schedule.input = std::move(input);
  if (changed) {
    MakeLiveScheduleDue(schedule);
    schedule.failures = 0;
  }
  return changed;
}

std::string LiveRunInput(const LiveFolderEntry& entry) {
  std::string input;
  const auto add = [&input](std::string_view part) {
    input += std::to_string(part.size());
    input += ':';
    input += part;
  };
  for (const std::string& argument : entry.argv) add(argument);
  input += '|';
  add(entry.space);
  add(entry.profile);
  add(std::to_string(entry.max_items));
  add(entry.inert ? "waits" : "");
  return input;
}

bool LiveRunWasNotMade(std::string_view skipped, bool cancelled) {
  return cancelled || skipped == "cancelled" || skipped == "the browser is quitting" || skipped == kProgramsSwitchMessage || skipped == kProgramsPlatformMessage ||
         skipped == kTooManyRefreshesMessage;
}

// ---- What the person closed ----

std::vector<std::string> LiveClosedAfter(std::vector<std::string> closed, const LivePlan& plan) {
  for (const std::string& identity : plan.held) {
    if (std::ranges::find(closed, identity) == closed.end()) closed.push_back(identity);
  }
  return KeepListedClosed(closed, plan.items);
}

std::vector<std::string> KeepListedClosed(const std::vector<std::string>& closed, const std::vector<LiveStoredItem>& listed) {
  std::set<std::string> identities;
  for (const LiveStoredItem& item : listed) identities.insert(item.identity);
  std::vector<std::string> kept;
  for (const std::string& identity : closed) {
    if (identities.contains(identity)) kept.push_back(identity);
  }
  return kept;
}

std::vector<LiveStoredItem> LiveItemsNotClosed(const std::vector<LiveStoredItem>& stored, const std::vector<std::string>& closed) {
  const std::set<std::string> gone(closed.begin(), closed.end());
  std::vector<LiveStoredItem> open;
  for (const LiveStoredItem& item : stored) {
    if (!gone.contains(item.identity)) open.push_back(item);
  }
  return open;
}

// ---- config-status.json ----

std::vector<ProgramEntry> LiveProgramEntries(const LiveFoldersResolved& file, const std::string& refusal, const std::map<std::string, std::string>& resolved) {
  std::vector<ProgramEntry> programs;
  for (const LiveFolderEntry& entry : file.entries) {
    ProgramEntry program;
    program.kind = ScriptKindName(ScriptKind::kLiveFolder);
    program.id = entry.id;
    program.file = kLiveFoldersFileName;
    program.program = entry.argv.empty() ? std::string() : entry.argv.front();
    program.skipped = entry.inert ? entry.status : refusal;
    const auto path = resolved.find(entry.id);
    if (path != resolved.end()) program.resolved = path->second;
    programs.push_back(std::move(program));
  }
  return programs;
}

}  // namespace crescent::config
