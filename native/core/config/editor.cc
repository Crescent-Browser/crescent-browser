// Copyright 2026 Crescent Authors. MIT License.
// The comment-preserving editor: text in, text out. It never rewrites what it was not asked to change: an existing value is replaced by its byte span, a new key
// is added as one line at the end of its section, a removed key takes only its own line(s). Every result is parsed again and compared with what was asked for.
#include <algorithm>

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
  const std::string_view last = prev == std::string_view::npos ? body : body.substr(prev + 1);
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
  return Verify(expected, Replace(text, parent.value_begin, parent.value_end, literal), !set_value, true);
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
  const std::string eol = DetectEol(text);
  const std::string key = FormatKey(path.back());
  const Path table(path.begin(), path.end() - 1);

  if (table.empty()) {
    std::string line = key + " = " + literal;
    const KeyValInfo* last = nullptr;
    for (const KeyValInfo& kv : layout.keyvals) if (kv.header == -1) last = &kv;
    if (last) return Verify(expected, InsertLine(text, last->line_end, IndentOf(text, last->line_begin), line, eol, false), false, true);
    if (!layout.headers.empty()) {
      const size_t pos = RootInsertPosition(text, layout);
      const bool next_blank = pos < text.size() && BlankLine(text.substr(pos, std::min(text.find('\n', pos), text.size()) - pos));
      return Verify(expected, InsertLine(text, pos, "", line, eol, !next_blank), false, true);
    }
    std::string base(text);
    if (text.size() > BomLength(text) && text.back() != '\n') base += eol;
    if (!EndsWithBlankLine(base)) base += eol;
    return Verify(expected, base + line + eol, false, true);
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
      return Verify(expected, InsertLine(text, pos, indent, key + " = " + literal, eol, false), false, true);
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
      const std::string line = KeyText(path, base) + " = " + literal;
      return Verify(expected, InsertLine(text, last->line_end, IndentOf(text, last->line_begin), line, eol, false), false, true);
    }
  }
  // A section that is not there yet (or only implied by a deeper one): add it at the end.
  return Verify(expected, AppendSection(text, table, key + " = " + literal, eol), false, true);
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

}  // namespace crescent::config
