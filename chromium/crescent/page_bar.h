// Copyright 2026 Crescent Authors. MIT License.
// Page bars in a window (crescent/page_bar_policy.h has the rules): a bar
// above every page and split pane of a normal window. The Chromium toolbar
// stays behind, hidden, as the model: bubbles, popups and icons that it
// would show point at the bars. Declarations only; defined in
// crescent/page_bar.cc and page_bar_window.cc, compiled into
// //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <memory>
#include <optional>
#include <string>

#include "build/build_config.h"
#include "ui/gfx/geometry/rect.h"

class BrowserView;
class BrowserWindowInterface;
class ContentsContainerView;
class ContentsWebView;
class ToolbarActionViewModel;
namespace content {
class WebContents;
}
namespace gfx {
class Point;
}
namespace views {
class View;
}

namespace crescent {

// Whether this window shows page bars now (page_bar_policy.h,
// WindowUsesPageBars). While it does, the Chromium toolbar is hidden.
bool UsesPageBars(const views::View* browser_view);
bool UsesPageBars(BrowserWindowInterface* browser);
// Whether this is a window whose toolbar stays hidden: one that shows page
// bars, or would outside element or video full screen.
bool PageBarsReplaceToolbar(const views::View* browser_view);
// Whether `pane`'s bar shows: the window shows bars and the pane itself shows.
// The pane's layout and LayoutPageBars both ask this: where they differ, a
// hidden pane (kept at its old size when a split shrinks) flips its bar on
// every pass, and the window's layout is never done again.
bool PaneShowsPageBar(const views::View* browser_view, const views::View* pane);

// The bar of one pane, showing `page`'s web contents. The browser view outlives
// it; the page view may go first (it comes before the bar in its pane), so the
// bar keeps no pointer to it.
std::unique_ptr<views::View> CreatePageBar(BrowserView* browser_view, ContentsWebView* page);
// Rounds the bar's upper corners, as the page card below it.
void SetPageBarCorners(views::View* bar, float upper_left, float upper_right);

// Run after the browser view's layout: gives each bar its place (the leading
// one has the sidebar toggle, "Private" and the window buttons' room) and
// shows or hides the window buttons.
void LayoutPageBars(BrowserView* browser_view);
// Every bar repaints and reads its page again (a theme or Space look changed).
void RefreshPageBars(BrowserWindowInterface* browser);
// A page's address, security, loading state or history may have changed.
void PageBarNavigationStateChanged(BrowserWindowInterface* browser, content::WebContents* contents);
// Content-setting icons (blocked pop-ups, camera, notifications) may have changed.
void UpdatePageBarContentSettings(BrowserWindowInterface* browser);
// Copy Quote shows in the bar of `page` while its text is selected, and in no other.
void SetPageBarQuote(BrowserWindowInterface* browser, content::WebContents* page, bool visible);

// Where bubbles, Page Info, permission prompts and extension popups point: the
// site button of the bar over `page` (the active page when null). Null when
// the window shows no bars: Chromium's own anchor then.
views::View* PageBarAnchor(BrowserWindowInterface* browser, content::WebContents* page = nullptr);
// As PageBarAnchor for the active page, at that action's own icon in its bar
// while the bar shows one (the password key, translate and the like).
views::View* PageBarActionAnchor(BrowserWindowInterface* browser, std::optional<int> action_id);
// Where an extension's popup and dialogs point: its own icon in the active bar
// while that shows, else as PageBarAnchor.
views::View* PageBarExtensionAnchor(BrowserWindowInterface* browser, const std::string& extension_id);
// The extension's popup opened or closed: its icon stays pressed meanwhile.
void PageBarExtensionPopup(BrowserWindowInterface* browser, const std::string& extension_id, bool open, bool by_user);
// An extension action with no popup shows its menu at its icon, or without one at
// the active bar. False without bars.
bool ShowExtensionMenuAtPageBar(BrowserWindowInterface* browser, ToolbarActionViewModel* action);
// F6 and Focus Toolbar: the active page's bar takes the keyboard. False without bars.
bool FocusPageBar(BrowserView* browser_view);
// The page area under the active bar, in widget coordinates, for the find bar.
std::optional<gfx::Rect> PageBarFindBounds(BrowserView* browser_view);
// The y, in widget coordinates, where `container`'s page starts under its bar,
// for tab-modal dialogs.
std::optional<int> PageBarBottom(ContentsContainerView* container);
// The height of the window's top area beside the first bar, which centres the
// window buttons and the sidebar header on it (page_bar_policy.h).
int PageBarWindowHeader(const views::View* browser_view);
// A split's margin above its panes while the window shows bars.
int PageBarSplitMargin(const views::View* browser_view);
// The height of the window's top area beside the first bar, for the system's
// title bar. Nullopt when the sidebar layouts show no bars.
std::optional<int> PageBarTitleHeight(const BrowserView* browser_view);
// `point` (browser view coordinates) is on the empty part of a bar or on the
// margin above the bars: it drags the window.
bool IsPageBarDragPoint(BrowserView* browser_view, const gfx::Point& point);
// Whether the window buttons are at the end of the first row of bars, over the
// last pane of a side-by-side split (Windows), and not at its start (macOS).
inline constexpr bool kPageBarButtonsAtEnd = BUILDFLAG(IS_WIN);
// The narrowest a split pane may be with bars, 0 without: index 0 is the pane
// the window buttons share (the first; the last with kPageBarButtonsAtEnd), any
// other index every other pane.
int PageBarPaneFloor(const BrowserView* browser_view, int index);
// In a row too tight for all the floors, what the pane at index 0 still takes from
// the others (page_bar_policy.h, PageBarFirstPaneNeed) while they keep
// PageBarPaneEssential; both 0 without bars.
int PageBarLeadingPaneNeed(const BrowserView* browser_view);
// What the pane at the other end of the row needs then, for the sidebar's toggle
// and "Private": 0 where those share a pane with the window buttons.
int PageBarFarPaneNeed(const BrowserView* browser_view);
int PageBarPaneEssential(const BrowserView* browser_view);
// `page_area` (browser view coordinates) without the first row of bars: what
// the floating sidebar covers and reveals from.
gfx::Rect PageAreaBelowBars(const BrowserView* browser_view, const gfx::Rect& page_area);

}  // namespace crescent
