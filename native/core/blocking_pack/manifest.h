// Copyright 2026 Crescent Authors. MIT License.
// The signed description of the current blocking pack (docs/plans/blocking-pack.md, "The manifest"): which pack to use, and where its file is.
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

// The pack every browser should be using.
struct Pack {
  std::string version;  // the extension's version, 1 to 4 numbers
  std::string url;
  int64_t size = 0;
  std::string sha256;  // 64 lowercase hex digits
};
struct Manifest {
  int64_t sequence = 0;         // never goes down; a pack may
  std::string pack_id;          // the extension's id
  std::string min_app_version;  // MAJOR.MINOR.PATCH
  std::optional<Pack> pack;     // none: use no pack, whichever is installed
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

// An extension's version compared number by number, missing ones being 0. Nothing when either is not 1 to 4 numbers of at most 9
// digits, without leading zeros (Chromium does not take those for a version).
std::optional<int> CompareVersions(std::string_view a, std::string_view b);

// What this computer holds, as the one file that says so (`pack.json`): the last manifest that was carried out and, unless that was "no pack", the file it named. One
// file, replaced whole, so that the pack in use and the sequence that protects it from being taken back never disagree.
//   {"sequence": 7, "version": "2026.1223.1", "file": "pack-2026.1223.1-7.crx", "sha256": "..."}     or     {"sequence": 8}
struct Record {
  int64_t sequence = 0;
  std::string version, file, sha256;  // all empty: no pack
  bool has_pack() const { return !file.empty(); }
};
std::string WriteRecord(const Record& record);
// Nothing when it is not one. `file` is a plain name ending in .crx, never a path.
std::optional<Record> ReadRecord(std::string_view json);
Record RecordFor(const Manifest& manifest);

enum class Step {
  kKeep,      // the record already says what the manifest says
  kRefuse,    // other contents under the version that is here: a version is one set of contents for good, or Profiles that have it would keep the old ones
  kNote,      // the same pack, or none as before, under a newer sequence: write the record
  kDownload,  // fetch the named pack, then write the record
  kDrop,      // write a record with no pack
};
// What an accepted manifest asks of this computer. The manifest names the one pack to use, newer or older than the one here, or none: going back is an ordinary change.
// `file_here`: the file the record names exists. Without it a pack that is still wanted is fetched again.
Step NextStep(const Manifest& manifest, const Record& record, bool file_here);

}  // namespace crescent::blocking_pack
