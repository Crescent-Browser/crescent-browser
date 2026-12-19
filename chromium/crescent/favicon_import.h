// Copyright 2026 Crescent Authors. MIT License.
// Page icons from a Chromium-family browser's "Favicons" database (Arc,
// Chrome, Dia), so imported pins show their site's icon before they are ever
// opened. Runs in the sandboxed import parser: the database arrives as bytes
// and is opened in memory, read-only; each icon is decoded there and returned
// as a bitmap, so the browser never parses the source file or its PNGs.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "base/containers/span.h"
#include "third_party/skia/include/core/SkBitmap.h"

namespace crescent {

inline constexpr size_t kMaxFaviconDatabaseBytes = 96u * 1024 * 1024;
inline constexpr size_t kMaxImportedFavicons = 4096;

struct ImportedFavicon {
  std::string page_url;
  std::string icon_url;
  SkBitmap bitmap;  // N32, at most 128 x 128.
};

// For each of `page_urls` (at most kMaxImportedFavicons are answered): the
// icon the source used for that page, else one used by another page of the
// same host. The bitmap closest to 32 px wide (preferring larger) is chosen.
// Pages with no icon are left out. An invalid database yields nothing.
std::vector<ImportedFavicon> ReadFaviconDatabase(base::span<const uint8_t> database,
                                                 const std::vector<std::string>& page_urls);

// One page icon that came as a picture of its own (Arc's sidebar icons). A PNG of 1 to 256 pixels a side (its header is read before anything is decoded), given back at most
// kPageIconSide pixels a side: an icon is drawn at 16 points. A null bitmap for anything else.
inline constexpr size_t kMaxPageIconImageBytes = 256u * 1024;
inline constexpr size_t kMaxPageIconImagesBytes = 32u * 1024 * 1024;
inline constexpr int kPageIconSide = 64;
SkBitmap DecodePageIconImage(base::span<const uint8_t> png);

// A synced site icon (SPEC 6.12): the PNG of an `icon.<img>` record, decoded here, in the sandboxed parser. The record's own rules were checked before it came (shape, canonical base64,
// hash), so what is checked here is the picture: its size before anything is decoded (kMaxSyncIconPngBytes), the signature and an IHDR that says exactly 32 x 32 (so the output is
// at most 32 x 32 x 4 bytes whatever the stream inside claims, and nothing is allocated for more), a bit depth and colour type PNG allows, and that the decoder gives back exactly
// 32 x 32. A null bitmap for anything else. Bounded work: the input is at most 3051 bytes.
inline constexpr size_t kMaxSyncIconPngBytes = 3051;
inline constexpr int kSyncIconSide = 32;
inline constexpr size_t kMaxSyncIconsPerCall = 1024;
inline constexpr size_t kMaxSyncIconBytesPerCall = 3u * 1024 * 1024;

struct SyncIconPng {
  std::string img;
  std::vector<uint8_t> png;
};
struct SyncIconBitmap {
  std::string img;
  SkBitmap bitmap;  // N32, exactly 32 x 32.
};
// The header check alone: true when `png` begins as a PNG of exactly 32 x 32 pixels with a bit depth and colour type that go together (PNG 1.2 table 11.1).
bool SyncIconHeaderOk(base::span<const uint8_t> png);
SkBitmap DecodeSyncIcon(base::span<const uint8_t> png);
// Each of `icons` that decodes (at most kMaxSyncIconsPerCall and kMaxSyncIconBytesPerCall bytes in all are looked at); the others are left out.
std::vector<SyncIconBitmap> DecodeSyncIcons(const std::vector<SyncIconPng>& icons);

}  // namespace crescent
