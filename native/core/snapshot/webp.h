// Copyright 2026 Crescent Authors. MIT License.
// The snapshot writer's WebP encoder over libwebp (docs/page-snapshots.md, decision 7): lossy for photos, lossless for graphics. Built where libwebp is
// present: the phone, which vendors it at the revision Chromium ships, and the CMake build. The desktop encodes with Skia's copy of the same libwebp.
#pragma once

#include "native/core/snapshot/snapshot.h"

namespace crescent::snapshot {

// The settings both apps use, so a snapshot looks the same whichever device took it. They are Skia's (SkWebpEncoderImpl.cpp), which the desktop
// encodes with: lossy at method 3 from YUV, lossless at method 0 from ARGB with this effort as libwebp's quality.
inline constexpr int kLossyMethod = 3;
inline constexpr int kLosslessMethod = 0;
inline constexpr int kLosslessEffort = 75;

class WebpEncoder : public Encoder {
 public:
  bool Encode(const Image& image, int width, int quality, bool lossless, Encoded* out) override;
};

}  // namespace crescent::snapshot
