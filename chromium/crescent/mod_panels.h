// Copyright 2026 Crescent Authors. MIT License.
// Mods' side panels in the browser (v0.2 step 7, PR 17): the commands of the mods that are on, and what a press of one does. The rules are mod_panels_policy.h; what
// Chromium's own code calls is mod_panel_hooks.h. Compiled into //chrome/browser/ui/views/frame:browser_view.
#ifndef CRESCENT_MOD_PANELS_H_
#define CRESCENT_MOD_PANELS_H_

#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback_forward.h"
#include "crescent/mod_panels_policy.h"

class BrowserWindowInterface;

namespace crescent {

// The commands of `browser`'s window, of the mods' panels and then of their pages: none in a Private window, on Windows, or with no such mod on.
std::vector<PanelCommand> ModPanelCommandsFor(BrowserWindowInterface* browser);

// `changed` runs after a change of which mods are on in `browser`'s Profile, until what this returns is dropped.
base::CallbackListSubscription SubscribeToModPanels(BrowserWindowInterface* browser, base::RepeatingClosure changed);

// Runs `id` (IsModPanelCommandId) in `browser`'s window. Only a person's key, row or menu may call it: nothing of a mod's can.
void RunModPanelCommand(BrowserWindowInterface* browser, const std::string& id);

// The address of the page that `id` (IsModPageCommandId) opens in `browser`'s window; empty when the mod is not on with a page in its Profile, and in a Private window.
std::string ModPageAddress(BrowserWindowInterface* browser, const std::string& id);

}  // namespace crescent

#endif  // CRESCENT_MOD_PANELS_H_
