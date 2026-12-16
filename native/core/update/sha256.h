// Copyright 2026 Crescent Authors. MIT License.
// SHA-256 (FIPS 180-4) with no provider: the rollout bucket needs it, and the browser needs it for a download's digest as well (Chromium's
// crypto::SecureHash does that; this one lets the logic be tested without it). Standard library only.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace crescent::update {

class Sha256 {
 public:
  Sha256();
  void Update(const void* data, size_t size);
  void Update(std::string_view text) { Update(text.data(), text.size()); }
  std::array<uint8_t, 32> Finish();  // once; the object is spent afterwards

 private:
  void Block(const uint8_t* block);
  uint32_t state_[8];
  uint8_t buffer_[64];
  size_t buffered_ = 0;
  uint64_t total_ = 0;
};

std::array<uint8_t, 32> Sha256Of(std::string_view data);
// 64 lowercase hex digits.
std::string Hex(const std::array<uint8_t, 32>& digest);

}  // namespace crescent::update
