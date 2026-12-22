// Copyright 2026 Crescent Authors. MIT License.
// What Chromium's side panel and the window's layout ask of mods' panels (0017-mod-panels.patch). Declarations only, so a patched target needs no path to anything of
// Crescent's; the definitions are in mod_panels.cc, compiled into //chrome/browser/ui/views/frame:browser_view. A panel that is not a mod's gets none of it.
#ifndef CRESCENT_MOD_PANEL_HOOKS_H_
#define CRESCENT_MOD_PANEL_HOOKS_H_

#include <optional>
#include <string>

#include "base/functional/callback.h"

class BrowserWindowInterface;
class SidePanelEntryKey;

namespace views {
class View;
}

namespace crescent {

// The coordinator is about to show `key` in the window's side panel `panel`. Marks `panel` with what layout.toml says of it, or clears the mark.
void NoteSidePanelEntry(BrowserWindowInterface* browser, const SidePanelEntryKey& key, views::View* panel);

// The side layout.toml gives the panel showing in `panel` (true: right of the page), and the width of its page. None for anything that says nothing.
std::optional<bool> ModPanelOnRight(const views::View* panel);
std::optional<int> ModPanelContentWidth(const views::View* panel);

// The name the width dragged for the mod's panel showing in `panel` is kept under, in place of the one every extension's panel shares. None for anything else.
std::optional<std::string> ModPanelWidthKey(const views::View* panel);

// The top of the panel, moved below the window's buttons when a mod's panel would be under them. `panel_leading` is its side; the last four are what the layout has
// left of the buttons on each side.
int ModPanelTop(const views::View* panel, bool panel_leading, int top, int area_top, float leading_width, int leading_height, float trailing_width,
                int trailing_height);

// A window has `extension_id`'s side panel to show. A mod's may be the one that layout.toml opens at start.
void ModPanelAvailable(BrowserWindowInterface* browser, const std::string& extension_id);

// Says of a target of the keymap whether its key is not bound in `browser`'s window (ResolveBoundShortcut): a mod's panel that is not on in its Profile, and a
// SuperBoost's command that no script on the page in front has.
base::RepeatingCallback<bool(const std::string&)> ModPanelKeyAbsentFor(BrowserWindowInterface* browser);

}  // namespace crescent

#endif  // CRESCENT_MOD_PANEL_HOOKS_H_
