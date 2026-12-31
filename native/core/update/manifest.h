// Copyright 2026 Crescent Authors. MIT License.
// The signed update manifest (docs/releases.md, "Update manifest format (version 1)"): what a browser checks, in the document's order, before it
// trusts an update. The rules are those of tools/release/update_manifest.py; tests/fixtures/update-manifest-vectors.json holds both to the same
// results. C++20 and the standard library; no exceptions. Ed25519 is the host's (BoringSSL's ED25519_verify in the browser, OpenSSL in tests).
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::update {

// The result names are the document's reason codes (ReasonCode gives them as the vectors spell them).
enum class Result {
  kAccept,
  kMalformed,
  kUnknownField,
  kMissingField,
  kInvalidField,
  kBadSignature,
  kRetiredKey,
  kUntrustedKey,
  kWrongTarget,
  kNotYetValid,
  kExpired,
  kRollback,
  kSizeMismatch,
  kSha256Mismatch,
};
const char* ReasonCode(Result result);

struct PinnedKey {
  std::string key_id;
  std::array<uint8_t, 32> public_key{};
  bool active = false;    // false: retired
  bool required = false;  // active, and no update is trusted without its signature
};
// A key list in the shape of release/update-signing-keys.json: 1 or 2 active (or required) keys, up to 32 retired, unique ids and keys. Nothing when it is not one.
std::optional<std::vector<PinnedKey>> ParsePinnedKeys(std::string_view json);
// The keys this browser was built with (pinned_keys.h, generated from release/update-signing-keys.json).
std::vector<PinnedKey> BuiltInKeys();

struct Manifest {
  std::string product, version, channel, platform, arch, url, sha256, minimum_system_version, release_notes;
  std::string issued_at_text, expires_at_text;
  int64_t build = 0, size = 0;
  int64_t rollout_ten_thousandths = 0;  // rollout x 10000, exact
  int64_t issued_at = 0, expires_at = 0;  // seconds since 1970
};

// The signed bytes of a manifest that passed the field rules: its members in their fixed order, no general RFC 8785 library needed.
std::string CanonicalManifest(const Manifest& manifest);

// True only when `signature` is the pure Ed25519 (RFC 8032) signature of `message` under `public_key`.
using Ed25519Verify = std::function<bool(std::string_view message, const std::array<uint8_t, 64>& signature, const std::array<uint8_t, 32>& public_key)>;

struct Target {
  std::string product, channel, platform, arch;
};
struct Context {
  Target expect;
  int64_t now = 0;              // seconds since 1970
  int64_t installed_build = 0;
  bool allow_downgrade = false;  // the user explicitly asked for an older build
};
struct FileFacts {
  int64_t size = 0;
  std::string sha256;  // 64 lowercase hex digits
};

struct Verdict {
  Result result = Result::kMalformed;
  std::string detail;
  // Both set only when the result is kAccept.
  std::optional<Manifest> manifest;
  std::string key_id;
};

// Steps 1 and 2: the envelope, the fields, the signatures.
Verdict Read(std::string_view envelope, const std::vector<PinnedKey>& keys, const Ed25519Verify& ed25519);
// Steps 1 to 5, and step 6 when `file` is given (null before the download).
Verdict Verify(std::string_view envelope, const std::vector<PinnedKey>& keys, const Context& context, const FileFacts* file, const Ed25519Verify& ed25519);
// Step 6 alone: a downloaded file against an accepted manifest.
Result CheckFile(const Manifest& manifest, const FileFacts& file);

// Seconds since 1970 of a UTC time "YYYY-MM-DDTHH:MM:SSZ" (a real date, year 2020 or later).
std::optional<int64_t> ParseTime(std::string_view text);
// True for a URL by the manifest's own rule: https, a lowercase host with a dot, no credentials or fragment.
bool ValidManifestUrl(std::string_view url);
// Canonical padded base64 of exactly N bytes.
bool DecodeBase64(std::string_view text, std::array<uint8_t, 32>* out);
bool DecodeBase64(std::string_view text, std::array<uint8_t, 64>* out);

}  // namespace crescent::update
