// Copyright 2026 Crescent Authors. MIT License.
// The sidebar's row layer, as the Library's Spaces page uses it (docs/sidebar-rows-design.md 3.2, 3.4): a list of a Space's pinned rows that builds
// views only for the rows near what shows.
// - The rows are a flat outline (SpaceOutline's order). The list keeps their keys, which folders are open, and each shown row's place
//   (sidebar_row_list_policy.h), so a long list costs the same to lay out as a short one.
// - A row is one painted view (SidebarRowView): its icon, its title, its hover and pressed look and the "-" or "x" at its end are drawn, not
//   built from a button, an image, a label and a layout. A row that leaves the band goes to a pool and is bound to another row when needed.
// - A refresh gives the list the Space's rows again; it compares them with what it has (sidebar_outline_model.h DiffOutline) and moves, adds
//   or repaints only what differs. A title that changed repaints one row.
// Rows held by the keyboard (the focused row and the one before and after it, so Tab goes on) or by a drag are never recycled.
#pragma once
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/task/cancelable_task_tracker.h"
#include "crescent/attention_dot.h"
#include "crescent/prism_views.h"
#include "crescent/row_rename.h"
#include "crescent/row_rename_policy.h"
#include "crescent/sidebar_row_metrics.h"
#include "crescent/sidebar_outline_model.h"
#include "crescent/sidebar_row_list_policy.h"
#include "crescent/split_row.h"
#include "crescent/tab_appearance.h"
#include "crescent/themes.h"
#include "crescent/workspace_commands.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/accessibility/ax_virtual_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/context_menu_controller.h"
#include "ui/views/view.h"
#include "ui/views/view_observer.h"

class GURL;
class Profile;
namespace favicon_base { struct FaviconImageResult; }
namespace ui { class MouseEvent; }

namespace crescent {

class SidebarRowAX;
class SidebarRowButton;
class SidebarRowList;
class SidebarRowView;

// What a list asks of what owns it (the Spaces page): the page is held still while a row is pressed, and takes the drag.
struct SidebarRowListHooks {
  // A pin, a Today tab, an imported pin not made yet or a folder was clicked, or Return was pressed on it; or the divider's "↓ Clear" (Clear Today).
  base::RepeatingCallback<void(const SpaceOutlineRow&)> activate;
  // A ⌘-click or (`range`) a ⇧-click on the row of an open page.
  base::RepeatingCallback<void(const SpaceOutlineRow&, bool range, bool add)> select;
  // The left button went down on a row: `draggable` (a pending imported pin is not).
  base::RepeatingCallback<void(bool draggable)> pressed;
  // The press is over (capture lost, or a press that was no drag began elsewhere).
  base::RepeatingClosure press_ended;
  // The pointer moved with the button down: true while a drag has the event. `press`: where the press was, in the row's coordinates.
  base::RepeatingCallback<bool(views::View* row, const SpaceOutlineRow&, const gfx::Point& press, const ui::MouseEvent&)> dragged;
  // The button is up: true when there was a drag (so it is no click).
  base::RepeatingCallback<bool(views::View* row, const ui::MouseEvent&)> released;
  // The "x" at the end of a Today row was pressed: its page closes (into the Archive).
  base::RepeatingCallback<void(const SpaceOutlineRow&)> close_row;
  // The slashed alarm clock at the end of a snoozed row was pressed: its pin wakes. And "Wake All" at the end of the Snoozed header: every pin the card's Space has asleep wakes.
  base::RepeatingCallback<void(const SpaceOutlineRow&)> wake_row;
  base::RepeatingClosure wake_all;
  // A right click on a row, or Shift-F10: the menu of the row's thing. `page`: of a split view's pages, the one under the pointer. `point`: on the screen.
  base::RepeatingCallback<void(const SpaceOutlineRow&, base::WeakPtr<tabs::TabInterface> page, const gfx::Point& point, ui::mojom::MenuSourceType)> menu;
};

// The facts of a page's row (or tile) that change while it shows: whether it is in front or selected, how strong it is drawn, whether it wants attention, its alert, its
// address, whether it has an icon of its own yet, its tab's handle. Read from `row.tab`; nothing for a row with none.
void ReadOutlineFacts(SpaceOutlineRow& row);
// Whether the page wants the person (the red dot, but for what its icon shows meanwhile).
bool TabWantsAttention(tabs::TabInterface* tab);
// The dot and the sound of one page, as its row shows them.
PageMarks PageMarksOf(tabs::TabInterface* tab);
// What a shut folder says beside its name of the pages in it (", audio playing", ...), for a screen reader.
std::u16string FolderMarksWords(const PageMarks& marks);
// A pin's row brought up to date: its text (a split view's pages joined) and its facts. True when something changed.
bool RefreshOutlinePin(SpaceOutlineRow& row);
// The outline model's entry for a row.
OutlineEntry EntryOf(const SpaceOutlineRow& row);

// A page's own icon, wherever a card shows the page: its favicon as the tab shows it, else the one stored for its address, else none (a globe is drawn). `found` runs when one that had to be
// looked up in the favicon database is there.
class PageIconFinder {
 public:
  explicit PageIconFinder(base::RepeatingClosure found);
  ~PageIconFinder();
  void Look(Profile* profile, tabs::TabInterface* tab);
  // A page with no tab yet, by its address.
  void LookAddress(Profile* profile, const GURL& url);
  void Reset();
  const std::optional<gfx::ImageSkia>& image() const { return image_; }
  // The page's icon, or the globe in `ink`.
  ui::ImageModel Model(SkColor ink) const;
  // The page's icon; for one with none, the globe the tab strip shows on a dark or a light row (`on_dark`), or a glyph in `glyph` (a plain button's: the folders' pins).
  void Paint(gfx::Canvas* canvas, const gfx::Rect& at, bool on_dark, const ThemeTokens& tokens, std::optional<SkColor> glyph = std::nullopt) const;

 private:
  void OnImage(const std::string& key, const favicon_base::FaviconImageResult& result);
  const base::RepeatingClosure found_;
  std::optional<gfx::ImageSkia> image_;
  bool themify_ = false;  // an icon of the browser's own
  std::string key_;  // the lookup under way, or done, for image_
  base::CancelableTaskTracker tasks_;
  base::WeakPtrFactory<PageIconFinder> weak_{this};
};

// One row of the list, painted.
class SidebarRowView : public views::View, public views::ContextMenuController, public RenameRow {
  METADATA_HEADER(SidebarRowView, views::View)
 public:
  SidebarRowView(SidebarRowList* list, bool folder);
  ~SidebarRowView() override;
  // The list's row `index` is this row's now (`reset`: also forget the pointer's state: the view comes from the pool).
  void Bind(size_t index, bool reset);
  size_t index() const { return index_; }
  const std::string& key() const { return key_; }
  bool folder() const { return folder_; }
  const SpaceOutlineRow& row() const;
  // The row's icon as a model (a page's own, or the globe or folder glyph), for the lifted copy of a dragged row.
  ui::ImageModel IconModel() const;
  // The folder's glyph and name: shut or open.
  void SetFolderOpen(bool open);
  // The row goes back to the pool: nothing it was waiting for (an icon) comes to it. It stays a child of the list with no size, no keyboard and no
  // place in the accessibility tree (a child that comes and goes lays the whole window out again).
  void Park();
  // The keyboard is on this row's button: tell assistive technology which node.
  void FocusAX();
  bool FocusButton();
  // The divider's "↓ Clear": where it is, and whether it shows (the pointer or the keyboard is on the line, and Today has rows).
  gfx::Rect ClearRect() const;
  bool ClearShown() const;
  // The "-" or "x" at the row's end (a pin's, or a Today row's "x"): where it is, whether it is drawn now (the pointer or the keyboard is on the row), and its press.
  gfx::Rect ButtonRect() const;
  bool ButtonDrawn() const;
  PinRowButton button_kind() const { return button_; }
  void PressButton(const ui::Event& event);
  // The button the page has now (another window may have closed its copy, a pin may have been unpinned), drawn, and reachable by the keyboard only while it is drawn.
  // The pages' icons looked up again.
  void RefreshIcons();
  bool RefreshButtonKind();  // true when it is another one now
  void UpdateButton();
  // Pressed and not yet released (or dragged): such a row is never given back to the pool.
  bool Pressed() const;
  // Its name is being typed in it: nor is this one.
  bool Renaming() const { return rename_prefix_.has_value(); }

  // crescent::RenameRow: a double click renames a page's row in place, and a new folder is named in its own, as in the sidebar.
  views::View* RenameView() override;
  Title RenameTitle() override;
  tabs::TabInterface* RenameTab() override;
  std::string RenameFolder() override;
  gfx::Rect RenameArea() override;
  void SetRenamePrefix(std::optional<std::u16string> prefix) override;

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override;
  gfx::Size CalculatePreferredSize(const views::SizeBounds&) const override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  bool OnMouseDragged(const ui::MouseEvent& event) override;
  void OnMouseReleased(const ui::MouseEvent& event) override;
  void OnMouseCaptureLost() override;
  void OnMouseEntered(const ui::MouseEvent& event) override;
  void OnMouseExited(const ui::MouseEvent& event) override;
  bool OnKeyPressed(const ui::KeyEvent& event) override;
  void OnFocus() override;
  void OnBlur() override;
  ui::Cursor GetCursor(const ui::MouseEvent& event) override;
  bool HandleAccessibleAction(const ui::AXActionData& action_data) override;
  void Layout(PassKey) override;
  void AddedToWidget() override;
  // views::ContextMenuController:
  void ShowContextMenuForViewImpl(views::View* source, const gfx::Point& point, ui::mojom::MenuSourceType source_type) override;

 private:
  void ForgetRenamePrefix();
  SkColor TitleInk() const;
  bool Bound() const;
  void LoadIcons();
  // Where the row's highlight is, in the row (the sidebar's: a folder's rows are narrower).
  gfx::Rect Highlight() const;
  SidebarRowShape Shape() const;
  // Where the pages of a split view stand in the row, before it is mirrored: the first at `from`, each `cell` wide with `gap` after it, the last up to `end`. The same for what is drawn and for what is under the pointer.
  struct PageCells {
    int from = 0, cell = 0, gap = 0, end = 0;
  };
  PageCells Cells() const;
  int BodyHeight() const;  // the row itself: a snoozed row may have a line under it
  void PaintNewTab(gfx::Canvas* canvas);
  // One page of the row: its icon (with its dot) and its title, from `x` to `end`, in the row's own order.
  void PaintPage(gfx::Canvas* canvas, size_t pane, int x, int end, SkColor ink);
  // The page's sound (or camera, ...) before `end`, which it moves to where the title has to stop.
  void PaintAlert(gfx::Canvas* canvas, int shown, bool active, SkColor ink, int* end);
  void PaintDivider(gfx::Canvas* canvas);
  void PaintSnoozeHeader(gfx::Canvas* canvas);
  void PaintSnoozeIndicator(gfx::Canvas* canvas, int* text_end);
  void ConfigureButton();
  // What the end button is, besides a pin's "-" and "x" (button_): a snoozed row's wake button, the Snoozed header's "Wake All".
  enum class EndButton { kNone, kWake, kWakeAll };
  bool HasEndButton() const { return button_ != PinRowButton::kNone || end_ != EndButton::kNone; }
  void Activate();

  raw_ptr<SidebarRowList> list_;
  const bool folder_;
  size_t index_ = 0;
  std::string key_;
  bool hot_ = false;
  bool pressed_ = false;
  bool focus_visible_ = false;
  std::optional<gfx::Point> press_;
  raw_ptr<SidebarRowButton> button_view_ = nullptr;
  std::vector<std::unique_ptr<PageIconFinder>> icons_;  // one for each page of the row (a split view has more than one)
  PinRowButton button_ = PinRowButton::kNone;
  EndButton end_ = EndButton::kNone;
  struct Elided {
    std::u16string text;
    int width = -1;
  };
  std::vector<Elided> elided_;  // the titles as they fit, by page
  std::optional<std::u16string> rename_prefix_;  // while a name field is on the row: all that it paints of its title
  bool rename_press_ = false;                    // the press going on is the second of a double click that renames
};

class SidebarRowList : public views::View, public views::ViewObserver {
  METADATA_HEADER(SidebarRowList, views::View)
 public:
  SidebarRowList(const ThemeTokens& tokens, base::WeakPtr<Profile> profile, SidebarRowListHooks hooks);
  ~SidebarRowList() override;

  // The Space's rows now, in outline order, and the folders (ids) open in this list. What differs from the rows it had is moved, added,
  // removed or repainted in place; the scroll stays with the row in view. Returns what changed.
  OutlineDiff SetRows(std::vector<SpaceOutlineRow> rows, const std::set<std::string>& open);
  // Folders opened or shut (a click on a folder row, a drop into one).
  void SetOpenFolders(const std::set<std::string>& open);
  // Reads the facts of every pin's row again (a title, the page in front, an icon); a row that differs is repainted. True when one did.
  // `only`: the tabs (their handles) that said something; nullptr: any may have.
  bool RefreshFacts(const std::set<int64_t>* only = nullptr);
  // Whether, since this was last asked, a pin that a shut folder hides or keeps in view was gone to, left, loaded or unloaded: what the folder keeps in view may be another set now, which takes the
  // Space's rows built again.
  bool TakeKeptStale() { return std::exchange(kept_stale_, false); }
  // The time left of every snoozed row read again (a pin's own wake time; the slow tick of the page calls it). True when a row changed.
  bool RefreshSnoozed();
  // The card's look changed: every row paints with it.
  void SetTokens(const ThemeTokens& tokens);
  const ThemeTokens& tokens() const { return tokens_; }
  // The colours of the text of a folder's pins and of the snoozed ones, which are plain buttons in the sidebar (prism_views.h SpaceLabelColorsOf): in front, and in a window behind others.
  void SetLabelColors(const SpaceLabelColors& colors);
  const SpaceLabelColors& colors() const { return colors_; }
  SkColor LabelColor() const;
  // The scroll view this list is the contents of: the list builds rows for what it shows.
  void SetScrollView(views::ScrollView* scroll);

  const std::vector<SpaceOutlineRow>& rows() const { return rows_; }
  const std::vector<std::string>& keys() const { return keys_; }
  bool IsOpen(const std::string& folder) const { return open_.contains(folder); }
  // What the row of the folder at `index` shows while it is shut: of the pins in it that no other row in view shows (MarksOutOfView).
  PageMarks FolderMarksAt(size_t index) const;
  const SpaceOutlineRow* FindFolder(const std::string& id) const;
  // Whether a rule sorts the folder `list`, or one that it is in.
  bool InSortedFolder(const std::string& list) const;
  base::WeakPtr<Profile> profile() const { return profile_; }

  // The rows that show (a shut folder hides what is in it), top to bottom, with where each is on screen, for working out where a drop would land.
  struct ShownRow {
    size_t index = 0;
    gfx::Rect screen;
  };
  std::vector<ShownRow> ShownRows() const;
  // The built row view for the row `index`, when it has one.
  SidebarRowView* ViewFor(size_t index) const;

  // The key of the row that has the keyboard (empty: none), and a way to give it back, after a page is built again.
  std::string FocusedKey() const;
  const SidebarRowView* FocusedRow() const;
  // What assistive technology does to a row it reaches through the list's virtual children (every shown row has one, built or not): the click, the press of its
  // "-" or "x", scrolling it into view.
  void ActivateKey(const std::string& key);
  void PressButtonKey(const std::string& key, PinRowButton announced);
  void ScrollToKey(const std::string& key);
  bool FocusButtonKey(const std::string& key);
  bool ShowMenuOfKey(const std::string& key);
  // The row (or its button) that has the keyboard is the active descendant of its view, pointing at its virtual node, so that assistive technology follows the keyboard
  // (the row views themselves are not in the tree).
  void UpdateActiveDescendant();
  bool FocusRow(const std::string& key);
  // The row `step` places up (-1) or down (+1) from row `index` among the rows that show gets the keyboard (scrolled to and built first). False at the ends.
  bool FocusNeighbour(size_t index, int step);
  // A row a drag lifted stays built, whatever scrolls.
  void HoldRow(const std::string& key);
  void ReleaseHold();

  // What a row calls.
  const SidebarRowListHooks& hooks() const { return hooks_; }
  void RowFocused(SidebarRowView* row);
  // The field that renames a row is about to come into it, or has gone.
  void RenameFieldChanged(bool shown);
  int RowHeight() const { return row_height_; }
  int RowGap() const { return row_gap_; }

  // views::View:
  void AddedToWidget() override;
  void RemovedFromWidget() override;
  gfx::Size CalculatePreferredSize(const views::SizeBounds&) const override;
  void Layout(PassKey) override;
  // views::ViewObserver:
  void OnViewBoundsChanged(views::View* observed) override;
  void OnViewIsDeleting(views::View* observed) override;

 private:
  void Reflatten();
  void RebindBuilt();
  void Realize();
  void PositionRows();
  void Release(size_t index);
  void Detach(SidebarRowView* view);
  SidebarRowView* Acquire(bool folder);
  std::vector<size_t> HeldPositions() const;
  gfx::Rect RowBounds(size_t position) const;
  int HeightOf(const SpaceOutlineRow& row, bool no_loose_pins) const;
  void UpdateEmptyLabel();
  void OnScrolled() { Realize(); }
  // The accessibility tree: one virtual child for every row that shows, in the rows' order, with a child for a pin's button. The row views are not in it (they come and go
  // and their order among the children is not the rows'), except while one has the keyboard.
  void SyncAX();
  // While a row is renamed the list's own children are in the tree instead: virtual children hide every real one, and with them the field somebody types in.
  bool RowRenaming() const;
  void IndexHandles();
  void UpdateAX();
  void UpdateAXRow(size_t index);
  // What a pin says changed: a shut folder that hides its row shows it.
  void RepaintFolders();
  void FillAXRow(SidebarRowAX& node, size_t index, size_t position);

  ThemeTokens tokens_;
  SpaceLabelColors colors_;
  base::CallbackListSubscription painted_as_active_;
  base::WeakPtr<Profile> profile_;
  SidebarRowListHooks hooks_;
  raw_ptr<views::ScrollView> scroll_ = nullptr;
  raw_ptr<views::Label> empty_ = nullptr;
  base::CallbackListSubscription scrolled_;
  base::ScopedObservation<views::View, views::ViewObserver> scroll_observation_{this};

  std::vector<SpaceOutlineRow> rows_;
  std::vector<OutlineEntry> entries_;
  std::vector<std::string> keys_;
  std::map<std::string, size_t> key_index_;
  std::set<std::string> open_;
  std::vector<size_t> shown_;           // the rows that show, as places in rows_
  std::vector<int> shown_at_;           // for each row, its place in shown_ (-1: hidden)
  RowGeometry geometry_;                // of shown_
  bool ReadMetrics();  // true when they are others
  SidebarMetrics metrics_;  // the sizes the card's own Profile has chosen (Settings > Appearance), whichever window is in front
  int row_height_ = 28;
  int row_gap_ = 2;

  std::map<size_t, raw_ptr<SidebarRowView>> built_;  // by row
  std::vector<raw_ptr<SidebarRowView>> free_pins_, free_folders_;  // built and parked: children with no size
  std::string hold_key_;
  bool kept_stale_ = false;
  std::map<int64_t, size_t> by_handle_;  // a tab's row
  std::optional<size_t> focus_hint_;
  std::map<std::string, raw_ptr<SidebarRowAX>> ax_by_key_;
  int ax_width_ = 0;
  std::optional<int> pending_scroll_top_;
  bool realizing_ = false;
  bool initialized_ = false;
  base::WeakPtrFactory<SidebarRowList> weak_{this};
};

}  // namespace crescent
