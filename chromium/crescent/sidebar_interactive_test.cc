// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sidebar_interactive_test.h"

#if defined(USE_AURA)
#include "ui/aura/env.h"
#endif

namespace crescent {

SidebarInteractiveTest::SidebarInteractiveTest() = default;
SidebarInteractiveTest::~SidebarInteractiveTest() = default;

void SidebarInteractiveTest::SetUp() {
#if defined(USE_AURA)
  aura::Env::set_initial_throttle_input_on_resize_for_testing(false);
#endif
  VerticalTabsInteractiveTestMixin<InteractiveBrowserTest>::SetUp();
}

}  // namespace crescent
