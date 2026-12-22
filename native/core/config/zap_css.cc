// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/zap_css.h"

#include <algorithm>
#include <cstdint>
#include <utility>

#include "native/core/config/boost_files.h"  // kMaxBoostCssBytes

namespace crescent::config {
namespace {

bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool IsHex(char c) { return IsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int HexValue(char c) { return IsDigit(c) ? c - '0' : (c | 0x20) - 'a' + 10; }
char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// Whether a character may stand in an identifier or a value, however it is written.
bool AllowedCodePoint(uint32_t c) {
  if (c < 0x20 || (c >= 0x7f && c <= 0x9f) || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) return false;
  if (c == '{' || c == '}' || c == ';' || c == '@') return false;
  // Line and paragraph separators, and the marks that reorder text (what is listed must read as what it hides).
  if (c == 0x2028 || c == 0x2029 || (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069) || c == 0x200e || c == 0x200f) return false;
  return true;
}

// Reads one UTF-8 character at `*at`. False for anything that is not well formed.
bool DecodeUtf8(std::string_view text, size_t* at, uint32_t* out) {
  const auto byte = [&text](size_t i) { return static_cast<uint32_t>(static_cast<unsigned char>(text[i])); };
  const uint32_t first = byte(*at);
  size_t length = 1;
  uint32_t value = first;
  if (first >= 0x80) {
    if ((first & 0xe0) == 0xc0) {
      length = 2;
      value = first & 0x1f;
    } else if ((first & 0xf0) == 0xe0) {
      length = 3;
      value = first & 0x0f;
    } else if ((first & 0xf8) == 0xf0) {
      length = 4;
      value = first & 0x07;
    } else {
      return false;
    }
    if (*at + length > text.size()) return false;
    for (size_t i = 1; i < length; ++i) {
      if ((byte(*at + i) & 0xc0) != 0x80) return false;
      value = (value << 6) | (byte(*at + i) & 0x3f);
    }
    const uint32_t lowest = length == 2 ? 0x80 : length == 3 ? 0x800 : 0x10000;
    if (value < lowest) return false;
  }
  *at += length;
  *out = value;
  return true;
}

void AppendUtf8(std::string* out, uint32_t c) {
  if (c < 0x80) {
    out->push_back(static_cast<char>(c));
  } else if (c < 0x800) {
    out->push_back(static_cast<char>(0xc0 | (c >> 6)));
    out->push_back(static_cast<char>(0x80 | (c & 0x3f)));
  } else if (c < 0x10000) {
    out->push_back(static_cast<char>(0xe0 | (c >> 12)));
    out->push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
    out->push_back(static_cast<char>(0x80 | (c & 0x3f)));
  } else {
    out->push_back(static_cast<char>(0xf0 | (c >> 18)));
    out->push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3f)));
    out->push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
    out->push_back(static_cast<char>(0x80 | (c & 0x3f)));
  }
}

bool HasCommentMark(std::string_view text) { return text.find("/*") != std::string_view::npos || text.find("*/") != std::string_view::npos; }

// ---- The selector ----

class SelectorReader {
 public:
  explicit SelectorReader(std::string_view text) : text_(text) {}

  std::optional<std::string> Read() {
    std::string out;
    std::string last_type;
    for (size_t count = 0;; ++count) {
      if (count >= kMaxZapCompounds) return std::nullopt;
      if (!Compound(&out, &last_type)) return std::nullopt;
      if (Done()) break;
      SkipSpaces();
      if (Done() || text_[at_] != '>') return std::nullopt;
      ++at_;
      SkipSpaces();
      out += " > ";
    }
    // The last part names a type of element: without one it could be the whole page, and say so to nobody.
    if (last_type.empty()) return std::nullopt;
    const std::string lowered = [&last_type] {
      std::string value = last_type;
      for (char& c : value) c = Lower(c);
      return value;
    }();
    if (lowered == "html" || lowered == "head" || lowered == "body") return std::nullopt;
    if (out.size() > kMaxZapSelectorBytes) return std::nullopt;
    return out;
  }

 private:
  bool Done() const { return at_ >= text_.size(); }
  char Peek() const { return Done() ? '\0' : text_[at_]; }
  void SkipSpaces() {
    while (!Done() && (text_[at_] == ' ' || text_[at_] == '\t')) ++at_;
  }

  // One character as the text has it or as an escape writes it. `raw` says whether it was written as itself.
  bool Escape(uint32_t* out) {
    ++at_;  // the backslash
    if (Done()) return false;
    if (IsHex(text_[at_])) {
      uint32_t value = 0;
      for (size_t i = 0; i < 6 && !Done() && IsHex(text_[at_]); ++i, ++at_) value = value * 16 + static_cast<uint32_t>(HexValue(text_[at_]));
      if (!Done() && text_[at_] == ' ') ++at_;  // the one space that ends a hex escape
      if (!AllowedCodePoint(value)) return false;
      *out = value;
      return true;
    }
    uint32_t value = 0;
    if (!DecodeUtf8(text_, &at_, &value) || !AllowedCodePoint(value)) return false;
    *out = value;
    return true;
  }

  // A CSS identifier. Its characters, decoded, into `value`.
  bool Identifier(std::vector<uint32_t>* value) {
    size_t start = at_;
    while (!Done()) {
      const char c = text_[at_];
      if (c == '\\') {
        uint32_t decoded = 0;
        if (!Escape(&decoded)) return false;
        value->push_back(decoded);
        continue;
      }
      if (IsLetter(c) || c == '_' || c == '-' || (IsDigit(c) && at_ != start && !(at_ == start + 1 && text_[start] == '-'))) {
        value->push_back(static_cast<uint32_t>(static_cast<unsigned char>(c)));
        ++at_;
        continue;
      }
      if (static_cast<unsigned char>(c) >= 0x80) {
        uint32_t decoded = 0;
        if (!DecodeUtf8(text_, &at_, &decoded) || !AllowedCodePoint(decoded)) return false;
        value->push_back(decoded);
        continue;
      }
      break;
    }
    // A lone "-" is not an identifier.
    return !value->empty() && !(value->size() == 1 && value->front() == '-' && at_ - start == 1);
  }

  // As CSS.escape writes it.
  static std::string WriteIdentifier(const std::vector<uint32_t>& value) {
    std::string out;
    for (size_t i = 0; i < value.size(); ++i) {
      const uint32_t c = value[i];
      const bool digit = c >= '0' && c <= '9';
      if (digit && (i == 0 || (i == 1 && value[0] == '-'))) {
        out += "\\3";
        out.push_back(static_cast<char>(c));
        out.push_back(' ');
        continue;
      }
      if (i == 0 && c == '-' && value.size() == 1) {
        out += "\\-";
        continue;
      }
      if (c >= 0x80 || c == '-' || c == '_' || digit || (c < 0x80 && IsLetter(static_cast<char>(c)))) {
        AppendUtf8(&out, c);
        continue;
      }
      out.push_back('\\');
      AppendUtf8(&out, c);
    }
    return out;
  }

  static std::string Utf8Of(const std::vector<uint32_t>& value) {
    std::string out;
    for (const uint32_t c : value) AppendUtf8(&out, c);
    return out;
  }

  bool Quoted(std::string* out) {
    if (Peek() != '"') return false;
    ++at_;
    std::vector<uint32_t> value;
    while (true) {
      if (Done()) return false;
      const char c = text_[at_];
      if (c == '"') {
        ++at_;
        break;
      }
      uint32_t decoded = 0;
      if (c == '\\') {
        if (!Escape(&decoded)) return false;
      } else if (!DecodeUtf8(text_, &at_, &decoded) || !AllowedCodePoint(decoded)) {
        return false;
      }
      value.push_back(decoded);
    }
    if (HasCommentMark(Utf8Of(value))) return false;
    *out = "\"";
    for (const uint32_t c : value) {
      if (c == '"' || c == '\\') out->push_back('\\');
      AppendUtf8(out, c);
    }
    out->push_back('"');
    return true;
  }

  bool Attribute(std::string* out) {
    ++at_;  // "["
    size_t start = at_;
    while (!Done() && (IsLetter(text_[at_]) || text_[at_] == '-')) ++at_;
    const std::string_view name = text_.substr(start, at_ - start);
    if (name != "data-testid" && name != "data-test" && name != "aria-label" && name != "role") return false;
    if (Peek() != '=') return false;
    ++at_;
    std::string value;
    if (!Quoted(&value) || Peek() != ']') return false;
    ++at_;
    *out += "[";
    *out += name;
    *out += "=";
    *out += value;
    *out += "]";
    return true;
  }

  bool NthOfType(std::string* out) {
    constexpr std::string_view kName = ":nth-of-type(";
    if (text_.substr(at_, kName.size()) != kName) return false;
    at_ += kName.size();
    const size_t start = at_;
    while (!Done() && IsDigit(text_[at_])) ++at_;
    const std::string_view digits = text_.substr(start, at_ - start);
    if (digits.empty() || digits.size() > 6 || digits.front() == '0' || Peek() != ')') return false;
    ++at_;
    *out += kName;
    *out += digits;
    *out += ")";
    return true;
  }

  bool Compound(std::string* out, std::string* type) {
    type->clear();
    bool any = false;
    if (!Done() && IsLetter(Peek())) {
      const size_t start = at_;
      while (!Done() && (IsLetter(text_[at_]) || IsDigit(text_[at_]) || text_[at_] == '-')) ++at_;
      *type = std::string(text_.substr(start, at_ - start));
      *out += *type;
      any = true;
    }
    size_t simples = 0;
    while (!Done()) {
      const char c = Peek();
      if (c == '#' || c == '.') {
        ++at_;
        std::vector<uint32_t> name;
        if (!Identifier(&name) || HasCommentMark(Utf8Of(name))) return false;
        out->push_back(c);
        *out += WriteIdentifier(name);
      } else if (c == '[') {
        if (!Attribute(out)) return false;
      } else if (c == ':') {
        if (!NthOfType(out)) return false;
        // The last thing of its part.
        return ++simples <= kMaxZapSimples && (Done() || Peek() == ' ' || Peek() == '\t' || Peek() == '>');
      } else {
        break;
      }
      any = true;
      if (++simples > kMaxZapSimples) return false;
    }
    return any;
  }

  const std::string_view text_;
  size_t at_ = 0;
};

// ---- The file ----

struct Statement {
  size_t begin = 0;
  size_t end = 0;  // one past the "}" or ";"
  bool at_rule = false;
};

struct Comment {
  size_t begin = 0;
  size_t end = 0;  // one past the "*/"
};

struct Scan {
  std::vector<Statement> statements;  // the complete top-level statements, up to the first thing that could not be read
  std::vector<Comment> comments;      // every comment as it was read. One that ends a line before a statement's start stands between statements
  bool clean = true;                  // nothing is open or stray: a rule written at the end means what it says
};

bool IsNameByte(char c) { return IsLetter(c) || IsDigit(c) || c == '-' || c == '_' || static_cast<unsigned char>(c) >= 0x80; }

Scan ScanCss(std::string_view css) {
  Scan scan;
  std::string closers;  // the brackets that are open
  bool open = false;    // a statement has begun and not ended
  Statement statement;
  const size_t size = css.size();
  size_t i = css.substr(0, 3) == "\xef\xbb\xbf" ? 3 : 0;
  const auto fail = [&scan] {
    scan.clean = false;
    return scan;
  };
  while (i < size) {
    const char c = css[i];
    if (c == '/' && i + 1 < size && css[i + 1] == '*') {
      const size_t close = css.find("*/", i + 2);
      if (close == std::string_view::npos) return fail();
      scan.comments.push_back(Comment{i, close + 2});
      i = close + 2;
      continue;
    }
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
      ++i;
      continue;
    }
    if (!open) {
      if (css.substr(i, 4) == "<!--") {
        i += 4;
        continue;
      }
      if (css.substr(i, 3) == "-->") {
        i += 3;
        continue;
      }
      open = true;
      statement = Statement{i, 0, c == '@'};
    }
    if (c == '\\') {
      if (i + 1 >= size || css[i + 1] == '\n' || css[i + 1] == '\r' || css[i + 1] == '\f') return fail();
      i += 2;
      continue;
    }
    if (c == '"' || c == '\'') {
      size_t j = i + 1;
      while (j < size && css[j] != c) {
        if (css[j] == '\n' || css[j] == '\r' || css[j] == '\f') return fail();
        if (css[j] == '\\') {
          if (j + 1 >= size) return fail();
          j += css[j + 1] == '\r' && j + 2 < size && css[j + 2] == '\n' ? 3 : 2;
          continue;
        }
        ++j;
      }
      if (j >= size) return fail();
      i = j + 1;
      continue;
    }
    if (c == '(') {
      // url( with no quote is one token: what is in it is not CSS.
      const bool url = i >= 3 && Lower(css[i - 3]) == 'u' && Lower(css[i - 2]) == 'r' && Lower(css[i - 1]) == 'l' && (i == 3 || !IsNameByte(css[i - 4]));
      if (url) {
        size_t j = i + 1;
        while (j < size && (css[j] == ' ' || css[j] == '\t' || css[j] == '\n' || css[j] == '\r' || css[j] == '\f')) ++j;
        if (j < size && css[j] != '"' && css[j] != '\'') {
          while (j < size && css[j] != ')') j += css[j] == '\\' ? 2 : 1;
          if (j >= size) return fail();
          i = j + 1;
          continue;
        }
      }
      closers.push_back(')');
      ++i;
      continue;
    }
    if (c == '[' || c == '{') {
      closers.push_back(c == '[' ? ']' : '}');
      ++i;
      continue;
    }
    if (c == ')' || c == ']' || c == '}') {
      if (closers.empty() || closers.back() != c) return fail();
      closers.pop_back();
      ++i;
      if (closers.empty() && c == '}') {
        statement.end = i;
        scan.statements.push_back(statement);
        open = false;
      }
      continue;
    }
    if (c == ';' && closers.empty() && statement.at_rule) {
      statement.end = ++i;
      scan.statements.push_back(statement);
      open = false;
      continue;
    }
    ++i;
  }
  if (open || !closers.empty()) return fail();
  return scan;
}

constexpr std::string_view kRuleTail = " { display: none !important; }";
constexpr std::string_view kMarkerStart = "/* zapped ";
constexpr std::string_view kMarkerEnd = " */";

// The date of a marker line, or none.
std::optional<std::string> MarkerDate(std::string_view line) {
  if (!line.starts_with(kMarkerStart) || !line.ends_with(kMarkerEnd) || line.size() != kMarkerStart.size() + 10 + kMarkerEnd.size()) return std::nullopt;
  const std::string_view date = line.substr(kMarkerStart.size(), 10);
  for (size_t i = 0; i < date.size(); ++i) {
    if (i == 4 || i == 7) {
      if (date[i] != '-') return std::nullopt;
    } else if (!IsDigit(date[i])) {
      return std::nullopt;
    }
  }
  return std::string(date);
}

PreparedWrite Refuse(WriteStatus status, std::string message) {
  PreparedWrite out;
  out.status = status;
  out.message = std::move(message);
  return out;
}

}  // namespace

std::optional<std::string> CanonicalZapSelector(std::string_view text) {
  if (text.empty() || text.size() > kMaxZapSelectorBytes || HasCommentMark(text)) return std::nullopt;
  for (const char c : text) {
    if (c != '\t' && static_cast<unsigned char>(c) < 0x20) return std::nullopt;
    if (c == '{' || c == '}' || c == ';' || c == '@') return std::nullopt;
  }
  return SelectorReader(text).Read();
}

std::optional<std::string> ReportedZapSelector(std::string_view text) {
  std::optional<std::string> canonical = CanonicalZapSelector(text);
  if (!canonical || *canonical != text) return std::nullopt;
  return canonical;
}

std::string NewZapBoostToml() {
  return "# boost.toml\n"
         "# Crescent made this file when you zapped a part of an http page. Without a \"sites\" line, the folder's name is the site.\n"
         "\n"
         "http = true\n";
}

std::string ZapMarkerLine(std::string_view date) { return std::string(kMarkerStart) + std::string(date) + std::string(kMarkerEnd); }

std::string ZapRuleLine(std::string_view canonical_selector) { return std::string(canonical_selector) + std::string(kRuleTail); }

std::vector<ZapRule> ListZaps(std::string_view css) {
  std::vector<ZapRule> rules;
  const size_t bom = css.substr(0, 3) == "\xef\xbb\xbf" ? 3 : 0;
  const Scan scan = ScanCss(css);
  for (const Statement& statement : scan.statements) {
    if (statement.at_rule) continue;
    // A line of its own: nothing before it on the line, nothing but spaces after it.
    if (statement.begin != bom && css[statement.begin - 1] != '\n') continue;
    size_t end = statement.end;
    while (end < css.size() && (css[end] == ' ' || css[end] == '\t' || css[end] == '\r')) ++end;
    if (end < css.size() && css[end] != '\n') continue;
    if (end < css.size()) ++end;
    const std::string_view text = css.substr(statement.begin, statement.end - statement.begin);
    if (!text.ends_with(kRuleTail)) continue;
    const std::string_view selector = text.substr(0, text.size() - kRuleTail.size());
    const std::optional<std::string> canonical = CanonicalZapSelector(selector);
    if (!canonical || *canonical != selector) continue;
    ZapRule rule;
    rule.selector = *canonical;
    rule.begin = statement.begin;
    rule.end = end;
    // The marker is a comment of its own, alone on the line right before the rule. Text that only looks like one (the end of a longer comment) stays.
    for (const Comment& comment : scan.comments) {
      if (comment.begin != bom && css[comment.begin - 1] != '\n') continue;
      const std::string_view between = css.substr(std::min(comment.end, statement.begin), statement.begin - std::min(comment.end, statement.begin));
      if (between != "\n" && between != "\r\n") continue;
      if (std::optional<std::string> date = MarkerDate(css.substr(comment.begin, comment.end - comment.begin))) {
        rule.date = std::move(*date);
        rule.begin = comment.begin;
      }
    }
    rules.push_back(std::move(rule));
  }
  return rules;
}

PreparedWrite AddZap(const std::optional<std::string>& existing, std::string_view selector, std::string_view date) {
  const std::optional<std::string> canonical = CanonicalZapSelector(selector);
  if (!canonical) return Refuse(WriteStatus::kEditRefused, "Crescent does not accept that selector");
  const std::string_view old = existing ? std::string_view(*existing) : std::string_view();
  if (!ScanCss(old).clean) {
    return Refuse(WriteStatus::kEditRefused, "zap.css has something unfinished (a comment, a bracket or a rule), so a rule added to it would not mean what it says; fix it first");
  }
  const std::vector<ZapRule> rules = ListZaps(old);
  if (std::ranges::find(rules, *canonical, &ZapRule::selector) != rules.end()) {
    PreparedWrite out;
    out.status = WriteStatus::kUnchanged;
    out.message = "That is zapped already";
    return out;
  }
  if (rules.size() >= kMaxZapRules) return Refuse(WriteStatus::kEditRefused, "zap.css holds 500 Zaps already; remove one first");
  const std::string newline = old.find("\r\n") != std::string_view::npos ? "\r\n" : "\n";
  PreparedWrite out;
  out.text = std::string(old);
  if (!out.text.empty() && out.text.back() != '\n') out.text += newline;
  out.text += ZapMarkerLine(date) + newline + ZapRuleLine(*canonical) + newline;
  if (out.text.size() > kMaxBoostCssBytes) return Refuse(WriteStatus::kRefusedTooLarge, "zap.css would be larger than 256 KiB");
  return out;
}

PreparedWrite RemoveZap(std::string_view existing, std::string_view selector, std::optional<size_t> index) {
  const std::vector<ZapRule> rules = ListZaps(existing);
  const ZapRule* found = nullptr;
  if (index) {
    if (*index < rules.size() && rules[*index].selector == selector) found = &rules[*index];
  } else {
    for (const ZapRule& rule : rules) {
      if (rule.selector == selector) found = &rule;
    }
  }
  if (!found) {
    PreparedWrite out;
    out.status = WriteStatus::kUnchanged;
    out.message = "That Zap is not in zap.css any more";
    return out;
  }
  PreparedWrite out;
  out.text = std::string(existing.substr(0, found->begin)) + std::string(existing.substr(found->end));
  return out;
}

}  // namespace crescent::config
