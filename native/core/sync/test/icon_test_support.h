// Copyright 2026 Crescent Authors. MIT License.
// Sample PNGs for the site icon tests (icon_sync_test.cc, desktop_replica_test.cc): 32 x 32 grey pictures written byte by byte (zlib "stored" blocks), so the bytes are the same everywhere.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

#include "native/core/sync/bytes.h"

namespace crescent::sync::testing {

inline uint32_t Crc32(const uint8_t* data, size_t size, uint32_t crc = 0xffffffffu) {
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int k = 0; k < 8; ++k) crc = (crc & 1) ? 0xedb88320u ^ (crc >> 1) : crc >> 1;
  }
  return crc;
}

inline void PutU32(Bytes* out, uint32_t v) {
  for (int shift = 24; shift >= 0; shift -= 8) out->push_back(static_cast<uint8_t>(v >> shift));
}

inline void PutChunk(Bytes* out, const char* type, const Bytes& data) {
  PutU32(out, static_cast<uint32_t>(data.size()));
  Bytes body(type, type + 4);
  body.insert(body.end(), data.begin(), data.end());
  out->insert(out->end(), body.begin(), body.end());
  PutU32(out, Crc32(body.data(), body.size()) ^ 0xffffffffu);
}

// A grey PNG of width x height; `seed` changes the pixels (so the bytes and the key). `total` (0: none) pads it with a tEXt chunk to exactly that many bytes, if it is shorter.
inline Bytes MakePng(int seed, uint32_t width = 32, uint32_t height = 32, size_t total = 0, int color_type = 0) {
  const uint32_t channels = color_type == 6 ? 4 : 1;
  Bytes raw;
  for (uint32_t y = 0; y < height; ++y) {
    raw.push_back(0);
    for (uint32_t x = 0; x < width; ++x) {
      for (uint32_t c = 0; c < channels; ++c) raw.push_back(static_cast<uint8_t>((x * 7 + y * 3 + seed * 41 + c * 13 + (color_type == 6 ? x * y * 5 + seed * x : 0)) & 0xff));
    }
  }
  uint32_t a = 1, b = 0;
  for (const uint8_t byte : raw) {
    a = (a + byte) % 65521;
    b = (b + a) % 65521;
  }
  Bytes zlib = {0x78, 0x01};
  for (size_t from = 0; from < raw.size(); from += 65535) {
    const size_t n = std::min<size_t>(65535, raw.size() - from);
    zlib.push_back(from + n >= raw.size() ? 1 : 0);
    zlib.push_back(static_cast<uint8_t>(n & 0xff));
    zlib.push_back(static_cast<uint8_t>(n >> 8));
    zlib.push_back(static_cast<uint8_t>(~n & 0xff));
    zlib.push_back(static_cast<uint8_t>((~n >> 8) & 0xff));
    zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(from), raw.begin() + static_cast<std::ptrdiff_t>(from + n));
  }
  PutU32(&zlib, (b << 16) | a);
  Bytes ihdr;
  PutU32(&ihdr, width);
  PutU32(&ihdr, height);
  for (const uint8_t byte : {8, color_type, 0, 0, 0}) ihdr.push_back(static_cast<uint8_t>(byte));
  Bytes png = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  PutChunk(&png, "IHDR", ihdr);
  PutChunk(&png, "IDAT", zlib);
  const size_t iend = 12;
  if (total >= png.size() + iend + 12 + 2) {
    Bytes text = {'k', 0};
    const size_t fill = total - png.size() - iend - 12 - text.size();
    for (size_t i = 0; i < fill; ++i) text.push_back(static_cast<uint8_t>('a' + (i * 7 + static_cast<size_t>(seed)) % 26));
    PutChunk(&png, "tEXt", text);
  }
  PutChunk(&png, "IEND", {});
  return png;
}

}  // namespace crescent::sync::testing
