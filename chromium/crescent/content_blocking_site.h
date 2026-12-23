// Copyright 2026 Crescent Authors. MIT License.
// Blocking ads, trackers and cookie banners for the page you are on (docs/plans/content-blocking-desktop.md D4): what the shield in a page bar and the command bar's
// command both do. The rules are content_blocking_policy.h's; this reads and writes the preferences. Declarations only; defined in crescent/content_blocking_site.cc,
// compiled into //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <string>

#include "crescent/content_blocking_policy.h"

class BrowserWindowInterface;
class GURL;
class Profile;
namespace content {
class WebContents;
}

namespace crescent {

// Does the shield show for this page, and the command apply to it? (An http or https page of a normal window, with a switch on.)
bool BlockingShieldShownFor(Profile* profile, const GURL& url);
// Is blocking off for the page's site in this Profile? False for a page with no site.
bool BlockingIsOffForSite(Profile* profile, const GURL& url);
// The site the bubble's switch is about: the page's own, or, when a site above it is off, that one ("example.com" on shop.example.com). Empty when the page has none.
std::string BlockingSiteName(Profile* profile, const GURL& url);

// Turns blocking off or on for the page's site, as `actor`. kChanged after a change; the extension then follows the preference (content_blocking_mirror.h).
SiteChange SetBlockingForSite(Profile* profile, const GURL& url, bool off, BlockingActor actor);
// Reloads the page once the extension says it has applied the change just made, so that the page loads with the rules the change gives it: a reload that came before could meet
// the exception that let the page through, or the rules the page had. Never before the acknowledgment; if none comes within a few seconds the page is not reloaded and stays as
// it was shown. Call it right after SetBlockingForSite said kChanged.
void ReloadWhenBlockingApplied(content::WebContents* contents);

// The command bar's command: turns blocking off for the active page's site, or on if it is off. The person's own change.
bool CanToggleSiteBlocking(BrowserWindowInterface* browser);
void ToggleSiteBlocking(BrowserWindowInterface* browser);
// The command's name for the active page: "Turn Off Blocking on This Site" or "Turn On Blocking on This Site".
std::u16string SiteBlockingCommandName(BrowserWindowInterface* browser);

}  // namespace crescent
