// Copyright 2026 Crescent Authors. MIT License.
// The signed filter-list manifest (docs/plans/filter-list-updates.md): what a device checks on a downloaded manifest and its files, and which lists it
// uses. The manifest an app ships for its own lists is not verified: the app's code signature protects it.
// C++20 and the standard library, no exceptions; Ed25519 is the host's (ed25519_openssl.h: OpenSSL 3 or BoringSSL). It gives the results of
// tests/fixtures/filter-list-manifest-vectors.json, as tools/release/filter_list_manifest.py does. Nothing fetches, compiles or installs lists yet, and
// no browser code calls this.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::filter_list {

// The plan's reason codes that a manifest and its files can earn. Its compile-failed is the installer's, for a list that does not compile; it names
// stale as well, without saying when.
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
  kWrongFormat,
  kNotYetValid,
  kExpired,  // a soft failure: keep the lists in use and say they were not updated
  kRollback,
  kSizeMismatch,
  kSha256Mismatch,
};
// "accept", or the reason code as the vectors spell it.
const char* ReasonCode(Result result);

struct PinnedKey {
  std::string key_id;
  std::array<uint8_t, 32> public_key{};
  bool active = false;  // false: retired
};
// A pinned key list, with the shape and rules of the update keys (docs/releases.md). Nothing when it is not one, when it holds an app-update key
// (which never signs lists), or, unless `allow_test_only`, a test key: an id beginning "test-only-", or a public key of either format's conformance
// vectors under any id (refused_keys.h). A browser's keys come through here.
std::optional<std::vector<PinnedKey>> ParsePinnedKeys(std::string_view json, bool allow_test_only = false);

struct Source {
  std::string name, licence, url;
};
struct List {
  std::string name;  // "ads", "trackers" or "cookie-banners"; it may repeat
  std::string url;
  std::string sha256;  // 64 lowercase hex digits
  int64_t size = 0;
  int64_t rule_count = 0;
  std::vector<Source> sources;
};
struct Manifest {
  std::string type, format, min_app_version, issued_at_text, expires_at_text;
  int64_t sequence = 0;
  int64_t issued_at = 0, expires_at = 0;  // seconds since 1970
  std::vector<List> lists;
};

// The signed bytes of a manifest that passed the field rules: its members written in their fixed order, so no general RFC 8785 library is needed.
std::string CanonicalManifest(const Manifest& manifest);

// True only when `signature` is the pure Ed25519 (RFC 8032) signature of `message` under `public_key`.
using Ed25519Verify = std::function<bool(std::string_view message, const std::array<uint8_t, 64>& signature, const std::array<uint8_t, 32>& public_key)>;

struct Verdict {
  Result result = Result::kMalformed;
  std::string detail;
  // Both set only when the result is kAccept.
  std::optional<Manifest> manifest;
  std::string key_id;
};

// Envelope, fields, signature, type and format of a downloaded manifest: also how a device reads a download it stored earlier, before SelectInUse.
// No clock, app version or sequence.
Verdict Read(std::string_view envelope, const std::vector<PinnedKey>& keys, std::string_view device_format, const Ed25519Verify& ed25519);

struct Device {
  std::string format;            // the format this device takes
  std::string app_version;       // "1.0" is 1.0.0
  int64_t current_sequence = 0;  // of the lists in use
  int64_t now = 0;               // seconds since 1970
};
struct FileFacts {
  int64_t size = 0;
  std::string sha256;  // 64 lowercase hex digits
};
using Files = std::map<std::string, FileFacts, std::less<>>;  // by list URL

// A fetched manifest, checked in the plan's order: Read, the app version, time, sequence, and the files when `files` is given (null before the
// download). Anything but kAccept leaves the lists in use as they are.
Verdict Verify(std::string_view envelope, const std::vector<PinnedKey>& keys, const Device& device, const Files* files, const Ed25519Verify& ed25519);
// Each list's file against an accepted manifest: kAccept, kSizeMismatch (also for a list without a file) or kSha256Mismatch.
Result CheckFiles(const Manifest& manifest, const Files& files);

// Whether `app_version` is at least `minimum`, number by number. A version that cannot be read satisfies nothing.
bool NewEnough(std::string_view app_version, std::string_view minimum);

// What SelectInUse needs of the manifest an app ships for its own lists.
struct Bundled {
  std::string format;
  int64_t sequence = 0;
};
// Reads it from the manifest object alone. Nothing is verified and nothing expires, for the app's own code signature protects it. Nothing is
// returned when `format` and `sequence` (1 to 2^53-1) cannot be read from strict JSON: the app was built wrong.
std::optional<Bundled> ReadBundled(std::string_view manifest);

enum class InUse { kBundled, kDownloaded };
struct Selection {
  InUse in_use = InUse::kBundled;
  bool delete_downloaded = false;
};
// Which lists are in use: the bundled ones or those of `downloaded`, a stored download's manifest as Read accepted it (or null). The higher sequence
// wins and a tie goes to the bundled one; a download of another format or that needs a newer app is ignored; one older than the bundled lists is
// deleted. Expiry plays no part: never fall back to no list.
Selection SelectInUse(const Bundled& bundled, const Manifest* downloaded, std::string_view app_version);

// Seconds since 1970 of a UTC time "YYYY-MM-DDTHH:MM:SSZ" (a real date, year 2020 or later).
std::optional<int64_t> ParseTime(std::string_view text);

}  // namespace crescent::filter_list
