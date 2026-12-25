// Copyright 2026 Crescent Authors. MIT License.
// Pins across windows (crescent/window_pins_policy.h has the rules).
// Definitions in window_pins.cc, compiled into
// //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "crescent/profile_delete_policy.h"
#include "crescent/removal_markers.h"
#include "crescent/window_pins_policy.h"

class BrowserWindowInterface;
class Profile;
namespace split_tabs {
class SplitTabVisualData;
}
namespace content {
class WebContents;
}
namespace tabs {
class TabInterface;
}

namespace crescent {

struct SpaceTabSpec;  // crescent/space_menu.h

// The person asked for a new window of this Profile (⌘N, File › New Window,
// ⌃⌘N): the next window of the Profile that opens within 10 seconds and can
// take pins gets them, one window per request. A window made by dragging a tab
// out of another window gets them too, without a request, once the drag is over
// (it may still end in another window's tab strip, which closes the new one); the
// tabs it holds are its own, so a pin among them is not copied again. Windows
// opened any other way (session restore, extensions, Chromium's own) and private
// windows don't. (PlanNewWindowFill, crescent/window_pins_policy.h)
void RequestWindowPins(Profile* profile);

// The same for a window the caller has just made (a script's `--window new`): the request names it, so that no other window's fill takes it. Ask before the
// window's fill, a task posted as the window is made, can run.
void RequestWindowPinsFor(BrowserWindowInterface* window);

// Every normal window of the Profile there is now was just brought back because
// the person asked for a window when there was none (SessionService,
// RestoreIfNecessary): each is filled like a requested one, request or none.
// Call it before returning to the message loop, where the fills run.
void NoteReopenedWindows(Profile* profile);

// The person is closing `window`: its Today tabs go, live, to the most recently
// used other window of the Profile (a shown one before one a Profile switch
// hid), unloaded ones as they are, split views and tab groups whole, at the end
// of its Today, with nothing shown or selected there. Nothing moves when there is
// no other window, when the window is private, Guest, a popup, an app or a Quick
// Window, or when every window is being closed (quitting, deleting or locking
// the Profile). True when that left the window empty: it has closed itself, so
// the close under way must stop.
bool KeepTodayTabsOfClosingWindow(BrowserWindowInterface* window);

// Called once for every window: a requested window of a Profile with Spaces,
// not yet holding pins (or one made by a dragged tab, whatever it holds), gets unloaded copies of the pins and Favorites of
// the Profile's window with the most pins (the most recently used of equals):
// in order, with their Space, folder, name, emoji and split views, each
// loading when first opened, added in batches. From then on each window keeps
// its own pins.
void FillNewWindowPins(BrowserWindowInterface* window);

// (A window a tab was dragged out into is never one of these: it holds a page of the person's own and is not watched.)
// The window was filled with copies and the person hasn't changed it since
// (no tab opened, closed, moved or loaded there, no split view made, no copy
// renamed, moved or otherwise edited), and it holds nothing besides `except`
// but those copies, each also in another normal window of the Profile:
// closing it loses nothing.
bool HoldsOnlyPinCopies(BrowserWindowInterface* window, const tabs::TabInterface* except);

// Closes such a window. The Recently Closed entry its close writes is removed
// (it was only ever a blank window over copies); entries from before stay.
void CloseCopiesWindow(BrowserWindowInterface* window);

// When `tab` is an unloaded pin and another normal window of the Profile has
// the same pin open: that tab (one that has loaded first, the most recently
// used window's first), so the command bar switches to the page that's open
// instead of loading a second copy.
tabs::TabInterface* LoadedTwinElsewhere(BrowserWindowInterface* window, tabs::TabInterface* tab);

// ---------------------------------------------------------------- part 2 --

// A pin's data changed in a window (`kind`: edited, made or removed, loaded or
// unloaded; crescent/window_pins_policy.h). A moment later (changes in a burst,
// as an import makes, are one pass) the Profile's other normal windows are
// brought in step: a pin made there is added unloaded, a changed one updated,
// a pin that has gone has its unloaded copies closed and its open ones left as
// ordinary tabs; a window never loses its last tab to this. A pin put into a
// window (a restored window, a tab dragged in) while another window holds a copy
// of it takes that copy's data instead of overwriting it. Windows still being
// restored wait. The pass also keeps what a new window copies when every window
// of the Profile has been closed.
void NotifyPinChanged(content::WebContents* contents, PinChangeKind kind);

// `identity` is no pin of the Profile any more, and no page to report it by is left (the tab that held it has another identity now: Keep as Pin on a live row). The
// next pass treats it as an unpin: the Profile stops keeping it, its unloaded copies close and open ones stay as ordinary tabs. No later report of the identity
// takes this one's place while it waits, so a copy that turns up in the meantime (a window still being restored) cannot bring it back.
void NotifyPinGone(Profile* profile, const std::string& identity);

// Does now to one window's copy of such a pin what the pass would do later: without `keep_page` it closes (a copy that has not loaded), with it the page stays as an
// ordinary tab under an identity of its own (window_pins_policy.h PlanPinSync says which). For a caller that must not leave the copy pinned until the pass.
void LetGoOfPinCopy(content::WebContents* contents, bool keep_page);

// Does now what a pin change leaves for a moment later: the pass over the changes NotifyPinChanged reported (the other windows brought in step, the Profile's kept pins
// updated), the reading of the kept pins' order, and the writing of the kept pins to the preferences (which CommitPendingWrite then puts on disk). For a caller that changed
// pins and reads RetainedProfilePins in the same task (phone sync's apply).
void FlushPinSync();

// A new unloaded pin of Space `space` that no window holds yet: every normal window of the Profile gets it by the path copies take, so that a window filled
// with copies that the person has not touched stays that, and remembers what this copy was made as. A Favorite joins the end of the grid.
void AddPinToWindows(Profile* profile, std::string_view space, const SpaceTabSpec& spec);

// `tab` is an unloaded copy of a pin whose page is loaded in another normal
// window of the Profile: its rows show its name alone, and its split view's row
// has no button that would take it from under that window.
bool PinOpenElsewhere(const tabs::TabInterface* tab);
// Another normal window of the Profile has the pin's page loaded, whatever state this copy is in (PinOpenElsewhere
// asks it of a copy that is stashed). What removing the pin from this window would take from under that window: read
// from the windows' tab strips as they are, not from the index of loaded pins, which can be stale.
bool PinLoadedElsewhere(const tabs::TabInterface* tab);
// The same from the index of loaded pins, which is cheap and can be a moment stale: for drawing a row, never for deciding
// to take a pin away.
bool PinLoadedElsewhereCached(const tabs::TabInterface* tab);
// Another normal window of the Profile shows `tab`'s pin: its copy there is the
// page in front, or beside it in that split view. Also a page that stays loaded
// and is loaded here too, which PinOpenElsewhere says nothing of.
bool PinShownElsewhere(const tabs::TabInterface* tab);

// ---------------------------------------------------------------- part 3 --

// One pin of a Profile, as the Profile has it.
struct RetainedPin {
  std::string identity, space, folder, url, title;
  std::u16string name;   // what the person called it ("" for the page's own title)
  std::u16string emoji;  // the icon the person gave it ("" for the site's own)
  // When it was pinned (ms since the Unix epoch, 0 when not known), and the split view it is a pane of (the source window's id for it, "" for none; RetainedSplitLayout has its layout). Every field
  // the Profile stores of a pin is here, so that a Space's move carries the whole of it (the pin may be held by no window: a Today-only window, or none open).
  int64_t added_ms = 0;
  std::string split;
  bool favorite = false;
  // Its snooze as the Profile knows it (crescent/snooze_policy.h): 0 awake, else the wake time in milliseconds since the Unix epoch (a due pin keeps its time until it is opened, dismissed
  // or woken). Kept with the pin so that a tab made from it again is asleep as it was, and so that phone sync can tell a pin that sleeps from one that was never snoozed.
  int64_t snooze_until_ms = 0;
  // Where the pin belongs when its tab stands somewhere else only because that place was gone at a start (PinsToBringBack put it at the top of a Space): its own Space and folder. Kept with the pin, so that it
  // survives restarts; empty for a pin that stands where it belongs. It ends when the pin is moved (the tab no longer stands where it was put).
  std::string own_space, own_folder;
};

// A retained pin as a Space's move gives it to the receiving Profile and compares it before the old Profile loses it: every field the Profile keeps. Every member is bound by name, so a field added
// to RetainedPin stops this compiling until it is taken here (and in space_menu.cc's capture, which builds the pin to create from the same fields).
inline PinRecord RetainedPinRecord(const RetainedPin& pin, size_t position) {
  const auto& [identity, space, folder, url, title, name, emoji, added_ms, split, favorite, snooze_until_ms, own_space, own_folder] = pin;
  (void)space;
  (void)own_space;
  (void)own_folder;
  (void)split;  // (the split view is compared as a membership, with the Space's other splits: MoveContent::splits)
  PinRecord record;
  record.identity = identity;
  record.address = url;
  record.title = title;
  record.folder = folder;
  record.name = name;
  record.emoji = emoji;
  record.pinned = true;
  record.favorite = favorite;
  record.snooze_until_ms = snooze_until_ms;
  record.added_ms = added_ms;
  record.position = position;
  return record;
}

// The pins of a Profile as the Profile has them, whatever windows are open: the ones a new window copies, in order. They are kept up to date one pin at a time as pins are made,
// changed or removed, and never shrunk by a window that lacks some (a Today tab torn off into a window of its own, a window that closes), so this is what the person has pinned
// and a single window's tab strip is not. The record outlives the browser (crescent/kept_pins.h): a pin the session did not bring back to a window is still the Profile's.
// nullopt when the Profile has no such record yet (no pin kept by an earlier run, and no window has held one since this one started).
std::optional<std::vector<RetainedPin>> RetainedProfilePins(Profile* profile);
// The identities of the pins an older build noted as removed from the Profile (workspace_registry.h: kRemovedPinsPref). No longer written: a removal is a marker (removal_prefs.h).
std::set<std::string> RemovedProfilePins(Profile* profile);
// The markers of the pins removed here that the Profile's preferences do not hold yet (the next pass of the kept pins writes them).
std::vector<removals::Marker> PendingPinMarkers(Profile* profile);
// The layout of a split view the Profile keeps pins of, by the id a RetainedPin's `split` names it by; nullopt when it keeps none.
std::optional<split_tabs::SplitTabVisualData> RetainedSplitLayout(Profile* profile, const std::string& split);

// The person deleted a Space (`space`), or a folder and its subfolders (`folders`, `space` empty): the pins there were closed on purpose, which is not a window lacking them, so the
// Profile no longer keeps them (they would otherwise read as pins whose Space has gone and be moved to another Space instead of trashed).
void ForgetRetainedPins(Profile* profile, std::string_view space, const std::set<std::string>& folders, removals::Why why);

// Reports of pin changes made while this is alive carry its reason (every pane of a split view, every deferred report): an unpin made by the apply round or by a Space's deletion is not the person's. A report
// made with none alive is the person's own unpin in a window.
class ScopedPinReason {
 public:
  explicit ScopedPinReason(removals::Why why);
  ~ScopedPinReason();
  ScopedPinReason(const ScopedPinReason&) = delete;
  ScopedPinReason& operator=(const ScopedPinReason&) = delete;

 private:
  std::optional<removals::Why> previous_;
};

// A pin the start put back in another place than the one it had, because its folder or Space was gone (PinsToBringBack): the kept pin remembers its own place (RetainedPin::own_space, own_folder) while its tab
// stands where it was put, so that sync does not read it for a move the person made (the Hub still has it where it was), also after restarts. It ends when the pin is anywhere else, whoever moved it.
void NotePinPutElsewhere(Profile* profile, const std::string& identity, const std::string& own_space, const std::string& own_folder, const std::string& space, const std::string& folder);

// One pin the person closed on purpose, by a command that does it for them (deleting a Space or a folder, moving a Space to another Profile, a feed item that has left its folder): it is
// no longer one of the Profile's pins either.
void ForgetRetainedPin(Profile* profile, const std::string& identity, removals::Why why);
// The same for the reports of that pin still waiting for the pass (NotifyPinChanged) whose page has gone and that say it is a pin (an edit made just before its window closed): the pass would read
// them as the person's word and make the pin the Profile's again beside the open tab it became. A report of the unpin itself, and one whose page is still open, stay (window_pins_policy.h).
void ForgetQueuedPinReports(Profile* profile, const std::string& identity);

// The pins the Profile keeps in Space `from` are kept in Space `to` instead, out of any folder (a move taken back removes the Space it had added: what the person pinned in it meanwhile is theirs).
// The pins the move added (`moved_identities`) are not: they are the old Profile's, and are forgotten, never kept in two Profiles (profile_delete_policy.h: RehomeKeptPin).
void RehomeRetainedPins(Profile* profile, std::string_view from, std::string_view to, const std::set<std::string>& moved_identities);

// The same, for a pinned tab about to be closed by such a command. A page with a beforeunload handler stays, still pinned, until it or the person answers ("Leave site?"), and a pin a
// window holds that the Profile does not keep is kept again (RetainPin): so the tab is marked as closing, the pin is forgotten now and again when the page is gone, and the person
// keeping the page ("Stay") makes it an ordinary pin again.
void ForgetPinWhenClosed(content::WebContents* contents, removals::Why why);

// Whether a pinned tab is being closed that way and has not been kept: what the Profile has pinned leaves it out.
bool IsPinClosing(content::WebContents* contents);

// A loaded copy shows a newer title than the Profile kept for the pin: the Profile keeps that one (an empty title changes nothing), so it is still known when the window that showed it
// closes.
void UpdateRetainedPinTitle(Profile* profile, const std::string& identity, const std::string& title);

// A pin a window holds that the Profile has not kept (a Profile with no Space yet has none to keep a pin under, and a window lacking a kept pin does not replace the kept ones): the Profile
// keeps it from now on, so that closing the window it is in is not unpinning it. Nothing changes for a pin that is kept already.
void RetainPin(Profile* profile, const RetainedPin& pin);

}  // namespace crescent
