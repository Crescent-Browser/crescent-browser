// Copyright 2026 Crescent Authors. MIT License.
// Arc-style Profile switching in one window (compiled with the browser view).
#pragma once
#include <memory>
#include <string>

#include "base/functional/callback.h"
#include "build/build_config.h"
#include "ui/gfx/native_ui_types.h"

class BrowserWindowInterface;
class Profile;
namespace base { class FilePath; }
namespace views { class View; }

namespace crescent {

// Chromium ties each window to one Profile. Switching Profile therefore hands
// the window over: the target Profile's window takes the exact frame of
// `from`, comes to the front, and `from` is hidden rather than closed, so its
// pages stay loaded for switching back. A Profile without a window is opened
// (its startup settings restore its session) and then takes over the frame.
// `space_id`, when set, is selected in the target window.
// `done` runs with the window now showing (also when no handoff was needed).
void HandOffToProfile(
    BrowserWindowInterface* from,
    const base::FilePath& profile,
    const std::string& space_id,
    base::OnceCallback<void(BrowserWindowInterface*)> done = {});
// The same, and `settled` runs when the switch is over (the old window hidden) or was dropped before it began: Delete Space on a Profile's last Space waits for it to delete the Space from the Profile the window left.
void HandOffToProfileSettled(
    BrowserWindowInterface* from,
    const base::FilePath& profile,
    const std::string& space_id,
    base::OnceCallback<void(BrowserWindowInterface*)> done,
    base::OnceClosure settled);
// Work that must not be in the way of a switch's first frame (an imported Space's pins being made, for one): when a switch to
// `window` is under way and has not presented yet, `task` is kept and posted a moment after it has (or after it is dropped), and
// this returns true. Otherwise it returns false and nothing is kept: the caller runs the work itself.
bool RunAfterSwitchPresented(BrowserWindowInterface* window, base::OnceClosure task);
// A deliberate footer selection carries one incoming slide to the shown window.
void SelectSpaceFromIcon(BrowserWindowInterface* from, const base::FilePath& profile,
                         const std::string& space_id);
void CancelSpaceIconSlide(BrowserWindowInterface* window);

// The same handoff to a known window (for example, a Library Space card). `settled`: as in HandOffToProfileSettled. `apply` runs with the target once it has the place and the size of `from`,
// before `from` goes.
void HandOffToWindow(BrowserWindowInterface* from, BrowserWindowInterface* target, base::OnceClosure settled = {}, base::OnceCallback<void(BrowserWindowInterface*)> apply = {});
// Shows a window a Profile switch hid when no window can hand over to it (the
// one in front is private, say), and records it as shown, so the next launch
// doesn't hide it again.
void ShowHandedOffWindow(BrowserWindowInterface* window);

// Whether a hand-off hid `browser` (it is hidden now, and marked as one that was): it no longer shows what it showed.
bool IsHiddenByHandOff(BrowserWindowInterface* browser);

#if !BUILDFLAG(IS_MAC)
// Whether, `closing` gone, only windows a Profile switch hid would be left, in a browser that is not on its way out.
bool OnlyHiddenWindowsWouldBeLeft(BrowserWindowInterface* closing);
// Closing `closing` would leave only windows a Profile switch hid: a browser that runs with nothing on screen (on a Mac the Dock brings a window back). True: the browser quits as with Exit, once
// this call is over, and the window stays until then; every Profile's windows are in its session, and the next start shows the one in front.
// False for a popup, which quits nothing (BringWindowBackFor); Little Crescent's window is not one of those.
bool QuitsInsteadOfClosing(BrowserWindowInterface* closing);
// `closing` is closing now, nothing asks any more. If it is a popup and the last window on screen, a hidden window takes its place: one of its Profile, or else the one used last.
void BringWindowBackFor(BrowserWindowInterface* closing);
#endif

// The first pull of a Mac that joined a Hub (first_pull_policy.h): a regular browser window of `profile` that is created and never shown, so that the Profile can be read and filled while the
// pull screen is the only thing on screen. It carries one new tab page and is marked as a handed-off window, so that a restart restores it hidden. Null when none could be made: the browser is asked first
// (GetBrowserWindowCreationStatusForProfile), so shutdown, forced private browsing, a policy that forbids browser windows and a Profile being deleted give null, never a crash.
BrowserWindowInterface* CreateNeverShownWindow(Profile* profile);
// Whether CreateNeverShownWindow may make a window for `profile` now (false: defer it and say why on the pull screen).
bool NeverShownWindowAllowed(Profile* profile);
// Whether the Profile in `path` had a window before: its saved tabs are on disk (Chromium's session files, plain or encrypted). Blocking. A window made for such a Profile would stand in place of its tabs.
bool HadAWindowOnDisk(const base::FilePath& path);
// Opens the Profile in `path` with a window that is never shown, unless it has a window or had one before. Answers later, or at once.
enum class NeverShown { kMade, kNotNeeded, kFailed };
void GiveNeverShownWindow(const base::FilePath& path, base::OnceCallback<void(NeverShown)> done);
// At the reveal: `window` is shown (as ShowHandedOffWindow does), or stays hidden and is marked handed off, as after a Space switch.
void RevealPreparedWindow(BrowserWindowInterface* window);
void KeepPreparedWindowHidden(BrowserWindowInterface* window);

// One step through every Space of every Profile, in the footer switcher's
// order. Steps within a Profile switch Space; steps across Profiles hand the
// window over. Past the last stop it wraps to the first (and back) when there
// are more than two; otherwise CanStepSpace is false at either end.
bool CanStepSpace(BrowserWindowInterface* from, int direction);
void StepSpace(BrowserWindowInterface* from, int direction);

// How the sidebar's pager of `window` stands: whether its lists slide, and how many wheel ticks have had to wait for that so far.
struct SpaceSlideState {
  bool sliding = false;
  int queued = 0;
};
SpaceSlideState SpaceSlideStateForTesting(BrowserWindowInterface* window);

// A layout-ignored, event-transparent child of the sidebar: the Space pager. A
// horizontal two-finger swipe (or horizontal wheel scroll) over the sidebar
// moves the Space's content with the fingers and settles on Arc's curve,
// stepping one Space (space_pager_policy.h).
std::unique_ptr<views::View> CreateSidebarSwipe(BrowserWindowInterface* browser);

#if BUILDFLAG(IS_WIN)
// What a switch needs and the views layer does not say (input_state_win.cc).
// Whether `window` is minimized and would un-minimize to maximized.
bool IsMinimizedFromMaximized(gfx::NativeWindow window);
// Keeps `window` off the screen while its state changes, or gives it back.
void SetWindowCloaked(gfx::NativeWindow window, bool cloaked);
// Puts `window` just behind `other`, or behind the window in use if there is none or it is kept on top, activating neither. `window` never becomes one that
// stays on top, whatever it goes behind.
void StackWindowBehind(gfx::NativeWindow window, gfx::NativeWindow other);
// Shows `browser` behind the browser window the person is in, which stays active. (BrowserWindow::ShowInactive alone puts it on top of that one.)
void ShowBehindFrontWindow(BrowserWindowInterface* browser);
// Whether the window in front belongs to this process.
bool IsForegroundApp();
#endif

}  // namespace crescent
