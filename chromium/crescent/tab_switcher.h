// Copyright 2026 Crescent Authors. MIT License.
// The recent-tab switcher, as in Arc (port plan backlog item 3): tap ⌃Tab to
// go back to the previous tab; hold ⌃ and press Tab to see up to five recent
// tabs, then release ⌃ to switch. The rules are in tab_switcher_policy.h.
// Compiled with the browser view; the hook is in patch 0004
// (BrowserCommandController, IDC_CYCLE_TO_NEXT_TAB / IDC_CYCLE_TO_PREV_TAB).
#pragma once

class BrowserWindowInterface;

namespace crescent {

// ⌃Tab (`forward`) or ⌃⇧Tab: with the setting on, starts or steps the
// switcher. True when it did; otherwise Chromium's own command runs.
bool HandleTabSwitcherCommand(BrowserWindowInterface* browser, bool forward);

// Whether ⌃ is held now (crescent/tab_switcher_mac.mm on macOS; elsewhere
// false, so a press switches at once).
bool IsControlKeyHeld();
// Whether ⌘ is held now (macOS; elsewhere false): a page a pin opens on its own goes to a tab, not a Peek (crescent/peek_policy.h).
bool IsCommandKeyHeld();
// Whether any button of the mouse, or a finger on a touch screen, is down now, anywhere (crescent/page_devtools_client.cc).
bool IsPointerHeld();

}  // namespace crescent
