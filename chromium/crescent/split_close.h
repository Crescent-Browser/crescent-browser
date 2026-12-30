// Copyright 2026 Crescent Authors. MIT License.
// Closing a split view as one item, and its sidebar row's own button
// (crescent/split_row.h has the rules). Definitions in split_close.cc, compiled
// into //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "base/functional/callback_forward.h"
#include "components/tabs/public/tab_interface.h"
#include "crescent/split_row.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/color/color_id.h"

class BrowserWindowInterface;
namespace content {
class WebContents;
}
namespace ui {
class Event;
}
namespace views {
class View;
}

namespace crescent {

enum class SplitClose {
  // A pinned split view: its pages unload and it stays pinned
  // (crescent/split_row.h SplitPageUnloads). The page in front leaves it. The
  // one the window shows goes by the rule of the Close Tab key, page by page
  // (StaysWhenClosed, crescent/residency_policy.h), unless a menu asked.
  kUnload,
  // The split view goes to the Archive as one entry, a pinned one out of the
  // pins first (a private window closes it).
  kArchive,
};

// Closes `page`'s split view as one, a moment later. Pages that ask before they
// are left ("Leave site?") are asked first, one at a time: if one is kept, every
// page stays and nothing changes. (By the Close Tab key they are asked in
// silence, and one that would ask stays loaded while the others unload.) While a
// split view is closing, further requests for it do nothing.
void CloseSplitView(tabs::TabInterface* page, SplitClose how);

// A page's own close button. True when it closed a whole split view: a Today one
// the window does not show goes to the Archive as one. False: it is that page's
// own close.
bool CloseSplitRowOfPage(tabs::TabInterface* page);
// A middle click on a page. True when it closed a whole split view: a Today one,
// shown or not, goes to the Archive as one. False: it is the close a pinned
// page's has always been.
bool ArchiveSplitRowOfPage(tabs::TabInterface* page);

// A close command's tabs (TabStripModel::ExecuteCloseTabsCommand): the split
// views among them that close as one start closing, and the tabs left to close
// as before are returned (crescent/split_row.h PlanClosingTabs).
std::vector<tabs::TabHandle> TakeSplitViewsFromClose(BrowserWindowInterface* window,
                                                     const std::vector<tabs::TabHandle>& tabs);

// A close asked of one tab (its row's or page's close button, a middle click, a
// command). True: it is a page of a split view closing as one right now, and
// nothing more happens.
bool SplitCloseUnderWay(tabs::TabInterface* tab);
// A page that closes itself (window.close(): a close the browser did not ask
// of it). True for a page of a pinned split view, which is not to be closed: the
// split view closes as one (crescent/pin_state.h PageCloseFor).
bool SplitCloseTakesOwnClose(content::WebContents* contents);
// The tab is about to close on its own: whatever a split view's close still
// waited for from it no longer counts.
void SplitCloseLetsGo(content::WebContents* contents);

// The unload controller's hooks, asked in every state, also while the window
// closes. True when the answer to "Leave site?", or the close of a page that has
// run its unload handlers, belongs to a split view's close: the page is not to
// be closed. `window_waits`: the window's own close asked this page too, so the
// answer is also its; a split view's close waiting for it is called off.
bool SplitCloseHeardBeforeUnload(content::WebContents* contents, bool proceed, bool window_waits);
bool SplitCloseHeldContents(content::WebContents* contents);

// A pointer press on a tab row's close button, or a middle click on a row:
// false when it is a later press of a double click that would act on a split
// view (crescent/split_row.h CloseClicks). Keys and assistive technology are
// not presses by pointer: true.
bool SidebarCloseClickActs(const ui::Event& event, bool split);

// A split view row's own button ("−" or "×"), for the sidebar's split rows,
// pinned or in Today, loose or in a folder, and for a split view's handle with
// tabs on top. `page` gives one of the row's pages; `put_away` hides what would
// cover the button's bubble (a page's hover card).
std::unique_ptr<views::View> CreateSplitRowButton(base::RepeatingCallback<tabs::TabInterface*()> page,
                                                  base::RepeatingClosure put_away);
// Shows what the button does now. Returns whether it is drawn at all
// (`hovered_or_focused`: the pointer or the keyboard is on the row).
bool UpdateSplitRowButton(views::View* button, bool hovered_or_focused, bool collapsed);
// What the button showed at its last update, and of what split view: the handle
// with tabs on top keeps room for it by this (crescent/split_handle.h).
struct SplitRowButtonState {
  SplitRowButton button = SplitRowButton::kNone;
  bool pinned = false;
  bool shown = false;
  bool operator==(const SplitRowButtonState&) const = default;
};
SplitRowButtonState StateOfSplitRowButton(const views::View* button);
// The colour its "−" or "×" is drawn in.
void SetSplitRowButtonColor(views::View* button, ui::ColorId color);

// ------------------------------------------------------------ a single pin --

// The button at the right end of a pin's row (crescent/split_row.h PinRowButton): "−" on a loaded pin, "×" on an
// unloaded one; none for a page of a split view (its row has the button above) or a Favorite.
// `fresh`: for a press, which looks at every window's tab strip as it is now; drawing a row uses what is cheap.
PinRowButton PinRowButtonOf(tabs::TabInterface* tab, bool fresh = false);
// "×": removes the unloaded pin from the sidebar to the Archive, as a Space's delete archives its pins. False
// when the pin's button is not "×" (the pin is loaded, or another window has its page open): nothing happens.
bool RemovePinFromRow(tabs::TabInterface* tab);
// The press (`event`: the click or key), a moment after it, and only the first click of a run: "−" closes the page as the Close Tab key does and the pin stays (of a pin that is not
// in front it unloads the page whatever it does, which the key would leave loaded: HowPinCloses); "×" is
// RemovePinFromRow. False when the tab has no button.
// `shown`: the button the row drew, when the row records it (the native tab row does); otherwise it is worked out again.
bool PressPinRowButton(tabs::TabInterface* tab, const ui::Event& event,
                       std::optional<PinRowButton> shown = std::nullopt);
// Draws `kind`'s icon ("−" or "×") on `button`, in `color`: an image or label button, such as a tab's own close
// button. Nothing for kNone.
void SetPinRowButtonIcon(views::View* button, PinRowButton kind, SkColor color);

}  // namespace crescent
