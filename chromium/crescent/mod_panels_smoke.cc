// Copyright 2026 Crescent Authors. MIT License.
// The rules of mods' side panels and pages (mod_panels_policy.h): which commands there are for the mods that run, what a press does, what goes when a mod goes, the room and
// the places of a panel in each arrangement of the window, and what layout.toml opens at start.
#include <algorithm>
#include <string>
#include <vector>

#include "base/check.h"
#include "crescent/mod_panels_policy.h"

namespace {

using crescent::ArrangeModPanel;
using crescent::DecideModPanelPress;
using crescent::PageMod;
using crescent::PanelAct;
using crescent::PanelArrangement;
using crescent::PanelCommand;
using crescent::PanelMod;
using crescent::PanelPress;
namespace config = crescent::config;

std::vector<PanelMod> Two() { return {{"alex.notes", "nnnn", "Notes"}, {"alex.timer", "tttt", "Pomodoro"}}; }

std::vector<PageMod> Pages() { return {{"alex.notes", "All notes", "chrome-extension://nnnn/all.html"}, {"alex.stats", "Focus stats", "chrome-extension://ssss/stats.html"}}; }

std::string Listed(const std::vector<PanelCommand>& commands) {
  std::string out;
  for (const PanelCommand& command : commands) out += command.id + "=" + command.title + ";";
  return out;
}

void Commands() {
  CHECK(Listed(crescent::ModPanelCommands(Two(), false)) ==
        "mods.panel.alex.notes=Notes panel;mods.panel.alex.timer=Pomodoro panel;mods.panel.close=Close mod panel;mods.panel.toggle_last=Toggle last mod panel;");
  // A mod that is turned off, changes or is removed stops running, and its commands go with it.
  CHECK(Listed(crescent::ModPanelCommands({Two()[0]}, false)) ==
        "mods.panel.alex.notes=Notes panel;mods.panel.close=Close mod panel;mods.panel.toggle_last=Toggle last mod panel;");
  CHECK(crescent::ModPanelCommands({}, false).empty());
  CHECK(crescent::ModPanelCommands(Two(), true).empty());  // a Private window
}

// The commands of the mods' own pages: by the page's title, for the mods that are on, and nothing in a Private window.
void PageCommands() {
  CHECK(Listed(crescent::ModPageCommands(Pages(), false)) == "mods.page.alex.notes=All notes;mods.page.alex.stats=Focus stats;");
  CHECK(crescent::ModPageCommands({}, false).empty());
  CHECK(crescent::ModPageCommands(Pages(), true).empty());
  CHECK(crescent::ModPageToOpen("mods.page.alex.stats", Pages(), false) == "chrome-extension://ssss/stats.html");
  CHECK(crescent::ModPageToOpen("mods.page.alex.gone", Pages(), false).empty());
  CHECK(crescent::ModPageToOpen("mods.panel.alex.stats", Pages(), false).empty());
  CHECK(crescent::ModPageToOpen("mods.page.alex.stats", Pages(), true).empty());
  // The tab that has the page, wherever in it the person is; not another page of the mod, and not a longer name.
  const std::string page = "chrome-extension://ssss/stats.html";
  CHECK(crescent::ShowsModPage(page, page));
  CHECK(crescent::ShowsModPage(page + "?week=3", page) && crescent::ShowsModPage(page + "#week", page));
  CHECK(!crescent::ShowsModPage("chrome-extension://ssss/stats.html5", page));
  CHECK(!crescent::ShowsModPage("chrome-extension://ssss/panel.html", page));
  CHECK(!crescent::ShowsModPage("chrome-extension://nnnn/stats.html", page));
  CHECK(!crescent::ShowsModPage("", "") && !crescent::ShowsModPage("about:blank", ""));
}

bool Is(const PanelPress& press, PanelAct act, const std::string& extension, const std::string& mod) {
  return press.act == act && press.extension_id == extension && press.mod_id == mod;
}

PanelPress Press(const std::string& command, const std::vector<PanelMod>& mods, const std::string& showing = "", const std::string& last = "", bool room = true,
                 bool closing = false) {
  return DecideModPanelPress(command, mods, false, showing, last, room, closing);
}

void Presses() {
  const auto mods = Two();
  CHECK(Is(Press("mods.panel.alex.timer", mods), PanelAct::kToggle, "tttt", "alex.timer"));
  CHECK(Is(Press("mods.panel.alex.timer", mods, "nnnn"), PanelAct::kToggle, "tttt", "alex.timer"));  // switching
  CHECK(Is(Press("mods.panel.alex.timer", mods, "tttt"), PanelAct::kClose, "tttt", "alex.timer"));
  CHECK(Is(Press("mods.panel.alex.gone", mods), PanelAct::kNotOn, "", "alex.gone"));
  CHECK(Is(DecideModPanelPress("mods.panel.alex.timer", mods, true, "", "", true, false), PanelAct::kNothing, "", ""));
  CHECK(Is(Press("tab.new", mods), PanelAct::kNothing, "", ""));
  // While the side panel is on its way out nothing is done, so a second press never brings it back.
  for (const char* command : {"mods.panel.alex.timer", "mods.panel.alex.notes", "mods.panel.close", "mods.panel.toggle_last"}) {
    CHECK(Is(Press(command, mods, "tttt", "alex.timer", true, true), PanelAct::kNothing, "", ""));
  }
  // No room: nothing opens. What closes a panel, or takes the place of one, needs none.
  CHECK(Is(Press("mods.panel.alex.timer", mods, "", "", false), PanelAct::kNoRoom, "", "alex.timer"));
  CHECK(Is(Press("mods.panel.toggle_last", mods, "", "", false), PanelAct::kNoRoom, "", "alex.notes"));
  CHECK(Is(Press("mods.panel.alex.timer", mods, "tttt", "", false), PanelAct::kClose, "tttt", "alex.timer"));
  CHECK(Is(Press("mods.panel.alex.timer", mods, "other", "", false), PanelAct::kToggle, "tttt", "alex.timer"));
  // Close shuts a mod's panel only: not an extension's own, and not nothing.
  CHECK(Is(Press("mods.panel.close", mods, "tttt"), PanelAct::kClose, "tttt", ""));
  CHECK(Is(Press("mods.panel.close", mods, "other"), PanelAct::kNothing, "", ""));
  CHECK(Is(Press("mods.panel.close", mods), PanelAct::kNothing, "", ""));
  // toggle_last: the one used last in the window, else the first; a last one that is gone is not it.
  CHECK(Is(Press("mods.panel.toggle_last", mods, "", "alex.timer"), PanelAct::kToggle, "tttt", "alex.timer"));
  CHECK(Is(Press("mods.panel.toggle_last", mods, "tttt", "alex.timer"), PanelAct::kClose, "tttt", "alex.timer"));
  CHECK(Is(Press("mods.panel.toggle_last", mods), PanelAct::kToggle, "nnnn", "alex.notes"));
  CHECK(Is(Press("mods.panel.toggle_last", mods, "", "alex.gone"), PanelAct::kToggle, "nnnn", "alex.notes"));
  CHECK(Is(Press("mods.panel.toggle_last", {}, "", "alex.timer"), PanelAct::kNotOn, "", ""));
}

// A key is bound only where the mod it names is on.
void Keys() {
  CHECK(!crescent::ModPanelKeyAbsent("mods.panel.alex.timer", Two(), Pages(), false));
  CHECK(!crescent::ModPanelKeyAbsent("mods.panel.close", Two(), Pages(), false));
  CHECK(crescent::ModPanelKeyAbsent("mods.panel.alex.gone", Two(), Pages(), false));
  CHECK(crescent::ModPanelKeyAbsent("mods.panel.alex.timer", {}, Pages(), false));
  CHECK(crescent::ModPanelKeyAbsent("mods.panel.toggle_last", {}, Pages(), false));
  CHECK(crescent::ModPanelKeyAbsent("mods.panel.alex.timer", Two(), Pages(), true));  // a Private window
  CHECK(!crescent::ModPanelKeyAbsent("user.board", {}, Pages(), false));              // not a mod's panel: not this rule's
  // A page's key goes by the pages alone.
  CHECK(!crescent::ModPanelKeyAbsent("mods.page.alex.stats", {}, Pages(), false));
  CHECK(crescent::ModPanelKeyAbsent("mods.page.alex.stats", Two(), {}, false));
  CHECK(crescent::ModPanelKeyAbsent("mods.page.alex.timer", Two(), Pages(), false));  // on with a panel only
  CHECK(crescent::ModPanelKeyAbsent("mods.page.alex.stats", Two(), Pages(), true));   // a Private window
  CHECK(crescent::ModPanelWidthName("alex.timer") == "crescent.mod.alex.timer");
}

bool Placed(const PanelArrangement& a, int sidebar_x, int panel_x, int panel_width, int page_x, int page_width) {
  return a.fits && a.sidebar_x == sidebar_x && a.panel_x == panel_x && a.panel_width == panel_width && a.page_x == page_x && a.page_width == page_width;
}

void Buttons();

void Arrangements() {
  // 1440 wide, a 240 sidebar, a panel of Chromium's least width (360, and 9 of border each side), 8 between it and the page.
  CHECK(Placed(ArrangeModPanel(1440, 240, false, true, 360), 0, 1062, 378, 240, 814));    // sidebar left, panel right
  CHECK(Placed(ArrangeModPanel(1440, 240, false, false, 360), 0, 240, 378, 626, 814));    // sidebar left, panel left
  CHECK(Placed(ArrangeModPanel(1440, 240, true, true, 360), 1200, 822, 378, 0, 814));     // sidebar right, panel between it and the page
  CHECK(Placed(ArrangeModPanel(1440, 240, true, false, 360), 1200, 0, 378, 386, 814));    // sidebar right, panel left
  CHECK(Placed(ArrangeModPanel(1440, 0, false, true, 360), 0, 1062, 378, 0, 1054));       // sidebar hidden, or full screen without it
  CHECK(Placed(ArrangeModPanel(1440, 48, false, false, 360), 0, 48, 378, 434, 1006));     // sidebar collapsed
  CHECK(Placed(ArrangeModPanel(1440, 240, false, true, 600), 0, 822, 618, 240, 574));     // layout.toml's width
  CHECK(Placed(ArrangeModPanel(1440, 240, false, true, 1200), 0, 480, 960, 240, 232));    // at most two thirds of the window
  CHECK(Placed(ArrangeModPanel(1000, 240, false, true, 1200), 0, 448, 552, 240, 200));    // and never less than 200 of page
  // A window too narrow: the panel is not there, and the page keeps the room.
  const PanelArrangement narrow = ArrangeModPanel(825, 240, false, true, 360);
  CHECK(!narrow.fits && narrow.panel_width == 0 && narrow.page_x == 240 && narrow.page_width == 585);
  CHECK(ArrangeModPanel(826, 240, false, true, 360).fits);
  CHECK(!crescent::HasRoomForModPanel(585) && crescent::HasRoomForModPanel(586));
  // The parts never overlap and fill the window, but for the space beside the panel.
  for (int window = 826; window <= 2400; window += 41) {
    for (const bool sidebar_right : {false, true}) {
      for (const bool panel_right : {false, true}) {
        const PanelArrangement a = ArrangeModPanel(window, 240, sidebar_right, panel_right, 420);
        CHECK(a.fits && a.page_width >= 200);
        CHECK(a.panel_width + a.page_width + 8 + 240 == window);
        CHECK(a.panel_x >= (sidebar_right ? 0 : 240) && a.panel_x + a.panel_width <= (sidebar_right ? window - 240 : window));
        CHECK(a.page_x + a.page_width <= a.panel_x || a.panel_x + a.panel_width <= a.page_x);
      }
    }
  }
  Buttons();
}

// Every arrangement of the window, with the buttons on the left (macOS) or the right (Linux, Windows). The sidebar takes of them what it is wide, on its own side.
void Buttons() {
  struct Case {
    const char* name;
    int sidebar;  // the width it takes: 0 hidden, floating (it floats over the page) or full screen without it
    bool sidebar_right;
    bool full_screen;  // no buttons
  };
  const Case cases[] = {{"left", 240, false, false},    {"right", 240, true, false},  {"hidden", 0, false, false},
                        {"collapsed", 48, false, false}, {"floating", 0, false, false}, {"full screen", 240, false, true}};
  constexpr float kWidth = 70;
  constexpr int kHeight = 30;
  for (const Case& c : cases) {
    for (const bool buttons_right : {false, true}) {
      for (const bool panel_right : {false, true}) {
        const float whole = c.full_screen ? 0 : kWidth;
        const bool sidebar_on_their_side = c.sidebar_right == buttons_right;
        const float left_over = std::max(0.0f, whole - (sidebar_on_their_side ? c.sidebar : 0));
        const crescent::WindowButtons leading = {buttons_right ? 0 : left_over, kHeight};
        const crescent::WindowButtons trailing = {buttons_right ? left_over : 0, kHeight};
        // Below them exactly when they are on the panel's side and the sidebar beside them is not as wide as they are.
        const bool below = !c.full_screen && panel_right == buttons_right && (!sidebar_on_their_side || c.sidebar < kWidth);
        CHECK(crescent::ModPanelTopFor(0, !panel_right, 0, leading, trailing) == (below ? kHeight : 0));
        CHECK(crescent::ModPanelTopFor(40, !panel_right, 0, leading, trailing) == 40);
        const PanelArrangement a = ArrangeModPanel(1440, c.sidebar, c.sidebar_right, panel_right, 360);
        CHECK(a.fits && a.panel_width + a.page_width + 8 + c.sidebar == 1440);
        CHECK(a.page_x + a.page_width <= a.panel_x || a.panel_x + a.panel_width <= a.page_x);
        CHECK(a.page_width / 2 >= 200);  // the two pages of a split share what the panel leaves
      }
    }
  }
}

config::PanelEntry Entry(const std::string& mod, bool open) {
  config::PanelEntry entry;
  entry.mod = mod;
  entry.open_at_start = open;
  return entry;
}

void AtStart() {
  const std::vector<config::PanelEntry> panels = {Entry("alex.notes", false), Entry("alex.gone", true), Entry("alex.timer", true)};
  const std::vector<std::string> on = {"alex.notes", "alex.timer"};
  CHECK(crescent::ChooseModPanelAtStart(panels, on) == "alex.timer");  // the first that asks and was on
  CHECK(crescent::ChooseModPanelAtStart(panels, {"alex.notes"}).empty());
  CHECK(crescent::ChooseModPanelAtStart({}, on).empty());

  using crescent::NextModPanelAtStart;
  using crescent::PanelAtStart;
  {
    // The chosen mod's own registration, or a change of the mods; never another extension's.
    PanelAtStart state;
    CHECK(!NextModPanelAtStart(state, &panels, on, Two(), "nnnn", 1, {7, 8}));
    CHECK(NextModPanelAtStart(state, &panels, on, Two(), "tttt", 1, {7, 8}));
    CHECK(NextModPanelAtStart(state, &panels, on, Two(), "", 1, {7, 8, 9}));
    CHECK((state.windows == std::vector<int>{7, 8}));  // a later window is not one of the start's
    // The choice was read once: an edit of layout.toml does not change it.
    const std::vector<config::PanelEntry> edited = {Entry("alex.notes", true)};
    CHECK(!NextModPanelAtStart(state, &edited, on, Two(), "nnnn", 2, {7}));
    CHECK(*state.mod == "alex.timer");
    state.over = true;  // opened
    CHECK(!NextModPanelAtStart(state, &panels, on, Two(), "tttt", 2, {7}));
  }
  {
    // Nothing chosen at start stays nothing, whatever the file says later.
    PanelAtStart state;
    const std::vector<config::PanelEntry> none = {Entry("alex.timer", false)};
    CHECK(!NextModPanelAtStart(state, &none, on, Two(), "tttt", 1, {7}));
    CHECK(state.over && !NextModPanelAtStart(state, &panels, on, Two(), "tttt", 2, {7}));
  }
  {
    // layout.toml not read yet, and the mod not running yet: not over, but not for long.
    PanelAtStart state;
    CHECK(!NextModPanelAtStart(state, nullptr, on, Two(), "tttt", 1, {7}));
    CHECK(!NextModPanelAtStart(state, &panels, on, {}, "tttt", 2, {7}));
    CHECK(!state.over);
    CHECK(NextModPanelAtStart(state, &panels, on, Two(), "tttt", crescent::kModPanelAtStartSeconds, {7}));
    CHECK(!NextModPanelAtStart(state, &panels, on, Two(), "tttt", crescent::kModPanelAtStartSeconds + 1, {7}));
    CHECK(state.over);
  }
  {
    // A first look long after the start opens nothing; one before there is a window waits.
    PanelAtStart late;
    CHECK(!NextModPanelAtStart(late, &panels, on, Two(), "tttt", 3600, {7}));
    PanelAtStart early;
    CHECK(!NextModPanelAtStart(early, &panels, on, Two(), "", 0, {}));
    CHECK(NextModPanelAtStart(early, &panels, on, Two(), "tttt", 1, {7}));
  }
}

}  // namespace

int main() {
  Commands();
  PageCommands();
  Presses();
  Keys();
  Arrangements();
  AtStart();
  return 0;
}
