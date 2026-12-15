// Copyright 2026 Crescent Authors. MIT License.
// The filter-list verifier against tests/fixtures/filter-list-manifest-vectors.json (every case and every selection, with OpenSSL's Ed25519), and
// what the vectors cannot carry: broken bytes, hostile nesting, every one-bit change of a good envelope, the bundled manifest's reader, and the
// pinned key list with the keys it refuses.
#include "native/core/filter_list/manifest.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <string>
#include <vector>

#include "native/core/filter_list/ed25519_openssl.h"
#include "native/core/sync/json.h"

namespace {

using crescent::filter_list::Bundled;
using crescent::filter_list::CanonicalManifest;
using crescent::filter_list::CheckFiles;
using crescent::filter_list::Device;
using crescent::filter_list::Ed25519Verify;
using crescent::filter_list::Files;
using crescent::filter_list::InUse;
using crescent::filter_list::Manifest;
using crescent::filter_list::NewEnough;
using crescent::filter_list::OpenSslEd25519Verify;
using crescent::filter_list::ParsePinnedKeys;
using crescent::filter_list::ParseTime;
using crescent::filter_list::PinnedKey;
using crescent::filter_list::Read;
using crescent::filter_list::ReadBundled;
using crescent::filter_list::ReasonCode;
using crescent::filter_list::Result;
using crescent::filter_list::SelectInUse;
using crescent::filter_list::Selection;
using crescent::filter_list::Verdict;
using crescent::filter_list::Verify;
using crescent::sync::Json;

// The vectors hold at least these many; fewer would mean the file or the reading of it is broken.
constexpr int kCases = 223;
constexpr int kSelections = 19;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what, int line) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAILED line %d: %s\n", line, what.c_str());
  }
}
#define CHECK(x) Check((x), #x, __LINE__)
#define CHECK_CASE(x, name) Check((x), std::string(#x) + " in " + (name), __LINE__)

const std::string& Text(const Json& object, const char* key) {
  static const std::string kNone;
  const Json* value = object.Get(key);
  Check(value && value->is_string(), std::string("a string member ") + key, __LINE__);
  return value && value->is_string() ? value->as_string() : kNone;
}

int64_t Number(const Json& object, const char* key) {
  const Json* value = object.Get(key);
  Check(value && value->is_int(), std::string("a number member ") + key, __LINE__);
  return value && value->is_int() ? value->as_int() : 0;
}

// A JSON file of the repository; a null value when it cannot be read.
Json ReadJson(const char* path) {
  std::ifstream stream(path, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  if (text.empty()) {
    Check(false, std::string("cannot read ") + path, __LINE__);
    return Json();
  }
  crescent::sync::ParseOptions options;
  options.strict_keys = false;  // the payloads and files of the vectors are keyed by URL
  return crescent::sync::ParseJson(text, options);
}

std::string Envelope(const Json& item) {
  std::string envelope = Text(item, "envelope");
  if (const Json* pad = item.Get("padEnvelopeTo")) {
    const size_t length = static_cast<size_t>(pad->as_int());
    if (envelope.size() < length) envelope.append(length - envelope.size(), ' ');
  }
  return envelope;
}

void Cases(const Json& cases, const std::vector<PinnedKey>& keys) {
  int ran = 0;
  std::set<std::string> answered;
  for (const Json& item : cases.items()) {
    const std::string name = Text(item, "name");
    const Json& context = *item.Get("context");
    Device device;
    device.format = Text(context, "format");
    device.app_version = Text(context, "appVersion");
    device.current_sequence = Number(context, "currentSequence");
    const auto now = ParseTime(Text(context, "now"));
    CHECK_CASE(now.has_value(), name);
    device.now = now.value_or(0);
    Files files;
    const Json* downloads = context.Get("files");
    CHECK_CASE(downloads != nullptr, name);
    const bool downloaded = downloads && downloads->is_object();
    if (downloaded) {
      for (const Json::Member& file : downloads->members()) files[file.first] = {Number(file.second, "size"), Text(file.second, "sha256")};
    }
    const Verdict verdict = Verify(Envelope(item), keys, device, downloaded ? &files : nullptr, OpenSslEd25519Verify);
    const std::string expected = Text(item, "result");
    Check(ReasonCode(verdict.result) == expected, name + ": " + ReasonCode(verdict.result) + " (" + verdict.detail + "), expected " + expected, __LINE__);
    // Nothing of a refused manifest is handed on.
    CHECK_CASE(verdict.manifest.has_value() == (verdict.result == Result::kAccept), name);
    CHECK_CASE(verdict.key_id.empty() == (verdict.result != Result::kAccept), name);
    if (const Json* canonical = item.Get("canonicalManifest")) {
      CHECK_CASE(verdict.manifest && CanonicalManifest(*verdict.manifest) == canonical->as_string(), name);
    }
    answered.insert(expected);
    ++ran;
  }
  CHECK(ran == static_cast<int>(cases.items().size()));
  CHECK(ran >= kCases);
  CHECK(answered.size() == 15);  // accept and the fourteen codes a manifest and its files can earn
  std::printf("%d cases\n", ran);
}

void Selections(const Json& selections, const std::vector<PinnedKey>& keys) {
  int ran = 0;
  for (const Json& item : selections.items()) {
    const std::string name = Text(item, "name");
    const auto bundled = ReadBundled(Text(item, "bundled"));
    CHECK_CASE(bundled && bundled->format == Text(item, "format"), name);
    Verdict downloaded;
    const Json* download = item.Get("downloaded");
    CHECK_CASE(download != nullptr, name);
    if (download && download->is_string()) {
      // A stored download is read as what it is: refusing one of another format is the choice's part.
      const Json envelope = crescent::sync::ParseJson(download->as_string());
      downloaded = Read(download->as_string(), keys, Text(*envelope.Get("manifest"), "format"), OpenSslEd25519Verify);
      CHECK_CASE(downloaded.manifest.has_value(), name);
    }
    if (!bundled) continue;
    const Selection selection = SelectInUse(*bundled, downloaded.manifest ? &*downloaded.manifest : nullptr, Text(item, "appVersion"));
    CHECK_CASE((selection.in_use == InUse::kDownloaded ? "downloaded" : "bundled") == Text(item, "inUse"), name);
    CHECK_CASE(selection.delete_downloaded == item.Get("deleteDownloaded")->as_bool(), name);
    ++ran;
  }
  CHECK(ran == static_cast<int>(selections.items().size()));
  CHECK(ran >= kSelections);
  std::printf("%d selections\n", ran);
}

void BeyondTheVectors(const Json& valid, const std::vector<PinnedKey>& keys) {
  const std::string envelope = Text(valid, "envelope");
  Device device{"wkcontentrulelist-1", "1.0.0", 16, *ParseTime("2026-12-09T00:00:00Z")};
  auto answer = [&](const std::string& data, const Ed25519Verify& ed25519) {
    return Verify(data, keys, device, nullptr, ed25519).result;
  };
  CHECK(answer(envelope, OpenSslEd25519Verify) == Result::kAccept);
  // A verifier that says no, or none at all, accepts nothing.
  CHECK(answer(envelope, [](std::string_view, const auto&, const auto&) { return false; }) == Result::kBadSignature);
  CHECK(answer(envelope, Ed25519Verify()) == Result::kBadSignature);
  CHECK(Verify(envelope, {}, device, nullptr, OpenSslEd25519Verify).result == Result::kUntrustedKey);
  // A format no device has is nobody's.
  CHECK(Read(envelope, keys, "wkcontentrulelist-2", OpenSslEd25519Verify).result == Result::kWrongFormat);

  // Containers nest at most 64 deep.
  auto nested = [](size_t depth) { return "{\"x\":" + std::string(depth, '[') + std::string(depth, ']') + "}"; };
  CHECK(answer(nested(64), OpenSslEd25519Verify) == Result::kUnknownField);
  CHECK(answer(nested(65), OpenSslEd25519Verify) == Result::kMalformed);

  const std::vector<std::string> broken = {
      "",
      std::string("\0", 1),
      envelope + std::string("\0", 1),
      "\"\xff\"",
      "\"\xc0\xaf\"",                  // an overlong '/'
      "{\"manifest\":\"\xed\xa0\x80\"}",  // a surrogate written as bytes
      std::string(60000, '['),
      "{\"manifest\":" + std::string(200, '[') + std::string(200, ']') + ",\"signatures\":[]}",
      std::string(5000, '1'),
      "{\"a\":1,}",
      "[1,]",
      "{\"a\" 1}",
      "01",
      "1.",
      "-",
      "tru",
      "\"\\x\"",
      "\"\\u12\"",
      "\"unterminated",
      "\"\t\"",
  };
  for (size_t i = 0; i < broken.size(); ++i) {
    Check(answer(broken[i], OpenSslEd25519Verify) == Result::kMalformed, "broken input " + std::to_string(i) + " is malformed", __LINE__);
  }
  // Cut short anywhere, or one bit changed anywhere, it is never accepted.
  size_t accepted = 0;
  for (size_t length = 0; length < envelope.size(); ++length) {
    accepted += answer(envelope.substr(0, length), OpenSslEd25519Verify) == Result::kAccept;
  }
  CHECK(accepted == 0);
  for (size_t at = 0; at < envelope.size(); ++at) {
    for (int bit = 0; bit < 8; ++bit) {
      std::string changed = envelope;
      changed[at] = static_cast<char>(changed[at] ^ (1 << bit));
      accepted += answer(changed, OpenSslEd25519Verify) == Result::kAccept;
    }
  }
  CHECK(accepted == 0);

  const Verdict good = Verify(envelope, keys, device, nullptr, OpenSslEd25519Verify);
  CHECK(good.manifest.has_value());
  if (good.manifest) {
    const Manifest& manifest = *good.manifest;
    Files files;
    CHECK(CheckFiles(manifest, files) == Result::kSizeMismatch);
    for (const auto& list : manifest.lists) files[list.url] = {list.size, list.sha256};
    CHECK(CheckFiles(manifest, files) == Result::kAccept);
    files[manifest.lists.back().url].sha256 = std::string(64, '0');
    CHECK(CheckFiles(manifest, files) == Result::kSha256Mismatch);
    CHECK(manifest.issued_at == *ParseTime("2026-12-08T00:00:00Z"));
    CHECK(manifest.expires_at - manifest.issued_at == 30 * 86400);
    // The clock is the caller's: a value near either end of int64 is an answer, never signed overflow (undefined behaviour).
    constexpr int64_t kMax = std::numeric_limits<int64_t>::max(), kMin = std::numeric_limits<int64_t>::min();
    auto at = [&](int64_t now) {
      Device other_clock = device;
      other_clock.now = now;
      return Verify(envelope, keys, other_clock, nullptr, OpenSslEd25519Verify).result;
    };
    for (const int64_t now : {kMax, kMax - 1, kMax - 299, kMax - 300, kMax - 301, kMax - 86400}) {
      Check(at(now) == Result::kExpired, "a clock at " + std::to_string(now) + " finds the manifest expired", __LINE__);
    }
    for (const int64_t now : {kMin, kMin + 1, int64_t{-1}, int64_t{0}}) {
      Check(at(now) == Result::kNotYetValid, "a clock at " + std::to_string(now) + " finds the manifest not yet valid", __LINE__);
    }
    // The skew is five minutes either side of the issue time, exactly as before.
    CHECK(at(manifest.issued_at - 301) == Result::kNotYetValid);
    CHECK(at(manifest.issued_at - 300) == Result::kAccept);
    CHECK(at(manifest.issued_at) == Result::kAccept);
    CHECK(at(manifest.expires_at - 1) == Result::kAccept);
    CHECK(at(manifest.expires_at) == Result::kExpired);
    Manifest other = manifest;
    other.format = "chromium-dnr-1";
    other.sequence = 99;
    const Selection selection = SelectInUse(Bundled{manifest.format, manifest.sequence}, &other, "1.0.0");
    CHECK(selection.in_use == InUse::kBundled && !selection.delete_downloaded);
  }

  // The bundled manifest: two members are read, and nothing is verified.
  const auto bundled = ReadBundled("{\"format\":\"x\",\"sequence\":4.0,\"other\":true}");
  CHECK(bundled && bundled->format == "x" && bundled->sequence == 4);
  const std::vector<std::string> unreadable = {
      "",
      "{}",
      "[]",
      "not json",
      "{\"format\":1,\"sequence\":1}",
      "{\"format\":\"x\"}",
      "{\"sequence\":1}",
      "{\"format\":\"x\",\"sequence\":0}",
      "{\"format\":\"x\",\"sequence\":true}",
      "{\"format\":\"x\",\"sequence\":1.5}",
      "{\"format\":\"x\",\"sequence\":\"1\"}",
      "{\"format\":\"x\",\"sequence\":9007199254740992.0}",
      "{\"format\":\"x\",\"format\":\"x\",\"sequence\":1}",
      std::string(100000, '['),
      "\xff",
  };
  for (size_t i = 0; i < unreadable.size(); ++i) {
    Check(!ReadBundled(unreadable[i]), "bundled input " + std::to_string(i) + " is unreadable", __LINE__);
  }

  CHECK(ParseTime("2020-01-01T00:00:00Z") == 1577836800);
  CHECK(ParseTime("2026-12-31T23:59:59Z") == 1798761599);
  CHECK(ParseTime("2028-02-29T00:00:00Z") == 1835395200);
  CHECK(ParseTime("2100-03-01T00:00:00Z") == 4107542400);
  for (const char* bad : {"2019-12-31T23:59:59Z", "2100-02-29T00:00:00Z", "2026-13-01T00:00:00Z", "2026-00-01T00:00:00Z",
                          "2026-04-31T00:00:00Z", "2026-12-01T24:00:00Z", "2026-12-01T00:60:00Z", "2026-12-01T00:00:60Z",
                          "2026-12-01 00:00:00Z", "2026-12-01T00:00:00", "2026-12-01T00:00:00+00:00", ""}) {
    Check(!ParseTime(bad), std::string("not a time: ") + bad, __LINE__);
  }

  for (const char* version : {"", "1.0-beta", "v1", "1.0.0.0.0", "1..0", "1.", "1234567890"}) {
    Check(!NewEnough(version, "0.0.0"), std::string("not an app version: ") + version, __LINE__);
  }
  CHECK(NewEnough("1", "1.0.0"));
  CHECK(NewEnough("1.0", "1.0.0"));
  CHECK(NewEnough("1.0.0.5", "1.0.0"));
  CHECK(NewEnough("1.10.0", "1.9.0"));
  CHECK(!NewEnough("0.9.9", "1.0.0"));
}

std::string KeyEntry(const std::string& id, const std::string& material, const std::string& status) {
  return "{\"keyId\":\"" + id + "\",\"publicKey\":\"" + material + "\",\"status\":\"" + status + "\"}";
}

std::string KeyFile(const std::string& entries) { return "{\"schemaVersion\":1,\"keys\":[" + entries + "]}"; }

// 32 bytes that are nobody's key: a loader reads only their spelling.
std::string Material(char first) { return std::string(1, first) + std::string(42, 'A') + "="; }

void PinnedKeys(const Json& list) {
  const std::string all = crescent::sync::CanonicalJson(list);
  // The vectors' keys are test keys: only a test may load them.
  CHECK(!ParsePinnedKeys(all).has_value());
  CHECK(ParsePinnedKeys(all, true).has_value());
  const std::string key = Material('B');
  const std::string next = Material('C');
  const auto pinned = ParsePinnedKeys(KeyFile(KeyEntry("crescent-lists-1", key, "active") + "," + KeyEntry("crescent-lists-2", next, "retired")));
  CHECK(pinned && pinned->size() == 2 && pinned->at(0).active && !pinned->at(1).active);
  CHECK(!ParsePinnedKeys(KeyFile(KeyEntry("test-only-x", key, "active"))));
  CHECK(ParsePinnedKeys(KeyFile(KeyEntry("test-only-x", key, "active")), true).has_value());
  CHECK(!ParsePinnedKeys(KeyFile("")));
  CHECK(!ParsePinnedKeys(KeyFile(KeyEntry("a", key, "retired"))));
  CHECK(!ParsePinnedKeys(KeyFile(KeyEntry("a", key, "revoked"))));
  CHECK(!ParsePinnedKeys(KeyFile(KeyEntry("A", key, "active"))));
  CHECK(!ParsePinnedKeys(KeyFile(KeyEntry("a", key.substr(0, 43), "active"))));
  CHECK(!ParsePinnedKeys(KeyFile(KeyEntry("a", "AAAA", "active"))));
  CHECK(!ParsePinnedKeys(KeyFile(KeyEntry("a", key, "active") + "," + KeyEntry("a", next, "active"))));
  CHECK(!ParsePinnedKeys(KeyFile(KeyEntry("a", key, "active") + "," + KeyEntry("b", key, "active"))));
  CHECK(!ParsePinnedKeys(KeyFile(KeyEntry("a", key, "active") + ",1")));
  CHECK(!ParsePinnedKeys(KeyFile("{\"keyId\":\"a\",\"publicKey\":\"" + key + "\",\"status\":\"active\",\"testOnly\":false}")));
  CHECK(!ParsePinnedKeys("{\"schemaVersion\":2,\"keys\":[" + KeyEntry("a", key, "active") + "]}"));
  CHECK(!ParsePinnedKeys("{\"schemaVersion\":true,\"keys\":[" + KeyEntry("a", key, "active") + "]}"));
  CHECK(!ParsePinnedKeys("{\"keys\":[" + KeyEntry("a", key, "active") + "]}"));
  CHECK(!ParsePinnedKeys("[]"));
  CHECK(!ParsePinnedKeys("not json"));
  // Five keys are one too many, whatever they are.
  std::string four, five;
  for (char c = 'B'; c <= 'F'; ++c) {
    five += (five.empty() ? "" : ",") + KeyEntry(std::string(1, static_cast<char>(c - 'A' + 'a')), Material(c), "active");
    if (c == 'E') four = five;
  }
  CHECK(ParsePinnedKeys(KeyFile(four)).has_value());
  CHECK(!ParsePinnedKeys(KeyFile(five)));
}

// A published test key or an app-update key stays refused under any id.
void RefusedPublicKeys(const Json& vector_keys) {
  auto renamed = [](const Json& entry) { return KeyFile(KeyEntry("crescent-lists-1", Text(entry, "publicKey"), "active")); };
  int tested = 0;
  const Json update_vectors = ReadJson(CRESCENT_UPDATE_VECTORS);
  for (const Json* keys : {&vector_keys, update_vectors.Get("keys")}) {
    for (const Json& entry : keys->Get("keys")->items()) {
      CHECK(!ParsePinnedKeys(renamed(entry)));
      CHECK(ParsePinnedKeys(renamed(entry), true).has_value());
      ++tested;
    }
  }
  CHECK(tested >= 5);
  const Json update_keys = ReadJson(CRESCENT_UPDATE_KEYS);
  int app = 0;
  for (const Json& entry : update_keys.Get("keys")->items()) {
    CHECK(!ParsePinnedKeys(renamed(entry)));
    CHECK(!ParsePinnedKeys(renamed(entry), true));
    ++app;
  }
  CHECK(app >= 1);
}

}  // namespace

int main() {
  const Json vectors = ReadJson(CRESCENT_FILTER_LIST_VECTORS);
  if (!vectors.is_object()) return 1;
  const auto keys = ParsePinnedKeys(crescent::sync::CanonicalJson(*vectors.Get("keys")), true);
  if (!keys) {
    std::fprintf(stderr, "the vectors' keys do not load\n");
    return 1;
  }
  const Json& cases = *vectors.Get("cases");
  Cases(cases, *keys);
  Selections(*vectors.Get("selection"), *keys);
  const Json* valid = nullptr;
  for (const Json& item : cases.items()) {
    if (Text(item, "name") == "valid") valid = &item;
  }
  CHECK(valid != nullptr);
  if (valid) BeyondTheVectors(*valid, *keys);
  PinnedKeys(*vectors.Get("keys"));
  RefusedPublicKeys(*vectors.Get("keys"));
  std::printf("crescent_filter_list: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
