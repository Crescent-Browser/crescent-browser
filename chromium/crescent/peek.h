// Copyright 2026 Crescent Authors. MIT License.
// Arc's Peek (research/crest/peek-design.md): a link opens in a card over
// the page, tied to the tab it came from; ⌘O makes it a tab without a
// reload, ⌘W or Esc closes it. Which links open one is in peek_policy.h.
// Compiled with the browser view; the hooks are in patches 0004, 0006 and 0007.
#pragma once

class BrowserWindowInterface;

namespace content {
class NavigationThrottleRegistry;
class WebContents;
struct OpenURLParams;
}  // namespace content

namespace crescent {

// BrowserWebContentsDelegate::OpenURLFromTab: a trusted Shift-click on a
// link in one of `browser`'s tabs opens a Peek, which starts its own load.
// True when it did; the caller then returns `source`.
bool MaybeOpenPeek(BrowserWindowInterface* browser, content::WebContents* source,
                   const content::OpenURLParams& params);

// CreateAndAddChromeThrottlesForNavigation: a pin's or Favorite's link to
// another site opens a Peek instead of navigating the pin.
void MaybeAddPeekThrottle(content::NavigationThrottleRegistry& registry);

// While a Peek shows for the active tab, ⌘W (IDC_CLOSE_TAB) closes it and
// ⌘O (IDC_OPEN_FILE) makes it a tab, before the page sees either key.
// BrowserCommandController reserves the keys; the key path handles them
// (BrowserNativeWidgetMac on macOS, BrowserView::PreHandleKeyboardEvent
// elsewhere), so the menu items and commands that other commands run keep
// their meaning. In a Quick Window, ⌘O moves the page into the main window
// through the same hooks (crescent/quick_window.h).
bool PeekReservesCommand(BrowserWindowInterface* browser, int command_id);
bool PeekHandlesCommand(BrowserWindowInterface* browser, int command_id);

}  // namespace crescent
