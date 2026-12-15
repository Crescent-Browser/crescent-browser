# The Snoozed entry in the tab strip (tabs on top): live checks (2026-12-02)

Three rounds. **Round 3** (a narrow review of 85f5d65, which blocked on one regression of round 2) comes first; its screens are in `evidence/` (`before-fix-…` and `after-fix-…` and the others named below). **Round 2** (the owner's answers and the review of e54e542) follows, and its screens are the ones in this folder (`01` to `10`, and the rest of `evidence/`); the screens of round 1 were replaced, because they show the old rows. **Round 1** follows, as it was, less the links to those screens.

## Round 3

Set-up as in round 1 (below): packaged `.dev` copies (no `--qa`), a scratch `--user-data-dir`, mock Keychain, `--force-renderer-accessibility`, the offline rule, the test pasteboard (it said "installed" for each browser process before anything was driven), the in-process driver and Cua; a synthetic Work Profile (Spaces Work and Home) and loopback pages; Full Keyboard Access faked inside the test copy for the keyboard checks. **Before the change** is the round-2 package (85f5d65), which was kept for it; **after** is the package of the final sources. One run of each, by hand; nothing here is a statistic.

| Check | Result |
| --- | --- |
| **The blocking regression, before.** Vertical tabs; two windows A and B of one Profile, one pin asleep (1 h) that both hold; the All Snoozed page open in A; B brought to the front and the pin's reminder changed there (Snooze Again ▸ In 3 hours): A's row says "3h left" (B's copy won the tie); B closed; in A the row's menu reads "Wake Now (disabled), Remind Me (disabled), Show in Space (disabled), Unpin (disabled)", and pressing the row does nothing (tried in a later step, more than 20 s after the close: `evidence/before-fix-panel-row-press-does-nothing-after-other-window-closed.png`, the Snoozed list is still there and the row has not gone anywhere) | reproduced |
| **… after, a first fix** (the same list now takes the pins of the look): 3.5 s after B closed the commands were still disabled; 25 s later (one 20 second look) they were enabled. So the replacing worked, but a window closing did not make the page look again; it waited for the tick | partly: led to the next line |
| **… after, the final sources** (the panel and the card also look when a window closes, `OnBrowserClosed`): the same sequence; the row's menu read "Wake Now, Remind Me, Show in Space, Unpin" (all enabled) at the first poll, 1 s after B closed, and at each of the next five; Wake Now woke the pin in A (the page says "Nothing is snoozed", the Tax form page shows: `evidence/after-fix-wake-now-works-after-the-other-window-closed.png`) | pass |
| The card (tabs on top) in the same sequence | **not driven**: the card closes when its window leaves the front, so a card in A cannot see B come to the front and its copy win. It is the same view class and the same look; the smoke's model has the sequence for the shared list |
| The row press (not Wake Now) after the window closed, on the final package | **not driven** separately: its target is read from the same list at press time as the menu's; the baseline shows the press dead |
| **Keyboard focus on the wake button, before.** A kept card of two rows (Tab from the entry): the ring on the first row (slashed alarm), Tab: the ring on its wake button, Tab: the ring on the second row, and the first row still shows the slashed alarm, with its time hidden (`evidence/before-fix-previous-row-keeps-the-slashed-alarm.png`) | reproduced |
| … after: the same keys: the ring on the second row, and the first row back to "59m" with the alarm clock (`evidence/keyboard-previous-row-returns-to-its-time.png`); the focus on the wake button as before | pass |
| **Right click on the wake button, before:** the pointer on the 28 px button of the first row, right click: no menu (the driver: "no menu is open"); the same click on the row's title opened the row menu | reproduced |
| … after: right click on the button opens the row menu (Wake Now, Remind Me ▸, Show in Space, Unpin: `evidence/right-click-on-the-wake-button-opens-the-row-menu.png`) | pass |
| Taking the keyboard to the wake button on a platform where Chromium's buttons are in the tab order | **not driven** (this computer's buttons take the keyboard only with Full Keyboard Access, which the check faked): the explicit "accessible only" setting was taken off, so the platform's own default applies |
| A window that loses its writable Spaces registry while its entry stands: the entry and its card shut down | **not driven**: it needs a Profile whose registry stops being writable or is emptied while a window is open, which nothing in the test copy does. The rule (`SnoozedTabStaysArmed`) and its checks are the smoke's; the shutdown itself is the code's (`SnoozedTabEntry::ShutDown`) |

What the live checks found this round: the three defects above reproduced on the round-2 package before the change, and the first fix of the first one was not enough (it waited for the tick). Harness notes: Cua's `right_click` on a sidebar row of a window just brought to the front said it could not resolve a centre, and the menu opened all the same; a pinned tab's tab menu sometimes had to be asked for twice before its "Snooze" item answered.

## Round 2

Set-up as in round 1 (below): packaged `.dev` copies from `tools/package-macos-dev.py` (no `--qa`), a scratch `--user-data-dir`, mock Keychain, `--force-renderer-accessibility`, the offline rule `MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost`, `download.default_directory` set before the first launch, the test pasteboard (its log said "installed" for the browser's process before anything was driven and had no other line; the scratch downloads folders stayed empty), the in-process driver and Cua; two synthetic Profiles ("Work Profile": Spaces Work and Home; "Personal Profile") and loopback pages. The copy loads nothing from the build folder (checked in round 1 with the same packaging). Screens `01` to `10` and the evidence images were taken on the final build, except the narrow-window and right-to-left images, which were taken on the build just before it (the same layout code; the only difference was a temporary debug log, since removed).

| Check | Result |
| --- | --- |
| Nothing asleep: no entry (`01-…`) | pass |
| The entry: Lucide's alarm clock in the theme's accent, "Snoozed", and "4 · 59m" in a pill (`02-…`); VoiceOver name "Snoozed, 4 pages sleeping, first wakes in 59 minutes", "Snoozed, 1 page sleeping, wakes in 12 hours" for one, "…first wakes in 11 hours", "…wakes in 4 days" (read from the tree). It follows the minute: 59m, 58m, 57m … on successive looks, and the count and the first wake after each snooze, wake and restart | pass |
| The card: each row has the alarm clock and the time left in the accent (`03-…`); the pointer on a row (here Mortgage) shows the alarm clock with a slash in place of them (`04-…`, `evidence/card-struck-alarm-under-pointer.png` with the pointer on the slashed icon itself: it takes the accent) | pass |
| Pressing the slashed alarm clock is Wake Now for that pin: Mortgage went, the card closed, the entry said "3 · 59m" and its Space (Home) has the pin back (`05-…`); the same in the sidebar's All Snoozed page (`06-…`, `evidence/sidebar-panel-after-wake-tax-form-gone.png`: Tax form gone, the page stays open) — the same row view, so both | pass |
| Keyboard: Tab in the kept card puts the ring on a row, and that row shows the slashed alarm clock (`evidence/keyboard-focus-on-row-shows-wake-icon-survives-refresh.png`); one more Tab puts the ring on the wake button (`evidence/keyboard-tab-to-wake-button.png`) and Space on it woke the pin (the entry then read "1 page sleeping") | pass |
| A look that finds the same list leaves the rows alone: the ring stayed on the row across two 20-second looks (50 s) | pass |
| The command, tabs on top: the card opens under the entry and stays with the pointer away (`07-…`); with nothing asleep the empty card under the strip's buttons, with the same alarm clock (`09-…`) | pass |
| Row menu on the new rows: Wake Now, Remind Me ▸, Show in Space, Unpin; the card stays open while it is (`10-…`); Wake Now from it | pass |
| Vertical tabs unchanged: the Snoozed section, the alarm button (now Lucide's) and the page (`08-…`, `06-…`) | pass (the section's own rows keep their "⏰ 59m" text chips; they are not the shared row) |
| A private window while pins sleep: no entry (`evidence/private-window-no-entry.png`); the normal window's entry still says "2 pages sleeping, first wakes in 11 hours" | pass; that nothing is built, observed or timed there is the code's (the entry is not made for it), not something this check can see |
| A crowded strip: the full form at 600 px and wider, "Snoozed 1" without the time at 555 px and 540 px, the icon and the count at 520 px and 440 px (`evidence/narrow-window-*.png`) | pass |
| Right-to-left (a forced UI direction): the strip mirrors, the entry stands after the last tab, and the card opens under it toward the middle of the window (`evidence/right-to-left-*.png`) | pass |
| Escape while the pointer rests on the entry, before the card opens: no card (1.6 s later); the pointer away and back: it opens; another window brought to the front during the hover delay: no card | pass |
| Space and Return with a modifier | **not driven**: the driver's key events reach the view with no modifier flags (a temporary log showed `flags=0` for an Option+Space), so a modified press cannot be made. The rule is the smoke's (`SnoozedEntryKeyPresses`, `SnoozedEntrySpaceReleaseClicks`, each with a mutation) and the code's (`GetKeyClickActionForEvent`, `OnKeyPressed`, `OnKeyReleased`). On this computer Space clicks on its press |
| "Show in Space" for a pin moved to another Space while the row's menu is open | **not driven** (needs a second actor while a native menu tracks); the Space is looked up when the action runs, and the pure model of that sequence is in the smoke |
| A real pointer, VoiceOver spoken, touch, light themes and the system dark mode (only the Prism default), more than six rows, Custom… | not driven |

What the live checks found this round: no fault in the product that the checks above show. What they found was in the harness: the in-process driver's key events reach the view with no modifier flags, and its keyboard focus is order-sensitive (a key sent after several mouse presses did not always reach the entry; every keyboard check above ran on a fresh start or right after a focus the driver had just asked for). A temporary log of the key events, used to learn this, was removed before the final build. On this computer Space presses a button at its press, not at its release; the release rule (`SnoozedEntrySpaceReleaseClicks`) is for the platforms where it is the release, and is the smoke's.

## Round 1

What was run: `.dev` copies packaged from the built tree with `tools/package-macos-dev.py` (no `--qa`; bundle id `com.crescentbrowser.macos.dev`, one copy per build, in a folder outside the repository), each started by a script that sets the environment for that one child process (nothing went through `nohup` or `env`), with a scratch `--user-data-dir`, `--use-mock-keychain`, `--force-renderer-accessibility`, `--disable-features=MacAppCodeSignClone,SystemNotifications,RemoteCoreAnimationAPI`, `--test-type` (only so the flag bar does not cover the captures), the offline rule `--host-resolver-rules="MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost"`, and `download.default_directory` and `savefile.default_directory` set in both scratch Profiles before the first launch. The test pasteboard (`tools/mac-test-pasteboard.m`) logged "installed" for the browser's process before anything was driven; its log had no other line (no copy or paste), the scratch downloads folders stayed empty (no download or Save panel appeared). Two synthetic Profiles ("Work Profile": Spaces Work and Home; "Personal Profile": Personal and Travel) and loopback pages (Tax form, Budget, Recipe, Mortgage, Gym plan, Trip plan, Notes). Pins were made and snoozed from the tab menu ("Snooze" in the tab menu, "Remind Me" in the card's row menu, the panel's existing words). Driven with Cua (accessibility presses, menus) and, for the pointer and the keyboard, the in-process driver of earlier rounds (it posts events inside the test copy only; the real pointer never moved and no system input was sent). The loopback fixture server only ever saw this computer; no real network.

The packaged copy loads nothing from the build folder: across the 12 processes of the copy, 0 open files and 0 mapped regions were under the build tree.

Builds: the code changed in small steps while checking, and each step's copy was packaged anew. Screens 02 to 06 and the evidence images were taken on the build with the pin-change hook, the tab observer and the pointer reconcile; the three faults found after that (below) were fixed in the next two builds and the checks they touch were run again on them; the last small change (three rules moved into the policy header with checks of their own, same behaviour) was checked once more on the final build, see "Final build".

| Check | Result |
| --- | --- |
| Nothing asleep, tabs on top: no entry, the strip as before. Baseline: the same copy before any pin slept, and the previous round's note: "View All Snoozed" showed nothing at all with tabs on top | pass |
| Pins sleep (Tax form 1 h, Budget tomorrow, Mortgage 3 h in Home, Trip plan next week in the Personal Profile's window): the entry stands right after the last tab, before the + button, "⏰ Snoozed 4"; VoiceOver name "Snoozed, 4 pages sleeping", a button | pass |
| The count follows the pins: 4, then 3 (Wake Now), 2 (a row pressed, a pin woken), 1 (Unpin), none (Wake Now of the last one): the entry is gone and the + button is back where it was | pass |
| How soon it follows. Baseline (first build): a snooze or wake showed after the 20 second look, and after a restart the entry came at the same look. Fixed: a pin change (`NotifyPinChanged`) and the window's tab changes look again within 0.3 s; the first capture after the action (a few seconds, the capture lags) showed the new count every time; after a restart the entry was there at the first look after the session came back (within 12 s of the process start, startup included) | pass after the fix |
| Hover: the pointer rests on the entry: not open at 0.2 s, open at 0.8 s; the card shows under the entry, left-aligned to it when it is in the left half of the window and right-aligned when in the right half | pass |
| The card lists the same rows as the All Snoozed panel, soonest first (57m, 3h, 16h, 5d), "Work Profile · Work", "Work Profile · Home", "Personal Profile · Personal"; after Remind Me ▸ Tomorrow on Mortgage it is level with Budget at 16h and sorts after it by title; the note "Profiles with no window open on this computer are not listed." shows only while a Profile has no window | pass |
| Leave: from the card to the page: still open 0.25 s later, gone by 1.25 s; from the entry across the gap onto the card: stays; pointer resting on the card 1.6 s: stays | pass (first build: the card did not count the pointer on its rows; fixed with `SetNotifyEnterExitOnChild`; and the pointer is also read every 100 ms while a hover card is open, so a leave no event reported cannot keep it open) |
| Press (a click) on the entry: the card opens at once and stays with the pointer away 2.2 s; a second press closes it; a press on the page, or on another tab, closes a kept card | pass |
| Escape closes a kept card (it has the keyboard) and a hover card (the window's key monitor); with the pointer resting on the entry, Escape before the card opened cancels the opening | pass (the last one in the smoke only) |
| The window loses its place in front (another window, a private one, came to the front): the open card closes | pass |
| Row actions close the card: a row pressed, Wake Now, Remind Me ▸ a time, Show in Space, Unpin, each | pass |
| Row press: the Space opens on the page and it wakes (Tax form, same Profile); for another Profile's pin (Trip plan from the Work Profile's window) the Personal Profile's window takes over and the page opens woken. The window that handed over is hidden: the panel's existing hand-off, unchanged | pass |
| Row menu (right-click): Wake Now, Remind Me ▸ (In 1 hour, In 3 hours, Tomorrow, Next week, Custom…), Show in Space, Unpin; no Delete. Remind Me ▸ Tomorrow moved the row; Show in Space went to the Space and left all 4 asleep (the Space made its Start page); Wake Now and Unpin took the row out | pass; Custom… not driven (it opens a dialog) |
| A row's menu open keeps the card: still open 3.5 s after the menu opened with the pointer on the menu | pass |
| The command "View All Snoozed", typed into the command bar, tabs on top: the card opens under the entry and stays with the pointer away. Baseline: nothing visible | pass |
| The same command with nothing asleep: the card opens under the strip's buttons with the panel's empty message "Nothing is snoozed / Pins you snooze with Remind Me wait here until they wake."; Escape closes it. The choice made: the card, not a toast (the toast infrastructure has no alarm icon and the empty message already exists) | pass |
| Private window while pins sleep in a normal window: no entry in it; the normal window's entry still says "1 page sleeping" | pass |
| Vertical tabs, the sidebar's Snoozed section, its alarm button and the Library's All Snoozed page: unchanged. Fault found here: with vertical tabs the horizontal strip still exists, unseen, with its entry, and the alarm button, the Space menu's item and the command opened the card instead of the panel (the card hung under the sidebar). Fixed (the card opens only where its strip is drawn; the rule is `SnoozedSurfaceFor`); rechecked on the next build: the panel opens, no card | pass after the fix |
| Back to tabs on top after the vertical layout: the entry is there again with the right count | pass |
| A normal tab's behaviour and counts: the Tab menu lists the page tabs and no "Snoozed"; the strip's accessibility tree has the page tabs as radio buttons and the entry as a button (not a tab); the entry has no close button and is not a tab-switch target by construction (it is not in the tab model) | partly driven: Cmd+1..9, tab search, Close Other Tabs and the tab switcher were not driven, they read the tab model |
| Keyboard (Full Keyboard Access faked inside the test copy, the system setting untouched): Return opens the card (first build: it did not, a Chromium button takes only Space on this computer; fixed), Space opens it, a focus ring shows on the entry, the kept card takes the keyboard, Tab walks its controls (the row shows its ring), Escape closes it and the keyboard is back on the entry (a second Return opened it again; before the fix it did not) | pass after the fixes |
| Restart: sleeping pins come back asleep and the entry returns | pass |

Final build: the build after the rules were moved into the policy header (same logic, called from the view); its packaged copy is the one the split-close smoke ran on (60 of 60 cases). Re-run on it, see "Final build" below.

Not driven (needs what this run did not have): VoiceOver itself (the names were read from the tree, not spoken); a real pointer and touch (every pointer event was posted inside the test copy, and the pointer read every 100 ms is the one the driver reports); light themes and dark mode of the system (only the Prism default); right-to-left layout; a crowded strip (many tabs shrinking toward their minimum next to the entry, and the window's minimum width the entry adds to); the window-drag area next to the entry; more than six rows (the card then scrolls); a pin that comes due while the card is open; two windows of one Profile; Custom…; Cmd+1..9, tab search, Close Other Tabs and the tab switcher.

Seen and left as it is: in a Space whose pins all sleep the Space shows its Start page, but the strip drew no tab for it and the entry (like the + button) stood where the tabs of the other Space end. Not looked into, not changed; it belongs to the existing strip, not to the entry.

## Final build (packaged from the last `chrome` build, the sources of the last commit)

Same set-up, a new copy, the same scratch Profile (its two pins asleep).

| Check | Result |
| --- | --- |
| The entry is there after the start: "Snoozed, 2 pages sleeping" (read from the tree, within 14 s of the start, startup included) | pass |
| Hover: not open at 0.2 s, open at 1.0 s; Escape closes a hover card; moved away and back it opens again; closes between 0.25 s and 1.25 s after the pointer left | pass |
| A press keeps the card with the pointer away 1.5 s; a second press closes it | pass |
| Keyboard (on a fresh start, Full Keyboard Access faked in the test copy): Return opens the card, Escape closes it, Return again opens it (the keyboard came back to the entry) | pass (the harness's keyboard focus is fragile: after several mouse presses its Return did not reach the entry once; on a fresh start the sequence passed every time) |
| The command "View All Snoozed" from the command bar: the card opens and stays with the pointer away; Escape closes it | pass |
| Vertical tabs: the sidebar's alarm button opens the Library's All Snoozed page (its text is there) and no card; back on top | pass |
| Private window: no entry in it; the normal window still reads "2 pages sleeping" | pass |
| The copy loads nothing from the build folder (open files and mappings under the build tree) | 0 and 0, 12 processes |

## What else was run on the final sources

| Run | Result |
| --- | --- |
| `snoozed_tab_smoke` (new) | 87 checks and 537,824 event orders, 0 failures; every rule broken once in the policy, caught each time: 39 of 39 (`mutations.json`) |
| the 35 standalone smoke builds (every target `tools/build-chromium.py` knows except `chrome` and the sync group), built and run | 35 built; 33 exit 0 as run; `import_smoke` (given `fixtures/arc-sidebar.json`: CHROMIUM_IMPORT_PASS) and `browser_import_smoke` (through `tools/test-browser-import.py`: 40 checks, and `tools/test-arc-import-shapes.py`: pass) need their fixtures |
| `tools/chromium-sync-core-smoke.py` | 23 suites, 1,060,998 checks, pass |
| `npm test` | 171 tests, 0 failing |
| the Python tests CI runs (`tests/*_test.py`, `python3 -B`) | 29 passed, 0 failed. Not run: `release_gate_test`, `update_manifest_test`, `filter_list_manifest_test`, `build_release_test` (they make signing keys, as told), and `release_builder_flow_test`, `release_build_number_test`, `release_keys_test` (they use an ephemeral signing key through openssl; left alone on the same ground) |
| `tools/chromium-split-close-smoke.mjs` on the packaged copy | 60 of 60 cases, SPLIT_CLOSE_LIVE_PASS |
| `node tools/check-provenance.mjs` | ok, 369 files |
| `python3 tools/check-index.py` and `--tracked` | clean |
| `tools/export-chromium-patches.py --check` and `tools/apply-chromium-patches.py --check` | nothing to update; the stack is applied |
