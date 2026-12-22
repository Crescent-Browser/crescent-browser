// Copyright 2026 Crescent Authors. MIT License.
// Zap in the browser's windows (v0.2 step 6, PR 7; docs/plans/v0.2/themes-boosts-mods.md, A3 "Zap"): picking mode, the write and the undo. The picker is
// superboost/extension/zap.js, run in the SuperBoost extension's isolated world of the page it was asked for and nowhere else. The rules are superboost_zap_policy.h's and
// native/core/config/zap_css.h's. Declarations only; defined in crescent/superboost_zap.cc, compiled into //chrome/browser/ui/views/frame:browser_view.
#ifndef CRESCENT_SUPERBOOST_ZAP_H_
#define CRESCENT_SUPERBOOST_ZAP_H_

#include <cstddef>
#include <string>

class BrowserWindowInterface;
namespace content {
class WebContents;
}

namespace crescent {

// Whether Zap can be asked for on the window's active page: a web page of a regular Profile that a boost may act on. Whether the site's boost takes a Zap (it may be off,
// a link, or read-only) is said when it is asked for.
bool CanZapSuperBoost(BrowserWindowInterface* browser);
// Whether the window's active page is in picking mode.
bool IsSuperBoostZapping(BrowserWindowInterface* browser);
// The command and the popover's "Zap…": starts picking on the active page, or ends it. Why it cannot start is shown as a notice.
void ToggleSuperBoostZap(BrowserWindowInterface* browser);
// The popover's "Remove": takes the `index`th Zap, which has `selector`, out of superboosts/<id>/zap.css. `toml_seen` and `zap_seen` are what the row was drawn from.
void RemoveSuperBoostZap(BrowserWindowInterface* browser, const std::string& id, size_t index, const std::string& selector, const std::string& toml_seen,
                         const std::string& zap_seen);

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_ZAP_H_
