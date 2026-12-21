// Copyright 2026 Crescent Authors. MIT License.
// Notice timing and text, and "Use Both" shortcut routing: pure policies,
// checked without a browser.
#include <iostream>
#include <optional>

#include "base/check.h"
#include "base/check_op.h"
#include "crescent/notice_policy.h"
#include "crescent/use_both_policy.h"

namespace {

using crescent::UseBothContext;
using crescent::UseBothPress;
using crescent::UseBothTracker;
using Route = UseBothTracker::Route;

void Notices() {
  CHECK_EQ(crescent::NoticeDuration(0), base::Milliseconds(2500));
  CHECK_EQ(crescent::NoticeDuration(20), base::Milliseconds(2700));
  CHECK_EQ(crescent::NoticeDuration(40), base::Milliseconds(3900));
  CHECK_EQ(crescent::NoticeDuration(500), base::Seconds(6));
  CHECK(crescent::NoticeDuration(30) < crescent::NoticeDuration(31));
  CHECK(crescent::ZoomNoticeText(110) == u"Zoom 110%");
  CHECK(crescent::PressAgainNoticeText(u"⌘S", u"Show / Hide Sidebar") ==
        u"Press ⌘S again: Show / Hide Sidebar");
  CHECK(crescent::PressAgainNoticeText(u"⌘S", u"") == u"Press ⌘S again");
  std::cout << "NOTICE_POLICY_PASS\n";
}

constexpr int kSidebar = 40000;
constexpr int kFind = 40001;
const UseBothContext kPage{1, 7, 3};

UseBothPress Press(int command, int event_ms, int now_ms, bool repeat = false,
                   UseBothContext context = kPage) {
  const base::TimeTicks zero;
  return {command, zero + base::Milliseconds(event_ms), zero + base::Milliseconds(now_ms),
          repeat, context};
}

void UseBoth() {
  const base::TimeTicks zero;
  {
    // The page keeps the first press; the hint shows after 250 ms; a second
    // press within 2 s runs the command before the page sees it.
    UseBothTracker t;
    CHECK(t.BeforePage(Press(kSidebar, 0, 0)) == Route::kForward);
    CHECK(!t.HintDue(zero + base::Milliseconds(100), kPage));
    CHECK_EQ(*t.HintDue(zero + base::Milliseconds(250), kPage), kSidebar);
    CHECK_EQ(t.HintRemaining(zero + base::Milliseconds(250)), base::Milliseconds(1750));
    CHECK(t.BeforePage(Press(kSidebar, 900, 900)) == Route::kRunNow);
    CHECK(!t.armed());
    // A late return of the first press is dropped, never run twice.
    CHECK(t.ReturnedUnhandled(zero));
    // Only once: a later unrelated return is not dropped.
    CHECK(!t.ReturnedUnhandled(zero));
  }
  {
    // The page lets the first press go: no hint, and the command runs as today.
    UseBothTracker t;
    CHECK(t.BeforePage(Press(kSidebar, 0, 0)) == Route::kForward);
    CHECK(!t.ReturnedUnhandled(zero));
    CHECK(!t.HintDue(zero + base::Milliseconds(300), kPage));
    // The next press starts over instead of pairing with the handled one.
    CHECK(t.BeforePage(Press(kSidebar, 500, 500)) == Route::kForward);
  }
  {
    // Too late, another command, another page, entry or focus: start over.
    UseBothTracker t;
    t.BeforePage(Press(kSidebar, 0, 0));
    CHECK(t.BeforePage(Press(kSidebar, 2100, 2100)) == Route::kForward);
    CHECK(t.BeforePage(Press(kFind, 2200, 2200)) == Route::kForward);
    CHECK(t.BeforePage(Press(kFind, 2300, 2300, false, {2, 7, 3})) == Route::kForward);
    CHECK(t.BeforePage(Press(kFind, 2400, 2400, false, {2, 8, 3})) == Route::kForward);
    CHECK(t.BeforePage(Press(kFind, 2500, 2500, false, {2, 8, 4})) == Route::kForward);
    CHECK(t.BeforePage(Press(kFind, 2600, 2600, false, {2, 8, 4})) == Route::kRunNow);
    // No hint on a page other than the one the key went to.
    t.BeforePage(Press(kFind, 3000, 3000));
    CHECK(!t.HintDue(zero + base::Milliseconds(3300), {9, 9, 9}));
    t.Reset();
    CHECK(!t.HintDue(zero + base::Milliseconds(3300), kPage));
  }
  {
    // Auto-repeat neither arms nor fires.
    UseBothTracker t;
    CHECK(t.BeforePage(Press(kSidebar, 0, 0, true)) == Route::kForward);
    CHECK(!t.armed());
    t.BeforePage(Press(kSidebar, 0, 0));
    CHECK(t.BeforePage(Press(kSidebar, 30, 30, true)) == Route::kForward);
    CHECK(t.armed());
    // The same event seen twice is not a second press.
    CHECK(t.BeforePage(Press(kSidebar, 0, 40)) == Route::kForward);
  }
  CHECK(crescent::ParseShortcutPriority("both") == crescent::ShortcutPriority::kBoth);
  CHECK(crescent::ParseShortcutPriority("website") == crescent::ShortcutPriority::kWebsite);
  CHECK(crescent::ParseShortcutPriority("browser") == crescent::ShortcutPriority::kBrowser);
  CHECK(!crescent::ParseShortcutPriority("page"));
  // A line of keybindings.toml says who gets its key, except where the browser claims the command (a Peek's ⌘W), outside ordinary windows and in
  // fullscreen. Without a line the rule is the browser's own.
  using Priority = crescent::ShortcutPriority;
  using crescent::PriorityWithLine;
  CHECK(PriorityWithLine(Priority::kBrowser, Priority::kBoth, true, false, false) == Priority::kBoth);
  CHECK(PriorityWithLine(Priority::kWebsite, Priority::kBrowser, true, false, false) == Priority::kBrowser);
  CHECK(PriorityWithLine(Priority::kBrowser, Priority::kBoth, true, false, true) == Priority::kBrowser);
  CHECK(PriorityWithLine(Priority::kBrowser, Priority::kWebsite, true, false, true) == Priority::kBrowser);
  CHECK(PriorityWithLine(Priority::kWebsite, Priority::kBoth, false, false, false) == Priority::kWebsite);
  CHECK(PriorityWithLine(Priority::kWebsite, Priority::kBoth, true, true, false) == Priority::kWebsite);
  CHECK(PriorityWithLine(Priority::kBoth, std::nullopt, true, false, false) == Priority::kBoth);
  std::cout << "USE_BOTH_ROUTING_PASS\n";
}

}  // namespace

// Whether a command's key is the browser's before the page sees it: the person's choice, else the command's default.
void ReservedKeys() {
  using crescent::ReservedByChoiceOrDefault;
  using crescent::ShortcutPriority;
  // (chosen, defaults to use both, browser first by default, docked DevTools has the focus, the command can run now)
  // A command that is browser first by default (Pin, the sidebar) reserves its key, and one that defaults to use both (Find, Print) does not.
  CHECK(ReservedByChoiceOrDefault(std::nullopt, false, true, false, true) == true);
  CHECK(ReservedByChoiceOrDefault(std::nullopt, true, false, false, true) == false);
  // Not a command of either kind: nothing here says, so Chromium's own reserved-key rule decides.
  CHECK(!ReservedByChoiceOrDefault(std::nullopt, false, false, false, true).has_value());
  // Docked DevTools has the focus (Cmd+S in Sources is its own): the page's, as it was before the default. A command that cannot run now (Cmd+S with tabs on
  // top, Capture without a page) leaves its key to the page too.
  CHECK(ReservedByChoiceOrDefault(std::nullopt, false, true, true, true) == false);
  CHECK(ReservedByChoiceOrDefault(std::nullopt, false, true, false, false) == false);
  // The person's choice wins over any default, DevTools focus and "cannot run" included: website first or use both gives the key back to the page (Sheets' Fill
  // down on Cmd+D), browser first reserves one that defaults the other way (Find).
  for (const bool browser_first : {false, true}) {
    for (const bool devtools : {false, true}) {
      for (const bool can_run : {false, true}) {
        CHECK(ReservedByChoiceOrDefault(ShortcutPriority::kWebsite, false, browser_first, devtools, can_run) == false);
        CHECK(ReservedByChoiceOrDefault(ShortcutPriority::kBoth, false, browser_first, devtools, can_run) == false);
        CHECK(ReservedByChoiceOrDefault(ShortcutPriority::kBrowser, false, browser_first, devtools, can_run) == true);
      }
    }
  }
  CHECK(ReservedByChoiceOrDefault(ShortcutPriority::kBrowser, /*use_both=*/true, false, false, true) == true);
  CHECK(ReservedByChoiceOrDefault(ShortcutPriority::kWebsite, /*use_both=*/true, false, false, true) == false);
  std::cout << "RESERVED_KEYS_PASS\n";
}

int main() {
  Notices();
  ReservedKeys();
  UseBoth();
  return 0;
}
