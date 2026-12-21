// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <optional>
#include <string>
#include "base/files/file_path.h"
#include "crescent/sidebar_commands.h"

class BrowserWindowInterface;
namespace content { class WebContents; }
namespace tabs { class TabInterface; }
namespace crescent {
// Arc keyboard-parity commands (see sidebar_commands.h for the IDs). Each
// command is enabled only when it can act on the window's current state.
bool CanRunKeyboardParityCommand(BrowserWindowInterface* browser, int command);
void RunKeyboardParityCommand(BrowserWindowInterface* browser, int command);
// Arc Favorites. ToggleFavorite pins an unpinned tab first; Favorites stay
// first among pinned tabs (in their order), so Cmd+1…9 and the grid agree.
// `slot`: the place in the grid a new Favorite takes (0 first), else it joins the end.
bool ToggleFavorite(BrowserWindowInterface* browser, tabs::TabInterface* tab, std::optional<int> slot = std::nullopt);
// Shows the "Copied Current URL" confirmation after a successful URL copy.
void ShowCopiedURLToast(BrowserWindowInterface* browser);
// Copies the clean link of a page that is shown as committed (as Copy URL
// does). False when it can't be copied.
bool CopyCleanLink(BrowserWindowInterface* browser, content::WebContents* contents);
// The Go to Space command (⌃1…⌃9 by default) that goes to the icon of the
// bottom row for Profile `profile` and Space `space_id` (empty: a Profile's one
// icon): the Nth icon of the whole row, across Profiles; 0 past the ninth or
// where the window cannot use Spaces.
int GoToSpaceCommandFor(BrowserWindowInterface* browser, const base::FilePath& profile, const std::string& space_id);
// The page bar's split menu and the tab menu: moves `tab` one place within its
// split (the two pages swap their shares of the row).
bool MoveSplitPane(BrowserWindowInterface* browser, tabs::TabInterface* tab, bool later);
// Takes `tab` out of its split; the other pages stay split (a pair separates).
void SeparateSplitPane(BrowserWindowInterface* browser, tabs::TabInterface* tab);
// The clean link of every page of `tab`'s split, one per line.
void CopySplitLinks(BrowserWindowInterface* browser, tabs::TabInterface* tab);
}  // namespace crescent
