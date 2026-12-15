// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/json.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace crescent::sync {

namespace {
constexpr size_t kIndexAbove = 16;
}
const Json* Json::Get(const std::string& key) const {
  if (object_.size() <= kIndexAbove) {
    for (const Member& m : object_) if (m.first == key) return &m.second;
    return nullptr;
  }
  if (!indexed_) {
    index_.clear();
    index_.reserve(object_.size());
    for (size_t i = 0; i < object_.size(); ++i) index_.emplace(object_[i].first, i);  // the first of a duplicated key wins, like the scan
    indexed_ = true;
  }
  auto it = index_.find(key);
  return it == index_.end() ? nullptr : &object_[it->second].second;
}
Json* Json::Get(const std::string& key) { return const_cast<Json*>(static_cast<const Json*>(this)->Get(key)); }
Json& Json::Set(const std::string& key, Json value) {
  if (type_ != Type::kObject) { *this = MakeObject(); }
  if (Json* existing = Get(key)) { *existing = std::move(value); return *existing; }
  object_.emplace_back(key, std::move(value));
  if (indexed_) index_.emplace(key, object_.size() - 1);
  return object_.back().second;
}
void Json::Erase(const std::string& key) {
  object_.erase(std::remove_if(object_.begin(), object_.end(), [&](const Member& m) { return m.first == key; }), object_.end());
  indexed_ = false;
}

bool operator==(const Json& a, const Json& b) {
  if (a.type_ != b.type_) return false;
  switch (a.type_) {
    case Json::Type::kNull: return true;
    case Json::Type::kBool: return a.bool_ == b.bool_;
    case Json::Type::kInt: return a.int_ == b.int_;
    case Json::Type::kString: return a.string_ == b.string_;
    case Json::Type::kArray: return a.array_ == b.array_;
    case Json::Type::kObject: {
      if (a.object_.size() != b.object_.size()) return false;
      for (const auto& m : a.object_) { const Json* other = b.Get(m.first); if (!other || !(*other == m.second)) return false; }
      return true;
    }
  }
  return false;
}

bool KeyAllowed(const std::string& key) {
  if (key.empty() || key.size() > 64) return false;
  for (unsigned char c : key) {
    const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ':' || c == '-';
    if (!ok) return false;
  }
  return true;
}

bool ValidUtf8(const std::string& s) {
  size_t i = 0;
  const size_t n = s.size();
  while (i < n) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { ++i; continue; }
    int extra;
    uint32_t cp;
    if (c >= 0xC2 && c <= 0xDF) { extra = 1; cp = c & 0x1F; }
    else if (c >= 0xE0 && c <= 0xEF) { extra = 2; cp = c & 0x0F; }
    else if (c >= 0xF0 && c <= 0xF4) { extra = 3; cp = c & 0x07; }
    else return false;
    if (i + static_cast<size_t>(extra) >= n) return false;
    for (int k = 1; k <= extra; ++k) {
      const unsigned char d = static_cast<unsigned char>(s[i + k]);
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
  if (cp < 0x80) out->push_back(static_cast<char>(cp));
  else if (cp < 0x800) { out->push_back(static_cast<char>(0xC0 | (cp >> 6))); out->push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
  else if (cp < 0x10000) { out->push_back(static_cast<char>(0xE0 | (cp >> 12))); out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); out->push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
  else { out->push_back(static_cast<char>(0xF0 | (cp >> 18))); out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F))); out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); out->push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
}

class Parser {
 public:
  Parser(const std::string& text, const ParseOptions& options) : text_(text), options_(options) {}
  Json Run() {
    if (!ValidUtf8(text_)) Fail("invalid UTF-8");
    Json v = Value(0);
    Skip();
    if (pos_ != text_.size()) Fail("trailing characters");
    return v;
  }

 private:
  [[noreturn]] void Fail(const std::string& m) const { throw ProtocolError("BAD_JSON", m + " at " + std::to_string(pos_)); }
  void Skip() { while (pos_ < text_.size() && (text_[pos_] == ' ' || text_[pos_] == '\t' || text_[pos_] == '\n' || text_[pos_] == '\r')) ++pos_; }
  bool Starts(const char* w) const { const size_t n = std::strlen(w); return text_.compare(pos_, n, w) == 0; }
  uint32_t Hex4() {
    if (pos_ + 4 > text_.size()) Fail("bad \\u escape");
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = text_[pos_ + i];
      v <<= 4;
      if (c >= '0' && c <= '9') v |= c - '0';
      else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
      else Fail("bad \\u escape");
    }
    pos_ += 4;
    return v;
  }
  std::string String() {
    if (pos_ >= text_.size() || text_[pos_] != '"') Fail("expected string");
    ++pos_;
    std::string out;
    for (;;) {
      if (pos_ >= text_.size()) Fail("unterminated string");
      const unsigned char c = static_cast<unsigned char>(text_[pos_]);
      if (c == '"') { ++pos_; return out; }
      if (c < 0x20) Fail("control character in string");
      if (c != '\\') { out.push_back(static_cast<char>(c)); ++pos_; continue; }
      ++pos_;
      if (pos_ >= text_.size()) Fail("bad escape");
      const char e = text_[pos_++];
      switch (e) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          uint32_t cp = Hex4();
          if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (!(pos_ + 1 < text_.size() && text_[pos_] == '\\' && text_[pos_ + 1] == 'u')) Fail("lone surrogate");
            pos_ += 2;
            const uint32_t lo = Hex4();
            if (lo < 0xDC00 || lo > 0xDFFF) Fail("lone surrogate");
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            Fail("lone surrogate");
          }
          AppendUtf8(&out, cp);
          break;
        }
        default: Fail("bad escape");
      }
    }
  }
  Json Number() {
    const size_t start = pos_;
    if (text_[pos_] == '-') ++pos_;
    if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') Fail("bad number");
    if (text_[pos_] == '0') { ++pos_; if (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') Fail("leading zero"); }
    else while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    if (pos_ < text_.size() && (text_[pos_] == '.' || text_[pos_] == 'e' || text_[pos_] == 'E')) Fail("fractions and exponents are not allowed");
    const std::string digits = text_.substr(start, pos_ - start);
    if (digits == "-0") Fail("negative zero");
    if (digits.size() > 17) Fail("integer out of range");
    const int64_t v = std::stoll(digits);
    if (v > kMaxSafeInteger || v < -kMaxSafeInteger) Fail("integer out of range");
    return Json(v);
  }
  Json Value(int depth) {
    if (depth > options_.max_depth) Fail("nesting too deep");
    Skip();
    if (pos_ >= text_.size()) Fail("unexpected end");
    const char c = text_[pos_];
    if (c == '{') {
      ++pos_;
      Json obj = Json::MakeObject();
      std::unordered_set<std::string> seen;
      Skip();
      if (pos_ < text_.size() && text_[pos_] == '}') { ++pos_; return obj; }
      for (;;) {
        Skip();
        std::string key = String();
        if (options_.strict_keys && !KeyAllowed(key)) Fail("key not allowed: " + key);
        if (!seen.insert(key).second) Fail("duplicate key " + key);
        Skip();
        if (pos_ >= text_.size() || text_[pos_] != ':') Fail("expected :");
        ++pos_;
        obj.members().emplace_back(std::move(key), Value(depth + 1));
        Skip();
        if (pos_ < text_.size() && text_[pos_] == ',') { ++pos_; continue; }
        if (pos_ < text_.size() && text_[pos_] == '}') { ++pos_; return obj; }
        Fail("expected , or }");
      }
    }
    if (c == '[') {
      ++pos_;
      Json arr = Json::MakeArray();
      Skip();
      if (pos_ < text_.size() && text_[pos_] == ']') { ++pos_; return arr; }
      for (;;) {
        arr.Push(Value(depth + 1));
        Skip();
        if (pos_ < text_.size() && text_[pos_] == ',') { ++pos_; continue; }
        if (pos_ < text_.size() && text_[pos_] == ']') { ++pos_; return arr; }
        Fail("expected , or ]");
      }
    }
    if (c == '"') return Json(String());
    if (Starts("true")) { pos_ += 4; return Json(true); }
    if (Starts("false")) { pos_ += 5; return Json(false); }
    if (Starts("null")) { pos_ += 4; return Json(); }
    if (c == '-' || (c >= '0' && c <= '9')) return Number();
    Fail("unexpected character");
  }

  const std::string& text_;
  ParseOptions options_;
  size_t pos_ = 0;
};

void WriteString(const std::string& s, std::string* out) {
  if (!ValidUtf8(s)) throw ProtocolError("BAD_JSON", "string is not valid UTF-8");
  out->push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"': *out += "\\\""; break;
      case '\\': *out += "\\\\"; break;
      case '\b': *out += "\\b"; break;
      case '\f': *out += "\\f"; break;
      case '\n': *out += "\\n"; break;
      case '\r': *out += "\\r"; break;
      case '\t': *out += "\\t"; break;
      default:
        if (c < 0x20) {
          static const char kHex[] = "0123456789abcdef";
          *out += "\\u00";
          out->push_back(kHex[c >> 4]);
          out->push_back(kHex[c & 15]);
        } else {
          out->push_back(static_cast<char>(c));
        }
    }
  }
  out->push_back('"');
}

void Write(const Json& v, std::string* out, int depth, int max_depth) {
  if (depth > max_depth) throw ProtocolError("BAD_JSON", "nesting too deep");
  switch (v.type()) {
    case Json::Type::kNull: *out += "null"; return;
    case Json::Type::kBool: *out += v.as_bool() ? "true" : "false"; return;
    case Json::Type::kInt:
      if (v.as_int() > kMaxSafeInteger || v.as_int() < -kMaxSafeInteger) throw ProtocolError("BAD_JSON", "integer out of range");
      *out += std::to_string(v.as_int());
      return;
    case Json::Type::kString: WriteString(v.as_string(), out); return;
    case Json::Type::kArray: {
      out->push_back('[');
      bool first = true;
      for (const Json& item : v.items()) { if (!first) out->push_back(','); first = false; Write(item, out, depth + 1, max_depth); }
      out->push_back(']');
      return;
    }
    case Json::Type::kObject: {
      std::vector<const Json::Member*> sorted;
      for (const Json::Member& m : v.members()) {
        if (!KeyAllowed(m.first)) throw ProtocolError("BAD_JSON", "key not allowed: " + m.first);
        sorted.push_back(&m);
      }
      std::sort(sorted.begin(), sorted.end(), [](const Json::Member* a, const Json::Member* b) { return a->first < b->first; });
      out->push_back('{');
      bool first = true;
      for (const Json::Member* m : sorted) {
        if (!first) out->push_back(',');
        first = false;
        WriteString(m->first, out);
        out->push_back(':');
        Write(m->second, out, depth + 1, max_depth);
      }
      out->push_back('}');
      return;
    }
  }
}

}  // namespace

Json ParseJson(const std::string& text, const ParseOptions& options) { return Parser(text, options).Run(); }

std::string CanonicalJson(const Json& value, int max_depth) {
  std::string out;
  Write(value, &out, 0, max_depth);
  return out;
}
std::string CanonicalJson(const Json& value) { return CanonicalJson(value, 64); }

}  // namespace crescent::sync
