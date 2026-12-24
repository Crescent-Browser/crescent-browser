// Copyright 2026 Crescent Authors. MIT License.
// The recent-tab switcher (crescent/tab_switcher.h).
#include "crescent/tab_switcher.h"
#include "crescent/url_display.h"

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/resource_coordinator/tab_lifecycle_unit_external.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tab_ui_helper.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/thumbnails/thumbnail_image.h"
#include "chrome/browser/ui/thumbnails/thumbnail_tab_helper.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/tabs/tab_strip_user_gesture_details.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "components/prefs/pref_service.h"
#include "components/viz/common/frame_sinks/copy_output_result.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "crescent/settings_features.h"
#include "crescent/tab_switcher_policy.h"
#include "crescent/workspace_commands.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/color/color_id.h"
#include "ui/events/event.h"
#include "ui/events/event_observer.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/image/image_skia_operations.h"
#include "ui/gfx/text_constants.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/event_monitor.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "url/gurl.h"

#if !BUILDFLAG(IS_MAC)
#include "ui/aura/env.h"
#endif

namespace crescent {

#if !BUILDFLAG(IS_MAC) && !BUILDFLAG(IS_WIN)
bool IsControlKeyHeld() {
  return false;
}
bool IsCommandKeyHeld() {
  return false;
}
bool IsPointerHeld() {
  return aura::Env::HasInstance() && (aura::Env::GetInstance()->IsMouseButtonDown() || aura::Env::GetInstance()->is_touch_down());
}
#endif

namespace {

constexpr int kCardWidth = 168;
constexpr int kCardHeight = 104;
// With a page picture above the title (crescent/tab_switcher_policy.h kSwitcherPreview*).
constexpr int kCardHeightWithPreview = kCardHeight + kSwitcherPreviewHeight + 6;  // every card has the slot, so the row is even
constexpr int kCardGap = 10;
constexpr int kPadding = 14;
constexpr float kCardRadius = 10.f;

bool IsControlKey(ui::KeyboardCode key) {
  return key == ui::VKEY_CONTROL || key == ui::VKEY_LCONTROL || key == ui::VKEY_RCONTROL;
}

bool IsModifierKey(ui::KeyboardCode key) {
  return IsControlKey(key) || key == ui::VKEY_SHIFT || key == ui::VKEY_LSHIFT || key == ui::VKEY_RSHIFT ||
         key == ui::VKEY_MENU || key == ui::VKEY_LMENU || key == ui::VKEY_RMENU || key == ui::VKEY_COMMAND ||
         key == ui::VKEY_LWIN || key == ui::VKEY_RWIN || key == ui::VKEY_CAPITAL;
}

class TabSwitcherController;

// One recent tab: its icon, title and site.
class SwitcherCard : public views::View {
  METADATA_HEADER(SwitcherCard, views::View)

 public:
  SwitcherCard(TabSwitcherController* controller, size_t index, size_t count, tabs::TabInterface* tab);

  void SetHighlighted(bool highlighted);
  // The card's title, icon and picture as they are now (the cards show for as
  // long as ⌃ is held, and a page keeps changing).
  void Refresh();

  // views::View:
  bool OnMousePressed(const ui::MouseEvent& event) override { return event.IsOnlyLeftMouseButton(); }
  void OnMouseReleased(const ui::MouseEvent& event) override;
  void OnThemeChanged() override;

 private:
  void UpdateLook();
  // The page's picture, when the browser has one.
  void ShowPreview(gfx::ImageSkia image);
  void ShowStoredPreview(gfx::ImageSkia image);
  // The page in front is copied from its own surface (the switcher is a
  // separate window, so it isn't in the copy).
  void CapturePage();
  void OnCaptured(const content::CopyFromSurfaceResult& result);

  raw_ptr<TabSwitcherController> controller_;
  size_t index_;
  bool highlighted_ = false;
  bool capturing_ = false;
  bool has_live_ = false;  // a picture taken since the cards opened is showing
  base::WeakPtr<tabs::TabInterface> tab_;
  raw_ptr<views::ImageView> icon_view_ = nullptr;
  raw_ptr<views::Label> title_label_ = nullptr;
  raw_ptr<views::Label> site_label_ = nullptr;
  raw_ptr<views::ImageView> preview_ = nullptr;
  scoped_refptr<ThumbnailImage> thumbnail_;
  std::unique_ptr<ThumbnailImage::Subscription> subscription_;
  base::WeakPtrFactory<SwitcherCard> weak_{this};
};

BEGIN_METADATA(SwitcherCard)
END_METADATA

// The row of cards. It has the keyboard while shown: Tab and the arrows move,
// 1–5 pick, Return switches, Esc cancels; releasing ⌃ switches (also seen by
// the controller's event monitor).
class SwitcherView : public views::View {
  METADATA_HEADER(SwitcherView, views::View)

 public:
  SwitcherView(TabSwitcherController* controller, const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs);

  void SetHighlight(size_t index);
  void RefreshCards() {
    for (SwitcherCard* card : cards_) card->Refresh();
  }

  // views::View:
  bool OnKeyPressed(const ui::KeyEvent& event) override;
  bool OnKeyReleased(const ui::KeyEvent& event) override;
  bool AcceleratorPressed(const ui::Accelerator& accelerator) override;
  bool CanHandleAccelerators() const override { return true; }
  void AddedToWidget() override;
  void RemovedFromWidget() override;

 private:
  raw_ptr<TabSwitcherController> controller_;
  std::vector<raw_ptr<SwitcherCard>> cards_;
  raw_ptr<views::FocusManager> focus_manager_ = nullptr;
};

BEGIN_METADATA(SwitcherView)
END_METADATA

// The frameless bubble centred over the page area.
class SwitcherBubble : public views::BubbleDialogDelegate {
 public:
  explicit SwitcherBubble(views::View* anchor)
      : views::BubbleDialogDelegate(anchor, views::BubbleBorder::FLOAT, views::BubbleBorder::STANDARD_SHADOW) {
    SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
    set_margins(gfx::Insets());
    SetShowCloseButton(false);
    SetShowTitle(false);
    SetTitle(u"Recent tabs");
    SetAccessibleTitle(u"Recent tabs");
    set_adjust_if_offscreen(false);
    set_highlight_button_when_shown(false);
    set_focus_traversable_from_anchor_view(false);
    set_close_on_deactivate(true);
  }

  gfx::Rect GetBubbleBounds() override {
    gfx::Rect bounds = views::BubbleDialogDelegate::GetBubbleBounds();
    const gfx::Rect anchor = GetAnchorRect();
    if (anchor.IsEmpty()) return bounds;
    bounds.set_origin(gfx::Point(anchor.CenterPoint().x() - bounds.width() / 2,
                                 anchor.CenterPoint().y() - bounds.height() / 2));
    // A narrow window, or one by the screen's edge: every card stays on the
    // screen.
    bounds.AdjustToFit(display::Screen::Get()->GetDisplayMatching(anchor).work_area());
    return bounds;
  }
};

// One per browser window (a BrowserView property).
class TabSwitcherController : public ui::EventObserver, public TabStripModelObserver {
 public:
  explicit TabSwitcherController(BrowserWindowInterface* browser) : browser_(browser) {
    browser_->GetTabStripModel()->AddObserver(this);
  }
  ~TabSwitcherController() override { End(); }

  static TabSwitcherController* For(BrowserWindowInterface* browser, bool create);

  bool Cycle(bool forward);
  void Step(bool forward);
  void Choose(size_t index);
  void ChooseAndCommit(size_t index) {
    Choose(index);
    PostEnd(/*commit=*/true);
  }
  // Posted: called from key, mouse and event-monitor callbacks that the end
  // of the session destroys.
  void PostEnd(bool commit);

  // ui::EventObserver:
  void OnEvent(const ui::Event& event) override;
  // TabStripModelObserver:
  void OnTabStripModelChanged(TabStripModel* model, const TabStripModelChange& change,
                              const TabStripSelectionChange& selection) override;

 private:
  void Reveal();
  void RefreshCards() {
    if (view_) view_->RefreshCards();
  }
  void Finish(bool commit);
  void End();
  // The bubble closed by itself (a click elsewhere, the window losing focus).
  void OnBubbleClosed(uint64_t generation);

  raw_ptr<BrowserWindowInterface> browser_;
  std::optional<TabSwitcherSession> session_;
  std::vector<base::WeakPtr<tabs::TabInterface>> tabs_;
  std::unique_ptr<views::EventMonitor> monitor_;
  base::OneShotTimer reveal_timer_;
  // While the cards show: refreshes them (kSwitcherRefreshPeriod).
  base::RepeatingTimer refresh_timer_;
  // The delegate outlives its widget (BubbleDialogDelegate::CreateBubble).
  std::unique_ptr<SwitcherBubble> bubble_;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<SwitcherView> view_ = nullptr;
  uint64_t generation_ = 0;
  bool switching_ = false;
  base::WeakPtrFactory<TabSwitcherController> weak_{this};
};

// --- SwitcherCard ----------------------------------------------------------

SwitcherCard::SwitcherCard(TabSwitcherController* controller, size_t index, size_t count,
                           tabs::TabInterface* tab)
    : controller_(controller), index_(index), tab_(tab ? tab->GetWeakPtr() : nullptr) {
  SetPreferredSize(gfx::Size(kCardWidth, kCardHeightWithPreview));
  auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
                                                                       gfx::Insets::VH(12, 12), 6));
  layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStart);
  std::u16string title;
  GURL url;
  ui::ImageModel icon;
  if (tab) {
    if (auto* helper = TabUIHelper::From(tab)) {
      title = helper->GetTitle();
      icon = helper->GetFavicon();
    }
    url = tab->GetContents()->GetVisibleURL();
  }
  // The page's picture first: a quiet box until the browser hands the picture over (a page it has not captured yet, or
  // an unloaded one, keeps the box and its icon below).
  preview_ = AddChildView(std::make_unique<views::ImageView>());
  preview_->SetImageSize(gfx::Size(kSwitcherPreviewWidth, kSwitcherPreviewHeight));
  preview_->SetPreferredSize(gfx::Size(kSwitcherPreviewWidth, kSwitcherPreviewHeight));
  preview_->SetBackground(views::CreateRoundedRectBackground(ui::kColorSysStateHoverOnSubtle, 6.f));
  if (tab) {
    if (auto* thumbs = ThumbnailTabHelper::From(tab)) {
      thumbnail_ = thumbs->thumbnail();
      if (thumbnail_) {
        subscription_ = thumbnail_->Subscribe();
        subscription_->SetUncompressedImageCallback(
            base::BindRepeating(&SwitcherCard::ShowStoredPreview, weak_.GetWeakPtr()));
        thumbnail_->RequestThumbnailImage();
      }
    }
  }
  icon_view_ = AddChildView(std::make_unique<views::ImageView>());
  icon_view_->SetImage(icon);
  icon_view_->SetImageSize(gfx::Size(24, 24));
  title_label_ = AddChildView(std::make_unique<views::Label>(title));
  title_label_->SetMultiLine(true);
  title_label_->SetMaxLines(2);
  title_label_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  title_label_->SetElideBehavior(gfx::ELIDE_TAIL);
  title_label_->SizeToFit(kCardWidth - 24);
  site_label_ = AddChildView(std::make_unique<views::Label>(base::UTF8ToUTF16(url.host())));
  site_label_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  site_label_->SetElideBehavior(gfx::ELIDE_HEAD);
  site_label_->SetEnabledColor(ui::kColorLabelForegroundSecondary);
  // One option per card: its parts aren't read separately.
  for (views::View* child : children()) child->GetViewAccessibility().SetIsIgnored(true);
  GetViewAccessibility().SetRole(ax::mojom::Role::kListBoxOption);
  GetViewAccessibility().SetName(title.empty() ? base::UTF8ToUTF16(DisplaySpec(url)) : title);
  GetViewAccessibility().SetPosInSet(static_cast<int>(index) + 1);
  GetViewAccessibility().SetSetSize(static_cast<int>(count));
}

void SwitcherCard::ShowPreview(gfx::ImageSkia image) {
  const PreviewFit fit = FitPreview(image.width(), image.height());
  if (image.isNull() || fit.width == 0 || !preview_) return;
  // Covers the box on both sides; the excess is cropped (the top of a tall page shows).
  preview_->SetImage(ui::ImageModel::FromImageSkia(gfx::ImageSkiaOperations::CreateResizedImage(
      image, skia::ImageOperations::RESIZE_BEST, gfx::Size(fit.width, fit.height))));
  preview_->SetHorizontalAlignment(views::ImageView::Alignment::kCenter);
  preview_->SetVerticalAlignment(views::ImageView::Alignment::kLeading);
}

void SwitcherCard::Refresh() {
  tabs::TabInterface* tab = tab_.get();
  if (!tab) return;
  if (auto* helper = TabUIHelper::From(tab)) {
    const std::u16string title = helper->GetTitle();
    if (title_label_ && title_label_->GetText() != title) {
      title_label_->SetText(title);
      if (!title.empty()) GetViewAccessibility().SetName(title);
    }
    const ui::ImageModel icon = helper->GetFavicon();
    if (icon_view_ && icon_view_->GetImageModel() != icon) icon_view_->SetImage(icon);
  }
  if (site_label_) {
    const std::u16string site = base::UTF8ToUTF16(tab->GetContents()->GetVisibleURL().host());
    if (site_label_->GetText() != site) site_label_->SetText(site);
  }
  // The page in front has no fresh stored picture (the browser takes one as a
  // tab is switched away from). The others' cards follow their subscription,
  // which hears of every new picture. With the browser's thumbnails off
  // (TabHoverCardImages), no card shows a picture.
  if (thumbnail_ && tab->IsActivated()) CapturePage();
}

void SwitcherCard::CapturePage() {
  if (capturing_ || !tab_) return;
  content::RenderWidgetHostView* view = tab_->GetContents()->GetRenderWidgetHostView();
  if (!view || !view->IsSurfaceAvailableForCopy()) return;
  const gfx::Size bounds = view->GetViewBounds().size();
  const SwitcherCapture capture = SwitcherCaptureFor(bounds.width(), bounds.height());
  if (capture.width == 0) return;
  capturing_ = true;
  view->CopyFromSurface(
      gfx::Rect(capture.x, capture.y, capture.width, capture.height), gfx::Size(capture.out_width, capture.out_height),
      base::Seconds(2),
      base::BindPostTask(base::SequencedTaskRunner::GetCurrentDefault(),
                         base::BindOnce(&SwitcherCard::OnCaptured, weak_.GetWeakPtr())));
}

void SwitcherCard::OnCaptured(const content::CopyFromSurfaceResult& result) {
  capturing_ = false;
  if (!result.has_value() || result->bitmap.drawsNothing()) return;
  has_live_ = true;
  ShowPreview(gfx::ImageSkia::CreateFromBitmap(result->bitmap, 1.f));
}

void SwitcherCard::ShowStoredPreview(gfx::ImageSkia image) {
  // The stored picture is from an earlier visit: it never replaces one taken just now.
  if (!has_live_) ShowPreview(std::move(image));
}

void SwitcherCard::SetHighlighted(bool highlighted) {
  if (highlighted_ == highlighted) return;
  highlighted_ = highlighted;
  GetViewAccessibility().SetIsSelected(highlighted);
  UpdateLook();
}

void SwitcherCard::OnMouseReleased(const ui::MouseEvent& event) {
  if (event.IsOnlyLeftMouseButton() && HitTestPoint(event.location())) controller_->ChooseAndCommit(index_);
}

void SwitcherCard::OnThemeChanged() {
  views::View::OnThemeChanged();
  UpdateLook();
}

void SwitcherCard::UpdateLook() {
  if (highlighted_) {
    SetBackground(views::CreateRoundedRectBackground(ui::kColorSysStateHoverOnSubtle, kCardRadius));
    SetBorder(views::CreateRoundedRectBorder(2, kCardRadius, ui::kColorFocusableBorderFocused));
  } else {
    SetBackground(nullptr);
    SetBorder(views::CreateEmptyBorder(2));
  }
}

// --- SwitcherView ----------------------------------------------------------

SwitcherView::SwitcherView(TabSwitcherController* controller,
                           const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs)
    : controller_(controller) {
  SetFocusBehavior(FocusBehavior::ALWAYS);
  SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                      gfx::Insets(kPadding), kCardGap));
  GetViewAccessibility().SetRole(ax::mojom::Role::kListBox);
  GetViewAccessibility().SetName(u"Recent tabs");
  for (size_t i = 0; i < tabs.size(); ++i)
    cards_.push_back(AddChildView(std::make_unique<SwitcherCard>(controller_, i, tabs.size(), tabs[i].get())));
}

void SwitcherView::SetHighlight(size_t index) {
  for (size_t i = 0; i < cards_.size(); ++i) cards_[i]->SetHighlighted(i == index);
  if (index < cards_.size()) {
    GetViewAccessibility().SetActiveDescendant(*cards_[index]);
    NotifyAccessibilityEventDeprecated(ax::mojom::Event::kActiveDescendantChanged, true);
  }
}

bool SwitcherView::OnKeyPressed(const ui::KeyEvent& event) {
  switch (event.key_code()) {
    case ui::VKEY_ESCAPE:
      controller_->PostEnd(/*commit=*/false);
      return true;
    case ui::VKEY_RETURN:
    case ui::VKEY_SPACE:
      controller_->PostEnd(/*commit=*/true);
      return true;
    case ui::VKEY_TAB:
      controller_->Step(!event.IsShiftDown());
      return true;
    case ui::VKEY_RIGHT:
    case ui::VKEY_DOWN:
      controller_->Step(true);
      return true;
    case ui::VKEY_LEFT:
    case ui::VKEY_UP:
      controller_->Step(false);
      return true;
    default:
      break;
  }
  if (event.key_code() >= ui::VKEY_1 && event.key_code() <= ui::VKEY_5) {
    controller_->ChooseAndCommit(static_cast<size_t>(event.key_code() - ui::VKEY_1));
    return true;
  }
  return false;
}

bool SwitcherView::OnKeyReleased(const ui::KeyEvent& event) {
  if (!IsControlKey(event.key_code())) return false;
  // Only when both ⌃ keys are up.
  if (!IsControlKeyHeld()) controller_->PostEnd(/*commit=*/true);
  return true;
}

bool SwitcherView::AcceleratorPressed(const ui::Accelerator& accelerator) {
  // ⌃Tab and ⌃⇧Tab while the cards show (before the window's own command).
  controller_->Step(!accelerator.IsShiftDown());
  return true;
}

void SwitcherView::AddedToWidget() {
  focus_manager_ = GetFocusManager();
  if (!focus_manager_) return;
  for (int flags : {ui::EF_CONTROL_DOWN, ui::EF_CONTROL_DOWN | ui::EF_SHIFT_DOWN})
    focus_manager_->RegisterAccelerator(ui::Accelerator(ui::VKEY_TAB, flags),
                                        ui::AcceleratorManager::kHighPriority, this);
}

void SwitcherView::RemovedFromWidget() {
  if (focus_manager_) focus_manager_->UnregisterAccelerators(this);
  focus_manager_ = nullptr;
}

// --- TabSwitcherController -------------------------------------------------

}  // namespace
}  // namespace crescent

DEFINE_UI_CLASS_PROPERTY_TYPE(crescent::TabSwitcherController*)

namespace crescent {
namespace {

DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(TabSwitcherController, kTabSwitcherKey)

TabSwitcherController* TabSwitcherController::For(BrowserWindowInterface* browser, bool create) {
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) return nullptr;
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!view) return nullptr;
  if (!view->GetProperty(kTabSwitcherKey) && create)
    view->SetProperty(kTabSwitcherKey, std::make_unique<TabSwitcherController>(browser));
  return view->GetProperty(kTabSwitcherKey);
}

bool TabSwitcherController::Cycle(bool forward) {
  if (session_) {
    Step(forward);
    return true;
  }
  TabStripModel* model = browser_->GetTabStripModel();
  tabs::TabInterface* active = model->GetActiveTab();
  std::vector<RecentTabFacts> facts;
  std::vector<split_tabs::SplitTabId> splits;
  for (int i = 0; i < model->count(); ++i) {
    tabs::TabInterface* tab = model->GetTabAtIndex(i);
    int split = -1;
    if (const auto id = tab->GetSplit()) {
      auto it = std::ranges::find(splits, *id);
      if (it == splits.end()) it = splits.insert(splits.end(), *id);
      split = static_cast<int>(it - splits.begin());
    }
    const auto* unit = resource_coordinator::TabLifecycleUnitExternal::FromWebContents(tab->GetContents());
    facts.push_back({.id = i,
                     .last_active = SwitcherRecency(TabViewedMs(tab->GetContents()),
                                                    unit ? unit->GetLastFocusedTime() : base::Time()),
                     .split = split,
                     .visible = IsTabInActiveSpace(browser_, tab),
                     .active = tab == active});
  }
  const std::vector<int> order = RecentTabOrder(std::move(facts), kTabSwitcherLimit);
  if (order.size() < 2) return true;  // Nothing else in this Space.
  tabs_.clear();
  for (int index : order) tabs_.push_back(model->GetTabAtIndex(index)->GetWeakPtr());
  session_.emplace(tabs_.size(), forward);
  // A tap (⌃ already up, or the command came from elsewhere) switches at once.
  if (!IsControlKeyHeld()) {
    Finish(/*commit=*/true);
    return true;
  }
  if (auto* view = BrowserView::GetBrowserViewForBrowser(browser_)) {
    monitor_ = views::EventMonitor::CreateApplicationMonitor(
        this, view->GetWidget()->GetNativeWindow(), {ui::EventType::kKeyPressed, ui::EventType::kKeyReleased});
  }
  reveal_timer_.Start(FROM_HERE, kTabSwitcherRevealDelay,
                      base::BindOnce(&TabSwitcherController::Reveal, base::Unretained(this)));
  return true;
}

void TabSwitcherController::Step(bool forward) {
  if (!session_) return;
  session_->Step(forward);
  if (view_) view_->SetHighlight(session_->highlight());
}

void TabSwitcherController::Choose(size_t index) {
  if (!session_) return;
  session_->Choose(index);
  if (view_) view_->SetHighlight(session_->highlight());
}

void TabSwitcherController::PostEnd(bool commit) {
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<TabSwitcherController> controller, bool commit) {
                       if (controller) controller->Finish(commit);
                     },
                     weak_.GetWeakPtr(), commit));
}

void TabSwitcherController::Reveal() {
  if (!session_ || widget_) return;
  // ⌃ went up between the press and now without the monitor seeing it.
  if (!IsControlKeyHeld()) {
    Finish(/*commit=*/true);
    return;
  }
  auto* browser_view = BrowserView::GetBrowserViewForBrowser(browser_);
  views::View* anchor = browser_view ? browser_view->multi_contents_view() : nullptr;
  if (!anchor) return;
  bubble_ = std::make_unique<SwitcherBubble>(anchor);
  auto view = std::make_unique<SwitcherView>(this, tabs_);
  view_ = view.get();
  bubble_->SetContentsView(std::move(view));
  bubble_->SetInitiallyFocusedView(view_);
  widget_ = views::BubbleDialogDelegate::CreateBubble(
      bubble_.get(), base::BindOnce(
                         [](base::WeakPtr<TabSwitcherController> controller, uint64_t generation,
                            views::Widget::ClosedReason) {
                           if (!controller) return;
                           base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
                               FROM_HERE,
                               base::BindOnce(&TabSwitcherController::OnBubbleClosed, controller, generation));
                         },
                         weak_.GetWeakPtr(), ++generation_));
  if (!widget_) {
    view_ = nullptr;
    bubble_.reset();
    return;
  }
  view_->SetHighlight(session_->highlight());
  widget_->Show();
  view_->RequestFocus();
  // The page in front is shown as it is now, and the cards follow it while ⌃
  // stays down.
  RefreshCards();
  refresh_timer_.Start(FROM_HERE, kSwitcherRefreshPeriod,
                       base::BindRepeating(&TabSwitcherController::RefreshCards, base::Unretained(this)));
}

void TabSwitcherController::Finish(bool commit) {
  if (!session_) return;
  const std::optional<size_t> target = commit ? session_->Target() : std::nullopt;
  base::WeakPtr<tabs::TabInterface> tab = target && *target < tabs_.size() ? tabs_[*target] : nullptr;
  End();
  if (!tab || tab->GetBrowserWindowInterface() != browser_) return;
  TabStripModel* model = browser_->GetTabStripModel();
  const int index = model->GetIndexOfTab(tab.get());
  if (index == TabStripModel::kNoTab) return;
  switching_ = true;
  model->ActivateTabAt(index, TabStripUserGestureDetails(TabStripUserGestureDetails::GestureType::kKeyboard));
  switching_ = false;
}

void TabSwitcherController::End() {
  reveal_timer_.Stop();
  refresh_timer_.Stop();
  monitor_.reset();
  session_.reset();
  tabs_.clear();
  view_ = nullptr;
  ++generation_;  // A close callback already posted for this bubble is stale.
  widget_.reset();
  bubble_.reset();
}

void TabSwitcherController::OnBubbleClosed(uint64_t generation) {
  if (generation != generation_) return;
  End();  // Without switching.
}

void TabSwitcherController::OnEvent(const ui::Event& event) {
  if (!session_ || !event.IsKeyEvent()) return;
  const ui::KeyEvent& key = *event.AsKeyEvent();
  // ⌃ released: switch. A key pressed without ⌃ means the release was missed.
  if (key.type() == ui::EventType::kKeyReleased && IsControlKey(key.key_code())) {
    if (!IsControlKeyHeld()) PostEnd(/*commit=*/true);  // Not while the other ⌃ is down.
  } else if (key.type() == ui::EventType::kKeyPressed && !IsModifierKey(key.key_code()) && !key.IsControlDown()) {
    PostEnd(/*commit=*/true);
  }
}

void TabSwitcherController::OnTabStripModelChanged(TabStripModel* model, const TabStripModelChange& change,
                                                   const TabStripSelectionChange& selection) {
  if (!session_ || switching_) return;
  // The list is a snapshot: a tab closing, or another way of switching tabs,
  // ends the session without switching.
  if (change.type() == TabStripModelChange::kRemoved || change.type() == TabStripModelChange::kReplaced ||
      selection.active_tab_changed())
    PostEnd(/*commit=*/false);
}

}  // namespace

bool HandleTabSwitcherCommand(BrowserWindowInterface* browser, bool forward) {
  PrefService* prefs = browser && browser->GetProfile() ? browser->GetProfile()->GetPrefs() : nullptr;
  const auto* pref = prefs ? prefs->FindPreference(kTabSwitcherPref) : nullptr;
  if (!pref || !pref->GetValue()->is_bool() || !pref->GetValue()->GetBool()) return false;
  TabSwitcherController* controller = TabSwitcherController::For(browser, true);
  return controller && controller->Cycle(forward);
}

}  // namespace crescent
