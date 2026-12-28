// Copyright 2026 Crescent Authors. MIT License.
// Arc's Space menu, opened from the Space title row's "⋯" button (or a
// right-click on it), from a right-click on a Space icon in the footer and from the
// "⋯" in the footer of a Space's card on the Spaces page:
//
//   Change Space Icon…  Rename Space…  Edit Theme Color…  Set Profile ▸
//   ─  New Folder  Live Folders ▸  ─  Share Space…  Export "Space" into Folder ▸
//   ─  Manage Spaces…  ─  Delete Space
//
// Compiled with the browser view.
#pragma once
#include <cstdint>
#include <memory>
#include <set>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "crescent/move_to_policy.h"
#include "crescent/removal_markers.h"

class BrowserWindowInterface;
class Profile;
namespace base { class FilePath; }
namespace tabs { class TabInterface; }
namespace gfx { class Point; }
namespace views { class View; }

namespace crescent {

// Where the menu opens from the `anchor` button (not for a context menu, which opens at its point).
enum class SpaceMenuPlacement {
  kBelow,      // below the button, from its left edge ("⋯" in the title row)
  kAboveBack,  // above the button and back from it: its right edge is the menu's (the card footer's "⋯", at the foot of the sidebar)
};

// `profile` owns `space_id` (it may be another loaded Profile's Space, from the
// footer). With `context_menu`, the menu opens at `point` (screen); otherwise
// it opens from `anchor` as `placement` says. `on_closed` runs when the menu closes.
void ShowSpaceMenu(BrowserWindowInterface* window, const base::FilePath& profile,
                   const std::string& space_id, views::View* anchor, const gfx::Point& point,
                   bool context_menu, base::RepeatingClosure on_closed = {},
                   SpaceMenuPlacement placement = SpaceMenuPlacement::kBelow);

// The Profile list of the Space menu's "Set Profile ▸" (every Profile, the Space's own checked, New Profile…) as a menu of its own, its top-left corner at `anchor`'s (a Profile chip, as on
// a Space's card on the Spaces page). A choice does what the Space menu's does: moves the Space to that Profile, with its refusals and notes, or asks for a new Profile.
void ShowSpaceProfileMenu(BrowserWindowInterface* window, const base::FilePath& profile, const std::string& space_id,
                          views::View* anchor, base::RepeatingClosure on_closed = {});

// Whether a Crescent sidebar menu (a folder's, a Space's) is open. Native macOS menus bypass views::MenuController and may
// return from RunMenuAt while still tracking, so the menus count themselves: one SidebarMenuOpened() when a menu starts, and
// exactly one SidebarMenuClosed() when it closes or never starts. Things that must not appear under a menu (a folder's hover
// preview) ask this.
bool SidebarMenuOpen();
void SidebarMenuOpened();
void SidebarMenuClosed();

// The row above the pinned tabs naming the shown Space (icon and name), with a
// "⋯" button for the Space menu; double-click renames. Kept current by
// UpdateSpaceTitleRow.
std::unique_ptr<views::View> CreateSpaceTitleRow(BrowserWindowInterface* browser);
void UpdateSpaceTitleRow(views::View* row);
// The title row's colours come from the theme tokens, not the colour provider: a previewed look must reach them in
// the step that repaints the backdrop, not after the folders are next rebuilt.
inline constexpr int kSpaceTitleRowViewId = 2211;
void RefreshSpaceTitle(BrowserWindowInterface* browser);

// Moves a Space with its folders, pinned and Today tabs (and imported pins not
// created yet) to another Profile, then hands the window over to it. Exposed
// for the Library.
// `done` (when given) runs once with whether the Space moved: false when it could not (the receiving Profile cannot take Spaces, or the window could not be handed over). While a move is under
// way phone sync sends nothing (it is in two Profiles' registries for a moment), and the Space keeps its Hub ids.
// `may_go_on` (when given) is asked at the start and at each time the Space is read from the old Profile, before anything of it is closed: false stops the move (the delete dialog's: a page was opened in
// the Profile after the person confirmed, and a move would close it unseen).
// Text somebody typed into a page and has not sent stays behind: without `agreed` the person is asked first, and `done` does not run when they say no. Text typed after that stops the move.
using MoveSpaceDone = base::OnceCallback<void(bool moved, const std::u16string& why)>;  // `why`: what to tell the person when it was not moved, empty when nothing more is known
void MoveSpaceToProfile(BrowserWindowInterface* window, const std::string& space_id,
                        const base::FilePath& target, MoveSpaceDone done = {}, base::RepeatingCallback<bool()> may_go_on = {}, std::optional<TypedPages> agreed = std::nullopt);
// Makes a Profile called `name` and moves the Space there: asks first, so that none is made for a move that is refused or called off.
void MoveSpaceToNewProfile(BrowserWindowInterface* window, const std::string& space_id, const std::u16string& name);
TypedPages TypedPagesOfSpace(Profile* profile, const std::string& space_id);

// Tests only: a move stops at each of these points and goes on when `go_on` is run. Never run (and never destroyed, which takes the move back), it leaves on disk what a browser that stopped there
// leaves. kSessionWritten: the receiving Profile has all of it, the entry has no mark. kMarkedFinal: the mark is on disk, the old Profile is as it was.
enum class MoveHold { kSessionWritten, kMarkedFinal };
void ExportSpaceForTesting(BrowserWindowInterface* window, const std::string& space_id, const std::string& target_id);  // the menu's Export into
void HoldSpaceMovesForTesting(base::RepeatingCallback<void(MoveHold at, base::OnceClosure go_on)> hold);

// At the start of the browser: a move that was interrupted (the browser quit or crashed after the receiving Profile had the Space and before the old one lost it) is taken back, so that no
// Space is left in two Profiles' registries.
void RepairInterruptedSpaceMoves();

// The saved pages (snapshot ids) a Profile holds, in pins, kept pins, pending imported pins and the tabs of all its windows; the imported pages it has never opened (node ids); and how many of each a
// Space holds. A Space that holds one is not moved to another Profile (profile_delete_policy.h: MayMoveSpaces): the delete dialog does not offer to move a Profile's Spaces then, and Set Profile says why.
std::set<std::string> SnapshotIdsHeldBy(Profile* profile);
std::set<std::string> UnopenedImportedIdsHeldBy(Profile* profile);
size_t SnapshotsInSpace(Profile* profile, const std::string& space_id);
size_t UnopenedImportedInSpace(Profile* profile, const std::string& space_id);
// The identities of the pages open in the Profile's windows of every kind (normal, popup, app), Today pages and pins, not Favorites and not a page that shows nothing
// (profile_delete_policy.h: OpenPageIdentities); `normal_windows_only` leaves out a popup's and an app window's, which are in no Space.
std::set<std::string> OpenPageIdentitiesHeldBy(Profile* profile, bool normal_windows_only);
// When the Space cannot be moved (see above), or is not in the Profile any more: says why in a note over the window and returns true. For the flows that make a Profile for the move: they ask first, so that none is made for a refusal.
bool NoteIfSpaceCannotMove(BrowserWindowInterface* window, const std::string& space_id);
// When the Space is being moved to another Profile, or its move waits for the next start: a folder made in it now could go with the copy that is left behind. Says so in a note and returns true.
bool NoteIfSpaceTakesNoFolder(BrowserWindowInterface* window, const std::string& space_id);

// Removes a Space now (no confirmation): its tabs close, its folders go.
// Not for a Profile's last Space. Its pages are kept in the Archive under
// `into` when that is another Space of the Profile (sync: the main Space the
// pull leaves, which may not be first yet), else under the main Space.
// `why`: the person's own deletion (kPersonDeleted), the apply round's (kApplied: what another computer deleted) or a draft the person cancelled (kDraft); only the first writes markers.
// `only_if_empty` (no default): a Space another computer deleted with its own mark goes only when nothing shared is in it, looked at by the deletion itself right before it closes or retires anything (SpaceHoldsSharedContent):
// it never closes or archives a pin; its Today pages go to the Archive as ever.
void RemoveSpaceNow(BrowserWindowInterface* window, const std::string& space_id, removals::Why why, bool only_if_empty, const std::string& into = std::string());
// What a deletion of the Space or folder would close or retire that is shared with the other computers, by the SAME enumeration the deletion uses (the pins of every window by the Space the closing code puts them in, the
// pins no tab holds, imported pages not opened, split views not joined, folders): true when there is any, or when it cannot be read.
bool SpaceHoldsSharedContent(Profile* profile, const std::string& space_id);
bool FolderHoldsSharedContent(Profile* profile, const std::string& folder_id);



// The only way a Profile gets its first Space (a registry with none: a new Profile, a Profile whose Spaces were lost, one that is being linked; a window, Welcome, a new folder, the link all call this). Returns the id of its
// first Space, made now when it had none; "" for a Profile that has no Spaces (Incognito, Guest) or whose registry cannot be written. A Profile that has a sync id and was not emptied on purpose gets a stand-in Home
// (workspace_registry.h: kSpaceStandInKey): never sent while untouched, and bound to the first Space the Hub has for the Profile. `stand_in` says it for a caller that knows (the link). `why` is for the QA trace.
std::string GiveProfileItsFirstSpace(Profile* profile, std::string_view why, std::optional<bool> stand_in = std::nullopt);

// Removes a Profile's last Space for sync (native/core/sync/apply.h: ApplyAction::may_be_last), the way Delete Space does: the window moves to a Space of another Profile first (so the deletion may be
// under way when this returns, and asking again meanwhile is quiet), every page of the Space (pins and Today tabs) goes into the Archive of the same Profile, and the Profile is left with no Space
// (kProfileSpacesRemovedPref, kProfileTrashedSpacePref name it, so that sync never makes it again). False when the Space is still there (under way, refused, or no other Profile here has a Space to take the
// window); true when it is gone. `unchanged` is looked at again right before the Space goes (after the window has moved): false keeps it.
bool RemoveLastSpaceNow(BrowserWindowInterface* window, const std::string& space_id, removals::Why why, bool only_if_empty, base::RepeatingCallback<bool()> unchanged = base::RepeatingCallback<bool()>());
// Whether every page of the Space can go into `window`'s Archive: what a Space another computer deleted has to find before it is deleted here (the ordinary one the person chooses is not asked).
bool SpaceMayBeDeletedBySync(BrowserWindowInterface* window, const std::string& space_id);

// Rows moved on the Library's Spaces page. Each returns what to tell the person when nothing (or not everything) was moved; empty when it was.
// A folder (with its subfolders and every pin in them, the imported pins not made yet among them) of `window`'s Profile goes to Space `to_space` of the same Profile, into `list`
// ("" its top level) before `before` (or `first`), without the window moving to that Space. The folders are made again in the Space under new ids (see CopyFolderSubtree), every pin
// moves into them keeping when it joined its folder, and the old folders go only when every pin has moved.
std::u16string MoveFolderToSpaceAt(BrowserWindowInterface* window, const std::string& folder, const std::string& to_space, const std::string& list,
                                   const std::string& before, bool first);
// How many saved pages (snapshots) a pin (`tab`) or a folder (with its subfolders: its open pins, the pins the Profile keeps and the imported pins not made yet) holds. A snapshot is a file
// in its Profile's own folder, so a row that holds one does not move to another Profile (as a Space that holds one does not).
size_t SnapshotsInRow(Profile* profile, bool is_folder, const std::string& folder, tabs::TabInterface* tab);
// A pin (`tab`, of window `from`) or a folder (`folder`) goes to Space `to_space` of another Profile, made again there from its window `to`: the pages (address, title, name, emoji)
// and the folders (names, nesting, under new ids) are created in that Profile, and only when every page arrived are they removed here, without a record in the Archive (they did
// not close; they moved). Cookies and site data do not move: the pages load with the other Profile's sign-ins. A split view is not carried. As a Space's move: refused while the other
// Profile waits for "Restore pages?", is being deleted or has the Space moving; its session is written and the pages leave here only once that write holds (else all is taken back, with
// a note), so what returns is only a refusal: a failure later is told in a note over `notes` (the window the person is in; else `from`'s, else `to`'s).
//
// A row of the Spaces page that is a page (a pin, or a Today tab) may also land in the other Profile's Today (`into_today`: before `before` or after `after`, tabs of `to`'s strip, none in a Today with
// no other row), and a Today tab may land among its pins: a Today tab is made again there from its address and title (a web page only) and closes here without a record, as a pin does. So does a
// Favorite, and any of them may land in the other Profile's Favorites (`favorites`, at `slot` among them). Several rows (`tabs`, in the strip's order) go as one move, all or nothing, and arrive
// together at the place.
// Whether a page can be made again in another Profile (a web page, or a pin's address that may be kept).
bool PageCanChangeProfile(tabs::TabInterface* tab);
struct TodayPlace {
  bool today = false;
  base::WeakPtr<tabs::TabInterface> before, after;
  bool favorites = false;
  int slot = 0;
  std::string gap_after, gap_before;  // while a question is open: the Favorites on both sides of the slot
};
std::u16string MoveRowToOtherProfile(BrowserWindowInterface* from, bool is_folder, const std::string& folder, const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs,
                                     BrowserWindowInterface* to, const std::string& to_space, const std::string& list, const std::string& before, bool first,
                                     base::WeakPtr<BrowserWindowInterface> notes = base::WeakPtr<BrowserWindowInterface>(), TodayPlace into_today = TodayPlace());
// The tabs of "Move To" (one window's, pins and Today tabs) go to Space `to_space` of another Profile as ONE move, all or nothing: the same move as above for every tab, in the strip's order
// the caller gives, and the tabs arrive at the end of `list` ("" the top level of the pins), or, when `pin` is false, in the Space's Today. `snooze_until_ms` (when not 0) puts the pins to sleep
// there. Returns what to tell the person when the move was refused at once (nothing was changed); otherwise `done` (when given) runs once, a moment after the move is over, with whether every page
// moved (false: all was taken back, and a note was said over `from`) and the identities the pages have in the other Profile, in the order of `tabs` (they are made there under identities of their own).
std::u16string MoveTabsToOtherProfile(BrowserWindowInterface* from, const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs, BrowserWindowInterface* to,
                                      const std::string& to_space, const std::string& list, bool pin, int64_t snooze_until_ms, base::OnceCallback<void(bool, std::vector<std::string>)> done = {});

// Asks, then deletes a sidebar folder with its subfolders; their pins close
// in every window of the Profile (a Live Folder stops following its feed).
void ConfirmDeleteFolder(BrowserWindowInterface* window, const std::string& folder_id);

// Deletes a sidebar folder with its subfolders now (no confirmation), as
// ConfirmDeleteFolder does once the person agrees: their pins close in every
// window of the Profile. False when the folder is unknown or the Profile's
// Spaces cannot be edited.
// `why`: kPersonDeleted for the person's Delete Folder, kApplied for a folder another computer deleted.
// `only_if_empty` as RemoveSpaceNow: a folder another computer deleted with its own mark goes only when nothing shared is in it, looked at again here.
bool DeleteFolderNow(Profile* profile, const std::string& folder_id, removals::Why why, bool only_if_empty);

// What a Space holds that is not yet a tab: the imported pins the materializer has not made (a collapsed folder's, a Space not opened yet), as the Manage Spaces card lists
// them. A pinned split view of two pages is one row (`titles`/`urls` of both panes); any other pin is a row of one. In the Space's order.
struct PendingSpaceRow {
  std::string id;  // the pin's, or a split view's first pane's
  std::string folder_id;  // the folder it waits in (empty: the top of the Space)
  std::vector<std::u16string> titles;
  std::vector<std::string> urls;
};
std::vector<PendingSpaceRow> PendingRowsOfSpace(Profile* profile, std::string_view space_id);

// The split views of the Profile whose pages are imported and not made yet, one entry each: the pinned ones (their pins wait in a folder not opened yet, or a Space not shown yet) and the Today
// ones. The Cmd+T bar offers them as split views, and choosing one makes its pins and joins them, or opens it (OpenPendingImportedSplit). `space`: where its pins are; `titles`/`urls` its panes', in order.
struct PendingSplit {
  bool today = false;  // a split view of Today pages never opened (no pins): choosing it opens it as the Imported pages list's row does
  std::string id, space;
  std::vector<std::u16string> titles;
  std::vector<std::string> urls;
};
std::vector<PendingSplit> PendingImportedSplits(Profile* profile);
// Makes the split view's pins (with every other pin waiting in its folder, in the import's order, so that the folder keeps the order of the source; the folder opens), joins them as
// the import had them, shows the Space and opens both pages. A Today split view opens as the Imported pages list's row does. False when it is not pending any more.
bool OpenPendingImportedSplit(BrowserWindowInterface* window, const std::string& split_id);

// A pin or Today tab to create in a Space (moved from another Profile, or a
// Live Folder item). Pins are created unloaded; Today tabs load when opened.
struct SpaceTabSpec {
  std::string identity, url, title, folder;
  std::u16string name, emoji;
  bool pinned = false;
  bool favorite = false;  // a pinned Favorite (crescent/window_pins.h copies them)
  int64_t snooze_until_ms = 0, added_ms = 0;  // crescent/snooze_policy.h
  int pinned_index = -1;  // a pin goes at this place among the window's pins (not past them); -1 after the last
};
void AddUnloadedSpaceTabs(BrowserWindowInterface* window, const std::vector<SpaceTabSpec>& tabs,
                          std::string_view space);

}  // namespace crescent
