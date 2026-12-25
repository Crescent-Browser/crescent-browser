// Copyright 2026 Crescent Authors. MIT License.
// The command ids of mods' side panels and pages (v0.2 step 7, PR 17; docs/plans/v0.2/themes-boosts-mods.md, B1 and B3). They are not in the command registry: they come and go with the
// mods a person turns on. keybindings.toml, menus.toml and a widget's on_click name them.
//
//   mods.panel.<user>.<name>   opens and closes the panel of the mod <user>.<name>
//   mods.panel.close           closes the mod panel that is showing
//   mods.panel.toggle_last     opens and closes the mod panel used last
//   mods.page.<user>.<name>    opens the first page of the mod's crescent.entries.page, or goes to the tab that has it
//
// Whoever reads a file says what it knows through the list of entry ids it already passes. A list without kModPanelsKnown says nothing of mods (the command line tool,
// and a browser that has not looked at mods/ yet): every well formed id is taken. A list with it holds the ids of the panels and pages that are on, and no other is taken.
//
// Pure, C++20, standard library only, no exceptions.
#pragma once

#include <string>
#include <string_view>

#include "native/core/config/mod_manifest.h"  // IsModId

namespace crescent::config {

inline constexpr std::string_view kModPanelCommandPrefix = "mods.panel.";
inline constexpr std::string_view kModPanelCloseId = "mods.panel.close";
inline constexpr std::string_view kModPanelToggleLastId = "mods.panel.toggle_last";
// Not an id (no id has a ":"): see above.
inline constexpr std::string_view kModPanelsKnown = "mods.panel:known";

inline std::string ModPanelCommandId(std::string_view mod_id) { return std::string(kModPanelCommandPrefix) + std::string(mod_id); }

// The mod of "mods.panel.<mod id>"; empty for anything else, close and toggle_last included.
inline std::string_view ModOfPanelCommandId(std::string_view id) {
  if (!id.starts_with(kModPanelCommandPrefix)) return std::string_view();
  const std::string_view mod = id.substr(kModPanelCommandPrefix.size());
  return IsModId(mod) ? mod : std::string_view();
}

inline bool IsModPanelCommandId(std::string_view id) { return id == kModPanelCloseId || id == kModPanelToggleLastId || !ModOfPanelCommandId(id).empty(); }

// What a line that names a panel that is not on is told.
inline std::string ModPanelNotOnText(std::string_view id) {
  const std::string_view mod = ModOfPanelCommandId(id);
  return mod.empty() ? std::string("no mod's panel is on") : "the mod " + std::string(mod) + " is not on with a panel";
}

inline constexpr std::string_view kModPageCommandPrefix = "mods.page.";

inline std::string ModPageCommandId(std::string_view mod_id) { return std::string(kModPageCommandPrefix) + std::string(mod_id); }

// The mod of "mods.page.<mod id>"; empty for anything else.
inline std::string_view ModOfPageCommandId(std::string_view id) {
  if (!id.starts_with(kModPageCommandPrefix)) return std::string_view();
  const std::string_view mod = id.substr(kModPageCommandPrefix.size());
  return IsModId(mod) ? mod : std::string_view();
}

inline bool IsModPageCommandId(std::string_view id) { return !ModOfPageCommandId(id).empty(); }

// A command of a mod: of its panel, or of its page.
inline bool IsModCommandId(std::string_view id) { return IsModPanelCommandId(id) || IsModPageCommandId(id); }

// What a line that names a command of a mod that is not on is told.
inline std::string ModCommandNotOnText(std::string_view id) {
  const std::string_view mod = ModOfPageCommandId(id);
  return mod.empty() ? ModPanelNotOnText(id) : "the mod " + std::string(mod) + " is not on with a page";
}

}  // namespace crescent::config
