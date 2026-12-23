// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/subtle_scroll.h"
#include "crescent/sidebar_list_scroll.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/timer/timer.h"
#include "cc/paint/paint_flags.h"
#include "crescent/subtle_scroll_policy.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_provider.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/layer_animator.h"
#include "ui/compositor/scoped_layer_animation_settings.h"
#include "ui/events/event.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/native_theme/overlay_scrollbar_constants.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/scrollbar/base_scroll_bar_thumb.h"
#include "ui/views/controls/scrollbar/scroll_bar.h"
#include "ui/views/layout/fill_layout.h"

namespace crescent {
namespace {

class SubtleScrollBar;

// The thumb: a thin rounded bar in the panel's ink, drawn at the edge of the wider area the pointer can grab.
class SubtleThumb : public views::BaseScrollBarThumb {
  METADATA_HEADER(SubtleThumb, views::BaseScrollBarThumb)

 public:
  SubtleThumb(views::ScrollBar* bar, ui::ColorVariant ink) : views::BaseScrollBarThumb(bar), ink_(std::move(ink)) {}
  SubtleThumb(const SubtleThumb&) = delete;
  SubtleThumb& operator=(const SubtleThumb&) = delete;
  ~SubtleThumb() override = default;

  // The bar's layer is the one that fades; this only tells it when the thumb moved or the pointer came.
  void SetListener(base::RepeatingClosure moved, base::RepeatingClosure hovered, base::RepeatingClosure left) {
    moved_ = std::move(moved);
    hovered_ = std::move(hovered);
    left_ = std::move(left);
  }

  SubtleThumbState ThumbState() const {
    switch (GetState()) {
      case views::Button::STATE_PRESSED: return SubtleThumbState::kPressed;
      case views::Button::STATE_HOVERED: return SubtleThumbState::kHovered;
      default: return SubtleThumbState::kIdle;
    }
  }

  // BaseScrollBarThumb:
  gfx::Size CalculatePreferredSize(const views::SizeBounds&) const override {
    return IsHorizontal() ? gfx::Size(kSubtleThumbMinLength, kSubtleScrollThickness)
                          : gfx::Size(kSubtleScrollThickness, kSubtleThumbMinLength);
  }

 protected:
  void OnPaint(gfx::Canvas* canvas) override {
    const SubtleThumbState state = ThumbState();
    const ui::ColorProvider* provider = GetColorProvider();
    if (!provider) return;
    cc::PaintFlags flags;
    flags.setStyle(cc::PaintFlags::kFill_Style);
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(ink_.ResolveToSkColor(provider), SubtleThumbAlpha(state)));
    const int width = SubtleThumbWidth(state);
    gfx::RectF bounds(GetLocalBounds());
    if (IsHorizontal()) {
      bounds.set_y(bounds.bottom() - kSubtleThumbEdgeGap - width);
      bounds.set_height(width);
    } else {
      bounds.set_x(bounds.right() - kSubtleThumbEdgeGap - width);
      bounds.set_width(width);
    }
    canvas->DrawRoundRect(bounds, width / 2.0f, flags);
  }
  void OnBoundsChanged(const gfx::Rect&) override {
    if (moved_) moved_.Run();
  }
  void OnStateChanged() override {
    SchedulePaint();
    if (ThumbState() == SubtleThumbState::kIdle) {
      if (left_) left_.Run();
    } else if (hovered_) {
      hovered_.Run();
    }
  }

 private:
  ui::ColorVariant ink_;
  base::RepeatingClosure moved_, hovered_, left_;
};
BEGIN_METADATA(SubtleThumb)
END_METADATA

// The bar: no track and nothing drawn but the thumb, over the content (it takes no room), faded in while the
// panel scrolls or the pointer is on it and out a moment later.
class SubtleScrollBar : public views::ScrollBar {
  METADATA_HEADER(SubtleScrollBar, views::ScrollBar)

 public:
  // `keep_shown`: the bar stays in view for as long as the view shows it (it is only
  // shown while the content overflows), over a faint thin track.
  SubtleScrollBar(Orientation orientation, ui::ColorVariant ink, bool keep_shown = false)
      : views::ScrollBar(orientation), keep_shown_(keep_shown), track_ink_(ink) {
    SetNotifyEnterExitOnChild(true);
    SetPaintToLayer();
    layer()->SetMasksToBounds(true);
    layer()->SetFillsBoundsOpaquely(false);
    layer()->SetOpacity(keep_shown ? 1.0f : 0.0f);
    // The thumb fills the bar across; ScrollBar::Update sets its length and place along it.
    SetLayoutManager(std::make_unique<views::FillLayout>());
    auto* thumb = new SubtleThumb(this, std::move(ink));
    thumb->SetFlipCanvasOnPaintForRTLUI(true);
    thumb->SetListener(
        base::BindRepeating(&SubtleScrollBar::Moved, base::Unretained(this)),
        base::BindRepeating(&SubtleScrollBar::Show, base::Unretained(this)),
        base::BindRepeating(&SubtleScrollBar::StartHideCountdown, base::Unretained(this)));
    SetThumb(thumb);
  }
  SubtleScrollBar(const SubtleScrollBar&) = delete;
  SubtleScrollBar& operator=(const SubtleScrollBar&) = delete;
  ~SubtleScrollBar() override = default;

  // views::ScrollBar:
  bool OverlapsContent() const override { return true; }
  gfx::Rect GetTrackBounds() const override { return GetLocalBounds(); }
  int GetThickness() const override { return kSubtleScrollThickness; }
  void OnPaint(gfx::Canvas* canvas) override {
    if (!keep_shown_) return;
    const ui::ColorProvider* provider = GetColorProvider();
    if (!provider) return;
    // A faint thin track under the thumb, so the bar reads as a bar.
    cc::PaintFlags flags;
    flags.setStyle(cc::PaintFlags::kFill_Style);
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(track_ink_.ResolveToSkColor(provider), 24));
    gfx::RectF bounds(GetLocalBounds());
    const bool horizontal = GetOrientation() == Orientation::kHorizontal;
    const int width = 3;
    if (horizontal) {
      bounds.set_y(bounds.bottom() - kSubtleThumbEdgeGap - width);
      bounds.set_height(width);
    } else {
      bounds.set_x(bounds.right() - kSubtleThumbEdgeGap - width);
      bounds.set_width(width);
    }
    canvas->DrawRoundRect(bounds, width / 2.0f, flags);
  }
  void OnMouseEntered(const ui::MouseEvent&) override { Show(); }
  void OnMouseExited(const ui::MouseEvent&) override { StartHideCountdown(); }
  // A trackpad or wheel scroll that doesn't move the thumb (already at the end) still shows where it is.
  void ObserveScrollEvent(const ui::ScrollEvent& event) override {
    views::ScrollBar::ObserveScrollEvent(event);
    if (event.type() == ui::EventType::kScroll) Moved();
  }

 private:
  void Moved() {
    if (keep_shown_) return;  // never fades: nothing to count down
    Show();
    StartHideCountdown();
  }
  void Show() {
    if (keep_shown_) return;  // always in view: pointer entry or a thumb hover changes nothing
    hide_timer_.Stop();
    layer()->SetOpacity(1.0f);
  }
  void Hide() {
    if (keep_shown_) return;
    ui::ScopedLayerAnimationSettings settings(layer()->GetAnimator());
    settings.SetTransitionDuration(ui::GetOverlayScrollbarFadeDuration());
    layer()->SetOpacity(0.0f);
  }
  void StartHideCountdown() {
    if (keep_shown_) return;
    // Stays while the pointer is on it or the thumb is held.
    if (IsMouseHovered()) return;
    hide_timer_.Start(FROM_HERE, ui::GetOverlayScrollbarFadeDelay(),
                      base::BindOnce(&SubtleScrollBar::Hide, base::Unretained(this)));
  }

  base::OneShotTimer hide_timer_;
  const bool keep_shown_;
  ui::ColorVariant track_ink_;
};
BEGIN_METADATA(SubtleScrollBar)
END_METADATA

}  // namespace

void UseSubtleScrollBars(views::ScrollView* scroll, ui::ColorVariant ink) {
  scroll->SetHorizontalScrollBar(
      std::make_unique<SubtleScrollBar>(views::ScrollBar::Orientation::kHorizontal, ink));
  scroll->SetVerticalScrollBar(
      std::make_unique<SubtleScrollBar>(views::ScrollBar::Orientation::kVertical, std::move(ink)));
}

void UseShownHorizontalScrollBar(views::ScrollView* scroll, ui::ColorVariant ink) {
  scroll->SetHorizontalScrollBar(
      std::make_unique<SubtleScrollBar>(views::ScrollBar::Orientation::kHorizontal, std::move(ink), /*keep_shown=*/true));
}

std::unique_ptr<views::ScrollView> MakeSubtleScrollView(ui::ColorVariant ink) {
  auto scroll = std::make_unique<views::ScrollView>();
  UseSubtleScrollBars(scroll.get(), std::move(ink));
  return scroll;
}

// The sidebar's one tab-list scroller (crescent/sidebar_list_scroll.h).
SidebarListScroll::SidebarListScroll() : views::ScrollView(views::ScrollView::ScrollWithLayers::kEnabled) {}
SidebarListScroll::~SidebarListScroll() = default;

void SidebarListScroll::Layout(PassKey) {
  LayoutSuperclass<views::ScrollView>(this);
  laid_out_.Notify();
}

base::CallbackListSubscription SidebarListScroll::AddLaidOutCallback(base::RepeatingClosure laid_out) {
  return laid_out_.Add(std::move(laid_out));
}

BEGIN_METADATA(SidebarListScroll)
END_METADATA

// What it scrolls.
SidebarListBox::SidebarListBox() = default;
SidebarListBox::~SidebarListBox() = default;

gfx::Size SidebarListBox::CalculatePreferredSize(const views::SizeBounds& available_size) const {
  gfx::Size size;
  for (const views::View* child : children()) {
    if (!child->GetVisible()) continue;
    const gfx::Size wanted = child->GetPreferredSize(views::SizeBounds(available_size.width(), views::SizeBound()));
    size.set_width(std::max(size.width(), wanted.width()));
    size.set_height(size.height() + wanted.height());
  }
  return size;
}

void SidebarListBox::Layout(PassKey) {
  int top = 0;
  for (views::View* child : children()) {
    if (!child->GetVisible()) continue;
    const int height = child->GetPreferredSize(views::SizeBounds(width(), views::SizeBound())).height();
    child->SetBoundsRect(gfx::Rect(0, top, width(), height));
    top += height;
  }
}

void SidebarListBox::ScrollRectToVisible(const gfx::Rect& rect) {
  if (sticky_header_.IsEmpty()) {
    views::View::ScrollRectToVisible(rect);
    return;
  }
  // The header is in view wherever the list is scrolled.
  if (rect.y() >= sticky_header_.y() && rect.bottom() <= sticky_header_.bottom()) return;
  gfx::Rect wanted = rect;
  wanted.Inset(gfx::Insets::TLBR(-sticky_header_.height(), 0, 0, 0));
  views::View::ScrollRectToVisible(wanted);
}

BEGIN_METADATA(SidebarListBox)
END_METADATA

SidebarListScrollWatch::SidebarListScrollWatch(base::RepeatingClosure scrolled) : scrolled_(std::move(scrolled)) {}
SidebarListScrollWatch::~SidebarListScrollWatch() = default;
void SidebarListScrollWatch::OnMouseEvent(ui::MouseEvent* event) {
  if (event->type() == ui::EventType::kMousewheel) scrolled_.Run();
}
void SidebarListScrollWatch::OnScrollEvent(ui::ScrollEvent* event) {
  scrolled_.Run();
}
void SidebarListScrollWatch::OnGestureEvent(ui::GestureEvent* event) {
  if (event->type() == ui::EventType::kGestureScrollUpdate) scrolled_.Run();
}

}  // namespace crescent
