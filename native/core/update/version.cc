// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/update/version.h"

#include <string>

#include "native/core/update/json_value.h"

namespace crescent::update {

namespace {
// Splits `text` at its dots into numbers of 1 to `digits` digits with no leading zero; between `min_parts` and `max_parts` of them.
std::optional<Version> Parse(std::string_view text, size_t digits, size_t min_parts, size_t max_parts) {
  Version out;
  size_t count = 0, i = 0;
  for (;;) {
    const size_t start = i;
    int64_t value = 0;
    while (i < text.size() && json::IsDigit(text[i])) {
      if (i - start >= digits) return std::nullopt;
      value = value * 10 + (text[i++] - '0');
    }
    if (i == start || (text[start] == '0' && i - start > 1) || count >= 3) return std::nullopt;
    out.parts[count++] = value;
    if (i == text.size()) break;
    if (text[i++] != '.') return std::nullopt;
  }
  if (count < min_parts || count > max_parts) return std::nullopt;
  return out;
}
}  // namespace

std::optional<Version> ParseVersion(std::string_view text) { return Parse(text, 5, 3, 3); }
std::optional<Version> ParseSystemVersion(std::string_view text) { return Parse(text, 3, 1, 3); }

}  // namespace crescent::update
