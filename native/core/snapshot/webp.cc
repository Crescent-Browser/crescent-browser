// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/snapshot/webp.h"

#include <webp/encode.h>

namespace crescent::snapshot {
namespace {

// libwebp is C: nothing may throw through it. A failed append fails the encode, and the picture is still freed.
int WriteTo(const uint8_t* data, size_t size, const WebPPicture* picture) {
  try {
    static_cast<std::string*>(picture->custom_ptr)->append(reinterpret_cast<const char*>(data), size);
    return 1;
  } catch (...) {
    return 0;
  }
}

}  // namespace

bool WebpEncoder::Encode(const Image& image, int width, int quality, bool lossless, Encoded* out) {
  if (image.width <= 0 || image.height <= 0 || width <= 0 || width > image.width) return false;
  if (image.rgba.size() != static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4) return false;
  if (quality < 0) quality = 0;
  if (quality > 100) quality = 100;
  WebPConfig config;
  if (!WebPConfigPreset(&config, WEBP_PRESET_DEFAULT, static_cast<float>(lossless ? kLosslessEffort : quality))) return false;
  config.lossless = lossless ? 1 : 0;
  config.method = lossless ? kLosslessMethod : kLossyMethod;
  if (!WebPValidateConfig(&config)) return false;

  WebPPicture picture;
  if (!WebPPictureInit(&picture)) return false;
  picture.use_argb = lossless ? 1 : 0;
  picture.width = image.width;
  picture.height = image.height;
  std::string bytes;
  bool ok = WebPPictureImportRGBA(&picture, image.rgba.data(), image.width * 4);
  int height = image.height;
  if (ok && width != image.width) {
    const long long h = (static_cast<long long>(image.height) * width + image.width / 2) / image.width;
    height = h < 1 ? 1 : static_cast<int>(h);
    ok = WebPPictureRescale(&picture, width, height);
  }
  if (ok) {
    picture.writer = WriteTo;
    picture.custom_ptr = &bytes;
    ok = WebPEncode(&config, &picture);
  }
  WebPPictureFree(&picture);
  if (!ok || bytes.empty()) return false;
  out->bytes = std::move(bytes);
  out->mime = "image/webp";
  out->width = width;
  out->height = height;
  return true;
}

}  // namespace crescent::snapshot
