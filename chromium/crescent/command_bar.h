// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <string>

#include "crescent/row_card_policy.h"

class BrowserWindowInterface;
namespace content {
class WebContents;
}
namespace tabs {
class TabInterface;
}
namespace crescent {
// Arc-style floating command bar (native Views). Handles the keyboard-parity
// commands kCommandBarCommand, kCommandBarCurrentURLCommand,
// kSplitRightCommandBarCommand and kBlankWindowCommand. Windows other than
// normal tabbed windows keep the pre-command-bar behaviour.
bool IsCommandBarCommand(int command);
bool CanRunCommandBarCommand(BrowserWindowInterface* browser, int command);
void RunCommandBarCommand(BrowserWindowInterface* browser, int command);
// For keys of keybindings.toml (issue #282), which can run what has no command number. Normal windows only.
// "Add Split on Left", when "Add Split View" can run (CanRunCommandBarCommand).
void AddSplitOnLeft(BrowserWindowInterface* browser);
// An entry of commands.jsonc by its id. A plain one opens its page in a new tab; one that takes text opens the bar with its alias typed. Nothing for an entry that
// is gone, or not offered on this page (logged once).
void RunCommandFileEntry(BrowserWindowInterface* browser, const std::string& id);
// True while this window shows its (single) command bar.
bool IsCommandBarOpen(BrowserWindowInterface* browser);
// A new split pane beside `tab` (before it, or after), with the command bar
// open on it; Esc takes it away again. Nothing beside a pinned page or in a
// split that is full.
void OpenSplitPaneBeside(BrowserWindowInterface* browser, tabs::TabInterface* tab, bool before);
// The Split View button of the card beside a row (row_card.h): whether the row can take a new page beside its own, and what the button does: the row's page
// comes to the front, with a new pane at its right end and the command bar in it. Of a pin or a Favorite a copy of its page does (row_card_policy.h). Esc takes
// away what was made, and leaves the row's page in front.
RowSplit RowSplitOf(tabs::TabInterface* tab);
void OpenSplitPaneFromRow(tabs::TabInterface* tab);
// "New Tab Below" in the menu of `below`'s row: the bar as Cmd+T opens it, and the page chosen there opens right below that row. A pin or a Favorite, which a new
// tab never is: where Cmd+T puts it. `space`: the Space of the card it was asked on (the Spaces page), which the window shows once a page is chosen.
void OpenCommandBarBelow(BrowserWindowInterface* browser, tabs::TabInterface* below, const std::string& space = std::string());
// Whether `contents` is a blank split pane Crescent opened that nothing has
// touched since: the page bar asks for an address there, as on the Start Page.
bool IsCrescentBlankPane(content::WebContents* contents);
// The Start Page in `contents` (crescent/start_page_policy.h) was clicked or
// typed on: opens the bar over that tab, so Enter opens the page in it.
// `typed`, a character typed or text pasted on the page, goes into the bar; a
// bar already open for the tab gets it added. Pasted text isn't completed
// inline. Does nothing unless the tab still shows the Start Page in a normal
// window.
void OpenCommandBarForStartPage(content::WebContents* contents, const std::u16string& typed,
                                bool pasted = false);
// A Space's empty state: an untouched Start Page (or New Tab Page) that is not a pin or in a split. The
// browser opens one where a window or Space would otherwise be left without a tab (Chromium keeps a tab in
// every window). As in Arc, it is not a tab the person made: the sidebar shows no row for it, Enter in the
// Cmd+T bar opens the page in it, and once another tab of its Space is selected it closes.
bool IsSpaceFiller(const tabs::TabInterface* tab);
}  // namespace crescent
