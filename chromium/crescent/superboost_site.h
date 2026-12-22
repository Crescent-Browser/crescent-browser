// Copyright 2026 Crescent Authors. MIT License.
// SuperBoost in the browser's windows (v0.2 step 6, PR 6; docs/plans/v0.2/themes-boosts-mods.md, A3): the command superboost.toggle_site, the writes of the switch, "Edit
// CSS…" and the popover of the page bar's button. The rules are superboost_policy.h's. Declarations only; defined in crescent/superboost_site.cc, compiled into
// //chrome/browser/ui/views/frame:browser_view.
#ifndef CRESCENT_SUPERBOOST_SITE_H_
#define CRESCENT_SUPERBOOST_SITE_H_

#include <memory>
#include <string>

#include "base/functional/callback.h"
#include "third_party/skia/include/core/SkColor.h"

class BrowserWindowInterface;
class Profile;
namespace content {
class WebContents;
}
namespace views {
class View;
}

namespace crescent {

// The command's: whether it applies to the window's active page (some boost is for it), what it does (toggles the one boost, or opens the popover) and its name.
bool CanToggleSuperBoost(BrowserWindowInterface* browser);
void ToggleSuperBoost(BrowserWindowInterface* browser);
std::u16string SuperBoostCommandName(BrowserWindowInterface* browser);

// Writes `enabled` in the boost's boost.toml (ConfigService::WriteBoostValue). A refusal or a failure is shown as a notice in `browser`'s window, if it is still there.
// `done` then runs with whether the file has the value. `seen` is SuperBoostStatus::toml_seen of what the switch was shown from.
void SetSuperBoostEnabled(BrowserWindowInterface* browser, const std::string& id, bool on, const std::string& seen, base::OnceCallback<void(bool)> done);
// "Edit CSS…": shows the boost's folder.
void OpenSuperBoostFolder(Profile* profile, const std::string& id);

// The popover's contents: one row for each boost for `page`, which follows the boosts as they change. `dim` is the colour of the notes.
std::unique_ptr<views::View> CreateSuperBoostPopoverContents(BrowserWindowInterface* browser, content::WebContents* page, SkColor dim);

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_SITE_H_
