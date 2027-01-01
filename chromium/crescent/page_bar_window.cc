// Copyright 2026 Crescent Authors. MIT License.
// The page bars in their window (crescent/page_bar.h): which windows have
// them, each bar's place (the leading one has the sidebar toggle, "Private"
// and the window buttons' room), the window buttons that hide with the
// sidebar and return at the corner, where bubbles and popups point, dragging
// the window by the bars and the margin above them, and keyboard focus.
// Compiled into //chrome/browser/ui/views/frame:browser_view.
#include "crescent/download_indicator.h"
#include "crescent/page_bar.h"
#include "crescent/page_bar_extensions.h"
#include "crescent/page_bar_view.h"

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/exclusive_access/exclusive_access_manager.h"
#include "chrome/browser/ui/exclusive_access/fullscreen_controller.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/toolbar/app_menu_model.h"
#include "chrome/browser/ui/toolbar/toolbar_action_view_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/contents_container_view.h"
#include "chrome/browser/ui/views/frame/contents_web_view.h"
#include "chrome/browser/ui/views/frame/horizontal_tab_strip_region_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "chrome/browser/ui/views/side_panel/side_panel.h"
#include "chrome/browser/ui/views/toolbar/app_menu.h"
#include "chrome/browser/ui/views/toolbar/toolbar_view.h"
#include "chrome/common/chrome_switches.h"
#include "content/public/browser/web_contents.h"
#include "crescent/keyboard_parity.h"
#include "crescent/url_display.h"
#include "crescent/prism_views.h"
#include "crescent/sidebar_commands.h"
#include "crescent/tab_strip_buttons.h"
#include "crescent/workspace_commands.h"
#include "ui/base/class_property.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/events/event_observer.h"
#include "ui/gfx/scrollbar_size.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/controls/menu/menu_item_view.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/controls/menu/submenu_view.h"
#include "ui/views/event_monitor.h"
#include "ui/views/view.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#if BUILDFLAG(IS_MAC)
#include "crescent/page_bar_mac.h"
#elif BUILDFLAG(IS_WIN)
#include "chrome/browser/ui/views/frame/browser_frame_view.h"
#include "chrome/browser/ui/views/frame/browser_widget.h"
#include "chrome/browser/ui/views/frame/layout/browser_view_layout_params.h"
#include "chrome/browser/webshare/win/share_operation.h"
#include "ui/gfx/geometry/size_conversions.h"
#endif

namespace crescent {
namespace {

BrowserView* AsBrowserView(const views::View* view) {
  return const_cast<BrowserView*>(views::AsViewClass<BrowserView>(view));
}
BrowserView* ViewOf(BrowserWindowInterface* browser) {
  return browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
}

PageBar* BarOf(ContentsContainerView* container) {
  return container ? views::AsViewClass<PageBar>(container->crescent_page_bar()) : nullptr;
}

// The bar in `view` coordinates: where it will be once its pane is laid out.
gfx::Rect BarRect(const BrowserView* view, ContentsContainerView* container) {
  gfx::Rect bar = container->GetContentsBounds();
  bar.set_height(kPageBarHeight);
  return views::View::ConvertRectToTarget(container, view, bar);
}

bool InContentFullscreen(BrowserWindowInterface* browser) {
  auto* manager = ExclusiveAccessManager::From(browser);
  FullscreenController* controller = manager ? manager->fullscreen_controller() : nullptr;
  return controller &&
         (controller->IsWindowFullscreenForTabOrPending() || controller->IsExtensionFullscreenOrPending());
}

// One window's page bar state: the window buttons while the sidebar is hidden,
// roles that follow the tab strip, and the app menu opened from a bar.
class PageBarWindow : public ui::EventObserver, public TabStripModelObserver {
 public:
  explicit PageBarWindow(BrowserView* view) : view_(view) {
    view_->browser()->GetTabStripModel()->AddObserver(this);
    if (views::Widget* widget = view_->GetWidget(); widget && widget->GetNativeWindow()) {
      events_ = views::EventMonitor::CreateWindowMonitor(
          this, widget->GetNativeWindow(),
          {ui::EventType::kMouseMoved, ui::EventType::kMouseEntered, ui::EventType::kMouseExited});
    }
  }
  ~PageBarWindow() override = default;

  bool monitoring() const { return events_ != nullptr; }

  // The window buttons follow the first bar: when its distance from the top
  // changes (a split with the page frame edge to edge), they are placed again.
  void FollowHeader() {
    const int header = PageBarWindowHeader(view_);
    if (header == header_) return;
    [[maybe_unused]] const bool placed = header_ != 0;
    header_ = header;
#if BUILDFLAG(IS_MAC)
    views::Widget* widget = view_->GetWidget();
    if (placed && widget && !widget->IsClosed() && widget->GetNativeWindow())
      LayoutWindowButtons(widget->GetNativeWindow());
#endif
  }

  // The room the window buttons can take in a side-by-side split, whether or not
  // they show now: at the leading end of the first pane's bar, or on Windows at
  // the trailing end of the last one's.
  int SplitPaneRoom() const {
    views::Widget* widget = view_->GetWidget();
    MultiContentsView* panes = view_->multi_contents_view();
    if (!widget || widget->IsFullscreen() || !panes) return 0;
    gfx::Rect buttons = Buttons();
    if (buttons.IsEmpty()) return 0;
    buttons = views::View::ConvertRectToTarget(widget->GetRootView(), view_.get(), buttons);
    // Where the first pane's bar goes: inside the split's margin and the pane's border.
    gfx::Rect bar = views::View::ConvertRectToTarget(panes, view_.get(), panes->GetLocalBounds());
    const int side = MultiContentsView::kSplitViewContentInset + kPageBarSplitPaneBorder;
    bar.Inset(gfx::Insets::TLBR(PageBarTop(ThemeContentInset(view_), true), side, 0, side));
    bar.set_height(kPageBarHeight);
    return PageBarWindowButtonsRoom(buttons, bar, buttons.CenterPoint().x() > view_->width() / 2);
  }

  // The window buttons' bounds in window coordinates while they show: empty
  // with the sidebar hidden (until the corner reveals them) and in full screen.
  gfx::Rect ShownButtons() const {
    views::Widget* widget = view_->GetWidget();
    if (!widget || widget->IsFullscreen()) return gfx::Rect();
    const gfx::Rect buttons = Buttons();
    return HideWanted() && !revealed_ ? gfx::Rect() : buttons;
  }

  void ApplyButtons() {
#if BUILDFLAG(IS_MAC)
    views::Widget* widget = view_->GetWidget();
    if (!widget || widget->IsClosed() || !widget->GetNativeWindow()) return;
    // The system manages them in full screen.
    if (widget->IsFullscreen()) {
      if (hidden_) SetWindowButtonsHidden(widget->GetNativeWindow(), false);
      hidden_ = false;
      return;
    }
    const bool hide = HideWanted() && !revealed_;
    if (hide || hidden_) SetWindowButtonsHidden(widget->GetNativeWindow(), hide);
    hidden_ = hide;
#endif
  }

  // ui::EventObserver: the pointer in the window, over the page too.
  void OnEvent(const ui::Event&) override {
    if (!HideWanted()) {
      revealed_ = false;
      hide_.Stop();
      return;
    }
    views::Widget* widget = view_->GetWidget();
    if (!widget) return;
    const gfx::Rect window = widget->GetWindowBoundsInScreen();
    const gfx::Point pointer =
        display::Screen::Get()->GetCursorScreenPoint() - window.OffsetFromOrigin();
    const gfx::Rect buttons = Buttons();
    const bool on_right = buttons.CenterPoint().x() > window.width() / 2;
    const int width = on_right ? window.width() - buttons.x() : buttons.right();
    const int header = PageBarWindowHeader(view_);
    if (!revealed_) {
      if (InWindowButtonsTrigger(pointer, window.width(), header, width, on_right)) SetRevealed(true);
    } else if (InWindowButtonsKeep(pointer, window.width(), header, width, on_right)) {
      hide_.Stop();
    } else if (!hide_.IsRunning()) {
      hide_.Start(FROM_HERE, base::Milliseconds(300),
                  base::BindOnce(&PageBarWindow::SetRevealed, base::Unretained(this), false));
    }
  }

  // TabStripModelObserver: panes, the active page and pins change the bars.
  void OnTabStripModelChanged(TabStripModel*, const TabStripModelChange&,
                              const TabStripSelectionChange&) override {
    Later();
  }
  void OnTabPinnedStateChanged(tabs::TabHandle) override { Later(); }
  void OnSplitTabChanged(const SplitTabChange&) override { Later(); }

  void ShowAppMenu(views::View* anchor, bool from_keyboard) {
    if (menu_ && menu_->IsShowing()) return;
    menu_.reset();
    ToolbarView* toolbar = view_->toolbar();
    menu_model_ = std::make_unique<AppMenuModel>(toolbar, view_->browser(), toolbar->app_menu_icon_controller(),
                                                 AlertMenuItem::kNone);
    menu_model_->Init();
    const int flags = from_keyboard ? views::MenuRunner::SHOULD_SHOW_MNEMONICS |
                                          views::MenuRunner::INVOKED_FROM_KEYBOARD
                                    : views::MenuRunner::NO_FLAGS;
    menu_ = std::make_unique<AppMenu>(view_->browser(), menu_model_.get(), flags, base::DoNothing());
    menu_->RunMenu(anchor->GetWidget(), anchor->GetBoundsInScreen(),
                   from_keyboard ? ui::mojom::MenuSourceType::kKeyboard : ui::mojom::MenuSourceType::kMouse);
    if (from_keyboard) SelectFirstMenuItem();
  }

 private:
  // Chromium selects a menu's first item for the keyboard on Windows only.
  static void SelectFirstMenuItem() {
    views::MenuController* controller = views::MenuController::GetActiveInstance();
    // With nothing selected yet, the selection is the menu's root.
    views::MenuItemView* root = controller ? controller->GetSelectedMenuItem() : nullptr;
    if (!root || root->GetParentMenuItem() || !root->HasSubmenu()) return;
    for (views::MenuItemView* item : root->GetSubmenu()->GetMenuItems()) {
      if (item->IsTraversableByKeyboard()) {
        controller->SelectItemAndOpenSubmenu(item);
        return;
      }
    }
  }

  gfx::Rect Buttons() const {
#if BUILDFLAG(IS_MAC)
    views::Widget* widget = view_->GetWidget();
    if (widget && widget->GetNativeWindow()) return WindowButtonsBounds(widget->GetNativeWindow());
#elif BUILDFLAG(IS_WIN)
    BrowserWidget* widget = view_->browser_widget();
    if (BrowserFrameView* frame = widget ? widget->GetFrameView() : nullptr) {
      const BrowserLayoutParams params = frame->GetBrowserLayoutParams();
      const gfx::Size size = gfx::ToCeiledSize(params.trailing_exclusion.content);
      const gfx::Rect area = params.visual_client_area;
      return views::View::ConvertRectToTarget(frame, widget->GetRootView(), frame->GetMirroredRect(gfx::Rect(area.right() - size.width(), area.y(), size.width(), size.height())));
    }
#endif
    return gfx::Rect();
  }
  // On Windows the buttons stay with the sidebar hidden: a window there always has its close button, and they are at the other end from the sidebar.
  bool HideWanted() const {
#if BUILDFLAG(IS_WIN)
    return false;
#else
    return UsesPageBars(view_) && IsSidebarHidden(view_);
#endif
  }
  void SetRevealed(bool revealed) {
    hide_.Stop();
    if (revealed_ == revealed) return;
    revealed_ = revealed;
    ApplyButtons();
    view_->InvalidateLayout();
  }
  // After the tab strip's other observers have moved their views.
  void Later() {
    if (posted_) return;
    posted_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&PageBarWindow::Refresh, weak_.GetWeakPtr()));
  }
  void Refresh() {
    posted_ = false;
    LayoutPageBars(view_);
    for (PageBar* bar : PageBarsOf(view_)) bar->Refresh();
  }

  const raw_ptr<BrowserView> view_;
  std::unique_ptr<views::EventMonitor> events_;
  base::OneShotTimer hide_;
  bool revealed_ = false;
  [[maybe_unused]] bool hidden_ = false;  // (only macOS hides its window buttons)
  bool posted_ = false;
  int header_ = 0;  // PageBarWindowHeader as the buttons were last placed.
  std::unique_ptr<AppMenuModel> menu_model_;
  std::unique_ptr<AppMenu> menu_;
  base::WeakPtrFactory<PageBarWindow> weak_{this};
};

}  // namespace
}  // namespace crescent

DEFINE_UI_CLASS_PROPERTY_TYPE(crescent::PageBarWindow*)

namespace crescent {
namespace {
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(PageBarWindow, kPageBarWindow)

PageBarWindow* WindowState(BrowserView* view) {
  if (!view || !view->GetWidget() || view->browser()->GetType() != BrowserWindowInterface::Type::TYPE_NORMAL)
    return nullptr;
  if (!view->GetProperty(kPageBarWindow)) view->SetProperty(kPageBarWindow, std::make_unique<PageBarWindow>(view));
  return view->GetProperty(kPageBarWindow);
}

}  // namespace

bool UsesPageBars(const views::View* browser_view) {
  BrowserView* view = AsBrowserView(browser_view);
  BrowserWindowInterface* browser = view ? view->browser() : nullptr;
  if (!browser) return false;
  const bool normal = browser->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL;
  return WindowUsesPageBars(normal, normal && InContentFullscreen(browser),
                            base::CommandLine::ForCurrentProcess()->HasSwitch(switches::kKioskMode));
}
bool UsesPageBars(BrowserWindowInterface* browser) { return UsesPageBars(ViewOf(browser)); }
bool PaneShowsPageBar(const views::View* browser_view, const views::View* pane) {
  return pane && pane->GetVisible() && UsesPageBars(browser_view);
}
bool PageBarsReplaceToolbar(const views::View* browser_view) {
  BrowserView* view = AsBrowserView(browser_view);
  BrowserWindowInterface* browser = view ? view->browser() : nullptr;
  return browser && WindowUsesPageBars(browser->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL,
                                       /*content_fullscreen=*/false,
                                       base::CommandLine::ForCurrentProcess()->HasSwitch(switches::kKioskMode));
}

std::vector<PageBar*> PageBarsOf(const BrowserView* browser_view) {
  std::vector<PageBar*> bars;
  BrowserView* view = const_cast<BrowserView*>(browser_view);
  MultiContentsView* panes = view ? view->multi_contents_view() : nullptr;
  if (!panes) return bars;
  for (const auto& container : panes->contents_container_views())
    if (PageBar* bar = BarOf(container)) bars.push_back(bar);
  return bars;
}

PageBar* ActivePageBarView(BrowserWindowInterface* browser) {
  BrowserView* view = ViewOf(browser);
  if (!view || !view->multi_contents_view()) return nullptr;
  return BarOf(view->GetActiveContentsContainerView());
}

void LayoutPageBars(BrowserView* view) {
  MultiContentsView* panes = view ? view->multi_contents_view() : nullptr;
  if (!panes) return;
  PageBarWindow* window = WindowState(view);
  if (!window) return;
  window->FollowHeader();
  window->ApplyButtons();
  // The download count in the hidden sidebar's corner (crescent/download_indicator.h).
  LayoutDownloadCorner(view);
  const bool bars = UsesPageBars(view);
  // Tabs on top: the tab strip ends with what the hidden toolbar held
  // (crescent/tab_strip_buttons.h), added once the window's commands exist.
  if (bars && !view->ShouldDrawVerticalTabStrip()) {
    auto* strip = views::AsViewClass<HorizontalTabStripRegionViewNew>(view->tab_strip_view());
    if (strip && !strip->crescent_end_buttons()) strip->SetCrescentEndButtons(CreateTabStripButtons(view->browser()));
    // The Snoozed entry, at the end of the tabs (crescent/snoozed_tab_policy.h): there while something sleeps.
    // None is made for a window that may not have it (a private window: nothing is built, observed or looked into there).
    if (strip && !strip->crescent_snoozed_entry()) {
      if (auto entry = CreateSnoozedTabEntry(view->browser())) strip->SetCrescentSnoozedEntry(std::move(entry));
    }
  }
  // The window buttons while they show, in the browser view's coordinates.
  gfx::Rect buttons = window->ShownButtons();
  if (!buttons.IsEmpty()) buttons = views::View::ConvertRectToTarget(view->GetWidget()->GetRootView(), view, buttons);
  const bool buttons_on_right = !buttons.IsEmpty() && buttons.CenterPoint().x() > view->width() / 2;

  std::vector<ContentsContainerView*> shown;
  for (const auto& container : panes->contents_container_views()) {
    PageBar* bar = BarOf(container);
    if (!bar) continue;
    const bool visible = PaneShowsPageBar(view, container);
    if (bar->GetVisible() != visible) {
      bar->SetVisible(visible);
      container->InvalidateLayout();
    }
    if (visible) shown.push_back(container);
  }
  if (shown.empty()) return;
  // The leading bar is the first from the top, then from the leading edge.
  ContentsContainerView* leading = shown.front();
  for (ContentsContainerView* container : shown) {
    if (std::pair(container->y(), container->x()) < std::pair(leading->y(), leading->x())) leading = container;
  }
  Profile* profile = view->GetProfile();
  const bool private_window = profile->IsIncognitoProfile() || profile->IsGuestSession();
  ContentsContainerView* active = view->GetActiveContentsContainerView();
  for (size_t i = 0; i < shown.size(); ++i) {
    ContentsContainerView* container = shown[i];
    PageBar* bar = BarOf(container);
    PageBarRole role;
    role.view = static_cast<int>(i) + 1;
    role.views = static_cast<int>(shown.size());
    role.active = container == active;
    role.toggle = container == leading && IsSidebarHidden(view);
    role.private_label = container == leading && private_window;
    role.buttons_room = PageBarWindowButtonsRoom(buttons, BarRect(view, container), buttons_on_right);
    role.buttons_trailing = kPageBarButtonsAtEnd && role.buttons_room > 0;
    bar->SetRole(role);
  }
}

void RefreshPageBars(BrowserWindowInterface* browser) {
  for (PageBar* bar : PageBarsOf(ViewOf(browser))) {
    bar->UpdateColors();
    bar->Refresh();
  }
}

void PageBarNavigationStateChanged(BrowserWindowInterface* browser, content::WebContents* contents) {
  for (PageBar* bar : PageBarsOf(ViewOf(browser)))
    if (bar->page() == contents) bar->Refresh();
}

void UpdatePageBarContentSettings(BrowserWindowInterface* browser) {
  if (PageBar* bar = ActivePageBarView(browser)) bar->UpdateContentSettings();
}

void SetPageBarQuote(BrowserWindowInterface* browser, content::WebContents* page, bool visible) {
  for (PageBar* bar : PageBarsOf(ViewOf(browser))) bar->SetQuote(visible && page && bar->page() == page);
}

views::View* PageBarAnchor(BrowserWindowInterface* browser, content::WebContents* page) {
  BrowserView* view = ViewOf(browser);
  if (!view || !UsesPageBars(view)) return nullptr;
  PageBar* anchor = nullptr;
  if (page) {
    for (PageBar* bar : PageBarsOf(view))
      if (bar->page() == page && bar->IsDrawn()) anchor = bar;
  }
  if (!anchor) anchor = ActivePageBarView(browser);
  return anchor && anchor->IsDrawn() ? anchor->site_button() : nullptr;
}

views::View* PageBarActionAnchor(BrowserWindowInterface* browser, std::optional<int> action_id) {
  views::View* site = PageBarAnchor(browser);
  if (!site || !action_id) return site;
  PageBar* bar = ActivePageBarView(browser);
  views::View* icon = bar ? bar->PageActionIcon(*action_id) : nullptr;
  return icon ? icon : site;
}

namespace {
// The extension's icon in the active bar, laid out (one installed or shown just now included).
ToolbarActionView* ShownExtensionIcon(BrowserWindowInterface* browser, const std::string& id) {
  PageBar* bar = ActivePageBarView(browser);
  if (!bar || !bar->IsDrawn() || !bar->extensions()) return nullptr;
  bar->GetWidget()->LayoutRootViewIfNecessary();
  return bar->extensions()->ShownIcon(id);
}
}  // namespace

views::View* PageBarExtensionAnchor(BrowserWindowInterface* browser, const std::string& extension_id) {
  views::View* site = PageBarAnchor(browser);
  if (!site) return nullptr;
  views::View* icon = ShownExtensionIcon(browser, extension_id);
  return icon ? icon : site;
}

void PageBarExtensionPopup(BrowserWindowInterface* browser, const std::string& extension_id, bool open, bool by_user) {
  // Closed: in whichever bar it was opened.
  for (PageBar* bar : PageBarsOf(ViewOf(browser)))
    if (bar->extensions()) bar->extensions()->PopupChanged(extension_id, open, by_user);
}

bool ShowExtensionMenuAtPageBar(BrowserWindowInterface* browser, ToolbarActionViewModel* action) {
  PageBar* bar = ActivePageBarView(browser);
  if (!bar || !bar->IsDrawn() || !action) return false;
  if (ToolbarActionView* icon = ShownExtensionIcon(browser, action->GetId())) {
    icon->ShowContextMenuAsFallback();
    return true;
  }
  auto* model = action->GetContextMenu(extensions::ExtensionContextMenuModel::ContextMenuSource::kToolbarAction);
  if (!model) return false;
  bar->ShowMenuAtSite(model);
  return true;
}

bool FocusPageBar(BrowserView* view) {
  if (!view || !UsesPageBars(view)) return false;
  PageBar* bar = ActivePageBarView(view->browser());
  return bar && bar->IsDrawn() && bar->SetPaneFocusAndFocusDefault();
}

std::optional<gfx::Rect> PageBarFindBounds(BrowserView* view) {
  if (!view || !UsesPageBars(view) || !view->multi_contents_view()) return std::nullopt;
  ContentsContainerView* active = view->GetActiveContentsContainerView();
  PageBar* bar = BarOf(active);
  if (!bar || !bar->IsDrawn()) return std::nullopt;
  views::View* page = active->contents_view();
  gfx::Rect bounds = page->ConvertRectToWidget(page->GetLocalBounds());
  bounds.Inset(gfx::Insets::TLBR(0, 0, 0, gfx::scrollbar_size()));
  return bounds;
}

std::optional<int> PageBarBottom(ContentsContainerView* container) {
  PageBar* bar = BarOf(container);
  if (!bar || !bar->GetVisible() || !bar->GetWidget()) return std::nullopt;
  return bar->ConvertRectToWidget(bar->GetLocalBounds()).bottom();
}

int PageBarWindowHeader(const views::View* browser_view) {
  BrowserView* view = AsBrowserView(browser_view);
  MultiContentsView* panes = view ? view->multi_contents_view() : nullptr;
  return PageBarHeaderHeight(PageBarTop(ThemeContentInset(browser_view), panes && panes->IsInSplitView()));
}

int PageBarSplitMargin(const views::View* browser_view) {
  return PageBarSplitTopMargin(ThemeContentInset(browser_view));
}

std::optional<int> PageBarTitleHeight(const BrowserView* view) {
  if (!view || !UsesPageBars(view) || !view->ShouldDrawVerticalTabStrip()) return std::nullopt;
  return PageBarWindowHeader(view);
}

bool IsPageBarDragPoint(BrowserView* view, const gfx::Point& point) {
  if (!view || !UsesPageBars(view) || !view->GetWidget() || view->GetWidget()->IsFullscreen()) return false;
  // Above a side panel that starts below the window buttons (kPageBarButtonsAtEnd).
  if (const SidePanel* panel = view->side_panel(); kPageBarButtonsAtEnd && panel && panel->IsDrawn()) {
    const gfx::Rect shown = panel->GetMirroredBounds();
    if (point.y() >= 0 && point.y() < shown.y() && point.x() >= shown.x() && point.x() < shown.right()) {
      const views::View* under = view->GetEventHandlerForPoint(point);  // (not a bookmark or an infobar there)
      if (under == view || (under && std::string_view(under->GetClassName()) == "MainBackgroundRegionView")) return true;
    }
  }
  MultiContentsView* panes = view->multi_contents_view();
  if (!panes || !panes->IsDrawn()) return false;
  gfx::Point in_panes = point;
  views::View::ConvertPointToTarget(view, panes, &in_panes);
  if (!panes->HitTestPoint(in_panes)) return false;
  int top = panes->height();
  for (PageBar* bar : PageBarsOf(view)) {
    if (!bar->IsDrawn()) continue;
    gfx::Point in_bar = in_panes;
    views::View::ConvertPointToTarget(panes, bar, &in_bar);
    if (bar->HitTestPoint(in_bar)) return bar->IsDragPoint(in_bar);
    top = std::min(top, views::View::ConvertPointToTarget(bar, panes, gfx::Point()).y());
  }
  // The margin above the bars, except a split's divider.
  if (in_panes.y() >= top) return false;
  for (views::View* under = panes->GetEventHandlerForPoint(in_panes); under && under != panes;
       under = under->parent()) {
    if (std::string_view(under->GetClassName()).find("Resize") != std::string_view::npos) return false;
  }
  return true;
}

int PageBarPaneFloor(const BrowserView* view, int index) {
  if (!view || !UsesPageBars(view)) return 0;
  if (index != 0) {
    return std::max(kPageBarPaneFloor, PageBarFarPaneNeed(view));
  }
  return std::max(kPageBarFirstPaneFloor, PageBarLeadingPaneNeed(view));
}

int PageBarLeadingPaneNeed(const BrowserView* view) {
  if (!view || !UsesPageBars(view)) return 0;
  PageBarWindow* window = WindowState(const_cast<BrowserView*>(view));
  const int room = window ? window->SplitPaneRoom() : 0;
  if (kPageBarButtonsAtEnd) return PageBarFirstPaneNeed(room, false, false);
  Profile* profile = const_cast<BrowserView*>(view)->GetProfile();
  return PageBarFirstPaneNeed(room, IsSidebarHidden(view),
                              profile->IsIncognitoProfile() || profile->IsGuestSession());
}

int PageBarFarPaneNeed(const BrowserView* view) {
  if (!kPageBarButtonsAtEnd || !view || !UsesPageBars(view)) return 0;
  Profile* profile = const_cast<BrowserView*>(view)->GetProfile();
  return PageBarFirstPaneNeed(0, IsSidebarHidden(view), profile->IsIncognitoProfile() || profile->IsGuestSession());
}

int PageBarPaneEssential(const BrowserView* view) {
  return view && UsesPageBars(view) ? kPageBarPaneEssential : 0;
}

gfx::Rect PageAreaBelowBars(const BrowserView* view, const gfx::Rect& page_area) {
  if (!view || !UsesPageBars(view)) return page_area;
  int top = page_area.bottom(), bottom = page_area.y();
  for (PageBar* bar : PageBarsOf(view)) {
    if (!bar->GetVisible()) continue;
    const gfx::Rect bounds = views::View::ConvertRectToTarget(bar->parent(), view, bar->bounds());
    if (bounds.y() < top) {
      top = bounds.y();
      bottom = bounds.bottom();
    }
  }
  gfx::Rect below = page_area;
  if (bottom > page_area.y() && bottom < page_area.bottom())
    below.SetVerticalBounds(bottom, page_area.bottom());
  return below;
}

void SharePage(BrowserView* view, views::View* anchor) {
#if BUILDFLAG(IS_MAC)
  PageBar* bar = view ? ActivePageBarView(view->browser()) : nullptr;
  content::WebContents* page = bar ? bar->page() : nullptr;
  if (!page || !anchor || !anchor->GetWidget()) return;
  const GURL url = CopyableAddress(page);
  if (url.is_valid() && url.SchemeIsHTTPOrHTTPS())
    ShowSharePicker(view->GetWidget()->GetNativeWindow(), anchor->GetBoundsInScreen(), DisplaySpec(url));
#elif BUILDFLAG(IS_WIN)
  PageBar* bar = view ? ActivePageBarView(view->browser()) : nullptr;
  content::WebContents* page = bar ? bar->page() : nullptr;
  const GURL url = CopyableAddress(page);
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) return;
  // Windows' own share sheet, as a page's navigator.share() opens it. Windows shows one at a time; a new one ends the last.
  static base::NoDestructor<std::unique_ptr<webshare::ShareOperation>> sharing;
  *sharing = std::make_unique<webshare::ShareOperation>(base::UTF16ToUTF8(page->GetTitle()), std::string(), url, page);
  view->GetWidget()->Activate();  // Windows refuses to share for a window that is not in front; the panel this came from may still be.
  (*sharing)->Run({}, base::BindOnce([](blink::mojom::ShareError error) { LOG_IF(WARNING, error != blink::mojom::ShareError::OK) << "Crescent: the page was not shared: " << error; }));
#endif
}

void ShowAppMenuAt(BrowserView* view, views::View* anchor, bool from_keyboard) {
  if (PageBarWindow* window = WindowState(view); window && anchor) window->ShowAppMenu(anchor, from_keyboard);
}

}  // namespace crescent
