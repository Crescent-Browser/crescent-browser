// Copyright 2026 Crescent Authors. MIT License.
// Unicode simple case folding, for names and titles that are compared without regard to capitals. Pure, C++20, standard library only.
#pragma once

#include <cstdint>

namespace crescent::config {

// The code point that `code` folds to (the C and S entries of Unicode 17.0.0's CaseFolding.txt: one code point to one), or `code` itself. ASCII included.
uint32_t SimpleCaseFold(uint32_t code);

}  // namespace crescent::config
