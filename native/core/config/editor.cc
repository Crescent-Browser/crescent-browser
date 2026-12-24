// Copyright 2026 Crescent Authors. MIT License.
// The comment-preserving editor: text in, text out. It never rewrites what it was not asked to change: an existing value is replaced by its byte span, a new key
// is added as one line at the end of its section, a removed key takes only its own line(s). RemoveTable and SetTable, at the end, do the same for one whole [table].
// Every result is parsed again and compared with what was asked for.
#include <algorithm>
#include <map>
#include <set>
#include <utility>

#include "native/core/config/internal.h"
#include "native/core/config/toml.h"

namespace crescent::config {
namespace {

using internal::HeaderInfo;
using internal::KeyValInfo;
using internal::Layout;

EditResult Failure(EditStatus status, std::string message) {
  EditResult r;
  r.status = status;
  r.message = std::move(message);
  return r;
}

EditResult Unchanged(std::string_view text) {
  EditResult r;
  r.status = EditStatus::kOk;
  r.changed = false;
  r.text = std::string(text);
  return r;
}

bool HasPrefix(const Path& path, const Path& prefix) {
  if (prefix.size() > path.size()) return false;
  return std::equal(prefix.begin(), prefix.end(), path.begin());
}

size_t BomLength(std::string_view text) {
  return text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF ? 3 : 0;
}

std::string DetectEol(std::string_view text) {
  const size_t n = text.find('\n');
  if (n != std::string_view::npos && n > 0 && text[n - 1] == '\r') return "\r\n";
  return "\n";
}

std::string IndentOf(std::string_view text, size_t line_begin) {
  size_t i = line_begin;
  while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
  return std::string(text.substr(line_begin, i - line_begin));
}

bool BlankLine(std::string_view line) {
  for (char c : line) if (c != ' ' && c != '\t' && c != '\r') return false;
  return true;
}

// Is the text empty, or does its last line hold nothing?
bool EndsWithBlankLine(std::string_view text) {
  if (text.size() <= BomLength(text)) return true;
  if (text.back() != '\n') return false;
  std::string_view body = text.substr(0, text.size() - 1);
  const size_t prev = body.rfind('\n');
  const std::string_view last = prev == std::string_view::npos ? body.substr(BomLength(text)) : body.substr(prev + 1);
  return BlankLine(last);
}

std::string Replace(std::string_view text, size_t begin, size_t end, std::string_view with) {
  std::string out;
  out.reserve(text.size() + with.size());
  out.append(text.substr(0, begin));
  out.append(with);
  out.append(text.substr(end));
  return out;
}

// ---- the value tree, for the plan and for the check ----

bool TreeSet(Value* node, const Path& path, size_t i, const Value& v) {
  if (!node->IsTable()) return false;
  if (i + 1 == path.size()) { node->Set(path[i], v); return true; }
  Value* child = node->Find(path[i]);
  if (!child) { node->Set(path[i], Value::MakeTable()); child = node->Find(path[i]); }
  return TreeSet(child, path, i + 1, v);
}

bool TreeRemove(Value* node, const Path& path, size_t i) {
  if (!node->IsTable()) return false;
  if (i + 1 == path.size()) return node->Erase(path[i]);
  Value* child = node->Find(path[i]);
  return child && TreeRemove(child, path, i + 1);
}

// The same tree without empty tables (below tables, not inside arrays): removing the last key of a dotted chain makes its tables vanish from a parse.
Value Pruned(const Value& v) {
  Value out = Value::MakeTable();
  for (size_t i = 0; i < v.size(); ++i) {
    const Value& child = v.item(i);
    if (child.IsTable()) {
      Value p = Pruned(child);
      if (p.size() == 0) continue;
      out.Set(v.key(i), std::move(p));
    } else {
      out.Set(v.key(i), child);
    }
  }
  return out;
}

// ---- planning ----

struct Site {
  const Value* exact = nullptr;  // the value at the path, when there is one
  bool blocked = false;          // an array or a non-table is in the way
  bool through_array = false;
  size_t existing = 0;           // how many leading parts of the path exist as tables
};

Site Walk(const Value& root, const Path& path) {
  Site site;
  const Value* cur = &root;
  for (size_t j = 0; j < path.size(); ++j) {
    const Value* child = cur->Find(path[j]);
    if (!child) { site.existing = j; return site; }
    if (j + 1 == path.size()) { site.exact = child; site.existing = j; return site; }
    if (child->IsArray()) { site.blocked = true; site.through_array = true; return site; }
    if (!child->IsTable()) { site.blocked = true; return site; }
    cur = child;
    site.existing = j + 1;
  }
  return site;
}

// A key line's absolute path is its section's path followed by its own key parts. Lookups compare each section header with the target once (HeaderPrefixes),
// then only the key's own parts per line, so the cost stays linear in the size of the file however long a header is.
size_t SectionSize(const Layout& layout, const KeyValInfo& kv) {
  return kv.header < 0 ? 0 : layout.headers[static_cast<size_t>(kv.header)].path.size();
}
size_t FullSize(const Layout& layout, const KeyValInfo& kv) { return SectionSize(layout, kv) + kv.key.size(); }
Path FullPath(const Layout& layout, const KeyValInfo& kv) {
  Path p = kv.header < 0 ? Path() : layout.headers[static_cast<size_t>(kv.header)].path;
  p.insert(p.end(), kv.key.begin(), kv.key.end());
  return p;
}
// For each header, whether its path is a prefix of `path`.
std::vector<bool> HeaderPrefixes(const Layout& layout, const Path& path) {
  std::vector<bool> out(layout.headers.size());
  for (size_t h = 0; h < layout.headers.size(); ++h) {
    const Path& hp = layout.headers[h].path;
    out[h] = hp.size() <= path.size() && HasPrefix(path, hp);
  }
  return out;
}
// Whether the first n parts of kv's absolute path are path[0, n). `heads` comes from HeaderPrefixes(layout, path).
bool KeyPathPrefix(const Layout& layout, const std::vector<bool>& heads, const KeyValInfo& kv, const Path& path, size_t n) {
  const size_t s = SectionSize(layout, kv);
  if (n < s || n > s + kv.key.size() || n > path.size()) return false;
  if (kv.header >= 0 && !heads[static_cast<size_t>(kv.header)]) return false;
  for (size_t i = s; i < n; ++i) if (kv.key[i - s] != path[i]) return false;
  return true;
}

const KeyValInfo* FindKeyVal(const Layout& layout, const Path& path) {
  const std::vector<bool> heads = HeaderPrefixes(layout, path);
  for (const KeyValInfo& kv : layout.keyvals) {
    if (FullSize(layout, kv) == path.size() && KeyPathPrefix(layout, heads, kv, path, path.size())) return &kv;
  }
  return nullptr;
}

// The key/value line whose value is an inline table that contains `path`.
const KeyValInfo* FindInlineParent(const Layout& layout, const Path& path) {
  const std::vector<bool> heads = HeaderPrefixes(layout, path);
  for (const KeyValInfo& kv : layout.keyvals) {
    const size_t n = FullSize(layout, kv);
    if (kv.inline_table && n < path.size() && KeyPathPrefix(layout, heads, kv, path, n)) return &kv;
  }
  return nullptr;
}

std::string KeyText(const Path& path, size_t from) {
  std::string s;
  for (size_t i = from; i < path.size(); ++i) {
    if (i > from) s.push_back('.');
    s += FormatKey(path[i]);
  }
  return s;
}

// Text after inserting one line at `pos` (the start of a line, or the end of the text).
std::string InsertLine(std::string_view text, size_t pos, const std::string& indent, const std::string& line, const std::string& eol, bool blank_after) {
  std::string add;
  if (pos == text.size() && pos > BomLength(text) && text[pos - 1] != '\n') add += eol;
  add += indent + line + eol;
  if (blank_after) add += eol;
  return Replace(text, pos, pos, add);
}

std::string AppendSection(std::string_view text, const Path& table, const std::string& line, const std::string& eol) {
  std::string add;
  if (text.size() > BomLength(text) && text.back() != '\n') add += eol;
  if (!EndsWithBlankLine(std::string(text) + add)) add += eol;
  add += "[" + KeyText(table, 0) + "]" + eol + line + eol;
  return Replace(text, text.size(), text.size(), add);
}

// Where a new root-level key goes when the root has no keys yet: above the first section, and above the comments written directly over its header.
size_t RootInsertPosition(std::string_view text, const Layout& layout) {
  size_t pos = layout.headers.front().begin;
  const size_t floor = BomLength(text);
  while (pos > floor) {
    const size_t prev_end = pos - 1;  // the newline that ends the previous line
    size_t start = floor;
    if (prev_end > floor) {
      const size_t before = text.rfind('\n', prev_end - 1);
      if (before != std::string_view::npos && before + 1 > floor) start = before + 1;
    }
    size_t i = start;
    while (i < prev_end && (text[i] == ' ' || text[i] == '\t')) ++i;
    if (i < prev_end && text[i] == '#') pos = start;
    else break;
  }
  return pos;
}

EditResult Verify(const Value& expected_tree, std::string new_text, bool prune, bool changed) {
  ParseResult again = Parse(new_text);
  if (!again.ok) return Failure(EditStatus::kSelfCheckFailed, "the edited text does not parse: " + again.error.message);
  const bool same = prune ? Equivalent(Pruned(expected_tree), Pruned(again.value)) : Equivalent(expected_tree, again.value);
  if (!same) return Failure(EditStatus::kSelfCheckFailed, "the edited text does not hold the requested document");
  EditResult r;
  r.status = EditStatus::kOk;
  r.changed = changed;
  r.text = std::move(new_text);
  return r;
}

bool ValidPath(const Path& path, std::string* why) {
  if (path.empty()) { *why = "the path is empty"; return false; }
  for (const std::string& part : path) {
    if (!internal::ValidUtf8(part)) { *why = "a key is not valid UTF-8"; return false; }
  }
  return true;
}

EditResult RewriteInline(std::string_view text, const ParseResult& parsed, const KeyValInfo& parent, const Path& parent_path, const Path& path,
                          const Value* set_value) {
  const Value* current = parsed.value.Get(parent_path);
  if (!current || !current->IsTable()) return Failure(EditStatus::kUnsupported, "the inline table could not be read back");
  Value rewritten = *current;
  const Path rest(path.begin() + static_cast<std::ptrdiff_t>(parent_path.size()), path.end());
  if (set_value) {
    if (!TreeSet(&rewritten, rest, 0, *set_value)) return Failure(EditStatus::kUnsupported, "a key inside the inline table is not a table, so it cannot be extended");
  } else if (!TreeRemove(&rewritten, rest, 0)) {
    return Unchanged(text);
  }
  std::string literal, why;
  if (!Serialize(rewritten, &literal, &why)) return Failure(EditStatus::kInvalidArgument, why);
  Value expected = parsed.value;
  if (set_value) TreeSet(&expected, path, 0, *set_value);
  else TreeRemove(&expected, path, 0);
  EditResult result = Verify(expected, Replace(text, parent.value_begin, parent.value_end, literal), !set_value, true);
  result.rewrote_table = true;
  return result;
}

// Keys that are not there yet, each on a line of its own, one below the other. `site` is where the first of them would be.
struct NewKey {
  std::string name;
  std::string literal;
};
EditResult AddNewKeys(std::string_view text, const Layout& layout, const Site& site, const Path& table, const std::vector<NewKey>& keys, const Value& expected) {
  const std::string eol = DetectEol(text);
  // The first line is given its indentation by InsertLine.
  const auto lines = [&](const std::string& before_key, const std::string& indent) {
    std::string out;
    for (const NewKey& key : keys) out += (out.empty() ? std::string() : eol + indent) + before_key + FormatKey(key.name) + " = " + key.literal;
    return out;
  };

  if (table.empty()) {
    const KeyValInfo* last = nullptr;
    for (const KeyValInfo& kv : layout.keyvals) if (kv.header == -1) last = &kv;
    if (last) {
      const std::string indent = IndentOf(text, last->line_begin);
      return Verify(expected, InsertLine(text, last->line_end, indent, lines("", indent), eol, false), false, true);
    }
    if (!layout.headers.empty()) {
      const size_t pos = RootInsertPosition(text, layout);
      const bool next_blank = pos < text.size() && BlankLine(text.substr(pos, std::min(text.find('\n', pos), text.size()) - pos));
      return Verify(expected, InsertLine(text, pos, "", lines("", ""), eol, !next_blank), false, true);
    }
    std::string base(text);
    if (text.size() > BomLength(text) && text.back() != '\n') base += eol;
    if (!EndsWithBlankLine(base)) base += eol;
    return Verify(expected, base + lines("", "") + eol, false, true);
  }

  if (site.existing == table.size()) {
    // The table exists. As its own [section]?
    int header_index = -1;
    for (size_t h = 0; h < layout.headers.size(); ++h) {
      const HeaderInfo& info = layout.headers[h];
      if (info.path == table && !info.array_of_tables && !info.in_array) header_index = static_cast<int>(h);
    }
    if (header_index >= 0) {
      size_t pos = layout.headers[static_cast<size_t>(header_index)].end;
      std::string indent;
      for (const KeyValInfo& kv : layout.keyvals) {
        if (kv.header == header_index) { pos = kv.line_end; indent = IndentOf(text, kv.line_begin); }
      }
      return Verify(expected, InsertLine(text, pos, indent, lines("", indent), eol, false), false, true);
    }
    // Or by dotted keys in an enclosing section?
    const KeyValInfo* last = nullptr;
    size_t base = 0;
    const std::vector<bool> heads = HeaderPrefixes(layout, table);
    for (const KeyValInfo& kv : layout.keyvals) {
      const size_t s = SectionSize(layout, kv);
      if (s < table.size() && FullSize(layout, kv) > table.size() && KeyPathPrefix(layout, heads, kv, table, table.size())) {
        last = &kv;
        base = s;
      }
    }
    if (last) {
      const std::string indent = IndentOf(text, last->line_begin);
      return Verify(expected, InsertLine(text, last->line_end, indent, lines(KeyText(table, base) + ".", indent), eol, false), false, true);
    }
  }
  // A section that is not there yet (or only implied by a deeper one): add it at the end.
  return Verify(expected, AppendSection(text, table, lines("", ""), eol), false, true);
}

}  // namespace

EditResult SetValue(std::string_view text, const Path& path, const Value& value) {
  std::string why;
  if (!ValidPath(path, &why)) return Failure(EditStatus::kInvalidArgument, why);
  std::string literal;
  if (!Serialize(value, &literal, &why)) return Failure(EditStatus::kInvalidArgument, why);

  Layout layout;
  ParseResult parsed = internal::ParseWithLayout(text, ParseOptions(), &layout);
  if (!parsed.ok) {
    EditResult r = Failure(EditStatus::kParseError, "the text is not valid TOML: " + parsed.error.message);
    r.parse_error = parsed.error;
    return r;
  }
  const Site site = Walk(parsed.value, path);
  if (site.through_array) return Failure(EditStatus::kUnsupported, "unsupported edit: the key is inside an array, which the editor does not change");
  if (site.blocked) return Failure(EditStatus::kUnsupported, "unsupported edit: a part of the path is a value, not a table");

  Value expected = parsed.value;
  if (!TreeSet(&expected, path, 0, value)) return Failure(EditStatus::kUnsupported, "unsupported edit: the path conflicts with the document");

  // 1. The key is there as a plain key/value line: replace its value.
  if (const KeyValInfo* kv = FindKeyVal(layout, path)) {
    if (site.exact && Equivalent(*site.exact, value)) return Unchanged(text);
    return Verify(expected, Replace(text, kv->value_begin, kv->value_end, literal), false, true);
  }
  // 2. The key is inside an inline table: rewrite that table.
  if (const KeyValInfo* parent = FindInlineParent(layout, path)) {
    if (site.exact && Equivalent(*site.exact, value)) return Unchanged(text);
    return RewriteInline(text, parsed, *parent, FullPath(layout, *parent), path, &value);
  }
  if (site.exact) {
    return Failure(EditStatus::kUnsupported,
                   "unsupported edit: that name is a table (written as a [section], an array of tables or dotted keys), not a value");
  }

  // 3. A new key.
  return AddNewKeys(text, layout, site, Path(path.begin(), path.end() - 1), {{path.back(), literal}}, expected);
}

EditResult AddValues(std::string_view text, const Path& table, const std::vector<std::pair<std::string, Value>>& values) {
  if (values.empty()) return Unchanged(text);
  std::string why;
  std::vector<NewKey> keys;
  for (const auto& [name, value] : values) {
    std::string literal;
    if (!internal::ValidUtf8(name)) return Failure(EditStatus::kInvalidArgument, "a key is not valid UTF-8");
    if (!Serialize(value, &literal, &why)) return Failure(EditStatus::kInvalidArgument, why);
    keys.push_back({name, std::move(literal)});
  }
  if (!table.empty() && !ValidPath(table, &why)) return Failure(EditStatus::kInvalidArgument, why);
  Layout layout;
  const ParseResult parsed = internal::ParseWithLayout(text, ParseOptions(), &layout);
  if (!parsed.ok) {
    EditResult r = Failure(EditStatus::kParseError, "the text is not valid TOML: " + parsed.error.message);
    r.parse_error = parsed.error;
    return r;
  }
  Path path = table;
  path.push_back(values.front().first);
  const Site site = Walk(parsed.value, path);
  if (site.blocked) return Failure(EditStatus::kUnsupported, "unsupported edit: a part of the path is a value, not a table");
  if (FindInlineParent(layout, path)) {
    EditResult r = Failure(EditStatus::kUnsupported, "unsupported edit: the table is written on one line, as name = { ... }");
    r.reason = EditReason::kInlineTable;
    return r;
  }
  Value expected = parsed.value;
  for (const auto& [name, value] : values) {
    path.back() = name;
    if (Walk(expected, path).exact) {
      EditResult r = Failure(EditStatus::kUnsupported, "unsupported edit: a key is there already");
      r.reason = EditReason::kNameTaken;
      return r;
    }
    if (!TreeSet(&expected, path, 0, value)) return Failure(EditStatus::kUnsupported, "unsupported edit: the path conflicts with the document");
  }
  return AddNewKeys(text, layout, site, table, keys, expected);
}

EditResult RemoveValue(std::string_view text, const Path& path, bool keep_comment) {
  std::string why;
  if (!ValidPath(path, &why)) return Failure(EditStatus::kInvalidArgument, why);
  Layout layout;
  ParseResult parsed = internal::ParseWithLayout(text, ParseOptions(), &layout);
  if (!parsed.ok) {
    EditResult r = Failure(EditStatus::kParseError, "the text is not valid TOML: " + parsed.error.message);
    r.parse_error = parsed.error;
    return r;
  }
  const Site site = Walk(parsed.value, path);
  if (site.through_array) return Failure(EditStatus::kUnsupported, "unsupported edit: the key is inside an array, which the editor does not change");
  if (site.blocked || !site.exact) return Unchanged(text);

  Value expected = parsed.value;
  TreeRemove(&expected, path, 0);
  if (const KeyValInfo* kv = FindKeyVal(layout, path)) {
    std::string left;  // what stays of the line: nothing, or its comment
    if (keep_comment) {
      const std::string_view after = text.substr(kv->value_end, kv->line_end - kv->value_end);
      if (const size_t hash = after.find('#'); hash != std::string_view::npos) left = IndentOf(text, kv->line_begin) + std::string(after.substr(hash));
    }
    return Verify(expected, Replace(text, kv->line_begin, kv->line_end, left), true, true);
  }
  if (const KeyValInfo* parent = FindInlineParent(layout, path)) return RewriteInline(text, parsed, *parent, FullPath(layout, *parent), path, nullptr);
  return Failure(EditStatus::kUnsupported, "unsupported edit: that name is a table (written as a [section], an array of tables or dotted keys), not a key and value");
}

EditResult RenameValue(std::string_view text, const Path& from, const Path& to) {
  std::string why;
  if (!ValidPath(from, &why) || !ValidPath(to, &why)) return Failure(EditStatus::kInvalidArgument, why);
  Layout layout;
  ParseResult parsed = internal::ParseWithLayout(text, ParseOptions(), &layout);
  if (!parsed.ok) {
    EditResult r = Failure(EditStatus::kParseError, "the text is not valid TOML: " + parsed.error.message);
    r.parse_error = parsed.error;
    return r;
  }
  const Site site = Walk(parsed.value, from);
  if (site.through_array) return Failure(EditStatus::kUnsupported, "unsupported edit: the key is inside an array, which the editor does not change");
  if (from == to || site.blocked || !site.exact) return Unchanged(text);
  const Site target = Walk(parsed.value, to);
  if (target.blocked) return Failure(EditStatus::kUnsupported, "unsupported edit: a part of the new name is not a table");
  if (target.exact) return Failure(EditStatus::kUnsupported, "unsupported edit: the new name is already used");

  const Value value = *site.exact;
  Value expected = parsed.value;
  TreeRemove(&expected, from, 0);
  if (!TreeSet(&expected, to, 0, value)) return Failure(EditStatus::kUnsupported, "unsupported edit: the path conflicts with the document");

  std::string comment;  // what follows the value on its line, when the line moves to another table
  if (const KeyValInfo* kv = FindKeyVal(layout, from)) {
    const Path section = kv->header < 0 ? Path() : layout.headers[static_cast<size_t>(kv->header)].path;
    if (to.size() > section.size() && HasPrefix(to, section)) {
      // The new name belongs to the same section: only the key's own bytes change, so its line stays where it is with its comment.
      const size_t begin = kv->line_begin + IndentOf(text, kv->line_begin).size();
      size_t end = text.rfind('=', kv->value_begin - 1);
      while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
      EditResult renamed = Verify(expected, Replace(text, begin, end, KeyText(to, section.size())), true, true);
      if (renamed.status == EditStatus::kOk) return renamed;
    }
    comment = std::string(text.substr(kv->value_end, kv->line_end - kv->value_end));
    while (!comment.empty() && (comment.back() == '\n' || comment.back() == '\r')) comment.pop_back();
  } else if (!FindInlineParent(layout, from)) {
    return Failure(EditStatus::kUnsupported, "unsupported edit: that name is a table (written as a [section], an array of tables or dotted keys), not a key and value");
  }
  EditResult removed = RemoveValue(text, from);
  if (removed.status != EditStatus::kOk) return removed;
  EditResult set = SetValue(removed.text, to, value);
  if (set.status != EditStatus::kOk || comment.find('#') == std::string::npos) return set;
  Layout moved;
  if (!internal::ParseWithLayout(set.text, ParseOptions(), &moved).ok) return set;
  const KeyValInfo* line = FindKeyVal(moved, to);
  // Moved into an inline table, which has one line: the comment goes after the table, in front of any comment already there.
  if (!line) line = FindInlineParent(moved, to);
  return line ? Verify(expected, Replace(set.text, line->value_end, line->value_end, comment), true, true) : set;
}

EditReason internal::ReasonOf(const Error& error) {
  switch (error.kind) {
    case ErrorKind::kSyntax: break;
    case ErrorKind::kTooLarge: return EditReason::kTooLarge;
    case ErrorKind::kTooMany: return EditReason::kTooMany;
    case ErrorKind::kTooDeep: return EditReason::kTooDeep;
  }
  return EditReason::kDoesNotParse;
}

// ---- one whole table ----

namespace {

EditResult Refused(EditReason reason, std::string message, EditStatus status = EditStatus::kUnsupported) {
  EditResult r = Failure(status, std::move(message));
  r.reason = reason;
  return r;
}

EditResult DoesNotParse(const Error& error) {
  EditResult r = Refused(internal::ReasonOf(error), "the text is not valid TOML: " + error.message, EditStatus::kParseError);
  r.parse_error = error;
  return r;
}

// Bytes to take out and what to put there. The edits of one list are in the order of the text and do not overlap.
struct Splice {
  size_t begin = 0;
  size_t end = 0;
  std::string with;
};

std::string Apply(std::string_view text, const std::vector<Splice>& splices) {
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

bool TooDeep(size_t levels) { return levels > static_cast<size_t>(ParseOptions().max_depth); }

// The path of an entry, as both edits take it. True: `refusal` says what is wrong with it.
bool BadPath(const Path& path, EditResult* refusal) {
  std::string why;
  if (!ValidPath(path, &why)) *refusal = Refused(EditReason::kBadPath, why, EditStatus::kInvalidArgument);
  else if (TooDeep(path.size())) *refusal = Refused(EditReason::kTooDeep, "the path has too many parts", EditStatus::kInvalidArgument);
  else return false;
  return true;
}

// Whether TOML can hold the value, `depth` levels down as the parser counts them. Null is JSON's: Serialize would write it as an empty table.
bool CheckValue(const Value& value, size_t depth, EditReason* reason, std::string* why) {
  if (TooDeep(depth)) {
    *reason = EditReason::kTooDeep;
    *why = "a value is nested too deep";
    return false;
  }
  *reason = EditReason::kBadValue;
  if (value.IsNull()) {
    *why = "TOML has no null";
    return false;
  }
  if (!value.IsArray() && !value.IsTable()) return true;  // Serialize checks the rest
  for (size_t i = 0; i < value.size(); ++i) {
    if (!CheckValue(value.item(i), depth + 1, reason, why)) return false;
  }
  return true;
}

// Where the entry is in the file, and what may not be edited about it.
struct Entry {
  const Value* value = nullptr;  // null: it is not there
  int header = -1;               // its own [header]; -1: none
  std::vector<const KeyValInfo*> lines;  // the key lines under that header
  EditReason reason = EditReason::kNone;  // not kNone: written in a way that is not edited
  std::string message;
  bool in_the_way = false;  // not there, and `reason` keeps a [header] from being added for it
};

Entry FindEntry(const Value& root, const Layout& layout, const Path& path, TablesInside inside) {
  Entry entry;
  const auto refuse = [&](EditReason reason, const char* message) {
    entry.reason = reason;
    entry.message = message;
    return entry;
  };
  const Site site = Walk(root, path);
  if (site.through_array) return refuse(EditReason::kArrayOfTables, "the table is inside a list or an array of tables, which the editor does not change");
  if (site.blocked) {
    entry.in_the_way = true;
    return refuse(EditReason::kNameTaken, "a name on the way to the table is a value, not a table");
  }
  entry.value = site.exact;
  if (!site.exact) {
    if (FindInlineParent(layout, path)) {
      entry.in_the_way = true;
      return refuse(EditReason::kInlineTable, "the table around it is written as { ... }, which cannot be extended");
    }
    return entry;
  }
  if (site.exact->IsArray()) {
    if (FindKeyVal(layout, path)) return refuse(EditReason::kNameTaken, "that name is a list, not a table");
    return refuse(EditReason::kArrayOfTables, "that name is an array of tables, which the editor does not change");
  }
  if (!site.exact->IsTable()) return refuse(EditReason::kNameTaken, "that name is a value, not a table");

  // Headers below it, and its own.
  bool deeper = false, array_field = false;
  for (size_t h = 0; h < layout.headers.size(); ++h) {
    const HeaderInfo& info = layout.headers[h];
    if (!HasPrefix(info.path, path)) continue;
    if (info.path.size() == path.size()) {
      entry.header = static_cast<int>(h);
      continue;
    }
    deeper = true;
    const Value* child = site.exact->Find(info.path[path.size()]);
    if (child && child->IsArray()) array_field = true;
  }
  if (entry.header < 0) {
    if (FindKeyVal(layout, path) || FindInlineParent(layout, path)) return refuse(EditReason::kInlineTable, "the table is written as { ... }");
    const std::vector<bool> heads = HeaderPrefixes(layout, path);
    for (const KeyValInfo& kv : layout.keyvals) {
      if (SectionSize(layout, kv) < path.size() && FullSize(layout, kv) > path.size() && KeyPathPrefix(layout, heads, kv, path, path.size())) {
        return refuse(EditReason::kDottedKeys, "the table is written with dotted keys");
      }
    }
  }
  if (array_field) return refuse(EditReason::kArrayOfTables, "a part of the table is an array of tables, which the editor does not change");
  if (deeper && inside == TablesInside::kFields) return refuse(EditReason::kSeveralPlaces, "a part of the table has a header of its own");
  if (entry.header < 0) return refuse(EditReason::kImplied, "only tables inside it are written, not the table itself");
  for (const KeyValInfo& kv : layout.keyvals) {
    if (kv.header == entry.header) entry.lines.push_back(&kv);
  }
  return entry;
}

// The value at `path` in a copy of the document; the path is there.
Value* Reach(Value* root, const Path& path, size_t parts) {
  Value* node = root;
  for (size_t i = 0; i < parts && node; ++i) node = node->Find(path[i]);
  return node;
}

// Whether the tables that stay, below the first level, come in the same order. A table stands where the file first names it, so taking out that place moves it, with
// everything in it, behind others; entries of equal `order` run in the file's order. Only the tables on the way to the entry, and the entry itself where tables inside it
// stay, can move: the rest is the same text as before.
bool SameOrder(const Value& before, const Value& after, const Path& path) {
  const Value* a = before.Find(path[0]);
  const Value* b = after.Find(path[0]);
  for (size_t level = 1; level < path.size() && a && b && a->IsTable() && b->IsTable(); ++level) {
    const bool stays = a->Find(path[level]) && b->Find(path[level]);
    const auto tables = [&](const Value& table) {
      std::vector<std::string_view> names;
      for (size_t i = 0; i < table.size(); ++i) {
        if (table.item(i).IsTable() && (stays || table.key(i) != path[level])) names.push_back(table.key(i));
      }
      return names;
    };
    if (tables(*a) != tables(*b)) return false;
    a = a->Find(path[level]);
    b = b->Find(path[level]);
  }
  return true;
}

EditResult TooLarge() { return Refused(EditReason::kTooLarge, "the file would be larger than " + std::to_string(ParseOptions().max_bytes) + " bytes"); }

EditResult Finish(const Value& before, const Value& expected, const Path& path, std::string new_text) {
  if (new_text.size() > ParseOptions().max_bytes) return TooLarge();
  const ParseResult again = Parse(new_text);
  if (!again.ok && again.error.kind != ErrorKind::kSyntax) return Refused(internal::ReasonOf(again.error), "the edited file would pass a limit: " + again.error.message);
  if (!again.ok) return Refused(EditReason::kSelfCheck, "the edited text does not parse: " + again.error.message, EditStatus::kSelfCheckFailed);
  if (!Equivalent(expected, again.value)) return Refused(EditReason::kSelfCheck, "the edited text does not hold the requested document", EditStatus::kSelfCheckFailed);
  if (!SameOrder(before, again.value, path)) return Refused(EditReason::kOrder, "the edit would change the order of the tables that stay");
  EditResult r;
  r.changed = true;
  r.text = std::move(new_text);
  return r;
}

// Where the comment lines directly above a header start, or the header's own line when there are none or they stay. `floor` is where the key or header before it ends (or
// the text begins): only blank and comment lines are between. Lines that nothing stands above, at the start of the file, may be about the whole file: they stay.
size_t CommentsAbove(std::string_view text, size_t floor, size_t header) {
  size_t start = header;
  while (start > floor) {
    const size_t before = start - 1 > floor ? text.rfind('\n', start - 2) : std::string_view::npos;
    const size_t line = before == std::string_view::npos || before + 1 < floor ? floor : before + 1;
    const size_t mark = text.find_first_not_of(" \t", line);
    if (mark >= start || text[mark] != '#') break;
    start = line;
  }
  return start == BomLength(text) ? header : start;
}

}  // namespace

EditResult RemoveTable(std::string_view text, const Path& path, TablesInside inside) {
  if (EditResult refusal; BadPath(path, &refusal)) return refusal;
  Layout layout;
  const ParseResult parsed = internal::ParseWithLayout(text, ParseOptions(), &layout);
  if (!parsed.ok) return DoesNotParse(parsed.error);
  const Entry entry = FindEntry(parsed.value, layout, path, inside);
  if (entry.reason != EditReason::kNone && !entry.in_the_way) return Refused(entry.reason, entry.message);
  if (!entry.value) {
    EditResult r = Unchanged(text);
    r.reason = EditReason::kNotThere;
    return r;
  }
  if (inside == TablesInside::kEntries) {
    for (const KeyValInfo* kv : entry.lines) {
      if (kv->key.size() > 1) return Refused(EditReason::kDottedKeys, "a table inside it is written with dotted keys between its own");
      if (kv->inline_table) return Refused(EditReason::kInlineTable, "a table inside it is written as { ... } between its own keys");
    }
  }

  Value expected = parsed.value;
  Value left = Value::MakeTable();  // the tables inside, which have headers of their own
  if (inside == TablesInside::kEntries) {
    for (size_t i = 0; i < entry.value->size(); ++i) {
      if (entry.value->item(i).IsTable()) left.Set(entry.value->key(i), entry.value->item(i));
    }
  }
  if (left.size() > 0) {
    *Reach(&expected, path, path.size()) = std::move(left);
  } else {
    // A table above it that has no header of its own is gone with the last thing in it.
    std::vector<bool> written(path.size(), false);
    for (const HeaderInfo& info : layout.headers) {
      if (info.path.size() < path.size() && HasPrefix(path, info.path)) written[info.path.size()] = true;
    }
    for (size_t parts = path.size(); parts > 0; --parts) {
      Value* parent = Reach(&expected, path, parts - 1);
      if (!parent) break;
      parent->Erase(path[parts - 1]);
      if (parent->size() > 0 || written[parts - 1]) break;
    }
  }

  const HeaderInfo& header = layout.headers[static_cast<size_t>(entry.header)];
  size_t floor = BomLength(text);
  if (entry.header > 0) floor = layout.headers[static_cast<size_t>(entry.header) - 1].end;
  for (const KeyValInfo& kv : layout.keyvals) {
    if (kv.line_end <= header.begin) floor = std::max(floor, kv.line_end);
  }
  const size_t begin = CommentsAbove(text, floor, header.begin);
  const size_t end = entry.lines.empty() ? header.end : entry.lines.back()->line_end;
  return Finish(parsed.value, expected, path, Replace(text, begin, end, ""));
}

EditResult SetTable(std::string_view text, const Path& path, const Value& values, TablesInside inside) {
  if (EditResult refusal; BadPath(path, &refusal)) return refusal;
  std::string why;
  if (!values.IsTable()) return Refused(EditReason::kBadValue, "the wanted value is not a table", EditStatus::kInvalidArgument);
  std::vector<std::string> literals(values.size());
  std::map<std::string_view, size_t> places;
  for (size_t i = 0; i < values.size(); ++i) {
    places.emplace(values.key(i), i);
    EditReason reason = EditReason::kBadValue;
    if (inside == TablesInside::kEntries && values.item(i).IsTable()) {
      return Refused(reason, "a table inside it is an entry of its own, not a value of this one", EditStatus::kInvalidArgument);
    }
    if (!internal::ValidUtf8(values.key(i))) return Refused(reason, "a key is not valid UTF-8", EditStatus::kInvalidArgument);
    if (!CheckValue(values.item(i), path.size() + 1, &reason, &why) || !Serialize(values.item(i), &literals[i], &why)) return Refused(reason, why, EditStatus::kInvalidArgument);
  }

  Layout layout;
  const ParseResult parsed = internal::ParseWithLayout(text, ParseOptions(), &layout);
  if (!parsed.ok) return DoesNotParse(parsed.error);
  const Entry entry = FindEntry(parsed.value, layout, path, inside);
  const bool is_table = entry.value && entry.value->IsTable();
  const auto separate = [&](const Value& value) { return inside == TablesInside::kEntries && value.IsTable(); };
  std::set<std::string_view> right;  // the fields that already hold what is wanted. Each is compared once: dotted keys may write one over very many lines
  if (is_table) {
    size_t fields = 0;
    for (size_t i = 0; i < entry.value->size(); ++i) {
      if (separate(entry.value->item(i))) continue;
      ++fields;
      const Value* wanted = values.Find(entry.value->key(i));
      if (wanted && Equivalent(entry.value->item(i), *wanted)) right.insert(entry.value->key(i));
    }
    if (right.size() == fields && fields == values.size()) return Unchanged(text);
  }
  const bool add = !entry.value || entry.reason == EditReason::kImplied;
  if (entry.reason != EditReason::kNone && entry.reason != EditReason::kImplied) return Refused(entry.reason, entry.message);

  // The table as it will read, built once: what stays in its place, then what is new.
  Value table = Value::MakeTable();
  if (is_table) {
    for (size_t i = 0; i < entry.value->size(); ++i) {
      const std::string& key = entry.value->key(i);
      const Value* wanted = values.Find(key);
      if (separate(entry.value->item(i))) {
        if (wanted) return Refused(EditReason::kNameTaken, "a field has the name of a table inside it");
        table.Set(key, entry.value->item(i));
      } else if (wanted) {
        table.Set(key, *wanted);
      }
    }
  }
  std::vector<std::string> new_lines;
  for (size_t i = 0; i < values.size(); ++i) {
    if (is_table && entry.value->Find(values.key(i))) continue;
    table.Set(values.key(i), values.item(i));
    new_lines.push_back(FormatKey(values.key(i)) + " = " + literals[i]);
  }
  Value expected = parsed.value;
  if (!TreeSet(&expected, path, 0, table)) return Refused(EditReason::kNameTaken, "a name on the way to the table is a value, not a table");

  const std::string eol = DetectEol(text);
  const bool ends_open = text.size() > BomLength(text) && text.back() != '\n';  // the last line has no line end: it still has none afterwards
  if (add) {
    std::string added;
    if (ends_open) added += eol;
    if (!EndsWithBlankLine(std::string(text) + added)) added += eol;
    added += "[" + KeyText(path, 0) + "]";
    for (const std::string& line : new_lines) added += eol + line;
    if (!ends_open) added += eol;
    return Finish(parsed.value, expected, path, std::string(text) + added);
  }

  std::vector<Splice> splices;
  size_t at = layout.headers[static_cast<size_t>(entry.header)].end;
  std::string indent;
  bool last_goes = false;
  for (const KeyValInfo* kv : entry.lines) {
    const std::string& key = kv->key.front();
    at = kv->line_end;
    indent = IndentOf(text, kv->line_begin);
    last_goes = false;
    if (separate(*entry.value->Find(key)) || right.contains(key)) continue;
    if (kv->key.size() > 1) return Refused(EditReason::kDottedKeys, "a field that changes is written with dotted keys");
    if (const auto place = places.find(key); place != places.end()) {
      splices.push_back({kv->value_begin, kv->value_end, literals[place->second]});
    } else {
      splices.push_back({kv->line_begin, kv->line_end, std::string()});
      last_goes = true;
    }
  }
  if (!new_lines.empty()) {
    const bool open = ends_open && at == text.size();
    // The size before the text is made: the indentation is repeated on every new line, and it may be very long.
    size_t size = text.size() + (open && !last_goes ? eol.size() : 0) - (open ? eol.size() : 0);
    for (const Splice& splice : splices) size = size - (splice.end - splice.begin) + splice.with.size();
    for (const std::string& line : new_lines) size += indent.size() + line.size() + eol.size();
    if (size > ParseOptions().max_bytes) return TooLarge();
    std::string added;
    if (open && !last_goes) added += eol;
    for (size_t i = 0; i < new_lines.size(); ++i) added += indent + new_lines[i] + (open && i + 1 == new_lines.size() ? std::string() : eol);
    splices.push_back({at, at, std::move(added)});
  }
  return Finish(parsed.value, expected, path, Apply(text, splices));
}

}  // namespace crescent::config
