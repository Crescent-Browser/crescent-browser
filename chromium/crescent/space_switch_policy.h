// Copyright 2026 Crescent Authors. MIT License.
// Which tab a switch to a Space brings to the front (crescent::SwitchSpace, browser_view.cc). Pure; tested in all_snoozed_smoke.
//
// A pin that sleeps is never that tab: bringing a pin to the front opens it, and opening a sleeping pin wakes it (crescent/folder_views.cc), so a Space switch, "Show in Space" in the All
// Snoozed panel, or any other, must not do it. A Space that has no awake tab gets a new one instead, as a Space with no tab at all does, and its sleeping pins are in its Snoozed section.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent {

struct SpaceSwitchTab {
  int id = 0;  // Its place in the window's tab strip, say.
  std::string space;
  bool asleep = false;   // A pin that sleeps.
  bool stashed = false;  // Unloaded.
};

// The tab for `space`: the one the window showed last there (`remembered`, whatever Space it is in now) when it is still in `space` and awake; else the first awake tab of `space`, a loaded
// one before an unloaded one; else none, and the caller makes a new tab.
inline std::optional<int> SpaceSwitchTarget(std::string_view space, std::optional<int> remembered, const std::vector<SpaceSwitchTab>& tabs) {
  const auto usable = [space](const SpaceSwitchTab& tab) { return tab.space == space && !tab.asleep; };
  if (remembered) {
    for (const SpaceSwitchTab& tab : tabs)
      if (tab.id == *remembered && usable(tab)) return tab.id;
  }
  const SpaceSwitchTab* target = nullptr;
  for (const SpaceSwitchTab& tab : tabs) {
    if (!usable(tab)) continue;
    if (!target || (target->stashed && !tab.stashed)) target = &tab;
  }
  if (!target) return std::nullopt;
  return target->id;
}

}  // namespace crescent
