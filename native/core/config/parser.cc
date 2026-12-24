// Copyright 2026 Crescent Authors. MIT License.
// The TOML 1.0.0 parser. Written from the specification (https://toml.io/en/v1.0.0). Errors are returned, never thrown; input size and nesting are capped.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <utility>

#include "native/core/config/internal.h"
#include "native/core/config/toml_lines.h"

namespace crescent::config::internal {
namespace {

enum class Origin { kRoot, kExplicit, kImplicit, kDotted };

struct Node;
struct Entry {
  std::unique_ptr<Node> child;  // a table or an array of tables still open to the document's own headers and dotted keys
  Value leaf;                   // otherwise a finished value (scalar, array, inline table): immutable
};

struct Node {
  bool aot = false;  // an array of tables: `elements`; otherwise a table: `keys` / `entries`
  Origin origin = Origin::kImplicit;
  int depth = 0;
  std::vector<std::string> keys;
  std::vector<Entry> entries;
  std::map<std::string, size_t, std::less<>> index;
  std::vector<std::unique_ptr<Node>> elements;

  Entry* Find(const std::string& key) {
    auto it = index.find(key);
    return it == index.end() ? nullptr : &entries[it->second];
  }
  Entry* Add(std::string key) {
    index.emplace(key, entries.size());
    keys.push_back(std::move(key));
    entries.emplace_back();
    return &entries.back();
  }
};

Value ToValue(Node* n) {
  if (n->aot) {
    Value arr = Value::MakeArray();
    for (auto& e : n->elements) arr.Append(ToValue(e.get()));
    return arr;
  }
  Value t = Value::MakeTable();
  for (size_t i = 0; i < n->entries.size(); ++i) {
    Entry& e = n->entries[i];
    t.Set(n->keys[i], e.child ? ToValue(e.child.get()) : std::move(e.leaf));
  }
  return t;
}

bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsHex(char c) { return IsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int HexVal(char c) { return IsDigit(c) ? c - '0' : (c >= 'a' ? c - 'a' + 10 : c - 'A' + 10); }

class Parser {
 public:
  Parser(std::string_view text, const ParseOptions& options, Layout* layout) : s_(text), opt_(options), layout_(layout) {}

  ParseResult Run() {
    ParseResult result;
    if (s_.size() > opt_.max_bytes) {
      Fail(0, "input is larger than " + std::to_string(opt_.max_bytes) + " bytes", ErrorKind::kTooLarge);
    } else {
      size_t bad = 0;
      if (!ValidUtf8(s_, &bad)) Fail(bad, "invalid UTF-8");
      else Document();
    }
    if (failed_) {
      result.ok = false;
      result.error = Locate(error_offset_, error_message_);
      result.error.kind = error_kind_;
      return result;
    }
    result.ok = true;
    result.value = ToValue(&root_);
    return result;
  }

 private:
  // ---- errors ----
  // How a message names a key: by its name when it is a plain word, or by "a key" when the caller asked for no key to be named (ParseOptions::name_keys).
  std::string KeyText(const std::string& key) const { return opt_.name_keys ? KeyForMessage(key) : std::string("a key"); }

  bool Fail(size_t offset, std::string message, ErrorKind kind = ErrorKind::kSyntax) {
    if (!failed_) { failed_ = true; error_offset_ = offset; error_message_ = std::move(message); error_kind_ = kind; }
    return false;
  }
  Error Locate(size_t offset, const std::string& message) const {
    Error e;
    e.offset = offset;
    e.message = message;
    // A byte order mark at the start is no column of the first line.
    size_t line = 1, line_start = s_.starts_with("\xEF\xBB\xBF") ? 3 : 0;
    const size_t limit = std::min(offset, s_.size());
    for (size_t i = 0; i < limit; ++i) if (s_[i] == '\n') { ++line; line_start = i + 1; }
    size_t col = 1;
    for (size_t i = line_start; i < limit; ++i) if ((static_cast<unsigned char>(s_[i]) & 0xC0) != 0x80) ++col;
    e.line = line;
    e.column = col;
    return e;
  }

  // ---- low-level scanning ----
  bool Has(size_t ahead = 0) const { return pos_ + ahead < s_.size(); }
  void SkipWs() { while (Has() && (s_[pos_] == ' ' || s_[pos_] == '\t')) ++pos_; }

  // Consumes a newline (LF or CRLF) if one is here.
  bool Newline() {
    if (Has() && s_[pos_] == '\n') { ++pos_; return true; }
    if (Has() && s_[pos_] == '\r' && Has(1) && s_[pos_ + 1] == '\n') { pos_ += 2; return true; }
    return false;
  }

  static bool BadControl(unsigned char c) { return (c < 0x20 && c != '\t') || c == 0x7F; }

  bool SkipComment() {  // at '#'
    ++pos_;
    while (Has()) {
      const unsigned char c = static_cast<unsigned char>(s_[pos_]);
      if (c == '\n') return true;
      if (c == '\r') {
        if (Has(1) && s_[pos_ + 1] == '\n') return true;
        return Fail(pos_, "bare carriage return in a comment");
      }
      if (BadControl(c)) return Fail(pos_, "control character in a comment");
      ++pos_;
    }
    return true;
  }

  // Whitespace, newlines and comments (inside arrays).
  bool SkipBlank() {
    for (;;) {
      SkipWs();
      if (!Has()) return true;
      if (s_[pos_] == '#') { if (!SkipComment()) return false; continue; }
      if (s_[pos_] == '\n' || s_[pos_] == '\r') {
        if (!Newline()) return Fail(pos_, "bare carriage return");
        continue;
      }
      return true;
    }
  }

  // After a statement: optional whitespace and comment, then a newline or the end.
  bool EndOfLine() {
    SkipWs();
    if (Has() && s_[pos_] == '#') { if (!SkipComment()) return false; }
    if (!Has()) return true;
    if (Newline()) return true;
    if (s_[pos_] == '\r') return Fail(pos_, "bare carriage return");
    return Fail(pos_, "expected the end of the line");
  }

  // ---- document ----
  void Document() {
    if (s_.size() >= 3 && static_cast<unsigned char>(s_[0]) == 0xEF && static_cast<unsigned char>(s_[1]) == 0xBB && static_cast<unsigned char>(s_[2]) == 0xBF) pos_ = 3;
    current_ = &root_;
    root_.origin = Origin::kRoot;
    root_.depth = 0;
    while (!failed_) {
      const size_t line_begin = pos_;
      SkipWs();
      if (!Has()) return;
      const char c = s_[pos_];
      if (c == '\n' || c == '\r') {
        if (!Newline()) { Fail(pos_, "bare carriage return"); return; }
        continue;
      }
      if (c == '#') {
        if (!SkipComment()) return;
        if (Has() && !Newline()) { Fail(pos_, "bare carriage return"); return; }
        continue;
      }
      if (c == '[') { if (!Header(line_begin)) return; continue; }
      if (!KeyValue(line_begin)) return;
    }
  }

  bool Header(size_t line_begin) {
    const size_t at = pos_;
    ++pos_;
    const bool aot = Has() && s_[pos_] == '[';
    if (aot) ++pos_;
    Path parts;
    if (!Key(&parts)) return false;
    SkipWs();
    if (!Has() || s_[pos_] != ']') return Fail(pos_, aot ? "expected ]]" : "expected ]");
    ++pos_;
    if (aot) {
      if (!Has() || s_[pos_] != ']') return Fail(pos_, "expected ]]");
      ++pos_;
    }
    if (!EndOfLine()) return false;
    if (!CountValue()) return false;  // a section (a table, or an element of an array of tables) is a value too
    // Walk to the section.
    Node* cur = &root_;
    bool in_array = false;
    for (size_t i = 0; i + 1 < parts.size(); ++i) {
      Entry* e = cur->Find(parts[i]);
      if (!e) {
        if (cur->depth + 1 > opt_.max_depth) return Fail(at, "nesting is too deep", ErrorKind::kTooDeep);
        e = cur->Add(parts[i]);
        e->child = std::make_unique<Node>();
        e->child->depth = cur->depth + 1;
        e->child->origin = Origin::kImplicit;
      } else if (!e->child) {
        return Fail(at, KeyText(parts[i]) + " is a value, not a table");
      }
      cur = e->child.get();
      if (cur->aot) {
        in_array = true;
        cur = cur->elements.back().get();
      }
    }
    const std::string& last = parts.back();
    Entry* e = cur->Find(last);
    if (!aot) {
      if (!e) {
        if (cur->depth + 1 > opt_.max_depth) return Fail(at, "nesting is too deep", ErrorKind::kTooDeep);
        e = cur->Add(last);
        e->child = std::make_unique<Node>();
        e->child->depth = cur->depth + 1;
        e->child->origin = Origin::kExplicit;
      } else if (!e->child) {
        return Fail(at, KeyText(last) + " is already defined as a value");
      } else if (e->child->aot) {
        return Fail(at, KeyText(last) + " is an array of tables");
      } else if (e->child->origin == Origin::kImplicit) {
        e->child->origin = Origin::kExplicit;
      } else {
        return Fail(at, (opt_.name_keys ? "table " + KeyText(last) : std::string("a table")) + " is defined twice");
      }
      cur = e->child.get();
    } else {
      if (!e) {
        if (cur->depth + 2 > opt_.max_depth) return Fail(at, "nesting is too deep", ErrorKind::kTooDeep);
        e = cur->Add(last);
        e->child = std::make_unique<Node>();
        e->child->aot = true;
        e->child->depth = cur->depth + 1;
      } else if (!e->child || !e->child->aot) {
        return Fail(at, KeyText(last) + " is already defined and is not an array of tables");
      }
      auto element = std::make_unique<Node>();
      element->depth = e->child->depth + 1;
      element->origin = Origin::kExplicit;
      cur = element.get();
      e->child->elements.push_back(std::move(element));
      in_array = true;
    }
    current_ = cur;
    section_ = parts;
    if (layout_) {
      HeaderInfo h;
      h.path = parts;
      h.array_of_tables = aot;
      h.in_array = in_array;
      h.begin = line_begin;
      h.end = pos_;
      layout_->headers.push_back(std::move(h));
      section_index_ = static_cast<int>(layout_->headers.size()) - 1;
    }
    return true;
  }

  bool KeyValue(size_t line_begin) {
    Path parts;
    const size_t key_at = pos_;
    if (!Key(&parts)) return false;
    SkipWs();
    if (!Has() || s_[pos_] != '=') return Fail(pos_, "expected = after the key");
    ++pos_;
    SkipWs();
    if (!Has() || s_[pos_] == '\n' || s_[pos_] == '\r' || s_[pos_] == '#') return Fail(pos_, "expected a value");
    const size_t value_begin = pos_;
    Value value;
    std::vector<InlineKeyInfo> inline_keys;
    if (layout_ && s_[pos_] == '{') inline_keys_ = &inline_keys;
    if (!ParseValue(current_->depth + static_cast<int>(parts.size()), &value)) return false;  // each dotted part is a level
    const size_t value_end = pos_;
    if (!EndOfLine()) return false;
    if (!InsertDotted(current_, parts, std::move(value), key_at)) return false;
    if (layout_) {
      KeyValInfo kv;
      kv.key = std::move(parts);
      kv.header = section_index_;
      kv.line_begin = line_begin;
      kv.line_end = pos_;
      kv.value_begin = value_begin;
      kv.value_end = value_end;
      kv.inline_table = s_[value_begin] == '{';
      kv.inline_keys = std::move(inline_keys);
      layout_->keyvals.push_back(std::move(kv));
    }
    return true;
  }

  // Adds `value` at `parts` under `table`, creating dotted tables on the way.
  bool InsertDotted(Node* table, const Path& parts, Value value, size_t at) {
    Node* cur = table;
    for (size_t i = 0; i + 1 < parts.size(); ++i) {
      Entry* e = cur->Find(parts[i]);
      if (!e) {
        if (cur->depth + 1 > opt_.max_depth) return Fail(at, "nesting is too deep", ErrorKind::kTooDeep);
        e = cur->Add(parts[i]);
        e->child = std::make_unique<Node>();
        e->child->depth = cur->depth + 1;
        e->child->origin = Origin::kDotted;
      } else if (!e->child || e->child->aot || e->child->origin != Origin::kDotted) {
        return Fail(at, KeyText(parts[i]) + " is already defined and cannot be extended with a dotted key");
      }
      cur = e->child.get();
    }
    if (cur->Find(parts.back())) return Fail(at, (opt_.name_keys && IsPlainKey(parts.back()) ? "key " + KeyForMessage(parts.back()) : KeyText(parts.back())) + " is defined twice");
    cur->Add(parts.back())->leaf = std::move(value);
    return true;
  }

  // ---- keys ----
  bool Key(Path* parts) {
    for (;;) {
      SkipWs();
      if (!Has()) return Fail(pos_, "expected a key");
      std::string part;
      const char c = s_[pos_];
      if (c == '"') {
        if (!BasicString(&part)) return false;
      } else if (c == '\'') {
        if (!LiteralString(&part)) return false;
      } else {
        const size_t start = pos_;
        while (Has() && IsBareKeyChar(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        if (pos_ == start) return Fail(pos_, "expected a key");
        part.assign(s_.substr(start, pos_ - start));
      }
      parts->push_back(std::move(part));
      if (static_cast<int>(parts->size()) > opt_.max_depth) return Fail(pos_, "the key has too many parts", ErrorKind::kTooDeep);
      SkipWs();
      if (Has() && s_[pos_] == '.') { ++pos_; continue; }
      return true;
    }
  }

  // ---- strings ----
  bool AppendEscape(std::string* out) {  // at the character after the backslash
    if (!Has()) return Fail(pos_, "unterminated escape");
    const char c = s_[pos_];
    switch (c) {
      case 'b': out->push_back('\b'); ++pos_; return true;
      case 't': out->push_back('\t'); ++pos_; return true;
      case 'n': out->push_back('\n'); ++pos_; return true;
      case 'f': out->push_back('\f'); ++pos_; return true;
      case 'r': out->push_back('\r'); ++pos_; return true;
      case '"': out->push_back('"'); ++pos_; return true;
      case '\\': out->push_back('\\'); ++pos_; return true;
      case 'u':
      case 'U': {
        const size_t digits = c == 'u' ? 4 : 8;
        const size_t at = pos_ - 1;
        ++pos_;
        uint32_t cp = 0;
        for (size_t i = 0; i < digits; ++i) {
          if (!Has() || !IsHex(s_[pos_])) return Fail(at, "an escape needs exactly " + std::to_string(digits) + " hexadecimal digits");
          cp = (cp << 4) | static_cast<uint32_t>(HexVal(s_[pos_]));
          ++pos_;
        }
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return Fail(at, "the escape is not a Unicode scalar value");
        AppendUtf8(out, cp);
        return true;
      }
      default:
        return Fail(pos_ - 1, "unknown escape sequence");
    }
  }

  bool BasicString(std::string* out) {  // at '"', not '"""'
    ++pos_;
    for (;;) {
      if (!Has()) return Fail(pos_, "unterminated string");
      const unsigned char c = static_cast<unsigned char>(s_[pos_]);
      if (c == '"') { ++pos_; return true; }
      if (c == '\n' || c == '\r') return Fail(pos_, "unterminated string");
      if (c == '\\') { ++pos_; if (!AppendEscape(out)) return false; continue; }
      if (BadControl(c)) return Fail(pos_, "control character in a string must be escaped");
      out->push_back(static_cast<char>(c));
      ++pos_;
    }
  }

  bool LiteralString(std::string* out) {  // at '\'', not '\'\'\''
    ++pos_;
    for (;;) {
      if (!Has()) return Fail(pos_, "unterminated string");
      const unsigned char c = static_cast<unsigned char>(s_[pos_]);
      if (c == '\'') { ++pos_; return true; }
      if (c == '\n' || c == '\r') return Fail(pos_, "unterminated string");
      if (BadControl(c)) return Fail(pos_, "control character in a string");
      out->push_back(static_cast<char>(c));
      ++pos_;
    }
  }

  // Counts the run of `q` at the position.
  size_t QuoteRun(char q) const {
    size_t n = 0;
    while (Has(n) && s_[pos_ + n] == q) ++n;
    return n;
  }

  bool MultiLine(char q, std::string* out) {  // at the opening three quotes
    const size_t start = pos_;
    pos_ += 3;
    Newline();  // a newline right after the opening quotes is dropped
    for (;;) {
      if (!Has()) return Fail(start, "unterminated multi-line string");
      const unsigned char c = static_cast<unsigned char>(s_[pos_]);
      if (c == static_cast<unsigned char>(q)) {
        const size_t run = QuoteRun(q);
        if (run >= 3) {
          if (run > 5) return Fail(pos_ + 5, "too many quotes at the end of a multi-line string");
          out->append(run - 3, q);
          pos_ += run;
          return true;
        }
        out->append(run, q);
        pos_ += run;
        continue;
      }
      if (c == '\\' && q == '"') {
        // A backslash before a line end trims the whitespace and newlines that follow.
        size_t look = pos_ + 1;
        while (look < s_.size() && (s_[look] == ' ' || s_[look] == '\t')) ++look;
        if (look < s_.size() && (s_[look] == '\n' || (s_[look] == '\r' && look + 1 < s_.size() && s_[look + 1] == '\n'))) {
          pos_ = look;
          for (;;) {
            if (Has() && (s_[pos_] == ' ' || s_[pos_] == '\t')) { ++pos_; continue; }
            if (Newline()) continue;
            break;
          }
          continue;
        }
        ++pos_;
        if (!AppendEscape(out)) return false;
        continue;
      }
      if (c == '\r') {
        if (Has(1) && s_[pos_ + 1] == '\n') { out->push_back('\n'); pos_ += 2; continue; }
        return Fail(pos_, "bare carriage return in a string");
      }
      if (c == '\n' || c == '\t') { out->push_back(static_cast<char>(c)); ++pos_; continue; }
      if (BadControl(c)) return Fail(pos_, "control character in a string");
      out->push_back(static_cast<char>(c));
      ++pos_;
    }
  }

  // ---- values ----
  static bool TokenChar(char c) {
    return IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '+' || c == '-' || c == '.';
  }

  bool CountValue() {
    if (++values_ > opt_.max_values) return Fail(pos_, "the file has more than " + std::to_string(opt_.max_values) + " values; remove some", ErrorKind::kTooMany);
    return true;
  }

  bool ParseValue(int depth, Value* out) {
    if (depth > opt_.max_depth) return Fail(pos_, "nesting is too deep", ErrorKind::kTooDeep);
    if (!CountValue()) return false;
    if (!Has()) return Fail(pos_, "expected a value");
    const char c = s_[pos_];
    if (c == '"') {
      std::string str;
      const bool ok = (QuoteRun('"') >= 3) ? MultiLine('"', &str) : BasicString(&str);
      if (!ok) return false;
      *out = Value::MakeString(std::move(str));
      return true;
    }
    if (c == '\'') {
      std::string str;
      const bool ok = (QuoteRun('\'') >= 3) ? MultiLine('\'', &str) : LiteralString(&str);
      if (!ok) return false;
      *out = Value::MakeString(std::move(str));
      return true;
    }
    if (c == '[') return ArrayValue(depth, out);
    if (c == '{') return InlineTable(depth, out);
    // Dates and times.
    if ((IsDigit(c) && Has(1) && IsDigit(s_[pos_ + 1]) && Has(2) && s_[pos_ + 2] == ':') ||
        (IsDigit(c) && Has(3) && IsDigit(s_[pos_ + 1]) && IsDigit(s_[pos_ + 2]) && IsDigit(s_[pos_ + 3]) && Has(4) && s_[pos_ + 4] == '-')) {
      size_t end = 0;
      DateTimeKind kind = DateTimeKind::kLocalDate;
      const char* message = nullptr;
      if (!MatchDateTime(s_, pos_, &end, &kind, &message)) return Fail(pos_, message ? message : "invalid date or time");
      Value v;
      Value::MakeDateTime(s_.substr(pos_, end - pos_), &v);
      pos_ = end;
      *out = std::move(v);
      return true;
    }
    // A bare token: boolean, integer, float, inf, nan.
    const size_t start = pos_;
    while (Has() && TokenChar(s_[pos_])) ++pos_;
    if (pos_ == start) return Fail(pos_, "expected a value");
    const std::string_view token = s_.substr(start, pos_ - start);
    if (token == "true") { *out = Value::MakeBool(true); return true; }
    if (token == "false") { *out = Value::MakeBool(false); return true; }
    const char* message = "invalid value";
    if (!Number(token, out, &message)) { pos_ = start; return Fail(start, message); }
    return true;
  }

  // Digits of one radix with single underscores between digits. Returns false when there is no digit or an underscore is misplaced.
  static bool ScanDigits(std::string_view t, size_t* i, int radix, std::string* out) {
    auto ok = [&](char c) {
      if (radix == 16) return IsHex(c);
      if (radix == 8) return c >= '0' && c <= '7';
      if (radix == 2) return c == '0' || c == '1';
      return IsDigit(c);
    };
    if (*i >= t.size() || !ok(t[*i])) return false;
    while (*i < t.size()) {
      if (ok(t[*i])) { out->push_back(t[*i]); ++*i; continue; }
      if (t[*i] == '_' && *i + 1 < t.size() && ok(t[*i + 1])) { ++*i; continue; }
      break;
    }
    return true;
  }

  static bool Number(std::string_view t, Value* out, const char** message) {
    size_t i = 0;
    bool neg = false;
    if (!t.empty() && (t[0] == '+' || t[0] == '-')) { neg = t[0] == '-'; i = 1; }
    const std::string_view rest = t.substr(i);
    if (rest == "inf") { *out = Value::MakeFloat(neg ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity()); return true; }
    if (rest == "nan") { *out = Value::MakeFloat(std::copysign(std::numeric_limits<double>::quiet_NaN(), neg ? -1.0 : 1.0)); return true; }
    if (i == 0 && rest.size() > 1 && rest[0] == '0' && (rest[1] == 'x' || rest[1] == 'o' || rest[1] == 'b')) {
      const int radix = rest[1] == 'x' ? 16 : (rest[1] == 'o' ? 8 : 2);
      size_t j = 2;
      std::string digits;
      if (!ScanDigits(rest, &j, radix, &digits) || j != rest.size()) { *message = "invalid integer"; return false; }
      uint64_t mag = 0;
      for (char c : digits) {
        const uint64_t d = static_cast<uint64_t>(HexVal(c));
        if (mag > (static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) - d) / static_cast<uint64_t>(radix)) { *message = "integer is out of range"; return false; }
        mag = mag * static_cast<uint64_t>(radix) + d;
      }
      *out = Value::MakeInteger(static_cast<int64_t>(mag));
      return true;
    }
    std::string ip, frac, exp;
    size_t j = 0;
    if (!ScanDigits(rest, &j, 10, &ip)) { *message = "invalid number"; return false; }
    if (ip.size() > 1 && ip[0] == '0') { *message = "leading zeros are not allowed"; return false; }
    bool is_float = false, exp_neg = false;
    if (j < rest.size() && rest[j] == '.') {
      ++j;
      if (!ScanDigits(rest, &j, 10, &frac)) { *message = "a decimal point needs digits after it"; return false; }
      is_float = true;
    }
    if (j < rest.size() && (rest[j] == 'e' || rest[j] == 'E')) {
      ++j;
      if (j < rest.size() && (rest[j] == '+' || rest[j] == '-')) { exp_neg = rest[j] == '-'; ++j; }
      if (!ScanDigits(rest, &j, 10, &exp)) { *message = "an exponent needs digits"; return false; }
      is_float = true;
    }
    if (j != rest.size()) { *message = "invalid number"; return false; }
    if (!is_float) {
      uint64_t mag = 0;
      for (char c : ip) {
        const uint64_t d = static_cast<uint64_t>(c - '0');
        if (mag > (std::numeric_limits<uint64_t>::max() - d) / 10) { *message = "integer is out of range"; return false; }
        mag = mag * 10 + d;
      }
      const uint64_t limit = neg ? (uint64_t{1} << 63) : static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
      if (mag > limit) { *message = "integer is out of range"; return false; }
      *out = Value::MakeInteger(neg ? static_cast<int64_t>(0 - mag) : static_cast<int64_t>(mag));
      return true;
    }
    double v = 0;
    if (!DecimalToDouble(ip, frac, exp_neg, exp, &v)) { *message = "float is out of range"; return false; }
    *out = Value::MakeFloat(neg ? -v : v);
    return true;
  }

  bool ArrayValue(int depth, Value* out) {
    ++pos_;
    Value arr = Value::MakeArray();
    for (;;) {
      if (!SkipBlank()) return false;
      if (!Has()) return Fail(pos_, "unterminated array");
      if (s_[pos_] == ']') { ++pos_; break; }
      Value element;
      if (!ParseValue(depth + 1, &element)) return false;
      arr.Append(std::move(element));
      if (!SkipBlank()) return false;
      if (!Has()) return Fail(pos_, "unterminated array");
      if (s_[pos_] == ',') { ++pos_; continue; }
      if (s_[pos_] == ']') { ++pos_; break; }
      return Fail(pos_, "expected , or ] in an array");
    }
    *out = std::move(arr);
    return true;
  }

  bool InlineTable(int depth, Value* out) {
    std::vector<InlineKeyInfo>* const keys = std::exchange(inline_keys_, nullptr);  // not of a table inside this one
    ++pos_;
    Node table;
    table.origin = Origin::kRoot;
    table.depth = depth;
    SkipWs();
    if (Has() && s_[pos_] == '}') {
      ++pos_;
      *out = Value::MakeTable();
      return true;
    }
    for (;;) {
      SkipWs();
      if (!Has()) return Fail(pos_, "unterminated inline table");
      if (s_[pos_] == '\n' || s_[pos_] == '\r') return Fail(pos_, "newlines are not allowed in an inline table");
      if (s_[pos_] == '}') return Fail(pos_, "a trailing comma is not allowed in an inline table");
      Path parts;
      const size_t key_at = pos_;
      if (!Key(&parts)) return false;
      SkipWs();
      if (!Has() || s_[pos_] != '=') return Fail(pos_, "expected = after the key");
      if (keys) keys->push_back({parts.front(), key_at});
      ++pos_;
      SkipWs();
      Value value;
      if (!ParseValue(depth + static_cast<int>(parts.size()), &value)) return false;  // each dotted part is a level
      if (!InsertDotted(&table, parts, std::move(value), key_at)) return false;
      SkipWs();
      if (!Has()) return Fail(pos_, "unterminated inline table");
      if (s_[pos_] == ',') { ++pos_; continue; }
      if (s_[pos_] == '}') { ++pos_; break; }
      if (s_[pos_] == '\n' || s_[pos_] == '\r') return Fail(pos_, "newlines are not allowed in an inline table");
      return Fail(pos_, "expected , or } in an inline table");
    }
    *out = ToValue(&table);
    return true;
  }

  std::string_view s_;
  ParseOptions opt_;
  Layout* layout_;
  size_t pos_ = 0;
  size_t values_ = 0;
  bool failed_ = false;
  size_t error_offset_ = 0;
  std::string error_message_;
  ErrorKind error_kind_ = ErrorKind::kSyntax;
  Node root_;
  Node* current_ = nullptr;
  Path section_;
  int section_index_ = -1;
  std::vector<InlineKeyInfo>* inline_keys_ = nullptr;  // where the inline table that is about to be read says its keys are
};

}  // namespace

namespace {
std::atomic<size_t> g_parsed_texts{0}, g_parsed_bytes{0};
}  // namespace

ParseWork ParseWorkSoFar() { return {g_parsed_texts.load(std::memory_order_relaxed), g_parsed_bytes.load(std::memory_order_relaxed)}; }
void CountParse(size_t bytes) {
  g_parsed_texts.fetch_add(1, std::memory_order_relaxed);
  g_parsed_bytes.fetch_add(bytes, std::memory_order_relaxed);
}

ParseResult ParseWithLayout(std::string_view text, const ParseOptions& options, Layout* layout) {
  CountParse(text.size());
  Parser parser(text, options, layout);
  return parser.Run();
}

}  // namespace crescent::config::internal

namespace crescent::config {
ParseResult Parse(std::string_view text, const ParseOptions& options) { return internal::ParseWithLayout(text, options, nullptr); }
}  // namespace crescent::config
