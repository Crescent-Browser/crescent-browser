// Copyright 2026 Crescent Authors. MIT License.
// The main window's keys, pressed for real, in Chromium's interactive_ui_tests (--gtest_filter=BrowserKeysTest.*). keybindings_reference and command_registry_defaults_test say which key a command has;
// this is for whether pressing it does what it says while a page has the keyboard.
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/path_service.h"
#include "base/scoped_observation.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/test/test_future.h"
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
#include "chrome/common/chrome_constants.h"
#include "chrome/common/chrome_paths.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/side_panel/side_panel_ui.h"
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
#include "crescent/kept_pins.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/profile_handoff.h"
#include "crescent/sidebar_interactive_test.h"
#include "crescent/sidebar_list_scroll.h"
#include "crescent/space_menu.h"
#include "crescent/tab_appearance.h"
#include "crescent/window_pins.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "ui/base/clipboard/test/test_clipboard.h"
#include "ui/base/base_window.h"
#include "ui/base/models/dialog_model.h"
#include "ui/base/test/ui_controls.h"
#include "ui/events/event_handler.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/view_tracker.h"
#include "ui/views/widget/widget_observer.h"
#include "ui/views/window/non_client_view.h"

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
  SessionServiceFactory::GetForProfile(browser()->GetProfile())->ResetFromCurrentBrowsers();  // (written anew with the title the tab has now)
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
  SessionServiceFactory::GetForProfile(browser()->GetProfile())->ResetFromCurrentBrowsers();
}
IN_PROC_BROWSER_TEST_F(PinTitleTest, ATitleNeverKnownIsNotTheHostAfterARestart) {
  ASSERT_TRUE(Soon([&] { return model()->count() > 0 && model()->IsTabPinned(0); }));
  EXPECT_EQ(model()->GetWebContentsAt(0)->GetTitle(), u"127.0.0.1");  // (else this test shows nothing)
  EXPECT_EQ(Sent(), "");
  ReadAgain();
  EXPECT_EQ(Sent(), "");
  EXPECT_EQ(Kept(), "");
}

// A start whose session and saved list of pins do not agree. The first run leaves a page in the session and its identity in a file; before the second starts, the saved list is changed.
class KeptPinsTest : public BrowserKeysTest {
 protected:
  bool SetUpUserDataDirectory() override {
    std::string identity, text;
    if (base::ReadFileToString(IdentityFile(), &identity)) {
      const base::FilePath file = Folder().AppendASCII("Default").Append(chrome::kPreferencesFilename);
      if (!base::ReadFileToString(file, &text)) return false;
      std::optional<base::Value> prefs = base::JSONReader::Read(text, base::JSON_PARSE_RFC);
      if (!prefs || !prefs->is_dict()) return false;
      base::ListValue* kept = prefs->GetDict().EnsureDict("crescent")->EnsureList("kept_pins");
      Change(identity, *kept);
      if (!base::WriteFile(file, base::WriteJson(*prefs).value_or(""))) return false;
    }
    return BrowserKeysTest::SetUpUserDataDirectory();
  }
  virtual void Change(const std::string& identity, base::ListValue& kept) = 0;
  static base::DictValue Entry(const std::string& identity, const std::string& space) {
    return base::DictValue().Set("id", identity).Set("url", kPage).Set("space", space).Set("title", "Kept");
  }
  // The first run: a page, pinned or not, that the session has.
  void Leave(bool pinned) {
    SessionStartupPref::SetStartupPref(browser()->GetProfile(), SessionStartupPref(SessionStartupPref::LAST));
    ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), GURL(kPage)));
    if (pinned) {
      Press(ui::VKEY_D, kCtrl);
      ASSERT_TRUE(Soon([&] { return model()->GetActiveTab()->IsPinned(); }));
    }
    Pause(base::Milliseconds(600));
    FlushPinSync();
    SessionServiceFactory::GetForProfile(browser()->GetProfile())->ResetFromCurrentBrowsers();
    base::ScopedAllowBlockingForTesting allow;
    ASSERT_TRUE(base::WriteFile(IdentityFile(), TabArchiveIdentity(page())));
  }
  std::string Left() {
    base::ScopedAllowBlockingForTesting allow;
    std::string identity;
    EXPECT_TRUE(base::ReadFileToString(IdentityFile(), &identity));
    return identity;
  }
  std::vector<std::string> Pinned() {
    std::vector<std::string> out;
    for (tabs::TabInterface* tab : *model())
      if (tab->IsPinned()) out.push_back(TabArchiveIdentity(tab->GetContents()));
    return out;
  }
  std::set<std::string> Kept() {
    FlushPinSync();
    std::set<std::string> out;
    for (const RetainedPin& pin : RetainedProfilePins(browser()->GetProfile()).value_or(std::vector<RetainedPin>())) out.insert(pin.identity);
    return out;
  }
  static constexpr char kPage[] = "data:text/html,<title>kept</title>";
  static constexpr char kSaved[] = "5a0e5b56-6f0b-4b52-9d3a-0d5b7f7f1c01";
  static constexpr char kLostSpace[] = "5a0e5b56-6f0b-4b52-9d3a-0d5b7f7f1c02";

 private:
  static base::FilePath Folder() { return base::PathService::CheckedGet(chrome::DIR_USER_DATA); }
  static base::FilePath IdentityFile() { return Folder().AppendASCII("left-by-the-first-run"); }
};

// The session is older than the pin: it has the page as an ordinary tab, with the identity the pin has now. Another kept pin was in a Space that is gone.
class OlderSessionTest : public KeptPinsTest {
  void Change(const std::string& identity, base::ListValue& kept) override {
    kept.clear();
    kept.Append(Entry(identity, kLostSpace));
    kept.Append(Entry(kSaved, kLostSpace));
  }
};
IN_PROC_BROWSER_TEST_F(OlderSessionTest, PRE_ThePinComesBackBesideThePage) { Leave(/*pinned=*/false); }
IN_PROC_BROWSER_TEST_F(OlderSessionTest, ThePinComesBackBesideThePage) {
  const std::string pin = Left();
  std::string there;
  tabs::TabInterface* tab = nullptr;
  for (tabs::TabInterface* each : *model()) {
    base::StrAppend(&there, {each->IsPinned() ? "pin " : "tab ", each->GetContents()->GetVisibleURL().spec(), "; "});
    if (!each->IsPinned() && each->GetContents()->GetVisibleURL() == GURL(kPage)) tab = each;
  }
  ASSERT_TRUE(tab) << there;
  EXPECT_NE(TabArchiveIdentity(tab->GetContents()), pin);
  // Moved before the kept pins are looked at: the page's move, not the pin's.
  EXPECT_TRUE(MoveTabToSpace(tab, AddSpace(u"Second")));
  EXPECT_TRUE(Soon([&] { return Pinned().size() == 2; })) << Pinned().size();
  Pause(base::Seconds(4));
  EXPECT_EQ(Kept(), (std::set<std::string>{pin, kSaved}));
  EXPECT_FALSE(RemovedProfilePins(browser()->GetProfile()).contains(pin));
  const base::ListValue& spaces = *browser()->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref).FindList("spaces");
  for (tabs::TabInterface* each : *model()) {
    if (each->IsPinned()) EXPECT_EQ(SpaceForTab(browser(), each), *spaces.front().GetDict().FindString("id"));
  }
}

// The session has the pin under another identity than the saved list. Unpinned before the two are matched, it does not come back under the saved one.
class OtherIdentityTest : public KeptPinsTest {
  void Change(const std::string& identity, base::ListValue& kept) override {
    ASSERT_EQ(kept.size(), 1u);
    kept.front().GetDict().Set("id", kSaved);
  }
};
IN_PROC_BROWSER_TEST_F(OtherIdentityTest, PRE_UnpinnedAtOnceItStaysUnpinned) { Leave(/*pinned=*/true); }
IN_PROC_BROWSER_TEST_F(OtherIdentityTest, UnpinnedAtOnceItStaysUnpinned) {
  ASSERT_TRUE(Soon([&] { return Pinned().size() == 1; }));
  ASSERT_EQ(Pinned().front(), Left());  // (else the two are matched already, and this test shows nothing)
  model()->ActivateTabAt(0);
  Press(ui::VKEY_D, kCtrl);
  ASSERT_TRUE(Soon([&] { return Pinned().empty(); }));
  Pause(base::Seconds(5));
  EXPECT_TRUE(Pinned().empty());
  EXPECT_TRUE(Kept().empty());
  EXPECT_TRUE(RemovedProfilePins(browser()->GetProfile()).contains(kSaved));
}

// Two saved pins of one page, and the session has one of them. That one is closed at once: the other is put back.
class TwoPinsOfAPageTest : public KeptPinsTest {
  void Change(const std::string& identity, base::ListValue& kept) override {
    ASSERT_EQ(kept.size(), 1u);
    base::DictValue other = kept.front().GetDict().Clone();
    other.Set("id", kSaved);
    kept.Append(std::move(other));
  }
};
IN_PROC_BROWSER_TEST_F(TwoPinsOfAPageTest, PRE_UnpinningOneLeavesTheOther) { Leave(/*pinned=*/true); }
IN_PROC_BROWSER_TEST_F(TwoPinsOfAPageTest, UnpinningOneLeavesTheOther) {
  ASSERT_TRUE(Soon([&] { return Pinned() == std::vector<std::string>{Left()}; }));
  model()->ActivateTabAt(0);
  Press(ui::VKEY_D, kCtrl);
  EXPECT_TRUE(Soon([&] { return Pinned() == std::vector<std::string>{kSaved}; }));
  EXPECT_EQ(Kept(), (std::set<std::string>{kSaved}));
  EXPECT_FALSE(RemovedProfilePins(browser()->GetProfile()).contains(kSaved));
}
IN_PROC_BROWSER_TEST_F(OtherIdentityTest, PRE_LeftAloneItTakesTheSavedIdentity) { Leave(/*pinned=*/true); }
IN_PROC_BROWSER_TEST_F(OtherIdentityTest, LeftAloneItTakesTheSavedIdentity) {
  EXPECT_TRUE(Soon([&] { return Pinned() == std::vector<std::string>{kSaved}; }));
  EXPECT_EQ(Kept(), (std::set<std::string>{kSaved}));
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
  AddSpace(u"Second");
  ASSERT_TRUE(ui_test_utils::SendMouseMoveSync(RowBounds(0).CenterPoint()));
  WheelWatcher watcher(browser(), browser_view().tab_strip_view());
  const auto seen = [&] { return watcher.taken + watcher.left_during_slide + watcher.left_later; };
  // The fingers' gesture is a new one after a pause of 200 ms, and the slide takes 320: a busy computer may need another go.
  for (int go = 1; go <= 8 && !watcher.taken && !watcher.left_during_slide; ++go) {
    const int before = seen();
    TurnSideways(go % 2 ? WHEEL_DELTA : -WHEEL_DELTA);
    ASSERT_TRUE(Soon([&] { return SpaceSlideStateForTesting(browser()).sliding; }));
    Pause(base::Milliseconds(205));
    TurnSideways(1);
    Pause(base::Milliseconds(40));  // HWNDMessageHandler takes an up and down with the message time of a sideways turn (ticks of 16 ms) for sideways too: a mouse driver sent both
    INPUT input = {.type = INPUT_MOUSE};
    input.mi.mouseData = static_cast<DWORD>(-WHEEL_DELTA / 2);
    input.mi.dwFlags = MOUSEEVENTF_WHEEL;
    ASSERT_EQ(::SendInput(1, &input, sizeof(input)), 1u);
    ASSERT_TRUE(Soon([&] { return seen() > before; }));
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
  base::test::TestFuture<bool> moved;
  MoveSpaceToProfile(browser(), second, profile.GetPath(), moved.GetCallback());
  EXPECT_TRUE(moved.Get());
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

}  // namespace
}  // namespace crescent
