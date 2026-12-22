// Copyright 2026 Crescent Authors. MIT License.
// Drags of the sidebar's rows with the real mouse, in Chromium's interactive_ui_tests (--gtest_filter=SidebarDragTest.*). The test moves the pointer and shows windows, so nothing else can use the screen
// meanwhile. The rules themselves are in the smokes (sidebar_policy_smoke); this is for what only a window shows: that a row's drag moves the row and not the window, and where a drop puts it.
#include <string_view>

#include "base/functional/bind.h"
#include "base/test/bind.h"
#include "base/test/run_until.h"
#include "base/test/scoped_feature_list.h"
#include "build/build_config.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_element_identifiers.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/exclusive_access/exclusive_access_manager.h"
#include "chrome/browser/ui/exclusive_access/fullscreen_controller.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/toasts/api/toast_id.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "chrome/browser/ui/views/frame/base_tab_strip_region_view.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/tabs/common/root_tab_collection_node.h"
#include "chrome/browser/ui/views/tabs/dragging/tab_drag_controller.h"
#include "chrome/browser/ui/views/test/vertical_tabs_interactive_test_mixin.h"
#include "chrome/test/base/interactive_test_utils.h"
#include "chrome/test/interaction/interactive_browser_test.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "content/public/test/browser_test.h"
#include "ui/base/test/ui_controls.h"
#include "ui/display/screen.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/animation_test_api.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/interaction/interactive_views_test.h"
#include "ui/views/interaction/mouse/interaction_test_util_mouse.h"
#include "ui/views/test/views_test_utils.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

#if defined(USE_AURA)
#include "ui/aura/env.h"
#endif

namespace crescent {
namespace {

DEFINE_LOCAL_STATE_IDENTIFIER_VALUE(ui::test::PollingStateObserver<bool>, kDragging);
DEFINE_LOCAL_STATE_IDENTIFIER_VALUE(ui::test::PollingStateObserver<bool>, kDropped);

class SidebarDragTest : public VerticalTabsInteractiveTestMixin<InteractiveBrowserTest> {
 public:
  void SetUp() override {
#if defined(USE_AURA)
    aura::Env::set_initial_throttle_input_on_resize_for_testing(false);
#endif
    VerticalTabsInteractiveTestMixin<InteractiveBrowserTest>::SetUp();
  }

 protected:
  BrowserView& browser_view() { return *BrowserView::GetBrowserViewForBrowser(browser()); }
  TabStripModel* model() { return browser()->GetTabStripModel(); }
  gfx::Rect window_bounds() { return browser_view().GetWidget()->GetWindowBoundsInScreen(); }

  void AddTab(std::string_view url) {
    chrome::AddTabAt(browser(), GURL(url), -1, /*foreground=*/false);
    views::test::RunScheduledLayout(&browser_view());
  }

  gfx::Rect RowBounds(int index) {
    views::test::RunScheduledLayout(&browser_view());
    auto* region = static_cast<BaseTabStripRegionView*>(browser_view().tab_strip_view());
    return region->root_node_for_testing()->GetNodeForHandle(model()->GetTabAtIndex(index)->GetHandle())->view()->GetBoundsInScreen();
  }

  static views::View* FindByName(views::View* view, std::u16string_view name) {
    if (view->GetVisible() && !view->bounds().IsEmpty() && view->GetViewAccessibility().GetCachedName() == name) return view;
    for (views::View* child : view->children())
      if (child->GetVisible())
        if (views::View* found = FindByName(child, name)) return found;
    return nullptr;
  }
  gfx::Rect BoundsOf(std::u16string_view name) {
    views::test::RunScheduledLayout(&browser_view());
    views::View* view = FindByName(&browser_view(), name);
    EXPECT_TRUE(view) << "Not on screen: " << name;
    return view ? view->GetBoundsInScreen() : gfx::Rect();
  }

  base::OnceCallback<gfx::Point()> Center(std::u16string_view name) {
    return base::BindLambdaForTesting([this, name] { return BoundsOf(name).CenterPoint(); });
  }

  // The pointer to `point`, worked out when the step runs.
  auto MoveTo(base::OnceCallback<gfx::Point()> point) {
    return Steps(MoveMouseTo(kBrowserViewElementId, base::BindOnce([](base::OnceCallback<gfx::Point()> to, ui::TrackedElement*) { return std::move(to).Run(); }, std::move(point)))
                     .SetMustRemainVisible(false),
                 Do([this] { views::test::RunScheduledLayout(&browser_view()); }));
  }
  auto PressRow(int index) {
    return Steps(MoveTo(base::BindLambdaForTesting([this, index] { return RowBounds(index).CenterPoint(); })), ClickMouse(ui_controls::LEFT, /*release=*/false),
                 Do([this, index] { pressed_ = RowBounds(index).CenterPoint(), before_ = window_bounds(); }));
  }
  auto MoveBy(gfx::Vector2d offset) {
    return MoveTo(base::BindLambdaForTesting([this, offset] { return pressed_ + offset; }));
  }
  auto WaitForDrag(bool active) {
    return Steps(PollState(kDragging, [] { return TabDragController::IsActive(); }), WaitForState(kDragging, active), StopObservingState(kDragging));
  }
  // Release, and wait for what the drop should have done (the drop is applied after the drag has ended).
  auto DropAndWaitFor(base::RepeatingCallback<bool()> done) {
    return Steps(ReleaseMouse(), WaitForDrag(false), PollState(kDropped, done), WaitForState(kDropped, true), StopObservingState(kDropped));
  }
  auto WindowHasNotMoved() {
    return Do([this] {
      EXPECT_EQ(window_bounds(), before_);
      EXPECT_EQ(GlobalBrowserCollection::GetInstance()->GetSize(), 1u);
    });
  }

  gfx::Point pressed_;
  gfx::Rect before_;
  gfx::AnimationTestApi::RenderModeResetter no_animation_ = gfx::AnimationTestApi::SetRichAnimationRenderMode(gfx::Animation::RichAnimationRenderMode::FORCE_DISABLED);
};

IN_PROC_BROWSER_TEST_F(SidebarDragTest, TheOnlyRowMovesInTheSidebarAndNotTheWindow) {
  ASSERT_EQ(model()->count(), 1);
  RunTestSequence(PressRow(0), MoveBy({6, 30}), MoveBy({12, 60}), WaitForDrag(true), WindowHasNotMoved(), MoveBy({0, 90}), WindowHasNotMoved(), ReleaseMouse(), WaitForDrag(false), WindowHasNotMoved());
  EXPECT_EQ(model()->count(), 1);
}

// Both with the window's only row and with more: Chromium moves the window itself when a drag holds all its tabs.
IN_PROC_BROWSER_TEST_F(SidebarDragTest, TheOnlyRowGoesToTheFavorites) {
  content::WebContents* const page = model()->GetWebContentsAt(0);
  RunTestSequence(PressRow(0), MoveBy({0, -14}), WaitForDrag(true), MoveTo(Center(u"Drag to add Favorites")), WindowHasNotMoved(), DropAndWaitFor(base::BindLambdaForTesting([page] { return IsFavorite(page); })), WindowHasNotMoved());
  EXPECT_TRUE(model()->GetTabAtIndex(0)->IsPinned());
}

IN_PROC_BROWSER_TEST_F(SidebarDragTest, ARowGoesToTheFavorites) {
  AddTab("data:text/html,<title>second</title>");
  AddTab("data:text/html,<title>third</title>");
  content::WebContents* const page = model()->GetWebContentsAt(2);
  RunTestSequence(PressRow(2), MoveBy({0, -14}), WaitForDrag(true), MoveTo(Center(u"Drag to add Favorites")), WindowHasNotMoved(), DropAndWaitFor(base::BindLambdaForTesting([page] { return IsFavorite(page); })), WindowHasNotMoved());
  EXPECT_EQ(model()->count(), 3);
}

// Dropped between the Space's title and Today, a row becomes a pin of the Space.
IN_PROC_BROWSER_TEST_F(SidebarDragTest, ARowGoesToThePins) {
  AddTab("data:text/html,<title>second</title>");
  content::WebContents* const page = model()->GetWebContentsAt(1);
  RunTestSequence(PressRow(1), MoveBy({0, -14}), WaitForDrag(true), MoveTo(base::BindLambdaForTesting([this] { return BoundsOf(u"New Tab").CenterPoint() - gfx::Vector2d(0, 40); })), WindowHasNotMoved(),
                  DropAndWaitFor(base::BindLambdaForTesting([this, page] { return model()->IsTabPinned(model()->GetIndexOfWebContents(page)); })), WindowHasNotMoved());
  EXPECT_FALSE(IsFavorite(page));
}

IN_PROC_BROWSER_TEST_F(SidebarDragTest, TodaysRowsChangePlaces) {
  AddTab("data:text/html,<title>second</title>");
  AddTab("data:text/html,<title>third</title>");
  content::WebContents* const page = model()->GetWebContentsAt(0);
  RunTestSequence(PressRow(0), MoveBy({0, 14}), WaitForDrag(true), MoveTo(base::BindLambdaForTesting([this] { return RowBounds(2).bottom_center() + gfx::Vector2d(0, 6); })), WindowHasNotMoved(),
                  DropAndWaitFor(base::BindLambdaForTesting([this, page] { return model()->GetIndexOfWebContents(page) == 2; })), WindowHasNotMoved());
}

IN_PROC_BROWSER_TEST_F(SidebarDragTest, ChosenRowsMoveTogether) {
  AddTab("data:text/html,<title>second</title>");
  AddTab("data:text/html,<title>third</title>");
  AddTab("data:text/html,<title>fourth</title>");
  content::WebContents* const first = model()->GetWebContentsAt(0);
  content::WebContents* const third = model()->GetWebContentsAt(2);
  content::WebContents* const fourth = model()->GetWebContentsAt(3);
  model()->ActivateTabAt(2);
  model()->SelectTabAt(3);
  ASSERT_TRUE(model()->IsTabSelected(2) && model()->IsTabSelected(3));
  RunTestSequence(PressRow(3), MoveBy({0, -14}), WaitForDrag(true), MoveTo(base::BindLambdaForTesting([this, first] { return RowBounds(model()->GetIndexOfWebContents(first)).top_center() + gfx::Vector2d(0, 4); })),
                  WindowHasNotMoved(), DropAndWaitFor(base::BindLambdaForTesting([=, this] { return model()->GetIndexOfWebContents(third) == 0 && model()->GetIndexOfWebContents(fourth) == 1; })), WindowHasNotMoved());
}

// F11: the window stays full screen while its only row is dragged over the sidebar, and leaves it when the row leaves the sidebar, as a window's only tab does in Chromium.
IN_PROC_BROWSER_TEST_F(SidebarDragTest, TheOnlyRowMovesInFullScreen) {
  ui_test_utils::ToggleFullscreenModeAndWait(browser());
  ASSERT_FALSE(RowBounds(0).IsEmpty());
  RunTestSequence(PressRow(0), MoveBy({6, 30}), MoveBy({12, 60}), WaitForDrag(true), WindowHasNotMoved(), ReleaseMouse(), WaitForDrag(false), WindowHasNotMoved());
  EXPECT_TRUE(browser()->GetWindow()->IsFullscreen());

  // Out of the sidebar. The drag now moves the window, in a loop of its own.
  RunTestSequence(PressRow(0), MoveBy({6, 30}), WaitForDrag(true), MoveBy({500, 60}), PollState(kDropped, [this] { return !browser()->GetWindow()->IsFullscreen(); }), WaitForState(kDropped, true), StopObservingState(kDropped), ReleaseMouse(), WaitForDrag(false));
  EXPECT_EQ(GlobalBrowserCollection::GetInstance()->GetSize(), 1u);
}

#if BUILDFLAG(IS_WIN)
// On macOS the tool bar's own setting decides what full screen keeps.
IN_PROC_BROWSER_TEST_F(SidebarDragTest, ThePagesFullScreenInsideF11TakesTheBarsAndGivesThemBack) {
  auto* controller = ExclusiveAccessManager::From(browser())->fullscreen_controller();
  content::WebContents* const page = model()->GetWebContentsAt(0);
  const gfx::Size display = display::Screen::Get()->GetDisplayNearestWindow(browser()->GetWindow()->GetNativeWindow()).bounds().size();
  ui_test_utils::ToggleFullscreenModeAndWait(browser());
  EXPECT_TRUE(chrome::IsCommandEnabled(browser(), IDC_FOCUS_LOCATION));
  EXPECT_TRUE(base::test::RunUntil([&] { return window_bounds().size() == display && page->GetViewBounds().width() < display.width(); }));

  controller->EnterFullscreenModeForTab(page->GetPrimaryMainFrame(), {});
  EXPECT_TRUE(base::test::RunUntil([&] { return page->GetViewBounds().size() == display; }));
  EXPECT_FALSE(chrome::IsCommandEnabled(browser(), IDC_FOCUS_LOCATION));

  controller->ExitFullscreenModeForTab(page);
  EXPECT_TRUE(base::test::RunUntil([&] { return page->GetViewBounds().width() < display.width(); }));
  EXPECT_TRUE(browser()->GetWindow()->IsFullscreen());
  EXPECT_TRUE(chrome::IsCommandEnabled(browser(), IDC_FOCUS_LOCATION));
}

IN_PROC_BROWSER_TEST_F(SidebarDragTest, AToastInFullScreenIsOnTheDisplay) {
  ui_test_utils::ToggleFullscreenModeAndWait(browser());
  views::test::RunScheduledLayout(&browser_view());
  ToastController* const toasts = ToastController::From(browser());
  ASSERT_TRUE(toasts->MaybeShowToast(ToastParams(ToastId::kLinkCopied)));
  views::Widget* const toast = toasts->GetToastWidgetForTesting();
  ASSERT_TRUE(toast);
  EXPECT_TRUE(window_bounds().Contains(toast->GetWindowBoundsInScreen())) << toast->GetWindowBoundsInScreen().ToString();
}
#endif

}  // namespace
}  // namespace crescent
