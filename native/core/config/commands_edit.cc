// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/commands_edit.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/config/command_registry.h"
#include "native/core/config/commands_map.h"
#include "native/core/config/internal.h"
#include "native/core/config/jsonc.h"

namespace crescent::config {
namespace {

using internal::JsoncContainer;
using internal::JsoncLayout;
using internal::JsoncPart;

constexpr size_t kNone = std::string_view::npos;
constexpr std::string_view kList = "commands";
// The file's object, its list and the entry are the first three levels.
constexpr int kEntryDepth = 3;

EditResult Refused(EditStatus status, EditReason reason, std::string message) {
  EditResult r;
  r.status = status;
  r.reason = reason;
  r.message = std::move(message);
  return r;
}

EditResult Unchanged(std::string_view text, EditReason reason = EditReason::kNone) {
  EditResult r;
  r.text = std::string(text);
  r.reason = reason;
  return r;
}

// ---- the text: a line ends at LF, CRLF or a lone CR, as the parser counts them ----

bool IsSpace(char c) { return c == ' ' || c == '\t'; }
bool IsEol(char c) { return c == '\n' || c == '\r'; }

size_t EolLength(std::string_view text, size_t pos) { return text.substr(pos, 2) == "\r\n" ? 2 : 1; }

bool HasEol(std::string_view text, size_t begin, size_t end) {
  const size_t at = text.substr(0, end).find_first_of("\r\n", begin);
  return at != kNone;
}

// What new lines end with: the file's first line end.
std::string DetectEol(std::string_view text) {
  const size_t at = text.find_first_of("\r\n");
  return at == kNone ? std::string("\n") : std::string(text.substr(at, EolLength(text, at)));
}

// One past the comment that starts at `pos` (a // comment ends before its line end), or `pos` when none does. The text has been parsed, so every comment is closed.
size_t SkipComment(std::string_view text, size_t pos) {
  const std::string_view mark = text.substr(pos, 2);
  if (mark == "//") return std::min(text.find_first_of("\r\n", pos), text.size());
  if (mark == "/*") return std::min(text.find("*/", pos + 2), text.size() - 2) + 2;
  return pos;
}

// The spaces at the start of the line that `pos` is in.
std::string IndentAt(std::string_view text, size_t pos) {
  size_t begin = pos;
  while (begin > 0 && !IsEol(text[begin - 1])) --begin;
  if (begin == 0 && text.substr(0, 3) == "\xEF\xBB\xBF") begin = 3;
  size_t end = begin;
  while (end < pos && IsSpace(text[end])) ++end;
  return std::string(text.substr(begin, end - begin));
}

std::string Deeper(const std::string& indent) { return indent + (indent.find('\t') != kNone ? "\t" : "  "); }

// From `pos` over spaces, one-line comments and the comma at `comma`, to what is next on the line.
size_t RestOfLine(std::string_view text, size_t pos, size_t comma) {
  for (;;) {
    if (pos >= text.size()) return pos;
    if (IsSpace(text[pos]) || pos == comma) {
      ++pos;
      continue;
    }
    const size_t end = SkipComment(text, pos);
    if (end == pos || HasEol(text, pos, end)) return pos;
    pos = end;
  }
}

// From `pos` back over spaces and the comma at `comma`, not past `floor`.
size_t BackOver(std::string_view text, size_t pos, size_t floor, size_t comma) {
  while (pos > floor && (IsSpace(text[pos - 1]) || pos - 1 == comma)) --pos;
  return pos;
}

struct Splice {
  size_t begin = 0;
  size_t end = 0;
  std::string with;
};

// The splices do not overlap; those at one place stay in the order given.
std::string Apply(std::string_view text, std::vector<Splice> splices) {
  std::stable_sort(splices.begin(), splices.end(), [](const Splice& a, const Splice& b) { return a.begin < b.begin; });
  std::string out;
  size_t at = 0;
  for (const Splice& splice : splices) {
    out.append(text.substr(at, splice.begin - at));
    out.append(splice.with);
    at = splice.end;
  }
  out.append(text.substr(at));
  return out;
}

// ---- taking an item out ----

// Where the comment lines directly above the line that starts at `line` begin; `line` when there are none, or when nothing but the list's bracket stands above them (they
// may be about the whole list). `floor` is the end of the item before, or just behind the bracket; only blanks, comments and one comma are between. A line that holds the
// comma is not a comment line.
size_t CommentsAbove(std::string_view text, size_t floor, size_t line, bool first) {
  struct Range {
    size_t begin, end;
  };
  std::vector<Range> comments;
  for (size_t pos = floor; pos < line;) {
    const size_t end = SkipComment(text, pos);
    if (end > pos) comments.push_back({pos, end});
    pos = std::max(end, pos + 1);
  }
  size_t top = line;   // the start of the highest line that belongs
  size_t next = line;  // what the comment looked at has to touch: that line, or a comment behind it on its own line
  for (size_t k = comments.size(); k > 0; --k) {
    const Range& comment = comments[k - 1];
    size_t at = comment.end;
    while (at < next && IsSpace(text[at])) ++at;
    if (at < next && next == top && IsEol(text[at])) at += EolLength(text, at);
    if (at != next) break;  // a blank line, or something else, is between
    const size_t start = BackOver(text, comment.begin, floor, kNone);
    if (start > floor && IsEol(text[start - 1])) top = next = start;
    else next = comment.begin;
  }
  if (top == line || !first) return top;
  size_t above = top - 1;  // the line end before the block
  if (above > floor && text[above] == '\n' && text[above - 1] == '\r') --above;
  above = BackOver(text, above, floor, kNone);
  return above > floor && IsEol(text[above - 1]) ? top : line;
}

std::string TakeOut(std::string_view text, const JsoncContainer& list, size_t index) {
  const JsoncPart& part = list.parts[index];
  const JsoncPart* before = index > 0 ? &list.parts[index - 1] : nullptr;
  const size_t floor = before ? before->end : list.open + 1;
  // One comma goes too: the one behind the item on its last line, else the one before it, else the one behind it wherever it is.
  const bool near = part.comma != kNone && !HasEol(text, part.end, part.comma);
  const size_t comma = near || !before ? part.comma : before->comma;

  size_t begin = BackOver(text, part.begin, floor, comma);
  size_t end = RestOfLine(text, part.end, comma);
  if (begin > floor && IsEol(text[begin - 1]) && IsEol(text[end])) {
    // Nothing else is on its lines.
    begin = CommentsAbove(text, floor, begin, !before);
    end += EolLength(text, end);
  } else {
    // Something else is: only the item goes, with the spaces that parted it from what is next, or from what was before it at the end of a line.
    size_t next = part.end;
    while (IsSpace(text[next]) || next == comma) ++next;
    const bool from_before = before && comma == before->comma;
    if (!from_before && !IsEol(text[next])) begin = part.begin;
    end = from_before && !IsEol(text[next]) ? part.end : next;
  }
  std::vector<Splice> splices = {{begin, end, std::string()}};
  if (comma != kNone && (comma < begin || comma >= end)) splices.push_back({comma, comma + 1, std::string()});
  return Apply(text, std::move(splices));
}

// ---- putting one in ----

// Puts an item behind the last one, or several. `write` gives the text for the indentation of the line it starts on, and with what there has to be between two items behind their
// comma.
template <typename Write>
std::string PutLast(std::string_view text, const JsoncContainer& list, const std::string& eol, const Write& write) {
  if (list.parts.empty()) {
    const size_t line = BackOver(text, list.close, list.open + 1, kNone);
    if (line > list.open + 1 && IsEol(text[line - 1])) {
      const std::string indent = Deeper(std::string(text.substr(line, list.close - line)));
      return Apply(text, {{line, line, indent + write(indent, eol + indent) + eol}});
    }
    const std::string outer = IndentAt(text, list.close);
    const std::string indent = Deeper(outer);
    return Apply(text, {{list.close, list.close, eol + indent + write(indent, eol + indent) + eol + outer}});
  }
  const JsoncPart& last = list.parts.back();
  const size_t floor = list.parts.size() > 1 ? list.parts[list.parts.size() - 2].end : list.open + 1;
  const std::string indent = IndentAt(text, last.begin);
  const size_t line = BackOver(text, last.begin, floor, kNone);
  const bool ends_with_comma = last.comma != kNone;
  // Behind the comments that start on the last one's line: they are about it. `next` is what follows them.
  size_t behind = ends_with_comma ? last.comma + 1 : last.end;
  size_t next = behind;
  bool line_comment = false;
  for (;;) {
    while (next < text.size() && IsSpace(text[next])) ++next;
    const size_t end = SkipComment(text, next);
    if (end == next) break;
    line_comment = text[next + 1] == '/';
    behind = next = end;
  }
  std::vector<Splice> splices;
  if (!ends_with_comma) splices.push_back({last.end, last.end, ","});
  const std::string tail = ends_with_comma ? "," : "";
  if (IsEol(text[next]) && (line_comment || (line > floor && IsEol(text[line - 1])))) {
    splices.push_back({next, next, eol + indent + write(indent, eol + indent) + tail});
  } else {
    splices.push_back({behind, behind, " " + write(indent, " ") + tail});
  }
  return Apply(text, std::move(splices));
}

// ---- the value ----

void WriteString(std::string_view text, std::string* out) {
  static constexpr std::string_view kHex = "0123456789abcdef";
  out->push_back('"');
  for (const char byte : text) {
    const unsigned char c = static_cast<unsigned char>(byte);
    switch (c) {
      case '"': *out += "\\\""; break;
      case '\\': *out += "\\\\"; break;
      case '\b': *out += "\\b"; break;
      case '\f': *out += "\\f"; break;
      case '\n': *out += "\\n"; break;
      case '\r': *out += "\\r"; break;
      case '\t': *out += "\\t"; break;
      default:
        if (c < 0x20 || c == 0x7F) {
          *out += "\\u00";
          out->push_back(kHex[c >> 4]);
          out->push_back(kHex[c & 15]);
        } else {
          out->push_back(byte);
        }
    }
  }
  out->push_back('"');
}

// The value as JSON on one line. False, with the reason, for one that JSON does not hold, that is nested too deep, or that no field of an entry takes (a fraction, a
// date, null).
bool WriteJson(const Value& value, int depth, std::string* out, EditReason* reason, std::string* why) {
  const auto fail = [&](EditReason which, const char* message) {
    *reason = which;
    *why = message;
    return false;
  };
  if (value.IsNull()) return fail(EditReason::kBadValue, "null is not a value of an entry");
  switch (value.type()) {
    case Type::kString:
      if (!internal::ValidUtf8(value.string_value())) return fail(EditReason::kBadValue, "a text is not valid UTF-8");
      WriteString(value.string_value(), out);
      return true;
    case Type::kInteger: *out += std::to_string(value.integer_value()); return true;
    case Type::kBool: *out += value.bool_value() ? "true" : "false"; return true;
    case Type::kFloat: return fail(EditReason::kBadValue, "a number with a fraction is not a value of an entry");
    case Type::kDateTime: return fail(EditReason::kBadValue, "a date is not a value of an entry");
    case Type::kArray:
    case Type::kTable: break;
  }
  if (depth > ParseOptions().max_depth) return fail(EditReason::kTooDeep, "a value is nested too deep");
  const bool table = value.IsTable();
  if (value.size() == 0) {
    *out += table ? "{}" : "[]";
    return true;
  }
  *out += table ? "{ " : "[";
  for (size_t i = 0; i < value.size(); ++i) {
    if (i > 0) *out += ", ";
    if (table) {
      if (!internal::ValidUtf8(value.key(i))) return fail(EditReason::kBadValue, "a key is not valid UTF-8");
      WriteString(value.key(i), out);
      *out += ": ";
    }
    if (!WriteJson(value.item(i), depth + 1, out, reason, why)) return false;
  }
  *out += table ? " }" : "]";
  return true;
}

const std::string* IdOf(const Value& entry) {
  const Value* id = entry.IsTable() ? entry.Find("id") : nullptr;
  return id && id->IsString() ? &id->string_value() : nullptr;
}

// The ids that the entry's steps name, each once.
std::set<std::string> StepIds(const Value& entry) {
  std::set<std::string> ids;
  const Value* steps = entry.Find("steps");
  if (!steps || !steps->IsArray() || steps->size() > kMaxCommandSteps) return ids;  // the reader refuses a longer list
  for (size_t i = 0; i < steps->size(); ++i) {
    const Value* command = steps->item(i).IsTable() ? steps->item(i).Find("command") : &steps->item(i);
    if (command && command->IsString()) ids.insert(std::string(TrimTitleText(command->string_value())));
  }
  return ids;
}

struct ReadBack {
  CommandsResolved resolved;
  std::string problem;  // what the reader says against the entry itself: not a note, and not the line about the limit
};

// Reads the entry at `index` of `list` as the reader of the person's file does. `shipped` are entries of the file Crescent ships.
ReadBack ReadEntry(Value shipped, Value list, size_t index) {
  const size_t at = shipped.size() + index;
  Value defaults = Value::MakeTable(), file = Value::MakeTable();
  defaults.Set(kList, std::move(shipped));
  file.Set(kList, std::move(list));
  const CommandsOverlay overlay = OverlayCommandsChecked(defaults, file);
  ReadBack read;
  read.resolved = ResolveCommands(overlay.merged, SiteNormalizer(), &overlay.origins);
  for (const CommandDiagnostic& diagnostic : read.resolved.diagnostics) {
    if (diagnostic.at != at || diagnostic.kind == CommandDiagnosticKind::kNote || diagnostic.kind == CommandDiagnosticKind::kLimit) continue;
    if (read.problem.empty()) read.problem = diagnostic.text;
  }
  return read;
}

// What the reader says against the entry beside the entries of the file that its steps name. For one that is not there an entry stands in that a step may run: it may come
// later. One of Crescent's own ("crescent.") is not known here and always stood in for.
std::string ReaderProblem(const Value& entry, const Value& list) {
  Value shipped = Value::MakeArray(), mine = Value::MakeArray();
  mine.Append(entry);
  const std::string* own = IdOf(entry);
  for (const std::string& id : StepIds(entry)) {
    const bool crescents = id.starts_with("crescent.");
    if ((own && id == *own) || (!crescents && !id.starts_with("user."))) continue;
    bool there = false;
    for (size_t i = 0; !crescents && i < list.size(); ++i) {
      const std::string* other = IdOf(list.item(i));
      if (!other || *other != id) continue;
      mine.Append(list.item(i));
      there = true;
    }
    if (there) continue;
    Value stand_in = Value::MakeTable();
    stand_in.Set("id", Value::MakeString(id));
    stand_in.Set("title", Value::MakeString("x"));
    stand_in.Set("url", Value::MakeString("https://example.com/"));
    (crescents ? shipped : mine).Append(std::move(stand_in));
  }
  return ReadEntry(std::move(shipped), std::move(mine), 0).problem;
}

// Whether the reader uses the entry at `index` of the whole new list, or leaves it out only because an entry that a step names is not there.
bool IsUsed(const Value& entry, const Value& list, size_t index) {
  const ReadBack read = ReadEntry(Value::MakeArray(), list, index);
  const std::string* own = IdOf(entry);
  for (const CommandEntry& used : read.resolved.entries) {
    if (used.id == *own) return true;
  }
  if (read.problem.empty()) return false;  // past the limit, where nothing is said about it
  std::set<std::string> missing = StepIds(entry);
  for (size_t i = 0; i < list.size(); ++i) {
    if (const std::string* id = IdOf(list.item(i))) missing.erase(*id);
  }
  return std::any_of(missing.begin(), missing.end(), [](const std::string& id) { return FindCommand(id) == nullptr; });
}

// ---- the file ----

struct File {
  Value root;
  JsoncLayout layout;
  const Value* list = nullptr;  // null: there is none
  size_t found = kNone;         // the place of the entry in the list
  std::optional<EditResult> refusal;
};

// Reads the file and finds the entry.
void Read(std::string_view text, std::string_view id, File* file) {
  file->layout.list_key = kList;
  ParseResult parsed = internal::ParseJsoncWithLayout(text, ParseOptions(), &file->layout);
  if (!parsed.ok) {
    file->refusal = Refused(EditStatus::kParseError, internal::ReasonOf(parsed.error), "the text is not valid JSON with comments: " + parsed.error.message);
    file->refusal->parse_error = parsed.error;
    return;
  }
  file->root = std::move(parsed.value);
  file->list = file->root.Find(kList);
  if (file->layout.has_list_key && file->layout.list_null == kNone && (!file->list || !file->list->IsArray())) {
    file->refusal = Refused(EditStatus::kUnsupported, EditReason::kNotAList, "\"commands\" is not a list");
    return;
  }
  for (size_t i = 0; file->list && i < file->list->size(); ++i) {
    const std::string* other = IdOf(file->list->item(i));
    if (!other || *other != id) continue;
    if (file->found != kNone) {
      file->refusal = Refused(EditStatus::kUnsupported, EditReason::kTwice, "two entries have this id");
      return;
    }
    file->found = i;
  }
}

EditResult Finish(const Value& root, Value list, std::string new_text) {
  const ParseResult again = ParseJsonc(new_text);
  if (!again.ok && again.error.kind != ErrorKind::kSyntax) {
    return Refused(EditStatus::kUnsupported, internal::ReasonOf(again.error), "the edited file would pass a limit: " + again.error.message);
  }
  if (!again.ok) return Refused(EditStatus::kSelfCheckFailed, EditReason::kSelfCheck, "the edited text does not parse: " + again.error.message);
  Value expected = root;
  expected.Set(kList, std::move(list));
  if (!Equivalent(expected, again.value)) return Refused(EditStatus::kSelfCheckFailed, EditReason::kSelfCheck, "the edited text does not hold the requested list");
  EditResult r;
  r.changed = true;
  r.text = std::move(new_text);
  return r;
}

// The text with the entries behind the last one, and with the list, or the object around it, when there was none. A null in its place is none: the reader says so too.
std::string PutIn(std::string_view text, const File& file, const std::vector<std::string>& objects) {
  const std::string eol = DetectEol(text);
  const auto write_entries = [&](const std::string&, const std::string& between) {
    std::string out;
    for (const std::string& object : objects) out += (out.empty() ? std::string() : "," + between) + object;
    return out;
  };
  if (file.list) return PutLast(text, file.layout.list, eol, write_entries);
  const auto list_at = [&](const std::string& indent) {
    const std::string line = eol + Deeper(indent);
    return "[" + line + write_entries(std::string(), line) + eol + indent + "]";
  };
  if (const size_t null = file.layout.list_null; null != kNone) return Apply(text, {{null, null + std::string_view("null").size(), list_at(IndentAt(text, null))}});
  const auto write_list = [&](const std::string& indent, const std::string&) { return "\"commands\": " + list_at(indent); };
  if (file.layout.root.open != kNone) return PutLast(text, file.layout.root, eol, write_list);
  // An empty file, or only comments.
  std::string made(text);
  const bool open = text.size() > (text.substr(0, 3) == "\xEF\xBB\xBF" ? 3u : 0u) && !IsEol(text.back());
  if (open) made += eol;
  made += "{" + eol + "  " + write_list("  ", std::string()) + eol + "}";
  if (!open) made += eol;
  return made;
}

}  // namespace

EditResult SetCommandEntry(std::string_view text, const Value& entry) {
  std::string object, why;
  EditReason reason = EditReason::kNone;
  if (!WriteJson(entry, kEntryDepth, &object, &reason, &why)) return Refused(EditStatus::kInvalidArgument, reason, why);
  // Alone first, whatever the file holds.
  if (std::string problem = ReaderProblem(entry, Value::MakeArray()); !problem.empty()) return Refused(EditStatus::kInvalidArgument, EditReason::kBadValue, std::move(problem));
  const std::string* id = IdOf(entry);
  if (!id) return Refused(EditStatus::kInvalidArgument, EditReason::kBadValue, "the entry has no id");

  File file;
  Read(text, *id, &file);
  if (file.refusal) return std::move(*file.refusal);
  Value list = file.list ? *file.list : Value::MakeArray();
  if (file.found != kNone && Equivalent(list.item(file.found), entry)) return Unchanged(text);
  if (std::string problem = ReaderProblem(entry, list); !problem.empty()) return Refused(EditStatus::kUnsupported, EditReason::kBadValue, std::move(problem));
  const size_t place = file.found != kNone ? file.found : list.size();
  if (place == list.size()) list.Append(entry);
  else list.item(place) = entry;
  if (!IsUsed(entry, list, place)) {
    return Refused(EditStatus::kUnsupported, EditReason::kTooMany, "it, or an entry its steps name, is past the " + std::to_string(kMaxCommandEntries) + " entries that are read");
  }
  if (file.found != kNone) {
    const JsoncPart& part = file.layout.list.parts[file.found];
    return Finish(file.root, std::move(list), Apply(text, {{part.begin, part.end, std::move(object)}}));
  }

  return Finish(file.root, std::move(list), PutIn(text, file, {std::move(object)}));
}

EditResult AddCommandEntries(std::string_view text, const std::vector<Value>& entries) {
  std::vector<std::string> objects;
  std::set<std::string> ids;
  for (const Value& entry : entries) {
    std::string object, why;
    EditReason reason = EditReason::kNone;
    if (!WriteJson(entry, kEntryDepth, &object, &reason, &why)) return Refused(EditStatus::kInvalidArgument, reason, why);
    const std::string* id = IdOf(entry);
    if (!id) return Refused(EditStatus::kInvalidArgument, EditReason::kBadValue, "an entry has no id");
    if (!ids.insert(*id).second) return Refused(EditStatus::kInvalidArgument, EditReason::kTwice, "two entries have this id");
    objects.push_back(std::move(object));
  }
  if (entries.empty()) return Unchanged(text);
  File file;
  Read(text, *ids.begin(), &file);
  if (file.refusal) return std::move(*file.refusal);
  Value list = file.list ? *file.list : Value::MakeArray();
  for (size_t i = 0; i < list.size(); ++i) {
    if (const std::string* id = IdOf(list.item(i)); id && ids.contains(*id)) return Refused(EditStatus::kUnsupported, EditReason::kNameTaken, "an entry with this id is there already");
  }
  const size_t first = list.size();
  for (const Value& entry : entries) list.Append(entry);
  // The first of them that the reader does not use, with its words.
  Value whole = Value::MakeTable();
  whole.Set(kList, list);
  const CommandsOverlay overlay = OverlayCommandsChecked(Value::MakeTable(), whole);
  const CommandsResolved resolved = ResolveCommands(overlay.merged, SiteNormalizer(), &overlay.origins);
  for (const CommandEntry& used : resolved.entries) ids.erase(used.id);
  if (!ids.empty()) {
    for (const CommandDiagnostic& diagnostic : resolved.diagnostics) {
      if (diagnostic.at < first || diagnostic.kind == CommandDiagnosticKind::kNote || diagnostic.kind == CommandDiagnosticKind::kLimit) continue;
      return Refused(EditStatus::kUnsupported, EditReason::kBadValue, diagnostic.text);
    }
    return Refused(EditStatus::kUnsupported, EditReason::kTooMany, "it, or an entry its steps name, is past the " + std::to_string(kMaxCommandEntries) + " entries that are read");
  }
  return Finish(file.root, std::move(list), PutIn(text, file, objects));
}

EditResult RemoveCommandEntry(std::string_view text, std::string_view id) {
  File file;
  Read(text, id, &file);
  if (file.refusal) return std::move(*file.refusal);
  if (file.found == kNone) return Unchanged(text, EditReason::kNotThere);
  Value list = Value::MakeArray();
  for (size_t i = 0; i < file.list->size(); ++i) {
    if (i != file.found) list.Append(file.list->item(i));
  }
  return Finish(file.root, std::move(list), TakeOut(text, file.layout.list, file.found));
}

}  // namespace crescent::config
