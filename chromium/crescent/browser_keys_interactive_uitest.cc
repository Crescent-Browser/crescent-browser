// Copyright 2026 Crescent Authors. MIT License.
// The main window's keys, pressed for real, in Chromium's interactive_ui_tests (--gtest_filter=BrowserKeysTest.*). keybindings_reference and command_registry_defaults_test say which key a command has;
// this is for whether pressing it does what it says while a page has the keyboard. RowRenameTest (at the end) is for renaming a tab in its sidebar row.
#include "base/files/file_util.h"
#include "base/scoped_observation.h"
#include "base/strings/strcat.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/test/test_future.h"
#include "base/threading/platform_thread.h"
#include "base/threading/thread_restrictions.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/lifetime/browser_close_manager.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_test_util.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/prefs/session_startup_pref.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/side_panel/side_panel_ui.h"
#include "chrome/browser/ui/toasts/api/toast_id.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/browser_widget.h"
#include "chrome/browser/ui/views/side_panel/side_panel.h"
#include "chrome/test/base/ui_test_utils.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/javascript_dialogs/app_modal_dialog_controller.h"
#include "components/javascript_dialogs/app_modal_dialog_queue.h"
#include "components/javascript_dialogs/app_modal_dialog_view.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/test/browser_test_utils.h"
#include "net/test/embedded_test_server/controllable_http_response.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "net/test/embedded_test_server/http_request.h"
#include "net/test/embedded_test_server/http_response.h"
#include "crescent/command_bar.h"
#include "crescent/folder_registry.h"
#include "crescent/folder_sort_policy.h"
#include "crescent/kept_pins.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/profile_handoff.h"
#include "crescent/row_rename.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/sidebar_interactive_test.h"
#include "crescent/sidebar_list_scroll.h"
#include "crescent/space_menu.h"
#include "crescent/tab_appearance.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "ui/base/clipboard/test/test_clipboard.h"
#include "ui/base/base_window.h"
#include "ui/base/models/dialog_model.h"
#include "ui/base/test/ui_controls.h"
#include "ui/events/event.h"
#include "ui/events/event_handler.h"
#include "ui/views/bubble/bubble_border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/event_monitor.h"
#include "ui/views/metrics.h"
#include "ui/views/view_tracker.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget_observer.h"
#include "ui/views/window/non_client_view.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include <dwmapi.h>

#include "ui/views/win/hwnd_util.h"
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

// A bubble that has closed, its delegate kept by its owner (as the shield's was): a change between light and dark ended the browser (#202).
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, AThemeChangeAfterABubbleHasClosed) {
  BrowserView* view = BrowserView::GetBrowserViewForBrowser(browser());
  views::BubbleDialogDelegate delegate(view, views::BubbleBorder::TOP_RIGHT);
  delegate.SetContentsView(std::make_unique<views::View>());
  std::unique_ptr<views::Widget> bubble = views::BubbleDialogDelegate::CreateBubble(&delegate);
  bubble->Show();
  view->GetWidget()->ThemeChanged();  // an open one takes the new look
  EXPECT_FALSE(bubble->IsClosed());
  bubble->Close();
  view->GetWidget()->ThemeChanged();
  ASSERT_TRUE(Soon([&] { return !delegate.GetWidget(); }));
  view->GetWidget()->ThemeChanged();
}

// Close Tab with several pins selected asks once more and names its key, and the full-screen notice looks its own key up. Without a key (Settings > Shortcuts can clear it) each ended the browser (#204).
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, CloseTabAndFullScreenNeedNoKey) {
  OpenEditor();
  PrefService* const prefs = g_browser_process->local_state();
  SetShortcutOverrideForTesting(prefs, IDC_CLOSE_TAB, std::nullopt, ShortcutPriority::kBrowser);
  SetShortcutOverrideForTesting(prefs, IDC_FULLSCREEN, std::nullopt, ShortcutPriority::kBrowser);
  ui::Accelerator key;
  ASSERT_FALSE(browser_view().GetAcceleratorForCommandId(IDC_CLOSE_TAB, &key));
  ASSERT_FALSE(browser_view().GetAcceleratorForCommandId(IDC_FULLSCREEN, &key));

  // A page's full screen, and Escape out of it.
  ASSERT_TRUE(content::ExecJs(page(), "document.documentElement.requestFullscreen()"));
  EXPECT_TRUE(Soon([&] { return browser()->GetWindow()->IsFullscreen(); }));
  Pause(base::Milliseconds(500));
  Press(ui::VKEY_ESCAPE);
  EXPECT_TRUE(Soon([&] { return !browser()->GetWindow()->IsFullscreen(); }));
  // The window's own, from the menu; F11 was cleared, so the command goes back too.
  ASSERT_TRUE(chrome::ExecuteCommand(browser(), IDC_FULLSCREEN));
  EXPECT_TRUE(Soon([&] { return browser()->GetWindow()->IsFullscreen(); }));
  Pause(base::Milliseconds(500));
  ASSERT_TRUE(chrome::ExecuteCommand(browser(), IDC_FULLSCREEN));
  EXPECT_TRUE(Soon([&] { return !browser()->GetWindow()->IsFullscreen(); }));

  // Two pins selected: the first Close Tab only asks.
  chrome::AddTabAt(browser(), GURL("data:text/html,two"), -1, true);
  model()->SetTabPinned(0, true);
  model()->SetTabPinned(1, true);
  model()->ActivateTabAt(0);
  model()->SelectTabAt(1);
  ASSERT_EQ(model()->selection_model().size(), 2u);
  const int tabs = model()->count();
  chrome::CloseTab(browser());
  EXPECT_TRUE(Soon([&] { return ToastController::From(browser())->GetCurrentToastId() == ToastId::kClosePinnedTab; }));
  EXPECT_EQ(model()->count(), tabs);
  EXPECT_TRUE(FindAnywhere(u"Choose this again to close the pinned tabs"));
}

// The row's name becomes a text field, with the name selected. Home stays in the text, and the page has none of the keys.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, ADoubleClickRenamesATab) {
  OpenEditor();
  ASSERT_TRUE(ui_test_utils::SendMouseMoveSync(RowBounds(0).CenterPoint()));
  ASSERT_TRUE(ui_controls::SendMouseEvents(ui_controls::LEFT, ui_controls::DOWN | ui_controls::UP));  // (not waited for: a double click has little time)
  ASSERT_TRUE(ui_test_utils::SendMouseEventsSync(ui_controls::LEFT, ui_controls::DOWN | ui_controls::UP));
  ASSERT_TRUE(Soon([&] { return IsRenamingTab(model()->GetActiveTab()); }));
  Type("name");
  Press(ui::VKEY_SPACE);
  Press(ui::VKEY_B, kShift);
  Press(ui::VKEY_HOME);
  Type("my");
  EXPECT_TRUE(IsRenamingTab(model()->GetActiveTab()));
  Press(ui::VKEY_RETURN);
  EXPECT_TRUE(Soon([&] { return PinName(page()) == u"myname B"; })) << PinName(page());
  EXPECT_FALSE(IsRenamingTab(model()->GetActiveTab()));
  // The page has the keyboard again.
  Type("ok");
  EXPECT_TRUE(Soon([&] { return Text() == "ok"; })) << Text();
  EXPECT_EQ(content::EvalJs(page(), "keys.join()"), "o,k");
}

#if BUILDFLAG(IS_WIN)
// One key of the Arabic keyboard types two letters, and Alt with digits types a character when Alt is let go.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, ATabsNameTakesKeysThatTypeOtherwise) {
  OpenEditor();
  ASSERT_TRUE(BeginRowRenameFor(model()->GetActiveTab()));
  const HKL before = ::GetKeyboardLayout(0);
  const HKL arabic = ::LoadKeyboardLayoutW(L"00000401", KLF_ACTIVATE);
  ASSERT_TRUE(arabic);
  Press(ui::VKEY_B);
  ::ActivateKeyboardLayout(before, 0);
  if (arabic != before) ::UnloadKeyboardLayout(arabic);
  const auto key = [](WORD code, bool up) {
    INPUT input = {.type = INPUT_KEYBOARD};
    input.ki.wVk = code;
    input.ki.wScan = static_cast<WORD>(::MapVirtualKeyW(code, MAPVK_VK_TO_VSC));
    input.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    ASSERT_EQ(::SendInput(1, &input, sizeof(input)), 1u);
  };
  key(VK_MENU, false);
  for (WORD digit : {VK_NUMPAD6, VK_NUMPAD5}) key(digit, false), key(digit, true);
  key(VK_MENU, true);
  Press(ui::VKEY_C);
  Press(ui::VKEY_RETURN);
  EXPECT_TRUE(Soon([&] { return PinName(page()) == u"\u0644\u0627Ac"; })) << PinName(page());
}
#endif

// An error page is titled with its host. A pin opened while its page cannot be reached keeps the title it had, in what the Profile keeps and in what sync sends to the other devices.
class PinTitleTest : public BrowserKeysTest {
 protected:
  void MakePin() {
    embedded_test_server()->RegisterRequestHandler(base::BindRepeating([](const net::test_server::HttpRequest& request) -> std::unique_ptr<net::test_server::HttpResponse> {
      auto response = std::make_unique<net::test_server::BasicHttpResponse>();
      response->set_content_type("text/html");
      response->set_content(request.relative_url == "/other" ? "<title>Another page</title>" : "<title>My own title</title>");
      return response;
    }));
    ASSERT_TRUE(embedded_test_server()->Start());
    ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), embedded_test_server()->GetURL("/page")));
    Press(ui::VKEY_D, kCtrl);
    ASSERT_TRUE(Soon([&] { return model()->GetActiveTab()->IsPinned(); }));
    ASSERT_TRUE(Soon([&] { return Sent() == "My own title" && Kept() == "My own title"; })) << Sent() << ", " << Kept();
  }
  void LoseTheConnection() {
    ASSERT_TRUE(embedded_test_server()->ShutdownAndWaitUntilComplete());
    chrome::Reload(browser(), WindowOpenDisposition::kCurrentTab);
    ASSERT_TRUE(Soon([&] { return page()->GetPrimaryMainFrame()->IsErrorDocument() && page()->GetTitle() == u"127.0.0.1"; })) << page()->GetTitle();
  }
  // A pin change reads the pins of the window anew, a moment later.
  void ReadAgain() {
    NotifyPinChanged(page(), PinChangeKind::kEdit);
    Pause(base::Milliseconds(600));
  }
  std::string Kept() {
    FlushPinSync();
    for (const RetainedPin& pin : RetainedProfilePins(browser()->GetProfile()).value_or(std::vector<RetainedPin>()))
      if (pin.url.ends_with("/page")) return pin.title;
    return "(not kept)";
  }
  std::string Written() {
    FlushPinSync();
    for (const RetainedPin& pin : DecodeKeptPins(browser()->GetProfile()->GetPrefs()->GetList(kKeptPinsPref)))
      if (pin.url.ends_with("/page")) return pin.title;
    return "(not written)";
  }
  std::string Sent() {
    for (const auto& node : phone_sync::CollectPublishSnapshot(nullptr, nullptr, nullptr, nullptr).nodes)
      if (node.url.ends_with("/page")) return node.title;
    return "(not sent)";
  }
  void ExpectOwnTitle() {
    EXPECT_EQ(Sent(), "My own title");
    EXPECT_EQ(Kept(), "My own title");
    EXPECT_EQ(Written(), "My own title");
  }
};

IN_PROC_BROWSER_TEST_F(PinTitleTest, APinOpenedWithoutAConnectionKeepsItsTitle) {
  MakePin();
  LoseTheConnection();
  ExpectOwnTitle();
  ReadAgain();
  ExpectOwnTitle();
}

IN_PROC_BROWSER_TEST_F(PinTitleTest, APinThatShowsAnotherPageKeepsItsTitle) {
  MakePin();
  ASSERT_TRUE(content::NavigateToURL(page(), embedded_test_server()->GetURL("/other")));
  ASSERT_TRUE(Soon([&] { return page()->GetTitle() == u"Another page"; }));
  ReadAgain();
  ExpectOwnTitle();
}

// Two windows hold the pin: the one in front without a connection, the other with a title newer than the one kept.
IN_PROC_BROWSER_TEST_F(PinTitleTest, ANewerTitleInAnotherWindowIsTaken) {
  MakePin();
  Press(ui::VKEY_N, kCtrl);
  BrowserWindowInterface* second = nullptr;
  ASSERT_TRUE(Soon([&] {
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
      if (window != browser()) second = window;
      return true;
    });
    return second && second->GetTabStripModel()->count() > 0 && second->GetTabStripModel()->IsTabPinned(0);
  }));
  TabStripModel* pins = second->GetTabStripModel();
  pins->ActivateTabAt(0);
  content::WebContents* copy = pins->GetWebContentsAt(0);
  ASSERT_TRUE(Soon([&] { return copy->GetTitle() == u"My own title" && !copy->IsLoading() && copy->GetPrimaryMainFrame()->GetLastCommittedURL().is_valid(); }));
  ASSERT_TRUE(content::ExecJs(copy, "document.title = 'A newer title'"));
  ASSERT_TRUE(Soon([&] { return copy->GetTitle() == u"A newer title"; }));
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  LoseTheConnection();
  EXPECT_EQ(Sent(), "A newer title");
  EXPECT_EQ(Kept(), "A newer title");
}

// The page answers again, slowly: until it is there with its own title, the pin keeps the one it had.
IN_PROC_BROWSER_TEST_F(PinTitleTest, APageThatAnswersAgainIsNotCalledByItsHost) {
  MakePin();
  const GURL url = page()->GetLastCommittedURL();
  LoseTheConnection();
  net::test_server::EmbeddedTestServer again;
  net::test_server::ControllableHttpResponse response(&again, "/page");
  ASSERT_TRUE(again.Start(url.EffectiveIntPort()));
  chrome::Reload(browser(), WindowOpenDisposition::kCurrentTab);
  response.WaitForRequest();
  response.Send(net::HTTP_OK, "text/html", "<p>The first part");
  ASSERT_TRUE(Soon([&] { return !page()->GetPrimaryMainFrame()->IsErrorDocument(); }));
  ExpectOwnTitle();
  response.Send("<title>My newest title</title>");
  response.Done();
  ASSERT_TRUE(Soon([&] { return page()->GetTitle() == u"My newest title"; }));
  EXPECT_EQ(Sent(), "My newest title");
}

// The session brings the error page's title back with the tab.
IN_PROC_BROWSER_TEST_F(PinTitleTest, PRE_ARestartKeepsTheTitleToo) {
  SessionStartupPref::SetStartupPref(browser()->GetProfile(), SessionStartupPref(SessionStartupPref::LAST));
  MakePin();
  LoseTheConnection();
  ExpectOwnTitle();
  SessionServiceFactory::GetForProfile(browser()->GetProfile())->ResetFromCurrentBrowsersForTesting();  // (written anew with the title the tab has now)
}
IN_PROC_BROWSER_TEST_F(PinTitleTest, ARestartKeepsTheTitleToo) {
  ASSERT_TRUE(Soon([&] { return model()->count() > 0 && model()->IsTabPinned(0); }));
  EXPECT_EQ(model()->GetWebContentsAt(0)->GetTitle(), u"127.0.0.1");  // (else this test shows nothing)
  ExpectOwnTitle();
  ReadAgain();
  ExpectOwnTitle();
}

IN_PROC_BROWSER_TEST_F(PinTitleTest, PRE_ATitleNeverKnownIsNotTheHostAfterARestart) {
  SessionStartupPref::SetStartupPref(browser()->GetProfile(), SessionStartupPref(SessionStartupPref::LAST));
  // A page that never answered: neither the pin nor the history knows its title.
  ASSERT_TRUE(embedded_test_server()->Start());
  const GURL url = embedded_test_server()->GetURL("/page");
  ASSERT_TRUE(embedded_test_server()->ShutdownAndWaitUntilComplete());
  EXPECT_FALSE(content::NavigateToURL(page(), url));
  ASSERT_TRUE(Soon([&] { return page()->GetPrimaryMainFrame()->IsErrorDocument() && page()->GetTitle() == u"127.0.0.1"; })) << page()->GetTitle();
  Press(ui::VKEY_D, kCtrl);
  ASSERT_TRUE(Soon([&] { return model()->GetActiveTab()->IsPinned(); }));
  EXPECT_EQ(Sent(), "");
  EXPECT_EQ(Kept(), "");
  SessionServiceFactory::GetForProfile(browser()->GetProfile())->ResetFromCurrentBrowsersForTesting();
}
IN_PROC_BROWSER_TEST_F(PinTitleTest, ATitleNeverKnownIsNotTheHostAfterARestart) {
  ASSERT_TRUE(Soon([&] { return model()->count() > 0 && model()->IsTabPinned(0); }));
  EXPECT_EQ(model()->GetWebContentsAt(0)->GetTitle(), u"127.0.0.1");  // (else this test shows nothing)
  EXPECT_EQ(Sent(), "");
  ReadAgain();
  EXPECT_EQ(Sent(), "");
  EXPECT_EQ(Kept(), "");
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
  WheelWatcher(BrowserWindowInterface* browser, views::View* list) : browser_(browser), list_(list) { list->AddPreTargetHandler(this); }
  ~WheelWatcher() override {
    if (list_.view()) list_.view()->RemovePreTargetHandler(this);
  }
  void OnMouseEvent(ui::MouseEvent* event) override {
    if (event->type() != ui::EventType::kMousewheel || !event->AsMouseWheelEvent()->y_offset()) return;
    ++(event->handled() ? taken : SpaceSlideStateForTesting(browser_).sliding ? left_during_slide : left_later);
  }
  int taken = 0, left_during_slide = 0, left_later = 0;

 private:
  raw_ptr<BrowserWindowInterface> browser_;
  views::ViewTracker list_;
};

// Two fingers that go up and down with a little drift, while the lists still slide: Windows sends the two directions as messages of their own, and the up and down is the list's.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, AVerticalTurnDuringTheSlideIsTheLists) {
  gfx::Animation::SetPrefersReducedMotionForTesting(false);
  no_animation_.reset();
  OpenEditor();
  ASSERT_TRUE(ui_test_utils::SendMouseMoveSync(RowBounds(0).CenterPoint()));
  WheelWatcher watcher(browser(), browser_view().tab_strip_view());
  const auto seen = [&] { return watcher.taken + watcher.left_during_slide + watcher.left_later; };
  // The fingers' gesture is a new one after a pause of 200 ms, and the slide takes 320 (160 to a Space seen before, whose picture is there: each go is to a new one). A busy computer may need another go.
  for (int go = 1; go <= 8 && !watcher.taken && !watcher.left_during_slide; ++go) {
    const int before = seen();
    const std::string next = AddSpace(u"Next");
    TurnSideways(WHEEL_DELTA);
    ASSERT_TRUE(Soon([&] { return SpaceSlideStateForTesting(browser()).sliding || ActiveSpace(browser()) == next; }));
    Pause(base::Milliseconds(205));
    TurnSideways(1);
    Pause(base::Milliseconds(40));  // HWNDMessageHandler takes an up and down with the message time of a sideways turn (ticks of 16 ms) for sideways too: a mouse driver sent both
    INPUT input = {.type = INPUT_MOUSE};
    input.mi.mouseData = static_cast<DWORD>(-WHEEL_DELTA / 2);
    input.mi.dwFlags = MOUSEEVENTF_WHEEL;
    ASSERT_EQ(::SendInput(1, &input, sizeof(input)), 1u);
    ASSERT_TRUE(Soon([&] { return seen() > before; }));
    ASSERT_TRUE(Soon([&] { return ActiveSpace(browser()) == next && !SpaceSlideStateForTesting(browser()).sliding; }));
    Pause(base::Milliseconds(500));
  }
  EXPECT_EQ(watcher.taken, 0);
  EXPECT_GT(watcher.left_during_slide, 0);
}

// Set Profile > New Profile: the Profile was made a moment ago and has no Preferences file yet.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, ASpaceMovesIntoAProfileJustMade) {
  const std::string first = ActiveSpace(browser());
  const std::string second = AddSpace(u"Second");
  ProfileManager* const manager = g_browser_process->profile_manager();
  Profile& profile = profiles::testing::CreateProfileSync(manager, manager->GenerateNextProfileDirectoryPath());
  base::ScopedAllowBlockingForTesting allow_blocking;
  ASSERT_FALSE(base::PathExists(profile.GetPath().AppendASCII("Preferences")));
  base::test::TestFuture<bool, const std::u16string&> moved;
  MoveSpaceToProfile(browser(), second, profile.GetPath(), moved.GetCallback());
  EXPECT_TRUE(moved.Get<0>());
  const auto has = [&](Profile* of) { return base::ToString(of->GetPrefs()->GetDict(kWorkspaceRegistryPref)).contains("\"Second\""); };
  EXPECT_TRUE(has(&profile));
  EXPECT_FALSE(has(browser()->GetProfile()));
  EXPECT_NE(first, second);
  const auto saved = [](Profile* of) {  // (as the move left them: nothing is written for it here)
    std::string text;
    EXPECT_TRUE(base::ReadFileToString(of->GetPath().AppendASCII("Preferences"), &text));
    return text.contains("\"Second\"");
  };
  EXPECT_TRUE(saved(&profile));
  EXPECT_FALSE(saved(browser()->GetProfile()));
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
  void PointAtSidebar() {
    gfx::Point list = browser_view().tab_strip_view()->GetBoundsInScreen().CenterPoint();  // not a row: a Space may show none
    if (display::Screen::Get()->GetCursorScreenPoint() == list) list.Offset(8, 0);  // a move to where the pointer is sends nothing to wait for
    ASSERT_TRUE(ui_test_utils::SendMouseMoveSync(list));
  }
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

// Something in the hidden window asks for it (its page's notification was clicked, "Switch to tab", an extension): it comes on screen and takes the keys, and is not left hidden with them.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, AHiddenWindowThatIsAskedForShows) {
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_) && other_->GetWindow()->IsActive(); }));
  content::WebContents* const page = browser()->GetTabStripModel()->GetActiveWebContents();
  page->GetDelegate()->ActivateContents(page);
  EXPECT_TRUE(Soon([&] { return Shows(browser()) && browser()->GetWindow()->IsActive(); }));
  // It is an ordinary window again: closing the other leaves it.
  other_.ExtractAsDangling()->GetWindow()->Close();
  EXPECT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().size() == 1; }));
  Pause(base::Seconds(1));
  EXPECT_TRUE(Shows(browser()));
}

// Closing the window on screen quits, and a page of the hidden one asks first: its window comes up with the question. "Stay" keeps one window on screen, the one that asked.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, AHiddenWindowThatStopsAQuitTakesThePlace) {
  content::WebContents* const page = browser()->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(page, GURL("data:text/html,<script>onbeforeunload=e=>e.preventDefault()</script>")));
  content::PrepContentsForBeforeUnloadTest(page);
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_); }));
  other_->GetWindow()->Close();
  javascript_dialogs::AppModalDialogController* const question = ui_test_utils::WaitForAppModalDialog();
  EXPECT_TRUE(Soon([&] { return browser()->GetWindow()->IsVisible(); }));
  question->view()->CancelAppModalDialog();
  EXPECT_TRUE(Soon([&] { return Shows(browser()) && IsHiddenByHandOff(other_); }));
  Pause(base::Seconds(1));
  EXPECT_TRUE(Shows(browser()));
  EXPECT_TRUE(IsHiddenByHandOff(other_));
  // Asked again, and "Leave": the browser quits.
  other_ = nullptr;
  browser()->GetWindow()->Close();
  ui_test_utils::WaitForAppModalDialog()->view()->AcceptAppModalDialog();
  EXPECT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().empty(); }));
}

// Both windows' pages ask: "Leave" for the hidden one and "Stay" for the one on screen leave everything as it was.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, StayingOnTheShownWindowHidesTheOtherAgain) {
  content::WebContents* const hidden = browser()->GetTabStripModel()->GetActiveWebContents();
  content::WebContents* const shown = other_->GetTabStripModel()->GetActiveWebContents();
  for (content::WebContents* page : {hidden, shown}) {
    ASSERT_TRUE(content::NavigateToURL(page, GURL("data:text/html,<script>onbeforeunload=e=>e.preventDefault()</script>")));
    content::PrepContentsForBeforeUnloadTest(page);
  }
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));  // (loading a page in the other window can bring that one up)
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_); }));
  other_->GetWindow()->Close();
  javascript_dialogs::AppModalDialogController* question = ui_test_utils::WaitForAppModalDialog();
  ASSERT_EQ(question->web_contents(), hidden);
  question->view()->AcceptAppModalDialog();
  question = ui_test_utils::WaitForAppModalDialog();
  ASSERT_EQ(question->web_contents(), shown);
  question->view()->CancelAppModalDialog();
  EXPECT_TRUE(Soon([&] { return Shows(other_) && IsHiddenByHandOff(browser()); }));
  Pause(base::Seconds(1));
  EXPECT_TRUE(Shows(other_));
  EXPECT_TRUE(IsHiddenByHandOff(browser()));
  for (content::WebContents* page : {hidden, shown}) ASSERT_TRUE(content::ExecJs(page, "onbeforeunload = null"));  // (or the test's own end would be asked)
}

// The other Profile's window is behind the scenes: closing the one on screen ends the browser, and does not leave it running with nothing on screen.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, ClosingTheShownWindowQuits) {
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_); }));
  other_.ExtractAsDangling()->GetWindow()->Close();
  EXPECT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().empty(); }));
}

// A window that comes up between the click and the quit stays: only the closed one goes.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, AWindowOpenedAsTheShownOneClosesStays) {
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_); }));
  Profile* const profile = other_->GetProfile();
  other_.ExtractAsDangling()->GetWindow()->Close();
  BrowserWindowInterface* const opened = CreateBrowserWindow(BrowserWindowCreateParams(*profile, /*from_user_gesture=*/true));
  chrome::AddTabAt(opened, GURL("about:blank"), -1, true);
  opened->GetWindow()->Show();
  EXPECT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().size() == 2; }));
  Pause(base::Seconds(1));
  EXPECT_TRUE(Shows(opened));
  EXPECT_TRUE(IsHiddenByHandOff(browser()));
}

// Exit chosen in the moment between: one question, and "Cancel" leaves everything as it was.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, ExitWhileTheCloseIsOnItsWayAsksOnce) {
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_); }));
  content::WebContents* const page = other_->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(page, GURL("data:text/html,<script>onbeforeunload=e=>e.preventDefault()</script>")));
  content::PrepContentsForBeforeUnloadTest(page);
  other_->GetWindow()->Close();
  chrome::AttemptUserExit();
  ui_test_utils::WaitForAppModalDialog()->view()->CancelAppModalDialog();
  Pause(base::Seconds(1));
  EXPECT_FALSE(javascript_dialogs::AppModalDialogQueue::GetInstance()->HasActiveDialog());
  EXPECT_FALSE(BrowserCloseManager::IsWaitingForAnswer());
  EXPECT_TRUE(Shows(other_));
  EXPECT_TRUE(IsHiddenByHandOff(browser()));
  ASSERT_TRUE(content::ExecJs(page, "onbeforeunload = null"));  // (or the test's own end would be asked)
}

// The last window on screen may be a Guest's.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, ClosingAGuestWindowLastQuits) {
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_); }));
  BrowserWindowInterface* const guest = CreateGuestBrowser();
  other_.ExtractAsDangling()->GetWindow()->Close();
  ASSERT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().size() == 2; }));
  EXPECT_TRUE(Shows(guest));
  guest->GetWindow()->Close();
  EXPECT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().empty(); }));
}

// A sign-in popup closes itself when it is done: the browser does not go with it, its Profile's window comes back.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, APopupThatClosesItselfBringsItsProfilesWindowBack) {
  BrowserWindowInterface* const popup = CreateBrowserForPopup(browser()->GetProfile());
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_); }));
  other_.ExtractAsDangling()->GetWindow()->Close();
  ASSERT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().size() == 2; }));
  EXPECT_TRUE(IsHiddenByHandOff(browser()));
  EXPECT_TRUE(Shows(popup));
  popup->GetTabStripModel()->CloseWebContentsAt(0, TabCloseTypes::CLOSE_NONE);
  EXPECT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().size() == 1 && Shows(browser()); }));
  Pause(base::Seconds(1));
  EXPECT_TRUE(Shows(browser()));
}

// An extension's sign-in popup is closed from outside, with its page still in it.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, APopupClosedWithItsPageBringsAWindowBack) {
  BrowserWindowInterface* const popup = CreateBrowserForPopup(browser()->GetProfile());
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_); }));
  other_.ExtractAsDangling()->GetWindow()->Close();
  ASSERT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().size() == 2; }));
  // A page that asks first, and "Stay": nothing else has come up.
  content::WebContents* const page = popup->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(page, GURL("data:text/html,<script>onbeforeunload=e=>e.preventDefault()</script>")));
  content::PrepContentsForBeforeUnloadTest(page);
  popup->GetWindow()->Close();
  ui_test_utils::WaitForAppModalDialog()->view()->CancelAppModalDialog();
  Pause(base::Seconds(1));
  EXPECT_TRUE(Shows(popup));
  EXPECT_TRUE(IsHiddenByHandOff(browser()));
  ASSERT_TRUE(content::ExecJs(page, "onbeforeunload = null"));
  popup->GetWindow()->Close();
  EXPECT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().size() == 1 && Shows(browser()); }));
  Pause(base::Seconds(1));
  EXPECT_TRUE(Shows(browser()));
}

// A Profile whose deletion was cancelled has lost its session service for the rest of the run.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, ClosingTheShownWindowQuitsWithoutTheOthersSessionService) {
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_); }));
  SessionServiceFactory::ShutdownForProfile(browser()->GetProfile());
  other_.ExtractAsDangling()->GetWindow()->Close();
  EXPECT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().empty(); }));
}

// Closing again while the quit waits for an answer asks nothing more; after "Cancel" the window can be closed as before.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, ClosingTwiceAsksOnce) {
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_); }));
  content::WebContents* const page = other_->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(page, GURL("data:text/html,<script>onbeforeunload=e=>e.preventDefault()</script>")));
  content::PrepContentsForBeforeUnloadTest(page);
  other_->GetWindow()->Close();
  other_->GetWindow()->Close();
  javascript_dialogs::AppModalDialogController* const question = ui_test_utils::WaitForAppModalDialog();
  other_->GetWindow()->Close();
  question->view()->CancelAppModalDialog();
  Pause(base::Seconds(1));
  EXPECT_FALSE(javascript_dialogs::AppModalDialogQueue::GetInstance()->HasActiveDialog());
  EXPECT_FALSE(BrowserCloseManager::IsWaitingForAnswer());
  EXPECT_TRUE(Shows(other_));
  EXPECT_TRUE(IsHiddenByHandOff(browser()));
  other_.ExtractAsDangling()->GetWindow()->Close();
  ui_test_utils::WaitForAppModalDialog()->view()->AcceptAppModalDialog();
  EXPECT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().empty(); }));
}

// With another window on screen it is only closed.
IN_PROC_BROWSER_TEST_F(TwoProfilesTest, ClosingOneOfTwoShownWindowsKeepsTheOther) {
  BrowserWindowInterface* const third = CreateBrowser(browser()->GetProfile());
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  PointAtSidebar();
  TurnSideways(WHEEL_DELTA);
  ASSERT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()) && Shows(other_); }));
  other_.ExtractAsDangling()->GetWindow()->Close();
  EXPECT_TRUE(Soon([&] { return GetAllBrowserWindowInterfaces().size() == 2; }));
  Pause(base::Seconds(1));
  EXPECT_TRUE(Shows(third));
  EXPECT_TRUE(IsHiddenByHandOff(browser()));
}

// From this Profile's last Space on to the other Profile's window, hidden until then, with a tick back on the way.
class TickBackOnTheWayTest : public TwoProfilesTest {
 protected:
  void SetUpOnMainThread() override {
    TwoProfilesTest::SetUpOnMainThread();
    third_ = CreateBrowser(browser()->GetProfile());
    second_ = AddSpace(u"Second");
    ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
    other_->GetWindow()->Hide();
    Press(ui::VKEY_2, kAlt);
    ASSERT_TRUE(Soon([&] { return ActiveSpace(browser()) == second_ && !SpaceSlideStateForTesting(browser()).sliding; }));
    PointAtSidebar();
    TurnSideways(WHEEL_DELTA);
    ASSERT_TRUE(Soon([&] { return SpaceSlideStateForTesting(browser()).sliding; }));
    TurnSideways(-WHEEL_DELTA);
    ASSERT_TRUE(Soon([&] { return SpaceSlideStateForTesting(browser()).queued == 1; }));
  }
  void TearDownOnMainThread() override {
    third_ = nullptr;
    TwoProfilesTest::TearDownOnMainThread();
  }
  // A window the person goes to meanwhile is not what the tick was for.
  void ExpectThirdLeftAlone() {
    const std::string space = ActiveSpace(third_);
    EXPECT_TRUE(Soon([&] { return IsHiddenByHandOff(browser()); }));
    Pause(base::Seconds(1));
    EXPECT_EQ(ActiveSpace(third_), space);
    EXPECT_TRUE(Shows(third_));
    EXPECT_TRUE(third_->GetWindow()->IsActive());
    EXPECT_TRUE(Shows(other_));
    EXPECT_TRUE(IsHiddenByHandOff(browser()));
  }

  raw_ptr<BrowserWindowInterface> third_ = nullptr;
  std::string second_;
};

IN_PROC_BROWSER_TEST_F(TickBackOnTheWayTest, AThirdWindowBeforeTheOtherShows) {
  ASSERT_FALSE(other_->GetWindow()->IsVisible());
  third_->GetWindow()->Activate();
  ExpectThirdLeftAlone();
}

IN_PROC_BROWSER_TEST_F(TickBackOnTheWayTest, AThirdWindowOnceTheOtherShows) {
  ASSERT_TRUE(Soon([&] { return other_->GetWindow()->IsVisible(); }));
  third_->GetWindow()->Activate();
  ExpectThirdLeftAlone();
}

// Closes the window in the first task after it is shown, before it has drawn.
class ClosedOnceShown : public views::WidgetObserver {
 public:
  explicit ClosedOnceShown(BrowserWindowInterface* window) : window_(window->GetWeakPtr()) { observation_.Observe(BrowserView::GetBrowserViewForBrowser(window)->GetWidget()); }
  void OnWidgetVisibilityChanged(views::Widget*, bool visible) override {
    if (!visible || closed_) return;
    closed_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window) { if (window) window->GetWindow()->Close(); }, window_));
  }
  void OnWidgetDestroying(views::Widget*) override { observation_.Reset(); }
  bool closed() const { return closed_; }

 private:
  base::WeakPtr<BrowserWindowInterface> window_;
  bool closed_ = false;
  base::ScopedObservation<views::Widget, views::WidgetObserver> observation_{this};
};

// The step went nowhere, so there is nothing to take back.
IN_PROC_BROWSER_TEST_F(TickBackOnTheWayTest, TheOtherWindowCloses) {
  ClosedOnceShown other(other_.ExtractAsDangling());
  ASSERT_TRUE(Soon([&] { return other.closed(); }));
  Pause(base::Seconds(1));
  EXPECT_TRUE(Shows(browser()));
  EXPECT_EQ(ActiveSpace(browser()), second_);
}


// What happens to the panel's window and to the menu, in order.
class PanelGone : public views::WidgetObserver {
 public:
  explicit PanelGone(views::Widget* panel) { observation_.Observe(panel); }
  void OnWidgetDestroyed(views::Widget*) override {
    gone = true;
    menu_was_open = views::MenuController::GetActiveInstance() != nullptr;
    observation_.Reset();
  }
  bool gone = false, menu_was_open = false;

 private:
  base::ScopedObservation<views::Widget, views::WidgetObserver> observation_{this};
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

// Ctrl+, opens Settings from a popup and Little Crescent, which macOS's menu does there; not from a private popup, an app's window or DevTools.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, OnlyAnOrdinaryPopupOffersSettings) {
  Profile* const profile = browser()->GetProfile();
  const auto offers = [](BrowserWindowCreateParams params) {
    BrowserWindowInterface* const window = CreateBrowserWindow(std::move(params));
    const bool offered = chrome::IsCommandEnabled(window, IDC_OPTIONS);
    window->GetWindow()->Close();
    return offered;
  };
  EXPECT_TRUE(offers(BrowserWindowCreateParams(BrowserWindowInterface::TYPE_POPUP, *profile, true)));
  EXPECT_FALSE(offers(BrowserWindowCreateParams(BrowserWindowInterface::TYPE_POPUP, *profile->GetPrimaryOTRProfile(/*create_if_needed=*/true), true)));
  EXPECT_FALSE(offers(BrowserWindowCreateParams::CreateForApp("an app", true, gfx::Rect(), profile, true)));
  EXPECT_FALSE(offers(BrowserWindowCreateParams::CreateForDevTools(profile)));
}

// What Settings asks opens over the middle of Settings, which is not a browser window: Chromium left such a dialog in the corner of the screen.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, ADialogOpensOverTheWindowThatAsks) {
  views::Widget window;
  views::Widget::InitParams params(views::Widget::InitParams::CLIENT_OWNS_WIDGET, views::Widget::InitParams::TYPE_WINDOW);
  params.bounds = gfx::Rect(300, 80, 700, 500);
  window.Init(std::move(params));
  window.Show();
  views::Widget* const dialog = constrained_window::ShowBrowserModal(
      ui::DialogModel::Builder().SetTitle(u"Reset all shortcuts?").AddOkButton(base::DoNothing()).AddCancelButton(base::DoNothing()).Build(), window.GetNativeWindow());
  Pause(base::Milliseconds(500));  // it is laid out once more after it shows
  const gfx::Rect over = window.GetWindowBoundsInScreen();
  const gfx::Rect asks = dialog->GetWindowBoundsInScreen();
  EXPECT_TRUE(over.Contains(asks)) << over.ToString() << " " << asks.ToString();
  EXPECT_NEAR(over.CenterPoint().x(), asks.CenterPoint().x(), 2);
  EXPECT_NEAR(over.CenterPoint().y(), asks.CenterPoint().y(), 2);
  dialog->CloseNow();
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

// On the right the caption buttons lie over the sidebar, whose backdrop goes on beside them; that part moves the window.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, ASidebarOnTheRightReachesTheTopAndMovesTheWindowThere) {
  browser()->GetProfile()->GetPrefs()->SetInteger(kSidebarSidePref, 1);
  views::View* const sidebar = browser_view().tab_strip_view();
  ASSERT_TRUE(Soon([&] { return sidebar->x() > 0 && sidebar->bounds().right() == browser_view().width(); }));
  EXPECT_EQ(sidebar->y(), 0);
  views::NonClientView* const window = browser_view().GetWidget()->non_client_view();
  gfx::Point strip(40, 12);
  views::View::ConvertPointToTarget(sidebar, window, &strip);
  EXPECT_EQ(window->NonClientHitTest(strip), HTCAPTION);
  gfx::Point edge(2, 20);  // the handle that sizes the sidebar starts below the strip
  views::View::ConvertPointToTarget(sidebar, window, &edge);
  EXPECT_EQ(window->NonClientHitTest(edge), HTCAPTION);
  views::View* const list = sidebar->GetViewByID(kSidebarListScrollViewId);
  ASSERT_TRUE(list);
  EXPECT_GT(list->GetBoundsInScreen().y(), sidebar->GetBoundsInScreen().y() + 60);  // below the buttons and the header
}

// A side panel in the window's upper corner leaves the caption buttons their row, or they lie over its own pin and close.
IN_PROC_BROWSER_TEST_F(BrowserKeysTest, ASidePanelStartsBelowTheCaptionButtons) {
  SidePanelUI::From(browser())->Show(SidePanelEntryId::kBookmarks);
  SidePanel* const panel = browser_view().side_panel();
  ASSERT_TRUE(Soon([&] { return panel->IsDrawn() && panel->width() > 100 && panel->bounds().right() == browser_view().width(); }));
  views::NonClientView* const window = browser_view().GetWidget()->non_client_view();
  const auto hit = [&](int x, int y) {
    gfx::Point point(x, y);
    views::View::ConvertPointToTarget(&browser_view(), window, &point);
    return window->NonClientHitTest(point);
  };
  const int right = browser_view().width();
  EXPECT_EQ(hit(right - 20, 20), HTCLOSE);
  EXPECT_EQ(hit(right - 20, panel->y() + 8), HTCLIENT);
  EXPECT_EQ(hit(panel->x() + 40, 12), HTCAPTION);  // beside them, the row moves the window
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

#if BUILDFLAG(IS_WIN)
// A window that comes back by itself: it is on the screen, but takes neither the front nor the keys from the one the person is in.
class ShownBehindTest : public BrowserKeysTest {
 protected:
  static HWND HandleOf(BrowserWindowInterface* browser) {
    return views::HWNDForWidget(BrowserView::GetBrowserViewForBrowser(browser)->GetWidget());
  }
  static bool IsAbove(HWND upper, HWND lower) {
    for (HWND next = ::GetWindow(upper, GW_HWNDNEXT); next; next = ::GetWindow(next, GW_HWNDNEXT)) {
      if (next == lower) return true;
    }
    return false;
  }
  BrowserWindowInterface* ShowAnotherBehind() {
    BrowserWindowInterface* const another = CreateBrowserWindow(BrowserWindowCreateParams(*browser()->GetProfile(), /*from_user_gesture=*/false));
    chrome::AddTabAt(another, GURL("about:blank"), -1, true);
    ShowBehindFrontWindow(another);
    EXPECT_TRUE(::IsWindowVisible(HandleOf(another)));
    DWORD cloaked = 0;
    EXPECT_EQ(::DwmGetWindowAttribute(HandleOf(another), DWMWA_CLOAKED, &cloaked, sizeof(cloaked)), S_OK);
    EXPECT_EQ(cloaked, 0u);
    return another;
  }
};

IN_PROC_BROWSER_TEST_F(ShownBehindTest, TheWindowInUseStaysInFront) {
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  BrowserWindowInterface* const another = ShowAnotherBehind();
  EXPECT_TRUE(IsAbove(HandleOf(browser()), HandleOf(another)));
  EXPECT_EQ(::GetForegroundWindow(), HandleOf(browser()));
}

IN_PROC_BROWSER_TEST_F(ShownBehindTest, AWindowKeptOnTopMakesNoOtherStayThere) {
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  const HWND front = HandleOf(browser());
  ASSERT_TRUE(::SetWindowPos(front, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
  BrowserWindowInterface* const another = ShowAnotherBehind();
  EXPECT_FALSE(::GetWindowLongPtr(HandleOf(another), GWL_EXSTYLE) & WS_EX_TOPMOST);
  EXPECT_TRUE(IsAbove(front, HandleOf(another)));
}

IN_PROC_BROWSER_TEST_F(ShownBehindTest, AnotherAppInUseStaysInFrontOfAWindowKeptOnTop) {
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  const HWND app = ::CreateWindowExW(0, L"STATIC", L"Another app", WS_POPUP | WS_VISIBLE, 100, 100, 400, 300, nullptr, nullptr, nullptr, nullptr);
  ASSERT_TRUE(app);
  ASSERT_TRUE(::SetWindowPos(HandleOf(browser()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE));
  ::SetForegroundWindow(app);
  ASSERT_TRUE(Soon([&] { return ::GetForegroundWindow() == app; }));
  BrowserWindowInterface* const another = ShowAnotherBehind();
  EXPECT_TRUE(IsAbove(app, HandleOf(another)));
  EXPECT_FALSE(::GetWindowLongPtr(HandleOf(another), GWL_EXSTYLE) & WS_EX_TOPMOST);
  ::DestroyWindow(app);
}

IN_PROC_BROWSER_TEST_F(ShownBehindTest, AnotherAppInUseStaysInFront) {
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  const HWND app = ::CreateWindowExW(0, L"STATIC", L"Another app", WS_POPUP | WS_VISIBLE, 100, 100, 400, 300, nullptr, nullptr, nullptr, nullptr);
  ASSERT_TRUE(app);
  browser()->GetWindow()->Minimize();
  ASSERT_TRUE(Soon([&] { return browser()->GetWindow()->IsMinimized(); }));
  ::SetForegroundWindow(app);
  ASSERT_TRUE(Soon([&] { return ::GetForegroundWindow() == app; }));
  BrowserWindowInterface* const another = ShowAnotherBehind();
  EXPECT_TRUE(IsAbove(app, HandleOf(another)));
  EXPECT_EQ(::GetForegroundWindow(), app);
  ::DestroyWindow(app);
}
#endif

#if BUILDFLAG(IS_WIN)
// Renaming a tab in its row (crescent/row_rename.h) as a person does it, with real clicks and key presses and no call into the field (--gtest_filter=RowRenameTest.*).
// What a click or a key does elsewhere is looked at too. The mouse is sent without waiting for its message: over the parts of the sidebar that move the window it is not the one the test helpers wait for.
class RowRenameTest : public BrowserKeysTest {
 protected:
  void SetUpOnMainThread() override {
    BrowserKeysTest::SetUpOnMainThread();
    // Not maximized, with room beside it.
    const gfx::Rect work = display::Screen::Get()->GetPrimaryDisplay().work_area();
    browser()->GetWindow()->SetBounds({work.x() + 10, work.y() + 10, std::min(900, work.width() - 20), std::min(700, work.height() - 20)});
    ASSERT_TRUE(Soon([&] { return !browser()->GetWindow()->IsMaximized(); }));
    monitor_ = views::EventMonitor::CreateApplicationMonitor(&heard_, browser_view().GetWidget()->GetNativeWindow(),
                                                             {ui::EventType::kMousePressed, ui::EventType::kKeyPressed, ui::EventType::kKeyReleased});
  }
  void TearDownOnMainThread() override {
    monitor_.reset();
    BrowserKeysTest::TearDownOnMainThread();
  }

  // The presses and keys that came to the browser, and what is under the pointer: for the message of a failure.
  struct Heard : ui::EventObserver {
    void OnEvent(const ui::Event& event) override {
      if (event.IsKeyEvent())
        base::StringAppendF(&text, "%s %d%s; ", event.type() == ui::EventType::kKeyPressed ? "key" : "up", event.AsKeyEvent()->key_code(), event.AsKeyEvent()->is_repeat() ? " repeat" : "");
      else
        base::StringAppendF(&text, "press %s click %d; ", event.AsMouseEvent()->root_location().ToString().c_str(), event.AsMouseEvent()->GetClickCount());
    }
    std::string text;
  };
  std::string Seen() {
    POINT pointer = {};
    ::GetCursorPos(&pointer);
    const HWND mine = views::HWNDForWidget(browser_view().GetWidget()), under = ::GetAncestor(::WindowFromPoint(pointer), GA_ROOT);
    DWORD process = 0;
    ::GetWindowThreadProcessId(under, &process);
    views::View* const root = browser_view().GetWidget()->GetRootView();
    gfx::Point at = display::Screen::Get()->GetCursorScreenPoint();
    views::View::ConvertPointFromScreen(root, &at);
    views::View* const hit = root->GetEventHandlerForPoint(at);
    return base::StringPrintf("window %s, in front: %s; under the pointer: %s (%s process), a view named [%s]; field %d; heard: %s", window_bounds().ToString().c_str(),
                              ::GetForegroundWindow() == mine ? "it" : "another", under == mine ? "it" : "another window", process == ::GetCurrentProcessId() ? "this" : "another",
                              hit ? base::UTF16ToUTF8(std::u16string(hit->GetViewAccessibility().GetCachedName())).c_str() : "none", Field() != nullptr, heard_.text.c_str());
  }

  // A page that notes its keys and the presses on it, with a text box that has the keyboard.
  static GURL PageURL(std::string_view title) {
    return GURL(base::StrCat({"data:text/html,<title>", title, "</title><body style=\"margin:0;height:100vh\"><textarea id=t></textarea>"
        "<script>window.log=[];window.downs=0;for(const n of ['keydown','keyup'])addEventListener(n,e=>log.push(n+':'+e.key));addEventListener('mousedown',()=>downs++);t.focus()</script>"}));
  }
  void OpenPage(std::string_view title = "one") {
    ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), PageURL(title)));
    page()->Focus();
    ASSERT_TRUE(content::ExecJs(page(), "t.focus()"));
  }
  static int Downs(content::WebContents* contents) { return content::EvalJs(contents, "downs").ExtractInt(); }
  // Letters typed now go to `contents` and nowhere else.
  void ExpectPageHasKeys(content::WebContents* contents, BrowserWindowInterface* window = nullptr) {
    ASSERT_TRUE(content::ExecJs(contents, "log=[]"));
    for (const ui::KeyboardCode key : {ui::VKEY_O, ui::VKEY_K})
      ASSERT_TRUE(ui_test_utils::SendKeyPressSync(window ? window : browser(), key, false, false, false, false));
    const auto typed = [&] { return content::EvalJs(contents, "log.filter(k=>k.startsWith('keydown:')).map(k=>k.slice(8)).join('')").ExtractString(); };
    EXPECT_TRUE(Soon([&] { return typed() == "ok"; })) << "the page was given: " << typed();
  }

  // (`window`: this test's own when none is named)
  BrowserWindowInterface* Of(BrowserWindowInterface* window) { return window ? window : browser(); }
  BrowserView& ViewOf(BrowserWindowInterface* window) { return *BrowserView::GetBrowserViewForBrowser(Of(window)); }
  views::View* RowView(int index, BrowserWindowInterface* window = nullptr) {
    views::test::RunScheduledLayout(&ViewOf(window));
    auto* region = static_cast<BaseTabStripRegionView*>(ViewOf(window).tab_strip_view());
    return region->root_node_for_testing()->GetNodeForHandle(Of(window)->GetTabStripModel()->GetTabAtIndex(index)->GetHandle())->view();
  }
  static gfx::Point TitlePoint(const gfx::Rect& row) { return {row.x() + 60, row.CenterPoint().y()}; }
  gfx::Point RowPoint(int index, BrowserWindowInterface* window = nullptr) { return TitlePoint(RowView(index, window)->GetBoundsInScreen()); }
  // What a press at `screen` is to the window: HTCAPTION moves and maximizes it.
  int HitTest(gfx::Point screen, BrowserWindowInterface* window = nullptr) {
    views::NonClientView* const frame = ViewOf(window).GetWidget()->non_client_view();
    views::View::ConvertPointFromScreen(frame, &screen);
    return frame->NonClientHitTest(screen);
  }
  gfx::Point EmptySidebar(BrowserWindowInterface* window = nullptr) {
    const int last = Of(window)->GetTabStripModel()->count() - 1;
    const gfx::Point at(ViewOf(window).tab_strip_view()->GetBoundsInScreen().CenterPoint().x(), RowView(last, window)->GetBoundsInScreen().bottom() + 60);
    EXPECT_EQ(HitTest(at, window), HTCAPTION) << "not empty sidebar: " << at.ToString();
    return at;
  }
  gfx::Point Header(BrowserWindowInterface* window = nullptr) {
    const gfx::Rect sidebar = ViewOf(window).tab_strip_view()->GetBoundsInScreen();
    for (int x = 12; x < sidebar.width() - 12; x += 4) {
      const gfx::Point at = sidebar.origin() + gfx::Vector2d(x, 14);
      if (HitTest(at, window) == HTCAPTION) return at;
    }
    ADD_FAILURE() << "the header has no part that moves the window";
    return sidebar.origin() + gfx::Vector2d(40, 14);
  }
  static views::View* FindByPrefix(views::View* view, std::u16string_view prefix) {
    if (view->GetVisible() && !view->bounds().IsEmpty() && view->GetViewAccessibility().GetCachedName().starts_with(prefix)) return view;
    for (views::View* child : view->children())
      if (child->GetVisible())
        if (views::View* found = FindByPrefix(child, prefix)) return found;
    return nullptr;
  }

  void MoveTo(gfx::Point at) {
    ASSERT_TRUE(ui_controls::SendMouseMove(at.x(), at.y()));
    ASSERT_TRUE(Soon([&] {
      const gfx::Vector2d off = display::Screen::Get()->GetCursorScreenPoint() - at;
      return std::abs(off.x()) <= 2 && std::abs(off.y()) <= 2;
    }));
    Pause(base::Milliseconds(30));
  }
  static void Button(int state) { ASSERT_TRUE(ui_controls::SendMouseEvents(ui_controls::LEFT, state)); }
  // `times` clicks at `at`, one right after another.
  void Click(gfx::Point at, int times = 1) {
    MoveTo(at);
    if (times == 1) {
      Button(ui_controls::DOWN | ui_controls::UP);
    } else {
      // All at once: Button waits until the browser has handled the click, and on a busy computer the next one is then too late to go on it.
      std::vector<INPUT> clicks(times * 2, INPUT{.type = INPUT_MOUSE});
      for (size_t i = 0; i < clicks.size(); ++i) clicks[i].mi.dwFlags = i % 2 ? MOUSEEVENTF_LEFTUP : MOUSEEVENTF_LEFTDOWN;
      ::SendInput(static_cast<UINT>(clicks.size()), clicks.data(), sizeof(INPUT));
    }
    Pause(base::Milliseconds(100));
  }
  // So that the next click does not go on the ones before it.
  void LetClicksExpire() { Pause(views::GetDoubleClickInterval() + base::Milliseconds(150)); }
  // A drag with the left button, sent from another thread a little at a time: Windows moves a window in a loop of its own, which the test's tasks do not run in.
  void DragFrom(gfx::Point from, gfx::Vector2d by) {
    MoveTo(from);
    POINT start = {};
    ASSERT_TRUE(::GetCursorPos(&start));
    const float scale = display::Screen::Get()->GetDisplayNearestPoint(from).device_scale_factor();
    const POINT end = {start.x + static_cast<LONG>(by.x() * scale), start.y + static_cast<LONG>(by.y() * scale)};
    base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock()}, base::BindOnce(&SendDrag, start, end));
  }
  static void SendDrag(POINT start, POINT end) {
    const auto send = [](DWORD button, LONG x, LONG y) {
      INPUT input = {.type = INPUT_MOUSE};
      input.mi.dx = ::MulDiv(x - ::GetSystemMetrics(SM_XVIRTUALSCREEN), 65535, ::GetSystemMetrics(SM_CXVIRTUALSCREEN) - 1);
      input.mi.dy = ::MulDiv(y - ::GetSystemMetrics(SM_YVIRTUALSCREEN), 65535, ::GetSystemMetrics(SM_CYVIRTUALSCREEN) - 1);
      input.mi.dwFlags = button | MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
      ::SendInput(1, &input, sizeof(input));
    };
    send(MOUSEEVENTF_LEFTDOWN, start.x, start.y);
    // (Chrome hands Windows a press on the title bar at the pointer's first move: the window follows from where that move went)
    constexpr LONG kNudge = 3;
    for (int step = 0; step <= 4; ++step) {
      base::PlatformThread::Sleep(base::Milliseconds(100));
      send(0, start.x + kNudge + (end.x - start.x) * step / 4, start.y + (end.y - start.y) * step / 4);
    }
    base::PlatformThread::Sleep(base::Milliseconds(100));
    send(MOUSEEVENTF_LEFTUP, end.x + kNudge, end.y);
  }
  // The window has been moved by `by` from `before`.
  bool MovedBy(const gfx::Rect& before, gfx::Vector2d by, BrowserWindowInterface* window = nullptr) {
    return Soon([&] {
      const gfx::Vector2d off = BoundsOfWindow(window).origin() - (before.origin() + by);
      return std::abs(off.x()) <= 2 && std::abs(off.y()) <= 2;
    });
  }
  gfx::Rect BoundsOfWindow(BrowserWindowInterface* window) { return ViewOf(window).GetWidget()->GetWindowBoundsInScreen(); }

  // A double click and a drag on empty sidebar and on the header do to `window` what they do to a title bar, and a double click on a row nothing.
  void ExpectTheSidebarActsAsATitleBar(BrowserWindowInterface* window) {
    ui::BaseWindow* const frame = Of(window)->GetWindow();
    for (const bool header : {false, true}) {
      SCOPED_TRACE(header ? "the header" : "empty sidebar");
      const auto at = [&] { return header ? Header(window) : EmptySidebar(window); };
      LetClicksExpire();
      Click(at(), 2);
      ASSERT_TRUE(Soon([&] { return frame->IsMaximized(); })) << "a double click did not maximize";
      Pause(base::Milliseconds(400));
      LetClicksExpire();
      Click(at(), 2);
      ASSERT_TRUE(Soon([&] { return !frame->IsMaximized(); })) << "a double click did not restore";
      Pause(base::Milliseconds(400));
      LetClicksExpire();
      const gfx::Rect before = BoundsOfWindow(window);
      DragFrom(at(), {40, 30});
      EXPECT_TRUE(MovedBy(before, {40, 30}, window)) << "a drag: " << before.ToString() << " -> " << BoundsOfWindow(window).ToString();
      Pause(base::Milliseconds(300));
    }
    LetClicksExpire();
    const gfx::Rect before = BoundsOfWindow(window);
    Click(RowPoint(1, window), 2);
    Pause(base::Milliseconds(400));
    EXPECT_FALSE(frame->IsMaximized()) << "a double click on a row";
    EXPECT_EQ(BoundsOfWindow(window), before);
    if (Field(window)) ASSERT_TRUE(ui_test_utils::SendKeyPressSync(Of(window), ui::VKEY_ESCAPE, false, false, false, false));
    EXPECT_TRUE(Soon([&] { return !Field(window); }));
  }
  // The first press closes the last of three tabs, by its close button; the second lands on what is empty sidebar by then: the window stays as it is.
  void ExpectNoMaximizeFromACloseButton(BrowserWindowInterface* window) {
    const gfx::Rect before = BoundsOfWindow(window);
    LetClicksExpire();
    MoveTo(RowPoint(2, window));
    views::View* close = nullptr;
    ASSERT_TRUE(Soon([&] { close = FindByName(RowView(2, window), u"Close"); return close != nullptr; }));
    const gfx::Point at = close->GetBoundsInScreen().CenterPoint();
    MoveTo(at);
    Button(ui_controls::DOWN | ui_controls::UP);
    ASSERT_TRUE(Soon([&] { return Of(window)->GetTabStripModel()->count() == 2; }));
    views::test::RunScheduledLayout(&ViewOf(window));
    ASSERT_EQ(HitTest(at, window), HTCAPTION) << "the second press is not on empty sidebar";
    Button(ui_controls::DOWN | ui_controls::UP);
    Pause(base::Milliseconds(800));
    EXPECT_FALSE(Of(window)->GetWindow()->IsMaximized());
    EXPECT_EQ(BoundsOfWindow(window), before);
  }

  // The open field of `window`, if one is on screen.
  views::Textfield* Field(BrowserWindowInterface* window = nullptr) {
    views::View* const found = FindByName(BrowserView::GetBrowserViewForBrowser(window ? window : browser()), u"Tab name");
    return found ? views::AsViewClass<views::Textfield>(found) : nullptr;
  }
  // What a rename that did not begin, or did not last, looks like: said when a test waits for one in vain.
  std::string RenameState() {
    HWND front = ::GetForegroundWindow();
    wchar_t title[200] = {};
    ::GetWindowText(front, title, 200);
    DWORD process = 0;
    ::GetWindowThreadProcessId(front, &process);
    views::View* const focused = browser_view().GetFocusManager()->GetFocusedView();
    return base::StrCat({"active tab ", base::UTF16ToUTF8(page()->GetTitle()), ", renaming ", IsRenamingTab(model()->GetActiveTab()) ? "yes" : "no", ", field ", Field() ? (Field()->HasFocus() ? "with the keyboard" : "without the keyboard") : "none",
                         ", keyboard on ", focused ? focused->GetClassName() : "nothing", ", window ", browser_view().GetWidget()->IsActive() ? "active" : "not active", ", in front: ", base::WideToUTF8(title),
                         process == ::GetCurrentProcessId() ? " (this program)" : " (another program)"});
  }
  bool FieldOpen(int index) { return IsRenamingTab(model()->GetTabAtIndex(index)) && Field() && Field()->HasFocus(); }
  // A double click on the row of the tab at `index`, and the field that it opens.
  void Rename(int index) {
    LetClicksExpire();
    heard_.text.clear();
    Click(RowPoint(index), 2);
    ASSERT_TRUE(Soon([&] { return FieldOpen(index); })) << "no field on the row of tab " << index << "; " << Seen();
  }
  Heard heard_;
  std::unique_ptr<views::EventMonitor> monitor_;
  bool Saved(content::WebContents* contents, std::u16string_view name) {
    return Soon([&] { return !Field() && PinName(contents) == name; });
  }
  // A key pressed or let go as the computer's own keyboard sends it: pressed again while it is down, it is a repeat.
  static void SendKey(WORD code, bool up) {
    INPUT input = {.type = INPUT_KEYBOARD};
    input.ki.wVk = code;
    input.ki.wScan = static_cast<WORD>(::MapVirtualKeyW(code, MAPVK_VK_TO_VSC));
    input.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    ASSERT_EQ(::SendInput(1, &input, sizeof(input)), 1u);
  }
  // A second window of the same Profile, opened as a person opens one (Ctrl+N: it is given the pins and their folders), to the left of this one or
  // to its right, overlapping: each wide enough for a field on its rows, and the left one's sidebar clear of the right one.
  BrowserWindowInterface* SecondWindow(bool on_the_left) {
    ui_test_utils::BrowserCreatedObserver opened;
    EXPECT_TRUE(ui_test_utils::SendKeyPressSync(browser(), ui::VKEY_N, true, false, false, false));
    BrowserWindowInterface* const other = opened.Wait();
    const gfx::Rect work = display::Screen::Get()->GetPrimaryDisplay().work_area();
    const int width = std::min(900, work.width() * 7 / 10), height = std::min(700, work.height() - 20);
    const gfx::Rect left(work.x(), work.y() + 10, width, height), right(work.right() - width, work.y() + 10, width, height);
    other->GetWindow()->SetBounds(on_the_left ? left : right);
    browser()->GetWindow()->SetBounds(on_the_left ? right : left);
    EXPECT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
    return other;
  }
  // A folder sorted by name with the pins b, c and d, none of them loaded, each with its name as its page's title.
  void AddSortedFolder() {
    embedded_test_server()->RegisterRequestHandler(base::BindRepeating([](const net::test_server::HttpRequest& request) -> std::unique_ptr<net::test_server::HttpResponse> {
      auto response = std::make_unique<net::test_server::BasicHttpResponse>();
      response->set_content_type("text/html");
      response->set_content(base::StrCat({"<title>", request.relative_url.substr(1), "</title>"}));
      return response;
    }));
    ASSERT_TRUE(embedded_test_server()->Start());
    PrefService* const prefs = browser()->GetProfile()->GetPrefs();
    base::DictValue folders = prefs->GetDict(kSidebarFoldersPref).Clone();
    const std::optional<std::string> folder = CreateSidebarFolder(folders, prefs->GetDict(kWorkspaceRegistryPref), ActiveSpace(browser()), u"Sorted");
    ASSERT_TRUE(folder);
    for (auto& value : *folders.FindList("folders"))
      if (*value.GetDict().FindString("id") == *folder) WriteFolderSort(value.GetDict(), FolderSort::kNameAsc);
    prefs->SetDict(kSidebarFoldersPref, std::move(folders));
    std::vector<SpaceTabSpec> pins;
    for (const char* name : {"b", "c", "d"}) {
      SpaceTabSpec spec;
      spec.identity = name;
      spec.url = embedded_test_server()->GetURL(base::StrCat({"/", name})).spec();
      spec.title = name;
      spec.folder = *folder;
      spec.pinned = true;
      pins.push_back(std::move(spec));
    }
    AddUnloadedSpaceTabs(browser(), pins, ActiveSpace(browser()));
    ASSERT_TRUE(Soon([&] { return PinRow(u"b") && PinRow(u"c") && PinRow(u"d"); }));
  }
  // The spoken names of what shows in the sidebar's width of `view`, for the message of a failure.
  static std::string Names(views::View* view) {
    std::string names;
    std::vector<views::View*> views{view};
    while (!views.empty()) {
      views::View* const next = views.back();
      views.pop_back();
      if (!next->GetVisible() || next->bounds().IsEmpty()) continue;
      const std::u16string name(next->GetViewAccessibility().GetCachedName());
      if (!name.empty()) names += base::UTF16ToUTF8(name) + " | ";
      for (views::View* child : next->children()) views.push_back(child);
    }
    return names;
  }
  views::View* PinRow(std::u16string_view name, BrowserWindowInterface* window = nullptr) {
    BrowserView* const view = BrowserView::GetBrowserViewForBrowser(window ? window : browser());
    views::test::RunScheduledLayout(view);
    return FindByName(view, u"Open pin: " + std::u16string(name));
  }
  content::WebContents* TabTitled(std::u16string_view title) {
    for (int i = 0; i < model()->count(); ++i)
      if (model()->GetWebContentsAt(i)->GetTitle() == title) return model()->GetWebContentsAt(i);
    return nullptr;
  }
  // The button held down for longer than the folders' rows are held by their clock.
  void LongPress(gfx::Point at) {
    MoveTo(at);
    Button(ui_controls::DOWN);
    Pause(base::Milliseconds(1300));
    Button(ui_controls::UP);
  }
  // A click near the start of the name in the open field, and a letter: the letter goes in front of the name, which was not replaced.
  void ExpectAClickPutsTheCaret(content::WebContents* contents) {
    const std::u16string name(Field()->GetText());
    const gfx::Rect field = Field()->GetBoundsInScreen();
    Click({field.x() + 2, field.CenterPoint().y()});
    ASSERT_TRUE(Field() && Field()->HasFocus()) << "the click in the name ended the rename";
    Type("q");
    EXPECT_EQ(std::u16string(Field()->GetText()), u"q" + name);
    Press(ui::VKEY_RETURN);
    EXPECT_TRUE(Saved(contents, u"q" + name)) << PinName(contents);
  }
};

IN_PROC_BROWSER_TEST_F(RowRenameTest, TabSavesAndEscapeLeavesTheOldName) {
  OpenPage();
  content::WebContents* const contents = page();
  ASSERT_NO_FATAL_FAILURE(Rename(0));
  Type("first");
  Press(ui::VKEY_TAB);
  EXPECT_TRUE(Saved(contents, u"first")) << PinName(contents);
  ExpectPageHasKeys(contents);
  EXPECT_EQ(content::EvalJs(contents, "log.some(k=>k.endsWith(':Tab'))"), false);
  ASSERT_NO_FATAL_FAILURE(Rename(0));
  Type("other");
  Press(ui::VKEY_ESCAPE);
  EXPECT_TRUE(Saved(contents, u"first")) << PinName(contents);
  ExpectPageHasKeys(contents);
  EXPECT_EQ(content::EvalJs(contents, "log.some(k=>k.endsWith(':Escape'))"), false);
}

// The click that ends a rename saves and does its own work.
IN_PROC_BROWSER_TEST_F(RowRenameTest, AClickInThePageOrOnAnotherRowSavesAndDoesItsWork) {
  OpenPage();
  AddTab(PageURL("two").spec());
  content::WebContents* const first = model()->GetWebContentsAt(0);
  content::WebContents* const second = model()->GetWebContentsAt(1);
  ASSERT_TRUE(content::WaitForLoadStop(second));
  ASSERT_NO_FATAL_FAILURE(Rename(0));
  Type("page");
  LetClicksExpire();
  const int downs = Downs(first);
  Click(first->GetViewBounds().CenterPoint());
  EXPECT_TRUE(Saved(first, u"page")) << PinName(first);
  EXPECT_TRUE(Soon([&] { return Downs(first) == downs + 1; })) << "the page was not clicked";
  ExpectPageHasKeys(first);

  ASSERT_NO_FATAL_FAILURE(Rename(0));
  Type("row");
  LetClicksExpire();
  Click(RowPoint(1));
  EXPECT_TRUE(Saved(first, u"row")) << PinName(first);
  EXPECT_TRUE(Soon([&] { return page() == second; })) << "the other tab did not come to the front";
  ExpectPageHasKeys(second);
  EXPECT_EQ(PinName(second), u"");
}

// Empty sidebar and the header's gaps move the window: a press there saves too, and still drags.
IN_PROC_BROWSER_TEST_F(RowRenameTest, EmptySidebarAndTheHeaderSaveAndStillMoveTheWindow) {
  OpenPage();
  content::WebContents* const contents = page();
  for (const bool header : {false, true}) {
    SCOPED_TRACE(header ? "the header" : "empty sidebar");
    // With no field open a drag there moves the window.
    const gfx::Rect start = window_bounds();
    DragFrom(header ? Header() : EmptySidebar(), {40, 30});
    ASSERT_TRUE(MovedBy(start, {40, 30})) << "no field: " << start.ToString() << " -> " << window_bounds().ToString();
    Pause(base::Milliseconds(300));
    const std::u16string clicked = header ? u"clickb" : u"clicka";
    ASSERT_NO_FATAL_FAILURE(Rename(0));
    Type(base::UTF16ToUTF8(clicked));
    LetClicksExpire();
    Click(header ? Header() : EmptySidebar());
    EXPECT_TRUE(Saved(contents, clicked)) << PinName(contents);
    ExpectPageHasKeys(contents);

    const std::u16string dragged = header ? u"dragb" : u"draga";
    ASSERT_NO_FATAL_FAILURE(Rename(0));
    Type(base::UTF16ToUTF8(dragged));
    LetClicksExpire();
    const gfx::Rect before = window_bounds();
    DragFrom(header ? Header() : EmptySidebar(), {60, 40});
    EXPECT_TRUE(Saved(contents, dragged)) << PinName(contents);
    EXPECT_TRUE(MovedBy(before, {60, 40})) << before.ToString() << " -> " << window_bounds().ToString();
    Pause(base::Milliseconds(300));
    ExpectPageHasKeys(contents);
  }
}

IN_PROC_BROWSER_TEST_F(RowRenameTest, TheSpaceTitleAndTheAddressSaveAndStillWork) {
  OpenPage();
  content::WebContents* const contents = page();
  views::View* const title = browser_view().GetViewByID(kSpaceTitleRowViewId);
  ASSERT_TRUE(title && title->IsDrawn());

  ASSERT_NO_FATAL_FAILURE(Rename(0));
  Type("title");
  LetClicksExpire();
  const gfx::Rect row = title->GetBoundsInScreen();
  Click({row.x() + 40, row.CenterPoint().y() + 2});
  EXPECT_TRUE(Saved(contents, u"title")) << PinName(contents);
  ExpectPageHasKeys(contents);

  // The "..." at its end opens the Space's menu.
  ASSERT_NO_FATAL_FAILURE(Rename(0));
  Type("menu");
  LetClicksExpire();
  Click({row.right() - 18, row.CenterPoint().y() + 2});
  EXPECT_TRUE(Saved(contents, u"menu")) << PinName(contents);
  EXPECT_TRUE(Soon([] { return views::MenuController::GetActiveInstance() != nullptr; })) << "no menu of the Space";
  Press(ui::VKEY_ESCAPE);
  EXPECT_TRUE(Soon([] { return views::MenuController::GetActiveInstance() == nullptr; }));

  ASSERT_NO_FATAL_FAILURE(Rename(0));
  Type("address");
  LetClicksExpire();
  views::View* const address = FindByPrefix(&browser_view(), u"Address, ");
  ASSERT_TRUE(address);
  Click(address->GetBoundsInScreen().CenterPoint());
  EXPECT_TRUE(Saved(contents, u"address")) << PinName(contents);
  EXPECT_TRUE(Soon([&] { return IsCommandBarOpen(browser()); })) << "the address did not open the command bar";
  Press(ui::VKEY_ESCAPE);
  EXPECT_TRUE(Soon([&] { return !IsCommandBarOpen(browser()); }));
  ExpectPageHasKeys(contents);
}

IN_PROC_BROWSER_TEST_F(RowRenameTest, AClickInAnotherWindowSaves) {
  OpenPage();
  content::WebContents* const contents = page();
  const gfx::Rect work = display::Screen::Get()->GetPrimaryDisplay().work_area();
  const int width = std::min(800, work.width() * 7 / 10);
  browser()->GetWindow()->SetBounds({work.x(), work.y() + 10, width, std::min(700, work.height() - 20)});
  BrowserWindowInterface* const other = CreateBrowser(browser()->GetProfile());
  other->GetWindow()->SetBounds({work.right() - width, work.y() + 10, width, std::min(700, work.height() - 20)});
  content::WebContents* const shown = other->GetTabStripModel()->GetActiveWebContents();
  ASSERT_TRUE(content::NavigateToURL(shown, PageURL("other")));
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  ASSERT_NO_FATAL_FAILURE(Rename(0));
  Type("away");
  LetClicksExpire();
  const int downs = Downs(shown);
  ASSERT_FALSE(window_bounds().Contains(shown->GetViewBounds().CenterPoint()));
  Click(shown->GetViewBounds().CenterPoint());
  EXPECT_TRUE(Saved(contents, u"away")) << PinName(contents);
  EXPECT_TRUE(Soon([&] { return other->GetWindow()->IsActive(); }));
  EXPECT_TRUE(Soon([&] { return Downs(shown) == downs + 1; })) << "the other window's page was not clicked";
  ExpectPageHasKeys(shown, other);
  // The first window was not brought forward again, and its page has the keyboard when the person returns to it.
  Pause(base::Milliseconds(300));
  EXPECT_TRUE(other->GetWindow()->IsActive());
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  ExpectPageHasKeys(contents);
}

// A click and a double click right after it, or a third click: the whole name stays selected, for the first letter to replace.
IN_PROC_BROWSER_TEST_F(RowRenameTest, TheClicksThatOpenedTheFieldLeaveTheNameSelected) {
  OpenPage("a long enough name");
  content::WebContents* const contents = page();
  const gfx::Point title = RowPoint(0);
  const gfx::Point icon(RowBounds(0).x() + 14, title.y());
  // Return saves `letter` alone when it replaced the whole name.
  const auto replaces = [&](std::string_view letter) {
    Type(letter);
    Press(ui::VKEY_RETURN);
    EXPECT_TRUE(Saved(contents, base::UTF8ToUTF16(letter))) << PinName(contents);
  };

  LetClicksExpire();
  Click(title);
  Pause(base::Milliseconds(100));
  Click(title, 2);
  ASSERT_TRUE(Soon([&] { return FieldOpen(0); }));
  {
    SCOPED_TRACE("a click, then a double click");
    replaces("x");
  }
  {
    SCOPED_TRACE("a third click once the field is there");
    ASSERT_NO_FATAL_FAILURE(Rename(0));
    Button(ui_controls::DOWN | ui_controls::UP);
    Pause(base::Milliseconds(100));
    replaces("y");
  }
  for (const gfx::Point at : {title, icon}) {
    SCOPED_TRACE(at == icon ? "three clicks on the icon" : "three clicks on the title");
    LetClicksExpire();
    Click(at, 3);
    ASSERT_TRUE(Soon([&] { return FieldOpen(0); }));
    Pause(base::Milliseconds(200));
    ASSERT_TRUE(FieldOpen(0));
    replaces(at == icon ? "w" : "z");
  }
}

// The key that ended the rename goes on being held: the page, which has the keyboard again, gets neither its repeats nor its release.
IN_PROC_BROWSER_TEST_F(RowRenameTest, TheKeyThatEndedARenameStaysFromThePage) {
  ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), GURL("data:text/html,<title>form</title><form onsubmit=\"sent++;return false\"><input id=i></form>"
      "<script>window.sent=0;window.log=[];for(const n of ['keydown','keyup'])addEventListener(n,e=>log.push(n+':'+e.key+(e.repeat?' repeated':'')));i.focus()</script>")));
  content::WebContents* const contents = page();
  contents->Focus();
  ASSERT_TRUE(content::ExecJs(contents, "i.focus()"));
  const auto log = [&] { return content::EvalJs(contents, "log.join(', ')").ExtractString(); };
  heard_.text.clear();
  SendKey(VK_RETURN, false);
  Pause(base::Milliseconds(200));
  SendKey(VK_RETURN, false);
  Pause(base::Milliseconds(200));
  SendKey(VK_RETURN, true);
  ASSERT_TRUE(Soon([&] { return content::EvalJs(contents, "sent===2 && log.includes('keydown:Enter repeated')") == true; }))
      << log() << "; sent " << content::EvalJs(contents, "sent").ExtractInt() << "; heard: " << heard_.text;
  for (const WORD code : {VK_RETURN, VK_TAB, VK_ESCAPE}) {
    SCOPED_TRACE(code == VK_RETURN ? "Return" : code == VK_TAB ? "Tab" : "Escape");
    ASSERT_NO_FATAL_FAILURE(Rename(0));
    Type("a");
    ASSERT_TRUE(content::ExecJs(contents, "log=[];sent=0"));
    {
      // (also when the test stops here: no key is left down)
      const base::ScopedClosureRunner release(base::BindOnce(&SendKey, code, true));
      SendKey(code, false);
      ASSERT_TRUE(Soon([&] { return !Field(); }));
      Pause(base::Milliseconds(100));
      for (int repeat = 0; repeat < 5; ++repeat) {
        SendKey(code, false);
        Pause(base::Milliseconds(40));
      }
    }
    Pause(base::Milliseconds(400));
    EXPECT_EQ(log(), "") << "what the page was given";
    EXPECT_EQ(content::EvalJs(contents, "sent"), 0) << "the form was sent";
    EXPECT_EQ(content::EvalJs(contents, "document.activeElement.id"), "i");
  }
  // The next press of Return is the page's.
  ASSERT_TRUE(content::ExecJs(contents, "log=[];sent=0;i.focus()"));
  Press(ui::VKEY_RETURN);
  EXPECT_TRUE(Soon([&] { return content::EvalJs(contents, "sent===1 && log.includes('keyup:Enter')") == true; })) << log();
}

// A page that is still loading and takes the focus, and a pin that is not loaded, whose page takes it once the first click has loaded it: the field keeps the keyboard.
IN_PROC_BROWSER_TEST_F(RowRenameTest, APageThatTakesTheFocusLeavesTheFieldTheKeyboard) {
  net::test_server::ControllableHttpResponse loading(embedded_test_server(), "/loading");
  net::test_server::ControllableHttpResponse pin(embedded_test_server(), "/pin");
  ASSERT_TRUE(embedded_test_server()->Start());
  const std::string padding(4096, ' ');
  const std::string script = "<input id=i autofocus><script>window.tries=0;window.keys='';addEventListener('keydown',e=>keys+=e.key);"
                             "setInterval(()=>{++tries;window.focus();i.blur();i.focus()},50)</script>";
  ui_test_utils::NavigateToURLWithDisposition(browser(), embedded_test_server()->GetURL("/loading"), WindowOpenDisposition::kCurrentTab, ui_test_utils::BROWSER_TEST_NO_WAIT);
  loading.WaitForRequest();
  loading.Send(net::HTTP_OK, "text/html", "<title>Loading</title>" + script + padding);
  ASSERT_TRUE(Soon([&] { return page()->GetTitle() == u"Loading"; }));
  content::WebContents* const first = page();
  ASSERT_NO_FATAL_FAILURE(Rename(0));
  const int tries = content::EvalJs(first, "tries").ExtractInt();
  for (const char letter : std::string_view("keeps")) {
    first->Focus();  // (the page given the focus, as a navigation of its own would: a script alone does not take it from the sidebar)
    Pause(base::Milliseconds(150));
    Type(std::string_view(&letter, 1));
    EXPECT_TRUE(FieldOpen(0)) << "after " << letter;
  }
  EXPECT_TRUE(first->IsLoading());
  EXPECT_GT(content::EvalJs(first, "tries").ExtractInt(), tries + 5);
  Press(ui::VKEY_RETURN);
  EXPECT_TRUE(Saved(first, u"keeps")) << PinName(first);
  EXPECT_EQ(content::EvalJs(first, "keys"), "");
  loading.Done();

  SpaceTabSpec spec;
  spec.identity = "pin";
  spec.url = embedded_test_server()->GetURL("/pin").spec();
  spec.title = "Unloaded";
  spec.pinned = true;
  AddUnloadedSpaceTabs(browser(), {spec}, ActiveSpace(browser()));
  ASSERT_TRUE(Soon([&] { return model()->IsTabPinned(0); }));
  content::WebContents* const pinned = model()->GetWebContentsAt(0);
  ASSERT_TRUE(IsStashed(pinned));
  ASSERT_NO_FATAL_FAILURE(Rename(0));
  pin.WaitForRequest();  // the first click opened it
  pin.Send(net::HTTP_OK, "text/html", "<title>Loaded</title><input id=i autofocus><script>window.keys='';addEventListener('keydown',e=>keys+=e.key)</script>" + padding);
  pin.Done();
  ASSERT_TRUE(Soon([&] { return !pinned->IsLoading() && pinned->GetTitle() == u"Loaded"; }));
  Pause(base::Milliseconds(700));
  EXPECT_TRUE(FieldOpen(0)) << "the loaded page took the keyboard";
  Type("mine");
  Press(ui::VKEY_RETURN);
  EXPECT_TRUE(Saved(pinned, u"mine")) << PinName(pinned);
  EXPECT_EQ(content::EvalJs(pinned, "keys"), "");
}

// The name just saved moves its row in a folder sorted by name: the click that ended the rename still opens the pin it was on.
IN_PROC_BROWSER_TEST_F(RowRenameTest, AClickOnAPinOfASortedFolderOpensThatPin) {
  ASSERT_NO_FATAL_FAILURE(AddSortedFolder());
  content::WebContents* const b = TabTitled(u"b");
  content::WebContents* const d = TabTitled(u"d");
  ASSERT_TRUE(b && d);
  LetClicksExpire();
  Click(TitlePoint(PinRow(u"b")->GetBoundsInScreen()), 2);
  ASSERT_TRUE(Soon([&] { return IsRenamingTab(model()->GetActiveTab()) && Field() && Field()->HasFocus(); })) << RenameState();
  ASSERT_EQ(page(), b);
  Type("z");
  LetClicksExpire();
  Click(TitlePoint(PinRow(u"d")->GetBoundsInScreen()));
  EXPECT_TRUE(Saved(b, u"z")) << PinName(b);
  EXPECT_TRUE(Soon([&] { return page() == d; })) << "the pin clicked did not open: " << page()->GetTitle();
  // The folder took the new order afterwards.
  EXPECT_TRUE(Soon([&] {
    views::View *c_row = PinRow(u"c"), *d_row = PinRow(u"d"), *z_row = PinRow(u"z");
    return c_row && d_row && z_row && c_row->GetBoundsInScreen().y() < d_row->GetBoundsInScreen().y() && d_row->GetBoundsInScreen().y() < z_row->GetBoundsInScreen().y();
  }));
}

// The same with the button held down for long, in this window and in another one that shows the folder.
IN_PROC_BROWSER_TEST_F(RowRenameTest, ALongPressOnAPinOfASortedFolderOpensThatPin) {
  ASSERT_NO_FATAL_FAILURE(AddSortedFolder());
  content::WebContents* const b = TabTitled(u"b");
  content::WebContents* const d = TabTitled(u"d");
  ASSERT_TRUE(b && d);
  LetClicksExpire();
  Click(TitlePoint(PinRow(u"b")->GetBoundsInScreen()), 2);
  ASSERT_TRUE(Soon([&] { return IsRenamingTab(model()->GetActiveTab()) && Field() && Field()->HasFocus(); })) << RenameState();
  Type("z");
  LetClicksExpire();
  LongPress(TitlePoint(PinRow(u"d")->GetBoundsInScreen()));
  EXPECT_TRUE(Saved(b, u"z")) << PinName(b);
  EXPECT_TRUE(Soon([&] { return page() == d; })) << "this window: the pin pressed did not open: " << page()->GetTitle();

  // The name of d, saved by a press in the other window, takes it above c, which is what is pressed there.
  BrowserWindowInterface* const other = SecondWindow(/*on_the_left=*/true);
  ASSERT_TRUE(Soon([&] { return PinRow(u"c", other) != nullptr; })) << "the folder does not show in the other window, which has: " << Names(&ViewOf(other));
  ASSERT_TRUE(Soon([&] { return PinRow(u"d") != nullptr; }));
  LetClicksExpire();
  Click(TitlePoint(PinRow(u"d")->GetBoundsInScreen()), 2);
  ASSERT_TRUE(Soon([&] { return IsRenamingTab(model()->GetActiveTab()) && Field() && Field()->HasFocus(); })) << RenameState();
  Type("a");
  LetClicksExpire();
  const gfx::Point c = TitlePoint(PinRow(u"c", other)->GetBoundsInScreen());
  ASSERT_FALSE(window_bounds().Contains(c)) << "the other window's row is under this window";
  LongPress(c);
  EXPECT_TRUE(Saved(d, u"a")) << PinName(d);
  content::WebContents* shown = nullptr;
  EXPECT_TRUE(Soon([&] {
    shown = other->GetTabStripModel()->GetActiveWebContents();
    return shown->GetTitle() == u"c";
  })) << "other window: the pin pressed did not open: " << shown->GetTitle();
}

// Windows maximizes a window for a double click where it is moved: none on a row is one.
IN_PROC_BROWSER_TEST_F(RowRenameTest, ADoubleClickOnARowDoesNotMaximize) {
  OpenPage();
  AddTab(PageURL("two").spec());
  AddTab(PageURL("three").spec());
  const gfx::Rect before = window_bounds();
  const auto stays = [&](gfx::Point at) {
    LetClicksExpire();
    Click(at, 2);
    Pause(base::Milliseconds(350));
    ASSERT_FALSE(browser()->GetWindow()->IsMaximized()) << at.ToString();
    EXPECT_EQ(window_bounds(), before) << at.ToString();
    if (Field()) Press(ui::VKEY_ESCAPE);
    EXPECT_TRUE(Soon([&] { return !Field(); }));
  };
  for (const int index : {1, 1, 2}) {  // a tab behind, the same in front by then, and the last
    SCOPED_TRACE(index);
    const gfx::Rect row = RowBounds(index);
    for (const gfx::Point at : {TitlePoint(row), gfx::Point(row.x() + 14, row.CenterPoint().y()), gfx::Point(row.x() + 70, row.bottom() - 2)}) ASSERT_NO_FATAL_FAILURE(stays(at));
  }
  model()->ActivateTabAt(0);
  Press(ui::VKEY_D, kCtrl);
  ASSERT_TRUE(Soon([&] { return model()->IsTabPinned(0); }));
  stays(RowPoint(0));
}

// While the list grows for a tab just opened, its row shows before the list reaches it, over what was empty sidebar.
IN_PROC_BROWSER_TEST_F(RowRenameTest, ADoubleClickOnATabJustOpenedDoesNotMaximize) {
  gfx::Animation::SetPrefersReducedMotionForTesting(false);
  no_animation_.reset();
  const auto animated = gfx::AnimationTestApi::SetRichAnimationRenderMode(gfx::Animation::RichAnimationRenderMode::FORCE_ENABLED);
  OpenPage();
  const gfx::Rect before = window_bounds();
  for (const int after_ms : {0, 30, 60, 120}) {
    SCOPED_TRACE(base::StringPrintf("a double click %d ms after the tab", after_ms));
    if (browser()->GetWindow()->IsMaximized()) browser()->GetWindow()->Restore();
    ASSERT_TRUE(Soon([&] { return !browser()->GetWindow()->IsMaximized() && window_bounds() == before; }));
    LetClicksExpire();
    Pause(base::Milliseconds(500));
    const gfx::Rect last = RowBounds(model()->count() - 1);
    const gfx::Point at(last.x() + 60, last.bottom() + last.height() / 2);
    ASSERT_EQ(HitTest(at), HTCAPTION);
    MoveTo(at);
    chrome::AddTabAt(browser(), PageURL("new"), -1, /*foreground=*/true);
    views::test::RunScheduledLayout(&browser_view());
    // (before its first step the row has no height and there is nothing to click: the time is taken from when it shows)
    ASSERT_TRUE(Soon([&] { return RowBounds(model()->active_index()).height() > 0; }));
    Pause(base::Milliseconds(after_ms));
    const gfx::Rect row = RowBounds(model()->active_index());
    const std::string where = base::StringPrintf("row of the new tab %s, double click at %s", row.ToString().c_str(), at.ToString().c_str());
    SCOPED_TRACE(where);
    EXPECT_NE(HitTest(row.CenterPoint()), HTCAPTION) << "a row that shows counts as empty sidebar";
    EXPECT_NE(HitTest(at), HTCAPTION) << "the place the new row is growing into counts as empty sidebar";
    Button(ui_controls::DOWN | ui_controls::UP);
    Button(ui_controls::DOWN | ui_controls::UP);
    Pause(base::Milliseconds(800));
    EXPECT_FALSE(browser()->GetWindow()->IsMaximized());
    EXPECT_EQ(window_bounds(), before);
    if (Field()) Press(ui::VKEY_ESCAPE);
  }
}

// The first press closes the last tab, by its close button; the second lands on what is empty sidebar by then.
IN_PROC_BROWSER_TEST_F(RowRenameTest, ADoubleClickFromACloseButtonOntoEmptySidebarDoesNotMaximize) {
  OpenPage();
  AddTab(PageURL("two").spec());
  AddTab(PageURL("three").spec());
  ExpectNoMaximizeFromACloseButton(browser());
}

// A window opened later has the same title bar.
IN_PROC_BROWSER_TEST_F(RowRenameTest, ASecondWindowsSidebarActsAsATitleBar) {
  OpenPage();
  const gfx::Rect bounds = window_bounds();
  BrowserWindowInterface* const other = SecondWindow(/*on_the_left=*/false);
  other->GetWindow()->SetBounds(bounds);
  // (the blank tab a new window starts with goes away when another one is selected: it gets a page first)
  ASSERT_TRUE(content::NavigateToURL(other->GetTabStripModel()->GetActiveWebContents(), PageURL("first")));
  while (other->GetTabStripModel()->count() < 3) chrome::AddTabAt(other, PageURL("more"), -1, /*foreground=*/false);
  ASSERT_EQ(other->GetTabStripModel()->count(), 3);
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(other));
  ASSERT_NO_FATAL_FAILURE(ExpectTheSidebarActsAsATitleBar(other));
  ExpectNoMaximizeFromACloseButton(other);
}

// And so has a window that was full screen (F11) and came back.
IN_PROC_BROWSER_TEST_F(RowRenameTest, AfterFullScreenTheSidebarActsAsATitleBar) {
  OpenPage();
  AddTab(PageURL("two").spec());
  AddTab(PageURL("three").spec());
  const gfx::Rect before = window_bounds();
  Press(ui::VKEY_F11);
  ASSERT_TRUE(Soon([&] { return browser()->GetWindow()->IsFullscreen(); }));
  Pause(base::Seconds(1));
  Press(ui::VKEY_F11);
  ASSERT_TRUE(Soon([&] { return !browser()->GetWindow()->IsFullscreen() && window_bounds() == before; }));
  Pause(base::Seconds(1));
  ASSERT_NO_FATAL_FAILURE(ExpectTheSidebarActsAsATitleBar(browser()));
  ExpectNoMaximizeFromACloseButton(browser());
}

// Empty sidebar and the header maximize and restore for a double click, as a title bar, with a name being typed too.
IN_PROC_BROWSER_TEST_F(RowRenameTest, ADoubleClickOnEmptySidebarOrTheHeaderStillMaximizes) {
  OpenPage();
  content::WebContents* const contents = page();
  for (const bool header : {false, true}) {
    SCOPED_TRACE(header ? "the header" : "empty sidebar");
    const std::u16string name = header ? u"maxb" : u"maxa";
    ASSERT_NO_FATAL_FAILURE(Rename(0));
    Type(base::UTF16ToUTF8(name));
    LetClicksExpire();
    Click(header ? Header() : EmptySidebar(), 2);
    EXPECT_TRUE(Saved(contents, name)) << PinName(contents);
    ASSERT_TRUE(Soon([&] { return browser()->GetWindow()->IsMaximized(); }));
    Pause(base::Milliseconds(400));
    LetClicksExpire();
    Click(header ? Header() : EmptySidebar(), 2);
    ASSERT_TRUE(Soon([&] { return !browser()->GetWindow()->IsMaximized(); }));
    Pause(base::Milliseconds(400));
  }
}

// A command pressed while a name is typed: the name is saved on the tab it was typed for.
IN_PROC_BROWSER_TEST_F(RowRenameTest, ACommandSavesTheNameOnItsOwnTab) {
  OpenPage();
  AddTab(PageURL("two").spec());
  content::WebContents* const first = model()->GetWebContentsAt(0);
  content::WebContents* const second = model()->GetWebContentsAt(1);
  ASSERT_TRUE(content::WaitForLoadStop(second));

  ASSERT_NO_FATAL_FAILURE(Rename(0));
  Type("bar");
  Press(ui::VKEY_T, kCtrl);
  EXPECT_TRUE(Saved(first, u"bar")) << "Ctrl+T: " << PinName(first);
  EXPECT_TRUE(Soon([&] { return IsCommandBarOpen(browser()); }));
  Press(ui::VKEY_ESCAPE);
  EXPECT_TRUE(Soon([&] { return !IsCommandBarOpen(browser()); }));

  const std::string space = ActiveSpace(browser());
  const std::string another = AddSpace(u"Second");
  ASSERT_NO_FATAL_FAILURE(Rename(0));
  Type("space");
  Press(ui::VKEY_2, kAlt);
  EXPECT_TRUE(Saved(first, u"space")) << "Alt+2: " << PinName(first);
  EXPECT_TRUE(Soon([&] { return ActiveSpace(browser()) == another; }));
  Press(ui::VKEY_1, kAlt);
  ASSERT_TRUE(Soon([&] { return ActiveSpace(browser()) == space; }));
  EXPECT_EQ(PinName(second), u"");

  ASSERT_NO_FATAL_FAILURE(Rename(model()->GetIndexOfWebContents(second)));
  Type("closed");
  const int tabs = model()->count();
  Press(ui::VKEY_W, kCtrl);
  ASSERT_TRUE(Soon([&] { return model()->count() == tabs - 1; }));
  EXPECT_EQ(PinName(first), u"space");
  Press(ui::VKEY_T, kCtrl | kShift);
  EXPECT_TRUE(Soon([&] { return model()->count() == tabs && page()->GetTitle() == u"two" && PinName(page()) == u"closed"; }))
      << "Ctrl+W: " << page()->GetTitle() << " " << PinName(page());

  const int index = model()->GetIndexOfWebContents(first);
  model()->ActivateTabAt(index);
  ASSERT_NO_FATAL_FAILURE(Rename(index));
  Type("pinned");
  Press(ui::VKEY_D, kCtrl);
  EXPECT_TRUE(Soon([&] { return model()->IsTabPinned(model()->GetIndexOfWebContents(first)); })) << "Ctrl+D did not pin";
  EXPECT_TRUE(Saved(first, u"pinned")) << "Ctrl+D: " << PinName(first);
}

// Once the clicks that opened the field are over, or when none did, a click in the name puts the caret there.
IN_PROC_BROWSER_TEST_F(RowRenameTest, TheNextClickInTheNamePutsTheCaretThere) {
  OpenPage("name");
  content::WebContents* const contents = page();
  {
    SCOPED_TRACE("a triple click, and later a click");
    LetClicksExpire();
    Click(RowPoint(0), 3);
    ASSERT_TRUE(Soon([&] { return FieldOpen(0); }));
    LetClicksExpire();
    ASSERT_NO_FATAL_FAILURE(ExpectAClickPutsTheCaret(contents));
  }
  {
    SCOPED_TRACE("Rename Tab in the row's menu, and at once a click");
    LetClicksExpire();
    MoveTo(RowPoint(0));
    ASSERT_TRUE(ui_controls::SendMouseEvents(ui_controls::RIGHT, ui_controls::DOWN | ui_controls::UP));
    views::View* item = nullptr;
    ASSERT_TRUE(Soon([&] { return (item = FindAnywhere(u"Rename Tab\u2026")) != nullptr; })) << "no Rename Tab in the menu";
    Click(item->GetBoundsInScreen().CenterPoint());
    ASSERT_TRUE(Soon([&] { return FieldOpen(0); })) << "the menu opened no field";
    ASSERT_NO_FATAL_FAILURE(ExpectAClickPutsTheCaret(contents));
  }
}

// However often the page takes the keyboard, by its script or from outside, the field takes it back and the name goes on.
IN_PROC_BROWSER_TEST_F(RowRenameTest, APageGivenTheFocusThirtyTimesEndsNothing) {
  OpenPage();
  content::WebContents* const contents = page();
  ASSERT_NO_FATAL_FAILURE(Rename(0));
  Type("still");
  int took = 0;
  for (int time = 0; time < 30; ++time) {
    ASSERT_TRUE(Field()) << "the rename ended after " << time;
    contents->Focus();
    ASSERT_TRUE(Field()) << "the rename ended at " << time;
    took += !Field()->HasFocus();
    ASSERT_TRUE(content::ExecJs(contents, "window.focus();t.blur();t.focus()"));
    ASSERT_TRUE(Soon([&] { return FieldOpen(0); })) << "the field did not get the keyboard back, time " << time;
  }
  EXPECT_EQ(took, 30) << "the page did not get the keyboard each time";
  Type("here");
  Press(ui::VKEY_RETURN);
  EXPECT_TRUE(Saved(contents, u"stillhere")) << PinName(contents);
  EXPECT_EQ(content::EvalJs(contents, "log.join()"), "");
}

// Return ends the rename and stays held while another window comes to the front: that window hears no more of it, so it is forgotten, and what
// comes of it later in this one is the page's.
IN_PROC_BROWSER_TEST_F(RowRenameTest, AKeyHeldWhileAnotherWindowComesToTheFrontIsForgotten) {
  OpenPage();
  content::WebContents* const contents = page();
  BrowserWindowInterface* const other = SecondWindow(/*on_the_left=*/false);
  ASSERT_NO_FATAL_FAILURE(Rename(0));
  Type("forgets");
  {
    // (also when the test stops here: no key is left down)
    const base::ScopedClosureRunner release(base::BindOnce(&SendKey, static_cast<WORD>(VK_RETURN), true));
    SendKey(VK_RETURN, false);
    EXPECT_TRUE(Saved(contents, u"forgets")) << PinName(contents);
    ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(other));
    Pause(base::Milliseconds(300));
    ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
    Pause(base::Milliseconds(300));
    ASSERT_TRUE(content::ExecJs(contents, "log=[]"));
    SendKey(VK_RETURN, false);
  }
  EXPECT_TRUE(Soon([&] { return content::EvalJs(contents, "log.join()") == "keydown:Enter,keyup:Enter"; }))
      << "the page was given: " << content::EvalJs(contents, "log.join()").ExtractString();
}

class ArchivedTabsTest : public RowRenameTest {
 protected:
  views::View* Named(std::u16string_view prefix) {
    views::test::RunScheduledLayout(&browser_view());
    return FindByPrefix(browser_view().tab_strip_view(), prefix);
  }
  views::View* Restore(std::u16string_view title) { return Named(base::StrCat({u"Restore: ", title})); }
  content::WebContents* Open(std::u16string_view title) {
    for (int i = 0; i < model()->count(); ++i)
      if (model()->GetWebContentsAt(i)->GetTitle() == title) return model()->GetWebContentsAt(i);
    return nullptr;
  }
};

// A row of Archived Tabs is lit wherever the pointer is on it, and does nothing when it is clicked. The button at its end puts the page back into the Space it was in; the list, the
// Space and the page in front stay, and the next row is under the pointer.
IN_PROC_BROWSER_TEST_F(ArchivedTabsTest, OnlyTheButtonPutsAPageBackAndTheListStays) {
  ASSERT_TRUE(embedded_test_server()->Start());
  const std::u16string one = u"Title Of Awesomeness", two = u"Title Of More Awesomeness";
  const std::string first = ActiveSpace(browser());
  OpenPage("stays");
  for (const char* path : {"/title2.html", "/title3.html"}) {
    chrome::AddTabAt(browser(), embedded_test_server()->GetURL(path), -1, /*foreground=*/true);
    ASSERT_TRUE(Soon([&] { return page()->GetURL().path() == path && !page()->IsLoading(); }));
    model()->CloseWebContentsAt(model()->active_index(), TabCloseTypes::CLOSE_USER_GESTURE | TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
  }
  const std::string second = AddSpace(u"Second");
  ASSERT_TRUE(SwitchSpace(browser(), second));
  chrome::AddTabAt(browser(), PageURL("here"), -1, /*foreground=*/true);
  ASSERT_TRUE(Soon([&] { return page()->GetTitle() == u"here"; }));
  const int tabs = model()->count();
  ShowLibraryPage(browser(), LibraryPage::kArchive);
  ASSERT_TRUE(Soon([&] { return Restore(one) && Restore(two); }));

  // The newest is the first row. Its icon, its two lines, what is between them and its button.
  views::View* row = Restore(two)->parent();
  const gfx::Rect bounds = row->GetBoundsInScreen();
  const gfx::Point button = Restore(two)->GetBoundsInScreen().CenterPoint();
  EXPECT_FALSE(row->background());
  for (const gfx::Point at : {gfx::Point(bounds.x() + 22, bounds.CenterPoint().y()), gfx::Point(bounds.x() + 70, bounds.y() + 20), gfx::Point(bounds.x() + 90, bounds.bottom() - 18),
                              gfx::Point(bounds.x() + 70, bounds.CenterPoint().y()), button}) {
    MoveTo(at);
    EXPECT_TRUE(row->background()) << "not lit at " << (at - bounds.origin()).ToString();
  }
  Click({bounds.x() + 70, bounds.CenterPoint().y()});
  Pause(base::Milliseconds(400));
  EXPECT_TRUE(Restore(two));
  EXPECT_EQ(model()->count(), tabs);

  const auto back = [&](std::u16string_view title) {
    EXPECT_TRUE(Soon([&] { return Open(title) && !Restore(title); })) << title;
    EXPECT_EQ(ActiveSpace(browser()), second);
    EXPECT_EQ(page()->GetTitle(), u"here");
    EXPECT_TRUE(Named(u"Search Archive")) << "the list is gone";
    if (content::WebContents* contents = Open(title)) EXPECT_EQ(SpaceForTab(browser(), tabs::TabInterface::GetFromContents(contents)), first);
  };
  LetClicksExpire();
  Click(button);
  back(two);
  // The pointer has not moved: the next row is under it, and lit.
  ASSERT_TRUE(Restore(one));
  EXPECT_TRUE(Soon([&] { return Restore(one)->parent()->background() != nullptr; }));
  LetClicksExpire();
  Button(ui_controls::DOWN | ui_controls::UP);
  back(one);
  EXPECT_EQ(model()->count(), tabs + 2);
}

// From the keyboard: Space on the button, which then is on the next row's.
IN_PROC_BROWSER_TEST_F(ArchivedTabsTest, TheKeyboardGoesOnToTheNextRow) {
  ASSERT_TRUE(embedded_test_server()->Start());
  OpenPage("stays");
  for (const char* path : {"/title2.html", "/title3.html"}) {
    chrome::AddTabAt(browser(), embedded_test_server()->GetURL(path), -1, /*foreground=*/true);
    ASSERT_TRUE(Soon([&] { return page()->GetURL().path() == path && !page()->IsLoading(); }));
    model()->CloseWebContentsAt(model()->active_index(), TabCloseTypes::CLOSE_USER_GESTURE | TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
  }
  ShowLibraryPage(browser(), LibraryPage::kArchive);
  ASSERT_TRUE(Soon([&] { return Restore(u"Title Of Awesomeness") && Restore(u"Title Of More Awesomeness"); }));
  Restore(u"Title Of More Awesomeness")->RequestFocus();
  EXPECT_TRUE(Restore(u"Title Of More Awesomeness")->parent()->background()) << "the row that has the keyboard is not lit";
  Press(ui::VKEY_SPACE);
  EXPECT_TRUE(Soon([&] { return Open(u"Title Of More Awesomeness") && Restore(u"Title Of Awesomeness") && Restore(u"Title Of Awesomeness")->HasFocus(); }));
  Press(ui::VKEY_SPACE);
  EXPECT_TRUE(Soon([&] { return Open(u"Title Of Awesomeness") && Named(u"No matching archived tabs."); }));
  EXPECT_EQ(page()->GetTitle(), u"stays");
}
#endif

}  // namespace
}  // namespace crescent
