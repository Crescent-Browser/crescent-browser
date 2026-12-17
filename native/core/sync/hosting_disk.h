// Copyright 2026 Crescent Authors. MIT License.
// The free disk space a computer needs before a library is brought to it: one rule, for the driver of the move (hosting_move.h) and for the check the browser makes before it asks for one.
#pragma once

#include <cstdint>

namespace crescent::sync {

// Kept free on top of the library and a tenth of it, so that the disk stays usable afterwards.
inline constexpr int64_t kHostingDiskMargin = 1073741824;

// What is asked for before `remaining` bytes of a library of `whole` bytes are brought here: what is still to come, the tenth the store and its journal take on top of the whole library,
// and the margin.
inline int64_t HostingDiskNeed(int64_t whole, int64_t remaining) { return remaining + whole / 10 + kHostingDiskMargin; }

}  // namespace crescent::sync
