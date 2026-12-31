// Copyright 2026 Crescent Authors. MIT License.
// The rules are those of tools/release/update_manifest.py, applied in the same order (docs/releases.md).
#include "native/core/update/manifest.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/update/json_value.h"
#include "native/core/update/pinned_keys.h"
#include "native/core/update/version.h"

namespace crescent::update {

namespace {

using json::IsDigit;
using json::IsLowerOrDigit;
using json::Value;

constexpr size_t kMaxEnvelope = 64 * 1024;
constexpr size_t kMaxSignatures = 4;
constexpr size_t kMaxActiveKeys = 2;
constexpr size_t kMaxRetiredKeys = 32;
constexpr double kMaxSafe = 9007199254740991.0;  // 2^53-1
constexpr int64_t kMaxSize = 2147483647;         // 2^31-1
constexpr int64_t kClockSkew = 300;
constexpr int64_t kMaxValidity = 90 * 86400;

template <size_t N>
bool DecodeBase64Bytes(std::string_view text, std::array<uint8_t, N>* out) {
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

bool ValidKeyId(std::string_view id) {
  if (id.empty() || id.size() > 64 || !IsLowerOrDigit(id[0])) return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return IsLowerOrDigit(c) || c == '.' || c == '_' || c == '-'; });
}

bool PrintableStrings(const Value& value) {
  if (value.is_string()) {
    return std::all_of(value.string.begin(), value.string.end(), [](char c) { return c >= 0x20 && c <= 0x7E && c != '"' && c != '\\'; });
  }
  return std::all_of(value.values.begin(), value.values.end(), PrintableStrings);
}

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

bool OneOf(const std::string& text, std::initializer_list<std::string_view> choices) {
  return std::find(choices.begin(), choices.end(), text) != choices.end();
}

bool ValidArch(const std::string& platform, const std::string& arch) {
  if (platform == "macos") return OneOf(arch, {"arm64", "x64", "universal"});
  if (platform == "windows" || platform == "linux") return OneOf(arch, {"x64", "arm64"});
  return false;
}

bool HexDigest(const std::string& text) {
  return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char c) { return IsDigit(c) || (c >= 'a' && c <= 'f'); });
}

// Every object's members first, then every value: so each verifier names the same fault.
Check CheckManifest(const Value& m, Manifest* out) {
  if (!m.is_object()) return Refusal{Result::kMalformed, "manifest is not an object"};
  if (auto refused = Members(m, {"arch", "build", "channel", "expiresAt", "issuedAt", "minimumSystemVersion", "platform", "product", "releaseNotes", "rollout",
                                 "schemaVersion", "sha256", "size", "url", "version"},
                             "manifest")) {
    return refused;
  }
  auto bad = [](const char* field) { return Refusal{Result::kInvalidField, field}; };
  auto text = [&m](std::string_view key, std::string* value) {
    const Value& member = *m.Get(key);
    if (!member.is_string()) return false;
    *value = member.string;
    return true;
  };
  if (!PrintableStrings(m)) return bad("a string is not printable ASCII without quote or backslash");
  int64_t schema_version = 0;
  if (!Integer(*m.Get("schemaVersion"), 1, 1, &schema_version)) return bad("schemaVersion");
  if (!text("product", &out->product) || out->product != "Crescent Browser") return bad("product");
  if (!text("version", &out->version) || !ParseVersion(out->version)) return bad("version");
  if (!Integer(*m.Get("build"), 1, static_cast<int64_t>(kMaxSafe), &out->build)) return bad("build");
  if (!text("channel", &out->channel) || !OneOf(out->channel, {"stable", "beta", "dev"})) return bad("channel");
  if (!text("platform", &out->platform) || !OneOf(out->platform, {"macos", "windows", "linux"})) return bad("platform");
  if (!text("arch", &out->arch) || !ValidArch(out->platform, out->arch)) return bad("arch");
  if (!text("url", &out->url) || !ValidManifestUrl(out->url)) return bad("url");
  if (!text("releaseNotes", &out->release_notes) || !ValidManifestUrl(out->release_notes)) return bad("releaseNotes");
  if (!Integer(*m.Get("size"), 1, kMaxSize, &out->size)) return bad("size");
  if (!text("sha256", &out->sha256) || !HexDigest(out->sha256)) return bad("sha256");
  if (!text("minimumSystemVersion", &out->minimum_system_version) || !ParseSystemVersion(out->minimum_system_version)) return bad("minimumSystemVersion");
  const Value& rollout = *m.Get("rollout");
  if (rollout.type != Value::Type::kNumber || !(rollout.number >= 0 && rollout.number <= 1)) return bad("rollout");
  const auto k = static_cast<int64_t>(std::llround(rollout.number * 10000));
  // At most four decimals: the number is exactly k / 10000 as a double.
  if (static_cast<double>(k) / 10000.0 != rollout.number) return bad("rollout");
  out->rollout_ten_thousandths = k;
  if (!text("issuedAt", &out->issued_at_text) || !text("expiresAt", &out->expires_at_text)) return bad("issuedAt/expiresAt");
  const auto issued = ParseTime(out->issued_at_text);
  const auto expires = ParseTime(out->expires_at_text);
  if (!issued || !expires) return bad("issuedAt/expiresAt");
  if (!(*issued < *expires && *expires <= *issued + kMaxValidity)) return bad("expiresAt");
  out->issued_at = *issued;
  out->expires_at = *expires;
  return std::nullopt;
}

struct Signature {
  std::string key_id;
  std::array<uint8_t, 64> bytes{};
};

Check CheckEnvelope(std::string_view data, std::vector<Signature>* signatures, Manifest* manifest) {
  Value envelope;
  if (data.size() > kMaxEnvelope) return Refusal{Result::kMalformed, "larger than 64 KiB"};
  if (!json::Parse(data, &envelope)) return Refusal{Result::kMalformed, "not strict JSON"};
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
    if (!bytes.is_string() || !DecodeBase64Bytes(bytes.string, &signature.bytes)) return Refusal{Result::kMalformed, "signature"};
    signatures->push_back(std::move(signature));
  }
  return CheckManifest(*envelope.Get("manifest"), manifest);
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
    case Result::kNotYetValid: return "not-yet-valid";
    case Result::kExpired: return "expired";
    case Result::kRollback: return "rollback";
    case Result::kSizeMismatch: return "size-mismatch";
    case Result::kSha256Mismatch: return "sha256-mismatch";
  }
  return "malformed";
}

bool DecodeBase64(std::string_view text, std::array<uint8_t, 32>* out) { return DecodeBase64Bytes(text, out); }
bool DecodeBase64(std::string_view text, std::array<uint8_t, 64>* out) { return DecodeBase64Bytes(text, out); }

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

// "https://" + a lowercase DNS host with a dot + an optional ":port" + "/" + path and query characters.
bool ValidManifestUrl(std::string_view url) {
  constexpr std::string_view kScheme = "https://";
  constexpr std::string_view kPunctuation = "-._~/?=&+%:@!$'()*,;";
  if (url.size() > 2048 || url.substr(0, kScheme.size()) != kScheme) return false;
  size_t i = kScheme.size();
  const size_t host_start = i;
  size_t labels = 0;
  for (;;) {
    const size_t start = i;
    while (i < url.size() && (IsLowerOrDigit(url[i]) || url[i] == '-')) ++i;
    if (i == start || url[start] == '-' || url[i - 1] == '-') return false;
    ++labels;
    if (i >= url.size() || url[i] != '.') break;
    ++i;
  }
  const size_t host_end = i;
  if (labels < 2) return false;
  // An IPv4 address has all-digit labels and is no DNS name: a host whose last label is all digits is refused (tools/release/update_manifest.py does the same).
  {
    size_t last = host_end;
    while (last > host_start && url[last - 1] != '.') --last;
    if (std::all_of(url.begin() + static_cast<std::ptrdiff_t>(last), url.begin() + static_cast<std::ptrdiff_t>(host_end), IsDigit)) return false;
  }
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

std::optional<std::vector<PinnedKey>> ParsePinnedKeys(std::string_view text) {
  Value root;
  if (!json::Parse(text, &root) || !root.is_object() || Members(root, {"keys", "schemaVersion"}, "keys")) return std::nullopt;
  int64_t schema_version = 0;
  const Value& list = *root.Get("keys");
  if (!Integer(*root.Get("schemaVersion"), 1, 1, &schema_version) || !list.is_array() || list.values.empty() ||
      list.values.size() > kMaxActiveKeys + kMaxRetiredKeys) {
    return std::nullopt;
  }
  std::vector<PinnedKey> keys;
  size_t active = 0, retired = 0;
  for (const Value& entry : list.values) {
    if (!entry.is_object() || Members(entry, {"keyId", "publicKey", "status"}, "a key")) return std::nullopt;
    const Value &id = *entry.Get("keyId"), &material = *entry.Get("publicKey"), &status = *entry.Get("status");
    PinnedKey key;
    if (!id.is_string() || !ValidKeyId(id.string) || !material.is_string() || !DecodeBase64(material.string, &key.public_key)) return std::nullopt;
    if (!status.is_string() || (status.string != "active" && status.string != "required" && status.string != "retired")) return std::nullopt;
    for (const PinnedKey& other : keys) {
      if (other.key_id == id.string || other.public_key == key.public_key) return std::nullopt;
    }
    key.key_id = id.string;
    key.required = status.string == "required";
    key.active = key.required || status.string == "active";
    (key.active ? active : retired)++;
    keys.push_back(std::move(key));
  }
  if (active < 1 || active > kMaxActiveKeys || retired > kMaxRetiredKeys) return std::nullopt;
  return keys;
}

std::vector<PinnedKey> BuiltInKeys() {
  std::vector<PinnedKey> keys;
  for (const PinnedKeyText& text : kPinnedKeyTexts) {
    PinnedKey key;
    key.key_id = text.key_id;
    key.active = text.active;
    key.required = text.required;
    if (DecodeBase64(text.public_key, &key.public_key)) keys.push_back(std::move(key));
  }
  return keys;
}

std::string CanonicalManifest(const Manifest& m) {
  // The strings hold nothing that needs an escape (the field rules).
  auto q = [](const std::string& s) { return '"' + s + '"'; };
  std::string rollout;
  const int64_t k = m.rollout_ten_thousandths;
  if (k == 0) {
    rollout = "0";
  } else if (k >= 10000) {
    rollout = "1";
  } else {
    std::string digits = std::to_string(k);
    digits.insert(0, 4 - digits.size(), '0');
    while (digits.back() == '0') digits.pop_back();
    rollout = "0." + digits;
  }
  return "{\"arch\":" + q(m.arch) + ",\"build\":" + std::to_string(m.build) + ",\"channel\":" + q(m.channel) + ",\"expiresAt\":" + q(m.expires_at_text) +
         ",\"issuedAt\":" + q(m.issued_at_text) + ",\"minimumSystemVersion\":" + q(m.minimum_system_version) + ",\"platform\":" + q(m.platform) +
         ",\"product\":" + q(m.product) + ",\"releaseNotes\":" + q(m.release_notes) + ",\"rollout\":" + rollout + ",\"schemaVersion\":1,\"sha256\":" +
         q(m.sha256) + ",\"size\":" + std::to_string(m.size) + ",\"url\":" + q(m.url) + ",\"version\":" + q(m.version) + "}";
}

Verdict Read(std::string_view envelope, const std::vector<PinnedKey>& keys, const Ed25519Verify& ed25519) {
  std::vector<Signature> signatures;
  Manifest manifest;
  if (auto refused = CheckEnvelope(envelope, &signatures, &manifest)) return Refuse(refused->result, std::move(refused->detail));
  const std::string message = CanonicalManifest(manifest);
  std::string trusted;
  bool retired = false;
  std::set<std::string> signers;
  for (const Signature& signature : signatures) {
    const auto key = std::find_if(keys.begin(), keys.end(), [&](const PinnedKey& k) { return k.key_id == signature.key_id; });
    if (key == keys.end()) continue;  // a key this browser does not pin (a newer one, say) neither helps nor hurts
    if (!ed25519 || !ed25519(message, signature.bytes, key->public_key)) return Refuse(Result::kBadSignature, signature.key_id);
    signers.insert(signature.key_id);
    if (!key->active) {
      retired = true;
    } else if (trusted.empty()) {
      trusted = signature.key_id;
    }
  }
  if (trusted.empty()) return Refuse(retired ? Result::kRetiredKey : Result::kUntrustedKey, "no signature by an active pinned key");
  // A required key is kept away from where releases are built, so whoever controls the build alone cannot update anybody.
  for (const PinnedKey& key : keys) {
    if (key.required && !signers.contains(key.key_id)) return Refuse(Result::kUntrustedKey, "not signed by the required key " + key.key_id);
  }
  Verdict verdict;
  verdict.result = Result::kAccept;
  verdict.manifest = std::move(manifest);
  verdict.key_id = std::move(trusted);
  return verdict;
}

Verdict Verify(std::string_view envelope, const std::vector<PinnedKey>& keys, const Context& context, const FileFacts* file, const Ed25519Verify& ed25519) {
  Verdict verdict = Read(envelope, keys, ed25519);
  if (verdict.result != Result::kAccept) return verdict;
  const Manifest& m = *verdict.manifest;
  const Target& want = context.expect;
  if (m.product != want.product || m.channel != want.channel || m.platform != want.platform || m.arch != want.arch) {
    return Refuse(Result::kWrongTarget, m.platform + "/" + m.arch + "/" + m.channel);
  }
  // Compared against the manifest's own bounded time, never now + the skew (which could overflow for a bad clock).
  if (m.issued_at - kClockSkew > context.now) return Refuse(Result::kNotYetValid, "issued at " + m.issued_at_text);
  if (context.now >= m.expires_at) return Refuse(Result::kExpired, "expired at " + m.expires_at_text);
  if (m.build <= context.installed_build && !context.allow_downgrade) return Refuse(Result::kRollback, "build " + std::to_string(m.build));
  if (file) {
    const Result checked = CheckFile(m, *file);
    if (checked != Result::kAccept) return Refuse(checked, "the downloaded file differs from the manifest");
  }
  return verdict;
}

Result CheckFile(const Manifest& manifest, const FileFacts& file) {
  if (file.size != manifest.size) return Result::kSizeMismatch;
  if (file.sha256 != manifest.sha256) return Result::kSha256Mismatch;
  return Result::kAccept;
}

}  // namespace crescent::update
