# All Snoozed on the computer: live checks (2026-12-02)

What was run: a `.dev` copy packaged from the built tree with `tools/package-macos-dev.py` (no `--qa`; bundle id `com.crescentbrowser.macos.dev`), launched by hand with a scratch `--user-data-dir`, `--use-mock-keychain`, `--force-renderer-accessibility`, `--disable-features=MacAppCodeSignClone`, `--host-resolver-rules="MAP * ~NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost"`, `download.default_directory` set in both Profiles before the first launch (no download or Save/Export panel was used; the scratch downloads folder stayed empty) and the test pasteboard (`tools/mac-test-pasteboard.m`), whose "installed" line was in its log for the browser's process before any action. Two synthetic Profiles ("Work Profile": Spaces Work and Home, folders Admin and Reading; "Personal Profile": Spaces Personal and Travel, folders Trips and 2027), pages from a loopback fixture server (titles Tax form, Budget, Recipe, Mortgage, Gym plan, Trip plan). Driven through the accessibility tree (Cua); nothing of the owner's browser, Profiles or folders was touched.

The first pass ran on the panel commit; two faults it found (a Close item that does nothing for a sleeping pin, and the row's VoiceOver value never reaching the accessibility tree) were fixed, the copy was packaged again and the changed behaviour (the menu, the value, Unpin, a restart) was checked on that second copy. Screenshots here are from either copy where the screen is the same.

| Check | Result |
| --- | --- |
| Sorted soonest first (1m, 58m, 1d, 1d, 5d) | pass (`screens/01-…`) |
| A tie (Gym plan and Tax form, both "Tomorrow 9:00": the same millisecond) in title order, across Spaces | pass (`screens/10-…`); a tie by id: not made live (ids are random), the policy smoke has it |
| A pin that comes due while the panel is open (a 1 minute snooze) leaves the list on the next 20 s look | pass |
| Wake Now takes the pin out at once | pass |
| Remind Me ▸ In 1 hour: the row's time and order change at once | pass |
| Show in Space goes to the Space, shows its Snoozed section and wakes nothing | pass |
| Press a row: goes to the Space, opens the page, wakes it, closes the panel | pass |
| ... for another Profile's pin: the Profile's window takes over, its Space and folder open on the page | pass |
| Unpin (twice, one of them before the delayed second look was added: the row stayed for a few seconds) | pass after the fix |
| Rows name the Profile ("Work Profile · Home › Reading") with two Profiles, and the note "Profiles with no window open on this computer are not listed." shows only while one has no window open | pass (`screens/08-…`) |
| Empty state: "Nothing is snoozed", "Pins you snooze with Remind Me wait here until they wake." | pass (`screens/09-…`) |
| Entry points: the alarm button at the sidebar's Snoozed header; the Space menu item "All Snoozed" (alarm icon, above Manage Spaces…); the command "View All Snoozed" typed into the command bar | pass, all three open the same panel (`screens/04-…`) |
| Sidebar on the right; light and dark (Afterglow, Appearance Dark) | pass (`screens/13-…`) |
| A snooze survives a quit and a start | pass |
| Row accessibility: label (AXTitle) = the title, AXValue = "snoozed, 53m left, in Work, Work Profile Profile" (the synthetic Profile's name already ends in "Profile"; the iPhone's rule adds the word) | read from the tree |
| Row context menu: Wake Now, Remind Me ▸ (four times and Custom…), Show in Space, Unpin | pass (`screens/14-…`) |

Seen and left as it is:
- With tabs on top, or with the sidebar hidden, "View All Snoozed" (and "View Archive", the same call) opens nothing you can see: the Library is a page of the sidebar. The page is set and shows when the sidebar comes back. The panel follows the Archive here.
- Closing a pin only unloads it (a pin that sleeps already is): the "Close" item the first copy had did nothing, so it was removed. The desktop has no pin "Delete".

Not verified (needs what this run did not have): VoiceOver itself (the tree was read, not spoken); keyboard focus on a row, Return and Up/Down (a macOS button takes keyboard focus only with Full Keyboard Access, a system setting this run did not change; Return and the arrows are covered by `sidebar_policy_smoke` SIDEBAR_KEYS_PASS for the shared rule, and by reading the code for the panel); a real pointer (every press was an accessibility action or a posted click); a second window of one Profile; a pin held by two windows.

## Re-check after the review of 4e778ea (2026-12-02)

A third `.dev` copy was packaged from the build that has the review's fixes (same scratch Profiles, flags and pasteboard check; the pasteboard log had "installed" for the browser's process first; no download or Save panel; the scratch downloads folder stayed empty; the copy was quit and the fixture server stopped).

| Check | Result |
| --- | --- |
| The review's case: Space Work with two pins that sleep (Gym plan, Tax form, "1d" each) and one awake tab T; T moved to Home with Move to; "Show in Space" on Gym plan from the panel opened from Home | Work showed its Start page ("Work", a new tab), both pins still slept with "1d": nothing was woken (`screens/16-…`) |
| The command typed into the command bar, with its new id 2182 | opens the panel |
| Press a row (Tax form) in a Space whose tab was the made Start page | the pin woke and opened in its folder; the made Start page closed |
| Unpin (the one-tab path) on Gym plan | the row left the list; the panel then said "Nothing is snoozed" (the window capture lags the screen by a second or two) |
| A footer Space switch Work to Home | showed the tab moved there |

Not driven: R3's race (another action changing the selection between the menu and its callback; nothing in the panel can select a sleeping row, so it needs a second driver in that gap) and R4's Down (a macOS button takes keyboard focus only with Full Keyboard Access, a system setting this run did not change; the shared rule and the marker are in `all_snoozed_smoke`). After a restart the debugger listed the sleeping pins' pages, so a restored session loads them (not looked into, not changed).
