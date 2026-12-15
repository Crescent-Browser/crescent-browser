// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/settings_icons.h"
#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include "base/no_destructor.h"
#include "crescent/app_icon_resources.h"
#include "crescent/settings_brand_resources.h"
#include "skia/ext/image_operations.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/image/image_skia_rep.h"
namespace crescent {
namespace {
constexpr int kMasterSize = 512;
base::span<const uint8_t> EmbeddedPng(std::string_view name) {
  for (const auto& resource : app_icons::kResources) {
    if (resource.path == name) return resource.data;
  }
  return {};
}
}
gfx::ImageSkia VpnProviderLogo(std::string_view provider) {
  static base::NoDestructor<std::map<std::string, gfx::ImageSkia, std::less<>>> cache;
  if (const auto found = cache->find(provider); found != cache->end()) return found->second;
  gfx::ImageSkia image;
  const std::string name = "vpn-" + std::string(provider) + ".png";
  for (const auto& resource : settings_brands::kResources) {
    if (resource.path != name) continue;
    const SkBitmap bitmap = gfx::PNGCodec::Decode(resource.data);
    // The PNG has twice the pixels of the size it is drawn at.
    if (!bitmap.drawsNothing()) image.AddRepresentation(gfx::ImageSkiaRep(bitmap, 2.0f));
  }
  cache->emplace(std::string(provider), image);
  return image;
}

SkBitmap DecodeAppIcon(int code) {
  const AppIconEntry* icon = FindAppIcon(code);
  if (!icon) return SkBitmap();
  return gfx::PNGCodec::Decode(EmbeddedPng(icon->resource));
}
gfx::ImageSkia BuildAppIcon(int style, int size, AppearanceMode profile_mode) {
  const SkBitmap master = DecodeAppIcon(ResolveAppIconCode(style, profile_mode));
  if (master.drawsNothing()) return gfx::ImageSkia();
  size = std::clamp(size, 16, kMasterSize);
  gfx::ImageSkia image;
  // 1x, and 2x for a Retina screen when the 512 px master has the pixels for it.
  for (const int scale : {1, 2}) {
    const int pixels = size * scale;
    if (pixels > kMasterSize) break;
    image.AddRepresentation(gfx::ImageSkiaRep(
        pixels == master.width() ? master
                                 : skia::ImageOperations::Resize(master, skia::ImageOperations::RESIZE_LANCZOS3, pixels, pixels),
        static_cast<float>(scale)));
  }
  return image;
}
}
