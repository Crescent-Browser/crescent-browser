// Copyright 2026 Crescent Authors. MIT License.
// The permissions of chrome.crescent, version 1 (docs/plans/v0.2/themes-boosts-mods.md, B2): the one table that says what each permission unlocks, what the
// approval prompt says about it, whether it needs named sites, and whether it may only be asked for later.
//
// Everything that has to agree reads this table: the mod manifest checks (mod_manifest.h) refuse a name that is not in it, the content hash's prompt
// (code_item.h) writes its sentences, a boost may ask for the ones marked for boosts (boost_files.h's list is held against it by a test), and the browser's gate
// (a later pull request) finds which permission a method needs with ModApiPermissionFor. A name is never removed or given another meaning within version 1;
// new names may be added at the end of a group.
//
// Pure, C++20, standard library only.
#pragma once

#include <array>
#include <optional>
#include <string_view>

namespace crescent::config {

// One permission. The table's order is the order of the prompt's lines.
struct CrescentPermission {
  std::string_view name;
  // What the prompt says. A sentence that names the sites a mod may ask about has "%s" where they go.
  std::string_view sentence;
  // What it unlocks: the methods and events of chrome.crescent, as the plan's surface table names them, separated by ", ".
  std::string_view unlocks;
  // The permission is about sites a person has visited, so the mod has to name them (history_hosts) and the combination limits of B2 apply to it.
  bool needs_sites;
  // It may only be in optional_permissions: it is asked for at first use, never when a mod is turned on.
  bool optional_only;
  // A SuperBoost's script may ask for it too (boost.toml's permissions).
  bool for_boosts;
};

inline constexpr auto kCrescentPermissions = std::to_array<CrescentPermission>({
    {"spaces.read", "See the names of your Spaces", "spaces.list, spaces.getActive, spaces.onChanged, spaces.onActiveChanged", false, false, true},
    {"tabs.read", "See which tabs are in which Space", "tabs.list, tabs.getSpace", false, false, true},
    {"pins.read", "See your pins and Favorites, with their addresses", "pins.list", false, false, true},
    {"folders.read", "See the names of your folders", "folders.list", false, false, true},
    {"tabs.open", "Open pages", "tabs.open", false, false, true},
    {"pins.write", "Pin tabs", "pins.add", false, false, true},
    {"spaces.switch", "Switch between your Spaces", "spaces.switch", false, false, true},
    {"widgets", "Show a line in your sidebar", "widgets.set, widgets.onClicked", false, false, false},
    {"pages", "Fill sections of your pages", "pages.list, pages.setSection, pages.onShown", false, false, false},
    {"history.visited", "See which pages on %s you have visited", "history.visited", true, true, false},
    {"history.search", "See the pages on %s you have visited, with their titles", "history.search", true, true, false},
});

// The permissions of Chromium's (the manifest's "permissions" and "optional_permissions") that a mod may hold in version 1: this list and no other. A name that is not
// here is an error that names it, "not available to mods yet": an alias that Chromium resolves to another permission ("windows" gives "tabs"), a name this Chromium
// does not know, and the ones that reach more than one sentence can say or need a prompt of Chromium's own (contextMenus, activeTab, webRequest, scripting,
// declarativeNetRequest, declarativeNetRequestWithHostAccess and unlimitedStorage are the ones cut from the first list, for a later version). Each has the one sentence
// the approval prompt shows for it (code_item.h's asks of kBrowser). A mod that wants more is a request to add a row, with its sentence, here.
struct ChromiumPermission {
  std::string_view name;
  std::string_view sentence;
  // It may also be in optional_permissions (asked for at first use). "crescent" may not: it has to be there from the start.
  bool may_be_optional;
};

inline constexpr auto kChromiumPermissions = std::to_array<ChromiumPermission>({
    {"crescent", "Use Crescent's API for mods", false},
    {"sidePanel", "Show a panel beside your page", false},
    {"storage", "Keep its own data", false},
    {"alarms", "Run on a timer", false},
    {"idle", "Know when you are away", false},
    {"notifications", "Show notifications", false},
    {"clipboardWrite", "Put text on your clipboard", false},
    {"tabs", "See the addresses, titles and icons of your open tabs, also while they load", true},
});

// The permission of Chromium's in the table of that name (compared exactly: "Tabs" is not "tabs"), or null.
inline const ChromiumPermission* FindChromiumPermission(std::string_view name) {
  for (const ChromiumPermission& permission : kChromiumPermissions) {
    if (permission.name == name) return &permission;
  }
  return nullptr;
}

// The methods and events that need no permission of chrome.crescent beyond the browser's own "crescent" permission.
inline constexpr std::string_view kCrescentFreeMethods = "theme.get, theme.onChanged";

// The permission in the table of that name, or null.
const CrescentPermission* FindCrescentPermission(std::string_view name);

// The permission a method or event needs ("spaces.list" gives "spaces.read"). An empty text for one that needs none ("theme.get"). Nothing for a name that is not
// a method of version 1, so the gate refuses it: nothing that is not listed is ever allowed.
std::optional<std::string_view> ModApiPermissionFor(std::string_view method);

}  // namespace crescent::config
