// Copyright 2026 Crescent Authors. MIT License.
// The card beside a tab's row (row_card.h) with the real pointer and keyboard, in Chromium's interactive_ui_tests (--gtest_filter=RowCardTest.*), and a pin's own
// button at the end of its row.
#include <string>
#include <string_view>

#include "base/strings/utf_string_conversions.h"
#include "base/test/run_until.h"
#include "base/test/test_future.h"
#include "base/time/time.h"
#include "chrome/test/base/ui_test_utils.h"
#include "crescent/command_bar.h"
#include "crescent/sidebar_interactive_test.h"
#include "crescent/split_close.h"
#include "crescent/split_row.h"
#include "crescent/window_pins.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "net/test/embedded_test_server/http_request.h"
#include "net/test/embedded_test_server/http_response.h"
#include "ui/base/clipboard/clipboard.h"
#include "ui/base/clipboard/test/test_clipboard.h"

namespace crescent {
namespace {

class RowCardTest : public SidebarInteractiveTest {
 public:
  void SetUpOnMainThread() override {
    SidebarInteractiveTest::SetUpOnMainThread();
    embedded_test_server()->RegisterRequestHandler(base::BindRepeating([](const net::test_server::HttpRequest& request) -> std::unique_ptr<net::test_server::HttpResponse> {
      auto response = std::make_unique<net::test_server::BasicHttpResponse>();
      response->set_content_type("text/html");
      response->set_content("<title>" + request.relative_url.substr(1) + "</title>");
      return response;
    }));
    ASSERT_TRUE(embedded_test_server()->Start());
    ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
    ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), Url("One")));
    AddTab(Url("Two").spec());
    AddTab(Url("Three").spec());
    ASSERT_TRUE(Soon([&] { return Title(1) == u"Two" && Title(2) == u"Three"; }));
    MoveTo(PageBounds().CenterPoint());
  }

 protected:
  GURL Url(std::string_view name) { return embedded_test_server()->GetURL("/" + std::string(name)); }
  std::u16string Title(int index) { return model()->GetTabAtIndex(index)->GetContents()->GetTitle(); }
  static bool Soon(base::FunctionRef<bool()> condition) {
    return base::test::RunUntil([&] { return condition(); });
  }
  static void Pause(base::TimeDelta time) {
    const base::TimeTicks start = base::TimeTicks::Now();
    EXPECT_TRUE(Soon([&] { return base::TimeTicks::Now() - start > time; }));
  }
  static void MoveTo(gfx::Point at) {
    ASSERT_TRUE(ui_controls::SendMouseMove(at.x(), at.y()));
    ASSERT_TRUE(Soon([&] {
      const gfx::Vector2d off = display::Screen::Get()->GetCursorScreenPoint() - at;
      return std::abs(off.x()) <= 2 && std::abs(off.y()) <= 2;
    })) << "the pointer is at " << display::Screen::Get()->GetCursorScreenPoint().ToString() << ", not at " << at.ToString() << ": does somebody else use the mouse?";
    Pause(base::Milliseconds(30));
  }
  static void Glide(gfx::Point to) {
    const gfx::Point from = display::Screen::Get()->GetCursorScreenPoint();
    const gfx::Vector2d by = to - from;
    for (int step = 1; step <= 8; ++step) MoveTo(from + gfx::Vector2d(by.x() * step / 8, by.y() * step / 8));
  }
  static void Click(int state = ui_controls::DOWN | ui_controls::UP) { ASSERT_TRUE(ui_controls::SendMouseEvents(ui_controls::LEFT, state)); }

  // The card on screen, or null.
  static views::View* Card() {
    for (views::Widget* widget : views::test::WidgetTest::GetAllWidgets()) {
      if (!widget->IsVisible() || !widget->GetRootView()) continue;
      std::vector<views::View*> views{widget->GetRootView()};
      while (!views.empty()) {
        views::View* const view = views.back();
        views.pop_back();
        if (view->GetClassName() == "RowCardView") return view;
        for (views::View* child : view->children()) views.push_back(child);
      }
    }
    return nullptr;
  }
  static std::u16string CardTitle() { return Card() ? std::u16string(Card()->GetViewAccessibility().GetCachedName()) : std::u16string(); }
  void Hover(int row) { MoveTo(RowBounds(row).CenterPoint()), MoveTo(RowBounds(row).CenterPoint() + gfx::Vector2d(3, 1)); }
  void HoverUntilCard(int row) {
    Hover(row);
    ASSERT_TRUE(Soon([&] { return CardTitle() == Title(row); })) << "no card for row " << row << "; it says " << base::UTF16ToUTF8(CardTitle());
  }
  void Press(std::u16string_view button) {
    views::View* const view = Card() ? FindByName(Card(), button) : nullptr;
    ASSERT_TRUE(view) << button << " is not on the card";
    Glide(view->GetBoundsInScreen().CenterPoint());
    ASSERT_TRUE(Card()) << "the card went while the pointer was on its way to it";
    Click();
  }
};

IN_PROC_BROWSER_TEST_F(RowCardTest, ItOpensAfterASecondBesideTheRowAndGoesWithThePointer) {
  const gfx::Rect window = window_bounds();
  Hover(1);
  Pause(base::Milliseconds(500));
  EXPECT_FALSE(Card()) << "after half a second";
  ASSERT_TRUE(Soon([&] { return CardTitle() == u"Two"; }));
  const gfx::Rect card = Card()->GetBoundsInScreen(), row = RowBounds(1);
  EXPECT_GE(card.x(), row.right() - 8) << card.ToString() << " beside " << row.ToString();
  EXPECT_LT(std::abs(card.y() - row.y()), 40) << card.ToString() << " beside " << row.ToString();
  for (std::u16string_view name : {u"Pin", u"Add to Favorites", u"Split View", u"Copy Link"}) EXPECT_TRUE(FindByName(Card(), name)) << name;
  // The window in use stays in use, and Chromium's own hover card does not come as well.
  EXPECT_TRUE(browser_view().GetWidget()->IsActive());
  EXPECT_EQ(window_bounds(), window);
  // The next row's comes almost at once.
  HoverUntilCard(2);
  MoveTo(PageBounds().CenterPoint());
  EXPECT_TRUE(Soon([&] { return !Card(); }));
}

IN_PROC_BROWSER_TEST_F(RowCardTest, ItsButtonsActOnTheRow) {
  ui::Clipboard* const clipboard = ui::TestClipboard::CreateForCurrentThread();  // not the computer's own
  HoverUntilCard(1);
  Press(u"Copy Link");
  EXPECT_TRUE(Soon([&] {
    base::test::TestFuture<std::u16string> text;
    clipboard->ReadText(ui::ClipboardBuffer::kCopyPaste, /*data_dst=*/std::nullopt, text.GetCallback());
    return text.Get() == base::UTF8ToUTF16(Url("Two").spec());
  }));
  EXPECT_TRUE(Card()) << "it stays, and says Copied";
  Press(u"Pin");
  EXPECT_TRUE(Soon([&] { return model()->GetTabAtIndex(0)->IsPinned() && Title(0) == u"Two"; }));
  EXPECT_TRUE(Soon([&] { return !Card(); }));
  EXPECT_EQ(Title(model()->active_index()), u"One") << "the page in front stays";
  ui::Clipboard::DestroyClipboardForCurrentThread();
}

IN_PROC_BROWSER_TEST_F(RowCardTest, SplitViewOpensAPaneBesideTheRowsPage) {
  const int count = model()->count();
  HoverUntilCard(2);
  Press(u"Split View");
  ASSERT_TRUE(Soon([&] { return IsCommandBarOpen(browser()); }));
  EXPECT_EQ(model()->count(), count + 1);
  EXPECT_TRUE(model()->GetActiveTab()->IsSplit());
  ASSERT_TRUE(ui_test_utils::SendKeyPressSync(browser(), ui::VKEY_ESCAPE, false, false, false, false));
  EXPECT_TRUE(Soon([&] { return !IsCommandBarOpen(browser()) && model()->count() == count; })) << "Escape takes away what was made";
}

IN_PROC_BROWSER_TEST_F(RowCardTest, APressAKeyAndADragSendItAway) {
  HoverUntilCard(1);
  Click();
  EXPECT_TRUE(Soon([&] { return !Card() && Title(model()->active_index()) == u"Two"; }));
  Pause(base::Milliseconds(1500));
  EXPECT_FALSE(Card()) << "a pressed row opens none until the pointer has left it";
  MoveTo(PageBounds().CenterPoint());
  HoverUntilCard(1);
  ASSERT_TRUE(ui_test_utils::SendKeyPressSync(browser(), ui::VKEY_A, false, false, false, false));
  EXPECT_TRUE(Soon([&] { return !Card(); }));
  MoveTo(PageBounds().CenterPoint());
  HoverUntilCard(2);
  before_ = window_bounds();
  Click(ui_controls::DOWN);
  Glide(RowBounds(1).CenterPoint() - gfx::Vector2d(0, 14));
  Pause(base::Milliseconds(1300));
  EXPECT_FALSE(Card()) << "during a drag";
  Click(ui_controls::UP);
  EXPECT_TRUE(Soon([&] { return Title(1) == u"Three"; }));
  EXPECT_EQ(window_bounds(), before_);
}

// "−" closes a pin's page and keeps the pin, under its own page's name also when the page had gone on to another; then "×" takes the pin away. For a pin in front and for one that is not.
IN_PROC_BROWSER_TEST_F(RowCardTest, TheButtonOfAPinClosesItsPageThenRemovesThePin) {
  const auto button = [&](tabs::TabInterface* tab) { return PinRowButtonOf(tab); };
  for (const bool in_front : {true, false}) {
    SCOPED_TRACE(in_front ? "in front" : "not in front");
    model()->SetTabPinned(1, true);
    tabs::TabInterface* const pin = model()->GetTabAtIndex(0);
    const std::string name = in_front ? "Two" : "Three";
    ASSERT_TRUE(Soon([&] { return Title(0) == base::UTF8ToUTF16(name) && button(pin) == PinRowButton::kUnload; }));
    model()->ActivateTabAt(0);
    ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), Url("Elsewhere")));
    ASSERT_TRUE(Soon([&] { return Title(0) == u"Elsewhere"; }));
    if (!in_front) model()->ActivateTabAt(1);
    const int count = model()->count();
    const auto press = [&](std::u16string_view named) {
      Hover(0);
      ASSERT_TRUE(Soon([&] { return FindByName(&browser_view(), named); })) << "no button: " << named;
      Glide(BoundsOf(named).CenterPoint());
      Click();
    };
    press(PinRowButtonName(PinRowButton::kUnload));
    EXPECT_TRUE(Soon([&] { return button(model()->GetTabAtIndex(0)) == PinRowButton::kRemove; })) << "its page is still loaded";
    EXPECT_EQ(model()->count(), count);
    EXPECT_TRUE(model()->GetTabAtIndex(0)->IsPinned());
    EXPECT_NE(model()->active_index(), 0);
    EXPECT_TRUE(Soon([&] { return PinPageTitle(model()->GetTabAtIndex(0)->GetContents()) == name; })) << PinPageTitle(model()->GetTabAtIndex(0)->GetContents());
    MoveTo(PageBounds().CenterPoint());  // ("−" that turns into "×" under the pointer waits for it to leave)
    Pause(base::Seconds(1));  // (two presses at one place within half a second are a double click, whose second press takes no pin away)
    press(PinRowButtonName(PinRowButton::kRemove));
    EXPECT_TRUE(Soon([&] { return model()->count() == count - 1 && !model()->GetTabAtIndex(0)->IsPinned(); }));
    MoveTo(PageBounds().CenterPoint());
  }
}

}  // namespace
}  // namespace crescent
