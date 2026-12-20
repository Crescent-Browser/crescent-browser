// Copyright 2026 Crescent Authors. MIT License.
// layout.toml and what a widget's program prints: see layout_map.h.
#include "native/core/config/layout_map.h"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

#include "native/core/config/command_registry.h"
#include "native/core/config/durations.h"
#include "native/core/config/internal.h"  // ValidUtf8
#include "native/core/config/jsonc.h"
#include "native/core/config/loader.h"  // OverlayEntries
#include "native/core/config/live_folders_map.h"  // kMaxLiveItemUrlBytes
#include "native/core/config/program_rules.h"
#include "native/core/config/provider_rows.h"  // IsPlainWebAddress
#include "native/core/config/templates.h"

namespace crescent::config {

namespace {

constexpr char kWidgetTable[] = "widget";

std::string Quoted(std::string_view text) { return "\"" + ShownText(text) + "\""; }

// ---- Problems ----

// One problem, before the cap. `id` is the key of the [widget.<id>] table it is about (empty: the file). `limit` is a problem that depends on the other widgets, which
// only the effective layout can tell (CombineLayoutFiles).
struct Problem {
  std::string id;
  bool limit = false;
  std::string text;
};

struct Read {
  LayoutResolved resolved;  // with no warnings yet
  std::vector<Problem> problems;
};

LayoutFileWarnings Said(std::vector<Problem> problems) {
  LayoutFileWarnings said;
  for (Problem& problem : problems) {
    if (said.warnings.size() < kMaxLayoutWarnings) {
      said.warnings.push_back(std::move(problem.text));
    } else {
      ++said.more_warnings;
    }
  }
  return said;
}

// ---- One table ----

bool ReadSlot(const Value& table, WidgetSlot* slot, std::string* problem) {
  const Value* value = table.Find("slot");
  if (value == nullptr) {
    *problem = "needs a slot: slot = \"sidebar.top\" or \"sidebar.bottom\"";
    return false;
  }
  for (const WidgetSlot candidate : {WidgetSlot::kSidebarTop, WidgetSlot::kSidebarBottom}) {
    if (value->IsString() && value->string_value() == WidgetSlotName(candidate)) {
      *slot = candidate;
      return true;
    }
  }
  *problem = "slot must be \"sidebar.top\" or \"sidebar.bottom\"";
  return false;
}

bool ReadInterval(const Value& value, int64_t* seconds, std::string* problem) {
  const std::optional<int64_t> parsed = value.IsString() ? ParseDuration(value.string_value()) : std::nullopt;
  if (!parsed) {
    *problem = "interval must be a length of time in quotes, such as \"30s\" or \"5m\" (s, m, h, d or w after a whole number)";
    return false;
  }
  if (*parsed < kMinWidgetIntervalSeconds || *parsed > kMaxWidgetIntervalSeconds) {
    *problem = "interval must be from 30s to 24h";
    return false;
  }
  *seconds = *parsed;
  return true;
}

// The ids `on_click` may name besides the registry's commands.
struct EntryIds {
  std::set<std::string, std::less<>> runs;
  std::set<std::string, std::less<>> waits;
};

bool IsAsciiDigit(char c) { return c >= '0' && c <= '9'; }
bool IsHexDigit(char c) { return IsAsciiDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

// The pieces of `text` between `separator`s; an empty text is one empty piece.
std::vector<std::string_view> Split(std::string_view text, char separator) {
  std::vector<std::string_view> pieces;
  while (true) {
    const size_t at = text.find(separator);
    pieces.push_back(text.substr(0, at));
    if (at == std::string_view::npos) return pieces;
    text.remove_prefix(at + 1);
  }
}

// Four numbers from 0 to 255 with dots between them, and no leading zero (which some readers take for octal).
bool IsDottedQuad(std::string_view text) {
  const std::vector<std::string_view> parts = Split(text, '.');
  if (parts.size() != 4) return false;
  for (const std::string_view part : parts) {
    if (part.empty() || part.size() > 3 || !std::ranges::all_of(part, IsAsciiDigit) || (part.size() > 1 && part.front() == '0')) return false;
    int number = 0;
    for (const char c : part) number = number * 10 + (c - '0');
    if (number > 255) return false;
  }
  return true;
}

// The groups of an IPv6 address on one side of "::" (or all of it), counted into `groups`: one to four hex digits each, and at the very end of the address a dotted
// quad, which stands for two.
bool CountIpv6Groups(std::string_view side, bool at_end, size_t* groups) {
  if (side.empty()) return true;
  const std::vector<std::string_view> parts = Split(side, ':');
  for (size_t i = 0; i < parts.size(); ++i) {
    if (at_end && i + 1 == parts.size() && parts[i].find('.') != std::string_view::npos) {
      if (!IsDottedQuad(parts[i])) return false;
      *groups += 2;
      continue;
    }
    if (parts[i].empty() || parts[i].size() > 4 || !std::ranges::all_of(parts[i], IsHexDigit)) return false;
    ++*groups;
  }
  return true;
}

// Eight groups, or fewer with one "::" that stands for the rest.
bool IsIpv6(std::string_view text) {
  size_t groups = 0;
  const size_t gap = text.find("::");
  if (gap == std::string_view::npos) return CountIpv6Groups(text, true, &groups) && groups == 8;
  return CountIpv6Groups(text.substr(0, gap), false, &groups) && CountIpv6Groups(text.substr(gap + 2), true, &groups) && groups < 8;
}

// One part of a host read as the URL standard reads a number of an IPv4 address: "0x" and hex digits, "0" and octal digits, or decimal digits. None for anything
// else. A number too large for an address is kept at one past the largest.
std::optional<uint64_t> Ipv4Number(std::string_view part) {
  uint64_t base = 10;
  if (part.starts_with("0x") || part.starts_with("0X")) {
    base = 16;
    part.remove_prefix(2);
  } else if (part.size() > 1 && part.front() == '0') {
    base = 8;
    part.remove_prefix(1);
  }
  uint64_t number = 0;
  for (const char c : part) {
    if (!IsHexDigit(c)) return std::nullopt;
    const uint64_t digit = IsAsciiDigit(c) ? static_cast<uint64_t>(c - '0') : static_cast<uint64_t>((c | 0x20) - 'a' + 10);
    if (digit >= base) return std::nullopt;
    number = std::min(number * base + digit, uint64_t{1} << 32);
  }
  return number;
}

// One to four numbers: each but the last is one byte, and the last fills the bytes that are left.
bool IsIpv4(const std::vector<uint64_t>& numbers) {
  if (numbers.size() > 4) return false;
  for (size_t i = 0; i + 1 < numbers.size(); ++i) {
    if (numbers[i] > 255) return false;
  }
  return numbers.back() < (uint64_t{1} << (8 * (5 - numbers.size())));
}

// A name in ASCII letters, digits, - and _ in parts with one dot between them, and a dot at the end if written. A name in another script is written in its xn--
// form: a browser would map what is written to something else first, and a character that looks like a / or a dot is one. A host that ends in a number (digits, or
// a hex number) is an IPv4 address to a browser and must be one.
bool IsStrictHostName(std::string_view host) {
  if (host.ends_with('.')) host.remove_suffix(1);
  const std::vector<std::string_view> parts = Split(host, '.');
  std::vector<uint64_t> numbers;
  for (const std::string_view part : parts) {
    if (part.empty()) return false;
    for (const char c : part) {
      if (!IsAsciiDigit(c) && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && c != '-' && c != '_') return false;
    }
    if (const std::optional<uint64_t> number = Ipv4Number(part)) numbers.push_back(*number);
  }
  if (!std::ranges::all_of(parts.back(), IsAsciiDigit) && !Ipv4Number(parts.back()).has_value()) return true;
  return numbers.size() == parts.size() && IsIpv4(numbers);
}

// What a widget asks of an address beyond IsPlainWebAddress, which `text` has passed: the site is a real one. A click opens it with nothing in between, so a site
// that no browser would take is refused here, where it can be said.
bool HasStrictHost(std::string_view text) {
  std::string_view authority = text.substr(text.find("//") + 2);
  authority = authority.substr(0, authority.find_first_of("/?#"));
  if (authority.starts_with('[')) return IsIpv6(authority.substr(1, authority.find(']') - 1));
  return IsStrictHostName(authority.substr(0, authority.find(':')));
}

// `on_click`. An address has a ":" and an id has none. `note` is something to say of an entry that is kept.
bool ReadOnClick(const Value& value, const EntryIds& ids, WidgetEntry* entry, std::string* note, std::string* problem) {
  if (!value.IsString()) {
    *problem = "on_click must be text in quotes: a web address, or the id of a command or of an entry of commands.jsonc";
    return false;
  }
  const std::string_view text = TrimTitleText(value.string_value());
  if (text.empty()) {
    *problem = "on_click is empty";
    return false;
  }
  if (text.find(':') != std::string_view::npos) {
    if (!IsPlainWebAddress(text, kMaxLiveItemUrlBytes)) {
      *problem = "on_click must be an http or https address with a host, a port up to 65535 if any, at most " + std::to_string(kMaxLiveItemUrlBytes) +
                 " bytes, and no space, user name or password";
      return false;
    }
    if (!HasStrictHost(text)) {
      *problem =
          "on_click's host must be a name in ASCII letters, digits, -, _ and . (another script is written in its xn-- form) that does not end in a number, "
          "an IPv4 address, or an IPv6 address in brackets";
      return false;
    }
    if (text.find_first_of("{}") != std::string_view::npos) {
      *problem = "on_click takes no placeholders; write a brace in an address as %7B or %7D";
      return false;
    }
    entry->click = WidgetClick::kAddress;
    entry->on_click = std::string(text);
    return true;
  }
  if (FindCommand(text) != nullptr || ids.runs.contains(text)) {
    entry->click = WidgetClick::kCommand;
    entry->on_click = std::string(text);
    return true;
  }
  if (ids.waits.contains(text)) {
    *note = "on_click names " + ShownText(text) + ", which is a provider; it runs only after its alias in the command bar, so a click does nothing";
    return true;
  }
  *problem = "on_click names " + Quoted(text) + ", which is not a command or an entry of commands.jsonc";
  return false;
}

// The table of one widget. False, with `problem` set, when it is ignored.
bool ReadWidget(const Value& table, const EntryIds& ids, const CommandContext* context, WidgetEntry* entry, std::vector<std::string>* notes, std::string* problem) {
  if (!ReadSlot(table, &entry->slot, problem)) return false;
  bool present = false;
  if (!ReadTitleKey(table, "title", kMaxWidgetTitleBytes, &entry->title, &present, problem)) return false;
  const Value* exec = table.Find("exec");
  if (exec == nullptr) {
    *problem = "needs exec, the program to run: exec = [\"scripts/open-prs\"]";
    return false;
  }
  // A program is handed its arguments as they are written, and none can hold a NUL. (ReadProgramList is a Live Folder's reader too, which is left as it is.)
  for (size_t i = 0; exec->IsArray() && i < exec->size(); ++i) {
    if (exec->item(i).IsString() && exec->item(i).string_value().find('\0') != std::string::npos) {
      *problem = "exec has a NUL character, which no program can be given";
      return false;
    }
  }
  ProgramListRead program = ReadProgramList(*exec, "exec", "scripts/open-prs", context);
  if (!program.ok) {
    *problem = program.problem;
    return false;
  }
  entry->argv = std::move(program.argv);
  entry->local_only = program.local_only;
  entry->inert = program.inert;
  entry->inert_code = std::move(program.inert_code);
  entry->status = std::move(program.status);
  if (!program.warn.empty()) notes->push_back(std::move(program.warn));
  if (const Value* interval = table.Find("interval"); interval != nullptr && !ReadInterval(*interval, &entry->interval_seconds, problem)) return false;
  if (const Value* click = table.Find("on_click")) {
    std::string note;
    if (!ReadOnClick(*click, ids, entry, &note, problem)) return false;
    if (!note.empty()) notes->push_back(std::move(note));
  }
  if (const Value* order = table.Find("order")) {
    if (!order->IsInteger()) {
      *problem = "order must be a whole number, without quotes";
      return false;
    }
    entry->order = order->integer_value();
  }
  return true;
}

// ---- The file ----

Read ReadLayout(const Value& merged, const EntryIds& ids, const CommandContext* context) {
  Read read;
  const auto about_file = [&](std::string text) { read.problems.push_back({std::string(), false, std::move(text)}); };
  if (!merged.IsTable()) return read;
  for (size_t k = 0; k < merged.size(); ++k) {
    if (merged.key(k) != kWidgetTable) about_file(ShownText(merged.key(k)) + ": " + kLayoutOnlyWidgets);
  }
  const Value* widgets = merged.Find(kWidgetTable);
  if (widgets == nullptr) return read;
  if (!widgets->IsTable()) {
    about_file("widget must be a table of widgets, such as [widget.prs]");
    return read;
  }
  std::vector<WidgetEntry>& kept = read.resolved.widgets;
  for (size_t i = 0; i < widgets->size(); ++i) {
    const std::string& id = widgets->key(i);
    const std::string where = "widget." + ShownText(id);
    const auto warn = [&](const std::string& text, bool limit) { read.problems.push_back({id, limit, where + ": " + text}); };
    const Value& table = widgets->item(i);
    if (!IsEntryId(id)) {
      warn("an id has a-z, 0-9, _ and - only, starts with a letter or a digit, and is at most " + std::to_string(kMaxEntryIdBytes) + " bytes", false);
      continue;
    }
    if (!table.IsTable()) {
      warn("must be a table, such as [widget." + id + "]", false);
      continue;
    }
    // An unknown key: the whole table is ignored (a misspelled "intervl" would otherwise lose the interval without a word).
    bool unknown_key = false;
    for (size_t k = 0; k < table.size() && !unknown_key; ++k) {
      const std::string& key = table.key(k);
      if (key == kReservedSecretsKey) {
        warn(kSecretsMessage, false);
        unknown_key = true;
      } else if (key != "slot" && key != "title" && key != "exec" && key != "interval" && key != "on_click" && key != "order" && key != "hidden") {
        warn("unknown key " + Quoted(key) + "; use " + kWidgetEntryKeys, false);
        unknown_key = true;
      }
    }
    if (unknown_key) continue;

    WidgetEntry entry;
    entry.id = id;
    if (const Value* hidden = table.Find("hidden")) {
      if (!hidden->IsBool()) {
        warn("hidden must be true or false, without quotes", false);
        continue;
      }
      entry.hidden = hidden->bool_value();
      // Nothing but `hidden = true`: no widget, and the one of this id is hidden.
      if (entry.hidden && table.size() == 1) {
        read.resolved.hides.push_back(id);
        continue;
      }
    }
    std::vector<std::string> notes;
    std::string problem;
    if (!ReadWidget(table, ids, context, &entry, &notes, &problem)) {
      warn(problem, false);
      continue;
    }
    // Said whether or not there is room for the widget: a file read alone (CombineLayoutFiles) cannot know what the other file leaves room for.
    for (const std::string& note : notes) warn(note, false);
    if (kept.size() >= kMaxWidgets) {
      warn("at most " + std::to_string(kMaxWidgets) + " widgets are used; this one is ignored", true);
      continue;
    }
    if (static_cast<size_t>(std::ranges::count(kept, entry.slot, &WidgetEntry::slot)) >= kMaxWidgetsPerSlot) {
      warn(std::string(WidgetSlotName(entry.slot)) + " takes at most " + std::to_string(kMaxWidgetsPerSlot) + " widgets; this one is ignored", true);
      continue;
    }
    kept.push_back(std::move(entry));
  }
  std::ranges::stable_sort(kept, {}, &WidgetEntry::order);
  return read;
}

EntryIds IdsOf(std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids) {
  EntryIds ids;
  ids.runs.insert(entry_ids.begin(), entry_ids.end());
  ids.waits.insert(inert_entry_ids.begin(), inert_entry_ids.end());
  return ids;
}

LayoutResolved Resolved(Read read) {
  LayoutFileWarnings said = Said(std::move(read.problems));
  read.resolved.warnings = std::move(said.warnings);
  read.resolved.more_warnings = said.more_warnings;
  return std::move(read.resolved);
}

}  // namespace

const char* WidgetSlotName(WidgetSlot slot) {
  switch (slot) {
    case WidgetSlot::kSidebarTop: return "sidebar.top";
    case WidgetSlot::kSidebarBottom: return "sidebar.bottom";
  }
  return "";
}

const WidgetEntry* LayoutResolved::Find(std::string_view id) const {
  for (const WidgetEntry& widget : widgets) {
    if (widget.id == id) return &widget;
  }
  return nullptr;
}

LayoutResolved ResolveLayout(const Value& merged, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids, const CommandContext* context) {
  return Resolved(ReadLayout(merged, IdsOf(entry_ids, inert_entry_ids), context));
}

CombinedLayout CombineLayoutFiles(const Value& shared, const Value& local, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids,
                                  const CommandContext* context) {
  const EntryIds ids = IdsOf(entry_ids, inert_entry_ids);
  Read effective = ReadLayout(OverlayEntries(shared, local, kWidgetTable).merged, ids, context);
  std::vector<Problem> shared_problems;
  std::vector<Problem> local_problems;
  // Each file says what is wrong with itself, read alone: the limits are left out, which only the two together can judge.
  const auto alone = [&](const Value& file, std::vector<Problem>* problems) {
    for (Problem& problem : ReadLayout(file, ids, context).problems) {
      if (!problem.limit) problems->push_back(std::move(problem));
    }
  };
  alone(shared, &shared_problems);
  alone(local, &local_problems);
  const Value* local_tables = local.IsTable() ? local.Find(kWidgetTable) : nullptr;
  for (const Problem& problem : effective.problems) {
    if (!problem.limit) continue;
    const bool in_local = local_tables != nullptr && local_tables->IsTable() && local_tables->Find(problem.id) != nullptr;
    (in_local ? local_problems : shared_problems).push_back(problem);
  }
  CombinedLayout combined;
  combined.shared = Said(std::move(shared_problems));
  combined.local = Said(std::move(local_problems));
  combined.resolved = Resolved(std::move(effective));
  for (WidgetEntry& widget : combined.resolved.widgets) {
    if (local_tables != nullptr && local_tables->IsTable() && local_tables->Find(widget.id) != nullptr) widget.file = kLocalLayoutFileName;
  }
  return combined;
}

std::vector<ProgramEntry> LayoutProgramEntries(const LayoutResolved& file) {
  std::vector<ProgramEntry> programs;
  for (const WidgetEntry& widget : file.widgets) {
    ProgramEntry program;
    program.kind = ScriptKindName(ScriptKind::kWidget);
    program.id = widget.id;
    program.file = widget.file;
    program.program = widget.argv.empty() ? std::string() : widget.argv.front();
    program.skipped = kWidgetsNotDrawnReason;
    programs.push_back(std::move(program));
  }
  return programs;
}

// ---- What a widget's program prints ----

namespace {

// The text without the spaces a title is trimmed of, where they are UTF-8 as they stand. TrimTitleText is for text already known to be UTF-8: given bytes that are not,
// it can read "\xC2 " as a no-break space and drop it, and what is left would pass.
std::string_view TrimPrinted(std::string_view text) {
  const auto is_space = [](std::string_view piece) { return internal::ValidUtf8(piece) && TrimTitleText(piece).empty(); };
  for (bool cut = true; cut;) {
    cut = false;
    for (size_t length = 1; length <= 3 && length <= text.size() && !cut; ++length) {  // no space is longer than 3 bytes
      if (is_space(text.substr(0, length))) {
        text.remove_prefix(length);
        cut = true;
      } else if (is_space(text.substr(text.size() - length))) {
        text.remove_suffix(length);
        cut = true;
      }
    }
  }
  return text;
}

// One text of the output, by the rules of a command's title: trimmed, at most `max_bytes`, UTF-8 with no control character. False (with `problem` set) when it is not.
// `what` is "text" or "tooltip". An empty text is left to the caller.
bool ReadShownText(std::string_view raw, std::string_view what, size_t max_bytes, std::string* out, std::string* problem) {
  const std::string_view text = TrimPrinted(raw);
  if (text.size() > max_bytes) {
    *problem = "printed a " + std::string(what) + " longer than " + std::to_string(max_bytes) + " bytes";
    return false;
  }
  if (!internal::ValidUtf8(text)) {
    *problem = "printed a " + std::string(what) + " that is not UTF-8";
    return false;
  }
  if (HasControlCharacter(text)) {
    *problem = "printed a " + std::string(what) + " with a control character";
    return false;
  }
  *out = std::string(text);
  return true;
}

bool IsClassWord(std::string_view word) {
  return !word.empty() && word.size() <= kMaxWidgetClassBytes &&
         std::ranges::all_of(word, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

WidgetClass ClassOf(std::string_view word) {
  if (word == "ok") return WidgetClass::kOk;
  if (word == "warning") return WidgetClass::kWarning;
  if (word == "critical") return WidgetClass::kCritical;
  if (word == "muted") return WidgetClass::kMuted;
  return WidgetClass::kNone;
}

// The JSON form: `json` starts with "{".
bool ReadJsonOutput(std::string_view json, WidgetOutput* output) {
  ParseOptions options;
  options.json_strict = true;
  const ParseResult parsed = ParseJsonc(json, options);
  if (!parsed.ok) {
    output->problem = "printed text that is not JSON (line " + std::to_string(parsed.error.line) + ", column " + std::to_string(parsed.error.column) + ": " +
                      ShownText(parsed.error.message) + ")";
    return false;
  }
  const Value* text = parsed.value.Find("text");
  if (text == nullptr) {
    output->problem = "printed JSON with no text";
    return false;
  }
  if (!text->IsString()) {
    output->problem = "printed a text that is not a string";
    return false;
  }
  if (!ReadShownText(text->string_value(), "text", kMaxWidgetTextBytes, &output->text, &output->problem)) return false;
  if (const Value* tooltip = parsed.value.Find("tooltip")) {
    if (!tooltip->IsString()) {
      output->problem = "printed a tooltip that is not a string";
      return false;
    }
    // Looked for before trimming, which would take one at an end away.
    if (tooltip->string_value().find_first_of("\n\r\v\f") != std::string::npos) {
      output->problem = "printed a tooltip with a line break";
      return false;
    }
    if (!ReadShownText(tooltip->string_value(), "tooltip", kMaxWidgetTooltipBytes, &output->tooltip, &output->problem)) return false;
  }
  if (const Value* mark = parsed.value.Find("class")) {
    if (!mark->IsString() || !IsClassWord(mark->string_value())) {
      output->problem = "printed a class that is not one word of a-z, 0-9 and - (at most " + std::to_string(kMaxWidgetClassBytes) + " bytes)";
      return false;
    }
    output->mark = ClassOf(mark->string_value());
  }
  return true;
}

}  // namespace

WidgetOutput ReadWidgetOutput(std::string_view output) {
  WidgetOutput read;
  std::string_view text = output.substr(0, kMaxWidgetOutputBytes);
  if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);  // a byte order mark, which some shells' tools write first
  text = TrimPrinted(text);
  bool ok = false;
  if (text.starts_with('{')) {
    ok = ReadJsonOutput(text, &read);
  } else {
    ok = ReadShownText(text.substr(0, text.find_first_of("\r\n")), "text", kMaxWidgetTextBytes, &read.text, &read.problem);
  }
  if (ok && read.text.empty()) {
    read.problem = text.empty() ? "printed nothing" : "printed an empty text";
    ok = false;
  }
  if (!ok) {
    // Nothing of an output that is refused is kept.
    WidgetOutput refused;
    refused.problem = std::move(read.problem);
    return refused;
  }
  read.ok = true;
  return read;
}

}  // namespace crescent::config
