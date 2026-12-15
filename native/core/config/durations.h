// Copyright 2026 Crescent Authors. MIT License.
// A length of time as a person writes it in a config file: a whole number and one letter. `every = "10m"` in live-folders.toml; `archive_after` in rules.toml will
// read the same words.
//
//   s  seconds     m  minutes     h  hours     d  days     w  weeks
//
// "90s", "10m", "2h", "1d". Nothing else is a duration: no fraction ("1.5h"), no sign, no second unit ("1h30m"), no space inside, no "min" or "hours". White space
// around the whole text is ignored. At most nine digits, so the answer always fits. The caller judges the range (every: 5m to 24h); zero is a duration ("0s").
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace crescent::config {

inline constexpr size_t kMaxDurationDigits = 9;

// The length in seconds, or none when `text` is not a duration.
inline std::optional<int64_t> ParseDuration(std::string_view text) {
  const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
  while (!text.empty() && blank(text.front())) text.remove_prefix(1);
  while (!text.empty() && blank(text.back())) text.remove_suffix(1);
  if (text.size() < 2) return std::nullopt;
  int64_t unit = 0;
  switch (text.back()) {
    case 's': unit = 1; break;
    case 'm': unit = 60; break;
    case 'h': unit = 60 * 60; break;
    case 'd': unit = 24 * 60 * 60; break;
    case 'w': unit = 7 * 24 * 60 * 60; break;
    default: return std::nullopt;
  }
  text.remove_suffix(1);
  if (text.size() > kMaxDurationDigits) return std::nullopt;
  int64_t count = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return std::nullopt;
    count = count * 10 + (c - '0');
  }
  return count * unit;
}

}  // namespace crescent::config
