// Copyright 2026 Crescent Authors. MIT License.
// The signed description of the current blocking pack (docs/plans/blocking-pack.md, "The manifest"): which file to download, and which older packs a device must drop.
// It is what `tools/release/blocking_pack_manifest.py` writes. The pack itself is a CRX file with a signature of its own, by another key.
//
//   {"payload": "<base64 of the manifest's bytes>", "signatures": [{"keyId": "...", "signature": "<base64, 64 bytes>"}]}
//
// The signature covers the manifest's bytes as they were written, so nothing is serialized again to check it. Not the filter-list manifest
// (native/core/filter_list), whose format the phone shares and which only names data.
// C++20 and the standard library, on the update core's strict JSON reader, keys and version rules; Ed25519 is the host's.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/update/manifest.h"

namespace crescent::blocking_pack {

inline constexpr size_t kMaxEnvelopeBytes = 64 * 1024;
inline constexpr int64_t kMaxPackBytes = 64 * 1024 * 1024;

struct Manifest {
  int64_t sequence = 0;  // never goes down
  std::string pack_id;   // the extension's id
  std::string version;   // the extension's version, 1 to 4 numbers
  std::string url;
  int64_t size = 0;
  std::string sha256;           // 64 lowercase hex digits
  std::string min_app_version;  // MAJOR.MINOR.PATCH
  std::vector<std::string> revoked;  // versions a device must not use; `version` itself may be one
};

enum class Result {
  kAccept,
  kMalformed,
  kInvalidField,
  kUntrustedKey,
  kBadSignature,
  kWrongPack,  // another extension's
  kNeedsNewerApp,
  kRollback,  // a sequence below the last one accepted
};
const char* ReasonCode(Result result);

struct Device {
  std::string pack_id;
  std::string app_version;
  int64_t last_sequence = 0;
};
struct Verdict {
  Result result = Result::kMalformed;
  std::optional<Manifest> manifest;  // only when accepted
};
// Envelope, signature, fields, pack, sequence, app version, in that order. No clock: an old manifest keeps the pack in use, it never takes it away.
Verdict Verify(std::string_view envelope, const std::vector<update::PinnedKey>& keys, const Device& device, const update::Ed25519Verify& ed25519);

// An extension's version compared number by number, missing ones being 0. Nothing when either is not 1 to 4 numbers of at most 9 digits.
std::optional<int> CompareVersions(std::string_view a, std::string_view b);

enum class Step {
  kKeep,      // nothing to do
  kDownload,  // fetch the named pack and use it
  kDrop,      // the pack in use is revoked and nothing newer is named: remove it, and use the blocker in the app
};
// What an accepted manifest asks of a device whose pack in use is `installed` (empty: none). A pack in use is only ever replaced by a newer one (Chromium refuses the
// rest). So a recall either names a new version with older contents, which replaces the bad one at once; or revokes the bad one and names an older version, which is
// installed at the next check after the bad one is gone; or revokes the version it names itself, which means that there is no pack to use.
Step NextStep(const Manifest& manifest, std::string_view installed);

}  // namespace crescent::blocking_pack
