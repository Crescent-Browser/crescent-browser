// Copyright 2026 Crescent Authors. MIT License.
// Product versions (MAJOR.MINOR.PATCH, docs/releases.md "Manifest fields") and system versions ("15.4"), and how each is compared.
#pragma once

#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <string_view>

namespace crescent::update {

struct Version {
  std::array<int64_t, 3> parts{};
  friend bool operator==(const Version&, const Version&) = default;
  friend auto operator<=>(const Version&, const Version&) = default;
};

// MAJOR.MINOR.PATCH, each part 0 or 1 to 5 digits without a leading zero: the manifest's `version` and a release tag's number.
std::optional<Version> ParseVersion(std::string_view text);

// One to three dot-separated numbers (missing ones are 0), each 0 or 1 to 3 digits without a leading zero: `minimumSystemVersion`. A running
// system's own version (for example "26.1.2") fits the same rule.
std::optional<Version> ParseSystemVersion(std::string_view text);

}  // namespace crescent::update
