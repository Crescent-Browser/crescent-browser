// Copyright 2026 Crescent Authors. MIT License.
// The request budget of the anonymous GET /v2/locate (SPEC 10.7): pure, with the clock given by the test.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "native/core/sync/locate_budget.h"

namespace {
int checks = 0;
void Check(bool ok, const char* what) {
  ++checks;
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::exit(1);
  }
}
}  // namespace

int main() {
  using crescent::sync::LocateBudget;
  using crescent::sync::LocateLimits;
  const LocateLimits limits;
  {
    // One source: a burst, then one question every refill period.
    LocateBudget budget;
    int allowed = 0;
    for (int i = 0; i < 20; ++i) allowed += budget.Allow("192.168.0.9", 1000) ? 1 : 0;
    Check(allowed == limits.peer_burst, "a source gets its burst and no more at one moment");
    Check(!budget.Allow("192.168.0.9", 1000 + limits.peer_refill_ms - 1), "not before a token is back");
    Check(budget.Allow("192.168.0.9", 1000 + limits.peer_refill_ms), "one question per refill period");
    Check(!budget.Allow("192.168.0.9", 1000 + limits.peer_refill_ms), "and only one");
    Check(budget.Allow("192.168.0.9", 1000 + 100 * limits.peer_refill_ms), "after a long quiet it is allowed again");
  }
  {
    // Another source is not held up by the first's flood (while the Hub as a whole has tokens).
    LocateBudget budget;
    for (int i = 0; i < 50; ++i) budget.Allow("192.168.0.9", 5000);
    Check(budget.Allow("192.168.0.10", 5000), "a second source is answered while the first is refused");
  }
  {
    // The whole Hub: many sources together cannot exceed the global burst, and a refusal takes nothing from the source's own bucket.
    LocateBudget budget;
    int allowed = 0;
    for (int i = 0; i < 200; ++i) allowed += budget.Allow("10.0.0." + std::to_string(i % 100 + 1), 9000) ? 1 : 0;
    Check(allowed == limits.global_burst, "all sources together get the global burst");
    Check(!budget.Allow("10.0.5.5", 9000), "and a new source finds the Hub's budget used up");
    Check(budget.Allow("10.0.5.5", 9000 + limits.global_refill_ms), "a token comes back after the global refill period");
  }
  {
    // A host that cannot name the source is held to the global budget alone.
    LocateBudget budget;
    int allowed = 0;
    for (int i = 0; i < 100; ++i) allowed += budget.Allow("", 100) ? 1 : 0;
    Check(allowed == limits.global_burst, "unnamed sources share the global budget");
  }
  {
    // The table of sources is bounded; a clock that goes back gives nothing and breaks nothing.
    LocateLimits small;
    small.max_peers = 4;
    small.global_burst = 1000;
    LocateBudget budget(small);
    for (int i = 0; i < 100; ++i) budget.Allow("172.16.0." + std::to_string(i + 1), 2000 + i);
    Check(budget.peers() <= small.max_peers, "the table of sources stays bounded");
    LocateBudget back(small);
    for (int i = 0; i < small.peer_burst; ++i) Check(back.Allow("192.168.1.1", 50000), "burst at 50000");
    Check(!back.Allow("192.168.1.1", 1), "a clock that went back does not refill");
    Check(!back.Allow("192.168.1.1", 50000), "and the time is not lost");
  }
  std::printf("%d checks, 0 failures\n", checks);
  return 0;
}
