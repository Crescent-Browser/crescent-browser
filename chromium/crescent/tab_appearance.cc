// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/tab_appearance.h"

namespace crescent {

SidebarMetrics& CurrentSidebarMetrics() {
  static SidebarMetrics metrics;
  return metrics;
}

}  // namespace crescent
