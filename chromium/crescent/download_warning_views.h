// Copyright 2026 Crescent Authors. MIT License.
// A download's warning inside the recent downloads list: Chromium's own
// explanation and buttons (crescent/download_choices.h), behind the
// protections Chromium's popup has against a click or key press meant for
// something else, and carried out by the popup's own controller. Compiled into
// //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <memory>
#include <string>

#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/download/download_commands.h"
#include "ui/views/view.h"

class BrowserWindowInterface;
namespace download {
class DownloadItem;
}

namespace crescent {

struct DownloadFacts;
struct DownloadReading;
struct DownloadRowPlan;

// Presses a choice of `guid` in `window` through Chromium's popup controller,
// if the download still waits as it did when the button was made (`shown`) and
// still offers it. `from_warning` says the button was in the row's warning,
// which Chromium counts as its warning page.
void RunDownloadChoice(base::WeakPtr<BrowserWindowInterface> window,
                       const std::string& guid,
                       const DownloadFacts& shown,
                       DownloadCommands::Command command,
                       bool from_warning);

// "Always allow from this site": saves that for the site `guid` came from
// (AlwaysAllowDownloadSite) and keeps this file, if its warning still offers it.
void RunAlwaysAllowSite(base::WeakPtr<BrowserWindowInterface> window,
                        const std::string& guid,
                        const DownloadFacts& shown);

// Chromium's own warning dialog for `guid`, for the warnings answered there: in
// `window`, or in the web app's window a download of its app came from. Where
// neither has it in its popup's list (past the newest thirty, or the app's
// window gone), `window` opens the Downloads page.
void ShowChromiumDownloadWarning(base::WeakPtr<BrowserWindowInterface> window, const std::string& guid);

// `item`'s warning is in front of the person in `window`: Chromium's clock for
// an unanswered warning starts, as it does in its popup.
void NoteDownloadWarningShownIn(BrowserWindowInterface* window, download::DownloadItem* item);

// The row's warning: Chromium's explanation, link and buttons, or the button
// that opens Chromium's dialog.
std::unique_ptr<views::View> CreateDownloadWarning(base::WeakPtr<BrowserWindowInterface> window,
                                                   const std::string& guid,
                                                   const std::u16string& name,
                                                   const DownloadReading& reading,
                                                   const DownloadRowPlan& plan,
                                                   base::RepeatingClosure close_list);

// The button Chromium's popup puts on the row.
std::unique_ptr<views::View> CreateDownloadRowButton(base::WeakPtr<BrowserWindowInterface> window,
                                                     const std::string& guid,
                                                     const DownloadReading& reading,
                                                     const DownloadRowPlan& plan);

// Disables the buttons of a warning or a row button while a floating window
// covers them, and enables them again, restarting their wait, once it leaves.
void SetDownloadChoicesCovered(views::View* warning_or_button, bool covered);

// Restarts the wait of a warning's or row button's buttons: they moved.
void RestartDownloadChoices(views::View* warning_or_button);

// Whether a floating window (picture in picture) lies over any of the part of
// `view` that shows.
bool IsUnderFloatingWindow(const views::View* view);

}  // namespace crescent
