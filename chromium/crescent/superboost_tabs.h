// Copyright 2026 Crescent Authors. MIT License.
// SuperBoost CSS in the tabs (v0.2 step 6, PR 5): a helper on every page of a regular Profile's tabs (normal windows, Quick Windows, Peeks; never a private or Guest page). It
// is what the registered scripts cannot do: it puts a changed boost's CSS on a page that is open, takes it off one when the boost is switched off or the page leaves its
// scope, puts it on a restored tab that loaded before the scripts were registered, puts it on the pages of a boost with `paths` or `exclude` (superboost_plan.h says which
// kind each boost is), and gives the pages of a boost that applies the theme variables of their Space. All by the browser, through the SuperBoost extension's ScriptExecutor,
// as stylesheets with keys. The rules are superboost_plan.h's; this only carries them out. Compiled with the browser view (crescent/superboost_tabs.cc).
//
// Scripts (PR 10): it also runs the script of a boost Chromium cannot register (one with `paths` or `exclude`, or whose sites may be the Web Store) on each new document
// it is for, once; runs a boost's command in the page in front; and hands the boosts' default keys to the keymap.
#ifndef CRESCENT_SUPERBOOST_TABS_H_
#define CRESCENT_SUPERBOOST_TABS_H_

#include <string>

namespace content {
class WebContents;
}

namespace crescent {

// For every page of a regular Profile's tab that may be boosted: the helper, for as long as the page lives. Does nothing for a private or Guest page, a Profile with no
// SuperBoost service, or a page that has it. Called by AttachBoosts (boost_engine.cc), so the pages that get the older Boosts' helper get this one.
void AttachSuperBoosts(content::WebContents* contents);

// Runs the command `command_id` ("boost.<id>.<name>") in the top frame of the page `contents` shows: the listeners its script added get the name. False, and nothing,
// when no boost that runs there has that command.
bool RunSuperBoostCommand(content::WebContents* contents, const std::string& command_id);

// Whether the page `contents` shows has a command for `target`: one boost command id, or the several a shared default key names (SuperBoostPickCommand).
bool SuperBoostHasCommand(content::WebContents* contents, const std::string& target);

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_TABS_H_
