// Copyright 2026 Crescent Authors. MIT License.
// Tabs on top, with page bars: the end of the tab strip holds what the hidden
// toolbar held for the whole window: downloads (the sidebar footer's hover
// list), Spaces, Clear Today and Chromium's menu.
#include "crescent/tab_strip_buttons.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "base/callback_list.h"
#include "base/trace_event/trace_event.h"
#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/single_thread_task_runner.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/layout_constants.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/vector_icons/vector_icons.h"
#include "crescent/command_bar.h"
#include "crescent/pinned_divider_policy.h"
#include "crescent/page_bar.h"
#include "crescent/page_bar_view.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/sidebar_commands.h"
#include "crescent/split_row.h"
#include "crescent/workspace_commands.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkRect.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/color/color_provider.h"
#include "ui/color/color_variant.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/events/event.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/native_theme/native_theme.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/button/image_button_factory.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/controls/separator.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/style/typography.h"
#include "ui/views/style/typography_provider.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"

namespace crescent {
namespace {

class TabStripButtons : public views::View {
  METADATA_HEADER(TabStripButtons, views::View)

 public:
  explicit TabStripButtons(BrowserWindowInterface* browser) : browser_(browser->GetWeakPtr()) {
    SetProperty(views::kCrossAxisAlignmentKey, views::LayoutAlignment::kCenter);
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(0, 2, 0, 6), 2));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    AddChildView(CreateDownloadsButton(browser));
    AddChildView(CreateSpacesButton(browser));
    clear_ = AddChildView(Button(vector_icons::kCloseIcon, u"Clear Today",
                                 base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> window) {
                                   if (window) chrome::ExecuteCommand(window.get(), kClearTodayCommand);
                                 }, browser_)));
    menu_ = AddChildView(Button(kMoreVertIcon, u"Menu",
                                base::BindRepeating(&TabStripButtons::ShowMenu, base::Unretained(this))));
    // The browser's commands enable it by this id as tabs change
    // (BrowserCommandController), as they did the toolbar's button.
    clear_->SetID(kClearTodayCommand);
    clear_->SetEnabled(chrome::IsCommandEnabled(browser, kClearTodayCommand));
    SetShortcutTooltip(clear_, browser, u"Clear Today", kClearTodayCommand);
  }

 private:
  static std::unique_ptr<views::ImageButton> Button(const gfx::VectorIcon& icon, const std::u16string& name,
                                                    views::Button::PressedCallback callback) {
    auto button = views::CreateVectorImageButtonWithNativeTheme(
        std::move(callback), icon, 16, kColorToolbarButtonIcon, kColorToolbarButtonIconInactive,
        kColorToolbarButtonIconHovered);
    button->SetTooltipText(name);
    button->GetViewAccessibility().SetName(name);
    button->SetPreferredSize(gfx::Size(kPageBarButton, kPageBarButton));
    button->SetImageHorizontalAlignment(views::ImageButton::ALIGN_CENTER);
    button->SetImageVerticalAlignment(views::ImageButton::ALIGN_MIDDLE);
    return button;
  }
  void ShowMenu(const ui::Event& event) {
    if (!browser_) return;
    if (auto* view = BrowserView::GetBrowserViewForBrowser(browser_.get()))
      ShowAppMenuAt(view, menu_, event.IsKeyEvent());
  }

  base::WeakPtr<BrowserWindowInterface> browser_;
  raw_ptr<views::ImageButton> clear_ = nullptr;
  raw_ptr<views::ImageButton> menu_ = nullptr;
};
BEGIN_METADATA(TabStripButtons)
END_METADATA

// The line between the pinned tabs and Today, as a band over it: while the pointer is on the band, "↓ Clear" shows at
// the right end and the line stops short of it. Clicking runs Clear Today, the command itself (its Archive and its
// undo are that command's).
class TodayClearLine : public views::View, public TabStripModelObserver {
  METADATA_HEADER(TodayClearLine, views::View)

 public:
  explicit TodayClearLine(BrowserWindowInterface* browser) : browser_(browser->GetWeakPtr()) {
    SetID(kTodayClearLineViewId);
    // Today's tabs coming and going while the pointer rests on the line.
    browser->GetTabStripModel()->AddObserver(this);
    // The pointer moving from the band onto the button is still on the band.
    SetNotifyEnterExitOnChild(true);
    clear_ = AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&TodayClearLine::Pressed, base::Unretained(this)), u"\u2193 Clear"));
    clear_->SetTextSubpixelRenderingEnabled(false);
    clear_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    clear_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 6)));
    clear_->SetEnabledTextColors(ui::ColorVariant(kColorTabForegroundInactiveFrameActive));
    clear_->GetViewAccessibility().SetName(u"Clear Today");
    // As the tab strip's Clear Today button: its name and key in the bubble.
    SetShortcutTooltip(clear_, browser, u"Clear Today", kClearTodayCommand);
    clear_->SetVisible(false);
  }

  void OnMouseEntered(const ui::MouseEvent& event) override {
    views::View::OnMouseEntered(event);
    Update(true);
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    views::View::OnMouseExited(event);
    Update(false);
  }
  void OnTabStripModelChanged(TabStripModel*, const TabStripModelChange&, const TabStripSelectionChange&) override {
    TRACE_EVENT0("views", "Crescent.Obs.TodayClearLine");
    Refresh();
  }
  void OnTabPinnedStateChanged(tabs::TabHandle) override { Refresh(); }
  void OnBoundsChanged(const gfx::Rect& previous_bounds) override {
    views::View::OnBoundsChanged(previous_bounds);
    // The room for the button comes and goes with the width (TodayClearShown).
    if (hovered_) {
      Update(true);
    } else {
      PlaceButton();
    }
  }

 private:
  // After the change has settled: whether Clear Today has anything to clear is the command's to say.
  void Refresh() {
    if (!hovered_ || refresh_queued_) return;
    refresh_queued_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
                       [](base::WeakPtr<TodayClearLine> line) {
                         if (!line) return;
                         line->refresh_queued_ = false;
                         line->Update(line->hovered_);
                       },
                       weak_.GetWeakPtr()));
  }
  // Whether Clear Today has rows to clear: the command is enabled, and a Space's empty state (its hidden Start Page,
  // which shows no row) is not the only unpinned tab.
  bool HasTodayTabs() const {
    if (!browser_ || !chrome::IsCommandEnabled(browser_.get(), kClearTodayCommand)) return false;
    for (tabs::TabInterface* tab : *browser_->GetTabStripModel())
      if (!tab->IsPinned() && IsTabInActiveSpace(browser_.get(), tab) && !IsSpaceFiller(tab)) return true;
    return false;
  }
  void Pressed(const ui::Event&) {
    if (browser_) chrome::ExecuteCommand(browser_.get(), kClearTodayCommand);
    // Today may be empty now, and the button with it.
    Update(hovered_);
  }
  void Update(bool hovered) {
    hovered_ = hovered;
    const bool shown = TodayClearShown(hovered_, HasTodayTabs(), width());
    if (clear_->GetVisible() != shown) clear_->SetVisible(shown);
    PlaceButton();
  }
  // The button at the band's right end, vertically centred; the line is cut short of it while it shows.
  void PlaceButton() {
    const gfx::Size size = clear_->GetPreferredSize();
    const int w = std::min(size.width(), std::max(0, width() - 8));
    const int h = std::min(size.height(), height());
    clear_->SetBounds(std::max(0, width() - w - 4), (height() - h) / 2, w, h);
    if (clear_->GetVisible()) {
      CutLine(clear_->x() - 6);
    } else {
      StopCutting();
    }
  }
  // The line's own view is this band's sibling in the strip: it ends at `end` (in the band's coordinates, the same as
  // the line's) while the button shows.
  views::Separator* Line() const {
    if (!parent()) return nullptr;
    for (views::View* sibling : parent()->children())
      if (auto* line = views::AsViewClass<views::Separator>(sibling)) return line;
    return nullptr;
  }
  void CutLine(int end) {
    if (views::Separator* line = Line()) {
      line->SetClipPath(SkPath::Rect(SkRect::MakeLTRB(0, 0, std::max(0, end), line->height())));
      line->SchedulePaint();
      cutting_ = true;
    }
  }
  void StopCutting() {
    if (!cutting_) return;
    cutting_ = false;
    if (views::Separator* line = Line()) {
      line->SetClipPath(SkPath());
      line->SchedulePaint();
    }
  }

  base::WeakPtr<BrowserWindowInterface> browser_;
  raw_ptr<views::LabelButton> clear_ = nullptr;
  bool hovered_ = false;
  bool cutting_ = false;
  bool refresh_queued_ = false;
  base::WeakPtrFactory<TodayClearLine> weak_{this};
};
BEGIN_METADATA(TodayClearLine)
END_METADATA

// Today's first row, "+ New Tab". It paints itself with the metrics of a tab's row (its icon, title, corners and the tint
// under the pointer), so it lines up with the tabs under it at every tab size and needs no layout of its own.
class TodayNewTabButton : public views::Button {
  METADATA_HEADER(TodayNewTabButton, views::Button)

 public:
  explicit TodayNewTabButton(BrowserWindowInterface* browser)
      : views::Button(base::BindRepeating(
            [](base::WeakPtr<BrowserWindowInterface> window) {
              if (window) chrome::ExecuteCommand(window.get(), kCommandBarCommand);
            },
            browser->GetWeakPtr())) {
    SetID(kTodayNewTabRowViewId);
    GetViewAccessibility().SetName(u"New Tab");
    SetShortcutTooltip(this, browser, u"New Tab", kCommandBarCommand);
    views::FocusRing::Install(this);
    views::InstallRoundRectHighlightPathGenerator(this, gfx::Insets(), Radius());
  }

  // views::Button:
  void StateChanged(ButtonState) override { SchedulePaint(); }
  void OnFocus() override {
    views::Button::OnFocus();
    SchedulePaint();
  }
  void OnBlur() override {
    views::Button::OnBlur();
    SchedulePaint();
  }
  void OnThemeChanged() override {
    views::Button::OnThemeChanged();
    SchedulePaint();
  }
  void AddedToWidget() override {
    views::Button::AddedToWidget();
    frame_active_ = GetWidget()->RegisterPaintAsActiveChangedCallback(
        base::BindRepeating(&views::View::SchedulePaint, base::Unretained(this)));
  }
  void RemovedFromWidget() override {
    frame_active_ = {};
    views::Button::RemovedFromWidget();
  }

 protected:
  void PaintButtonContents(gfx::Canvas* canvas) override {
    const bool frame_active = !GetWidget() || GetWidget()->ShouldPaintAsActive();
    const SkColor ink = GetColorProvider()->GetColor(frame_active ? kColorTabForegroundInactiveFrameActive
                                                                  : kColorTabForegroundInactiveFrameInactive);
    const bool contrast =
        GetNativeTheme()->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore;
    const bool hovered = GetState() == STATE_HOVERED || GetState() == STATE_PRESSED;
    if (SplitRowHoverShows(hovered, /*shown=*/false)) {
      cc::PaintFlags flags;
      flags.setAntiAlias(true);
      flags.setColor(SkColorSetA(ink, GetState() == STATE_PRESSED ? SplitPartHighlightAlpha(contrast)
                                                                  : SplitRowHoverAlpha(contrast)));
      canvas->DrawRoundRect(GetLocalBounds(), Radius(), flags);
    }
    const SkColor text = SkColorSetA(
        ink, SkColorGetA(ink) * NewTabRowInkAlpha(hovered || HasFocus(), contrast) / 0xFF);
    // As a tab's row: the icon's 16 points after the row's inset, then 8 points, then the title.
    constexpr int kIcon = 16, kIconGap = 8, kIconDrawn = 18;
    const int inset = GetLayoutConstant(LayoutConstant::kTabHorizontalPadding);
    const bool label = NewTabRowShowsLabel(width());
    const int icon_centre = label ? inset + kIcon / 2 : width() / 2;
    const gfx::Rect icon = GetMirroredRect(
        gfx::Rect(icon_centre - kIconDrawn / 2, (height() - kIconDrawn) / 2, kIconDrawn, kIconDrawn));
    canvas->Save();
    canvas->Translate(icon.OffsetFromOrigin());
    gfx::PaintVectorIcon(canvas, kAddIcon, kIconDrawn, text);
    canvas->Restore();
    if (!label) return;
    const int x = inset + kIcon + kIconGap;
    canvas->DrawStringRectWithFlags(
        u"New Tab", views::TypographyProvider::Get().GetFont(views::style::CONTEXT_LABEL, views::style::STYLE_PRIMARY),
        text, GetMirroredRect(gfx::Rect(x, 0, std::max(0, width() - x - inset), height())),
        (base::i18n::IsRTL() ? gfx::Canvas::TEXT_ALIGN_RIGHT : gfx::Canvas::TEXT_ALIGN_LEFT) |
            gfx::Canvas::NO_SUBPIXEL_RENDERING);
  }

 private:
  static int Radius() { return GetLayoutConstant(LayoutConstant::kVerticalTabCornerRadius); }

  base::CallbackListSubscription frame_active_;
};
BEGIN_METADATA(TodayNewTabButton)
END_METADATA

}  // namespace

std::unique_ptr<views::View> CreateTodayClearLine(BrowserWindowInterface* browser) {
  return std::make_unique<TodayClearLine>(browser);
}

std::unique_ptr<views::View> CreateTodayNewTabRow(BrowserWindowInterface* browser) {
  return std::make_unique<TodayNewTabButton>(browser);
}

std::unique_ptr<views::View> CreateTabStripButtons(BrowserWindowInterface* browser) {
  return std::make_unique<TabStripButtons>(browser);
}

}  // namespace crescent
