// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/floating_sidebar.h"
#include "crescent/spaces_page_policy.h"

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/exclusive_access/exclusive_access_manager.h"
#include "chrome/browser/ui/exclusive_access/fullscreen_controller.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "base/i18n/rtl.h"
#include "crescent/download_indicator.h"
#include "crescent/floating_sidebar_policy.h"
#include "crescent/page_bar.h"
#include "crescent/tab_appearance.h"
#include "crescent/settings_features.h"
#include "crescent/sidebar_commands.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/events/event_observer.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/animation_delegate.h"
#include "ui/gfx/animation/slide_animation.h"
#include "ui/gfx/animation/tween.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/event_monitor.h"
#include "ui/views/view.h"
#include "ui/views/view_observer.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"

namespace crescent {
namespace internal {
// Whether the system is tracking a native menu or a window resize
// (floating_sidebar_mac.mm, input_state_win.cc). The window gets no pointer events meanwhile.
bool IsTrackingEvents();
#if !BUILDFLAG(IS_MAC) && !BUILDFLAG(IS_WIN)
bool IsTrackingEvents() { return false; }
#endif
}  // namespace internal

namespace {

class FloatingSidebarImpl : public FloatingSidebar,
                            public ui::EventObserver,
                            public views::ViewObserver,
                            public gfx::AnimationDelegate {
 public:
  FloatingSidebarImpl(BrowserView* browser_view, views::View* sidebar, FloatingSidebarHost* host)
      : browser_view_(browser_view), sidebar_(sidebar), host_(host) {
    animation_.SetTweenType(gfx::Tween::EASE_OUT);
    // The window's pointer events are watched once the sidebar is in it.
    sidebar_observation_.Observe(sidebar_);
    if (sidebar_->GetWidget()) OnViewAddedToWidget(sidebar_);
    if (Profile* profile = browser_view_->GetProfile()) {
      profile_prefs_ = profile->GetPrefs();
      prefs_.Init(profile_prefs_);
      prefs_.Add(kSidebarEdgeReveal, base::BindRepeating(&FloatingSidebarImpl::Update, base::Unretained(this)));
    }
  }
  ~FloatingSidebarImpl() override = default;

  // FloatingSidebar:
  double shown() const override { return animation_.GetCurrentValue(); }
  gfx::Rect Bounds(const gfx::Rect& page, int width) const override {
    metrics_.on_right = SidebarIsOnRight() && !base::i18n::IsRTL();
    // Below the page bars, which stay usable beside the card (crescent/page_bar.h).
    const gfx::Rect area = PageAreaBelowBars(browser_view_, page);
    return FloatingSidebarBounds(area, FloatingCardWidth(width, area.width()), shown(), metrics_);
  }
  int corner_radius() const override { return metrics_.radius; }

  void Update() override {
    // Docked: nothing to do (this runs on every pointer move in the window).
    if (shown() == 0 && !IsSidebarHidden(browser_view_)) {
      StopWatchingEdge();
      retreat_.Stop();
      return;
    }
    const FloatingSidebarInput in = Gather();
    switch (NextFloatingSidebarStep(in, metrics_)) {
      case FloatingSidebarStep::kNone:
        StopWatchingEdge();
        break;
      case FloatingSidebarStep::kWatchEdge:
        if (edge_rest_.Sample(in.pointer, base::TimeTicks::Now(), metrics_)) {
          Reveal();
        } else if (!edge_samples_.IsRunning()) {
          // A pointer resting on the edge sends no events; sample it.
          edge_samples_.Start(FROM_HERE, metrics_.sample_interval, this, &FloatingSidebarImpl::Update);
        }
        break;
      case FloatingSidebarStep::kStay:
        retreat_.Stop();
        break;
      case FloatingSidebarStep::kRetreatSoon:
        if (!retreat_.IsRunning())
          retreat_.Start(FROM_HERE, metrics_.retreat_delay, this, &FloatingSidebarImpl::RetreatIfAway);
        break;
      case FloatingSidebarStep::kRetreatNow:
        Retreat();
        break;
    }
  }

  void Reset() override {
    StopWatchingEdge();
    retreat_.Stop();
    if (animation_.GetCurrentValue() == 0 && !animation_.is_animating()) return;
    animation_.Reset(0);
    browser_view_->InvalidateLayout();
  }

  // ui::EventObserver: every pointer event in the window, the page's too.
  // (Views delivers pointer moves straight to the view under the pointer, so
  // a handler on the browser view would not see them.) Only watched: the page
  // keeps every click.
  void OnEvent(const ui::Event& event) override {
    switch (event.type()) {
      case ui::EventType::kMousePressed:
        if (Showing()) {
          const FloatingSidebarInput in = Gather();
          if (FloatingSidebarClickRetreats(true, in.pointer, in.card, in.window)) Retreat();
        }
        break;
      case ui::EventType::kMouseDragged:
        // A drag holds the card; it is looked at again on release.
        retreat_.Stop();
        StopWatchingEdge();
        break;
      case ui::EventType::kMouseMoved:
      case ui::EventType::kMouseEntered:
      case ui::EventType::kMouseExited:
      case ui::EventType::kMouseReleased:
        Update();
        break;
      default:
        break;
    }
  }

  // views::ViewObserver:
  void OnViewAddedToWidget(views::View*) override {
    views::Widget* widget = sidebar_->GetWidget();
    if (!widget || !widget->GetNativeWindow()) return;
    events_ = views::EventMonitor::CreateWindowMonitor(
        this, widget->GetNativeWindow(),
        {ui::EventType::kMouseMoved, ui::EventType::kMouseEntered, ui::EventType::kMouseExited,
         ui::EventType::kMousePressed, ui::EventType::kMouseDragged, ui::EventType::kMouseReleased});
  }
  void OnViewRemovedFromWidget(views::View*) override {
    events_.reset();
    Reset();
  }

  // gfx::AnimationDelegate:
  void AnimationProgressed(const gfx::Animation*) override { browser_view_->InvalidateLayout(); }
  void AnimationEnded(const gfx::Animation*) override { browser_view_->InvalidateLayout(); }
  void AnimationCanceled(const gfx::Animation*) override { browser_view_->InvalidateLayout(); }

 private:
  // Coming in or in place (not on the way out).
  bool Showing() const { return animation_.IsShowing(); }

  FloatingSidebarInput Gather() const {
    FloatingSidebarInput in;
    views::Widget* const widget = browser_view_->GetWidget();
    if (!widget || widget->IsClosed()) return in;
    in.hidden = IsSidebarHidden(browser_view_) && !InContentFullscreen();
    in.enabled = LocalFeatureEnabled(profile_prefs_, kSidebarEdgeReveal);
    in.window_active = widget->ShouldPaintAsActive();
    in.menu_open = views::MenuController::GetActiveInstance() != nullptr;
    in.address_popup = host_->IsAddressPopupOpen();
    in.shown = Showing();
    // On the right edge (Settings > Appearance): the strip and the card mirror.
    metrics_.on_right = SidebarIsOnRight() && !base::i18n::IsRTL();
    const gfx::Point cursor = display::Screen::Get()->GetCursorScreenPoint();
    in.pointer_in_window = browser_view_->GetBoundsInScreen().Contains(cursor);
    in.pointer = cursor;
    views::View::ConvertPointFromScreen(browser_view_, &in.pointer);
    // Layout bounds are logical; in right-to-left the leading edge is on the
    // right of the window.
    in.pointer.set_x(browser_view_->GetMirroredXInView(in.pointer.x()));
    if (MultiContentsView* page = browser_view_->multi_contents_view(); page && page->parent()) {
      in.page = PageAreaBelowBars(browser_view_,
                                  views::View::ConvertRectToTarget(page->parent(), browser_view_, page->bounds()));
    }
    in.window = browser_view_->GetLocalBounds();
    in.corner = ShownDownloadCorner(browser_view_);
    in.card = FloatingSidebarBounds(in.page, FloatingCardWidth(sidebar_->GetPreferredSize().width(), in.page.width()), 1.0, metrics_);
    in.held = in.shown && Held(cursor);
    return in;
  }

  // The card is in use even though the pointer may have left it.
  bool Held(const gfx::Point& cursor) const {
    if (host_->IsFloatingSidebarInUse() || internal::IsTrackingEvents()) return true;
    // A text field in it, such as a folder being renamed.
    if (views::FocusManager* focus = sidebar_->GetFocusManager()) {
      views::View* focused = focus->GetFocusedView();
      if (focused && sidebar_->Contains(focused) && views::IsViewClass<views::Textfield>(focused)) return true;
    }
    // A popup it opened (a folder's tabs, a Favorite's preview) under the
    // pointer. Popups are owned by the browser window.
    views::Widget* const widget = browser_view_->GetWidget();
    for (views::Widget* owned : views::Widget::GetAllOwnedWidgets(widget->GetNativeView())) {
      if (owned != widget && owned->IsVisible() && owned->GetWindowBoundsInScreen().Contains(cursor)) return true;
    }
    return false;
  }

  bool InContentFullscreen() const {
    auto* manager = ExclusiveAccessManager::From(browser_view_->browser());
    FullscreenController* controller = manager ? manager->fullscreen_controller() : nullptr;
    return controller &&
           (controller->IsWindowFullscreenForTabOrPending() || controller->IsExtensionFullscreenOrPending());
  }

  void StopWatchingEdge() {
    edge_rest_.Reset();
    edge_samples_.Stop();
  }

  void Reveal() {
    StopWatchingEdge();
    retreat_.Stop();
    animation_.SetSlideDuration(gfx::Animation::PrefersReducedMotion() ? base::TimeDelta() : metrics_.slide);
    animation_.Show();
    browser_view_->InvalidateLayout();
  }

  void Retreat() {
    StopWatchingEdge();
    retreat_.Stop();
    if (animation_.GetCurrentValue() == 0) return;
    animation_.SetSlideDuration(gfx::Animation::PrefersReducedMotion() ? base::TimeDelta() : metrics_.slide);
    animation_.Hide();
    browser_view_->InvalidateLayout();
  }

  // The delay is up: go unless the pointer came back or the card is in use.
  void RetreatIfAway() {
    const FloatingSidebarInput in = Gather();
    switch (NextFloatingSidebarStep(in, metrics_)) {
      case FloatingSidebarStep::kRetreatSoon:
      case FloatingSidebarStep::kRetreatNow:
        Retreat();
        break;
      case FloatingSidebarStep::kStay:
        // Held while the pointer is away (a native menu, a popup, a drag):
        // the window may get no events when that ends, so look again.
        if (in.held || in.menu_open)
          retreat_.Start(FROM_HERE, metrics_.retreat_delay, this, &FloatingSidebarImpl::RetreatIfAway);
        break;
      default:
        break;
    }
  }

  const raw_ptr<BrowserView> browser_view_;
  const raw_ptr<views::View> sidebar_;
  const raw_ptr<FloatingSidebarHost> host_;
  // `on_right` follows the setting each time the card is placed or asked about.
  mutable FloatingSidebarMetrics metrics_;
  gfx::SlideAnimation animation_{this};
  FloatingSidebarEdgeRest edge_rest_;
  base::RepeatingTimer edge_samples_;
  base::OneShotTimer retreat_;
  raw_ptr<PrefService> profile_prefs_ = nullptr;
  PrefChangeRegistrar prefs_;
  base::ScopedObservation<views::View, views::ViewObserver> sidebar_observation_{this};
  std::unique_ptr<views::EventMonitor> events_;
};

}  // namespace

std::unique_ptr<FloatingSidebar> FloatingSidebar::Create(BrowserView* browser_view, views::View* sidebar,
                                                         FloatingSidebarHost* host) {
  return std::make_unique<FloatingSidebarImpl>(browser_view, sidebar, host);
}

}  // namespace crescent
