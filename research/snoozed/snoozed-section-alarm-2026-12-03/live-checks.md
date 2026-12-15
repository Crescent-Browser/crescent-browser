# Sidebar Snoozed section, 2026-12-03

The development app for each run was packaged ad hoc from Chromium 160.0.8171.0. The test harness launched it with a scratch Profile, a mock keychain, renderer accessibility, a private pasteboard, the offline resolver rule, system notifications and code-sign cloning disabled, and download and Save locations seeded before launch. The fixture served four synthetic pages on loopback. It put three pins in the Reading folder of a stopped scratch session, including one with an expired reminder. The first round set the other two reminders from the native pin menus. The review follow-up seeded both reminders in stopped synthetic sessions so each surface started with the same two sleeping pins.

## First-round interactions

| Interaction | Observed result |
| --- | --- |
| Snooze Field notes for one hour and Reading list for three hours | Both appeared in wake order with an alarm, a time and Reading underneath. The accessibility names included “snoozed” and the remaining time. |
| Move the process-local pointer onto Field notes | The slashed alarm replaced its clock and time. Reading list kept its clock and time. The first row exposed a child button named “Wake now”. It still exposed that button with the pointer stationary when the time changed from 58m to 57m. |
| Press the child through accessibility | Field notes left Snoozed and returned to Reading. Reading list stayed asleep. Project board remained the displayed page. |
| Collapse and expand the header with one pin sleeping | The header retained its count and All Snoozed button. The sleeping row disappeared and reappeared. |
| Press the Reading list row itself | Its page became the window title, its pin returned to Reading and its snooze cleared. |
| Focus a sleeping row, then send Tab | The focused view became the button named “Wake now”. With the pointer away, the native focus manager still identified that button when the row name changed from 57m to 56m. Space woke Field notes and left Reading list displayed. In a separate run Return woke Field notes and left Sketch review displayed. Full Keyboard Access was enabled in the test window’s focus manager. |
| Right-click the slashed button | A process-local right-click at the center of the focused 28 px wake button opened the row menu on the final build. Its “Wake Now” menu item was visible in the accessibility tree. Pressing that item returned Field notes to Reading and kept Sketch review displayed. |
| Open Sketch review, whose reminder was already due | Its folder row showed the clock and “Due”. Pressing it displayed Sketch review and cleared the due badge. The clock transition at a real deadline was not timed. |

The first-round package initially lost the wake button on a countdown rebuild under the pointer. The countdown correction rechecks hover after layout and restores focus to the same sleeping pin or its button across that rebuild. Down sent to the focused wake button left focus there. Physical arrow traversal through the rest of the sidebar, VoiceOver speech, touch and other platforms were not driven. Sidebar arrow policy passed its standalone smoke.

WindowServer returned transparent window captures. The three PNGs are crops painted by Chromium from the running app’s native Views, using the widget’s toolbar color as the backing. They show the actual section and folder rows. Whole-window composition and the focus ring were not verified from those images.

No macOS permission or keychain prompt was observed. An early capture helper attempted to paint below Chromium’s paint root, which terminated the test process. The scratch session was restored with Chromium’s “Restore pages?” dialog, and the corrected helper painted from the native paint root. In a separate discarded setup attempt Chromium interpreted a keyboard-mode argument as the numeric address `0.0.0.3`. That test process was stopped and the preceding loopback-only scratch session restored. No successful connection to that address was observed. Subsequent GUI runs also directed non-loopback requests to a loopback proxy.

## Keyboard on the final package

Each surface started with a fresh scratch Profile containing Field notes (45 minutes), Reading list (three hours), the already-due Sketch review and the open Project board page. The driver opened All Snoozed and the top-tabs card through their native accessibility actions. In each window it enabled Full Keyboard Access in Chromium’s focus manager, focused the named row, and sent process-local AppKit Tab, Return and Space key-down and key-up events. Before each activation it verified that the focused native view was a `SleepingWakeButton` named “Wake now”.

| Surface | Return | Space |
| --- | --- | --- |
| Sidebar Snoozed section | Field notes left Snoozed and returned to Reading. Reading list remained asleep. | Reading list also returned to Reading. |
| All Snoozed page | The button kept focus and both sleeping rows remained on the page. | Field notes disappeared. The page stayed open with Reading list as its only sleeping row. |
| Top-tabs Snoozed card | The card stayed open, the button kept focus and the tab entry still reported two sleeping pages. | The card closed and the entry reported one sleeping page. Reopening the card showed Reading list alone. |

The final sidebar retained the slashed clock under a stationary pointer through the change from 45m to 44m. With the pointer away, focus stayed on the button through the next change from 44m to 43m. The three replacement native Views crops show [both sleeping pins](01-two-sleeping-pins.png), [the hovered wake button](02-hover-wake.png) and [Field notes back beside the due pin](03-woken-pin-and-due-pin.png). No macOS prompt was observed during these runs.

## Contrast on the review follow-up

The countdown, “Due”, the clock and all wake-button states use the sidebar row foreground, `kColorTabForegroundInactiveFrameActive`. The countdown uses regular text one size step smaller. The “Due” clock and label have a rounded, opaque frame-color backing. Without it, the highlighted row in Meridian Moss dark with Increase Contrast on measured 4.24618:1 behind “Due”.

The native theme smoke resolved the indicator’s actual color IDs through the Chromium color provider. It checked both gradient endpoints and the row’s hover overlay in both contrast modes. Each cell gives the lowest ratio across the built-in presets in that mode.

| Color scheme | Increase Contrast | Countdown and resting clock | Hovered wake icon | Due pill |
| --- | --- | ---: | ---: | ---: |
| Light | Off | 10.4031:1 | 8.60269:1 | 10.4031:1 |
| Light | On | 10.4031:1 | 6.37804:1 | 10.4031:1 |
| Dark | Off | 8.04873:1 | 6.14394:1 | 8.04873:1 |
| Dark | On | 8.04873:1 | 4.24618:1 | 8.04873:1 |

The countdown and hovered-icon minima occurred on Afterglow Graphite in light mode and Meridian Moss in dark mode. The same thresholds also passed for the custom colors and shuffled looks exercised by the smoke. These measurements cover native color tokens and highlight compositing. They do not sample the display or grain textures.

## Checks

| Run | Result |
| --- | --- |
| Guarded chrome build and packaged app | The ad hoc development package passed strict signature verification for 545 Mach-O files and included 533 component libraries. |
| All Snoozed and Snoozed tab | 107 and 128 checks passed respectively. The tab smoke exercised 537,824 event orders. |
| Theme | 7,752 token checks passed. Color slots, tab appearance, page frame and look history also passed. |
| Mutations | The [mutation record](mutations.json) includes the original eight and three additional compiled mutants. The new checks reject handling Return on the card and page, using the system accent, and allowing the Due background to become translucent. |
| Sidebar policy, workspace registry, pin state, sidebar shortcuts, Archive records, Archive sequences and command bar | All seven passed in the first round. Archive sequences exercised 111,901 cases. |
| Chromium sync core | 23 suites, 1,060,998 checks, zero failures. |
| npm | 172 passed. |
| Packaged split-close | 60/60 on the final package with the Due pill, zero failures. The separate rerun on the countdown-corrected first-round package and the intermediate review build also passed 60/60 each. No macOS prompt was observed. |
| Provenance, index and patch stack | 380 files passed provenance. Both index modes passed. Patch export had no update. All nine patches were already applied. |

The four signing-key tests named in the brief and the full Python suite were excluded from these runs.
