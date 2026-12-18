// Copyright 2026 Crescent Authors. MIT License.
// Tabs on top has no sidebar, so the All Snoozed panel has nowhere to show. The tab strip gets a "Snoozed" entry instead: a tab-shaped item at the end of the tabs, before the new tab button,
// with a clock, the title and the count of pages sleeping. It is not a tab (no page, no close button, not dragged, not saved, not counted). Resting the pointer on it opens a card under it with
// the panel's own list; pressing it (or Return, Space, or the command View All Snoozed) opens the card and keeps it until dismissed. The rules (when it shows, its words, when the card opens
// and closes) are crescent/snoozed_tab_policy.h; this file is the views that follow them, and the list is archive_views.cc's AllSnoozedView in a bubble.
#include <algorithm>
#include "base/trace_event/trace_event.h"
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/auto_reset.h"
#include "base/no_destructor.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/layout_constants.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/tabs/tab_style.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/horizontal_tab_strip_region_view.h"
#include "crescent/snooze_icon.h"
#include "crescent/snoozed_tab.h"
#include "crescent/snoozed_tab_policy.h"
#include "crescent/workspace_commands.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/display/screen.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/events/event.h"
#include "ui/base/models/image_model.h"
#include "ui/events/event_observer.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/text_utils.h"
#include "ui/color/color_id.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/insets_f.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/bubble/bubble_border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/event_monitor.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/fill_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"

namespace crescent {
namespace {

using Window = base::WeakPtr<BrowserWindowInterface>;

// The card's clock: a steady one, not the wall clock (the rules only compare moments).
int64_t TicksMs() { return (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds(); }

// The card's body: the list, and a view that says when the pointer is on the card (the bubble's frame is not part of it, the grace covers the gap).
class CardBody : public views::View {
  METADATA_HEADER(CardBody, views::View)
 public:
  CardBody(base::RepeatingClosure entered, base::RepeatingClosure left) : entered_(std::move(entered)), left_(std::move(left)) {
    SetLayoutManager(std::make_unique<views::FillLayout>());
    // Entered and left once for the card as a whole, not for each row under the pointer.
    SetNotifyEnterExitOnChild(true);
  }
  void OnMouseEntered(const ui::MouseEvent& event) override {
    views::View::OnMouseEntered(event);
    entered_.Run();
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    views::View::OnMouseExited(event);
    left_.Run();
  }

 private:
  base::RepeatingClosure entered_, left_;
};
BEGIN_METADATA(CardBody)
END_METADATA

class SnoozedTabEntry;
// Every entry there is (one per window with tabs on top), so that a change in one window reaches the others and the command finds its window's.
std::set<SnoozedTabEntry*>& Entries() {
  static base::NoDestructor<std::set<SnoozedTabEntry*>> entries;
  return *entries;
}

// Escape while the card has not the keyboard, and a press anywhere: a view's own OnEvent is another function, so the observer is a small object of its own.
class WindowEvents : public ui::EventObserver {
 public:
  explicit WindowEvents(base::RepeatingCallback<void(const ui::Event&)> seen) : seen_(std::move(seen)) {}
  void OnEvent(const ui::Event& event) override { seen_.Run(event); }

 private:
  base::RepeatingCallback<void(const ui::Event&)> seen_;
};

class SnoozedTabEntry : public views::Button, public views::WidgetObserver, public TabStripModelObserver {
  METADATA_HEADER(SnoozedTabEntry, views::Button)
 public:
  explicit SnoozedTabEntry(BrowserWindowInterface* browser)
      : views::Button(base::BindRepeating(&SnoozedTabEntry::Pressed, base::Unretained(this))), window_(browser->GetWeakPtr()) {
    // Not shown until something sleeps (Refresh).
    SetVisible(false);
    SetFocusBehavior(FocusBehavior::ALWAYS);
    views::InstallRoundRectHighlightPathGenerator(this, gfx::Insets::TLBR(Top(), Side(), Bottom(), Side()), TabStyle::Get()->GetTopCornerRadius());
    views::FocusRing::Install(this);
    // The tab's own metrics: the tab's height, its title's room to the sides.
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                                       gfx::Insets::TLBR(Top(), Side() + 8, Bottom(), Side() + 8), 6));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    icon_ = AddChildView(std::make_unique<views::ImageView>());
    // Lucide's alarm clock (crescent/snooze_icon.h), in the theme's accent as the rows' is.
    icon_->SetImage(ui::ImageModel::FromVectorIcon(kAlarmClockIcon, ui::kColorSysPrimary, 16));
    icon_->GetViewAccessibility().SetIsIgnored(true);
    title_ = AddChildView(std::make_unique<views::Label>(AllSnoozedTitle()));
    title_->SetSubpixelRenderingEnabled(false);
    title_->SetEnabledColor(kColorTabForegroundInactiveFrameActive);
    title_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    title_->GetViewAccessibility().SetIsIgnored(true);
    badge_ = AddChildView(std::make_unique<views::Label>());
    badge_->SetSubpixelRenderingEnabled(false);
    badge_->SetEnabledColor(kColorTabForegroundInactiveFrameActive);
    badge_->SetFontList(badge_->font_list().DeriveWithWeight(gfx::Font::Weight::SEMIBOLD).DeriveWithSizeDelta(-1));
    badge_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(1, 6)));
    badge_->GetViewAccessibility().SetIsIgnored(true);
    GetViewAccessibility().SetHasPopup(ax::mojom::HasPopup::kDialog);
    GetViewAccessibility().SetIsCollapsed();
    GetViewAccessibility().SetName(AllSnoozedTitle());
  }
  ~SnoozedTabEntry() override {
    StopObservingTabs();
    Entries().erase(this);
    weak_.InvalidateWeakPtrs();
    StopWatching();
    DropCard();
  }

  // Looks at the sleeping pins again: the count, when the first wakes, whether the entry is there at all, and the card's list. Cheap: one pass over the tabs for the count and the first wake (no
  // rows are made, SummarizeSnoozed), and nothing at all while the strip is not on screen (vertical tabs). The card makes its own rows, once, and only if its list changed. First of all, whether the
  // window may still have the entry: one that may not (its Spaces registry is no longer writable) is shut down, wherever the strip is drawn.
  void Refresh() {
    if (shut_down_) return;
    if (!window_ || !CanHaveSnoozedTab(window_.get())) {
      ShutDown();
      return;
    }
    if (refreshing_ || !parent() || !parent()->IsDrawn()) return;
    base::AutoReset<bool> guard(&refreshing_, true);
    const SnoozedSummary now = SummarizeSnoozed(window_.get());
    const bool shown = now.count > 0;
    if (now.signature != signature_ || shown != GetVisible()) {
      signature_ = now.signature;
      count_ = now.count;
      soonest_ = now.soonest;
      if (shown) ApplyLabel();
      SetVisible(shown);
      if (parent()) parent()->InvalidateLayout();
      SchedulePaint();
    }
    if (!shown && !empty_card_) Dispatch(SnoozedCardEvent::kEntryHidden);
    if (card_list_) RefreshAllSnoozedCard(card_list_);
  }

  // The window may no longer have the entry (SnoozedTabStaysArmed): it is hidden and lets go of everything it watches, so that nothing of it runs on: the 20 second look, the one a tab change asks for,
  // the pointer's reading, the card's timer, the observers of the tabs and of the window, and the card, the one a command opened with nothing asleep as well (it is not the entry's to keep: its own list
  // timer goes with it). Dormant after that until the strip's view is put in a window again.
  void ShutDown() {
    if (shut_down_) return;
    shut_down_ = true;
    empty_card_ = false;
    Dispatch(SnoozedCardEvent::kEntryHidden);
    DropCard();
    refresh_.Stop();
    look_soon_.Stop();
    timer_.Stop();
    StopObservingTabs();
    StopWatching();
    Entries().erase(this);
    if (GetVisible()) {
      SetVisible(false);
      if (parent()) parent()->InvalidateLayout();
    }
  }

  // The room the strip leaves the entry (crescent/snoozed_tab.h FitSnoozedTab): the widest form that fits, the time going first and then the title.
  void FitRoom(int room) {
    const SnoozedTabForm form = SnoozedTabFormFor(room, WidthOf(SnoozedTabForm::kFull), WidthOf(SnoozedTabForm::kNoTime));
    if (form == form_) return;
    form_ = form;
    ApplyLabel();
  }

  // The command View All Snoozed (and the Space menu's item): the card opens and stays until dismissed. With nothing asleep there is no entry to open it from: the card shows the panel's empty
  // message under the strip's buttons instead.
  bool ShowPinned() {
    // Only where the strip is on screen: with vertical tabs the horizontal strip (and the entry in it) is still there, unseen, and the sidebar's own panel is the place to show.
    if (!window_ || !parent()) return false;
    const SnoozedTabWindow kind{.normal = window_->GetType() == BrowserWindowInterface::TYPE_NORMAL,
                                .off_the_record = window_->GetProfile()->IsOffTheRecord(),
                                .has_spaces = CanUseSpaces(window_.get()),
                                .tabs_on_top = parent()->IsDrawn()};
    if (SnoozedSurfaceFor(kind) != SnoozedSurface::kCard) return false;
    Refresh();
    if (GetVisible()) {
      empty_card_ = false;
      Dispatch(SnoozedCardEvent::kShowPinned);
      return state_.open;
    }
    views::View* anchor = EmptyAnchor();
    if (!anchor) return false;
    empty_card_ = true;
    state_ = SnoozedCardStep(state_, SnoozedCardEvent::kShowPinned, TicksMs());
    Apply();
    return state_.open;
  }
  BrowserWindowInterface* window() const { return window_.get(); }

  // views::Button: Return presses the entry as Space does (Chromium's buttons take Return only off the Mac), and neither presses it with a modifier held (SnoozedEntryKeyPresses).
  KeyClickAction GetKeyClickActionForEvent(const ui::KeyEvent& event) override {
    const bool modifier = event.IsControlDown() || event.IsAltDown() || event.IsCommandDown() || event.IsShiftDown();
    const bool is_return = event.key_code() == ui::VKEY_RETURN, is_space = event.key_code() == ui::VKEY_SPACE;
    if (is_return || is_space) {
      if (!SnoozedEntryKeyPresses(is_return, is_space, modifier)) return KeyClickAction::kNone;
      if (is_return) return KeyClickAction::kOnKeyPress;
    }
    return views::Button::GetKeyClickActionForEvent(event);
  }
  // Chromium's buttons click on Space at its press or at its release, as the platform has it (on this computer at its press); where it is the release, the release does not know whether its press
  // was refused: the press says (a modifier held when it went down), and a release clicks only a press that was accepted, even if the modifier was let go first (SnoozedEntrySpaceReleaseClicks).
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    if (event.key_code() == ui::VKEY_SPACE) {
      const bool modifier = event.IsControlDown() || event.IsAltDown() || event.IsCommandDown() || event.IsShiftDown();
      space_press_accepted_ = SnoozedEntryKeyPresses(/*is_return=*/false, /*is_space=*/true, modifier);
    }
    return views::Button::OnKeyPressed(event);
  }
  bool OnKeyReleased(const ui::KeyEvent& event) override {
    if (event.key_code() == ui::VKEY_SPACE) {
      const bool accepted = space_press_accepted_;
      space_press_accepted_ = false;
      if (!SnoozedEntrySpaceReleaseClicks(accepted)) return false;
    }
    return views::Button::OnKeyReleased(event);
  }
  // views::View
  gfx::Size CalculatePreferredSize(const views::SizeBounds& available) const override {
    gfx::Size size = views::Button::CalculatePreferredSize(available);
    size.set_height(GetLayoutConstant(LayoutConstant::kTabStripHeight));
    return size;
  }
  void AddedToWidget() override {
    views::Button::AddedToWidget();
    // Nothing is observed, timed or looked into for a window that may not have the entry (it is not made for one: this is the second lock on the same door).
    if (!window_ || !CanHaveSnoozedTab(window_.get())) return;
    shut_down_ = false;
    Entries().insert(this);
    if (auto* widget = GetWidget()) widget->AddObserver(this);
    observed_ = GetWidget();
    // Tabs coming (a session restoring), going or moving between windows: a look a moment after, once their pins' snooze is read.
    if (window_ && !tabs_observed_) {
      window_->GetTabStripModel()->AddObserver(this);
      tabs_observed_ = true;
    }
    refresh_.Start(FROM_HERE, base::Seconds(20), base::BindRepeating(&SnoozedTabEntry::Refresh, base::Unretained(this)));
    Refresh();
  }
  void RemovedFromWidget() override {
    views::Button::RemovedFromWidget();
    StopObservingTabs();
    Entries().erase(this);
    refresh_.Stop();
    StopWatching();
    DropCard();
  }
  void VisibilityChanged(views::View* starting_from, bool is_visible) override {
    views::Button::VisibilityChanged(starting_from, is_visible);
    if (!IsDrawn() && !empty_card_) Dispatch(SnoozedCardEvent::kEntryHidden);
    // The strip coming back on screen (vertical tabs turned off): look again, it was not looked into meanwhile.
    if (is_visible && parent() && parent()->IsDrawn() && !refreshing_) Refresh();
  }
  void OnThemeChanged() override {
    views::Button::OnThemeChanged();
    const SkColor ink = GetColorProvider()->GetColor(kColorTabForegroundInactiveFrameActive);
    badge_->SetBackground(views::CreateRoundedRectBackground(SkColorSetA(ink, 0x2E), 9));
  }
  void OnMouseEntered(const ui::MouseEvent& event) override {
    views::Button::OnMouseEntered(event);
    Dispatch(SnoozedCardEvent::kEnterEntry);
    SchedulePaint();
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    views::Button::OnMouseExited(event);
    Dispatch(SnoozedCardEvent::kLeaveEntry);
    SchedulePaint();
  }
  // The entry paints what a tab paints under the pointer, in the tab's own place: a rounded shape in the hover colour.
  void OnPaintBackground(gfx::Canvas* canvas) override {
    if (!(IsMouseHovered() || state_.open)) return;
    const auto* colors = GetColorProvider();
    const auto* widget = GetWidget();
    const SkColor fill = TabStyle::Get()->GetCurrentTabBackgroundColor(TabStyle::TabSelectionState::kInactive, /*hovered=*/true, /*hover_animation_value=*/1.0f,
                                                                       widget ? widget->ShouldPaintAsActive() : true, /*frame_glass=*/false, colors);
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(fill);
    gfx::RectF shape(GetLocalBounds());
    shape.Inset(gfx::InsetsF::TLBR(Top(), Side(), Bottom(), Side()));
    canvas->DrawRoundRect(shape, static_cast<float>(TabStyle::Get()->GetTopCornerRadius()), flags);
  }

  // TabStripModelObserver
  void OnTabStripModelChanged(TabStripModel*, const TabStripModelChange& change, const TabStripSelectionChange&) override {
    if (change.type() == TabStripModelChange::kSelectionOnly) return;
    if (look_soon_.IsRunning()) return;
    look_soon_.Start(FROM_HERE, base::Milliseconds(300), base::BindOnce(&SnoozedTabEntry::Refresh, base::Unretained(this)));
  }
  void OnTabStripModelDestroyed(TabStripModel*) override { tabs_observed_ = false; }
  // views::WidgetObserver: the window (or the card) was activated or not; whether the window has left the front is decided once the change has settled (the card takes the focus from it).
  void OnWidgetActivationChanged(views::Widget*, bool) override {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&SnoozedTabEntry::CheckFront, weak_.GetWeakPtr()));
  }
  // Escape while the card has not the keyboard (and while the pointer rests on the entry waiting to open it), and a press anywhere but here.
  void WindowEvent(const ui::Event& event) {
    if (!SnoozedCardWatchesKeys(state_)) return;
    if (event.type() == ui::EventType::kKeyPressed && event.AsKeyEvent()->key_code() == ui::VKEY_ESCAPE) {
      Dispatch(SnoozedCardEvent::kEscape);
      return;
    }
    if (state_.open && event.type() == ui::EventType::kMousePressed && event.IsLocatedEvent()) {
      gfx::Point point = event.AsLocatedEvent()->location();
      views::View::ConvertPointFromWidget(this, &point);
      if (!HitTestPoint(point)) Dispatch(SnoozedCardEvent::kOutsidePress);
    }
  }

 private:
  // The place the tab's shape takes in the strip's height, as a tab's highlight does (horizontal_tab_style_views.cc kHighlight).
  static int Top() { return GetLayoutConstant(LayoutConstant::kTabStripPadding); }
  static int Bottom() {
    return GetLayoutConstant(LayoutConstant::kTabStripHeight) - (GetLayoutConstant(LayoutConstant::kTabHeight) - GetLayoutConstant(LayoutConstant::kTabstripToolbarOverlap));
  }
  static int Side() { return TabStyle::Get()->GetBottomCornerRadius(); }

  void Pressed(const ui::Event& event) {
    empty_card_ = false;
    Dispatch(event.IsKeyEvent() ? SnoozedCardEvent::kKeyEntry : SnoozedCardEvent::kPressEntry);
  }

  void Dispatch(SnoozedCardEvent event) {
    const bool was_open = state_.open;
    state_ = SnoozedCardStep(state_, event, TicksMs());
    Apply();
    // A card closed from the keyboard (Escape, or the entry's own key) gives the keyboard back to the entry, where it was when the card opened.
    if (was_open && !state_.open && SnoozedCardReturnsFocus(entry_had_focus_, event))
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&SnoozedTabEntry::TakeFocusBack, weak_.GetWeakPtr()));
    if (!state_.open) entry_had_focus_ = false;
  }
  void TakeFocusBack() {
    if (GetVisible() && GetWidget() && !state_.open) RequestFocus();
  }
  void OnTimer() {
    state_ = SnoozedCardTick(state_, TicksMs());
    Apply();
  }
  void ArmTimer() {
    const int64_t wait = SnoozedCardNextTickMs(state_, TicksMs());
    if (wait < 0) timer_.Stop();
    else timer_.Start(FROM_HERE, base::Milliseconds(std::max<int64_t>(wait, 1)), base::BindOnce(&SnoozedTabEntry::OnTimer, weak_.GetWeakPtr()));
    // While the pointer decides (a card opened by it, or resting on the entry) its place is read now and then as well: an enter or a leave that no event reported (the card went away under
    // it, the window moved) is not left to keep a card open.
    const bool deciding = SnoozedCardPollsPointer(state_);
    if (deciding && !poll_.IsRunning()) poll_.Start(FROM_HERE, base::Milliseconds(100), base::BindRepeating(&SnoozedTabEntry::ReconcilePointer, base::Unretained(this)));
    if (!deciding) poll_.Stop();
  }
  void ReconcilePointer() {
    if (!GetWidget()) return;
    const gfx::Point at = display::Screen::Get()->GetCursorScreenPoint();
    const bool on_entry = GetVisible() && GetBoundsInScreen().Contains(at);
    const bool on_card = widget_ && !widget_->IsClosed() && widget_->GetWindowBoundsInScreen().Contains(at);
    if (on_entry != state_.over_entry) Dispatch(on_entry ? SnoozedCardEvent::kEnterEntry : SnoozedCardEvent::kLeaveEntry);
    if (widget_ && on_card != state_.over_card) Dispatch(on_card ? SnoozedCardEvent::kEnterCard : SnoozedCardEvent::kLeaveCard);
    if (!state_.over_entry && !state_.over_card && !state_.open) poll_.Stop();
  }
  // The window left the front (and the card does not hold it).
  void CheckFront() {
    if (!SnoozedCardWatchesFront(state_)) return;
    const bool front = (observed_ && observed_->IsActive()) || (widget_ && !widget_->IsClosed() && widget_->IsActive());
    if (!front) Dispatch(SnoozedCardEvent::kWindowDeactivated);
  }

  // What the state says is what shows: the card, the entry's look and what a screen reader says of it.
  void Apply() {
    if (state_.open && !widget_) OpenCard();
    else if (!state_.open && widget_) CloseCard();
    // Kept by a press, a key or the command: the card takes the keyboard once (so that Tab walks its rows), and Escape reaches it.
    if (widget_ && state_.pinned && !kept_applied_ && !widget_->IsClosed()) {
      kept_applied_ = true;
      if (!widget_->IsActive()) widget_->Activate();
    }
    if (!state_.pinned) kept_applied_ = false;
    SyncWatchers();
    if (state_.open) GetViewAccessibility().SetIsExpanded();
    else GetViewAccessibility().SetIsCollapsed();
    SchedulePaint();
    ArmTimer();
  }

  // The window's keys are watched while the card is open and while the pointer rests on the entry waiting to open it (SnoozedCardWatchesKeys): Escape in that wait cancels the opening.
  void SyncWatchers() {
    const bool keys = SnoozedCardWatchesKeys(state_) && GetWidget();
    if (keys && !events_) {
      observer_ = std::make_unique<WindowEvents>(base::BindRepeating(&SnoozedTabEntry::WindowEvent, base::Unretained(this)));
      events_ = views::EventMonitor::CreateWindowMonitor(observer_.get(), GetWidget()->GetNativeWindow(), {ui::EventType::kKeyPressed, ui::EventType::kMousePressed});
    } else if (!keys && events_) {
      events_.reset();
      observer_.reset();
    }
  }

  // What the entry says: its form's text, the title or not, and what a screen reader hears.
  void ApplyLabel() {
    title_->SetVisible(SnoozedTabShowsTitle(form_));
    badge_->SetText(SnoozedTabBadgeText(count_, soonest_, form_));
    GetViewAccessibility().SetName(SnoozedTabName(count_, soonest_));
    InvalidateLayout();
  }
  // How wide the entry is in a form: the icon, the title if it has one, the count (and time) in its pill, the gaps and the sides.
  int WidthOf(SnoozedTabForm form) const {
    int width = 2 * (Side() + 8) + 16;
    if (SnoozedTabShowsTitle(form)) width += 6 + title_->GetPreferredSize().width();
    width += 6 + gfx::GetStringWidth(SnoozedTabBadgeText(count_, soonest_, form), badge_->font_list()) + 12;
    return width;
  }

  views::View* EmptyAnchor() {
    BrowserView* view = window_ ? BrowserView::GetBrowserViewForBrowser(window_.get()) : nullptr;
    auto* strip = view ? views::AsViewClass<HorizontalTabStripRegionViewNew>(view->tab_strip_view()) : nullptr;
    return strip && strip->crescent_end_buttons() ? strip->crescent_end_buttons() : nullptr;
  }

  void OpenCard() {
    views::View* anchor = GetVisible() && !empty_card_ ? static_cast<views::View*>(this) : EmptyAnchor();
    if (!anchor || !window_ || !anchor->GetWidget()) {
      state_ = SnoozedCardStep(state_, SnoozedCardEvent::kEntryHidden, TicksMs());
      return;
    }
    const auto generation = ++generation_;
    // The card opens toward the middle of the window, so that it stays inside it.
    const bool entry_in_right_half = anchor->GetBoundsInScreen().CenterPoint().x() > anchor->GetWidget()->GetWindowBoundsInScreen().CenterPoint().x();
    // A bubble mirrors the arrow it is given in a right-to-left window: the one handed over is the one for that window (SnoozedCardArrowIsRight).
    const bool arrow_right = SnoozedCardArrowIsRight(entry_in_right_half, base::i18n::IsRTL());
    bubble_ = std::make_unique<views::BubbleDialogDelegate>(anchor, arrow_right ? views::BubbleBorder::TOP_RIGHT : views::BubbleBorder::TOP_LEFT,
                                                            views::BubbleBorder::DIALOG_SHADOW, /*autosize=*/true);
    bubble_->SetTitle(AllSnoozedTitle());
    bubble_->SetShowTitle(true);
    bubble_->SetButtons(0);
    bubble_->SetShowCloseButton(true);
    // Closing is the state's decision (a press elsewhere, the window leaving the front, Escape): the bubble's own close-on-deactivate would close it under the press that toggles it.
    bubble_->set_close_on_deactivate(false);
    SnoozedCardHooks hooks;
    hooks.acted = base::BindRepeating(&SnoozedTabEntry::RowActed, weak_.GetWeakPtr());
    hooks.menu = base::BindRepeating(&SnoozedTabEntry::MenuChanged, weak_.GetWeakPtr());
    hooks.resized = base::BindRepeating(&SnoozedTabEntry::CardResized, weak_.GetWeakPtr());
    auto body = std::make_unique<CardBody>(base::BindRepeating(&SnoozedTabEntry::CardPointer, weak_.GetWeakPtr(), true),
                                           base::BindRepeating(&SnoozedTabEntry::CardPointer, weak_.GetWeakPtr(), false));
    card_list_ = body->AddChildView(CreateAllSnoozedCard(window_.get(), std::move(hooks)));
    bubble_->SetContentsView(std::move(body));
    widget_ = views::BubbleDialogDelegate::CreateBubble(
        bubble_.get(), base::BindOnce(
                           [](base::WeakPtr<SnoozedTabEntry> entry, uint64_t generation, views::Widget::ClosedReason) {
                             // After the call that closed it has returned.
                             base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                                                                                         base::BindOnce(&SnoozedTabEntry::CardClosed, entry, generation));
                           },
                           weak_.GetWeakPtr(), generation));
    widget_->AddObserver(this);
    entry_had_focus_ = HasFocus();
    // A card that comes from the pointer's resting does not take the keyboard from the page; one that is kept does.
    kept_applied_ = state_.pinned;
    if (state_.pinned) widget_->Show();
    else widget_->ShowInactive();
  }
  // The card goes: its widget finishes closing before it is destroyed (the call that closes may be one of its own), and a card that opens again meanwhile is a new one.
  void CloseCard() {
    card_list_ = nullptr;
    empty_card_ = false;  // the card that stood under the strip's buttons is gone; the next opens from the entry again
    if (!widget_) return;
    widget_->RemoveObserver(this);
    views::Widget* widget = widget_.get();
    retired_[generation_] = Retired{std::move(bubble_), std::move(widget_)};
    if (!widget->IsClosed()) widget->Close();
    else retired_.erase(generation_);
  }
  // The card is gone (posted from its widget's closing). One that went without a decision of the state's (the close button, Escape in the card) is dismissed.
  void CardClosed(uint64_t generation) {
    retired_.erase(generation);
    if (generation != generation_ || !widget_) return;
    card_list_ = nullptr;
    empty_card_ = false;
    widget_->RemoveObserver(this);
    widget_.reset();
    bubble_.reset();
    if (state_.open) Dispatch(SnoozedCardEvent::kEscape);
  }
  void DropCard() {
    events_.reset();
    observer_.reset();
    card_list_ = nullptr;
    if (widget_) {
      widget_->RemoveObserver(this);
      if (!widget_->IsClosed()) widget_->CloseNow();
    }
    for (auto& [generation, retired] : retired_)
      if (retired.widget && !retired.widget->IsClosed()) retired.widget->CloseNow();
    retired_.clear();
    widget_.reset();
    bubble_.reset();
  }
  void StopWatching() {
    if (observed_) observed_->RemoveObserver(this);
    observed_ = nullptr;
  }
  void StopObservingTabs() {
    look_soon_.Stop();
    poll_.Stop();
    if (tabs_observed_ && window_) window_->GetTabStripModel()->RemoveObserver(this);
    tabs_observed_ = false;
  }

  // From the card.
  void CardPointer(bool entered) { Dispatch(entered ? SnoozedCardEvent::kEnterCard : SnoozedCardEvent::kLeaveCard); }
  void RowActed() { Dispatch(SnoozedCardEvent::kRowAction); }
  void MenuChanged(bool open) { Dispatch(open ? SnoozedCardEvent::kMenuOpened : SnoozedCardEvent::kMenuClosed); }
  void CardResized() {
    if (bubble_ && widget_ && !widget_->IsClosed()) bubble_->SizeToContents();
  }

  Window window_;
  raw_ptr<views::ImageView> icon_ = nullptr;
  raw_ptr<views::Label> title_ = nullptr;
  raw_ptr<views::Label> badge_ = nullptr;
  size_t count_ = 0;
  std::u16string soonest_;
  SnoozedTabForm form_ = SnoozedTabForm::kFull;
  bool refreshing_ = false;
  bool shut_down_ = false;  // the window may no longer have the entry: nothing is watched or timed until it is put in a window again
  bool space_press_accepted_ = false;  // the last press of Space was one that presses (no modifier)
  std::string signature_;
  SnoozedCardState state_;
  bool empty_card_ = false;  // the card is open with nothing asleep (the command), anchored to the strip's buttons
  uint64_t generation_ = 0;
  bool kept_applied_ = false;  // the card has been given the keyboard since it was kept
  bool entry_had_focus_ = false;  // the entry had the keyboard when the card opened
  struct Retired {
    std::unique_ptr<views::BubbleDialogDelegate> bubble;
    std::unique_ptr<views::Widget> widget;
  };
  std::map<uint64_t, Retired> retired_;  // cards that are closing
  base::RepeatingTimer refresh_;
  base::OneShotTimer timer_, look_soon_;
  base::RepeatingTimer poll_;
  bool tabs_observed_ = false;
  raw_ptr<views::Widget> observed_ = nullptr;
  std::unique_ptr<WindowEvents> observer_;
  std::unique_ptr<views::EventMonitor> events_;
  std::unique_ptr<views::BubbleDialogDelegate> bubble_;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<views::View> card_list_ = nullptr;
  base::WeakPtrFactory<SnoozedTabEntry> weak_{this};
};
BEGIN_METADATA(SnoozedTabEntry)
END_METADATA

SnoozedTabEntry* EntryOf(BrowserWindowInterface* browser) {
  for (SnoozedTabEntry* entry : Entries())
    if (entry->window() == browser) return entry;
  return nullptr;
}

}  // namespace

std::unique_ptr<views::View> CreateSnoozedTabEntry(BrowserWindowInterface* browser) {
  // Nothing is built for a window that may not have the entry (a private one, one with no Spaces).
  if (!CanHaveSnoozedTab(browser)) return nullptr;
  return std::make_unique<SnoozedTabEntry>(browser);
}

void FitSnoozedTab(views::View* entry, int room) {
  if (auto* tab_entry = views::AsViewClass<SnoozedTabEntry>(entry)) tab_entry->FitRoom(room);
}

bool ShowSnoozedTabCard(BrowserWindowInterface* browser) {
  SnoozedTabEntry* entry = browser ? EntryOf(browser) : nullptr;
  return entry && entry->ShowPinned();
}

void RefreshSnoozedTabs() {
  TRACE_EVENT0("views", "Crescent.RefreshSnoozedTabs");
  // A copy: a refresh may close a card, and nothing here owns the entries.
  const std::vector<SnoozedTabEntry*> all(Entries().begin(), Entries().end());
  for (SnoozedTabEntry* entry : all) entry->Refresh();
}

}  // namespace crescent
