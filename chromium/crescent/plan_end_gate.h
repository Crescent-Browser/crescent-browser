// Copyright 2026 Crescent Authors. MIT License.
// What the Chromium patches ask while a Crescent Cloud plan that ended blocks the browser (plan_end.h: View::block): the windows are covered by a panel (plan_end_cover.h) and nothing may
// reach the pages behind it. Each is one hook:
//   - a command of a window (the menus, a shortcut, a button): CommandBlocked, at the top of BrowserCommandController::IsCommandEnabled, so that it is greyed out and not run;
//   - a key equivalent in a window (an extension's shortcut too): Blocked, at the top of ChromeCommandDispatcherDelegate's prePerformKeyEquivalent, which then leaves it to the main menu;
//   - a main menu or Dock menu command, which may go to no window at all: SwallowAppCommand, in the app controller's commandDispatch:;
//   - a click on the frame: CoverHitTest, at the top of BrowserView::NonClientHitTest, so that the covered window still drags by the panel;
//   - Windows, the frame's own close button, which closes a window without a window message: LeaveInsteadOfClose, in both frames' buttons;
//   - a link dropped on the frame: Blocked, in BrowserRootView's CanDrop and GetDropCallback;
//   - Windows, an extension's shortcut: Blocked, in ExtensionKeybindingRegistryViews::CanHandleAccelerators;
//   - a navigation a menu asks of a page that is already open (History, Bookmarks): AddBlockThrottle, beside the other navigation throttles.
// Links from other apps wait by another way (quick_window.cc), and Settings does not open (settings_view.cc). Implemented in plan_end_cover.cc (macOS and Windows). UI thread only.
#ifndef CRESCENT_PLAN_END_GATE_H_
#define CRESCENT_PLAN_END_GATE_H_

class BrowserView;
namespace content {
class NavigationThrottleRegistry;
}  // namespace content
namespace gfx {
class Point;
}  // namespace gfx

namespace crescent::plan_end {

// The browser is blocked now.
bool Blocked();
// Blocked, and `command` is not one a covered window still does (quit, minimise, zoom, full screen).
bool CommandBlocked(int command);
// A main menu command while blocked: true when nothing is to be done with it. A new window may still be asked for when there is none: it is covered from its first frame.
bool SwallowAppCommand(int command);
// The hit test of a covered window at `point` (widget coordinates): over a control of the panel, or a place to drag the window by. HTNOWHERE when the window is not covered.
int CoverHitTest(BrowserView* view, const gfx::Point& point);
void AddBlockThrottle(content::NavigationThrottleRegistry& registry);
// Windows only: true when a close button leaves the whole browser, every window kept for the next start, in place of closing its window (plan_end_cover.h: SetCoveredWindowClose).
bool LeaveInsteadOfClose();

}  // namespace crescent::plan_end

#endif  // CRESCENT_PLAN_END_GATE_H_
