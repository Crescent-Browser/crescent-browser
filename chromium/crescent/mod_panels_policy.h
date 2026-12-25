// Copyright 2026 Crescent Authors. MIT License.
// The rules of mods' side panels and of the commands of their pages (v0.2 step 7, PR 17; docs/plans/v0.2/themes-boosts-mods.md, B1 and B3): which commands there are, what a press of one does, where a
// panel sits and whether the window has room for it. mod_panels.cc gives the facts and does what they say.
//
// Pure: standard library and the core's headers only.
#ifndef CRESCENT_MOD_PANELS_POLICY_H_
#define CRESCENT_MOD_PANELS_POLICY_H_

#include <native/core/config/layout_map.h>
#include <native/core/config/mod_panel_ids.h>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent {

// A mod that is on and running, and has a panel. A mod that is off, changed, held, removed or not loaded is not one.
struct PanelMod {
  std::string mod_id;
  std::string extension_id;
  std::string title;  // crescent.entries.panel.title
};

struct PanelCommand {
  std::string id;
  std::string title;
};

// What the command bar, a key and a menu may offer. None in a Private window, and none with no panel on.
inline std::vector<PanelCommand> ModPanelCommands(const std::vector<PanelMod>& mods, bool private_window) {
  std::vector<PanelCommand> commands;
  if (private_window || mods.empty()) return commands;
  for (const PanelMod& mod : mods) commands.push_back({config::ModPanelCommandId(mod.mod_id), mod.title + " panel"});
  commands.push_back({std::string(config::kModPanelCloseId), "Close mod panel"});
  commands.push_back({std::string(config::kModPanelToggleLastId), "Toggle last mod panel"});
  return commands;
}

// A mod that is on and running, and has a page of its own: the first of crescent.entries.page.
struct PageMod {
  std::string mod_id;
  std::string title;
  std::string address;  // the page's own address, in the mod's extension
};

// The same for the mods' pages: one command each, by the page's title.
inline std::vector<PanelCommand> ModPageCommands(const std::vector<PageMod>& mods, bool private_window) {
  std::vector<PanelCommand> commands;
  if (private_window) return commands;
  for (const PageMod& mod : mods) commands.push_back({config::ModPageCommandId(mod.mod_id), mod.title});
  return commands;
}

// The page `command` opens; empty in a Private window, and where the mod is not on with a page.
inline std::string ModPageToOpen(std::string_view command, const std::vector<PageMod>& mods, bool private_window) {
  const auto mod = std::ranges::find(mods, config::ModOfPageCommandId(command), &PageMod::mod_id);
  return private_window || mod == mods.end() ? std::string() : mod->address;
}

// Whether a tab at `address` shows `page`: what follows a "?" or a "#" is the page's own business.
inline bool ShowsModPage(std::string_view address, std::string_view page) { return !page.empty() && address.substr(0, address.find_first_of("?#")) == page; }

enum class PanelAct {
  kNothing,
  kToggle,     // open the extension's panel, in place of any other that shows
  kClose,      // the panel showing is the extension's: close it
  kNoRoom,     // the window is too narrow to open it: say so
  kNotOn,      // the mod has no panel that is on: say so
};

struct PanelPress {
  PanelAct act = PanelAct::kNothing;
  std::string extension_id;  // for kToggle and kClose
  std::string mod_id;        // for kToggle, kClose and kNotOn (empty for the close command, and for toggle_last with no panel on)
};

// `showing` is the extension whose side panel shows in the window (empty: none, or one that is Chromium's own). `last` is the mod whose panel showed there last.
// `room` is whether the window can take a panel that is not showing one now (HasRoomForModPanel). `closing`: the side panel is on its way out, and nothing is done:
// Chromium takes a second press then for a wish to have it back.
inline PanelPress DecideModPanelPress(std::string_view command, const std::vector<PanelMod>& mods, bool private_window, std::string_view showing,
                                      std::string_view last, bool room, bool closing) {
  PanelPress press;
  if (private_window || closing || !config::IsModPanelCommandId(command)) return press;
  const auto by_mod = [&](std::string_view id) { return std::ranges::find(mods, id, &PanelMod::mod_id); };
  const bool mod_showing = !showing.empty() && std::ranges::find(mods, showing, &PanelMod::extension_id) != mods.end();
  if (command == config::kModPanelCloseId) {
    // Only a mod's panel: an extension's own stays.
    if (mod_showing) press = {PanelAct::kClose, std::string(showing), std::string()};
    return press;
  }
  auto mod = mods.end();
  if (command == config::kModPanelToggleLastId) {
    mod = by_mod(last);
    if (mod == mods.end()) mod = mods.begin();
    if (mod == mods.end()) return {PanelAct::kNotOn, std::string(), std::string()};
  } else {
    const std::string_view id = config::ModOfPanelCommandId(command);
    mod = by_mod(id);
    if (mod == mods.end()) return {PanelAct::kNotOn, std::string(), std::string(id)};
  }
  if (mod->extension_id == showing) return {PanelAct::kClose, mod->extension_id, mod->mod_id};
  // Taking the place of a panel that shows needs no more room.
  if (!room && showing.empty()) return {PanelAct::kNoRoom, std::string(), mod->mod_id};
  return {PanelAct::kToggle, mod->extension_id, mod->mod_id};
}

// Whether a key that keybindings.toml gives `target` is not bound here, and goes to the page: the command of a mod's panel or page in a window that has no such command.
inline bool ModPanelKeyAbsent(std::string_view target, const std::vector<PanelMod>& mods, const std::vector<PageMod>& pages, bool private_window) {
  if (config::IsModPageCommandId(target)) return ModPageToOpen(target, pages, private_window).empty();
  if (!config::IsModPanelCommandId(target)) return false;
  return std::ranges::none_of(ModPanelCommands(mods, private_window), [&](const PanelCommand& command) { return command.id == target; });
}

// The name a mod's panel has in Chromium's dictionary of side panel widths, apart from the one every extension's panel shares.
inline std::string ModPanelWidthName(std::string_view mod_id) { return "crescent.mod." + std::string(mod_id); }

// ---- The room a panel takes ----

// Chromium's numbers for its side panel (side_panel.cc, browser_view_tabbed_layout_impl.cc): the least width of the page inside it, the border on each side of that, the
// space between the panel and the page, and the least the page keeps.
inline constexpr int kModPanelMinContent = 360;
inline constexpr int kModPanelBorder = 9;
inline constexpr int kModPanelInset = 8;
inline constexpr int kModPanelMinPage = 200;

// `page_width` is what the page has now, with no panel showing.
inline bool HasRoomForModPanel(int page_width) { return page_width - (kModPanelMinContent + 2 * kModPanelBorder) - kModPanelInset >= kModPanelMinPage; }

// Where the three parts of a window's row go, as the layout does it: the sidebar at its edge (0 wide when hidden), the panel on its side of the page, and the page.
struct PanelArrangement {
  int sidebar_x = 0;
  int panel_x = 0;
  int panel_width = 0;  // the whole panel, border included; 0 when there is no room
  int page_x = 0;
  int page_width = 0;
  bool fits = false;
};

// `wanted` is the panel's page width (layout.toml's width, or Chromium's least). The panel takes at most two thirds of the window, and never leaves the page under its least.
inline PanelArrangement ArrangeModPanel(int window_width, int sidebar_width, bool sidebar_right, bool panel_right, int wanted) {
  PanelArrangement out;
  const int room = window_width - sidebar_width;
  out.fits = HasRoomForModPanel(room);
  if (out.fits) {
    const int least = kModPanelMinContent + 2 * kModPanelBorder;
    const int most = std::min(window_width * 2 / 3, room - kModPanelInset - kModPanelMinPage);
    out.panel_width = std::max(least, std::min(wanted + 2 * kModPanelBorder, most));
  }
  const int left = sidebar_right ? 0 : sidebar_width;
  const int inset = out.fits ? kModPanelInset : 0;
  out.sidebar_x = sidebar_right ? window_width - sidebar_width : 0;
  out.page_width = room - out.panel_width - inset;
  out.panel_x = panel_right ? left + room - out.panel_width : left;
  out.page_x = panel_right ? left : left + out.panel_width + inset;
  return out;
}

// What the window's own buttons still take of one side of the area the panel is laid out in (0 wide: nothing, as beside a wide sidebar and in full screen).
struct WindowButtons {
  float width = 0;
  int height = 0;
};

// The top of a mod's panel: below the window's buttons when they are on its side (macOS: left; Linux and Windows: right) and would be over its header.
// `panel_leading` is that the panel is on the leading side of the layout.
inline int ModPanelTopFor(int top, bool panel_leading, int area_top, const WindowButtons& leading, const WindowButtons& trailing) {
  const WindowButtons& own = panel_leading ? leading : trailing;
  return own.width > 0 ? std::max(top, area_top + own.height) : top;
}

// ---- Open at start ----

// How long after the browser's first look at mods/ a panel may still be opened at start.
inline constexpr int kModPanelAtStartSeconds = 20;

// What is left of "open at start" in one Profile.
struct PanelAtStart {
  std::optional<std::string> mod;  // the choice, read once; empty: none
  std::vector<int> windows;        // the start's windows, by session id
  bool over = false;
};

// The first table of layout.toml with open_at_start whose mod was on at start; empty: none.
inline std::string ChooseModPanelAtStart(const std::vector<config::PanelEntry>& panels, const std::vector<std::string>& on_at_start) {
  for (const config::PanelEntry& panel : panels)
    if (panel.open_at_start && std::ranges::find(on_at_start, panel.mod) != on_at_start.end()) return panel.mod;
  return std::string();
}

// Whether this attempt may open the chosen panel, in one of state.windows; the caller sets state.over once it has one. `panels` is null while layout.toml is not read.
// `registered` is the extension whose panel a window was just given, or empty when it is the mods that changed. Only the chosen mod's own counts.
inline bool NextModPanelAtStart(PanelAtStart& state, const std::vector<config::PanelEntry>* panels, const std::vector<std::string>& on_at_start,
                                const std::vector<PanelMod>& running, std::string_view registered, int seconds, const std::vector<int>& open_windows) {
  if (seconds > kModPanelAtStartSeconds) state.over = true;
  if (state.over) return false;
  if (state.windows.empty()) state.windows = open_windows;
  if (!state.mod) {
    if (!panels) return false;
    state.mod = ChooseModPanelAtStart(*panels, on_at_start);
    if (state.mod->empty()) state.over = true;
  }
  const auto mod = std::ranges::find(running, *state.mod, &PanelMod::mod_id);
  if (state.over || mod == running.end() || (!registered.empty() && registered != mod->extension_id)) return false;
  return !state.windows.empty();
}

}  // namespace crescent

#endif  // CRESCENT_MOD_PANELS_POLICY_H_
