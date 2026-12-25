// Copyright 2026 Crescent Authors. MIT License.
// JSON with comments and trailing commas, into config::Value: see jsonc.h.
#include "native/core/config/jsonc.h"

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <utility>

#include "native/core/config/internal.h"

namespace crescent::config {

namespace {

using internal::AppendUtf8;
using internal::DecimalToDouble;
using internal::ValidUtf8;

constexpr int kDepthCeiling = 256;  // recursion is bounded whatever a caller asks for
constexpr char kBom[] = "\xEF\xBB\xBF";

bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

class JsoncParser {
 public:
  JsoncParser(std::string_view text, const ParseOptions& options, internal::JsoncLayout* layout)
      : s_(text),
        layout_(layout),
        max_depth_(std::min(std::max(options.max_depth, 1), kDepthCeiling)),
        max_bytes_(options.max_bytes),
        max_values_(options.max_values),
        array_root_(options.json_array_root),
        strict_(options.json_strict) {}

  ParseResult Run() {
    ParseResult result;
    Value root;
    if (s_.size() > max_bytes_) {
      Fail(0, "input is larger than " + std::to_string(max_bytes_) + " bytes", ErrorKind::kTooLarge);
    } else {
      // Before anything can fail: the position of an error is counted from after the byte order mark, also when the error is in the bytes themselves.
      if (s_.substr(0, 3) == kBom) {
        bom_ = 3;
        pos_ = 3;
      }
      size_t bad = 0;
      if (!ValidUtf8(s_, &bad)) {
        Fail(bad, "invalid UTF-8");
      } else {
        Document(&root);
      }
    }
    if (failed_) {
      result.error = Locate(error_offset_, error_message_);
      result.error.kind = error_kind_;
      return result;
    }
    result.ok = true;
    result.value = std::move(root);
    return result;
  }

 private:
  // ---- errors ----
  bool Fail(size_t offset, std::string message, ErrorKind kind = ErrorKind::kSyntax) {
    if (!failed_) {
      failed_ = true;
      error_kind_ = kind;
      error_offset_ = offset;
      error_message_ = std::move(message);
    }
    return false;
  }

  // Line and column of a byte offset. A line ends at LF, CRLF or a lone CR; the BOM is not a character of the first line; the column counts characters.
  Error Locate(size_t offset, const std::string& message) const {
    Error e;
    e.offset = offset;
    e.message = message;
    const size_t limit = std::min(offset, s_.size());
    size_t line = 1, line_start = bom_;
    for (size_t i = bom_; i < limit; ++i) {
      if (s_[i] == '\n') {
        ++line;
        line_start = i + 1;
      } else if (s_[i] == '\r' && !(i + 1 < s_.size() && s_[i + 1] == '\n')) {
        ++line;  // a lone CR; the CR of a CRLF is passed over, the LF after it starts the line
        line_start = i + 1;
      }
    }
    size_t column = 1;
    for (size_t i = line_start; i < limit; ++i) {
      if ((static_cast<unsigned char>(s_[i]) & 0xC0) != 0x80) ++column;
    }
    e.line = line;
    e.column = column;
    return e;
  }

  // The character at `pos` for a message: a printable ASCII one is quoted; anything else is described.
  std::string Describe(size_t pos) const {
    if (pos >= s_.size()) return "the end of the file";
    const unsigned char c = static_cast<unsigned char>(s_[pos]);
    if (c > 0x20 && c < 0x7F) return std::string("\"") + static_cast<char>(c) + "\"";
    if (c == ' ') return "a space";
    if (c >= 0x80) return "this character";
    return "a control character";
  }

  // ---- scanning ----
  bool Has(size_t ahead = 0) const { return pos_ + ahead < s_.size(); }

  // White space and comments. False (with the failure recorded) on a comment that is not valid.
  bool SkipBlank() {
    for (;;) {
      while (Has() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) ++pos_;
      if (strict_ || !Has() || s_[pos_] != '/') return true;
      if (Has(1) && s_[pos_ + 1] == '/') {
        pos_ += 2;
        while (Has() && s_[pos_] != '\n' && s_[pos_] != '\r') ++pos_;
      } else if (Has(1) && s_[pos_ + 1] == '*') {
        const size_t start = pos_;
        const size_t close = s_.find("*/", pos_ + 2);
        if (close == std::string_view::npos) return Fail(start, "this /* comment is never closed");
        pos_ = close + 2;
      } else {
        return Fail(pos_, "a / must start a comment (// or /*)");
      }
    }
  }

  // ---- the document ----
  bool Document(Value* root) {
    if (!SkipBlank()) return false;
    if (!Has() && !strict_) {
      *root = Value::MakeTable();  // an empty file, or only comments
      return true;
    }
    bool list = false;
    if (array_root_ && Has() && s_[pos_] == '[') {
      list = true;
      if (!ParseArray(root, 1)) return false;
    } else {
      if (!Has() || s_[pos_] != '{') return Fail(pos_, (array_root_ ? "the file must be one { } object or one [ ] list, but it starts with " : "the file must be one { } object, but it starts with ") + Describe(pos_));
      if (!ParseObject(root, 1)) return false;
    }
    if (!SkipBlank()) return false;
    if (Has()) return Fail(pos_, "unexpected " + Describe(pos_) + (list ? " after the closing ]" : " after the closing }"));
    return true;
  }

  // `*is_null` is set (and *out left alone) for the literal null.
  bool ParseValue(Value* out, bool* is_null, int depth) {
    *is_null = false;
    if (!Has()) return Fail(pos_, "the file ends where a value was expected");
    if (++values_ > max_values_) return Fail(pos_, "the file has more than " + std::to_string(max_values_) + " values; remove some", ErrorKind::kTooMany);
    const char c = s_[pos_];
    switch (c) {
      case '{':
        return ParseObject(out, depth + 1);
      case '[':
        return ParseArray(out, depth + 1);
      case '"': {
        std::string text;
        if (!ParseString(&text)) return false;
        *out = Value::MakeString(std::move(text));
        return true;
      }
      case 't':
        return Literal("true") && ((*out = Value::MakeBool(true)), true);
      case 'f':
        return Literal("false") && ((*out = Value::MakeBool(false)), true);
      case 'n':
        if (!Literal("null")) return false;
        *is_null = true;
        return true;
      default:
        if (c == '-' || IsDigit(c)) return ParseNumber(out);
        return Fail(pos_, "expected a value, found " + Describe(pos_));
    }
  }

  bool Literal(std::string_view word) {
    if (s_.substr(pos_, word.size()) == word) {
      const size_t end = pos_ + word.size();
      const bool word_goes_on = end < s_.size() && (IsAlpha(s_[end]) || IsDigit(s_[end]) || s_[end] == '_');
      if (!word_goes_on) {
        pos_ = end;
        return true;
      }
    }
    return Fail(pos_, "expected a value (text goes in quotes; true, false and null have no quotes)");
  }

  bool ParseObject(Value* out, int depth) {
    if (depth > max_depth_) return Fail(pos_, "nested more than " + std::to_string(max_depth_) + " levels deep", ErrorKind::kTooDeep);
    const size_t start = pos_;
    internal::JsoncContainer* const record = layout_ && depth == 1 ? &layout_->root : nullptr;
    if (record) record->open = start;
    ++pos_;  // {
    Value table = Value::MakeTable();
    std::set<std::string> seen;
    if (!SkipBlank()) return false;
    if (Has() && s_[pos_] == '}') {
      if (record) record->close = pos_;
      ++pos_;
      *out = std::move(table);
      return true;
    }
    for (;;) {
      if (!Has()) return Fail(start, "this { is never closed");
      if (s_[pos_] != '"') return Fail(pos_, "expected a key in quotes, found " + Describe(pos_));
      const size_t key_pos = pos_;
      std::string key;
      if (!ParseString(&key)) return false;
      if (!seen.insert(key).second) return Fail(key_pos, "the key \"" + ShownKey(key) + "\" is written twice in this object");
      if (!SkipBlank()) return false;
      if (!Has()) return Fail(start, "this { is never closed");
      if (s_[pos_] != ':') return Fail(pos_, "expected : after the key, found " + Describe(pos_));
      ++pos_;
      if (!SkipBlank()) return false;
      if (record && key == layout_->list_key) {
        layout_->has_list_key = true;
        if (Has() && s_[pos_] == '[') next_list_ = &layout_->list;
      }
      const size_t value_pos = pos_;
      Value value;
      bool is_null = false;
      if (!ParseValue(&value, &is_null, depth)) return false;
      if (record) record->parts.push_back({.begin = key_pos, .end = pos_});
      if (record && is_null && key == layout_->list_key) layout_->list_null = value_pos;
      if (!is_null) table.Set(key, std::move(value));
      else if (strict_) table.Set(key, Value::MakeNull());
      if (!SkipBlank()) return false;
      if (!Has()) return Fail(start, "this { is never closed");
      if (s_[pos_] == ',') {
        if (record) record->parts.back().comma = pos_;
        ++pos_;
        if (!SkipBlank()) return false;
        if (!strict_ && Has() && s_[pos_] == '}') {  // a comma after the last member
          if (record) record->close = pos_;
          ++pos_;
          break;
        }
        continue;
      }
      if (s_[pos_] == '}') {
        if (record) record->close = pos_;
        ++pos_;
        break;
      }
      return Fail(pos_, "expected , or } after the value, found " + Describe(pos_));
    }
    *out = std::move(table);
    return true;
  }

  bool ParseArray(Value* out, int depth) {
    if (depth > max_depth_) return Fail(pos_, "nested more than " + std::to_string(max_depth_) + " levels deep", ErrorKind::kTooDeep);
    const size_t start = pos_;
    internal::JsoncContainer* const record = std::exchange(next_list_, nullptr);
    if (record) record->open = start;
    ++pos_;  // [
    Value array = Value::MakeArray();
    if (!SkipBlank()) return false;
    if (Has() && s_[pos_] == ']') {
      if (record) record->close = pos_;
      ++pos_;
      *out = std::move(array);
      return true;
    }
    for (;;) {
      if (!Has()) return Fail(start, "this [ is never closed");
      const size_t item_pos = pos_;
      Value value;
      bool is_null = false;
      if (!ParseValue(&value, &is_null, depth)) return false;
      if (record) record->parts.push_back({.begin = item_pos, .end = pos_});
      // A null item is kept, as a null (Value::IsNull): the code that reads the list refuses that one item, and the file's other items still count.
      array.Append(is_null ? Value::MakeNull() : std::move(value));
      if (!SkipBlank()) return false;
      if (!Has()) return Fail(start, "this [ is never closed");
      if (s_[pos_] == ',') {
        if (record) record->parts.back().comma = pos_;
        ++pos_;
        if (!SkipBlank()) return false;
        if (!strict_ && Has() && s_[pos_] == ']') {  // a comma after the last item
          if (record) record->close = pos_;
          ++pos_;
          break;
        }
        continue;
      }
      if (s_[pos_] == ']') {
        if (record) record->close = pos_;
        ++pos_;
        break;
      }
      return Fail(pos_, "expected , or ] after the item, found " + Describe(pos_));
    }
    *out = std::move(array);
    return true;
  }

  // A key as a message shows it: cut short at the end of a character, with no control characters (C0, DEL, C1) and no bidirectional controls, which could make a
  // message read in another order than it was written.
  static std::string ShownKey(const std::string& key) {
    constexpr size_t kLimit = 40;
    std::string out;
    size_t pos = 0;
    while (pos < key.size()) {
      if (out.size() >= kLimit) {
        out += "...";
        break;
      }
      const unsigned char b0 = static_cast<unsigned char>(key[pos]);
      size_t length = 1;
      if (b0 >= 0xF0) length = 4;
      else if (b0 >= 0xE0) length = 3;
      else if (b0 >= 0xC0) length = 2;
      if (pos + length > key.size()) length = key.size() - pos;
      bool neutral = b0 < 0x20 || b0 == 0x7F;
      if (b0 == 0xC2 && length == 2) {
        const unsigned char b1 = static_cast<unsigned char>(key[pos + 1]);
        neutral = b1 >= 0x80 && b1 <= 0x9F;  // C1 controls
      } else if (b0 == 0xE2 && length == 3) {
        const unsigned char b1 = static_cast<unsigned char>(key[pos + 1]), b2 = static_cast<unsigned char>(key[pos + 2]);
        // U+200E/200F marks, U+2028/2029 separators, U+202A to U+202E and U+2066 to U+2069 bidirectional controls.
        neutral = (b1 == 0x80 && (b2 == 0x8E || b2 == 0x8F || b2 == 0xA8 || b2 == 0xA9 || (b2 >= 0xAA && b2 <= 0xAE))) || (b1 == 0x81 && b2 >= 0xA6 && b2 <= 0xA9);
      }
      if (neutral) out.push_back(' ');
      else out.append(key, pos, length);
      pos += length;
    }
    return out;
  }

  static int HexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }

  // Four hex digits at pos_ (after "\u"). False, recording the failure, when they are not there.
  bool Hex4(uint32_t* out) {
    if (!Has(3)) return Fail(pos_, "\\u must be followed by four hex digits");
    uint32_t value = 0;
    for (size_t i = 0; i < 4; ++i) {
      const int digit = HexValue(s_[pos_ + i]);
      if (digit < 0) return Fail(pos_ + i, "\\u must be followed by four hex digits");
      value = value * 16 + static_cast<uint32_t>(digit);
    }
    pos_ += 4;
    *out = value;
    return true;
  }

  bool ParseString(std::string* out) {
    const size_t start = pos_;
    ++pos_;  // "
    std::string text;
    for (;;) {
      if (!Has()) return Fail(start, "this string is never closed");
      const unsigned char c = static_cast<unsigned char>(s_[pos_]);
      if (c == '"') {
        ++pos_;
        break;
      }
      if (c == '\n' || c == '\r') return Fail(start, "this string is never closed (a string can't run over a line break; write \\n for one)");
      if (c < 0x20) return Fail(pos_, "a control character can't be in a string; write it as \\u00" + HexByte(c));
      if (c != '\\') {
        text.push_back(static_cast<char>(c));
        ++pos_;
        continue;
      }
      // An escape.
      const size_t escape_pos = pos_;
      ++pos_;
      if (!Has()) return Fail(start, "this string is never closed");
      const char e = s_[pos_];
      ++pos_;
      switch (e) {
        case '"': text.push_back('"'); break;
        case '\\': text.push_back('\\'); break;
        case '/': text.push_back('/'); break;
        case 'b': text.push_back('\b'); break;
        case 'f': text.push_back('\f'); break;
        case 'n': text.push_back('\n'); break;
        case 'r': text.push_back('\r'); break;
        case 't': text.push_back('\t'); break;
        case 'u': {
          uint32_t unit = 0;
          if (!Hex4(&unit)) return false;
          if (unit >= 0xD800 && unit <= 0xDBFF) {
            // A high surrogate needs its low one right behind it.
            uint32_t low = 0;
            if (!(Has(1) && s_[pos_] == '\\' && s_[pos_ + 1] == 'u')) return Fail(escape_pos, "this \\u escape is half of a pair; the other half (\\uDC00 to \\uDFFF) must follow it");
            pos_ += 2;
            if (!Hex4(&low)) return false;
            if (low < 0xDC00 || low > 0xDFFF) return Fail(escape_pos, "this \\u escape is half of a pair; the other half (\\uDC00 to \\uDFFF) must follow it");
            AppendUtf8(&text, 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00));
          } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
            return Fail(escape_pos, "this \\u escape is the second half of a pair with no first half");
          } else {
            AppendUtf8(&text, unit);
          }
          break;
        }
        default:
          return Fail(escape_pos, std::string("\\") + (static_cast<unsigned char>(e) >= 0x20 && static_cast<unsigned char>(e) < 0x7F ? std::string(1, e) : std::string("?")) +
                                      " isn't an escape; use \\\" \\\\ \\/ \\b \\f \\n \\r \\t or \\uXXXX");
      }
    }
    *out = std::move(text);
    return true;
  }

  static std::string HexByte(unsigned char c) {
    static const char kDigits[] = "0123456789abcdef";
    return std::string() + kDigits[c >> 4] + kDigits[c & 15];
  }

  bool ParseNumber(Value* out) {
    const size_t start = pos_;
    bool negative = false;
    if (s_[pos_] == '-') {
      negative = true;
      ++pos_;
    }
    const size_t int_begin = pos_;
    if (!Has() || !IsDigit(s_[pos_])) return Fail(pos_, "a number needs a digit here");
    if (s_[pos_] == '0') {
      ++pos_;
      if (Has() && IsDigit(s_[pos_])) return Fail(start, "a number can't start with 0 and more digits");
    } else {
      while (Has() && IsDigit(s_[pos_])) ++pos_;
    }
    const std::string_view int_digits = s_.substr(int_begin, pos_ - int_begin);
    std::string_view frac_digits;
    bool is_float = false;
    if (Has() && s_[pos_] == '.') {
      ++pos_;
      const size_t frac_begin = pos_;
      while (Has() && IsDigit(s_[pos_])) ++pos_;
      if (pos_ == frac_begin) return Fail(pos_, "a number needs a digit after the point");
      frac_digits = s_.substr(frac_begin, pos_ - frac_begin);
      is_float = true;
    }
    bool exp_negative = false;
    std::string_view exp_digits;
    if (Has() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
      ++pos_;
      if (Has() && (s_[pos_] == '+' || s_[pos_] == '-')) {
        exp_negative = s_[pos_] == '-';
        ++pos_;
      }
      const size_t exp_begin = pos_;
      while (Has() && IsDigit(s_[pos_])) ++pos_;
      if (pos_ == exp_begin) return Fail(pos_, "a number needs a digit in its exponent");
      exp_digits = s_.substr(exp_begin, pos_ - exp_begin);
      is_float = true;
    }
    if (Has() && (IsAlpha(s_[pos_]) || s_[pos_] == '_' || s_[pos_] == '.')) return Fail(pos_, "unexpected " + Describe(pos_) + " in a number");

    if (!is_float) {
      // 64 bits: an integer that does not fit is read as a float, as most JSON readers do.
      uint64_t magnitude = 0;
      bool fits = true;
      const uint64_t limit = negative ? (uint64_t{1} << 63) : (uint64_t{1} << 63) - 1;
      for (char c : int_digits) {
        const uint64_t digit = static_cast<uint64_t>(c - '0');
        if (magnitude > (limit - digit) / 10) {
          fits = false;
          break;
        }
        magnitude = magnitude * 10 + digit;
      }
      if (fits) {
        const int64_t value = negative ? static_cast<int64_t>(0 - magnitude) : static_cast<int64_t>(magnitude);
        *out = Value::MakeInteger(value);
        return true;
      }
    }
    double value = 0;
    if (!DecimalToDouble(int_digits, frac_digits, exp_negative, exp_digits, &value)) return Fail(start, "this number is too large");
    *out = Value::MakeFloat(negative ? -value : value);
    return true;
  }

  std::string_view s_;
  internal::JsoncLayout* layout_;
  internal::JsoncContainer* next_list_ = nullptr;  // where the list that is read next records its items
  int max_depth_;
  size_t max_bytes_;
  size_t max_values_;
  bool array_root_;
  bool strict_;
  size_t values_ = 0;
  size_t pos_ = 0;
  size_t bom_ = 0;
  bool failed_ = false;
  size_t error_offset_ = 0;
  std::string error_message_;
  ErrorKind error_kind_ = ErrorKind::kSyntax;
};

}  // namespace

ParseResult ParseJsonc(std::string_view text, const ParseOptions& options) { return internal::ParseJsoncWithLayout(text, options, nullptr); }

ParseResult internal::ParseJsoncWithLayout(std::string_view text, const ParseOptions& options, JsoncLayout* layout) {
  CountParse(text.size());
  return JsoncParser(text, options, layout).Run();
}

}  // namespace crescent::config
