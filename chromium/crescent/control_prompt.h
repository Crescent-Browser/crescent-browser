// Copyright 2026 Crescent Authors. MIT License.
// The dialog that asks the person whether a script may do something (docs/plans/v0.2/cli-and-agents.md, section 2.6): the browser's own views, over one of its
// windows. It is no web page and is in no tab, so no page script and no page session reaches it, and nothing of the control channel can press it. "Not now" has
// the focus and is the rightmost button; Esc, or a window that goes, is "Not now" too. The allow buttons take no input for the first half second the person
// can see the dialog and type into it, counted again each time it comes back into view (control::PromptGuard), and Chromium's own guard against a press that
// was meant for something else runs from the same moments. The caller shows it only over a window with no other dialog. The words and the buttons are
// native/core/control/grants.h. UI thread. Compiled into the browser (patch 0013).
#ifndef CRESCENT_CONTROL_PROMPT_H_
#define CRESCENT_CONTROL_PROMPT_H_

#include <memory>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "native/core/control/grants.h"

class BrowserWindowInterface;

namespace views {
class Widget;
}

namespace crescent {

class ControlPromptView;

class ControlPrompt {
 public:
  using Answered = base::OnceCallback<void(control::PromptChoice, control::SiteAccess)>;

  // Shows the dialog over `window`. `answered` runs at most once, with the button pressed, or "Not now" for a dialog that goes without one. `choices` are the
  // buttons, with the words of PromptText::buttons. A site's prompt has the two choices of PromptText::access above them, the first selected, and `answered`
  // says which was picked; for any other it says kAsAsked.
  static std::unique_ptr<ControlPrompt> Show(BrowserWindowInterface* window,
                                             const control::PromptText& text,
                                             const std::vector<control::PromptChoice>& choices,
                                             Answered answered);
  ControlPrompt(const ControlPrompt&) = delete;
  ControlPrompt& operator=(const ControlPrompt&) = delete;
  // Takes the dialog away if it is still there; `answered` does not run.
  ~ControlPrompt();

 private:
  ControlPrompt();

  base::WeakPtr<views::Widget> widget_;
  base::WeakPtr<ControlPromptView> view_;
};

}  // namespace crescent

#endif  // CRESCENT_CONTROL_PROMPT_H_
