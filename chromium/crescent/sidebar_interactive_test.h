// Copyright 2026 Crescent Authors. MIT License.
// What the interactive tests of the main window share (interactive_ui_tests; they move the real pointer and press real keys, so nothing else can use the screen meanwhile).
#pragma once

#include <string_view>
#include <vector>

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
#include "ui/views/test/widget_test.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace crescent {
DEFINE_LOCAL_STATE_IDENTIFIER_VALUE(ui::test::PollingStateObserver<bool>, kDragging);
DEFINE_LOCAL_STATE_IDENTIFIER_VALUE(ui::test::PollingStateObserver<bool>, kDropped);
DEFINE_LOCAL_STATE_IDENTIFIER_VALUE(ui::test::PollingStateObserver<bool>, kReady);

class SidebarInteractiveTest : public VerticalTabsInteractiveTestMixin<InteractiveBrowserTest> {
 public:
  SidebarInteractiveTest();
  ~SidebarInteractiveTest() override;
  void SetUp() override;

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

  // A button of any window of the browser: a panel or a menu is a window of its own.
  static views::View* FindAnywhere(std::u16string_view name) {
    for (views::Widget* widget : views::test::WidgetTest::GetAllWidgets())
      if (widget->IsVisible() && widget->GetRootView())
        if (views::View* found = FindByName(widget->GetRootView(), name)) return found;
    return nullptr;
  }

  gfx::Rect PageBounds() { return model()->GetActiveWebContents()->GetViewBounds(); }
  // The place a drop beside the page would make a split view of.
  bool SplitTargetShows() {
    std::vector<views::View*> views{&browser_view()};
    while (!views.empty()) {
      views::View* const view = views.back();
      views.pop_back();
      if (!view->GetVisible()) continue;
      if (view->GetClassName() == "MultiContentsDropTargetView" && !view->bounds().IsEmpty()) return true;
      for (views::View* child : view->children()) views.push_back(child);
    }
    return false;
  }

  base::OnceCallback<gfx::Point()> Center(std::u16string_view name) {
    return base::BindLambdaForTesting([this, name] { return BoundsOf(name).CenterPoint(); });
  }

  // The move that takes a drag out of the sidebar, where the window follows the pointer in a loop of its own. Nothing waits for its message: the test helper that would (InputDispatcher) can wait for ever
  // for a move only that loop takes from the queue. The next step waits for what the move does instead.
  auto MoveOutTo(base::OnceCallback<gfx::Point()> point) {
    return Do(base::BindOnce(
        [](base::OnceCallback<gfx::Point()> to) {
          const gfx::Point at = std::move(to).Run();
          EXPECT_TRUE(ui_controls::SendMouseMove(at.x(), at.y()));
        },
        std::move(point)));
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
  // From here on the way a person has it. (Before this the rows' places are read, which an animation moves.)
  auto WithAnimations() { return SetAnimations(gfx::Animation::RichAnimationRenderMode::FORCE_ENABLED); }
  auto WithoutAnimations() { return SetAnimations(gfx::Animation::RichAnimationRenderMode::FORCE_DISABLED); }
  auto SetAnimations(gfx::Animation::RichAnimationRenderMode mode) {
    return Do([this, mode] {
      no_animation_.reset();
      no_animation_ = gfx::AnimationTestApi::SetRichAnimationRenderMode(mode);
    });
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

}  // namespace crescent
