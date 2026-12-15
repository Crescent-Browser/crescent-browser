// Copyright 2026 Crescent Authors. MIT License.
#pragma once

namespace crescent {
// Capture identities once. Eligibility is rechecked after every close because
// observers and beforeunload handlers may move, pin or destroy a later target.
// The survivor is created before mutation, outside any model reentrancy guard.
template <class Capture, class KeepWindow, class Eligible, class Close>
void ClearTodayTabs(Capture capture, KeepWindow keep_window,
                    Eligible eligible, Close close) {
  const auto targets = capture();
  if (targets.empty() || !keep_window()) return;
  for (auto it = targets.rbegin(); it != targets.rend(); ++it) {
    if (eligible(*it)) close(*it);
  }
}
}  // namespace crescent
