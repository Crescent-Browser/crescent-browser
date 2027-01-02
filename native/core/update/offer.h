// Copyright 2026 Crescent Authors. MIT License.
// What to do with a manifest that passed manifest.h: offer it or not. Newer than what is installed, an operating system that is new enough, and
// the installation's place in the staged rollout (docs/releases.md "Verification": the suggested client rule). C++20, standard library only.
#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "native/core/update/manifest.h"
#include "native/core/update/version.h"

namespace crescent::update {

// What the running app knows of itself.
struct Installed {
  Version version;       // CFBundleShortVersionString
  int64_t build = 0;     // the manifest build number of the release it came from; 0 when it does not know it
};

enum class Offer {
  kOffer,
  kNotNewer,       // the same release or an older one
  kSystemTooOld,   // the operating system is older than minimumSystemVersion: not offered, and not an error
  kOutsideRollout, // this installation's bucket is not in the rollout yet (rollout 0 pauses it)
};

// A bucket in [0, 2^64): the first 8 bytes, big-endian, of SHA-256(salt || version). The salt is a per-installation random string that stays on the
// device and never syncs.
uint64_t RolloutBucket(std::string_view salt, std::string_view version);
// bucket / 2^64 < rollout, with rollout k / 10000, in exact integers.
bool InRollout(uint64_t bucket, int64_t rollout_ten_thousandths);

// "Newer": a higher MAJOR.MINOR.PATCH; or the same one with a higher build when the installed build is known. `system_version` is the running
// macOS ("26.1" or "15.4.1") or Windows ("10.0.26100").
Offer Decide(const Manifest& manifest, const Installed& installed, std::string_view system_version, std::string_view salt);

// What a fetched manifest comes to, deciding "is it newer" before "is it in date": a signed manifest that is not newer than this app (or needs a
// newer system, or is not in this installation's rollout yet) is "not offered" even when its time is out (an old release's manifest has long
// expired; that is no news and no error). Only a manifest that would be offered goes on to the time and rollback rules of Verify().
struct Evaluation {
  enum class Kind { kOffer, kNotOffered, kRefused } kind = Kind::kRefused;
  Verdict verdict;                 // kOffer: accepted, with the manifest; kRefused: why not
  Offer offer = Offer::kNotNewer;  // kNotOffered: which case
};
Evaluation Evaluate(std::string_view envelope, const std::vector<PinnedKey>& keys, const Context& context, const Installed& installed,
                    std::string_view system_version, std::string_view salt, const Ed25519Verify& ed25519);

// A user-facing line for each case ("" for kOffer).
const char* OfferReason(Offer offer);

}  // namespace crescent::update
