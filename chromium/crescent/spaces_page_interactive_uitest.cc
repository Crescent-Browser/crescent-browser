// Copyright 2026 Crescent Authors. MIT License.
// The Library's Spaces page on Windows, worked with the real mouse and keyboard (--gtest_filter=SpacesPageTest.*): what is dragged within a card and to another one, what is refused, selections,
// another Profile's card, scrolling, menus and keys, and the window at both widths, in light and in dark. After a drag both cards, the window's tabs and the sidebar must say the same, and the window
// must be where it was (a drag of a row once took the window with it on Windows). CRESCENT_SHOTS=<folder> keeps pictures of the window.
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "base/command_line.h"
#include "base/compiler_specific.h"
#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/threading/thread_restrictions.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_test_util.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/test/base/ui_test_utils.h"
#include "components/prefs/pref_service.h"
#include "content/public/test/browser_test_utils.h"
#include "crescent/card_favorites.h"
#include "crescent/command_bar.h"
#include "crescent/folder_registry.h"
#include "crescent/residency.h"
#include "crescent/sidebar_commands.h"
#include "crescent/sidebar_interactive_test.h"
#include "crescent/sidebar_row_list.h"
#include "crescent/space_menu.h"
#include "crescent/themes.h"
#include "crescent/window_pins.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "crescent/workspace_registry.h"
#include "net/test/embedded_test_server/embedded_test_server.h"
#include "net/test/embedded_test_server/http_request.h"
#include "net/test/embedded_test_server/http_response.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/base/base_window.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/controls/menu/menu_item_view.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/metrics.h"
#include "ui/views/view_utils.h"
#include "ui/views/win/hwnd_util.h"

#include <windows.h>

namespace crescent {
namespace {

using Kind = SpaceOutlineRow::Kind;

std::string Utf8(std::u16string_view text) { return base::UTF16ToUTF8(text); }
std::u16string Utf16(std::string_view text) { return base::UTF8ToUTF16(text); }

// The folder CRESCENT_SHOTS names ("": no pictures are kept).
std::string ShotsFolder() {
  auto environment = base::Environment::Create();
  return environment->GetVar("CRESCENT_SHOTS").value_or("");
}

class SpacesPageTest : public SidebarInteractiveTest {
 public:
  void SetUpCommandLine(base::CommandLine* command_line) override {
    SidebarInteractiveTest::SetUpCommandLine(command_line);
    // A test's browser draws nothing on the screen unless asked to: its pictures would be black.
    if (!ShotsFolder().empty()) command_line->AppendSwitch("enable-pixel-output-in-tests");
  }
  void SetUpOnMainThread() override {
    SidebarInteractiveTest::SetUpOnMainThread();
    embedded_test_server()->RegisterRequestHandler(base::BindRepeating(&SpacesPageTest::Serve));
    ASSERT_TRUE(embedded_test_server()->Start());
    ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
    SetWindow({4, 4, 1270, 660});
    ASSERT_TRUE(ui_test_utils::NavigateToURL(browser(), Url("Start")));
    home_ = ActiveSpace(browser());
  }

 protected:
  // Every page is titled with the last part of its address; "Form" has a box to type in.
  static std::unique_ptr<net::test_server::HttpResponse> Serve(const net::test_server::HttpRequest& request) {
    const std::string name = request.relative_url.substr(1);
    auto response = std::make_unique<net::test_server::BasicHttpResponse>();
    response->set_content_type("text/html");
    response->set_content(base::StrCat({"<title>", name, "</title>", name == "Form" ? "<textarea id=t autofocus></textarea>" : ""}));
    return response;
  }
  GURL Url(std::string_view name) { return embedded_test_server()->GetURL(base::StrCat({"/", name})); }

  // --- the Spaces and their pages --------------------------------------------------------------------------------------------------------------------------------------------------------------
  static std::string AddSpace(Profile* profile, std::u16string_view name) {
    base::DictValue registry = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).Clone();
    const std::optional<std::string> id = CreateSpace(registry, name);
    EXPECT_TRUE(id);
    profile->GetPrefs()->SetDict(kWorkspaceRegistryPref, std::move(registry));
    return id.value_or("");
  }
  std::string AddFolder(const std::string& space, std::u16string_view name) {
    auto* prefs = browser()->GetProfile()->GetPrefs();
    base::DictValue folders = prefs->GetDict(kSidebarFoldersPref).Clone();
    const std::optional<std::string> id = CreateSidebarFolder(folders, prefs->GetDict(kWorkspaceRegistryPref), space, name);
    EXPECT_TRUE(id);
    prefs->SetDict(kSidebarFoldersPref, std::move(folders));
    return id.value_or("");
  }
  SpaceTabSpec Page(std::string_view name) {
    SpaceTabSpec page;
    page.identity = base::StringPrintf("10000000-0000-4000-8000-%012d", ++identities_);
    page.url = Url(name).spec();
    page.title = std::string(name);
    return page;
  }
  SpaceTabSpec Today(std::string_view name) { return Page(name); }
  SpaceTabSpec Pin(std::string_view name, const std::string& folder = std::string()) {
    SpaceTabSpec page = Page(name);
    page.pinned = true;
    page.folder = folder;
    return page;
  }
  SpaceTabSpec Favorite(std::string_view name) {
    SpaceTabSpec page = Pin(name);
    page.favorite = true;
    return page;
  }
  SpaceTabSpec Asleep(std::string_view name) {
    SpaceTabSpec page = Pin(name);
    page.snooze_until_ms = (base::Time::Now() + base::Days(1)).InMillisecondsSinceUnixEpoch();
    return page;
  }

  // Home: two Favorites, two pins, the folder Reading with two pins, and Today (Start, Day1, Day2). Work: two pins, the folder Later with one, and Today (Day3).
  void MakeSpaces() {
    work_ = AddSpace(browser()->GetProfile(), u"Work");
    reading_ = AddFolder(home_, u"Reading");
    later_ = AddFolder(work_, u"Later");
    AddUnloadedSpaceTabs(browser(), {Favorite("Fav1"), Favorite("Fav2"), Pin("Pin1"), Pin("Pin2"), Pin("Nest1", reading_), Pin("Nest2", reading_), Today("Day1"), Today("Day2")}, home_);
    AddUnloadedSpaceTabs(browser(), {Pin("Pin3"), Pin("Pin4"), Pin("Nest3", later_), Today("Day3")}, work_);
  }

  // --- the page --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
  void OpenPage() {
    ShowLibraryPage(browser(), LibraryPage::kSpaces);
    ASSERT_TRUE(Soon([&] { return Card("Home") != nullptr; }));
    Pause(base::Milliseconds(400));
  }
  void ClosePage() {
    CloseLibrary(browser());
    ASSERT_TRUE(Soon([&] { return !PageOpen(); }));
    Pause(base::Milliseconds(250));
  }
  bool PageOpen() { return FindByName(&browser_view(), u"Show Space: Home") != nullptr; }

  template <typename T>
  static std::vector<T*> All(views::View* root) {
    std::vector<T*> out;
    const auto walk = [&](auto&& self, views::View* view) -> void {
      if (!view->GetVisible()) return;
      if (auto* match = views::AsViewClass<T>(view)) out.push_back(match);
      for (views::View* child : view->children()) self(self, child);
    };
    if (root) walk(walk, root);
    return out;
  }
  static std::vector<views::View*> OfClass(views::View* root, std::string_view name) {
    std::vector<views::View*> out;
    for (views::View* view : All<views::View>(root))
      if (view->GetClassName() == name) out.push_back(view);
    return out;
  }
  views::View* Card(std::string_view space) {
    views::test::RunScheduledLayout(&browser_view());
    const std::u16string name = u"Show Space: " + Utf16(space);
    for (views::View* card : OfClass(&browser_view(), "SpaceCard"))
      if (FindByName(card, name)) return card;
    return nullptr;
  }
  CardFavorites* Favorites(std::string_view space) {
    const auto found = All<CardFavorites>(Card(space));
    return found.empty() ? nullptr : found.front();
  }
  SidebarRowList* List(std::string_view space) {
    const auto found = All<SidebarRowList>(Card(space));
    return found.empty() ? nullptr : found.front();
  }
  static std::vector<CardFavoriteTile*> Tiles(views::View* root) {
    std::vector<CardFavoriteTile*> tiles = All<CardFavoriteTile>(root);
    std::ranges::sort(tiles, {}, [](CardFavoriteTile* tile) { return std::pair(tile->GetBoundsInScreen().y(), tile->GetBoundsInScreen().x()); });
    return tiles;
  }
  CardFavoriteTile* TileView(std::string_view space, std::string_view title) {
    for (CardFavoriteTile* tile : Tiles(Card(space)))
      if (tile->favorite().title == Utf16(title)) return tile;
    return nullptr;
  }
  gfx::Rect Tile(std::string_view space, std::string_view title) {
    CardFavoriteTile* tile = TileView(space, title);
    EXPECT_TRUE(tile) << "no tile " << title << " on " << space;
    return tile ? tile->GetBoundsInScreen() : gfx::Rect();
  }
  // The row of a card's list with this title ("" and a kind: the first of that kind).
  gfx::Rect Row(std::string_view space, std::string_view title, std::optional<Kind> kind = std::nullopt) {
    SidebarRowList* list = List(space);
    if (list)
      for (const auto& shown : list->ShownRows()) {
        const SpaceOutlineRow& row = list->rows()[shown.index];
        if ((kind ? row.kind == *kind : true) && (title.empty() || row.title == Utf16(title))) return shown.screen;
      }
    ADD_FAILURE() << "no row " << title << " on " << space << ": " << Describe(space);
    return gfx::Rect();
  }
  // Where in a row a drop goes before it, after it or into it (a folder's).
  gfx::Point Before(std::string_view space, std::string_view title) { const gfx::Rect row = Row(space, title); return {row.x() + 70, row.y() + 4}; }
  gfx::Point After(std::string_view space, std::string_view title) { const gfx::Rect row = Row(space, title); return {row.x() + 70, row.bottom() - 4}; }
  gfx::Point On(std::string_view space, std::string_view title) { const gfx::Rect row = Row(space, title); return {row.x() + 70, row.CenterPoint().y()}; }
  // The Favorites area of a card (its grid, or the card that asks for them).
  gfx::Point Grid(std::string_view space) {
    CardFavorites* grid = Favorites(space);
    EXPECT_TRUE(grid);
    return grid ? grid->GetBoundsInScreen().CenterPoint() : gfx::Point();
  }
  gfx::Point OnTile(std::string_view space, std::string_view title) { return Tile(space, title).CenterPoint(); }
  gfx::Point Snoozed(std::string_view space) { const gfx::Rect row = Row(space, "", Kind::kSnoozeHeader); return {row.x() + 70, row.CenterPoint().y()}; }

  // A card as text, from what its views hold: "F: <Favorites> | P: <pins, a folder's in brackets> | S: <snoozed> | T: <Today>".
  std::string Describe(std::string_view space) {
    views::View* card = Card(space);
    SidebarRowList* list = card ? List(space) : nullptr;
    if (!list) return "(no card)";
    std::string out = "F:";
    for (CardFavoriteTile* tile : Tiles(card)) out += " " + Utf8(tile->favorite().title);
    out += " | P:";
    std::vector<size_t> open;  // the depths of the folders not closed in the text yet
    for (const SpaceOutlineRow& row : list->rows()) {
      while (!open.empty() && row.depth <= open.back()) out += " )", open.pop_back();
      switch (row.kind) {
        case Kind::kFolder:
          out += " " + Utf8(row.title) + (list->IsOpen(row.id) ? "(" : "-(");
          open.push_back(row.depth);
          break;
        case Kind::kPin:
        case Kind::kPending:
        case Kind::kToday:
        case Kind::kSnoozed:
          out += " " + Utf8(row.title);
          break;
        case Kind::kDivider:
          out += " | T:";
          break;
        case Kind::kSnoozeHeader:
          out += " | S:";
          break;
        default:
          break;
      }
    }
    while (!open.empty()) out += " )", open.pop_back();
    return out;
  }

  // --- the tabs ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
  static std::vector<BrowserWindowInterface*> Windows() {
    std::vector<BrowserWindowInterface*> windows;
    for (BrowserWindowInterface* window : GetAllBrowserWindowInterfaces()) windows.push_back(window);
    return windows;
  }
  // What the tab is called: a pin's row goes by the name a person gave it, or else by its page's title.
  static std::string TitleOf(tabs::TabInterface* tab) {
    content::WebContents* contents = tab->GetContents();
    if (!tab->IsPinned()) return Utf8(contents->GetTitle());
    const std::u16string name = PinName(contents);
    return name.empty() ? PinPageTitle(contents) : Utf8(name);
  }
  // Every page of the test and how often the windows' tabs have it. (The empty tab a Space with none shows is no page.)
  static std::map<std::string, int> Pages() {
    std::map<std::string, int> pages;
    for (BrowserWindowInterface* window : Windows())
      for (tabs::TabInterface* tab : *window->GetTabStripModel())
        if (!IsSpaceFiller(tab)) ++pages[TitleOf(tab)];
    return pages;
  }
  // Where the window's tabs have each page: "F", "P", "P/Reading", "T" or "S", after the Space's name, each with its pages in the strip's order.
  std::map<std::string, std::string> StripSays(BrowserWindowInterface* window) {
    auto* prefs = window->GetProfile()->GetPrefs();
    std::map<std::string, std::string> spaces, folders, parents;
    for (const auto& value : *prefs->GetDict(kWorkspaceRegistryPref).FindList("spaces")) spaces[*value.GetDict().FindString("id")] = *value.GetDict().FindString("name");
    if (const auto* list = prefs->GetDict(kSidebarFoldersPref).FindList("folders"))
      for (const auto& value : *list) {
        const base::DictValue& folder = value.GetDict();
        folders[*folder.FindString("id")] = *folder.FindString("name");
        if (const auto* parent = folder.FindString("parent_id")) parents[*folder.FindString("id")] = *parent;
      }
    std::map<std::string, std::string> out;
    for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
      content::WebContents* contents = tab->GetContents();
      std::string place;
      if (IsSpaceFiller(tab)) continue;
      if (tab->IsPinned() && IsFavorite(contents)) {
        place = "F";
      } else {
        place = spaces[SpaceForTab(window, tab)];
        if (!tab->IsPinned()) {
          place += "/T";
        } else if (SnoozeUntil(contents)) {
          place += "/S";
        } else {
          place += "/P";
          std::string path;
          for (std::string folder = TabFolder(contents); !folder.empty(); folder = parents[folder]) path = "/" + folders[folder] + path;
          place += path;
        }
      }
      out[place] += " " + TitleOf(tab);
    }
    return out;
  }
  // The same from a card.
  std::map<std::string, std::string> CardSays(std::string_view space) {
    std::map<std::string, std::string> out;
    SidebarRowList* list = List(space);
    if (!list) return out;
    for (CardFavoriteTile* tile : Tiles(Card(space))) out["F"] += " " + Utf8(tile->favorite().title);
    const std::string name(space);
    std::vector<std::pair<size_t, std::string>> open;
    std::string section = "/P";
    for (const SpaceOutlineRow& row : list->rows()) {
      while (!open.empty() && row.depth <= open.back().first) open.pop_back();
      if (row.kind == Kind::kDivider) section = "/T";
      else if (row.kind == Kind::kSnoozeHeader) section = "/S";
      else if (row.kind == Kind::kFolder) open.emplace_back(row.depth, Utf8(row.title));
      else if (row.kind == Kind::kPin || row.kind == Kind::kToday || row.kind == Kind::kSnoozed) {
        std::string place = name + section;
        if (section == "/P")
          for (const auto& folder : open) place += "/" + folder.second;
        out[place] += " " + Utf8(row.title);
      }
    }
    return out;
  }
  // Each card of the window's Profile has what its tabs say, and no page is twice.
  void ExpectTabsAgree(std::initializer_list<std::string_view> names) {
    std::map<std::string, std::string> cards;
    std::string favorites;
    bool first = true;
    for (std::string_view name : names) {
      auto says = CardSays(name);
      if (first) favorites = says["F"], first = false;
      EXPECT_EQ(says["F"], favorites) << "the Favorites of " << name;
      cards.merge(says);
    }
    cards["F"] = favorites;
    auto strip = StripSays(browser());
    // (a folded Snoozed section shows its pages nowhere)
    std::erase_if(strip, [&](const auto& at) { return at.first.ends_with("/S") && !cards.contains(at.first); });
    std::erase_if(cards, [](const auto& at) { return at.second.empty(); });
    EXPECT_EQ(cards, strip);
    for (const auto& [page, count] : Pages()) EXPECT_EQ(count, 1) << page;
  }

  // --- the sidebar ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
  // What the card of the Space lists that the sidebar lists too, top to bottom: Favorites, then folders (not what a shut one hides), pins and Today.
  std::vector<std::u16string> SidebarLabels(std::string_view space) {
    std::vector<std::u16string> out;
    SidebarRowList* list = List(space);
    if (!list) return out;
    for (CardFavoriteTile* tile : Tiles(Card(space))) out.push_back(tile->favorite().title);
    std::optional<size_t> shut;
    bool snoozed = false;
    for (const SpaceOutlineRow& row : list->rows()) {
      if (shut && row.depth > *shut) continue;
      shut.reset();
      if (row.kind == Kind::kDivider) snoozed = false;
      if (row.kind == Kind::kSnoozeHeader) snoozed = true;
      if (snoozed) continue;
      if (row.kind == Kind::kFolder && !list->IsOpen(row.id)) shut = row.depth;
      if (row.kind == Kind::kFolder || row.kind == Kind::kPin || row.kind == Kind::kToday) out.push_back(row.title);
    }
    return out;
  }
  static bool Names(std::u16string_view name, const std::u16string& label) {
    for (std::u16string_view prefix : {u"", u"Open pin: ", u"Expand folder: ", u"Collapse folder: "}) {
      const std::u16string full = base::StrCat({prefix, label});
      if (name == full) return true;
      if (name.starts_with(full) && (name[full.size()] == u',' || name[full.size()] == u' ')) return true;
    }
    return false;
  }
  // The same as the sidebar shows them now, by where they are.
  std::string SidebarShows(const std::vector<std::u16string>& labels) {
    views::test::RunScheduledLayout(&browser_view());
    views::View* const sidebar = browser_view().tab_strip_view();
    std::vector<std::tuple<int, int, std::string>> found;
    const auto walk = [&](auto&& self, views::View* view) -> void {
      if (!view->GetVisible() || view->bounds().IsEmpty()) return;
      for (const std::u16string& label : labels)
        if (Names(view->GetViewAccessibility().GetCachedName(), label)) {
          const gfx::Rect at = view->GetBoundsInScreen();
          found.emplace_back(at.y(), at.x(), Utf8(label));
          return;
        }
      for (views::View* child : view->children()) self(self, child);
    };
    walk(walk, sidebar);
    std::ranges::sort(found);
    std::string out;
    for (const auto& [y, x, label] : found) out += " " + label;
    return out;
  }
  // Both Spaces, one after the other, in the sidebar; then back to the page with `home_` shown.
  void ExpectSidebarAgrees() {
    std::vector<std::pair<std::string, std::vector<std::u16string>>> wanted;
    for (const auto& [name, id] : {std::pair("Home", home_), std::pair("Work", work_)}) wanted.emplace_back(id, SidebarLabels(name));
    ClosePage();
    const std::string shown = ActiveSpace(browser());
    for (const auto& [id, labels] : wanted) {
      ASSERT_TRUE(ActiveSpace(browser()) == id || SwitchSpace(browser(), id));
      std::string expected;
      for (const std::u16string& label : labels) expected += " " + Utf8(label);
      Soon([&] { return SidebarShows(labels) == expected; });
      EXPECT_EQ(SidebarShows(labels), expected) << "the sidebar, " << (id == home_ ? "Home" : "Work");
    }
    if (ActiveSpace(browser()) != shown) ASSERT_TRUE(SwitchSpace(browser(), shown));
    OpenPage();
  }

  // Both cards are as said, the tabs and the sidebar have the same, and the window is where it was.
  void Verify(const std::string& home, const std::string& work) {
    Soon([&] { return Describe("Home") == home && Describe("Work") == work; });
    EXPECT_EQ(Describe("Home"), home);
    EXPECT_EQ(Describe("Work"), work);
    ExpectWindowStayed();
    ExpectTabsAgree({"Home", "Work"});
    ExpectSidebarAgrees();
  }
  void ExpectWindowStayed() {
    EXPECT_EQ(window_bounds(), before_) << "the window moved";
    EXPECT_EQ(Windows().size(), windows_) << "a window came or went";
  }

  // --- the mouse and the keyboard -----------------------------------------------------------------------------------------------------------------------------------------------------------------
  bool Soon(base::FunctionRef<bool()> condition) {
    return base::test::RunUntil([&] { return condition(); });
  }
  void Pause(base::TimeDelta time) {
    const base::TimeTicks start = base::TimeTicks::Now();
    EXPECT_TRUE(Soon([&] { return base::TimeTicks::Now() - start > time; }));
  }
  void MoveTo(gfx::Point at) {
    ASSERT_TRUE(ui_controls::SendMouseMove(at.x(), at.y()));
    ASSERT_TRUE(Soon([&] {
      const gfx::Vector2d off = display::Screen::Get()->GetCursorScreenPoint() - at;
      return std::abs(off.x()) <= 2 && std::abs(off.y()) <= 2;
    })) << "the pointer is at " << display::Screen::Get()->GetCursorScreenPoint().ToString() << ", not at " << at.ToString() << ": does somebody else use the mouse?";
    Pause(base::Milliseconds(30));
  }
  static void Button(int state, ui_controls::MouseButton button = ui_controls::LEFT) { ASSERT_TRUE(ui_controls::SendMouseEvents(button, state)); }
  // So that a press does not go on the ones before it.
  void LetClicksExpire() { Pause(views::GetDoubleClickInterval() + base::Milliseconds(100)); }
  void Click(gfx::Point at, ui_controls::MouseButton button = ui_controls::LEFT) {
    MoveTo(at);
    LetClicksExpire();
    Button(ui_controls::DOWN | ui_controls::UP, button);
    Pause(base::Milliseconds(250));
  }
  // The left button goes down at `from`, and the pointer goes on to `to` in steps, the button still down.
  void DragTo(gfx::Point from, gfx::Point to) {
    MoveTo(from);
    LetClicksExpire();
    Button(ui_controls::DOWN);
    Pause(base::Milliseconds(80));
    Glide(from, to);
  }
  void Glide(gfx::Point from, gfx::Point to) {
    const gfx::Vector2d by = to - from;
    for (int step = 1; step <= 6; ++step) MoveTo(from + gfx::Vector2d(by.x() * step / 6, by.y() * step / 6));
    MoveTo(to + gfx::Vector2d(3, 0));
    MoveTo(to);
    Pause(base::Milliseconds(120));
  }
  void LetGo() {
    Button(ui_controls::UP);
    Pause(base::Milliseconds(300));
  }
  void Drag(gfx::Point from, gfx::Point to) {
    before_ = window_bounds();
    DragTo(from, to);
    LetGo();
  }
  static void SendKey(WORD key, bool down) {
    INPUT input = {.type = INPUT_KEYBOARD};
    input.ki.wVk = key;
    input.ki.wScan = static_cast<WORD>(::MapVirtualKeyW(key, MAPVK_VK_TO_VSC));
    input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    ASSERT_EQ(::SendInput(1, &input, sizeof(input)), 1u);
  }
  // A click with Ctrl (`VK_CONTROL`) or Shift (`VK_SHIFT`) held.
  void ClickWith(WORD key, gfx::Point at) {
    MoveTo(at);
    LetClicksExpire();
    SendKey(key, true);
    Pause(base::Milliseconds(80));
    Button(ui_controls::DOWN | ui_controls::UP);
    Pause(base::Milliseconds(250));
    SendKey(key, false);
    Pause(base::Milliseconds(100));
  }
  // The wheel turned by `notches` (down is negative) where the pointer is.
  void Wheel(int notches) {
    INPUT input = {.type = INPUT_MOUSE};
    input.mi.mouseData = static_cast<DWORD>(notches * WHEEL_DELTA);
    input.mi.dwFlags = MOUSEEVENTF_WHEEL;
    ASSERT_EQ(::SendInput(1, &input, sizeof(input)), 1u);
    Pause(base::Milliseconds(350));
  }
  void Press(ui::KeyboardCode key, bool shift = false, bool ctrl = false) {
    ASSERT_TRUE(ui_test_utils::SendKeyPressSync(browser(), key, ctrl, shift, false, false));
    Pause(base::Milliseconds(100));
  }

  // --- menus and pictures -------------------------------------------------------------------------------------------------------------------------------------------------------------------------
  static bool MenuOpen() { return views::MenuController::GetActiveInstance() != nullptr; }
  static std::string MenuItems() {
    std::string out;
    for (views::Widget* widget : views::test::WidgetTest::GetAllWidgets())
      if (widget->IsVisible() && widget->GetRootView())
        for (views::MenuItemView* item : All<views::MenuItemView>(widget->GetRootView()))
          if (!item->title().empty()) out += "[" + Utf8(item->title()) + "]";
    return out;
  }
  void CloseMenu() {
    if (auto* menu = views::MenuController::GetActiveInstance()) menu->Cancel(views::MenuController::ExitType::kAll);
    ASSERT_TRUE(Soon([] { return !MenuOpen(); }));
    Pause(base::Milliseconds(150));
  }
  // The items of the menu a right click there opens ("" for none), which is shut again.
  std::string MenuAt(gfx::Point at) {
    Click(at, ui_controls::RIGHT);
    Pause(base::Milliseconds(300));
    if (!MenuOpen()) return "";
    const std::string items = MenuItems();
    CloseMenu();
    return items;
  }
  // The item of the open menu with one of these words.
  static views::MenuItemView* MenuItem(std::initializer_list<std::u16string_view> words) {
    for (views::Widget* widget : views::test::WidgetTest::GetAllWidgets())
      if (widget->IsVisible() && widget->GetRootView())
        for (views::MenuItemView* item : All<views::MenuItemView>(widget->GetRootView()))
          if (std::ranges::contains(words, std::u16string_view(item->title()))) return item;
    return nullptr;
  }
  // The sidebar's row (or tile, or folder) of that name.
  views::View* InSidebar(const std::u16string& label) {
    views::test::RunScheduledLayout(&browser_view());
    views::View* found = nullptr;
    const auto walk = [&](auto&& self, views::View* view) -> void {
      if (found || !view->GetVisible() || view->bounds().IsEmpty()) return;
      if (Names(view->GetViewAccessibility().GetCachedName(), label)) {
        found = view;
        return;
      }
      for (views::View* child : view->children()) self(self, child);
    };
    walk(walk, browser_view().tab_strip_view());
    return found;
  }
  void SetWindow(const gfx::Rect& bounds) {
    browser()->GetWindow()->SetBounds(bounds);
    ASSERT_TRUE(Soon([&] { return window_bounds() == bounds; })) << window_bounds().ToString();
    before_ = window_bounds();
    Pause(base::Milliseconds(250));
  }
  // What is on the screen where the window is, into the folder CRESCENT_SHOTS names.
  void Picture(const std::string& name) {
    const std::string folder = ShotsFolder();
    if (folder.empty()) return;
    Pause(base::Milliseconds(400));
    RECT rect = {};
    ASSERT_TRUE(::GetWindowRect(views::HWNDForWidget(browser_view().GetWidget()), &rect));
    const int width = rect.right - rect.left, height = rect.bottom - rect.top;
    BITMAPINFO info = {};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
    void* bits = nullptr;
    HDC screen = ::GetDC(nullptr);
    HDC memory = ::CreateCompatibleDC(screen);
    HBITMAP bitmap = ::CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = ::SelectObject(memory, bitmap);
    ::BitBlt(memory, 0, 0, width, height, screen, rect.left, rect.top, SRCCOPY | CAPTUREBLT);
    ::GdiFlush();
    SkBitmap picture;
    picture.allocPixels(SkImageInfo::Make(width, height, kBGRA_8888_SkColorType, kOpaque_SkAlphaType));
    UNSAFE_BUFFERS(memcpy(picture.getPixels(), bits, picture.computeByteSize()));
    ::SelectObject(memory, old);
    ::DeleteObject(bitmap);
    ::DeleteDC(memory);
    ::ReleaseDC(nullptr, screen);
    const auto png = gfx::PNGCodec::EncodeBGRASkBitmap(picture, /*discard_transparency=*/true);
    ASSERT_TRUE(png);
    base::ScopedAllowBlockingForTesting allow;
    const base::FilePath path = base::FilePath::FromUTF8Unsafe(folder);
    ASSERT_TRUE(base::CreateDirectory(path));
    ASSERT_TRUE(base::WriteFile(path.AppendASCII(name + ".png"), *png));
  }

  // --- refusals, selections and what lies where --------------------------------------------------------------------------------------------------------------------------------------------------
  // What the copy that follows the pointer says about the place under it ("" when it says nothing, or there is no copy).
  std::string Reason() {
    for (views::View* ghost : OfClass(&browser_view(), "SpaceRowGhost")) {
      const auto labels = All<views::Label>(ghost);
      if (labels.size() > 1) return Utf8(labels.back()->GetText());
    }
    return "";
  }
  bool Dragging() { return !OfClass(&browser_view(), "SpaceRowGhost").empty(); }
  // A drop there is refused, with these words ("": none are due), and changes nothing.
  void Refused(gfx::Point from, gfx::Point to, const std::string& why) {
    SCOPED_TRACE(why + " at " + to.ToString());
    const std::string home = Describe("Home"), work = Describe("Work");
    before_ = window_bounds();
    DragTo(from, to);
    EXPECT_TRUE(Dragging());
    EXPECT_EQ(Reason(), why);
    LetGo();
    Pause(base::Milliseconds(300));
    EXPECT_FALSE(Dragging());
    EXPECT_EQ(Describe("Home"), home);
    EXPECT_EQ(Describe("Work"), work);
    ExpectWindowStayed();
  }
  // Escape while the button is still down puts it all back.
  void Escaped(gfx::Point from, gfx::Point to) {
    SCOPED_TRACE("escaped at " + to.ToString());
    const std::string home = Describe("Home"), work = Describe("Work");
    before_ = window_bounds();
    DragTo(from, to);
    EXPECT_TRUE(Dragging());
    Press(ui::VKEY_ESCAPE);
    EXPECT_TRUE(Soon([&] { return !Dragging(); }));
    EXPECT_TRUE(PageOpen()) << "Escape closed the page";
    Glide(to, to + gfx::Vector2d(0, 20));
    EXPECT_FALSE(Dragging()) << "the drag came back";
    LetGo();
    EXPECT_EQ(Describe("Home"), home);
    EXPECT_EQ(Describe("Work"), work);
    ExpectWindowStayed();
  }
  std::set<std::string> Selected() {
    std::set<std::string> out;
    for (tabs::TabInterface* tab : *model())
      if (tab->IsSelected()) out.insert(TitleOf(tab));
    return out;
  }
  std::string InFront() { return TitleOf(model()->GetActiveTab()); }
  static views::ScrollView* ScrollOf(views::View* view) {
    for (views::View* at = view; at; at = at->parent())
      if (auto* scroll = views::AsViewClass<views::ScrollView>(at)) return scroll;
    return nullptr;
  }
  static gfx::Rect VisibleOnScreen(views::View* view) {
    gfx::Rect rect = view->GetVisibleBounds();
    views::View::ConvertRectToScreen(view, &rect);
    return rect;
  }
  views::View* Focused() { return browser_view().GetWidget()->GetFocusManager()->GetFocusedView(); }
  std::string FocusedName() { return Focused() ? Utf8(Focused()->GetViewAccessibility().GetCachedName()) : ""; }
  // Shift+Tab back from the card's "Space options" button until the keyboard is on a Favorite's tile.
  void TabToTile(std::string_view space) {
    views::View* const options = FindByName(Card(space), u"Space options: " + Utf16(space));
    ASSERT_TRUE(options);
    browser_view().GetWidget()->GetFocusManager()->SetFocusedView(options);  // (as Tab would leave it there)
    for (int i = 0; i < 12 && !views::AsViewClass<CardFavoriteTile>(Focused()); ++i) Press(ui::VKEY_TAB, /*shift=*/true);
    ASSERT_TRUE(views::AsViewClass<CardFavoriteTile>(Focused())) << "Shift+Tab reached no tile; it is on " << FocusedName();
  }
  // Every part of a card as it shows: tiles, rows, and the buttons of the title and the foot. None lies over another, and no card over another.
  void ExpectNothingOverlaps() {
    std::vector<gfx::Rect> cards;
    for (views::View* card : OfClass(&browser_view(), "SpaceCard")) {
      std::vector<std::pair<std::string, gfx::Rect>> parts;
      for (CardFavoriteTile* tile : All<CardFavoriteTile>(card)) parts.emplace_back("tile " + Utf8(tile->favorite().title), VisibleOnScreen(tile));
      for (SidebarRowList* list : All<SidebarRowList>(card)) {
        const gfx::Rect shows = VisibleOnScreen(ScrollOf(list));
        for (const auto& shown : list->ShownRows()) {
          const SpaceOutlineRow& row = list->rows()[shown.index];
          gfx::Rect at = shown.screen;
          // (the line before Today has a band taller than the gap it stands in, for its "Clear": it reaches 2 px into the rows beside it)
          if (row.kind == Kind::kDivider) at.Inset(gfx::Insets::VH(2, 0));
          parts.emplace_back("row " + Utf8(row.title), gfx::IntersectRects(at, shows));
        }
      }
      for (views::View* view : All<views::View>(card)) {
        const std::u16string name = view->GetViewAccessibility().GetCachedName();
        for (std::u16string_view start : {u"Choose Space Icon: ", u"Show Space: ", u"Space options: ", u"Move ", u"Profile: ", u"Edit Theme: "})
          if (name.starts_with(start)) parts.emplace_back(Utf8(name), VisibleOnScreen(view));
      }
      const gfx::Rect whole = VisibleOnScreen(card);
      if (whole.IsEmpty()) continue;  // scrolled out of the board
      for (size_t i = 0; i < parts.size(); ++i) {
        if (parts[i].second.IsEmpty()) continue;
        for (size_t j = i + 1; j < parts.size(); ++j)
          EXPECT_FALSE(parts[i].second.Intersects(parts[j].second))
              << parts[i].first << " " << parts[i].second.ToString() << " lies over " << parts[j].first << " " << parts[j].second.ToString();
        EXPECT_TRUE(whole.Contains(parts[i].second)) << parts[i].first << " " << parts[i].second.ToString() << " leaves its card " << whole.ToString();
      }
      for (const gfx::Rect& other : cards) EXPECT_FALSE(whole.Intersects(other)) << whole.ToString() << " lies over the card " << other.ToString();
      cards.push_back(whole);
    }
    EXPECT_GE(cards.size(), 1u);
  }
  // A view of the card whose name begins so; `lowest`: the one nearest the foot (the card has two "Space options" buttons).
  views::View* InCard(std::string_view space, std::u16string_view start, bool lowest = false) {
    views::View* found = nullptr;
    for (views::View* view : All<views::View>(Card(space)))
      if (view->GetViewAccessibility().GetCachedName().starts_with(start) && !view->bounds().IsEmpty())
        if (!found || (lowest && view->GetBoundsInScreen().y() > found->GetBoundsInScreen().y())) found = view;
    return found;
  }
  static size_t VisibleWidgets() {
    size_t count = 0;
    for (views::Widget* widget : views::test::WidgetTest::GetAllWidgets()) count += widget->IsVisible();
    return count;
  }
  // The Spaces' cards from left to right, by name.
  std::string Order() {
    views::test::RunScheduledLayout(&browser_view());
    std::vector<std::pair<int, std::string>> at;
    for (views::View* view : All<views::View>(&browser_view()))
      if (const std::u16string name = view->GetViewAccessibility().GetCachedName(); name.starts_with(u"Show Space: "))
        at.emplace_back(view->GetBoundsInScreen().x(), Utf8(name.substr(12)));
    std::ranges::sort(at);
    std::string out;
    for (const auto& [x, name] : at) out += " " + name;
    return out;
  }

  std::string home_, work_, reading_, later_;
  size_t windows_ = 1;
  int identities_ = 0;
};

constexpr char kHome[] = "F: Fav1 Fav2 | P: Reading( Nest1 Nest2 ) Pin1 Pin2 | T: Start Day1 Day2";
constexpr char kWork[] = "F: Fav1 Fav2 | P: Later( Nest3 ) Pin3 Pin4 | T: Day3";

// What the other tests start from.
IN_PROC_BROWSER_TEST_F(SpacesPageTest, TheCardsShowWhatTheWindowHas) {
  MakeSpaces();
  OpenPage();
  Picture("start");
  Verify(kHome, kWork);
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, APinIsDraggedToEveryPlace) {
  MakeSpaces();
  OpenPage();
  {
    SCOPED_TRACE("before another pin of its card");
    Drag(On("Home", "Pin2"), Before("Home", "Pin1"));
    Verify("F: Fav1 Fav2 | P: Reading( Nest1 Nest2 ) Pin2 Pin1 | T: Start Day1 Day2", kWork);
  }
  {
    SCOPED_TRACE("into a folder of its card");
    Drag(On("Home", "Pin2"), On("Home", "Reading"));
    Verify("F: Fav1 Fav2 | P: Reading( Nest1 Nest2 Pin2 ) Pin1 | T: Start Day1 Day2", kWork);
  }
  {
    SCOPED_TRACE("among the pins of another card");
    Drag(On("Home", "Pin1"), Before("Work", "Pin3"));
    Verify("F: Fav1 Fav2 | P: Reading( Nest1 Nest2 Pin2 ) | T: Start Day1 Day2", "F: Fav1 Fav2 | P: Later( Nest3 ) Pin1 Pin3 Pin4 | T: Day3");
  }
  {
    SCOPED_TRACE("into a folder of another card");
    Drag(On("Work", "Pin3"), On("Home", "Reading"));
    Verify("F: Fav1 Fav2 | P: Reading( Nest1 Nest2 Pin2 Pin3 ) | T: Start Day1 Day2", "F: Fav1 Fav2 | P: Later( Nest3 ) Pin1 Pin4 | T: Day3");
  }
  {
    SCOPED_TRACE("among the Favorites");
    const gfx::Rect last = Tile("Home", "Fav2");
    Drag(On("Work", "Pin4"), {last.right() - 6, last.CenterPoint().y()});
    Verify("F: Fav1 Fav2 Pin4 | P: Reading( Nest1 Nest2 Pin2 Pin3 ) | T: Start Day1 Day2", "F: Fav1 Fav2 Pin4 | P: Later( Nest3 ) Pin1 | T: Day3");
  }
  {
    SCOPED_TRACE("into the Today of another card");
    Drag(On("Work", "Pin1"), Before("Home", "Day1"));
    Verify("F: Fav1 Fav2 Pin4 | P: Reading( Nest1 Nest2 Pin2 Pin3 ) | T: Start Pin1 Day1 Day2", "F: Fav1 Fav2 Pin4 | P: Later( Nest3 ) | T: Day3");
  }
  Picture("after-pins");
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, AFavoriteIsDraggedToEveryPlace) {
  MakeSpaces();
  OpenPage();
  {
    SCOPED_TRACE("to another place among the Favorites");
    const gfx::Rect first = Tile("Home", "Fav1");
    Drag(OnTile("Home", "Fav2"), {first.x() + 4, first.CenterPoint().y()});
    Verify("F: Fav2 Fav1 | P: Reading( Nest1 Nest2 ) Pin1 Pin2 | T: Start Day1 Day2", "F: Fav2 Fav1 | P: Later( Nest3 ) Pin3 Pin4 | T: Day3");
  }
  {
    SCOPED_TRACE("among the pins of its card");
    Drag(OnTile("Home", "Fav1"), Before("Home", "Pin1"));
    Picture("favorite-made-a-pin");
    Verify("F: Fav2 | P: Reading( Nest1 Nest2 ) Fav1 Pin1 Pin2 | T: Start Day1 Day2", "F: Fav2 | P: Later( Nest3 ) Pin3 Pin4 | T: Day3");
  }
  {
    SCOPED_TRACE("into a folder of another card");
    Drag(OnTile("Home", "Fav2"), On("Work", "Later"));
    Verify("F: | P: Reading( Nest1 Nest2 ) Fav1 Pin1 Pin2 | T: Start Day1 Day2", "F: | P: Later( Nest3 Fav2 ) Pin3 Pin4 | T: Day3");
  }
  Picture("no-favorites");
  {
    SCOPED_TRACE("onto the card that asks for Favorites");
    Drag(On("Home", "Pin1"), Grid("Home"));
    Verify("F: Pin1 | P: Reading( Nest1 Nest2 ) Fav1 Pin2 | T: Start Day1 Day2", "F: Pin1 | P: Later( Nest3 Fav2 ) Pin3 Pin4 | T: Day3");
  }
  {
    SCOPED_TRACE("into the Today of another card");
    Drag(OnTile("Home", "Pin1"), Before("Work", "Day3"));
    Verify("F: | P: Reading( Nest1 Nest2 ) Fav1 Pin2 | T: Start Day1 Day2", "F: | P: Later( Nest3 Fav2 ) Pin3 Pin4 | T: Pin1 Day3");
  }
  {
    SCOPED_TRACE("from another card's Favorites into the Today of this one");
    Drag(On("Home", "Pin2"), Grid("Work"));
    Verify("F: Pin2 | P: Reading( Nest1 Nest2 ) Fav1 | T: Start Day1 Day2", "F: Pin2 | P: Later( Nest3 Fav2 ) Pin3 Pin4 | T: Pin1 Day3");
    Drag(OnTile("Work", "Pin2"), Before("Home", "Day2"));
    Verify("F: | P: Reading( Nest1 Nest2 ) Fav1 | T: Start Day1 Pin2 Day2", "F: | P: Later( Nest3 Fav2 ) Pin3 Pin4 | T: Pin1 Day3");
  }
}

// A Favorite taken out of the grid is a pin's row in the sidebar at once, and a pin put in it a tile, also when its tab has nowhere to go in the strip (the last Favorite, the first pin).
IN_PROC_BROWSER_TEST_F(SpacesPageTest, TheSidebarFollowsAFavoriteThatStaysPutInTheStrip) {
  MakeSpaces();
  for (int i = 0; i < model()->count(); ++i)
    if (TitleOf(model()->GetTabAtIndex(i)) == "Fav2") model()->ActivateTabAt(i);
  ASSERT_EQ(InFront(), "Fav2");
  content::WebContents* const fav = model()->GetActiveWebContents();
  const int index = model()->active_index();
  // A tile shares the sidebar's width with the next one; a row has all of it.
  const auto tile = [&] {
    views::test::RunScheduledLayout(&browser_view());
    views::View* const two = InSidebar(u"Fav2");
    views::View* const pin = InSidebar(u"Pin2");
    return two && pin && two->width() < pin->width();
  };
  EXPECT_TRUE(Soon(tile));
  Press(ui::VKEY_D, /*shift=*/false, /*ctrl=*/true);  // (on a Favorite: back among the pins)
  ASSERT_TRUE(Soon([&] { return !IsFavorite(fav); }));
  EXPECT_EQ(model()->GetIndexOfWebContents(fav), index);
  EXPECT_TRUE(Soon([&] { return !tile(); })) << "no longer a Favorite, it is still a tile";
  Picture("sidebar-unfavorited");
  ASSERT_TRUE(chrome::ExecuteCommand(browser(), kToggleFavoriteCommand));  // "Add or Remove Favorite"
  ASSERT_TRUE(Soon([&] { return IsFavorite(fav); }));
  EXPECT_EQ(model()->GetIndexOfWebContents(fav), index);
  EXPECT_TRUE(Soon(tile)) << "a Favorite again, it is still a row";
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, ATodayTabIsDraggedToEveryPlace) {
  MakeSpaces();
  OpenPage();
  {
    SCOPED_TRACE("to another place in its Today");
    Drag(On("Home", "Day2"), Before("Home", "Day1"));
    Verify("F: Fav1 Fav2 | P: Reading( Nest1 Nest2 ) Pin1 Pin2 | T: Start Day2 Day1", kWork);
  }
  {
    SCOPED_TRACE("into the Today of another card");
    Drag(On("Home", "Day1"), After("Work", "Day3"));
    Verify("F: Fav1 Fav2 | P: Reading( Nest1 Nest2 ) Pin1 Pin2 | T: Start Day2", "F: Fav1 Fav2 | P: Later( Nest3 ) Pin3 Pin4 | T: Day3 Day1");
  }
  {
    SCOPED_TRACE("among the pins of another card");
    Drag(On("Home", "Day2"), Before("Work", "Pin3"));
    Verify("F: Fav1 Fav2 | P: Reading( Nest1 Nest2 ) Pin1 Pin2 | T: Start", "F: Fav1 Fav2 | P: Later( Nest3 ) Day2 Pin3 Pin4 | T: Day3 Day1");
  }
  {
    SCOPED_TRACE("into a folder of another card");
    Drag(On("Work", "Day1"), On("Home", "Reading"));
    Verify("F: Fav1 Fav2 | P: Reading( Nest1 Nest2 Day1 ) Pin1 Pin2 | T: Start", "F: Fav1 Fav2 | P: Later( Nest3 ) Day2 Pin3 Pin4 | T: Day3");
  }
  {
    SCOPED_TRACE("among the Favorites");
    const gfx::Rect last = Tile("Work", "Fav2");
    Drag(On("Work", "Day3"), {last.right() - 6, last.CenterPoint().y()});
    Verify("F: Fav1 Fav2 Day3 | P: Reading( Nest1 Nest2 Day1 ) Pin1 Pin2 | T: Start", "F: Fav1 Fav2 Day3 | P: Later( Nest3 ) Day2 Pin3 Pin4 | T:");
  }
}

// The middle of a row joins it, on its card and from another one (sidebar_row_drop.h: TodayDropAt); its edges, above, place the page before or after it.
IN_PROC_BROWSER_TEST_F(SpacesPageTest, ADropOnTheMiddleOfARowMakesASplitView) {
  MakeSpaces();
  OpenPage();
  const auto split_with = [&](std::string_view one, std::string_view other) {
    std::vector<std::optional<split_tabs::SplitTabId>> splits;
    for (tabs::TabInterface* tab : *model())
      if (TitleOf(tab) == one || TitleOf(tab) == other) splits.push_back(tab->GetSplit());
    return splits.size() == 2 && splits[0] && splits[0] == splits[1];
  };
  Drag(On("Home", "Day2"), On("Home", "Day1"));
  EXPECT_TRUE(Soon([&] { return split_with("Day1", "Day2"); })) << Describe("Home");
  Picture("card-split");
  EXPECT_TRUE(PageOpen());
  ExpectWindowStayed();
  Drag(On("Work", "Day3"), On("Home", "Start"));
  EXPECT_TRUE(Soon([&] { return split_with("Start", "Day3"); })) << Describe("Home") << " / " << Describe("Work");
  EXPECT_TRUE(split_with("Day1", "Day2"));
  EXPECT_TRUE(PageOpen());
  ExpectWindowStayed();
  for (const auto& [page, count] : Pages()) EXPECT_EQ(count, 1) << page;
}

// A click on a row or a tile opens its page beside the Spaces page, which stays as it is; the window shows the Space of the card.
IN_PROC_BROWSER_TEST_F(SpacesPageTest, AClickOpensThePageAndTheSpacesPageStays) {
  MakeSpaces();
  OpenPage();
  before_ = window_bounds();
  Click(On("Work", "Day3"));
  EXPECT_TRUE(Soon([&] { return InFront() == "Day3" && ActiveSpace(browser()) == work_; })) << InFront();
  EXPECT_TRUE(PageOpen());
  Click(OnTile("Home", "Fav1"));
  EXPECT_TRUE(Soon([&] { return InFront() == "Fav1"; })) << InFront();
  EXPECT_TRUE(PageOpen());
  Click(On("Home", "Day1"));
  EXPECT_TRUE(Soon([&] { return InFront() == "Day1" && ActiveSpace(browser()) == home_; })) << InFront();
  EXPECT_TRUE(PageOpen());
  ExpectWindowStayed();
  // (the page left at once has its title only when it has loaded)
  EXPECT_TRUE(Soon([&] { return Describe("Home") == kHome && Describe("Work") == kWork; })) << Describe("Home") << " / " << Describe("Work");
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, APinInAFolderAndAFolderAreDragged) {
  MakeSpaces();
  OpenPage();
  {
    SCOPED_TRACE("a pin out of its folder");
    Drag(On("Home", "Nest1"), Before("Home", "Pin2"));
    Verify("F: Fav1 Fav2 | P: Reading( Nest2 ) Pin1 Nest1 Pin2 | T: Start Day1 Day2", kWork);
  }
  {
    SCOPED_TRACE("a pin out of its folder into one of another card");
    Drag(On("Home", "Nest2"), On("Work", "Later"));
    Verify("F: Fav1 Fav2 | P: Reading( ) Pin1 Nest1 Pin2 | T: Start Day1 Day2", "F: Fav1 Fav2 | P: Later( Nest3 Nest2 ) Pin3 Pin4 | T: Day3");
  }
  {
    SCOPED_TRACE("a folder to another card");
    Drag(On("Work", "Later"), Before("Home", "Pin1"));
    Verify("F: Fav1 Fav2 | P: Reading( ) Later( Nest3 Nest2 ) Pin1 Nest1 Pin2 | T: Start Day1 Day2", "F: Fav1 Fav2 | P: Pin3 Pin4 | T: Day3");
  }
  {
    SCOPED_TRACE("a folder into a folder");
    Drag(On("Home", "Later"), On("Home", "Reading"));
    Verify("F: Fav1 Fav2 | P: Reading( Later( Nest3 Nest2 ) ) Pin1 Nest1 Pin2 | T: Start Day1 Day2", "F: Fav1 Fav2 | P: Pin3 Pin4 | T: Day3");
  }
  {
    SCOPED_TRACE("a folder with a folder in it to another card");
    Drag(On("Home", "Reading"), Before("Work", "Pin3"));
    Verify("F: Fav1 Fav2 | P: Pin1 Nest1 Pin2 | T: Start Day1 Day2", "F: Fav1 Fav2 | P: Reading( Later( Nest3 Nest2 ) ) Pin3 Pin4 | T: Day3");
  }
  Picture("after-folders");
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, RefusedDropsChangeNothing) {
  MakeSpaces();
  AddUnloadedSpaceTabs(browser(), {Asleep("Nap")}, home_);
  AddUnloadedSpaceTabs(browser(), {Asleep("Nap2")}, work_);
  SetWindow({4, 4, 1100, 660});
  OpenPage();
  Picture("snoozed");
  const std::string home = Describe("Home"), work = Describe("Work");
  Refused(On("Home", "Reading"), Grid("Home"), "Folders can't be Favorites");
  Refused(On("Home", "Reading"), Grid("Work"), "Folders can't be Favorites");
  Refused(On("Home", "Reading"), On("Home", "Day1"), "A folder can't go to Today");
  Refused(On("Home", "Pin1"), Snoozed("Home"), "Can't snooze by dragging");
  Refused(On("Home", "Pin1"), Snoozed("Work"), "Can't snooze by dragging");
  Refused(OnTile("Home", "Fav1"), Snoozed("Home"), "Can't snooze by dragging");
  Refused(On("Home", "Day1"), Snoozed("Work"), "Can't snooze by dragging");
  Refused(On("Home", "Nest1"), Snoozed("Home"), "Can't snooze by dragging");
  Refused(On("Home", "Reading"), Snoozed("Work"), "Can't snooze by dragging");
  // Onto the page beside the cards and out of the window: no window of its own, no split view.
  const gfx::Rect window = window_bounds();
  Refused(On("Home", "Pin1"), {window.right() - 150, window.CenterPoint().y()}, "");
  Refused(On("Home", "Day1"), {window.right() - 150, window.CenterPoint().y()}, "");
  Refused(On("Home", "Day1"), {window.right() + 80, window.CenterPoint().y()}, "");
  Refused(On("Home", "Pin1"), {window.right() + 80, window.CenterPoint().y()}, "");
  Refused(OnTile("Home", "Fav1"), {window.right() + 80, window.CenterPoint().y()}, "");
  EXPECT_EQ(Describe("Home"), home);
  EXPECT_EQ(Describe("Work"), work);
  ExpectTabsAgree({"Home", "Work"});
  EXPECT_FALSE(SplitTargetShows());
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, EscapePutsAllBack) {
  MakeSpaces();
  OpenPage();
  Escaped(On("Home", "Pin1"), Before("Work", "Pin3"));
  Escaped(OnTile("Home", "Fav1"), Before("Work", "Pin3"));
  Escaped(On("Home", "Day1"), On("Home", "Reading"));
  Escaped(On("Home", "Reading"), Before("Work", "Pin3"));
  Escaped(On("Home", "Pin2"), Grid("Home"));
  Verify(kHome, kWork);
  // And the next drag is a drag.
  Drag(On("Home", "Pin2"), Before("Home", "Pin1"));
  Verify("F: Fav1 Fav2 | P: Reading( Nest1 Nest2 ) Pin2 Pin1 | T: Start Day1 Day2", kWork);
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, CtrlClickSelectsAndTheSelectionIsDraggedAsOne) {
  MakeSpaces();
  OpenPage();
  const size_t tabs = model()->count();
  ClickWith(VK_CONTROL, On("Home", "Pin1"));
  ClickWith(VK_CONTROL, On("Home", "Pin2"));
  EXPECT_FALSE(MenuOpen());
  EXPECT_TRUE(PageOpen()) << "Ctrl-click showed the page of the row";
  EXPECT_EQ(static_cast<size_t>(model()->count()), tabs) << "Ctrl-click opened a tab";
  EXPECT_EQ(Windows().size(), 1u);
  if (Selected().contains("Start")) ClickWith(VK_CONTROL, On("Home", "Start"));
  EXPECT_EQ(Selected(), (std::set<std::string>{"Pin1", "Pin2"}));
  Picture("selected");
  // Taken by the second, they land in their order.
  Drag(On("Home", "Pin2"), Before("Work", "Pin3"));
  Verify("F: Fav1 Fav2 | P: Reading( Nest1 Nest2 ) | T: Start Day1 Day2", "F: Fav1 Fav2 | P: Later( Nest3 ) Pin1 Pin2 Pin3 Pin4 | T: Day3");
  // On the card of a Space the window does not show, a Ctrl-click selects nothing and opens nothing.
  const std::set<std::string> selected = Selected();
  const std::string front = InFront();
  ClickWith(VK_CONTROL, On("Work", "Pin3"));
  EXPECT_EQ(Selected(), selected);
  EXPECT_EQ(InFront(), front);
  EXPECT_TRUE(PageOpen());
  EXPECT_FALSE(MenuOpen());
  EXPECT_EQ(Windows().size(), 1u);
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, ShiftClickSelectsARangeAndItIsDraggedAsOne) {
  MakeSpaces();
  OpenPage();
  const size_t tabs = model()->count();
  ClickWith(VK_SHIFT, On("Home", "Day2"));
  EXPECT_EQ(Selected(), (std::set<std::string>{"Start", "Day1", "Day2"}));
  EXPECT_TRUE(PageOpen());
  EXPECT_EQ(static_cast<size_t>(model()->count()), tabs);
  EXPECT_EQ(Windows().size(), 1u);
  Drag(On("Home", "Day1"), Before("Work", "Day3"));
  Verify("F: Fav1 Fav2 | P: Reading( Nest1 Nest2 ) Pin1 Pin2 | T:", "F: Fav1 Fav2 | P: Later( Nest3 ) Pin3 Pin4 | T: Start Day1 Day2 Day3");
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, ASelectionWithAFavoriteAndAFolderPinIsOneBlock) {
  MakeSpaces();
  OpenPage();
  ClickWith(VK_CONTROL, OnTile("Home", "Fav2"));
  ClickWith(VK_CONTROL, On("Home", "Nest1"));
  ClickWith(VK_CONTROL, On("Home", "Day2"));
  EXPECT_TRUE(PageOpen());
  if (Selected().contains("Start")) ClickWith(VK_CONTROL, On("Home", "Start"));
  EXPECT_EQ(Selected(), (std::set<std::string>{"Fav2", "Nest1", "Day2"}));
  Drag(On("Home", "Day2"), Before("Home", "Pin2"));
  Verify("F: Fav1 | P: Reading( Nest2 ) Pin1 Fav2 Nest1 Day2 Pin2 | T: Start Day1", "F: Fav1 | P: Later( Nest3 ) Pin3 Pin4 | T: Day3");
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, MoreRowsThanFitScrollByTheWheelAndByADragAtTheEdge) {
  work_ = AddSpace(browser()->GetProfile(), u"Work");
  std::vector<SpaceTabSpec> pages;
  for (int i = 1; i <= 30; ++i) pages.push_back(Favorite(base::StringPrintf("Fav%02d", i)));
  for (int i = 1; i <= 30; ++i) pages.push_back(Pin(base::StringPrintf("Row%02d", i)));
  AddUnloadedSpaceTabs(browser(), pages, home_);
  OpenPage();
  Picture("many");
  views::ScrollView* rows = ScrollOf(List("Home"));
  views::ScrollView* grid = views::ScrollView::GetScrollViewForContents(Favorites("Home"));
  ASSERT_TRUE(rows);
  ASSERT_TRUE(grid);
  const auto down = [](views::ScrollView* scroll) { return scroll->GetVisibleRect().y(); };
  const auto end = [](views::ScrollView* scroll) { return scroll->contents()->height() - scroll->GetVisibleRect().height(); };
  ASSERT_GT(end(rows), 100);
  ASSERT_GT(end(grid), 20);
  ExpectNothingOverlaps();
  for (views::ScrollView* scroll : {rows, grid}) {
    SCOPED_TRACE(scroll == rows ? "rows" : "Favorites");
    MoveTo(scroll->GetBoundsInScreen().CenterPoint());
    Wheel(-2);
    EXPECT_GT(down(scroll), 0);
    EXPECT_EQ(down(scroll == rows ? grid : rows), 0) << "the wheel scrolled the other part too";
    Wheel(30);
    EXPECT_EQ(down(scroll), 0);
  }
  // A pin held at the foot of the rows goes to the end of what there is, and back held at their head.
  before_ = window_bounds();
  const gfx::Rect box = rows->GetBoundsInScreen();
  const gfx::Point foot(box.x() + 70, box.bottom() - 8), head(box.x() + 70, box.y() + 8);
  DragTo(On("Home", "Row01"), foot);
  EXPECT_TRUE(Soon([&] { return down(rows) == end(rows); })) << down(rows) << " of " << end(rows);
  Glide(foot, After("Home", "Start"));
  LetGo();
  EXPECT_TRUE(Soon([&] { return Describe("Home").ends_with("| T: Start Row01"); })) << Describe("Home");
  ExpectWindowStayed();
  ExpectTabsAgree({"Home", "Work"});
  rows = ScrollOf(List("Home"));
  MoveTo(rows->GetBoundsInScreen().CenterPoint());
  Wheel(-30);
  ASSERT_EQ(down(rows), end(rows));
  DragTo(On("Home", "Row01"), head);
  EXPECT_TRUE(Soon([&] { return down(rows) == 0; })) << down(rows);
  Glide(head, Before("Home", "Row02"));
  LetGo();
  EXPECT_TRUE(Soon([&] { return Describe("Home").find("| P: Row01 Row02 ") != std::string::npos; })) << Describe("Home");
  EXPECT_TRUE(Describe("Home").ends_with("| T: Start")) << Describe("Home");
  ExpectWindowStayed();
  ExpectTabsAgree({"Home", "Work"});
  // The Favorites too.
  grid = views::ScrollView::GetScrollViewForContents(Favorites("Home"));
  const gfx::Rect tiles = grid->GetBoundsInScreen();
  const gfx::Point low(tiles.right() - 12, tiles.bottom() - 6);
  DragTo(OnTile("Home", "Fav01"), low);
  EXPECT_TRUE(Soon([&] { return down(grid) == end(grid); })) << down(grid) << " of " << end(grid);
  Glide(low, {tiles.right() - 8, Tile("Home", "Fav30").CenterPoint().y()});
  LetGo();
  EXPECT_TRUE(Soon([&] { return Describe("Home").find(" Fav30 Fav01 | P:") != std::string::npos; })) << Describe("Home");
  ExpectWindowStayed();
  ExpectTabsAgree({"Home", "Work"});
}

// A right click opens the menu of what is under the pointer, the one the sidebar opens for that same thing; the card's title keeps the Space's, the only one with "Delete Space" in it.
IN_PROC_BROWSER_TEST_F(SpacesPageTest, ARightClickOpensTheMenuOfWhatIsUnderThePointer) {
  MakeSpaces();
  OpenPage();
  const std::string front = InFront();
  before_ = window_bounds();
  const std::string tile = MenuAt(OnTile("Home", "Fav1"));
  Picture("menu-tile-closed");
  const std::string pin = MenuAt(On("Home", "Pin1"));
  const std::string today = MenuAt(On("Home", "Day1"));
  const std::string folder = MenuAt(On("Home", "Reading"));
  const std::string theirs = MenuAt(On("Work", "Pin3"));  // of a Space the window does not show
  views::View* const title = FindByName(Card("Home"), u"Show Space: Home");
  ASSERT_TRUE(title);
  const std::string space = MenuAt(title->GetBoundsInScreen().CenterPoint());
  EXPECT_NE(space.find("[Delete Space]"), std::string::npos) << space;
  EXPECT_NE(folder.find("Delete Folder"), std::string::npos) << folder;
  for (const std::string& menu : {tile, pin, today, folder, theirs}) {
    EXPECT_FALSE(menu.empty());
    EXPECT_EQ(menu.find("Delete Space"), std::string::npos) << menu;
  }
  // New Tab has no menu, and the Space's does not open behind it.
  const gfx::Rect new_tab = Row("Home", "", Kind::kNewTab);
  EXPECT_EQ(MenuAt({new_tab.x() + 70, new_tab.CenterPoint().y()}), "");
  EXPECT_TRUE(PageOpen());
  EXPECT_EQ(InFront(), front);
  ExpectWindowStayed();
  // What the sidebar opens for them.
  ClosePage();
  for (const auto& [name, card_menu] : {std::pair(u"Fav1", tile), std::pair(u"Pin1", pin), std::pair(u"Day1", today), std::pair(u"Reading", folder)}) {
    SCOPED_TRACE(Utf8(name));
    views::View* const row = InSidebar(name);
    ASSERT_TRUE(row);
    EXPECT_EQ(MenuAt(row->GetBoundsInScreen().CenterPoint()), card_menu);
  }
}

// "Close" in a pin's menu on a card closes its page; the pin stays.
IN_PROC_BROWSER_TEST_F(SpacesPageTest, ClosingAPinFromItsMenuKeepsThePin) {
  MakeSpaces();
  OpenPage();
  // Its page is loaded first: a click on the row shows it, and the Spaces page stays open (#216).
  Click(On("Home", "Pin1"));
  ASSERT_TRUE(Soon([&] { return InFront() == "Pin1"; }) && PageOpen()) << InFront();
  ASSERT_TRUE(content::WaitForLoadStop(model()->GetActiveWebContents()));
  ASSERT_TRUE(TabResidencyFacts(model()->GetActiveTab()).loaded);
  for (int i = 0; i < model()->count(); ++i)
    if (TitleOf(model()->GetTabAtIndex(i)) == "Start") model()->ActivateTabAt(i);
  OpenPage();
  before_ = window_bounds();
  Click(On("Home", "Pin1"), ui_controls::RIGHT);
  ASSERT_TRUE(Soon([] { return MenuOpen(); })) << "no menu on a pin";
  Pause(base::Milliseconds(300));
  views::MenuItemView* const close = MenuItem({u"Close", u"Close Item", u"Close Tab"});
  ASSERT_TRUE(close) << MenuItems();
  Picture("close-menu");
  const std::string menu = MenuItems() + " command " + base::NumberToString(close->GetCommand()) + " at " + close->GetBoundsInScreen().ToString();
  SCOPED_TRACE(menu);
  // On a low screen the menu is longer than what shows of it, with "Close" below: the arrow keys reach it there too.
  for (int i = 0; i < 40 && !close->IsSelected(); ++i) Press(ui::VKEY_UP);
  ASSERT_TRUE(close->IsSelected());
  Press(ui::VKEY_RETURN);
  EXPECT_TRUE(Soon([] { return !MenuOpen(); }));
  // (looked for each time: closing may put another tab in its place)
  const auto kept = [&]() -> tabs::TabInterface* {
    for (tabs::TabInterface* tab : *model())
      if (TitleOf(tab) == "Pin1" && tab->IsPinned()) return tab;
    return nullptr;
  };
  EXPECT_TRUE(Soon([&] { return kept() && !TabResidencyFacts(kept()).loaded; })) << "its page is still open";
  ASSERT_TRUE(kept()) << "the pin is gone";
  EXPECT_EQ(InFront(), "Start");
  Verify(kHome, kWork);
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, TheKeyboardOnATile) {
  MakeSpaces();
  OpenPage();
  Click(OnTile("Home", "Fav1"), ui_controls::RIGHT);
  ASSERT_TRUE(Soon([] { return MenuOpen(); }));
  const std::string menu = MenuItems();
  CloseMenu();
  TabToTile("Home");
  // (backwards, the last tile comes first)
  EXPECT_EQ(FocusedName(), "Open Favorite: Fav2");
  Press(ui::VKEY_LEFT);
  EXPECT_EQ(FocusedName(), "Open Favorite: Fav1");
  Press(ui::VKEY_RIGHT);
  EXPECT_EQ(FocusedName(), "Open Favorite: Fav2");
  Press(ui::VKEY_TAB, /*shift=*/true);
  EXPECT_EQ(FocusedName(), "Open Favorite: Fav1");
  Picture("tile-focus");
  Press(ui::VKEY_F10, /*shift=*/true);
  EXPECT_TRUE(Soon([] { return MenuOpen(); })) << "Shift+F10 opened no menu";
  Pause(base::Milliseconds(300));
  EXPECT_EQ(MenuItems(), menu);
  CloseMenu();
  Pause(base::Milliseconds(300));
  EXPECT_FALSE(MenuOpen()) << "a second menu came";
  EXPECT_EQ(FocusedName(), "Open Favorite: Fav1");
  Press(ui::VKEY_APPS);
  EXPECT_TRUE(Soon([] { return MenuOpen(); })) << "the Menu key opened no menu";
  Pause(base::Milliseconds(300));
  EXPECT_EQ(MenuItems(), menu);
  CloseMenu();
  Press(ui::VKEY_RETURN);
  EXPECT_TRUE(Soon([&] { return InFront() == "Fav1"; }) && PageOpen()) << "Return: " << InFront();
  OpenPage();
  TabToTile("Home");
  Press(ui::VKEY_SPACE);
  EXPECT_TRUE(Soon([&] { return InFront() == "Fav2"; }) && PageOpen()) << "Space: " << InFront();
}

// Tab reaches a card's rows on Windows as it does on a Mac with full keyboard access; Up and Down go along them.
IN_PROC_BROWSER_TEST_F(SpacesPageTest, TheKeyboardOnARow) {
  MakeSpaces();
  OpenPage();
  views::View* const options = FindByName(Card("Home"), u"Space options: Home");
  ASSERT_TRUE(options);
  browser_view().GetWidget()->GetFocusManager()->SetFocusedView(options);
  for (int i = 0; i < 12 && !views::AsViewClass<SidebarRowView>(Focused()); ++i) Press(ui::VKEY_TAB);
  ASSERT_TRUE(views::AsViewClass<SidebarRowView>(Focused())) << "Tab reached no row; it is on " << FocusedName();
  EXPECT_TRUE(FocusedName().find("Reading") != std::string::npos) << FocusedName();
  Press(ui::VKEY_DOWN);
  EXPECT_TRUE(FocusedName().find("Nest1") != std::string::npos) << FocusedName();
  Picture("row-focus");
  Press(ui::VKEY_F10, /*shift=*/true);
  EXPECT_TRUE(Soon([] { return MenuOpen(); })) << "Shift+F10 opened no menu";
  CloseMenu();
  Pause(base::Milliseconds(300));
  EXPECT_TRUE(FocusedName().find("Nest1") != std::string::npos) << FocusedName();
  Press(ui::VKEY_RETURN);
  EXPECT_TRUE(Soon([&] { return InFront() == "Nest1"; }) && PageOpen()) << "Return: " << InFront();
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, AClickOnAFolderShutsAndOpensItHereAndInTheSidebar) {
  MakeSpaces();
  OpenPage();
  before_ = window_bounds();
  Click(On("Home", "Reading"));
  Verify("F: Fav1 Fav2 | P: Reading-( Nest1 Nest2 ) Pin1 Pin2 | T: Start Day1 Day2", kWork);
  for (const auto& shown : List("Home")->ShownRows()) EXPECT_NE(List("Home")->rows()[shown.index].title, u"Nest1");
  ClosePage();
  EXPECT_TRUE(Soon([&] {
    views::test::RunScheduledLayout(&browser_view());
    return FindByName(browser_view().tab_strip_view(), u"Expand folder: Reading") != nullptr;
  }));
  OpenPage();
  Click(On("Home", "Reading"));
  Verify(kHome, kWork);
  Row("Home", "Nest1");
  ClosePage();
  EXPECT_TRUE(Soon([&] {
    views::test::RunScheduledLayout(&browser_view());
    return FindByName(browser_view().tab_strip_view(), u"Collapse folder: Reading") != nullptr;
  })) << "still to expand: " << (FindByName(browser_view().tab_strip_view(), u"Expand folder: Reading") != nullptr);
}

IN_PROC_BROWSER_TEST_F(SpacesPageTest, NarrowAndWideInLightAndDark) {
  MakeSpaces();
  for (int width : {700, 1270}) {
    for (Theme theme : {Theme::kPrism, Theme::kLumen}) {
      const std::string look = base::StringPrintf("%d-%s", width, theme == Theme::kLumen ? "light" : "dark");
      SCOPED_TRACE(look);
      auto* prefs = browser()->GetProfile()->GetPrefs();
      ASSERT_TRUE(WriteThemeSettings(prefs, ReadThemeSettings(prefs, ThemeRef(theme))));
      SetWindow({4, 4, width, 660});
      OpenPage();
      Picture(look);
      ExpectNothingOverlaps();
      before_ = window_bounds();
      // The foot's buttons.
      for (std::u16string_view start : {u"Space options: ", u"Profile: "}) {
        views::View* const button = InCard("Home", start, /*lowest=*/true);
        ASSERT_TRUE(button) << Utf8(start);
        Click(button->GetBoundsInScreen().CenterPoint());
        EXPECT_TRUE(Soon([] { return MenuOpen(); })) << Utf8(start);
        CloseMenu();
      }
      views::View* const brush = InCard("Home", u"Edit Theme: ");
      ASSERT_TRUE(brush);
      const size_t widgets = VisibleWidgets();
      Click(brush->GetBoundsInScreen().CenterPoint());
      EXPECT_TRUE(Soon([&] { return VisibleWidgets() > widgets; })) << "no theme editor";
      Picture(look + "-theme");
      Press(ui::VKEY_ESCAPE);
      EXPECT_TRUE(Soon([&] { return VisibleWidgets() == widgets; })) << "Escape left the theme editor open";
      // The handle, by the mouse: the card goes past the next one. By the arrow keys: back.
      views::View* handle = InCard("Home", u"Move ");
      ASSERT_TRUE(handle);
      EXPECT_EQ(Order(), " Home Work");
      const gfx::Point grip = handle->GetBoundsInScreen().CenterPoint();
      // As far as the next card is from this one: the pointer ends on it where it began on this one, at either width.
      const int pitch = Card("Work")->GetBoundsInScreen().x() - Card("Home")->GetBoundsInScreen().x();
      views::ScrollView* const board = ScrollOf(Card("Home")->parent());
      ASSERT_TRUE(board);
      const int edge = VisibleOnScreen(board).right() - 8;
      before_ = window_bounds();
      DragTo(grip, {std::min(grip.x() + pitch, edge), grip.y()});
      // Narrow, the next card is off the board: held at its edge, the board scrolls on and the card goes with it.
      if (grip.x() + pitch > edge) Pause(base::Seconds(1));
      LetGo();
      EXPECT_TRUE(Soon([&] { return Order() == " Work Home"; })) << Order();
      ExpectWindowStayed();
      Pause(base::Milliseconds(400));
      handle = InCard("Home", u"Move ");
      ASSERT_TRUE(handle);
      browser_view().GetWidget()->GetFocusManager()->SetFocusedView(handle);  // (as Tab would)
      Press(ui::VKEY_LEFT);
      EXPECT_TRUE(Soon([&] { return Order() == " Home Work"; })) << Order();
      ExpectWindowStayed();
      ClosePage();
    }
  }
}

// A pin and a Favorite go to the card of another Profile's Space; a page with typed text asks first.
IN_PROC_BROWSER_TEST_F(SpacesPageTest, PagesGoToTheCardOfAnotherProfile) {
  MakeSpaces();
  ProfileManager* const manager = g_browser_process->profile_manager();
  base::FilePath folder;
  {
    base::ScopedAllowBlockingForTesting allow;  // (it looks which folder is free)
    folder = manager->GenerateNextProfileDirectoryPath();
  }
  Profile& profile = profiles::testing::CreateProfileSync(manager, folder);
  BrowserWindowInterface* const other = CreateBrowser(&profile);
  windows_ = 2;
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(other));
  ASSERT_TRUE(ui_test_utils::BringBrowserWindowToFront(browser()));
  ASSERT_TRUE(Soon([&] { return !ActiveSpace(other).empty(); }));
  {
    base::DictValue registry = profile.GetPrefs()->GetDict(kWorkspaceRegistryPref).Clone();
    ASSERT_TRUE(RenameSpace(registry, ActiveSpace(other), u"Other"));
    profile.GetPrefs()->SetDict(kWorkspaceRegistryPref, std::move(registry));
  }
  AddUnloadedSpaceTabs(other, {Pin("Their1")}, ActiveSpace(other));
  // A page with something typed into it, kept as a pin.
  chrome::AddTabAt(browser(), Url("Form"), -1, /*foreground=*/true);
  content::WebContents* const form = model()->GetActiveWebContents();
  ASSERT_TRUE(content::WaitForLoadStop(form));
  form->Focus();
  ASSERT_TRUE(content::ExecJs(form, "t.focus()"));
  // (a page takes no keys before it has the focus and is painted)
  for (int i = 0; i < 100 && !content::EvalJs(form, "document.hasFocus()").ExtractBool(); ++i) Pause(base::Milliseconds(50));
  ASSERT_TRUE(content::ExecJs(form, "new Promise(done => requestAnimationFrame(() => requestAnimationFrame(done)))"));
  for (ui::KeyboardCode key : {ui::VKEY_H, ui::VKEY_I}) Press(key);
  ASSERT_EQ(content::EvalJs(form, "t.value").ExtractString(), "hi");
  model()->SetTabPinned(model()->GetIndexOfWebContents(form), true);
  for (int i = 0; i < model()->count(); ++i)
    if (TitleOf(model()->GetTabAtIndex(i)) == "Start") model()->ActivateTabAt(i);
  OpenPage();
  ASSERT_TRUE(Card("Other")) << Order();
  const auto others = [&] {
    const std::string card = Describe("Other");
    return card.substr(0, card.find(" | T:"));
  };
  EXPECT_EQ(others(), "F: | P: Their1");
  Drag(On("Home", "Pin1"), Before("Other", "Their1"));
  EXPECT_TRUE(Soon([&] { return others() == "F: | P: Pin1 Their1"; })) << Describe("Other");
  EXPECT_TRUE(Soon([&] { return Describe("Home").starts_with("F: Fav1 Fav2 | P: Reading( Nest1 Nest2 ) Pin2 Form |"); })) << Describe("Home");
  ExpectWindowStayed();
  for (const auto& [page, count] : Pages()) EXPECT_EQ(count, 1) << page;
  Drag(OnTile("Home", "Fav1"), Grid("Other"));
  EXPECT_TRUE(Soon([&] { return others() == "F: Fav1 | P: Pin1 Their1"; })) << Describe("Other");
  EXPECT_TRUE(Soon([&] { return Describe("Home").starts_with("F: Fav2 |"); })) << Describe("Home");
  ExpectWindowStayed();
  for (const auto& [page, count] : Pages()) EXPECT_EQ(count, 1) << page;
  // A menu on the tile of the other Profile's card: it is that window's tab.
  Click(OnTile("Other", "Fav1"), ui_controls::RIGHT);
  EXPECT_TRUE(Soon([] { return MenuOpen(); })) << "no menu on another Profile's tile";
  Picture("menu-other-profile");
  CloseMenu();
  Click(OnTile("Home", "Fav2"), ui_controls::RIGHT);
  EXPECT_TRUE(Soon([] { return MenuOpen(); })) << "no menu on a tile after that";
  CloseMenu();
  // Typed text: asked first.
  for (const bool move : {false, true}) {
    SCOPED_TRACE(move ? "Move" : "Cancel");
    Drag(On("Home", "Form"), Before("Other", "Their1"));
    ASSERT_TRUE(Soon([&] { return FindAnywhere(u"Move") && FindAnywhere(u"Cancel"); })) << "nothing was asked: " << Describe("Other");
    EXPECT_EQ(others(), "F: Fav1 | P: Pin1 Their1");
    Picture("asked");
    Click(FindAnywhere(move ? u"Move" : u"Cancel")->GetBoundsInScreen().CenterPoint());
    ASSERT_TRUE(Soon([] { return !FindAnywhere(u"Cancel"); }));
    Pause(base::Milliseconds(500));
    if (move) {
      EXPECT_TRUE(Soon([&] { return others() == "F: Fav1 | P: Form Pin1 Their1" || others() == "F: Fav1 | P: Pin1 Form Their1"; })) << Describe("Other");
      EXPECT_EQ(Describe("Home").find(" Form "), std::string::npos) << Describe("Home");
    } else {
      EXPECT_EQ(others(), "F: Fav1 | P: Pin1 Their1");
      EXPECT_NE(Describe("Home").find(" Form "), std::string::npos) << Describe("Home");
    }
    for (const auto& [page, count] : Pages()) EXPECT_EQ(count, 1) << page;
    EXPECT_EQ(window_bounds(), before_);
  }
}

}  // namespace
}  // namespace crescent
