// Copyright 2026 Crescent Authors. MIT License.
// What the Chromium patches ask while the first pull of a Mac or a Windows computer is under way (first_pull_policy.h; mac_sync.h: PullPending): is the pull screen the only thing to show? While it is, NO browser window shows
// (the windows of the Hub's Profiles exist, hidden), and everything that would have made one is queued instead and delivered once, in order, into the window that is revealed
// (first_pull_policy.h: Queue):
//   - Chromium's original startup requests (the command line's pages, a file, the first-run pages): FirstPullKeepStartup, called where the first-run flow drops them (kept only by the pull that owns the
//     continuation, and put FIRST: it was asked before anything the person opened during setup);
//   - a link or a file another app opens (macOS openURLs): FirstPullQueueUrl;
//   - a notification's "settings": FirstPullQueueNotificationSettings;
//   - the Dock icon and the main menu: FirstPullSwallowActivation / FirstPullSwallowCommand;
//   - and the show paths themselves (BrowserView::Show): FirstPullHoldsWindow.
// On Windows there is no Dock, main menu or openURLs: a link another app opens there is a second start, which comes back to the first-run window (FirstRunService::OpenFirstRunIfNeeded) and is kept as a startup
// request is.
// Implemented in mac_sync.cc (macOS and Windows: every call site is under BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN), or in a macOS file).
#ifndef CRESCENT_FIRST_PULL_GATE_H_
#define CRESCENT_FIRST_PULL_GATE_H_

#include <vector>

class BrowserWindowInterface;
class GURL;
class Profile;
namespace base {
class CommandLine;
class FilePath;
}  // namespace base

namespace crescent {

// The pull screen is up (the record says pending): the first-run flow is not finished.
bool FirstPullPending();
// No browser window may show: the pull is pending and its first-run flow is open, or it is done and its window is not revealed yet. A pending record with no flow holds nothing.
bool FirstPullHoldsWindows();
// BrowserView::Show / ShowInactive: whether `browser`'s window must stay hidden now. A normal window of a regular Profile only (a sign-in window the pull screen opens, a private or Guest window and the
// picker are not held).
bool FirstPullHoldsWindow(const BrowserWindowInterface* browser);
// A page another app asks this browser to open (a link, a file): true when it was queued (the caller opens nothing). `profile` is the Profile the request named (nullptr: none): its destination is kept.
bool FirstPullQueueUrl(const GURL& url, bool untrusted_launch, Profile* profile);
// "Notification settings" from a notification: true when it was queued.
bool FirstPullQueueNotificationSettings();
// The Dock icon was clicked: true when it was swallowed (return NO to AppKit: nothing more to do). Nothing is shown, and the revealed window is the answer.
bool FirstPullSwallowActivation();
// A main menu command while the windows are held: true when it was swallowed (New Tab and New Window are queued as one tab). Quit and the task manager are never swallowed.
bool FirstPullSwallowCommand(int command);
// The first-run flow (first_run_flow.cc, a target that has no sync headers) asks these three; they are MacSync::PullHoldsClose, TakeRevealOwed and PullReveal.
bool FirstPullHoldsClose();
bool FirstPullTakeRevealOwed();
void FirstPullReveal();
// The first-run flow ended without its own continuation (a successful reveal): Chromium's original startup request is kept for the reveal. `first_run_urls` are the first-run pages.
void FirstPullKeepStartup(const base::CommandLine& command_line, const base::FilePath& cur_dir, Profile* profile, const std::vector<GURL>& first_run_urls);

}  // namespace crescent

#endif  // CRESCENT_FIRST_PULL_GATE_H_
