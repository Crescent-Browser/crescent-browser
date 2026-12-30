// Copyright 2026 Crescent Authors. MIT License.
// Keep Loaded and Unload for a tab (port plan U3). Defined in residency.cc,
// compiled into //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <optional>
#include <vector>

#include "crescent/residency_policy.h"

namespace content { class WebContents; }
namespace tabs { class TabInterface; }

namespace crescent {

// Sets the Keep Loaded flag (crescent/keep_loaded.h) and saves it with the
// tab's session data. Defined in chrome/browser/ui/tabs/crescent_stash.cc.
void SetKeepLoaded(content::WebContents* contents, bool kept);

// Whether closing the page could make it ask "Leave site?": a frame with a beforeunload handler, in a page that has had a user gesture (or has no record). Unload and pagehide handlers never ask.
bool PageMayAskBeforeLeaving(content::WebContents* contents);

// Whether text a person typed is kept with the page's entry in the tab's history: what a page that is not loaded, or that got its forms back after a start, holds. It may come back with the page when that is opened
// again, and it may not (the page can have changed).
bool HoldsDraft(content::WebContents* contents);
// Whether a person typed into the page since it was loaded. Of any page, a tab's or not (a Peek's).
bool EditedByPerson(content::WebContents* contents);
// Whether the page may have text that a person typed and that is nowhere else: typed since it was loaded, or kept with its entry in the history. (Sent by the page itself, as in a
// chat, or deleted again, it still counts: nothing says so. It ends when the page is loaded again or goes to another document.)
bool PageMayHaveTypedText(content::WebContents* page);
// The pages that go when a tab closes: its own, the one in its Peek, and one it keeps open in a small window above the others (a document in picture in picture).
std::vector<content::WebContents*> PagesThatCloseWith(tabs::TabInterface* tab);
bool MayHaveTypedText(tabs::TabInterface* tab);

// The facts the residency rules need, read from the live tab.
ResidencyFacts TabResidencyFacts(tabs::TabInterface* tab);

// Keep Loaded: persisted with the tab, honoured by automatic discards,
// freezing and closing a pin. Turning it on also unfreezes the page.
bool IsTabKeptLoaded(tabs::TabInterface* tab);
void SetTabKeptLoaded(tabs::TabInterface* tab, bool kept);

// Why the user's Unload can't run on this tab, if it can't.
std::optional<UnloadBlock> TabUnloadBlock(tabs::TabInterface* tab);
// Whether the page is on screen, plays, holds input or may ask before it is left: what is unloaded with nobody asking for it (a pin put to sleep) leaves such a page alone.
bool TabInUse(tabs::TabInterface* tab);
// Whether "Unload N Tabs" takes the tab: not one with typed text, which only its own menu unloads.
bool UnloadsWithOthers(tabs::TabInterface* tab);

// Whether the browser may unload this page on its own (short of memory, or idle for hours: DiscardEligibilityPolicy, patch 0008). Chromium's own checks miss a visible
// split view, a page that asks before leaving and a page with a Peek over it. True for a page that is no tab, which Chromium's checks answer for.
bool MayUnloadOnItsOwn(content::WebContents* contents);

// Whether the page is never unloaded unless the person asks for it: Keep Loaded, or a pin or Favorite whose site may send notifications.
// DiscardEligibilityPolicy (patch 0008) asks this before anything else, also when memory is short.
bool StaysLoaded(content::WebContents* contents);

// Releases the page and keeps the tab. Returns false if it is protected.
bool UnloadTab(tabs::TabInterface* tab);

// ---- Closing a pin or a Favorite (TabStripModel::CloseWebContents) ----
// The Close Tab key leaves its page loaded or unloads it (StaysWhenClosed, crescent/residency_policy.h) and never shows "Leave site?": the window leaves the page at once, and
// when nothing else keeps it the page is asked in silence (Chromium's own way of asking before it discards a tab). One that would have shown the question stays loaded.

// What closing a pin or a Favorite by hand does now. (A close comes here again when the page has answered.)
enum class PinCloseNow {
  kUnload,  // It goes; it is asked first where it may ask.
  kLeave,   // The window leaves it, loaded.
  kLeaveAndAsk,  // The window leaves it, and it goes when it says, in silence, that it may (AskInSilence).
};
PinCloseNow HowPinCloses(tabs::TabInterface* tab);

// Unload Tab and Close in the menu of a pin or a Favorite: the page unloads whatever it does, and one that asks before leaving asks. `to_saved_page`: it opens at its saved address
// again, as with the Close Tab key; else on the page it is on. False: the tab is no such pin (no saved address, or a page of a split view), and nothing was done.
bool UnloadPin(tabs::TabInterface* tab, bool to_saved_page);
// Whether the close going on unloads the page whatever the rule says: the menu asked for it, or the page answered that it may go.
bool UnloadAsked(content::WebContents* contents);
// Whether the pin is to open at its saved address again after it.
bool UnloadsToSavedPage(content::WebContents* contents);
// The close is over, or off.
void UnloadAskedDone(content::WebContents* contents);

// What keeps the page when it is closed now, the page itself not asked yet.
std::optional<StayReason> TabStaysWhenClosed(tabs::TabInterface* tab);
// The same for the menu, where a page that said, at the last close, that it would ask is known too.
std::optional<StayReason> TabStayReason(tabs::TabInterface* tab);

// The page is about to be asked in silence, and whether it is being asked so (UnloadController::RunUnloadEventsHelper).
void AskInSilence(content::WebContents* contents);
bool AskedInSilence(content::WebContents* contents);
// The page answered (UnloadController::BeforeUnloadFired). True: it agreed, but the person has opened it again meanwhile, so it stays.
bool SilentAnswerKeepsPage(content::WebContents* contents, bool proceed);
// The page of a split view that closes as one answered that it would ask, so it stays loaded (crescent/split_close.cc).
void NoteWouldAsk(content::WebContents* contents);

// While one lives, what is closed is closed from a menu (a split view's pages unload whatever they do, and may ask).
class ScopedCloseFromMenu {
 public:
  ScopedCloseFromMenu();
  ScopedCloseFromMenu(const ScopedCloseFromMenu&) = delete;
  ScopedCloseFromMenu& operator=(const ScopedCloseFromMenu&) = delete;
  ~ScopedCloseFromMenu();
  static bool On();
};

}  // namespace crescent
