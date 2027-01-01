// Copyright 2026 Crescent Authors. MIT License.
// Drags of the sidebar's rows with the real mouse, in Chromium's interactive_ui_tests (--gtest_filter=SidebarDragTest.*). The test moves the pointer and shows windows, so nothing else can use the screen
// meanwhile. The rules themselves are in the smokes (sidebar_policy_smoke); this is for what only a window shows: that a row's drag moves the row and not the window, and where a drop puts it.
#include "crescent/sidebar_interactive_test.h"

#include <set>

#include "base/strings/stringprintf.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "crescent/keyboard_parity.h"
#include "crescent/sidebar_commands.h"
#include "crescent/sidebar_list_scroll.h"
#include "ui/views/controls/scroll_view.h"
#if BUILDFLAG(IS_WIN)
#include "third_party/skia/include/core/SkRegion.h"
#include "ui/aura/window.h"
#include "ui/aura/window_tree_host.h"
#endif

namespace crescent {
namespace {

using SidebarDragTest = SidebarInteractiveTest;

IN_PROC_BROWSER_TEST_F(SidebarDragTest, TheOnlyRowMovesInTheSidebarAndNotTheWindow) {
  ASSERT_EQ(model()->count(), 1);
  RunTestSequence(PressRow(0), MoveBy({6, 30}), MoveBy({12, 60}), WaitForDrag(true), WindowHasNotMoved(), MoveBy({0, 90}), WindowHasNotMoved(), ReleaseMouse(), WaitForDrag(false), WindowHasNotMoved());
  EXPECT_EQ(model()->count(), 1);
}

#if BUILDFLAG(IS_WIN)
// Windows' windows count as covered while the display is off, and a moment after the mouse has turned it on: a drag begun then moves the row too, and not the window.
IN_PROC_BROWSER_TEST_F(SidebarDragTest, TheRowMovesWhileTheWindowCountsAsCovered) {
  AddTab("data:text/html,<title>second</title>");
  aura::WindowTreeHost* const host = browser_view().GetWidget()->GetNativeWindow()->GetHost();
  const auto covered = [host] { host->SetNativeWindowOcclusionState(aura::Window::OcclusionState::OCCLUDED, SkRegion()); };
  RunTestSequence(PressRow(0), Do(covered), MoveBy({6, 30}), Do(covered), MoveBy({12, 60}), WaitForDrag(true), WindowHasNotMoved(), ReleaseMouse(), WaitForDrag(false), WindowHasNotMoved());
  EXPECT_EQ(model()->count(), 2);
}
#endif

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

// The Favorites are kept on top of the scrolled list. When rows go from its end, or the sidebar gets more height, the place of the list is corrected by the layout and not by a scroll, and the Favorites follow that too.
IN_PROC_BROWSER_TEST_F(SidebarDragTest, TheFavoritesStayOnTopWhenAScrolledListChanges) {
  content::WebContents* const page = model()->GetWebContentsAt(0);
  RunTestSequence(PressRow(0), MoveBy({0, -14}), WaitForDrag(true), MoveTo(Center(u"Drag to add Favorites")), DropAndWaitFor(base::BindLambdaForTesting([page] { return IsFavorite(page); })));
  while (model()->count() < 50) AddTab("data:text/html,<title>row</title>");
  const gfx::Rect favorite = RowBounds(0);
  auto* const region = static_cast<BaseTabStripRegionView*>(browser_view().tab_strip_view());
  views::ScrollView* const list = SidebarListScrollOf(region->root_node_for_testing()->GetNodeForHandle(model()->GetTabAtIndex(0)->GetHandle())->view());
  ASSERT_TRUE(list);
  const auto scroll_to_end = [&] {
    list->ScrollToOffset({0, static_cast<float>(list->contents()->height() - list->GetVisibleRect().height())});
    return list->GetVisibleRect().y();
  };
  scroll_to_end();
  ASSERT_GT(list->GetVisibleRect().y(), 300);
  EXPECT_EQ(RowBounds(0), favorite);
  const gfx::Rect shown = list->GetBoundsInScreen();
  for (int round = 0; round < 3; ++round) {
    chrome::ExecuteCommand(browser(), kToggleSidebarCommand);
    ASSERT_TRUE(base::test::RunUntil([&] { views::test::RunScheduledLayout(&browser_view()); return list->GetBoundsInScreen() != shown; }));
    chrome::ExecuteCommand(browser(), kToggleSidebarCommand);
    ASSERT_TRUE(base::test::RunUntil([&] { views::test::RunScheduledLayout(&browser_view()); return list->GetBoundsInScreen() == shown; }));
    EXPECT_EQ(RowBounds(0), favorite) << "round " << round;
  }
  // Rows that go from the end of the list, and a window that gets lower, is scrolled to its end again, and gets higher.
  const int end_before = scroll_to_end();
  while (model()->count() > 30) model()->CloseWebContentsAt(model()->count() - 1, TabCloseTypes::CLOSE_NONE);
  EXPECT_EQ(RowBounds(0), favorite) << "rows closed";
  EXPECT_LT(list->GetVisibleRect().y(), end_before);
  const gfx::Rect tall = window_bounds();
  const auto resize = [&](int height) {
    browser_view().GetWidget()->SetBounds({tall.origin(), {tall.width(), height}});
    ASSERT_TRUE(base::test::RunUntil([&] { return window_bounds().height() == height; }));
    EXPECT_EQ(RowBounds(0), favorite) << "height " << height;
  };
  resize(tall.height() - 150);
  const int end_low = scroll_to_end();
  EXPECT_EQ(RowBounds(0), favorite) << "at the end";
  resize(tall.height());
  EXPECT_LT(list->GetVisibleRect().y(), end_low);
}

// With the rows' own animation: the list only grows by the new row while the row comes in.
IN_PROC_BROWSER_TEST_F(SidebarDragTest, ANewTabAtTheEndOfALongListComesIntoView) {
  const auto animated = gfx::AnimationTestApi::SetRichAnimationRenderMode(gfx::Animation::RichAnimationRenderMode::FORCE_ENABLED);
  while (model()->count() < 50) AddTab("data:text/html,<title>row</title>");
  auto* const region = static_cast<BaseTabStripRegionView*>(browser_view().tab_strip_view());
  const auto row = [&](int index) { return region->root_node_for_testing()->GetNodeForHandle(model()->GetTabAtIndex(index)->GetHandle())->view(); };
  views::ScrollView* const list = SidebarListScrollOf(row(0));
  ASSERT_TRUE(list);
  for (int more = 0; more < 6; ++more) {
    if (more % 2) list->ScrollToOffset({0, 0});
    chrome::AddTabAt(browser(), GURL("data:text/html,<title>new</title>"), -1, /*foreground=*/true);
    views::View* const added = row(model()->count() - 1);
    // Come in, and at rest for a while.
    base::RunLoop wait;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, wait.QuitClosure(), base::Milliseconds(900));
    wait.Run();
    EXPECT_EQ(added->height(), row(model()->count() - 2)->height());
    EXPECT_LE(added->GetBoundsInScreen().bottom(), list->GetBoundsInScreen().bottom()) << "tab " << more;
  }
}

// Dropped between the Space's title and Today, a row becomes a pin of the Space.
IN_PROC_BROWSER_TEST_F(SidebarDragTest, ARowGoesToThePins) {
  AddTab("data:text/html,<title>second</title>");
  content::WebContents* const page = model()->GetWebContentsAt(1);
  RunTestSequence(PressRow(1), MoveBy({0, -14}), WaitForDrag(true), MoveTo(base::BindLambdaForTesting([this] { return BoundsOf(u"New Tab").CenterPoint() - gfx::Vector2d(0, 40); })), WindowHasNotMoved(),
                  DropAndWaitFor(base::BindLambdaForTesting([this, page] { return model()->IsTabPinned(model()->GetIndexOfWebContents(page)); })), WindowHasNotMoved());
  EXPECT_FALSE(IsFavorite(page));
}

// Within the first moment of a drag Chromium moves the rows it holds together, counting on the list under the pointer to have them already. Crescent's rows stay in their own list until the drop, so a quick
// drag into another list (a tab group, the pins) asked it for a row it did not have, and the browser ended. The first move here is a flick: the drag begins with the pointer over the other list.
// The rows are moved together by an animation, which the other tests here have off.
IN_PROC_BROWSER_TEST_F(SidebarDragTest, AQuickDragOverATabGroup) {
  AddTab("data:text/html,<title>second</title>");
  AddTab("data:text/html,<title>third</title>");
  content::WebContents* const page = model()->GetWebContentsAt(2);
  model()->AddToNewGroup({0, 1});
  RunTestSequence(PressRow(2), WithAnimations(), MoveTo(base::BindLambdaForTesting([this] { return RowBounds(1).CenterPoint(); })), MoveTo(base::BindLambdaForTesting([this] { return RowBounds(0).CenterPoint(); })),
                  WaitForDrag(true), WindowHasNotMoved(), ReleaseMouse(), WaitForDrag(false), WindowHasNotMoved());
  EXPECT_EQ(model()->count(), 3);
  EXPECT_NE(model()->GetIndexOfWebContents(page), TabStripModel::kNoTab);
}

IN_PROC_BROWSER_TEST_F(SidebarDragTest, AQuickDragOutOfATabGroup) {
  AddTab("data:text/html,<title>second</title>");
  AddTab("data:text/html,<title>third</title>");
  content::WebContents* const page = model()->GetWebContentsAt(0);
  model()->AddToNewGroup({0, 1});
  RunTestSequence(PressRow(0), WithAnimations(), MoveTo(base::BindLambdaForTesting([this] { return RowBounds(2).CenterPoint(); })), MoveTo(base::BindLambdaForTesting([this] { return RowBounds(2).bottom_center() + gfx::Vector2d(0, 6); })),
                  WaitForDrag(true), WindowHasNotMoved(), DropAndWaitFor(base::BindLambdaForTesting([this, page] { return model()->GetIndexOfWebContents(page) == 2; })), WindowHasNotMoved());
  EXPECT_EQ(model()->GetTabGroupForTab(2), std::nullopt);
}

IN_PROC_BROWSER_TEST_F(SidebarDragTest, AQuickDragAmongThePins) {
  AddTab("data:text/html,<title>second</title>");
  AddTab("data:text/html,<title>third</title>");
  model()->SetTabPinned(0, true);
  model()->SetTabPinned(1, true);
  content::WebContents* const page = model()->GetWebContentsAt(2);
  RunTestSequence(PressRow(2), WithAnimations(), MoveTo(base::BindLambdaForTesting([this] { return RowBounds(1).CenterPoint(); })), MoveTo(base::BindLambdaForTesting([this] { return RowBounds(1).top_center() + gfx::Vector2d(0, 2); })),
                  WaitForDrag(true), WindowHasNotMoved(), DropAndWaitFor(base::BindLambdaForTesting([this, page] { return model()->IsTabPinned(model()->GetIndexOfWebContents(page)); })), WindowHasNotMoved());
  EXPECT_FALSE(IsFavorite(page));
}

// Every row flicked onto every other: a Favorite, a pin, a tab group, a split view and tabs of their own, wherever the drops before have put them. Nothing is lost, and the window stays one.
IN_PROC_BROWSER_TEST_F(SidebarDragTest, QuickDragsOfEveryRowOntoEveryOther) {
  constexpr int kTabs = 8;
  for (int i = 1; i < kTabs; ++i) AddTab(base::StringPrintf("data:text/html,<title>tab %d</title>", i));
  std::set<content::WebContents*> pages;
  for (int i = 0; i < kTabs; ++i) pages.insert(model()->GetWebContentsAt(i));
  ASSERT_TRUE(MakeFavorite(browser(), model()->GetTabAtIndex(0)));
  model()->SetTabPinned(1, true);
  model()->AddToNewGroup({2, 3});
  model()->ActivateTabAt(4);
  model()->AddToNewSplit({5}, split_tabs::SplitTabVisualData(), split_tabs::SplitTabCreatedSource::kTabContextMenu);
  const auto places = [this] {
    std::string text;
    for (int i = 0; i < model()->count(); ++i) {
      text += " " + RowBounds(i).ToString() + (model()->IsTabPinned(i) ? "p" : "") + (model()->GetTabAtIndex(i)->IsSplit() ? "s" : "") + (model()->GetTabGroupForTab(i) ? "g" : "");
    }
    return text;
  };
  // The rows stand still after a drop before the next one is taken, as for a person.
  const auto at_rest = [&places] {
    std::string last;
    base::TimeTicks since;
    return base::test::RunUntil([&] {
      if (std::string now = places(); now != last) last = std::move(now), since = base::TimeTicks::Now();
      return base::TimeTicks::Now() - since > base::Milliseconds(150);
    });
  };
  int drags = 0;
  for (int from = 0; from < kTabs; ++from) {
    for (int to = 0; to < kTabs; ++to) {
      if (from == to) continue;
      ASSERT_TRUE(at_rest());
      SCOPED_TRACE(base::StringPrintf("row %d onto row %d of%s", from, to, places().c_str()));
      ASSERT_TRUE(window_bounds().Contains(RowBounds(from)) && window_bounds().Contains(RowBounds(to)));
      RunTestSequence(PressRow(from), WithAnimations(), MoveTo(base::BindLambdaForTesting([this, to] { return RowBounds(to).CenterPoint(); })),
                      MoveTo(base::BindLambdaForTesting([this, to] { return RowBounds(to).CenterPoint() + gfx::Vector2d(0, 3); })), Do([&drags] { drags += TabDragController::IsActive(); }), ReleaseMouse(),
                      WaitForDrag(false), WindowHasNotMoved(), WithoutAnimations());
      ASSERT_EQ(model()->count(), kTabs);
      for (content::WebContents* page : pages) ASSERT_NE(model()->GetIndexOfWebContents(page), TabStripModel::kNoTab);
    }
  }
  EXPECT_EQ(drags, kTabs * (kTabs - 1));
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

IN_PROC_BROWSER_TEST_F(SidebarDragTest, ARowDroppedBesideAPageMakesASplitView) {
  AddTab("data:text/html,<title>second</title>");
  content::WebContents* const page = model()->GetWebContentsAt(1);
  RunTestSequence(PressRow(1), MoveBy({0, -14}), WaitForDrag(true), MoveTo(base::BindLambdaForTesting([this] { return PageBounds().right_center() - gfx::Vector2d(80, 0); })),
                  MoveTo(base::BindLambdaForTesting([this] { return PageBounds().right_center() - gfx::Vector2d(24, 0); })), PollState(kReady, [this] { return SplitTargetShows(); }), WaitForState(kReady, true),
                  StopObservingState(kReady), DropAndWaitFor(base::BindLambdaForTesting([this, page] { return model()->GetTabForWebContents(page) && model()->GetTabForWebContents(page)->IsSplit(); })), WindowHasNotMoved());
}

IN_PROC_BROWSER_TEST_F(SidebarDragTest, ARowGoesToTheSidebarOfAnotherWindow) {
  AddTab("data:text/html,<title>second</title>");
  browser()->GetWindow()->SetBounds({20, 20, 700, 600});
  BrowserWindowInterface* const other = CreateBrowser(browser()->GetProfile());
  other->GetWindow()->SetBounds({740, 20, 700, 600});
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  content::WebContents* const page = model()->GetWebContentsAt(1);
  RunTestSequence(PressRow(1), MoveBy({0, -14}), WaitForDrag(true), MoveTo(base::BindLambdaForTesting([other] { return other->GetWindow()->GetBounds().origin() + gfx::Vector2d(120, 330); })),
                  MoveTo(base::BindLambdaForTesting([other] { return other->GetWindow()->GetBounds().origin() + gfx::Vector2d(124, 340); })), PollState(kReady, [this, other, page] { return other->GetTabStripModel()->GetIndexOfWebContents(page) >= 0 || model()->GetIndexOfWebContents(page) >= 0; }),
                  WaitForState(kReady, true), StopObservingState(kReady), DropAndWaitFor(base::BindLambdaForTesting([other, page] { return other->GetTabStripModel()->GetIndexOfWebContents(page) >= 0; })));
  EXPECT_EQ(GlobalBrowserCollection::GetInstance()->GetSize(), 2u);
  EXPECT_EQ(model()->count(), 1);
  EXPECT_EQ(window_bounds(), before_);
}

// Dragged off the window, a row gets a window of its own where the pointer is, and the first window stays.
IN_PROC_BROWSER_TEST_F(SidebarDragTest, ARowLeavesForAWindowOfItsOwn) {
  AddTab("data:text/html,<title>second</title>");
  browser()->GetWindow()->SetBounds({20, 20, 900, 700});
  content::WebContents* const page = model()->GetWebContentsAt(1);
  RunTestSequence(PressRow(1), MoveBy({0, -14}), WaitForDrag(true), MoveOutTo(base::BindLambdaForTesting([this] { return window_bounds().bottom_center() + gfx::Vector2d(0, 60); })),
                  PollState(kReady, [] { return GlobalBrowserCollection::GetInstance()->GetSize() == 2u; }), WaitForState(kReady, true), StopObservingState(kReady), ReleaseMouse(), WaitForDrag(false));
  EXPECT_EQ(window_bounds(), before_);
  ASSERT_EQ(model()->count(), 1);
  EXPECT_NE(page, model()->GetWebContentsAt(0));
}

// The browser ended here: halfway through, a page's visibility changes, and whether a page may be unloaded asked for the split view that the strip had just let go of (residency.cc).
IN_PROC_BROWSER_TEST_F(SidebarDragTest, ASplitViewLeavesForAWindowOfItsOwn) {
  AddTab("data:text/html,<title>second</title>");
  AddTab("data:text/html,<title>third</title>");
  browser()->GetWindow()->SetBounds({20, 20, 900, 700});
  model()->ActivateTabAt(1);
  model()->AddToNewSplit({2}, split_tabs::SplitTabVisualData(), split_tabs::SplitTabCreatedSource::kTabContextMenu);
  ASSERT_TRUE(model()->GetTabAtIndex(1)->IsSplit());
  RunTestSequence(PressRow(1), MoveBy({0, -14}), WaitForDrag(true), MoveOutTo(base::BindLambdaForTesting([this] { return window_bounds().bottom_center() + gfx::Vector2d(0, 60); })),
                  PollState(kReady, [] { return GlobalBrowserCollection::GetInstance()->GetSize() == 2u; }), WaitForState(kReady, true), StopObservingState(kReady), ReleaseMouse(), WaitForDrag(false));
  EXPECT_EQ(window_bounds(), before_);
  EXPECT_EQ(model()->count(), 1);
}

// F11: the window stays full screen while its only row is dragged over the sidebar, and leaves it when the row leaves the sidebar, as a window's only tab does in Chromium.
IN_PROC_BROWSER_TEST_F(SidebarDragTest, TheOnlyRowMovesInFullScreen) {
  ui_test_utils::ToggleFullscreenModeAndWait(browser());
  ASSERT_FALSE(RowBounds(0).IsEmpty());
  RunTestSequence(PressRow(0), MoveBy({6, 30}), MoveBy({12, 60}), WaitForDrag(true), WindowHasNotMoved(), ReleaseMouse(), WaitForDrag(false), WindowHasNotMoved());
  EXPECT_TRUE(browser()->GetWindow()->IsFullscreen());

  // Out of the sidebar. The drag now moves the window, in a loop of its own.
  RunTestSequence(PressRow(0), MoveBy({6, 30}), WaitForDrag(true), MoveOutTo(base::BindLambdaForTesting([] { return display::Screen::Get()->GetCursorScreenPoint() + gfx::Vector2d(500, 60); })), PollState(kDropped, [this] { return !browser()->GetWindow()->IsFullscreen(); }), WaitForState(kDropped, true), StopObservingState(kDropped), ReleaseMouse(), WaitForDrag(false));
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
