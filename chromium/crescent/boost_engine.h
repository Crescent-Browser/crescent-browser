// Copyright 2026 Crescent Authors. MIT License.
// Boosts in the browser (rules and scripts: boost_policy.h; the preference: boost_store.h). A helper on every page of a regular Profile's tabs (normal windows, Quick
// Windows, Peeks; never an Incognito or Guest page) styles the page when it loads and whenever the Profile's Boosts change: it reads the Boosts that are on for the page's
// exact host and puts their stylesheet on the page through one isolated world, and runs the person's own script once for each load. Nothing runs on a page of another host, or
// on a page that is not http or https (Crescent's own pages, files, snapshots). Compiled with the browser view (crescent/boost_engine.cc).
#pragma once

#include <string>

#include "base/functional/callback.h"
#include "base/values.h"

class BrowserWindowInterface;
namespace content {
class WebContents;
}

namespace crescent {

// From EnsureSettingsServices, for each normal window: its tabs, now and later, get the helper.
void EnsureBoosts(BrowserWindowInterface* browser);

// A page that is in no tab strip (a Peek's, a Quick Window's before it is placed): the helper for it. Does nothing for an Incognito or Guest page, or when it has one.
void AttachBoosts(content::WebContents* contents);

// Runs `script` in the Boosts' isolated world in the page's main frame and gives its result to `done` (null when the page has no live main frame). The editor's zap picker
// uses it.
void RunBoostScript(content::WebContents* contents, const std::string& script, base::OnceCallback<void(base::Value)> done);

// The id of the isolated world (kept apart from every other world Chromium uses).
inline constexpr int kBoostWorldId = 1 << 27;

}  // namespace crescent
