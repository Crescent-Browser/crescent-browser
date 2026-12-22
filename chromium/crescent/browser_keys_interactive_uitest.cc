// Copyright 2026 Crescent Authors. MIT License.
// The main window's keys, pressed for real, in Chromium's interactive_ui_tests (--gtest_filter=BrowserKeysTest.*). keybindings_reference and command_registry_defaults_test say which key a command has;
// this is for whether pressing it does what it says while a page has the keyboard.
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/test/test_future.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_test_util.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/views/frame/browser_widget.h"
#include "chrome/test/base/ui_test_utils.h"
#include "components/prefs/pref_service.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "crescent/command_bar.h"
#include "crescent/profile_handoff.h"
#include "crescent/sidebar_interactive_test.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "ui/base/clipboard/test/test_clipboard.h"
#include "ui/base/base_window.h"
#include "ui/base/test/ui_controls.h"
#include "ui/events/event_handler.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/widget/widget_observer.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>
#endif

namespace crescent {
namespace {

class BrowserKeysTest : public SidebarInteractiveTest {
 public:
  void SetUpOnMainThread() override {
    SidebarInteractiveTest::SetUpOnMainThread();
    ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  }

 protected:
  enum Modifier { kCtrl = 1, kShift = 2, kAlt = 4 };
  // The registry's "Mod" is Ctrl here.
  void Press(ui::KeyboardCode key, int modifiers = 0) {
    ASSERT_TRUE(ui_test_utils::SendKeyPressSync(browser(), key, modifiers & kCtrl, modifiers & kShift, modifiers & kAlt, /*command=*/false));
  }
  void Type(std::string_view letters) {
    for (char letter : letters) Press(static_cast<ui::KeyboardCode>(ui::VKEY_A + (letter - 'a')));
  }
  bool Soon(base::FunctionRef<bool()> condition) {
    return base::test::RunUntil([&] { return condition(); });
  }
  void Pause(base::TimeDelta time) {
    const base::TimeTicks start = base::TimeTicks::Now();
    EXPECT_TRUE(Soon([&] { return base::TimeTicks::Now() - start > time; }));
  }
  content::WebContents* page() { return model()->GetActiveWebContents(); }

  // A page with a text box that has the keyboard and notes every key it is given.
  void OpenEditor(std::string_view title = "editor") {
    ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), GURL(base::StrCat({"data:text/html,<title>", title, "</title><textarea id=t></textarea><script>window.keys=[];addEventListener('keydown',e=>keys.push(e.key));t.focus()</script>"}))));
    page()->Focus();
    ASSERT_TRUE(content::ExecJs(page(), "t.focus()"));
  }
  std::string Text() { return content::EvalJs(page(), "t.value").ExtractString(); }

  std::string AddSpace(std::u16string_view name) {
    auto* prefs = browser()->GetProfile()->GetPrefs();
    base::DictValue registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    const std::optional<std::string> id = CreateSpace(registry, name);
    EXPECT_TRUE(id);
    prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
    return id.value_or("");
  }
};

IN_PROC_BROWSER_TEST_F(BrowserKeysTest, AltNumbersAndPageKeysChangeSpaceAndLeaveThePageItsKeyboard) {
  OpenEditor();
  const std::string first = ActiveSpace(browser());
  const std::string second = AddSpace(u"Second");
  Press(ui::VKEY_2, kAlt);
  EXPECT_TRUE(Soon([&] { return ActiveSpace(browser()) == second; }));
  Press(ui::VKEY_1, kAlt);
  EXPECT_TRUE(Soon([&] { return ActiveSpace(browser()) == first; }));
  Press(ui::VKEY_NEXT, kAlt);
  EXPECT_TRUE(Soon([&] { return ActiveSpace(browser()) == second; }));
  Press(ui::VKEY_PRIOR, kAlt);
  EXPECT_TRUE(Soon([&] { return ActiveSpace(browser()) == first; }));
  // Back on the page, with the keyboard in its text box.
  EXPECT_TRUE(Soon([&] { return page()->GetRenderWidgetHostView() && page()->GetRenderWidgetHostView()->HasFocus(); }));
  Type("ok");
  EXPECT_TRUE(Soon([&] { return Text() == "ok"; })) << Text();
}

// Windows gives Alt alone to a window's menu bar; Crescent shows none, so the page keeps the keyboard.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, AltAloneLeavesThePageItsKeyboard) {
  OpenEditor();
  Press(ui::VKEY_MENU);
  Type("ok");
  EXPECT_TRUE(Soon([&] { return Text() == "ok"; })) << Text();
}

IN_PROC_BROWSER_TEST_F(BrowserKeysTest, TheCommandBarOpensAPageAndEscGivesTheKeyboardBack) {
  OpenEditor();
  Press(ui::VKEY_T, kCtrl);
  EXPECT_TRUE(Soon([&] { return IsCommandBarOpen(browser()); }));
  Press(ui::VKEY_ESCAPE);
  EXPECT_TRUE(Soon([&] { return !IsCommandBarOpen(browser()); }));
  Type("ok");
  EXPECT_TRUE(Soon([&] { return Text() == "ok"; })) << Text();

  const int tabs = model()->count();
  Press(ui::VKEY_T, kCtrl);
  EXPECT_TRUE(Soon([&] { return IsCommandBarOpen(browser()); }));
  Type("about");
  Press(ui::VKEY_OEM_1, kShift);
  Type("blank");
  Press(ui::VKEY_RETURN);
  EXPECT_TRUE(Soon([&] { return !IsCommandBarOpen(browser()) && model()->count() == tabs + 1; })) << model()->count();
}

IN_PROC_BROWSER_TEST_F(BrowserKeysTest, AClosedTabComesBack) {
  AddTab("data:text/html,<title>first</title>");
  OpenEditor("second");
  const int tabs = model()->count();
  Press(ui::VKEY_W, kCtrl);
  EXPECT_TRUE(Soon([&] { return model()->count() == tabs - 1; }));
  Press(ui::VKEY_T, kCtrl | kShift);
  EXPECT_TRUE(Soon([&] { return model()->count() == tabs && page()->GetTitle() == u"second"; })) << page()->GetTitle();
}

IN_PROC_BROWSER_TEST_F(BrowserKeysTest, CtrlDPinsThePageAndThePageDoesNotSeeIt) {
  OpenEditor();
  content::WebContents* const contents = page();
  Press(ui::VKEY_D, kCtrl);
  EXPECT_TRUE(Soon([&] { return model()->IsTabPinned(model()->GetIndexOfWebContents(contents)); }));
  EXPECT_EQ(content::EvalJs(contents, "keys.includes('d')"), false);
  Press(ui::VKEY_D, kCtrl);
  EXPECT_TRUE(Soon([&] { return !model()->IsTabPinned(model()->GetIndexOfWebContents(contents)); }));
}

#if BUILDFLAG(IS_WIN)
// Held Ctrl keeps the switcher open; letting go picks.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, CtrlTabGoesToTheTabBeforeOnceCtrlIsLetGo) {
  OpenEditor("first");
  content::WebContents* const first = page();
  AddTab("data:text/html,<title>second</title>");
  model()->ActivateTabAt(1);
  content::WebContents* const second = page();
  const auto send = [](WORD key, bool down) {
    INPUT input = {.type = INPUT_KEYBOARD};
    input.ki.wVk = key;
    input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    ASSERT_EQ(::SendInput(1, &input, sizeof(input)), 1u);
  };
  send(VK_CONTROL, true);
  send(VK_TAB, true);
  send(VK_TAB, false);
  Pause(base::Milliseconds(500));
  EXPECT_EQ(page(), second);
  send(VK_CONTROL, false);
  EXPECT_TRUE(Soon([&] { return page() == first; }));
}

void TurnSideways(int amount) {
  INPUT input = {.type = INPUT_MOUSE};
  input.mi.mouseData = static_cast<DWORD>(amount);
  input.mi.dwFlags = MOUSEEVENTF_HWHEEL;
  ASSERT_EQ(::SendInput(1, &input, sizeof(input)), 1u);
}

// A mouse's sideways wheel or a touchpad's two fingers, over the sidebar.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, ASidewaysWheelChangesSpace) {
  OpenEditor();
  const std::string first = ActiveSpace(browser());
  const std::string second = AddSpace(u"Second");
  // Windows takes the whole view tree out of the window and puts it back when the theme changes.
  browser_view().browser_widget()->UserChangedTheme(BrowserThemeChangeType::kBrowserTheme);
  ASSERT_TRUE(ui_test_utils::SendMouseMoveSync(RowBounds(0).CenterPoint()));
  TurnSideways(WHEEL_DELTA);
  EXPECT_TRUE(Soon([&] { return ActiveSpace(browser()) == second; }));
  EXPECT_FALSE(IsHiddenByHandOff(browser()));
  Pause(base::Seconds(1));  // one gesture is one step
  TurnSideways(-WHEEL_DELTA);
  EXPECT_TRUE(Soon([&] { return ActiveSpace(browser()) == first; }));
}

// A tick back while the lists still slide (160 ms at the least) is not lost.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, ATickDuringTheSlideHasItsTurn) {
  gfx::Animation::SetPrefersReducedMotionForTesting(false);
  no_animation_.reset();
  OpenEditor();
  const std::string first = ActiveSpace(browser());
  const std::string second = AddSpace(u"Second");
  ASSERT_TRUE(ui_test_utils::SendMouseMoveSync(RowBounds(0).CenterPoint()));
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return SpaceSlideStateForTesting(browser()).sliding; }));
  TurnSideways(-WHEEL_DELTA);
  EXPECT_TRUE(Soon([&] { return ActiveSpace(browser()) == second; }));
  EXPECT_EQ(SpaceSlideStateForTesting(browser()).queued, 1);  // it came while they slid
  EXPECT_TRUE(Soon([&] { return ActiveSpace(browser()) == first; }));
}

// Sees every wheel event that reaches the list, after the pager has.
class WheelWatcher : public ui::EventHandler {
 public:
  explicit WheelWatcher(BrowserWindowInterface* browser) : browser_(browser) {}
  void OnMouseEvent(ui::MouseEvent* event) override {
    if (event->type() != ui::EventType::kMousewheel || !event->AsMouseWheelEvent()->y_offset()) return;
    ++(event->handled() ? taken : SpaceSlideStateForTesting(browser_).sliding ? left_during_slide : left_later);
  }
  int taken = 0, left_during_slide = 0, left_later = 0;

 private:
  raw_ptr<BrowserWindowInterface> browser_;
};

// Two fingers that go up and down with a little drift, while the lists still slide: Windows sends the two directions as messages of their own, and the up and down is the list's.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, AVerticalTurnDuringTheSlideIsTheLists) {
  gfx::Animation::SetPrefersReducedMotionForTesting(false);
  no_animation_.reset();
  OpenEditor();
  AddSpace(u"Second");
  const gfx::Point row = RowBounds(0).CenterPoint();
  ASSERT_TRUE(ui_test_utils::SendMouseMoveSync(row));
  views::View* list = browser_view().tab_strip_view();
  WheelWatcher watcher(browser());
  list->AddPreTargetHandler(&watcher);
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return SpaceSlideStateForTesting(browser()).sliding; }));
  TurnSideways(1);
  Pause(base::Milliseconds(10));  // HWNDMessageHandler takes an up and down of the same millisecond for a sideways one (a mouse driver sent both)
  INPUT input = {.type = INPUT_MOUSE};
  input.mi.mouseData = static_cast<DWORD>(-WHEEL_DELTA);
  input.mi.dwFlags = MOUSEEVENTF_WHEEL;
  ASSERT_EQ(::SendInput(1, &input, sizeof(input)), 1u);
  EXPECT_TRUE(Soon([&] { return watcher.taken + watcher.left_during_slide + watcher.left_later > 0; }));
  EXPECT_EQ(watcher.taken, 0);
  EXPECT_GT(watcher.left_during_slide, 0);
  list->RemovePreTargetHandler(&watcher);
}

// The next Space may be another Profile's, whose window takes this one's place.
class TwoProfilesTest : public BrowserKeysTest {
 protected:
  void SetUpOnMainThread() override {
    BrowserKeysTest::SetUpOnMainThread();
    gfx::Animation::SetPrefersReducedMotionForTesting(false);
    no_animation_.reset();
    ProfileManager* const manager = g_browser_process->profile_manager();
    Profile& profile = profiles::testing::CreateProfileSync(manager, manager->GenerateNextProfileDirectoryPath());
    other_ = CreateBrowser(&profile);
    ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(other_));
    ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
    ASSERT_TRUE(Soon([&] { return !ActiveSpace(other_).empty() && CanStepSpace(browser(), 1); }));
  }
  void TearDownOnMainThread() override {
    other_ = nullptr;
    BrowserKeysTest::TearDownOnMainThread();
  }
  void PointAtSidebar() { ASSERT_TRUE(ui_test_utils::SendMouseMoveSync(RowBounds(0).CenterPoint())); }
  static bool Shows(BrowserWindowInterface* window) { return window->GetWindow()->IsVisible() && !IsHiddenByHandOff(window); }

  raw_ptr<BrowserWindowInterface> other_ = nullptr;
};

IN_PROC_BROWSER_TEST_F(TwoProfilesTest, AWheelReachesTheOtherProfileInTheSamePlace) {
  browser()->GetWindow()->Maximize();
  ASSERT_TRUE(Soon([&] { return browser()->GetWindow()->IsMaximized(); }));
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  EXPECT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_); }));
  EXPECT_TRUE(Soon([&] { return other_->GetWindow()->IsMaximized() && other_->GetWindow()->IsActive(); }));
}

IN_PROC_BROWSER_TEST_F(TwoProfilesTest, ATickBackDuringTheSlideReturns) {
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return SpaceSlideStateForTesting(browser()).sliding; }));
  TurnSideways(-WHEEL_DELTA);
  EXPECT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()); }));
  EXPECT_EQ(SpaceSlideStateForTesting(browser()).queued, 1);
  EXPECT_TRUE(Soon([&] { return Shows(browser()) && IsHiddenByHandOff(other_); }));
}

// A window the person goes to meanwhile is not what the tick was for.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, ATickBackLeavesAThirdWindowAlone) {
  BrowserWindowInterface* const third = CreateBrowser(browser()->GetProfile());
  AddSpace(u"Second");
  const std::string space = ActiveSpace(third);
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(other_));
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  other_->GetWindow()->Hide();
  // From this Profile's last Space.
  Press(ui::VKEY_2, kAlt);
  ASSERT_TRUE(Soon([&] { return ActiveSpace(browser()) != space && !SpaceSlideStateForTesting(browser()).sliding; }));
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return SpaceSlideStateForTesting(browser()).sliding; }));
  TurnSideways(-WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return other_->GetWindow()->IsVisible(); }));
  third->GetWindow()->Activate();
  EXPECT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()); }));
  EXPECT_EQ(SpaceSlideStateForTesting(browser()).queued, 1);
  Pause(base::Seconds(1));
  EXPECT_EQ(ActiveSpace(third), space);
  EXPECT_TRUE(Shows(third));
  EXPECT_TRUE(IsHiddenByHandOff(browser()));
}

// What happens to the panel's window and to the menu, in order.
class PanelGone : public views::WidgetObserver {
 public:
  explicit PanelGone(views::Widget* panel) { panel->AddObserver(this); }
  void OnWidgetDestroyed(views::Widget*) override {
    gone = true;
    menu_was_open = views::MenuController::GetActiveInstance() != nullptr;
  }
  bool gone = false, menu_was_open = false;
};

// The app menu has no button of its own: Page Controls > More opens it.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, MoreOpensTheAppMenu) {
  gfx::Animation::SetPrefersReducedMotionForTesting(false);
  no_animation_.reset();  // with the panel's way out, which must not take the menu with it
  OpenEditor();
  const auto click = [&](std::u16string_view name) {
    ASSERT_TRUE(Soon([&] { return FindAnywhere(name); })) << name;
    ASSERT_TRUE(ui_test_utils::SendMouseMoveSync(FindAnywhere(name)->GetBoundsInScreen().CenterPoint()));
    ASSERT_TRUE(ui_test_utils::SendMouseEventsSync(ui_controls::LEFT, ui_controls::DOWN | ui_controls::UP));
  };
  click(u"Page Controls");
  ASSERT_TRUE(Soon([&] { return FindAnywhere(u"More"); }));
  PanelGone panel(FindAnywhere(u"More")->GetWidget());
  click(u"More");
  EXPECT_TRUE(Soon([] { return views::MenuController::GetActiveInstance() != nullptr; }));
  // The panel's window went first: going later, it takes the menu with it.
  EXPECT_TRUE(panel.gone);
  EXPECT_FALSE(panel.menu_was_open);
  EXPECT_TRUE(FindAnywhere(u"Passwords and autofill"));
  Pause(base::Milliseconds(500));
  ASSERT_TRUE(views::MenuController::GetActiveInstance());  // and it stays
  views::MenuController::GetActiveInstance()->Cancel(views::MenuController::ExitType::kAll);
}
#endif

// A page may keep the keys that are not Crescent's own.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, APageThatTakesCtrlFKeepsIt) {
  OpenEditor();
  ASSERT_TRUE(content::ExecJs(page(), "addEventListener('keydown',e=>{if(e.ctrlKey&&e.key=='f'){e.preventDefault();window.took=(window.took||0)+1}})"));
  Press(ui::VKEY_F, kCtrl);
  EXPECT_TRUE(Soon([&] { return content::EvalJs(page(), "window.took===1") == true; }));
}

IN_PROC_BROWSER_TEST_F(BrowserKeysTest, TheSidebarHidesAndComesBack) {
  OpenEditor();
  const int beside = page()->GetViewBounds().width();
  Press(ui::VKEY_S, kCtrl);
  EXPECT_TRUE(Soon([&] { return page()->GetViewBounds().width() > beside + 100; }));
  Press(ui::VKEY_S, kCtrl);
  EXPECT_TRUE(Soon([&] { return page()->GetViewBounds().width() == beside; }));
}

IN_PROC_BROWSER_TEST_F(BrowserKeysTest, F11AndBack) {
  OpenEditor();
  const gfx::Rect before = window_bounds();
  Press(ui::VKEY_F11);
  EXPECT_TRUE(Soon([&] { return browser()->GetWindow()->IsFullscreen(); }));
  Press(ui::VKEY_F11);
  EXPECT_TRUE(Soon([&] { return !browser()->GetWindow()->IsFullscreen() && window_bounds() == before; })) << window_bounds().ToString();
  Type("ok");
  EXPECT_TRUE(Soon([&] { return Text() == "ok"; })) << Text();
}

IN_PROC_BROWSER_TEST_F(BrowserKeysTest, ThePagesAddressIsCopied) {
  ASSERT_TRUE(embedded_test_server()->Start());
  const GURL url = embedded_test_server()->GetURL("/title1.html");
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), url));
  page()->Focus();
  ui::Clipboard* const clipboard = ui::TestClipboard::CreateForCurrentThread();  // not the computer's own
  Press(ui::VKEY_C, kCtrl | kShift);
  EXPECT_TRUE(Soon([&] {
    base::test::TestFuture<std::u16string> text;
    clipboard->ReadText(ui::ClipboardBuffer::kCopyPaste, /*data_dst=*/std::nullopt, text.GetCallback());
    return text.Get() == base::UTF8ToUTF16(url.spec());
  }));
  ui::Clipboard::DestroyClipboardForCurrentThread();
}

}  // namespace
}  // namespace crescent
