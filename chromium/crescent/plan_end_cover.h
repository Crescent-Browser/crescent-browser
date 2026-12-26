// Copyright 2026 Crescent Authors. MIT License.
// The panel over every window of the browser while a Crescent Cloud plan that ended blocks it (plan_end.h), and what the screens of a plan that ends are drawn from. What the panel says and which
// buttons it has are plan_end_text.h's; this lays them out, does what they ask, and keeps the pages behind it out of reach (plan_end_gate.h has the hooks for the rest). Tabs stay alive under
// it and nothing of the person's is closed: when the block ends the panel goes, what it hid comes back and focus returns to where it was. macOS and Windows. UI thread only.
#ifndef CRESCENT_PLAN_END_COVER_H_
#define CRESCENT_PLAN_END_COVER_H_

#include <vector>

#include "build/build_config.h"
#include "crescent/hosted_move.h"
#include "crescent/plan_end_text.h"
#include "ui/gfx/native_ui_types.h"

class GURL;
namespace views {
class Widget;
}  // namespace views

namespace crescent::plan_end {

// After PlanEnd::Start, at the first window: covers the windows there are and each one made from now on, for as long as the browser is blocked. A no-op after the first call.
void StartCover();
// What a screen draws from now: the service's view, the move HostedMove keeps and the dates in the system's format; or the case QA shows (plan_end.h: shown).
Facts ScreenFacts();
hosted_move::MoveFacts MoveFactsOf(const hosted_move::View& view);

// The system's part (plan_end_cover_mac.mm, plan_end_cover_win.cc).
// The window's own close, taken away while it is covered: closing a covered window would close its tabs. macOS greys the red button (Quit stays in the menu bar). A PC has no menu bar to quit
// from, so there the close button and the system menu's Close leave the whole browser instead, every window kept for the next start.
void SetCoveredWindowClose(gfx::NativeWindow window, bool enabled);
// The windows that belong to no other one: the browser's, and those that stand free (Settings, the Library).
std::vector<views::Widget*> FreeWidgets();
// Opens a web page where it can be seen: in the default browser, or, when that is this browser, whose windows are covered, in Safari (a PC: Microsoft Edge).
void OpenOutsideThisBrowser(const GURL& url);
#if BUILDFLAG(IS_WIN)
// A PC's way out of a covered window (SetCoveredWindowClose; Alt+F4). Posted.
void LeaveCoveredBrowser();
#endif

}  // namespace crescent::plan_end

#endif  // CRESCENT_PLAN_END_COVER_H_
