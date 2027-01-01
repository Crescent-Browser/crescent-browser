// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include "base/functional/callback.h"
#include "base/functional/function_ref.h"
#include "crescent/archive_export.h"
#include "crescent/bulk_tabs.h"
#include "crescent/last_tab_policy.h"
#include "crescent/removal_markers.h"
#include "crescent/sidebar_drop_resolver.h"
#include "crescent/sidebar_hover_cards.h"
#include <cstdint>
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/native_ui_types.h"
#include <map>
#include "base/memory/weak_ptr.h"
#include "base/functional/callback_forward.h"
#include "base/functional/callback_helpers.h"
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <utility>
namespace base { class Uuid; }
namespace sessions::tab_restore { struct Tab; }
namespace tab_groups { class SavedTabGroup; class TabGroupId; }
namespace gfx { class Point; }
namespace ui { class Event; class SimpleMenuModel; }
namespace ui::mojom { enum class MenuSourceType; }
class BrowserView;
class Profile;
class BrowserWindowInterface;
class TabCollectionNode;
class RootTabCollectionNode;
class TabStripModel;
namespace tabs { class TabInterface; }
namespace content { class WebContents; }
namespace split_tabs { class SplitTabVisualData; }
namespace views { class View; }
namespace download { class DownloadItem; }
class GURL;
namespace crescent {
enum class RowJoin;
struct SidebarFolderBlock;
struct ThemeTokens;
bool ShowCrescentSettings(BrowserWindowInterface* browser);
// Settings > Account (the sync status button, prism_views.cc).
bool ShowCrescentAccountSettings(BrowserWindowInterface* browser);
void ShowBrowserImport(BrowserWindowInterface* browser);
void ApplyImportedBookmarks(Profile* profile,base::OnceCallback<void(bool)> done);
// Only the bookmark nodes whose ids are in `only` (what a re-import added),
// into the folders they belong to; a folder the person has removed since keeps
// what is new in it out.
void ApplyImportedBookmarks(Profile* profile,std::set<std::string> only,base::OnceCallback<void(bool)> done);
// Importing into the default Profile in place (import_default_policy.h) can be undone: of `ids` (import node ids), the bookmarks that are still there as the import made them, and the removal of those.
// One the person made themselves, or one they edited into another node, is never touched.
std::set<std::string> PresentImportedBookmarks(Profile* profile,const std::set<std::string>& ids);
// Removes the bookmarks an import made (and moves out what the person put in them), WAITING for the Profile's bookmark model to load, and reports true only when the bookmarks file holds the removal
// (FlushLocalForImport). False: the model never loaded or the flush failed: the caller keeps its receipt and tries again.
void RemoveImportedBookmarks(Profile* profile,std::set<std::string> ids,base::OnceCallback<void(bool)> done);
// Calls `done(true)` once the Profile's bookmark model is loaded (at once when it is); false when it never loads (30 s) or goes away.
void WhenBookmarksLoaded(Profile* profile,base::OnceCallback<void(bool)> done);
void ShowImportedExtensions(BrowserWindowInterface* browser);
void AppendImportedPages(views::View* parent, BrowserWindowInterface* browser,
                         base::RepeatingClosure menu_opened,
                         base::RepeatingClosure menu_closed);
// Opens an imported split view (a Today split, a saved one the list shows as a row) as its row in the Imported pages list does: its first two openable pages as one split view, any other page
// as a tab beside it (the Cmd+T bar's result for a split view never opened).
void OpenImportedSplitView(base::WeakPtr<BrowserWindowInterface> window, std::string id);
std::set<std::string> PresentedImportedIDs(BrowserWindowInterface* browser);
bool CanCreateDocument(BrowserWindowInterface* browser);
void CreateDocument(BrowserWindowInterface* browser);
void EnsureSettingsServices(BrowserWindowInterface* browser);
// macOS and Windows: takes up, once for the browser, what is under way for the library on this computer: a move of the Hub, a move to or from Crescent Cloud, and what a plan that ends asks of this computer,
// with the panel that covers the browser for it (plan_end_cover.h). From EnsureSettingsServices, and from a Quick Window, which may be the only window of a start.
void ResumeLibraryMoves(Profile* profile);
void EnsureSharedQuotes(BrowserWindowInterface* browser);
bool CanCopyQuote(BrowserWindowInterface* browser);
void CopyQuote(BrowserWindowInterface* browser);
void PlayInteractionFeedback(Profile* profile, bool reorder);
// Where the row of a pin in a folder is on the screen now (none when its folder is shut or it is out of view): an unpinned page's row glides to Today from there.
std::optional<gfx::Rect> FolderRowBoundsInScreen(BrowserWindowInterface* browser, tabs::TabInterface* tab);
// The lower edge, on the screen, of the header kept on top of the list (Favorites and the Space's title), which covers the rows scrolled under it; none while the list is at its top.
std::optional<int> SidebarHeaderBottomInScreen(BrowserWindowInterface* browser);
void PlayMacInteractionFeedback(bool sound, bool haptic);
bool CanUseArchive(BrowserWindowInterface* browser);
// Archived tabs are kept for 60 days (crescent/archive_expiry_policy.h): removes from the Profile's Archive (the closed-tab
// history behind it, which Recently Closed in the History menu shares, and the pages an import brought) what closed longer
// ago than that, and saves the closed-tab history without it. Returns how many entries and pages went. Does nothing until the
// closed-tab history has been read. Never touches a pin, a Favorite, an open tab, or the browser's History of visited pages.
size_t ExpireArchive(Profile* profile);
// Starts, once for the Profile, the keeping of its Archive: ExpireArchive and the cleanup of snapshot files nothing uses
// (crescent/snapshot_cleanup_policy.h) once the session has restored, and each day the browser runs.
void StartArchiveKeeping(Profile* profile);
// Session restore has opened windows of `profile`: marks the closed windows Recently Closed holds that are back by
// their pages (crescent/archive_policy.h ClosedWindowIsBack), so that Reopen Closed Tab passes them over whatever
// becomes of those pages.
void NoteRestoredWindows(Profile* profile);
// The saved tab group `group` of `profile` has opened, by whatever route: marks the closed pages it holds, which are
// back with it, so that neither the Archive nor Reopen Closed Tab brings them back a second time
// (crescent/archive_policy.h PagesBackWithGroup).
void NoteSavedGroupOpened(Profile* profile, const base::Uuid& group);
// For the closed-tab history: the id, in its saved tab group, of the tab at `index` (crescent/archive_keys.h
// kSavedTabKey).
void PopulateSavedTab(TabStripModel* model, int index, std::map<std::string, std::string>* data);
// Whether restoring a closed tab group's record adds its tab `tab` to the saved group `group` (crescent/archive_policy.h
// ComesBackIntoSavedGroup).
bool GroupRestoreAdds(const tab_groups::SavedTabGroup& group, const sessions::tab_restore::Tab& tab);
// A saved tab group's close from `window` (the group "Close group" keeps) begins: notes which saved tab each of its
// tabs is. If the close stops, as when a page asks to stay, KeepStoppedGroup puts the group back as the saved one,
// open, holding the tabs left in it, and returns true; false, doing nothing, for any other group.
void NoteSavedGroupClosing(BrowserWindowInterface* window, const tab_groups::TabGroupId& group);
bool KeepStoppedGroup(BrowserWindowInterface* window, const tab_groups::TabGroupId& group);
// The group closed for good, or left its window: nothing is kept of its close (tab_strip_model.cc NotifyTabGroupClosed, NotifyTabGroupDetached).
void ForgetSavedGroupClosing(const tab_groups::TabGroupId& group);
// Records the pages an import brought, never opened, among `ids` as Archive pages of Space `space`: those of a folder
// about to be deleted. Returns the ids of the pages the Archive now holds: the import's record of any other page (an
// address the Archive cannot hold, a Profile whose Archive is managed) must stay, or the page is lost from both.
std::set<std::string> ArchiveImportedPages(Profile* profile, const std::set<std::string>& ids,
                                           const std::string& space);
// Marks `view` as a tab row of the sidebar, or one drawn as such (crescent/sidebar_keys.h).
void MarkSidebarTabRow(views::View* view);
// Up or Down in the focused sidebar `sidebar`: moves the focus on past the tab rows and returns true; false, doing
// nothing, from a tab row or from outside it.
bool StepPastSidebarTabRows(views::View* sidebar, bool up);
// What "Close Other Tabs" (`others`) or "Close Tabs Below" (to the Right) of the tab `context` says where it
// archives (crescent/split_row.h CloseOthersArchives); null where it only closes, for Chromium's own words.
const char16_t* ArchiveOthersTitle(BrowserWindowInterface* window, tabs::TabInterface* context, bool others,
                                   bool vertical_tabs);
// Reopen Closed Tab in a window with an Archive (crescent/archive_policy.h): brings back the newest item archived from
// the Space it shows, or what the Archive does not hold, in time order. False, doing nothing, for a window without an
// Archive or while Recently Closed is still being read: Chromium's own reopen then.
bool ReopenClosedHere(BrowserWindowInterface* browser);
// The Archive's pages as records (crescent/archive_export.h): the archived
// tabs Recently Closed still holds that Restore would reopen, and the pages
// an import brought that haven't been restored; newest first. Empty when the
// Profile has no Archive.
std::vector<ArchiveRecord> ArchiveRecords(BrowserWindowInterface* browser);
// False while Recently Closed is still reading its file (it starts reading); an export waits for it.
bool ArchiveReady(BrowserWindowInterface* browser);
void ShowArchive(BrowserWindowInterface* browser);
void ShowLibrary(BrowserWindowInterface* browser, bool downloads = false);
enum class LibraryPage { kMedia, kDownloads, kSpaces, kBoosts, kArchive, kSnoozed };
void ShowLibraryPage(BrowserWindowInterface* browser, LibraryPage page);
void RefreshLibrarySpaces(BrowserWindowInterface* browser);
// One page of a split view's row: the row is its pages side by side.
struct SpaceRowPane {
  base::WeakPtr<tabs::TabInterface> tab;
  std::u16string title;
  bool attention = false;  // as the row's, of this page (ReadOutlineFacts)
  int alert = -1;
};
// One row of a Space's pinned section as the sidebar draws it, for the cards of the Library's Spaces page (SpaceOutline).
struct SpaceOutlineRow {
  SpaceOutlineRow();
  SpaceOutlineRow(const SpaceOutlineRow&);
  SpaceOutlineRow(SpaceOutlineRow&&);
  SpaceOutlineRow& operator=(const SpaceOutlineRow&);
  SpaceOutlineRow& operator=(SpaceOutlineRow&&);
  ~SpaceOutlineRow();
  // kToday: a Space's Today tab (a split view is one row); kDivider: the line between the pinned rows and Today, with "↓ Clear" at its end (SpaceTodayOutline); kSnoozeHeader: the line over the Space's
  // snoozed pins, with its fold and "Wake All" at its end, and kSnoozed: one of those pins, asleep (SpaceSnoozedOutline); kNewTab: Today's first row; kFavorite: a tile of the grid (SpaceFavorites).
  enum class Kind { kFolder, kPin, kPending, kToday, kDivider, kSnoozeHeader, kSnoozed, kNewTab, kFavorite };
  Kind kind = Kind::kPin;
  std::string id;       // a folder's id; a pin's identity (a split view's first page's); a pending imported pin's id; a Today row's first page's handle ("h<n>")
  std::string list;     // the folder it is in ("" at the top level of the Space)
  size_t depth = 0;     // 0 at the top level
  std::u16string title;  // a folder's name, a pin's row text, a split view's panes ("A | B")
  bool split = false;   // a pinned split view: one row
  bool ruled = false;   // a folder a sort rule orders (no new place by hand inside it)
  bool collapsed = false;    // a folder that is shut in the sidebar
  bool holds_split = false;  // a folder with a split view in it, at any depth
  std::u16string where;  // a snoozed row's: the folder its pin wakes to, said under it
  bool kept = false;    // in view under its shut folder: the tab in use, or one still loaded (collapsed_folder_policy.h), or a folder on the way to one
  int due_count = 0;    // a folder's: how many tabs in it are due (snooze_policy.h)
  std::vector<SpaceRowPane> panes;  // a split view's pages, left to right
  base::WeakPtr<tabs::TabInterface> tab;  // a pin's (first) page
  // What the row's page says now, read by the Spaces page (sidebar_row_list.h ReadOutlineFacts), not by SpaceOutline.
  bool active = false;      // the page is in front of its window
  bool selected = false;    // it is one of the window's selected tabs
  uint8_t alpha = 255;      // TabOpacity
  bool attention = false;   // it shows the attention dot
  int alert = -1;           // tabs::TabAlert, -1 for none
  std::string address;      // the page's address
  bool has_icon = false;    // the page has an icon of its own
  bool loaded = false;      // the page is loaded (a shut folder keeps such a pin in view: collapsed_folder_policy.h)
  int64_t handle = 0;       // the tab's handle (0: none)
  int today_count = 0;      // the divider's: how many Today rows come after it
  int snoozed_count = 0;    // the Snoozed header's: how many snoozed rows come after it
  int64_t snooze_until_ms = 0;  // a snoozed row's wake time (milliseconds since the Unix epoch)
  std::u16string chip;      // a snoozed row's time left now ("15h"), as the sidebar's Snoozed section says it; "Due" on a pin in a folder whose snooze is over
};
// The Favorites of `profile`, as `window` (one of its windows) holds them, in the grid's order: they are the Profile's, so every Space's card shows the same ones. With no window, the ones the
// Profile keeps for its next (no tab: they cannot be moved then).
std::vector<SpaceOutlineRow> SpaceFavorites(Profile* profile, BrowserWindowInterface* window);
// The pages of the row `first` is the first page of: itself, or its split view's.
std::vector<SpaceRowPane> SpaceRowPanes(tabs::TabInterface* first);
// A click on a folder's name in the sidebar or on a card: it opens or shuts. False when it is not a folder of that Space.
bool ToggleSpaceFolder(Profile* profile, const std::string& space_id, const std::string& folder);
// A pin's row text now: its page's label, or its pages' joined ("A | B") for a split view. Empty for no tab.
std::u16string SpaceOutlinePinTitle(tabs::TabInterface* first);
// A Space's pinned section of `window`'s Profile, top to bottom as the sidebar draws it (any Space of the Profile, not only the shown one): loose pins and folders
// interleaved by their saved places (sidebar_outline.h), a folder's contents after its row and one level deeper, a folder in its sort rule's order, a split view as one row,
// and the imported pins not made yet at the end of the folder they wait in. The pins are those of `window`'s tab strip (a window of `profile`); with no window, none.
std::vector<SpaceOutlineRow> SpaceOutline(Profile* profile, BrowserWindowInterface* window, const std::string& space_id);
// A Space's Today section for its card: the divider, then the Space's tabs that are not pinned in `window`'s strip (a window of `profile`), in the strip's order, a split view as one row and the
// Space's empty state (its hidden Start Page) not at all. With no window there is no Today to show: nothing at all (no divider either).
std::vector<SpaceOutlineRow> SpaceTodayOutline(Profile* profile, BrowserWindowInterface* window, const std::string& space_id);
// A Space's Snoozed section for its card: the header, then the Space's sleeping pins of `window`'s strip (not Favorites), soonest first, as the sidebar's Snoozed section lists them. Nothing at all
// (no header either) when the Space has none, or with no window, or when the Profile's folders can't be used (the sidebar shows no section then either).
std::vector<SpaceOutlineRow> SpaceSnoozedOutline(Profile* profile, BrowserWindowInterface* window, const std::string& space_id);
// What a snoozed row says now: the time left, from its pin's own snooze (true when it changed). False and unchanged for a pin that is not asleep any more.
bool RefreshSnoozedRow(SpaceOutlineRow& row);
// Wake All on a card: every sleeping pin of Space `space_id` in `window` wakes, by the function a snoozed row's wake button in the sidebar uses (WakeTab), whichever Space the window shows. How many woke.
size_t WakeSpaceSnoozed(BrowserWindowInterface* window, const std::string& space_id);
// A Today row's text now (its page's label, or its pages' joined for a split view). Empty for no tab.
std::u16string SpaceTodayRowTitle(tabs::TabInterface* first);
// The "x" on a Today row: the page closes into the Archive as the sidebar's close does (a split view as one).
void CloseTodayRow(tabs::TabInterface* first);
// Clear on a card's divider: the Space's Today tabs close into the Archive as the sidebar's Clear Today does (kClearTodayCommand), for any Space of `window`'s Profile. The window's own Space runs
// that command; another Space's tabs are closed the same way, without the blank tab the window keeps for the Space it shows. False when nothing was closed.
bool ClearSpaceToday(BrowserWindowInterface* window, const std::string& space_id);
// Pins, Today tabs and Favorites of `window` take the place `slot` among the Profile's Favorites that are not of them (0 first), together and in their order, as a drop in the sidebar's grid does.
// What to tell the person when nothing was moved.
std::u16string MoveTabsToFavoritesAt(BrowserWindowInterface* window, const std::vector<tabs::TabInterface*>& tabs, int slot);
// A Today row, a pin or a Favorite of `window` goes to Space `to_space` of its Profile and lands in Today there: before `before` or after `after` (tabs of that Space in the window that are not pinned; neither
// at the end of a Today with no other row). A pin is unpinned and leaves its folder; the window that had it in front shows another tab of the Space it left. What to tell the person when it was
// not moved; empty when it was. `with`: the tabs that are dragged with it (here and below): none of them is brought to the front meanwhile.
std::u16string MoveTabToTodayAt(BrowserWindowInterface* window, tabs::TabInterface* tab, const std::string& to_space, tabs::TabInterface* before, tabs::TabInterface* after,
                                const std::vector<tabs::TabInterface*>& with = {});
// A Today tab of `window` is pinned in Space `to_space` of its Profile at a place there (`list` and `before` or `first`, as MovePinToSpaceAt). A split view stays in its section. Same return.
std::u16string PinTodayTabAt(BrowserWindowInterface* window, tabs::TabInterface* tab, const std::string& to_space, const std::string& list, const std::string& before, bool first,
                             const std::vector<tabs::TabInterface*>& with = {});
// Puts `tab` (not pinned, already in the Space) in `window`'s Today before `before` or after `after`, as the sidebar's Today drop does. False when it could not (a row that is gone is passed over).
bool PlaceTodayTab(BrowserWindowInterface* window, tabs::TabInterface* tab, tabs::TabInterface* before, tabs::TabInterface* after);
// A pin (`tab`, a split view's first page; `folder` empty) or a folder (`folder`) of Space `space_id`, which sat in `from_list`, moves to a place in a list of the same Space, as a
// drop in the sidebar does: before `before` (an item of `list`; empty: at the end), or first with `first`. What to tell the person when that place, or the row, is not there any more; empty when it was moved, or is where it was.
std::u16string PlaceSpaceRow(BrowserWindowInterface* window, const std::string& space_id, tabs::TabInterface* tab, const std::string& folder,
                   const std::string& from_list, const std::string& list, const std::string& before, bool first);
// "Pin Current Page Below" in the menu of a pin that has gone on to another page: the tab, with its live page (nothing loads again), becomes a new pin right below, at the same level, and the pin it
// was is there again at its own address, unloaded, with its name and emoji. Not for a Favorite, which has no row, nor for a page of a split view.
bool CanPinCurrentPageBelow(tabs::TabInterface* tab);
bool PinCurrentPageBelow(tabs::TabInterface* tab);
// `browser` shows a Space that `left` (tabs of this window) just left: when one of them was in front, the nearest tab of the Space the window shows takes its place (a sleeping one
// does not), or a new tab does; the window keeps showing its Space. `also_in_space`: for tabs about to close, which are still in the Space (otherwise only tabs the Space no longer
// holds are looked at).
void KeepSpaceTabInFront(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& left, bool also_in_space = false);
// A pin (not a split view's) of `window` goes to Space `to_space` of its Profile at a place in it (`list` and `before` or `first`, as PlaceSpaceRow), without the window moving to that
// Space: the Spaces page stays open. Its Space and folder are set as Move to Space sets them (so sync sees a move), it goes beside its new neighbours, and a window that had it in
// front shows another tab of the Space it left. What to tell the person when it was not moved; empty when it was.
std::u16string MovePinToSpaceAt(BrowserWindowInterface* window, tabs::TabInterface* tab, const std::string& to_space, const std::string& list,
                                const std::string& before, bool first, const std::vector<tabs::TabInterface*>& with = {});
// The same in every window: a Space's look changed (previewed in the theme editor, saved, or the Profile's theme changed), and the cards of the Spaces page paint with it.
void RefreshAllLibrarySpaces();
// The Library's Spaces page, in every window that has it open, looks at its cards' snoozed rows again: a pin was snoozed, woke, came due or moved (window_pins.cc NotifyPinChanged, after a burst
// of changes has settled). Only the cards whose Space's sleeping pins differ from what they show are built again.
void RefreshSpacesSnoozed();
// Whether `view` is the Library's panel or inside it: a sideways scroll there
// belongs to the page (the Spaces board), never to the Space swipe.
bool IsInLibraryPanel(const views::View* view);
// The footer's row of Space icons (scrolls sideways when it overflows; a
// sideways swipe over it scrolls it instead of switching Space).
inline constexpr int kSpaceSwitcherViewID = 2187;
inline constexpr int kSpaceRowScrollViewID = 2188;  // The row's scroll area.
// Library, the row and "+". Not 2189: the Spaces menu button has it
// (kSpacesMenuButtonViewId), and what updates that button must not find this.
inline constexpr int kSidebarFooterViewID = 2186;
std::unique_ptr<views::View> CreateSpaceSwitcher(BrowserWindowInterface* browser);
void RefreshSpaceSwitcher(BrowserWindowInterface* browser);
// The person scrolled the row (its scroll area's contents): it no longer brings the shown Space's icon into view by itself.
void SpaceRowScrolledByHand(views::View* row);
void ShowSpaceIconPicker(BrowserWindowInterface* browser, std::string id);
void ShowProfileIconPicker(BrowserWindowInterface* browser);
void CloseLibrary(BrowserWindowInterface* browser);
std::unique_ptr<views::View> CreateArchivePanel(BrowserWindowInterface* browser);
// All Snoozed (crescent/all_snoozed_policy.h): the Library's page that lists every pin asleep now, in every Space of every Profile with a window. ShowAllSnoozed opens it as the Archive opens
// (the sidebar's Snoozed header, the Space menu and the command all call it); RefreshAllSnoozed builds its rows again after the sidebar's Snoozed section changed, when it is open in `browser`'s window.
std::unique_ptr<views::View> CreateAllSnoozedPanel(BrowserWindowInterface* browser);
void ShowAllSnoozed(BrowserWindowInterface* browser);
void RefreshAllSnoozed(BrowserWindowInterface* browser);
// ... which looks for the open panel under `root` (the sidebar's region, library_views.cc RefreshAllSnoozed).
void RefreshAllSnoozedPanel(views::View* root);
// The tab strip's Snoozed entry (tabs on top, crescent/snoozed_tab_policy.h): the same list as the panel, in a card that opens from the entry. The card's body is the panel's own list (rows, row
// menu, actions); `hooks` tell the card what happened in it.
struct SnoozedCardHooks {
  base::RepeatingClosure acted;            // a row was pressed, or an action of its menu chosen: the card closes
  base::RepeatingCallback<void(bool)> menu;  // a row's menu opened (true) or closed (false): the card stays while it is open
  base::RepeatingClosure resized;          // the rows were made again, and the card may need another size
};
std::unique_ptr<views::View> CreateAllSnoozedCard(BrowserWindowInterface* browser, SnoozedCardHooks hooks);
void RefreshAllSnoozedCard(views::View* card);
// What the entry shows for `window` (which has its tabs on top): how many rows the list has (0: the entry is absent), and a signature that changes when the list does.
struct SnoozedSummary {
  size_t count = 0;
  std::u16string soonest;  // when the first wakes, in the rows' words ("57m", "2h", "1d")
  std::string signature;
};
SnoozedSummary SummarizeSnoozed(BrowserWindowInterface* window);
// Whether `window` may have the entry at all (a normal window with Spaces, not a private one): where it may not, none is made, observed or looked into, and an entry whose window stops qualifying
// (its Spaces registry is no longer writable) is shut down at its next look.
bool CanHaveSnoozedTab(BrowserWindowInterface* window);
// The tab strip's entry of `browser`'s window (null where it has none): created once the strip is there; `ShowSnoozedTabCard` opens its card, kept until dismissed, and returns false where the window has
// no entry (vertical tabs, a private window), so the caller opens the sidebar's panel; `RefreshSnoozedTabs` looks again in every window after the sidebar's Snoozed section changed.
std::unique_ptr<views::View> CreateSnoozedTabEntry(BrowserWindowInterface* browser);
bool ShowSnoozedTabCard(BrowserWindowInterface* browser);
void RefreshSnoozedTabs();
// The sidebar footer's button: the Library (in a private window, which keeps
// none, a downloads button). Its hover list shows the recent downloads, and its
// badge counts the ones running (crescent/download_indicator_policy.h).
std::unique_ptr<views::View> CreateLibraryButton(BrowserWindowInterface* browser);
// Tabs on top: a downloads button with the same hover list and count; a click
// opens the Downloads page.
std::unique_ptr<views::View> CreateDownloadsButton(BrowserWindowInterface* browser);
// Whichever of the two is on screen in `view` (the sidebar's one in its card,
// too); null when neither is.
views::View* ShownDownloadButton(BrowserView* view);
// The hidden sidebar's corner (crescent/download_indicator.h): the download
// count, with the same hover list; a click opens the Downloads page.
std::unique_ptr<views::View> CreateDownloadCornerButton(BrowserWindowInterface* browser);
// Whether `button`'s recent downloads list is open; false for any other view.
bool IsDownloadListOpen(const views::View* button);
// Whether the Library's Downloads page is on screen in `view` and lists `item`.
bool LibraryListsDownload(BrowserView* view, download::DownloadItem* item);
void ShowFolderPinContext(tabs::TabInterface* tab, const gfx::Point& point, ui::mojom::MenuSourceType source);
// The menu a right-click on the tab's own row or tile in the sidebar opens, at `point` (screen): for a tab of any Space of its window (a Favorite's tile on a card of the Spaces page).
// `over`: a view of the window the person is in, when that may be another one than the tab's (the tab's own would come to the keyboard, with the tab in front).
// `space`: for a Favorite, which is of every Space, the one of the card it is on.
void ShowSidebarTabMenu(tabs::TabInterface* tab, const gfx::Point& point, ui::mojom::MenuSourceType source, views::View* over = nullptr, const std::string& space = std::string());
// Set with every menu of a tab: the Space whose card a Favorite's menu was opened on, "" in the sidebar.
void SetMenuSpace(BrowserWindowInterface* browser, const std::string& space);
// Whether the menu is a Favorite's on the card of a Space the window does not show: what closes the other tabs is left out, they would be those of the Space it shows.
bool MenuOnFavoriteElsewhere(tabs::TabInterface* tab);
// While it lives, a tab made in `browser` that has no Space yet is of the Space of `beside`, which the window need not show, and not of the one it shows.
class ScopedNewTabSpace {
 public:
  ScopedNewTabSpace(BrowserWindowInterface* browser, tabs::TabInterface* beside);
  ScopedNewTabSpace(const ScopedNewTabSpace&) = delete;
  ScopedNewTabSpace& operator=(const ScopedNewTabSpace&) = delete;
  ~ScopedNewTabSpace();

 private:
  base::WeakPtr<BrowserWindowInterface> browser_;
  std::string before_;
};
std::string SpaceForNewTab(BrowserWindowInterface* browser);
// Where a dialog about a tab of `window` opens: over the browser window the person is in (the menu of a tile on the Spaces page is often of another Profile, whose window is hidden), else over
// `window` itself.
gfx::NativeWindow DialogWindowFor(BrowserWindowInterface* window);
BrowserWindowInterface* DialogBrowserFor(BrowserWindowInterface* window);
// The menu a right-click on a folder's row in the sidebar of `window` opens, at `point` (screen), for a folder of any Space (a row on a card of the Spaces page). `over`: a view of the window with the pointer.
void ShowSidebarFolderMenu(BrowserWindowInterface* window, const std::string& folder, views::View* over, const gfx::Point& point, ui::mojom::MenuSourceType source);
// Whether the window the person is in shows the Library's Spaces page.
bool SpacesPageInFront();
// "New Tab" of the Space menu for a Space with a card on the Spaces page that `shown` shows: as the card's own "New Tab" row. False when it shows none (the caller goes to the Space itself).
// `below`: for "New Tab Below", the tab whose row the menu is on.
bool NewTabOnSpacesPage(BrowserWindowInterface* shown, const base::FilePath& profile, const std::string& space, tabs::TabInterface* below = nullptr);
// "New Tab Below" in the menu of `tab`'s row, in the sidebar or on the Spaces page's card (whose Space the menu is about: ScopedNewTabSpace). No page is made: the
// command bar opens, and the page chosen there goes below that row (OpenCommandBarBelow, command_bar.h). False, and nothing done, for a window without a command bar.
bool OpenNewTabBelow(tabs::TabInterface* tab);
std::unique_ptr<views::View> CreateSidebarFolderActions(BrowserWindowInterface* browser);
// "On your other computers": the collapsed section under Today with the open tabs of the other computers and phones (crescent/other_computers.h). It shows nothing until the window's
// Space is known; RefreshOtherComputers looks again (the Space changed, or what the Hub said did).
std::unique_ptr<views::View> CreateOtherComputersSection(BrowserWindowInterface* browser);
void RefreshOtherComputers(BrowserWindowInterface* browser);
std::unique_ptr<views::View> CreateSpacesButton(BrowserWindowInterface* browser);
std::unique_ptr<views::View> CreateFoldersPanel(BrowserWindowInterface* browser);
// For one of those folder views, what a row dragged past it needs
// (crescent/sidebar_row_drop.h SidebarFolderBlock; its `rect` is the caller's):
// whether it holds its place before the pin under it, and its header's height.
// nullopt for any other view.
std::optional<SidebarFolderBlock> FolderBlockOf(const views::View& view);
// The Space's pinned section interleaves folders with loose pins
// (sidebar_outline.h). The folders panel keeps one view per top-level folder
// beside itself in the pinned container. `rows` are the loose pinned rows'
// pin identities in their order; the result has rows.size() + 1 lists: the
// folder views before each row, then those after the last row.
std::vector<std::vector<views::View*>> PlaceFolderBlocks(views::View* panel,
                                                         const std::vector<std::string>& rows);
// Imported pages not yet in the sidebar, shown after the pinned rows; null
// when there are none.
views::View* ImportedPagesBlock(views::View* panel);
// Arc's "Drag to add Favorites" card, shown above the Space while it has no
// Favorites; its close button sets kFavoritesHintDismissedPref.
std::unique_ptr<views::View> CreateFavoritesHint(BrowserWindowInterface* browser);
bool IsFavoritesHintDismissed(BrowserWindowInterface* browser);
// Settings › Appearance (tab_appearance.h): the Favorites per row the window's
// Profile wants (as stored; the grid fits it to the sidebar), and the opacity
// to draw `tab` at (255, or dimmer for a tab that isn't loaded when the
// Profile asks for that).
int FavoriteColumnsWanted(BrowserWindowInterface* browser);
uint8_t TabOpacity(tabs::TabInterface* tab);
// New Folder in a given Space (the Space menu): the folder is there at once, called "New Folder", and its name is typed in its row (row_rename.h), in the sidebar or on the card of the Spaces
// page the person is on. Where neither shows the Space (the menu of another Space's icon in the footer, a collapsed or hidden sidebar) a dialog asks for the name first.
void ShowCreateFolderInSpace(BrowserWindowInterface* browser, const std::string& space_id);
// "New Folder Below" in the menu of a pinned row: the same, right below that row and at its level.
bool CanMakeFolderBelow(tabs::TabInterface* tab);
void MakeFolderBelow(tabs::TabInterface* tab);
// Writes a new folder of `space` called `name`: where new folders go, or right below the row of `below`. Its id; "" when it was not made. And a new name for one (never an empty one).
std::string MakeSidebarFolder(Profile* profile, const std::string& space, const std::u16string& name, tabs::TabInterface* below);
bool NameSidebarFolder(Profile* profile, const std::string& folder, const std::u16string& name);
// Whether the window the person is in shows the Spaces page with a card of that Space; and the name field on that card's row of a folder that was just made.
bool SpacesPageHasCard(Profile* profile, const std::string& space);
void NameFolderOnCard(Profile* profile, const std::string& space, const std::string& folder);
void RefreshFoldersPanel(BrowserWindowInterface* browser);
// A tab's title, address, icon or load state changed: its row in a folder takes it in place (the folders are looked at again
// only where the change can move rows).
void RefreshFolderRow(BrowserWindowInterface* browser, tabs::TabInterface* tab);
// Scrolls the sidebar's list to the row of `tab`, the page in front, once the Space and the folders that show it are laid out. Chromium scrolls to a row of the
// strip by itself when its page comes to the front; a pin in a folder has its row in the folder, which a shut folder shows only after that.
void RevealTabRow(BrowserWindowInterface* browser, tabs::TabInterface* tab);
// Whether the Profile's session is still being restored: the sidebar is brought up to date once when it is done, not once for every
// tab restored (RefreshSpaces).
bool SpaceRefreshWaitsForRestore(BrowserWindowInterface* browser);
std::set<std::string> PresentedFolderIDs(BrowserWindowInterface* browser);
std::vector<std::pair<std::string, std::u16string>> PinFolderChoices(tabs::TabInterface* tab);
bool MovePinToFolder(tabs::TabInterface* tab, std::string_view id);
// Rows dragged onto rows (crescent/sidebar_row_drop.h). Whether a drag of
// `dragged` in `browser` is a single page's row, which can join rows.
bool CanDragJoin(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& dragged);
// What a drop of the dragged row onto the middle of `target`'s row would do.
// `space`: the Space the row is in, for a card of the Spaces page (a page of any Space of the window can join it); "": the one the window shows.
RowJoin RowJoinFor(const std::vector<tabs::TabInterface*>& dragged, tabs::TabInterface* target, const std::string& space = std::string());
// The dragged page joins `target`'s row in a split view, just before the row's
// page `before`, or as the last page when `before` is null or is not (any more)
// one of the row's pages (crescent::JoinSlotAt picks the place): it
// becomes pinned or unpinned and takes the folder as that row is, and comes to
// the front. A pin that joins a row in Today keeps its saved address with its
// tab. False when the page was not joined. Unless RowJoinFor says kYes nothing
// is touched; if a model observer closes, moves or adds a page while they are
// being joined, it stops there and the steps already taken stay (the page may
// have changed section or folder, or the row's split view be dissolved).
// `space`: as in RowJoinFor. `bring_front`: false leaves the page in front (a row of a Space the window does not show).
bool JoinRow(tabs::TabInterface* dragged, tabs::TabInterface* target, tabs::TabInterface* before = nullptr, const std::string& space = std::string(), bool bring_front = true);
// A Favorite leaves the grid: it is a pin of `space`, the first at the top level, until the caller puts it where it goes.
void LeaveFavorites(BrowserWindowInterface* window, tabs::TabInterface* tab, const std::string& space);
// A page dropped on the middle of a row of a card of the Spaces page, in the Space `space` of `window`: it joins that row (JoinRow), before the row's page `before` or last. From another Space
// it moves there with it. What the person is told when it cannot; empty when it did.
std::u16string JoinTabToRowAt(BrowserWindowInterface* window, tabs::TabInterface* tab, tabs::TabInterface* target, tabs::TabInterface* before, const std::string& space);
// The mark of that: the row as the drop would leave it, drawn over `board` as the sidebar draws it over its own rows (one drawing, one rule for the place). `row`: the row's whole bounds on screen,
// `shown`: the part of them in view. Returns the row's page the dragged one would go before (null: last).
tabs::TabInterface* ShowCardJoin(views::View* board, tabs::TabInterface* dragged, tabs::TabInterface* target, const gfx::Rect& row, const gfx::Rect& shown, bool full, const gfx::Point& point, const ThemeTokens& tokens);
// Before a pin's row leaves its place to join another row: the folders of its
// list keep their places without it.
void LeaveFolderPlaces(tabs::TabInterface* pin);
// A pinned split view dragged onto a folder files into it as one row, last.
void MoveSplitRowToFolder(tabs::TabInterface* page, const std::string& folder);
// Tabs dragged in the sidebar can drop on a folder (they join it, pinned), on
// a page's row (a single page joins it in a split view) or on another Space's
// icon in the footer (they move to that Space), as in Arc;
// sidebar_drop_resolver.h picks the zone. `region` is the vertical tab strip
// region of the window under the pointer; the zone under `point_in_screen`
// is highlighted until EndSidebarDrop(). `favorites`: the drag holds a
// Favorite, which belongs to every Space, so no Space icon takes it.
struct TabsDropPlan;  // folder_views.cc
struct SidebarDropTarget {
  std::string folder;
  std::string space;
  std::string join;  // A tab's handle: the drop joins the dragged page to its row.
  // The handle of the row's page the dragged page goes before; empty: after the row's last page. A page, not a number: another page may close
  // between the preview and the drop.
  std::string join_before;
  bool full = false;  // Over a split view of four, which takes nothing: the drop does nothing.
  // The drag is one row (a single page that can join rows, or a pinned split
  // view): while it moves, it is reordered by the pointer (RowSlotAt);
  // `joins`: a page, which stays off each row's middle.
  bool by_pointer = false;
  bool joins = false;
  gfx::Rect zone;  // Screen coordinates; the drop must land inside it.
  // A drag drawn by the line (DropsByLine): where the tabs would be placed, among the pins or in Today (kept as the
  // sidebar's own drop target, folder_views.cc). Null: no place, or a folder, Space or row above.
  std::shared_ptr<const TabsDropPlan> plan;
};
// Whether a drag of `dragged` shows where it lands by the sidebar's line, as a drag of the pins in folders does, and changes nothing until the
// drop: tabs of one window's shown Space, or Favorites (which are of every Space), none in a tab group. Any other drag is Chromium's own, which moves
// the tabs as the pointer goes (a page from another window or Space, a tab group).
bool DropsByLine(const std::vector<tabs::TabInterface*>& dragged);
// The line for a drag of tabs that `DropsByLine`: the one insertion line (or the outline round a folder or Space icon, or the row a page joins)
// at the closest place under `point_in_screen` in the pinned rows, Today and the footer, until EndSidebarDrop(). `region`: the vertical tab
// strip region. The rows stay where they are; the target says where the drop lands (`plan`, or the folder, Space or row as UpdateSidebarDrop).
SidebarDropTarget UpdateTabsDrop(views::View* region, const gfx::Point& point_in_screen,
                                 const std::vector<tabs::TabInterface*>& dragged,
                                 base::FunctionRef<bool(const views::View&)> dragging);
// The drop of `tabs` at the place `plan` named: they are pinned or unpinned as the place is, then put there, together, in the order they had.
void ApplyTabsDrop(std::vector<base::WeakPtr<tabs::TabInterface>> tabs, std::shared_ptr<const TabsDropPlan> plan);
// QA only (sidebar_bench.cc): ApplyTabsDrop of `tab`, posted as the strip posts a drop: `today` to the top of Today, else last among the pins.
void PostBenchDrop(tabs::TabInterface* tab, bool today);
// `dragged`: the tabs being dragged; `dragging`: whether a view is one of them
// (never a target).
SidebarDropTarget UpdateSidebarDrop(views::View* region, const gfx::Point& point_in_screen, bool favorites,
                                    const std::vector<tabs::TabInterface*>& dragged,
                                    base::FunctionRef<bool(const views::View&)> dragging);
// A drag across the sidebar's pinned and Today sections (`pinned`: to the pins, else to Today; nullopt: no change):
// shows the line, or the Favorites' outline (`favorite`), where the drop lands: after the pins, or at the top of
// Today. Nothing for a split view, which this drag leaves where it is.
void ShowSectionDrop(views::View* region, std::optional<bool> pinned, bool favorite,
                     const std::vector<tabs::TabInterface*>& dragged);
// The drop of `dragged` tabs on the Favorites grid, with the pointer at `point_in_screen` over it: the grid has opened a slot at the place they would
// take (PinnedTabContainerView, by the strip's own drag), and the copy under the pointer is a tile the size of the grid's with the favicon alone, where
// a row would be (the dragged views are made transparent, never moved, as under the join preview). No outline round the grid. A Favorite dragged is
// shown the same way: its own tile is out of the grid meanwhile. Ended by EndSidebarDrop, or the next UpdateTabsDrop / ShowSectionDrop.
void ShowFavoritesDrop(views::View* region, const gfx::Point& point_in_screen, const std::vector<tabs::TabInterface*>& dragged,
                       base::FunctionRef<bool(const views::View&)> dragging);
// The dragged rows keep their places showing, dimmed, while a drag by the line (DropsByLine) carries the tabs' own views under the pointer: called
// once as the drag starts with the strip's dragged views (a tab's, or a split view's), at their places in the list.
void BeginDragSources(views::View* region, const std::vector<views::View*>& dragged);
// Told by the sidebar's layouts: the place a layout gave the dragged `view`, in its parent's coordinates (a drag by the line keeps the places of the rows it
// drags, which the dimmed marks follow). Nothing while no drag holds marks.
void NoteDraggedSlot(const views::View* view, const gfx::Rect& slot);
// The line or outline of a drop is not shown (the pointer is over something that has its own mark).
void HideDropMark();
void EndSidebarDrop();
// A drag has begun in the sidebar of the window `in_window` is in (a tab drag, the line drag, Chromium's live drag, a folder pin's or a folder's
// ghost): the tab hover card that shows, or waits to open, is put away, and none opens until the returned scope is gone and the pointer has moved
// again (crescent/sidebar_hover_cards.h). Hold it as long as the drag goes on.
std::unique_ptr<HoverCardDragScope> HoldHoverCardsForDrag(views::View* in_window);
// The footer's icons for `browser`'s other Spaces of its own Profile.
std::vector<SidebarDropZone> SpaceDropZones(views::View* root, BrowserWindowInterface* browser);
bool CanMoveTabToSpace(tabs::TabInterface* tab);
std::vector<std::pair<std::string, std::u16string>> SpaceMoveChoices(tabs::TabInterface* tab);
bool MoveTabToSpace(tabs::TabInterface* tab, std::string_view id);
// Several tabs selected in one window (crescent/bulk_tabs.h). Each move is
// all or nothing: the choices are empty, and the move refused, unless every
// tab can go. Moving to a Space takes split panes along and opens that Space
// on the active tab, or else the first moved one.
BulkTabFacts BulkFactsForTab(tabs::TabInterface* tab);
std::vector<std::pair<std::string, std::u16string>> BulkFolderChoices(const std::vector<tabs::TabInterface*>& tabs);
bool MovePinsToFolder(const std::vector<tabs::TabInterface*>& tabs, std::string_view id);
// Selecting tabs in the sidebar (crescent/bulk_tabs.h): ⇧-click on a row selects the rows from the
// anchor to it as the sidebar draws them (Favorites, pins, the pins of open folders, Today), not in the
// tab strip's own order; `add` keeps the selection already made. False when the anchor or the row isn't
// drawn, and the caller uses Chromium's range. ⌘-click on a folder selects the pins it holds, or takes
// them out when they all are selected; false for a folder with none.
std::vector<tabs::TabInterface*> VisibleSidebarTabs(BrowserWindowInterface* browser);
bool ExtendSelectionInSidebar(BrowserWindowInterface* browser, tabs::TabInterface* target, bool add);
// These tabs become the selection of the window with `target` in front and the anchor where it is (`add`: they join the selection), set in one go; a split view's pages go together. One that has left the window is left out.
void SelectTabRange(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& range, tabs::TabInterface* target, bool add);
bool ToggleFolderSelection(BrowserWindowInterface* browser, const std::string& folder);
// The key that adds a tab to the selection or takes it out (⌘; Control on Windows).
bool IsSelectionModifierDown(const ui::Event& event);
// ⇧ / ⌘ / ⇧⌘-click on a pin's row.
void SelectPinRow(BrowserWindowInterface* browser, tabs::TabInterface* tab, bool range, bool toggle);
std::vector<std::pair<std::string, std::u16string>> BulkSpaceMoveChoices(const std::vector<tabs::TabInterface*>& tabs);
bool MoveTabsToSpace(const std::vector<tabs::TabInterface*>& tabs, std::string_view id);
// "Move to" (crescent/move_to_policy.h, move_to_panel.cc): tabs go to a
// Space and a place in it. `folder` "" is the top level of the Space's pins;
// `pin` false keeps unpinned tabs unpinned ("Keep in Today"). Pinned tabs go
// last in their list. All or nothing, for tabs of one window that are in its
// Space, not Favorites, split panes or grouped. A move to another Space opens
// it on the tab in front (or the first moved one), as Move to Space does.
struct MoveTarget {
  std::string space;
  std::string folder;
  bool pin = true;
  // Snooze the tabs there (crescent/snooze_policy.h): until this time, 0 for none. They are
  // pinned, and a move to another Space does not open it.
  int64_t snooze_until_ms = 0;
};
bool CanMoveTabsTo(const std::vector<tabs::TabInterface*>& tabs);
bool MoveTabsTo(const std::vector<tabs::TabInterface*>& tabs, const MoveTarget& target);
// Tabs follow the Space just made by "New Space…" (they were in the window's
// Space until it was created): into it as they are, pins loose at its top.
bool MoveTabsToCreatedSpace(const std::vector<tabs::TabInterface*>& tabs, std::string_view space);
// Snooze (crescent/snooze_policy.h): a pin that is not a Favorite or a split
// pane can sleep until a time, then it comes back with a "Due" label.
bool CanSnoozeTab(tabs::TabInterface* tab);
// Sleeps `tab` until `until_ms` (in the future): another tab of the window's
// Space takes its place in front, and its page unloads when it can.
bool SnoozeTab(tabs::TabInterface* tab, int64_t until_ms);
// Wake Now and Dismiss: the pin is awake and carries no label.
void WakeTab(tabs::TabInterface* tab);
// "Custom…": asks how long (a number and minutes, hours, days or weeks) and calls
// `chosen` with the wake time, in milliseconds since the Unix epoch. Nothing
// happens on Cancel.
void ShowSnoozeCustom(BrowserWindowInterface* browser, base::OnceCallback<void(int64_t)> chosen);
// A pin that sleeps (here, or because another window snoozed its copy) leaves the front of its window and unloads.
void SettleSnoozedTab(tabs::TabInterface* tab);
bool IsTabAsleep(tabs::TabInterface* tab);
bool IsTabDue(tabs::TabInterface* tab);
int64_t NowMs();
// The sidebar's Snoozed section, which the pinned container lays out after the pins.
views::View* SnoozedPinsBlock(views::View* panel);
// The tab menu's "Move To" submenu: the Spaces, each opening the places in it (the top level, Today, the
// last folders used, its folders) and "Remind Me"; "New Space…" and "Find Folder…" below. A real submenu,
// so the menu opens it on hover and the keys work as for any submenu. Null when there is nowhere to move to.
// The caller adds it with AddSubMenu and keeps it as long as the menu.
std::unique_ptr<ui::SimpleMenuModel> MakeMoveToMenu(const std::vector<tabs::TabInterface*>& tabs);
// "Find Folder…": a panel with the Spaces on the left and a Space's folders on the right, a box that
// filters them as you type, and the "Remind me" times.
void ShowMoveToPanel(const std::vector<tabs::TabInterface*>& tabs);
// Splits of up to four pages (crescent/split_layout.h): `tab` joins the split
// in front as its last page, when it has room and the tab matches it (same
// pinned state and group, in the window's Space, not a Favorite or already
// split).
bool CanAddTabToActiveSplit(tabs::TabInterface* tab);
bool AddTabToActiveSplit(tabs::TabInterface* tab);
// A page of a split of more than two closed: the others stay a split (the
// tab strip dissolves the whole split first). `remaining` are its other tabs.
void KeepSplitAfterClose(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& remaining,
                         split_tabs::SplitTabVisualData visual_data);
// A Space of `window`'s Profile being deleted, its tabs `tabs` in every window: closes those that go to the Archive of
// Space `into` (each page once, a pin at its saved address and no longer a pin, a split view as one), and returns the
// others, for the caller to close without a record: blank and browser pages, and other windows' copies of a pin. In a
// window without an Archive every tab is returned. `why`, with no default: a pin that leaves the pins here is deleted by the person (kPersonDeleted) or by the apply round (kApplied: no marker).
std::vector<base::WeakPtr<content::WebContents>> CloseTabsIntoArchive(
    BrowserWindowInterface* window, const std::vector<base::WeakPtr<content::WebContents>>& tabs,
    const std::string& into, removals::Why why);
// The page of `profile` whose tab was `identity` and closed last was archived because the computer called `from` asked: its Archive entry says so.
void NoteArchivedFrom(Profile* profile, const std::string& identity, const std::string& from);
// Whether `window` can put pages in the Archive now: its Profile has one and the restore service behind it is there (CloseTabsIntoArchive closes every tab without a record when it is not).
bool ArchiveIsUsable(BrowserWindowInterface* window);
// How many of `tabs` the Archive cannot list and that show something (data: documents, extension pages, internal pages that are not pins): CloseTabsIntoArchive closes those without a record.
size_t TabsNotArchivable(const std::vector<base::WeakPtr<content::WebContents>>& tabs);
// What the Archive holds of Space `from`, and the pages an import left it that were never opened, go to Space `into`. Returns the ids of the import's pages the Archive did not take (an
// address of an older build over its limit, a managed Archive): the import keeps those (imported_state.h RetireImportedSpaceNodes) rather than lose the page from both.
// `take_unopened` false: only the Archive's own entries and records move (Export into Folder keeps the unopened pages as imported pages of `into`).
std::set<std::string> MoveArchiveOfSpace(Profile* profile, const std::string& from, const std::string& into, bool take_unopened = true);
// What a closed tab keeps of the split view it is in at `index` (crescent/split_rejoin.h); nothing for a tab in none.
void PopulateSplitPages(TabStripModel* model, int index, std::map<std::string, std::string>* data);
void PopulateSpaceWindowData(BrowserWindowInterface* browser, std::map<std::string, std::string>* data);
bool RestoreSelectedSpace(BrowserWindowInterface* browser, const std::map<std::string, std::string>& data);
// A window a Profile switch hid (it keeps its pages) is recorded in the
// session and hidden again when the session is restored, as long as another
// window is shown.
bool IsHiddenByHandOff(BrowserWindowInterface* browser);
void RestoreHandedOffWindow(BrowserWindowInterface* browser, const std::map<std::string, std::string>& data);
// Held around the launch of one of the last open Profiles. After a crash a Profile without pins starts with a plain new window, which no
// session restore makes: it goes by the same rule as the restored ones, so one Profile's window is on screen, the one that was in front.
base::ScopedClosureRunner CrashedStart(Profile* profile);
void QueueSelectedSpaceRestore(BrowserWindowInterface* browser, const std::map<std::string, std::string>& data);
void ApplyQueuedSpaceRestore(BrowserWindowInterface* browser);
void ForgetSpaceView(BrowserView* view);
bool WillKeepWindowOnTabClose(BrowserWindowInterface* browser,
                              const std::vector<tabs::TabInterface*>& closing,
                              TabCloseKind kind);
void EnsureSpaceSurvivor(BrowserWindowInterface* browser,
                         const std::vector<tabs::TabInterface*>& closing,
                         TabCloseKind kind = TabCloseKind::kProgrammatic);
bool CanUseSpaces(BrowserWindowInterface* browser);
std::string ActiveSpace(BrowserWindowInterface* browser);
std::string SpaceForTab(BrowserWindowInterface* browser, const tabs::TabInterface* tab);
bool IsTabInActiveSpace(BrowserWindowInterface* browser, const tabs::TabInterface* tab);
// Whether a command given on the tab `on` reaches `tab` too: the two are of one Space, which the window need not show (a card of the Spaces page). A Favorite is of every Space.
bool SharesSpaceWith(BrowserWindowInterface* browser, const tabs::TabInterface* tab, const tabs::TabInterface* on);
// `open`: the tab of the window that comes to the front, in place of the one that was in front there last. `blank`: none of the Space's pages does, but its empty page (what "New Tab" shows behind
// its dialog in a Space the window did not show).
bool SwitchSpace(BrowserWindowInterface* browser, std::string_view id, tabs::TabInterface* open = nullptr, bool blank = false);
// Which Space the window shows is settled at once; the walk over the tabs and the views that follow it run once per task however
// many times this is asked (the tab strip tells of every tab, and a click can ask three times).
void RefreshSpaces(BrowserWindowInterface* browser, bool follow_active = true);
// The strip's tabs only changed which is selected or in front: the sidebar is not walked again unless the window now shows
// another Space.
void RefreshSpacesAfterSelection(BrowserWindowInterface* browser);
// Skip RefreshSpaces while paused (bulk tab insertion); calls nest. Call
// RefreshSpaces once after unpausing.
void PauseSpaceRefresh(bool paused);
void SetSpaceViewRoot(BrowserView* view, RootTabCollectionNode* root);
bool IsSpaceViewHidden(const views::View* view);
// A burst of changes to the sidebar's views (a folder's rows put in, tab views shown and hidden for a Space switch): the tab strip's animating
// layouts calculate their target again once when the last one of these goes, not for every view that changed (a pass over every tab, about a
// millisecond each at 600 tabs). They nest. (folder_views.cc)
class TabLayoutBatch {
 public:
  TabLayoutBatch();
  TabLayoutBatch(const TabLayoutBatch&) = delete;
  TabLayoutBatch& operator=(const TabLayoutBatch&) = delete;
  ~TabLayoutBatch();
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
// A tab of `browser` changed (its page, title, loading): refreshes the sidebar when the tab stops or starts
// being a Space's empty state (crescent/command_bar.h, IsSpaceFiller), which shows no row.
void OnSpaceTabChanged(BrowserWindowInterface* browser, tabs::TabInterface* tab);
}  // namespace crescent
