// Copyright 2026 Crescent Authors. MIT License.
#pragma once

namespace crescent {

inline constexpr char kStartPageHost[] = "crescent-start";
// The empty page: the Space's colours and nothing else (crescent/start_page.h). Every new tab and every empty
// Space shows this address; chrome://crescent-start/ with no query draws the same page. It stays a chrome://
// address on this host, so every check for a new tab page (the command bar, an empty window closing,
// Chromium's Instant rules) treats it as one; an about:blank address would make every about:blank page the
// Profile's new tab page.
inline constexpr char kStartPageBlankURL[] = "chrome://crescent-start/?blank";

}  // namespace crescent
