// Copyright 2026 Crescent Authors. MIT License.
// Boosts in the browser (rules and scripts: boost_policy.h; the preference: boost_store.h). A helper on every page of a regular Profile's tabs (normal windows, Quick
// Windows, Peeks; never an Incognito or Guest page) styles the page when it loads and whenever the Boosts of its host change: it reads the Boosts that are on for the page's
// exact host and puts their stylesheet on the page through one isolated world, and runs the person's own script once for each document. Nothing runs on a page of another host,
// on a page that is not an http or https HTML document (Crescent's own pages, files, snapshots, PDFs and other plugin documents, error pages), or in a document other than the one
// a script was made for. Compiled with the browser view (crescent/boost_engine.cc).
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "content/public/common/isolated_world_ids.h"
#include "third_party/blink/public/common/tokens/tokens.h"

class BrowserWindowInterface;
namespace content {
class WebContents;
}

namespace crescent {

// The isolated world every Boost script runs in: a named id of Chromium's own list (chrome/common/chrome_isolated_world_ids.h; the patch adds it before the extensions'),
// so no other code, and no extension, shares it. RenderFrameHostImpl::ExecuteJavaScriptInIsolatedWorld CHECKs that an id is above the main world's and no more than
// content::ISOLATED_WORLD_ID_MAX (a crash otherwise), and extensions take the ids from ISOLATED_WORLD_ID_EXTENSIONS up.
inline constexpr int kBoostWorldId = ISOLATED_WORLD_ID_CRESCENT_BOOSTS;
static_assert(kBoostWorldId > content::ISOLATED_WORLD_ID_GLOBAL, "the main world is not an isolated world");
static_assert(kBoostWorldId <= content::ISOLATED_WORLD_ID_MAX, "ExecuteJavaScriptInIsolatedWorld CHECKs the id against ISOLATED_WORLD_ID_MAX");
static_assert(kBoostWorldId < ISOLATED_WORLD_ID_EXTENSIONS, "ids from here up belong to extensions");
static_assert(kBoostWorldId != ISOLATED_WORLD_ID_TRANSLATE && kBoostWorldId != ISOLATED_WORLD_ID_INDIGO && kBoostWorldId != ISOLATED_WORLD_ID_CHROME_INTERNAL &&
                  kBoostWorldId != ISOLATED_WORLD_ID_AUTOFILL_CUSTOM_FORM_CONTROLS && kBoostWorldId != ISOLATED_WORLD_ID_ACTOR,
              "another feature has this world");
#if BUILDFLAG(IS_MAC)
static_assert(kBoostWorldId != ISOLATED_WORLD_ID_APPLESCRIPT, "AppleScript has this world");
#endif

// From EnsureSettingsServices, for each normal window: its tabs, now and later, get the helper.
void EnsureBoosts(BrowserWindowInterface* browser);

// A page that is in no tab strip (a Peek's, a Quick Window's before it is placed): the helper for it. Does nothing for an Incognito or Guest page, or when it has one.
void AttachBoosts(content::WebContents* contents);

// The document in the page's main frame, when Boosts may act on it for `host` (a regular Profile; a live http or https HTML document of exactly that host, not an error page,
// a PDF or another plugin document). Nothing otherwise.
std::optional<blink::DocumentToken> BoostDocumentFor(content::WebContents* contents, std::string_view host);

// Runs `script` in the Boosts' isolated world in the page's main frame and gives its result to `done`, but only if the main frame still has `document` and Boosts may still
// act on it; otherwise nothing runs and `done` gets a null value. The editor's zap picker uses it, so a page that navigated while the picker was on is never scripted.
void RunBoostScript(content::WebContents* contents, const blink::DocumentToken& document, const std::string& script, base::OnceCallback<void(base::Value)> done);

}  // namespace crescent
