// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <string>
#include <string_view>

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
// What running a command by its stable id (native/core/config/command_registry.h) came to.
enum class CommandByIdResult {
  kRan,
  kNotRunnable,  // this Crescent has no way to run that id
  kDisabled,     // not available in this window now
  kBusy,         // a blank split picker shows in this window: another command would discard its pane
};
// Modes (modes/<name>.toml). The mode `id` on in place of the one that is on, or with "off" none; a notice says what happened.
void SwitchModeInWindow(BrowserWindowInterface* browser, const std::string& id);
// A "mode:<id>" key and a mode's row: on, and off again when it is on.
void ToggleMode(BrowserWindowInterface* browser, const std::string& id);
// mode.show: the command bar listing the modes.
void ShowModesInCommandBar(BrowserWindowInterface* browser);
// Runs the command `id` in `browser`, a normal window that is not closing: what a commands.toml entry and `crescent commands run` do.
CommandByIdResult RunCommandById(BrowserWindowInterface* browser, std::string_view id);
// True while this window shows its (single) command bar.
bool IsCommandBarOpen(BrowserWindowInterface* browser);
// True while this window shows the picker of a new split pane, whose blank page is discarded if anything else takes the bar's place.
bool IsBlankSplitPickerShowing(BrowserWindowInterface* browser);
// A new split pane beside `tab` (before it, or after), with the command bar
// open on it; Esc takes it away again. Nothing beside a pinned page or in a
// split that is full.
void OpenSplitPaneBeside(BrowserWindowInterface* browser, tabs::TabInterface* tab, bool before);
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
