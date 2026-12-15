// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sidebar_reveal_policy.h"

namespace crescent {

// The one counter of ScopedNoSidebarReveal (crescent/sidebar_reveal_policy.h). (UI thread only.)
int& SidebarRevealSuppressions() {
  static int count = 0;
  return count;
}

}  // namespace crescent
