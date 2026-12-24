// Copyright 2026 Crescent Authors. MIT License.
// The window where a person approves code that came from elsewhere (docs/plans/v0.2/themes-boosts-mods.md, B5), and the glue that fills it. It is Crescent's own dialog over one of
// its windows, no web page and in no tab, so no page script, mod, hook or request of the control channel can see it or press it. It says what the code is, where it came from, what it
// asks for (the new asks marked), and every file whole for a first version, or what changed since the one that was approved. **Approve** is the only way an `ApprovalClick` (code_trust.h)
// is made; **Not now** is the default, the rightmost button, and also what Esc and a window that goes mean, and it changes nothing. Approve takes no input for the first half second
// the dialog is in view (control::PromptGuard, as the dialog for scripts), and for a boost's script or a script, not until the whole text was scrolled to its end.
//
// UI thread. Compiled into the browser (patch 0014's sources, like control_prompt.cc). POSIX only: the quarantine is.
#ifndef CRESCENT_CODE_TRUST_PROMPT_H_
#define CRESCENT_CODE_TRUST_PROMPT_H_

#include <string>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "crescent/code_trust.h"
#include "crescent/mods_add.h"
#include <native/core/config/code_trust.h>

class BrowserWindowInterface;

namespace crescent {

class CodeTrustPrompt {
 public:
  using Approved = base::OnceCallback<void(ApprovalClick)>;
  using Declined = base::OnceClosure;
  // Shows the dialog over `window`. Exactly one of the two runs, once: `approved` with the click, or `declined` for Not now, Esc and a window that goes.
  static void Show(BrowserWindowInterface* window, const CodeDescription& description, Approved approved, Declined declined);
};

// What is waiting, read off the UI thread: `done` runs on the UI thread. Asks the Keychain quietly (nobody is waiting yet). An approval that a crash cut short is settled first, on
// the config service's file sequence, from its record; what cannot be settled is said in the note, and a mod that is in that state stays off.
void ListCodeFromElsewhere(base::OnceCallback<void(config::WaitingVersions)> done);

// `callback` runs on the UI thread after what waits may have changed (a `mods add`, an approval), until the subscription is dropped.
base::CallbackListSubscription AddQuarantineChangedCallback(base::RepeatingClosure callback);
// Tells them. For whoever puts something in quarantine without going through this file (shared_files_dialog.cc). UI thread.
void NotifyQuarantineChanged();

// Reads one waiting version, shows the dialog and, on Approve, approves it (off the UI thread). `finished` says in a sentence what came of it (also for Not now: "Nothing was changed.").
// One review is open at a time; another is refused with a sentence. The review belongs to whoever asked: `still_wanted` is asked before the dialog opens (after the keys came and
// after the version was read), and a review nobody wants any more is dropped there ("Nothing was changed."). Reading, hashing and comparing run on a background sequence; only
// the install and the backup run on the config service's file sequence.
void ReviewCodeFromElsewhere(BrowserWindowInterface* window, config::CodeKind kind, const std::string& id, const std::string& hash, base::RepeatingCallback<bool()> still_wanted,
                             base::OnceCallback<void(std::string)> finished);

// ---- Mods (PR 14) ----

// `mods add` and `mods update` (mods_add.h): `request` without its folders, which are filled in here. Runs off the UI thread; `done` runs on it. It only puts a version where
// it waits.
void AddModFromElsewhere(ModAddRequest request, base::OnceCallback<void(ModAddResult)> done);

// The turn-on prompt of mods/<mod_id> for the window's Profile: what the mod asks for, and **Turn on**, which takes only a person's press (the button of the approval window)
// and turns on exactly the content the prompt was made from (ModsEngine::TurnOn refuses anything else). `finished` says what came of it. Shares "one review at a time".
void ReviewModTurnOn(BrowserWindowInterface* window, const std::string& mod_id, base::RepeatingCallback<bool()> still_wanted, base::OnceCallback<void(std::string)> finished);

// The mod's files, whole, in a window with nothing but Close.
void ShowModFiles(BrowserWindowInterface* window, const std::string& mod_id, base::RepeatingCallback<bool()> still_wanted, base::OnceCallback<void(std::string)> finished);

}  // namespace crescent

#endif  // CRESCENT_CODE_TRUST_PROMPT_H_
