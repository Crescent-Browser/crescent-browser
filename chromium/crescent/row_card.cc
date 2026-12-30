// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/row_card.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "components/tabs/public/tab_interface.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/web_contents.h"
#include "crescent/dark_card.h"
#include "crescent/keyboard_parity.h"
#include "crescent/row_card_policy.h"
#include "crescent/row_rename.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/sidebar_commands.h"
#include "crescent/sidebar_hover_cards.h"
#include "crescent/sidebar_row_drop.h"
#include "crescent/space_menu.h"
#include "crescent/tab_appearance.h"
#include "crescent/workspace_commands.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/events/event_observer.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/bubble/bubble_border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/event_monitor.h"
#include "ui/views/vector_icons.h"
#include "ui/views/view.h"
#include "ui/views/view_tracker.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "url/gurl.h"

namespace crescent {
namespace internal {
bool IsTrackingEvents();  // floating_sidebar.cc: a native menu is open
}

namespace {

constexpr base::TimeDelta kPoll = base::Milliseconds(50);
constexpr int kCardWidth = 232;
constexpr int kSide = 14;
constexpr int kTop = 12;
constexpr int kButton = 32;
constexpr int kTitleLines = 5;
// "Copied" stays this long on the button.
constexpr base::TimeDelta kCopiedFor = base::Seconds(1.5);

bool MenuOpen() {
  return SidebarMenuOpen() || internal::IsTrackingEvents() || views::MenuController::GetActiveInstance() != nullptr;
}

// What the row says of the page (pin_state.h ShownTitle): the name the person gave it, else its title; a closed pin's is its own page's, whatever page
// it was on.
std::u16string TitleOf(tabs::TabInterface* tab) {
  const std::u16string title = ShownTitle(tab->GetContents());
  return title.empty() ? tab->GetTitle() : title;
}
std::u16string SiteOf(tabs::TabInterface* tab) {
  const GURL address = CopyableTabAddress(tab);
  if (!address.SchemeIsHTTPOrHTTPS()) return std::u16string();
  std::string host(address.host());
  if (host.starts_with("www.")) host.erase(0, 4);
  return base::UTF8ToUTF16(host);
}

RowCardFacts FactsOf(tabs::TabInterface* tab) {
  RowCardFacts facts;
  BrowserWindowInterface* window = tab->GetBrowserWindowInterface();
  tabs::TabInterface* front = window->GetTabStripModel()->GetActiveTab();
  facts.pinned = tab->IsPinned();
  facts.split = tab->IsSplit();
  facts.asleep = IsTabAsleep(tab);
  facts.has_link = !CopyableTabAddress(tab).is_empty();
  facts.in_front = front == tab;
  facts.can_split_new = facts.in_front && CanRunKeyboardParityCommand(window, kSplitRightCommandBarCommand);
  facts.front_pinned = front && front->IsPinned();
  facts.can_join_front = !facts.in_front && front && !IsFavorite(front->GetContents()) && !IsFavorite(tab->GetContents()) &&
                         IsTabInActiveSpace(window, front) && RowJoinFor({tab}, front) == RowJoin::kYes;
  return facts;
}

// Does what a button of the card says, for the tab alone, whatever else is selected.
void Act(RowCardButton button, base::WeakPtr<tabs::TabInterface> weak) {
  tabs::TabInterface* tab = weak.get();
  BrowserWindowInterface* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  // (looked at again: the page may have changed since the card was made)
  if (!window || !RowCardButtonActs(button, FactsOf(tab))) return;
  TabStripModel* model = window->GetTabStripModel();
  const int index = model->GetIndexOfTab(tab);
  if (index == TabStripModel::kNoTab) return;
  switch (button) {
    case RowCardButton::kPin:
      // A page of a split view takes the whole split view along, as its row's menu does.
      if (tab->IsSplit()) {
        model->ExecuteContextMenuCommand(index, TabStripModel::CommandTogglePinned);
        break;
      }
      model->SetTabPinned(index, !tab->IsPinned());
      PlayInteractionFeedback(window->GetProfile(), false);
      break;
    case RowCardButton::kFavorite:
      ToggleFavorite(window, tab);
      break;
    case RowCardButton::kSplit:
      if (model->GetActiveTab() == tab) {
        RunKeyboardParityCommand(window, kSplitRightCommandBarCommand);
      } else {
        JoinRow(tab, model->GetActiveTab());
      }
      break;
    case RowCardButton::kCopyLink: {
      const GURL address = CopyableTabAddress(tab);
      ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
      if (window->GetProfile()->IsOffTheRecord()) writer.MarkAsOffTheRecord();
      writer.WriteText(base::UTF8ToUTF16(address.spec()));
      break;
    }
  }
}

class RowCardView : public views::View {
  METADATA_HEADER(RowCardView, views::View)

 public:
  RowCardView(tabs::TabInterface* tab, base::RepeatingCallback<void(RowCardButton)> pressed)
      : pinned_(tab->IsPinned()), facts_(FactsOf(tab)) {
    title_ = AddChildView(std::make_unique<views::Label>());
    title_->SetFontList(title_->font_list().DeriveWithSizeDelta(1).DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
    title_->SetMultiLine(true);
    title_->SetMaxLines(kTitleLines);
    title_->SetAllowCharacterBreak(true);
    site_ = AddChildView(std::make_unique<views::Label>());
    site_->SetFontList(site_->font_list().DeriveWithSizeDelta(-1));
    site_->SetElideBehavior(gfx::ELIDE_MIDDLE);
    for (views::Label* label : {title_.get(), site_.get()}) {
      label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      label->SetSubpixelRenderingEnabled(false);
      label->SetAutoColorReadabilityEnabled(false);
    }
    for (RowCardButton kind : kRowCardButtons) {
      auto* button = AddChildView(MakeDarkCardButton(base::BindRepeating(pressed, kind)));
      button->SetEnabled(RowCardButtonActs(kind, facts_));
      button->GetViewAccessibility().SetName(std::u16string(RowCardButtonName(kind, pinned_)));
      // (known before its tip is: the tip is asked for at once)
      buttons_[kind] = button;
      SetShortcutTooltip(button, base::BindRepeating(&RowCardView::TipOf, base::Unretained(this), kind));
    }
    GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    SetPage(tab);
  }

  // The page's title and site now. True when they are others.
  bool SetPage(tabs::TabInterface* tab) {
    const std::u16string title = TitleOf(tab), site = SiteOf(tab);
    if (title == title_->GetText() && site == site_->GetText()) return false;
    title_->SetText(title);
    site_->SetText(site);
    site_->SetVisible(!site.empty());
    GetViewAccessibility().SetName(title.empty() ? std::u16string(u"Tab") : title);
    PreferredSizeChanged();
    return true;
  }
  void ShowCopied() {
    copied_ = true;
    UpdateIcons();
    RefreshShortcutTooltip(buttons_[RowCardButton::kCopyLink]);
    copied_over_.Start(FROM_HERE, kCopiedFor, base::BindOnce(
                                                  [](RowCardView* card) {
                                                    card->copied_ = false;
                                                    card->UpdateIcons();
                                                    RefreshShortcutTooltip(card->buttons_[RowCardButton::kCopyLink]);
                                                  },
                                                  base::Unretained(this)));
  }

  // views::View:
  gfx::Size CalculatePreferredSize(const views::SizeBounds&) const override {
    return gfx::Size(kCardWidth, kTop + TitleHeight() + SiteHeight() + 6 + kButton + 7);
  }
  void Layout(PassKey) override {
    int y = kTop;
    title_->SetBounds(kSide, y, kCardWidth - 2 * kSide, TitleHeight());
    y += TitleHeight();
    if (site_->GetVisible()) site_->SetBounds(kSide, y + 2, kCardWidth - 2 * kSide, SiteHeight() - 2);
    y += SiteHeight() + 6;
    // Spread over the card's width, the first icon under the first letter of the title.
    const int room = kCardWidth - 2 * (kSide - 8) - kButton;
    for (size_t i = 0; i < kRowCardButtons.size(); ++i) {
      buttons_[kRowCardButtons[i]]->SetBounds(kSide - 8 + room * static_cast<int>(i) / static_cast<int>(kRowCardButtons.size() - 1), y, kButton,
                                              kButton);
    }
  }
  void OnPaint(gfx::Canvas* canvas) override { PaintDarkCard(canvas, gfx::RectF(GetLocalBounds()), DarkCardLookFor(this)); }
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    const DarkCardLook look = DarkCardLookFor(this);
    title_->SetEnabledColor(SkColor(look.ink));
    site_->SetEnabledColor(SkColor(look.dim));
    UpdateIcons();
  }

 private:
  std::optional<ShortcutTip> TipOf(RowCardButton kind) const {
    if (kind == RowCardButton::kCopyLink && copied_) return ShortcutTip{.name = u"Copied"};
    ShortcutTip tip{.name = RowCardButtonName(kind, pinned_)};
    // Why a dim one does nothing, where the row does not say it by itself.
    if (kind == RowCardButton::kSplit && !buttons_.at(kind)->GetEnabled() && !facts_.split && !facts_.asleep && !facts_.in_front &&
        facts_.pinned != facts_.front_pinned) {
      tip.detail = facts_.pinned ? u"Not beside a page of Today" : u"Not beside a pin";
    }
    return tip;
  }
  void UpdateIcons() {
    const DarkCardLook look = DarkCardLookFor(this);
    SetDarkCardButtonIcon(buttons_[RowCardButton::kPin], pinned_ ? views::kKeepFilledIcon : kKeepIcon, 18, look);
    SetDarkCardButtonIcon(buttons_[RowCardButton::kFavorite], kStarIcon, 18, look);
    SetDarkCardButtonIcon(buttons_[RowCardButton::kSplit], kSplitSceneIcon, 18, look);
    SetDarkCardButtonIcon(buttons_[RowCardButton::kCopyLink], copied_ ? kCheckIcon : vector_icons::kLinkIcon, 18, look);
  }
  int TitleHeight() const { return title_->GetHeightForWidth(kCardWidth - 2 * kSide); }
  int SiteHeight() const { return site_->GetVisible() ? 18 : 0; }

  const bool pinned_;
  const RowCardFacts facts_;
  bool copied_ = false;
  raw_ptr<views::Label> title_ = nullptr;
  raw_ptr<views::Label> site_ = nullptr;
  std::map<RowCardButton, raw_ptr<views::ImageButton>> buttons_;
  base::OneShotTimer copied_over_;
};
BEGIN_METADATA(RowCardView)
END_METADATA

class RowCardController : public ui::EventObserver, public views::WidgetObserver {
 public:
  static RowCardController& Get() {
    static base::NoDestructor<RowCardController> controller;
    return *controller;
  }

  void Hover(views::View* row, tabs::TabInterface* tab, bool entered, bool synthesized) {
    if (!entered) {
      if (ignored_.view() == row) ignored_.SetView(nullptr);
      if (pressed_.view() == row) pressed_.SetView(nullptr);
      if (pending_.view() == row) StopWaiting();
      return;
    }
    if (synthesized) {
      ignored_.SetView(row);
      return;
    }
    if (!tab || !row->GetWidget() || pressed_.view() == row || !SidebarHoverCards().Allows(/*from_pointer=*/true)) return;
    if (widget_ && anchor_.view() == row && tab_.get() == tab) return;  // Already showing it.
    BrowserWindowInterface* window = tab->GetBrowserWindowInterface();
    if (!window) return;
    pending_.SetView(row);
    pending_tab_ = tab->GetWeakPtr();
    Watch(row);
    auto* strip = tabs::VerticalTabStripStateController::From(window);
    wait_.Start(FROM_HERE, HoverShowDelay(widget_ != nullptr, last_closed_, base::TimeTicks::Now(), RowCardTiming(strip && strip->IsCollapsed())),
                base::BindOnce(&RowCardController::Show, base::Unretained(this)));
  }
  void Moved(views::View* row, tabs::TabInterface* tab, bool synthesized) {
    if (synthesized || ignored_.view() != row) return;
    ignored_.SetView(nullptr);
    Hover(row, tab, /*entered=*/true, /*synthesized=*/false);
  }
  void Close() {
    StopWaiting();
    CloseCard();
  }

  // ui::EventObserver: the browser window's events while a card shows or waits (the card is a window of its own).
  void OnEvent(const ui::Event& event) override {
    switch (event.type()) {
      case ui::EventType::kKeyPressed: {
        const ui::KeyboardCode key = event.AsKeyEvent()->key_code();
        if (key == ui::VKEY_SHIFT || key == ui::VKEY_CONTROL || key == ui::VKEY_MENU || key == ui::VKEY_COMMAND || key == ui::VKEY_CAPITAL)
          return;
        break;
      }
      case ui::EventType::kScroll:
      case ui::EventType::kMousewheel:
        // The rows may be elsewhere now: the next move over one begins again.
        ignored_.SetView(pending_.view() ? pending_.view() : anchor_.view());
        Close();
        return;
      default:
        break;
    }
    // A press or a key: the person does something else with the row than wait for its card.
    pressed_.SetView(pending_.view() ? pending_.view() : anchor_.view());
    Close();
  }

  // views::WidgetObserver (the window whose events are watched):
  void OnWidgetDestroying(views::Widget*) override {
    Close();
    StopWatching();
  }

 private:
  friend class base::NoDestructor<RowCardController>;
  RowCardController() = default;

  // The events are watched while a card shows or waits. They stop a moment later: this may be running inside one.
  void StopWatchingSoon() {
    if (!events_) return;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(
                                                                               [](RowCardController* self) {
                                                                                 if (!self->widget_ && !self->wait_.IsRunning()) self->StopWatching();
                                                                               },
                                                                               base::Unretained(this)));
  }
  void StopWatching() {
    events_.reset();
    window_observation_.Reset();
  }
  void Watch(views::View* row) {
    views::Widget* window = row->GetWidget()->GetPrimaryWindowWidget();
    if (events_ && window_observation_.IsObservingSource(window)) return;
    StopWatching();
    window_observation_.Observe(window);
    events_ = views::EventMonitor::CreateWindowMonitor(this, window->GetNativeWindow(),
                                                       {ui::EventType::kMousePressed, ui::EventType::kKeyPressed, ui::EventType::kScroll,
                                                        ui::EventType::kMousewheel, ui::EventType::kGestureBegin});
  }
  void StopWaiting() {
    wait_.Stop();
    pending_.SetView(nullptr);
    pending_tab_ = nullptr;
    StopWatchingSoon();
  }

  static bool PointerOn(const views::View* row) {
    return row->IsDrawn() && row->GetBoundsInScreen().Contains(display::Screen::Get()->GetCursorScreenPoint());
  }

  void Show() {
    views::View* row = pending_.view();
    tabs::TabInterface* tab = pending_tab_.get();
    if (!row || !tab || !row->GetWidget() || !tab->GetBrowserWindowInterface()) {
      StopWaiting();
      return;
    }
    // On its way to the card that shows, the pointer crosses other rows: they wait until it has got there or gone elsewhere.
    const gfx::Point point = display::Screen::Get()->GetCursorScreenPoint();
    if (widget_ && last_on_row_) {
      const gfx::RectF card(widget_->GetWindowBoundsInScreen());
      if (card.Contains(gfx::PointF(point))) {
        StopWaiting();
        return;
      }
      if (point != last_point_ && InAimTriangle(*last_on_row_, gfx::PointF(point), card)) {
        last_point_ = point;
        wait_.Start(FROM_HERE, RowCardTiming(false).warm, base::BindOnce(&RowCardController::Show, base::Unretained(this)));
        return;
      }
    }
    if (!RowCardMayOpen({.pointer_on_row = PointerOn(row),
                         .window_in_front = row->GetWidget()->GetPrimaryWindowWidget()->ShouldPaintAsActive(),
                         .dragging = SidebarHoverCards().dragging(),
                         .menu_open = MenuOpen(),
                         .renaming = IsRenamingTab(tab)})) {
      StopWaiting();
      return;
    }
    CloseCard();
    auto view = std::make_unique<RowCardView>(tab, base::BindRepeating(&RowCardController::Press, base::Unretained(this)));
    view_ = view.get();
    const bool right = SidebarIsOnRight() && !base::i18n::IsRTL();
    bubble_ = std::make_unique<views::BubbleDialogDelegate>(row, right ? views::BubbleBorder::RIGHT_TOP : views::BubbleBorder::LEFT_TOP);
    SetUpDarkCardBubble(bubble_.get(), DarkCardLookFor(row));
    bubble_->SetContentsView(std::move(view));
    widget_ = views::BubbleDialogDelegate::CreateBubble(bubble_.get());
    widget_->ShowInactive();
    anchor_.SetView(row);
    tab_ = tab->GetWeakPtr();
    StopWaiting();
    leave_ = HoverLeaveTracker(RowCardTiming(false));
    leave_.Inside(gfx::PointF(point));
    last_on_row_ = gfx::PointF(point);
    poll_.Start(FROM_HERE, kPoll, base::BindRepeating(&RowCardController::Poll, base::Unretained(this)));
  }

  // Neither the row nor the card hears of the pointer going from one to the other, or into the page: looked at instead.
  void Poll() {
    views::View* row = anchor_.view();
    tabs::TabInterface* tab = tab_.get();
    if (!widget_ || !row || !row->GetWidget() || !row->IsDrawn() || !tab || !tab->GetBrowserWindowInterface() || SidebarHoverCards().dragging() ||
        MenuOpen()) {
      CloseCard();
      return;
    }
    if (view_->SetPage(tab)) bubble_->SizeToContents();
    const gfx::Point point = display::Screen::Get()->GetCursorScreenPoint();
    const gfx::Rect card = widget_->GetWindowBoundsInScreen();
    const bool on_row = row->GetBoundsInScreen().Contains(point);
    if (on_row) last_on_row_ = gfx::PointF(point);
    if (on_row || card.Contains(point)) {
      leave_.Inside(gfx::PointF(point));
      return;
    }
    if (leave_.Outside(gfx::PointF(point), gfx::RectF(card), base::TimeTicks::Now())) CloseCard();
  }

  void CloseCard() {
    poll_.Stop();
    if (!widget_) return;
    last_closed_ = base::TimeTicks::Now();
    anchor_.SetView(nullptr);
    tab_ = nullptr;
    last_on_row_.reset();
    view_ = nullptr;
    widget_.reset();
    bubble_.reset();
    StopWatchingSoon();
  }

  void Press(RowCardButton button) {
    if (!tab_) return;
    if (button == RowCardButton::kCopyLink) {
      Act(button, tab_);
      view_->ShowCopied();
      return;
    }
    // Later: the button that calls this goes with the card, and the row may too.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(
                                                                               [](RowCardButton pressed, base::WeakPtr<tabs::TabInterface> tab) {
                                                                                 CloseRowCard();
                                                                                 Act(pressed, tab);
                                                                               },
                                                                               button, tab_));
  }

  views::ViewTracker pending_, anchor_;
  views::ViewTracker ignored_;  // slid under a still pointer
  views::ViewTracker pressed_;  // pressed, or typed over: none until the pointer has left it
  base::WeakPtr<tabs::TabInterface> pending_tab_, tab_;
  std::unique_ptr<views::BubbleDialogDelegate> bubble_;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<RowCardView> view_ = nullptr;
  std::unique_ptr<views::EventMonitor> events_;
  base::ScopedObservation<views::Widget, views::WidgetObserver> window_observation_{this};
  base::OneShotTimer wait_;
  base::RepeatingTimer poll_;
  HoverLeaveTracker leave_;
  std::optional<gfx::PointF> last_on_row_;
  gfx::Point last_point_;
  std::optional<base::TimeTicks> last_closed_;
};

}  // namespace

void RowCardHover(views::View* row, const tabs::TabInterface* tab, bool entered, bool synthesized) {
  RowCardController::Get().Hover(row, const_cast<tabs::TabInterface*>(tab), entered, synthesized);
}
void RowCardMoved(views::View* row, const tabs::TabInterface* tab, bool synthesized) {
  RowCardController::Get().Moved(row, const_cast<tabs::TabInterface*>(tab), synthesized);
}
void CloseRowCard() { RowCardController::Get().Close(); }

}  // namespace crescent
