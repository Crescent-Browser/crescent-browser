// Copyright 2026 Crescent Authors. MIT License.
// What a page session's DevTools client may do (docs/plans/v0.2/cli-and-agents.md, sections 2.8 and 4.6): the protocol methods it sends, and the addresses it
// attaches to. THIS IS THE ONE PLACE of each. chromium/crescent/page_devtools_client.cc asks here, and ctest (crescent_control) tests both.
//
// C++20, standard library and the other cores only. Nothing here throws.
#pragma once

#include <span>
#include <string>
#include <string_view>

namespace crescent::control {

// Every protocol method a page session sends, and no other. Opening and going back, forward and reloading use the browser's own navigation and send none. The
// read verbs (page_reader.h) send the ones listed; the verbs that act add theirs here, and to the test's copy of this list.
std::span<const std::string_view> PageCdpMethods();
bool IsAllowedPageCdpMethod(std::string_view method);

// What a session never attaches to, beside every address that is not http or https.
struct PageRefusals {
  std::span<const std::string> origins;  // as NormalizeSite writes them: Crescent's account service
  int hub_port = 0;                      // what a Hub on this computer listens on; 0 with none
};
// Whether a session may attach to the page at `address`, and be handed a tab that shows it. `webui` is the browser's own page, whatever its address says.
bool MayAttachToPage(std::string_view address, bool webui, const PageRefusals& refused);

}  // namespace crescent::control
