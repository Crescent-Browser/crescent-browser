// Copyright 2026 Crescent Authors. MIT License.
// Arc's Peek (research/crest/peek-design.md): a link opens in a card over
// the page, tied to the tab it came from. Its round buttons: Expand (⌘O) makes
// it a tab without a reload, Split puts it beside its source in a split view,
// Close (⌘W, or Esc) closes it. Which links open one is in peek_policy.h.
// Compiled with the browser view; the hooks are in patches 0004, 0006 and 0007.
#pragma once

#include <memory>

#include "base/functional/callback.h"
#include "ui/base/window_open_disposition.h"

class BrowserWindowInterface;
class GURL;

namespace tabs {
class TabInterface;
}

namespace views {
class View;
}

namespace content {
class NavigationThrottleRegistry;
class WebContents;
struct OpenURLParams;
}  // namespace content

namespace crescent {

// A Peek that no link opened, with a panel of its own at the card's trailing side (Boosts' editor, crescent/boost_editor.cc). `page` is the card's page now, null once it is
// gone (a Peek that became a tab no longer has the panel either); `close` closes the Peek, after the current event.
struct PeekPanelHooks {
  base::RepeatingCallback<content::WebContents*()> page;
  base::RepeatingClosure close;
};
using PeekPanelFactory = base::OnceCallback<std::unique_ptr<views::View>(PeekPanelHooks)>;

// Opens `url` in a Peek over `browser`'s active tab (a Peek is tied to a tab, and shows while that tab does), with the view `panel` makes beside the card. Its Open as Tab and
// Close buttons, Esc and the keys are a Peek's as usual; the panel is deleted with the Peek. False, doing nothing, when `browser` is not a normal window or has no tab.
bool OpenPeekWithPanel(BrowserWindowInterface* browser, const GURL& url, PeekPanelFactory panel);

// BrowserWebContentsDelegate::OpenURLFromTab: a trusted Shift-click on a
// link in one of `browser`'s tabs opens a Peek, which starts its own load.
// True when it did; the caller then returns `source`.
bool MaybeOpenPeek(BrowserWindowInterface* browser, content::WebContents* source,
                   const content::OpenURLParams& params);

// BrowserWebContentsDelegate::AddNewContents: a link or button that opens a new
// tab (a target=_blank link, window.open from a click), from any tab, opens in a
// Peek, as Arc does (DecideNewTabPeek in peek_policy.h).
// True when it did: `new_contents` was moved into the Peek, which shows it as it
// loads, and the caller returns without adding a tab. Also true for a page that a
// script's own click opened: it is a tab of its session, added behind
// (TakePageForScript in script_marks.h).
bool MaybePeekNewContents(BrowserWindowInterface* browser, content::WebContents* source,
                          std::unique_ptr<content::WebContents>& new_contents, const GURL& target_url,
                          WindowOpenDisposition disposition, bool user_gesture);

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

// Whether a Peek shows in the window now, with the keyboard or without.
bool PeekShows(BrowserWindowInterface* browser);

// The page of the Peek that shows over `browser`'s active tab, null when none shows: it is the page the person sees (Copy URL copies its address).
content::WebContents* ShownPeekPage(BrowserWindowInterface* browser);

// Whether a Peek is open over this tab's page, shown or not. It closes when the page is replaced, as unloading the tab does.
bool TabOwnsPeek(tabs::TabInterface* tab);

}  // namespace crescent
