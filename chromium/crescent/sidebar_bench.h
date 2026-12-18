// Copyright 2026 Crescent Authors. MIT License.
// QA only: --crescent-sidebar-bench seeds a Profile with Spaces, folders, pins
// and Today tabs, then drives the sidebar with synthetic input and writes
// click-to-present timings (tools/sidebar-latency-harness.mjs reads them).
#pragma once

class BrowserWindowInterface;

namespace crescent {

void MaybeStartSidebarBench(BrowserWindowInterface* browser);

}  // namespace crescent
