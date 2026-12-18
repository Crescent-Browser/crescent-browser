// Copyright 2026 Crescent Authors. MIT License.
// A stand-in for Chromium's base/time/time.h, so that the core's tests build chromium/crescent/hosted_follow_core.cc: only what that file uses.
#ifndef CRESCENT_TEST_FOLLOW_BASE_TIME_TIME_H_
#define CRESCENT_TEST_FOLLOW_BASE_TIME_TIME_H_

#include <cstdint>

namespace base {
struct TimeDelta {
  int64_t ms = 0;
  constexpr int64_t InMilliseconds() const { return ms; }
};
constexpr TimeDelta Seconds(int64_t seconds) { return TimeDelta{seconds * 1000}; }
}  // namespace base

#endif
