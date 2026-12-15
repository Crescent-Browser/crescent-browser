// Copyright 2026 Crescent Authors. MIT License.
// The rules here are those of tools/release/filter_list_manifest.py, applied in the same order (docs/plans/filter-list-updates.md).
#include "native/core/filter_list/manifest.h"

#include "native/core/filter_list/refused_keys.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <locale>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crescent::filter_list {

namespace {

constexpr size_t kMaxEnvelope = 64 * 1024;
constexpr size_t kMaxSignatures = 4;
constexpr size_t kMaxKeys = 4;
constexpr size_t kMaxLists = 8;
constexpr int kMaxDepth = 64;
constexpr double kMaxSafe = 9007199254740991.0;  // 2^53-1
constexpr int64_t kMaxSize = 2147483647;         // 2^31-1
constexpr int64_t kClockSkew = 300;
constexpr int64_t kMaxValidity = 45 * 86400;
constexpr int64_t kMaxDnrRules = 30000;
constexpr std::string_view kType = "crescent-filter-lists";
constexpr std::string_view kPhoneFormat = "wkcontentrulelist-1";
constexpr std::string_view kDesktopFormat = "chromium-dnr-1";
constexpr std::string_view kTestKeyPrefix = "test-only-";

// --- JSON (RFC 8259), strict as docs/releases.md asks ----------------------------------------------------------------

struct Value {
  enum class Type { kNull, kBool, kNumber, kString, kArray, kObject };
  Type type = Type::kNull;
  double number = 0;
  std::string string;
  std::vector<std::string> keys;  // of an object, in the order read; values[i] belongs to keys[i]
  std::vector<Value> values;      // of an object or an array

  bool is_string() const { return type == Type::kString; }
  bool is_array() const { return type == Type::kArray; }
  bool is_object() const { return type == Type::kObject; }
  const Value* Get(std::string_view key) const {
    for (size_t i = 0; i < keys.size(); ++i) {
      if (keys[i] == key) return &values[i];
    }
    return nullptr;
  }
};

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

bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsLowerOrDigit(char c) { return (c >= 'a' && c <= 'z') || IsDigit(c); }

// False for anything that is not one JSON value of valid UTF-8: a repeated member name, a lone surrogate, a number that is not finite, an integer
// beyond 2^53-1, trailing data, or nesting deeper than kMaxDepth.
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
    if (depth > kMaxDepth || pos_ >= text_.size()) return false;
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
      return true;
    }
    if (Word("null")) return true;
    return Number(out);
  }

  std::string_view text_;
  size_t pos_ = 0;
};

// --- strings -----------------------------------------------------------------------------------------------------------

// Canonical padded base64 (RFC 4648 section 4) of exactly N bytes.
template <size_t N>
bool DecodeBase64(std::string_view text, std::array<uint8_t, N>* out) {
  constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  constexpr size_t kLength = (N + 2) / 3 * 4;
  constexpr size_t kPadding = (3 - N % 3) % 3;
  if (text.size() != kLength) return false;
  uint32_t bits = 0;
  int held = 0;
  size_t written = 0;
  for (size_t i = 0; i < kLength - kPadding; ++i) {
    const size_t value = kAlphabet.find(text[i]);
    if (value == std::string_view::npos) return false;
    bits = ((bits << 6) | static_cast<uint32_t>(value)) & 0xFFFFFF;
    held += 6;
    if (held >= 8) {
      held -= 8;
      if (written >= N) return false;
      (*out)[written++] = static_cast<uint8_t>(bits >> held);
    }
  }
  for (size_t i = kLength - kPadding; i < kLength; ++i) {
    if (text[i] != '=') return false;
  }
  // The bits left over are zero in the one canonical spelling.
  return written == N && (bits & ((1u << held) - 1)) == 0;
}

// "https://" + a lowercase DNS host with a dot + an optional ":port" + "/" + path and query characters (docs/releases.md).
bool ValidUrl(std::string_view url) {
  constexpr std::string_view kScheme = "https://";
  constexpr std::string_view kPunctuation = "-._~/?=&+%:@!$'()*,;";
  if (url.size() > 2048 || url.substr(0, kScheme.size()) != kScheme) return false;
  size_t i = kScheme.size();
  size_t labels = 0;
  for (;;) {
    const size_t start = i;
    while (i < url.size() && (IsLowerOrDigit(url[i]) || url[i] == '-')) ++i;
    if (i == start || url[start] == '-' || url[i - 1] == '-') return false;
    ++labels;
    if (i >= url.size() || url[i] != '.') break;
    ++i;
  }
  if (labels < 2) return false;
  if (i < url.size() && url[i] == ':') {
    const size_t start = ++i;
    while (i < url.size() && IsDigit(url[i])) ++i;
    if (i == start || i - start > 5 || url[start] == '0') return false;
  }
  if (i >= url.size() || url[i] != '/') return false;
  return std::all_of(url.begin() + static_cast<std::ptrdiff_t>(i), url.end(), [&](char c) {
    return IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || kPunctuation.find(c) != std::string_view::npos;
  });
}

bool ValidKeyId(std::string_view id) {
  if (id.empty() || id.size() > 64 || !IsLowerOrDigit(id[0])) return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return IsLowerOrDigit(c) || c == '.' || c == '_' || c == '-'; });
}

// Splits `text` at its dots into numbers of at most `digits` digits each.
bool Numbers(std::string_view text, size_t digits, std::vector<int64_t>* out) {
  size_t i = 0;
  for (;;) {
    const size_t start = i;
    int64_t value = 0;
    while (i < text.size() && IsDigit(text[i]) && i - start < digits) value = value * 10 + (text[i++] - '0');
    if (i == start) return false;
    out->push_back(value);
    if (i == text.size()) return true;
    if (text[i++] != '.') return false;
  }
}

// MAJOR.MINOR.PATCH, each 0 or up to five digits without a leading zero.
bool ValidVersion(std::string_view text) {
  std::vector<int64_t> n;
  if (!Numbers(text, 5, &n) || n.size() != 3) return false;
  // No leading zero: written back, the numbers are the text.
  return std::to_string(n[0]) + "." + std::to_string(n[1]) + "." + std::to_string(n[2]) == text;
}

bool PrintableStrings(const Value& value) {
  if (value.is_string()) {
    return std::all_of(value.string.begin(), value.string.end(), [](char c) { return c >= 0x20 && c <= 0x7E && c != '"' && c != '\\'; });
  }
  return std::all_of(value.values.begin(), value.values.end(), PrintableStrings);
}

// --- the envelope and the manifest -------------------------------------------------------------------------------------

struct Refusal {
  Result result;
  std::string detail;
};
using Check = std::optional<Refusal>;  // nothing: passed

Check Members(const Value& object, std::initializer_list<std::string_view> fields, const std::string& where) {
  for (const std::string& key : object.keys) {
    if (std::find(fields.begin(), fields.end(), key) == fields.end()) return Refusal{Result::kUnknownField, where + ": " + key};
  }
  for (const std::string_view field : fields) {
    if (!object.Get(field)) return Refusal{Result::kMissingField, where + ": " + std::string(field)};
  }
  return std::nullopt;
}

bool Integer(const Value& value, int64_t low, int64_t high, int64_t* out) {
  if (value.type != Value::Type::kNumber || std::floor(value.number) != value.number) return false;
  if (value.number < static_cast<double>(low) || value.number > static_cast<double>(high)) return false;
  *out = static_cast<int64_t>(value.number);
  return true;
}

// Every object's members first, then every value: so each verifier names the same fault.
Check CheckManifest(const Value& m, Manifest* out) {
  if (!m.is_object()) return Refusal{Result::kMalformed, "manifest is not an object"};
  if (auto refused = Members(m, {"expiresAt", "format", "issuedAt", "lists", "minAppVersion", "schemaVersion", "sequence", "type"}, "manifest")) {
    return refused;
  }
  const Value& lists = *m.Get("lists");
  if (lists.is_array()) {
    for (const Value& entry : lists.values) {
      if (!entry.is_object()) continue;
      if (auto refused = Members(entry, {"name", "ruleCount", "sha256", "size", "sources", "url"}, "a list")) return refused;
      const Value& sources = *entry.Get("sources");
      if (!sources.is_array()) continue;
      for (const Value& source : sources.values) {
        if (!source.is_object()) continue;
        if (auto refused = Members(source, {"licence", "name", "url"}, "a source")) return refused;
      }
    }
  }
  auto bad = [](const char* field) { return Refusal{Result::kInvalidField, field}; };
  auto text = [](const Value& object, std::string_view key, std::string* value) {
    const Value& member = *object.Get(key);
    if (!member.is_string()) return false;
    *value = member.string;
    return true;
  };
  if (!PrintableStrings(m)) return bad("a string is not printable ASCII without quote or backslash");
  int64_t schema_version = 0;
  if (!Integer(*m.Get("schemaVersion"), 1, 1, &schema_version)) return bad("schemaVersion");
  if (!text(m, "type", &out->type)) return bad("type");
  if (!text(m, "format", &out->format)) return bad("format");
  if (!Integer(*m.Get("sequence"), 1, static_cast<int64_t>(kMaxSafe), &out->sequence)) return bad("sequence");
  if (!text(m, "issuedAt", &out->issued_at_text) || !text(m, "expiresAt", &out->expires_at_text)) return bad("issuedAt/expiresAt");
  const auto issued = ParseTime(out->issued_at_text);
  const auto expires = ParseTime(out->expires_at_text);
  if (!issued || !expires) return bad("issuedAt/expiresAt");
  if (!(*issued < *expires && *expires <= *issued + kMaxValidity)) return bad("expiresAt");
  out->issued_at = *issued;
  out->expires_at = *expires;
  if (!text(m, "minAppVersion", &out->min_app_version) || !ValidVersion(out->min_app_version)) return bad("minAppVersion");
  if (!lists.is_array() || lists.values.empty() || lists.values.size() > kMaxLists) return bad("lists");
  int64_t rules = 0;
  for (const Value& entry : lists.values) {
    if (!entry.is_object()) return bad("a list");
    List list;
    if (!text(entry, "name", &list.name) || (list.name != "ads" && list.name != "trackers" && list.name != "cookie-banners")) return bad("name");
    if (!text(entry, "url", &list.url) || !ValidUrl(list.url)) return bad("url");
    if (!Integer(*entry.Get("size"), 1, kMaxSize, &list.size)) return bad("size");
    if (!text(entry, "sha256", &list.sha256) || list.sha256.size() != 64 ||
        !std::all_of(list.sha256.begin(), list.sha256.end(), [](char c) { return IsDigit(c) || (c >= 'a' && c <= 'f'); })) {
      return bad("sha256");
    }
    if (!Integer(*entry.Get("ruleCount"), 1, kMaxSize, &list.rule_count)) return bad("ruleCount");
    const Value& sources = *entry.Get("sources");
    if (!sources.is_array() || sources.values.empty()) return bad("sources");
    for (const Value& item : sources.values) {
      if (!item.is_object()) return bad("a source");
      Source source;
      if (!text(item, "name", &source.name) || source.name.empty()) return bad("a source's name");
      if (!text(item, "licence", &source.licence) || source.licence.empty()) return bad("a source's licence");
      if (!text(item, "url", &source.url) || !ValidUrl(source.url)) return bad("a source's url");
      list.sources.push_back(std::move(source));
    }
    rules += list.rule_count;
    out->lists.push_back(std::move(list));
  }
  if (out->format == kDesktopFormat && rules > kMaxDnrRules) return bad("more rules than the computer's dynamic rules hold");
  return std::nullopt;
}

struct Signature {
  std::string key_id;
  std::array<uint8_t, 64> bytes{};
};

Check CheckEnvelope(std::string_view data, std::vector<Signature>* signatures, Manifest* manifest) {
  Value envelope;
  if (data.size() > kMaxEnvelope) return Refusal{Result::kMalformed, "larger than 64 KiB"};
  if (!Parser(data).Document(&envelope)) return Refusal{Result::kMalformed, "not strict JSON"};
  if (!envelope.is_object()) return Refusal{Result::kMalformed, "not a JSON object"};
  if (auto refused = Members(envelope, {"manifest", "signatures"}, "envelope")) return refused;
  const Value& list = *envelope.Get("signatures");
  if (!list.is_array() || list.values.empty() || list.values.size() > kMaxSignatures) return Refusal{Result::kMalformed, "signatures"};
  std::set<std::string> seen;
  for (const Value& entry : list.values) {
    if (!entry.is_object()) return Refusal{Result::kMalformed, "a signature is not an object"};
    if (auto refused = Members(entry, {"keyId", "signature"}, "a signature")) return refused;
    const Value& id = *entry.Get("keyId");
    if (!id.is_string() || !ValidKeyId(id.string) || !seen.insert(id.string).second) return Refusal{Result::kMalformed, "keyId"};
    Signature signature{id.string, {}};
    const Value& bytes = *entry.Get("signature");
    if (!bytes.is_string() || !DecodeBase64(bytes.string, &signature.bytes)) return Refusal{Result::kMalformed, "signature"};
    signatures->push_back(std::move(signature));
  }
  return CheckManifest(*envelope.Get("manifest"), manifest);
}

template <size_t N>
bool Listed(const std::string_view (&keys)[N], std::string_view key) {
  return std::find(std::begin(keys), std::end(keys), key) != std::end(keys);
}

Verdict Refuse(Result result, std::string detail) {
  Verdict verdict;
  verdict.result = result;
  verdict.detail = std::move(detail);
  return verdict;
}

int64_t DaysFromCivil(int64_t year, int64_t month, int64_t day) {
  // Days since 1970-01-01 of a Gregorian date (H. Hinnant, "chrono-Compatible Low-Level Date Algorithms"), for years after 0.
  if (month <= 2) --year;
  const int64_t era = year / 400;
  const int64_t of_era = year - era * 400;
  const int64_t of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
  return era * 146097 + of_era * 365 + of_era / 4 - of_era / 100 + of_year - 719468;
}

}  // namespace

const char* ReasonCode(Result result) {
  switch (result) {
    case Result::kAccept: return "accept";
    case Result::kMalformed: return "malformed";
    case Result::kUnknownField: return "unknown-field";
    case Result::kMissingField: return "missing-field";
    case Result::kInvalidField: return "invalid-field";
    case Result::kBadSignature: return "bad-signature";
    case Result::kRetiredKey: return "retired-key";
    case Result::kUntrustedKey: return "untrusted-key";
    case Result::kWrongTarget: return "wrong-target";
    case Result::kWrongFormat: return "wrong-format";
    case Result::kNotYetValid: return "not-yet-valid";
    case Result::kExpired: return "expired";
    case Result::kRollback: return "rollback";
    case Result::kSizeMismatch: return "size-mismatch";
    case Result::kSha256Mismatch: return "sha256-mismatch";
  }
  return "malformed";
}

std::optional<int64_t> ParseTime(std::string_view text) {
  constexpr std::string_view kShape = "dddd-dd-ddTdd:dd:ddZ";
  if (text.size() != kShape.size()) return std::nullopt;
  for (size_t i = 0; i < kShape.size(); ++i) {
    if (kShape[i] == 'd' ? !IsDigit(text[i]) : text[i] != kShape[i]) return std::nullopt;
  }
  auto number = [&](size_t at, size_t length) {
    int value = 0;
    for (size_t i = at; i < at + length; ++i) value = value * 10 + (text[i] - '0');
    return value;
  };
  const int year = number(0, 4), month = number(5, 2), day = number(8, 2), hour = number(11, 2), minute = number(14, 2), second = number(17, 2);
  if (year < 2020 || month < 1 || month > 12 || hour > 23 || minute > 59 || second > 59) return std::nullopt;
  const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
  constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (day < 1 || day > kDays[month - 1] + (month == 2 && leap ? 1 : 0)) return std::nullopt;
  return DaysFromCivil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second;
}

std::optional<std::vector<PinnedKey>> ParsePinnedKeys(std::string_view json, bool allow_test_only) {
  Value root;
  if (!Parser(json).Document(&root) || !root.is_object() || Members(root, {"keys", "schemaVersion"}, "keys")) return std::nullopt;
  int64_t schema_version = 0;
  const Value& list = *root.Get("keys");
  if (!Integer(*root.Get("schemaVersion"), 1, 1, &schema_version) || !list.is_array() || list.values.empty() || list.values.size() > kMaxKeys) {
    return std::nullopt;
  }
  std::vector<PinnedKey> keys;
  bool any_active = false;
  for (const Value& entry : list.values) {
    if (!entry.is_object() || Members(entry, {"keyId", "publicKey", "status"}, "a key")) return std::nullopt;
    const Value &id = *entry.Get("keyId"), &material = *entry.Get("publicKey"), &status = *entry.Get("status");
    PinnedKey key;
    if (!id.is_string() || !ValidKeyId(id.string) || !material.is_string() || !DecodeBase64(material.string, &key.public_key)) return std::nullopt;
    if (!status.is_string() || (status.string != "active" && status.string != "retired")) return std::nullopt;
    // The base64 is the canonical one (DecodeBase64), so equal keys are equal text.
    if (Listed(kAppUpdatePublicKeys, material.string)) return std::nullopt;
    if (!allow_test_only && (std::string_view(id.string).substr(0, kTestKeyPrefix.size()) == kTestKeyPrefix || Listed(kTestPublicKeys, material.string))) {
      return std::nullopt;
    }
    for (const PinnedKey& other : keys) {
      if (other.key_id == id.string || other.public_key == key.public_key) return std::nullopt;
    }
    key.key_id = id.string;
    key.active = status.string == "active";
    any_active = any_active || key.active;
    keys.push_back(std::move(key));
  }
  if (!any_active) return std::nullopt;
  return keys;
}

std::string CanonicalManifest(const Manifest& m) {
  // The strings hold nothing that needs an escape (the field rules).
  auto quoted = [](const std::string& s) { return '"' + s + '"'; };
  std::string out = "{\"expiresAt\":" + quoted(m.expires_at_text) + ",\"format\":" + quoted(m.format) + ",\"issuedAt\":" + quoted(m.issued_at_text) +
                    ",\"lists\":[";
  for (size_t i = 0; i < m.lists.size(); ++i) {
    const List& list = m.lists[i];
    out += std::string(i ? "," : "") + "{\"name\":" + quoted(list.name) + ",\"ruleCount\":" + std::to_string(list.rule_count) +
           ",\"sha256\":" + quoted(list.sha256) + ",\"size\":" + std::to_string(list.size) + ",\"sources\":[";
    for (size_t j = 0; j < list.sources.size(); ++j) {
      const Source& source = list.sources[j];
      out += std::string(j ? "," : "") + "{\"licence\":" + quoted(source.licence) + ",\"name\":" + quoted(source.name) + ",\"url\":" +
             quoted(source.url) + "}";
    }
    out += "],\"url\":" + quoted(list.url) + "}";
  }
  out += "],\"minAppVersion\":" + quoted(m.min_app_version) + ",\"schemaVersion\":1,\"sequence\":" + std::to_string(m.sequence) +
         ",\"type\":" + quoted(m.type) + "}";
  return out;
}

Verdict Read(std::string_view envelope, const std::vector<PinnedKey>& keys, std::string_view device_format, const Ed25519Verify& ed25519) {
  std::vector<Signature> signatures;
  Manifest manifest;
  if (auto refused = CheckEnvelope(envelope, &signatures, &manifest)) return Refuse(refused->result, std::move(refused->detail));
  const std::string message = CanonicalManifest(manifest);
  std::string trusted;
  bool retired = false;
  for (const Signature& signature : signatures) {
    const auto key = std::find_if(keys.begin(), keys.end(), [&](const PinnedKey& k) { return k.key_id == signature.key_id; });
    if (key == keys.end()) continue;  // a key this device does not pin (a newer one, say) neither helps nor hurts
    if (!ed25519 || !ed25519(message, signature.bytes, key->public_key)) return Refuse(Result::kBadSignature, signature.key_id);
    if (!key->active) {
      retired = true;
    } else if (trusted.empty()) {
      trusted = signature.key_id;
    }
  }
  if (trusted.empty()) return Refuse(retired ? Result::kRetiredKey : Result::kUntrustedKey, "no signature by an active pinned key");
  if (manifest.type != kType) return Refuse(Result::kWrongTarget, "type " + manifest.type);
  if (manifest.format != device_format || (device_format != kPhoneFormat && device_format != kDesktopFormat)) {
    return Refuse(Result::kWrongFormat, "format " + manifest.format);
  }
  Verdict verdict;
  verdict.result = Result::kAccept;
  verdict.manifest = std::move(manifest);
  verdict.key_id = std::move(trusted);
  return verdict;
}

Verdict Verify(std::string_view envelope, const std::vector<PinnedKey>& keys, const Device& device, const Files* files, const Ed25519Verify& ed25519) {
  Verdict verdict = Read(envelope, keys, device.format, ed25519);
  if (verdict.result != Result::kAccept) return verdict;
  const Manifest& manifest = *verdict.manifest;
  if (!NewEnough(device.app_version, manifest.min_app_version)) return Refuse(Result::kWrongTarget, "needs app " + manifest.min_app_version);
  // The clock is the caller's and may be any int64: compare against the manifest's own time, which ParseTime bounds to the years
  // 2020 to 9999, minus the skew (never now + the skew, which overflows near the top of int64).
  if (manifest.issued_at - kClockSkew > device.now) return Refuse(Result::kNotYetValid, "issued at " + manifest.issued_at_text);
  if (device.now >= manifest.expires_at) return Refuse(Result::kExpired, "expired at " + manifest.expires_at_text);
  if (manifest.sequence <= device.current_sequence) return Refuse(Result::kRollback, "sequence " + std::to_string(manifest.sequence));
  if (files) {
    const Result checked = CheckFiles(manifest, *files);
    if (checked != Result::kAccept) return Refuse(checked, "a downloaded file differs from the manifest");
  }
  return verdict;
}

Result CheckFiles(const Manifest& manifest, const Files& files) {
  for (const List& list : manifest.lists) {
    const auto file = files.find(list.url);
    if (file == files.end() || file->second.size != list.size) return Result::kSizeMismatch;
    if (file->second.sha256 != list.sha256) return Result::kSha256Mismatch;
  }
  return Result::kAccept;
}

std::optional<Bundled> ReadBundled(std::string_view manifest) {
  Value root;
  if (!Parser(manifest).Document(&root) || !root.is_object()) return std::nullopt;
  const Value* format = root.Get("format");
  const Value* sequence = root.Get("sequence");
  Bundled bundled;
  if (!format || !format->is_string() || !sequence || !Integer(*sequence, 1, static_cast<int64_t>(kMaxSafe), &bundled.sequence)) return std::nullopt;
  bundled.format = format->string;
  return bundled;
}

bool NewEnough(std::string_view app_version, std::string_view minimum) {
  std::vector<int64_t> have, need;
  if (!Numbers(app_version, 9, &have) || have.size() > 4 || !Numbers(minimum, 9, &need) || need.size() > 4) return false;
  have.resize(4);
  need.resize(4);
  return have >= need;
}

Selection SelectInUse(const Bundled& bundled, const Manifest* downloaded, std::string_view app_version) {
  Selection selection;
  if (!downloaded || downloaded->format != bundled.format) return selection;
  if (downloaded->sequence > bundled.sequence && NewEnough(app_version, downloaded->min_app_version)) selection.in_use = InUse::kDownloaded;
  selection.delete_downloaded = downloaded->sequence < bundled.sequence;
  return selection;
}

}  // namespace crescent::filter_list
