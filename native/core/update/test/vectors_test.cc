// Copyright 2026 Crescent Authors. MIT License.
// The update manifest verifier against tests/fixtures/update-manifest-vectors.json (RFC 8032 TEST 2, the three RFC 8785 canonicalization
// cases, and every verification case), the keys the browser pins against release/update-signing-keys.json, and the real manifest of the
// published desktop-v0.1.1 release. OpenSSL 3 is the test's Ed25519 and SHA-256 provider.
#include <openssl/evp.h>
#include <openssl/sha.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "native/core/update/json_value.h"
#include "native/core/update/manifest.h"
#include "native/core/update/offer.h"
#include "native/core/update/version.h"
#include "native/core/update/pinned_keys.h"
#include "native/core/update/sha256.h"
#include "native/core/update/test/check.h"

using namespace crescent::update;
using namespace crescent::update::test;
using json::Value;

namespace {

bool OpenSslVerify(std::string_view message, const std::array<uint8_t, 64>& signature, const std::array<uint8_t, 32>& public_key) {
  EVP_PKEY* key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, public_key.data(), public_key.size());
  EVP_MD_CTX* context = EVP_MD_CTX_new();
  const bool verified = key && context && EVP_DigestVerifyInit(context, nullptr, nullptr, nullptr, key) == 1 &&
                        EVP_DigestVerify(context, signature.data(), signature.size(), reinterpret_cast<const uint8_t*>(message.data()), message.size()) == 1;
  EVP_MD_CTX_free(context);
  EVP_PKEY_free(key);
  return verified;
}

std::vector<uint8_t> FromHex(const std::string& hex) {
  std::vector<uint8_t> out;
  for (size_t i = 0; i + 1 < hex.size(); i += 2) out.push_back(static_cast<uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
  return out;
}

// --- a small RFC 8785 canonicalizer, for the vectors only ------------------------------------------------------------

std::u16string ToUtf16(const std::string& s) {
  std::u16string out;
  for (size_t i = 0; i < s.size();) {
    const auto c = static_cast<unsigned char>(s[i]);
    uint32_t cp;
    size_t extra;
    if (c < 0x80) { cp = c; extra = 0; }
    else if (c < 0xE0) { cp = c & 0x1F; extra = 1; }
    else if (c < 0xF0) { cp = c & 0x0F; extra = 2; }
    else { cp = c & 0x07; extra = 3; }
    for (size_t k = 1; k <= extra; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
    i += extra + 1;
    if (cp >= 0x10000) {
      cp -= 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
    } else {
      out.push_back(static_cast<char16_t>(cp));
    }
  }
  return out;
}

// ECMAScript Number::toString (RFC 8785 section 3.2.2.3).
std::string EsNumber(double v) {
  if (v == 0) return "0";
  std::string sign = v < 0 ? "-" : "";
  v = std::fabs(v);
  char buffer[64];
  const auto result = std::to_chars(buffer, buffer + sizeof(buffer), v, std::chars_format::scientific);
  const std::string text(buffer, result.ptr);  // d[.ddd]e[+-]xx
  const size_t e = text.find('e');
  std::string digits;
  for (size_t i = 0; i < e; ++i) if (text[i] != '.') digits.push_back(text[i]);
  const int exponent = std::stoi(text.substr(e + 1));
  const int k = static_cast<int>(digits.size());
  const int n = exponent + 1;
  if (k <= n && n <= 21) return sign + digits + std::string(static_cast<size_t>(n - k), '0');
  if (0 < n && n <= 21) return sign + digits.substr(0, static_cast<size_t>(n)) + "." + digits.substr(static_cast<size_t>(n));
  if (-6 < n && n <= 0) return sign + "0." + std::string(static_cast<size_t>(-n), '0') + digits;
  const std::string tail = (n - 1 < 0 ? "-" : "+") + std::to_string(std::abs(n - 1));
  if (k == 1) return sign + digits + "e" + tail;
  return sign + digits.substr(0, 1) + "." + digits.substr(1) + "e" + tail;
}

std::string Jcs(const Value& v) {
  switch (v.type) {
    case Value::Type::kNull: return "null";
    case Value::Type::kBool: return v.boolean ? "true" : "false";
    case Value::Type::kNumber: return EsNumber(v.number);
    case Value::Type::kString: {
      std::string out = "\"";
      for (char ch : v.string) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
          case '"': out += "\\\""; break;
          case '\\': out += "\\\\"; break;
          case '\b': out += "\\b"; break;
          case '\t': out += "\\t"; break;
          case '\n': out += "\\n"; break;
          case '\f': out += "\\f"; break;
          case '\r': out += "\\r"; break;
          default:
            if (c < 0x20) {
              char buf[8];
              std::snprintf(buf, sizeof(buf), "\\u%04x", c);
              out += buf;
            } else {
              out.push_back(ch);
            }
        }
      }
      return out + "\"";
    }
    case Value::Type::kArray: {
      std::string out = "[";
      for (size_t i = 0; i < v.values.size(); ++i) out += (i ? "," : "") + Jcs(v.values[i]);
      return out + "]";
    }
    case Value::Type::kObject: {
      std::vector<size_t> order(v.keys.size());
      for (size_t i = 0; i < order.size(); ++i) order[i] = i;
      std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return ToUtf16(v.keys[a]) < ToUtf16(v.keys[b]); });
      std::string out = "{";
      for (size_t i = 0; i < order.size(); ++i) {
        Value key;
        key.type = Value::Type::kString;
        key.string = v.keys[order[i]];
        out += (i ? "," : "") + Jcs(key) + ":" + Jcs(v.values[order[i]]);
      }
      return out + "}";
    }
  }
  return "";
}

const Value& Need(const Value& object, const char* key) {
  const Value* v = object.Get(key);
  if (!v) {
    std::fprintf(stderr, "vectors file lacks %s\n", key);
    std::exit(2);
  }
  return *v;
}

std::vector<PinnedKey> KeysFrom(const Value& keys) {
  std::vector<PinnedKey> out;
  for (const Value& k : Need(keys, "keys").values) {
    PinnedKey key;
    key.key_id = Need(k, "keyId").string;
    key.required = Need(k, "status").string == "required";
    key.active = key.required || Need(k, "status").string == "active";
    if (!DecodeBase64(Need(k, "publicKey").string, &key.public_key)) std::exit(2);
    out.push_back(key);
  }
  return out;
}

void TestRfc8032(const Value& vectors) {
  const Value& v = Need(vectors, "rfc8032Test2");
  const auto pub = FromHex(Need(v, "publicKey").string), sig = FromHex(Need(v, "signature").string), msg = FromHex(Need(v, "message").string);
  std::array<uint8_t, 32> p{};
  std::array<uint8_t, 64> s{};
  std::copy(pub.begin(), pub.end(), p.begin());
  std::copy(sig.begin(), sig.end(), s.begin());
  CHECK(OpenSslVerify(std::string(msg.begin(), msg.end()), s, p));
  s[10] ^= 1;
  CHECK(!OpenSslVerify(std::string(msg.begin(), msg.end()), s, p));
}

void TestCanonicalization(const Value& vectors) {
  for (const Value& c : Need(vectors, "canonicalization").values) {
    Value input;
    CHECK(json::Parse(Need(c, "input").string, &input));
    CHECK_EQ(Jcs(input), Need(c, "canonical").string);
  }
  // The manifest's own writer for rollout agrees with RFC 8785 for every value the format allows.
  for (int k = 0; k <= 10000; ++k) {
    Manifest m;
    m.rollout_ten_thousandths = k;
    const std::string text = CanonicalManifest(m);
    const size_t at = text.find("\"rollout\":") + 10;
    const std::string written = text.substr(at, text.find(',', at) - at);
    if (written != EsNumber(static_cast<double>(k) / 10000.0)) {
      CHECK_EQ(written, EsNumber(static_cast<double>(k) / 10000.0));
      break;
    }
  }
}

void TestCases(const Value& vectors) {
  const auto shared_keys = KeysFrom(Need(vectors, "keys"));
  size_t count = 0;
  for (const Value& c : Need(vectors, "cases").values) {
    const std::string name = Need(c, "name").string;
    const Value* own = c.Get("keys");  // a case may bring its own key list
    const auto keys = own ? KeysFrom(*own) : shared_keys;
    const Value& ctx = Need(c, "context");
    Context context;
    const auto now = ParseTime(Need(ctx, "now").string);
    CHECK(now.has_value());
    context.now = now.value_or(0);
    context.installed_build = static_cast<int64_t>(Need(ctx, "installedBuild").number);
    context.allow_downgrade = Need(ctx, "allowDowngrade").boolean;
    const Value& expect = Need(ctx, "expect");
    context.expect = {Need(expect, "product").string, Need(expect, "channel").string, Need(expect, "platform").string, Need(expect, "arch").string};
    const Value& file = Need(ctx, "file");
    const FileFacts facts{static_cast<int64_t>(Need(file, "size").number), Need(file, "sha256").string};
    const Verdict verdict = Verify(Need(c, "envelope").string, keys, context, &facts, OpenSslVerify);
    const std::string want = Need(c, "result").string;
    if (std::string(ReasonCode(verdict.result)) != want) {
      std::fprintf(stderr, "case %s: got %s (%s), want %s\n", name.c_str(), ReasonCode(verdict.result), verdict.detail.c_str(), want.c_str());
    }
    CHECK_EQ(std::string(ReasonCode(verdict.result)), want);
    // The signed bytes of a case that names them.
    if (const Value* canonical = c.Get("canonicalManifest")) {
      const Verdict read = Read(Need(c, "envelope").string, keys, OpenSslVerify);
      if (read.manifest) CHECK_EQ(CanonicalManifest(*read.manifest), canonical->string);
    }
    // Without a clock or installed build the same envelope reads as it verifies: Read never gives a time or target result.
    const Verdict read = Read(Need(c, "envelope").string, keys, OpenSslVerify);
    CHECK(read.result != Result::kWrongTarget && read.result != Result::kExpired && read.result != Result::kRollback && read.result != Result::kSizeMismatch);
    ++count;
  }
  CHECK_EQ(count, Need(vectors, "cases").values.size());
  CHECK(count >= 33);  // none of the file's cases is skipped
}

void TestKeys(const Value& vectors) {
  // The header the browser is built with is the key file.
  const std::string json = ReadFile(CRESCENT_UPDATE_KEYS);
  const auto parsed = ParsePinnedKeys(json);
  CHECK(parsed.has_value());
  const auto built = BuiltInKeys();
  CHECK(parsed.has_value() && parsed->size() == built.size());
  if (parsed && parsed->size() == built.size()) {
    for (size_t i = 0; i < built.size(); ++i) {
      CHECK_EQ((*parsed)[i].key_id, built[i].key_id);
      CHECK((*parsed)[i].public_key == built[i].public_key);
      CHECK_EQ((*parsed)[i].active, built[i].active);
      CHECK_EQ((*parsed)[i].required, built[i].required);
    }
  }
  CHECK_EQ(built.size(), size_t{sizeof(kPinnedKeyTexts) / sizeof(kPinnedKeyTexts[0])});
  CHECK(std::any_of(built.begin(), built.end(), [](const PinnedKey& k) { return k.active; }));
  // None of the conformance vectors' throwaway keys (their seeds are published) is pinned.
  for (const PinnedKey& test_key : KeysFrom(Need(vectors, "keys"))) {
    for (const PinnedKey& pinned : built) CHECK(pinned.public_key != test_key.public_key && pinned.key_id != test_key.key_id);
  }
  std::array<uint8_t, 32> rfc{};
  const auto rfc_key = FromHex(Need(Need(vectors, "rfc8032Test2"), "publicKey").string);
  std::copy(rfc_key.begin(), rfc_key.end(), rfc.begin());
  for (const PinnedKey& pinned : built) CHECK(pinned.public_key != rfc);
  // The shape rules of a key file.
  CHECK(!ParsePinnedKeys("{}"));
  CHECK(!ParsePinnedKeys("{\"schemaVersion\":1,\"keys\":[]}"));
  CHECK(!ParsePinnedKeys("{\"schemaVersion\":2,\"keys\":[{\"keyId\":\"a\",\"publicKey\":\"kcKj7EzPilA8h6E3zPd1yp3mqJFjVUHgpUrpuxq9Gs8=\",\"status\":\"active\"}]}"));
  CHECK(!ParsePinnedKeys("{\"schemaVersion\":1,\"keys\":[{\"keyId\":\"a\",\"publicKey\":\"kcKj7EzPilA8h6E3zPd1yp3mqJFjVUHgpUrpuxq9Gs8=\",\"status\":\"retired\"}]}"));
  CHECK(!ParsePinnedKeys("{\"schemaVersion\":1,\"keys\":[{\"keyId\":\"a\",\"publicKey\":\"short\",\"status\":\"active\"}]}"));
  CHECK(!ParsePinnedKeys("{\"schemaVersion\":1,\"keys\":[{\"keyId\":\"a\",\"publicKey\":\"kcKj7EzPilA8h6E3zPd1yp3mqJFjVUHgpUrpuxq9Gs8=\",\"status\":\"active\"},"
                         "{\"keyId\":\"a\",\"publicKey\":\"SSxupvReG8QsywerXdWgirQcg8iPpe9yrxvqMl9Gu9I=\",\"status\":\"retired\"}]}"));
  CHECK(!ParsePinnedKeys("{\"schemaVersion\":1,\"keys\":[{\"keyId\":\"a\",\"publicKey\":\"kcKj7EzPilA8h6E3zPd1yp3mqJFjVUHgpUrpuxq9Gs8=\",\"status\":\"active\"},"
                         "{\"keyId\":\"b\",\"publicKey\":\"kcKj7EzPilA8h6E3zPd1yp3mqJFjVUHgpUrpuxq9Gs8=\",\"status\":\"retired\"}]}"));
  CHECK(ParsePinnedKeys("{\"schemaVersion\":1,\"keys\":[{\"keyId\":\"a\",\"publicKey\":\"kcKj7EzPilA8h6E3zPd1yp3mqJFjVUHgpUrpuxq9Gs8=\",\"status\":\"active\"},"
                        "{\"keyId\":\"b\",\"publicKey\":\"SSxupvReG8QsywerXdWgirQcg8iPpe9yrxvqMl9Gu9I=\",\"status\":\"retired\"}]}").has_value());
}

// The manifest the published desktop-v0.1.1 release carries, against the keys this browser pins.
void TestRealManifest() {
  const std::string envelope = ReadFile(std::string(CRESCENT_UPDATE_TEST_DIR) + "/desktop-v0.1.1.update.json");
  const auto keys = BuiltInKeys();
  Context context;
  context.expect = {"Crescent Browser", "stable", "macos", "arm64"};
  context.now = *ParseTime("2026-12-16T12:00:00Z");
  context.installed_build = 1;
  const FileFacts file{180502747, "f07a59cfdbac29d273974afb354afeddfe15801e3cb6ee6a01cbe032ef7b5d80"};
  const Verdict verdict = Verify(envelope, keys, context, &file, OpenSslVerify);
  CHECK_EQ(std::string(ReasonCode(verdict.result)), std::string("accept"));
  if (verdict.manifest) {
    CHECK_EQ(verdict.manifest->version, std::string("0.1.1"));
    CHECK_EQ(verdict.manifest->build, int64_t{2});
    CHECK_EQ(verdict.manifest->rollout_ten_thousandths, int64_t{10000});
    CHECK_EQ(verdict.key_id, std::string("crescent-update-key"));
  }
  Context later = context;
  later.now = *ParseTime("2027-01-14T22:48:36Z");  // the manifest's expiresAt
  CHECK_EQ(std::string(ReasonCode(Verify(envelope, keys, later, nullptr, OpenSslVerify).result)), std::string("expired"));
  // An expired manifest that is not newer than this app is "up to date", not an error; a newer one that is out of date is refused.
  {
    Installed installed;
    installed.version = *ParseVersion("0.1.1");
    installed.build = 2;
    const Evaluation old = Evaluate(envelope, keys, later, installed, "26.1", "salt", OpenSslVerify);
    CHECK(old.kind == Evaluation::Kind::kNotOffered && old.offer == Offer::kNotNewer);
    installed.version = *ParseVersion("0.1.0");
    installed.build = 1;
    const Evaluation expired = Evaluate(envelope, keys, later, installed, "26.1", "salt", OpenSslVerify);
    CHECK(expired.kind == Evaluation::Kind::kRefused && expired.verdict.result == Result::kExpired);
    const Evaluation fresh = Evaluate(envelope, keys, context, installed, "26.1", "salt", OpenSslVerify);
    CHECK(fresh.kind == Evaluation::Kind::kOffer);
    const Evaluation old_system = Evaluate(envelope, keys, context, installed, "14.0", "salt", OpenSslVerify);
    CHECK(old_system.kind == Evaluation::Kind::kNotOffered && old_system.offer == Offer::kSystemTooOld);
    CHECK(Evaluate(envelope, std::vector<PinnedKey>{}, later, installed, "26.1", "salt", OpenSslVerify).verdict.result == Result::kUntrustedKey);
    Context other = context;
    other.expect.arch = "x64";  // a wrong target is refused even when it would not be newer
    installed.version = *ParseVersion("0.1.1");
    CHECK(Evaluate(envelope, keys, other, installed, "26.1", "salt", OpenSslVerify).verdict.result == Result::kWrongTarget);
  }
  context.installed_build = 2;
  CHECK_EQ(std::string(ReasonCode(Verify(envelope, keys, context, nullptr, OpenSslVerify).result)), std::string("rollback"));
  context.installed_build = 1;
  context.expect.arch = "x64";
  CHECK_EQ(std::string(ReasonCode(Verify(envelope, keys, context, nullptr, OpenSslVerify).result)), std::string("wrong-target"));
  // One digit changed in the signed text is a bad signature, never an accept.
  std::string tampered = envelope;
  tampered.replace(tampered.find("\"build\":2"), 9, "\"build\":9");
  context.expect.arch = "arm64";
  CHECK_EQ(std::string(ReasonCode(Verify(tampered, keys, context, nullptr, OpenSslVerify).result)), std::string("bad-signature"));
  // Verified by no key at all: the vectors' throwaway keys do not vouch for it.
  CHECK_EQ(std::string(ReasonCode(Verify(envelope, std::vector<PinnedKey>{}, context, nullptr, OpenSslVerify).result)), std::string("untrusted-key"));
  // A provider that refuses everything accepts nothing.
  CHECK(Verify(envelope, keys, context, nullptr, nullptr).result == Result::kBadSignature);
  // The file facts: size first, then the digest.
  FileFacts wrong = file;
  wrong.size += 1;
  CHECK_EQ(std::string(ReasonCode(Verify(envelope, keys, context, &wrong, OpenSslVerify).result)), std::string("size-mismatch"));
  wrong = file;
  wrong.sha256[0] = wrong.sha256[0] == '0' ? '1' : '0';
  CHECK_EQ(std::string(ReasonCode(Verify(envelope, keys, context, &wrong, OpenSslVerify).result)), std::string("sha256-mismatch"));
}

void TestSha256AgainstOpenSsl() {
  std::string data;
  for (int length = 0; length < 300; ++length) {
    unsigned char want[32];
    SHA256(reinterpret_cast<const unsigned char*>(data.data()), data.size(), want);
    const auto got = Sha256Of(data);
    CHECK(std::memcmp(want, got.data(), 32) == 0);
    data.push_back(static_cast<char>(length * 7 + 3));
  }
}

}  // namespace

int main() {
  Value vectors;
  if (!json::Parse(ReadFile(CRESCENT_UPDATE_VECTORS), &vectors)) {
    std::fprintf(stderr, "cannot read the vectors\n");
    return 2;
  }
  TestRfc8032(vectors);
  TestCanonicalization(vectors);
  TestCases(vectors);
  TestKeys(vectors);
  TestRealManifest();
  TestSha256AgainstOpenSsl();
  return Finish("crescent_update_vectors_test");
}
