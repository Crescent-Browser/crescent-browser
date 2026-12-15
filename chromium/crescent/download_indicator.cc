// Copyright 2026 Crescent Authors. MIT License.
// The download indicator in its window (crescent/download_indicator_policy.h):
// the file that drops into the download button when a download starts, and the
// count in the corner while the sidebar is hidden.
#include "crescent/download_indicator.h"

#include <memory>
#include <optional>
#include <utility>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/location.h"
#include "base/memory/weak_ptr.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/download/bubble/download_bubble_ui_controller.h"
#include "chrome/browser/download/bubble/download_bubble_utils.h"
#include "chrome/browser/download/download_ui_model.h"
#include "chrome/browser/icon_manager.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/immersive/immersive_mode_controller.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/contents_container_view.h"
#include "chrome/browser/ui/views/frame/vertical_tab_strip_region_view.h"
#include "components/vector_icons/vector_icons.h"
#include "crescent/download_choices_chromium.h"
#include "crescent/download_count.h"
#include "crescent/download_indicator_policy.h"
#include "crescent/download_warning_views.h"
#include "crescent/page_bar.h"
#include "crescent/prism_views.h"
#include "crescent/sidebar_commands.h"
#include "crescent/tab_appearance.h"
#include "crescent/workspace_commands.h"
#include "ui/base/class_property.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/animation_delegate.h"
#include "ui/gfx/animation/linear_animation.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/image/image.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/gfx/scoped_canvas.h"
#include "ui/gfx/shadow_value.h"
#include "ui/gfx/skia_paint_util.h"
#include "ui/native_theme/native_theme.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/view.h"
#include "ui/views/view_tracker.h"
#include "ui/views/widget/widget.h"

namespace crescent {
namespace {

constexpr int kFlightShadow = 10;  // Room around the flying card for its shadow.

// The file on its way: a small card with the system's icon for its type,
// outlined in the badge's colour so it shows on a light page and a dark sidebar
// alike, over everything in the window, touched by nothing, gone when it lands.
class DownloadFlight : public views::View, public gfx::AnimationDelegate {
  METADATA_HEADER(DownloadFlight, views::View)
 public:
  DownloadFlight(const gfx::PointF& start, const gfx::PointF& end, const ThemeTokens& tokens, bool contrast)
      : start_(start), end_(end), card_(tokens.panel | 0xFF000000u), line_(DownloadBadge(tokens, contrast).fill),
        ink_(tokens.panel_text | 0xFF000000u), animation_(kDownloadFlightDuration,
                                                         gfx::LinearAnimation::kDefaultFrameRate, this) {
    SetCanProcessEventsWithinSubtree(false);
    GetViewAccessibility().SetIsIgnored(true);
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
  }

  void Fly(const base::FilePath& file) {
    IconManager* icons = g_browser_process->icon_manager();
    if (gfx::Image* icon = icons->LookupIconFromFilepath(file, IconLoader::NORMAL, 1.0f)) {
      icon_ = *icon;
    } else {
      icons->LoadIcon(file, IconLoader::NORMAL, 1.0f,
                      base::BindOnce(&DownloadFlight::SetIcon, weak_.GetWeakPtr()), &tasks_);
    }
    Place(0);
    animation_.Start();
  }

  // gfx::AnimationDelegate:
  void AnimationProgressed(const gfx::Animation* animation) override { Place(animation->GetCurrentValue()); }
  // The view holds the animation calling this, so it goes after the call.
  void AnimationEnded(const gfx::Animation*) override {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&DownloadFlight::Land, weak_.GetWeakPtr()));
  }

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override {
    gfx::RectF card(GetLocalBounds());
    card.Inset(kFlightShadow * scale_);
    const float radius = 10 * scale_;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(card_);
    flags.setLooper(gfx::CreateShadowDrawLooper(gfx::ShadowValue::MakeMdShadowValues(6)));
    canvas->DrawRoundRect(card, radius, flags);
    flags.setLooper(nullptr);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(2 * scale_);
    flags.setColor(line_);
    canvas->DrawRoundRect(card, radius, flags);
    const int side = static_cast<int>(32 * scale_ + 0.5f);
    const gfx::Point at(static_cast<int>(card.CenterPoint().x() - side / 2.f + 0.5f),
                        static_cast<int>(card.CenterPoint().y() - side / 2.f + 0.5f));
    if (!icon_.IsEmpty()) {
      const gfx::ImageSkia image = icon_.AsImageSkia();
      canvas->DrawImageInt(image, 0, 0, image.width(), image.height(), at.x(), at.y(), side, side, true);
    } else {
      gfx::ScopedCanvas scoped(canvas);
      canvas->Translate(at.OffsetFromOrigin());
      gfx::PaintVectorIcon(canvas, vector_icons::kDraftIcon, side, ink_);
    }
  }

 private:
  void Place(double t) {
    const DownloadFlightFrame frame = DownloadFlightAt(start_, end_, t);
    scale_ = frame.scale;
    const int side = static_cast<int>((kDownloadFlightSize + 2 * kFlightShadow) * frame.scale + 0.5f);
    const gfx::Rect painted(static_cast<int>(frame.center.x() - side / 2.f + 0.5f),
                            static_cast<int>(frame.center.y() - side / 2.f + 0.5f), side, side);
    // The path is where the card is painted; a right-to-left window mirrors
    // layout bounds.
    SetBoundsRect(parent() ? parent()->GetMirroredRect(painted) : painted);
    layer()->SetOpacity(frame.opacity);
    SchedulePaint();
  }
  void SetIcon(gfx::Image icon) {
    icon_ = std::move(icon);
    SchedulePaint();
  }
  void Land() {
    if (parent()) parent()->RemoveChildViewT(this);
  }

  const gfx::PointF start_, end_;
  const SkColor card_, line_, ink_;
  float scale_ = 1;
  gfx::Image icon_;
  gfx::LinearAnimation animation_;
  base::CancelableTaskTracker tasks_;
  base::WeakPtrFactory<DownloadFlight> weak_{this};
};
BEGIN_METADATA(DownloadFlight)
END_METADATA

// One window's download indicator.
struct DownloadWindow {
  std::optional<base::TimeTicks> last_flight;
  // For the corner, while the sidebar is hidden.
  std::unique_ptr<DownloadCount> count;
  views::ViewTracker corner;
};

}  // namespace
}  // namespace crescent

DEFINE_UI_CLASS_PROPERTY_TYPE(crescent::DownloadWindow*)

namespace crescent {
namespace {
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(DownloadWindow, kDownloadWindow)

DownloadWindow* WindowState(BrowserView* view) {
  if (!view->GetProperty(kDownloadWindow))
    view->SetProperty(kDownloadWindow, std::make_unique<DownloadWindow>());
  return view->GetProperty(kDownloadWindow);
}

// The corner the hidden sidebar's downloads go to, on the sidebar's side, in
// layout bounds (mirrored when painted in a right-to-left window).
gfx::Rect CornerBounds(const BrowserView* view) {
  return DownloadCornerBounds(view->GetLocalBounds(), SidebarIsOnRight() && !base::i18n::IsRTL());
}

DownloadCornerInput CornerState(BrowserView* view, const DownloadWindow& window) {
  auto* sidebar = view->crescent_sidebar();
  auto* floating = sidebar ? sidebar->crescent_floating() : nullptr;
  return {.sidebar_hidden = IsSidebarHidden(view),
          .card_shown = floating && floating->shown() > 0,
          .content_fullscreen = !UsesPageBars(view),
          .active = window.count ? window.count->count() : 0,
          .waiting = window.count ? window.count->waiting() : 0,
          .list_open = IsDownloadListOpen(window.corner.view())};
}

// Where `view`'s window can show `item` now.
DownloadListSurfaces SurfacesFor(BrowserView* view, download::DownloadItem* item) {
  views::Widget* widget = view->GetWidget();
  views::View* button = ShownDownloadButton(view);
  // In full screen with the toolbar hidden, so is the tab strip and its button.
  auto* immersive = ImmersiveModeController::From(view->browser());
  const bool strip_hidden = !view->ShouldDrawVerticalTabStrip() && immersive && immersive->IsEnabled() &&
                            !immersive->IsRevealed();
  return {.on_screen = widget && widget->IsVisible() && !widget->IsMinimized(),
          .button = button && !strip_hidden,
          .list_open = IsDownloadListOpen(button) || IsDownloadListOpen(ShownDownloadCornerButton(view)),
          .library = item && LibraryListsDownload(view, item),
          // Not asked of the corner itself, which may still be on its way up.
          .corner = IsSidebarHidden(view) && UsesPageBars(view)};
}

void CountChanged(BrowserView* view) {
  DownloadWindow* window = view->GetProperty(kDownloadWindow);
  if (!window || !view->GetWidget() || view->GetWidget()->IsClosed()) return;
  views::View* corner = window->corner.view();
  if (DownloadCornerNeedsLayout(CornerState(view, *window), corner && corner->GetVisible())) view->InvalidateLayout();
}

}  // namespace

void LayoutDownloadCorner(BrowserView* view) {
  // Only a normal window with its sidebar hidden has a corner, and counts for
  // one.
  if (!PageBarsReplaceToolbar(view) || !IsSidebarHidden(view)) {
    DownloadWindow* window = view->GetProperty(kDownloadWindow);
    if (!window) return;
    window->count.reset();
    if (views::View* corner = window->corner.view()) corner->SetVisible(false);
    return;
  }
  DownloadWindow* window = WindowState(view);
  if (!window->count) {
    window->count = std::make_unique<DownloadCount>(view->GetProfile(),
                                                    base::BindRepeating(&CountChanged, base::Unretained(view)));
  }
  const bool show = ShowsDownloadCorner(CornerState(view, *window));
  views::View* corner = window->corner.view();
  if (!corner) {
    if (!show) return;
    // Last of the window's views, so over the page.
    corner = view->AddChildView(CreateDownloadCornerButton(view->browser()));
    window->corner.SetView(corner);
  }
  if (corner->GetVisible() != show) corner->SetVisible(show);
  if (show) corner->SetBoundsRect(CornerBounds(view));
}

gfx::Rect ShownDownloadCorner(const BrowserView* view) {
  DownloadWindow* window = view ? view->GetProperty(kDownloadWindow) : nullptr;
  views::View* corner = window ? window->corner.view() : nullptr;
  return corner && corner->GetVisible() ? corner->bounds() : gfx::Rect();
}

bool DownloadCornerHit(const BrowserView* view, const gfx::Point& point) {
  const gfx::Rect corner = ShownDownloadCorner(view);
  return !corner.IsEmpty() && DownloadCornerContains(corner, view->width(), base::i18n::IsRTL(), point);
}

views::View* ShownDownloadCornerButton(BrowserView* view) {
  DownloadWindow* window = view ? view->GetProperty(kDownloadWindow) : nullptr;
  views::View* corner = window ? window->corner.view() : nullptr;
  return corner && corner->GetVisible() ? corner : nullptr;
}

bool ListStandsInFor(BrowserView* view, DownloadBubbleUIController* popup, bool partial) {
  if (!view || !popup) return false;
  for (const auto& model :
       PopupListing(popup->update_service(), GetWebAppIdForBrowser(view->browser()), partial)) {
    if (!ListStandsInForPopup(ReadPopupDownload(view->GetProfile(), model.get()),
                              SurfacesFor(view, model->GetDownloadItem())))
      return false;
  }
  return true;
}

bool KeepDownloadDetailsInList(BrowserWindowInterface* browser, DownloadBubbleUIController* popup) {
  BrowserView* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (!view || !PageBarsReplaceToolbar(view)) return false;
  if (!popup) return true;
  // Decided before the popup's list is read, which its limit of once in fifteen
  // seconds would use up.
  if (!ListStandsInFor(view, popup, /*partial=*/true)) return false;
  // What the popup would have listed (its limit included) counts as shown, as
  // when it opens, once the warning is in front of the person: the list that
  // draws it is open or the Library lists it. A Downloads button alone is not
  // that; the list starts the clock itself when it draws the row
  // (DownloadsView::NoteShownWarnings).
  for (const auto& model : popup->GetPartialView()) {
    download::DownloadItem* item = model->GetDownloadItem();
    if (item && ReadPopupDownload(view->GetProfile(), model.get()).listable &&
        WarningRowShown(SurfacesFor(view, item)))
      NoteDownloadWarningShownIn(browser, item);
  }
  return true;
}

bool AnnounceDownloadAlert(BrowserView* view, const std::u16string& alert) {
  if (!view || !PageBarsReplaceToolbar(view)) return false;
  view->GetViewAccessibility().AnnounceAlert(alert);
  return true;
}

bool ShowDownloadStarted(BrowserWindowInterface* browser, const base::FilePath& file) {
  BrowserView* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (!view || !PageBarsReplaceToolbar(view)) return false;
  views::Widget* widget = view->GetWidget();
  if (!widget || widget->IsClosed()) return true;
  DownloadWindow* window = WindowState(view);
  views::View* button = ShownDownloadButton(view);
  const base::TimeTicks now = base::TimeTicks::Now();
  const DownloadFlightTarget target = DownloadFlightTo(
      {.reduced_motion = gfx::Animation::PrefersReducedMotion() || !gfx::Animation::ShouldRenderRichAnimation(),
       .window_on_screen = widget->IsVisible() && !widget->IsMinimized(),
       .content_fullscreen = !UsesPageBars(view),
       .button_on_screen = button != nullptr,
       .vertical_tabs = view->ShouldDrawVerticalTabStrip(),
       .last_flight = window->last_flight,
       .now = now});
  if (target == DownloadFlightTarget::kNone) return true;
  // From the middle of the page in use, in the window as painted.
  ContentsContainerView* page = view->GetActiveContentsContainerView();
  if (!page || !page->parent()) return true;
  const gfx::Rect over = views::View::ConvertRectToTarget(page, view, page->GetLocalBounds());
  gfx::Point end = view->GetMirroredRect(CornerBounds(view)).CenterPoint();
  if (target == DownloadFlightTarget::kButton) {
    // Through the screen: in tabs-on-top full screen the button is in another
    // window.
    end = button->GetLocalBounds().CenterPoint();
    views::View::ConvertPointToScreen(button, &end);
    views::View::ConvertPointFromScreen(view, &end);
  }
  window->last_flight = now;
  const auto* native = ui::NativeTheme::GetInstanceForNativeUi();
  view->AddChildView(std::make_unique<DownloadFlight>(
          gfx::PointF(over.CenterPoint()), gfx::PointF(end), CurrentThemeTokens(view->GetProfile()),
          native && native->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore))
      ->Fly(file);  // Added first: it places itself in the window.
  return true;
}

}  // namespace crescent
