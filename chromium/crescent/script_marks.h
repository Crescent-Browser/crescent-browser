// Copyright 2026 Crescent Authors. MIT License.
// What the windows show of the page sessions of the control channel (docs/plans/v0.2/cli-and-agents.md, section 4.4): which pages a script holds and how many
// sessions there are, for the sidebar's tab rows, the page's border, the page bar and the foot of the sidebar, and the way back for Stop and Stop all
// scripts. The control channel (control_browser.cc) writes it. Nothing here depends on the channel, so the views build where there is none, and show nothing.
// UI thread.
#ifndef CRESCENT_SCRIPT_MARKS_H_
#define CRESCENT_SCRIPT_MARKS_H_

#include <stddef.h>

#include <memory>
#include <string>

#include "base/callback_list.h"
#include "base/functional/callback.h"

namespace content {
class BrowserContext;
class WebContents;
}

class GURL;

namespace crescent {

// The accent border around a page a script holds.
inline constexpr int kScriptBorderThickness = 2;

// ---- For the views ----

// Whether a script holds this page. False for null.
bool IsScriptPage(content::WebContents* page);
size_t ScriptSessionCount();
// Whether this is the context of a throwaway session (section 4.3), which a script made with `--isolated`: never a Profile of the person's, nor a private
// window's. From before its first window until the context is destroyed, its session going on or not. False for null.
bool IsScriptContext(content::BrowserContext* context);
// Whether nothing the person saved may be offered to this page or filled in it, and nothing sent from it saved: a script holds it, or it is of a throwaway session.
// Asked by Chromium's password manager and autofill (patch 0024) each time they are about to, so it is on again as soon as the script lets go. False for null.
bool IsAutofillOff(content::WebContents* page);
// Whether nothing may be downloaded in this context: that of a throwaway session which has no folder of its own for it, not yet or not any more. Asked by
// Chromium's download manager before it writes anything (patch 0024), so it holds whatever a policy says of downloads. False for any other context, and for null.
bool AreDownloadsOff(content::BrowserContext* context);
// Runs after the pages or the sessions have changed.
base::CallbackListSubscription AddScriptMarksChanged(base::RepeatingClosure changed);
// The person's Stop on a page, and Stop all scripts. Nothing without a control channel.
void StopScriptPage(content::WebContents* page);
void StopAllScripts();
// ---- For the pages a page opens (crescent/peek.cc) ----

// A tab opens `page`, not in a window yet, in a new tab in front, with an activation of its own that this spends. True when a script's click or key gave it that:
// the page is then a tab of the script's session, behind what the person looks at, and `page` is null. False, with nothing changed, for everything else and
// wherever it is not certain. Without a control channel, always false.
bool TakePageForScript(content::WebContents* opener, std::unique_ptr<content::WebContents>& page, const GURL& address);

// ---- For the control channel ----

void SetScriptPage(content::WebContents* page, bool held);
void SetScriptSessionCount(size_t sessions);
// Marks a context made for a throwaway session. `place` is the session's (native/core/control/page_session.h), and empty once it has ended: the context stays
// marked, and nothing finds it by a place again. Nothing can be downloaded in it from here on.
void SetScriptContext(content::BrowserContext* context, std::string place);
// The marked context has its folder, and downloads go there.
void AllowScriptDownloads(content::BrowserContext* context);
// Empty for any other context, and for one whose session has ended.
std::string ScriptContextPlace(content::BrowserContext* context);

struct ScriptStops {
  ScriptStops();
  ScriptStops(const ScriptStops&);
  ScriptStops& operator=(const ScriptStops&);
  ~ScriptStops();

  base::RepeatingCallback<void(content::WebContents*)> page;
  base::RepeatingClosure all;
};
void SetScriptStops(ScriptStops stops);
// What answers TakePageForScript.
using ScriptPageTaker = base::RepeatingCallback<bool(content::WebContents* opener, std::unique_ptr<content::WebContents>& page, const GURL& address)>;
void SetScriptPageTaker(ScriptPageTaker taker);

}  // namespace crescent

#endif  // CRESCENT_SCRIPT_MARKS_H_
