// Copyright 2026 Crescent Authors. MIT License.
// The reader is the one of native/core/filter_list/manifest.cc (same rules, docs/releases.md "Update manifest format").
#include "native/core/update/json_value.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <locale>
#include <set>
#include <sstream>
#include <utility>

namespace crescent::update::json {

namespace {
constexpr int kMaxDepth = 64;
constexpr double kMaxSafe = 9007199254740991.0;  // 2^53-1
}  // namespace

bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsLowerOrDigit(char c) { return (c >= 'a' && c <= 'z') || IsDigit(c); }

bool ValidUtf8(std::string_view s) {
  for (size_t i = 0; i < s.size();) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      ++i;
      continue;
    }
    size_t extra = 0;
    uint32_t cp = 0;
    if (c >= 0xC2 && c <= 0xDF) {
      extra = 1;
      cp = c & 0x1F;
    } else if (c >= 0xE0 && c <= 0xEF) {
      extra = 2;
      cp = c & 0x0F;
    } else if (c >= 0xF0 && c <= 0xF4) {
      extra = 3;
      cp = c & 0x07;
    } else {
      return false;
    }
    if (s.size() - i <= extra) return false;
    for (size_t k = 1; k <= extra; ++k) {
      const auto d = static_cast<unsigned char>(s[i + k]);
      if ((d & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (d & 0x3F);
    }
    if (extra == 2 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return false;
    if (extra == 3 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
    i += extra + 1;
  }
  return true;
}

namespace {

void AppendUtf8(std::string* out, uint32_t cp) {
  auto put = [out](uint32_t byte) { out->push_back(static_cast<char>(byte)); };
  if (cp < 0x80) {
    put(cp);
  } else if (cp < 0x800) {
    put(0xC0 | (cp >> 6));
    put(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    put(0xE0 | (cp >> 12));
    put(0x80 | ((cp >> 6) & 0x3F));
    put(0x80 | (cp & 0x3F));
  } else {
    put(0xF0 | (cp >> 18));
    put(0x80 | ((cp >> 12) & 0x3F));
    put(0x80 | ((cp >> 6) & 0x3F));
    put(0x80 | (cp & 0x3F));
  }
}


// False for anything that is not one JSON value of valid UTF-8: a repeated member name, a lone surrogate, a number that is not finite, an integer
// beyond 2^53-1, trailing data, or nesting of kMaxDepth (64) levels or more (a document is level 1).
class Parser {
 public:
  explicit Parser(std::string_view text) : text_(text) {}
  bool Document(Value* out) {
    if (!ValidUtf8(text_) || !Read(out, 0)) return false;
    Skip();
    return pos_ == text_.size();
  }

 private:
  bool Next(char c) const { return pos_ < text_.size() && text_[pos_] == c; }
  bool Digit() const { return pos_ < text_.size() && IsDigit(text_[pos_]); }
  bool Take(char c) {
    Skip();
    if (!Next(c)) return false;
    ++pos_;
    return true;
  }
  bool Word(std::string_view word) {
    if (text_.substr(pos_, word.size()) != word) return false;
    pos_ += word.size();
    return true;
  }
  void Skip() {
    while (Next(' ') || Next('\t') || Next('\n') || Next('\r')) ++pos_;
  }
  bool Hex4(uint32_t* out) {
    if (text_.size() - pos_ < 4) return false;
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = text_[pos_++];
      value <<= 4;
      if (IsDigit(c)) {
        value |= static_cast<uint32_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        value |= static_cast<uint32_t>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        value |= static_cast<uint32_t>(c - 'A' + 10);
      } else {
        return false;
      }
    }
    *out = value;
    return true;
  }
  bool String(std::string* out) {
    if (!Take('"')) return false;
    while (pos_ < text_.size()) {
      const char c = text_[pos_++];
      if (c == '"') return true;
      if (static_cast<unsigned char>(c) < 0x20) return false;
      if (c != '\\') {
        out->push_back(c);
        continue;
      }
      if (pos_ >= text_.size()) return false;
      const char escape = text_[pos_++];
      switch (escape) {
        case '"':
        case '\\':
        case '/': out->push_back(escape); break;
        case 'b': out->push_back('\b'); break;
        case 'f': out->push_back('\f'); break;
        case 'n': out->push_back('\n'); break;
        case 'r': out->push_back('\r'); break;
        case 't': out->push_back('\t'); break;
        case 'u': {
          uint32_t cp = 0;
          if (!Hex4(&cp)) return false;
          if (cp >= 0xD800 && cp <= 0xDBFF) {
            uint32_t low = 0;
            if (!Word("\\u") || !Hex4(&low) || low < 0xDC00 || low > 0xDFFF) return false;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
          } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            return false;
          }
          AppendUtf8(out, cp);
          break;
        }
        default: return false;
      }
    }
    return false;
  }
  // 42, 42.0 and 4.2e1 are one number; the field rules ask whether its value is integral.
  bool Number(Value* out) {
    const size_t start = pos_;
    if (Next('-')) ++pos_;
    if (!Digit()) return false;
    if (text_[pos_++] != '0') {
      while (Digit()) ++pos_;
    }
    bool integer = true;
    if (Next('.')) {
      integer = false;
      ++pos_;
      if (!Digit()) return false;
      while (Digit()) ++pos_;
    }
    if (Next('e') || Next('E')) {
      integer = false;
      ++pos_;
      if (Next('+') || Next('-')) ++pos_;
      if (!Digit()) return false;
      while (Digit()) ++pos_;
    }
    std::istringstream stream{std::string(text_.substr(start, pos_ - start))};
    stream.imbue(std::locale::classic());
    double number = 0;
    stream >> number;
    // A failure with a small result is a number too close to zero, which stays one; any other is a number too large to be one.
    if (stream.fail() && !(std::fabs(number) < 1)) return false;
    if (!std::isfinite(number) || (integer && std::fabs(number) > kMaxSafe)) return false;
    out->type = Value::Type::kNumber;
    out->number = number;
    return true;
  }
  bool Read(Value* out, int depth) {
    Skip();
    if (depth >= kMaxDepth || pos_ >= text_.size()) return false;
    if (Take('{')) {
      out->type = Value::Type::kObject;
      if (Take('}')) return true;
      std::set<std::string> seen;
      do {
        std::string key;
        if (!String(&key) || !seen.insert(key).second || !Take(':')) return false;
        out->keys.push_back(std::move(key));
        out->values.emplace_back();
        if (!Read(&out->values.back(), depth + 1)) return false;
      } while (Take(','));
      return Take('}');
    }
    if (Take('[')) {
      out->type = Value::Type::kArray;
      if (Take(']')) return true;
      do {
        out->values.emplace_back();
        if (!Read(&out->values.back(), depth + 1)) return false;
      } while (Take(','));
      return Take(']');
    }
    if (Next('"')) {
      out->type = Value::Type::kString;
      return String(&out->string);
    }
    if (Word("true") || Word("false")) {
      out->type = Value::Type::kBool;
      out->boolean = text_[pos_ - 1] == 'e' && text_[pos_ - 2] == 'u';  // "true" ends in "ue", "false" in "se"
      return true;
    }
    if (Word("null")) return true;
    return Number(out);
  }

  std::string_view text_;
  size_t pos_ = 0;
};

}  // namespace


bool Parse(std::string_view text, Value* out) { return Parser(text).Document(out); }

}  // namespace crescent::update::json
