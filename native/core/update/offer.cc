// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/update/offer.h"

#include "native/core/update/sha256.h"

namespace crescent::update {

uint64_t RolloutBucket(std::string_view salt, std::string_view version) {
  Sha256 hash;
  hash.Update(salt);
  hash.Update(version);
  const auto digest = hash.Finish();
  uint64_t bucket = 0;
  for (int i = 0; i < 8; ++i) bucket = (bucket << 8) | digest[static_cast<size_t>(i)];
  return bucket;
}

bool InRollout(uint64_t bucket, int64_t k) {
  if (k <= 0) return false;
  if (k >= 10000) return true;
  // bucket / 2^64 < k / 10000  <=>  bucket < ceil(k * 2^64 / 10000). 2^64 = 1844674407370955 * 10000 + 1616.
  constexpr uint64_t kQuotient = 1844674407370955ull, kRemainder = 1616;
  const auto uk = static_cast<uint64_t>(k);
  const uint64_t threshold = uk * kQuotient + (uk * kRemainder + 9999) / 10000;
  return bucket < threshold;
}

Offer Decide(const Manifest& manifest, const Installed& installed, std::string_view system_version, std::string_view salt) {
  const auto version = ParseVersion(manifest.version);
  if (!version) return Offer::kNotNewer;
  const bool newer = *version > installed.version || (*version == installed.version && installed.build > 0 && manifest.build > installed.build);
  if (!newer) return Offer::kNotNewer;
  const auto minimum = ParseSystemVersion(manifest.minimum_system_version);
  const auto running = ParseSystemVersion(system_version);
  if (!minimum || !running || *running < *minimum) return Offer::kSystemTooOld;
  if (!InRollout(RolloutBucket(salt, manifest.version), manifest.rollout_ten_thousandths)) return Offer::kOutsideRollout;
  return Offer::kOffer;
}

const char* OfferReason(Offer offer) {
  switch (offer) {
    case Offer::kOffer: return "";
    case Offer::kNotNewer: return "Crescent Browser is up to date";
    case Offer::kSystemTooOld: return "A newer Crescent Browser needs a newer macOS than this one";
    case Offer::kOutsideRollout: return "Crescent Browser is up to date";
  }
  return "";
}

}  // namespace crescent::update
