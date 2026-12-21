// Copyright 2026 Crescent Authors. MIT License.
// What the windows show of the page sessions of the control channel (docs/plans/v0.2/cli-and-agents.md, section 4.4): which pages a script holds and how many
// sessions there are, for the sidebar's tab rows, the page's border, the page bar and the foot of the sidebar, and the way back for Stop and Stop all
// scripts. The control channel (control_browser.cc) writes it. Nothing here depends on the channel, so the views build where there is none, and show nothing.
// UI thread.
#ifndef CRESCENT_SCRIPT_MARKS_H_
#define CRESCENT_SCRIPT_MARKS_H_

#include <stddef.h>

#include "base/callback_list.h"
#include "base/functional/callback.h"

namespace content {
class WebContents;
}

namespace crescent {

// The accent border around a page a script holds.
inline constexpr int kScriptBorderThickness = 2;

// ---- For the views ----

// Whether a script holds this page. False for null.
bool IsScriptPage(content::WebContents* page);
size_t ScriptSessionCount();
// Runs after either of those has changed.
base::CallbackListSubscription AddScriptMarksChanged(base::RepeatingClosure changed);
// The person's Stop on a page, and Stop all scripts. Nothing without a control channel.
void StopScriptPage(content::WebContents* page);
void StopAllScripts();

// ---- For the control channel ----

void SetScriptPage(content::WebContents* page, bool held);
void SetScriptSessionCount(size_t sessions);

struct ScriptStops {
  ScriptStops();
  ScriptStops(const ScriptStops&);
  ScriptStops& operator=(const ScriptStops&);
  ~ScriptStops();

  base::RepeatingCallback<void(content::WebContents*)> page;
  base::RepeatingClosure all;
};
void SetScriptStops(ScriptStops stops);

}  // namespace crescent

#endif  // CRESCENT_SCRIPT_MARKS_H_
