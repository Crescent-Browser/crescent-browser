# Implementation status — 2026-11-13

## Drags like Arc's: the row stays, the Favorites open a slot, the grid is four columns (2026-12-21, branch `desktop/arc-drag-ux`)

Owner compared the sidebar with Arc. Design in `docs/sidebar-rows-design.md` §21; rules in `drag_source_policy.h` and `sidebar_header_policy.h`.

- **The dragged row stays where it is.** Pin drags (a folder's pin, a folder, a snoozed row) and the Spaces page's rows already kept the row itself in its place, faded (35%), with a copy following the pointer and the one insertion line. The tabs Chromium drags (loose pins, Today's tabs, split views, a selection) are drawn by the strip's own views under the pointer, which left an empty gap: each dragged row's place now shows a dimmed mark (`SidebarDragSource`), read as the drag begins and moved with the list as it scrolls; it is not drawn while the copy covers it. Dropping rows back onto their own place shows no line (`OwnGap`) and changes nothing.
- **Over the Favorites grid** the copy is a square favicon tile of the grid's tile size following the pointer (`SidebarFavoriteTile`; the real dragged views are made transparent, never moved), and the grid opens a slot at the place under the pointer, the tiles from there on making room (`FavoritesDrag::FollowGap`, the pinned vertical layout). The drop puts the Favorite at that slot (`FavoriteSlotIndex`). The outline round the whole grid, and the row-shaped copy, are gone. Folders and split views keep their refusal and row copy.
- **The grid** is at most `columns` (default four) to a row; fewer tiles share the full width evenly (1: all of it, 2: halves, 3: thirds), four or more are four equal columns (`FavoriteTileAt`). Tiles stay favicon-only. A collapsed sidebar keeps its one column. Settings › Appearance › Favorites per row (3 or 4: never more than four since the owner capped it, see the note above) still sets the most per row.
- **Tests:** `FAVORITES_TILES_PASS` (`sidebar_header_smoke`), `DRAG_SOURCE_PASS` and the `FavoriteSlotIndex` checks (`sidebar_policy_smoke`), `tests/sidebar_arc_drag.test.mjs` for the wiring.

## A Favorite with a preview shows no hover card; Favorites are at most four to a row (2026-12-21, branch `desktop/preview-no-hover-card`)

- **No hover card over a preview.** Chromium's tab hover card (title and host) sat over the corner of a Favorite's hover preview. As in Arc, a Favorite whose site has a preview (`SitePreviewFor` has a value) is given no card from the pointer (`HoverCardShownFor` in `site_preview_policy.h`, called from `TabView::UpdateHoverCard`; one open for another row goes). Favorites with no preview, pinned rows and Today rows keep theirs, and a card from keyboard focus is as before. Test: `site_preview_smoke`.
- **Crescent's own shortcuts beat the page.** Pin / Unpin Tab (⌘D, which Google Sheets takes for Fill down), Show / Hide Sidebar (⌘S, which was Use both, so in Docs or Figma the first press went to the page), Collapse Sidebar, Duplicate Tab, New Split View and Capture Area are browser first by default (`DefaultsToBrowserFirst`, `settings_shortcuts.cc`; the registry table says the same, so Settings shows "Browser first"). Find and Print stay Use both; the page-level commands (reload, zoom, Back, Save As, DevTools) stay website first. The rule is `ReservedByChoiceOrDefault` (`use_both_policy.h`, called from `BrowserCommandController::IsReservedCommandOrKey` in patch 0004): the person's saved choice (Settings or a `keybindings.toml` line) wins, and the reservation follows the key now bound to the command. Tests: `keyboard_policy_smoke` (`RESERVED_KEYS_PASS`), `settings_actions_smoke`, `command_registry_smoke`, `tests/command_registry_defaults_test.py`.
- **Four to a row at most.** Settings › Appearance › Favorites per row offers 3 or 4 (4 is the default); `settings.toml` `favorite_columns` allows the same. A stored 5 or 6 (or anything larger) reads as 4 (`ParseFavoriteColumns`), so existing Profiles show 4, and an export from an older build holding 5 or 6 is not restored. Fewer than four tiles still share the row evenly; six Favorites wrap 4 + 2. Tests: `theme_smoke`, `file_settings_smoke`, `settings_actions_smoke`, `sidebar_header_smoke`, the native `settings_map_test`.

## Closing a window keeps its Today tabs (2026-12-19, branch `today/keep-tabs-on-window-close`)

Closing a window used to drop its Today tabs: pins are the Profile's, Today tabs lived only in their window.

- **With another window of the Profile open**, the closed window's Today tabs move to it, live, at the end of its Today: each in its Space, split views and tab groups whole, nothing shown or selected there, no "Leave site?" and no Recently Closed or Archive record. The other window is the most recently used one, a shown one before one a Profile switch hid. Lone blank pages stay behind. `KeepTodayTabsOfClosingWindow` (`window_pins.cc`), called by `UnloadController::HandleBeforeClose` (patch 0004); the choice of window is `TodayTabsTarget` (`window_pins_policy.h`). Quitting, deleting or locking the Profile, private and Guest windows, apps, popups, Quick Window and DevTools are as before.
- **The last window, on macOS.** The next window asked for from the Dock or the menus gets the Today tabs back, with their order, Spaces, names, split views, groups and selection, whatever the startup setting says (the app did not quit). Its pins are the ones the Profile keeps, not the session file's, which may be older than what sync changed since; a Profile that keeps none yet gets the whole window from the file. `SessionService::RestoreIfNecessary` restores at once with `RESTORE_TODAY_ONLY` (patch 0004; `RecoveryMode::kTodayOnly` in `crash_recovery.h`), and `NoteReopenedWindows` has the window filled with the pins (`PlanNewWindowFill`). With no Today tab to bring back, the new window opens as before. Closing a Profile's last window unloads the Profile and its session service with it, so the service leaves a note for the rest of the run that its file is that window's (`ProfilesClosedInThisRun`): tabs of an earlier run are never brought back this way.
- **A Profile that syncs stays loaded** with no window open: the signed-in Profile of a Mac that joined (Crescent Cloud or a Hub of the person's own), and of the Mac that is the Hub (`KeepsProfileForSync` in `cloud_account_policy.h`, `CloudAccount::HoldProfileForSync`). Not an ephemeral Profile, and not while two Profiles are signed in (closing one leaves the other to sync). Sync goes on until the app quits; the session service then lives on too, and `move_on_new_browser_` says what `ProfilesClosedInThisRun` says for the others. What other devices change arrives meanwhile and is put into the Profile when a window of it opens.
- **Not covered.** With a web page's pop-up window still open, closing the last normal window is not the last window to Chromium, so its tabs are only in Recently Closed, as before. A window an extension closes (`chrome.windows.remove`) is treated like one the person closes.
- **Tests:** `TestTodayOnly` in `crash_recovery_smoke`, and the `PlanNewWindowFill` and `TodayTabsTarget` checks in `sidebar_policy_smoke`. Live, in a packaged QA copy with a synthetic Profile and loopback pages. Last window closed, then the Dock, New Window, New Tab or a link from another app: order, Space (two Spaces), split view, tab group and selected tab as before, each pin once; with a pin selected, the first Today tab is. Two windows: the tabs move whole, also from a window without pins whose last unit is a tab, a split view or a group, and from one with tabs in two Spaces; a page with a "Leave site?" handler moves unasked with its typed text. No Today tab left, a private window, Close All and a restart are as expected. Not checked live: several Profiles, a window hidden by a Profile switch, an open web pop-up, and a real click on the Dock (the driver calls the app's own handler).

## The attention dot is red and clear of the favicon; a Favorite's hover preview is the Space's own browser (2026-12-21, branch `desktop/favorites-dot-preview`)

Owner compared the Favorites with Arc's. Two things were different.

- **The dot.** Chromium's attention indicator (kept in horizontal strips) cuts a notch out of the favicon and paints the theme's accent colour in it, so on Crescent's sidebar it was dark and sat against the favicon's corner. In the vertical sidebar the dot is now Arc's: `#FF3B30` (`#FF453A` on a dark frame), a thin ring in the row's own colour, the favicon whole. A Favorites tile paints it itself (`TabView::OnPaint`; `crescent/attention_dot.h` `FavoriteTileDot`) near its bottom-right inner corner, clear of the favicon, and its `TabIcon` draws none (`CrescentAttentionStyle::kTile`); a pin's or other row's `TabIcon` draws it on the favicon's own corner (`kDot`, 3.5 pt dot, 1 pt ring, inside the icon's padding). It shows for the same states as before (unread count in the title, a due snooze, a page blocked by a dialog). Test: `attention_dot_smoke` (`ATTENTION_DOT_PASS`).
- **The hover preview signs in as the Space does.** The preview was a page in the same Profile with `SetUserAgentOverride(UserAgentOnly(<Android Chrome>))` and `UA_OVERRIDE_TRUE`: the Space's cookies (made for a desktop Chrome with its client hints) arrived from an "Android" browser with none of the `Sec-CH-UA*` hints (an override without metadata sends no hints), which is what Google answers with "To continue, first verify that it's you". The override is gone: a preview sends the same `User-Agent` and `Sec-CH-UA`, `Sec-CH-UA-Mobile`, `Sec-CH-UA-Platform` as a tab. A desktop page does not fit 360 pt, so the card is 560 x 640 and the page is drawn at 78% (717 x 820 CSS px) with the preview's own zoom level (`PreviewDelegate::GetOverrideZoomLevel`, which content asks for every page including a loading one, so no page first lays out at the site's saved zoom): the saved zoom of the site neither applies to it nor is written, so the person's own tabs of it are unchanged. The preview also keeps the Favorite's account: `/mail/u/N/` or `authuser=` for Gmail, `/calendar/u/N/` or `authuser=` for Calendar, the mailbox number (`/mail/N/`) for Outlook (`SitePreviewFor`); it used to open account 0 whichever Favorite it was. Test: `site_preview_smoke` (`SITE_PREVIEW_ADDRESSES_PASS`).
- **Not verified here:** a real Google sign-in (no account is used on the test computer); the header comparison is against a local HTTPS echo server standing in for the host.

## Today's first row is "New Tab" (2026-12-19, branch `sidebar/today-new-tab-row`)

As in Arc, the sidebar always has a "+ New Tab" row right under the line between the pinned tabs and Today, also when Today is empty. A click opens the Command Bar, as Cmd+T does (`kCommandBarCommand`), and nothing is opened until something is chosen.

- **What it is.** `TodayNewTabButton` (`tab_strip_buttons.cc`), a button of the tab strip and not one of Today's tabs, so dragging, selecting, the arrow keys and Clear Today never take it for a tab. It scrolls with the list. The strip's layout (patch 0006) puts it between the line and Today by `StackPinnedAndToday` (`pinned_divider_policy.h`).
- **How it looks.** A tab's row height, corners, icon place and title font at every tab size and spacing; the tint of a tab's row under the pointer; its words a little quieter than a title until the pointer or the keyboard is on it (always as clear as a title with Increase Contrast). Collapsed to icons it is the plus alone. The tooltip and VoiceOver give the present key.
- **Dragging.** A tab held over the row goes first in Today, with the line drawn under the row (the rules for Today's empty space, unchanged).
- **The + menu at the bottom of the sidebar** already ended in New Split and New Tab, with their keys; `tests/today_new_tab_row.test.mjs` now holds it to that.
- **Tests:** `PinnedDividerPolicy` in `sidebar_policy_smoke`, and `tests/today_new_tab_row.test.mjs` for the wiring.

## Three gaps closed in idle-tab unloading and download warnings (2026-12-19, branch `memory/unload-protections`)

Found by a review of #21 and #24 after they were merged; the two about tabs could lose unsaved work.

- **Frozen pages that keep growing.** Chromium discards them for `FROZEN_WITH_GROWING_MEMORY` before any of the usual checks, so only Keep Loaded held. `DiscardEligibilityPolicy` (patch 0008) now asks `crescent::MayUnloadOnItsOwn` there too.
- **A frame that asks before leaving.** Clicking a page also lets its same-origin frames ask, but Chromium records the gesture only for the clicked frame and those around it. `PageMayAskBeforeLeaving` (`residency.cc`) now counts a gesture anywhere in the page, which its main frame always records.
- **Dangerous file types.** Without Google's download checks, a warning for the file type alone is skipped. That now covers only types that are often legitimate (`ALLOW_ON_USER_GESTURE`); a type the file type policies call `DANGEROUS` keeps its warning. No type has that level on a Mac today, but the list is updated without a new browser.
- **Tests:** `tools/chromium-frozen-unload-qa.mjs` (new), two pins with a frame in `tools/chromium-idle-unload-qa.mjs`, and `OnlyOftenLegitimateTypesAreSavedWithoutGooglesChecks` in `download_choices_smoke`. Each fails on the code before this change.

## Safe Browsing is on: releases use the production proxy, other builds the dev one (2026-12-19, branch `safe-browsing/go-live`)

Both proxies are deployed. `kSafeBrowsingProxyLive` is gone: `DefaultSafeBrowsingProxy` picks production for an official build and dev for any other, so each proxy's daily count of billed lookups is about its own builds only. The counts are kept for 35 days (it was 7) and read with `packages/safe-browsing/usage.mjs` and the Worker's `USAGE_KEY`. Test browsers started through `tools/chromium-test-process.mjs` have Safe Browsing off unless a test chooses a proxy. The section below is how it was built; its "off until deployed" is over.

## Safe Browsing through Crescent's proxy (2026-12-18, branch `safe-browsing/web-risk-proxy`, off until deployed)

Crescent builds have no Google key, so Safe Browsing is off. This adds the way to turn it on without one: a proxy that answers Chromium's own Safe Browsing protocol from Google Cloud Web Risk, and the browser changes to use it. Builds behave as before until the proxy is deployed and `kSafeBrowsingProxyLive` is set ([plan](plans/safe-browsing.md)).

- **Proxy (`packages/safe-browsing`).** A Cloudflare Worker for `threatListUpdates:fetch` and `fullHashes:find`: Web Risk's malware, phishing and unwanted-software lists, every other list answered empty; billed lookups shared by everyone until Web Risk's expiry (location cache, then a global Durable Object); a daily budget of billed calls and a per-address limit, past which lookups fail open. Tests: `test/proxy.test.mjs` (11), and the encoding checked against Chromium's `safebrowsing.proto` with its own `protoc`.
- **Browser (`crescent/safe_browsing_availability.h`, patches).** `--crescent-safe-browsing-proxy=<prefix>` (Crescent's production or dev proxy, or one on this computer) sends the v4 requests there without a Google key. With it, Settings offers Standard and None, with a description of the proxy; Enhanced protection (also its offer on the warning page), reports, download, File System Access and password-reuse pings and the phishing classifier stay off (`GoogleSafeBrowsingServicesAvailable()`), and a download no longer waits for a content scan that would never start. Downloads keep #21's rule: nothing is held for its type alone, but a download from an address on the malware list is blocked.
- **Tests:** `download_choices_smoke` (`SafeBrowsingProxyTest`), and `tools/chromium-safe-browsing-proxy-qa.mjs <app>`, which runs the proxy here with made-up lists and checks the warning page (without an Enhanced protection offer), the blocked downloads (the link the page opens, and a link with the download attribute, kept back as a dangerous address), the saved download, and that no Google Safe Browsing host appears in the NetLog. Passed on a local build (2026-12-18). The warning pages say Crescent instead of Chrome and credit Google's list with the notice Web Risk's terms require (patch 0003, by rule: `tools/generate_product_strings.py`); the certificate-error pages in the same file say Crescent too. Against the real Web Risk (a local proxy, 2026-12-18): the lists are 283,563 malware, 3,920,555 phishing and 24,450 unwanted-software prefixes, and Google's three test pages are found and confirmed; the browser run against it waits for disk space for a build.

## Welcome's "Sidebar appearance" is a popover over the left half, with one header row (2026-12-18, branch `desktop/hub-chip-palette`)

**Where it goes.** The editor that Welcome opens (`ShowProfileThemeEditor`, `space_theme_editor.cc`) used to be a window-modal sheet, which macOS puts at the top centre of the window and which covered the live mock-up on Welcome's right. It is now a bubble with no arrow (`ThemePopover`, a `BubbleDialogDelegate` like the command bar's) over the **left half** of the window that opened it: centred across that half, vertically centred on the window, then kept inside the screen less the menu bar and the Dock. It never covers the right half unless the window is too narrow for it (then it starts at the window's left edge, covering as little as can be). The rule is `theme_popover::LeftHalfPlacement` (`theme_popover_policy.h`, plain integers); `GetBubbleBounds` only feeds it the window, the display's work area and the bubble's size, so the popover follows the window when it moves or resizes. It is not modal: the mock-up shows the look as it changes, Done and Escape close it, and, as in the other editor bubbles, a click elsewhere closes it too; every way of closing saves the look and then runs Welcome's callback (Welcome reads the look again). `onboarding_ui.cc` is as it was.

**The other places that edit the look, left as they were.** The Settings colours popover points at its dot or card from above, and the editor beside the sidebar (also the Library's Space cards) sits beside the sidebar or card it points at, kept inside the window (`ClampPopoverTop`, `ClampPopoverLeft`): neither covers what it edits, so neither moves.

**Rows, from the top** (points; the popover is a 12-point margin, then):

| Row | Height | What |
| --- | --- | --- |
| Header | 32 (buttons 28) | the title on the left; on the right the ✦ ☀ ☾ switch (three 30×28 buttons), Shuffle ⇄ and Undo ↶ (30×28 icon buttons, tooltip and VoiceOver name), and Done (56×28, a tinted button) |
| gap | 10 | |
| Body | 160 to 440 (440 on a tall screen), fixed, scrolls | the colour field 190 high with its − and + row (30×26); the themes; the colours in this look; an exact colour; glow and grain (76); the textures; a fade and a chevron over its bottom edge while there is more below |
| margin | 12 | |

so at most 12 + 32 + 10 + 440 + 12 = 506 high (the sheet was roughly 590 by estimate: a title bar, a 480 viewport, a Done footer). The body's height is fixed for the popover's life, so it never jumps when a row comes or goes. Removed: the dialog's title bar and close button, the row of Shuffle and Undo, the row of the switch, and the Done footer. If the header does not fit one row in the left half (`HeaderFits`: its measured width, with margins and gaps, no more than half the window's width), the switch moves to the colour field's row, before − and +; there is never a second header row. Focus and VoiceOver order: title, switch, Shuffle, Undo, Done, then the body from the colour field down (which has the focus when the popover opens). Undo is enabled exactly when there is something to undo, as before; ⌘Z still undoes. The ⇄ and ↶ glyphs are drawn by the system font, not by icons: see them in the build.

**The scroll hint.** The body scrolls (its rows are about 720 points tall in a view of at most 440), and "Colours in this look" and the rows after it are below the fold, so the lowest part of the body carries a hint (`HintedScroll`, `space_theme_editor.cc`; every rule is in `scroll_hint_policy.h`): a 28-point fade of the popover's own background and a small down chevron (a 32×22 button, centred, 2 points above the bottom of the body), **shown only while there is more below the visible part**: not when everything fits, not once scrolled to the bottom (within 4 points of it), and again when the person scrolls back up. A click on the chevron **scrolls down about a page** (a page less 40 points, at least half a page, never past the end) with a 260 ms glide, at once with Reduce Motion on. **The nudge**: 3 seconds after the popover opens the chevron bounces (5 points down and back, 600 ms), then twice more, 4 seconds after each bounce ends, three bounces in all; it stops for good as soon as the person scrolls the popover (wheel, trackpad, scroll bar, or a key moving the focus down) or clicks the chevron, or when a bounce falls due and there is nothing below (no longer needed); and with **Reduce Motion on there is no motion at all**, only the still chevron. For VoiceOver the chevron is a button called "Show more" (no Tab stop of its own; present only while it shows); the fade is skipped and takes no events, so the rows under it stay in reach, and the wheel over the chevron scrolls the rows.

Tests: `theme_popover_smoke` (7907 checks; it builds without Chromium: `sh tools/check-policy-smokes.sh`) for the placement, the fit, the body's height and the hint (when it shows, the page, the nudge schedule); the wiring in `tests/spaces_board.test.mjs`. Needs the Chromium build: compiling `space_theme_editor.cc` (the new `HintedScroll`, `ScrollFade` and `ScrollChevron`), and seeing the popover over a real Welcome window (placement, header, the glyphs, the chevron: when it shows and goes, the bounce, the click).

## The chip beside the sidebar toggle: nothing, the sync status, or the Hub (2026-12-18, branch `desktop/hub-chip-palette`)

The chip at the top left of the window (`SyncStatusButton`, `prism_views.cc`; the decision and every word in `sync_status_policy.h`) is one of three things:

- **Nothing** on a browser that does not sync: no Hub, "Just this Mac", standalone.
- **The sync status** (Synced, Syncing, Offline, Paused, …, as before) on a Mac that syncs through a Hub elsewhere, another Mac or Crescent Cloud.
- **The Hub indicator** on the Mac that is the Hub: a small Hub icon and **"Hub · 3 devices"** ("Hub · 1 device", "Hub · No devices"); the accessible name and tooltip are "Hub, 3 devices connected". That Mac has no sync status any more (it used to say "Synced"). A click opens Settings > Account, as before.

A Mac is the Hub when the account's Hub is on it (`CloudAccount::HostsHubHere`) or its Hub service runs or starts (`PhoneSync`; phone sync turned on here, with no account, makes the Mac a Hub too), and it is not on Crescent Cloud. A Hub that is starting says "Hub · Starting"; an account's Hub that does not run says "Hub · Stopped" (other devices cannot sync with it), never "No devices". What waits for the person (a move of the library to or from Crescent Cloud, a plan that ends) still comes first on every kind of Mac, the Hub's included.

**How N is measured** (`hub_presence.h`, `hub_presence_policy.h`, `hub_presence_read.h`): the Hub keeps no list of open connections (a device's request is one request, a long poll a held one), so "connected right now" is the closest thing it knows: the devices that made a call the Hub counted (`Hub::LastSeenOf`: pull, acknowledgement, write, file) in the last 30 seconds. A joined Mac watches with a three-second wait and a phone with the app open polls as often, so a device that has been silent for half a minute is not connected; a phone that is asleep or in the background is not counted. `HubPresence` asks the running Hub's `devices` action (`PhoneSync::AskDevices`, read only) every five seconds while a Hub runs and a chip exists, and at once when the Hub's state changes; N lags by up to 30 seconds when a device goes and by up to five when one comes. The Hub's own device and the Recovery Kit's key are not counted.

**When the header is too narrow for the words.** The chip may use everything in the sidebar's header to the right of the toggle, up to the sidebar's edge (the patch lays the controls out from the window buttons to the sidebar's edge, with nothing at the right; the header view hands the chip its width less the toggle and the gap, `SidebarNavigationControls::FitChip`). At the default sidebar width that is about 110 points, and "Hub · No devices" needs about 128 (the system font at 12 points: 97 for the word, 31 for the icon and padding), "Hub · 3 devices" about 119: the full word never fit, which is why it read "Hub · No de…". So when the full word does not fit that room (`ChipIsCompact`, `sync_status_policy.h`) the chip writes the short form (`ChipWord`): "Hub · 3" for "Hub · 3 devices", "Hub · 0" for "Hub · No devices" (73 to 78 points), and "Hub" for a Hub that is starting or not running (its icon is dimmed, with a dot, when it is not running). Every other word is short already. The tooltip and the accessible name are the sentence, whole, always ("Hub, 3 devices connected"). The decision uses the width the header has, never the chip's own size (which follows its word, and would flip back and forth); a sidebar dragged wider shows the full word again, and a header whose width is not known yet shows it in full.

Tests: `hub_chip_smoke` (560 checks; it also builds without Chromium: `sh tools/check-policy-smokes.sh`), `HubPresenceRead` and `SyncStatusPolicy` in `sidebar_policy_smoke` (they need the Chromium build).

## A Crescent Cloud plan that ends: the screens (2026-12-18, branch `desktop/plan-end-screens`)

While the accounts service says the browser is blocked and this Mac syncs the Cloud library, or is remembered to have, one opaque panel covers every window of the browser: normal, private and Guest, pop-up and app windows. It says where the library is going (moving to this Mac with its progress, not enough space, another computer moving it, waiting for the chosen computer, none chosen, a move that stopped, signing in again, offline) and has the buttons for that case, with a list of the other computers to choose from. Nothing else can be used: menu commands and shortcuts are off apart from leaving and window commands, the close button is disabled, History and Bookmarks don’t take a hidden page elsewhere, and links from other apps wait in tabs behind the panel. Tabs stay loaded and what was hidden comes back when the block ends. Settings > Account says the plan’s state on a Mac that is not blocked (the end date and where the library goes, Make This Mac My Hub, Syncing through the Hub, Move Back to Crescent Cloud, Cancel Crescent Cloud… behind a confirmation), and the sidebar’s sync status says when the person has something to choose.

- **Who is not blocked:** a Mac that never synced the Cloud library (it gets the Settings text), and any Mac once Crescent Cloud has deleted the library. Starting a new Hub from that Mac’s copy does not exist yet, so the browser stays usable and Settings says the copy is kept.
- **Cancelling** is offered only where the account state shows a plan that renews: the library is on Crescent Cloud with no end set, or is on its way back from this Hub.

**Where:** `chromium/crescent/plan_end_text.h` (every sentence and choice of button), `plan_end_cover.{h,cc}` and `plan_end_cover_mac.mm` (the panel), `plan_end_gate.h` (what patches 0004, 0006 and 0007 ask), `settings_view.cc`, `sync_status_policy.h` and `prism_views.cc` (sidebar), `quick_window.cc` (links), `settings_services.cc` (starting from a window of any kind). `View` gained `unreachable`, `hosted`, `hosts_hub`, `cloud_computer` and `of_library`; `PlanEnd` gained `Read`, `SignOut` and `shown`.

**Seeing each screen (not in an official build):** start with `--use-mock-keychain --crescent-plan-end-qa=<file>` and write a line to `<file>`: `show <case>` draws a case that does not exist, with made-up computers and dates, and `show off` goes back to the real one. No service or account is needed, and nothing a drawn screen offers asks anything of one. A case that blocks covers the windows that are open; the others are on Settings > Account.

- Panel: `moving`, `moving-starting`, `moving-waiting`, `moving-kit`, `space`, `space-ended`, `space-copy`, `moving-other`, `waiting`, `waiting-space`, `nobody`, `nobody-no-date`, `choose`, `choose-none`, `held`, `sign-in`, `offline`.
- Settings: `deleted`, `planned-target`, `planned-here`, `planned-none`, `planned-space`, `moved-hub`, `moved`, `returning-hub`, `returning-retry`, `returning`, `cancel`, `cancel-failed`, `move-first`, `resume-ended`.

**Checked:** `plan_end_text_smoke` (every case and code; a button only where its call can be accepted; “try again” only with the button) and `plan_end_smoke` through `tools/check-policy-smokes.sh`; `npm test`; `node --test tests/*.test.mjs`; the changed browser files type-check against the Chromium 160 headers.

**Seen in a running build (2026-12-18):** every case above, the panel over a window with a page and Settings open, menu commands, Settings… and typing while covered, full screen, and the window as it was after the panel went. While covered, the window’s accessibility tree holds the panel and nothing behind it.

**A plan that ended, with two test copies on one computer and a local copy of the services (2026-12-18):** with an end date set, both showed it in Settings. Once the plan had ended, both were covered; Make This Mac My Hub on one moved the library home in a few seconds and its panel went, and the other was free about twenty seconds later, following the new Hub.

**Not checked:** VoiceOver itself, a window made while covered, and a plan that ends in Stripe.

## Following a library another computer moved (2026-12-18, branch `desktop/follow-moved-library`)

When one Mac moves the library to Crescent Cloud or home to another computer, every other Mac of the account now goes after it by itself, keeping its Profile links, its data and the changes it has not sent. Before, such a Mac stopped and released its pairing. It follows only with the account its pairing belongs to, only on a pairing that held the library, and not while it keeps anything of a move of its own or of the Hub between computers. Normally nothing is shown. While a computer has the library and cannot be reached, Settings > Account and the sidebar say so in one sentence, with **Try Again**; it is looked for again after about a minute, doubling to 30, and at once after Try Again, Sync Now, a network change or waking.

**Where:** `chromium/crescent/hosted_follow_policy.h` (when to look, who follows, the order of the steps and what is written, the sentences), `hosted_follow.cc` (the browser's part) and `hosted_follow_core.cc` (the calls into the sync core), with small edits in `cloud_account.cc` (where a moved library used to stop the Mac, and no setup answer is acted on during a follow), `desktop_sync_join.cc`, `mac_sync.cc`, `settings_view.cc`, `prism_views.cc` and `sync_status_policy.h`.

**The computer's address** comes from Bonjour, then the pairing code the computer makes for the account (`/api/link`), then a VPN address set on this Mac. Each is tried only if what answers there shows the key the move names, and the core proves the move from the key this Mac pinned.

**Written beside the replica, in order:** a note in the account's slot (Local State), the core's own transaction, the folder's `account` file, the slot, the choice of Cloud, the session's saved Hub id, then the note is removed. A browser that stops anywhere leaves the note; the next start opens the replica as each kind in turn and writes the rest again from the one that opens. Nothing else opens the pairing while the note is there.

**Core:** `DesktopReplica::ChainAt` also takes the move receipts, so that a Mac removed before the move learns it at the new place and keeps that, instead of seeing no answer for good.

**Also:** a move of the Hub between two computers no longer stages a Profile deleted on the computer taking over, but not let go yet, as still present.

**Checked:** `hosted_follow_smoke` (every stop before and after every write, both directions, and again during the repair), `hub_move_hosted_smoke`, `tests/hosted_follow.test.mjs`, the sync core's tests (its move test also runs `hosted_follow_core.cc` against the real core and the played services, with stand-ins in `native/core/sync/test/follow`), `tools/check-policy-smokes.sh`, `npm test`, `node --test tests/*.test.mjs`; the changed browser files type-check against the Chromium 160 headers.

**Checked in a running build (2026-12-18, two copies of the app and a test account on the development services):** a Mac that was off for four moves followed them all at its next launch and had what was pinned meanwhile; a Mac whose library went home to a computer that was then shut said so in Settings and the sidebar, kept a pin made while it waited, followed by itself after the computer was back, and sent the pin once.

**Not checked:** a computer found through the link relay or a VPN address instead of Bonjour, and an account with several Profiles.

## Moving the library to Crescent Cloud and back: the screens (2026-12-17, branch `desktop/hosted-move-screens`)

Settings > Account has the screens for a move a person chooses: **Move to Crescent Cloud** on the Hub Mac and **Move to this Mac** on a Mac that syncs through Crescent Cloud, each after a confirmation. When something the person can fix stands in the way, the offer says what. While a move is kept, one card stands in place of the other sync cards: what is happening, progress in files and size, what it waits for and what to do, Try Again and Cancel Move where they are accepted, the new Recovery Kit when the move makes one, and how it ended. When a move waits for the person (the new Recovery Kit, free disk space, signing in), the sidebar's sync status says so and opens Settings. Signing out during a move asks first in Settings, and Welcome leaves it to Settings. A move of the Hub between computers says why it can't go when Crescent Cloud is involved.

**Where:** `chromium/crescent/hosted_move_text.h` (every sentence and choice of button), `settings_view.cc` (layout, offer, confirmations), `sync_status_policy.h` and `prism_views.cc` (sidebar), `hub_move_policy.h` and `hub_move.cc`, `cloud_account.cc` and `onboarding/welcome.js` (signing out from Welcome). `HostedMove::View` gained `can_dismiss` and `qa_offer`.

**Seeing each screen (not in an official build):** start with `--use-mock-keychain --crescent-hosted-move-qa=<file>`, open Settings > Account in an ordinary window, and write a line to `<file>` (it is read and removed within about a second):

- `show <state> <upload|home|-> [problem]` draws the card of a move that does not exist; `show off` goes back to the real one. States: `starting`, `preparing`, `copying`, `kit`, `switching`, `checking`, `finishing`, `cancelling`, `done`, `cancelled`, `failed`. Problem codes are those of `WaitingText` and `EndedText`.
- `offer <upload|home|accounts|hubdown|kitunsaved|pending|noplan|checkfailed>` draws the offer to start; `offer off` goes back. It shows only while no card stands alone.

The lines themselves move, store and ask for nothing, and the Kit shown, copied or saved is a made-up one. On a drawn card, Try Again, Cancel Move, Dismiss and I’ve Saved It have no move to act on (`show off` closes it). The button of a drawn offer and its confirmation are the real ones: confirming starts a move if one can start, and otherwise shows why not, so use a test profile that is signed out.

**Checked:** `hosted_move_text_smoke` (every state, direction and problem: a sentence for each, a button only where its call is accepted), `hosted_move_smoke` and `hub_move_hosted_smoke` through `tools/check-policy-smokes.sh`; `npm test`; `node --test tests/*.test.mjs`.

**Checked 2026-12-18 in a development build** against the development accounts and sync services, with a test account and a library of one Profile: a move to this Mac and one back to Crescent Cloud, started and confirmed in Settings; a pin made in between came along; a move cancelled while it waited; a move that went on after the browser was quit while it waited, and after it was killed during the switch. The cards for the states `kit`, `copying`, `switching`, `checking`, `done` and `failed` were drawn with the QA lines and looked at.

**Not checked:** a library with files in it or with several Profiles, another Mac or phone that follows the move, VoiceOver, and the sign-out question.

## Idle tabs give their memory back (2026-12-17, branch `memory/unload-idle-tabs`)

Stages 2a and 2c of `docs/plans/memory.md`. A Today tab nobody has looked at for six hours is unloaded: it stays in the sidebar and loads again when it is opened. When the Mac is critically short of memory, an idle pin or Favorite may be unloaded too, one page at a time, the longest unused first.

- **Never unloaded on its own:** the page that is open, a visible split view, sound, picture in picture, capture, unsaved input, a page that asks before leaving, Keep Loaded, and a page with a Peek over it. The checks Chromium lacks are `crescent::MayUnloadOnItsOwn` (`residency.h`), asked by `DiscardEligibilityPolicy` (patch 0008).
- **Pins are not unloaded by the timer,** only under critical pressure. Auto-archive is unchanged: it goes by when a tab was last used, which unloading keeps.
- **The six hours** are Chromium's Memory Saver at its longest setting, as a default (`memory_defaults.h`): Settings > Performance or a policy still wins.
- **No Chromium notices:** no "memory saved" chip by the address, no "inactive tab" footer on the hover card, and the dotted ring round the icon is off by default.
- **Checked 2026-12-17 in a test copy** with `tools/chromium-idle-unload-qa.mjs <app>`: under urgent unloads the idle pins and the idle Today tab went and kept their place, title and last-used time; the open page, pages with typed text, one that asks before leaving and one with a Peek stayed; an unloaded pin opened again loaded once. The six-hour timer itself was not waited for.

## Downloads are no longer held for their file type (2026-12-17, branch `desktop/no-unverified-download-hold`)

A disk image, installer or script from a site first visited the same day was held as "Unverified download blocked: This file can't be verified because Safe Browsing is off", with a "Turn on Safe Browsing" link that turns nothing on (the builds carry no key for it). Chromium uses that warning when Safe Browsing cannot check a file; a browser with a key asks Google about the file and shows nothing when the answer is fine.

- **Change (patch 0008).** `DownloadTargetDeterminer::ShouldSuppressDangerousFileWarning`, Chromium's own switch for this case, is on whenever `crescent::SafeBrowsingAvailable()` is false. Its other conditions stay: a download policy or a managed or extension-set Safe Browsing state keeps the warnings. With a key nothing changes.
- **Still held:** a risky file whose server declares another type (`ContentTypeContradictsFile`: a disk image sent as a PDF), downloads over an unencrypted connection, and policy blocks. The held file's page now describes the file type and no longer offers the Safe Browsing link (`ShouldShowWarningForNoSafeBrowsing`).
- **What still checks the file:** macOS. Downloads are quarantined, so Gatekeeper looks at them when they are opened.
- **Tests:** `download_choices_smoke` (`AHeldFileTypeNeverOffersSafeBrowsing`) and `tools/chromium-download-hold-qa.mjs <app>` (a new Profile clicks a link on a site it has just met; nine files; reads the folder and the quarantine mark).
- **Checked 2026-12-17 in test copies:** `main` held seven of the eight files this change is about (not the .zip); this branch saved all eight, quarantined, and still held the disk image sent as a PDF.

## Crescent Cloud hosted sync in the macOS browser (2026-12-16, branch `desktop/cloud-sync-client`, for desktop-v0.1.2)

The macOS browser has a hosted-sync client. A person picks Cloud in Welcome, pays on Stripe's page in a small Crescent window (2026-12-19; before that, on the accounts site in the default browser, after a second sign-in), and the Mac makes an end-to-end encrypted vault and syncs; another Mac of the account is let in by a syncing one by itself (2026-12-19; until then it had to be approved in Settings > Account, and the first Mac had to save a Recovery Kit). The client was brought over from the parked `cloud/desktop-hosted-sync` work and checked against today's server.

**Where:** `native/core/sync` (`desktop_replica.cc`: prepare, bind, founder setup, approve, accept, further Profiles, signed `/v2/vaults/<vault>` requests with a pinned Hub key), `chromium/crescent/cloud_account.cc` (accounts routes, state), `sync_replica_service` (transport), `hosted_watch_socket.mm`, `mac_sync` (cadence and socket), `settings_view.cc`, `onboarding_ui.cc` and `onboarding/welcome.*`. Contract and behaviour: `docs/plans/onboarding-cloud-checkout.md`; network use: `docs/privacy.md`.

**Checked:** native CTest 18 of 18; `npm test` 379 of 379; the interop test `packages/cloud/worker/native-interop.test.mjs` (the native replica against the sync Worker under local workerd: founder setup, approval, edits both ways, the signed socket, device limit, lapse and renewal, offline and restart); `cloud_account_smoke`, `request_policy_smoke`, `mac_sync_smoke` (694) and `sidebar_policy_smoke` compiled and run from a temporary folder against the Chromium tree's libraries; the changed browser files type-check against the Chromium 160 headers; the onboarding preview harness.

**Not checked:** the app has **not been built or run** with this. No real accounts service, payment or hosted vault was used, so the Welcome and Settings screens, the `NSURLSession` socket, the sealed store on a real Keychain and two real Macs are untested. `tools/chromium-hosted-lookup-qa.mjs <app>` is the first check to run on a build.

**Left out:** moving a library between a Personal Hub and Crescent Cloud; plan-end moves; hosted storage sweep reports. Email-and-password sign-in cannot set up Cloud (the accounts service gives it no computer session); Welcome finds that out before opening checkout and offers to sign out. A change made in this Mac's windows is sent at the next look (about 5 s), not instantly.

## Folder rows: no preview or options button; the folder menu opens on right-click (2026-12-15, branch `desktop/folder-row-context-menu`)

Owner request, as in Arc. A folder's row is its icon and name (and the "n due" pill when something is due), with the whole width for the name. The "⌕" Preview button and the "⋯" Folder options button are gone. The folder's menu (Move Folder…, Rename Folder…, Sort, Delete Folder…) is now the row's context menu, one definition (`FolderOptionsMenu` in `folder_views.cc`): right-click, Control-click, the context-menu key, Shift+F10 and a screen reader's "show menu" open it, from the whole row including the "n due" pill; the menu does not open during a row drag. The context-menu key is Chromium's to handle (no row-level branch, since a Mac's right Command key arrives as that key). Click still opens or closes the folder; drag, rename, the row's accessible name ("Expand folder: …" / "Collapse folder: …") and its expanded or collapsed state are unchanged. The folder preview still opens on hover (it had no other entry point once the button went; its keyboard route through the button is gone with it). The Space title row's own "⋯" is not a folder row and is unchanged. Checked by source guards (`tests/folder_row_context_menu.test.mjs`) only: no Chromium build on this machine, so nothing was compiled or seen on screen.

## The first switch to another Profile's Space (2026-12-15, branch `desktop/first-space-switch-fast`)

Owner: the first switch to another Space after a start froze the window for about four seconds and then swapped it; later switches were instant. **Written from code, not run: there was no Chromium build and no Profile to measure.**

- **Most likely cause (one-time per Space).** `SwitchSpace` (patch 0006) posts `MaterializeImportedPins`, which makes the imported pins of a Space the first time it is opened; the owner's Profiles came from an Arc import, so that is hundreds of pins (the library read, `LiveIdentities` over every tab, then batches of `AddRestoredTab` with a stored-icon fetch each). The task ran in the next loop turn, ahead of the target's first frame, so the window swap waited behind it (the old window frozen) and the 250 ms frame fallback could not fire on a busy thread.
- **Fix.** `MaterializeImportedPins` now asks `RunAfterSwitchPresented` (`profile_handoff.cc`): while a switch to that window has not presented, the work is kept and posted 50 ms after the switch settles (or is dropped), then runs in its existing small batches. The capture's 60 ms time out is armed before the capture's own work (`CaptureBeforeHide`).
- **Window preparation (idle only).** A hidden window that this feature hid gets the front window's bounds and its layout early (`PrepareNext`), only at real input idle (`ui::CalculateIdleTime` >= 5 s), with no session restore in any Profile, not quitting, the front window shown and key, no switch under way; one window per slice. It never makes, loads or restores a window or Profile. `--crescent-no-prepare-profiles` turns it off.
- **One trace per switch** (`SwitchTrace`, carried by the `Selection` and the swap): two overlapping switches no longer close each other's log or busy state, and a dropped switch settles its trace. A switch slower than 250 ms writes one line: `CrescentSpaceSwitch slow total=<ms> <done|dropped> window-hidden@.. hand-off@.. capture-start@.. capture-requested@.. capture-done@.. bounds-set@.. stacked@.. shown@.. applied@.. layout-done@.. frame-requested@.. target-presented@.. swap-finish@.. source-hidden@..` (or `no-window-loaded|no-window-unloaded`, `profile-loaded`, `window-opened`). Reading it: `capture-start..capture-requested` is the source capture's work on this thread, `shown..applied` is the selection (`SwitchSpace`), `layout-done..target-presented` is the first presentation. Pin work logs `pins-setup <ms>` and `pins-batch <ms>` when 100 ms or more; preparation logs `prepared-layout`. `--enable-logging=stderr` shows them.
- **Not verified:** all of it (no build).

## Create a Space clicks, split borders, a Profile's last Space, sync status (2026-12-13, branch `desktop/space-panel-status-fixes`)

Owner findings on signed build of main `6de6f355`. **Written from code and built on the mini; the live test of the first version (`61f5ef01`) is in the PR.**

1. **Create a Space: mouse clicks.** The owner's real clicks on Choose a Theme, Cancel and Create Space did nothing while accessibility presses worked (live test of the first fix, `61f5ef01`: a click fallback made them work, so events reached the window and the views did not take them).
   **Cause, from the code (not yet run):** on macOS a mouse-down at a point whose window hit test is `HTCAPTION` is never given to the views: `-[BridgedContentView hitTest:]` returns nil for "draggable background" and AppKit starts a window drag, while an accessibility press calls the button directly.
   `BrowserView::NonClientHitTest` asks `VerticalTabStripRegionView::IsPositionInWindowCaption`, which tests the **bottom button container before the region's other children**. That container (a flex child of the tab list's content area, `kUnbounded` flex, its New Tab button hidden by Crescent) takes
   all the height under the tab list, and the draft Space the panel makes is **empty**, so it is the whole lower sidebar: it answers "caption" for every point there, under the panel. The panel is a child of the region, but was only reached after that answer. (With tabs in the Space the tab list fills the height and the container has no room,
   which is why the stale-bounds fix of patch 0006 never showed this.) **Fix:** the region now tests the Create a Space panel (`kCreateSpacePanelViewId`) first and answers "not caption" for any point on it (patch 0006). The click fallback of the first fix is **removed**: no synthetic click, no `pressed_acted_`, no screen-rect sampling.
   **QA log** if a live click still does nothing: start the browser with `--crescent-panel-hit-qa=<file>`; while the panel is open each mouse press in the window appends `press at X,Y: nonclient=N panel=0|1 target=<class> id=<view id>` (N: 1 = `HTCLIENT`, 2 = `HTCAPTION`), and each of the panel's buttons appends `handler <name>` when its own handler runs.
   A press on a button that logs `nonclient=2` is the window drag; `nonclient=1` and `target=` not a button names the view that takes it; `nonclient=1`, a button as the target and no `handler` line means the button's handler did not run. Create Space is disabled until the name field holds a name (`CreateSpaceEnabled`: the same rule `RenameSpace`
   applies) and is filled with the draft Space's accent (`CreateButtonFill`; a theme with almost no hue falls back to Crescent's own accent, `prism::kSpectrumAccent`, as a grey button reads as disabled); Return follows the button. **Escape** leaves from the panel, the sidebar and Crescent's own start page (`chrome://crescent-start/`, with or without `?blank`: `CreateModeBlankPage`), also when an input of that page has the focus;
   a text field that is not the panel's (the address), a web page of a site, **about:blank, an empty address and Chromium's new tab page** keep their own Escape, and a menu open or a key held down never leaves (`EscapeLeavesCreatePanel`, `space_create_policy.h`). The Choose a Theme editor opens beside the panel with its top at the panel's top, and is kept inside the window (`ClampPopoverTop`). The QA log never wrote (`base::AppendToFile` only appends to a file that exists): it is now made when the panel opens (`panel opened`) and written off the UI thread.
2. **Split views: no outline.** `ContentsContainerView::UpdateBorderAndOverlay` (patch 0006) hides Chromium's `ContentsContainerOutline` in every state. Its thickness stays in the pane's border, so the gap, the divider and the page bars' geometry are unchanged.
3. **A Profile's last Space can be deleted** while another Profile on this Mac shows a real Space (owner decision 2026-12-13, as Arc; reworked the same day: **nothing is copied between Profiles**). `DeleteKindOf` (`space_delete_policy.h`) decides; the Space menu's Delete Space is disabled with a short grey line under it saying why (`DeleteDisabledReason`; only a real, non-draft Space of another Profile counts).
   `DeleteLastSpace` (`space_menu.cc`): the window is handed to the first Space of another Profile (`HandOffToProfileSettled`: the hand-off a click on that Space's icon makes, and the old window is hidden, not closed), and when the swap is over `FinishLastSpaceDeletion` looks again and keeps everything, with a note, if anything changed since the Space was chosen (`MayFinishLastDeletion`: the Profile's Spaces the same, the window really left, the Space it went to still a real one,
   another Profile still shows a Space). Then it is **the ordinary Delete Space → Archive** (`DeleteSpaceOf(..., last=true)`): the Space's pages (open ones, pins no window holds, imported ones never opened) close into the Archive **of the same Profile**; no Space of it is left to show that Archive, so the entries stay under the id of the Space that went (kept in `crescent.removed_space`), the Space and its folders go (`RemoveLastSpace`) and the Profile keeps an empty registry with `crescent.spaces_removed`.
   **One Space deletion at a time across the app** (`MayStartDeletion`, `kDeleteBusyNote`; a hand-off that never finishes stops counting after two minutes, `DeletionRunning`). Settings > Profiles lists a Profile with no Spaces as "Not used"; opening a window of it gives it a fresh Home (`FirstSpaceGuard`), and what the deleted Space left in its Archive then moves to that Home (`GiveProfileItsFirstSpace`, `MoveArchiveOfSpace`).
   **Library > Archived Tabs** also lists the Archive of every other Profile on this Mac that has no Spaces, under "From “<Profile>”" (`ArchiveView::AddNotUsedSection`; a Profile that is not loaded is read from its Preferences file off the UI thread and loaded without a window only when it has something to show). Bringing one back (`RestoreFromNotUsedProfile`) opens its page, or its split view with the entry's own layout, as new tabs in the Today of the Space **the current window shows**, and the entry leaves that Profile's Archive. Only the addresses cross: no cookies, site data or logins of the other Profile.
   Entries of that Profile's closed windows and tab groups are not listed (a Space's tabs close as single tabs and split views). **Not verified in a browser.** **Sync:** the sync contract keeps a Profile's last Space on every device (`apply.h`), so the Mac that deletes it publishes an ordinary removal and the Profile's made-up Home. The Profile has no window by then and is listed, **not covered**, and marked `emptied` (`PublishSnapshot::emptied`, `EmptiedOnPurpose`, `phone_sync_collect.h`, from `crescent.spaces_removed`):
   the publisher trashes only the Spaces the record knows of it and what is in them, and an item is trashed only when **the Hub's tree has it inside a Space that goes** (`PlanPublish`, step 5): a pin a phone promoted to the Profile's Favorites, or moved to another Space or Profile, is not the deletion's to trash (with the Hub's tree unknown nothing of that Profile is trashed or let go). The Profile's Favorites stay. A Profile that is empty for another reason is never marked, and the flag is cleared when it gets a Space again. Tests: `AProfilesLastSpaceDeletedWithNoWindowLeft`
   (`phone_sync_delete_smoke.cc`, with a pass where a phone moved pins out of the Space first), `AProfileKeptWithNoSpaces` and the scenarios of `native/core/sync/test/apply_test.cc`.
4. **Sync status button** beside the sidebar toggle (`SyncStatusButton`, `prism_views.cc`; words and sentences in `sync_status_policy.h`): Synced, Syncing, Offline (the Hub not answering, as Settings > Account says), Paused, Partial, Error, Set up, Waiting, Not syncing; hidden when sync was never set up on this Mac. It follows
   `MacSync`, `DesktopSyncJoin` and `CloudAccount` notifications (one update per task), opens Settings > Account, and is not shown with the sidebar collapsed or hidden (the toggle is not either).

## Create a Space shows only its panel, Delete Space with Move, split views as one row and one result (2026-12-12, branch `desktop/space-create-delete-split-rows`)

Owner findings on signed build round-m35 (main `d9c4e470`). **Written from code; nothing here has been run in a browser yet** (the parent runs the live test after the mini build). Where a fact
is a guess about what the owner saw, it says so.

1. **Create a Space from Manage Spaces.** `ShowCreateSpacePanel` (`space_theme_editor.cc`) now closes the Library first (`CloseLibrary`), so the panel is all the sidebar shows; before, the Library's
   Spaces board stayed painted over it. The Space being made is a draft (`kSpaceDraftKey`, `crescent/space_create_policy.h`) and `SpaceRowProfiles` (`space_row.h`) leaves a draft out of the
   bottom row, Next/Previous Space, Go to Space N and the Spaces page, so no icon stands for it and none is selected (Arc). The window shows the draft's own empty page (the themed blank
   page of the 2026-12-06 rule), never a page of another Space. Leaving the panel by anything but Create Space removes the draft and stays where the person chose: `RefreshSpaceSwitcher` asks
   an open panel whether the window's Space is still its draft (`CreatePanelLeaves`), and a click on another Profile's icon dismisses it first (`DismissCreateSpacePanel`); Cancel still goes
   back to the Space it was opened from. The footer's + and Space menu > Create Space… reach the same code (`kCreateSpaceCommand`). **Not understood:** the owner's second screenshot shows the
   Home icon selected and Home's page behind the panel after the overlay's Back arrow; reading the code found nothing that switches to Home there. With the new rule an open panel leaves as soon as
   the window shows any other Space, so that state can no longer persist, but whether something does switch is for the live test. **Archive icon:** the footer's Library/Archive button draws a
   lidded box (own vector path, `kLibraryPath` in `library_views.cc`; no Arc asset).
2. **Pinned split views as one row.** A live pinned split was already one row (`FolderSplitRow`: each page's icon and title, a thin divider, `crescent/split_row.h`). What the owner saw was the
   *imported* split: its node and pages were listed in "Imported pages" as a group because the split node itself is never materialized until its folder is first opened, and a page inside a
   not-yet-native split was not recognised as waiting for its folder. `BuildImportedCatalogPage` (`imported_state.cc`) now treats a pinned split inside a native folder as waiting there (it and
   its pages are not listed); opening the folder creates the pins and joins them, as before, and the row is then the native `FolderSplitRow` in its own folder. Records already on disk render
   this way with no re-import (the catalog reads the stored records). A split that is still listed (a Today split, one whose folder is not native) is now **one row** (`ImportedSplitRow`,
   `imported_pages_view.cc`): each page's icon and short title, a thin bar between them, each elided to fit. A press on any page opens the split (`OpenImportedSplit`): two openable pages
   open as one 2-pane split with Arc's layout; for a layout Chromium cannot make (more than two pages, a page with no usable address) the first two openable pages open as one split and every
   other openable page opens as a tab next to it (`PlanSplitOpen`, `crescent/split_row_policy.h`); a page with no usable address stays in the import, drawn greyed in the row. A 3 or 4 page *pinned* split is
   no longer special: see "Simplified 2026-12-13" below. The row's menu is the split's (Rename, Remove); it is not draggable. Cmd+D, drag and
   Close-to-Archive apply to the native pinned split once it exists. **Limit:** a pending split in a collapsed folder has no row until the folder opens (nothing is shown for it).
3. **Cmd+T finds splits.** A split view (open, or a pinned one that is closed) is one result: both favicons, the titles joined with a thin bar, "Switch to Split View"
   (`CommandBar::TabRow`, `CommandBarRowView`). Either page's title or address finds it (`GroupBarTabs`, `crescent/split_row_policy.h`, scores by its best page); its pages are never also
   listed as "Switch to Tab", and the split the bar was opened over is not offered (`IsExcluded`). Choosing it activates the page it showed last and loads the closed pages (`SwitchToTab`). The empty
   bar's recent and pinned lists group splits the same way. A pinned split of a Space not opened yet (its pins not made) is not offered (the pins do not exist).
4. **Delete Space.** The Space menu already listed Delete Space (title row "⋯" and right-click, a footer icon's right-click; enabled unless it is the last Space). The Manage Spaces cards had no
   menu: a right-click on a card's header now opens the same Space menu. **Not understood:** which menu the owner used; if it was the cards, that is the fix. A Space with no pins (no pinned
   tab, no folder holding a pin, no tabless or imported pin: `SpaceHoldings`, `crescent/space_delete_policy.h`) is deleted at once with no dialog (Today tabs to the Archive as before); one with pins
   shows a dialog (`DeleteSpaceView`, `space_menu.cc`): Crescent's moon, `Delete your “<name>” Space?`, one line, **Move its tabs and folders to [Space ▾]** (the Profile's other Spaces with their
   icons) or **Archive them** (default), Cancel (esc) and Delete (red, ↩). Move (`DeleteSpaceMoving`) keeps each tab's identity and only changes its Space (`SetTabSpace`, a pin keeping its folder, as
   Export into Folder does), re-spaces the Space's folders as they are (`MoveSpaceFoldersInto`, `space_operations.h`: names, nesting, order, collapsed state, a top-level folder stays top level), keeps
   split views (their panes stay side by side), makes pins no tab holds and imported pages never opened into pins first so they move too, and moves what the Archive holds of the Space; then the empty Space is removed.
   The change is the person's own (no `ScopedChangeOrigin`), so sync sees moves of known pages and not a deletion and a creation. Where the moved pages sit among the target's own is where they
   were in the window's tab list.
   **The rule of 2026-12-06 is extended, not replaced (owner, 2026-12-12):** the pages of a deleted Space still always go to the Archive of the Profile's main Space *unless the person chose Move*;
   a Space removed by sync and one deleted with nothing pinned are unchanged.

### Review and live-test round on the same branch (2026-12-13)

Astra's review and the first live test of `dd0aa7dc` found these; each is fixed in code and checked by a smoke (named), **not yet live-tested again**.

- **Archive could execute Move.** The two radio buttons sat in different parents, so Chromium's grouping never unpicked the other; the dialog now keeps one `DeleteChoice`
  (`space_delete_policy.h`, exclusive by construction) and decides from it, never from a button's checked state (`SPACE_DELETE_PASS`).
- **A stale dialog could delete the last real Space.** Every delete path (`DeleteSpace`, `DeleteSpaceMoving`, `DeleteSpaceAsked`) recounts the Profile's real (non-draft) Spaces when it
  commits (`CanCommitDeletion`, `CanRemoveSpace`) and takes the Archive's home Space from the real ones (`MainRealSpaceExcept`). (A chosen target that is gone no longer falls back to the Archive: see 2026-12-13 below.)
- **Other computers could not apply the folder move.** The sync contract keeps a folder in its Space (`native/core/sync/apply.cc`: "a folder stays in its Space"), so a folder that changed
  Space under its id was skipped (`NOT_REPRESENTED`) on a second computer, which kept it in the Space that was deleted. Move now gives each moved folder a NEW id in the target
  (`MoveSpaceFoldersInto` returns old to new; names, nesting, order, collapsed state kept), moves the pins into it (a pin may go to a folder of another Space) and removes the old folder: exactly
  the create, move and remove actions every computer and phone applies today. **No change to `native/core/sync` or the contract version**; `workspace_registry_smoke` checks the re-ided folders. iOS/Hub: nothing to do (only creates, pin moves and removals).
- **Move during an import duplicated pins.** A queued batch of the materializer held the ids and Space it read when the run began. Before each batch it now asks the library and registry again
  (`ImportedPinsStillWanted`) and makes only the pins still wanted in the Space they are in; Move also marks what it made native as materialized (`browser_import_smoke --review`, `IMPORT_SPLIT_FIRST_TWO_PASS`).
- **Every pinned split is one row** (superseded 2026-12-13, below: the listed three/four-page row is gone).
- **Move flattened unopened Today splits.** `MoveImportedSpaceNodes` (`imported_state.cc`) moves every page not made native with the folders and split views it sits in, keeping each page's place under
  its parent and the split's layout; made-native pages and bookmarks are retired.
- **Cmd+T missed saved splits in unopened folders.** `PendingImportedSplits` lists pinned splits whose pins are not made; the bar offers them as "Switch to Split View" rows; choosing one makes the pins in their
  folder (which opens), joins them and opens it (`OpenPendingImportedSplit`).
- **Move reset pin ordering.** A pin keeps when it joined its folder through the move (`GetPinFields`/`ApplyPinFields`), so "Oldest added first"/"Newest" folders keep their order.
- **Right-click on a footer Space icon.** The icon already routes a right-click to the Space menu of that Space (Delete disabled for the last Space); a Ctrl-click now does too and is no click on the icon.
  I found nothing in the code that stops a right-click, so the live test is the check.
- **Delete dialog.** 22 pt padding on every side; the line follows the choice ("Its tabs and folders move to “Work”."); the Delete label no longer re-reads its colour against the dialog's light background
  (it dimmed white text), so it is white on red. Return is Delete and Escape is Cancel, the dialog's own keys.
- **Cmd+T split result.** The titles sit side by side with a thin divider ("Coiled | Compute Engine") and elide only when the row is too narrow (`FlexLayout`, `kScaleToZero`/`kPreferred`).
- **Manage Spaces card.** It lists the Space's imported pins not made yet (`PendingRowsOfSpace`), a pinned split as one "A | B" row; "No pinned tabs yet" shows only when there are none.

## Each computer's open tabs: the desktop's view, "On your other computers" (2026-12-09, branch `feat/open-tabs-view`)

**What exists (task 8 of `docs/desktop-open-tabs-handoff.md`; built on `feat/open-tabs-core`, publishing is another branch):** `OtherDevicesTabs(tree, self_device)` beside `HubNodes`
(`native/core/sync/publisher.{h,cc}`) reads, per Space, the tabs each other device holds under Today, in that device's `pos` order, with its `devices` label and the newest `held.at` it
has in any Space; this device's own held rows are never in the result. `crescent/other_computers_policy.h` (pure) turns that into what a Space shows: a device that is not an
active member is hidden (an unreadable member list hides all), a device silent for 14 days shows "last updated <date>", one silent for 90 days is hidden, labels fall back to
"Another computer" or the phone's word, and two devices with one label are numbered ("Computer (1)", "Computer (2)"); the Hub's Space becomes this computer's Space through
`NodeIds`. `phone_sync.cc` reads the status (this computer's id and the members) in the same task as the apply round's tree read (one parse of the answer, no new network or
polling) and hands the result to the sidebar on the UI thread. `crescent/other_computers.cc` is the section: a collapsed "On your other computers" under Today (above Now Playing and
the Space bar), closed by default and kept per window; grey rows (favicon and title) grouped by computer; a click opens the page as a new Today tab; the menu is Open, Copy Link and
Pin (a new pin). Nothing of another device's tab is ever changed from here. Each row reads as "<title>, on <computer name>".

**Checked:** the core's `crescent_sync_publisher` (new scenario, 16 checks), mutation-checked on the own-row exclusion, the `pos` order, the trashed-Space rule, the device-wide silence,
the label and the shared rows (each broken on purpose, each caught); the policy smoke `other_computers_smoke` (46 checks) compiled and run on the host against the real core with a copy of
`NodeIds`' logic (the Chromium target was not built here), mutation-checked on the 14- and 90-day rules (and their boundaries), the members rule, the unreadable member list, the
web-address rule, the order of computers and phones, the numbering of one label and the label's cut, the row order. Patch 0006 was edited by hand (one added call in
`vertical_tab_strip_region_view.cc` and one source in the browser view's list) and its hunk counts checked; `export-chromium-patches.py` has not been run on it.

**Not checked:** nothing was built or run in Chromium: `other_computers.cc`, `phone_sync.cc`, `folder_views.cc` and patch 0006 are written and read through but not compiled, and no
window was looked at (the row's look, the open section's height, the menu, VoiceOver). **Not done:** (a Mac that joined another Mac's Hub did not show the section; fixed in the entry above) the command bar does not list these tabs; the section shows only the window's Space (the rows of another Space are in the
result, for a later use)

## "On your other computers": the eighth review's fix (2026-12-09, branch `feat/open-tabs-view`)

**Fixed (one item):** **the claim scan read a different file from the one it stamped.** It opened Preferences, stamped the open handle, closed it and reopened the path to read it; a file put in the path
in between paired file A's stamp with file B's claim, and when the path pointed back to A the next scan skipped it as unchanged and kept B's claim. The contents are now read through the same
`base::File` handle the stamp came from (`ReadOpenFileWithMaxSize` in `phone_sync_collector.cc`; the handle is not closed until the read is done), with the same 16 MiB bound as before. Rules kept: no
file = known, no claim; a file that cannot be opened, read, parsed or is over the bound = unreadable, retried by every scan. The open also passes `FLAG_WIN_SHARE_DELETE`, so a handle held for the
read never stops the browser or a sync tool from replacing or deleting the file.

**Accepted limits (the coordinator's decision, documented at `FileStamp`, not fixed):** an in-place, same-length rewrite within the same second that restores the modification time (the POSIX status change
time has one-second resolution); and, on Windows ReFS, two files whose 64-bit file index collides.

**Checked:** see the commit report. **Not checked:** nothing was compiled in Chromium (`ReadOpenFileWithMaxSize` is read through only; it uses `base::File::Read(int64_t, base::span<uint8_t>)`, checked
against the Chromium 160 headers).

## "On your other computers": the seventh review's fixes (2026-12-09, branch `feat/open-tabs-view`)

**Fixed (two items):**

1. **A replaced Preferences file kept its old claim.** The scan skipped a Profile folder it had read whenever the Preferences file's modification time matched; the reviewer atomically replaced the file
   with another claim, keeping size and time, and the old claim stayed. **Chosen: compare the file's identity as well, not read every scan** (the files can be several MB each, and the scan runs often).
   `FileStamp` (`other_computers_rules.h`, standard library only) holds the modification time, size, device and file number (POSIX `fstat` of the open handle; Windows `GetFileInformationByHandle`
   volume serial and file index) and, on POSIX, the status change time (a rewrite in place that put the modification time back). `FileUnchanged(last, now)` is true only when both stamps are valid, both
   have an identity and every field matches; a system that gives no identity is read again by every scan. The stamp is taken from the handle that is then read; a file replaced between the stamp
   and the read is read again by the next scan. `ReadClaimAgain` is unchanged (a failed read is still retried by every scan).
2. **`other_computers_smoke` aborted at the international-host check** (Chromium's IDNA conversion before ICU was started). `//base:i18n` added to the target's deps and
   `CHECK(base::i18n::InitializeICU())` first in `main` (as `content_blocking_smoke` and `links_file_smoke` do).

**Checked:** the new rules run in `other_computers_smoke` on the host with `-DCRESCENT_RULES_ONLY` (58 checks, `-Wall -Wextra`); three mutations were each caught (identity ignored: 4 checks fail; a missing
identity trusted: 1; the status change time ignored: 1). A host probe replaced a file atomically with another of the same size and modification time: the stamps' times and sizes match and
`FileUnchanged` is false; the untouched file is unchanged. **Not checked:** nothing was built in Chromium (`phone_sync_collector.cc`'s `StampOf`, including the Windows branch, and the ICU start in the full
smoke are read through only).

## "On your other computers": the sixth review's fixes (2026-12-09, branch `feat/open-tabs-view`)

**Fixed after the reviewer compiled the changed Chromium files (four items):**

1. **`MenuTally` failed the chromium-style checks** (a `std::set` member with an implicit inline constructor and destructor). Declared out of line and defaulted in the new `other_computers_rules.cc`
   (copy deleted: the views share one through a `shared_ptr`); the file is in the `phone_sync_collect` source set, which the browser view and `other_computers_smoke` both depend on. The other classes
   this branch adds to headers (`OtherComputersFeed`, `OtherComputersMapping`, `Row`, `Group`, `Section`, `CutLink`) are aggregates or already have out-of-line members; the views are in `.cc` files.
2. **A Preferences file that could not be read counted as "no claim".** The scan saved the file's modification time before reading, so a restored copy that was unreadable for a while was marked read
   and never read again once permission came back (the time does not change). Now a read has an outcome (`ClaimRead`): no file = known, no claim; read = known; **exists but cannot be opened, read or
   parsed (`ReadProfileIdClaim` gives nothing) = unknown**, and a folder not read yet is unknown too. Only a known answer for an unchanged file is skipped (`ReadClaimAgain`); an unknown one is read by
   every scan. The host shows nothing until the first scan has finished **and** no folder is unknown (`ClaimsKnown`, `HostLinksOnceScanned`); when that stops being true the section is projected away
   (`ReprojectOnClaims` now also acts on a change in knowing). This reverses the earlier judgement that an unreadable file claims nothing: hiding is preferred to the wrong Profile's rows.
3. **The claim-parser smoke fixture** had one closing brace too few (`phone_sync_collect_smoke.cc`): fixed, and the same slip in the three "registry that cannot be read" fixtures (they passed because
   the JSON was invalid, not because of the registry). New checks for `ReadProfileIdClaim` (not an object = no answer, an object with no id = none).
4. **A host with a space was offered as a row.** `CanonicalUrl` now asks `IsPlainHost` of the parsed host: letters, digits, `-`, `_`, `.` or an IPv6 address in brackets; an escaped space, a control
   character, `<`, a quote and the rest are refused.

**Checked:** the new rules in `other_computers_smoke` run on the host with `-DCRESCENT_RULES_ONLY` (52 checks, `-Wall -Wextra`), and each was broken on purpose and caught (ten mutations: a failed read
skipped, an unreadable folder taken as known, the unknown set ignored, no projection on a change in knowing, the gate removed, no file taken as unknown, a space, a `%` or unchecked bracket content
allowed in a host, a close that always succeeds). **Not checked:** nothing was built in Chromium: `phone_sync_collector.cc` (`base::File` open and its `FILE_ERROR_NOT_FOUND`), `phone_sync.cc`,
`other_computers.cc`'s use of the host rule, `CanonicalUrl`'s new cases (they depend on what `GURL` accepts) and the collector smoke are read through only. A Preferences file that is damaged for good
now keeps the host's section hidden until it is fixed or the folder is removed.

## "On your other computers": the fifth review's fixes (2026-12-09, branch `feat/open-tabs-view`)

**Fixed after a fifth review (two items):**
1. **Rows while two folders claim one Hub Profile id (startup race).** The first apply could project rows before the first asynchronous read of the Profiles that are not loaded had finished, so a
   restored copy with no `DiskReads()` entry claimed nothing and the loaded folder looked like the only owner; finishing the read left that projection in place. Now the host shows **nothing** until
   the first claim scan has finished (`HostLinksOnceScanned(scanned, known, claims)` gives no links, and the feed's mapping says `ready = false`, which projects empty), a folder's claim is read from
   its Preferences text **independently of the Spaces' registry** (`ParseProfileIdClaim`: a copy with a damaged registry still claims its id), and the host looks again at who claims what after every
   read of the unloaded Profiles and at every look (`PhoneSync::NoteClaims`) and projects again when the first scan has just finished or the claims changed (`ReprojectOnClaims`). Turning the
   Hub on again starts a new scan. Rules in `other_computers_rules.h` (new, standard library only).
2. **A row menu that never opened could hide the section for good.** `OtherComputerRow` counted a menu open before `RunMenuAt`, and Chromium 160 can cancel the menu that is already active and return
   before starting the requested one (`menu_runner_impl.cc`); that runner never says it closed. Each open now has a token (`MenuTally::Opened`), balanced exactly once (`MenuTally::Closed` ignores a
   token that is not open): by the runner's closed callback, by the row right after `RunMenuAt` when `IsRunning()` is false (it never started), when the row opens another menu (a reset runner
   says nothing), and when the row is destroyed.

**Checked:** the new rules in `other_computers_smoke` (29 checks run on the host with `-DCRESCENT_RULES_ONLY`, no Chromium), each rule broken on purpose and caught: the scan gate removed, no
projection on the first scan, none on a change, one before the scan, token reuse, a close that closes every open menu, a close that never balances, and `HostLinks` taking an ambiguous id. The whole
smoke (160 checks) also ran on the host with a stand-in `GURL` and `NodeIds`: 150 pass; the 10 that fail are the address-spelling checks the stand-in `GURL` does not do (user names, escaping,
lower-casing). The core's 34 ctests passed in a scratch build (deleted afterwards); `npm test`, the provenance, index and overlay checks pass. **Not checked:** nothing was built in Chromium
(`other_computers.cc`, `phone_sync.cc`, `phone_sync_collector.cc`, `phone_sync_collect.cc` and `phone_sync_collect_smoke.cc`'s new `ParseProfileIdClaim` checks are read through only); no window was
looked at. (A Preferences file that exists but cannot be read claimed nothing then; the sixth review below reverses that.)

## "On your other computers": the fourth review's fixes (2026-12-09, branch `feat/open-tabs-view`)

**Fixed after a fourth independent review (seven items):**
1. **Build, forward declaration.** `class OtherComputersFeed;` in `phone_sync.h` sat inside `namespace crescent::phone_sync` and declared `crescent::phone_sync::crescent::OtherComputersFeed`
   (and so broke every later `crescent::sync::...` there); it is above the namespace now. `mac_sync.h` already declared it at the right level; no other forward declaration was added by the branch.
2. **Build, `ApplyRead`.** The generation counter and the node map were both `hub`; the counter is `hub_generation` everywhere.
3. **Build, includes and calls.** `ui/menus/simple_menu_model.h` (not `ui/base/models/`); `chrome/browser/ui/color/chrome_color_id.h` and `ui/base/metadata/metadata_header_macros.h` added where
   `other_computers.cc` used what they define. Every `#include "..."` of the files the branch adds or changes was checked to exist in the patched Chromium 160 tree (read only); the views and
   navigation calls of `other_computers.cc` (`NavigateParams`, `MenuRunner`, `LabelButton`, `ScrollView`, `WallClockTimer::Start`, ...) were compared with the headers and with the same use in
   `imported_pages_view.cc` and `archive_views.cc`; patch 0006 was applied (with 0001-0005) to a scratch copy of the two files it touches for this branch and gives exactly the patched tree plus the new lines.
4. **A revoked member's rows after an incomplete pull.** `ReadTask` now reads the replica's verified status after a pull that stopped short too (unless this computer was the one removed), and
   `OnRead` applies its membership (`TakeOtherMembers`, the same helper the follow-up read of a multi-pass apply uses) before the round ends. The rows stay as read; nothing is replaced.
   Rule: `MembersReadAfterPull` and `FeedUpdateOf` (`other_computers_policy.h`).
5. **Rows shown in a copy of a Profile.** The computer that hosts the Hub now binds each Hub Profile to the one folder it is read in (`HostLinks(known, claims)`: the folder the host last read it in
   plus every folder whose Profile carries the id now, `ProfileIdClaims()` in `phone_sync_collector`); an id two or more folders claim is bound to none and shows nothing. The sections name the folder
   and `SectionOf`/`StillOffered` ask for the window's folder, as on a joined computer.
6. **Titles behind an open menu.** `RefreshOf(menu_open, differs)` (pure): when the section changes while a row menu is open it is hidden at once, the menu is dismissed (`MenuRunner::Cancel`),
   and the section is built again from the menu's closed callback (a posted task), so no row is removed under its own menu and no title of a revoked computer stays on screen.
7. **One `status` call per apply round.** The host's apply read calls `status` once and gives `&read.device` to `OtherWritersOfStatus`; publishing and the sidebar use the same answer.

**Checked:** `other_computers_smoke` (131 checks) compiled and run on the host with a stand-in `GURL` and `NodeIds` (not Chromium's), mutation-checked: `HostLinks` binding an ambiguous id, `HostLinks`
dropping the known folder, `MembersReadAfterPull` always false and always true, `RefreshOf` swapped and ignoring `differs`, and `FeedUpdateOf` dropping the members-only answer were each broken and caught.
Core ctest (every sync test, scratch build, deleted afterwards). **Not checked:** nothing was built in Chromium (`other_computers.cc`, `phone_sync.cc`, `phone_sync_collector.cc`, `mac_sync.cc`
are read through and compared with the 160 headers, not compiled); the wiring of items 4 and 6 (the status read after a short pull, the menu's dismissal) and the folder binding of item 5 need the
live test; no window was looked at.

## "On your other computers": the third review's fixes (2026-12-09, branch `feat/open-tabs-view`)

**Fixed after a third independent review (two items):**
1. **A pairing closed mid-link no longer leaves the Hub's Profile id on a local Profile.** `DoLinkStep` changes the Profile's sync id before the link is durable. `EndRound` (so every way a round is
   let go of: `PairingClosed`, the watchdog, a write that could not be queued) now asks `LinkCutShort(id_changed, committed, task_asked)` (`mac_sync_policy.h`): nothing to undo when the id was not
   changed or `FinishLink` settled the link; the old id goes back at once when the replica's link task was not yet asked for; and when `LinkTask` is already queued or running, the round's data is
   kept in `cut_links_` and the task's own answer decides (`OnLinkTaskDone`: a cancelled task answers false, a finished one true; `RestoreIdAfterLinkTask`). The id is put back only while the Profile
   still holds the Hub Profile's id.
2. **Every completed read applies its membership.** `FeedUpdateOf(pairing_is_current, tree_read, rows_may_change)` (`other_computers_policy.h`) gives nothing for a closed pairing, rows and
   membership for a read with a usable tree, and membership only otherwise. The host's `OnApplyRead` (generation `hub_generation_`, bumped when a Hub service opens) applies it before the "a Space is
   being moved" and "tree not read" returns; the joined computer's follow-up read in a multi-pass apply (`SendStep`) applies it too. A membership that could not be read hides the rows.

**Checked:** the new pure rules (`LinkCutShort`, `RestoreIdAfterLinkTask`, `FeedUpdateOf`) were compiled on the host and each broken on purpose (swapped branches, the committed guard dropped, the result
inverted, the closed-pairing guard removed): all caught. Smoke cases are in `mac_sync_smoke.cc` and `other_computers_smoke.cc`. **Not checked:** nothing was built in Chromium (`mac_sync.cc`,
`phone_sync.cc` are read through, not compiled) and no window was looked at.

## "On your other computers": the second review's fixes (2026-12-09, branch `feat/open-tabs-view`)

**Fixed after a second independent review (five items):**
1. **A closed pairing's tabs are gone, whatever closed it.** `DesktopSyncJoin::CloseActive` (every path: sign-out, a stale pairing the account service forgot, a switch of account, a move, a rejoin)
   now calls `MacSync::PairingClosed()`: the joined feed is cleared, `pairing_generation_` is bumped, and a round under way ends. A round remembers the generation it was asked under and `OnRead`
   refuses a reply of any other (`ReadIsCurrent`), so a read already in flight cannot put the rows back. `PairingRetired` calls it too (idempotent).
2. **A Profile that only looks like a linked one shows nothing.** The joined mapping keeps the local folder of each (folder, Hub Profile) link (`LinkedFolders`: Hub Profile -> folders); a
   section names the folders it is for (`Section::folders`; empty = the Hub computer's, any folder) and `FolderMayShow` is asked for the window's Profile folder in `SectionOf`, which both the
   drawing and the click-time check (`StillOffered`) go through.
3. **A change of `held` alone is told by the core.** `ApplyJournal` compares `held` (device and `at`) with the other node groups, so a phone claiming a shared Today tab where it already is
   gives `changed: ["<id>"]` (core test `HeldAloneIsTold`; it fails without the line).
4. **A failed membership read hides the rows.** The host's `RefreshStatus` passes the optional to `SetMembers` as it is (`nullopt` = could not be read = nothing shown until verified); the joined
   computer's read already hands `Read` the optional, and a `nullopt` hides everything.
5. **No row that cannot be acted on.** `CanonicalUrl` refuses an address that is more than 8192 bytes once spelled canonically (escaping makes it longer); `Build` lists a row only if
   `IsOpenable` holds for the canonical address, and the menu, `StillOffered`, `OpenHere` and `CopyLink` ask the same predicate.

**Checked:** core ctest (every sync test, scratch build, deleted afterwards); `core_test` `HeldAloneIsTold` fails with the `core.cc` line removed and passes with it; `other_computers_smoke` (106 checks)
compiled on the host with a stand-in `GURL` and `NodeIds` (not Chromium's), mutation-checked: the canonical-length check, the folder rule (always-true, and the folder dropped from the section), the
generation rule (always-current) and the empty-folder-set rule were each broken and caught. **Not checked:** nothing here was built in Chromium (`other_computers.cc`, `mac_sync.cc`,
`desktop_sync_join.cc`, `phone_sync.cc` are read through, not compiled) and no window was looked at; the live-test recipe is in the review hand-back.

## "On your other computers": the review's fixes (2026-12-09, branch `feat/open-tabs-view`)

**Fixed after an independent review (five items):**
1. **A computer that joined another's Hub now sees the host's tabs, and the host sees the joined computer's.** `ActiveMembers(chain_records)` (`desktop.{h,cc}`) is the one reading of the verified
   chain (founder, ordinary members, the Recovery Kit's key as `recovery`, revoked ones gone); `DesktopHub` and `DesktopReplica` both answer `status` with it as `members` (no new call, no protocol
   change). `OtherWritersOfStatus` and `OtherTabsOfAnswer` (`apply.{h,cc}`) turn a local status and tree into who may be shown and what they hold, excluding the reader's own device. `MacSync::ReadTask`
   collects both on the replica's sequence in one task; the UI side keeps them in an `OtherComputersFeed` and projects them through the ids as the round left them, for the linked Profiles only;
   the rows are cleared on unlink, removal from the Hub, a new pairing or another vault, and a read from an old round is dropped with the round.
2. **A row has one address: the canonical one.** `CanonicalUrl` parses once (valid http or https with a host, user name and password removed); rows, Open, Pin, Copy Link, the icon and the fallback title
   use only that; an address that is not one is not listed.
3. **A revocation or a rename shows without a tab changing.** The host's `RefreshStatus` sets the members on the feed; the core's `ApplyJournal` answer says `devices` when a label changed and the
   host's `changed` event is raised for it (with no node ids); a joined computer pulls the revocation itself. A menu's captured action is checked again against the store, the window's Profile and its Space.
4. **Age rules run on an idle computer.** The feed keeps the last verified rows, projects them after the round's ids are installed, and sets a wall-clock timer (it runs through sleep) for the next
   14- or 90-day moment (`NextAgeChange`).
5. **Headings are unique** (`UniqueLabels`: literal labels first, then numbers by device id, skipping used headings); a blank label on macos, windows or linux is "Computer", an unknown platform
   "Another computer".

**Checked:** core ctest (every sync test, scratch build); new: `two_desktop_test` (a hosting and a joined computer each hold a tab and see only the other's; a revocation hides the revoked computer's
rows with no tab activity, on the host and on another member), `apply_test` (`WhoMayBeShown`), `core_test` (`DeviceLabelsAreTold`); `other_computers_smoke` (92 checks) compiled on the host with a
stand-in `GURL` and `NodeIds` (not Chromium's), mutation-checked. **Not checked:** nothing here was built in Chromium (`other_computers.{h,cc}`, `phone_sync.cc`, `mac_sync.cc` are read through, not
compiled); no window was looked at. A joined computer still cannot write its own tabs or label (its command guard refuses `tab.close` and `devices` writes: a later task).

## Each computer's open tabs: the protocol and the shared C++ core (2026-12-09, branch `feat/open-tabs-core`)

**What exists:** SPEC 6.10 (reader version 4: held tabs, `tab.close`, `tab.forget`, the `devices` collection), its reference reducer and `vectors/open-tabs.json`
(`packages/protocol`), and the same rules in the C++ core `native/core/sync` (`kReaderVersion` 4, `Node::held`, `HubNodes` reading `held.device` and `held.at`). The
iOS app compiles that core from `sources.txt`, so it reads version 4 as soon as it is rebuilt. The design is `docs/device-open-tabs.md` and the desktop's work plan
`docs/desktop-open-tabs-handoff.md`. The owner's decisions of 2026-12-09 are recorded there: no reader-version gate and no rollout switch for old phones; the
desktop will show other computers' tabs in a collapsed "On your other computers" section under Today; a pin another device unpins also becomes an open tab on the computer
it came from; a computer's default label is "Computer".

**Not built:** nothing in the browser publishes open tabs, shows other devices' rows, or turns a pin another device unpinned into an open tab. The apply side still reports a tab
under Today as `NOT_REPRESENTED` and acts on nothing. The Chromium side was not built or run. No iOS file changed and the iOS tests were not run.

**Checked:** `npm run test:protocol` and the core's ctests (`crescent_sync_vectors` with every vector file, publisher, apply, e2e, two_desktop and the rest) pass; see the pull
request for the counts.

## Any icon of the Space row can be dragged anywhere; the Spaces page shows every loaded Profile's Spaces (2026-12-09, branch `desktop/space-row-shuffle`)

**What exists:** one order for the whole row in the sidebar's bottom row, across Profiles, kept on this computer (Local State `crescent.space_row_order`, keys `"<profile dir>/<space id>"` or `"<profile dir>"`; not synced). The pure merge is `chromium/crescent/space_row_order_policy.h` (registry order wins inside a Profile; leftover Spaces follow their Profile's last slot; a Profile with no slot goes last; a collapsed Profile keeps its hidden slots; malformed and duplicate keys are dropped). `space_row.h` is the one enumerator: the footer (`SpaceSwitcher::Rebuild`), Next/Previous Space and the swipe pager (`Stops()`), Go to Space N and the Spaces page all read it. Go to Space N (⌃1–9) now counts the whole row and switches as a click does. A swipe commits the Space it previewed, or cancels if that is gone. Every window's footer and the Spaces page observe the pref; a removed Profile's keys are pruned; a Space moved to another Profile keeps its place under its new id.

**The drag:** any icon, including a collapsed Profile's one icon (it takes all its slots). The lifted icon is on its own layer at 1.08 scale with a soft shadow and follows the pointer; the others slide by layer translation (150 ms ease-out, retargeted only when their place changes; at once with Reduce Motion). A drop re-reads the live row, rechecks that the window is normal and the prefs writable, writes Local State, and calls `MoveSpaceTo` only on the dragged Profile's registry and only if its place among its own Spaces changed.

**The Spaces page:** as wide as its cards (`spaces_page_policy.h`: 224 down to 184 before the board scrolls, 1146 for four), allocated in `CalculateHorizontalLayout` (patch 0006) with 320 left to the web page; a visible horizontal scroll bar; the + is a fixed sibling after the board; the sidebar's resize handle is off while the page sets the width; a floating card keeps 48 of the window; cards are as tall as the viewport; columns follow the row; a rebuild keeps scroll position and focus.

**Move to Profile:** on a normal successful move the Space keeps its place in the row (the adopted copy is placed where the row showed it; the saved keys are written once, after the old Profile's loss is committed, from a row captured in memory when the move started). Nothing is written on a failure or a rollback. **Crash recovery of a move is unchanged from main** (journal, repair at the next start, rollback): after a restart in the middle of a move the Space shows after its new Profile's last slot. Making recovery keep the row, and the other recovery gaps the reviews found, is a planned follow-up.

**Checked:** `sidebar_policy_smoke` (SPACE_ROW_ORDER_PASS, SPACES_PAGE_WIDTH_PASS, SPACE_ICON_DRAG_PASS), the build of `chrome`. **Checked live** (macOS, a synthetic five-Profile copy, signed builds of this branch): dragging icons across Profiles with the lift and the others sliding, Escape putting it back, the order after a restart, ⌃2 opening another Profile's Space (build m14); the Spaces page opening without the earlier crash, its bar, no stray line, and a sideways scroll moving the board without switching Space at 1200 points wide (m15); Move to Profile keeping the Space's place in the row (m17). **Not checked live:** RTL, edge scroll, a release over the floating card's clipped part, focus kept across a refresh, the Spaces page at narrow widths, the sidebar on the right or hidden, and the final merged build. See `docs/plans/space-row-shuffle.md` for the live test list.

## Link and image context menus (2026-12-04, carried to main 2026-12-09, #332)

**What exists:** right-click a web link and choose “Open Link in Little Crescent” to open it in a small window in the same Profile. The native new tab, new window, split and private window actions stay in the menu. The action also works for links between local files (a `file:` link from a `file:` page only). The external-link routing preference applies only to automatic routing, not to this explicit choice. On a linked image, the native menu offers both link and image actions: “Save Image As…” saves the source image, and “Capture Image…” saves the clicked image as a PNG through a Save panel. [Linked-image menu on macOS](../research/chromium/link-context-menu/linked-image.png)

**How it opens:** the menu code is in `chromium/patches/0004-pinned-stash-lifecycle.patch` (`render_view_context_menu.cc`, command ids 50114 and 50115 in Chromium's free link-items block). The link opens through `crescent::OpenLinkInLittleCrescent` (`chromium/crescent/quick_window.cc`), which builds Chromium's own `OpenURLParams` for the click (so the page's referrer policy and initiator travel with it) and passes them to the `OpenQuickWindow` overload that takes `LoadURLParams`. The window opens in the Profile of the page that was clicked, and, from a Private window, in that Private profile, with the badge reading “Private” (or “Guest”). The two entries are plain context-menu items: they have no command of their own, so they are not in the command registry, Settings › Shortcuts or `keybindings.toml`, and have no key.

**What was run in the 2026-12-04 build (before it was carried to today's main):** packaged macOS checks covered ordinary links, linked and unlinked images, opening a link in Split View, and capturing from a visible split pane. A link from a Private window opened a private Little Crescent window and respected the page’s no-referrer policy. Capturing an image inside a cross-origin frame produced a PNG at its original 48 × 32 dimensions.

**Changed after independent review (2026-12-09), not built yet:**
- *Referrer.* A link's own policy (`rel="noreferrer"` or `referrerpolicy="…"`, on an `<a>` or an image-map `<area>`: `DynamicTo<HTMLAnchorElementBase>` in Blink's `context_menu_controller.cc`, patch `0009`) travels in its own parameter, `link_referrer_policy`, beside the page's `referrer_policy` (Blink data, mojom, struct traits, params builder). Only commands that act on the link read it: Open Link in Little Crescent, New Tab, New Window, Private window and Split View, Open link with <handler> (a registered web handler for a `mailto:` or other link: it went through `OpenURL()`, which uses the frame's policy, and now through the same parameters as the others), Save Link As and Open Link as App (`use_link_referrer_policy` / `for_link` in the menu and its base class, patch `0004`). Audit of `render_view_context_menu.cc`: every command that opens or saves the link's address is on that list; Open Link in Profile always sends no referrer (a cross-profile open); Copy Link, Add to Reading List, Send to Self and the QR code make no request to the link; Open Image in New Tab, Open Original Image, Save Image As, Copy Image and the media commands act on the image's address and keep the page's policy. On Android, Chromium's long-press "Open in new tab" keeps its upstream limit (its Java bridge forwards only the frame's policy); Crescent's Android app is not built on Chromium here, so nothing is changed there. Open Image in New Tab and Save Image As keep the page's policy, so an anchor's `referrerpolicy="unsafe-url"` can't tell an image host the page's address on a `no-referrer` page. (`rel="noreferrer"` still also lowers the page's policy, as stock Chromium does.) Live check, two hosts: a `no-referrer` page on host A with `<a referrerpolicy="unsafe-url" href="http://B/page"><img src="http://C/pic.png"></a>`; right-click the image, choose Open Image in New Tab and Save Image As: C's log shows no `Referer`; choose Open Link in New Tab and Open Link in Little Crescent: B's log shows the full page address. Repeat with an `<area href=… rel="noreferrer">` and with `<area referrerpolicy="no-referrer">` on a page whose policy is the default: B's log shows no `Referer`.
- *Large images.* Capture Image… refuses an image over 16,000 pixels a side or 32 million pixels in all, as every other capture does; it is refused, never scaled down, and the notice is "Couldn't capture this page". It has its own request, `RequestBitmapForContextNodeWithLimits` (`chrome_render_frame.mojom` and `chrome_render_frame_observer.cc`, patch `0004`), which takes the two limits from `page_capture_policy.h` and passes them to Blink (`WebElement::ImageContentsWithLimits`, patch `0009`; `ImageContents()` is the same code with no limits). Blink refuses by the raster it will make, after it has resolved it and before the bitmap is made: a decoded image by its own size and density-corrected size; an SVG that takes one side from its `viewBox` by the size `ConcreteObjectSize()` gives it (so a small CSS box that a `viewBox` stretches is refused, and a wide box around a `viewBox`-only image that fits is not); a canvas by its own size before the snapshot; a standalone SVG document by the clipboard bitmap's size (`DataTransfer::NodeImageForClipboardWithLimits`, which only lowers Chromium's own 32,768-pixel and 32-million limits). The browser keeps the same check on the bitmap it receives, as a backstop. The new Mojo method is implemented by the renderer's observer and by the two test doubles that implement `ChromeRenderFrame` in the tree (the actor engine's fake and the actor login mock, patch `0004`); Mojo has no default method bodies. Chromium's `RequestBitmapForContextNode` is not changed: Search image with Lens and Search by Image behave as before, including a 48-megapixel photo that reaches Chromium's thumbnail downscaler. Live check: Capture Image… on a 12,000 × 12,000 image and on an SVG with a `viewBox` displayed at 20,000 × 20,000 pixels says it couldn't capture and the renderer's memory does not jump; Search image with Lens on a 48-megapixel photo still opens a result. Also: an SVG with `width="40000"` and a `viewBox` of 2:1, shown at 20 × 20 CSS pixels, is refused (its raster is 40,000 × 20,000); a `viewBox`-only SVG shown in a 3,000 × 100 box saves (its raster fits the box's height, aspect-fitted); a standalone `.svg` tab whose document is over the clipboard bound is refused. For the handler: register a `mailto:` web handler, then right-click `<a href="mailto:x@example.com" referrerpolicy="no-referrer">`, choose Open link with it: the handler's log shows no `Referer`.
- *Windows that can no longer be made.* Little Crescent (every way it opens, including links from other apps and the sign-in window) and the Profile's main-window reveal check `GetBrowserWindowCreationStatusForProfile` first and do nothing when it is not OK, for example when an administrator turns Private browsing off while a Private window is open. The menu item is disabled in that case. Live check: with a Private window open, set `IncognitoModeAvailability` to 1, then right-click a link there: the item is greyed out.
- *File permissions.* A new image, portrait or full-page PNG saved through the Save panel is owner-only (`0600`), whatever the folder or umask; before, new files were made `0644`. A file that is replaced keeps its own permissions.
- *Saving to a chosen folder (fourth and fifth reviews).* Every Save panel (Capture Image/portrait/full page, Export Bookmarks/Data, the Recovery Kit) writes through `crescent::SaveToUserPath` (`user_file_save.h`). It never uses `base::ImportantFileWriter`, which registers the folder with `ImportantFileWriterCleaner`; on Windows that cleaner deletes old `*.tmp` files there, so saving into a project folder could have deleted an unrelated `draft.tmp`. Files inside the Profile keep `ImportantFileWriter`. Fifth review: the temporary file is made by `base::CreateAndOpenTemporaryFileInDir` and written, flushed and `fchmod`ed through that one handle, never reopened by name (a name in a shared folder can point at another file between create and reopen); the writes are 8 MiB chunks (one write over `INT_MAX` crashed); the destination's mode is read with `lstat` before the replace (a symbolic link is never followed: it is replaced by the new owner-only file) and put on the handle, so there is no `chmod` by name afterwards (a capture keeps a replaced file's permissions, `UserFileMode::kKeepExisting`; exports and the Recovery Kit are always owner-only); on Windows the replace is retried 5 times and the save's own temporary file is deleted with up to 8 attempts, as `ImportantFileWriter` does, without registering the folder. Tested in `sidebar_policy_smoke` (`USER_FILE_SAVE_PASS`; the header and that function were compiled and run standalone against the Chromium 160 `base` headers on macOS; the smoke target itself and the Windows paths are not built or run) and `tests/context_menu_limits_test.py`.
- *Capture reply is checked before it is mapped or allocated (fourth and fifth reviews).* `RequestBitmapForContextNodeWithLimits` replies with `chrome.mojom.CrescentCaptureBitmap` (`width`, `height`, `ReadOnlySharedMemoryRegion pixels`; patch `0004`) instead of `skia.mojom.BitmapN32`, whose reader allocated the bitmap before the browser could check it, and instead of a `BigBuffer`, which Mojo copies or maps while it is read. The region arrives unmapped: the browser refuses a reply whose sides are over the limits or whose region length is not `width * height * 4` (`CaptureReplyShapeValid`, tested in `PAGE_CAPTURE_POLICY_PASS`) with the "Couldn't capture this page" notice, and only then maps it, copies it into its own bitmap and unmaps it. The renderer converts to explicit sRGB (`readPixels` into an sRGB `SkImageInfo`), and the browser's bitmap is the same sRGB info, so a wide-gamut image is converted rather than reinterpreted; the PNG encoder writes no profile chunk for sRGB, which readers take as sRGB. The region, conversion and refusal logic were compiled and run in a standalone test against the 160 headers (a Display-P3 bitmap comes out converted, a short or missing region is refused); the Chromium targets are not rebuilt yet. Lens and Search by Image keep Chromium's own request.

**Not yet run on today's main:** the edit was carried over to main `97da5de0` without a Chromium build. The patch applies cleanly to the pinned Chromium source and the pure rules (`CaptureKind::kImage` file name and notice) are in `sidebar_policy_smoke`, but the native build, the smoke and the live right-click checks above are still to be repeated.

## Drag a Space's icon to change the order of Spaces (2026-12-09, branch `feat/space-reorder`)

**What exists:** a Space's icon in the sidebar's bottom row can be dragged along its Profile's icons. The icon follows the pointer, the others make room, and release saves.
Escape, a release anywhere outside what shows of the row, the row being hidden (the sidebar hidden by its key, the floating card leaving), or another app or window taking the front during the press puts everything back; a click still switches and a right-click still opens the menu. The row is not rebuilt between a press and its release. A drag stays inside its Profile's group; a loaded Profile other
than the window's own can be reordered. An overflowing row scrolls while the pointer is near either end, and stops at its start and end. The only thing saved is the order of that Profile's `spaces` list
(`MoveSpaceTo`, `chromium/crescent/space_operations.h`), so every window's row, the Spaces button's menu and Go to Space N follow it. The geometry is
`chromium/crescent/space_drag_policy.h`; the views are in `space_icon_views.cc`.

**Sync:** a new order alone changes the snapshot, is published as the fewest `node.move`s that give that order and is applied through `OrderSpaces`. The Spaces so moved are not always the
one that was dragged: a swap of two neighbours may be sent as a move of the other. When two computers reorder before either has synced, each Space that one of their changes actually moved
takes the place its last mover (the last to reach the Hub) gave it. So from A B C D, if one drags A to the end and the other drags A one place right (sent as a move of B), the result is
B C D A whichever arrives last.

**Where a deleted Space's pages go:** when one pull brings a new order and a deletion, to the Archive of the Space that is first once the pull is applied; the removal names it
(`ArchiveSpaceOf`, `native/core/sync/apply.h`). A deletion with no new order goes where Delete Space always puts it, the registry's first Space that is not the deleted one, even an unfinished
one. The notice names the Space the browser actually used. A joined Mac makes a large pull in batches and writes that notice once per round, when the round ends (however it ends: done, an
error, Stop, the batch limit), so within a round it names where the pages ended up even when a later batch removed the Space an earlier one put them in. The Space is named as it is called when
the notice is written; if it is gone by then, the notice says only "the Archive". The question asked before a large removal names a Space only when what is known then settles it: when an unfinished Space is
first, the first Space is itself to go, or the pull also reorders, it says "the first Space that stays".

**Checked:** `workspace_registry_smoke` (SPACE_ORDER_MOVE_PASS), `sidebar_policy_smoke` (SPACE_ICON_DRAG_PASS), `phone_sync_collect_smoke` (a reorder alone is published),
`mac_sync_smoke` (which Space the notice and the held question name), the core `crescent_sync_apply` test (what a removal and a held removal carry) and `crescent_sync_two_desktop`
(the swap case, and where a deleted Space's archived page lands, an unfinished Space first included).

**Checked live** (a .dev test copy with five and with twelve Spaces): dragging a Space to the front saves the order, both windows' rows follow at once, and ⌃1–⌃3 go to the Spaces in the new order; Escape, a release above the row, another window taking the front mid-drag, and hiding the sidebar (⌘S) mid-drag or mid-press all cancel with nothing saved and no Space switched, and the next click works; a row whose press was cut by hiding shows an order changed in another window once it is shown again; the order survives a restart; a twelve-Space row scrolls while the pointer is held near its end and stops there.

**Known limits:**

* A release during the floating sidebar's slide, over the part of the card outside the window, was not tried live (only the policy smoke covers it).
* Each round writes its own notice. When a pull takes more than one round (an error part way, or more batches than a round makes), an earlier notice may name a Space a later round removes.
* If the browser quits, or the account signs out, while a round is under way, no notice is written for the Spaces that round had removed.
* The first Space is the Profile's main Space (a deleted Space's pages go there, and so does a page whose Space is unknown), so moving another Space to the front changes which one that is.
* No drag in a private window, or in a Profile with one Space. A Profile that is not loaded cannot be dragged.
* If that Profile's Spaces are added, removed or reordered while an icon is held (sync, another window), the drop is ignored.
* A computer that deletes a Space and only then moves another to the front keeps its pages under the old first Space; a computer that receives both at once keeps them under the new first one.
* A drop is not announced to screen readers (the sidebar's other pointer drags are not either), and there is no keyboard way to reorder.
* A new order from another computer puts unfinished (draft) Spaces last, and applies to a Profile with no window once a window of it opens.

## Settings > Shortcuts as a view of keybindings.toml (2026-12-08, #282 PR 4, not yet merged)

**What exists:** Settings > Shortcuts shows each command's keys in effect, tagged **Default**, **Preset** or **File**, and writes its changes into this computer's own section of `keybindings.toml` through the comment-preserving editor, on the config file sequence. Live reload then updates the rows; nothing is kept in prefs. Record replaces the command's keys (`""` lines for the default or preset keys), the priority popup writes the table form, Reset gives the command its default and preset keys on this computer by editing this computer's section only (a line there overrides one of `[all]`), and a key in use by a default, the preset or the file is refused. Settings never changes `[all]`, a line that binds another command, or a line the browser skips as a mistake (it owns only lines the resolver takes); every new text is resolved and compared, for every command's keys, with what the change meant before it is written. Every line that was not one the browser took from this computer's section, in the file as it was before the change, must also still be there byte for byte, whatever the edit made of it (a line past the 1,000-line limit that a removal brings inside it, say); otherwise the change is refused. No change gives another command a key (a default key given up goes back to its own command): where removing a line would wake a second spelling the browser was ignoring, or a line of `[all]`, the line stays and says `""` (or the default command). A file or config folder that is a link or another user's, a read-only file or config folder, a file with a mistake, and a section written as an inline table are not written, and Settings says why in one line.

The choices Settings saved before (`crescent.shortcut_overrides`, Local State) move into the file once, at the first window of a start, for a run that may change the person's files (the real data folder, or `CRESCENT_CONFIG_DIR`/`XDG_CONFIG_HOME` named). The move begins once `keybindings.toml` can be read: while it has a mistake or cannot be read no record is made, and the move is then planned from the file as it is, a line already in it winning. They also move before the first change made in Settings, as a write of their own. They are copied to `crescent.shortcut_overrides_backup` first and cleared, with `crescent.shortcut_overrides_moved` set, only after the move is recorded as done. A line the file already has wins; that, each key such a line leaves a moved command with that its saved choice did not give it, an entry that cannot be read, and a move that failed are listed in `config-status.json`. A failed move keeps the choices, and every change in Settings, Reset All included, is refused until the move is done.

**The move's record** is `Shortcuts Move.json` in the browser's data folder (hashes `from` and `to` of the file's text, `done`, and at most 50 sentences of 300 bytes about what the move left out, so that a try which only records the write still lists them), written whole with a checked result. It is the truth; the two Local State keys above are a tidy-up that may be saved late or not at all, and the `# Moved from Settings › Shortcuts` comment is a note for people that nothing reads. The move is one turn of the config file sequence (`config::RunShortcutsMove`): the record is written before `keybindings.toml`, and marked done after it, before any change that was waiting. A move with nothing to write records done too. Where the record cannot be written or read, nothing is moved. A record is read only as a plain file (no link, pipe or second name) of at most 128 KiB, opened once without following a link and checked on that open file, whose two hashes have the writer's form; anything else counts as unreadable. A try that finds a record that is not done writes only if the file still hashes to `from`; any other text marks it done without writing. A write refused because the file did not look as it did (a change of its time alone counts) is judged by the file read again: another text, a hand save during the write, marks it done; `from`, or a file that cannot be read, leaves the record not done and the choices for the next try. Where that text is not what the move would have written either, `config-status.json` says "Your shortcuts from Settings were not moved because keybindings.toml changed first; Crescent kept the file as you wrote it", with the entries that cannot be read. The record is never removed and its `from`, `to` and sentences never change, whatever failed. If the file was written and `done` cannot be recorded, the sentence is "Your shortcuts were written, but Crescent couldn't record that the move finished", also on a later try that finds the file as the move wrote it. Patch `0008` registers the two new Local State keys.

**How a config file is written** (every one the browser writes): the text read is copied to `<name>.bak`; the new text goes to a temporary file in the same folder, which takes the old file's mode, owner, group, ACL and extended attributes (where one cannot be kept, nothing is written and the reason is one sentence); the file is then looked at once more (bytes, size, time, inode; if it changed, "<name> changed while saving; try again"); and the temporary file is renamed over it. That rename is the only step that touches the live name, and nothing is rolled back. On Windows it is `MoveFileExW` with `MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH`, after the old file's security descriptor and attributes are given to the new one. A missing file (Copy example included) is created by one rename that cannot replace (`renamex_np` with `RENAME_EXCL`, `renameat2` with `RENAME_NOREPLACE`); on a disk that cannot do that, "Crescent can't safely create <name> on this disk; create it yourself". Temporary files a crash left are removed at the next start, before Settings looks at the files, and at the next write: only names this writer makes (a config file; the `.bak` of one it changes, never of a `.jsonc` file; a numbered backup of `settings.toml`, `links.toml` or `commands.jsonc`, its timestamp and attempt number exactly as written), in a config folder that is not a link and is this user's, and never one a write is using.

Parts: `native/core/config/keybindings_edit.{h,cc}` (keys in effect, every edit and the move's steps, no file I/O), `RemoveValue(..., keep_comment)` in the editor, `ConfigService::ChangeKeybindings` and `MoveShortcuts`, `chromium/crescent/settings_shortcuts.{h,cc}` and `settings_view.cc`.

**Known limits:**

* Another program that saves the file between the last look and the rename has its save replaced, as with any editor. The `.bak` holds the text Crescent read, not that save.
* If the move's write meets a hand save, or the browser stops during the move or the write fails and the file is edited before the next try, the saved choices are not written; they stay in `crescent.shortcut_overrides_backup`.
* The "were not moved because keybindings.toml changed first" line goes by the file's text alone: if the move was written, only marking it done failed, and the file was edited before the next try, it says so although they had been moved.
* In a right-to-left language on macOS, Settings treats ⌘[ and ⌘] by their left-to-right commands; clearing or resetting Back or Forward can turn off the other's key. Edit the file instead.
* A `crescent.shortcut_overrides_moving` left in Local State by an unreleased development build is not imported.
* macOS: `com.apple.macl` is kept where macOS allows it, but a save is not refused when it cannot be. A sandboxed editor that was granted the file may need to open it again through its Open dialog; refusing would block every file such an editor has opened.
* Windows: the single rename keeps the file's main stream only (named streams such as `Zone.Identifier` are dropped), and the copied security descriptor omits the mandatory integrity label. This belongs to the Windows work.
* Deleting `Shortcuts Move.json` before Local State was saved makes the move run again. A damaged one stops the move, and every change in Settings, until it is deleted.
* On a disk that cannot rename without replacing, a first `keybindings.toml` has to be made by hand. A saved theme's files and the numbered backups are still made as before (a hard link, or written in place).
* After the move, the old Local State choices are never read again, also not ones an older build saves later.
* What was left out of the move is listed in `config-status.json` only until the browser quits.
* Windows: the link, hard-link and owner reading before a write, the copy of the security descriptor and attributes, and both renames, and the lookup that tells a missing file from one it is denied, have not been compiled; a file owned by a group such as Administrators rather than by the user is refused, and any reparse point counts as a link.
* Linux: the code that keeps a file's group and extended attributes, and the `renameat2` create, have not been compiled.
* The check for another user's file has no test (it needs a second user). The page's own wiring (Reset All off, its question, the recorded key, the warning line) has no test, because no smoke builds the Settings view, and has not been run in a window.
* A copy started with `--user-data-dir` and the default config folder shows the keys but cannot change them.
* A hand-written line in a form the editor cannot change (a key as its own table) is refused with "edit the file".
* Windows and Linux are not built.

**Checked:** the CMake core tests (`crescent_config_keybindings_edit`, which replays the move with a stop and with a hand save before each of its steps, and with each step failing; also with address and undefined-behaviour sanitizers and hardened libc++). The app was built on macOS (with main merged in) and these smokes pass: `command_registry` (2,830 checks, the ⇧⌘C fallback with Inspect Element cleared and not), `file_keybindings` (447), `file_keybindings_menu`, `settings_actions`, `config_service`, `config_core`, `config_reset`, `file_settings`, `commands_file`, `links_file`, `hooks`, `keyboard_policy`, `download_choices`, the theme ones and `sidebar_policy`. **Live,** in a `.dev` test copy with its own data and config folders: the move of seeded old choices (priorities, `""` lines, a retired command listed, the record `done`, a file starting with a byte-order mark); three saves in a row on files Crescent wrote (Record, Reset with an `[all]` line, Reset All); recording the key already shown; Reset keeping an ignored second spelling and turning the key off in place; the warning line; the read-only folder; ⇧⌘C on a `data:` page doing nothing with Inspect Element cleared and inspecting with its key back. Not run live: full screen (would take over the screen; `file_keybindings` checks the priority the edit sheet starts from), a second user, Windows and Linux.

## Library button: new glyph, recent downloads inside the sidebar (2026-12-09, branch `desktop/library-panel-in-sidebar`)

**Was:** the sidebar's Library button drew an archive box, and its recent downloads list (hover, ↓, the button's menu, a download waiting for a choice) opened as a bubble above the button. **Now:** the button draws an original glyph, an open tray with a four-pointed star and two sparks above it (`kLibraryPath`, 20-unit canvas like the footer's "+"); the Library's Archived Tabs page keeps the archive box (`kArchiveBoxIcon`). The list opens inside the sidebar, as in Arc (`SidebarDownloadsPanel` in `chromium/crescent/library_views.cc`): a panel over the lowest rows, the sidebar's full width, its bottom on the footer, as tall as its rows up to 60% of the sidebar (it scrolls beyond), painted with the sidebar's own backdrop lined up with the sidebar's, its top 28 points fading from clear so the rows above show through (and take clicks in the upper half of the fade). It closes on Escape, a press elsewhere in the window, the window losing the front, the window showing another Space, and the sidebar collapsing, narrowing below 160 points or hiding its footer; the keyboard comes back to the button when it was in the list, and the button reports expanded/collapsed. The list, its rows, warnings, the pinned state, the shortcut tip and the button's menu are the same as the bubble's. Tabs on top's Downloads button, the hidden sidebar's corner and a collapsed sidebar keep the bubble. The geometry is a pure policy (`download_indicator_policy.h`, `SidebarListBounds`, `SidebarListFits`).

**Tests:** `sidebar_policy_smoke` gains `SIDEBAR_DOWNLOADS_LIST_PASS`; `tests/library_sidebar_panel.test.mjs` guards the wiring (`npm test` passes). **Not done / not run:** nothing here has been compiled (no Chromium checkout on the computer that wrote it), so `chrome` and `sidebar_policy_smoke` must be built and run; the panel, its fade, its closing rules and the glyph have not been seen in a browser.

## Default keys from the command registry (2026-12-08, #282 PR 3, #314)

**What exists:** the command registry (`native/core/config/command_registry_table.h`) is the only place Crescent's default keys are written, for macOS, Linux and Windows. Chromium's accelerator tables stand unchanged in the sources; one call after each hands it to `chromium/crescent/default_keys.h`, which takes out Chromium's rows for the registry's commands and puts the registry's in. Patches `0001`, `0004` and `0007` no longer write a desktop key into a table or a menu. Android's table is not filled from the registry: `0004` keeps its rows as they were, for Android alone.

| Where a key lives | Now |
| --- | --- |
| `GetAcceleratorList()` (every key on Linux and Windows; on macOS the keys with no modifier) | filled from the registry at start |
| `AcceleratorsCocoa` (the keys macOS menus show, web app menus included) | filled from the registry at start; `kMacMenuKeyCommands` says which commands a menu shows |
| `GetShortcutsNotPresentInMainMenu()` (the other macOS keys) | filled from the registry at start |
| Android's hardware keys | rows in `0004`, unchanged |
| Cmd+Left and Cmd+Right (the page gets them first) | Chromium's own table, unchanged; a test holds it to the registry |
| Cmd+Ctrl+F (a second Full Screen menu item) and Cmd+= (AppKit fires Zoom In) | Chromium's, written by the menu or by AppKit; a test holds them to the registry |
| Command bar, onboarding and folder menu labels | read from the registry |
| Text editing, Escape, Hide, number-pad and media keys, AltGr | Chromium's, as before; not commands of the registry |

No code is generated. `tests/fixtures/chromium_default_keys.json` is a copy of Chromium's own keys, written by `tools/chromium_default_keys.py`: with it, CI checks without a checkout that every Chromium command with a key has an id and that the `chrome` preset gives back exactly what Crescent changes. Before a build, the same file is checked against the sources, so a move to a new Chromium cannot add or move a key unnoticed.

**What changes for a person.** macOS: every key does what it did; only what menus show changes. File > Capture Area shows Shift+Cmd+2 and Window > Extensions shows Cmd+E (they showed no key; the keys are not new, and with no browser window open Cmd+E still does nothing). The app menu and the menu bar now name the same key for a command: Downloads is Shift+Cmd+J (the app menu showed Option+Cmd+L, which still works), Inspect Element is Option+Cmd+C (the app menu showed Shift+Cmd+C, which copies the clean URL), and Split Right is Shift+Cmd+E (the browser's own lookup answered Control+Shift+=, which still works). Windows (not shipped): Copy URL as Markdown is Ctrl+Shift+X and Inspect Element Ctrl+Shift+4, as Ctrl+Alt is AltGr there and Ctrl+Shift+F is DevTools' Search. Linux (not shipped): unchanged. Android: unchanged. Settings > Shortcuts calls `tab.new` "New Tab (opens the Command Bar)"; no command opens a plain New Tab page.

**Owner decision (2026-12-08):** on Windows, Inspect Element is Ctrl+Shift+4 and Copy URL as Markdown stays Ctrl+Shift+X. Both are free of Chromium's, DevTools' and text editing's keys; some web editors use Ctrl+Shift+X for strikethrough.

**A key given to a menu item in System Settings** (Keyboard > App Shortcuts) runs that item, Capture Area and Extensions included, from the menu, even when it is the key the item shows by default. With no browser window open it runs the items that work without one (Extensions does; Capture Area, as in Chromium, does not). Only the key those two items show by default, when nobody gave it, is passed on to the hidden shortcuts.

**Known limits:** two things still name a key by hand: Chromium moves Cmd+W between Close Tab and Close Window by looking for the letter, and Crescent's Settings lists the page-first Cmd+Left and Cmd+Right itself. Give another menu item the key Extensions shows (Cmd+E) in System Settings, and an item that comes after Extensions in the menus loses to it, as AppKit does with two items on one key. Windows and Linux are not built.

**Tests:** `tests/command_registry_defaults_test.py` (registry against Chromium's keys, the patches, the sources, and Android's whole table in order against `tests/fixtures/android_accelerators.json`, recorded from the table before this change); `command_registry_smoke` (links the browser's `GetAcceleratorList()`, menu map, main menu builder and shortcut lookup; checks the menus of a browser window and a web app's, presses keys, gives menu items keys as System Settings does, and moves a key by the file and by Settings); `crescent_config_keybindings` (the preset's Windows line). The latest smoke was compiled and run outside the build tree, with the flags `gn gen` gives it, against an existing component build's libraries; `app_controller_mac.mm` is not linked by any smoke, and nothing was pressed in a running browser.

## Opt-in theme sync, browser half (2026-12-08, #281 PR 4b, #313)

**Settings > Account > Sync my themes** (`settings.toml` `[sync] themes`, off by default, one per computer) keeps the person's own themes the same on their computers through the personal Hub; synced themes' cards say "synced", the question before every synced theme is deleted is on the same page (**Delete everywhere** / **Bring them back**), reasons are listed there and under `themeSync` in `config-status.json`, and anything sync replaces or removes is kept in `theme-backups/<id>/<UTC time>/` (newest 10 per theme). The manual's themes page describes it.

Parts: `native/core/sync/theme_host.{h,cc}` (what is remembered, the folder marker, the quiet time, the answers to the question, what to show), `chromium/crescent/theme_sync_files.{h,cc}` (reading and writing theme folders and backups), `theme_sync_host.{h,cc}` (the pass, on the config file sequence), `theme_sync_browser.{h,cc}` (through the Hub, or through a joined computer's replica). The memory is `Crescent Theme Sync.json` in the browser's data folder.

A theme that cannot be written is listed as `CANNOT_WRITE` and tried again after 5 seconds, then twice as long each time up to 5 minutes. Passes follow the config watcher, with a look every 30 seconds beside it; nothing runs while sync is off. A joined computer sends a theme command an earlier try left queued before its next look.

Checked (after the review fixes): the CMake core tests; `theme_sync_smoke` (291 checks, its second computer a joined one with its own replica; also with address and undefined-behaviour sanitizers and hardened libc++), compiled with the Chromium build's flags and linked to its `//base` outside the build tree; `theme_sync_browser.cc` and `settings_view.cc` syntax-checked with those flags. **Not checked: the review fixes have not been built in the Chromium tree, and nothing has been run in a browser.** That the Settings button sends the themes listed when it was drawn, and that the config watcher starts a pass, are compiled only.

Known limits:
- A linked config or `themes/` folder syncs nothing.
- A theme's new files are all written before any is replaced, and the replacement is noted in the memory first. After a crash part way, the next look finishes it or puts the copy back, and the folder is not sent until then. If the copy is gone too, the folder stays out of sync (`CANNOT_WRITE`) until the person removes its `*.sync-new` files or the folder.
- A removal that has to copy (the backups are on another disk) and then loses only some of the theme's files keeps that copy, the one whole one.
- A joined computer syncs themes only while its last pull from the Hub is under a minute old.
- If `themes/.sync-marker` cannot be written, nothing is ever deleted and a theme that differs reads as a different theme of the same name.
- A theme that is held (a link, a hard link, unreadable) or does not load gets no message in Settings, only its code in `config-status.json`.
- Reasons are listed in Settings > Account, not on the theme cards.

For screenshots, with `--user-data-dir` only: `--crescent-theme-sync-qa-view=<id>=<synced|REASON>,...` shows a made-up state (`MASS_DELETE_HELD` brings up the question); its buttons change nothing.

## keybindings.toml: your own shortcuts in a file (2026-12-08, #282 PR 2, #311)

**What exists:** `~/.config/crescent/keybindings.toml` is read, applied and reloaded while the browser runs: `[all]` and one section for each system, `Mod`, `""` to turn a key off, `{ command, priority }`, `preset = "arc" | "chrome"`, `omit_defaults`, and ids of the registry or of `commands.jsonc` entries (the registry's three actions without a command number now run from a key). A line adds a key; the command keeps its others. Order: shipped keys, preset, file, then the choices saved by Settings > Shortcuts for the commands they name (their storage is unchanged; each overridden line is listed in `config-status.json`). Reserved system keys, unknown ids, impossible chords and duplicates are skipped line by line with warnings; a file that does not parse keeps the last good keys. The rules are portable (`native/core/config/keybindings_map.{h,cc}`, for the CLI of #280); `chromium/crescent/settings_shortcuts.*` turns them into accelerators and menu keys. One new registry id, `bookmarks.add_tab` (126 ids), which the `chrome` preset needs. With no file, nothing changes. Manual: [Keyboard shortcuts](manual/keybindings.md).

**Known limits:** Settings > Shortcuts still records into its own storage and may refuse a default key the file turned off (a view of the file is PR 4). Ordinary and private windows only, not web apps or pop-ups. Number-pad and media aliases are not touched. The `chrome` preset cannot restore macOS's Cmd+E (Use Selection for Find, not a command), and its Mod+T opens the command bar, because Chromium's New Tab command does so in Crescent's windows (so `tab.new` does too; the reference file now says so, Settings > Shortcuts keeps its old label, and whether it should open a plain New Tab Page is for PR 3). No example file or Copy example row. Menus built while no ordinary window is in front keep the default keys. On macOS, a `Fn` line whose key without `Fn` is a shortcut too, with `website` or `both` priority, may run that other shortcut when the page lets the key go (Chromium's views look the key up without `Fn`).

**Tests:** `crescent_config_keybindings` (ctest, with `keybindings_conflicts.toml`, a file of known mistakes that all have to be caught on their lines); `ChromePreset` in `tests/command_registry_defaults_test.py` (the preset against the lines the patches replace); `file_keybindings_smoke` (every system) and `file_keybindings_menu_smoke` (macOS menus, `Fn` from real `NSEvent`s), both new Chromium targets.

**Review fixes.** The config service tells its observers nothing while it is destroyed (that crashed `config_service_smoke`). `Fn` chords are read from the system's event on macOS; `Fn` with a function or navigation key, and F21 to F24, are refused there. A Peek's claim on its keys comes before a line's priority again, in the Use Both path and in the Settings popup. A line's priority now reaches macOS's reserved-key check, which passes an empty event. Ctrl with an arrow (macOS) and Ctrl+Alt+F1 to F12 (Linux) are reserved. With the `chrome` preset, File > New Tab keeps Cmd+T and Inspect Element keeps showing Cmd+Alt+C. The examples use keys nothing ships with.

**Not run:** the Chromium build and smokes of the review fixes; no live window, so no physical `Fn` key has been pressed. Linux and Windows: nothing of the browser side has ever been compiled there.

## Opt-in theme sync, core half (2026-12-08, #281 item 4, PR 4a, not yet merged)

The records, rules and guard for theme sync, with nothing visible in the browser; the browser half (PR 4b: the switch, the folder reading and writing, backups, the tags) follows. A theme travels as `theme.<id>`
records of the vault's `settings` collection (SPEC 6.11, `vectors/theme-records.json`); the wire format, the reducer, both Hubs and the reader version are unchanged, and no other vector changed.
`native/core/sync/theme_sync.{h,cc}` encodes and reads the records and plans the three-way merge without file I/O; `themeRecords` returns only those records; a joined computer may now send `collection.*` ops for
theme keys and still no others. Tested with the CMake core tests and the Node protocol tests: every row of the plan, both rules that delete, the guard at queue and at send, and seeded runs of two computers
around a Hub. Not built in the Chromium tree yet, and nothing has run in a browser.

**Review fixes.** A command that could take the synced state past its 16 MiB budget is not made (`VAULT_FULL`), and one the vault did not take is not blindly repeated. Every
synced theme gone at once is held for the person's yes (`MASS_DELETE_HELD`), and a themes folder other than the remembered one deletes nothing. A record this build cannot read is written over
only by a folder changed here. `themeRecords` reads the theme rows alone and answers `NOT_READY` until there is a whole state. The parts of a theme stay after the head in its command: a part replaces its row and
the new head is rarely larger than the old, so no order keeps the old version once an op is refused; half a theme reads as broken, never as a mix.

**Second review fixes.** A theme only ever sent from a computer, never seen in the records, no longer gives way to another computer's theme of the same id (`DIFFERENT_THEME`). "The send did not take" now also reads the
head row's journal `seq`, so a record written back to what it was counts as changed, and one retry follows each time the synced state becomes smaller. A theme half written and then removed is deleted. The
all-themes-gone question counts every remembered theme the vault has and stays asked until answered. A themes folder other than the remembered one is synced as if nothing were remembered. `stateBytes` is never
under the view's size.

**For PR 4b** (`native/core/sync/theme_sync.h` is the contract):
- `ReadThemeRecords(crypto, answer, &input)` fills `records` (each with `queued` and the head's `seq`), `state_bytes` and `state_budget`. Do not plan when it answers false.
- The base file keeps every member of each `ThemeBaseEntry` and gives it back unchanged: `hash`, `no_delete`, `sent`, `sent_over`, `sent_seq`, `sent_bytes`, `only_sent`, `mass_held`. Beside the entries it keeps the
  themes folder's identity (below).
- Call `FinishThemeStep` for every step, the `kNone` ones too: they carry changes to the entry. For `kSend` and `kTombstone`, call it when `command` answered ok, whether or not the records show the change; not when
  it was refused.
- Look again soon after a command is confirmed: until a theme sent from here has been seen in the records, another computer's change to it is taken for another theme of the same id.
- A folder gone for less than the quiet time is passed with `gone` (which holds it like `held`).
- **The themes folder's identity** is a marker file, `themes/.sync-marker`, holding a random folder id and a generation number, not the device and inode: on btrfs (Omarchy's default) a subvolume's device
  number can change between boots, and tools that re-create a folder change its inode. Bump the generation and write the marker only after a pass that changed the base, never on a quiet pass, so writing it
  doesn't wake the folder watcher in a loop. Theme ids never start with a dot, so the scan never reads the marker as a theme.
- `themes_folder_changed`: set it when the marker is missing while a base exists, names another folder id, or has a lower generation than the remembered one (an older backup put back). A false positive costs
  little: edits not yet sent read as `DIFFERENT_THEME` and deletions not yet sent are undone by downloads, with backups; nothing is overwritten. That pass reads nothing of the base: it deletes nothing, an identical folder is in step again and a different one is
  `DIFFERENT_THEME`. Drop the whole base and save the new identity before doing the pass's steps, so a step that fails leaves no old entry behind. No call to `HoldThemeDeletions` is needed for this.
- `MASS_DELETE_HELD`: Settings asks about the themes that say it. Yes: put those ids in `confirm_mass_delete`, and keep each there only until its deletion is accepted or its step no longer deletes. Only those ids
  are released. No ("bring them back"): `HoldThemeDeletions`.
- `VAULT_FULL` can mean the limits, the state budget or a send that did not take. The last is retried by itself once the synced state shrinks; changing the theme also sends it.

**Known limits.** A later build may only widen the joined computer's theme rule: a queued command that its send-time check refuses holds back every later send. Dropping it is not a small change, because the
Hub takes a device's commands with consecutive numbers and one it may already have accepted cannot be given other bytes; it would mean changing the outbox the phones share. A row's journal `seq` is not part of
the serialized state, so after a restart a record written back to exactly what it was is not noticed: a send made before it then counts as not taken until either side changes or the state shrinks.

## Command registry and the keybindings reference (2026-12-08, #282 PR 1, #309)

**What exists:** one list of 125 commands with stable string ids (`native/core/config/command_registry_table.h`): each has a description, a group, the browser command it runs (three have none: Add Left Split, Welcome, Getting Started), today's default keys on macOS, Linux and Windows, and who gets the key first. `chromium/crescent/command_registry.h` reads the same lines for the numbers, and the Settings catalog takes its numbers and labels from it. `tools/keybindings_reference.py` writes `defaults/keybindings.reference.toml`, which ships in the app. Nothing changes for users: saved overrides are still numbers (version 2), no accelerator table or menu changed, and `keybindings.toml` is checked to be valid TOML but not used.

**Not listed:** text editing keys, Escape's close-find-or-stop, the system's Hide, the web app window variants (Cmd+W and Cmd+S there), developer-only UI debugging keys, the branded-build feedback command, tables for other systems, number-pad, media and browser keys, bare Alt, AltGr's repeat of Alt, Little Crescent's global key (#282 PR 5) and Chromium menu items that have no key.

**Found, not changed:** on Windows, Inspect Element (Ctrl+Alt+C, patch 0004) and Copy URL as Markdown (Ctrl+Alt+Shift+C) use Ctrl+Alt, which Chromium forbids there (a DCHECK) because international keyboards type with it. For PR 3.

**Tests:** `crescent_config_command_registry` (ctest: ids, groups, chords, one command per key, every released id unchanged (`command_ids.lock`), an id for each of Crescent's commands and command bar actions, the reference file); `tests/command_registry_defaults_test.py` (runs those checks in the tooling job; with a patched Chromium checkout, every accelerator table, menu key and hidden macOS shortcut on all three systems, and the priorities, which `tools/build-chromium.py` runs before every build); `command_registry_smoke` (new Chromium target). **Not run:** the release builder (`tools/release/ci_build.py`) does not run the comparison with the Chromium sources. The Chromium build passed with the review's checked-index fix; the changes made after it (new id names, the include of the table and its `public_configs`, the smoke's assignable check) have not been built.

## Live theme reload and Follow Omarchy (2026-12-08, #281, not yet merged)

**What exists:** changes under `themes/` (linked folders and files included) show without a restart: every window, Space and Profile whose theme changed repaints, as do the Settings theme cards and the Space theme editor. A save that changes nothing does nothing. A theme that stops loading keeps its last good version, with a line under the cards and in the theme editor and `showingLastGood` in `config-status.json`; a removed folder makes it missing and stored choices are untouched. Where Omarchy has a current theme, **Follow Omarchy** (id `omarchy`) takes its colours from `current/theme/colors.toml` by the palette rules and follows Omarchy's theme switches. The `theme-changed` hook runs only when a choice changes.

**Review fixes:** a theme file wins unless the person changed the value. A Profile's theme options and a Space's look store grain, glow, light/dark and texture only where the person set one that differs from the theme's own; setting it back removes it, so a file edit repaints everyone who has not changed that value. `crescent.theme.defaults_version` 2 drops, once, the stored values that are the theme's own (after version 1's 55/60 step); themes not on this computer and managed registries are left as they are. Exports say version 2, and older imports run the missing steps. Also: Save as theme can no longer put an older theme list over a newer one; Omarchy's state folder itself is no longer watched; only four theme lists are kept in memory; a theme link that points nowhere is retried less and less often; Follow Omarchy with no current theme is not offered rather than reported as an error; Settings redraws only the changed themes' cards; the Omarchy accent dot says "(accent)".

**Held-back watchers (macOS):** a new recursive folder watcher first reads back what happened since it was asked for, and now and then that takes about 20 seconds, during which it reports nothing; an edit made just after a launch then showed only when it ended. Until the watchers of the config folder, linked themes and linked hooks have called once, those are now read again every second (every 5 seconds after a minute). A watcher that the system starts anew later (a watched folder made while Crescent runs) is not covered. Such a read waits while a config or theme file was written within the last 300 ms (at most ten times), and a watcher still unheard from after a minute is logged once.

**Theme's own texture:** the Texture menu and the theme editor's first tile now mean "follow the theme file": choosing it removes the stored texture, and it is the selected one while none is stored. Where a theme's file names a texture, the menu says it ("Theme's own (Dots)") and a **None** choice, stored as `"theme"`, draws without one; looks that had stored that value look as they did. Not yet built or run: this and the smoke changes for held-back watchers need a Chromium build.

**Limits:** Anywhere but Linux, an Omarchy state folder made while Crescent runs is noticed at a restart or the next config change. The last good version is not kept across a restart. A Space's own look made from a theme that paints no grain stores grain 0. A build from before this change draws a look without one of the four with its own default for that theme, and writes all four again when it saves a look: `defaults_version` stays 2, so after going forward again those stay as the person's own choices. The themes that come with Crescent are read at startup only. Live reload has been checked by smokes, and a window's repaint after a light/dark edit on screen (30 launches); the repaint of the cards and the editor has not been checked on screen, and Follow Omarchy has not been run on Linux.

**Sync:** no change.

**Tests:** `theme_live_smoke` (the browser's own start and watchers over temporary folders), `crescent_config_themes` and `crescent_config_loader` (the reserved name, the line, the status list, where Omarchy's folder is); `settings_actions_smoke` and `workspace_registry_smoke` (what is stored and the version 2 step).

## Favorites area holds its size during a drag (2026-12-08, branch `fix/favorites-drag-height-160`)

**Was:** a pinned tab dragged over the empty Favorites card became a Favorite, which shrank the card to nothing; the next mouse move tested the pointer against the 32-point band left, took the pin out again and brought the card back, so the area folded and unfolded on every move. **Now:** the area's size and the band that counts as "inside" are settled once per drag from what the drag holds (`chromium/crescent/sidebar_header_policy.h`, `StartFavoritesDrag`): it shows the rows the grid will have after the drop and lets go only 8 points past the larger of the two sizes. A Today tab or a folder's row dragged there now gets the same size and a dashed tile where it will land. The only Favorite, dragged out, keeps its row until the drag ends.

**Tests:** `chrome` builds with the changes, and `sidebar_header_smoke`, `sidebar_policy_smoke`, `sidebar_shortcut_smoke`, `pin_state_smoke` and `workspace_registry_smoke` pass. All 9 new cases in `sidebar_header_smoke` fail against the old behaviour put back behind the new policy. **Not done / not run:** the drag itself (patch 0006, `folder_views.cc`) has not been tried in a browser; no smoke drives the views.

**Review fixes:** the minimum size and the layout take the container's top from one place, so a held grid leaves no blank band under the pins; a dragged pin the area has stays before the first pinned row and gets the same outline; Favorites added during a drag push the pinned rows down. `chrome` builds with them and the same five smokes pass. Of seven new `sidebar_header_smoke` cases, six fail with their fix taken out of the policy header (the seventh checks that nothing changes at rest). **Not done / not run:** these changes have not been tried in a browser, and no smoke drives the views, so the view code that calls the policy, the outline, and ending a drag as its window closes are only compiled.

**Dragged tile's place:** a live drag then showed the dragged pin's tile still drawn under the pointer, over the first pinned row, while a drop would have made it a Favorite. While the pointer is below the grid but still in the held area, where the pinned rows moved up to, the tile is now drawn in the slot of the grid's last row where it will land; inside the grid's rows and outside the area it follows the pointer as before. `chrome` builds with it and the same five smokes pass. In `sidebar_header_smoke`, the case for the tile below the grid fails with the tile left under the pointer, and the case for a tile inside the grid fails with the tile snapped anywhere in the area. **Not done / not run:** the drag has not been tried in a browser again.

## Moving the Hub to another computer, phase 1 (2026-12-07, #274, PR #302)

**What exists:** a joined computer's Settings > Account has **Make this computer the Hub…** (design: [docs/design/hub-switch.md](design/hub-switch.md); the section "As built" lists every difference from it). The Hub computer (A) is asked whether it can be moved, the person confirms (the confirmation names the Hub Profiles that will be added, the Profiles kept on this computer only, and devices that cannot follow yet), A freezes (it answers every write `UNAVAILABLE`, so clients keep their queues), makes a checkpoint at its journal head and a record of the move (`hub.move`, SPEC 8.9) signed with its own Hub key, and offers the Hub to the new computer (B) at the account service. B seeds a Hub from its own replica after checking that its tree is the checkpoint exactly, **accepts** (the one commit point: a single conditional write on the account row) and swaps its folders; A learns it from the account service, becomes a joined computer with its own device key kept, and both end with one retired folder (`Crescent Retired Client …`, `Crescent Retired Hub …`); the old Hub shows a notice that the Hub moved (the new Hub's own row already says "This computer is your Hub.", so it has no notice). The account's `relationship` id, the vault, its keys, every device key and the Recovery Kit do not change; nothing is paired again. Every step reads what is on disk and can be repeated after a crash on either side; the old Hub never unfreezes without a cancel the account service confirmed, and B listens only after its accept answered.

**Where:** `native/core/sync` (`hub_move.*`, `DeviceCore::AcceptHubMoves`, the frozen Hub and `/v2/hub/move/*` and `/v2/handover` in `hub_server.cc`, `DesktopHub::StageFromReplica`, `DesktopReplica::StageFromHub`), `packages/protocol` (SPEC 8.9, `hub-move.json`, vectors), `chromium/crescent/hub_move_policy.h` (the rules and every sentence), `hub_move.{h,cc}` (both computers, restartable, Local State `crescent.hub_move`), `phone_sync`, `sync_replica_service`, `desktop_sync_join`, `mac_sync`, `cloud_account` (it stands aside during a move), Settings. Account service: `crescent-cloud` PR 6 (`offer`, `accept`, `cancel` on `POST /api/hub-setup`, migration `0006_hub_move.sql`), merged and deployed to accounts-dev and, with the owner's approval on 2026-12-08, to production (version `e40429f4`; production had run code from before 25 November, so this deploy also brought crescent-cloud #2 to #4 and migrations `0003` to `0006`).

**Tests (2026-12-07):** `ctest` in `native/core/sync` 13 of 13 (including `crescent_sync_hub_move`: round trip, no loss or double, a stale phone, not level, every refusal, a crash at every step on either side, six moves there and back, a Profile the new Hub lacks); `npm test` 214 of 214 (protocol vectors, both Hubs, `tests/hub_move_settings.test.mjs`); on the Mac mini the 30 Chromium-built smokes (`tools/chromium-sync-core-smoke.py`, 1,767,335 checks) including `hub_move_smoke` (every state and fact combination of both computers, the swap and demote lists cut anywhere, the words), `sync_hub_service_smoke` (a frozen Hub restarts frozen, refuses writes with `UNAVAILABLE`, answers reads, and takes what a device queued once when the move ends) and `mac_sync_smoke` (a pause holds every round); `cloud_account_smoke`; the full `chrome` build (exit 0); `node tools/chromium-hub-move-qa.mjs` on the Mac mini with that build: two real headless browsers on two user data folders and a fixture account service that follows the rules of `offer`/`accept`/`cancel` passed (cancel leaves the row and the Hub as they were; the move changes the owner once with the same `relationship`, B has `Crescent Sync/` with its Hub opened on the staged stores and one `Crescent Retired Client …`, A has a client folder and one `Crescent Retired Hub …` and is up to date through B, A's trace shows prepared, frozen, offered, moved in that order).

**Two real Macs (2026-12-08, accounts-dev):** scenario K of [docs/qa/two-mac-hub-setup.md](qa/two-mac-hub-setup.md) on the MacBook Pro and the Mac mini, signed builds hm1 to hm4: K1 to K12 and K14 to K18 pass, K13 as K18 (the old Hub's account service blocked after its offer; Wi-Fi was not switched off, it carries the test's own connection). A move takes 8 to 12 s, the old Hub frozen about 5 s. Kills of the new Hub while waiting, after accepting and mid-swap, of the old Hub while frozen and while stepping down, and an old Hub that cannot reach the account service after its offer all ended with one Hub and nothing lost or doubled. Eleven findings were fixed (design §14, F1 to F11). The fixes for F10, F11 and the removed notice were checked again on both Macs with the signed hm5 build, including a Hub moved away and back in one browser run (F11).

**Not done / not run:** phones (K19 to K21). Phases 2 to 5 are not built: a third computer or a phone paired to the Hub does not follow the move (it says the Hub does not answer and keeps its queue; the confirmation names such devices), a joined computer cannot take the Hub over when the old Hub does not answer, and Windows and Linux are outside it. The browser's Hub hosts no saved-page files, so no files are copied. A Profile kept on this computer only is added to the Hub by the new Hub's first publish, not by `LinkBaseline` beforehand (design deviation 8: owner to confirm).

## Calmer built-in themes (2026-12-08, #281, not yet merged)

**What exists:** Prism's own surface is a colour wash with no facets: `#1B1732` to `#0D1C21` in Spectrum, `#1B1D22` to `#111317` in Mono, one for every Space. Facets are drawn only where the Facets texture is picked, with the tokens they had before; Smooth, Dots and Ripples go over the wash. The selected row (`#2E2C59`, Mono `#393B3F`), the hovered row (`#202535`, `#222428`) and the sidebar's hairline are lifted from the wash so they still show, the selected row above the hovered one; tabs on top use the same colours. The sidebar, the Space theme editor's tiles and Create a Space panel, the Settings theme cards, the welcome preview, the Library's Space cards and the start page follow it. The five shipped themes (and the code's fallbacks) default to grain 20 and glow 35. Once per Profile (`crescent.theme.defaults_version`, run from Chromium's obsolete-pref migration), a stored grain 55 or glow 60 in `crescent.theme.options` and in each Space's look becomes the new number, unless the theme it is stored for gives another or is not on this computer; nothing else is changed. An export now says `defaults_version` 1 in its `appearance`; an import of one without it changes the numbers the same way, in the theme options and the Spaces' looks. A Prism page capture's card takes the wash's two ends.

**Limits:** a value of 55 or 60 someone picked by hand cannot be told from the default and moves too. A theme of one's own that is not on this computer at the first start of this build (or at import) keeps its old numbers.

**Sync:** no change; looks were not synced then (they are since 2026-12-19: SPEC 6.13).

**Tests:** `theme_smoke` (the wash in both colour modes, its contrast, both accessibility settings), `theme_files_smoke` (Facets digests recorded before the change; Prism's digests and rows, Afterglow's rows and the stored rows updated for the new values), `workspace_registry_smoke` (the migration), `settings_actions_smoke` and `browser_import_smoke` (old and new exports), `sidebar_policy_smoke` (the page capture card).

**Not done / not run:** no browser was launched and no screenshot taken on this branch.

## Themes as data: three colours, Omarchy palettes and Save as theme (2026-12-07, #281 PR 2b, not yet merged)

**What exists:** an Afterglow shade and a Space's picked colours may have a third colour, the middle of the sidebar (`tertiary`, `custom3`, the `sidebar_middle` token). A theme folder with only a `colors.toml` is a theme under a sixth rule set, `palette`, with the palette's hues as its shades. **Save as Theme…** in a Space's theme editor writes the look as a new folder under `themes/`, lists it at once and switches the Space to it. Format, mapping and refusals: [docs/manual/themes.md](manual/themes.md) and `native/core/config/README.md`.

**After review:** a save is refused for a name a theme already has and for a themes folder that already has 64; a palette `accent` that is no hue's colour is a first shade of its own instead of repainting the nearest hue; palette text moves for a panel before the panel does; a saved shade keeps its name when unchanged, else is "Custom"; the Save dialog cannot be dismissed while it writes and grows to show an error whole.

**Sync:** no change.

**Tests:** ctest `crescent_config_themes`; `theme_save_smoke`; `user_themes_smoke`; `theme_files_smoke`'s recordings of the built-in themes are unchanged.

**Not done / not run:** live reload, Follow Omarchy, syncing themes; no browser was launched and no screenshot taken on this branch, so the third-colour controls, the onboarding preview and the Save as Theme dialog (its waiting state and error height) have not been seen on screen. The Windows folder creation has not been compiled.

## Themes as data: a person's own themes (2026-12-07, #281 PR 2a, merged as #301)

**What exists:** a folder `themes/<id>/crescent.toml` in the config folder is a theme, read at startup after the shipped ones (`native/core/config/theme_files.*`, `chromium/crescent/theme_files.cc`). It may start from another theme (`base`, up to 4 deep), pick a `default_shade` and set `[tokens]`, which now apply (the built-in files have none). The pickers in Settings and the Space theme editor list the five, then the person's by name. `ThemeRef` (id, rule set, name) replaces the `Theme` enum as "which theme"; the stored shapes are unchanged except that a choice of a person's theme also holds its `rules` and `name`, so a computer without it draws the rules' theme, says so, and keeps the choice. Contrast pairs the rules keep still win over tokens, and so do the Space's texture, grain and glow and any colour the person picked. `config-status.json` and the Settings line report each folder. The manual is `docs/manual/themes.md`.

**Sync:** no change. The desktop does not fill a Space's synced `meta.theme`; only the phone does, with its own theme names.

**Tests:** ctest `crescent_config_themes`; `user_themes_smoke`; `theme_files_smoke`'s recordings of the built-in themes are unchanged; `hooks_smoke` passes a person's theme id to `theme-changed`.

**Not done / not run:** live reload, `colors.toml`, "Save as theme", Follow Omarchy, syncing themes; no browser was launched and no screenshot taken on this branch.

## Themes as data: the built-in themes are files (2026-12-07, #281 PR 1, merged as #300)

**What exists:** Prism, Afterglow, Lumen, Eclipse and Meridian ship as `defaults/themes/<id>/crescent.toml` (name, summary, rule set, picker label, default scheme, texture, grain and glow, and their shades). `StartBrowserService` reads them once, before any window or Profile, into an immutable catalog (`themes.h`); the preset tables in C++ are gone and only the rules that turn data into `ThemeTokens` stay. Nothing should look different. A theme whose file is missing, broken or has anything the reader warns about stays listed under its rules, with its built-in name, no shades and its rules' fallback colours (Prism looks as usual); a stored shade is kept; `config-status.json` (`themes`) and Settings > Advanced say why. A portable reader and validator (`native/core/config/theme_files.{h,cc}`) also reads `[tokens]` and Omarchy's `colors.toml`, which nothing uses yet. Format and rules: `native/core/config/README.md`, "Theme folders"; user page [docs/manual/themes.md](manual/themes.md).

**Tests:** ctest `crescent_config_themes`; `theme_files_smoke` compares 54,000 combinations of `ResolveTheme`, every picker list and 291 stored-data round trips against recordings of the code on main before the change (`theme_oracle_values.h`), then a damaged install and the startup read. No patch hunk was added.

**Packaging:** only macOS puts the shipped files in the app. Linux and Windows packaging must ship `defaults/**` (`settings.toml`, `links.toml`, `commands.jsonc`, migrations, themes).

**Live check:** in running windows, 14 theme settings and the Settings picker came out pixel-identical to main, on the build before the review fixes (which change no resolved value of the shipped files).

**Not done / not run:** user themes, the picker listing them, applying `[tokens]`, "Save as theme", live reload, Follow Omarchy and sync (later parts of #281).

## Copy example, Reset and migrations (2026-12-07, #279 PR 7, not yet merged)

**What exists:** Settings > Advanced > Config folder has one row each for `settings.toml`, `links.toml` and `commands.jsonc`: "Not created" with "Copy example", "Set in file" with "Reset…", or, with no button, "Linked (managed elsewhere)", "Read-only" or "Can't be read". Copy example writes the shipped commented example (0600, folder 0700) and never replaces anything. Reset asks first, keeps the old file as `<file>.bak.<unix seconds>` (never over an older backup), puts the example in its place and shows a unified diff (at most 400 lines) in a read-only monospaced `views::Textarea`; a file that already is the example is left alone with no backup. The migrations framework (data files in `defaults/migrations/`, applied at the first start of a new version, markers in `config-migrations/` of the data directory, results in `config-status.json` and one line in Settings when one was skipped or failed) ships with **no migration yet**. The rules are in `native/core/config/README.md`, "Copy example, Reset and migrations"; the user manual starts at [docs/manual](manual/README.md).

**Where:** `native/core/config/reset.{h,cc}` and `migrations.{h,cc}` (ctest `crescent_config_migrations`), `RenameValue` in the editor, `config_service.{h,cc}` (`CopyExample`, `ResetFile`, `RunMigrations`), `settings_view.cc` (`ConfigFolderCard`). No patch hunk was added.

**Smoke:** `config_reset_smoke` (the real service and file system, temporary folders, `HOME` moved to one): copy, refused overwrite and a link to nowhere; reset with its backup, modes, collisions, diff, reload, the identical case, links (file, folder, `~/.config`), read-only and an editor saving in the middle; migrations end to end (stock, edits, linked, broken then fixed, refused definition, markers, new install, a second run), the data-directory gate through `StartBrowserService`, and `config-status.json`. `config_service_smoke`'s update test now also runs migrations over a folder of edited, linked and broken files.

**After the review and the first live test (2026-12-07):** the person's copy of an example has its own header (`UserExample`); the line under the rows goes when its file changes; the wording is "Updates keep your changes"; a rename and a remove of the same key are refused; what the editor cannot change is left alone; a failure holds back only that file's later migrations; migrations are capped at 64 KiB and 256 edits; a hard-linked file counts as linked; the diff is in a scrolling box (a text area has no scroll bar and drawn text stops at 10,000 characters).

**Not done / not run:** the rows and dialogs in a running window (the coordinator's live test); Windows and Linux (no packaged defaults folder there yet).

## Hooks (2026-12-07, #279 PR 6, not yet merged)

**What exists:** executables in the config folder, `hooks/<event>` and `hooks/<event>.d/*`, run when something happens: `space-switched <name> <id>`, `theme-changed <theme> <colour mode>`, `download-finished <path>`, `profile-switched <name>`, `post-update <previous> <new>`. Crescent ships no hooks, only a note (`Contents/Resources/defaults/hooks/README`), so nothing runs until the person makes one. The rules (which files run, owner, mode, access-list and folder-chain checks, what the front window is, debounce and order, 4 at once and 32 downloads waiting, 30 s then TERM and 5 s then KILL, the environment, no shell, how the process is started) are in `native/core/config/README.md`, "Hooks". Private and guest windows never fire. Quitting Crescent stops hooks that are still running. `config-status.json` has a `hooks` section and Settings > Advanced a second status line only when a hook failed or is skipped. macOS and Linux; Windows only says so.

**Where each event is wired:** the three state events describe the front normal window and come from one look at it (`hooks_browser.cc`), taken after a window is activated and after `ApplyCrescentTheme` (`theme_apply.cc`, which every change of a window's Space or theme goes through), started by `EnsureSettingsServices`; finished downloads from an observer of each regular Profile's download manager (never one made for this); post-update at `ConfigService::StartBrowserService`, against the version recorded in `crescent-last-version` in the user data folder (on macOS the app's `CFBundleShortVersionString`, on Linux the `crescent-version` file `tools/release/ci_build.py` puts in a release). The processes are started in `hook_process.cc` (`posix_spawn` on macOS, `base::LaunchProcess` on Linux) from their own blocking sequence (`hook_runner.cc`).

**Limits:** on macOS a hook is responsible for itself, so one that touches a protected folder (Downloads, Documents, Desktop) makes macOS ask about the script's program and waits, within its 30 s. A browser that upgrades to this build has no recorded version, so post-update starts with the update after. A Linux development build has no version file and runs no post-update. On Linux a `#!` line with no interpreter, or an ELF file for another machine, is still handed to `/bin/sh` by the C library.

**Smoke:** `hooks_smoke` (the real service, watcher and processes, scripts it writes into its own temporary config folder): every event's arguments (nothing read by a shell), post-update once, not on a first install or a downgrade, the front window's changes, private and guest windows, quiet restores, the `.d` order, a state event's order and latest waiting run, every download, every skip reason, the folder chain and macOS access lists, the launcher alone (no shell, nothing looked up on PATH, its own responsibility and no exception ports), no inherited descriptors, SIGPIPE at its default, the environment, folder, input and process group, output limits and a writer left behind, TERM and KILL, 4 at once, the 32-waiting cap, failures, the debounce and its longest wait, the status line and JSON, hooks added and removed while it runs (also through a linked folder), and a quit that stops a running hook. ctest `crescent_config_hooks`.

**Not done / not run:** the events in a running window: the smoke drives `HookEvents`, not the browser's observers, which need a running browser (the coordinator's live test); Windows and Linux (the Linux launcher is not compiled by this macOS build); "Copy example" and "Reset" (PR 7).

## commands.jsonc: command-bar entries in a file (2026-12-07, #279 PR 5b, not yet merged)

**What exists:** `commands.jsonc` in the config folder holds a `"commands"` list of entries (`id`, `title`, `url`, optional `aliases` and `sites`), in JSON with `//` and `/* */` comments and trailing commas. Every Profile's command bar offers the same entries; there is no per-Profile copy and nothing in Settings but the status. An entry is a row like Crescent's own actions (same row, `Action` label and existing icons: the open-in-new icon, the search icon for a template): found by its title or an alias, offered under `@actions` (with nothing typed, `@actions` lists every entry that is offered here; the list scrolls and is not cut to the rows that fit), and run with Return, which opens the page the way a typed page opens (a new foreground tab; Cmd a background tab, Cmd+Shift a new tab in front, Shift Split View; in a blank window and on Cmd+L the tab the bar was opened for, so no Start Page is left behind). A **template** entry (`{query}` in its URL) is found by title or alias too, but its row reads "<title>: type what to search" and runs nothing; when the input starts with one of its aliases, a space and more text, the row reads "<title>: <text>" (the text keeps its capitals), leads the list like an exact action name does, and Return opens the filled URL. `{url}` (the current page's address without its user name, password and fragment, escaped) and `{host}` are filled from the active tab, and an entry that uses either is offered only while that tab shows an http(s) page. `sites` guards an entry: it is offered only while the page is on one of those sites or their subdomains (link routing's "Site is" rule and normalization). Placeholders are filled when the entry runs, escaped as one query component (a space is `%20`; `&`, `#`, `+`, `=`, `/`, `%`, markup and every non-ASCII character are escaped); the `sites` guard and the web page `{url}`/`{host}` need are checked again when the entry runs, against the tab as it is then; a result that is not a valid http(s) address with a host, or an entry that is not offered for this page any more, does nothing (the bar stays as it is) and is logged once per entry and reason. A file change while the bar is open rebuilds its rows; Return on an entry that has gone only rebuilds them. Only the first word typed finds an entry by an alias (the alias, or the start of one of at least 3 letters), and a row that cannot run (a template with no text) never outranks the search. Private windows use the entries as they use the built-in actions. A split pane's bar does not offer them.

**Validation** (one warning per bad entry, the others still apply; "entry 3: ..." with `commands.jsonc: ` put in front by the status line): `id` dotted lowercase `[a-z0-9_]+(\.[a-z0-9_]+)+` (at most 64 bytes), unique, and checked on each file before the overlay: the person's file adds entries with `user.` ids and may use a `crescent.` id only to change, field by field, an entry the shipped file defines (any other `crescent.` id and every other first part is refused with a warning that says to start with `user.`), and the shipped file may only use `crescent.` ids; a warning's number is the entry's place in the file it came from ("entry 3" for the person's file, "shipped entry 3" for the shipped one); `title` has no control, C1, bidirectional or line-separator character and is not only Unicode spaces; an alias may not start with `@` and wins over a search engine's keyword with the same text; a `null` list item refuses that entry only; a file with more than 100,000 values (`ParseOptions::max_values`, TOML too) does not parse and keeps the last good entries; `title` 1 to 200 bytes; `url` starts with `http://` or `https://`, at most 2048 bytes, no space or control character, no login; only `{query}`, `{url}` and `{host}` in braces; **the part between `//` and the first `/`, `?` or `#` is literal** (a placeholder there refuses the entry, so an entry always opens the site it names); `{query}` needs an alias; at most 3 one-word aliases of at most 40 bytes; `sites` non-empty, at most 10; an unknown key or a value of the wrong type refuses the entry; at most 200 entries (a warning for the rest). The Settings › Advanced status line and `config-status.json` list the file with its parse error (line and column) and these warnings; a file that does not parse keeps the last good entries.

**Loader:** `ConfigService` learned the format from the file's name (`.jsonc`): same fail-soft rules, 1 MiB cap, regular files only, symlinks followed and marked, watched and debounced, the merged value being the shipped default overlaid by the user's file. The merge for this file is its own rule (`OverlayCommandsChecked`, which also checks the id rules per file and hands `ResolveCommands` where each entry was written): shipped entries first, a user entry with a shipped id replaces it field by field, other user entries are added after. Today the shipped default sets no entries; the rule is implemented and tested. Crescent never writes the file: `WriteValue`/`RemoveValue` and `PrepareWrite` refuse a `.jsonc` file. The shipped `defaults/commands.jsonc` (inside the app, `Contents/Resources/defaults/`) explains every field, the placeholders and the guard in comments, shows the three examples commented out, sets `"commands": []`, and says that running Crescent's own commands by id comes later (it waits for the registry of #282; the entry keys for it are not defined, and an unknown key refuses the entry).

**Where:** the portable core has the JSONC parser (`native/core/config/jsonc.{h,cc}`: our own, producing `config::Value` with line and column errors, so merge, status and warnings are shared with TOML; `native/core/sync/json` has no comments, no trailing commas and no error positions) and the entry rules (`commands_map.{h,cc}`), ctest `crescent_config_jsonc` and `crescent_config_commands`. The Chromium half is `chromium/crescent/command_file_entries.{h,cc}` (site normalization, matching, escaping and filling, the service's live entries) and `command_bar.cc` (`AppendUserCommandRows`, `RunUserCommand`, `OnCommandEntriesChanged`); what the bar offers and what Return does are decided by `CommandBarEntryRows` and `PlanCommandEntryRun` in `command_file_entries.h` and `CommandBarOpenPlaceFor` in `command_bar_rank.h`, which the smokes test.

**Smoke:** `commands_file_smoke` (296 checks; the real service, file system and watcher): entries matched by title and alias and listed for `@actions`; the site guard (subdomains, look-alikes, query text, no page); `{url}`/`{host}` entries hidden on browser pages, `about:blank`, files and with no page; template filling and escaping (spaces, `&`, `#`, `+`, `=`, `/`, `%`, markup, non-ASCII, quotes, a long text, text kept in its path segment); an address that does not come out valid; a bad entry refused on its own (status line, `config-status.json`); a parse error keeping the last good entries with its line and column; a live edit, a comment-only edit that tells nobody, a deleted file, an empty file, a BOM; the bar's own decisions (a split pane's bar, the `@actions` list, a private window, a row that cannot run, the guard checked again after the page changes, a live edit while the bar is open, an entry that has gone, where the page opens); short aliases and a template's exact title in the ranking; the shipped-default overlay; a refused write that leaves the bytes alone; a symlink; the limits; the shipped default parsing and setting nothing; the brief's example; `StartBrowserService` attaching the entries.

**Not done / not run:** the bar in a running window (the rows, Return opening a page, a private window, a blank window; the coordinator does the live test; the smokes cover the decisions the bar makes, not its views); Windows and Linux; running Crescent's own commands by id (waits for #282's registry); "Copy example to config folder" and "Reset file" (PR 7). No new UI style: the rows use the existing row, label and icons; nothing needs a design.

## links.toml: link-routing rules in a file (2026-12-07, #279 PR 5a, not yet merged)

**What exists:** `links.toml` in the config folder holds an ordered list of `[[route]]` tables (`site` or `contains`, `space` by name, optional `profile`). Each entry is checked on its own (both, neither, empty or too long pattern, unknown key, wrong type, missing or empty Space: ignored with one warning, "links.toml: route 3: ..."; every other entry still applies); the file holds at most 50 routes (a Profile's own list holds 50 too). Patterns are normalized as Settings does for "Site is" and "Link contains" (GURL). A Profile's effective rules are the file's rules that apply to it (no `profile`, or `profile` naming it, case and edge spaces ignored) whose Space name is one of its Spaces, in file order, followed by the Profile's own rules unchanged; the first match wins. The Spaces are looked up by name when a link is routed, so renaming, adding and removing a Space is followed at once, and editing the file changes routing at once (the service's reload). `links.toml` is also read once at startup, before any window, so a link that launched the browser is routed by it. A rule whose Space the Profile lacks is skipped for that Profile; a rule whose `profile` names no Profile is skipped everywhere; both are warnings in Settings for the Profile shown, and only the second is in `config-status.json` (the Profile-dependent part stays out). Settings › Links › Link Routing lists the file's applicable rules first, read-only, each marked "From links.toml", then the Profile's own (still editable, "Add Rule…" and the empty state unchanged), then the warnings and an "Open links.toml" button (opens the file; the config folder when there is none; the file is never created). Settings never writes `links.toml`; a Profile's rules are never copied into it and Export/Import still carry only the Profile's own. The shipped `defaults/links.toml` is a commented example that sets nothing and ships in the app's `defaults` folder next to `settings.toml`.

**Where:** the parsing, checks, cap and name rules are in the portable core (`native/core/config/links_map.{h,cc}`, ctest `crescent_config_links`); the Chromium half is `chromium/crescent/link_file_routes.{h,cc}` (GURL normalization, the Space registry, `LinkFileRoutes` following the service, the model Settings draws) with small changes in `config_service.{h,cc}` (the file's warnings in the status, `SetProfileNames`: the service resolves the file once on its file sequence, hands the result over with the value and writes the Profile-name warning itself; startup read), `quick_window.{h,cc}` (routing, the Profile names), `settings_services.cc` (tells the names when Profiles are added, renamed, removed, shown or left out), `library_profile_observer.cc` (`LinkRouteProfileName`, the one name routing, Settings and the list use) and `settings_view.cc` (the Links card). No patch hunk was added.

**Smoke:** `links_file_smoke` (163 checks, real PrefServices for two Profiles with their own Spaces and rules, the real service and watcher): file rules first then the Profile's own, `profile` filtering by name, a Space or Profile that does not exist skipped with a warning (and in `config-status.json` only for the Profile name), a live edit, a Space renamed, added and removed with no reload, a file that stops parsing keeping its last good rules, bad entries ignored on their own with their warnings (status, status line, `config-status.json`), the cap, Settings' model (file rows read-only and marked, the Profile's own editable, nothing written to `links.toml`, nothing created for an absent file), the startup read (also through `StartBrowserService`), and the shipped default parsing and setting nothing (its commented example is two good rules). Review fixes (second commit of the PR): a long pasted address in `site` and a 72-character Japanese Space name are accepted (limits are bytes: 200 for `contains`, 768 for names), an international site, two Spaces of one name (the first is used, with a warning), the line the card shows when the file does not parse or is too large ("the last rules that read cleanly are still used"), file rows not removable in the card's model, removing an own rule that reads like a file rule, and one function for the Profile name (checked in the three call sites).

**Not done / limits:** Settings' rows are tested through their model, not in a running window (the coordinator does the live test); no smoke covers `quick_window.cc`'s routing call itself beyond `RouteLinkForProfile`, which it uses. `commands.jsonc` is a later PR. Space names are compared with simple case folding (ASCII, Latin-1, Latin Extended-A, Greek, Cyrillic) and no Unicode normalization form. When two Spaces of a Profile share a name, the first one (in the registry's order) is used and Settings says so. A rule for another Profile is not used or shown in a Profile; a link from another app arrives in the Profile used last, and no rule moves it to another Profile (an owner question). A rule whose Space exists in no Profile at all is reported per Profile in Settings but not in `config-status.json`, which would need every Profile's Spaces.

## settings.toml for Peek, Little Crescent, search options and content blocking, and the one-time upgrade (2026-12-07, #279 PR 4, not yet merged)

**What exists:** 15 more keys in the settings map (`native/core/config/settings_map.{h,cc}`), 13 per Profile and 2 for the whole browser, written in words like the first eight: `[peek] shift_click`, `leaving_pins` (bool), `size` (`compact`, `standard`, `large`), `dim` (`off`, `light`, `standard`, `strong`); `[little_crescent] open_links` (bool), `idle_minutes` (0, 10, 60, 720), `hotkey` (`off`, `control_option_space`, `control_option_command_space`, macOS), `remember_site_space` (bool); `[search] suggestions` (Chromium's `search.suggest_enabled`), `hide_ai_overviews`, `hide_ai_other_engines`, `safe_search` (bool), `private_engine` (a keyword in quotes; `""` is the default engine; the map gets a text kind, at most 64 bytes, no spaces or control characters, the same rule as import); `[content_blocking] ads_and_trackers`, `cookie_banners` (bool). Each spec now has a scope (`kProfile` or `kLocalState`). The 13 Profile keys follow the PR 3 rules exactly (the file wins over every Profile, removing a key restores each Profile's own value, the Settings row says "Set in settings.toml for every Profile" and writes that one key, or is disabled with the reason; Export carries the Profile's own value, none when it has none, and Import sets the Profile's own value). The search-engine picker for private windows and the search-suggestions switch go through the same write-back. Not covered on purpose: data (sites remembered for Little Crescent, sites with blocking off, link routes), the default search engine and the engine list (they are the Profile's search database, not preferences), and the new tab page (never a setting, owner decision 2026-12-06; Settings shows no new-tab preference, so there was nothing to cover).

**Browser-wide (Local State):** the two blocking switches are one setting for the whole browser. The file is a second `FileSettingsPrefStore`, of Local State scope, in the command-line slot of Local State's pref service. The attach point is the swap `ChromeFeatureListCreator::ConvertFlagsToSwitches` makes with `UpdateCommandLinePrefStore` after the switches are final (the store made earlier in `CreateLocalState` is replaced in the same function, so nothing reads it): one hunk in patch 0008 there, plus one dependency line in `chrome/browser/metrics/BUILD.gn`. Each layer holds only the keys of its own scope. Settings, and Welcome's ads switch (disabled, with the note), follow the same rule.

**The one-time upgrade** (`FileSettings::StartLocalStateUpgrade`, started by the service's first load of `settings.toml` through `OnConfigFileChanged` → `MaybeRunUpgrade`): each browser-wide setting that Local State holds changed from its default, and that the file does not already set, is MOVED into the user's `settings.toml` through `WriteValue` (comments kept, `.bak` kept, file created when missing), then cleared from Local State once the file's reload holds it, so removing the line gives Crescent's default. It runs only for the person's real browser (config folder named by `--crescent-config-dir`/`CRESCENT_CONFIG_DIR`, or no `--user-data-dir`). Never written: a link, a read-only file, a config folder that is itself a link (marker set), a file with a mistake (no marker, retried next launch). Before the first write: the moved keys and old values go to `settings-toml-upgrade-moved.json`, an existing `settings.toml` to `settings.toml.before-upgrade`. The marker `settings-toml-upgrade.done` is made last (user data directory, and the config folder when it exists and is not a link, so a second data directory adds nothing). The outcome is logged once.

**Smokes:** `file_settings_smoke` now covers each new key in two Profiles with different own values, removal, live edits, write-back (words, comments kept, text and a refused value), a key not in the file writing only the Profile's value, bad values as warnings (and in `config-status.json`), the map tied to the real constants and enums (and `settings_view.cc` has a `static_assert` that the map's `search.suggest_enabled` is Chromium's `kSearchSuggestEnabled`), the export/import list checked against the map, the Local State layer, and the upgrade (only changed prefs, nothing for a value equal to the default or already set in the file, comments kept, backup byte for byte, marker first and once, new install, link, read-only, broken file and no folder left untouched, no marker no upgrade). `settings_actions_smoke` now expects the Peek and Little Crescent settings to be exported only once the Profile has its own value (as for the PR 3 settings).

**Run (Mac mini):** `file_settings_smoke` (795 checks), `config_service_smoke` (348), `settings_actions_smoke`, `settings_icon_smoke`, `theme_smoke`, `sidebar_policy_smoke`, `content_blocking_smoke` (130), `command_bar_smoke`, the core ctest (`crescent_config_settings` and the other config tests), `npm test`.

**Review fixes (2026-12-07):** (1) browser-wide settings are moved, not copied: Settings and Welcome write them to the file (created on the first change) whether or not the file sets the key, the control is disabled with the reason when the file can't be written, and Local State no longer holds a hidden value; (2) the upgrade is skipped for a `--user-data-dir` run with the default config folder (`LocalStateUpgradeAllowed`), and `tools/chromium-test-process.mjs` gives every test browser its own temporary `CRESCENT_CONFIG_DIR`; (3) a setting that policy, an extension or a custodian controls stays locked whatever the file says (`FileSettings::Row(pref, prefs)`, `ChangeOnce`); (4) an unknown `private_engine` keyword shows a note and is logged once; (5) the marker is written last; (6) a hotkey set by the file is registered once and opens Little Crescent in the Profile of the last active window; (7) a linked config folder is never written by the upgrade; (8) Welcome's ads note shows only with its row, a small JSON replaces the full Local State copy, General is redrawn only for a settings.toml change, and `Detach` always lets go of Local State. A key set in the file with no Local State layer is logged at startup.

**Not done / not run:** the Settings rows and Welcome in a running window (the coordinator does the live test); the real startup path of the upgrade in the browser (the smoke calls it through the same service and pref layer, not through `ChromeBrowserMainParts`); the patch hunk in `ChromeFeatureListCreator` is reached only by the build and the reverse-apply check; Windows and Linux. Search suggestions are not in the export (Chromium's own preference; export was not widened).

## settings.toml sets the appearance and sidebar settings for every Profile (2026-12-07, #279 PR 3, not yet merged)

**What exists:** the first settings that come from a file. `native/core/config/settings_map.{h,cc}` (portable, ctest on every OS) is the one table that maps `settings.toml` keys to preferences, in words: `[appearance] mode` (`spectrum`, `mono`), `page_frame` (`rounded`, `square`, `edge`), `favorite_columns` (3 or 4; 5 and 6, from before the cap, still read, as 4), `dim_unloaded` (bool), `tab_size` (`compact`, `default`, `large` = `tab_scale`), `tab_spacing` (`tight`, `default`, `roomy`) and `[sidebar] side` (`left`, `right`), `edge_reveal` (bool). A key that is set in the merged file (shipped default, then the user's file) applies to **every** Profile and wins over that Profile's own value; take the key out and each Profile's own value is back, with nothing ever written to a Profile for this. A key the file does not set is the Profile's own, as before, and no file is created for it. The layer is a `PrefStore` (`chromium/crescent/file_settings.{h,cc}`) in the command-line store's slot of each Profile's pref service, wrapped around Chromium's own `ChromeCommandLinePrefStore` (`chrome_pref_service_factory.cc`, one hunk in patch 0008): it sits above the user's value and below policy and extensions, nothing in Chromium treats a command-line preference as the organisation's (no "managed" notice), `IsUserModifiable()` is false while the file holds the key, and every pref observer of every Profile is told when a file value appears, changes or goes away, so open windows follow an edit of the file live. In Settings (Appearance, and the edge-reveal toggle), a row whose key is set says "Set in settings.toml for every Profile"; its control writes only that one key with `ConfigService::WriteValue` (words, not numbers; a changed-under-it write is tried once more), and the row updates from the reload, not at once; if the file can't be written (a link, read-only, a mistake in it, over 1 MiB, no folder) the control is disabled and the note says why. An unknown key, a wrong type or a word that is not allowed is ignored for that key only and is a warning: in `config-status.json` (`warnings` per file; each file also now has `readOnly`) and, after any error, in Settings › Advanced ("settings.toml: appearance.tab_size can't be \"huge\"; use compact, default or large"). The shipped `defaults/settings.toml` documents every key as a commented-out line with today's default and sets nothing, so nothing changes for anyone with no user file.

**Review fixes (same PR, 2026-12-07):** only the Profile in front (or one of its windows, or any window when none is in front) writes the shared sidebar metrics, and the Dock icon follows that Profile only, so one file change no longer leaves the last Profile told in charge; a change in Settings that finds the file edited under it is routed again by the file as it is then (a key the editor took out goes to the Profile, not back into the file); Export (and the backup before a computer joins the Hub) carries the Profile's own value of the eight covered settings, nothing when it has none, and Import sets the Profile's own value even while the file sets the key; `settings.toml` is read once, at once, in `StartBrowserService` before any Profile's preferences exist, so startup windows are built from the file's values and don't change; the warning count is exact (`moreWarnings` in `config-status.json`); onboarding says "Set in settings.toml for every Profile" under the disabled mode buttons; a Reset button drawn before the key appeared in the file does nothing. `file_settings_smoke` (303 checks) now ties the map to the browser's constants and covers the retry, a private window, the shared metrics, export/import and (in `config_service_smoke`) the startup read. Not tested by a smoke: the patch hunk in the real Profile pref-service creation path (only the build and the reverse-apply check reach it).

**Not done:** the other covered settings (peek, new tab, search, content blocking, ...) and the one-time upgrade are PR 4; per-Profile values are not copied into the file (two Profiles may differ). The file is read a moment after the browser starts, so a window that opens in the first moments can show the Profile's own value for a blink before the file's applies. The Welcome page's colour-mode choice does not show that the file holds `mode` (its write is refused, so it does nothing). Windows and Linux: the map and the layer are portable but have not been built there.

**Run (Mac mini, one computer):** `file_settings_smoke` (212 checks, real PrefServices and the real watcher: each key in words in two Profiles with different values of their own; removing a key restores each Profile's own value and the Profiles' stores are never written; a file edit reaches open pref observers; a Settings change to a file-set key rewrites exactly that value and keeps comments, and to another key writes only the Profile's value and creates no file; a link, a read-only file, a file with a mistake and a missing folder disable the row with the reason; bad values give warnings and keep the Profile value; the shipped default sets nothing), `config_service_smoke` (342), `config_core_smoke`, `config_loader_core_smoke` (164), `settings_actions_smoke`, `settings_icon_smoke`, `theme_smoke`, `sidebar_policy_smoke`, the core ctest. **Not run:** the Settings rows in a running window (the coordinator does the live test), Windows and Linux.

## The config folder loader (2026-12-07, #279 PR 2, not yet merged)

**What exists:** one browser-wide config service (`chromium/crescent/config_service.{h,cc}`), created at startup (`ChromeBrowserMainParts`, after the browser process's main-loop setup) and torn down in `PostMainMessageLoopRun`. The folder is `--crescent-config-dir` > `CRESCENT_CONFIG_DIR` > `$XDG_CONFIG_HOME/crescent` or `~/.config/crescent` (Windows: `%APPDATA%\Crescent\config`); an override that is empty, relative, the root of the file system or exactly `$HOME` is refused, never skipped (an empty `XDG_CONFIG_HOME` is "not set"). It is outside the user data directory. The known files are `settings.toml`, `keybindings.toml` and `links.toml`; each is the shipped default (macOS: `Crescent Browser.app/Contents/Resources/defaults/`, which now holds a comments-only `settings.toml`) overlaid by the user's file. Reads, the watcher (`FilePathWatcher`, recursive, so a folder made later is picked up; a symlinked file's target is watched too), a 300 ms debounce, and every write run on one blocking thread-pool sequence that blocks the browser's shutdown (a queued write is carried out; its debounce and retry timers do not hold a quit back); observers (`ConfigObserver`) and Settings hear on the UI thread. A user file is read up to 1 MiB and only if it is a regular file (a pipe, socket or device is never opened, so it cannot hang the browser: it is `unreadable`, and a write to it is refused); a symlink is read and marked `symlink`; a file that does not parse keeps the last good values and its error is logged once. Only a file that is plainly absent from a folder that is there (or a folder not made yet) is `missing`; a permission error, an unreadable folder, a link to nowhere or a config folder that is a dangling link (an unmounted volume) is `unreadable` and keeps the last good values. A symlink target's watcher has its own error path (the folder's watcher goes on and the target's is made again at the next reload), and the watchers start before the first read. The state of every file is written atomically to `config-status.json` in the user data directory. The write path (`WriteValue`/`RemoveValue`) refuses a symlink, a read-only file, a file over 1 MiB, a file that does not parse and a file that is not a regular file; otherwise it changes one key with the comment-preserving editor, writes the new text and the one rolling `<file>.bak` to unnamed temporary files first, looks at the file again (link or not, size, modification and change time, inode) right before the backup and again right before the replacement, and if an editor saved or a link took its place in the meantime stops with "the file changed while saving; try again" and leaves the file and the backup exactly as they were; then it reads the file back. Settings > Advanced shows the folder, an "Open config folder" button (it creates the empty folder; it is disabled when no folder could be chosen, and the line then says why) and one live status line that changes its text in place, only when the text is different; a broken shipped default reads "Crescent's own defaults could not be read", never "All config files loaded". The portable half (folder rules, layering, status document, write preparation) is `native/core/config/loader.h`, tested by CMake on all three OSes and built into the browser.

**What does not exist yet:** no setting is read from a file (PR 3 makes the first settings come from `settings.toml`), no UI calls the write path, no `commands.jsonc`, themes, hooks, reset or migrations, and nothing is written to the user's folder by anything but the write path. Windows and Linux have the folder rules and tests but no packaged defaults folder.

**Chromium edits:** `chrome_browser_main.cc` (start and stop), `chrome/browser/BUILD.gn` and `frame/BUILD.gn` (the dependency), `chrome/BUILD.gn` (the defaults go into the app's resources); in patches 0004 and 0006.

**Run (Mac mini, one computer):** `chrome` built and packaged as a development app (`Contents/Resources/defaults/settings.toml` is in it); `config_service_smoke` (341 checks: states, fail-soft with the error recorded once, live reload with the real watcher, a folder made after the start, a symlink target edited, a target watcher's error, the write round trip and every refusal, one write = one notification, pipes where files should be (also as a link's target and as the shipped default), unreadable and dangling config folders, empty/root/`$HOME` overrides, a write that meets an editor's save (in place, a link swap, an identical-looking replacement, a file that appears) at both points of the write, teardown, the update test over edited, symlinked, broken, dangling, folder-named-like-a-file, pipe and unrelated files and a symlinked config folder, with a swapped defaults folder), `config_core_smoke` (46,645), `config_loader_core_smoke` (158), `settings_actions_smoke`, `settings_icon_smoke`, `theme_smoke`, the core ctest (21 of 21) and the Node tests pass. **Not run:** the Settings > Advanced card in a running window (the test copy waited on a macOS folder-access prompt, which was not answered), Windows and Linux builds.

## A portable TOML library for config files (2026-12-07, foundation for #279, #281 and #282)

**What exists:** `native/core/config/` (C++20, standard library only, no Chromium, no file I/O, built without exceptions on GCC and Clang): a TOML 1.0.0 parser with line/column errors and hard limits (1 MiB of input, 64 levels of nesting); a value model (tables keep insertion order; path lookup by a list of keys, since keys may contain dots); a serializer; `Merge(defaults, user)` (tables merge key by key, any other user value replaces); and a comment-preserving editor, `SetValue` and `RemoveValue` (text in, text out): an existing value is replaced by its byte span, a new key is added as one line at the end of its section (or a new `[section]` at the end of the file), a removed key takes only its own line(s), inline tables are rewritten whole, LF/CRLF and a leading BOM are kept, edits inside `[[arrays of tables]]` or that would conflict with TOML's rules are refused rather than guessed, and every result is parsed again and compared before it is returned. Floats are converted without `strtod` or a stream, so the locale cannot change what a file means. The README in that directory lists the exact rules and limits.

**What it does not do yet:** it touches no file. The config folder per OS, symlink and read-only checks, backups, atomic writes, the watcher, `config-status.json` and the defaults-then-user loading of real files are the next PR (the loader, #279 PR 1). Nothing in the browser reads or writes a config file yet, and no browser behaviour changed. TOML 1.1 additions are not supported.

**Run (on the Mac mini, one computer):** the core's CMake tests in Release (20 of 20, including `crescent_config`), and the config test again under AddressSanitizer and UndefinedBehaviorSanitizer. **Not run:** GCC and MSVC (CI covers them).

## The old Start Page is gone, and one subtle scroll bar (2026-12-06, owner review of a real screenshot)

**Empty page only (owner decision):** `chrome://crescent-start` is now only the empty page: the Space's gradient and nothing else, with no logo, title, search field, Favorites or recent pages, and no Private or Guest notice. The page's HTML, CSS and script were stripped (no `#field`/`#mark`/`#title`/`#tiles`/`#notice` and no code that could draw them), and every address of the page renders the same, so a restored tab, a typed address or an old `?blank`-less link cannot show the old page. The new-tab rewrite (patch 0008, `search.cc`) sends every new tab, in every window and Profile, to the empty page; only the developer switch `--crescent-stock-new-tab-page` still shows Chromium's own page. A policy's or an extension's new tab page replaces `chrome://newtab` earlier and is untouched. Settings › Appearance › New tab (**New tab page**, **Start Page shows**) is removed with its prefs and its place in the export (an older export that carries them restores nothing for them). Cmd+T was already the command bar, not a page. **Not done / decided for you:** a legacy "Chromium's New Tab Page" Settings value no longer works (it would bring back a logo and a search box); the Private and Guest window notice is gone with the page.

**Subtle scroll bar:** every Crescent-owned `views::ScrollView` (Library: Archived Tabs, Downloads, Media, Spaces board and its items; Settings; Move to; Snapshots; Space theme editor; folder previews; browser import; and the command bar, Quick Window and Space row, whose bars stay hidden) now uses `crescent::UseSubtleScrollBars` (`subtle_scroll.{h,cc}`, look in `subtle_scroll_policy.h`): no track and no background, a 4 px thumb (6 px under the pointer) in the panel's own text colour at about a third opacity, fading in while the panel scrolls and out after a moment. It never asks AppKit for a scroller style, so System Settings › Show scroll bars: **Always** (the legacy white track) cannot change it. The sidebar's tab list keeps Chromium's own `RoundedScrollBar`, which is already a thin fading thumb. Web pages' scroll bars are untouched.

**Run (Mac mini, one computer):** `chrome` built (72 actions) and packaged as a development app; `sidebar_policy_smoke` (`START_PAGE_PASS`, `SUBTLE_SCROLL_PASS`), `page_bar_policy_smoke`, `archive_record_smoke`, `command_bar_smoke`, `settings_actions_smoke` (`NEW_TAB_SETTINGS_PASS`, see the caveat below) and `tests/subtle_scroll_and_empty_page.test.mjs` pass; `tools/chromium-last-tab-smoke.mjs` (headless cases: a new tab, Clear Today in private and Guest windows, the delayed theme, the last page in another Space, restore, and a new case that loads the page at five addresses with six kinds of Space information and finds nothing but the gradient) passes, including with every legacy new-tab setting written to Preferences. Real-window screenshots of the Library Downloads panel (scrolling and idle) and of an empty Space, in a dark and a light Afterglow theme, are in `~/pr260-screenshots` (and `/tmp/pr260-shots`) on the mini. **Not verified:** the Archived Tabs list itself scrolling (a CDP-closed tab leaves one archive row, so it had no overflow; Downloads uses the same scroll view and bar); the headed (`nativeMenu`) cases of the last-tab smoke; macOS with **Show scroll bars: Always** switched on (the bar never reads that setting, but it was not toggled); other panels' bars by eye; the sidebar's Space theme editor, Move to and Snapshots bubbles by eye. **Already failing before this change (not touched):** `settings_actions_smoke` stops at stale Afterglow checks (`afterglow.size() == 5u` and the import-preset list, since Aurora made six presets), so `NEW_TAB_SETTINGS_PASS` was seen on a scratch copy with those two checks bypassed; `tests/provenance.test.mjs` names four files missing from `PROVENANCE.json` (`crescent_export_writer.h`, `mass_removal_policy.h`, `unplaced_policy.h`, `welcome_window_policy.h`).

## Mac to Mac sync, Phase B: the third real two-Mac run (2026-12-06, signed `006fc509`)

**Fixed, not yet run on two real Macs (design section 15; two-Mac QA J13, J16, J19, J30, J33, J34):** (1) an **added Profile** is never offered a sign-in: Welcome opened from it goes by the signed-in account's Profile (step 11 reads as for that Profile), and Settings > Account says the Profile is kept in step through the account signed in on this Mac, on both Macs (`MacSync::AccountLineFor`); a joined Mac's Profile that is no longer linked shows the account line without the sync promise. (2) **J16:** a removed Mac says *Your Hub Mac removed this Mac, so it no longer syncs…* (never `DEVICE_REVOKED`); the Hub Mac names the device (*“Sam’s Mac Mini” was removed. It no longer syncs; nothing on it was deleted.*) and its card is titled *Phones and Macs* once a Mac is listed. (3) **A removed Mac can join again:** **Join your Hub again** (Settings card and Welcome, asked once) sets the revoked pairing's folder aside as `Crescent Retired Client <date time>` (never deleted; not a client-folder name, so it blocks nothing), forgets its links, and joins as a new Mac; the Profile gets the normal step 11 choice. (4) **J13:** Welcome's *Keep them on this Mac only* was lost because Welcome runs in the first-run Profile picker, which has no browser window and the keep needed one; it now works with no window (the asking window, else the most recent one, else the new Profile opens its own). Also: *What happens to its 1 Space?*.

**Run (on the Mac mini, one computer; not on two real Macs):** the 28 Chromium smoke suites (1,500,430 checks; `mac_sync_smoke` 187, `phone_sync_smoke` 137, `profile_delete_smoke` 370), `cloud_account_smoke`, the `chrome` target compiles, and the real browser against the headless Hub passes `chromium-mac-sync-qa.mjs` in the default, `--own-library`, `--empty-registry`, **`--own-library-keep`** (keep answered with no window, as Welcome's picker does; with the old `KeepApart` guard put back on the mini it fails: the choice is taken, the phase stays *choose*, no Profile is made, *Timed out: the keep did not make a new Profile*) and **`--rejoin`** (the Hub removes the Mac with `revoke`; the Mac is let join again, the old folder is set aside whole with `replica.sqlite`, a second pairing is approved as a new device, the choice is asked again, merge links it, the Hub's other Profile is not made twice). The Welcome page's rejoin buttons and words are checked against a pretend account service (`welcome-hub-checks.mjs: checkHubRejoin`, run by `chromium-standalone-onboarding-qa.mjs`, which passes with its Hub-choice groups now five). **Not run:** `chromium-host-relaunch-qa.mjs`; the removal and rejoin against the real account service and two real Macs; Welcome and Settings as seen on screen (Settings > Account for an added Profile, the *Join your Hub again* rows, the Hub Mac's *Phones and Macs* title and removed-device notice); a Profile that was linked before a rejoin is not linked again by it (the Hub's Profiles show as **Add** rows; each **Add** makes a second Profile).

## Mac to Mac sync, Phase B: the second real two-Mac run (2026-12-06)

**Delete Space keeps the pages in the main Space's Archive (owner decision 2026-12-06, extended 2026-12-12 with a Move option, see the first section of this file; not yet run on real Macs):** the pages of a deleted Space (closed tabs, tabless pins, the Archive's older entries of it) always go to the Archive of the Profile's main Space (`MainSpaceExcept`, the first Space that is not the one going), for a local Delete Space and for a Space removed by sync, whichever Space a window shows; a window that cannot use the Archive no longer closes pages without keeping them (sync tries the Profile's other windows, else the Space stays); the Delete Space dialog, the Settings notice and the held mass-removal question name that Space, and the mass-removal hold stays. **Run (on the Mac mini, one computer; not on two real Macs):** the 28 Chromium smoke suites (1,500,416 checks, `mac_sync_smoke` 174, `sync_apply_smoke` 1,310,587, `phone_sync_delete_smoke` 236), `workspace_registry_smoke` (with `MainSpaceExcept`), `archive_record_smoke`, `archive_sequence_smoke`, `browser_import_smoke` (`--sources`, `--crescent-export`, `--review`), `pin_state_smoke`, `sidebar_policy_smoke`, the `chrome` target compiles, and all three `chromium-mac-sync-qa.mjs` variants pass (headless; a Space the Hub deletes goes through the new Delete Space). Not run: the Delete Space dialog and the Settings notice as seen on screen, a local Delete Space with the window showing another Space, two real Macs (J8 again); the notice names the main Space as the Hub's snapshot lists it, which differs from the browser's only if the same round also reorders Spaces.

The same two Macs ran the signed build of `892afb48`. **Verified on the real Macs:** J18 (**Stop syncing this Mac** shows the stopped text and **Connect**), J18a (Welcome on a stopped Mac says *Syncing is stopped* and leaves it stopped; its **Connect** resumes), J27 (**Bring them back here** on the Hub Mac returned all 32 pins within 5 s), the Hub Mac's held wording, the one-row notice, and the mini's recovery from `UNSAFE_OP` after the update (*Up to date*, no refused Profile). **J25, Add, still fails:** a Profile made on the Hub Mac with Add Profile and added on the mini never received the Hub's page, never sent the mini's Home, and Settings said *Up to date*.

**Causes (design section 14):** (1) the Hub Mac's new Profile had no Space, so the Hub held a made-up `home-<profile>` Space; the mini's own starter Space was bound to it, and the planner took every id spelled `home-…` for a Space nothing can be put in (read from the real Macs' `published.json`/`ids.json`, read only); (2) a Profile made with Add Profile has an empty Space registry (no Space title row, Create Space in a dialog window, nothing the Hub Mac can take pages into); (3) nothing said so. **Fixed:** the host lists the Spaces it made up (`PublishSnapshot::made_up_spaces`) and the planner believes the list; the first window of a regular Profile gives it its first Space, Home (`space_menu.cc`, `FirstSpaceGuard`); Settings names what a Profile could not place (*N pages or folders from your Hub could not be placed in X on this Mac*, and *Not everything fits here yet* instead of *Up to date*; the Hub Mac says the same for phones and other Macs); a Stop is the signed-in account's wherever the button is, ends a round under way and is not undone by an answer already on its way; the Settings of a Profile that syncs through this Mac's Hub link show the joined Mac's card and say how it syncs instead of the sign-in prompt and "This directory belongs to a Hub client". **The already-broken pair recovers by itself after the update** (the third `AddedProfile` scenario); a page the mini pinned in its copy before the update is in the mini's Archive.

**Run on one computer:** core 12 of 12 (`apply_test` 1,310,587, `two_desktop_test` 6,399, `link_test` 155); with the old rule put back, 10 and 20 checks fail; on the Mac mini, the 28 Chromium smoke suites (1,500,409 checks, `mac_sync_smoke` 164) and the real browser as a joined Mac (all three `chromium-mac-sync-qa.mjs` variants pass, with the new cases: a new Profile has exactly one Space, a Hub Profile with a made-up Home added with a window in both directions and then healed by the Hub Mac's first real Space, the unplaced line and its removal, Stop and Connect with a change arriving behind the press), `STANDALONE_ONBOARDING_PASS`, `HOST_RELAUNCH_PASS`, the direct onboarding QA. The mini's disk was at 13 GiB free, under the build tool's 16 GiB start floor: with the owner's permission, **this round only**, the build ran from a temporary copy of `tools/build-chromium.py` with a start floor of 12 and a running floor of 11 GiB (not committed; the repo's script is unchanged; free space ended at 12 GiB). Round directory for signing: `/private/tmp/crescent-macsync-d.mini` on the mini (`sign.sh` is there and was not run).

**Not run, or not reproduced:** two real Macs on this build (J25, J29, J30, J31 are to be run); the first Stop press that did not stick was **not reproduced** (three ways for it to be lost are fixed; none shown to be the one); the first-window guard was not broken on purpose in the real browser; the Hub Mac's own loop with the new line in a real browser; the Settings layout of the added Profile's cards and the unplaced line (not looked at); signing.

## Mac to Mac sync, Phase B: what the first real two-Mac run found, and the fixes (2026-12-06)

A MacBook Pro (Hub Mac) and the Mac mini (joined Mac) ran build `265976bf`. Passed on the real Macs: J8 both ways (7 to 14 s, Archive, both notices), the mass-removal hold in all three places with the answers *Remove them everywhere*, *Keep them*, *Remove them here* and (joined Mac) *Bring them back here*, the **Add** row, and the pause itself (nothing moved for 80 s). Broken: **Stop syncing this Mac** showed the Hub Mac's Phone sync card; opening Welcome on a stopped Mac restarted sync; *Bring them back here* on the Hub Mac did nothing; **Add** produced a Profile with a local "Home" Space and, within a minute, *COMMAND_REFUSED:UNSAFE_OP* for every Profile; plus three Hub Mac wording and layout details. Causes, fixes and tests are in [docs/design/mac-to-mac-sync.md](design/mac-to-mac-sync.md) section 13. **None of the fixes has been run on two real Macs**; J18, J18a, J25, J26 and J27 of `docs/qa/two-mac-hub-setup.md` are to be run again, and are marked as failed or partly passed there.

**What was run for the fixes, on one computer:** the core's 12 tests (`link_test` 148 checks including the new ones; the two-desktop oracle now sets `keep_profile_places` on the joined Mac; publisher 131 s, all pass); the 28 Chromium smoke suites on the Mac mini after a clean rebuild of the portable objects (1,500,092 checks; `mac_sync_smoke` 154, `phone_sync_smoke` 133; a first run with stale objects failed 4 publisher checks because `PublishSnapshot` changed layout, which is why the round's build is made with `REBUILD_PORTABLE=1`); the real browser as a joined Mac against a headless Hub, headless, on the mini (`MAC_SYNC_QA_PASS` with `MAC_SYNC_QA_PHASE_B_PASS` in all three variants, starter Profile, empty registry and own library; the new Add-as-pressed case: the Hub Profile's own Space arrives with no starter Space beside it, no error, no refused send, and a page made in the new Profile reaches the Hub); the standalone Welcome QA (`STANDALONE_ONBOARDING_PASS`: looking at Welcome on a stopped Mac does not resume it, it shows *Syncing is stopped on this Mac* with Connect, Connect resumes). Broken on purpose and seen to fail: the Profile-place rule and the seeding (4 `link_test` checks fail).

**Not covered by a test that fails without the fix, and why:** the Hub Mac's *Bring them back here* (the pure rule `mass_removal::AfterSend` is checked, but no harness drives a Hub Mac's loop in a real browser, so that both send paths call it is verified by reading only); the Settings card choice and the Hub Mac's notice row (pure rule checked; the layout was not looked at); the cause of the Hub's Space not arriving on the real Macs was **not reproduced** on the old build (the new real-browser case passes on the new build; the old build has no way to press Add with a window), so whether the Profile-order fault alone explains it is not shown. **Not run:** signing, two real Macs, the Hub Mac's loop in a real browser.


## Mac to Mac sync, Phase B: deleted Spaces and Profiles, mass removals, Add rows, the long poll (2026-12-06)

A Space another device deletes goes from a Mac too (through Delete Space: its pages are in the Archive, nothing is purged), unless the Mac renamed or moved it, it holds something the Hub was never told of, or it is the Profile's last Space. A Profile deleted on a joined Mac affects that Mac only; one the Hub deletes stays on the joined Mac, with a notice, and no longer syncs. A Hub Profile this Mac has no Profile for is an **Add** row in Settings > Account (and the Hub's other Profiles, at most 8, are made once at the first join). More than 25 nodes that are also more than a quarter of a Profile are **held** for the person on both Macs and in both directions (what the Hub brings in, and what this Mac would send), with two answers each. A Profile with a library of its own is saved to a file before it is merged. **Stop syncing this Mac**, devices named with their platform, and a long poll with network-change and wake-from-sleep wake sources are in. Design and what each rule does: [docs/design/mac-to-mac-sync.md](design/mac-to-mac-sync.md) section 12.

**What was run, on one computer** (the MacBook for the core, the Mac mini for the browser): the core's 12 tests (`npm run test:sync`): the two-desktop oracle (Delete Space on both Macs in the random runs, a Profile deleted on each side, a mass of pages lost on each side answered both ways: 6,214 checks by default, 91,835 over 60 seeds × 3 starting states), `apply_test` (1,310,486 checks, 11,488,845 with 25 more seeds, half of them with Spaces that go), the replica test (429 checks, the long poll against a real listener); the 28 Chromium smoke suites on the Mac mini (about 1.5 million checks, `mac_sync_smoke`, `phone_sync_smoke` and `phone_sync_collect_smoke` among them); the real browser as a joined Mac against a headless Hub in three variants (starter Profile, empty registry, own library): `MAC_SYNC_QA_PASS` with `MAC_SYNC_QA_PHASE_B_PASS` in each (Space deletion both ways and the last Space, 70-page and 400-page waves made 150 actions at a time, mass removals held and answered in both directions and both ways, a Profile the Hub deleted let go of, Add and the first-join Profiles, the file saved before a merge, the long poll's latency 250 ms, a look of 458 nodes costing 11 ms); `STANDALONE_ONBOARDING_PASS` (including that Welcome opened as a tab is moved to its own window), the direct onboarding QA and `HOST_RELAUNCH_PASS`.

**Found by that test, and fixed:** the publish gate (both Macs) took the last snapshot sent for what the Hub holds, so a Space the Hub made, applied here and deleted here before anything was sent was never sent; a send was held for pages the Hub itself already had in the Trash; the look's spacing skipped every other tick of the 5 s timer. Reviewer notes from Phase A: (a) the Profile's own id goes back if the link does not complete, (b) a look is spaced by its cost (a look of about 460 nodes: 11 ms), (c) a failed send keeps the "owed" flag. The crash window in `phone_sync.cc` (the record written ahead of the Profiles' preferences) is closed by committing the preferences first.

**Mutation checks:** 16 breaks of the core rules (Space rule, last Space, renamed Space, the threshold and the quarter, hold, confirm, keep, deleted Profile, forgetting another Profile's entries, a trashed Profile, the long poll's answer and its clamp, the oracle's hold and its counts) were each seen to fail a test and restored; 23 breaks of the pure Chromium rules (look gap, wake effects, long poll gate, notices, the send filter and its answers, Welcome's tab rule, the gate's invalidation) likewise. One more core break (a Space under a Profile in the Trash) survived and was removed as redundant: the planner already keeps whatever went with something that stays. Six breaks of the browser's wiring were each seen to fail the real-browser test and restored (Spaces following the Trash off, the mass hold off, the Profile release skipped, the export before a merge skipped, the send hold ignored, the gate not invalidated after an apply).

**What was not run:** signing (the mini's `crescent-release` keychain was locked, so the runs above are on the unsigned build `.cache/chromium/src/out/Crescent` of the mini's checkout); two real Macs; the Hub Mac's own loop (`phone_sync.cc`) in a real browser with Phase B's apply options, hold and device names (it shares the planners and the send filter with the joined Mac's loop and compiles in the same build, and `HOST_RELAUNCH_PASS` ran its apply round, but no phone or second Mac drove it); **Stop syncing this Mac**, the network-change and wake-from-sleep wake sources, and the Hub Mac's device names with a real paired Mac; the pages of a deleted Space in the Archive (the code is the browser's own Delete Space); a real crash during an apply. **Not built:** Add to Hub for a Profile made on a joined Mac, a Space moved to another Profile on the other Mac (B7), Today tabs (Phase C).

## Mac to Mac sync, Phase A: a joined Mac keeps its linked Profile the same as the Hub's (2026-12-06)

A Mac that joins a Hub now brings the Hub's Spaces, folders, pins, Favorites and snooze into the Profile linked to the Hub's, and sends its own changes back, with the same planners the Hub Mac uses for phones (design: [docs/design/mac-to-mac-sync.md](design/mac-to-mac-sync.md), owner decision DEC-SYNC-MACS). A starter Profile links with no question and its starter Space becomes the Hub's first; a Profile that already has Spaces or pins gets one choice in Welcome step 11 and in Settings > Account (add this Mac's Spaces to my Hub, or keep them on this Mac only). The Hub Mac writes `hub.mac` so a joined Mac knows which Profile to link; only linked Profiles are ever read or written, and the replica refuses every command that is not a create, move, text change or trash inside one.

**What was run, on one computer:** the core's tests (`npm run test:sync`, 12 tests: the two-desktop oracle, the link tests, the replica tests among them); the 28 Chromium smoke suites; the Welcome page's QA; the real browser as a joined Mac against a headless Hub (a starter Profile with and without a Space, and a Profile with a library of its own); the Hub Mac QA (`hub.mac` written). Every new group of checks was broken on purpose and seen to fail: 15 of 15 in the core and 15 of 15 in the Chromium rules; of four breaks in the browser's loop, three were caught and one (the record not being updated after an apply) was not, so the oracle, not the real-browser test, covers that.

**What was not run:** two real Macs (the network, sleep and wake, the real Keychain, a large first pull), the Hub Mac's browser in the loop of a real-browser test, the choice's **Keep them on this Mac only** answer (the new Profile and its hand-off window), a Private window in a real browser. **Not built:** Delete Space on either Mac, Profile deletion and the Add rows, other Hub Profiles at first join, the mass-removal hold, Today tabs, the export before a merge, the Hub Mac naming Macs in its device list, long poll and wake sources. Section 11 of the design says exactly where each is.


## Little Crescent opens a page in Today (2026-12-04)

The small window for external links is called Little Crescent. On macOS the row starts with the native window controls, Back, Forward and the current Profile name. The unfocused address shows the site in the centre of the window, including a non-default port. Clicking the address opens the full URL for editing.

“Open in Work” moves the live tab to the top of Today in Work when Work is the current Space. The adjoining chevron opens a searchable list of the Profile’s Spaces, with their own names, colours and icons. Choosing a row moves the tab to that Space. Escape dismisses the picker and leaves the page open.

In a packaged macOS scratch Profile, both the current-Space button and a filtered keyboard selection preserved the tab’s identity and its unsent form text. A remembered destination for the site appeared in the picker and the primary button still opened the current Space. [Toolbar](../research/chromium/little-crescent/open-in-work.png) · [Space picker](../research/chromium/little-crescent/space-picker.png)

## Standalone desktop onboarding (2026-12-04)

First launch opens a setup window before the browser. The welcome, Spaces, pins and sync cards follow the iOS tour. Desktop setup keeps import review, Space creation, privacy and default-browser choices. Appearance is the last step. Pixel and Aurora use the shipped iOS artwork and save their palettes under Eclipse and Afterglow respectively. Lumen remains available to existing Profiles in Settings. The Space color editor can edit Profile defaults before the first Space opens.

On macOS, the packaged development app resumed interrupted setup, opened the requested local page on completion, and skipped setup on the next launch. The native appearance sheet supported Shuffle, Undo and Done in the setup window. Run `tools/chromium-standalone-onboarding-qa.mjs` with the packaged binary and `--headed` to exercise that startup path with a scratch Profile.

## Wake a pin from the sidebar Snoozed section (2026-12-03)

Sleeping pins show the same alarm clock and time as the tab card and All Snoozed page. Hovering or focusing a row reveals its “Wake now” button. The button returns the pin to its folder and keeps the current page open. Pressing the row opens the pin. A due folder pin shows the clock and “Due”. The [packaged checks and native view captures](../research/snoozed/snoozed-section-alarm-2026-12-03/live-checks.md) record the exercised interactions and capture limits.

## Desktop Space icons slide the incoming lists into place (2026-12-03)

Clicking a footer Space icon switches the Space immediately. The pinned and Today lists enter from the clicked icon's side on the trackpad pager's curve, with 320 ms for a full page. A Profile handoff carries the direction once to the window that shows the Space. A second click reuses the remaining distance. Reduce Motion keeps the switch instant.

A scroll over the lists interrupts the icon slide. In the packaged browser, Today scrolled 72 points on the first vertical event, and the first horizontal event started a swipe to the next Space. An unloaded Profile opened its destination after the source sidebar was destroyed. A newer footer click from the same sidebar superseded a pending load.

A left-side Favorite may miss a click early in a rightward entry because its parent’s hit area moves while the tile stays in place.

The packaged development browser passed native same-Profile clicks, rapid reversal, first and subsequent Profile handoffs, a sidebar resize and process-local Reduce Motion. The seven-frame strip records native Views painted at their measured positions. Physical display timing, populated Favorite tile pixels and motion feel remain unverified. [Live checks and frame strip](../research/sidebar/space-slide-in-2026-12-02/live-checks.md)

## Centred desktop command bar (2026-12-03)

The command bar shows five suggestion rows at a time and retains up to eight results. The list scrolls by wheel or trackpad, and arrow keys bring the selected row fully into view, including when selection wraps. The packaged macOS browser measured 720 × 313 pt at every result count from zero through eight. Keyboard selection exposed row six at a 48 pt scroll offset in both Actions and Spaces. Hovering a partly visible row after a wheel scroll kept the offset at 53 pt. Shortening the window by 80 pt moved the panel up 40 pt. All modes centre vertically on the browser window and horizontally on the page or targeted split pane, subject to the short-window top margin and display work area. Short page areas retain a smaller result budget. The idle Start Page field shares the 720 pt maximum and stays 28% down the page. In an 820 pt window the field measured 548 pt and the open panel 556 pt because the page viewport was 8 pt narrower than the native anchor. The [placement mutations](../research/command-bar/centred-2026-12-03/mutations.json) cover row count, sizing, screen insets, negative coordinates and rounding.

## Closing the last page in a desktop window (2026-12-02)

Close Tab on the last page of a regular window opens the Space’s colours before detaching the page. The close button, Archive These Tabs and a page closing itself use the same rule. A second Close Tab on the empty state closes the window. Other tabs, including pins and Favorites, retain their existing selection and unload behaviour. Window close, shutdown, private and Guest windows, apps, popups, Quick Window and DevTools retain their existing close paths.

The last-page replacement opens `chrome://crescent-start/?blank` directly. Crescent marks that navigation entry and persists the mark during session restore. A tab observer removes the marked entry after the new primary document finishes loading, including after a tab switch, pin, split or discard. A startup router can replace the destination’s history state and keep Back disabled. If the document adds a route before pruning, Crescent keeps the history so the page can go Back to its preceding route. Bookmarks and extension tab updates use the same observer. Closed-tab history and crash recovery omit a lone explicit blank outside pins, groups and splits. A Home visit or an older blank with Back or Forward history remains recoverable with its selected entry and other visits. Ordinary new tabs follow Settings.

Closing a window with Today pages moves them to another window of the Profile when there is one, with no record (2026-12-19, above). The last window records the eligible pages together in Recently Closed. Reopen Closed Tab can restore that window, unless a new window has brought its pages back already. The Archive omits window records. Closing an individual eligible Today page instead records a tab that its Space’s Archive can list. Profile-retained pins still use the existing window-pin mechanism. On macOS the application stays running after its last window closes.

The macOS Chromium build, 33 policy checks, 25 policy mutations and the Archive’s closed-tab and crash-session regressions passed. Packaged checks exercised the command bar, native History and Bookmarks menus, the sidebar Favorite tile, extension navigation, popup File menu, session restart and Recently Closed. The coordinator verified physical shortcuts on an earlier package. Native close buttons during a download and Archive panel visuals remain unverified on the current package. The full sweep and live-check ledger are in `research/sidebar/last-tab-keeps-window-2026-12-02/live-checks.md`.

## Astra full review: the desktop fixes (2026-12-02)

For `build/qa/astra-full-review-fixes-2026-12-02/spec.md` (three read-only reviews of the desktop code merged since 3d00fd9), the desktop builder's half: Review 1 items 1 to 9 and Review 2 items 1, 2, 5 and 6. Every finding was checked against the code first; none was wrong, and one (item 6) was bigger than described. No protocol or `crescent_sync.h` change; nothing pushed, deployed or signed. Live checks ran on packaged `.dev` copies (no `--qa`) of the baseline (main 1b96e33) and of the fixed build, one scratch Profile each, a loopback fixture, `--use-mock-keychain`, `--force-renderer-accessibility`, `--disable-features=MacAppCodeSignClone`, the offline rule with the real sentinel, `download.default_directory` in scratch before the first launch, the test pasteboard logging that it had loaded before anything was driven (the run is killed otherwise), driven through the browser's own accessibility tree by an injected scratch driver; no Save or Export panel was used. Screens and the table of steps are in `research/astra-review-fixes-2026-12-02` (`live-checks.md`, `screens`).

- **R2.6, the offline flag.** Chromium's host rules know `^NOTFOUND`; the tilde spelling the tools used is read as a host name and given to the resolver. Checked on the pinned source and on a packaged copy (`tools/chromium-offline-rules-check.mjs`, net log plus loopback server log): with the tilde the resolver was asked about `http://~notfound`, `http://~notfound:8080` and `https://~notfound` for two unmapped names; with the caret only about the loopback server. Fixed in the shared test flag, the split-close smoke, the benchmark harness (and its test) and the content-blocking measurement harness; `tests/offline_rules.test.mjs` (3 tests) fails on any other spelling in a tracked script, test or document. The dated receipts of earlier runs (the two benchmark reports, three live-check notes) were made with the tilde and stay as written: those runs were not guaranteed offline.
- **R2.1, R2.2, R2.5, downloads.** A click on a row now carries the action the row showed and is dropped when the download no longer asks for it (a warning kept in another window used to turn the press into "open"); a download with no target path yet ("Preparing download…") is never set to open, revealed or opened from its menu (it can be cancelled); the clock of an unanswered warning starts when its row is on screen, not when the Downloads button shows (`WarningRowShown`). `download_choices_smoke` 23 of 23 (3 new; the reproduction of R2.2 failed on the old code); the three rules broken together were each caught by its own test. The glue in `library_views.cc` and `download_indicator.cc` compiles in the chrome build; not run live (it needs two windows and a 200 ms race, and a warning that expires after five minutes): unverified.
- **R1.8, R1.9.** `chrome-untrusted://` pages are named by their own scheme (the smoke aborted on the old code). A Today tab in a tab group says "Archive Tab" in its menu, as the Archive lists it; live: baseline "Close", fixed "Archive Tab", and the closed tab is listed. Close Other Tabs and its siblings keep their old rule (same premise, not reproduced).
- **R1.1, R1.4, R1.2, Delete Space and Delete Folder.** A named pin of `chrome://settings/downloads` was lost by Delete Space (live, baseline: "No matching archived tabs."); now the Archive lists it with its name and it comes back as a tab. Pins the Profile keeps for a closed window were lost too (live: both a web pin and the internal pin, baseline); now they are made into unloaded pins in the deleting window and go to the Archive as open pins do. An imported split view in a folder never opened was recorded as two separate pages (live, baseline); it is now made into two pins joined with the import's panes, order and layout and recorded as one split view, and comes back stacked with its divider (live, fixed; policy: `ImportedSplitsWithin`). The Archive lists an internal page only when it was a pin recorded at its saved address (`kArchiveAtKey`); an export or an imported file still carries web pages and files only, so none can ask the browser to open a browser page, and internal-page pins are not in an export. By the code, Today internal pages (not pins) are still not archived by a deletion.
- **R1.3, R1.5, addresses.** The importer's limit was 65,536 bytes, the Archive's and a phone's 8,192; a longer imported pin was skipped by the Archive and then marked removed. The importer now takes 8,192 (a longer address is reported as before: a choice to confirm with the owner), and Delete Folder retires an import record only for a page the Archive has written or a blank one. A pin refuses an address with a user name or password (it is pinned without a saved address; live: baseline kept an unloaded pin at `user:secret@…`, fixed closes it), and an Archive row shows no sign-in (live: baseline row "user:secret@127.0.0.1:…", fixed "127.0.0.1:…"). By the code (not run), a Space move to another Profile now stops for a credentialed pin, which it carried before. Other places that show a Today tab's address (Share Space) were not audited.
- **R1.6, rejoin.** Reopening a closed split view of two after one page was brought back alone: restoring the first page alone left a page that never rejoined (live and in the headless smoke; the second page, recorded after the first had left the split view, held no note of it); restoring the second alone rejoined with Chromium's default layout. Each page recorded from a split view now keeps its layout and pages (`kSplitLayoutKey`, `kSplitPagesKey`), and `RecordWithClosingSplit` (components/sessions, patch 0004) gives the later pages the earlier pages' notes. Live: a stacked pair with a 194/493 divider, Archive Item, "Restore" on the first page, Reopen Closed Tab: rejoined at the same frames (baseline: two plain tabs). `chromium-split-close-smoke` has two new cases (first and second page alone: baseline 1 of 2, fixed 2 of 2). The headless pages report no usable size, so the layout itself is only checked live.
- **R1.7, a split view that fills a saved group.** Archive Item closes it as the group and the panel listed one row; it now lists the group's row and a row for each page of the split view (live). Not what the requirement says in full: pressing a page row reopens the saved group (the rule for any page a closed saved group holds), both pages as plain tabs, not a split view. Independent restore needs Archive Item to take such a split view out of its group, which deletes the group: left for the owner.

Counts: see the commit messages; `archive_sequence_smoke` 111,901 cases, 0 failing, unchanged by the new rules; `settings_actions_smoke`, `pin_state_smoke`, `browser_import_smoke --crescent-export/--review/--sources`, `sidebar_policy_smoke` (45 pass lines), `page_bar_policy_smoke` and `npm test` (169) pass; every new rule was broken once in a build and caught.

## Astra full review, second round: what the pass on 577e496 found and what changed (2026-12-02)

Every claim was checked in the code first; none was wrong. Packaged `.dev` copies, scratch Profiles, loopback pages, the test pasteboard logged before anything was driven, as in the note below.

- **Credentials never leave a page's address except as the page.** The helper is `crescent/url_display.h`: `WithoutUserInfo(GURL)` (the page without its user name and password; the page a `view-source:` address shows too; every other part kept, tested over user, user:pass, empty user, empty password, port, IPv6, punycode and Unicode hosts, query, fragment and an "@" elsewhere) and `DisplaySpec(GURL)` (its text, empty for an invalid address: `GURL::spec()` of one is a crash). Routed through it: Share Space's Markdown (`SpaceMarkdown`, the leak: a pin that refuses a credentialed address fell back to the visible address and `spec()` of it went to the clipboard; live, baseline: `http://user:secret@…` for the pin and a Today tab, fixed: neither), the Archive's row subtitle, tooltip, **search** (`ArchiveMatchesSearch` reads the displayed form: the secret of a user:password@ finds nothing) and export record, a Space moved to another Profile (`spec.url`), the tab switcher's accessible name, Quick Window's record, a folder preview's names and addresses, Peek's header, the command bar's address text, the Start Page's Favorites and history tiles, the page's Copy Link and clean-link rules (`CleanCopyURL`, which already stripped, now through the same function), the snapshot address and its live-page copies, the PDF snapshot's page links, a pin's address sent to a phone, and the Crescent export (`settings_view.cc`). Left as they were because they are not shown, copied or stored for a person: matching keys (`browser_import_view.cc`, `favicon_import.cc`, `content_blocking_site.cc`), a pin copy's own saved address (already credential-free), layout cache keys, and the snapshot-count lookups.
- **What a person sees when a credentialed address meets a pin.** A new pin of such a page has no saved address (it closes when closed, as for any page a pin cannot keep; "Replace Pinned URL" is off). **On upgrade** a pin or kept address an earlier build saved with a sign-in is read back as the same page without it (`ReadSavedAddress`, in the session reader of patch 0004 and for a closed tab's kept pin): the pin keeps its reset destination, and Reset to Saved URL opens the page without the sign-in, so the site asks again (live: the baseline build saved `user:secret@` and the pin moved on; the fixed build opened that Profile: still "Away from saved URL", Reset went to the address without it). An edit that arrives from a phone with a user name or password in its https address is applied without them (`InboundPinAddress`, for a new pin and for an edit of one's address); the person sees the page ask for its sign-in, where it did not before. An inbound address that is not http or https, or not valid, is refused as before. Checked by `pin_state_smoke` through the production functions; the phone path itself was not driven live (it needs the fake phone).
- **Delete Space and an older build's long address.** A page imported by an older build with an address over the Archive's limit (9,000 bytes) was retired with its Space although the Archive had refused it. Delete Space now retires an import record only for a page the Archive holds (as Delete Folder does): the others stay in the import and a page too long for the Archive is reported once as the import reports it ("too long to keep stays behind", `oversized-field-not-imported`). Live: baseline retired both records and the Archive held only the short page; fixed kept the long one (not removed, one issue). `RetireImportedSpaceNodes` is tested in `browser_import_smoke --review`; whether the import review shows the note was not driven.
- **Closed in the order C, B, A.** A page that closed when only two were left named only those two, so bringing C back alone left records that did not name it. Every page recorded from a split view now takes the longest note of the split view (`RecordWithClosingSplit`, patch 0004); `archive_record_smoke` closes a split view of three in every order and brings each page back alone (18 cases; with the rule changed back to the first page's note it fails and names the order it fails on), and `chromium-split-close-smoke` has a case for each page of a split view of two and of three (60 of 60 cases on the packaged build).
- **Downloads.** A warning's clock starts only for a row inside the list's viewport (`WarningClockStarts`, with the row's visible bounds and the list's scrolling); a download with a target path but no displayed name keeps Open off ("Preparing download…"); Delete Folder counts the pins a closed window left (a folder holding only those said it was empty).
- **Tests.** `tests/offline_rules.test.mjs` now runs the measurement harness's rule builder and reads every literal `--host-resolver-rules` flag: a list without the catch-all fails it (checked by removing it from each); `all_snoozed_smoke` no longer asserts what lies above its own command.
- **Known limit, unchanged.** Pressing a page row of a split view that fills a saved tab group reopens the saved group (both pages as plain tabs, no split view): a saved group does not hold a split view, so a page of it comes back with the group.

## Astra full review, third round: the tab menu's Copy Links, and every place an address becomes text (2026-12-02)

The narrow pass on 6e2827b found one realistic leak the first sweep missed: the tab context menu's **Copy N Links** (patch 0004, `CrescentSelectionLinks` in `tab_menu_model.cc`) turned each tab's address into text with `spec()` and `JoinTabLinks` (`crescent/bulk_tabs.h`) joined it, so a page opened as `https://user:secret@host/` was copied with its sign-in. `JoinTabLinks` now takes the addresses themselves (`std::vector<GURL>`) and writes each through `DisplaySpec` (crescent/url_display.h); the patch turns no address into text any more, and a tab whose address is not valid has no link (it is skipped, not copied as written). `sidebar_policy_smoke` (`TAB_LINKS_PASS`) copies a signed-in page with a port, query and fragment, a user alone, a view-source: page, invalid addresses and an empty one; with the function changed back to `spec()` it fails on the first signed-in case.

**The sweep.** Every `.spec()`, `GetVisibleURL`, `GetLastCommittedURL`, `GetURL()` and `possibly_invalid_spec` in `chromium/crescent/` (144 places outside the smokes) and the lines patches 0003 to 0009 add (0001 and 0002 add none), and every clipboard writer, share picker, drag-data call, view name, tooltip, toast, notification, log line, export and phone publish in them, were read. Drag data: Crescent adds none of its own (no `OSExchangeData`, `SetURL` or `WriteDragData` in the sources or the patches); **Chromium's own location-bar and omnibox drags still ran in a Quick Window, and are covered by the "Inherited" rows below** (the first pass missed them). Log lines: none carries an address. Toasts and notices carry fixed words or names. `page_capture.cc` writes an image. An address Chromium formats itself for a page with no title (`NavigationEntryImpl::GetTitleForDisplay`, and `RealTitle` in the phone collector) is formatted with `kFormatUrlOmitDefaults`, which includes `kFormatUrlOmitUsernamePassword` (read in the checkout).

| Site | Sink | State |
| --- | --- | --- |
| Tab menu > Copy N Links (`tab_menu_model.cc`, patch 0004) | clipboard | **routed this round** (`JoinTabLinks`, `DisplaySpec`; invalid skipped) |
| Copy URL / Copy as Markdown (`browser_command_controller.cc`, patch 0004; `keyboard_parity.cc` `CopyableAddress`, the one rule) | clipboard | routed: `CleanCopyURL`, which is built on `WithoutUserInfo` (`link_copy_smoke`: user:secret, view-source, nested view-source). The Markdown label is the page's own title, which a site writes; an untitled page's label is the cleaned address |
| Share Space > Copy Links (`SpaceMarkdown`) | clipboard | routed (round 2, live) |
| Copy Live Page Link, Open Live Page (`snapshot_capture.cc`) | clipboard, tab | routed (`DisplaySpec`; the live address carried by a snapshot is stored without it, `SnapshotAddress`) |
| Share Page (`SharePage` in `page_bar_window.cc` to `ShowSharePicker`) | share sheet | routed: `CopyableAddress` (`CleanCopyURL`), and `DisplaySpec` at the call (this round) |
| Shared quotes (`shared_quotes.cc`) | clipboard | routed: `CleanCopyURL` before the text fragment is added |
| Settings > export (`settings_view.cc`, saved and pending pages) | export file | routed (`DisplaySpec`; the pending-pages line this round) |
| Archive row subtitle, tooltip, search, export record, All Snoozed rows (`ArchiveEntryButton`) | view text, tooltip, export | routed (round 2); a record read from an export is stripped (`ArchiveRecordFromDict`) |
| Tab switcher accessible name | view name | routed (round 2) |
| Folder preview names, tooltip and addresses (`folder_views.cc`) | view text, tooltip | routed (round 2) |
| Peek header (`peek.cc`) | view text | routed (host, else `DisplaySpec`) |
| Command bar address text and the row detail (`DisplayURL`) | view text | routed; **this round** an address that is not valid has no text (it was shown as typed) |
| Start Page Favorites and history tiles | web page text | routed (round 2) |
| Imported Pages row tooltip (`imported_pages_view.cc`) | tooltip | **routed this round** (an inert saved tab can hold a sign-in) |
| Quick Window's record, a Space moved to another Profile (`CaptureSpace`), the snapshot index and viewer address, the PDF snapshot's page links | store | routed (round 2) |
| Phone publish: pins of open tabs, pins an import has not made, pins the Profile keeps for a closed window (`phone_sync_collector.cc`) | published snapshot | routed; the kept pins **this round** (a kept address that is not valid is not published). The publisher strips again (`native/core/sync/publisher.cc`) |
| Phone edit coming in (`phone_sync_apply.cc`) | stored pin | routed (round 2, `InboundPinAddress`) |
| Page bar address, tooltip and accessible name | view text | not needed: the host alone, "never a path, query, user name or password" (`PageBarAddress`) |
| Page bar's shield and site settings, now playing, site preview, onboarding, download file names | view text | not needed: a host, a site name or a file name, not an address |
| Retained pin copy in memory (`window_pins.cc` `CollectPins`) | none shown | left: it keeps the address the page had, to open the pin again in a new window; it is never shown or written, a Space move refuses to carry a retained pin that cannot be saved (`RetainedPinInAMove`), and the phone snapshot strips it (above) |
| Pinned tabs list in Preferences (`pinned_tab_codec.cc`, Chromium's), session extra data (`saved_url`, `archive_at`), the kept-pin record | stored state | left: the browser's own record of the page (Chromium's session files hold every tab's address as it was); a saved address is clean by construction (`IsSavablePinURL`, `ReadSavedAddress`, `ReadKeptPin`) |
| **Inherited:** the location bar's site icon, dragged (`location_bar_view.cc` `WriteDragDataForView`, Chromium's) | drag data (`public.url`, `public.utf8-plain-text`) | **routed this round** (patch 0006, `WithoutUserInfo`). Reachable in a Quick Window and in a popup (their toolbar has the address field); a normal window's location bar is hidden and its page bar shows the host. Astra serialised both formats with the full address before |
| **Inherited:** the omnibox's copy, cut, selection clipboard and drag of the page's address (`OmniboxEditModel::AdjustTextForCopy`, `OmniboxViewViews::OnWriteDragData`) | clipboard, drag data | **routed this round** (patches 0004 and 0006): when the whole address is copied or dragged, its text and its link are the page without a sign-in. Text the person typed or edited is copied as typed |
| **Inherited:** the WebUI location bar's drag (`webui_location_bar.cc`) | drag data | not reachable: `kWebUILocationBar` and `kWebUIToolbar` are disabled by default (read in `chrome_features.cc`), and Crescent does not enable them |
| **Inherited:** page context menu > Create QR Code for this page (`render_view_context_menu.cc`) | QR dialog (the code and its address) | **routed this round** (patch 0004) |
| **Inherited:** More > Cast, save, and share > Copy link (`CopyURL`, `browser_commands.cc`; Crescent's page controls open this menu, the toolbar being hidden) | clipboard | **routed in round 5** (patch 0004, `DisplaySpec`). Live: the pasteboard held `http://user:secret@…/cred-page` before, the page alone after |
| **Inherited:** Create QR code (More menu `GenerateQRCode`, the page context menu, the sharing hub's QR action) and its URL text field (`qrcode_generator_bubble.cc`) | QR code, dialog text | **routed in round 5** at the one place every QR bubble is made, `QRCodeGeneratorBubbleController::ShowBubble` (patch 0004; the round-4 hunk in the context menu stays). Live: the text field read the signed-in address before, the page alone after |
| **Inherited:** page context menu > Copy link to highlight (`link_to_text_menu_observer.cc`) | clipboard | **routed in round 5**: `InitMenu` cleans the page's address, so the new-selection link and the existing-highlight link both start clean (Chromium's `AppendSelectors` leaves the sign-in next to the new fragment). `link_copy_smoke` composes the real `AppendSelectors` on the cleaned address (`LINK_TO_HIGHLIGHT_PASS`). **Correction (round 6):** that "routed" covered the visible link text only; the same copy also wrote the page's address, as it was, to the pasteboard's source-URL representation (`org.chromium.source-url`): see the next row. |
| **Inherited:** the pasteboard's source URL, `org.chromium.source-url`, written by `ClipboardMac::WritePortableAndPlatformRepresentationsInternal` (`clipboard_mac.mm`): every clipboard write that names the page it came from, i.e. an ordinary copy of a selection, Copy image, Copy link to highlight and any other copy from a page | second representation on the macOS pasteboard | **routed in round 6** at that one writer (patch 0007, `DisplaySpec`; nothing is written when the address is not valid). It is the only place Chromium writes that type (the other mention, `os_exchange_data_provider_mac.mm`, is a list of types to read). The endpoint that Data Controls and content analysis evaluate is the one Chromium holds in memory, and is not changed; what a paste back into Crescent reads from the pasteboard is now the page without its sign-in. The page's selection (text and HTML) is page content, as written. Crescent's own writes (Copy URL, Share Space, Copy Live Page Link) name no source |
| **Inherited:** More > Send to your device, and the send-tab-to-self bubble (`send_tab_to_self_bubble_controller.cc`) | message to another device | not reachable: the item is in the menu but disabled in the live run (it needs a sync account with another device, which Crescent does not offer). Left as is |
| **Inherited:** the sharing hub bubble and its preview label (`sharing_hub_bubble_view_impl.cc`, `preview_view.cc`), `share_attempt.cc` | view text | not reachable: its command (`IDC_SHARING_HUB`) is not in Crescent's More menu and the toolbar's share button is hidden; its QR action goes through `ShowBubble` (above). The ChromeOS controller is not built here |
| **Inherited:** More > Screenshot (the sharing hub's screenshot) | image clipboard, file name | not needed: an image, and a file name made from the host alone (`GetFilenameForURL`) |
| **Inherited:** `app_menu_model.cc`, `chrome/browser/sharing/*` (a device's shared clipboard and remote copy) | menu, clipboard | no address text of their own: the menu adds the commands above; a shared clipboard carries text a person selected or another device sent, not a tab's address |
| **Inherited:** `ExecLensRegionSearch` (`browser_commands.cc`) | request to a service | left: compiled only with `ENABLE_LENS_DESKTOP_GOOGLE_BRANDED_FEATURES`; not read further |
| **Inherited:** page context menu > Copy link address, and a bookmark's copy or drag (`bookmark_node_data.cc`) | clipboard, drag data | left: an address inside a page, or one the person saved as a bookmark, is copied as written (`kFormatUrlOmitNothing`); it is not a tab's address. Not driven |
| **Inherited:** tab strip drag (`TabDragController` and the vertical strip) | drag data | none: it moves tabs and writes no URL data (no `SetURL` or `WriteDragData` under `views/tabs`, read) |
| **Inherited:** the page info bubble (`page_info_ui.cc`) | view text | not needed: the origin, by `FormatOriginForSecurityDisplay` (no sign-in, no path) |
| **Inherited:** chrome://history, chrome://downloads, print headers, the toolbar's share button and QR icon | view text, clipboard | left: Chromium's own pages and dialogs, showing what Chromium stored; the toolbar buttons are not shown in a normal window (its location bar is hidden). Not read in code or driven |
| Matching keys (`browser_import_view.cc`, `favicon_import.cc`, `content_blocking_site.cc`, `import_review.cc` `ImportUrlKey`), layout cache keys, snapshot-count lookups, navigation and favicon calls | internal | left: compared or fetched, not shown, copied or stored for a person |

**The six smaller findings of the pass.**
- *(a) The command bar and an address that is not valid.* Fixed: `WithoutUserInfo` returns an **empty** `GURL` for an invalid one (it returned the invalid one, whose text is what was typed), `DisplayURL` returns no text for it, and `URL_DISPLAY_PASS` checks both. No other place formats `WithoutUserInfo(x)` text without a validity check (the Archive row's `shown.spec()` is the only one, and `spec()` of an empty address is empty).
- *(b) Imported Pages tooltip.* Fixed (`DisplaySpec`).
- *(c) Retained pin in phone sync.* Fixed at the collector, so the snapshot itself is clean; `window_pins.cc` is left as the table says.
- *(d) view-source:.* Fixed: the fragment is kept when the page's sign-in is removed, and a malformed page inside nested wrappers gives no text (it gave "view-source:"). Both are in `URL_DISPLAY_PASS` (with the fragment dropped again it fails on the fragment case).
- *(e) Delete Space and an inert imported page.* Fixed as far as the import goes: an inert saved or Today page (a `file:` page, a page with a sign-in in its address, a browser page: the import keeps them unopenable and said so when it was made) is never one the Archive takes, so Delete Space no longer retires its record with the rest (`RetireImportedSpaceNodes`; `browser_import_smoke --review`, broken once and caught). **Limit:** the record stays in the stored import; Imported Pages lists a Space's pages only while the Space exists, so the page is not listed anywhere after the Space is deleted, and the Archive does not hold it. Making the Archive take such pages would change what an import may open, which is not done here.
- *(f) A8.* `tests/offline_rules.test.mjs` skips an interpolated `--host-resolver-rules` value (the Python benchmark's builder is covered by `tests/benchmark_browser_test.py`); no change.

## Astra full review, fourth round: Export into Folder, the Quick Window's drag, and the smaller findings (2026-12-02)

- **Export into Folder lost a Space's unopened imported pages.** `ExportSpace` moves live tabs and creates the Space's pending pins first, then retired every record of the Space with an empty keep set (`RetireImportedSpace(profile, id)`): an unopened imported Today page, or an inert page, belongs to neither group, so it was marked removed without being moved, archived or kept ("its Today tabs join that Space", `docs/import-rework-plan.md`). Now `RetireExportedSpaceNodes` (`imported_state.cc`) first moves them: every record of the Space that is a page (not a bookmark or folder), not removed and not made natively joins the Space the export goes into, at the top of its Imported Pages (`MoveImportedPagesToSpace`; a change of the person's, so a re-import keeps it), and only then retires the rest. `browser_import_smoke --review` runs the production function: the Today page, an inert page and another unopened page are in the destination and listed by its catalog, the pins made, the folders and the bookmarks are retired, another Space is untouched, a second call changes nothing, a re-import keeps the pages where they went, a destination that is no Space moves nothing; with the move taken out it fails on four checks.
- **The other callers of the record-retiring functions.** Delete Space passes the pages it archived or kept (rounds 2 and 3); Delete Folder retires only the pages the Archive wrote, blank ones, and the pins it made; Move Space to another Profile is refused while the Space has an unopened imported page (`MayMoveSpaces`) and retires only after it, so it has none to lose; a pin the phone deleted and a page the person removes from Imported Pages are their own removals. Export was the only caller that retired pages it had not handled.
- **A Quick Window's site icon dragged with the address's sign-in** (Chromium's `LocationBarView::WriteDragDataForView` passed `GetVisibleURL()` to the drag writer). Fixed with `crescent::WithoutUserInfo` in four small hunks (patches 0004 and 0006): that function, the omnibox's drag of the whole address, its copy / cut / selection clipboard (`AdjustTextForCopy`, the one place the text and the link of an unedited address are made) and the page context menu's QR code. The rows in the table above say what else Chromium runs in a Crescent window and what is left. **Not run live:** a real drag into another application (the test pasteboard does not record drags); the helper is checked by `URL_DISPLAY_PASS`, and the hunks compile.
- **(a) Delete Profile > Move Spaces counted a deleted Space's retained inert page.** Fixed: the Profile-wide count of unopened imported pages is of the Spaces the Profile has (`UnopenedImportedPages(..., &spaces)`); a named Space is asked as before. `profile_delete_smoke` has the case.
- **(b) An unnamed imported page's label.** Fixed: `UrlHost` gives the host, else the address without its sign-in (a `view-source:` or `blob:` page), else nothing (the page is "Untitled"), never the raw text. `tools/test-browser-import.py` (the fixture run of `browser_import_smoke`) has the case; with the old fallback it fails.
- **(c) `blob:` and nested wrappers.** Fixed: `WithoutUserInfo` cleans the page inside `view-source:` and `blob:` addresses (they hold it as text that Chromium does not parse), always rebuilds the wrapper from the parsed page (the equality shortcut kept the original text of `view-source:filesystem:https://user:pw@host/...` after Chromium had dropped the sign-in from the inner address), and a malformed address inside makes it empty. A plain `filesystem:` address needs no rule: Chromium drops its sign-in when it parses it (probed). `URL_DISPLAY_PASS` and `TAB_LINKS_PASS` have the cases; each rule fails when removed.
- **(d) Limits, left.** Re-importing the same Space (the same source identity) in the import review makes the inert pages Delete Space kept visible again under that Space; and an inert Favorite is listed in every Space's Imported Pages (the catalog lists Favorites across Spaces), so one kept after its Space was deleted shows in the others. Neither loses a page; a fix would filter kept records by whether their Space exists, which is more than a few lines in the catalog and the merge.

## Astra full review, fifth round: the inherited share family, Export into Folder's four remaining faults, two helper fixes (2026-12-02)

- **Inherited page-address sinks (the Quick Window's family).** More > Cast, save, and share > Copy link, Create QR code, and the page context menu's Copy link to highlight still carried the sign-in: see the rows added to the table above (patch 0004, all through `WithoutUserInfo` / `DisplaySpec`; the QR code at its one construction point). The bounded sweep of the files named for this round (`browser_commands.cc`, `app_menu_model.cc`, `link_to_text_menu_observer.cc`, `ui/sharing_hub`, `share`, `sharing`, `ui/qrcode_generator` and their views) is in those rows.
- **Export into Folder, (a) the Archive.** An Archive entry (a closed tab, or an imported Archive record) kept the exported Space's retired id, so no Space listed it, not even All Spaces, and a later Crescent export left it out. Both stores are re-pointed to the destination as Delete Space does (`MoveArchiveOfSpace(..., take_unopened=false)`; the unopened imported pages stay imported pages of the destination). **(b) Folders.** A pin in Work/Projects landed directly in Home/Work (`SetTabSpace` clears the folder); the folder is read first and put back. **(c) Imported split views.** A pinned split the import had not made yet was made as two independent pins; the pending pins now go through `MakeTablessPins` with their splits (panes joined, divider as recorded). **(d)** `RetireExportedSpaceNodes` retires nothing of what it could not move. Smokes: `ARCHIVE_SPACE_EXPORTED_PASS` (the real `TabRestoreService`), `ARCHIVE_RECORDS_REPOINTED_PASS`, and three failing-move cases in `browser_import_smoke --review`; each fails with its rule removed. **Live (baseline = main, before any of this; fixed = this build):** Work holds a folder Projects with an open pin, a collapsed folder Later with a pending pin and a pending 30/70 pinned split, an imported Archive record, and one closed Today tab; Export Work into Home. Baseline: the Archive lists nothing ("No matching archived tabs."), the pins are flat under Home/Work, the pair is two independent pins. Fixed: the Archive lists the closed tab and the imported record (the record's Space is now Home's), Home/Work/Projects holds Plan, Home/Work/Later holds Memo and "Split view: Left | Right", whose panes open 294 and 700 wide (30/70). Screens `r5-export-*.png`.
- **Helper (3a).** A valid address with no sign-in comes back unchanged: `blob:null/<id>` became empty text (its inner part is no URL), and the Quick Window's drag handed an empty address to a writer that checks validity. A `view-source:` or `blob:` wrapper with no "@" inside is returned exactly as it was (byte for byte); one with an "@" anywhere inside (a sign-in, or an "@" in the path or query) is rebuilt from its parsed page, so it comes back in the canonical spelling of the same page: `view-source:https://EXAMPLE.test:443/a@b` is returned as `view-source:https://example.test/a@b` (`URL_DISPLAY_PASS` has the case). **(3b) Omnibox.** The copy cleanup runs only on the unedited branch, the whole address as Chromium shows it; text the person typed or edited is copied as typed (the condition Chromium itself passes, hoisted to a local).
- **Found, not fixed (nothing here was started; each is a limit or a note).**
  - "Copy download link" on chrome://downloads writes the item's address as stored, and "Save link as" uses the clicked link: Chromium's own page, left (the clipboard action is listed here explicitly).
  - The pins a Profile retains for a closed window (`window_pins.cc`, in memory) are not among the export's inputs: they are not placed under the destination (the export does not touch what the Profile retains, so they keep the exported Space's id).
  - `OmniboxEditModel::GetDataForURLExport` (the bookmark star's address, and the drag of the whole address after the cleanup above) is not changed: a bookmark saves the address as written, as the table says for bookmarks.
  - The call of `MoveArchiveOfSpace` from `ExportSpace` (and the folder and split glue) is browser code with no standalone smoke; it was checked live, baseline vs fixed. The functions it calls are in the smokes above.
  - The inert-Favorite and same-Space-ID re-import visibility limits of round 4 stay as written.
  - The live "before" copy was main 1b96e33, not 9284784: the Archive, folder and split faults above were not re-run on the previous head.
- **Not run in this round:** Copy link to highlight live (it needs a selection in a page and the page's context menu), a real drag out of a Quick Window (round 4's note stands), the forbidden release tests.

## Release and build tooling: the fixes from the full Astra review (2026-12-02)

Branch `fix/release-tooling-review`, from `crescent/main` 1b96e33; the tooling half of `build/qa/astra-full-review-fixes-2026-12-02/spec.md` (review 2 items 3, 4, 7, 8, 9 and all of review 3). Every finding was read in the code first; **all were right**, and each was reproduced before the fix (a failing test, an old-code script, or UBSan for the C++ one). Nothing was released, dispatched, signed or fetched: no workflow was run, no key or secret was read or made, every signing, keychain and notarization tool is a stand-in in the new tests, and there was no network. One commit per finding group:

- **Identity and update key (R3-1, R3-2).** `build_release.py` pins `Developer ID Application: Minyu Gao (RKS6P2346W)` and team `RKS6P2346W` and refuses every other `--identity` and `--team-id` (another team's Developer ID, an Apple Development certificate, a certificate hash, the name without its team) in its preflight, before `codesign` runs in any step. With `--allow-unvetted-manifest` the update key must be a throwaway: a production pin (same key or same id, read from `release/update-signing-keys.json`, which must be readable) or an id not beginning `test-` is refused before the private key is opened. `tests/release_identity_test.py`, 13 tests, 7 rule-breaks caught.
- **Build numbers (R3-3, R3-5, R2-7 = R3-4).** `stage_release` checks, before it copies a manifest an earlier run left, that the build the manifest signs is the requested `--build` and above the last release's. The rollback floor (`previous_manifest.fetch`, `verify.previous_build`) reads every published manifest against its own release (product, stable channel, platform, architecture, version, installer URL), so an asset that only has the right name stops the run instead of lowering the floor. `publish.py` (the one job that can read drafts) refuses a build that is not above every published release's and every outstanding draft's, before it creates the draft, and the `draft` job has one concurrency group for all runs and tags. `tests/release_build_number_test.py`, 18 tests, 16 breaks caught.
- **Build record (R2-3 = R3-6).** `assemble.py check-build` now covers the macOS app archive (digests, platform, CPU, release flag, commit, version) and the build type (official, non-component) for every platform; `release-macos.yml` runs it before the archive is unpacked and before any secret is used. `release_assemble_test.py` (32) and `release_workflows_test.py` (20, with a new check that no run script holds a `${{ }}` expression and that every workflow is read-only except the draft job), 7 breaks caught.
- **Key exclusions (R3-7).** The seven published test keys are held with the loaders (`tools/release/excluded_keys.py`, held equal to the fixtures by a test), a vectors file that is named or present but unreadable is an error, `filter_list_manifest.load_keys` refuses every list key when the app-update keys cannot be read, and the standalone `update_manifest.py create|sign|verify` refuse a published key unless `--allow-test-keys`. `tests/release_keys_test.py`, 11 tests, 7 breaks caught.
- **Archive restore (R3-8).** The SDK-link exception takes the selected Xcode and accepts exactly the three links GN makes (`MacOSX.platform`, `MacOSX[<version>].sdk`, `XcodeDefault.xctoolchain`) to their places in that Xcode, at `out/sdk/xcode_links/<name>`; the old predicate accepted any absolute target under `/Applications/`. `ci_build_test.py` 68 tests (4 new), 7 breaks caught.
- **iOS profile (R3-9).** `check-ipa` requires a successful `security cms -D` decode into a dictionary and always runs `check_profile` on it (an empty dictionary no longer skips it). `tests/ios_release_ipa_test.py`, 6 tests, 3 breaks caught. `ios_release.py` belongs to the iOS release work: the change is one function and its call.
- **QA installer (R2-4).** `install-qa-app.py` replaces only a Crescent QA app (a real folder whose `Contents/Info.plist` names `com.crescentbrowser.macos.qa[.<run>]`); a file, a link, another app or a release at the install path is left alone before anything is copied. `install_qa_app_test.py` 16 tests (4 new; the old installer failed 8 of the new cases), 6 breaks caught. Tested with `HOME` in a temporary folder only.
- **Product strings (R2-8).** A reworded message's body is replaced once, whatever its layout (one line, wrapped, tag line); the pinned resource still reproduces patch 0003 exactly (`generate_product_strings.py check`, read only). 7 new cases, 5 breaks caught.
- **C++ clock skew (R3-10).** `manifest.cc` compares `issued_at - 300 > now` instead of `issued_at > now + 300`, which overflowed for a clock near the top of int64 (UBSan: `9223372036854775807 + 300`). 15 new checks in `manifest_test.cc`; built in a scratch folder with ASan+UBSan: 3,755 checks, 0 failures, no report.
- **CI trigger test (R3-11).** `events()` raises for an `on:` it cannot read (`on: [push]`, a list, nothing under it) instead of returning an empty map that passes every check; 8 tests, 3 breaks caught.
- **Privacy (R2-9, R3-12).** 154 research receipts (all JSON) say `<home>` where they named the machine's home directory (204 occurrences, each file checked to parse to the same value). No tool or test reads their contents, and no tracked file records a digest of one. `tools/check-index.py` rejects a new home-directory path in a commit and has `--tracked` (also run by `tests/check_index_test.py` on this repository). **Git history is not rewritten**: every earlier commit still holds the old paths. The review counted 158: 154 are home paths; the other 4 are `/users/track?`-style URL paths in filter lists and a test page, which the rule does not flag.

**Second review round (the independent Astra review of the branch above, same day; every claim was checked in the code first and all were right).**

- **Medium that broke the normal macOS flow (my own bug).** The sign step reused the name `previous`, in which `build_release.run` kept the last release's build number, so with signing in the same run as staging `stage_release` got `{}` as the floor, even for a first release, and raised `TypeError` after notarization. Renamed (`last_build`/`recorded`); `tests/release_builder_flow_test.py` runs sign, dmg, notarize (stub), manifest and stage for a first and a later release, one step at a time, with a stale manifest and with a build not above the floor, every Apple tool a stand-in and the update key made in memory from random bytes (on the old builder 4 of its first 5 tests fail with the reported error).
- **H3: a work directory is for one build.** The first execute run records the app's tree, the source commit, the `args.gn` digest and (`--app-archive`; the macOS workflow passes the tar) the archive's SHA-256; every later run, resumes included, must supply the same or is refused ("use a new work directory"). Notarize needs `--source-commit` and records it and the app's tree with the image's digest; manifest and stage accept the image only for that app and commit. 9 tests (A then B, another commit, app, settings, archive, a state from before the record, a tampered record).
- **H4: the standalone signer.** The pin (`Developer ID Application: Minyu Gao (RKS6P2346W)`, team `RKS6P2346W`; `-` ad hoc stays for local copies) is enforced inside `sign_apply.apply`, before any codesign command, for sign and verify-only, dry and executed, whoever calls it. `tests/sign_apply_identity_test.py`, 5 tests, nothing can start a process.
- **H2: a missing manifest is an error.** A published release (or, for the draft check, a draft) that carries any asset for the target but not its update manifest stops `previous_manifest.py`, even with `--first-release`; it is never skipped.
- **H1: one outstanding draft.** `publish.py` refuses to create a draft while any other desktop draft waits (a `desktop-v*` one, or a `browser-v*` one from the first release's old tag name) (the owner publishes or deletes it first; the order is in docs/releases.md). The build-number check stays as the second guard. No workflow runs on publication: a `release:` trigger would need a new event type in `ci_triggers_test.py` and could only report with the read-only token, and with one draft at a time the floor check made at draft creation is the one that holds.
- **Key retirement.** Historical manifests (the rollback floor) are read with `allow_retired` (a pinned retired key counts; an unpinned key and a published test key never do); new manifests still need an active key; the key file keeps retired keys marked retired. Rotation tested with ephemeral keys.
- **Before any secret.** `previous_manifest.py --build N` fails when N is not above the floor; the macOS signing job and the verification job pass it in the step that runs before any secret is touched.
- **Privacy.** The matcher also finds JSON-escaped (`C:\\Users\\<login>`, `\/Users\/<login>`) and URL-encoded (`%2FUsers%2F<login>`, `%5C`) paths. New `hygiene.yml` runs `check-index.py --tracked` for every pull request and merge with no path filter (`ci.yml` skips receipt-only changes), same triggers as `ci.yml`, read-only.
- **Test keys.** No constant derives a key in the tests any more: the build-number, rotation and flow tests sign with keys made from random bytes in memory for each test, and the key-shaped constants are random per run.
- **QA installer.** Needs a real QA bundle (real `Contents`, no link at the bundle's top or in `Contents`, a plain `CFBundleExecutable` that exists as a regular file in a real `Contents/MacOS`); the occupant is moved aside and checked again before anything else changes, and put back untouched on a mismatch; tests include the swap race.
- **LOW.** The trigger test stops on an event key it cannot read (quoted, list item); the draft-order test asserts the call sites; the string generator keeps text after a closing tag and reports a rewritten message as `changed`.

**Decisions for the owner to relay or confirm:** (1) one outstanding desktop draft at a time, publish or delete before the next dispatch (so no workflow runs on publication); (2) a release that carries an installer but no manifest blocks all later macOS releases until its manifest is restored or the release deleted; (3) retired keys stay in `release/update-signing-keys.json` marked retired, never removed; (4) a work directory is for one build and a rerun with another app or commit needs a new one; notarize needs `--source-commit`; (5) the new `hygiene.yml` is a workflow file (cheap, ubuntu, read-only) that runs on every ready pull request; (6) history is not rewritten, and the receipts use `<repo>` and `<home>` placeholders in place of local paths; (7) the negative cases of `tests/ios_release_test.py` use the made-up team `ZZZZZZZZZZ` (changed before publication).

**Third review round (the second Astra pass on the branch; every claim was checked in the code first and all were right).**

- **B1: production signing is bound to a commit and a verified build record from the FIRST step.** The reproduced sequence: `sign,dmg` accepted app A with no `--source-commit`; `notarize` then accepted commit B; `stage` wrote B into `release-input.json` beside an image of A, with no state edit. Now every step that signs, images, notarizes, writes the manifest or stages, with a real identity, needs `--source-commit`, `--build-record`, `--app-archive` and `--build-args` at the first step (a preflight refusal before anything is made); the record is verified (a release build of this version and commit that names exactly that archive and that `args.gn`, official non-component settings) and written once with the app's tree and the digests; a value not given at the first run can never be given later, a later production run must give every recorded value again, and a work directory started without them (an ad hoc run) or by an older builder that kept no record is refused for promotion and must be restarted in a new work directory. A symbolic link is refused as the app. **Stated plainly: H3's binding of a commit to an image holds from the first step onward; a work directory that began before it, or without a commit, cannot be promoted.** Tested as the exact sequences: `sign,dmg` without a commit (refused, nothing signed, no state), then with commit A, a resume with commit B (refused for every step), an unbound ad hoc work directory and an older one with no record (refused). **Limits, unchanged:** `state.json` is one writable file on the release Mac and holds the commit twice (the record and the notarized image's entry), so someone who can edit it can edit both; the tree digest does not cover extended attributes; the builder's provenance is only as good as the Mac's account. The release workflow's own jobs start from a fresh runner each time.
- **B2: the rollback floor and a deleted release (the `release/floor.json` answer was removed in the fourth round, below).** The reproduced scenario: builds 100 and 110 published, 110's manifest removed (the run stopped, as intended), then its installer removed too: 101 passed, and the error text itself suggested deleting the release, which removes 110 from every future scan while Macs that installed 110 refuse 101. The message no longer offers deleting anything; what replaced the first answer, and the risk that is left, is in the fourth round.
- **QA installer.** `--retire` moves each QA bundle by itself (never a folder, never what is beside it: the reproduced case moved an owner's note into the Trash with the whole folder); only stale QA and development registrations are unregistered (the reproduced case sent `lsregister -u` for a synthetic production registration); the new build is put in place with an exclusive rename before anything older is touched (the reproduced case replaced an empty folder created after the recheck).
- **Keys.** A key list holds 1 or 2 active keys and up to 32 retired ones (the fifth rotation would have been refused, and the docs told the owner to remove the old key); the docs say never remove a retired key. A long rotation is tested with ephemeral keys; the assertion that a random value is absent from the exclusions is replaced by one that can fail.
- **Privacy matcher.** Also uppercase Windows `USERS` and the macOS Data-volume spelling (`/System/Volumes/Data/Users/<login>`), in text, JSON-escaped and URL-encoded forms; `check-index --tracked` over the whole tree found no new hit.
- **Not changed (no native code touched):** the ASan+UBSan run of the filter-list test was not repeated for this round.

**Decisions for the owner to relay (third round; (8), the `release/floor.json` step, was withdrawn in the fourth round):** (9) never delete a published release or its assets, and keep verified backups of every release's assets before publishing (see the fourth round for why nothing else guards the floor); (10) a work directory that was started without a commit and build record, or by an older builder, is restarted rather than promoted; the builder now needs `--build-record` and `--app-archive` too (the macOS workflow passes them); (11) `--retire` no longer removes folders, only QA bundles, so empty folders stay behind; (12) retired keys stay in the key file.

**Fourth review round (the third Astra pass on the branch; every claim was checked in the code first and all were right).**

- **D1: `release/floor.json` is gone.** The committed, append-only file (commit 8a237fd), `tools/release/floor.py`, its test, and the checks it added to `source.py`, the macOS signing job, `publish.py`, `verify.py` and the builder are removed (the tree is back to its state before that commit, except for the message below). The floor is again what is published: `previous_manifest.py` scans the published releases (and, for the draft check in `publish.py`, the drafts) and reads each manifest against its own release. Kept: the `--build N` comparison before any secret, the one-outstanding-draft rule, the ephemeral keys in the tests, and the error for a release that carries an installer for the target but no update manifest (also with `--first-release`). That error no longer offers to delete anything: it says the only remedy is to restore the missing manifest asset from the verified backup.
- **Residual risk, stated plainly.** If someone **deletes a published release, or its assets**, the floor falls below it and nothing on GitHub shows that it ever existed. A Mac that installed that release's build then refuses the next, lower-numbered builds, and no check in this repository can notice. The only guard is the owner's process: **never delete a published release or any of its assets**; keep verified backups of every release's assets outside GitHub before publishing, and if an asset is lost, restore it from that backup. **Publishing a higher build does not help**: a published release that carries an installer for a target but no readable manifest stops every later release, whatever the build number, until its manifest is back (the message and docs said otherwise in the first pass of this round). (A draft that was never published may be deleted: its build number was never installed anywhere, so it is free again.) A repository-side guarantee (the `floor.json` design of commit 8a237fd) was tried and removed in this round as more machinery than this tooling should own; the risk it covered is accepted and recorded here, not closed.
- **B1': the builder signs only the app extracted from the verified archive.** The reproduced case: a same-version app A, given with the archive, `args.gn` and build record of commit B, was bound (`bound=True`), cloned and signed, and attributed to B. Now the first step copies `--app-archive` into `<work>/source/`, holds that copy to the record's size and SHA-256, extracts it (only `Crescent Browser.app`; a member that climbs out, an absolute path, a link that leaves the app or a special file is refused, with tarfile's data filter), and that extracted app is the only source of the signed clone. `--app`, if also given, must have the same tree or the run is refused before anything is bound or signed; `--app` alone stays for a local ad hoc test copy and can never be promoted. The extracted tree is what the record binds, and the signing step re-checks the tree of what it clones and of the clone against it. `release-macos.yml` no longer unpacks anything: it passes `--app-archive` and `--build-record` only. `tests/release_builder_flow_test.py` (37) uses a real tar of a stub app and the exact case (app A with archive and record B: refused, nothing signed, no state); 10 rule breaks caught (one survived at first, a resume that reused an extraction whose copy was gone, and got its own test). **Limits kept from B1:** `state.json` is one writable file on the release Mac, the tree digest does not cover extended attributes, the provenance is only as good as the Mac's account, and `build_release_test.py` (edited to use a real archive) was not run here.
- **M1: a linked QA folder.** With `Crescent QA` a link to another folder, the new app was installed into that folder and `--retire` then found it there under the folder's real name and moved it to the Trash. A linked install folder is now refused before anything is copied, moved or retired, and a retirement candidate that is the installed app by any name (same place once links are followed) is skipped. `install_qa_retire_test.py` 9 (3 new, including the link appearing after the checks), 4 breaks caught.
- **M2: filter-list pins.** The Python loader accepted five pins (2 active, 32 retired); the device's loader accepts at most `kMaxKeys` = 4 and refuses five. `filter_list_manifest.MAX_KEYS` is 4 and a test reads `manifest.cc` to keep the two equal. A single key file cannot show a retired pin edited back to active, so `tools/release/key_history.py --base REV` compares each pinned-key file with its version at REV (`update_manifest.check_key_change`) and refuses a removed key, a key id given other key material and a retired key marked active again; `hygiene.yml` has a new job that runs it on every pull request against the merge's first parent. `tests/release_key_history_test.py`, 16 tests (new; they use random public-key-sized values and make no private key), 10 breaks caught. **Limit:** the check runs on pull requests only; a direct push to `main` is not checked, and the filter-list key file does not exist yet.
- **L1: the home-path matcher.** `GET /Users/42` was flagged. A home needs a separator after the login and a letter in it, in every form (Windows, Data volume, JSON-escaped, URL-encoded; the uppercase `USERS` and Data-volume spellings still match). `check-index --tracked` is clean. **Limit, by design:** a bare `/Users/<login>` with nothing after it (end of a line or a quote) is no longer matched; a test records it. `check_index_test.py` 17 (3 new, 3 changed to end in a separator), 3 breaks caught.

**What a release now requires (behaviour changes of this round):** the macOS builder and workflow take the app from the verified archive alone (`--app` beside it must match); no `release/floor.json` step before a release; `Crescent QA` must be a real folder for the QA installer; a filter-list key file longer than 4 keys is refused; a pull request that removes a pinned key or un-retires one fails `hygiene.yml`.

**Decisions for the owner to relay (fourth round):** (13) there is no `floor.json` step: the owner's rule is **never delete a published release or its assets**, and a deleted release lowers the floor with no trace; (14) the new `pinned-keys` job in `hygiene.yml` runs on every ready pull request (read-only, ubuntu); (15) the macOS release job no longer unpacks the app itself.

**Fifth round (the fourth Astra pass blocked on one finding; the diff of this round was reviewed by hand; every claim was checked in the code first and all were right).**

- **R1 (high): plan with commit A, then sign with commit B in the same work directory, signed A's app.** Reproduced with the exact sequence: `--steps plan --execute` with A's archive, then `--steps sign,dmg --execute` with B's archive and record: exit 0, the record said B, the signed copy was A's tree. Cause: a plan-only run extracted into `<work>/source/` and bound nothing, and `extract_app` reused any app that sat beside a tar. Now only a run that binds (a step that signs, images, notarizes, writes the manifest or stages) extracts into the work directory; plan and dry runs extract into a throwaway folder and leave the work directory as it was. A binding run keeps an existing extraction only when the work directory's record vouches for BOTH the archive's digest and the extracted tree's digest (and the kept copy of the archive still has the recorded digest); otherwise it deletes the folder and extracts again from the verified archive, so a leftover of a crashed run, a changed tree or a copy of another archive is never the app that is signed. A record that names another archive is refused before anything is extracted or replaced. Every later step still compares the tree to the recorded one before it clones (the sign step's re-check, and `bind_inputs`). Tests: the exact sequence (signs B, never A), the plan-only run with the archive (nothing left, no state), a leftover extraction (A's app and B's archive copy) from an earlier run, a kept extraction (nothing extracted again), a changed tree, a swapped copy of the archive; 7 rule breaks caught (a survivor, the recorded archive digest, was answered with a direct test).
- **M2 (extraction): links and duplicates.** Refused: a tar that holds a member twice; a symbolic or hard link whose own path is not under `Contents/`; a link whose target, normalised, is absolute or not inside `Contents/` (a relative link that resolves beside the app, or the app itself); and, once extracted, a link that the file system leads outside `Contents/` (the extraction filter rewrites a chain of links so none escaped in the cases tried; the check is the second line, tested directly and by injection). A framework's own links (`Versions/Current -> A`) are extracted. 4 rule breaks caught (a survivor, the check after extraction, was answered with an injection test).
- **M1: case-insensitive volumes and the production path.** Reproduced on this Mac's case-insensitive volume: an existing `Crescent Qa` folder is the install folder, the scan listed it under its own spelling, and `--retire` moved the new app to the Trash; and a stale `.dev` registration at `/Applications/Crescent Browser.app` was unregistered. Candidates and registrations are now compared with the install path through `os.path.samefile` (for every existing path) and by their case-folded names, a candidate that is the same place is skipped, and no registration at the production browser's path (`/Applications`, the home Applications folder, in any case) is ever unregistered. 5 rule breaks caught; one test runs on the volume's own behaviour, one with that answer taken away, one with a stand-in volume for what only a volume can know (a firmlink, a Unicode spelling).
- **M2 (key_history.py): fail closed.** A simulated read failure of `git cat-file` passed as an absent file. Absence is now read from `git ls-tree` and is "no" only when git lists the tree and the path is not in it; any git failure, an odd answer, an unreadable base file or git that cannot run is a problem. 4 rule breaks caught (a survivor, an odd `ls-tree` answer, was answered with an injection test).
- **M3 (docs): the remedy for a lost manifest.** "Publish a higher build" does not help while a published release lacks its manifest (`previous_manifest.py` stops first, whatever the build). The message, `docs/releases.md` and this note now say the only remedy is to restore the missing manifest asset from a verified backup, and the owner step order has a new step: keep verified backups of every release's assets (installer, `.update.json`, `SHA256SUMS.txt`, `release.json`) BEFORE publishing. `docs/signing.md`'s local example now names the build floor (`--previous-manifest` or `--first-release`) and lists the architectures the builder takes (`arm64|x64|universal`, not `x86_64`).

**Decisions for the owner to relay (fifth round):** (16) keep verified backups of every release's assets outside GitHub before publishing it: it is the only remedy for a lost manifest, and a higher build number is not; (17) the macOS archive may be extracted again whenever the work directory's record cannot vouch for what is there: nothing in `<work>/source/` is ever authoritative.

**Disclosure:** while developing (all rounds), `install_qa_app_test.py` (its rule-break runs in a scratch copy included, about twenty runs) and `ios_release_test.py` (a few) were run with the real `codesign` on `PATH`; their existing macOS-only cases sign throwaway files ad hoc (`--sign -`: no identity, no keychain, no secret, no network) inside temporary folders. The final sweep hid `codesign`, `security`, `xcrun`, `spctl`, `stapler` and `hdiutil`, which skips those cases (3 in `install_qa_app_test.py`) and errors the one real-`codesign` case of `ios_release_test.py`, the sweep's only error (34 of its 35 pass).

**Run** (no signing tool on `PATH`; the fifth round's final sweep: 31 test files, 742 tests, 30 files fully passing): every `tests/*_test.py` except the seven below, `npm test` 166 of 166, `tools/check-provenance.mjs` 365 files, `check-index.py --tracked` clean and `key_history.py --base HEAD` clean. The one error of the sweep is the existing real-`codesign` case of `ios_release_test.py` (34 of 35 pass), which needs `codesign`, hidden on purpose. Core ctest 15 of 15 and the filter-list test under ASan+UBSan were run in the earlier rounds and not repeated: no native code was touched in this one. Everything else in the round was run in scratch folders. **Not run:** `release_gate_test.py`, `update_manifest_test.py`, `filter_list_manifest_test.py` and `build_release_test.py` (they make signing keys; the parent's CI runs them; `build_release_test.py` was edited in this round (its Pipeline fixture now makes a real tar of the stub app, the archive the builder extracts) and `release_gate_test.py` is unchanged and fits the restored floor by reading, but neither could be run here: see the pull request), and `sign_apply_test.py`, `make_dmg_test.py` and `stable_signature_test.py` (real signing and keychain tools). Not verified: any GitHub behaviour (a draft's asset is read by id through `gh api`; whether the workflow token sees drafts with `contents: write` was not tried), a real `codesign`, `security` or `notarytool`. `tests/ios_release_test.py`'s negative cases later moved to a made-up team identifier.

## The blocking pack (2026-12-23): built, dormant

The browser can fetch, check, install and hand over to a separately published ad-blocking extension that updates itself (`docs/plans/blocking-pack.md`). No pack is pinned (`kBlockingPackId` and `kBlockingPackKey` in `chromium/crescent/blocking_pack.h` are empty), so releases do none of this. `tools/chromium-blocking-pack-smoke.mjs` runs all of it in a test copy with a stand-in pack, throwaway keys and a loopback server. The blocker in the app is unchanged.

## Blocking ads, trackers and cookie banners on the computer (design note, 2026-12-02)

Written before any code, for `build/qa/content-blocking-2026-12-01/spec.md`, `docs/plans/content-blocking-desktop.md` (D1 to D7), `research/content-blocking/dnr-measurement-2026-11-30.md` and `research/content-blocking/components-review-2026-11-30.md`. No protocol, `crescent_sync.h` or core change (nothing syncs in 1.0, D2). No analytics or telemetry: no event carries a host, a title or an address, and the built-in extension asks for no network of its own. Where a line below says "proved in a build", the result is added to this section when the build has run.

**How the built-in extension gets its rules.** Chromium 160 does not index a component extension's static rulesets (`ExtensionRegistrar::AddComponentExtension` passes empty ruleset preferences, `TODO(crbug.com/40508457)`), and the index of a static ruleset is written inside the extension's own folder, which for a component is inside the signed app. Of the three ways the measurement report found, **we use dynamic rules**: the extension's service worker installs the merged rules as the extension's dynamic ruleset (`declarativeNetRequest.updateDynamicRules`) the first time it runs in a Profile and whenever the lists change (it compares a short data version, not the rules). Why: (a) no change to Chromium's indexing, so no patch to rebase and none that could weaken another extension's rules; (b) the index lives in the Profile folder, never in the app; (c) dynamic rules do not use the shared pool of 300,000 static rules, so a person's own blocker loses nothing, whatever it installs and in whatever order (measured: 14,889 merged rules, 88 ms to install, 3 ms to load, +8 MiB); (d) it is the slot the list channel of `docs/plans/filter-list-updates.md` already needs after 1.0 (updated desktop lists can only be dynamic rules, at most 30,000), so a later update replaces the lists whole. The cost: the rules reach a **new Profile** a moment after its first start (the first run of the service worker, about a quarter of a second in the measurement), and after an update that changes the lists; every later start loads them with the extension, before the first page. The ceiling is **30,000 rules in all** (the dynamic limit and the guaranteed static count are the same number): the converter fails above it, and above 1,000 regular expressions, and reserves room for the per-site rules. Not chosen: a patch that indexes component rulesets into a writable folder, or the service worker calling `updateEnabledRulesets` after a copy of the extension into the Profile folder (both leave a second place to keep an index and a user-writable copy of the extension's code); both stay as the fallback if the proof fails.

**Proved in a build (2026-12-02, a headless test copy of the 160 build, synthetic Profiles, a loopback fixture; `tools/chromium-content-blocking-smoke.mjs`, 22 checks at first, 25 after the review below, all passing).** The component extension loads from the app's resources folder, the browser's mirror writes the switches and the Profile's list into its storage when it loads, and its service worker installs the dynamic rules: **14,871 rules in a new Profile 4.0 seconds after launch** (14,870 before the review's wildcard-suffix fix) (the first run only; the rules persist in the Profile, and on a later start Chromium loads them with the extension and the service worker is not started at all unless a page asks it something: the page the browser was started with already had every ad and tracker request stopped). Ads and trackers: 24 requests asked for by the fixture page, 0 reached the server, and a host on no list and the page's own script loaded. A cookie banner hidden by a generic selector, one hidden by a selector for its own site only (not hidden on another host), a scroll-locked page scrollable again (`scrollY` 500 after the script). Switches off, each switch alone, a site turned off (the exact host and `www.` of it; a subdomain and another site stay blocked), the same after a restart, and another Profile unaffected. **A blocker the person installed next to ours reached all 330,000 rules (33 rulesets of 10,000; the 34th was refused with the limit message) and ours was still whole and blocking**: the rules we install are dynamic, so they use none of the shared pool. Two things the first runs found: Chromium refuses a regular expression it cannot compile within 2 KB without saying so (`isRegexSupported` answers "memoryLimitExceeded"; a counted repetition of 20 or more, and three long alternations), 15 and then 3 of the converted rules; the converter now drops them and counts them (`regex-refused.txt` holds the three that need Chromium to say so), and the service worker checks each regular expression with `isRegexSupported` before it adds it, so a list update cannot make `updateDynamicRules` refuse the whole call. And the extension's service worker does not start on its own at a later start (`onStartup` did not raise it); it does not need to. Not verified: a private window (whether the extension runs there), a real ad server, a headed window, Windows and Linux, start-up time and memory on an idle computer.

**The download warning's wording (step 7).** The research found the held CRX download saying "…because you turned Safe Browsing off and the file can't be verified", words that are wrong for Crescent (the build has no key for Safe Browsing). The small-fixes pull request already changed them (`IDS_BLOCK_DOWNLOAD_REASON_UNVERIFIED_NO_SAFE_BROWSING` in patch 0003: "Crescent blocked this download because it can't check this file, and files like it can harm your computer"); this branch changes nothing there. Checked in the built app: the old words are in none of its resources, the new ones are.

**Status, 2026-12-02 (after the four reviews below; counts are checks, tests or cases run).** Lists: ads 51,338 filters to 3,782 rules, trackers 56,809 to 9,294, cookie banners 2,116 to 1,795: **14,871 rules** in all (9 regular expressions; the lists may hold 500 of the 1,000 the browser allows, the other 500 are the per-site rules), 14,129 under the ceiling of 30,000 after the 1,000 kept for sites. Dropped, by reason (`conversion-report.json`): popup-only 2,745 (no popup type), `$csp` 6, `$rewrite` 8, `$redirect` 30 (the phone drops them too), `$method` 1, badfilter 2, too broad 1, a page exception with a path 13, a counted repetition of 20 or more 15 and three expressions Chromium refuses for size (it leaves them out without saying so), cosmetic page exceptions 169. Of the exceptions (`@@`), 58 could not be written and each is counted with its reason (in the ads list 42 popup-only, 13 page-scope exceptions with a path, 1 with a `domain=` option and 1 `$csp`; 1 `$redirect-rule` in the trackers list; none in the cookie list). **Element hiding of the ads list is not shipped** (13,627 generic and 16,285 per-site selectors, counted in the report): the owner's brief asked for cookie banners only, and the cookie list's 15,268 generic selectors reach a page by the ids and classes it has (14,949 tokens; 174 are always sent) and its 18,684 per-site selectors by host. Tests: `tests/filter_lists_dnr_test.py` 58 tests (byte-equal twice; the ceiling fails at 30,001; the regular-expression budget at 501), 45 of 45 rule breaks caught; `content_blocking_smoke` 130 checks (the production functions for the clearing masks and the other ways data is deleted, with Chromium's own grouping function and the real public suffix list, the reload gate, the shield and the command with and without the blocker, Settings' General), 78 of 78 rule breaks caught (2 more change no answer and are listed in the result); `page_bar_policy_smoke` passes with the shield in every combination; `tests/content_blocking_script.test.mjs` 19 tests, 28 of 28 rule breaks caught (1 more changes nothing a page can show and is listed as such); `tests/content_blocking_worker.test.mjs` 49 tests, 44 of 44 rule breaks caught; `npm test` 166; the sync-core group 23 suites, 1,060,997 checks; the Python tests CI runs, except the four that make signing keys (not run): all pass; provenance ok; the exported patches equal the checkout's. Live: `tools/chromium-content-blocking-smoke.mjs` 30 checks (a test copy, headless; more runs of its toggle scenarios: against scratch copies with a slow and a never-acknowledging worker, off-on-off-on in quick succession, navigating away before the answer, a single toggle; and on the build, a slow page navigated to before the answer), `tools/chromium-components-smoke.mjs` 8 checks (headed with invisible windows), `tools/chromium-no-ai-smoke.mjs` 6 checks, and the live UI record `research/content-blocking/live-ui-2026-12-02.md` with screenshots. **Not verified:** a real phone (nothing here touches one), an unlocked screen or a real pointer (the windows were driven in-process), VoiceOver, a real ad server (every blocked request is a loopback fixture), a

**After the independent review of 20f9c72 (2026-12-02).** Every claim was checked in the code first; all were right as far as a reading can tell (the reviewer could not run the browser; where a live check was possible it was made, and what it did and did not show is said). What changed:

- **Teardown (H1).** A Profile's keyed services, the extension registry among them, are shut down and destroyed before its user data, which owned the blocking mirror; the mirror's `ScopedObservation` would then have removed its observer from a registry that was gone (`ProfileImpl::~ProfileImpl` runs `PerformInterlockedTwoPhaseShutdown`, then clears user data). The mirror now lets go of the registry and its preference observers when the registry says it is shutting down (`OnShutdown`) and does it once, in any order (`Detach`, also called by its destructor); it holds no tasks. Live (a driven test copy with `--vmodule=content_blocking_mirror=1`): closing a second Profile's last window destroys it while the browser runs, and the mirror's line appears once; quitting prints it for the first Profile; both exit cleanly with no new crash report. A release build does not crash on such a use-after-free, so this shows that the new path runs and that nothing broke, not that the old code would have crashed. The typed-name Profile deletion was driven three times and stopped each time at the flow's own message ("Something was added to the Profile while its Spaces were being moved…"; the test Profile held restored pages after earlier unclean stops of the test copy): **not completed, and not investigated whether the blocker has any part in it**.
- **A shield is a promise (H2).** On a build or in a Profile where the blocker is not loaded (only the macOS target packages it; the loader returns silently when its manifest is missing) the shield, the command and the two Settings switches no longer appear: `ContentBlockingAvailable(profile)` asks the extension registry whether the blocker is loaded and enabled in the Profile (the original Profile of a private window), the page bars and Settings follow its loading and unloading, `ShieldVisible` and `SiteCommandAvailable` take the answer, and Settings shows "Blocking is not available on this computer." in place of the switches. Live, in a scratch copy with the blocker's `manifest.json` deleted: no service worker, no shield, that line in Settings (`screens-2026-12-02/08-…`, `09-…`); the same copy with the manifest has both. Windows and Linux are still not packaged with the extension.
- **A stopped pass (H3).** The worker believed its own record of what it had installed: stopped between changing the rules and writing the record, then switched back on, it made no call and left 1,794 of 14,871 rules. Every pass now reads the installed rules back (`getDynamicRules`) and compares them with what the switches and the list of sites require (a list is intact if its rules have the fingerprint recorded for it; a per-site rule is compared by id and expression; an id outside every range is removed) and repairs what differs; the record is a shortcut that is trusted only while the installed rules match it. A pass is run for every browser start, install or update of the lists, change of the switches or sites, and, in a browser session, for the first worker that wakes (reading 15,000 rules takes about 0.9 s); a worker that wakes later in the session reads only its own storage (1 to 2 ms) unless the last pass did not run to its end (it clears a flag in `storage.session` when it begins and sets it when it is done) or the switches or sites differ from what that pass applied. `tests/content_blocking_worker.test.mjs` runs the worker against an in-memory `chrome.storage` and `declarativeNetRequest` and stops it at every call of a pass, before the call and just after it, in five situations, then starts a new worker either with the browser or as a wake in the same session; the first worker fails these tests (the "switched off, then on again" and "stopped right after the update" ones, among others). The counts of rules left out (a regular expression Chromium cannot run, a rule it refuses) are kept in the record by list, so a pass that changes nothing no longer reports zero.
- **Clearing data (H4), as corrected by the second review below.** `ClearingEmptiesSitesOff` takes the origin-type mask, so that an extension with the browsing-data permission that asks to clear site data of extension origins only leaves the list (the hook pins the two web bits to the browser's constants with `static_assert`).
- **Cookie-list exceptions with a wildcard suffix (M1).** `domain=vinted.*`, `sony.*`, `southparkstudios.*`, `zalando.*` (exceptions) and `shell.*`, `wayfair.*` (blocks), and 33 entries in the cookie list's element hiding, were dropped from their domain lists, so `otBannerSdk.js` on vinted.fr and the usercentrics script on zalando.de matched only the block rule. An entity entry is now written out under `ENTITY_SUFFIXES` (92 names: generic, country codes and the common second-level ones) in `domain=`, `from=`, `to=`, `denyallow=` and the hiding data: 552 names in the network rules and 3,036 in the hiding data, bounded at 8,000 by the converter (it fails above). **The limit:** a site on a suffix outside the set (say `zalando.xyz`) is not covered, by an exception or a block; the test names it. A filter that names only an entity is now kept (`shell.*`, one more rule: 14,871). Nothing is dropped without a number: each `@@` filter that cannot be written is counted with its reason, and an exception that loses a regular-expression domain entry is counted. Merge-equivalence is still checked by the test's own matcher, which treats the last two labels as the site (it is not the public-suffix list; Chromium decides in the browser).
- **The scroll fix (M2).** The script now acts as D3 says: in the look where it first sees an element hidden by its own rule (computed `display: none` and its marker), only if `html` or `body` is locked in that look, once for each banner. A dialog the page opens while the banner stays hidden (the old script set `overflow: auto !important` on it for ten seconds), a lock after the banner is gone, and a page that locks itself again are left alone. What it knows about banners is in a `WeakSet`, not in the page (the marker attribute on its style sheet is gone; the computed marker is read only at the moment of detection); after the first look it reads only what the mutation records name (ids and classes, in elements added or changed, at most 5,000 in a look), not the whole document; it no longer watches inline styles. The stand-in page of the test now delivers mutations (it did not before: its observer did nothing). Live (`/modal.html`, `/late.html` in the smoke): the page's own lock stays; a late banner with its lock is hidden and the page scrolls; the old script, in a scratch copy, failed the first.
- **What the components smoke can show (M3).** Every update response is checked against a signature (CUP, ML-DSA-44) that only Google's server can make, so a stand-in server cannot offer a download and the suggested control (an update with a download on `edgedl.me.gvt1.com`) is **not possible**: its answer is discarded, as the 503 was. What the smoke shows now: the update checks name only the nine kept components; in a start with no network no connection is made to a component download host (all mapped to the loopback logger, which also reads the host name of a TLS connection); and the logger can see such a connection (a page of the test asks for `https://edgedl.me.gvt1.com/` and the logger sees the name), which is the control for the absence. It does not show what a real update server will offer: File Type Policies, Safety Tips and the other kept components **may fetch an update from a Google host**, and a component that is not kept is not registered, so it is never asked about. `www.google.com` is mapped too but is the default search engine's address (26 requests for `/`, preconnects, in the NetLog), so it is not asserted on. The claim in the notes is therefore "a start with no network makes no connection to a component download host", not "Crescent never contacts `edgedl.me.gvt1.com`".
- **Smaller.** The 1,000 dynamic regular expressions are shared by the lists and the per-site rules (each is one): the converter now keeps 500 for the sites and fails if the lists need more (9 are used). The `IsSiteKey` empty-key guard: its removal reads the first and last character of an empty string, which is meaningful, not equivalent: the smoke now calls it, and the mutation run counts a smoke that dies as caught. The three "not meaningful" mutants of the first run are re-read: this one is now caught (the smoke dies on it, exit code -6, and a dying smoke counts as caught); the other two change no answer (a host is lowercase before the key is made; the character test also refuses uppercase) and stay listed as such in the result. The Python matcher's "third party" (last two labels) and the DOM stand-in are described in the tests' headers.
 private window, Windows and Linux (the extension's files are bundled on macOS only, and there the shield and Settings now say so instead of promising), start-up time and memory on an idle computer, the page-load cost of the content script, Live Caption, and the typed-name deletion of a Profile with the blocker active, to its end (see below). **Known:** on the first start of a Profile a page opened at launch is not covered for about 4 seconds (the rules are not installed yet); no journal records the shield's actor (the browser has no executor of the command layer yet); `--use-mock-keychain` and the test pasteboard were used as required, nothing was copied.

**After the second review of 7ed8c05 (2026-12-02: R1 and the cheap fixes).** One blocking finding, checked in the code first: it was right.

- **A reload that met the exception (R1).** Turning blocking back on for a site wrote the preference and reloaded the page 800 ms later, but the worker had to read all 15,000 installed rules (about 0.9 s) before it could remove the site's `allowAllRequests` rule; a reload before that asked for the page's ads and trackers with the exception still installed. Fixed in two halves. **The worker applies a change of the list of sites alone and at once:** one `updateDynamicRules` call that replaces the per-site rules (every id of their range is removed, an id that is not installed is ignored; the lists' rules are neither read nor touched), milliseconds, only when the lists are the ones the record is for, the switches are what the record applied, and a pass has vouched for the rest of the rules in this browser session; anything else is the full pass, as before, and so are installs, browser starts and interrupted passes. **The browser reloads only on the extension's acknowledgment:** the mirror writes the run that made a change and its number with the state (`session`, `seq`); when a pass that applied it is done the worker writes the pair back (`crescentBlockingAck`, after the rules changed and the record says so); `ReloadWhenBlockingApplied` looks for it every 100 ms in the extension's storage and reloads on an acknowledgment of the latest write (see the third review below: not of its own change), never before. If none comes within 3 seconds the page is **not** reloaded and stays as it was shown (the rules have still changed for the next page load). The gate is `ChangeAcknowledged` and `NextReloadStep` in `content_blocking_policy.h` (the production functions, run by the policy smoke: the acknowledgment of an earlier change, of another run, none, and half of one do not count; at no moment is the page reloaded without it). Worker tests (in memory, with a held `getDynamicRules`): the sites-only path makes no read; with the read held and never answered the exception is gone before the acknowledgment; when a full pass is needed the acknowledgment comes only after the rules changed; a change reversed while the first is pending converges and each acknowledgment names a state the rules matched at that moment; a failed change is not acknowledged. Live (`tools/chromium-content-blocking-smoke.mjs`, the command bound to a spare chord in the test Profile and sent over the loopback debugger; the fixture page asks for ads and trackers on load): blocking turned back on, the page reloaded 205 ms after the command and the reload reached no ad or tracker, the extension's acknowledgment equal to the mirror's state, and the reverse (off again) loads everything. In a scratch copy whose worker holds every rule change 1,500 ms (longer than the old 800 ms) the reload came at 1,938 ms and still reached no tracker; in a scratch copy whose worker never acknowledges the page was not reloaded in 7 s and was left as shown (the exception was removed from the rules). The old timing cannot be shown on the new build: its reload is the gate. (The first version let two quick changes reload the page twice and satisfied a request with an earlier acknowledgment: fixed after the third review, below.)
- **Settings opened before the blocker registered.** The load callback rebuilt Settings pages 2, 3, 5 and 6, and General is page 1, so a General opened first kept saying "Blocking is not available on this computer." after the blocker loaded. The blocker's availability now has its own callback that rebuilds General if it is the page on show (`BlockingAvailabilityRebuildsSection`, tested in the policy smoke).
- **The worker, small.** A pass that ran to its end replaces the error an earlier one left in the report (a failed read, then a good start, no longer leaves "the read failed" standing). The fingerprint of a list covers each rule's id, priority, action and condition (two hashes over a canonical form), not only the ids, so a block replaced by an allow under the same id, or a changed domain list, is found at the next start (the record format changed to `r2`, so the lists are reinstalled once). A verification flag that cannot be cleared (the session storage failing) is logged (one line, no host or address), the pass does not vouch for anything and says `unverified` in the report. The content fingerprints were checked against real Chromium: five passes over the installed rules repaired nothing.
- **Page-scope exceptions (converter).** `@@$generichide,domain=androidpolice.com|…` (one line in the ads list, whose element hiding is not shipped) was left out of the output and out of the count of dropped exceptions, like the 13 with a path (`@@||host/path$generichide`). Both are now counted with their reason (`page-exception-with-domain-option-has-no-dnr-equivalent`, `page-exception-with-path`): 58 exceptions in all could not be written (ads: 42 popup-only, 13 with a path, 1 with a `domain=` option, 1 `$csp`; trackers: 1 `$redirect-rule`; cookie list: none). A bare-host `@@||host^$generichide` becomes hiding data and is not counted as lost.
- **Clearing browsing data, said exactly.** Chrome's own Settings page (`settings_clear_browsing_data_handler.cc`) gives cookies and other site data the origin mask 1 (unprotected web) and **history alone the mask 0**, and the browser deletes history whatever the mask says. The first review's fix made the list depend on the mask for history too, which would have kept the list of sites while the history was erased; that was wrong and is corrected: `ClearingEmptiesSitesOff(history, site_data, all_time, mask)` empties the list for a clear of history from all time (any mask), or of cookies and site data from all time with a web origin type in the mask (1, 2 or both), and leaves it for a clear of the last day, of downloads or cached files, or of site data that names extension origins only (the case the review found). The live smoke runs the browser's own `clearBrowsingData` message: history for the last day keeps the list, cached files for all time keep it, history for all time (mask 0) empties it, cookies and site data for all time (mask 1) empties it.

**After the third review of b957f64 (2026-12-02: A1, A2 and the narrow high).** Two realistic findings and one narrow one, each checked in the code first and right.

- **The list follows the data (A1).** Chromium deletes data by more than the Clear Browsing Data dialog, and the first fix hooked only the dialog. (i) **History:** `chrome.history.deleteAll()` and every deletion of all history go through the history service, which now has an observer (`content_blocking_history.cc`, attached where the service is built; it lets go when the service is deleted): a deletion of all history (all time, not restricted to some URLs, not the automatic expiry of old entries) empties the list; a range, one page, or some URLs keep it. (ii) **Site Settings** (as corrected by the fourth review below, which also says exactly what is covered): its page clears each site and each site group separately (`HandleClearUnpartitionedUsage`, `HandleClearSiteGroupDataAndCookies`; "Delete all data" in `all_sites.ts` is one group message for every group it lists), a path that bypassed the hook, and a small patch at those two handlers now takes hosts out of the list. One policy, `SitesOffAfterClear(sites, host or group, grouping function)`, says which hosts a clear removes, next to `ClearingEmptiesSitesOff` (the dialog) and `HistoryDeletionEmptiesSitesOff`; the policy smoke runs each (a group takes in its own name and the hosts under it and not `notexample.com`; "Delete all data" is one clear per group, so a host in no group it clears stays; whatever case and with or without `www.`). **Driven live:** the Clear Browsing Data message (earlier); Site Settings, by sending the same messages the page sends (`clearUnpartitionedUsage`, `clearSiteGroupDataAndCookies` for one group, then for each remaining group as "Delete all data" does): one site's data removes that host only, a group removes its hosts and no other, all groups empty the list; `chrome.history.deleteAll()` from a scratch extension with the `history` permission empties it, `deleteRange` for the last hour and `deleteUrl` keep it. **Not driven:** the "Delete all data" button itself (its click; its messages were sent), and other places that delete site data without these handlers: the page-info cookies dialog and `chrome.browsingData.remove` with origins (the BrowsingDataModel and BrowsingDataRemover users) do not change the list. A site in the list that Site Settings shows no data for is in no group "Delete all data" clears, so it stays.
- **A request is satisfied only by the latest write (A2).** Each toggle left its own pending reload, and each accepted an acknowledgment of its own change: the probe (latest write 3, acknowledged 2, exception installed) let the first reload while the shield already showed blocking on, and the second reload could not undo the first one's tracker requests. The gate is now one production function, `NextReloadStep(request, latest generation, current document, latest write, acknowledgment, waited)`: a request is satisfied only by an acknowledgment of the **latest write** (whoever made it), it is **cancelled by a newer request for the same page** (each page keeps a generation number), it is **dropped if the page has become another document** (the navigation entry it was made on), and it **ends at 3 s whatever arrives then** (an acknowledgment read after the bound does not reload). The policy smoke runs the probe and each rule (116 checks, 73 of 73 rule breaks caught). **Live:** off, on, off, on in quick succession on the fixture page (150 ms apart, in a scratch copy whose worker holds every rule change 900 ms, so all four come before the first acknowledgment): the four writes were made, blocking ended on, **one reload at the end** and no ad or tracker reached; in the normal build, with presses 60 ms apart (the extension answers in about 200 ms, so slower presses legitimately reload the state of an acknowledged change in between), the same; blocking turned on and the tab sent to another page of the site before the answer (copy holding 1,500 ms): the page it went to loaded once, the page it left was not reloaded, nothing reached. The scratch-copy runs of the first version were repeated with stricter assertions: the reload comes within 4.5 s of the command (the bound is 3 s), and with a worker that never acknowledges the preference did change and the exception is gone from the rules (a disconnected command would have passed the old checks).
- **The sites-only pass and the flag (narrow high).** The sites-only pass trusted a flag set by an earlier pass: stopped right after it installed an exception, then the switch reversed before a worker woke in the same session, the worker found the record's sites equal to the state's, changed nothing and acknowledged, with the exception still installed. Now both passes clear the "a pass vouches" flag **before** they change any rule and set it only after the record and the acknowledgment are written; the sites-only pass runs only if the flag vouches. A flag that cannot be cleared (the storage failing) is not left standing next to `unverified`: that is marked in the report before anything is changed (every check of the flag reads it) and in the worker's memory. The worker tests stop the sites-only pass at each of its calls with a flag that vouches already set, reverse the switch, and wake a worker; and break the flag's storage with a true flag standing (the old worker fails 4 of the new tests).
- **Smaller.** A reload is for the document the request was made on (navigating A to B before the answer reloads nothing); the production gate enforces the 3 s bound (the smoke's expectation of a reload at up to 30 s is now 4.5 s); the no-acknowledgment run asserts the preference changed and the exception is gone; a bare-host `@@||host^$specifichide` exception (no rule, no hiding data) is counted with its reason among the exceptions that cannot be written (none such is in the shipped lists: the count stays 58).

**After the fourth review of 138df23 (2026-12-02: B1, B2, B3 and the cheap fixes).** One realistic high (B1) and two more (B2, B3), checked in the code first and right.

- **What Site Settings covers, exactly (B1 and the low).** *When Site Settings' page sends the message for one site's data (`clearUnpartitionedUsage`, its details page) or for one site group (`clearSiteGroupDataAndCookies`, which "Delete all data" sends for every group the page lists), and the browsing-data model it deletes with reports every removal done, the browser takes out of the list the key of that host, or the key of every host that Site Settings' own grouping function puts in that group, judging each stored key under both spellings (as stored, and with `www.`); if the model is not ready the data is not deleted and the list is left alone (a warning without a host is logged).* **Not covered:** the page-info cookies dialog and `chrome.browsingData.remove` with origins (they delete without these handlers); the clear of partitioned data of an embedded host (the list holds pages a person visited, not embedded hosts); a host in the list that Site Settings shows no group for (it is in no group that "Delete all data" sends); the model reporting done is not the same as the data having been deleted without error (the model's callback carries no result).
- **Group membership by Chromium's own function (B1).** Crescent stores the exception for `www.gov.uk` as `gov.uk` (exact host, no leading `www.`), while Site Settings groups `www.gov.uk` as `www.gov.uk` (gov.uk is a public suffix, so the registrable domain of `www.gov.uk` is itself), and `www.nhs.uk` likewise: the group clear left the exception installed. The raw suffix match the first version used also removed an exception for `tenant.s3.amazonaws.com` when `amazonaws.com` was cleared (with private registries included they are separate groups). `SitesOffAfterClear` now takes the grouping function as an argument: the browser passes Chromium's own `GetEtldPlusOneForHost` (the function that makes the group names, in `site_settings_handler.cc`), the policy smoke passes the same call with the real public suffix list (the smoke now links `//net`), and a stored key is a member of a group if the group holds the key or `www.` + the key. Tested with the real list: gov.uk, nhs.uk, `example.com` with subdomains, `example.co.uk` (a two-part registry), the amazonaws.com private-registry case (cleared group removes neither the tenant nor a sibling tenant; the tenant's group removes only the tenant), a punycode name, a host named with a port, a host that only ends with the same letters, "Delete all data" as one clear per group, a table that says a registry the list does not know. **Live:** `www.co.uk` and `www.org.uk` (registries' own www hosts, like gov.uk and nhs.uk, which are HSTS-preloaded and cannot be served over http on loopback; both names mapped to the fixture) each wrote a cookie and a localStorage entry; the shield's command (the browser, not the script, made the keys `co.uk` and `org.uk`) turned blocking off on each; the group message for `www.co.uk` deleted that origin's data **and** removed the key `co.uk`, left the data of the other groups and the key of `fixture.test`; the groups `www.org.uk` and `fixture.test` (as "Delete all data" sends) did the same; one site's data removed that host only. The group names were built from the rule above and sent as the page sends them; they were not read from the page's list.
- **A slow page navigated to (B2).** The acknowledgment can arrive while a slow page B is still pending: the page A that was left still matches the document the request was made on, and `Reload()` discards the pending navigation and reloads A. The request now keeps, besides its request number and entry id, the committed address and a count of the page's main-frame navigations (a `WebContentsObserver` on the page: each start and each finish), and the page's pending entry is looked at: another pending navigation, another document (entry id or address), or another navigation count gives up (`NextReloadStep`, run by the policy smoke including a reused entry id). **Live:** blocking turned on, then 30 ms later the tab sent to a page whose response is held 3 s: the page navigated to loaded once and is the one on show, the page that was left was not reloaded.
- **Recovery that vouches for a stale record (B3).** (a) A pass that found the rules it wanted already installed (the stopped pass had installed them) rewrote nothing and vouched with the stopped pass's record, whose list of sites said nothing of the exception; turning the site back on was then taken for "nothing to do". The full pass now always rewrites the record from what is installed before it vouches. (b) A pass that failed with its flag, its record and the fallback read all failing replaced `unverified` by an error-only report and a restarted worker trusted the flag. A failed pass now writes the error **with** `unverified` (merged into the report if it can be read, alone if not), remembers it in the worker's memory, and a restarted worker reads the mark. Tests stop the sites-only pass at every call and recover with a worker (a) with the session storage broken and the report unreadable (b); the previous worker fails 5 of them; 49 tests.
- **The low ones.** The group and site clears remove the exception only when the model's removals have reported done (a barrier over them), and not at all when the model is not ready; the live smoke now writes real data (a cookie and a localStorage entry) and asserts it is gone and the exception removed, and that other groups keep both; the single-page history check uses a page of its own (the range already removed the first visit) and asserts it was in the history first.

**Known limits, written down and not coded:**
- A fresh Profile can show a shield on a web page, and Settings the two switches, before its first rules are installed (about 4 seconds on a Profile's first start): availability is the blocker's membership in the extension registry, not a count of rules. It is already an open question for the owner (the first-start gap); Settings may show the switches during it.
- After a scroll lock is undone the inline `overflow: auto !important` stays on `html` or `body`. A dialog the page opens later that locks the scroll through a CSS class loses to it, so the page stays scrollable behind that dialog. And when a generic selector arrives with a new id or class after the first look, the script asks the document for what that one selector matches (a single query over the document, not a rescan of all the page's elements); D3 would have it less. Neither was changed.
- The components smoke's loopback logger reads only the first TCP chunk of a connection. A TLS ClientHello whose server name is split across chunks would be missed, so "no connection to a component download host" is a claim about connections whose first chunk names it; the control (a page asking for `https://edgedl.me.gvt1.com/`) was seen by name.

**What the extension is** (Manifest V3, our own id from a public key kept in the manifest, loaded by `ComponentLoader` from the browser's resource folder `crescent_blocking/`, so it is a component extension: not listed on the extensions page, not removable, not a store extension). Permissions: `declarativeNetRequest`, `storage`, and host access to http and https (the content script and the rules). No `tabs`, `history`, `webNavigation`, `webRequest` or `declarativeNetRequestFeedback`; the service worker makes no request of its own. The content script runs in the main frame only. It sends the service worker the page's host name and nothing else, to be told which selectors to hide; the service worker keeps nothing of it.

**How the switches reach the extension at run time.** The truth is in preferences: the two switches ("Block Ads & Trackers", "Block Cookie Banners") are **local state** (one setting for the whole browser, like the shortcut settings that "apply to browser windows in every Profile on this device", `settings_view.cc:380`), on by default; the **list of sites with blocking off is a Profile preference**. A small browser-side mirror writes `{v, adsAndTrackers, cookieBanners, sitesOff}` into the extension's `chrome.storage.local` with `StorageFrontend::Set` (which raises `storage.onChanged` in the extension) when the extension loads in a Profile and whenever a switch or that Profile's list changes. The service worker reacts to the change: it adds or removes the rule ranges of the lists, adds the per-site `allowAllRequests` rules, and registers or unregisters nothing else. The on/off state is therefore never the extension's enabled state (Helium's blocker came back on after an update when it was turned off from the extensions page). Ads and trackers are one switch with two rule ranges; cookie banners are the third range plus the hiding script. The first start of a Profile, with no mirror written yet, uses the defaults (all on, no site off).

**The per-site list.** Key: the exact host, lowercased, no leading `www.`, ASCII (an international name as punycode); an address that is not http or https has no key. Stored per Profile (`crescent.content_blocking.sites_off`, a sorted list without duplicates). Turning a site off writes an `allowAllRequests` rule for that host (main frame and its subframes, so everything that page loads is let through) with a priority above every blocking rule; it lifts only our rules, so an extension the person installed keeps its own (an `allowAllRequests` of one extension does not reach another's). A site embedded in another page stays blocked, because the switch is for the page you are on. The list is removed when its Profile is deleted (it is a preference in the Profile's folder, which the deletion removes) and when the person clears browsing data for all time (history or cookies and other site data): the same observer that writes the mirror empties it.

**Where the shield sits.** At the trailing end of `SidebarAddressStrip` (`prism_views.cc`), only on http and https pages and only while at least one switch is on; slashed while the site is off; it opens a bubble "Blocking on example.com" with the one switch ("Block ads, trackers and cookie banners") and the line "Only Crescent's blocking. Extensions you installed keep working on this site." In tabs-on-top mode the address strip is not shown and the per-page bar of each row is (`build/qa/top-rows-2026-11-28/spec.md`): the shield goes at the trailing end of those bars. The command bar has "Turn Off Blocking on This Site" and "Turn On Blocking on This Site" (one command that names its own state), recorded with the user as the actor. The bubble's pure rules (the label, the key, what the switch does, when the shield shows) are in a header with a smoke, as every other policy of the browser.

**Cookie banners.** Hidden, never answered (D3). The cookie list's hiding filters become a data file (generic selectors, selectors per domain, exceptions per domain); the content script asks the service worker for the ones that apply to its host and inserts them as a style sheet, one rule per selector so that one a browser rejects drops only itself. Our own MIT script then undoes a scroll lock exactly as D3 says: main frame only, at document end and on changes for 10 seconds, only if one of those selectors matches an element whose computed `display` is `none` (one we hid), and then, if `html` or `body` has computed `overflow: hidden` or `position: fixed`, sets inline `overflow: auto !important` and `position: static !important` and restores the scroll position from a negative `top`. It is written from those rules, not from the phone's code.

**Components** (`components-review-2026-11-30.md`, owner answers of 2026-11-30): of the 19 default components the 9 for security stay; the 9 listed are not registered; the subresource filter's list is no longer downloaded ("Stop it"); all web AI is removed (Prompt, Summarizer, Translator, Language Detector, Translate Kit and on-device speech install); Live Caption stays and, with it, speech recognition only when Live Caption is switched on and with no web access; ScreenAI PDF reading and WASM TTS voices go. Files already downloaded are deleted at start. `--disable-component-update` is not used. `tools/chromium-no-ai-smoke.mjs` is extended, and a start with no network must make no connection to a component download host (`edgedl.me.gvt1.com`, `dl.google.com`, `redirector.gvt1.com`; see the review section below for what the check can and cannot show: the updater verifies a signature on every update response that only Google's server can make, so a stand-in server cannot offer it a download).

**Components, built (2026-12-02).** `RegisterComponentsForUpdate` no longer registers Google's subresource filter list, the address bar's word list, optimization hints, the AI agent's safety lists, Crowd Deny, the checkout regexes, the WASM voices, the Captcha providers, Translate Kit (and its language packs, at start and on a page's request) and ScreenAI (not even for a scanned PDF); the optimization guide's catalogue of on-device AI models is never fetched (its provider counts as registered from the start) and the geolocation permission predictions model is never built, whatever a command line asks. Web pages are offered no AI: the blink features of Prompt, Summarizer, Writer, Rewriter, Proofreader, Embeddings, Translator, Language Detector and the on-device speech install are switched off in the renderer after the command line is read (`content/child/runtime_features.cc`), and `GetSodaAvailabilityStatus` answers unavailable to a page; Live Caption keeps its own path and component. At start the folders an earlier start downloaded are deleted (`DeleteOldComponents`: twelve folders; SODA stays, Live Caption needs it). `--disable-component-update` is not used. Checked by `tools/chromium-components-smoke.mjs` (a headed test copy with invisible windows, the updater pointed at a loopback server that answers nothing, every Google download host mapped to the same server): the update check names exactly the nine kept components and no other, no download host is reached, the seeded old folders are deleted and a seeded kept one is not, a page is offered none of the AI, a scanned PDF raises nothing, and nothing but loopback was asked for. `chrome://components` shows nine: CRLSet, Certificate Error Assistant, File Type Policies, MEI Preload, Origin Trials, PKI Metadata, Safety Tips, Trust Token Key Commitments, Zxcvbn Data Dictionaries. The same smoke on the build before this change (`research/content-blocking/results/components-smoke-before-step6-2026-12-02.json`) failed at the first check, naming the ten extra components it asked about, and `tools/chromium-no-ai-smoke.mjs`, extended with the web AI, found LanguageModel, Summarizer, Translator, LanguageDetector and the speech install in a page on that baseline build (the ordinary run, no flags) and none on this one, with every blink feature forced on. Not covered: Live Caption itself, Reading mode, a screen reader on a scanned PDF, Windows and Linux.

## All Snoozed with the tabs on top: a Snoozed entry in the tab strip (design note, 2026-12-02)

Owner's decision (2026-12-02), after the sidebar's panel had nowhere to show with tabs on top ("View All Snoozed" showed nothing, as "View Archive" does): not "reveal the sidebar" and not a small popover, but "a snoozed tab like all other tabs on top, just that it has a hovering effect to show all its subtabs that are snoozing". No protocol, `crescent_sync.h` or phone change; nothing syncs differently.

**The entry.** `crescent/snoozed_tab.cc`, a button (`SnoozedTabEntry`) that is a child of the horizontal tab strip region (patch 0006: `SetCrescentSnoozedEntry`, `CrescentSnoozedWidth`), laid out right after the last tab and before the new tab button, which moves right by its width: the strip height of a tab, a tab's hover shape and colours (`TabStyle`), an alarm clock, "Snoozed" and a pill with the count and when the first wakes ("4 · 57m"). It is not a tab: it is not in the tab model, so it has no page, no close button, is never dragged, saved, archived, synced or counted by Close Other Tabs, Cmd+1..9, the tab switcher or tab search, and never makes a window "have tabs". It is shown only while at least one pin is asleep in any loaded Profile with a window (the panel's own gatherer and rows, `GatherSleepingPins`), and is absent otherwise (no empty state in the strip). It is not made in a private window or a window without Spaces, and a private window's tabs are never listed. VoiceOver reads a button named "Snoozed, 3 pages sleeping, first wakes in 57 minutes", which says it has a popup and whether the card is open.

**The card.** A bubble under the entry (toward the middle of the window), titled "Snoozed" with a close button, whose body is the panel's own list in a card mode (`AllSnoozedView`, `CreateAllSnoozedCard`): the same rows (title, "Profile · Space › Folder", "time left"), order, empty state, row menu (Wake Now, Remind Me ▸ with the tab menu's four times and Custom…, Show in Space which never wakes, Unpin only while pinned; no Delete) and row actions as the Library's page; 380 wide, six rows and then it scrolls. Nothing in the ordering or the words is a copy: `SnoozedTabFor` (`crescent/snoozed_tab_policy.h`) calls `AllSnoozedRows`. A row's press goes to the Space and opens the page (which wakes it, also across Profiles), exactly the panel's rule; every row action closes the card.

**Hover, press, keys.** Resting the pointer on the entry for 350 ms (the downloads list's own delay) opens the card; it closes 450 ms after the pointer has left both the entry and the card (room to cross the gap) and never while a row's menu is open. A press on the entry, Return or Space on the focused entry (Chromium's buttons take Return only off this computer; the entry takes both), or the command "View All Snoozed" (and the Space menu's "All Snoozed" and the sidebar's alarm button, which call the same function) opens it and keeps it until dismissed: Escape, a press on the entry again, a press anywhere else in the window (a window event monitor), a row action, the window losing its place in front, or the entry going away (nothing asleep any more). Escape also cancels an opening the pointer's resting has begun, and after Escape or a row action a pointer still resting on the entry does not open the card again until it has left and come back. A kept card takes the keyboard (Tab walks its controls); a card closed from the keyboard gives it back to the entry. The pointer's place is also read every 100 ms while a hover card is open, so that an enter or a leave no event reported cannot keep a card open. With nothing asleep the command opens the same card under the strip's buttons with the panel's empty message ("Nothing is snoozed", chosen over a toast); with vertical tabs the strip is still there, unseen, so `ShowSnoozedTabCard` answers only where the strip is drawn (`SnoozedSurfaceFor`) and the sidebar's panel opens as before. Vertical tabs, and a hidden sidebar without tabs on top, change nothing.

**Refresh.** The entry looks again when a pin changes (`NotifyPinChanged`: snoozed, woken, unpinned, moved to another Space, in any window; a burst is one look 250 ms later), when the window's tab model changes (a session coming back; 300 ms later), when the sidebar's Snoozed section is rebuilt, and at the panel's 20 second tick (a pin coming due). The card's list is refreshed with it. **A rebuild no longer waits for nothing:** neither the card nor the Library's panel is rebuilt while a row's menu is open (`SnoozedCardMayRebuild`; the panel's earlier note said an open row menu was closed by a refresh): it looks again 0.5 s later.

**Round 2 (2026-12-02, after the owner's answers and a review of e54e542).** (A) *The entry says what is sleeping and when the first wakes:* "Snoozed 4 · 57m", the count and the first pin's time left in the rows' own words (`SnoozeChipText`); the clock is Lucide's `alarm-clock` in the theme's accent (`ui::kColorSysPrimary`, not a fixed blue). The name a screen reader hears is "Snoozed, 4 pages sleeping, first wakes in 57 minutes" ("wakes in" for one page). In a strip with too little room (the room is what is left of the region once the tabs are at their narrowest, the new tab button, the end buttons and the grab handle have theirs: `FitSnoozedTab`, patch 0006) the time goes first, then the title; the icon and the count stay. (B) *The rows, in the card and in the sidebar's All Snoozed page alike (one row view, `SleepingRow`):* the alarm clock and the time left in the accent, and under the pointer or with the keyboard on the row the alarm clock with a slash (Lucide `alarm-clock-off`) in their place: pressing it is Wake Now for that pin (the row menu's own action, tooltip and name "Wake now"); the entry keeps its alarm clock and opens the card as before. Read at row level because "wake this issue" is a per-item action in the reference list; the row menu keeps Wake Now. The two icons are Lucide's, redrawn as stroked vector paths (`snooze_icon.h`, ISC licence in `THIRD_PARTY_NOTICES.md`); joins are Skia's miter, not Lucide's round. `kAlarmIcon`, which the sidebar's Snoozed header button, the Space menu's item and the empty states draw, is now the same alarm clock (it was a glyph of our own). (C) *The review's non-blocking items.* 1: nothing is built, observed, timed or looked into for a window that may not have the entry (`CanHaveSnoozedTab`: a private window or one with no Spaces; the entry is not made there, `ShowPinned` refuses it, and the count is asked before any pin is gathered). 2: a look that finds the same list leaves the rows as they are (the card's and the panel's `Rebuild` compare the signature first, so a row that has the keyboard keeps it; the rows are made once per change; round 3 corrects what that skipped); with the card closed only the count and the first wake are read, in one pass that makes no rows, sorts nothing and does no favicon lookups (round 3 made it a hash set, `SnoozedTabCounter`; round 2 said "linear" and used an ordered set); the row list's own dedupe is a hash set too, after its sort, which stays O(n log n). 3: `empty_card_` is reset when the empty card closes. 4: Escape and the window leaving the front cancel a pending opening (the window's keys and activation are watched from the moment the pointer rests, `SnoozedCardWatchesKeys` and `SnoozedCardWatchesFront`), and Space with a modifier (cmd, ctrl, option, shift) does not press the entry (also not on its release, `SnoozedEntrySpaceReleaseClicks`). 5: the card's arrow is the one for the half of the window the entry is in, handed over mirrored in a right-to-left window (`SnoozedCardArrowIsRight`), and the entry is a child before the new tab button, so that the keyboard and a screen reader meet it in the order it is drawn; checked live with a forced right-to-left UI. 6: "Show in Space" and a row press go to the Space the pin is in when the action runs (`SnoozedShowInSpaceTarget`; a pin that is gone, or in no Space, does nothing visible).

**Round 3 (2026-12-02, after a narrow review of 85f5d65, which blocked on one regression of round 2).** *The blocking item, fixed.* Two windows of one Profile each hold a copy of a pin, and the list shows the copy of the window that was in front. A look that found the same words (the same signature) returned before it replaced the pins it had found, so after a window closed a row kept the tab of that window: pressing the row and Wake Now did nothing and the row menu's commands were disabled, for the sidebar's All Snoozed page and for the card alike (one view), until the page was opened again; before round 2 a scheduled rebuild had always refreshed it. The view now keeps one `AllSnoozedShown<SleepingPins>` (`all_snoozed_policy.h`) and a look is `Look(found, signature)`: a list that is not the one shown makes new rows; the same list leaves the rows (and the keyboard on one of them) alone and takes the pins of this look, since a row holds only its index in the list and acts on the pin it has there when it is pressed (`AllSnoozedLookFor`, `AllSnoozedSignature`; the strip's entry holds no tab, it counts). The page and the card also look when a window closes (`BrowserCollectionObserver::OnBrowserClosed`): a first version that only replaced the pins left the commands disabled for up to a tick (20 s) after the window closed. Live, on the round-2 package and the final one, with two windows of one Profile: the row's commands were all disabled and a press did nothing after the other window closed, and all enabled at the first poll (1 s) with the fix, Wake Now waking the pin (`live-checks.md`, Round 3). Not driven: the card (it closes when its window leaves the front, so the sequence cannot be made with it) and the row press on the final package (same list and target as the menu's). *The non-blocking items.* 1: "linear" was not true: the strip's count and the list's dedupe used ordered sets, and the closed card materialised a vector of stamps. The count is now a `SnoozedTabCounter` fed one pin at a time (a hash set of the pins that sleep: one look-up each, no sort, no list), the dedupe is a hash set keyed by `AllSnoozedPinKey` (the Profile's length, a colon, the Profile and the identity: no two pairs share a key, checked on every pair of short strings that have colons and digits), and the rows are still sorted once; the smoke compares both with the earlier algorithm over 3,500 sets of pins with such ids. 2: the wake button's focus: it tells its row when it gains or loses the keyboard (`SleepingWakeButton`), so the row puts the alarm clock and its time back when neither has it, and the explicit "accessible only" was taken off so the platform's own default for buttons applies (in the tab order where the platform has buttons there; with Full Keyboard Access on this computer). 3: a right click on the wake button forwards to the row's menu (`set_context_menu_controller`). 4: `Refresh` first asks whether the window may still have the entry (`CanHaveSnoozedTab`, now `SnoozedTabStaysArmed`: any layout, so vertical tabs only hide it); a window that no longer may (its Spaces registry no longer writable) has the entry shut down at its next look: hidden, its look, tab-change look, pointer reading and card timers stopped, its observers of the tabs and the window removed, its card closed (the command's empty card included), and it leaves the registry. It stays dormant until its strip view is put in a window again, so a registry that becomes writable again brings no entry back until the window is made again. Not driven live: a window whose registry stops being writable with the entry standing (nothing in the test copy does it); the rule is the smoke's and the shutdown is the code's.

**Rules and their checks.** The pure rules (when the entry exists and is shown, its count and words, that its list is the panel's, when the card opens and closes, which surface the command opens, which keys press the entry, when focus returns) are `snoozed_tab_policy.h`, tested by `snoozed_tab_smoke` (128 checks and every order of up to five of 14 card events, 537,824 orders, 0 failures) and, for the rows (the wake button, the hash-set key, the signature, and a model of two windows of one Profile that holds the real `AllSnoozedShown`), `all_snoozed_smoke` (101 checks); each rule was broken once in its policy and the smoke caught it, 79 of 79 (`research/snoozed/snoozed-tab-top-2026-12-02/mutations.json`; round 3 added 15, among them the review's defect: a look that finds the same list keeps the closed window's pins). Live, on packaged `.dev` copies with two synthetic Profiles: `research/snoozed/snoozed-tab-top-2026-12-02/live-checks.md` and its screens. Counts on the final sources (round 3): the 35 standalone smoke targets built and run (33 as run; the two that take a fixture with theirs: `import_smoke` passes, and `browser_import_smoke` through `tools/test-browser-import.py` 40 native checks and `tools/test-arc-import-shapes.py`), the sync-core group 23 suites and 1,060,998 checks, `npm test` 171, the Python tests 31 files, 0 failing (the seven that make or use signing keys not run), the split-close smoke on the packaged copy of the final sources 60 of 60, provenance 370 files, the patch export and the stack check clean, `chrome` built last with its manifest verified. Three faults the live checks of the first round found and fixed: the entry took until the 20 second look to follow a snooze or a restored session (now the pin hook and the tab observer); the card did not count the pointer on its rows as on the card, and Return did not press the entry; with vertical tabs the sidebar's alarm button and the command opened the card from the unseen strip. Not verified: VoiceOver itself, a real pointer, touch, more than six rows, Custom…, Cmd+1..9 and the tab switcher (they read the tab model, which the entry is not in), a Space modifier on a real keyboard (the in-process driver's key events carry no modifier flags, so the rule is the smoke's and the code's, not a live check), and "Show in Space" for a pin moved while the menu is open (it needs a second actor while a native menu tracks).

## All Snoozed on the computer: the panel, and three small fixes (design note, 2026-12-02)

Written before the panel code, for `build/qa/all-snoozed-panel-2026-12-01/spec.md` and `docs/plans/all-snoozed-list.md` ("The desktop", PR 2). No protocol, `crescent_sync.h` or core change: the panel only reads what the open tabs hold.

**Shell.** The panel is the Library's own, the one the Archive uses: `ShowLibraryPage` (`library_views.cc`) gets a seventh page, `LibraryPage::kSnoozed`, with the same 440×600 body next to the rail, the same back arrow, a `views::ScrollView`, and rows built like the Archive's (`ArchiveEntryButton`: icon, title, a second line, `LibraryTextButton`'s hover). It is set into the sidebar and closed exactly as the Archive is (`SetCrescentLibrary`, `CloseLibrary`), so with the sidebar on the right it is on the right, and with the sidebar hidden or tabs on top it does what the Archive does there: nothing you can see (the page is set, and shows when the sidebar is back; "View Archive" does the same). Checked live, below. (With tabs on top this is superseded by the Snoozed entry of the tab strip, the note above: the entry points open its card there; with the sidebar hidden and the tabs not on top it is still as said.) The rail keeps its six buttons (a seventh would not fit its 600 points); the page is reached from its entry points, and none of the rail's buttons is marked on it. Title "Snoozed".

**What it lists.** Every pin that is asleep now (`IsTabAsleep`) in every normal, non-private window that has Spaces (`ForEachCurrentBrowserWindowInterfaceOrderedByActivation`), whatever Space the pin is in; a Favorite is never listed (it cannot sleep). A due pin (its time passed) is back among the pins and is not listed. Snooze state lives on open tabs, so a pin with no tab has none and is not invented. The windows of one Profile each hold a copy of a pin: it is one row, at its soonest wake (`AllSnoozedRows`, `all_snoozed_policy.h`). Order, row text, VoiceOver words and the empty state are pure (`all_snoozed_policy.h`, `all_snoozed_smoke`); the order is `SnoozedBefore` from `snooze_policy.h`, which `SortSnoozed` now uses too.

**Other Profiles.** The panel lists every loaded Profile that has a window, as the Spaces board does (the code already walks them and hands the window over to the Profile's one, `HandOffToWindow`), so a row of another Profile names its Profile ("Work · Home › Admin") when the person has more than one. A Profile with no window open has no tabs on this computer and so nothing asleep; the panel says so under its list ("Profiles with no window open on this computer are not listed.") when the person has such a Profile, and says nothing when every Profile is listed.

**Refresh.** The panel compares what it would show every 20 seconds (the sidebar's own tick) and builds the rows again when anything differs, which includes the time left every minute and a pin that comes due; it also builds them again when the sidebar's Snoozed section is rebuilt (a pin snoozed, woken or dismissed in this window) and straight after one of its own actions (Wake Now takes the pin out of the list at once) and again 0.8 seconds later (Unpin settles the tab strip after it returns). A change in another window of the same Profile shows at the next tick.

**Entry points, all the same panel.** (1) The sidebar's Snoozed header: the header keeps its click (fold the section) and gets an alarm button at its right, "All Snoozed" (tooltip and name). (2) The Space menu ("⋯"): "All Snoozed", alarm icon. The desktop's Space menu has no Archive item (the Archive is the Library's page), so it is not "above Archive": it stands in its own group directly above "Manage Spaces…", the item that opens the Library. (3) A command, `kViewAllSnoozedCommand` (id 2182; "View All Snoozed", the name in `all_snoozed_title.h`), in the shortcut catalog, so the command bar finds it by typing and Settings lists it with no key given (left-hand-only keys are the owner's to choose; none is added). Opening a panel changes nothing, so there is nothing for the command layer's journal to record and no actor to name; the row actions are the sidebar's own calls, made by the person.

**Rows.** Press a row: go to the pin's Space (handing the window over for another Profile's), open the page, which wakes it (`SetSnoozeUntil` 0 on activation, the section's own rule). Context menu: Wake Now; Remind Me ▸ (the same four times as the tab menu, then Custom…); Show in Space (goes to the Space and shows the Snoozed section, wakes nothing: a Space switch never brings a sleeping pin to the front, `space_switch_policy.h`, and a Space with no awake tab gets a new tab, its Start page); then Unpin, which unpins that one tab (`TabStripModel::SetTabPinned`, only while it is still pinned) and wakes it first. The desktop has no "Delete" for a pin (closing a pin only unloads it, which a sleeping pin already is; a pin leaves by Unpin and then closing the Today tab it became), so none is offered: the iPhone's swipe Delete has no desktop twin, and the spec's "Delete and Unpin with the existing wording and confirmations" is met by Unpin alone (no confirmation exists for it).

**Keyboard and VoiceOver.** A row is a button, so it takes focus as the Archive's rows do (on this computer a button takes focus from the keyboard only where Full Keyboard Access is on): Tab and Shift+Tab move focus as in the Archive, Space presses a row, and Return presses none (`SidebarRowKeyPresses`, the rule the small-fixes pull request set for tab rows). A row handles no arrow key and is marked as a tab row of the sidebar (`MarkSidebarTabRow`), so Up and Down select no row and move no focus on, off or through one (the traversal skips marked rows); the scroll view scrolls. VoiceOver activates a row with its own press action, which the key rules do not touch. Each row's label is its title and its value (AXValue) "snoozed, 45m left, in Home" (", Work Profile" too with more than one Profile). App text says "computer", never "Mac".

**The lows carried over from the review of #212**, each its own commit. (1) Restoring one page of a closed saved tab group on its own (History menu, `chrome.sessions`) can open a second copy of a page the group holds. A first fix (`befe200`: `BrowserLiveTabContext::AddRestoredTab` returned without adding the page when this call opened the group and the group held it) was reverted after review: the early return skips restoring `tab.navigations`, and the caller then erases the closed-tab record, so the page lost its Back history (2 entries saved, 1 restored), and `chrome.sessions.restore(id)` for that tab reported "No active tab" (the group's tabs open, but no live tab is returned to the extension). It stays Chromium's behaviour and a written limit (the note "Left as found", below); fixing it must also keep the page's Back history and the `chrome.sessions.restore` result. (2) `KeepStoppedGroup` saved a staying tab with no saved tab of its own, at an address saved groups cannot sync, as `chrome://newtab`, and reconnecting took the tab there ("Leave site?" a second time): it now saves the tab at its own address, as upstream's `CreateSavedTabGroupTabFromWebContents` does (`crescent::StayingTabAddress`). Reproduced only as a model of the decision (`closing_groups_smoke`, `--other-address` models what saved groups can sync as web pages): 9 checks, 6 failing before, 0 after; the live case (a `file:` page staying in a closed group) was not run. (3) `NoteSavedGroupClosing` kept a note for every closed saved group until quit: the notes are a small ledger (`closing_groups.h`) and `TabStripModel::NotifyTabGroupClosed` and `NotifyTabGroupDetached` forget the note; `closing_groups_smoke` runs every order of up to four begin, stop and close steps of two groups: 1,564 checks, 330 failing with the calls of the build before (`--never-forgets`), 0 after; the browser's tab strip was not run for it.

**Review of 4e778ea (2026-12-02), what changed.** (R1) "Show in Space" cleared a reminder: with a sleeping pin P and an awake tab T in Space A, T moved to Space B by Move To, `SwitchSpace` found T no longer in A and fell back to A's only tab, P, loaded it and activated it, and the activation observer woke it. The choice of tab is now `SpaceSwitchTarget` (the tab shown last when it is in the Space and awake, else the first awake tab, a loaded one before an unloaded one, else none), and `SwitchSpace` makes a new tab in a Space that has no awake tab; `all_snoozed_smoke` runs the exact sequence on a model window that uses the rule, and the case was run live (the sleeping pin kept its "1d", the Space showed its Start page). (R2) The first fix of the History-menu double open was reverted (note above). (R3) The panel's Unpin ran the tab menu's toggle, which acts on the whole selection of tabs and would pin an unpinned tab; it now unpins that one tab only while it is pinned. (R4) A sleeping row was not marked as a sidebar tab row, so Down could take the keyboard focus onto it; it is marked, and the smoke runs the shared rule over a model of the panel. (R5) The smoke compared the command's name with a helper, not the shortcut catalog's entry; it now asserts the entry the browser reads, which showed that the command's id (2178) was `kCopyFullPageCaptureCommand`'s and that the widened parity range would have run Copy Full-Page Capture as the panel: the command is 2182, outside the contiguous parity range (no id of it is free), which `IsKeyboardParityCommand` extends by that one id. Each of R1, R3, R4 and R5 was broken once in the policy, the catalog, the title or the ids and the smoke caught it (8 of 8, `mutations-review.json`).

**Status, 2026-12-02, after the review (the final sources; counts are checks or cases run).** `all_snoozed_smoke` 69 checks, 0 failures; each of its rules broken once, 19 of 19 caught (`mutations.json`) and the review's rules 8 of 8 (`mutations-review.json`). `closing_groups_smoke` 1,564 checks; `archive_sequence_smoke` (all modes) 111,901 cases, 0 failing; `sidebar_policy_smoke` 45 lines, `keyboard_policy_smoke` 2, `command_bar_smoke` 4, `archive_record_smoke` 13, `workspace_registry_smoke` 32, `settings_actions_smoke` 23; the sync-core group 22 suites, 1,060,867 checks; `npm test` 98; the Python tests CI runs 24 (the three that make signing keys not run); provenance 344 files; the patch export changes nothing and `apply-chromium-patches.py --check` finds the stack applied. Live, on a packaged `.dev` copy with two synthetic Profiles (`research/snoozed/all-snoozed-2026-12-02/live-checks.md`, twice: before and after the review): order, a tie in title order, a pin that comes due while the panel is open, Wake Now, Remind Me, Show in Space (the review's case: the pin keeps its reminder), a press that wakes and opens (also across Profiles), Unpin, the empty state, all three entry points, sidebar on the right, light and dark, and a snooze across a restart passed. Not verified: VoiceOver itself, keyboard focus on a row with Return and the arrows (only the shared rule and the marker, in `all_snoozed_smoke` and `sidebar_policy_smoke`), a real pointer, two windows of one Profile, the Unpin selection race, and the lows' live cases (a `file:` page staying in a closed group; the tab strip's group note), which cannot run without a browser driver for them.

## Deleting a Profile, and snooze over sync: the browser's half (design note, 2026-12-01)

Written before any code, for `build/qa/profile-delete-snooze-2026-12-01/spec.md` and `docs/plans/profile-delete-and-snooze-integration.md`. It says where each duty of the core's note is satisfied in the browser. Nothing here needs a protocol, `crescent_sync.h` or core change. Status lines at the end of the section are updated as the work lands.

**The first point at which a Profile deletion is certain.** Traced in the pinned Chromium (`chrome/browser/profiles/delete_profile_helper.cc`): `MaybeScheduleProfileForDeletion` schedules the path (stage SCHEDULING), closes every window of a loaded Profile with `CloseAllBrowsersWithProfile(skip_beforeunload=false, ...)` and a "Leave site?" answer of Stay calls `CancelProfileDeletion`. Only after every window has closed and a surviving Profile is active does `FinishDeletingProfile` call `MarkProfileDirectoryForDeletion` (`nuke_profile_directory_utils.cc`): the stage becomes MARKED, the folder is appended to Local State's `kProfilesDeleted`, and the entry is made ephemeral and omitted. Nothing cancels a MARKED Profile, so that call is the first certain point, not the click, not `MaybeScheduleProfileForDeletion`, not `ProfileManagerObserver::OnProfileMarkedForPermanentDeletion` (which comes later and not at all when the Profile fails to load). Crescent patches those two functions only (patch 0008) to tell a registered observer, `MarkProfileDirectoryForDeletion(path)` "now certain" and `CancelProfileDeletion(path)` "called off": no polling, no timer. Crescent's own dialog tells the observer which Profile id it is deleting before it calls `webui::DeleteProfileAtPath`, so the observer knows the deletion the person made through Crescent's dialog (settings, the undo of an imported Profile, Chromium's picker once it opens that dialog). **Update (third review):** the observer is now called at the top of `MarkProfileDirectoryForDeletion`, before Chromium's own record of the deletion, and it handles EVERY deletion, registered or not: a deletion from another Chromium path (a policy that forbids the signed-in account, a failed sign-in) is put on the host's list by the Profile id the loaded Profile holds, else the id the host knew for that folder, else the id in its Preferences file, and forgotten and purged like any other; and at the start Chromium's own list of deleted Profiles is read as a second source for what a crash still lost. No last-Profile guard was added to Chromium's policy path (`AccountsPolicyManager`): it is Chromium's own confirmation of a forced removal, and with one Profile Chromium makes a fresh one; the requirement kept is that no text of a deleted Profile survives.

**What happens at the click (steps 0 and 2 of the core's note).** The dialog (typed name, counts, the choice for Spaces) is `crescent/profile_delete_view.cc`; its pure rules (the typed name, the counts sentence, whether a choice is offered, the deleted-Profile list) are `profile_delete_policy.h` with a smoke. "Delete Profile" then: (1) moves the Spaces one at a time with `MoveSpaceToProfile` (given a completion callback; each move hands the window over, loads the receiving Profile and opens a window for it if it has none, and removes the Space from the old Profile only after that); a Space that cannot move stops the delete before anything is deleted; (2) moved Spaces keep their Hub ids: `MoveSpaceToProfile` writes which Space, folders and pins moved where in the journal and tells phone sync when the move is final (the old Profile's loss is on disk; a move taken back moves nothing; a start that finds the move done moves them from the journal), and phone sync binds the receiving Profile's `<profile>_<raw>` ids to the existing Hub ids in `NodeIds` (new public `NodeIds::Keep`, kept in `ids.json`; queued if the ids are not loaded, written to the file directly while sync is off); (3) step 0: sync on and running, `PhoneSync::SendBeforeDeletion` sends the browser's whole state (as many passes as the publisher has ops, at most three, and three tries) and only then is `DeleteProfileAtPath` called; if the send keeps failing (three tries) the delete goes on all the same and the person is told that phone sync is behind, in the core note's words: what is at stake is only a Space moved in the last minutes and not yet sent (lost with the old Profile at the purge, 30 days on, unless a send that lists it first goes through) and a page the record has as dropped while the Hub shows it live (the Profile stays out of the Trash and is never purged: delete it again after a good send); the text of the Profile is forgotten in the record either way. The note is a notice on Settings' phone sync card that stays until it is dismissed, and is shown in a window the person will see (the window the delete started from when it stays, as the Profile picker does; else the first window that opens). A record that cannot be read (`RECORD_UNREADABLE`) cannot be sent over and ForgetDeletedProfile will replace the file as the owner decided, so that case goes on without a word. Phone sync turned off is silent; turned on and still starting (or the browser still at its launch) is waited for, 15 seconds at most, and then is a send that failed; turned on and not started (`STORE_UNAVAILABLE` and the like) is a send that failed at once (`SyncStateBeforeDelete`, `AfterSendBeforeDelete`: the two functions the note's wording lives in). A cancelled delete ("Leave site?" answered Stay) leaves the moved Spaces moved, says so, and is followed by a send.

**How the snapshot lists a Profile with no window (core step 1 and 4b(i)).** `CollectPublishSnapshot` reads every Profile with a normal window that is not restoring as it did, and now also lists, from the Profiles of `ProfileAttributesStorage` that are not omitted, ephemeral or marked for deletion and have a `crescent.profile_id`, every one it did not read: its Profile node (name from the storage entry, emoji from its prefs) and its Spaces as its registry tells them, **not** in `covered` and with no pins (a loaded Profile is read from its live prefs; one that is not loaded from its `Preferences` file, parsed off the UI thread by a task that runs at every look and keeps the answer until the file's modification time changes). A Profile whose registry cannot be read is not listed, as before. No snapshot lists a Profile for which `IsProfileDirectoryMarkedForDeletion` holds, whatever its windows are doing. The receiving Profile of a move is loaded by `MoveSpaceToProfile` before the Space leaves the old Profile, so it is read from live prefs at the first snapshot after the move (covered once its window has restored, listed and uncovered until then): the browser can move into a Profile with no window, and the duty holds without refusing the move. The snapshot at step 0 and at the deletion is the same snapshot every send takes. A move writes two registries one after the other (the receiving Profile's first, in `AdoptMovedSpace`, the old Profile's when the window has been handed over, in `FinishMove`), so no snapshot may land between them: phone sync is told when a move starts and when it has finished or failed (`PhoneSync::HoldForSpaceMove`), and while any is under way nothing is sent, no apply round starts and no Forget or Purge runs. The receiving Profile's write comes first, so a Space is never in neither Profile, and its ids are bound in that same task, so it is never two nodes. The dialog offers only Profiles whose registry can be read (a loaded one that `CanEditSpaces`, else the `Preferences` file parsed); a move that fails stops the delete before anything is deleted, with the Spaces moved so far left moved and said so.

**The host's deleted-Profile list.** `Crescent Sync/deleted-profiles.json` (`{"v":1,"profiles":[{"id","folder"}]}`), kept apart from `published.json`, written atomically on phone sync's sequence. At the certain point the id is added (and the file written) first, and only then is `ForgetDeletedProfile(record, id, remaining)` called with `remaining` = the browser's snapshot at that moment; its record is written if changed; `replaced` tells the person (Settings' phone sync line) that recent changes made on their phone may be replaced by what this computer has; `marks_lost` runs Forget again for every id on the list. At every start (first look at the browser, sync on or off) the list is walked: a Profile that still exists is dropped from the list and passed to `UnmarkDeletedProfile`, then one send is owed (even though the snapshot is unchanged); one that is gone is passed to `ForgetDeletedProfile`; one that cannot be told (its folder exists and its id cannot be read) stays and is looked at again. An entry leaves the list when `PurgeNow` reports it in `purged`. Every Profile on the list is named in `snapshot.covered` until then. "Still exists" means: the folder is a Profile of the storage, not marked, and its `crescent.profile_id` (live prefs, else `Preferences`) is the listed one: a folder name reused by a new Profile is not the old one.

**How the record is serialised.** Reads and writes of `published.json` are done only on phone sync's sequence, and everything that reads it, plans on the UI thread and writes later, holds the others: a send (the gate's in-flight flag), an apply round (`applying_`, until its write is posted), and now `ForgetDeletedProfile`, `UnmarkDeletedProfile`, `PurgeNow` and the step-0 send are record operations queued FIFO and run one at a time only while none of those is in flight; the send and the apply round do not start while one runs. Four obligations are honoured: `PublishResult::apply_owed` and `PurgeResult::apply_owed` run an apply round; `ApplyPlan::publish_owed` sends now whatever the gate says; any `PurgeNow` error is followed by an apply round; `HUB_UNREADABLE_TREE` is a failed send like any other. `PurgeNow` runs on that sequence after each send that went through and on an hourly timer while the Hub runs; a Profile it reports as purged leaves the list and the SQLite logs are truncated; a restored folder whose `crescent.profile_id` is in `purged_profiles` (or whose ids are in `purged_ids`) gets a new id, and what takes its id from the Profile's new ones.

**The stores.** `SyncSqliteStore::Open` sets `PRAGMA secure_delete=ON`; after a `purged` answer `SyncHubService` truncates the write-ahead log of both files (`PRAGMA wal_checkpoint(TRUNCATE)`) on the service's own thread. "Crescent Safe Storage" is not touched by any of this: no code path deletes a Keychain item (the code was searched). That another Profile's saved password still opens after the delete is **not verified**: the test copies use the mock Keychain.

**Snooze (item B).** Collector: `CollectedPin::snooze` (optional; `SnoozeUntil(contents)` for a pin with a tab, `RetainedPin`'s for a kept pin, unset for an imported pin not made yet); `RetainedPin` carries the wake time and `RetainPin` stores it where the Profile keeps its pins, which gives it back to the tab made from it; `SnapshotKey` has the snooze in both keys. Apply: `kCreate` makes a pin with `snooze_until_ms`, `kSetContent` with `snooze_changed` sets it on every copy with `SetSnoozeUntil` and settles each copy that is now asleep (`SettleSnoozedTab`), a copy that cannot sleep (a page of a split view) leaves it and the action is reported done. The required test comes first: `phone_sync_snooze_smoke` runs the real publisher and apply planner against the core's Hub with a modelled phone and a browser model built from the collector's own types (snooze a pin on the phone, rename it on the computer, the snooze survives; also the reverse, a due pin).

Status (2026-12-01, built on `feat/profile-delete-and-snooze-sync`; nothing pushed). **Built:** item B in full (collector, `RetainedPin`, `SnapshotKey`, apply) and item A: the typed-name dialog with counts and the move-or-delete choice (`profile_delete_view.cc`, `profile_delete_policy.*`), one path for every delete (Settings, the undo of an imported Profile, Chromium's picker and its sign-out-and-delete, all patched in 0006 and 0008 to open that dialog; the only caller of `webui::DeleteProfileAtPath` is `profile_delete_view.cc`), Chromium's two hooks (patch 0008), the host's list and the record's operations in `phone_sync.cc`, the snapshot that lists every Profile, `NodeIds::Keep`/`KeepMovedSpace` for moved Spaces, `PurgeNow` hourly and after a send, `secure_delete` and the log truncation. **Chosen:** the step-0 send that keeps failing lets the delete go on and tells the person, in the core note's words (`AfterSendBeforeDelete`); a Profile with no window is read from its `Preferences` off the UI thread and, until that has been read once, is not listed; a restored Profile whose id the Hub has purged is given a new `crescent.profile_id` when it is loaded (a Profile that is not loaded is not sent meanwhile); the browser's picker is opened for the dialog by the message it already sends, not by a click in its page. **Not changed:** `native/core/sync`, the protocol, `crescent_sync.h`.

Checked on the final sources (counts are cases run): `tools/chromium-sync-core-smoke.py` 21 suites, 1,022,198 checks, none failing, among them `phone_sync_snooze_smoke` 86 (a pin snoozed on the phone and renamed on the computer keeps its snooze; the reverse; a due pin; a pin the browser cannot read is never sent as awake; a retained pin; a copy that cannot sleep, all against the real publisher, the real apply planner and the core's Hub), `profile_delete_smoke` 44, `phone_sync_collect_smoke` 173 (a Profile with no window listed and not covered, a moved Space under its Hub ids, the id in a Preferences file); the core with CMake (`-DCRESCENT_CORE_ONLY=ON`) and `ctest` 13 of 13 (without `crescent_dev_hub_self_test` and `crescent_filter_list`); `npm test` 98 of 98; the 22 Python test files CI runs besides the three that create signing keys; the provenance check (336 files); the patch stack applies to the pinned base and equals the checkout (`export-chromium-patches.py --check`, `apply-chromium-patches.py --check`). Broken rules, one at a time, each caught by a smoke: see `research/sync/profile-delete-snooze-2026-12-01/mutations.json`.

Live, on a packaged `.dev` copy (ad hoc, mock Keychain, scratch `--user-data-dir`, loopback fixtures, `download.default_directory` in scratch, no Save panel opened; screen unlocked; the fake phone `crescent_fake_phone` built with CMake): acceptance 2 (the delete button is disabled for another case, a trailing space and a part, enabled for the exact name, typed with real key events; Cancel leaves the windows, the folder and Local State as they were; Chromium's picker message `removeProfile` opens this dialog), 3 (a page that answers "Leave site?" with Cancel: nothing deleted, the note says so and that moved Spaces stay moved, no list file written), 4 in part (after the delete and after a restart: the folder is gone, Local State no longer lists it, the windows are closed, the other Profile is selected; the cache folder lies inside the scratch data folder), 5 in part (with the fake phone, not a real one: the deleted Profile is in the Hub's Trash, its two Spaces are under the other Profile with their original Hub ids, their pins inside them, the step-0 send came first), 6 (the last Profile's Remove is disabled), 7/10 (`published.json` after the delete holds the deleted Profile by id only: no name, no address; the pins that moved are the other Profile's), 8 (static, and the picker), 9 in part (the moved Spaces and their pins are shown at once, and the receiving Profile's registry holds them after a restart), 11 (the phone purged the deleted Profile; its folder came back with the old id; the browser gave it a new id, the creates were taken and the old ids stay tombstoned), the called-off-deletion path (a Profile whose folder exists while its id is on the list comes off the list, is unmarked, one send follows and the Hub has it out of the Trash), and snooze (a pin snoozed by the fake phone is asleep on the computer: "snoozed, 2h left" in the sidebar, and it kept its snooze through the computer's sends). Screenshots, the table of the checks and what the phone saw: `research/sync/profile-delete-snooze-2026-12-01/` (`screens/`, `live-checks.md`, `hub-view-run3.json`, `hub-view-restored-purged.json`).

**Review fixes and the core's fifth re-check (2026-12-01, after f377924).** The core's fixes came onto the branch (49b28c1); the host needed no change for them (it uses `PublishResult::apply_owed` and `PurgeResult::apply_owed`, not the renamed `Published::apply_owed` or `ApplyPlan::looked`); the includers of the changed core headers were touched, since a core header change does not rebuild its dependents (a first run of `sync_apply_smoke` aborted on a stale object until they were). Fixed from the independent review: **H1** a move carries the pins the Profile keeps for the Space whether or not a window holds them (`MoveSpaceToProfile` adds the kept pins that no window holds), a Profile with no window, or only a window of Today tabs, has its kept pins brought into a window (and its session restored) and waited for first, nothing is taken from the old Profile or forgotten until every pinned page has been seen in the receiving Profile, and a move that fails or never finishes (a watchdog, since 40 seconds from the start of the move) takes the Space back out of the receiving Profile and leaves the old one as it was; a move is written down in Local State while the Space is in two registries and a browser that quit or crashed meanwhile takes it back at the next start (`RepairInterruptedSpaceMoves`); the dialog counts a Profile with no window by what the browser keeps (pins "kept"), leaves open tabs out instead of showing 0, and shows no pin count at all for a Profile never opened since the browser started. **H2** the Spaces, folders, pins and counts are read again at yes and, if they are not what the dialog showed, the dialog is shown again; after the moves nothing is deleted while a Space, folder or pin is left. **H3** the undo of an imported Profile opens the same dialog (typed name, counts, the choice for Spaces), with its own short explanation on top: decision A1 literally. **M1** the last Profile is refused in the shared entry. **M2** the state of phone sync at a delete (above). Smaller: open tabs are Today tabs, each once; every snapshot path checks the hold on Space moves, each move has its own token (a hold no one gives back is let go for that move alone); `ForgetDeletedProfile` is given the pages named by the Hub's ids read from their file while phone sync is off (a smoke through the real core shows the moved pin keeps its text only with them); the walk of the list of deleted Profiles backs off and passes a gone Profile to the core once. New smokes: `phone_sync_delete_smoke` 55 checks through the host's path (a stale step-0 snapshot of a moved Space is recovered by the next send, with its pins and folder; a deletion called off with no window, unmark, one send, the whole subtree out of the Trash; a Profile never sent, called off and sent; Forget with and without the ids); 22 suites, 1,022,390 checks in all; `profile_delete_smoke` 60; the broken rules of these fixes: `mutations-host-path.json` (3 of 3) and `mutations-review-fixes.json` (6 of 6). Live again on a freshly packaged copy: a Space added by the phone while the dialog was open (the dialog came back with "3 Spaces"); a Profile whose only open window was the picker (holding none of its pins) deleted from the picker with its Spaces moved: the pin inside a folder and the snoozed pin arrived in the other Profile and are on the Hub under their ids, the snooze kept (screens 08 to 11); the picker refusing the only Profile (12); phone sync that could not start at a delete: it went on and the note appeared (13); and, on the new core, a restored folder with its id still on the list (unmark, one send: the Profile and what had gone into the Trash with it are live) and a phone purge then a restored folder (new id, creates taken). The live run found two faults the smokes could not: the Local State list was not registered (a startup check failure) and the wait for a window's pins let the flow die with the dialog; both fixed and committed. **Not run live:** the roll-back of a move whose pins did not arrive, the repair of an interrupted move at start, the watchdog, a delete with phone sync still starting, and the per-move holds (code and smoke of their rules only); the stale step-0 snapshot (smoke only).

**The core's sixth re-check and the second independent review (2026-12-01, after 7fdee52).** The core's sixth re-check came onto the branch (d47c0a2..a0965b8). **Apply rounds:** `snapshot.covered` names exactly the Profiles whose pages the host read in a round, and an empty one reaches nothing (`ApplyPlan::reached`). `PhoneSync::OnApplyRead` therefore makes no round at all while no window is open (`ApplyRoundMayRun`; the round is made when a window opens, `ApplyCoverage::Due`, so nothing is asked for again) and runs a round's actions only in a Profile the round read (`RunApplyActions`, which `ApplyToBrowser` goes through; an action anywhere else is refused, not run, not done); the trace has the events `apply-skipped` and, on `applied`, the counts `refused` and `reached`. `phone_sync_delete_smoke` (now 102 checks, through the real planner and the core's Hub, with a model browser that makes a phone's pin) proves: no window open, no round, a Profile that is owed one stays owed; a round that reads one Profile does not end what another is owed; a round that reads the owed Profile makes the phone's pin and ends it, with nothing sent back; the plan a snapshot with nothing covered gives names an action and reaches no Profile, and run anyway it makes nothing; a deletion called off is not reported owed while it is marked, is reported again by the send after the unmark, and the round that reads it clears it. **Moves and deletes, from the review:** (HIGH-2) a move's three writes (Local State's journal, the receiving Profile's Preferences, the old Profile's) are made in the one order that is safe at every crash point, each committed with `CommitPendingWrite` and waited for before the next (`profile_delete_policy.h`: `MoveStep`, checked as they are made by `MoveWrites`): journal, receiving Profile, old Profile, then the entry is cleared and that is committed; the delete flow's `done` runs only after the last commit, so `DeleteProfileAtPath` never runs ahead of them. The journal names the Space under both ids (the receiving Profile may already have one with the old id, and then the moved copy has another), and the start repairs by those ids: both Profiles hold it, the receiving Profile's copy (by its adopted id, never the receiving Profile's own Space) is taken out, committed, and the entry cleared and committed; a crash in the repair is repaired again to the same end. `profile_delete_smoke` (134 checks) walks every legal sequence of steps, every disk the browser's own ten-second timers could have left at every crash point, with and without an id collision, and a crash inside the repair: the Space is never in neither registry, never in both once the start has run, the receiving Profile's own Space is never removed, the repair is idempotent; the order before this fix, run through the same walk, is found to lose the Space and to leave it in both. (HIGH-3) From the yes until the deletion is certain or called off a Profile is in a set of deletions in progress; no Space moves into one (`MoveSpaceToProfile` refuses it, so do the Set Profile menu and the delete flow's list, and a dialog whose chosen target was confirmed for deletion since says so), a second dialog on the same Profile is refused, and after the send, immediately before `DeleteProfileAtPath`, the Profile is read again: a Space, a folder or a pin that arrived since the person confirmed (more than the confirmed content, or more than an empty Home after the moves) calls the delete off. The certain point itself is Chromium's and cannot be called off, so the re-read is before it. (MEDIUM-4) Favorites are per Profile and are removed with it (the owner's decision for this build): no move carries them and none is forgotten with a Space, so the dialog counts them apart, says "its Favorites are removed with it", does not ask about the Spaces for an empty Home and a Favorite, and the leftover check does not count them. (MEDIUM-5) The last Profile is counted at the yes from the Profiles that could still be used (not omitted by an import, not temporary, not marked, not in the set of deletions in progress), so two dialogs on the last two Profiles do not both pass. (LOW-6) A move that cannot take the Space out of the old Profile takes the pages it added out of every window of the receiving Profile, so a pin is in one Profile; a second move of the same Space at once (the menu's and the delete flow's) is refused. (LOW-7) The watchdog of a move runs from its start (40 seconds, a receiving Profile that is slow to load included), `ForgetWithIds` looks again for a move in progress after its asynchronous read, and the start's repair holds phone sync's snapshots. (LOW-8) The line "Waiting for phone sync to start…" is cleared when the wait ends; the note "Phone sync is behind" is a notice on the card that stays until it is dismissed, and is also shown in the window the delete started from when that stays (the Profile picker) or in the first window that opens. (LOW-9) A move that is taken back shows the window the hand-over hid. The rules above, each broken once in the real policy functions: `mutations-second-review.json` (14 of 14 caught; one mutant, a repair asking for the wrong id of a Space the receiving Profile never has, is equivalent and was replaced). **The core's last round** (08dbbc1, 58d2bcd, b743ab7: an owed Profile the browser dropped unmarked and that sits in the Hub's Trash is let go of after a send; no signature changes) is on the branch, so the final core build, `ctest` and smokes cover it. **Checked on the final sources (c3853ec):** `tools/chromium-sync-core-smoke.py` 22 suites, 1,060,498 checks, none failing (`phone_sync_delete_smoke` 102, `profile_delete_smoke` 134, `phone_sync_collect_smoke` 176, `phone_sync_snooze_smoke` 86); the core's CMake build and `ctest` 13 of 13; `npm test` 98 of 98; the 22 Python files; provenance (337 files); `export-chromium-patches.py --check` and `apply-chromium-patches.py --check`; chrome builds. **Live** (third round of `research/sync/profile-delete-snooze-2026-12-01/live-checks.md`, a packaged `.dev` copy, mock Keychain, scratch directories, the fake phone): a phone's change with no window open traces `apply-skipped` and ends nothing owed; the next window makes one round that reaches the Profile it shows and no other; an interrupted move with an id collision is repaired at the start by the adopted id, on disk before the ten-second timers, and a second start changes nothing; a delete moving two Spaces with a phone watching leaves them under the other Profile with their Hub ids, and the same with phone sync off. The first live run found two faults of the first build of these fixes that no smoke could (the re-read before the delete used a pointer to a Profile that had been unloaded once its Spaces moved, so it called off every such delete, and the note that showed went to a window with no view, a fatal check that quit the browser); both are fixed (8af8e26) and the runs above are after. a second dialog on the Profile that the first one moved its Spaces into is shown again with what it holds and then refused as the last Profile, with the note on a window that is showing. **Not run live:** the second dialog passing the count while the first deletion is still in progress (the run had the first one done by then), the Set Profile menu and the delete flow's list while a deletion waits for "Leave site?", Favorites in the dialog, the rollback of a move that stops after its pages arrived, the watchdog, the repair's hold on snapshots, the behind note from a delete started in the picker alone, the cleared waiting line, and the window a taken-back move unhides: their rules are in the smokes only. **Not verified at all:** anything with a real phone; "Crescent Safe Storage" and another Profile's saved password after a delete (mock Keychain); acceptance 1; the 30-day purge by the clock; that the order of the three writes is what the disk holds at a real crash (the walk models the browser's ten-second timers and the forced commits, it is not a power cut).

**The independent review of the whole pull request (2026-12-01, "block"), on the clean branch.** Each finding was checked against the code first; all nine were right. (1) **A purged pin trashed its whole Profile.** `AfterSend` gave the owner of each purged id a new Profile id and the next snapshot covered the old one as gone. `ReissuePurged` binds only the purged node (pin, folder, Space) to a new Hub id of its own (`NodeIds::Keep`); only a Profile that was purged itself gets a new id as a whole. The smoke runs the reviewer's case through the real Hub (purge one pin, restore it, send: the Profile, its Space, folder and other pins live under the same ids, the restored pin fresh) and the old reaction through the same model trashes the Profile. (2) **A move closed supported pins it did not carry.** `PageInAMove` decides each page with the real pin-address rule (`IsSavablePinURL`): a pinned `file:`, extension or `chrome://` page is carried; a pinned page that cannot be is a stop before anything is queued to close; a Today page that is not a web page is left behind as it always was. (3) **A failed write whose callback comes advanced the move.** After each forced commit the move reads the files back (Local State, the two Preferences) and goes on only when the step is on disk (`CommitHeld`); a destination that cannot be written is taken back with the old Profile untouched; an old Profile whose loss cannot be saved is tried again, then leaves the entry for the next start and stops the delete. The crash walk has a step "the write fails but its callback comes": the order before this loses the Space, the new one does not. (4) **Rollback lost phone-issued ids.** The Hub ids of the Space, folders and pins are journaled (`MovedSpaceToJson`) and move only when the move is final; a start that finds a move done (the old Profile has lost the Space, the receiving one has it: `MoveRepair::kComplete`) moves them; a move taken back moves nothing. (5) **A folder or pin added during a move vanished.** The Space is captured again after the receiving Profile has loaded and compared by identity (folders, pins, Today pages: `SourceChangedSinceCopy`) in the task that removes it; a change takes the move back with the pages it added. The delete flow's confirmation and its re-read after the send compare identities of Spaces, folders and pins, not counts. (6) **A crash could leave deleted URLs in published.json.** The Profile goes on the host's list, on disk, before the delete starts (the delete waits for it; the entry is only "waiting" until the deletion is certain, so the snapshot does not trash the Profile early, and a call-off or a crash that leaves the Profile in place drops it at the next start); the certain-point hook is at the top of Chromium's mark; Chromium's own list is read at the start for what a crash still lost. A blocking write on the UI thread was not possible without a Chromium `base` change (`ScopedAllowBlocking` is friend-only), so the order is made by the delete waiting for the list's write, not by a synchronous write in the hook; for a deletion Crescent did not start the list is posted from the first line of the hook, ahead of Chromium's own Local State write, and the start's read of Chromium's list covers the rest. (7) **Enterprise removal bypassed the hook.** See the design note above: every deletion is handled. (8) **A failed WAL truncation was a completed purge.** A purged Profile stays on the host's list, marked, until both stores report success (`CleanUpPurged`), tried again after a growing wait and at every start; a start leaves a purged entry alone. (9) **A picker-only delete skipped the required send.** With phone sync on and no window open the step before a delete is a send that failed (the behind notice is shown) and an owed send stays owed (`SendWithNoWindow`; trace `send-skipped`). The guards on Spaces moving into a Profile being deleted ask `MayReceiveSpaces`, the function the smoke checks and breaks once. Smokes now: `profile_delete_smoke` 186 checks, `phone_sync_delete_smoke` 161; 15 broken rules in `mutations-third-review.json`, all caught. Live (fresh `.dev` copy, rows 24 to 28 of `live-checks.md`): a pinned `file:` page is carried by a move; an unwritable destination takes the move back and stops the delete with nothing lost; the delete with a phone watching and the repair with an id collision work on the final build; the picker-only delete found the waiting-entry fault (below) but did not reach the no-window branch, since Chromium opens a window as the picker's dialog closes. **Not run live:** restoring one purged pin, a folder added while the receiving Profile loads, the Set Profile menu while a deletion waits on "Leave site?", a policy deletion, a crash between the records, a store that fails to truncate (their rules are in the smokes). **Checked on the final sources:** `tools/chromium-sync-core-smoke.py` 22 suites, 1,060,610 checks, none failing (`profile_delete_smoke` 186, `phone_sync_delete_smoke` 161); the core's CMake build and `ctest` 13 of 13 (without `crescent_dev_hub_self_test` and `crescent_filter_list`); `npm test` 98 of 98; the 27 Python test files other than the three that make signing keys; provenance (337 files); `export-chromium-patches.py --check` and `apply-chromium-patches.py --check`; chrome builds. A fault the live run found in the first build of the early list entry (it was covered as gone and trashed the Profile on the Hub before the deletion had happened) is fixed by the waiting mark.

**The second Astra review of the whole pull request (2026-12-01, "block" again, narrower: crash timing, idempotent recovery, failure injection), on the clean branch.** Each claim was checked against the code first; all were right. **A1 (retained-only pins).** A pin the Profile keeps for a Space with no window was accepted for any valid address by the Profile, skipped silently by the capture, and forgotten with the Space: lost. `RetainedPinInAMove` judges it by the rule of a pinned tab, so a retained-only `data:` pin now stops the move before anything is removed (a Favorite is left to its Profile). **A2 (the Hub ids, replayed).** Applying the same journal twice changed the destination's id from the phone's to the old Space's raw id (the first transfer takes the old Profile's binding away, so the second found a fallback), and the entry was cleared without the ids file being checked. `KeepMovedSpace` now leaves a node the destination already has an id of its own for; the transfer replies only when the ids file, read back, holds the move (`MovedSpaceHolds`), and only then is the entry cleared; a failure keeps the entry, stops the delete and leaves the Space's saved pages under the original Space for the next start to move. The smoke replays the reviewer's case and walks the crash points over the ids file and the entry with the real `NodeIds`. **A3.** (a) What the move compares just before the old Profile loses the Space now carries each pin's name, emoji, folder and snooze (not its page title, which changes by itself), the Space's name and icon and the folders' names and parents (`PinFingerprint`), so a pin snoozed or renamed after the copy takes the move back. (b) The delete's final read of the Profile is in the reply of the host-list write, in the same task as the delete (`MayStartDelete`), and anything that differs calls it off and takes its waiting entry off the list. **A4.** (a) A list that cannot be saved starts nothing: the person is told and nothing is changed. (b) The start's settling of the list no longer waits for the folders phone sync loads: they are loaded without it (`WhatAStartDoes`, `LoadProfileFolders`); the first build of the Chromium-list cover had made a start with phone sync off skip the list whenever Chromium's own list was not empty. (c) A Profile the record knows (`RecordProfileIds`) whose folder is gone from the disk and from the browser's list is put on the list and forgotten (`DeletedByAbsence`): this does not depend on sampling Chromium's list before it erases it. **A5.** The collector does not publish a temporary (ephemeral) Profile (`ProfileMayBePublished`); leftovers are covered by A4 (c). **A6.** The purge writes the marker that says the stores' logs are owed a truncation BEFORE its record (`PurgeWrites`, modelled), and the logs are truncated once at every start whatever the list says (`TruncateLogsNow`). **A7.** The step before a delete and an owed send ask whether anything was READ (`SomethingWasRead`, asked before the gone Profiles are covered with nothing in them). **B1 (known limit, written down).** The moved pins are tabs of the receiving Profile, saved by its session writer on its own time; the Profile keeps no durable copy of its pins in its Preferences (what it retains is in memory), so persisting them before the old Profile loses the Space is not a simple change (replaced by a forced session write in the third review below). The failure it needs: the receiving Profile's session files cannot be written (a disk failure on those files only, its Preferences still writable) and the browser quits or crashes before they are; then the receiving Profile has the Space after a restart and may lack its pins while the old Profile has lost both. The crash walk models the registries and the journal, not the pins, and says so; the arrival of the pins is checked in the live tab strip before the old Profile loses the Space. The steps that end a move are now one list (`SettleSteps`, `RepairSteps`) that the move runs and the smoke walks, and `RecoveryAfterUnheldCommit` is made from it. **Other known limits:** no last-Profile guard on Chromium's own policy removal of the account (Chromium's confirmation; with one Profile it makes a fresh one); a retained-only pin with an address that cannot be a pin keeps its Space from being moved until it is removed; absence detection needs the Profile's folder in `profiles.json` (a Profile the host never read has nothing of it in the record either). Smokes: `profile_delete_smoke` 211 checks, `phone_sync_delete_smoke` 194; 15 broken rules in `mutations-fourth-review.json`, all caught. **Live** (rows 29 to 35 of `live-checks.md`, a fresh `.dev` copy): a done move's ids moved at the start and replayed without being overwritten; phone sync off settling the list and finding a Profile whose folder is gone; a temporary Profile not published; a list that cannot be saved starting nothing; the earlier delete, file: pin, unwritable-destination and repair runs again. **Not run live:** killing the browser between the steps of a transfer (the window is milliseconds wide: the two states a crash leaves were started from), the two races of A3, the purge marker, a step before a delete with only a gone Profile known, a retained-only data: pin. **Checked on the final sources:** the Chromium smoke group 22 suites, 1,060,668 checks, none failing; core ctest 13 of 13; npm 98 of 98; the 27 Python test files other than the three that make signing keys; provenance 337 files; export and apply --check; check-index; chrome builds.
**The third Astra review (2026-12-01, "blocks" again: four high, three medium; narrower still), on the clean branch.** Each claim was checked against the code first; all were right. **H1 (the owner's decision, "Profiles deleted before shipping: leave them").** The absence scan of the second review took any Profile the record knew whose folder was gone, so a Profile an older build had already dropped (in the Hub's Trash, unmarked) was put on the list and marked for the purge. `RecordProfileIds` now returns only the Profiles the record shows LIVE at its last send (not marked, not dropped, not in the Trash); a Profile it already shows dropped is left in the Trash, never purged. **H2 (a moved Space lost its saved pages).** A snapshot pin's address is `chrome://crescent-snapshot-viewer/<id>`, the viewer reads `<id>.html` from the folder of the Profile it is open in, and the only file was in the old Profile's folder, which the delete removes. Every moved pin's snapshot file (and its index entry, when it has one) is now copied into the receiving Profile's folder and read back BEFORE anything is changed (`snapshot_carry.h`, run by `CarrySnapshots` on the store's sequence; the receiving Profile's limit and the disk floor apply as for a new snapshot); one that cannot be carried stops the move, a different file under the same id is never overwritten, a failed carry takes out what it made, and an id with no file in the old folder is nothing to carry (the address holds the live page). *Inventory of what a move carries, and of what it does not:* carried: the Space's record and its folders (compared whole), each pin's address, name, emoji, folder, snooze, added time and place, the split views, the Hub ids, and now the snapshot files. Found and not carried, with the reason: the old Profile keeps its copy of a snapshot file (its own list of snapshots, which a move does not empty); the saved shares of 3- and 4-page splits (`crescent.split_widths`, cosmetic, the split opens even); page icons and thumbnails (the page fetches them again); the Profile's link routes and Quick Window site memory (settings of the Profile that name Spaces of it, which point at nothing once the Space has left, as for a deleted one); screenshots of the Capture commands (files in the person's folder, not in a Profile). **H3 (a force-quit lost the moved pins on a healthy disk).** The receiving Profile's session writes on a 2.5 s timer; once the pins were in its tab strip the old Profile could lose the Space and the delete go on before that timer. The old build's known limit B1 is replaced by a step of the move (`MoveStep::kReceivingSessionWritten`): after the pins are in the receiving Profile's tab strip, its session is made to write NOW (a small Chromium change in patch 0004: `SessionServiceBase::SaveNowAndReply` / `CommandStorageManager::SaveAndReply`, which posts a barrier to the backend's sequence and answers with whether the backend reported a write error), and the old Profile loses the Space only after that answers yes (no session, saving off, or an error: the move is taken back). The crash walk now models the session as a fourth file with the timer, finds the lost pins in the old order and none in the new one. **H4 (an edited pin address was not compared).** `Replace Pinned URL with Current Page` in another window changes only the saved address. What the move compares before the old Profile loses the Space is now every field of a pin's record (`PinRecord`, bound member by member so that a field added later does not compile until it is taken into account: address, stored title, folder, name, emoji, flags, snooze, added time, place among the pages), the Space's record and each folder's record whole (their serialization), and the split views; the title of an open page is the page's own and is left out (an unread count must not take a move back), that of a pin that is closed or kept is compared. **M1 (a Space moved A, B, A).** Coming back to the Profile whose id the Space has, `NodeIds::Keep` did not let go the binding the other Profile held, so the Hub id still resolved in B and failed in A (a phone's snooze on a returned pin found no copy). `Keep` now lets the other holder go, and the journal carries the Hub id each node had when the move began (`ResolveMovedHubs`, read once from the ids), so the transfer is an assignment and a replay changes nothing, also for the return. **M2.** `FinishMove` and the last step (after the session write) ask `ReceivingProfileCanTakeIt` (window, preferences, deletion not confirmed) right before pages are added and right before the old Profile loses the Space; a confirmation that came during the asynchronous commits takes the move back. **M3 (the mutations tested what production does not call).** The purge's writes now run through `PurgeWrites()` (production loops over the steps) and the start reads `WhatAStartDoes(...).settle_list`; every new rule below is mutated on the function the browser calls. Smokes (built standalone while the disk was below the build floor): `profile_delete_smoke` 261 checks, `phone_sync_delete_smoke` 229, `phone_sync_collect_smoke` 176, `phone_sync_snooze_smoke` 86. **Mutations** (`mutations-third-astra.json`): 24 broken rules, each made on the function the browser calls and run against the smokes built standalone: 23 caught; the one that is not (the carry's read-back of a file it has just written) can differ only if the disk loses a write after it was made, an injected failure, and is written down.  **Known limits (written, not fixed):** the session write is checked for an error and not read back from the file (a disk that accepts the write and loses it is outside what the process sees); the old Profile keeps its snapshot files after a move (a duplicate in its list, nothing lost); a deletion Chromium had pending at the first start of this build is taken as deleted by this build (the absence scan is what is narrowed, not Chromium's list); the transfer without resolved Hub ids (a move whose ids file could not be read at its start) is the old, replay-sensitive one; the earlier limits of the second review stand (no last-Profile guard on Chromium's own policy removal; a retained-only pin with an address that cannot be a pin keeps its Space from being moved; absence detection needs the Profile's folder in `profiles.json`). **Live and the full checks: not run yet** (the disk is below the build floor; the chrome build, the live copy and the whole smoke group are filled in below when they have run).
**The fourth Astra review (2026-12-01, "blocks" again: H1, H2a to H2d, H3, H4, M2), on the clean branch.** Each claim was checked against the code first. **H1 (the owner's decision again: "Profiles deleted before this ships: leave them").** The absence scan still took a Profile whose last published record said live: publish on the old build, phone sync off, delete, upgrade, and the first start found the folder missing, listed it and forgot it (purge-eligible). The host now keeps, in `profiles.json` beside the folders, the ids it has SEEN PRESENT under this build (`present`; `KnownProfiles`, `NoteProfilesPresent`): at every start each Profile whose folder is a Profile of the browser's is added, and every Profile the host reads. `DeletedByAbsence` takes only those: a Profile that was already gone when this build first ran is an old deletion and is left alone, whatever its record says; a Profile seen present and gone later is found and scrubbed. A `profiles.json` of the earlier build has no `present`, so none is taken until it has been seen. The second route (Chromium's own list of pending deletions at the first start) stays a written limit. **H3 (the barrier of the session write).** In an encrypted session the append is queued in memory until the encryptor is ready, and the backend's barrier could answer with no error while nothing was on disk. `SaveAndReply` now answers `(clean, waiting_for_encryptor)` (patch 0004) and the move asks `SessionWriteHeld`: a write counts only when the backend was clean and nothing waits for the key; otherwise the move is taken back with nothing removed. The walk models a session write that does not hold, with the old reading of the answer losing the pins. **H4 (a retained pinned split).** `RetainedProfilePins` projected a pin the Profile keeps for a Space with no window without its emoji, added time and split membership, so both comparisons agreed and the destination got separate pins with default fields while the source forgot the originals. `RetainedPin` now holds every field the Profile stores of a pin (`emoji`, `added_ms`, `split`), `RetainedSplitLayout` gives the layout, the capture builds the pin and its splits whole, and `RetainedPinRecord` binds every member (a field added later does not compile until it is taken). **H2a (a failed move left carried files).** The snapshot files the copy will make (the ones in the old folder and not in the new one) are planned first and written in the journal (`snapshots`) before they are copied, the copy comes after the journal is on disk, and a move that does not finish takes them out again (the settlement, and the start's repair of an entry that was not finished; a move that was done keeps them). **H2b (a crash after the receiving session was written).** The rollback removed the receiving registry's copy and left the pins its session had, which come back in Home as duplicates. The same write that removes the Space now records its id as dead (`crescent.dead_spaces`, `DeadSpacesAfterRollback`), and a sweep at every start and after every rollback closes the tabs a Profile restores with a dead Space's id (never one the registry has again; a Space adopted again under that id clears it). **H2c.** The disk floor was checked against the free space at the start for every file: each file is now checked against what is left after the files this call has written. **H2d.** `PathExists` is false on EACCES, so a snapshot the process could not reach counted as absent and the old folder was deleted without a copy: `PresenceOf` tells "no such file" from any other error, and any other error stops the plan and the carry. **M2 (a policy-scheduled deletion).** Every Chromium deletion passes `ScheduleProfileDirectoryForDeletion` (patch 0008): the observer is told there (`OnProfileDeletionScheduled`), and a deletion Crescent's dialog did not begin takes the Profile's place among the deletions in progress until it is called off or certain; a Profile marked for deletion takes no Space either (`MayReceiveSpaces(..., marked)`). Smokes (standalone): `profile_delete_smoke` 300 checks, `phone_sync_delete_smoke` 236, `phone_sync_collect_smoke` 176, `phone_sync_snooze_smoke` 86. **Mutations** (`mutations-fourth-astra.json`): 17 broken rules, each on the function the browser calls (the policy, the carry, the retained pin's record), run against the smokes built standalone: 17 caught. The queue the encrypted append waits in (patch 0004) and the observer hook (patch 0008) are Chromium code with no smoke: they compile, and the rule they feed (`SessionWriteHeld`, `MayReceiveSpaces`) is mutated.  **Known limits added or kept:** the second route of H1; the dead-Space record is in the same Preferences write as the removal of the Space, so no crash separates them; after a crash the pins the receiving session holds are in Home only until the start's repair and the sweep (a minute of passes) have run; the sweep matches only an id made for that move; the session write is checked for an error and for a queued append, not read back; the old Profile keeps its snapshot files after a move. **Checked on the build of `0469952`:** the whole sync smoke group through ninja, 22 suites, 1,060,799 checks, none failing, and chrome built (run by the parent); **live** on its packaged `.dev` copy (rows 36 to 41 of `live-checks.md`): a snapshot pin carried with its file, byte for byte, and opened from the receiving Profile; the seen-present rule with phone sync off, three cases; a Space moved Personal, Work, Personal with no Hub id binding left; and the earlier rows again (a file pin, an unwritable destination, an unsaved list, a temporary Profile, a replayed move, a repair with a collision, a delete with a phone watching). One first run of the delete with a phone watching and its pairing prompt unanswered left its move in progress at 15 s (not explained, not repeated); the three that followed were as before. **Not run live:** the retained pin of a Today-only window, the encrypted session's queue, a crash after the receiving session was written, a failed carry's cleanup, two moves sharing a snapshot, a policy-scheduled deletion, and the apply round with no window.
**The fifth Astra review (of a92a44c, 2026-12-01), triaged by the parent: F1 and F2 fixed, (d) tightened, the rest written.** **F1 (a rollback unlinked another move's snapshot; the whole mechanism is gone since the seventh pass below).** Two Spaces moving to one Profile both showing the same snapshot journalled the file as absent; the first made it, the second found it identical, and any failure of the second unlinked everything it had PLANNED to create. The journal now names the files the move MADE (the copy's own report: the file was absent and this call wrote it), written after the copy and committed before the move goes on; a move that does not finish takes out those and no others, and only when nothing else uses them: another move that is carrying the same file into that Profile (`SnapshotClaims`), a tab of the Profile that shows it, a pin it keeps (checked right before the unlink, `SnapshotsToTakeOut`), or, at the start, another entry of the journal. **F2 (the dead-Space sweep was scheduled once).** The sweep now runs whenever a window of any Profile is created or gains tabs (`DeadSpaceWatcher`: a browser collection observer and the tab strips' own), at every start for every loaded Profile, and after a rollback; nothing is polled, and `TabsOfDeadSpaces` has no notion of time (a Space the registry has again is still not dead). **(d) tightened.** A commit's read-back compares the WHOLE journal entry (the Hub binding and the snapshot files as well as the ids: `LocalStateHasEntry`), and a file that is not a JSON object is unreadable (`IsJsonObjectText`), not "without the entry" (a cleared entry was accepted on a damaged Local State). **Written as known limits** (in the integration note too): the old Profile closes and forgets the Space's pins before its Preferences commit is confirmed (a process death in the milliseconds of that commit loses the pinned pages from both Profiles; reordering would show the old Space's tabs in Home meanwhile, so it is not done); a replacement Profile in a pre-upgrade deletion's folder marks the old id present, and Chromium's pending-deletion recovery selects every historical id of a folder; the injected failures (a failed write of the `present` set, Windows access-denied counted absent, a rollback that ignores an unlink or index failure and clears its entry, a move done and cleared whose shared snapshot a crashed move takes out at the start, an overlapping policy deletion while the dialog holds the Profile's place or while A's delete is in its send step). Smokes (standalone, working tree): `profile_delete_smoke` 311 checks, `phone_sync_delete_smoke` 236. **Mutations** (`mutations-fifth-astra.json`): 7 broken rules (a failed move taking out what another uses, the copy listing what it found as made, the sweep closing a Space the registry has again or Spaces that are not dead, the verification without the binding or the snapshot files, any text readable), each on the function the browser calls: 7 caught.  **Live for F1 and F2:** never run on that design: the sixth pass replaced it, and the seventh removed it (nothing of F1's snapshot bookkeeping exists any more; F2 and (d) stay).
**The sixth Astra review (of 25dff20, 2026-12-01): one rule instead of the "made" and "claims" bookkeeping.** Every high finding was in the same place: the journal tried to track which snapshot files "this move made", and each way of stopping (a rollback, the start's repair, a copy the watchdog had given up on, a failed adoption) got a slightly different answer. That bookkeeping is gone. **The rule:** a snapshot file in a Profile is garbage if and only if nothing in THAT Profile consumes it. A consumer is an entry of the Profile's snapshot index; a pin (open or kept, in any Space) or a pending imported pin whose address is the snapshot's viewer address; a tab, popup or window of the Profile showing it, of any kind (all its windows are looked at, not only the normal ones); another move, still in progress or not yet put right, whose journal plans the same file for the SAME Profile (`SnapshotsPlannedByOthers`: another entry's plan for another Profile is no consumer of this one's file); and a request for it that arrived after the unlink was posted (the viewer's read notes it: `ReadSnapshot`). **How it is applied:** before the first file is copied, the journal names every file the move MAY make (the plan: the file is in the old folder and not in the new one), committed and read back with the whole entry; the copy makes no index entry and takes nothing out on a failure (a file is the person's, with an entry in the list, only when the move is final: `FinalizeSnapshotIndex`, run before the Hub ids move and again at the start for a move that was done); and every way a move can stop (the settlement of a taken-back move, the start's repair of an entry not done, the report of a copy the watchdog had given up on, a failed adoption) calls the same function (`RemoveGarbageSnapshots`): the consumers are looked at on the UI thread right before the unlink is posted, and the unlink task looks at the index and at the viewer's requests again. So a borrower that was done keeps the file whatever the creator's rollback does (its pins, and its list entry, are consumers); two moves that both stop leave none and the file goes; a move killed half way leaves its plan in the journal and the restart removes what it had copied; the old Profile's deletion does not matter to any of this. **Also at every start:** a file with no index entry that no journal plans and no pin, tab or window shows is removed, once for each Profile in a run and not before the Profile has a window and has finished restoring (`SweepUnindexedSnapshotsIn`; pins are consumers and are not seen until they are there; an index that cannot be read takes nothing out); the Snapshots list no longer lists a file the index does not know (the viewer still opens it: the pins of a move that has not finished need it). **(8)** A move taken back closes only the tabs it added (those of the Space whose identity it carried) and forgets only the kept pins it added, so a pin the person made in the Space while the move waited stays (`TabsAddedByAMove`, `PinsToForgetOnTakeBack`). **(9)** The dead-Space list drops no id (each is one UUID). **(10)** The journal's snapshot list is typed: an element that is not an id, or a list that is not one, is an error (the entry is not found by the read-back and is not read at the start). Smokes (standalone): `profile_delete_smoke` 336 checks, `phone_sync_delete_smoke` 236. **Mutations** (`mutations-sixth-astra.json`): 15 broken rules, each on the function the browser calls (the rule's filter, the unlink without the index or the viewer's request or with an unreadable index, the addresses, the plans of other entries for any Profile or for itself, the plan, the entry at a move's end, the start's sweep on an unreadable index, the take-back by identity, the dead list's eviction, the typed list): 15 caught. The orphan sweep's gating (a window restored), the watcher and the finalizing step's order are in `space_menu.cc` and are checked by compiling and by the live rows.  **Known limits of this design (written, not fixed):** at the start no window is restored yet, so a pin is not seen as a consumer when the repair of an entry runs (the list entry that a finished move made, and the plans of other entries, are); a file two moves share, whose later move was done and could not write its list entry and found the file already there (so did not plan it), is taken out by the earlier move's repair at the start, and that move's pin then opens its page's own address; the start's sweep of files with no entry waits for the Profile's windows to be restored and is skipped for that run if it is still restoring when the sweep is asked; the Archive of closed pages is not looked at (a closed snapshot tab has its list entry); the source pins' loss between its session save and its Preferences commit and the injected failures stay as written above. **Superseded by the seventh pass below:** everything above about snapshot files (the one rule, the plan, the garbage removal, the finalizing, the start's sweep, the consumers, the viewer's note and the limits listed) is code that has been removed; (8), (9) and the typing of the journal stay. The live rows planned for this design were never run.
**The seventh Astra review (of f1d2fd6, 2026-12-01): the snapshot carry is removed, and a Space that holds a saved page (snapshot) is not moved.** Seven rounds of reviewing the carry (copying a Space's snapshot files into the receiving Profile's folder, and keeping the journal, the garbage rule and the sweeps right at every way a move can stop) each found more in the carry itself, among them a realistic loss (a snapshot tab in Today was not carried by "Move its Spaces", which looked only at pins) and a realistic crash (a null reply handed to `PostTaskAndReply` in the unindexed scan). The decision, the parent's and final: remove the carry and refuse instead. **Removed:** `snapshot_carry.h` and every use of it (the journal's plan and `MoveJournalEntry::snapshots`, `FinalizeSnapshotIndex`, the garbage removal and its consumer scans, the unindexed sweep at the start, the viewer-request note in `ReadSnapshot`, the list filtering); `snapshot_store.cc/.h` are as on `main`. A journal entry an earlier build wrote with a `snapshots` list is still read: the field is ignored (nothing acts on it) and the entry is settled by its ids and Hub ids. **The rule:** a Space that holds a saved page is not moved to another Profile (`MayMoveSpaces`). A Space holds one when a pin or a Today tab of it (in any window of the Profile), a pin the Profile keeps for it, or a pin an import recorded for it and has not made yet, has the viewer address `chrome://crescent-snapshot-viewer/<id>` (`SnapshotIdsShownBy`; each file counted once; `SnapshotsInSpace`, and `SnapshotsHeldBy` for the whole Profile). **The delete dialog:** its sentence counts "N saved pages (snapshots)"; "Move its Spaces" is not offered (`OffersToMoveSpaces`); a note says "N saved pages (snapshots) can’t be moved to another Profile yet. Delete them with this Profile, or cancel and remove them first."; the choice left is to delete them with the Profile, and the typed name is still required. The dialog reads the counts again when the person says yes and compares them with what it showed (`ProfileCounts` includes the snapshots), so a saved page taken meanwhile asks again. **The menu:** Set Profile and New Profile on a Space with saved pages say "N saved pages (snapshots) can’t be moved to another Profile yet: they are files kept on this computer in this Profile’s own folder. Remove them from the Space first."; `MoveSpaceToProfile` refuses at its capture as well, so any caller (the dialog's own move included) is refused the same way. **Outside the carry:** (a) a move that is taken back no longer closes what the person added to the Space while it waited: those tabs and kept pins go to the receiving Profile's first other Space (its Home), out of their folders (`SpaceToRehomeInto`, `RehomeRetainedPins`), before the Space is removed, and the dead-Space sweep then closes only the tabs session restore brings back with a dead id; the move's own pages are still taken back by identity (`TabsAddedByAMove`); (b) the paths of the unlink handshake are gone with the carry; (c) the journal's typed checks remain for the fields that are left (a `binding` that is not text is an error, not an empty one). Smokes (standalone, working tree): `profile_delete_smoke` 301 checks (the carry's tests are gone; new: the addresses, the rule, the dialog's offer, both notes, the sentence and the counts' equality, the Home to re-home into, an entry of an earlier build with snapshot fields, the typed binding), `phone_sync_delete_smoke` 236, `phone_sync_collect_smoke` 176, `phone_sync_snooze_smoke` 86, 0 failures. **Mutations** (`mutations-seventh-astra.json`): 17 broken rules, each on the function the browser calls (the refusal rule, the dialog's offer, both notes, the sentence's count, the counts' equality, the addresses named as snapshots, the re-home target, the typed binding, the entry's binding, the reading of an entry that names snapshot files, the take-back by identity for tabs and for kept pins, the sweep's rule on tabs of Spaces the registry has not or has again; two first attempts did not compile and were redone): 17 caught. The glue in `space_menu.cc` (the capture's count, the re-home at a rollback) and `profile_delete_view.cc` (the gate, the note) is checked by compiling and by the live rows (`research/sync/profile-delete-snooze-2026-12-01/live-checks.md`). **Known limits (written, not fixed; the eighth pass below changes the ones on the re-home and on what cannot be moved):** a Space that holds a saved page cannot be moved at all, until the saved pages are removed from it; the Profile-wide count in the delete dialog also counts a saved page shown by a Favorite or by a window that is in no Space (the dialog then refuses a move it could have made: the safe side); a pin that was added while a move waited and is re-homed at its rollback reaches the Profile's session under its new Space only on the session's own timer, and a process death in that window leaves it with the dead id in the session, which the sweep then closes at the next start (the same narrow window as the source pins' loss, below); the source pins' loss between its session save and its Preferences commit, a replacement Profile in a pre-upgrade deletion's folder, and the injected failures that remain (a failed write of the `present` set, Windows access-denied counted absent, an overlapping policy deletion while the dialog holds the Profile's place or while A's delete is in its send step) stay as written in the integration note.
**The eighth Astra review (of f748cdc, 2026-12-01): imported pages never opened, the final check before the delete, and what a rollback keeps.** The review confirmed that the carry, the sweep and the null-reply caller are gone and that the refusal covers pins, Today tabs, folder and split members, kept pins and pending pins; its three blocking items and three smaller ones were all about the code around it, and were right. **R1 (data loss): "Move its Spaces" lost the imported pages that were never opened.** An import's Today page, or a pin it recorded that the Space had not made yet, is in the Profile's list of imported pages and nowhere else; the move's capture copied open tabs and pending pins only (the pending-pin selector leaves Today pages out), and the move then retired every import record of the Space in the old Profile, so the receiving Profile never had the page and deleting the old Profile removed its catalog. A Space that still has one is now not moved, like a Space that holds a saved page (`MayMoveSpaces(snapshots, imported)`; `UnopenedImportedPages`: a page, not a bookmark, not removed, not made a pin, not a tab of the Profile, counted per Space and per Profile). The delete dialog's sentence counts "N imported pages (never opened)", "Move its Spaces" is not offered, and the note says "N imported pages that were never opened can’t be moved to another Profile yet. Delete them with this Profile, or cancel and open or remove them first." (both kinds are named together when a Profile holds both); the Space menu says "... Open them in the Space, or remove them, first."; `MoveSpaceToProfile` refuses at its capture as well; the counts are read again at Confirm (`ProfileCounts` has `imported`). **The emoji:** a pending pin's emoji was replaced with an empty string where it was copied for a move and in Export Space into Folder; both copy it now (for a move the copy is no longer reached, since a Space with a pending pin is not moved; it is kept whole). **R2: the final check before the delete.** It compared Space, folder and pin ids and discarded the saved-page count, so a snapshot viewer opened in a popup of the Profile, or in a Today tab of the replacement Home, during the up-to-15-second send after the person confirmed with none, let the delete go on and removed the file. `Content` now holds the saved pages (snapshot ids) and the imported pages never opened (node ids): one that was not there when the person confirmed (`ContentArrived`; by identity, so one replaced by another counts) calls the deletion off and the dialog is shown again, and after every Space moved a saved page or an imported page that is left is something that stayed (`LeftAfterEveryMove`). **R3 (a new Profile):** a Space moved into a Profile with an empty registry is its only Space; a rollback with a pin the person had added returned early from the re-home (no other Space) and then marked the id dead, and the sweep closed the pin. The rollback now makes Home first (before the adopted Space is removed), re-homes into it, and only then marks the id dead. **R4 (duplicates in Home):** the watchdog's rollback and the start's repair re-homed the move's own already-restored copies together with what the person added, duplicating pins the old Profile still has. A rollback in the process that knows what the move carried (the watchdog, a failure after the pages arrived) closes and forgets the move's own pages (their identities) and keeps only the rest (`TabsLeftByAMove`, `PinsLeftByAMove`, a partition with `TabsAddedByAMove`); the start's repair knows only the journal, so it keeps nothing: what the Profile's session restores under the dead id is closed by the sweep, as before the seventh pass. **R5:** the journal is read by the policy (`ParseMoveJournalEntry`): an `adopted` that is there and is not text is an unreadable entry (logged and left alone: it was taken for the old Space's id, and with an id collision the repair could have taken out the receiving Profile's own Space); a missing `adopted` is still an entry of an earlier build. **R6:** New Profile (the Space menu's and the New Space panel's) asks `NoteIfSpaceCannotMove` before it creates the Profile, so no Profile is made for a refused move. Smokes (standalone, working tree): `profile_delete_smoke` 339 checks (new: the rule with imported pages, the dialog's offer, the notes in every combination, the sentence, `UnopenedImportedPages` on a library with every kind of node, the final check's arrivals by identity, the partition of what a rollback closes and keeps, Home made first in a new Profile with the registry's own functions, the typed journal), `phone_sync_delete_smoke` 236, `phone_sync_collect_smoke` 176, `phone_sync_snooze_smoke` 86, 0 failures. **Mutations** (`mutations-eighth-astra.json`): 21 broken rules, each on the function the browser calls (the rule with imported pages, the dialog's offer, the counting of imported pages by every kind of node and by Space, the sentence, the notes, the counts' equality, the final check for a saved page and for an imported page that arrived, what is left after every move, the Home a new Profile re-homes into, the partition of what a rollback closes and keeps, the typed journal and an earlier build's entry): 21 caught. The glue in `space_menu.cc` (the capture's count, the re-home order, the settlement carrying the moved identities, the refusal before a Profile is made) and `profile_delete_view.cc` (the gate, the note, the content read) is checked by compiling and by the live rows. **Known limits (written, not fixed):** a Space never opened since an import (or with an import page still unopened) cannot be moved until its pages are opened or removed, and the dialog's Profile-wide count of both kinds is on the safe side (it counts a page shown by a Favorite or by a window that is in no Space); the bookmarks of an import are not counted, and a move retires its records of the Space as before (a bookmark a re-import added whose Hub write had not succeeded yet is then not written); a pin the person added to the Space while a move waited, when the process stops before the rollback, is closed at the next start (the start's repair keeps nothing); and the limits of the seventh pass that this paragraph does not change.
**The ninth Astra review (of bdc019f, 2026-12-01): the open pages in the final check, what a rollback re-homes, one reading of a journal entry, one rule before a Profile is made.** **S1 (realistic, blocked the merge):** with "Move" chosen, an ordinary https page opened in another window of the Profile during the final send (up to 15 s) was counted by the dialog's state but not by the final comparison, which read only Spaces, folders, pins, saved pages and imports: the Profile was deleted with the page in it. `Content` now holds the identities of every page open in the Profile's windows (any window, a Today page too; not a Favorite, which is the Profile's and counted apart; not a New Tab page that shows nothing): a page that was not open when the person confirmed calls the deletion off (`ContentArrived`, by identity, so a page closed and another opened counts; a page closed meanwhile does not), and after every Space moved an open page that is left is something that stayed (`LeftAfterEveryMove`). The note says "Something was added to the Profile after you confirmed (a Space, a folder, a pin, an open page, a saved page or an imported page), so nothing was deleted. Open the dialog again to see what it holds now." (the dialog is not opened again for the person, as before). **S2:** a rollback in the process asks the move's own pages to close; a page whose close waits for "Leave site?" and is answered Stay is still in the Space, and was re-homed with the person's own. The loop now re-homes only the tabs the move did not add, by identity (`TabsLeftByAMove`, the function the smoke tests), and the kept pins likewise (`RehomeKeptPin`, used by `RehomeRetainedPins`): a copy that stayed is left with the Space's id, which is dead, so the sweep closes it again (it asks again; the person can say Stay again, as before the seventh pass). **S3:** the verification of a journal write required an explicit `adopted`, the start's reading did not, so a failed clear of an entry of an earlier build was reported as cleared; `LocalStateHasEntry` now compares each written element as `ParseMoveJournalEntry` reads it, so they cannot disagree. **S4:** the check before New Profile creates a Profile asked only about saved pages and imports, and the move's capture then stopped for a pinned page (open, or kept by the Profile) whose address cannot be carried, leaving an empty Profile; `NoteIfSpaceCannotMove` now asks the capture itself (the same rule, whichever way it stops) and says "A pinned page of this Space has an address that can’t be moved to another Profile yet, so the Space stays where it is." Smokes (standalone, working tree): `profile_delete_smoke` 351 checks, `phone_sync_delete_smoke` 236, `phone_sync_collect_smoke` 176, `phone_sync_snooze_smoke` 86, 0 failures. **Mutations** (`mutations-ninth-astra.json`): 8 broken rules (the final check without the open pages, by identity and by count, after every move; the kept-pin re-home without the move's identities and without the Space; the verification stricter than the parser, and by the Space alone; the note), each on the function the browser calls: 8 caught. **Live on the build of bdc019f** (before these fixes; `live-checks.md`): the saved-page Home refused from the menu and deleted with the Profile, an imported page never opened refused from Set Profile and from New Profile (no Profile folder made) and deleted with the Profile, an earlier build's journal entry read and a non-text `adopted` left alone, an ordinary move and back, and the rows for an interrupted move, a pinned file moved and the delete going on, a receiving Profile that cannot be written, and a done move not cleared. **Known limits:** a moved copy that stayed open after "Stay" is closed again by the sweep and asks again; the dialog's final check is a note, not a dialog opened again; a New Tab page opened during the send is not an arrival (it shows nothing); the limits of the eighth pass.
**The tenth Astra review (of c397368, 2026-12-02): every window in the final check, the start of a move, the Space the move left, a copy that answered Stay, the New Profile check.** **T1:** the final check scanned the normal windows only, so a page opened in a popup or an app window of the Profile during the send was missed (the plan promised any window). `OpenPageIdentities` now takes the windows as facts of every kind (normal, popup, app, any other), Today pages and pins, not a Favorite and not a page that shows nothing, and the dialog's content holds them (`Content::tabs`); the pages of Spaces alone are kept apart (`Content::space_tabs`, normal windows) because a move leaves a popup's page where it is: after every move only a Space's page that is left is something that stayed (`LeftAfterEveryMove`), and a page in any window that was not confirmed is an arrival (`PagesArrivedBeforeMove`, also used after the moves, so a popup opened meanwhile calls the delete off while one that was open when the person confirmed does not). **T2:** a page opened after the person confirmed (a local PDF, say) in a Space that had not been moved yet was queued for closing by the capture and never copied (a page that is not a web page is not carried), so the move closed it and the final check saw nothing. `MoveSpaceToProfile` takes an optional `may_go_on`, asked at its start and at each time it reads the Space from the old Profile, before anything is closed; the delete flow gives it the confirmed set (`PagesArrivedBeforeMove`: an identity that is neither a confirmed page nor a confirmed pin stops the move, the pins being those the Profile keeps, which the move's window opens). The delete is not started, no more Spaces are moved (those already moved stay moved), and the note says so and that pages that are not web pages are not carried and close with their Space (`PageArrivedBeforeMoveNote`). A Profile with no window open when the person confirmed has no pages to compare (the window the flow opens for its pins may restore its session), so the start of a move is not checked then; the check after the moves is. **T3:** after the last move the Profile keeps one empty Space whose id was not known before; the check accepted any single empty Space, so one made meanwhile that replaced it was deleted unseen. The flow now records the one it was left with right after the last move and the final check accepts that id only (`LeftAfterEveryMove(now, left_space)`). **T4:** a copy of a move that is closed by a rollback or by the sweep may answer "Leave site?" with Stay and then stays under a dead Space id with no later sweep: every page closed that way carries `DeadTabClosing`, which asks for the sweep again 30 seconds after a Stay (not at once; the person is asked again, so Stay can be answered again, as before the seventh pass). **T5:** the check before New Profile creates a Profile also refuses when the Space is gone (`CaptureSpace` can say so as well as `stops`), with a note. Smokes (standalone, working tree): `profile_delete_smoke` 368 checks, `phone_sync_delete_smoke` 236, `phone_sync_collect_smoke` 176, `phone_sync_snooze_smoke` 86, 0 failures. **Mutations** (`mutations-tenth-astra.json`): 10 broken rules (the open pages of popups and app windows, Favorites, empty pages, the pages of Spaces, the pins at the start of a move, a page not confirmed, the note, any single Space accepted, a Space's page left, a popup's page left), each on the function the browser calls: 10 caught. The glue (the guard at both captures, the window facts read from real windows, the Space recorded after the last move, the observer that asks for the sweep again, the gone check) is checked by compiling and by the live rows. **Live on the build of c397368** (before these fixes; `live-checks.md` rows 50 to 56): the rows of the ninth round again, all as before. **Known limits:** a page opened in a window of the Profile while the dialog's flow works is compared by identity; incognito windows of the Profile are not scanned (they are another Profile object and hold no Space's pages); a Profile with no window open when the person confirmed is not checked at the start of a move; a copy that answers Stay is asked about again every 30 seconds until it is let go; the limits of the ninth pass.
**The eleventh Astra review (of b39ed6a, 2026-12-02): nothing blocks; three narrow findings written as limits, no code change.** Each needs a change in a second window during the seconds-long wait of a move (the receiving Profile loads, its session is written). **(1) A Space made during the wait of the last Space's move is deleted.** Sequence: the Profile has one Space S and the person confirms moving it. Before S is removed from the old Profile, an empty Space X is made in another window of the Profile. Removing S leaves X, so no replacement Home is made; after the last move the flow records the one Space the Profile has (X) as the one the move left (`left_space`), the final check accepts it, and the Profile is deleted with X. Lost: X, an empty Space the person made and may have named, in that window of seconds. A page or a pin put in X is something that arrived and calls the delete off. **(2) A tab moved to another Space during the wait is closed.** Sequence: the Space being moved holds a Today tab of a local PDF (a page that is not a web page, so it is not carried). While the destination is being written the person moves that tab into another live Space of the old Profile (Move to). Neither read of the Space lists it among the copied records (it is not carried), so the comparison before the old Profile loses the Space passes, and the move's list of tabs to close, made at the first read, closes the tab where it is now. Lost: that tab (the file on disk is untouched; the person can open it again). In the delete flow every Space is moved or deleted, so this only matters for a Space moved from its menu while the Profile stays. **(3) A picker delete with only an app window open does not compare the pages at the start of a move.** Sequence: the person confirms from the Profile picker while the Profile has only an app window (a PWA) open. The dialog counts normal windows, so it says the Profile has no window (the pins are "kept", the open tabs are not counted) and the flow's `pages_known` stays false for the whole move: the check at the start of a move is not made. A PDF opened in the normal window the move creates before the Space is read is closed with its Space (a page that is not a web page is not carried), and the scan after the moves does not see it, since it is closed. Not fixed: counting app windows would change what the dialog says about pins and tabs for every Profile with an app window; it is wrong in this one case. **Also written:** a tab that was loading when the person confirmed (a New Tab page or an empty address) and has an address by the time of the final check looks like a page that arrived, so the delete may be called off once and the dialog opened again (a retry, not a loss); and the 30-second prompt after a Stay on a moved copy repeats for as long as the copy keeps the Space's dead id and the person keeps answering Stay. **Live on the build of b39ed6a** (`live-checks.md` rows 57 to 66): the rows of the tenth round again, all as before, and a popup of the source Profile open during an ordinary Move and delete (the delete went on, no note, the popup's page not counted as left), and a window with a changing, audible page (the delete went on, no note, the page arrived in Work). **Not run live:** the send before the delete held for fifteen seconds, the guard at the start of a move with a page opened meanwhile, a copy answering Stay (none of the three can be made to happen from outside without a hook).

**Not verified:** anything with a real phone (the phone's behaviour at reconnect, its website data and the message it shows after a refused command, acceptance 5's second half); that "Crescent Safe Storage" still exists and another Profile's saved password still decrypts (the test copy uses the mock Keychain; the code paths were audited: nothing in `chromium/crescent` or the patches deletes a Keychain item; this needs the owner's Keychain); acceptance 1 (per-Profile settings are untouched by this work); the computer's snooze reaching the phone and a due pin, live (the model smoke covers them); the Hub's 30-day purge running for real (the purge call is made with the real Hub after each send and every hour and answers `TOO_SOON`; the purge itself ran in the core's tests and, by a phone's `node.purge`, live); a Profile deleted from the picker that was not loaded (the dialog loads it first); other Chromium paths that schedule a deletion (a failed sign-in, a policy) are not passed to the core and never purged; the core's sixth re-check fixes are on the branch and their host half is checked by smoke and by one live run (below).

Review fixes and the owner's answers (2026-12-01; changes the two notes below where they differ; reviewed at 6ee8d99, each fault reproduced there first on a test copy of it, except the unused block named below). Tab groups in the Archive: a page of a closed tab group is back once its saved group has opened, by whatever route (its own interface, the app menu, a restore): its record offers it no longer, in the panel or to Reopen Closed Tab, and that is saved. Closed pages name the saved tab they were (a local id in the closed-tab history, no sync protocol change), so a link followed meanwhile, or two tabs at one address, change nothing; records from earlier builds name none and are matched by address, the last closed first. The group's tabs take back the names and emoji they closed with. A page restored alone from a closed group or window stays restored after a restart (the file reader matched a group's pages by id alone; a partial restore also rewrites the record). A page of a closed group is spoken as part of a split view only if it was in one, and only a split view's rows are indented. Reopen Closed Tab brings pages closed out of a tab group into the split view they were in, to the Space they were of. A tab group close that a page stops ("Leave site?") now leaves the group open as the saved one, holding the pages that stayed; those that closed leave it and are listed, and restoring their record puts them back into the group. Delete Folder records the folder's pages in the Archive (split views as split views, also imported pins never opened), also when a phone's change removes the folder; Delete Space records a pinned split view as one where another window shows one of its pages alone. The "try tabs" bubble of a sidebar set to the right (or a right-to-left window) says "Try tabs on the right.", draws the film and its mark with the panel on the right, names the film so, and "Sure" keeps the side. Keys, exactly: Up and Down (with or without ⇧) and Return do nothing on a tab row, as the owner confirmed ("rows only"); with the sidebar focused (Focus Next Pane) Up and Down walk its other controls, past every tab row, which is what main did for them before the first change removed it for all controls; Left and Right still move focus one control at a time, onto tab rows too, selecting and opening nothing (Chromium's pane keys, unchanged), and Home and End go to the first and the last control. Smaller: `chrome.tabs.remove` on a page of a pinned split view is answered; a refused close no longer lets a later `window.close()` take one page of a pinned split view; two pins dragged together no longer carry a folder along; the Gemini and search toggles of the Mac menu bar say "menu bar", and two Chromium strings say "computer"; the unused block in the history's `CreateHistoricalTab` is gone (the same address is applied where the page is read: not a fault, and the Space deletion check passes with it gone).

Checked on the final sources (counts are lines or cases run, not planned): `sidebar_policy_smoke` 45 lines, `workspace_registry_smoke` 32, `archive_record_smoke` 13 (the new one: a page restored alone, in a group, window or split view, is not listed after a restart, also from a file an earlier build wrote), `archive_sequence_smoke` 111,901 cases, none failing (every order of three events 83,112; random orders 7,200; and the saved tab group, record after record, with the groups closed, opened by the person or by a restore, a page closed, a link followed, a close stopped by "Leave site?", a page removed from the group elsewhere, saves, restarts and crashes: 21,525 cases, three kinds of group); 42 of 42 broken rules caught, one at a time, each by its smoke (the new group, side, key and history rules and 22 of the earlier 23, the other having been replaced); the other policy smokes (pin state 12, sidebar header 2, sidebar shortcuts 5, keyboard 2, shortcut tooltips 6, theme 5, page bar 11, download choices 20 tests, Settings actions 23, command bar 4, link copy 3, residency 1, request policy 4, snapshot policy 1) and, as built (no phone sync source changed; not selectable by the build tool), the phone sync model and collector suites (112 and 151 checks); `npm test` 98 of 98; 471 Python tests in the 22 files CI runs besides the three that create signing keys; the provenance check (329 files); the 9 patches applied to the pinned base equal the checkout (300 files), the product string rule reproduces patch 0003. Live on a packaged ad hoc test copy of the final sources, synthetic Profiles, loopback fixtures, driven from inside the process with the screen locked: keyboard 130 of 130 (the earlier 125 and the sidebar's Down and Up walking its controls past every row), the 33 earlier keyboard-move checks 33 of 33, `tools/chromium-split-close-smoke.mjs` 55 of 55, finding 1 and 2 8 of 8, 3 and 4 7 of 7, the bubble with the sidebar on the right 7 of 7 (screenshots named at the end) and right to left 2 of 2, Delete Folder 7 of 7, the stopped group close 16 of 16 (reopen, restore from the Archive, restart, closed later, History menu), the smaller faults 10 of 10, and the earlier set again: bubble 9, 2, 2, 5, 2 and 16 of 17 (right to left now says "right", rerun 2 of 2), 6 of 7 (one check counts the wrong window; the private-window check beside it passes 2 of 2), drag 18 and 1, 4, Delete Space 7, 5, 3, 1, 1, 2, 9, 1, 4, 3. Screenshots: `build/qa/small-fixes-2026-11-30/screens/11-*` (the bubble on the right, a frame of its film, the window after "Sure") and `12-*` (the Delete Folder dialog, the folder's pages in the Archive).

Left as found. One page of a closed saved group restored on its own from the History menu or `chrome.sessions` can open a second copy of a page the group holds; fixing it must also keep the page's Back history and the `chrome.sessions.restore` result; not done (an earlier fix was reverted for losing both, see the note on All Snoozed at the top). A record made by an earlier build names no saved tab: it is matched by address, so a group reopened and a page closed again before this build first saw the group open can leave a page listed twice until the record ages out. Confirming "Delete group" and then answering "Leave site?" with stay still takes the page out of the group, as Chromium does.

Not verified: a real pointer, VoiceOver itself, a right-to-left system language (a switch forced the direction), saved tab groups changed by sync from another device (modelled in the sequence smoke only), a stopped group close with several windows, importing an export, any Windows or Linux build.

Tabs on the left, offered once (2026-12-01, the owner's request; `build/qa/tab-bubble-2026-11-30/spec.md`, design `bubble-v2.html` beside it): the first time more than half of the Today tabs in a top strip have room for less than most of a letter of their names, a bubble under the strip's last tabs says "Running out of room up here? Try tabs on the left.", with a nine-second film drawn by the browser (the crowded strip, the tabs in a left panel with full names, a pin, the sidebar hidden and brought back), the three lines of the design with the person's own keys for Pin and for Show / Hide Sidebar (none for an unbound command), "Dismiss" and "Sure". "Sure" turns on tabs on the left for the Profile; "Dismiss", "×" and Esc close it. It shows once for this browser on this computer (remembered in Local State as it shows), only in a normal window in front with tabs on top, never while a menu, dialog or other bubble is up, and takes no keyboard focus; the command for a waiting popup (⇧⌥⌘A) reaches it, and it follows the theme, Increase Contrast and Reduce Motion (one still frame, no line lit) (`crescent/tabs_left_tip*`).

Small fixes (2026-12-01, `build/qa/small-fixes-2026-11-30/spec.md`; each reproduced on 36960a1 first). Rows: Up and Down (with or without ⇧) move no selection and no focus on, off or through a tab row, and Return opens none (Space still presses a row; ⌘⌥ arrows, ⌘ and ⌘⇧ arrows and Tab are unchanged; with the sidebar focused, Left, Right, Home and End still move focus, onto rows too, without selecting or opening them, and Up and Down walk the controls that are no tab row, see the note above). Split views: Reopen Closed Tab brings the closed pages back into the split view that stayed open, in order and size, or as their own split view when it can't take them; a restore of one page of a split view no longer lets the others go unwritten; a closed folder's preview lists a pinned split view as one line and opens it on the page shown last; a page's own `window.close()` closes its whole pinned split view (unloaded, still pinned) rather than one page. A single page closed out of a split view rejoins it the same way. Dragging between pinned and Today shows the insertion line, and a folder just before a dragged pin keeps its place: it leaves the pin only once the row moves or the pointer asks for the row above it, so a drop onto it still files the pin. Restart and windows: the tab selected after a drag is selected after a restart; a pin restored unloaded takes its title and icon from history; another window's copy of a renamed pin says the new name at once; an export lists archived pages by the names the person gave; ⌃Tab goes by when each tab was last in front, and a tab never shown comes after every one that was. Archive: Delete Space records the Space's tabs (they move to the Space shown after, with its older archived pages); pages closed out of tab groups are listed and come back into their group; a page its closed saved group still holds comes back by opening the group (a whole closed group stays one row). Interface and text: the notice's "×" is in the panel's ink; "Choose Profile Icon…" fits; app text says "computer"; a shortcut tooltip leaves when a popup covers its button and its timer runs only while a tooltip shows; in an inactive window a split tab's close button takes the inactive colour (seen only with a theme whose inactive colours differ); pinned tabs are no longer laid out on every resize step without a pinned split view; a refused download's reason no longer says the person turned Safe Browsing off; the Library age-session test mode works again.

Checked: `sidebar_policy_smoke` (45 lines), `workspace_registry_smoke` (30), `archive_record_smoke` (12) and `archive_sequence_smoke` (90,346 cases), the new rules in them broken once each (23 of 23 caught); the other affected policy smokes (pin state, sidebar header and shortcuts, keyboard, shortcut tooltips, theme, page bar, download choices, Settings actions, command bar, link copy, residency, request and snapshot policy) and the phone sync model and collector suites (112 and 151 checks; no protocol change); `npm test` (98 of 98); 469 Python tests in the 22 files CI runs besides the three that create signing keys; the provenance check (329 files); the 9 patches applied to the pinned base equal the checkout (295 files). Live on a packaged ad hoc test copy of the final build with synthetic Profiles and loopback fixtures, driven from inside the process with the screen locked: 125 keyboard checks and the 33 earlier keyboard-move checks, `tools/chromium-split-close-smoke.mjs` (55 of 55), the bubble (threshold, focus left on the page, both buttons, "×", Esc, keyboard reach, once ever across restart, windows and Profiles, private, popup, menu and dialog up, quitting and closing its window, Reduce Motion by switch, Increase Contrast faked, light theme, narrow window, right-to-left switch, own and unbound keys) and the fixes above, each first reproduced on 36960a1.

Left as found. Tab focus stopping after a dialog (New Folder, and also Rename and Delete Space) was seen only in the locked test copy, for events posted to the application: the same key given to the window moves focus and no sheet or modal session remains, so it could not be shown that a real window does it; unchanged. The Archive panel already listed closed pages by their given names (the export did not). The zoom popup's Reset button already reads "Reset to default zoom level. Keyboard shortcut: Command 0". With tabs on top, a private window with only its Start page shows an empty strip whose menu button lies under the window buttons (also on 36960a1; not part of this change). Other upstream strings still say "Safe Browsing is off".

Not verified: a real pointer, VoiceOver itself (the announcement and names were read from the accessibility tree only), a right-to-left system language, window full screen, multiple displays, a real Chrome theme from the Web Store (a synthetic one was used), importing an export into a second Profile, any Windows or Linux build.

Split views closed out of a tab group, one more fault (2026-11-30, found by the last review): when the first pages of a split view came back while its other pages were still leaving, those got a record with the same split view id, and restoring it as well ended the browser (`tab_accessibility.cc` NOTREACHED). `BrowserLiveTabContext::ReconstructLargerSplit` now gives such pages a split view of their own when a window of the Profile already shows that id. Checked: a new `tools/chromium-split-close-smoke.mjs` case ends the build before the fix (twice) and passes after it (3 of 3, and in the full run).

Split views closed out of a tab group, final review (2026-11-30; changes the notes below where they differ): recording a split view's pages as they close (the note below) brought in a crash that neither 89783d2 nor main has. Each page's place was counted after the earlier ones had left, so the pages all got the same place in their tab group: with the group still open (every group is saved), bringing back a split view of two pages ended the browser (the tab strip refuses a split view's places out of order), three or four pages came back reversed, and pages restored one by one came back out of order. Seen on 0806a8a after Close Tab on a selection, after Clear Today while another page of the group stayed, and after Tab Search's ×, brought back with Reopen Closed Tab or `chrome.sessions.restore`. The pages of a record now share one place, the least counted, which moves along past pages that are back, and a split view being rebuilt takes its pages in the record's order wherever each landed, also past a split view made where they were. Two smaller faults, of a page that stayed without the history being told (reproduced against the history itself; no way to leave a page untold was found in the running browser): it joined its former partner's record after moving to another Space or tab group, which kept the Archive from offering the partner, and a page of an archived pinned split view was recorded at the pin's address whatever it showed by then. It now joins only a record from the same Space and tab group, and takes the pin's address only while it also shows the address it showed when that was asked; a page changed in none of the three is still recorded with its partners, at the pin's address if one was asked. `archive_sequence_smoke` had missed the crash because its window did not behave as the browser does. It now places restored tabs as the browser does (at the index asked, a grouped tab by its place in the group, saved groups kept and opened again, a window found for a group, the group deletion prompt closing the tab still grouped), has layouts with a split view among other tabs of a group, and has events for "Archive Tabs Below", for restoring a record's first page and for moving a leftover page to another Space. Run against 0806a8a, the finished sequence smoke fails 493 of 90446 cases (7 of its 17 named orders), `archive_record_smoke` stops at its first check of the new places, and 9 of the 11 new live cases fail. Checked: pass lines `sidebar_policy_smoke` 42 of 42, `workspace_registry_smoke` 29, `archive_record_smoke` 10, `shortcut_tooltip_policy_smoke` 6, `archive_sequence_smoke` 19 (90346 cases, none failing); each of the 12 new rules of the closed-tab history broken once and caught by `archive_record_smoke` (4 of them also by the sequence smoke's named orders), and the split rebuild's new order rule broken in a rebuilt browser and caught by its live case; `chromium-split-close-smoke.mjs` 42 of 42 in each of three full runs and against the packaged copy; 28 of 28 scripted checks on a packaged ad hoc `.dev` copy with synthetic Profiles and a loopback server, driven from inside with the screen locked (the sidebar's "Archive Tabs Below", then Reopen Closed Tab, the History menu, pages restored one by one, and Reopen Closed Tab after a restart), the 34 earlier ones, and the 33 earlier keyboard-move checks; `npm test` 98 of 98; 469 Python tests in the 22 files CI runs besides the three that create signing keys; the provenance check (323 files); the 9 patches applied to the pinned base equal the checkout (294 files). Not verified: a page left open without the history being told, in the running browser; a split view brought back into a tab group that has since moved to another window, or after the group was deleted (model only for the deleted one); private windows; VoiceOver, a real pointer or trackpad, an unlocked screen; Windows and Linux. Unchanged: pages closed out of a saved tab group are brought back by Reopen Closed Tab, the History menu and extensions, but the Archive panel does not list them (seen: after "Archive Tabs Below" it offered only the tab outside the group). Left as found, reported by the review and read in the code, not run: after a restart session restore marks closed windows by every page open in the Profile, not only those it opened (the comments now say so); a restored window closed before the history has been read can still be marked as back; a record of some pages of a split view keeps the whole view's layout.

Archive record and windows a quit leaves, second review (2026-11-30; changes the two notes below where they differ): two faults found by a review of 89783d2, each reproduced on it before it was fixed, and two smaller ones. (1) An archived split view could be missing from the Archive, and an open page could be listed as closed. A split view was recorded when its close was asked, and its pages then counted as closing until the browser quit (Chromium never calls its own "split view closed" callbacks). Seen on 89783d2: a pinned split view that was not loaded, closed from Tab Search and then with "Archive These Tabs", left nothing in the Archive; after a cancelled tab group deletion prompt, or after Clear Today while the split view's own close was asking, an open page was listed as closed and its later close was not. A split view is now recorded as its pages close, never before: the first page to close makes the record, each later one joins it in the split view's order (a record of two or more is the newest again), a page that does not close is in no record, and pins are never part of one. The browser also tells the history when a page stays after all (a cancelled quit or window close, a called-off split view close, a cancelled group prompt), so that its next close is recorded on its own; were one of these not said, the page would still be listed once when it closes, only together with its former partners (superseded above: it could then be hidden with a partner, or listed at an old pin address). (2) After a quit, Reopen Closed Tab could still open a second window: when every Today page of it had been closed since (an archived page then left the Archive), or when a pin of it had been removed without a record (seen with Delete Space). Session restore now marks, on the record itself, each closed window whose pages it has opened, and Reopen Closed Tab passes a marked window over from then on, whatever becomes of its pages; a window the person closed still comes back, and the older rule (its pages open again) still holds for unmarked ones. A blank New Tab page now counts for nothing in that rule, open or not. Passed-over windows stay in the History menu only while they are among its 10 newest entries. (3) The split close test could fail with "chrome is not defined": its helper evaluated in the test extension's worker before the extension APIs were there (40 of 40 immediate evaluations found none) and now waits for them (40 of 40). New: `archive_sequence_smoke` drives the closed-tab history with a model of one window through every order of up to three of 19 events and through random orders of 14, in 18 layouts, and checks after each event that every closed page is listed once at the address it had, that no open page is listed, and that nothing is restored twice or lost. Checked: pass lines `sidebar_policy_smoke` 42 of 42, `workspace_registry_smoke` 29, `archive_record_smoke` 8, `shortcut_tooltip_policy_smoke` 6, `archive_sequence_smoke` 11 (53890 cases, none failing; an earlier form of it, run against 89783d2's history service with that build's calls and looking only while nothing was asking, failed 7 of 8 named orders and 7119 of 22027 cases); 25 new rules each broken once and caught: 20 by `archive_record_smoke` or `workspace_registry_smoke` (two of them only after an assertion was added), and 5 in a rebuilt browser by their live checks; `chromium-split-close-smoke.mjs` 31 of 31 in each of three full runs, and 31 of 31 against the packaged copy (its 6 new cases fail on 89783d2); 34 of 34 scripted checks of the two faults on a packaged ad hoc `.dev` copy with synthetic Profiles and a loopback server, driven from inside with the screen locked (19 of 34 on 89783d2: the rest are the faults); the 33 earlier keyboard-move checks; `npm test` 98 of 98; 458 Python tests in the 22 files CI runs besides the two that create signing keys; the provenance check (323 files); the 9 patches applied to the pinned base equal the checkout (294 files). Not verified: a pin removed by phone sync (Delete Space stood for a removal without a record); in the running browser, a quit (rather than a window close) cancelled after a split page had agreed, and a crash with "Leave site?" up; a page whose report of closing is lost (record smoke only); closed windows a Profile already holds from an earlier build, which carry no mark and follow the older rule until a restart opens their pages; VoiceOver, a real pointer or trackpad, an unlocked screen; Windows and Linux. A page its window's own close takes is no longer in a split view record as well as in the window's (reported by the review; gone with recording on close, not reproduced on its own). Left as found: a window of pins alone, closed on purpose while another window held them, is passed over for good once a restart has opened those pins, also after they are removed; a partly open split view's missing pages come back one by one as loose tabs and leave a one-page record; a page closed out of a saved tab group (Tab Search on a split view in one) is recorded but the Archive does not list it; Delete Space says closed tabs stay findable in the Archive, yet closes them without a record (seen for a pin; by the code for Today tabs). Reported by the review, left and not checked here: the menu bar keeps its last "Archive ..." title with no window open; the Archive panel can draw about 1,000 rows. A review's report that page-source (view-source:) tabs make the close menus say "Archive" was not reproduced on 89783d2 (their tab menu and the menu bar say "Close", also after a restart); the several-tab item "Archive 2 Tabs" does count them, as it counts browser pages.

Split rows, review fixes and two requests (2026-11-30; changes the note below where they differ): four faults found by a review of the split-row change, each reproduced on bba11bf in `tools/chromium-split-close-smoke.mjs` before it was fixed. (1) After a quit, Reopen Closed Tab still opened a second copy of the restored window: with another Space's tab archived since, with a New Tab page closed since, and after Clear Today had left only pins. A closed window is now passed over once any of its Today pages is open again, or, for a window of pins (and New Tab pages at most), once all its pins are; it stays in the History menu (superseded above: it was still reopened once every Today page of it had been closed since, and it stays in the History menu only while among the 10 newest entries); a window the person closed with a Today page in it still comes back, also after a quit. By the same rule a window of pins alone that is closed on purpose while another window holds its pins is passed over. (2) A tab reopened into a saved tab group could cut a split view apart; it now goes past it. (3) A page that stayed ("Leave site?") while its split view of two to four pages was closing was never recorded again; it now leaves that record, its next close is recorded, and a second close asked while pages are still being asked adds no second record (the unload controller tells the closed-tab history, `TabCloseStopped`). (Superseded above: a page could still be left listed while open, or unrecorded, by other routes.) (4) After a crash an imported archive page came back before the crashed windows; a window with no time is now newer than any imported page. Also: the Archive export lists the pages the panel offers of a split view that is partly open; page rows under a split view's row no longer count toward the panel's 200; a stray comment is gone. Two requests: a tab on its own under the pointer is now highlighted as a split view is, in the sidebar (Today, pinned, a pin in a folder) and with tabs on top, pinned tabs too (before, a hovered Today or pinned tab had the same pixels as a resting one in all eight theme variants and both layouts); the tab in front and Favorites tiles are not. "Close Other Tabs" and "Close Tabs Below" ("... to the Right") now say "Archive ...", in the tab menu and in the menu bar's Tab menu, where something they would take goes to the Archive: a web page or a file in no tab group, or a whole group of them; otherwise, and in a private window, they say "Close ...". What they close that the Archive does not list: browser pages, and tabs taken out of a tab group, are in Recently Closed (Reopen Closed Tab brings them back, a grouped tab into its group); a blank New Tab page is not recorded. Keyboard selection and Return are unchanged. Checked: pass lines `sidebar_policy_smoke` 42 of 42, `workspace_registry_smoke` 29, `archive_record_smoke` 6, `shortcut_tooltip_policy_smoke` 6; 24 rules each broken once and caught by their smoke (two of them only after an assertion was added); `chromium-split-close-smoke.mjs` 25 of 25 headless (on bba11bf its 8 new reproduction cases failed and its other 17 passed); `npm test` 98 of 98; 458 Python tests in the 22 files CI runs besides the two that create signing keys; the provenance check (322 files); the 9 patches applied to the pinned base equal the checkout (294 files). Live on a packaged ad hoc `.dev` copy with synthetic Profiles and a loopback server, driven from inside with the screen locked: 19 of 19 checks of the four faults (the native "Leave site?" dialog; a killed test browser for the crash), 30 of 30 of the menu words and what the commands do, 80 of 80 hover pixel checks (eight theme variants, both layouts) and 20 of 20 with Increase Contrast faked in two themes, the Archive panel past 200 rows (fails on bba11bf, passes now), and the 33 earlier keyboard-move checks. Screenshots 6 and 7 in `build/qa/split-row-2026-11-30/screens/`. Not verified: the export in the running browser (its Save panel opens in the real Downloads folder; the rule is checked in the smoke); a real pointer, trackpad or touch; a screen reader; a right-to-left language; full screen; the computer's own Increase Contrast; a page with developer tools open; Windows and Linux. Left as found: a partly open split view's missing pages come back one by one as loose tabs and leave a one-page record (seen in a test copy after a crash while "Leave site?" was up; superseded above in one respect: the page that was asked is no longer in a split view record); a collapsed folder's preview lists a pinned split view's pages singly and a press opens that page; a closed item the Archive does not hold is reopened without asking whether it is open already, as Chromium does. Reported by the review, not reproduced, unchanged: duplicates from a partly open saved tab group record; a restored tab with no history shifting later tabs (the saved session drops such tabs when read); a snoozed page staying snoozed when a folder's split view row is pressed (pins in a split view cannot be snoozed, and showing a pin wakes it). `SplitRecordedAsOne(pages, pages)` only checks the number of pages, which is all that call needs.

Split rows act as one unit (2026-11-30; changes the handle note below where they differ): a split view of two to four pages is one item in the sidebar (Today, pinned, and pinned in a folder) and on the top-tabs handle. The pointer highlights all of it; a press, Return or Space on any of its pages, or between them, shows it on the page it showed last, also after a restart, and on the split view already shown leaves the page in front. The mark on the page in front is gone: a page's part is highlighted only while the pointer or the keyboard is on its close button. The sidebar draws a Today row as one shape with a line between names, as it did a pinned one. The tab menu says "Archive Item" for a Today split view ("Close Item" without an Archive) and "Archive Tab" for a single Today tab that the Archive can list; a middle click on any page of a Today split view archives it whole. In a window with an Archive, Reopen Closed Tab (⇧⌘T and the File menu) brings back the newest item archived from the Space shown into that Space: a split view as a split view with its pages, order and divider sizes, imported archive pages by their time, closed windows and whatever the Archive does not hold in time order as before; another Space's items stay in the Archive; private windows are unchanged. The Archive also lists a split view's pages one by one. Rows of pins another window has open show the page's name alone ("In another window" is gone). Found and fixed while checking, each seen on 5df67a5: after a quit, Reopen Closed Tab opened a second copy of the restored window (a closed window whose pages are all open again, a Today tab among them, is now passed over; only partly fixed, see the notes above); a tab reopened at a place that had become the inside of a split view cut it apart; Clear Today recorded split views of three and four pages as loose tabs; restoring one page of a split view before its record was written dropped the other pages from the saved record (seen in `archive_record_smoke`); and in the default theme a hovered row looked like a resting one (split views now take an ink overlay; single rows are unchanged). Also fixed: after a restart a split view could come up on a page other than the one shown last (pages are now compared in ticks, the session saves the page shown last as the newest of its split view, and a window whose first tab is a page of a split view restores its selected tab first); in a folder, a press between two pages, in the indent, or above or below the row's button did nothing, and neither did Return on a page. The three older faults from the #195 review are fixed, each reproduced on 5df67a5 first: (a) a keyboard step into a hidden tab group of another Space, in both strips; (b) a tab group's keyboard move cutting a Today split view, shown or another Space's, in both directions; (c) a Today tab dropped into the Favorites landing between a pinned split view's pages (a drag of a tab already pinned did not cut one). Checked: pass lines `sidebar_policy_smoke` 42 of 42, `workspace_registry_smoke` 29, `archive_record_smoke` 5, `shortcut_tooltip_policy_smoke` 6; 32 rules each broken once and caught by their smoke; `chromium-split-close-smoke.mjs` 15 of 15; 394 of 394 scripted checks on a packaged `.dev` test copy with synthetic Profiles and a loopback server, in both layouts, driven from inside with the screen locked (presses, Return and Space, hover and close-button highlights in the default theme, a light one and with Increase Contrast faked, menus, middle click, close rules, Reopen Closed Tab across Spaces and restarts, restarts with a split view shown or hidden, rows of another window's pins, folder rows, the collapsed sidebar, the three older faults); `npm test` 98 of 98; 458 Python tests in the 22 files CI runs besides the two that create signing keys; the provenance check; the 9 patches applied to the pinned base equal the checkout (292 files). Not verified: what a screen reader says; a real pointer, trackpad or touch; a right-to-left language; full screen; the computer's own Increase Contrast; Windows and Linux; Reopen Closed Tab from the History menu or the command bar, or with no window open; a middle click in a private window; the Archive panel with tabs on top; which page a hidden split view comes up on in a window brought back by Reopen Closed Tab. In the test copy, once the New Folder dialog had been used, Tab stopped moving the keyboard focus until a restart, on 5df67a5 too; not looked into.

Tabs on top, review fixes (2026-11-30; updates the note below): four faults found by reading the code, each reproduced on 0ad7311 and fixed. (1) A keyboard move of a split view (Command with an arrow, new in the note below), or of a single tab (Control with Shift and Page Down, Chromium's own, there before), ended the browser when a tab of another Space sat hidden between it and an expanded tab group (`components/tabs/impl/tab_collection.cc`, a CHECK). It now joins the group beside the group's nearest tab in this Space. (2) A single tab moved one place by keyboard into a split view cut it apart, pinned ones and another Space's too; it now goes past the whole split view, in the strip and in the sidebar. (3) A split view that is all its tab group holds could not be moved with Command and an arrow; it now leaves the group first, as a lone tab does. A screen reader is now told of a group joined or left, and nothing at the end of a section. (4) Pinned split views went back to full names once the Today tabs filled the strip; they keep their pictures (`SplitPinnedPartWidthFor`: only a budget not yet told is full width). Checked: `sidebar_policy_smoke` 42 of 42 pass lines; 33 of 33 scripted checks on a packaged `.dev` test copy with synthetic Profiles and a loopback server, driven from inside with the screen locked (both crashes in either direction, split views beside single tabs, groups open and collapsed and another Space, the sidebar, and the strip's widths from 2 to 72 Today tabs). Not verified: what a screen reader says, a right-to-left language. Left as found: "In another window · " is dropped when only a later page of a handle is open elsewhere; right to left, the front page's mark leaves the handle button's room on the wrong side; in an inactive window the handle's button keeps the active window's colour; the pinned tabs are laid out on every resize step even without a pinned split view.

Tabs on top, one handle per split (2026-11-30): in the horizontal tab strip a split view of two to four pages is one handle naming every page (its picture or the person's emoji, its title or custom name). Each page's tab stays its own view, with its own accessible name, keyboard focus and hover card; together they draw as one shape, with a line between names and a mark on the page in front. A press, tap, Return or Space on a name shows that page (the sidebar keeps Chromium's way, which goes back to the page last shown). Dragging any name moves the whole split view. The close rules are the sidebar row's: a pinned split view has no page close buttons, one "−" "Close This Item" while open (drawn while shown, else on hover or focus) and one "×" "Archive These Tabs" once unloaded, in room kept at the handle's end; a Today split view that is shown has "Archive This Tab" on each page where it fits, one that is not shown a single "×" "Archive These Tabs" on hover or focus, and a middle click on any of its names archives it whole; a private window says "Close This Tab" and "Close These Tabs"; the bubbles are the existing ones, with the Close Tab key where it applies. Narrow handles (`crescent/split_handle.h`): a part likes 176 DIP and gets no narrower than 76 in the split view shown and 40 elsewhere; the sound or camera mark and the picture come first, then the front page's close button, then names, and another page's close button only beside a name; pinned parts are 128, then an even share of the room the strip gives the pinned tabs (yielding before the Today tabs would scroll), and show pictures only below 88; a Today handle that is not shown keeps no button room below 76 per part (middle click and the tab menu remain); "In another window · " is written once per handle. Every page keeps its own named tab at every width. Also fixed, all there before: a split view of three or four pages divided its handle as two would, leaving a gap; Command with an arrow on a split page moved that page alone, out of its split view, and could cut another apart, pinned ones too (the whole split view now moves, in the strip and in the sidebar; panes are rearranged from the page bar's split menu); dragging any tab into a new window with tabs on top ended development builds (the strip's end buttons were not listed among its children while being added). Checked: `sidebar_policy_smoke` 42 of 42 pass lines (new `SPLIT_HANDLE_PASS`; breaking any one of 25 rules fails it); after those runs all 28 smoke targets and `chrome` rebuilt from the staged branch sources; 29 of 29 policy and import smoke runs (186 pass lines; the sync suites were not run, their code is unchanged); `tools/chromium-split-close-smoke.mjs` 15 of 15; `npm test` 98 of 98; the 22 Python test files CI runs apart from the two that make signing keys (458 tests); the provenance check (322 files); the nine patches applied to the pinned revision's own files reproduce the checkout (290 files). Live, in an ad hoc signed `.dev` copy of the final code on scratch Profiles with the screen locked, driven from inside, in six scripted passes: 39 of 39 checks (Today split views of two to four pages and pinned ones of two, presses on names, the page close button and the pinned "−", Command-W, middle clicks, the tab menu's Close, Return, Space and the keyboard moves, multi-selection, dragging a handle, a new group, four window widths, a restart, the camera mark, a second window, tab search, a private window, the Lumen and Prism themes, Increase Contrast as faked in process and the right-to-left flag); 15 of 15 (no layout runs at rest or under the pointer at three widths, by a CDP trace; a split view dragged into a group, the group collapsed and expanded, and the split view dragged out; new windows by dragging a split view and a single tab; "Leave site?" kept and left on a pinned split view); 6 of 6 (the handle's own "×" pressed on Today and pinned split views, a private window's two close buttons pressed, the "−" pressed once); 6 of 6 (the "×" of a split view not shown absent at rest, drawn with the pointer or the keyboard on a part and gone once either moves to another place in the browser's own rows); 25 of 25 (pinned split views of three and four pages, open and unloaded, through the "−", the "×", Command-W, a middle click and the tab menu's Close; four pinned pages at 760; a Today split view whose pages are unloaded); and 3 of 3 (a middle click on a part of a shown Today split view archives that page only; the tab menu's Close takes a whole Today split view, shown or not, by the shared close command). The strip in the other three themes was looked at on an earlier build of this change. Screenshots in `build/qa/top-rows-2026-11-28/screens-tabhandle/`. Not verified: VoiceOver itself (names were read from the accessibility tree), a real pointer or trackpad and an unlocked screen, full screen, the system's Increase Contrast setting, a sound mark (the copy was muted), touch, a right-to-left language, Windows and Linux. Seen and left as they were: pinned pages restored unloaded can show their address, and a globe, for title and picture; tab search lists a split view as "Split View"; a second window's copy of a pinned split view open elsewhere can show "−", by the sidebar row's rule. In the locked-screen harness, after a name or emoji dialog, Return and Space reached no focused control (the page bar's included) until a restart; not checked with a real window.

Download warnings, review fixes (2026-11-29; corrects the note below where they differ): four faults found by reading the code, reproduced on 6caa9a9 except where marked "by the code". (1) An expired warning's row said "Choose in All Downloads", but beside a docked sidebar All Downloads opened the Library, which draws that row without a choice. Such a row now opens `chrome://downloads`, which still offers it, and while one waits All Downloads opens that page too. (2) Chromium's popup stayed shut, and its five-minute clock started, where no window showed the warning: with the Library on Media; by the code also on Spaces or Archive, in a private window (whose popup also lists the regular Profile's downloads), in a minimized window, for a blocked file with the sidebar hidden and with the tab strip out of sight in full screen. The popup now stays shut only while every warning it would list is the window's own and its button, the open list, the Library's Downloads page or, for a waiting one, the hidden sidebar's corner shows it; otherwise it opens as in Chromium and the list records nothing as seen, and Back from its warning page follows the same rule. A download with no warning still opens no popup in these layouts. (3) A picture-in-picture window anywhere over the browser disabled every row of the Library. There, only the choices of an entry it lies over are held back (words and buttons count as one; the rows stay), and each press is checked as it arrives; the hover list, a window of its own, is held back whole as before. (4) "Open Warning…" ended the browser (`CHECK(model)`) for a download past the popup's newest thirty, and by the code for a web app's. It now opens the page in that window, else in the app's window, else `chrome://downloads`, and an open popup takes its full list before turning to a warning page and shows none for a download still missing. Smaller: a change of danger that reads the same makes the entry again (its buttons did nothing); the Page Controls button's name says what its dot shows. Upstream edits: the occlusion tracker answers for a rectangle, and the guard on the popup's warning page. Which choices a danger offers, their confirmations, waits and policy limits are unchanged. Checked: `download_choices_smoke` 20 of 20 tests (it now asks Chromium's popup cache what it lists, and covers organization Review states, the press check and the wait after buttons appear, move or are uncovered); twelve other policy smoke binaries with 141 of 141 pass lines; 15 rules each broken in turn and caught (one test tightened after it missed); `npm test` 98 of 98; the 22 Python test files CI runs apart from the two that make signing keys (458 tests); the provenance check; and the patch stack applied to the pinned revision's own files and equal to the checkout. Live, on an ad hoc test copy with synthetic Profiles and a loopback server, driven inside the app on a locked screen: Keep (an early press ignored) and Delete from history from the list; an expired warning's row from the hover list and the Library, All Downloads from the list and the button's menu, then Keep on the Downloads page; the popup opening with the Library on Media, Spaces and Archive, staying on its own list after Back, and opening in a private window for a regular download (once that window has a download manager of its own; before that Chromium tells it nothing); no popup with the footer button, the Library's Downloads page, a hidden sidebar, tabs on top or for a private window's own safe download; a picture-in-picture window over the page, over a Library warning (a covered link did nothing, an uncovered one opened its page), over another row and over the hover list; the Page Controls name after blocking multiple downloads; and, on a temporary build that sent a file-type warning to Chromium's dialog, the dialog and its Back button, a download past the newest thirty, and the popup's guard with the routing skipped. Not checked: VoiceOver itself, full screen (macOS completes none while locked), a minimized window, a web app's download live (installing one writes into the person's Applications folder), a private window's own held download, an expired or blocked warning in other layouts, the guard on a popup already open, real password, deep-scan or enterprise verdicts, and other platforms.

Download warnings answered in the recent downloads list (2026-11-29, the owner's decisions; replaces the note below where they differ, including that Chromium's popup is unchanged): in a normal window every download warning and choice is on that download's row, in the list at the footer button, the hidden sidebar's corner or the tabs-on-top button and in the Library's Downloads page, and Chromium's download popup no longer opens, on completion either. Words, icons, buttons and their order are read from Chromium's popup model (`DownloadBubbleRowViewInfo`, `DownloadBubbleSecurityViewInfo`), and a press runs through the popup's own controller and `DownloadCommands`, with its protections: a click or key press too soon after a button appears is ignored; a temporary warning leaves the list after five minutes and is cancelled after an hour; only the last day's downloads are offered, and none where Chromium's popup would not show (headless, or download UI turned off by an extension). Such a row says "Choose in All Downloads". Stricter than the popup: a button answers only the warning it was made for, and a held file is never opened, revealed or set to open from a row or its menu. Password and encrypted-file scan prompts open Chromium's own warning dialog from the row ("Open Warning…"), whose Back button returns to the list. App and popup windows have no list and keep Chromium's popup. While a download waits for a choice, the button and corner carry a warning mark and say so to screen readers, and the button, the Downloads command (⇧⌘J), the Down arrow or the button's context menu opens the list; pressed again, the button opens what it opened before. The multiple-downloads permission moved from the page bar into Page Controls. Fixed: list actions did nothing in a private window; clicking a held row set it to open once kept; with the sidebar hidden the list closed when the last download ended; the footer counter created the download manager as a window opened (Chromium already makes a normal Profile's when it loads, so only private windows now open differently; setting one up took about 0.1 ms); count changes laid out windows that cannot show the corner again; right-to-left flight, corner clicks and badges; the tabs-on-top flight's conversion between windows; the list scrolling to its newest row on every update; an open warning cut off; no name for a download blocked before it was given a place. Rules in `download_choices.h` and `download_indicator_policy.h`. Checked: `download_choices_smoke` 10 of 10 (3000 of 3000 danger, insecure and scan states and 28 of 28 verdict states compared with Chromium's popup, 20 of 20 written warnings); ten other policy smoke binaries with 124 of 124 pass lines (`sidebar_policy_smoke` 41, `page_bar_policy_smoke` 11); 20 rules each broken in turn and caught by their tests; `npm test` 98 of 98; the 22 Python test files CI runs apart from the two that make signing keys (458 tests); the provenance check; and the patch stack applied to the pinned revision's own files and equal to the checkout. Live, on an ad-hoc test copy with synthetic Profiles and a loopback server, driven inside the app on a locked screen: unverified file types, insecure connections (one followed by a file-type warning), an extension from outside the store, a policy block, the five-minute expiry, keeping and deleting, the early-press guard; sidebar left, right, collapsed and hidden, tabs on top, the Library, a private window, forced right-to-left, a light theme and faked Increase Contrast; ⇧⌘J, Tab, Space and Esc; the multiple-downloads prompt, Block, Page Controls and Always allow; a popup window keeping Chromium's popup; and Chromium's warning dialog and its Back button, on a temporary build that sent a file-type warning there. Expiry, the extension, the right sidebar and Increase Contrast were checked on earlier builds of this change. Not checked: VoiceOver itself, window and video full screen, an unlocked or Retina screen, the system's Reduce Motion and Increase Contrast settings, a right-to-left language, malicious, deep-scan and enterprise verdicts and the password prompt live (compared in the smoke only, or not reachable offline), a picture-in-picture window over the list, and the one-hour cancel.

Download indicator (2026-11-29, PR 4 of the page bar series): when a download starts, a card with the file type's system icon flies from the middle of the page into the sidebar footer button (the tab strip's Downloads button with tabs on top), or into the window's bottom corner on the sidebar's side when no button is on screen (a hidden sidebar, the Library). It replaces Chromium's animation toward the hidden toolbar, plays in the window Chromium picks, and not at all with reduced motion, in a full-screen video or in an unseen window; downloads starting within 150 ms of the last card only count. The button carries the number of downloads transferring in the window's Profile and says it to VoiceOver; paused, held (Keep or Discard) and not yet placed (Save panel) downloads are not counted. With the sidebar hidden that count shows in the corner while downloads run, with the same hover list, a click opening the Downloads page; resting on it does not reveal the sidebar. A private window's footer button, which did nothing, is now a Downloads button. The hover list shows an image's picture or the system's file type icon, the name shortened in the middle, the age or Chromium's progress text with a bar, and a warning icon for a held file; it lists the five newest plus every unfinished download, newest nearest the button, and is as tall as its rows. "All Downloads" opens the Downloads page where no Library is on screen (it did nothing there). Chromium's own popup under the page bar, where a held file is kept or discarded, is unchanged: it still opens when no other download is running, at most once in 15 seconds. Rules in `download_indicator_policy.h`. Checked: ten smoke binaries with all 85 expected pass lines (`sidebar_policy_smoke` 40 of 40, with `DOWNLOAD_INDICATOR_PASS`; breaking any one of 23 rules fails it), `npm test` 98 of 98, the 22 Python test files CI runs apart from the two that make signing keys (458 tests), the provenance check, and the patch stack applied to the pinned revision's own files and equal to the checkout. Live, on an ad-hoc test copy with synthetic Profiles and a loopback server, driven inside the app on a locked screen: sidebar left, right, collapsed, hidden (either side, and shown over the page), tabs on top, a private window, two windows, two Profiles and two Spaces; counts through starting, finishing, failing, cancelling and pausing; Keep and Discard with the sidebar shown and hidden; quitting and closing a private window during a download; reduced motion (forced by switch); a light theme; Increase Contrast (faked in the test process); no relayout while the corner count shows. Not checked: an unlocked or Retina screen, VoiceOver itself, the system's own Reduce Motion and Increase Contrast settings, window and video full screen, a minimized window, right-to-left, opening or revealing a file from the list, extension installs, insecure-connection warnings, themes other than Prism and Lumen live, and any effect on start-up time.

Recently closed split views and the sessions extension API (2026-11-29): an extension with the "sessions" permission calling `chrome.sessions.getRecentlyClosed()` ended the whole browser when the list held a closed split view (`NOTREACHED` in `sessions_api.cc`; reproduced headless on 1ae62e1; the pinned Chromium revision has the same code). Each page of such an entry is now listed as a closed tab, in the split view's order and with its closing time, as a closed tab group's tabs are listed; `restore()` with a page's id brings that page back alone, and without an id still brings back the whole split view. A second fault in the same history: once saved, a page restored alone from a closed split view was listed in it again after a restart, so restoring the split view would open it a second time; it now stays restored. Chromium does the same for a tab restored alone from a closed window (reproduced) and, by the same code, from a closed group; that is unchanged. By reading the code, the app menu's recently closed list, the macOS History menu, Reopen Closed Tab and its label, Tab Search and the Archive already handle a split view entry, the address bar's recently closed matches skip it, and `getDevices` does not read this list; Android's recently closed bridge, not built yet, does not handle one, and Tab Search names only the first two pages of a larger one. Checked: `tools/chromium-split-close-smoke.mjs` 15 of 15, with split views of two, three and four pages (the larger ones made in the test Profile's saved session), and 8 of 15 on a build of 1ae62e1 (the restart case also fails with the first fix alone); the macOS History menu restoring a page and the whole of a split view of two to four pages, driven inside a headless test copy. Not checked live: the app menu's recent tabs, Tab Search and the Windows and Linux menus.

Split view closes under a quit, a cancelled close and a late answer (2026-11-29; a second review of the note below, which this updates): three faults, each reproduced on the previous build. (1) Quitting while a split view's pages ran their unload handlers let each report close its page alone, because the unload controller asked the split view's close only while the window was not closing: after the restart one pin of two was left, a cancelled quit left neither, and a Today split view being archived lost one page alone. A report is now held in every state, and a window that is closing still moves on past that page. (2) After a quit or window close was cancelled while a split page was being asked, Close Tab, "−", "×" and Close did nothing until a reload or restart: an answer that arrives while the window closes now calls the split view's close off, and so does any other close of the asked page. (3) An answer from a document the page no longer shows arrived after the new one committed and closed the new page alone: that answer stays owed and closes nothing, and the page is not asked again for two seconds while it may still come. Smaller faults fixed with them: a page swapped into the split view while it is asked is asked too (before, an archive closed its partner alone); a window that is closing when a close finishes no longer drops it, so a cancelled quit leaves the split view closed; a page closing itself while a three- or four-page split view is archived no longer cancels the archive of the rest (pages that had agreed are asked again); a pinned split view offers no "×" while another window shows one of its pages, also one kept loaded; and a pane's × is left alone while its split view is closing. `crescent_sync.h` and the sync protocol are unchanged. Checked: `tools/chromium-split-close-smoke.mjs` (new, headless: the quit, cancel and late-answer cases through the built browser), 6 of 6, and 0 of 6 against the previous build; `sidebar_policy_smoke` (39 of 39; its late-answer assertion fails on the previous ledger), `pin_state_smoke` (12 of 12), `archive_record_smoke` (4 of 4), `shortcut_tooltip_policy_smoke`, `page_bar_policy_smoke`, `npm test` (98 of 98), 22 of the 24 CI Python test files (457 tests; the two that create signing keys left out), the provenance check and the patch stack from the clean pinned base; live on a packaged ad hoc test copy with synthetic Profiles and local fixtures, driven from inside the process with the screen locked: menu Quit during and right after ⌘W, and ⌘Q held with Warn Before Quitting on and off, each with slow handlers on both pages and a restart (5 of 5 keep both pins; the previous build lost one in 3), a quit during a Today split view's archive (the previous build lost a page), a quit and a window close cancelled at "Leave site?" followed by ⌘W, "−" and Close Tab (4 of 4; the previous build did nothing in all 4), ⌘W twice, a double click on "−" and on a Today row's "×" (one Archive entry), a page swapped in, a page closing itself and a second window showing a kept page (the previous build failed these three). Not verified: Relaunch and the Dock's Quit (the same quit path as the menu's), a real pointer or physical held key, VoiceOver, another close of the asked page answered "stay" in a browser (ledger smoke only; extensions' `tabs.remove` asks nothing), the wait before asking a page again and a page joining while unload handlers run (the first has a ledger smoke, the second nothing), the pane × fix (the previous build's button was back by the next read, so the fault was not seen), and any Windows or Linux build. Still open: a page told to close whose split view close was then called off ignores its own `window.close()` for up to a minute (its close cannot be told from the page's late report); Add to Split View and dragging a row onto a split view during its close make the split view anew, which calls the close off and closes nothing; and, found while testing and present before this change, `chrome.sessions.getRecentlyClosed()` ends the browser when recently closed holds a split view (`sessions_api.cc`, a NOTREACHED for that entry type).

Split view closes made safe, and the owner's answers on pinned splits (2026-11-29; review findings on the note below, which this updates): a second close of a split view while its pages were being asked or running unload handlers (a second ⌘W, a held key, a second press of "−" or a Today row's "×") called the first off, and a page already told to close then closed on its own. On the previous build, two quick ⌘W on a pinned split view with slow handlers removed both pins, still gone after a restart. A split view now has one close under way: further requests for it, and a close of one of its pages (⌘W, a pane's ×, a row's button, a menu), do nothing until it is done; only a close that can no longer finish gives way. Every answer to "Leave site?" and every report that a page closed (there are two for a page whose handlers overrun Chromium's half second) is held, whatever became of the close, and five seconds without a report finishes the close anyway (`crescent/split_close_ledger.h`). A double-click on "−" used to unload the split view and then archive it with the "×" that took its place: a split view's row and page close buttons now act on one press only, and the "×" waits until the pointer has left it when it came under a resting pointer ("−" turning into it, a row moving up); assistive technology and keys are not held back. A pinned split view with a page that stays loaded (Keep Loaded, or no saved address) offers "×" once every other page is unloaded; that page is archived with the rest (a data: page is not kept by the Archive). A Today split view that is a whole tab group closes as that group, so its Archive entry is listed and restores in the group; one that is part of a group leaves it first. The pin address recorded for an Archive entry is cleared afterwards. The owner's answers: a pinned split view that was open comes back unloaded after a restart or Reopen Closed Window, like a single pin, and loads when clicked (the one in front loads); ⌘D on a pin or a pinned split view moves it to Today, names and emoji kept, with each saved address waiting with its page, so pinning it again on the same site is that pin again (phone sync still moves unpinned pins to the phone's Trash and brings them back); "Archive These Tabs" removes the whole pinned split view from the sidebar and restoring it from the Archive brings it into Today; the row menu's item that separates a whole split view reads "Separate All Tabs" (the three- and four-page item and the two-page submenu). `crescent_sync.h` and the sync protocol are unchanged. Checked: `sidebar_policy_smoke` (39 of 39, the close sequence among them), `pin_state_smoke` (12 of 12), the new `archive_record_smoke` (4 of 4: a record of three and of four pages written and read back, one page restored from it, and a record from before larger split views), each new rule failing against a broken one (15 of 15); the other 22 Chromium policy and import smokes, the 19 sync suites built with Chromium (579,553 checks), the synthetic import runners, `npm test` (98 of 98), 22 of the 24 CI Python tests (the two that create signing keys left out), the provenance check and the patch stack from the clean pinned base; live on a packaged ad hoc test copy with synthetic Profiles, loopback fixtures and the loopback test phone, driven from inside the process with the screen locked: pinned and Today split views with slow handlers closed twice in quick succession, a repeated ⌘W, a close while the second page was asked, "Leave site?" answered both ways, pages killed while closing, ⌘W on a Today page during its archive; double presses and the waiting "×" on pinned and Today rows (presses on single tabs' close buttons as before); a kept page and a data: page; a whole and a part tab group; repeated restarts and a reopened window; ⌘D on a pin and a pinned split view; the Archive and restore; the menu items; and the test phone's tree (unchanged through restarts, the unpinned and archived pins in its Trash, back after pinning again). Not verified: a real pointer, a held physical key, VoiceOver, the five-second deadline in a browser (Chromium reports every close itself within half a second), an Archive close that fails to finish, the folder row menu, tabs on top, the collapsed sidebar, an upgrade from an earlier build's data, and any Windows or Linux build. Still open: a pin restored unloaded can show its address instead of its page title after a later restart (single pins did before; split view pages now do too; custom names and emoji are kept); a page that closes itself (`window.close()`) still removes one page of a pinned split view, as do extensions and a phone; Clear Today records the pages of a three- or four-page split view singly; the export does not carry custom names.

Pinned split views close as one item; names in Today split rows and the Archive (2026-11-29, the owner's decision; replaces the single-pane close in the note below): a pinned split view's row has one button. While open it is "−" ("Close This Item", with the Close Tab key when the item is in front): it, ⌘W, Close Tab, a middle click on the row and the row menu's Close unload every page, and the split view stays pinned with each saved address, name and emoji and opens again as the same split view. While unloaded it is "×" ("Archive These Tabs"): the split view leaves the pins into the Archive as one entry at its saved addresses (the phone's pins go to its Trash, as for any archived pin), restores as a split view in Today, and pinning it again brings the same pins back. A split view open only in another window has no button. No single page of a pinned split view can be closed (no pane close buttons, Close This Split Pane disabled, no per-view close items; the row menu's Separate Split View and a page bar's Separate Tab from Split stay). In Today the split view the window shows keeps a × on each page ("Archive This Tab", that page alone; the others stay split); one that is not shown has a single × on its row ("Archive These Tabs", as does a middle click), recorded as one split view. A private window says "Close This Tab" and "Close These Tabs" and keeps no record. A page that asks to be left ("Leave site?") keeps the whole split view on Cancel. Pages kept loaded stay loaded. The Archive holds split views of up to four pages (`components/sessions`, `kMaxSplitTabs`; older records read as two) and shows and searches pages by their own names, and Today split rows show them (`crescent/split_row.h`, `split_close.{h,cc}`, `archive_policy.h`). Moving a Space to another Profile keeps its split views. Review fixes: imported Today pages opened by an earlier build no longer show the import's title as their name; a name given in Today survives pinning again beside a reopened window's older copy; renaming an unopened imported Today page names the page that opens. Two problems found in live testing are fixed: unloading a page replaces its contents and the saved session then recorded it outside its split view, so after a later restart an unloaded pinned split view could come back as separate pins; and resting the pointer on a pin restored closed (restart or Reopen Closed Tab) loaded it for the preview, single pins included (`PreviewMayLoadPage`). The sync protocol and `crescent_sync.h` are unchanged. Checked: `pin_state_smoke` (12 of 12), `sidebar_policy_smoke` (38 of 38), `theme_smoke`, `page_bar_policy_smoke`, `shortcut_tooltip_policy_smoke`, `workspace_registry_smoke` and the other Chromium policy and import smokes, new rules failing against broken ones; the 19 sync suites built with Chromium (579,553 checks), the synthetic import runners, `npm test` (98 of 98), 22 of the 24 CI Python tests (the two that create signing keys left out), the provenance check and the patch stack from the clean pinned base; live on a packaged ad hoc test copy with synthetic Profiles, loopback fixtures and the loopback test phone, driven from inside the process with the screen locked: the close routes on pinned split views of two and three pages (a folder's too), several selected rows, Keep Loaded, Leave site? answered both ways, a private window, a second window, closing and reopening windows, repeated restarts, Move to Space and a Space moved to a new Profile, review fixes two and three, and the phone's tree (unchanged by unloading and a restart, the two pins trashed by Archive These Tabs, the same two items back after restoring and pinning). Not verified: a real pointer, VoiceOver, tabs on top and the collapsed sidebar (neither shows the row button), tab groups, snoozed pins, an upgrade from an earlier build's data (the first review fix has a smoke test only), and any Windows or Linux build. Still open: pinned split views that were open come back loaded after a restart, while single pins come back unloaded; another window's row for a pin renamed or opened elsewhere keeps its old text until that row is next redrawn (it holds the new name), and "In another window · " leaves a split row little room; extensions and a phone can still remove one page of a pinned split view; Clear Today records the pages of a three- or four-page split view singly; the export does not carry custom names.

Today tab names and pinned split closes (2026-11-29): a Today tab takes Rename Tab… and Choose Emoji… from its menu, and its row shows them. A page keeps its name and emoji between the pinned rows and Today by pin, unpin, drag, join and separate, also on another site, and through restart, closing and reopening windows, Unload Tab, Reopen Closed Tab and restoring from the Archive. A page of a split view in Today shows its own title and icon, and no split view page is offered a rename; neither erases anything (its name and emoji now show: see above). The saved address still returns only after a join into Today, when the tab is pinned again on the same site; an ordinary unpin forgets it, as before. Private windows write nothing. The sync protocol and `crescent_sync.h` are unchanged: Today tabs are not published, and a page pinned again goes out under the name it has now (`crescent/pin_state.h`). Review fixes: closing one page of a pinned split view (⌘W, the pane's close button, Close This Split Pane, a middle click, the split view menu) removed that pin; it now leaves the split view and unloads as a single pin does, and the other pages stay (`PageCloseFor`, `LeaveSplitToClose`; replaced by the note above). `JoinRow`'s comment says what a failed join leaves and the split view's size is checked; the join indicator's names are read for the row under the pointer alone; a folder's own header height decides the top band a dragged row reorders from; the kept record's round trip and a split view row's move index have tests. Checked: `pin_state_smoke`, `sidebar_policy_smoke` and the other affected smokes, the new cases failing against the old or a broken rule; the 19 sync suites built with Chromium and the two synthetic import runners; the Node and CI Python tests (the two that create signing keys left out); the provenance check and the patch stack from the clean pinned base; live on a packaged ad hoc test copy with a synthetic Profile, loopback fixtures and the loopback test phone, driven from inside the process with the screen locked (the driver reports its window as key and main, which a locked screen never does): the persistence and section moves above, a second window, a private window (its name in no Profile file), each close route on pinned splits of two and three pages including a folder's, Leave site? answered both ways, restarts, and the phone's tree with nothing trashed. Not verified: a real pointer, VoiceOver, a Space moved to another Profile, an imported page opened from the imported pages list, tabs on top, tab groups, and any Windows or Linux build. Unchanged and still open at the time (the first, second and fourth are addressed above): Close on a whole pinned split view (its row menu, or several selected tabs) removes its pins; the Archive lists a closed tab by its page title; another window's copy of a renamed pin keeps the old row text until that row is next redrawn, although it holds the new name; and (from reading the code) an imported Today page opened by an earlier build would show the title the import carried as its name until it is renamed blank.

Drag rows into splits (2026-11-28): dropping a single page's row onto the middle half of another row joins them in a split view, for pins and Today tabs in any mix; the top and bottom quarters still reorder. The page that joins takes the target row's section and folder. A split view of four shows "Split is full" and takes nothing, and a dragged split view never merges into another row (a pinned one moves by top and bottom halves). Dropping onto a pin no longer makes a folder; dropping onto a folder header still moves into it. Pinned split view rows can now be dragged into folders and, inside folders, reordered or taken out to the loose pins. Over a folder, a pinned row being moved keeps its place, so a folder saved before a pin does not slide away from the pointer; the top of the folder's header still moves the row above it, and dragging that pin itself still takes the folder along, as before (`crescent/sidebar_row_drop.h`, `crescent/row_join.cc`). A pin's saved address, name and emoji stay with its page through joining and separating a split view; a pin that joins a row in Today keeps its saved address with its tab (`crescent.kept_pin.v1`) and takes it back when that tab is pinned again on the same site (its name and emoji now stay with the page anywhere: see the 2026-11-29 note above). The sync protocol is unchanged: each page of a pinned split view is a pin on the phone; a pin joined into Today leaves the synced pins (the Hub moves it to its Trash, as for any pin dragged to Today) and comes back as the same item when pinned again; a phone's rename of a split view's page now applies. Dropping across the pinned/Today line outside a row's middle lands at the end of the pins or the top of Today, as before. Checked: `sidebar_policy_smoke` and `pin_state_smoke` with new cases (the new drop rules failing against broken ones), the sync, command and Hub host suites built with Chromium (19 suites), the Node and CI Python tests (the two that create signing keys left out), the provenance check and the patch stack from the clean pinned base; live (including restarts, closing every window, new window copies, Reopen Closed Tab and restoring from the Library's Archive) on a packaged ad hoc test copy with synthetic Profiles, loopback fixtures and the loopback test phone, driven from inside the process with the screen locked (drag events posted by the test driver, which also reports the pointer position and held button). Not verified: a real pointer, VoiceOver, drags between windows, tab groups, several selected tabs, snoozed pins, page Snapshots of split view pages, a right-to-left system language, window full screen and any Windows or Linux build.

Shortcut tooltips (2026-11-28): resting the pointer on an icon button that has a shortcut shows a dark bubble with the function's name and keycaps (macOS symbols; Windows and Linux words, formatting only, covered by unit tests) for the key that runs it now, replacing the system tooltip; a remap shows at once, an unbound command shows only its name, and a screen reader hears the key in the button's description (`crescent/shortcut_tooltip*.{h,cc}`, `ui/views/crescent_native_tooltip.h`). Covered: the page bars (the pane's Close only names a key on the pane in use; Split View adds a split, and shows that key, only on a page that is not split), Page Controls' capture, link and zoom tiles, the sidebar's Hide Sidebar and Expand Tabs, Tab Search, the active tab's close button (instead of its hover card), New Tab and Clear Today with tabs on top, Space icons (Go to Space, for the window's Profile), the Library and Downloads hover lists (name and keys in their title), Peek, the Quick Window, the theme editor's Undo, the find bar and Chromium's zoom popup. The hard-coded "(⌘S)"-style tooltips are gone, including upstream's "Expand Tabs (⇧⌘L)", which stayed stale after a remap, and the Settings and welcome sentences that name keys follow the current binding. Buttons without a shortcut keep the system tooltip; buttons inside native menus (the app menu's zoom row) are unchanged. Checked: `shortcut_tooltip_policy_smoke`, `settings_actions_smoke`, the other affected smokes, each new check failing against a broken rule, the provenance check and the patch stack from the clean pinned base; live on a packaged ad hoc test copy with synthetic Profiles and loopback fixtures, driven from inside the process with the screen locked. Not verified: VoiceOver itself (descriptions were read from the accessibility tree), a real pointer, a right-to-left system language, window full screen, app (PWA) windows and any Windows or Linux build. Keys the person sets in macOS System Settings (App Shortcuts) are not read, as in Crescent's own Settings.

Page bars (2026-11-28): every page and split pane of a normal window has a bar above it, in every layout (sidebar left, right, hidden or collapsed, and tabs on top); Quick Window, popups, apps and DevTools windows have none, and element or video full screen hides them. A bar has Back, Forward and Reload for its page, the domain (opens the command bar) with a clean-link button or the security warning, Copy Quote while text is selected, the active page's password, zoom and blocked-content icons, Page Controls (share, capture, zoom, extensions, site settings, page information, Chromium's menu) and Split View with its menu; in a split each pane also closes from its bar. A narrow pane gives up buttons, which stay in Page Controls, before its domain. The Chromium toolbar stays hidden as the model (`crescent/page_bar*.{h,cc,mm}`): extension popups and `chrome.action.openPopup()`, password and content-setting bubbles, permission prompts, Page Info, the download bubble (with Keep or Discard for a warned file), find and tab dialogs point at the bars. Private windows say "Private" in the first bar. With the sidebar hidden the window buttons are hidden and return at the window's corner, the first bar has the sidebar toggle, and the edge reveal also works from the margin outside the page. Empty bar space and the margin above the bars drag the window; the page-top drag strip, its setting and "Show full URL" are gone. Tabs on top end with the downloads button, Spaces, Clear Today and the menu. macOS's "move focus to the toolbar" key puts the keyboard on the active bar's address (Return opens the command bar, Esc goes back to the page). Also fixed: closing one pane of a three- or four-pane split closed the whole split (bar ×, Close This Split Pane, Cmd+W). Checked: `page_bar_policy_smoke`, `theme_smoke` (bar contrast in every theme and Space look), `sidebar_policy_smoke`, `settings_actions_smoke`, `sidebar_header_smoke`, the other policy smokes, the provenance check and the patch stack from the clean pinned base; live on a packaged ad hoc test copy with a synthetic Profile and loopback fixtures, driven from inside the process with the screen locked, with the window reporting itself key. Not verified: window full screen and the way out of element full screen (macOS completes neither while locked), moving the window by dragging (only which points drag, and the double-click, were checked), VoiceOver itself (accessibility names were read from the tree), arrow keys between bar buttons with macOS keyboard navigation on, a right-to-left system language, translate, Peek over a bar, the share picker, Quick Window, an app window, and Windows or Linux.

Page bar review fixes (2026-11-28): once a split shrank, the hidden pane's bar flipped on every pass and the whole window was laid out again on every frame; hidden panes now show no bar. Only the Start Page and the blank panes Crescent opens ask for an address, so a blank window a page opens and writes on reads "about:blank". Every bar shows its own page's camera, microphone and sharing state. Page dialogs overlap their pane's bar as upstream dialogs overlap the toolbar. In right-to-left windows the bar's buttons take their clicks. Narrow bars keep the security warning and "Private" clear of other parts and of the window buttons, the leading pane taking room from the others when it must; with the sidebar on the right and four panes at the minimum width, a leading bar that is both insecure and recording shows the warning only (the sidebar row still shows the recording). "www." stays where it is part of the registered domain, blob pages name their web origin, a split's first bar is level with the window buttons, a pinned split offers no new split, a stored value of the removed drag setting is cleared, and Chromium's menu opened by keyboard starts on its first item. Checked: `page_bar_policy_smoke`, `sidebar_policy_smoke`, `workspace_registry_smoke` and the other affected smokes; live on a packaged ad hoc test copy with synthetic Profiles, loopback fixtures and Chromium's fake camera and microphone, with the screen locked. Right-to-left was checked only with Chromium's forced direction switch; screen and window sharing (only this tab's sharing) and real camera hardware were not checked.

Review fixes checked together (2026-11-28): the fixes from three static reviews, release tooling (B2–B8, B10 in part, B11), phone sync and Crescent Cloud sign-out (S1–S9) and the browser (W1–W6, W8–W11, W13), on one branch, plus the `base/values.h` include `phone_sync_collect_smoke` needed to compile in Chromium. On one build of the branch: the whole Python suite, `npm test`, the native core and sync CTest suites, every Chromium smoke including the 19 sync suites (579,008 checks), the import runners, the provenance check and the patch stack from the clean pinned base. Live, on a packaged ad hoc test copy with synthetic Profiles, loopback servers and `crescent_fake_phone`: the QA trace holds no credentials and a phone pairs from the owner-only secrets file (S2); an unreadable or truncated `published.json` or `ids.json` pauses sync with a message, sends nothing, keeps a phone's edits and recovers once restored (S3); a desktop rename made 0.55 s after a phone's is sent, and every kind of phone change is followed by a publish of 0 ops (S5); a closed Profile gets a phone's changes when it opens, in the same session and after a restart (S6); sign-out holds across a restart online, offline, with a read-only session folder or file and when the browser quits before the server answers, against a local fake accounts server (S7; a session that can be neither revoked nor removed only in `cloud_account_smoke`); a vault made by a build of main opens with its phone and tree and has `core.state` and `core.pending` sealed, after which main refuses it without writing (S8); imported pins reach the Hub with actor `import` (S9); and the live scripts and repros of W1–W6, W8 (three and four pages), W9 and W13. The screen was locked throughout, so native controls were pressed from inside the test copy through its own accessibility tree.

After an independent review of that branch (2026-11-28): the Recovery Kit's key can no longer be removed while the desktop is stopped at a journal entry it cannot read, since its replacement needs the whole journal; and the pins an import made are published last, in commands of their own, so a large import is not cut into a command per folder (`sync_desktop` and `sync_publisher` have the checks, which fail without the changes; the 19 Chromium sync suites pass, 579,553 checks). A click in a Favorite's hover preview now opens the page in the Favorite's own tab and brings it to the front (the owner's description of Arc; `crescent/site_preview.cc`). Checked live on a packaged test copy against a loopback fixture: a same-site link, a cross-site link, a link to a new tab and an in-page `pushState` link open in the Favorite's tab, also for a Favorite not loaded since a restart; ⌘-click opens a new tab and leaves the Favorite; a replaced address, a form post, a GET form and a navigation the page makes by itself stay in the preview; a link in a cross-origin frame (to a new tab or to the whole page) arrives as cross-site, and the page is requested once, with Back returning to what the tab showed; a form sent to a new tab, a sandboxed frame's new tab (unless it may escape the sandbox) and a window opened empty or loaded again later open nothing; "Open Link in Incognito Window" opens a private window. Left as they were: a damaged phone-sync record keeps sync paused with no reset in the app (S3), the Enhanced Safe Browsing choice with a person's own API key (W7), copy commands and enterprise clipboard rules (W12), and release CI's build-number check when the only signing key of the last release is later retired (B5).

Saving a shortcut no longer conflicts with a macOS Services key (2026-11-28, found by the interface QA run): saving a custom shortcut such as Shift+Cmd+Y, even unchanged, was sometimes refused as conflicting with an existing command. The conflict check walked every native menu, including the Services submenu, which AppKit fills with other apps' entries only some of the time (Stickies registers Shift+Cmd+Y there). The walk now skips that submenu, as Chromium's own menu key search does; browser commands and the other menu items stay protected. A key that a macOS service also uses can therefore be assigned: in browser windows the Crescent command runs first; in the Settings window macOS may still run the service (not tested). `sidebar_shortcut_smoke` checks the same function and fails with the old walk; reproduced on the previous build and checked live over three relaunches.

Clear Today keeps its window when a page asks before closing (2026-11-27, found by the interface QA run): with no pins, Clear Today over a page with a `beforeunload` prompt closed the whole window on Leave. The prompt puts the closing page in front, so the cleanup of left-behind empty states (`CloseLeftFillers`, browser_view.cc, #126) took the New Tab that Clear Today had just opened to keep the window; two prompts answered Leave did the same, and Archive Tab on a Space's only page lost its New Tab while the prompt was up (the final close opened another). A tab the person asked to close and has not chosen to keep (`WebContents::GetClosedByUserGesture`) no longer counts as another tab of its Space (`SpaceHasOtherTab`, patch 0006), and Cancel refreshes the Spaces (`UnloadController::BeforeUnloadFired`, patch 0004) so the New Tab still closes then. Check: `node tools/chromium-clear-today-smoke.mjs <browser>` (headless, macOS, 11 cases: prompt with Leave and Cancel, two prompts, no prompt, a pin, a second Space's only page, the blank-tab cleanup): 5 fail on the previous build and all pass now; built without the refresh, 3 of the Cancel cases fail (the New Tab stays). Cancel refreshes the same way when the window had begun closing by then (found by review, from code). Still open, older than this change (review, from code): a close without the person's gesture does not set that mark, so when phone sync removes a window's only pin (or its folder) and the page asks before closing, Leave can still close the window.

A reopened window keeps its pins unloaded (2026-11-27): reopening a closed window loaded every one of its pins (reproduced with two, through the sessions extension API). It now restores like a restart: a single pin that isn't selected, and a tab closed to its saved page, are not handed to the loader (`browser_live_tab_context.cc`), and since the first tab put into the new window is shown and so loaded, the unpinned tabs go in first, or the selected pin in a window of pins only; pins are added at their own index (`tab_restore_service_helper.cc`; patch 0004). Checked headlessly: two pins with an ordinary tab, the first pin or the second selected; three pins only; a split of ordinary tabs; a pinned split; no pins. Order, pins, selection and splits come back as closed, and only the selected tab and the pages that load anyway are fetched. Splits and groups list their tabs in the window's order whatever order the tabs went in: a review found that a window of pins with a pinned split, closed with its second page selected, otherwise crashed the browser on reopening (reproduced, then fixed; four such layouts checked). Pinned split views still load, as after a restart; the runtime and Profile smokes pass.

New split view stays off pins (2026-11-27): the New Tab button's right-click "New Split View with Current Tab" (shown with tabs at the top) was enabled on a pinned tab and made the new tab-picker pane a pin too; the menu bar's item was already disabled. That item and the tab right-click's are now disabled while the active tab is pinned (the latter also stops an ordinary tab being paired with an active pin, which pinned it), the optional toolbar split button is greyed out on a pinned page, and `chrome::NewSplitTab` refuses a pinned tab (patches 0004 and 0006). Checked in the QA build with tabs at the top: each greyed out with a pin active, normal splits (neither pane pinned) from an ordinary tab, the runtime and Profile smokes pass. "Open Link in Split View" was already disabled on a pinned page. Still pairing pages with an active pin, unchanged (found by review, from code): Cmd+Option-click on a link, dragging a link or tab to the page edge, and a bookmark's "Open in split view". Chromium's `NewSplitTabWithActiveTabPinned` browser test (not run by Crescent) expects the old behaviour.

A restart no longer loads the first pin (2026-11-27, found by `tools/chromium-unloaded-restore-smoke.mjs`): session restore put a window's tabs in from the first, and the first tab in an empty window is shown, which loads it, before the selected tab arrives. So a window whose first tab is a pin fetched and loaded that pin at every restart, although pins come back unloaded. When the first tab should come back unloaded and the window has no tab yet, restore now puts the selected tab in first; every tab still lands in its own place, the window is shown once the tabs ahead of the selected one are in (as before), and a split's panes are sorted before it is rebuilt (patch 0004, `session_restore.cc`). A window that already has a tab keeps the usual order: restoring after a crash puts the tabs in over the New Tab page, where reordering would scramble them (a review caught this) and the first pin was never shown. Restored pins still carry no "Unloaded" marker (since 2026-11-15, unchanged). The smoke had also expected `discarded`, which a pin that was never loaded is not; it now checks that nothing is fetched until the pin is opened. Checked with the smoke on a two-pin profile made in the QA build, a windowed restart, headless restarts with a split whose second pane was selected, a selected second pin, a tab group and a pinned split (same order, selection, splits and groups), a windowed crash restore through "Restore pages?" (same order, pins unloaded, nothing fetched for them), and the pin startup, runtime and Profile smokes.

Release builds on GitHub-hosted runners (2026-11-26, the owner's decision: no local Mac has the disk for an official build): one dispatch of `release.yml` from a `desktop-v*` tag builds macOS, Windows and Linux (`release-macos.yml`, `release-windows.yml`, `release-linux.yml`), each as a chain of up to 8 resumable 6-hour stages (`release-chromium.yml`, `tools/release/ci_build.py`), signs and stages each installer, puts them together only when every requested platform succeeded (`tools/release/assemble.py`), verifies them and makes the draft once. Each platform workflow run on its own makes an unsigned test build of a branch (the official build to benchmark). Written and tested offline (`tests/ci_build_test.py`, `tests/release_assemble_test.py`, `tests/release_workflows_test.py`); **not run yet**, and Windows and Linux have never been built. The macOS release settings were built on this Mac first: 123.5 minutes, a 351.5 MiB app (Arc: 887 MiB) in a 162.6 MiB DMG, and 230–234 ms from process start to the debugging port (before the first window) in `tools/benchmark_browser.py`; details in `docs/releases.md` (release builds on GitHub-hosted runners).

Desktop tag family (owner decision, recorded 2026-12-15): new desktop releases are made under `desktop-vMAJOR.MINOR.PATCH`, from `desktop-v0.1.1` on, instead of `browser-vMAJOR.MINOR.PATCH`. The first release, `browser-v0.1.0` (build 1; manifest `Crescent-Browser-v0.1.0-macos-arm64.dmg.update.json`), was published under the old name and stays there: releases are never renamed or deleted. So only a NEW release is restricted to `desktop-v*` (`source.py`, `assemble.py`, `verify.py`, `publish.py`, `build_release.py` through `tools/release/tags.py`), while everything that reads earlier releases reads both families: the build-number floor (`previous_manifest.py`: the next release must be above build 1), the one-outstanding-draft rule (`publish.py`) and the website's newest-stable-desktop choice (`select-desktop-release.mjs`: the highest version across both, `desktop-v0.1.1` over `browser-v0.1.0`). Installer names, release titles and the app's version carry the bare version and are unchanged. The `browser-release` environment, its secrets and variables keep their names; its allowed-tags rule and the tag ruleset are repository settings the owner changes to `desktop-v*` (docs/releases.md). Tested offline (`tests/release_build_number_test.py`, `tests/release_gate_test.py`, `tests/release_assemble_test.py`, `tests/release_workflows_test.py`, `tests/release-tags.test.mjs`); no release has been made under the new name yet.

Snapshots of PDFs (2026-11-26, the PDF part of step 3 of `docs/page-snapshots.md`): Take Snapshot on a PDF tab copies the bytes the PDF viewer opened (`PDFDocumentHelper::GetPdfBytes`, up to 200 MB and 1,000 pages) and reads them in a utility process with the sandbox Chromium gives PDFium for printing (`crescent/snapshot_pdf.mojom`, registered in `chrome/utility/services.cc`); the browser never parses them. `crescent/snapshot_pdf_reader.cc` turns the first 50 pages into the writer's blocks: headings by size (and short bold lines), paragraphs from line gaps (a short line that ends a sentence ends its paragraph only in justified text), bulleted and numbered lists, paragraphs carried over a page or column break, and the running headers and page numbers in the outer 8% of a page left out. It adds a cover of page 1 (600 pixels wide) and a picture of each page whose figures or tables the text loses (pictures over an eighth of the page, or 30 drawn shapes; at most 8, after that page's text, linking to `#page=N` of the original), notes "Pages 1–50 of N", and keeps a scan (under 50 characters a page over the first five) as up to 10 page pictures ("images only"); larger scans, locked and damaged files, and files that take over 40 seconds to read are refused with their own words. A PDF opened with its password is refused too ("PDFs with a password can't be saved yet."): the viewer gives out its bytes still locked, and the password stays with the viewer. The reader sends its JSON and pictures back as plain bytes (straight RGBA with their sizes), which the browser checks (16 MB of JSON, 11 pictures named "cover" or "p<page>", each at most 1000 by 2400, the bytes matching) before it parses, allocates or copies anything for them; it also checks the size of the bytes the viewer hands over, which can be a saved copy larger than the file it loaded, and when it stops waiting (60 s) it ends a reader still busy with the file. The file is written and kept as a page's is. Tests: `snapshot_pdf_smoke` (PDFs made with PDFium: headings, paragraphs, lists, a paragraph over a page break, headers and page numbers, a ruled table, a 60-page report, scans, 1,001 pages, damaged bytes, a tall page; each result through the writer), `snapshot_policy_smoke`, and live QA: a 3-page report (title, author and date from the file, headings, paragraphs and lists, the running header and page numbers left out, a picture of the page with the table: 166 KB), a 60-page report ("Pages 1–50 of 60"), a 3-page scan (three page pictures, "images only") and a 12-page scan (refused), each read by a `crescent.mojom.SnapshotPdfReader` process started with `--service-sandbox-type=print_compositor`. A picture opened as a page (any `image/*` address but SVG) is saved too, as a picture of it as shown with its file name for a caption, and refused over 25 MB or 50 megapixels ("This picture is too large to save a small copy of."); an SVG document is not ("Drawings can't be saved yet."). `tools/snapshot-extract-check.mjs` covers both (409 checks).

Snapshots on the desktop (2026-11-26, step 3 of `docs/page-snapshots.md`, local only): Take Snapshot (Shift+Cmd+D, moved from Bookmark All Tabs, which keeps its menu item; also in the Tab menu, the command bar and the tab's right-click menu) opens "Snapshot to" at the top of the sidebar: the Spaces with the current one selected, a box to find one, and Save as Full Page | Reader (Reader only when the extractor's instant check finds an article; Tab switches, Return saves, Escape cancels). Saving runs the shared extractor in an isolated world over an in-process DevTools session, takes each picture and non-text part as a clipped screenshot with the page's fixed layers hidden, writes the file with the shared writer and Skia's WebP, keeps it in the Profile's `Crescent Snapshots/` (20 GB by default, 5–100 GB or No limit in Settings › General › Snapshots, always 5 GB of the disk free), and adds a snapshot pin in every window: after the page's own pin when it is pinned in that Space, for a pane of a pinned split, after the split; else at the end of the Space's pins. The tab shows the snapshot mark; it opens `chrome://crescent-snapshot-viewer/<id>`, whose bar has Open Live Page, framing `chrome-untrusted://crescent-snapshot/<id>` (no script, nothing but its `data:` pictures, sandboxed; links open new tabs). Open Live Page is also in the right-click menu (with Copy Live Page Link) and the command bar. "Snapshot saved to <Space>" has Open. PDFs are read by a sandboxed reader (above). Tests: `snapshot_policy_smoke` (addresses, refusals, space, the index), `tools/snapshot-viewer-check.mjs` (a planted hostile file runs nothing and loads nothing; newer, damaged and missing files get the viewer's message), and live QA.

Snapshot extractor (2026-11-26, step 2 of `docs/page-snapshots.md`): `native/core/snapshot/extract.js`, one script for both apps, run in a world the page can't see. `precheck()` says at once whether Take Snapshot and Reader are available; `run({mode})` settles the page (at most 5 s for the load and 3 s of quiet), loads lazy pictures, refuses games, maps, apps, feeds, mostly-video and changing pages, leaves out cookie banners, pop-ups, paywalls (noted "Preview only"), ads and forms, and reads the page (or, for Reader, the article, chosen as on the phone) into the writer's blocks, with the pictures and screenshot areas the app must supply; `hideFixed` hides sticky layers for the screenshots. `tools/snapshot-extract-check.mjs` runs it in the desktop build over the test pages in `tests/snapshot-pages` and the picture pages it draws (409 checks today: refusals, blocks, pictures, shots, notes, strict JSON, and the writer accepting each result through `crescent_snapshot_cli`); on real pages (an encyclopedia article, a docs page, a front page, a repository page) it takes 3 to 15 s. `npm test` checks that it parses and defines only `__crescentSnapshot`.

Snapshot writer and encoder (2026-11-26, step 1 of `docs/page-snapshots.md`): `native/core/snapshot` builds Crescent Snapshot HTML 1.0 from the extractor's JSON blocks and the page's decoded images. It writes only its own elements, attributes, stylesheet and Content-Security-Policy (text escaped, links limited to http, https and mailto, in-page links renamed), keeps the plan's limits (10 MB, 250,000 characters, 60 images, 8 screenshots, tables of 200 by 20) and, over the cap, lowers image quality, then width, then leaves out the lowest images, then cuts the text, saying so in the copy. `Inspect` reads a file's version for the viewers (a newer major version is refused). `webp.cc` encodes with libwebp (lossy for photos, lossless for graphics unless that is over three times the size) and `crescent_snapshot.h` is the phone's C interface; the desktop will pass Skia's copy of the same libwebp. The input and output formats are in `native/core/snapshot/README.md`. Tests: `snapshot_smoke` (GN and CMake: goldens, hostile input, limits, the size cap and 2,000 random trees, each output checked by a validator of the format) and `crescent_snapshot_webp` (CMake with libwebp: real encodes, decoded back, and the C interface; CI installs libwebp on Linux).

Phone sync stops with the browser (2026-11-25, item 4 of the sync bridge): the Hub service used to be left running until the process ended, so its SQLite vault was never closed (the write-ahead logs were never folded back in: QA profiles had 4 KB databases beside 450-850 KB `-wal` files). `PhoneSync::Begin` now registers `PhoneSync::Shutdown` with `browser_shutdown::AddAppTerminatingCallback`; `Shutdown` stops the timers and the service on its own sequence (`BLOCK_SHUTDOWN`, so the browser's exit waits for it), and nothing starts again afterwards (a start still reading the key, or one under way, is dropped). Live QA on a paired synthetic profile: quit logs `shutdown`, both `-wal` files are gone and the data is in the databases; the next launch reopens the vault (same port) and publishes 0 ops with `published.json` unchanged.

No blank tabs, as in Arc (2026-11-25, updated 2026-12-02). Closing a Space’s last tab while other Spaces have tabs uses the configured new tab page. Closing the whole window’s last page in a regular window uses the Space’s colours. Both use the same empty state. `crescent::IsSpaceFiller` (`command_bar.{h,cc}`: not a pin, not in a split, one history entry, a new-tab address) gives it no sidebar row (`FilterSpaceNode`, browser_view.cc), Enter in the Cmd+T bar opens the page in it instead of adding a tab (see the last-page history rule above), and once another tab of its Space is selected it closes (`CloseLeftFillers`, CLOSE_NONE: no Archive or recently-closed entry); one that is its Space's only tab stays, for when the Space is shown again. A page opening in it (the bar, a link on the Start Page) gives it its row (`OnSpaceTabChanged`, from `RootTabCollectionNode::OnTabChangedAt`). The empty Favorites card ("Drag to add Favorites") is taller (`kEmptyFavoritesRowHeight` 116) with its text 16 px from the dashed edge and at least 12 px above it. Tab History (‹ › through a Space's recent tabs) is dropped: the ⌃Tab switcher (`tab_switcher.cc`) is the Arc behaviour the owner wants.

Prism goes rounded (2026-11-25, the owner's request: closer to Arc's smooth, rounded feel, keeping Prism's own identity): Prism's floating panels are no longer chamfered (`themes.h`: `panel_radius` 14, no theme sets `panel_chamfer` now), and its page card is 12 px round with an 8 px margin. The command bar is a rounded panel with a fine 16% white edge, its spectral or titanium hairline kept along the top (it follows the corners), and a soft rounded accent plate for the selected row in place of the hard 135° facet split; the Start Page field follows the theme and is rounded too. Sidebar rows are 10 px round (Chromium's vertical tab radius, patch 0004), the sidebar's address field 10 px. The onboarding and guide pages draw rounded corners where they cut them (`.cut` and `.cut-lg` keep their names, now radii), a round toggle knob and round markers, and soft vertical gradients where they had hard two-tone diagonals. Prism keeps its faceted sidebar, its colours, the spectral hairline and the 3D mark. `design/tokens.json` records the corner radii in place of the chamfer. `theme_smoke` now requires every theme's panels to be rounded; `theme_smoke`, `sidebar_policy_smoke` and `command_bar_smoke` pass; checked by eye on the built app (command bar, Start Page, onboarding).

A phone's changes reach the browser (the apply side of phone sync, 2026-11-25, issues #66 and #69): what a phone changed in the Hub's tree now becomes the browser's own Spaces, folders and pins. `native/core/sync/apply.{h,cc}` (`desktop_sources.txt`, pure) plans it: `PlanApply(snapshot, record, HubNodes(tree))` compares, group by group (a node's place, its name, its address and title), what the Hub has with what the browser last told it (the publisher's `Published` record) and with what the browser has now (the publisher's own reading of the snapshot). A group the phone changed and the browser did not is taken; when both changed it the browser's stands and the publisher sends it over the phone's (a delete beats a rename, a desktop move beats a phone delete). A node a phone made, or brought back out of the Trash, is made in the browser, parents first. A pin or folder a phone deleted (in the Trash, or purged) is removed, a folder only together with everything the browser has in it (a pin the browser just added there, or one whose address cannot be published, keeps the folder, and what it holds, which the Hub then gets back). A Space or Profile a phone deleted is kept (v1, the owner's decision is pending) and the Hub gets it back, together with what a phone made or moved in it before deleting it (a second pass of the plan treats what comes back as live). What the browser has no home for is left as the phone has it and reported (`NOT_REPRESENTED`: Today, an archive, a split, a folder moved to another Space, a Profile's name; `OTHER_PROFILE`; `CYCLE`). The actions are create, move, rename, set the address and title, remove and order a list, in an order the browser can follow (parents first, the moves out of a folder before its removal, orders last), and each carries the record changes it makes current; `RecordAfterApply(plan, record, done)` keeps only those of the actions that were made, so one that failed is planned again and the publisher never sends the old state over the phone's change; after a full apply the publisher sends nothing (no echo). What the browser cannot hold of a phone's change (a Space's theme, an icon it has no picture for, an address it writes with a trailing slash, a name past 256 characters) is not sent back either: the record keeps the browser's own form of a taken group (`seen_meta`, `seen_content`, read at the publisher's first look after the apply), and the publisher sends only the fields the browser changes from that form, over the Hub's, so a later rename on the desktop keeps the phone's theme, icon and address. The browser's form is read a second after each apply (`AdoptBrowserForms`, so a change the person makes to the same thing afterwards is theirs and is sent; the publisher's own look is the fallback), a pin closed and pinned again settles its groups the same way, and an unknown pin title is looked up in the browser's form of its address first. The order of a list in a window's tab strip is planned on a copy of the strip first (`phone_sync_strip.h`, checked in `phone_sync_collect_smoke`): a page of a split view is never moved, and an order that would need one moved is refused before anything moves. `crescent_sync_apply_test` / `sync_apply_smoke` (457,735 checks; 11.4 million over 80 more seeds with `CRESCENT_APPLY_SEEDS`) uses the Hub as the oracle with a model browser: written scenarios (texts, moves and orders, Favorites, two Profiles and one with no window, a phone's Space with a folder with a pin in one command, removals and purges, conflicts, a cycle, what is kept whole, failures and retries, the text forms) and 500 random rounds per seed of a phone's commands, the browser's own changes and failing actions, after which applying and publishing leave the Hub's live tree equal to the browser's, and a round in which only the phone changed things sends nothing back. The browser's half: `phone_sync_apply.{h,cc}` (compiled with the browser view) makes each action the way the browser's own commands do (a pin made unloaded in every window of its Profile with `AddUnloadedSpaceTabs`, moved with the stash setters in every copy, renamed with `SetPinName`, its saved address set with `ApplyPinFields` and the pin sync told, removed in every window with `ForgetPinWhenClosed` and forgotten by the Profile, never closing a window's last tab; Spaces and folders written to the registry and folder prefs and validated; a folder removed with `DeleteFolderNow`, the dialog-free half of Delete Folder, now public in `space_menu.h`; a list ordered by the folders' places and the pins' order in every window's tab strip, a Favorite first, then checked against what the window shows); a window whose open page a phone moves to another Space follows it. A phone's ids (uppercase UUIDs) are not the browser's (lowercase UUIDs, published as `<profile>_<id>`): the browser makes what a phone made with an id of its own (the phone's, lowercased, when free; else one made from it) and keeps which Hub id it stands for (`NodeIds` in `phone_sync_collect.{h,cc}`, saved as `Crescent Sync/ids.json` before the record), so the collector publishes it under the phone's id and nothing is duplicated (`phone_sync_collect_smoke` checks the mapping). `phone_sync.cc` runs an apply round on the Hub's `changed` event and once at the start, never while a send is under way (and no send while a round runs), plans on the UI thread from what the browser has at that moment, and writes the record after it; the core's `HubNodesOfAnswer` and `RecordTextAfterApply` are the no-throw text forms the browser's exception-free code calls. Settings > Account now says the Spaces, folders and pins stay in step, and that Today tabs, split views and a Space deleted on a phone stay on the Mac. `crescent_fake_phone --script FILE` drives a phone through steps (ops that name nodes by name, `@new` phone ids, `@end` places, waits and expected texts). Live QA on a real build with it, receipt `research/sync/phone-sync-apply-qa.json`: pins made, renamed, made a Favorite, moved within and across Spaces, a folder renamed, a Space with a folder with a pin made in one command, a pin removed, a Space deleted and kept; every apply was made in full and every following publish sent 0 ops (1 to bring the kept Space back); a restart kept everything and the phone's ids; one bug found and fixed there (a pin renamed from a phone kept its old label until the sidebar redrew). Suites: 18, 574,319 checks. Not done: a pin an import has recorded and not made yet is not moved or renamed from a phone (it is tried again each round; removing it works), a pin that is a page of a split view is not moved, a Profile's name, a folder's move to another Space and anything moved to another Profile are not taken, and a real phone has not been tried. Build note: the core's headers are included through `-isystem`, which ninja's dependency files leave out, so a change to a core header does not rebuild what includes it only through other core headers (a stale `publisher_test.o` was found this way and rebuilt by hand); a fix is a separate change.

Development and QA apps signed with the team identity (2026-11-25): after every new QA build, macOS asked for the login keychain password ("Crescent Browser wants to use your confidential information stored in "... Safe Storage"") before the browser could read its own key, because an ad-hoc signature's designated requirement is that one build's code hash. `tools/package-macos-dev.py --identity "<full name>" --team-id <team>` now signs with a certificate instead, so the requirement names the bundle ID and the team and the keychain lets every later build in after one Always Allow. Before copying anything it checks that exactly one keychain holds the identity, that its certificate belongs to the team (another team's identity is refused even when named) and that the keychain is unlocked (a locked one stops it with the unlock command; it never prompts or takes the password); after signing it checks every bundle's signer and the app's requirement and records them in the receipt. `tools/install-qa-app.py` refuses an ad-hoc QA build unless `--allow-adhoc`. Release: already signed with the Developer ID; `tools/release/verify.py` now also requires the requirement to name `com.crescentbrowser.macos` and the team. Shared code `tools/release/stable_signature.py`, tests `tests/stable_signature_test.py`. Details in docs/signing.md.

Development and QA builds no longer crash on Chromium DCHECKs (2026-11-25): clicking Sign in on outlook.com or microsoft.com showed "Aw, Snap!" (error code 6) every time in the QA app. Its crash reports name Blink's text-shaping cache check (`ng_shape_cache.h:246: DCHECK failed: *cached_result == *other_shape_result`, renderer of login.live.com and fpt.live.com), an expensive DCHECK with a known upstream mismatch (crbug.com/486945341) that only a DCHECK build runs; most of the QA app's other crash reports since 2026-11-12 were DCHECKs too (accessibility cache, service worker, dialog modal type, quarantine callback). `tools/chromium-args.gn` now sets `dcheck_is_configurable = true` (a failed DCHECK is logged and kept as a crash report, and the page goes on; `--enable-features=DcheckIsFatal` makes them fatal for a test run) and `enable_expensive_dchecks = false` (no second shaping of every cached text run); CHECKs stay fatal, and release builds (official, no DCHECKs) are unchanged. `tools/check_args_preset.py` requires both in the development file and neither in the production preset (`DEVELOPMENT_ONLY`), tested in `tests/check_args_preset_test.py`. Not reproduced here: the shaping mismatch needs Microsoft's own web fonts and the signed-in account's screen; a fresh profile on login.live.com and login.microsoftonline.com loads without it. Details in docs/releases.md.

Sync protocol v2 and the shared core (desktop half of #64-#68, 2026-11-24): `packages/protocol` holds the spec, schemas, a Node
reference and 11 conformance vector files; `native/core/sync` is the C++20 core (reducer, envelopes, membership, Hub and persistent Hub,
replica, device core, pairing, Recovery Kit and backup bundle, transport server and client, C interface). Both pass the same vectors; the core also
runs a desktop and fake phones over real sockets on 127.0.0.1 (pairing, an offline queue that drains, concurrent moves, revocation and rotation,
restore from the Kit, replayed and tampered requests). Tests: `npm test`, `npm run test:sync` (5 programs: 1,645 vector checks, device scenarios, the C interface, 221 end-to-end checks over sockets); the same sources also pass against Chromium's BoringSSL. Not done: the in-browser Hub host
and its crypto and storage tables on BoringSSL and Chromium SQLite, the pairing screen, Bonjour and the Local Network prompt, the command layer (#69),
the SQLite Hub in `packages/hub` (separate PR), anything under `ios/`.

Browser state published to the Hub (2026-11-24, issues #66-#68): while phone sync is on, the browser looks at what it has every five seconds and, once that has held still for two looks (restoring windows add pins in batches) and at least fifteen seconds after the last send, sends the difference to the Hub through `PublishNow` (`phone_sync.cc`, `PublishTick`; the record the planner needs is `Crescent Sync/published.json`, written atomically after `Confirm`; a plan that still has ops is sent again, three passes at most). `phone_sync_collector.cc` reads, for each normal Profile with a window open that is not being restored (in an order that does not move with which window was used last: Default first, then by name), the Profile's name, a stable id of its own (`crescent.profile_id`, made once), its Spaces and folders from the prefs, and its pins: the pins the Profile has as `window_pins.cc` keeps them (with the titles of the loaded copies laid over theirs) (`RetainedProfilePins`, updated one pin at a time and never shrunk by a window that lacks some, so closing the window that holds the pins, with a window of only a Today tab left, is not unpinning everything; every deliberate close of a pin (deleting a Space or a folder, moving a Space to another Profile, a feed item leaving its folder) makes the Profile forget it (`ForgetRetainedPin`, `ForgetRetainedPins`; a pinned tab closed that way is marked by `ForgetPinWhenClosed` until its page is gone, so one whose page asks whether to leave is not kept again meanwhile, and choosing to stay makes it a pin again), so it is trashed on the Hub and not moved into another Space; Favorites belong to the Profile and stay when a Space is deleted), with the pins that a window holds and the Profile has not kept added after them and kept from then on (`RetainPin`: a Profile with no Space yet keeps none, and a window lacking a kept pin does not replace the kept ones), then the pins an import has recorded and has not made into tabs yet (`PendingImportedPins`: they are made only as each Space is opened and each folder expanded); `phone_sync_collect.{h,cc}` (pure, `phone_sync_collect_smoke`, 92 checks, which also feeds every snapshot to the planner and expects nothing skipped) decides where each goes: a Favorite is under its Profile's Favorites, a pin in a folder is under the folder, a folder under its parent folder or its Space, anything else in its Space (the first one when its own is not the Profile's); each list is in the order the sidebar shows it (folders placed among the pins by `before_pin` and `slot`, through `OrderOutlineList`) and every id is made from the Profile's id and its own (one source imported into two Profiles has one id in both), a Profile with no Space yet gets a made-up one (`home-<profile id>`, "Home") that goes to the Trash and has its pins moved when the registry makes its first real Space, and a pin is called what the person called it, else its page's title; a title that is not known (an unloaded pin has not got its page's yet, and the browser then gives its address without the scheme as the title) is left empty, and the planner then keeps the title the Hub was last given, else uses the address, so a restart does not overwrite good titles with addresses. What keeps it from doing harm: a Profile with no window open, or still restoring, is not covered (its pins cannot be read, which is not the person having closed them), a Space registry, folder list or import library that is present but not valid, or saved with the wrong type (the pref service reads that as the empty default), is not read as empty (the Profile is left out, so nothing of it is trashed), what has to hold still before a send is the structure, not a page title that may change at every look (the timing is `PublishGate` in `phone_sync_gate.h`, pure and checked in `phone_sync_collect_smoke`; while a send is under way or waiting for its confirming pass no snapshot counts as sent, so going back to what the browser had before it, an undo, is sent; a confirming pass skips the fifteen seconds only for the snapshot it confirms, so a title that changes at every look is sent once every fifteen seconds), a Profile that was deleted (its folder is no longer one of the browser's: `Crescent Sync/profiles.json` keeps the folder of every Profile read) is covered with nothing in it, so the Hub moves it and all it held to the Trash, an imported pin whose address the browser cannot read is left out, nothing runs with phone sync off, and closing every window sends nothing. Pins that are not http or https (an about:blank pin) are skipped and reported. Settings > Account says what is shared and that changes made on a phone do not reach the browser yet. Live QA on a real build with `crescent_fake_phone` as the phone, receipt `research/sync/phone-sync-publish-qa.json`: first publish (Profile and made-up Home, then 0 ops), a pin made with Cmd+D reaches a phone paired afterwards, unpin puts it in the Trash on the Hub, pinning it again is one move out of the Trash, a restart on the same Profile sends 0 ops and keeps the port, closing the last window sends nothing, real Spaces and a folder written to the prefs replace the made-up Home (5 ops, the pin moved), a damaged registry afterwards sends nothing; the browser process holds one TCP listener and no connection. Suites: 17, 116,563 checks. Not done: what arrives from a phone is not yet applied to the tabs and pins (the apply side); Today tabs, splits and the settings are not published; pins live in each window of a Profile (`window_pins.cc`), and the sync publishes what the browser itself keeps: a pin that only a closed window held is not kept across a restart with another window restored, and does not move with its Space to another Profile (the move carries the open tabs and the imports not made yet), so the Hub loses it too; a Profile whose windows hold different pins publishes what has been seen of each, not a reconciliation; a custom name cleared after a restart while its pin is not loaded stays on phones until the pin is opened; a Profile deleted before this build, or while `profiles.json` was missing or unreadable, is not known and stays on phones (see `known_limits` in the QA receipt).
Publisher, the first half of the sync bridge (2026-11-24, issues #66 and #69): `native/core/sync/publisher.{h,cc}` (in `desktop_sources.txt`; the standard library, the core's JSON and position keys) turns what the browser has (`PublishSnapshot`: profiles, Spaces, folders and pins, in the order the person sees them) against what the Hub was last told (`Published`, kept between runs as text) into the commands that bring the Hub's tree up to date, each at most 256 ops and well under the 128 KiB a command may be. Parents are made and moved before their children; a node that only changed place is one `node.move`, and the longest run of siblings still in order stays put (one pin moved across a list of thirty is one move, reversing five is four); a gap with no room left re-spreads that list; text changes are `node.setMeta` and `node.setContent` (an empty or blank pin title means the title is not known, and keeps the title the Hub was last given for the same address, else becomes the address; a user name and password in a pin's address are left out, after any extra slashes or backslashes a browser skips after the scheme too, so a password is never sent); a node the browser no longer has is `node.trash`, not purge: with the Hub's own parents (`HubParents`, from the `tree` action; an empty map is a tree that could not be read and counts as none) a subtree is one op, without them every node is trashed on its own, and a node a phone already trashed or purged needs no op. The record keeps what was dropped (up to 4,096, the oldest forgotten first), so the same id coming back (a pin opened again) is moved out of the Trash, not made again (the reducer would refuse a create: the node still exists), after what is still under it that the browser does not list has been trashed first, or the move would bring it back too. It only touches what the browser published: a node a phone made, and a phone's edit to the placement of one of ours, stay until the browser's own copy of that thing changes. Names (256 bytes) and titles (2048) are cut at a whole character, an icon over 64 bytes is left out, only http and https addresses are published, and every node it skips has a reason (`BAD_ID`, `DUPLICATE_ID`, `BAD_TYPE`, `BAD_TEXT`, `NO_NAME`, `BAD_URL`, `BAD_PARENT`, `CYCLE`, `TYPE_CHANGED`). A lost record is a full publish: with the Hub's parents a node the Hub already has is moved and set (a create of it would be refused, leaving the old text), without them it is creates, which leave what stands as it is. What a move does to the tree is decided from the Hub's own parents with this plan's moves applied as they are emitted (`HubView`), not from the record: a dropped node is hidden only when its chain in the Hub reaches the Trash or a node dropped in this plan (a phone may have restored a parent the browser dropped before, or put a folder of its own in between, and a move earlier in the plan may have taken it out); a node that comes back brings back nothing the browser dropped, found by walking the Hub's subtree through the phone's own folders and through live ones; and a move that would be a cycle in the Hub (a phone put the new parent inside the node) first puts the blocking node back where the browser has it (ancestor first, when that move is itself blocked), the browser's change winning in that conflict. The reducer refuses ops silently (the state budget, a cycle, a node a phone purged) while the command is accepted, so the host keeps `Confirm(plan, before, HubNodes(tree read after the commands))`, not `plan.after`: every entry the plan changed is compared with the Hub, group by group (a live one must be there under its parent, at its position, with its text, each put back as it was if the Hub does not show it, so a retitle is not held up by a place a phone changed; a dropped one must be in the Trash or under something that is, so a pin hidden by a folder's trash is rolled back with the folder if that trash did not happen, and the same for what a returning node had trashed first), and what does not match stays as the record had it and is tried again; the oldest drops over 4,096 are forgotten there, after the Hub has confirmed the rest; a tree that could not be read keeps the old record (every op is safe to apply again). A node a phone purged cannot be published again (its id is tombstoned). `crescent_sync_publisher_test` / `sync_publisher_smoke` (112,932 checks, under CMake and Chromium's clang and libc++; suites total 17, 116,563 checks) uses the Hub as the oracle: every plan is applied through `DesktopHub`, and the Hub's tree must be the snapshot, the order of every list included, after 400 random changes to a model (add, remove, bring a dropped node back, rename, retitle, move, reorder) as well as the written scenarios (a phone's moves, trashes and purges, commands of 600 KB, the forgetting of old drops); mutation checks (no longest run, trash first, children trashed with their parent, no re-spread, any address scheme, cut by bytes, no version check, bad entries kept, a pin that holds pins, a node made again instead of moved out of the Trash, dropped children not trashed first, no size limit, a cascade by the record's parents or one step only, planned moves not seen, no cycle breaking or only one level of it, a restore by the record's children only or not through the phone's folders, a lost record made of creates, a cycle not resolved ancestor first, `Confirm` not checking places, positions, text, hidden pins, cleanup trashes or an unreadable tree, forgetting the newest or nothing, a record walk with no visited set (a record can have a cycle), a restore not through live folders, not for a node the record forgot, not for an ordinary move out of the Trash (with or without the Hub's tree, and through live folders either way), exempting what the snapshot lists instead of what the walk reaches, an empty tree taken as one with nothing in it, purged nodes kept, no forgetting, the record's text) each fail it. `PublishNow(snapshot, record_text, suffix, call)` is the whole cycle for a host that cannot unwind (the browser's own code is built without exceptions): through a `HubCall` (`DesktopHub::CallText`'s shape) it reads the tree, plans, sends each command, reads the tree again and returns the record to keep (`Confirm`; the text as given when nothing was learned) with an error (`COMMAND_REFUSED:<code>`, the rest not sent and what went through kept; or `INTERNAL`) and the ops the Hub took; a tree that cannot be read is no tree, the position suffix is made from the device's id, and it never throws. A snapshot can speak for some Profiles only (`PublishSnapshot::covered`): what the Hub was told about a Profile that is not named is kept as the record has it, nothing under it dropped, moved or trashed (which Profile a node is under is read from where the plan puts its ancestors, so a Space moved into an uncovered Profile takes its omitted pins with it), so a Profile with no window open (its pins cannot be read) is not read as the person having closed them all. Not wired: nothing collects the browser's state or calls it yet (next: a collector for the Profiles, Spaces, folders and pins of the open windows, a stable Profile id, a trigger, and the file `Published` is kept in). Not published: Today tabs, splits, the settings collections; what the protocol has no home for (a Space's look and colours, a folder's sort and Live Folder fields, snooze) stays on the device.
Phone sync in Settings (2026-11-24, issues #66-#68): Settings > Account has a Phone sync card (`phone_sync.{h,cc}`, `settings_view.cc`). One Hub per browser in `<user data>/Crescent Sync`, off until Turn On, then started with the first window and kept until Turn Off (a marker file records it; Turn Off closes the listener and keeps the vault and the phones). The first Turn On founds the vault and asks the person to save the Recovery Kit (shown until "I've Saved It", also after a restart if they have not); then Show Pairing Code shows a QR code (`PhoneSyncQrView`, drawn from the matrix `MakeQr` makes, finder patterns and quiet zone checked), a phone that joins appears as "<name> (iPhone or iPad) wants to join" with its check number to compare, Approve or Deny, and each paired phone has a Remove button. Every refusal of the service has a plain sentence (`ErrorText`), and a Bonjour refusal is explained (`BonjourNote`: macOS has not allowed the local network). The Hub keeps its port across restarts (the last one is in `Crescent Sync/port`, tried first; a port another program has taken falls back to any free one), so a phone that was given this Mac's address, as over a tailnet, still reaches it. A pairing code ends where the Hub ends it (its wall-clock deadline, checked every five seconds; a Cancel; a denial; a failed approval), and the card drops the QR code with it. `phone_sync_smoke` (84 checks) covers the parsing, the sentences, the remembered port and the QR matrix. `crescent_fake_phone` (CMake tool next to `crescent_dev_hub`) is a phone for testing: it pairs with a code, syncs, pins a page and checks what arrived. QA with the real app and the fake phone, read through the accessibility tree: `research/sync/phone-sync-settings-qa.json` (turn on, Recovery Kit, QR, two phones paired with matching check numbers, a pin relayed between them, Remove, Turn Off, restart, Turn On again with the phones kept). Info.plist: `NSLocalNetworkUsageDescription`, and `_crescent-hub._tcp` added to the existing `NSBonjourServices` array (patch 0004; patch 0006 lists the new sources). Not verified: the Local Network permission prompt (the responder answers NoAuth to the test copy; pairing by code does not need it), a real phone, screenshots. Not done: applying what arrives from a phone to the tabs and pins, and sending the browser's own changes to the phone (the sync bridge); the Hub is not yet stopped on a clean quit (the OS closes it).

Local network for the Hub service (2026-11-24, issue #68): `sync_network` (`IsLocalNetworkAddress`, `ChooseLanHosts`, `LanHosts`) decides which peers the listener serves (loopback, private, link-local and carrier-grade NAT addresses: the person's devices, not the internet; the listener closes any other peer before reading a byte, `SyncHttpLimits::peer_filter`) and which addresses go into a pairing code (private addresses of Wi-Fi and wired interfaces, en0 first, a tailnet's address last, never loopback, IPv6, VM bridges or a VPN's private address). `sync_bonjour` advertises `_crescent-hub._tcp` through the system's mDNS responder (macOS `dns_sd`) with the TXT record the core describes (`DesktopHub` action `bonjour`: versions, a hint only a paired device can check, the Hub's device id; never the vault id). `SyncHubService` takes `bonjour_name`, `lan_hosts` and `local_peers_only` (listening on every interface by default, with the peer filter), and a `pairingCode` call without routes gets this machine's (an ip route per address on the listening port, and a bonjour route while the advertisement runs). `sync_bonjour_smoke` (52 checks) registers with the real responder and looks from outside with `dns-sd`: the service resolves with its port and TXT entries, a name taken is changed by the responder, the service is withdrawn on Stop, 30 quick starts and stops leave it working; `sync_hub_service_smoke` (121, including a machine with twelve addresses: the pairing code carries the best eight with a slot kept for Bonjour) does the same through the service and checks the vault id is nowhere on the air. 14 suites, 3,443 checks. Not verified: the Local Network permission prompt a person sees (a command-line test is not an app bundle), a phone finding the service from another device, behaviour when the network changes while running (the address in a pairing code is the one at the time it is made; a phone that paired finds the Hub again through Bonjour).

Hub service in the browser build (2026-11-24): `native/core/sync/desktop.{h,cc}` (`DesktopHub`, standard library only, tested under CMake and in the browser build: `desktop_test.cc`, 95 checks) is the desktop's whole half of sync in one object: it founds or reopens the vault (finishing what a crash interrupted, and making the Recovery Kit a crash kept the vault from getting), answers the Hub's requests (`Handle`, never throws) and runs the person's actions as JSON (`status`, `pairingCode`, `approve`, `deny`, `revoke`, `command`, `tree`, `confirmKit`, `recoveryKit`, `checkpoint`, `sync`), refusing a device key the stores were not made with, a scalar that is not a P-256 key, and a Hub journal that does not hold the device's vault, is older than the device's cursor or does not know a member (`HUB_MISMATCH`, checked before anything is resumed against it, so a lost, replaced or older hub.sqlite cannot cancel a pending Recovery Kit; a Hub that is ahead of the device, with a revocation or command not applied yet, is replayed, not refused), refusing to found over a store that holds a vault's data while the other does not (`STORES_INCONSISTENT`: nothing is written, not even the device's key), refusing to open while a crash's unfinished work or the journal's catching up cannot be finished (`RESUME_FAILED`: the work is kept), and dropping a pending Recovery Kit only when its key was revoked (then a new one is made). `chromium/crescent/sync_sealed_store` seals the values of chosen spaces before they reach SQLite, as an envelope that does not depend on OSCrypt's cipher (on macOS it is AES-128-CBC, which authenticates nothing): a random 256-bit data key protects each value with AES-256-GCM, bound to its space and key as authenticated data, and the data key is stored sealed by OSCrypt (os_crypt_async: the OS-protected key, the Keychain on Mac). A changed byte, a value moved to another key, a truncated or extended value, an altered or deleted data key and another OS key are each a failed read, never an empty one, and a secret that cannot be sealed is never written (`sync_sealed_store_smoke`, 120 checks, including a flip of every single byte of a sealed value). `sync_hub_service` is the object the Settings page and pairing screen will use: `device.sqlite` and `hub.sqlite` in one owner-only directory, the vault keys (`core.keys`), the core's metadata (`core.meta`, which holds the pending Recovery Kit and its private key until the person confirms it) and the device key sealed, the listener on its own thread, `Call(action, json)` from any thread. It refuses rather than guesses: `SECRETS_UNREADABLE` (the OS key changed), `SECRETS_UNAVAILABLE` (nothing is written), `KEY_LOST` (a vault without its device key: no new key is made), `STORE_UNAVAILABLE` (another process has the files), `LISTEN_FAILED`. `sync_hub_service_smoke` (95 checks) runs it with a fake phone over real sockets: pairing with the check number, both directions of sync, a restart of the service without pairing again, revocation, the files searched for the device key and the pending Recovery Kit in the clear, `Call` racing `Stop`, and the refusals above; mutation checked (stopping the sealing of any of the three secrets fails the smoke). `sync_core_smokes`: 12 suites, 3,263 checks. Not done: starting it from the browser (Settings toggle, pairing screen with the QR code, the Keychain prompt as a person sees it), the local-network address and Bonjour, applying changes that arrive to the tabs and pins, the command layer's executors. `OpenSslCrypto` moved from `crescent::sync::testing` to `crescent::sync::providers`: the browser runs it.

Hub host parts in the browser build (2026-11-24): `chromium/crescent/sync_sqlite_store.{h,cc}` is the sync core's `crescent_store` on Chromium's SQLite (one table, WAL with a full sync at commit, exclusive locking so a second process cannot open the file, owner-only file); `sync_http_host.{h,cc}` serves the Hub's request handler (`HubServer::Handle`) over Chromium's TCP sockets on a thread of its own, with strict HTTP/1.1 parsing (repeated, folded or bare-LF headers, chunked bodies, `Expect`, odd lengths are refused), the protocol's body limit per route checked against the declared length before the body is read (1 MiB; 48 MiB for the snapshot routes; `RequestBodyLimit` in `hub_server.h` is the one rule), deadlines for slow clients (a body must arrive at 64 KiB/s or faster), a cap on connections and on large bodies open at once (two), held requests (`wait_ms`) and one handler call at a time. Neither is started by the browser yet. Tests (`python3 tools/chromium-sync-core-smoke.py`, 9 suites, 2,892 checks): `sync_store_smoke` (84: transactions, binary keys, empty values, prefix scans, a crash that loses only the open transaction, one process at a time, file modes), `sync_http_host_smoke` (152: serving, 36 refused requests, limits, large-body slots, slow clients, held requests, connection cap, stop, a mixed hammering, restart after a failed start or a stop), and `sync_host_e2e_smoke`, the same 221 end-to-end scenarios as `sync_e2e_smoke` with the desktop on SQLite files and the Chromium listener (`e2e_test.cc` takes its desktop from a host header). Not done: the service that owns them (device key and vault keys are not yet in the Keychain, the store holds the vault keys in the clear in the Profile directory), Bonjour, the pairing screen, the command layer's executors.

Sync core and command layer in the browser build (2026-11-24): `chromium/crescent/BUILD.gn` builds `native/core/sync` (the library list is `sources.txt`, which CMake and the iOS package read too), its BoringSSL crypto table (`sync_crypto`) and `native/core/command` as GN targets, and their tests as smokes (`sync_core_smokes`), with Chromium's own clang (C++23, hardened libc++, `-fno-rtti`, exceptions on for these targets only), libc++ and BoringSSL. `python3 tools/chromium-sync-core-smoke.py` builds and runs them: 6 suites, 2,435 checks, all pass (1,645 vectors, 376 device scenarios, 34 C interface, 221 end-to-end over sockets, 159 command layer, the header test). `tools/overlay_files.py` is now the one list of staged files for staging and for the build manifest check. Not done: the Hub host, the storage table on Chromium SQLite, Bonjour and the pairing screen in the browser, and the command layer's executors.

Headless desktop Hub for joint tests (2026-11-24): `native/core/sync/tools/dev_hub.cc` (`crescent_dev_hub`) serves the same `HubServer` from a terminal until the browser hosts it: state in a directory (vault, paired devices, device key), the Recovery Kit printed once, a pairing code (and a QR code when `qrencode` is installed), Bonjour through `dns-sd`, y/n approval with the check number, status, revoke, and a timestamped log of journal entries. `--self-test` (a ctest) has a fake phone pair, sync both ways and survive a restart from the saved files. It is the desktop side of the joint test with the iOS app; the browser's own listener, Bonjour advertisement and pairing screen are still to do.

Command layer, portable half (issue #69, 2026-11-24): `native/core/command` holds the command type (the sync spec's command, with an actor and a cause), the deny-by-default permission policy (a person and an import have built-in rights, and another device's commands keep their author's actor; a script has none until the person grants verbs; an agent is never allowed here; only a person edits the table), the journal, `CommandLayer::Apply` and per-actor undo (undo, redo and bulk undo by cause, conflict refusal, undo as a recorded command). It runs against the sync core's reducer in `crescent_command_test` (159 checks, including a split restored whole by undo, a tab restored to the Archive, an undo too long for a command refused, chains of redos and partial undos). Not done: the browser executors and the conversion of the existing prefs and stash call sites, the AppleScript gate and the Settings table editor, the bridge to the sync core. The "no command layer yet" limit further down still holds for the browser.

WebMCP in the no-AI smoke (issue #69, 2026-11-24): `tools/chromium-no-ai-smoke.mjs` now also checks the page API `document.modelContext` (WebMCP: a page registers tools for an agent). Measured on the built Chromium 157 binary: it is absent by default (`typeof document.modelContext` is `undefined` on a secure page; `navigator.modelContext` does not exist), and `--enable-features=WebMCP` exposes it (`registerTool`, `getTools`, `executeTool`, tool events). The forced run turns it on with the other AI flags and checks that the browser registers no tool of its own, that a page can register and run one of its own, that no window or tab opens or closes, and that the AI settings and NTP keys stay false and the AI components stay unregistered. The browser-side consumers of page tools (Glic, the actor stack) stay off through patch 0008. Not covered: invoking a tool through a DevTools or agent client, which no Crescent code does.

A look per Space, in onboarding and in the import review (port plan later backlog, 2026-11-23): the colour a Space is made with.
- **Onboarding Spaces step** (`crescent/onboarding_spaces.h`, `onboarding/welcome.*`, `onboarding_ui.cc`): under the icons there is a row of
  colours, the theme's own first and then the presets of the theme chosen in the Look step: Afterglow's five gradients (Sage, Dusk,
  Tide, Rose, Graphite), Lumen's and Eclipse's accents, Meridian's tints. The one checked goes to the next Space added (a suggestion
  or a named one), and each waiting chip shows its colour as a dot and says it to a screen reader. Prism has no colours (its colour
  mode is the Profile's), so the row is hidden. A colour that isn't one of the current theme's is dropped if the theme is changed
  after (back in the Look step), and if the theme changes in another window while the step is open, a failed Next reads the choices
  again and keeps the waiting Spaces so it can be tried again. A Space given a colour keeps the rest of the Profile's look (light or
  dark, grain, glow, texture), as the Space's own editor does, with any custom colours cleared (a theme other than Afterglow carries
  no grain). The Space is written in the same one write as before, with `look: {theme, preset, ...}`, and a colour
  the theme doesn't have, or any colour under Prism, refuses the write and changes nothing. Existing Spaces listed in the step show
  their colour when it is one of the theme's.
- **Import review** (`crescent/import_review.h`, `import_review_view.cc`): each source Space has a "Look: As it came" button whose menu
  offers "As it came" and the five Afterglow colours. The choice (`ImportChoices::looks`) is written onto the Space's record when the
  import is applied, and the importer keeps it as the Space's own look; the mini sidebar says "Work — Tide look" and shows the colour
  as a band (the one picked, else what the source Space came with: its own look when it has one, else its one or two colours;
  nothing for a Space an earlier import made, which keeps the look it has). A colour that isn't one of the five is
  ignored; a Space an earlier import made keeps its look (the button is off) and one left out has none to set.
- Tested: `settings_actions_smoke` (`ONBOARDING_SPACES_PASS`: a look stored and read back, another theme's colour not counted, Prism
  refusing every colour, an invalid colour changing nothing, the offered colours, and the review's list matching Afterglow's),
  `browser_import_smoke --review` (`IMPORT_REVIEW_PASS`: the picked colour as the Space's look, an invalid one ignored, the importer
  making the Space with that look and another as it came, an earlier import's Space keeping its own); the onboarding QA, now 105
  checks (10 new: Prism hides the row, Afterglow offers the theme's colour and the five, choosing one checks it, a Space added with
  one shows its dot and name, the colour is kept with the Space and one added without has none, and Prism is restored for the rest).
  Live in the QA build on a synthetic Arc source (`--crescent-import-source-root`): the review's Look menu offered the six choices,
  choosing Tide changed the button, the mini sidebar line and its colour band, and importing made the Space "Work" in the new Profile
  with `look: {theme: afterglow, preset: tide}`.

Quick Window, part 3, and page previews in the ⌃Tab switcher (port plan later backlog: Quick Window + link routing, ⌃Tab
switcher, 2026-11-23), `crescent/quick_window.h`, `crescent/quick_window_policy.h`, `crescent/tab_switcher_policy.h`.
- **Back and forward** in a Quick Window's header, before "Open in …": a popup's toolbar had only the address field. They follow
  the page's history (a new page: both dimmed; after a navigation, Back lights; after Back, Forward lights).
- **Close a Quick Window left alone** (Settings › Links: Never, 10 minutes, 1 hour, 12 hours; default Never): a window that has not
  been the active one for that long closes, and its page goes to the Archive in the main window's current Space, as an imported
  record the Archive panel shows and restores (`crescent/archive_export.h`), reason "auto". The window is checked every 30 seconds,
  so it closes up to 30 s later than the limit. A window with nothing to keep (not a web page, no Space to file it under) stays.
- **Global hotkey** (macOS; Settings › Links: Off, ⌃⌥Space, ⌃⌥⌘Space; default Off): a Carbon hot key (works from any app, needs no
  Accessibility permission) opens a Quick Window on the Start Page. One combination for the whole app, the one the Profile that
  set it last asked for; if another app owns the keys nothing is registered (the setting stays). Other platforms have none.
- The two preferences are `crescent.quick_window_idle_minutes` and `crescent.quick_window_hotkey` (a preference can't be a folder
  under the existing boolean `crescent.quick_window`; the first choice of names collided, found when the QA profile refused to
  save it). Both are in the export and read back within their choices.
- **Page pictures on the ⌃Tab cards**: each card shows the page's picture (144 × 90, the top of a tall page, covering the box) above
  its title; a page the browser hasn't captured yet keeps a quiet box. The pictures are Chromium's tab thumbnails (kept in memory,
  never on disk or sent anywhere), which exist only where `kTabHoverCardImages` is on; it is off by default on macOS, so
  `feature_defaults.h` turns it on (a command-line flag still wins). Tab hover cards show the pictures too.
- **Live ⌃Tab cards** (2026-11-23, `crescent/tab_switcher.cc`, `crescent/tab_switcher_policy.h`): while ⌃ is held the picture of the page
  in front refreshes every 0.7 s, and once as the cards open. It is copied from the page's own surface (the switcher is a separate
  window, so it isn't in the copy), cropped to the picture box's shape (the top of a tall page, the middle of a wide one) at up to
  twice the box's size and never enlarged (`SwitcherCaptureFor`), because the browser's stored picture of it is from when it was
  last switched away from (a counter page read 000100 on its card while it was at 000140). A stored picture never replaces one
  taken after the cards opened, and with the browser's thumbnails off (`--disable-features=TabHoverCardImages`) no card is copied.
  The other cards follow their thumbnail subscription, which hears of every new stored picture, and every card's title, icon and
  site follow the tab. Checked live with a page that counts every 100 ms: the card stayed within about 0.5 s of the page for as
  long as ⌃ was held (001274 → 001309 over 3 s while the page went 001279 → 001311); `SWITCHER_PREVIEWS_PASS` covers the crops.
- Tested: `sidebar_policy_smoke` (`QUICK_WINDOW_IDLE_PASS`: limits, a value that isn't a choice never expires, hotkey mapping;
  `SWITCHER_PREVIEWS_PASS`: the picture fits for wide, tall, tiny and absurd shapes), `settings_actions_smoke`
  (`QUICK_WINDOW_SETTINGS_PASS`). Live in the QA build: ⌃⌥Space (sent as a real key event) opened a Quick Window; its Back and Forward
  buttons dimmed and lit as the history moved and navigated; with the limit at 10 minutes a Quick Window on a web page, left
  inactive from 17:08:14, closed by 17:18:27 and the Archive held its page (Alpha, auto); ⌃Tab held showed pictures of the three
  pages and the Start Page.
- Not checked live: the Settings controls themselves, and a hotkey another app already owns.
- Quick Window, a Space for each site (built 2026-11-23, `crescent/quick_window_policy.h`, `crescent/quick_window.cc`): the Space picked
  from the arrow beside "Open in" is remembered for the page's site (its registrable domain, or its host when it has none), and the
  next page from that site goes there: the button says "Open in <that Space>" and ⌘O sends the page to it, whichever Space the main
  window is in. The arrow's menu lists the window's current Space first and checks where the page will go; a site that has a
  remembered Space also gets "Forget the Space for <site>". A Space that has been deleted is ignored, so the page goes to the
  current Space as before. A Start Page or other page without a host is never remembered. Settings › Links › Quick Window has the
  switch ("Open a site's pages in the Space I last picked for it", on by default, in the settings export) and "N sites remembered ·
  Forget All". The list (`crescent.quick_window_site_spaces`, newest first, 200 sites) stays on this Mac, is not exported, and
  link routing rules still win for links from other apps. Only a Space picked from the menu is remembered: a rule's Space and the moves
  Crescent makes itself after a restore change nothing, and the button's label follows Settings (the switch, Forget All) and the
  Spaces as they change. With one Space left, the arrow stays while the site has a remembered Space to forget.
  - Tested in `sidebar_policy_smoke` (`QUICK_WINDOW_SITE_SPACES_PASS`: site keys, remember/forget/prune, the 200 limit, reading a
    dirty list, the destination with the setting off, a deleted Space and no site). Live in the QA build (a Quick Window from the
    global hotkey, its page set to a test site): "Open in Alpha"; picking Beta from the menu moved the page to Beta; the next Quick
    Window said "Open in Beta" and the button sent the page there while the main window was in Alpha; the menu checked Beta with
    Alpha first and showed "Forget the Space for 127.0.0.1", which put the label back to Alpha; picking Travel saved
    `127.0.0.1 → Travel` in the profile.
- Left in Quick Window: auto-archive on the first page's leaving (the idle close is the one built).

Search options (port plan later backlog: keyword search scopes, 2026-11-23), `crescent/command_bar_scope.h`: two settings in
Settings › General › Search, next to the default engine.
- **Ask search engines to filter explicit results** (SafeSearch, off by default): a search started from the command bar gets
  `safe=active` (Google, any country domain), `adlt=strict` (Bing `/search`) or `kp=1` (DuckDuckGo) added. Only the engine's own
  host counts (not a look-alike or another site's subdomain), a results page with the parameter already there is left as the
  person or the engine's own page set it, and anything else (Maps, Images, other engines) is untouched. It follows the "Hide AI
  answers" options (applied after them, so SafeSearch also reaches DuckDuckGo's no-AI site).
- **Also hide AI answers on DuckDuckGo and Brave Search** (its own setting next to "Show Google's Web results, without AI
  Overviews", off by default, in the export; the Google one is unchanged): a search started from the command bar opens
  DuckDuckGo's documented no-AI site (`noai.duckduckgo.com`, the same search with every AI feature off) and asks Brave Search
  for no "Answer with AI" (`summary=0`; reported by Brave's users, not in its documentation, and not covering the summaries
  of places; a `summary=` the page already has stands). DuckDuckGo's AI chat (also with `ia=%63hat` spelled out), its HTML
  page and a search already on the no-AI site are left alone. It is a separate setting because the no-AI site is another
  address: a network that enforces SafeSearch for `duckduckgo.com` itself (DuckDuckGo's DNS method) doesn't cover it, which
  Settings says; Crescent's own SafeSearch setting still adds `kp=1` there. Bing is left alone: the switches Microsoft documents
  are a browser extension and typing "-ai" into the query (which would change what is searched); a `noAI=1` parameter turned
  up in a third-party article only and wasn't verified, so it isn't used. Only the engine's own host counts, as for SafeSearch.
- **Search in private windows**: an engine, by keyword, that a private window's searches use instead of the default engine
  ("Same as the default" is the setting). Only a plain search of the default engine is swapped: a keyword search (the YouTube
  pill, `@history`…) keeps its engine; an "ask" engine, an extension's or a built-in scope can't be chosen; a keyword the Profile
  doesn't have changes nothing. Normal windows are never affected.
- Both are in the export and read back by an import (the keyword: at most 64 printable characters, no spaces).
- Tested: `command_bar_smoke` (`COMMAND_BAR_SCOPE_PASS`: every host rule, existing parameters, look-alikes, parameters that merely
  contain ours) and `settings_actions_smoke` (`SEARCH_SETTINGS_PASS`). Live in the QA build (the screen was unlocked): with
  SafeSearch on and Bing chosen for private windows, a private window's "cats" opened `bing.com/search?q=cats&adlt=strict`; a
  normal window's search kept the default engine (DuckDuckGo here) with `kp=1`.
- Not done: "no AI" switches beyond the three above (Bing's isn't in its address; the others have no verified parameter), the
  engines' own pages weren't opened live (only the destination address is checked, not what Brave or DuckDuckGo then show),
  per-engine SafeSearch beyond the three, and custom providers beyond Chromium's own search engine list (Settings › Search Settings… adds them, and they appear in
  the private-window choice).

Release builder, part 2 (port plan later backlog: release builder + signed updates, 2026-11-23), `tools/release/`,
`docs/releases.md`: the parts of a release that can be built and tested without a real identity.
- `sign_apply.py` runs the signing plan's `codesign` commands (ad-hoc `-` here) and checks each item against the plan;
  `make_dmg.py` makes and verifies `Crescent-<version>-<arch>.dmg`; `notarize.py` drives `notarytool` and the stapler
  (tested against a fake `xcrun`, credentials never printed); `update_manifest.py` signs and verifies Ed25519 update
  manifests over canonical JSON, with a format spec and conformance vectors a C++ verifier can be written from;
  `build_release.py` runs plan, sign, dmg, notarize, manifest and stage as one auditable, dry-run-by-default entry;
  `chromium-args.production.gn` and `tools/check_args_preset.py` are the production performance preset (never built).
- An independent review found the builder checked its arguments rather than the artifacts. Fixed (also here, docs/releases.md
  has the list): the signed copy, image and notarization are vetted against the identity and each other before notarizing,
  signing a manifest or staging; the update key signs only for a release; the build type is read from `args.gn` and the app's
  libraries; the build number must rise; the image check refuses a linked app and leaked mounts; secrets with a quote are
  redacted; the OpenSSL backend writes no copy of the private key; published test keys can't be pinned.
- **Not independently re-reviewed after those fixes** (the review delegate hit the Claude weekly limit, resets 2026-11-27).
  Never run with a real identity, real notarization, a real stapler or a real update key. Not done: the browser's own updater
  and verifier, the signed-package render probe, the production build, signing the outer disk image.
- Tested (all pass on this Mac): `sign_apply_test`, `make_dmg_test` (real ~30 KB images), `notarize_test`, `update_manifest_test`,
  `build_release_test`, `check_args_preset_test`, `audit_test`.

Peek, size and dimming (port plan later backlog: Peek, 2026-11-23), `crescent/peek_policy.h`: Settings › General › Peek
gains two choices next to the two switches.
- **Peek size** (Compact, Standard, Large): the band of the page that stays visible around the card. Standard is what Peek has
  always been (a twenty-fifth of the page's height and a twentieth of its width, at least 20 and 24 points); Large keeps less
  of the page (a sixtieth each way, at least 10 and 12); Compact more (a tenth and a sixth, at least 40 and 48). The card never
  gives up more than two thirds of the page, so a small window still shows it.
- **Dim the page behind** (Off, Light, Standard, Strong): the darkening over the page, none, about a sixth, about a third (as
  it has been) or about half.
- Both are in the export and read back by an import, range-checked; both read the Profile's prefs when the card is laid out
  and painted, so a Peek already open follows a change.
- Tested: `sidebar_policy_smoke` (`PEEK_SIZE_DIM_PASS`: Standard unchanged, Compact ≥ Standard ≥ Large margins at every page
  size, a third always kept, dim increasing, unknown values are Standard) and `settings_actions_smoke` (`PEEK_SETTINGS_PASS`).
- Live in the QA build (a trusted Shift-click sent over CDP, the screen locked): Standard, Compact (a card of about 436 × 547
  points in a 652 × 700 page), Large with Strong dimming (a card nearly the whole page, the page behind clearly darker) and
  Standard with dimming Off (the page behind not darkened at all) all drew as the settings say.
- Not checked live: the Settings controls themselves (they need a foreground session).
- Peek grows from the link (2026-11-23, `crescent/peek.cc`, `crescent/peek_policy.h`): the card starts as a small chip (56 × 22) where
  the pointer is when the Peek opens, which is where the link was clicked (for a Shift-click and for a link out of a pin alike),
  and grows to its place in 220 ms (eased out) while the page behind darkens; its header and page appear once it has arrived.
  A pointer that isn't over the page (a link followed from the keyboard) or animations switched off or reduced in the system make the
  card appear as before. The pointer is read as the link is activated (for a pin's link as the navigation is stopped, not when the
  Peek opens a moment later), the chip is mirrored in a right-to-left window, and the page takes the keyboard when the card has
  arrived (a hidden view can't hold focus), so Esc closes the Peek with no click first; a keyboard-activated link with the pointer
  parked over the page still starts from the pointer. `PeekGrowOrigin`, `PeekGrowRect` and `PeekGrowScrimAlpha` are tested in `PEEK_SIZE_DIM_PASS` (chip centred and kept
  inside the page, nothing outside it, the steps growing steadily, the darkening). Live in the QA build: a real Shift-click on a
  link (the pointer over it) captured at 50 ms intervals showed the card part-grown from the link's side with the dim coming up,
  larger a frame later, and the header ("Open as Tab", "Close") as it arrived; Esc a second after opening closed it.
- Left in Peek: link drag, the link-menu entry.

Windows and Linux (requirement REQ-9, 2026-11-23): `docs/portability.md` and `tools/portability_audit.py` map the macOS
dependence of Crescent's own code: of 216 files in `chromium/crescent`, 159 carry no macOS marker, 7 are Objective-C++, 23 use
macOS frameworks, 27 use the Command key, 19 use macOS paths or tools and 4 use POSIX-only calls; patch 0007 is the macOS
shell. The core model tests run on all three systems in CI (full matrix on pushes to `main`), and the Hub runs on Node. **No
Windows or Linux build of the browser has been made or run**, and Android and iOS are not started. Tested:
`tests/portability_audit_test.py`.

Benchmarks (requirement REQ-5, 2026-11-23): `tools/benchmark_browser.py` measures the budgets that can be measured
without a person at the keyboard, and says plainly which cannot.
- It launches the app on a throwaway copy of a profile folder (the original is never modified), on a loopback debugging
  port, with a local page server and no network, and reports: the bundle's size (and, for a component build, the
  libraries kept beside it); the milliseconds to the debugging port and to a first page target; the memory of the whole
  process tree with the first window and again with 10 tabs open; the process count; the median time to open a tab.
  `--arc` reads Arc's installed size only; Arc is never launched.
- First run, on the development build (a component build with debug checks, on this Mac, arm64, macOS 27.0.1, 12 cores,
  other work running), three runs: 1.27 s to the debugging port and to the first page after the first (cold) run's 4.7 s;
  1.34 GB for the process tree with the first window (the profile template opens windows for several Profiles); 3.29 GB
  with 10 tabs open (18 processes); a tab opens in 13–15 ms; the app bundle is 116 MiB plus 857 MiB of libraries beside it
  (522 files) in this build type, against Arc's installed 887 MiB (read, not run).
  **None of this is a budget result**: the budgets are for a release build on an idle machine (cold start under 400 ms,
  idle memory under 400 MB with 10 tabs of which 8 are suspended); a debug component build is slower and far larger. The
  numbers are the method's first output and an upper bound.
- Not measured, and why: Space and Profile switch time and the command bar's keystroke-to-results time (a person or a
  foreground session drives the interface); energy over an hour (needs `powermetrics` and a fixed script); crash-free
  sessions (field data); every Arc baseline, because Arc 1.17x does not start on this macOS (it traps at launch, as it
  did for the owner), so "faster than Arc, measured on the same machine" cannot be claimed or refuted here.
- Related measured figures: the importer normalizes the owner's real Arc library (1,756 nodes) in 0.77 s and a 90,000-page
  export in 1.5 s (import load test, above); the Hub's loopback sync latency is about 6 ms median (Hub delegate's
  test, loopback only).
- Tested: `tests/benchmark_browser_test.py` (the process table, tree and memory sums, bundle size, build kind).

Lite-tarball source (port plan later backlog: lite-tarball source, 2026-11-23), `tools/fetch_chromium_tarball.py`,
`tools/chromium-tarball.json`: a way to get the pinned Chromium source without a git checkout, depot_tools or a `.git`
directory, as one file a release builder can verify by one hash.
- The pin names Google's lite tarball for the pinned version (`chromium-157.0.8103.51-lite.tar.xz`, 2,079,590,576
  bytes) and its sha256, `c66efa0e…3019`. Both are Google's published values; `--check-pin` fetches the 681-byte
  `.hashes` file next to it and compares (it matched on 2026-11-23). Only that bucket, over https, for exactly that
  file name is accepted; a file address is accepted by the tests alone.
- Plan only by default (nothing written). `--execute` downloads (resumable: a `.part` file is kept and continued if
  the server honours a range, else restarted), refuses more bytes than the pin says, checks size and sha256 before the
  file gets its name, then extracts into an empty folder: the top directory is dropped; paths that are absolute or
  contain `..`, links that leave the tree (symbolic or hard), device files and pipes stop the run; setuid, setgid and
  sticky bits are cleared; at most 4,000,000 entries and 24 GiB. `--download-only`, `--verify-only` and
  `--compare-tree <git checkout>` (a deterministic sample of files compared with the pinned git revision's checkout, as
  a second opinion on Google's hash) are there too.
- It refuses to start unless the work (the download, and about four times that for the extracted tree) leaves the 17 GiB
  build floor free; on this machine, with about 19 GiB free, it refuses, so the real tarball has not been downloaded or
  extracted here.
- Tested: `tests/fetch_chromium_tarball_test.py` (28 tests on small synthetic tarballs: the pin's rules, resume, a
  server that ignores a range, a wrong hash or size, every unsafe member kind, setuid, a folder that isn't empty,
  the caps, the plan not writing, the disk refusal, `--check-pin`, `--compare-tree`); in CI.
- Not done: building from the extracted tree. The build wrapper and the build manifest assume a git checkout
  (`git rev-parse HEAD`, `git diff`), so a tarball source needs its own revision record (the tarball's sha256 in
  place of a commit) and a patch application that doesn't need git, and a build needs about 25 GiB with the tree.
  The release builder should therefore keep using the checkout until that is done on a machine with the room.

Import load test (port plan later backlog: Arc load test, 2026-11-23). The importer was run on a copy of the
owner's real Arc library, and on synthetic Crescent exports as large as the importer allows, on the development build
(`browser_import_smoke --snapshot-directory … --dump`, a single core; time and peak memory from `/usr/bin/time -l`).
Only counts were kept: no title, address or file from the library was written outside the scratch folder, and the
copies were deleted afterwards. The copy held only what the importer reads (`StorableSidebar.json`, `Local State`,
the Profile's `Preferences` and `Secure Preferences`); no credential, cookie or history file was copied or opened.
- **The real Arc library** (one Profile, Arc 1.17x): 4 Spaces and 1,756 nodes (1,636 pages, 111 folders, 9
  split views) in 0.77 s, 94 MB at peak, 7 notices (3 easels not supported, 3 addresses kept inert, 1 split view
  imported as a folder), folders at most 4 deep, the longest title 508 characters, a normalized document of 0.87 MB.
  The graph passes validation (`IsValidImportedLibrary`) and every importer invariant the smoke checks.
- **Synthetic Crescent exports** (8 Spaces, 200 folders): 5,000 pages (5,200 nodes) in 1.0 s, 92 MB; 30,000 pages
  in 1.0 s, 218 MB; 90,000 pages (90,200 nodes, a 19 MB file, near the 100,000-node cap) in 1.5 s, 496 MB. No
  notices. Memory is about 5 KB per node; time is about 15 µs per node. The pipeline is not the bottleneck at any
  size the importer accepts.
- A replication of the real Arc sidebar (its items repeated with every identifier remapped) failed validation
  from two copies up; that is the replication (Arc's containers and spaces are linked in ways a repeated list
  breaks), not a limit of the importer, so no Arc-shaped figure above one copy is claimed.
- Not measured: the import sheet and review panel with thousands of rows (needs a foreground session), the
  time to create the Spaces and pins in the browser after an import, and the sidebar and Library with that many
  pins. The tab strip with a large library is the remaining heavy-library question.

Start Page, part 2 (port plan later backlog: Start Page, 2026-11-23): shortcuts under the field, and a
Settings choice of new tab page (`crescent/start_page.h`, `crescent/start_page_policy.h`).
- Under the field, as wide as it: the window's **Favorites** (the default; pinned pages marked as
  Favorites, in the sidebar's order, by the name given or the page's title, at the address they were saved
  at) or the Profile's **recent pages** (history, newest first, one tile per site), up to eight as a grid of
  site icon and name. A tile is a plain link: it opens in this tab, and Return on it follows it (typing
  anywhere else still opens the command bar). Titles are one line, cut at 48 characters with an ellipsis (the
  site's name when a page has none). Only web pages show, without a user name or password in the address.
  A private or Guest window shows none, and no Favorites tile if the window has none.
- Tiles follow history while the page is open (a visit, a new title or a deletion refreshes them half a second later;
  a burst is one refresh). The page registers `chrome://favicon2/` itself, since it is often the first page that needs it.
- Settings › Appearance › **New tab**: "New tab page" (Start Page, Chromium's New Tab Page, Blank page) and
  "Start Page shows" (Nothing, Favorites, Recent pages). Both are in the export and read back by an import
  (range-checked). `--crescent-stock-new-tab-page` still shows Chromium's page whatever the setting says;
  an extension's or a policy's new tab page still comes first. The site icons come from the browser's own icon
  source (the page's CSP allows `chrome://favicon2/` and nothing else beyond itself).
- "Blank page" is a variant of the Start Page (`chrome://crescent-start/?blank`: the Space's colours and nothing else), not
  `about:blank`: publishing `about:blank` as the new tab page would make every `about:blank` page one for Chromium's Instant
  checks (address hidden, titled "New Tab", mapped to the remote NTP). A browser test of that was not run; the variant avoids it.
- Patch 0008: `chrome/browser/search/search.cc` reads the Profile's choice (the Start Page, its blank variant, or
  Chromium's page).
- Tested: `sidebar_policy_smoke` (`START_PAGE_TILES_PASS`: Favorites once per address, recent pages once per
  site, credentials dropped, non-web addresses refused, nothing in private or Guest windows, the cap, titles cut
  by character) and `settings_actions_smoke` (`NEW_TAB_SETTINGS_PASS`: import range checks, readers clamp, a managed value wins).
- Live in the QA build (over CDP, the screen was locked): with "Recent pages" the Start Page listed eight
  recent sites from the Profile's history (one `127.0.0.1` tile for three local pages) with their icons, in the
  Space's look; a new tab opened at `chrome://crescent-start/`, `about:blank` or `chrome://new-tab-page/` for
  the three choices.
- Also live (over CDP): icons load on a fresh launch with the Start Page the first page of the session; a page visited in
  another tab appears first among the tiles without reloading; the Blank variant hides the mark, field and tiles.
- Not checked live (needs a foreground session): the Favorites tiles with real Favorites, the Settings
  controls, and a tile click.
- Left: there is no tile for a Space's folders.

The Archive in Crescent's export (port plan later backlog: round-trip export/import, 2026-11-23),
`crescent/archive_export.h`: the export had everything but the Archive.
- Export Data writes an `archive` list of closed pages (`id` the closed tab's identity, `url`, `title`,
  `space`, `reason` auto/manual/none, `closedMs`, and `quickWindow: true` only for a page a Quick Window archived on its own,
  absent otherwise): the archived tabs Recently Closed still holds that the
  Archive panel would restore (a split or group is one record per page), then any an earlier import brought
  that haven't been restored; newest first, at most 5,000 records and 2 MiB in all; addresses lose any user name or password.
  Export Data waits for Recently Closed to finish loading (it starts the load and asks to try again), so the Archive
  isn't silently left out; Settings says the export now holds the closed tabs with their titles and addresses.
- The import sheet's Crescent source reads it: records the format refuses (no UUID id, an address that isn't
  a web or file page or is over 8 KiB, an unknown reason) are dropped, a sign-in in an address is removed, a title over 1 KiB
  is cut, an id is kept once, and each page
  goes to its Space as this import made it (an unknown Space goes to the first, as a page does). The Profile
  it makes keeps them in its own list (`crescent.imported_archive`), because Chromium's Recently Closed
  can't be written to; importing the same export again adds nothing, a newer one (which updates the Profile the earlier
  import made) adds only what is new, and the record already there is kept as it is. At the cap the newest replace the oldest.
- The Archive panel shows them with the live entries, newest first under the same day headings, filters
  (reason, Space, search) apply, and their accessible description ends "· Imported" (a record a Quick Window made
  ends "· Quick Window" instead: the list holds both kinds, and only an import's is called imported). Opening one switches
  to its Space, makes the page a new tab with its identity and Space, and removes the record (closing it
  archives it again as any tab); if nothing opens, the record goes back. A record whose page is already open, or whose
  Space has gone, isn't shown. The panel draws the newest 200 and says how many more a search or filter would show.
- Archived Tabs filter panel (`archive_views.cc`, rules in `archive_policy.h` `ArchiveFilter`/`ArchiveFilterKeeps`,
  tested in `archive_sequence_smoke` `ARCHIVE_FILTER_PASS`): the Filter button unfolds a panel under the search field
  (Done, the Filter button or Esc folds it; folded with chips on, the button reads "Filter · N" and stays selected). Chips:
  "How was the tab closed?" Auto-Closed / Manually Closed; "Where was the tab?" one per Space (icon and name, Space-bar
  order; a Space still being created has none) and Quick Window. Chips of one section are alternatives (OR), the two
  sections both have to match (AND), a section with no chip on filters nothing; a record with no reason shows only while
  no reason chip is on. A Quick Window page also matches the chip of the Space it was filed under. A Profile with no
  Spaces ("From <Profile>") is listed only while no "Where" chip is on, and honours the reason chips. The filter
  stays while the page is rebuilt in place; chips follow Spaces changed in any window (a rename keeps the chip and its
  focus; the results are built again only when a Space came or went). Not checked live: look in themes, focus and Esc,
  VoiceOver, many Spaces.
- Tested: `settings_actions_smoke` (`ARCHIVE_EXPORT_PASS`: records, refusals, sign-in and long-title handling, merge order,
  the record and byte caps, apply to prefs, an import at the cap, managed prefs) and `browser_import_smoke --crescent-export` (the reader: spaces mapped,
  duplicates, bad records, unknown Space). Not checked live yet: the panel rows, opening one, and
  an export through the Settings button (needs a foreground session).
- Left: a record isn't a real Recently Closed entry (no "restore with its history"), a Space left out in
  the import review drops its records, and the review sheet doesn't list them.

Pins across windows, part 2 (port plan later backlog: per-window pins, 2026-11-23),
`crescent/window_pins.h`, `crescent/window_pins_policy.h`: part 1 copied the pins into a window as it
opened and left each window on its own after that.
- A pin made, removed, renamed, given another emoji, page, folder or Space, or made a Favorite in one
  window is made, removed or changed in the Profile's other windows a moment later (about 150 ms; a burst,
  as an import makes, is one pass, added per Space). Every edit goes through the stash
  (`crescent_stash.cc`), which now tells `NotifyPinChanged`. A window without the pin gets an unloaded
  copy; a copy that differs is made the same, loaded or not; a pin that has gone has its unloaded copies
  closed and its open copies left as ordinary tabs (with a new identity, so two tabs don't share the
  pin's); a window never loses its last tab to this (the copy stays, unpinned). The pass waits while the
  Profile is restoring a session (up to a minute), so a window being brought back isn't given a second copy.
  Loading or unloading a pin in one window changes what the other windows' copies say.
- Which report decides (`PinChangeKind`, `PinReportReplaces`): an edit, or a pin removed, is the person's word
  for every window. A pin put into a window while another window already holds a copy of it (a restored window,
  Recently Closed, a tab dragged in, a copy made by Part 1 or by this pass) is a copy catching up: it takes that
  copy's data instead of overwriting it, and a placeholder beside it goes (the window holding the changed tab is
  part of the pass, so a tab dragged in beside its own placeholder leaves one). If the only other holder is
  an ordinary tab (the pin was removed while this window was away) it is left alone. A load changes no data. An
  old copy turning up in the same pass as an edit never undoes it. Adds are made 25 a frame per window, as Part 1
  does, and never add a pin the window holds by then.
- The import record follows an edit made in any window; a copy catching up never writes it (it carries old
  data), and neither does each copy brought in step (the window the edit was made in wrote it once).
  `HeldElsewhere` still protects a Today tab's record.
- A copy whose page is open (loaded) in another window of the Profile says so on its sidebar row:
  "In another window · name" in the row text, accessible name and tooltip, and "name — In another
  window" in a folder's row, in place of "Unloaded ·" / "— Saved". The rows ask an index of which windows hold
  each pin loaded, built once per change rather than by scanning every window per row; a window closing or a
  tab going reads the rows again.
- Pins outlive the last window: the pins of the Profile's window with the most pins are kept as a
  snapshot, and a window the person asks for when every window is closed (⌘N, File › New Window, ⌃⌘N,
  and now a click on the Dock icon) starts with them as before. The snapshot is taken from the fullest window
  when there is none, and later replaced by a window only when that window holds every pin the snapshot has
  (so a Today tab torn off into a window of its own can't shrink it); a pin made, changed or removed updates
  it one pin at a time. Quitting still goes through Chromium's own startup list.
- Rules in `window_pins_policy.h` (`PlanPinSync`, `TemplateWindow`), tested in `sidebar_policy_smoke`
  (`WINDOW_PINS_SYNC_PASS`: windows in step get nothing, which is what ends the chatter between
  windows; add, update per field, loaded or unloaded, two copies in one window, removal of a
  placeholder or an open page, a last tab kept, which window a new one copies).
- Live in the QA build (throwaway QA profile, driven through an extension's `chrome.tabs`/`chrome.windows`
  because the screen was locked): a pin made in window A showed in window B within 1.5 s as an
  unloaded copy; B's row read "In another window · …" while A's page was loaded; unpinning in A closed B's
  placeholder and left B's other tab; a loaded copy stayed open as an ordinary tab.
- Not yet checked live (needs a foreground session): a rename, emoji, folder, Space or Favorite edit
  from the sidebar menus, the Dock icon and ⌘N with no window open, and a pin dragged between windows.
- Left: pin order across windows (a copy is added at the end of the pinned run, and a reorder in one
  window isn't copied), a 3–4 pane split's widths and "keep loaded" (those live in the window), a
  pin dragged out of a window into another isn't re-added to the window it left, and a pin an extension
  unpins (grouping pinned tabs) is removed from every window like any unpin.

Release builder, part 1: signing plan (port plan later backlog: release builder + signed updates, 2026-11-23),
`tools/release/sign_plan.py` and `release/signing-policy.json`: a built macOS app's code, ordered
for signing. It plans and never performs: no keychain, credential or identity is read, and the
protected release builder runs the plan (`--json`) or the `codesign` commands it prints
(`--entitlements-dir`) with its own identity.
- Finds every piece of code (nested apps, frameworks, XPC, extensions, libraries, tools; links never
  followed; a bundle is a bundle suffix in any case or a folder with `Contents/Info.plist`), orders
  them innermost first and the app last, and gives each hardened-runtime and what its policy rule
  gives (the rules match a path from the app's folder one name at a time). A bundle's own executable
  is skipped only when it is exactly the file its Info.plist names; any other code, a helper,
  tool, XPC service or extension the policy doesn't name at that place, an old framework version beside
  the current one, a disallowed entitlement, a policy without the hardened runtime, or a plan out of
  order stops it.
- Entitlements follow Chromium's (`chrome/app/*-entitlements.plist`): Renderer and GPU helpers
  `allow-jit`, the app camera, microphone, location and the Photos library; the sandbox-only ones
  are left out and listed. `web_app_shortcut_copier` is signed under `<bundle id>.web_app_shortcut_copier`.
- Tested in `tests/sign_plan_test.py` (15 tests, run in CI): the recorded real layout
  (`tests/fixtures/crescent-app-layout.json`) gives exactly 16 steps with their roles, entitlements and
  identifier; every place the first version skipped or over-matched stops it; the policy's entitlements
  equal Chromium's; runnable commands; the built app matches. On the development build the plan has 16
  steps; the tool signed nothing.
- Left (item 9): running the plan with a protected identity, notarization, stapling and the DMG, a
  signed-package render probe (including the software GPU path), the production performance preset,
  signed updates and the lite-tarball source.

Patch 0004 split (port plan later backlog: splitting patch 0004, 2026-11-23): the one patch of every
Crescent edit to upstream Chromium files (189 files, 11,277 lines) is now five, split by area
with each file in exactly one patch, so a Chromium rebase can go a part at a time and a part can
be reviewed alone. `tools/export-chromium-patches.py` does the split (`AREAS`; a path no area
claims stays in `0004`): `0004` the browser's own logic (tabs and the stash, sessions, browser
commands, toasts, startup), `0006` the views (`chrome/browser/ui/views`, `ui/views`), `0007`
macOS shell integration, `0008` browser services and features (extensions, search, downloads,
profiles, WebUI, components), `0009` the engine (`content`, `services`, blink, quarantine).
- Checked: the 189 per-file diffs are the same set before and after (the patches total the same
  96,985 lines with 0003 and 0005), no file is in two area patches (the two files `0001` also edits
  stay stacked on it), the whole stack reverse-applies to the checkout, and applying all patches in
  file-name order to the pristine files gives the checkout byte for byte. The export tool
  reports nothing to update.
- After review: the patches are checked and applied as one stack (`tools/patch_stream.py`,
  used by the exporter, `apply-chromium-patches.py` and the build manifest), by simulating it in a
  scratch copy of the files it touches before writing. A file in two patches, which checking each
  patch alone passes and a real apply would leave half done, and a patch file left over after an area
  is dropped (the exporter now removes it), are caught; a stacked hunk whose context reaches an
  earlier patch's lines, which `git apply a b` fails even though `a` then `b` applies, now works. 0007
  takes every macOS-only file by name wherever it lives (three sit under `ui/views`). Tested in
  `tests/patch_stream_test.py` (a clean stack, a partly applied one, a gap, a file in two patches,
  a stacked hunk that reaches the earlier one), run in CI. Earlier entries that say "patch 0004"
  mean the single patch before this split.
- Left (item 9): the lite-tarball source, the release builder and signed updates.

Theme editor, part 2 (port plan later backlog: theme editor tools, 2026-11-23), `crescent/theme_slots.h`
and `space_theme_editor.cc`: the Space theme editor (Space menu › Edit Theme Color…) shows presets
as what they look like and names the colours of the look.
- Preset tiles: each preset theme is a miniature of the sidebar it makes (its fill, texture and
  grain as choosing it would give, a selected tab in its accent drawn sharp at any scale), in
  the light or dark choice and texture the look being edited has, instead of a single colour
  dot. Five to a page (was seven); the chosen one is ringed. The backdrop is drawn again only
  when its look changes. Choosing a preset and its tile use one function, so a tile shows what
  choosing it makes.
- Colours in this look: the colours the Space is painted with (its tokens, as the window shows
  the preview, accessibility settings included), each named by what it paints: Sidebar (or
  Sidebar top and Sidebar bottom when they differ), Glow (only when the look paints one, shown as
  it appears over the sidebar's bottom, not as the raw colour), Accent, Selected tab and Page
  frame, with its exact `#rrggbb` (tooltip, screen readers). Pressing one shows its colour under
  the row. Only where applying that colour as the Space colour gives the slot back, which is
  Lumen's and Eclipse's accent, does it also go in the exact-colour field and Apply take focus
  (so ⌘Z still undoes the look, not the field's text); every other slot is derived from the
  Space colour (a sidebar from the first colour, an accent from a tint) and is shown to read
  only, so applying a sidebar colour can't ruin an accent. Nothing here changes the look by
  itself.
- The row keeps its chips while the look changes (their colours are updated in place, so a
  focused chip keeps focus and a drag builds no views) and is rebuilt only when the slots
  themselves change (a glow or a second sidebar colour appearing or going); it follows the
  system appearance changing while the editor is open.
- Tested in `theme_smoke` (`COLOUR_SLOTS_PASS`: every theme in light and dark, with no glow, a
  trace of one and a strong one: the exact slot names in order, each colour its token and
  opaque, only Lumen's and Eclipse's accent setting the Space colour; a glow shown blended over
  the sidebar's bottom and absent at none; the in-place versus rebuild rule).
- Checked live in the QA build: the editor opened with five preset mini-sidebar tiles and six
  named chips for an Afterglow Space (Glow shown as #3d2657, what the sidebar paints, not the raw
  #8d37e8); pressing Accent showed "Accent #735a99 · derived from the Space colour" and left the
  field alone; choosing Eclipse · Ice rebuilt the row to four chips (a one-colour sidebar), and
  its Accent put #7fd4ff in the field with "Apply makes it the Space colour".
- Left: naming the two colours of the colour field by what they paint on every theme (the chips
  show the result, not which handle made it).

Appearance, part 2 (port plan later backlog: Appearance expansion, 2026-11-23; the Crest study's
Appearance row), `crescent/tab_appearance.h`: Settings › Appearance gains a Sidebar section, per
Profile.
- Favorites per row (`crescent.appearance.favorite_columns`): 3, 4, 5 or 6 (4 as before); since 2026-12-21 only 3 or 4 (see the note at the top). The
  grid fits the number to the sidebar, never making a tile smaller than the vertical tab minimum,
  so 6 in a narrow sidebar shows fewer; a collapsed sidebar stays one per row. A stored value that
  isn't a choice is the default. A change lays out every window of the Profile at once (the
  folders panel in the pinned container watches the setting and invalidates the container).
- Dim tabs that aren't loaded (`crescent.appearance.dim_unloaded`, off by default): a pin kept
  unloaded, a tab put to sleep, and one restored without loading (an imported pin, a new
  window's copy) are drawn at 59%: their background, icon and title, Favorites tiles included.
  The selected tab never dims, and a pinned split view doesn't (its panes share one background).
  It is painted, not a layer opacity (the tab strip's animating layout resets layer opacity), so
  it holds through animations and drags. Turning it on or off refreshes the window's tabs. A tab
  is redrawn when it loads, is put to sleep or is stashed without being selected or deselected
  (Memory Saver, ⌘W on the open pin, a restored tab finishing its load), not only on selection,
  hover and theme changes.
- Hooks in patch 0004: `PinnedTabContainerView` (the columns), `TabView` (`crescent_alpha_`,
  dimming its background and title) and `TabIcon` (`SetCrescentAlpha`). Crescent's code:
  `FavoriteColumnsWanted` and `TabOpacity` (`folder_views.cc`).
- Tested in `theme_smoke` (`TAB_APPEARANCE_PASS`: the choices and anything else falling back to
  4, columns fitted to widths at the boundary (140 px holds four tiles, 139 three), never fewer
  than one, collapsed one, an unknown width as stored, what counts as not loaded, a split never,
  and the opacity only when asked, unloaded and not selected).
- Live in the QA build, on an imported Profile with seven Favorites and three pins (imported
  from a Crescent export file): the grid showed 4 + 3 by default and 6 + 1 after choosing 6 and
  restarting; choosing 3 in Settings with the window open made it 3 + 3 + 1 at once. With the
  dim setting on, the Favorites tiles and pin rows were drawn faded and the open tab was not;
  opening Pin 1 brightened it while Pin 2 and 3 stayed dim; turning the setting off restored
  every tile and row without a restart. ⌘W on the open Pin 1 left it "Unloaded" and dimmed at once.
  The first version used a layer opacity and didn't show
  at all (the layout manager reset it): the pixels of the same pin were identical with the
  setting on and off.
- Part 3 (2026-11-23): row size and spacing, the sidebar's edge, a live preview and a Reset on each row
  (`crescent/tab_appearance.h`, `settings_view.cc`, `folder_views.cc`, patches 0004 and 0006).
  - **Tab size** (Compact 30 pt, Default 34 pt as Arc's, Large 40 pt; pinned rows two points shorter) and **Tab spacing** (Tight
    0, Default 2, Roomy 6 pt between rows): one set of metrics (`SidebarRowHeight`, `SidebarRowGap`) that Chromium's vertical
    tab rows (`GetLayoutConstant(kVerticalTabHeight)`, the unpinned and group containers' gap) and Crescent's own folder and pin rows
    read, so a folder, a pin and a Today tab always line up. Read as a window starts and whenever a setting changes: the folder
    panel makes its rows again and every view of the window measures itself again, with no restart. Each window's panel remembers
    what its rows were built with, so every window of the Profile follows a change (not only the first to hear it), and the
    loose pins, folder blocks, Snoozed and Imported pages sections use the spacing too; a change that arrives while a menu,
    a folder preview or a drag is using a row waits until it ends. The metrics are one set for the app: the Profile of the window
    in front decides (a window applies its Profile's settings when it comes to the front), so a window of another Profile that is
    visible behind it keeps the sizes it was last laid out with until it is in front again. A window rebuilding its rows in the
    background builds them with its own Profile's metrics (`ScopedSidebarMetrics`, `TAB_APPEARANCE_PASS`).
  - **Sidebar on** Left or Right. On the right the sidebar's strip, its resize handle (on its left edge; dragging it left widens
    the sidebar), the floating card shown from the page's right edge, the page card's margin (now on its left) and the Prism
    corner pieces (not drawn) follow. Nothing on the left holds the traffic lights then, so the page starts below a band the
    height of the frame's own window controls (the traffic lights; a Windows or Linux window's caption buttons on the right push
    the strip down instead), and the strip's own top row no longer reserves room for them. A Chromium side panel is cut off at the
    strip's left edge, not its right. A right-to-left window already has the sidebar on the right, so Settings says so instead of
    offering the choice. Everything is gated on the setting, so the default layout is unchanged.
  - **Live preview** at the top of the Sidebar card: a small window drawn from the current choices (the edge, row height and
    spacing, the Favorites per row, a dimmed unloaded tab, the page frame), redrawn on every change and described to a screen
    reader. **Reset** appears at the end of an Appearance row (page frame, sidebar edge, tab size, tab spacing, Favorites per
    row, dimming, new tab page, Start Page content) when it isn't the default, and puts it back. Tight and Default spacing differ in
    the preview too. The page frame, Favorites per row, dimming, tab size, tab spacing and sidebar edge travel in Export Data and
    come back with Import (each within its choices: `APPEARANCE_EXPORT_PASS`).
  - Tested: `theme_smoke` (`TAB_APPEARANCE_PASS`: the three choices each, the metrics set once and the defaults restored),
    `sidebar_policy_smoke` (`FLOATING_SIDEBAR_PASS`: the card and the reveal strip mirrored). Live in the QA build: Large rows
    with Roomy spacing at start; "Reset Tab size" shrank the Today tabs and folder rows at once and "Reset Tab spacing"
    tightened them; Compact rows with Roomy spacing at 36 pt apart in both lists; the sidebar on the right with the page card,
    its traffic-light band and the header; the resize handle widening it to the left; the floating card sliding in from the
    right edge when the sidebar is hidden; "Reset Sidebar on" moving it to the left while the window was open.
  - Review fixes (Codex review of the branch): the side panel was clipped away entirely with the sidebar on the right; a second
    window of the Profile skipped the rebuild; spacing missed loose pins and top-level folders, and the Snoozed and Imported pages
    sections; imported-page rows kept the default height; a change arriving while a row was in use could destroy it; the choices
    were not exported; the right-to-left window offered a choice it ignored; the caption band assumed macOS. Live in the QA build:
    two windows of one Profile both went to Large rows when one Settings change was made (rows 46 pt apart in each).
  - Not checked: the preview's pixels (Settings' own page can't be scrolled by the test driver, so only its accessibility text was
    read), a Chromium side panel opened with the sidebar on the right (this build has no menu entry to open one; the clip is
    reasoned from the layout code), the Windows and Linux caption buttons, split view, full screen and the Library with the sidebar
    on the right, and dragging a tab from the page's right edge. The row font doesn't scale with the row height.

Visual import review, part 1 (port plan later backlog: visual import review, 2026-11-23; the Crest
study's spaces-look scan, 5.2), `crescent/import_review.h` (the rules, no UI) and
`crescent/import_review_view.cc`: before an import is saved, the person can see and untick what
comes. Until now the sheet imported every Space, folder and page of the selected Profiles.
- Each source Profile in the sheet has a "Review what comes…" button. It opens the Profile's
  Spaces as a tree of boxes (Favorites; each Space with its pins, folders and open tabs; Bookmarks)
  beside an "In Crescent" mini sidebar that shows the Space being looked at as it will be: its
  Favorites, pins with folders open, and Today. Unticking a Space, folder or page leaves it out;
  unticking a folder leaves out what it holds, and Favorites and bookmarks of a left-out first
  Space move to the first Space that comes. A Space lists up to 400 rows; the rest come with it
  and can be left out by their folder or Space. While a review is open the sheet's explanations
  fold away so the list has room.
- What stays behind is said in sentences, not issue codes ("2 Easels stay behind: Crescent has no
  Easels.", "1 pinned split view becomes a folder holding its pages: …", "Bookmarks in the
  browser's trash stay behind."): under the Profile list and in the review. With several Profiles
  each line starts with the Profile it is about. Encrypted-file notes keep their own text.
- Leaving things out is remembered. The saved library holds only what came, plus a `left_out`
  record (Space ids, item ids, bookmarks). The next import from the same source opens with those
  unticked and labelled "left out last time", pages the Space already has marked "already in this
  Space" and unticked (an open tab now pinned is not a duplicate), what an earlier import brought
  locked ("imported before", and "holds pages imported before" for a new folder it now sits in),
  and what the person removed in Crescent since stays removed, with what is new inside it.
  Importing without opening the review uses the same defaults. A left-out item ticked the next
  time comes; the import merges when the left-out record changed even if the source didn't.
  A Profile with nothing left to bring is skipped, said in the summary.
- For sources whose ids change at every reading (a browser's session tabs and groups) the record
  also holds a page's address and a folder's name, so left-out pages and folders are found again.
  A reading that lacks something left out before (a Space the browser skipped, a locked bookmark
  file) keeps it in the record. Bookmarks ticked on a re-import of a Profile that is already
  published are written to its bookmark bar (only the new ones; a folder the person has removed
  keeps what is new in it out). Page icons are stored only for what comes.
- Tested in `browser_import_smoke --review` (`IMPORT_REVIEW_PASS`: page keys, rows and their
  states, defaults, what comes with folders and Spaces, Favorites and bookmarks moving, the
  left-out record, a second import's locked rows, duplicates, left-out folders ticked again, removed
  rows, issue sentences; that the import keeps exactly the rows the review says come for 42 sets
  of choices; a folder holding an earlier import's folder; a new page inside a removed folder; a
  reading with new ids; a reading with gaps; a tab now pinned; an item moved into a left-out
  Space).
- Live in the QA build, on the throwaway QA profile, with a disposable Arc-shaped source of two
  Spaces:
  - The review opened with Work's tree and the mini sidebar. Unticking the Research folder greyed
    its pages and took them from the mini sidebar; unticking Home and Bookmarks followed. The
    import made a Profile with the Work Space only: Docs and the inert Settings page pinned, News
    in Today, no Research folder, no bookmarks.
  - After changing the source (a duplicate of Docs, a new page, a page in Research) the second
    review marked Work "imported before", Research and Bookmarks "left out last time" and unticked,
    Docs and Settings locked, "Docs again" "already in this Space" and unticked, Roadmap ticked.
    Ticking Research and importing added Research, its three pages and Roadmap (5 items); Docs
    again and Home stayed out. The Profile's sidebar showed Research, Docs and Roadmap pins.
  - Leaving out both Spaces of a new source skipped the Profile with that said in the summary.
  - A first import with Bookmarks unticked left the bookmark bar empty. On the second import the
    review marked Bookmarks "left out last time"; ticking it wrote the Shop folder with Store and
    Wiki to the Profile's bookmark bar, and the record then said bookmarks came.
- Left (later parts): a Space's look (icon and colour) per Space in the review; rows past a
  Space's first 400 can be left out only through their folder or Space.

Pins across windows, part 1 (port plan later backlog: per-window pins, 2026-11-22; the Crest
study's "Shared windows over one workspace", G2), `crescent/window_pins.h`: Chromium windows own their tabs, so a
pin lived only in the window it was made in, and a second window (⌘N) showed the Space's folders
but none of its pins.
- A window the person asks for (⌘N, File › New Window, ⌃⌘N) of a Profile with Spaces starts with
  unloaded copies of the pins and Favorites of the Profile's window with the most pins (the most
  recently used of equals): in order, with their Space, folder, name, emoji and split views, each
  loading when first opened, added in batches of 25 so a large library doesn't hold the window.
  Windows opened any other way (session restore, a dragged tab, Move Tab to New Window, links
  and pages, extensions) and private windows get none. The copies keep the pin's identity; from
  then on each window keeps its own pins: a copy's edits don't change an imported pin's import
  record while another window holds the pin, and Move Space to Profile moves each pin once.
- The startup list Chromium writes of every window's pins (used when the Profile doesn't continue
  where it left off) has each pin once, from the most recently used window, so copies don't
  repeat at the next launch.
- In the command bar, an unloaded copy of a pin that another window has open (from a typed match
  or the pinned rows) finds that page, which comes forward, instead of loading a second one.
- A filled window the person hasn't changed since (no tab opened, closed, moved or loaded there,
  no split view made, no copy edited), holding nothing but its Start Page and copies each also in
  another window, closes whole when the command bar over its Start Page (⌃⌘N, or typing on the
  page) switches to a page elsewhere, instead of loading a copy. The Recently Closed entry its
  close writes goes; entries from before stay. Any other window is left as it was.
- Tested in `sidebar_policy_smoke` (`WINDOW_PINS_POLICY_PASS`: each pin once, Space runs in
  order, the split views to rebuild).
- Live in the QA build, on the throwaway QA profile:
  - ⌘N and ⌃⌘N from a window with a loaded pin opened windows with an unloaded copy of it, in its
    Space and folders. Restored windows got no copies.
  - From a window holding the copy, the command bar search for the pin brought the window with
    the loaded original forward; the copy stayed unloaded.
  - A ⌃⌘N window switching to a page in another window through `@tabs` closed. History › Recently
    Closed listed the same entries as before.
  - With "Open the New Tab page" at startup, a quit with the pin in several windows wrote it once.
    The next launch opened one window holding it once.
  - After the second review: picking the copy from a ⌃⌘N bar's pinned rows went to the one window
    whose copy had loaded (not to restored tabs still waiting to load), and the window closed.
    A ⌘N window whose copy had been loaded and unloaded again stayed open when its Start Page's bar
    switched elsewhere. Move Space to Profile brought the pin, held by every window, across once.
- Left (later parts): keeping windows' pins in step after they open (a pin made, removed,
  renamed or moved in one window), marking a pin open in another window, keeping pins when
  every window of a Profile is closed; copies don't keep a pin's "keep loaded" choice or a 3–4
  pane split's widths (those live in the window).

Deceptive download names (port plan later backlog, 2026-11-22; the Crest security study, item 13):
`crescent/download_names.h`.
- Chromium already keeps control and format characters out of the name on disk (a right-to-left
  override in a suggested name becomes `_`). The Library, its downloads popover and the delete
  prompt also show every name without control or format characters (bidi embeddings, overrides,
  isolates and marks, zero-width spaces, soft hyphens, tags, the byte-order mark) or line and
  paragraph separators, read by code point; the joiners that shape Arabic, Indic and emoji text
  stay. A long name is shortened in the middle and breaks between characters rather than being
  cut, so its end, the real extension, stays in view (padding like `invoice.pdf⠀⠀⠀….dmg`
  can't hide `.dmg`).
- Media tiles and the Images, Videos and Documents filters go by the file's extension, not the
  type the server declared, so a program served as an image isn't shown as a picture.
- A file type Chromium allows on a user gesture (on macOS `.dmg`, `.jar`, `.command`, `.scpt`,
  …) whose declared type contradicts it (an image, PDF, audio, video or font; or text, for a
  binary type) is marked dangerous (`DownloadTargetDeterminer::GetDangerLevel`, patch 0004):
  no pass for a user gesture or a typed address, and a safe or unknown Safe Browsing verdict
  doesn't clear it. Chromium's download bubble holds it for the person to keep or discard.
  Scripts and property lists served as text (`.sh`, `.py`, `.webloc`, …) are honest and keep
  Chromium's usual rules. As in Chromium, a file the person chose in a Save dialog, a type set
  to open automatically, a trusted extension source or an enterprise policy decides instead,
  and under DownloadRestrictions that block dangerous files such a download is blocked. A server
  that sends `application/octet-stream` claims nothing, so this catches careless servers more
  than determined ones.
- Tested in `sidebar_policy_smoke` (`DOWNLOAD_NAMES_PASS`: an RLO name, every bidi control,
  invisible, separator and control characters, tags beyond the BMP, unpaired surrogates, emoji
  and joiners kept, middle elision keeping the extension and surrogate pairs whole, and which
  declared types contradict which files).
- Checked live in the QA build against a local test server, downloading into the scratch folder:
  "photo<RLO>gnp.txt" was saved and listed as `photo_gnp.txt`; a name padded with 120 blank
  braille characters before `.txt` was listed shortened in the middle with `.txt` in view;
  `archive.zip` served as `image/png` was listed under Downloads but not in Media; typed into
  the command bar, `setup.sh` served as `text/plain` was saved, `invoice.dmg` served as
  `application/pdf` was held (Chromium's bubble: "Unverified download blocked" before it was
  marked dangerous) and `tool.dmg` served as a disk image was saved.
- The Library row of a held download (2026-11-23, `HeldDownloadStatus`, `CanDiscardHeld` in `download_names.h`): the byte counts
  Chromium's plain status gives said nothing about the hold, so the row reads "Held · not saved until you choose Keep or Discard
  in the download bubble" (a finished one: "Held · choose Keep or Discard…"; one sent over an insecure connection says so; one
  reported as malicious: "Blocked · reported as unsafe…", never inviting a Keep). Its menu offers **Discard** for a held download;
  Keep stays in Chromium's own warned flow on purpose. Tested in `sidebar_policy_smoke` (`HELD_DOWNLOADS_PASS`) and live: the
  `invoice.dmg` served as `application/pdf` showed the status in the Library's Downloads list, and Discard removed it from the
  Library and from Download History. Left: a unit test in `download_target_determiner_unittest.cc`.
  Superseded 2026-11-29: `HeldDownloadStatus`, `CanDiscardHeld` and `HELD_DOWNLOADS_PASS` are gone; a held row now reads
  Chromium's popup text and offers its choices (`download_choices.h`, tested by `download_choices_smoke`; see the top notes).

Capture Page, part 1 (port plan later backlog, 2026-11-22): copy part or all of a page as an
image (`crescent/page_capture.h`, rules in `crescent/page_capture_policy.h`).
- Shift+Cmd+2 (File › Capture Area, "Capture Area" in the command bar) dims the page: drag an
  area (30 px or more each way) and it is copied to the clipboard, with a "Capture copied"
  notice. Escape, or Shift+Cmd+2 again, ends it without a capture; only one shows at a time
  (Shift+Cmd+2 in another tab, pane or window ends it and starts one there). Chromium's
  screenshot flow draws the overlay and hands back the area; the pixels come from the page's own
  surface (`CopyFromSurface`), not a screen grab, so no screen-recording permission is asked for
  and nothing over the page is captured. Chromium's screenshot bubble is no longer used. It
  works in popups, app windows and fullscreen too (popups have no notices: Chromium makes no
  toasts there).
- File › Copy Full-Page Capture (also in the command bar; no default shortcut, assignable)
  copies the whole document, below the fold too, through the DevTools protocol in process
  (`Page.getLayoutMetrics`, then `Page.captureScreenshot` with `captureBeyondViewport`). The
  page's size is taken in DIPs (CSS pixels times the browser zoom), so a zoomed page is
  captured whole. The bitmap stays within 16000 device pixels a side and 32 million in all (on
  a 2x display a 1280 px-wide page goes to 6250 px); a larger page is cut, and the notice gives
  the size. One runs per tab at a time, with no area capture over it. Chromium puts the page
  back (view size, scrollbars, whole-document recording) only when it replies, so once the
  screenshot is asked for this waits for the reply; if a navigation or a hung renderer loses
  it, after a minute (5 s once the page has changed) Crescent puts the view size and the page
  settings back itself before letting go. The PNG is decoded off the UI thread (the protocol
  reply is read on it). It needs DevTools to be allowed on the page
  (DeveloperToolsAvailability), and with a debugger already on the page (DevTools, an
  extension's) it says to detach it rather than reset its device emulation. Pages that scroll
  an inner element instead of the document, and the PDF viewer, give the visible part.
- Captures from a private window are marked off the record (kept on this Mac, out of clipboard
  history). The DisableScreenshots policy and enterprise screenshot protection on the page turn
  both off (checked again when the capture is delivered; with the tab gone by then, nothing is
  delivered).
- Test runs pass `--crescent-capture-dir=<folder>`: captures are saved there as `area-N.png` and
  `page-N.png` instead of going to the clipboard, so QA never replaces what was copied.
- Tested in `sidebar_policy_smoke` (`PAGE_CAPTURE_POLICY_PASS`: notice text, file names, the
  capture size within its limits at 1x, 1.5x, 2x and 3x, the content size at 80%, 125% and 150%
  zoom, the protocol messages, replies and events, and the screenshot data).
- Checked live in the QA build with a capture folder, on a 1x display (2x is covered by the
  size rules, not checked live): Shift+Cmd+2 dimmed the page and a 310 × 100 drag over a heading
  saved exactly that area, with "Capture saved"; a drag past the page's edge was kept to the
  page; Escape and a second Shift+Cmd+2 ended it with nothing saved; a private window's capture
  saved too. Copy Full-Page Capture from the File menu and from the command bar saved a 3000 px
  page whole (652 × 3000), cut a 20000 px page at 16000 px (filled to the end), saved nothing
  while another DevTools session was on the page, and worked again once it left. At 125% zoom
  it saved example.com whole (652 × 914 DIPs, down to "Learn more"; the CSS size, 522 × 731,
  would have cut it). With the page set to go to another site and hang when the capture
  resized it, the reply never came: the tab came back at its normal size and a capture there
  worked again.
- Portrait capture (built 2026-11-23): File › Capture in Portrait Mode (also in the command
  bar; no default shortcut, assignable) takes the same whole-page capture as Copy Full-Page
  Capture and puts it, 720 DIPs wide, on a card: the Space's own gradient (the two ends of its
  sidebar; a flat look such as Eclipse's black is pulled toward the Space's accent so the card
  is never plain), a 56 DIP margin, the page's corners rounded and a soft shadow under it. A
  display of 1.5x or more gets twice the pixels (1440 wide). It is saved through the system
  Save panel, as a sheet on the window, suggesting "<page title> portrait.png" in the folder Save
  As last used (the Downloads folder at first). The title is the page's when the capture started;
  it loses path characters and invisible or reordering characters, is kept to 60 characters, and a
  title Windows keeps for a device ("CON.example") gets an underscore. The card is never taller
  than 16000 pixels: a page that would make it taller is cut at the bottom, in its own
  proportions, and the notice says "(cut to W × H px)". Cancelling the panel does nothing. The
  file is written whole to a temporary file and moved over the chosen name (replacing a file can't
  leave it half written), the write finishes even if the browser is quitting, Finder tags typed in
  the panel are kept, and the page's screenshot protection is checked again when Save is pressed.
  One panel at a time ("Save the other capture first"). Rules in `crescent/page_capture_policy.h`
  (`PortraitLayoutFor`, `PortraitBackdropFor`) and `crescent/download_names.h` (`PortraitFileName`),
  the composite and the panel
  in `crescent/page_capture.cc` (the PNG is decoded, composed and encoded off the UI thread),
  command 2179, menu and command hooks in patches 0004 and 0007. A test run's capture folder
  receives `portrait-N.png` instead of the panel.
  - Tested in `sidebar_policy_smoke` (`PAGE_CAPTURE_POLICY_PASS`: layout at 1x, 1.5x, 2x, 3x,
    the cut and its exact edge, tiny and invalid sizes, the backdrop colours, file names
    including a bidi override and a pair of surrogates at the cut). Live in the QA build: the
    File menu item saved a card of 832 × 867 for a 720 px page (gradient, rounded page,
    shadow); a 20000 px page saved a card of 832 × 16000 whole at both ends; the Save panel
    opened as a sheet with the suggested name, Save wrote a valid PNG, Cancel left nothing and
    the app kept running.
- Left: Shift+Cmd+2 isn't shown next to File › Capture Area (a shifted digit doesn't match as
  a menu key equivalent; the global shortcut table handles it).

Keychain stops exit cleanly (port plan item 9, keychain resilience, 2026-11-22): when startup
can't choose the keychain item (`crescent/keychain_startup_mac.mm`), the process now ends at once
with the stop's result code (43–46), as Chromium does after its own resource-exhaustion dialog.
Returning the code took content's early exit from EarlyInitialization: the thread pool, fenced
until CreateThreads, was never shut down, and the fence lifted only after the main parts were
destroyed, so Chromium's code-sign clone task ran on its destroyed manager, with Local State's
last write, as the process exited. The crash lost the code: the keychain smoke failed
intermittently (2 of 3 runs). Ending at once runs neither: nothing is saved on a stop (records
are written directly; Local State gets the record only on success) and no clone is made. The
keychain smoke now also checks that a stop in a new folder leaves no Local State; it passed
11/11 six runs in a row, and choosing Quit in the stop dialog exited with 43 and created no
records.

Keyword search, part 1 (port plan later backlog, 2026-11-22): the command bar searches one engine
or scope at a time, as Chromium's omnibox does (`crescent/command_bar_scope.h`).
- Typing a search engine's keyword ("duckduckgo.com", or a custom one such as "yt"; cleaned as the
  omnibox cleans it, so "YT" or "www.duckduckgo.com" work) shows "Tab: Search DuckDuckGo" at the
  right of the field (not for the unedited address Cmd+L shows). Tab (also with text after the
  keyword, "yt cats", and ahead of a shown inline completion) enters it, and so does a space typed
  right after the exact keyword ("yt ", also the full-width space), as in the omnibox: with the
  caret at the end, not pasted, not mid-composition in an input method, not left by a deletion,
  and not when the omnibox's keyword space triggering is off. Then a pill names it, the field's
  placeholder says what it searches, and only keyword mode's results come up: the engine's
  suggestions and search, and history pages matching the keyword and text, as in the omnibox
  (Chromium's keyword mode: "<keyword> <text>" with `in_keyword_mode`, and only results marked
  `from_keyword`; the default engine's suggestions are left out). Only engines keyword mode can
  search with are offered (not inactive or URL-only ones).
- Scopes: "@" offers @history (not in private windows, as in Chromium), @bookmarks and @tabs
  (Chromium's starter pack, through its featured-search provider) and Crescent's own @spaces
  (Spaces and folders; with nothing typed, all of them; not in private windows, which have no
  Spaces) and @actions. Tab or Return on a scope row, or the scope and a space ("@tabs "), enters
  it. A tab @tabs finds in another window of the Profile is switched to there; switching away
  from a blank window's untouched Start Page closes it, as Chromium closes an orphaned New Tab
  page. AI scopes (@gemini, @aimode, @page) and "ask" engines are never offered; extension
  keywords aren't entered.
- Backspace in an empty field leaves the pill and puts the keyword back; Escape leaves it and
  keeps the text (a second Escape closes the bar). Outside a pill, "yt cats" with Return searches
  the default engine: exact keyword matches are off, as in the omnibox, which also keeps
  Chromium's controller from refusing a duplicate "@tabs" match.
- Settings › Profiles › "Show Google's Web results, without AI Overviews" (off by default,
  carried by Crescent's export): Google searches started from the bar open the Web results
  (`udm=14`), unless the address already names a results kind (`udm=` or `tbm=`).
- Tested in `command_bar_smoke` (`COMMAND_BAR_SCOPE_PASS`: the keyword split (also at a full-width
  space), scope labels, and
  which Google addresses get `udm=14` and which don't: other kinds, no query, Maps, look-alike
  hosts).
- Checked live in the QA build: "@" listed @history, @bookmarks, @tabs, @spaces and @actions; Tab
  on @spaces listed every other Space and the folders, "tr" narrowed to Travel, Backspace on an
  empty field left it with "@spaces" back; "duckduckgo.com" + Tab gave a "Search DuckDuckGo" pill
  with DuckDuckGo results for "cats"; "@tabs" + space then "example" found only the open Example
  Domain tab; with the setting on, a Google search from the bar opened with `udm=14`. After
  review: "duckduckgo.com" + space entered the pill and "DuckDuckGo.COM" + space didn't (Tab
  did); a space replacing a selected last letter entered it, Backspace back to "duckduckgo.com "
  didn't; with a test "exa" engine, Tab over the inline completion "example.com" entered "Search
  Exa Test"; Cmd+L on http://exa/ showed no hint and Tab left it alone; @tabs switched to a tab
  in another window, also from a Ctrl+Cmd+N blank window, which then closed; a private window
  offered no @history.
- Left: options for other providers (DuckDuckGo/Brave "no AI", SafeSearch), a default engine for
  private windows, custom providers with several shortcuts.

Export and re-import, part 2 (port plan later backlog, 2026-11-22): Export Bookmarks, and pins
an import hasn't made yet in both exports.
- Settings › Advanced › Export Bookmarks… saves a bookmarks file in the Netscape format every
  browser imports (`ExportBookmarksHtml`, `crescent/crescent_export.h`): Favorites first, then
  each Space as a folder holding its sidebar folders and pinned pages in the sidebar's order
  (the same placement rules as the import: before the pin it sat before, else its row, else the
  top of a Space or after a folder's own pins). A pin every window shows is written once, a
  renamed pin under its name, every text escaped (a line break becomes a space, since
  Chromium's importer reads an entry from one line); open tabs aren't bookmarks; a folder a
  cycle left out still comes, at its Space; a pin of a Space the registry doesn't list goes to
  the first Space, as the import does.
- Both exports (data and bookmarks) now also list the imported pins not made yet (their Space
  hasn't been opened, so they aren't tabs), from the Profile's imported library, with their
  Space, folder, name and Favorite flag, a pinned split view's panes as a split view. The library
  is read for this only when some pins are waiting.
- Tested in `settings_actions_smoke` (`CRESCENT_BOOKMARKS_PASS`: order of Favorites, Spaces,
  folders among pins and nested folders, renamed pins, escaping and line breaks, a pin once
  across windows, a pin of an unknown Space, drafts and open tabs left out, a cycle's folder
  kept).
- Checked live in the QA build: from a Profile imported from an export (Favorites, a pin in a
  folder, pins in two Spaces never opened), Export Bookmarks wrote Favorites, each Space with its
  nested folders, and all four pins, including the two the import hadn't made yet.

Export and re-import, part 1 (port plan later backlog, 2026-11-22): Crescent reads its own export
back.
- Export (Settings › Advanced › Export Data…) writes `crescent-local-export/v2`: v1's Spaces,
  folders, settings and tabs, plus an export id for the Profile (`crescent.export_id`, made on
  its first export), each tab's own id, each pin's Favorite flag, and the Profile's theme (which
  theme, every theme's options, Prism's colour mode).
- Import: the import sheet (Settings › General › Import from Browser…) has a "Crescent" source
  that takes one file (an open-file panel, "Choose export file…"). The file travels to the
  sandboxed parser encoded and is read there; the parser turns it into the same library other
  browsers' imports make (`browser_import.cc`, `CrescentExportReader`), so review, the new
  Profile, re-import and lazy pins work as they do for Arc:
  - Spaces with their icons, colours and own looks (a look is kept only if it reads as a valid
    look); drafts aren't Spaces.
  - Sidebar folders, nested, in their places among the pins (the pin each sat before, else its
    row, a split view being one row; one with neither sits where Crescent shows it: at the top
    of a Space, after a folder's own pins), open or closed as they were (a folder never closed
    is open), even when empty. A folder that is its own ancestor sits at the Space, and pins
    whose folder can't be made sit at their Space rather than being lost.
  - Pinned pages with their names and emoji, once however many windows show them; Favorites;
    pinned split views stay split views (layout and ratio). Open tabs come across as the
    Profile's imported pages. Local `file:` pages are kept but can't be opened.
  - Pages are known by their own id (v2), else by a hash of what they are and which copy in
    their window (v1; a long address is fine), never by where they were, so a newer export's
    pages pair with the ones an earlier import made, and the same page pinned twice in a window
    stays two pins.
  - The new Profile gets the export's theme and Crescent's settings (each known setting with
    the right type and a value Settings offers; link routes, which name old Space ids, aren't
    restored), instead of the Afterglow colour other browsers' imports set. The parser passes on
    only the theme as theme settings and Crescent's own short settings, and the copy isn't kept
    in the Profile after it is applied.
  - Importing a newer export of the same Profile, from any folder, updates the Profile the first
    import made: new Spaces and folders are added. A v1 export, which has no id, is told apart
    by its file.
- For every source: an import records the folders it wrote (`made_folders` on the stored
  library), and a re-import doesn't bring back one the person has removed since; a folder an
  earlier update couldn't write (a limit) can still come later.
- Tested: `browser_import_smoke --crescent-export` (`CRESCENT_EXPORT_IMPORT_PASS`, in
  `tools/test-browser-import.py`: capture, decode and normalize of a sample export, Spaces and
  valid looks, nested and empty folders, a folder's place among pins and its open state, pins
  once across windows, emoji, Favorites, split layout, open and inert pages, settings and theme
  cleaned, a newer export with a new first pin pairing every page, v1 pins by copy, identity
  across files, other schemas, not-JSON, empty files and folders refused) and `settings_actions_smoke` (`CRESCENT_EXPORT_PASS`: export id,
  theme round trip with every theme's options and the colour mode, settings by type and value,
  managed settings left alone).
- Checked live in the QA build: an export from the QA Profile (Afterglow, a Space with its own
  look, six nested folders, every tab with its id) imported as a new Profile ("Fresh Import",
  15 items) with its Spaces, icons, the Space's look, the Afterglow theme and all six folders,
  nested and open as they were; the copy of the theme and settings wasn't kept, and the six
  written folders were recorded. Before the review fixes, a re-import with a newer parser
  updated an earlier imported Profile ("0 new Profiles").
- Left: a bookmarks HTML export; the Archive in the export.

Theme editor tools (port plan later backlog, 2026-11-22): the Space theme editor (Space menu ›
Edit Theme Color…) gains Undo, Shuffle and a way back to the Profile's theme.
- Undo (the button at the top, or ⌘Z, Ctrl+Z elsewhere, in the editor): up to 40 steps back. A
  drag on the colour field, the intensity slider or the grain dial is one step, and so are
  arrow-key steps on one control less than 0.8 s apart; a press that changes nothing isn't a
  step (and doesn't make the Space keep its own look). A step can go back to the Space following
  the Profile's theme, and puts back the Space's own colours as they were then (its footer and
  Library colour, and the colours an Afterglow Profile theme shows it in), so an imported Arc
  colour survives Shuffle and Undo. Steps that would change nothing are skipped. ⌘Z in the
  exact-colour field undoes typing there only (the editor's own updates to it aren't typing).
  Undo lasts while the editor is open.
- Shuffle: a new look in one Undo step, in the same theme and light or dark choice (Prism, which
  has no colours to choose, becomes Afterglow, as picking a colour does): one colour from the
  colour field, or for Afterglow more often two a little round the wheel, a texture, intensity
  and grain. Text stays readable on any of them (the themes' contrast rules). The editor
  announces the new look to screen readers.
- Use Profile theme in the editor is disabled while the Space already follows the Profile's
  theme, and is itself an Undo step. The Space keeps the colours it has then (its footer and
  Library colour), whether or not the last change was saved yet; Undo puts back earlier ones. If
  a save fails (the registry became unwritable), the editor shows what is stored. The Space menu shows Use Profile Theme while the Space keeps
  its own look.
- `crescent/look_history.h` holds the history, the Space colours a step keeps and Shuffle;
  tested in `theme_smoke` (`LOOK_HISTORY_PASS`: drags and quick keys as one step, other controls
  and one-off changes as their own, Undo order, the 40-step limit, colours written back on Undo
  and kept by preset looks, the colour field's colours, Shuffle staying in its theme and scheme
  across 200 seeds, and every theme's shuffled looks passing the token contrast checks, light
  and dark).
- Checked live in the QA build: Shuffle changed the Space and enabled Undo; Use Profile theme then
  ⌘Z brought the Space's own look back; three quick arrow steps and a mouse drag on Intensity each
  undid in one step; ⌘Z in the exact-colour field left the look alone and the field's text as
  it was; the Space menu's Use Profile Theme returned the Space to the Profile's theme and left
  the menu.
- Left: preview tiles for presets; colour slots named by what they paint.

Appearance, part 1 (port plan later backlog, 2026-11-22): Settings › Appearance gains a Page
section.
- Page frame, per Profile (`crescent.appearance.page_frame`): Rounded card (the theme's margin
  and corners, as before), Square card (the same margin, no corners) or Edge to edge (no
  margin, no corners: the page meets the sidebar square, without Chromium's corner pieces or an
  outline). Every theme sets the page in a card in windows with the expanded sidebar (with tabs
  on top or a collapsed sidebar there is no card); Split View keeps its own pane gaps and
  corners. A change relays out every window of the Profile, private windows included. The
  note under it says where to drag the window from once the margin is gone (the sidebar, and
  the top of the page while that setting is on).
- Default page zoom: Chromium's preset steps from 67% to 200%, exactly (67% is 2/3), so ⌘+ and
  ⌘− step on from the default without an extra stop. It is kept where Chromium keeps it (the
  Profile's default zoom level), so a site's own zoom still wins. A default set elsewhere
  (chrome://settings) is listed as it is, and the list follows a change made elsewhere while
  Settings is open.
- `crescent/page_frame.h` holds the choices; tested in `theme_smoke` (`PAGE_FRAME_PASS`: the
  margin and corners for each frame, unknown values falling back to the card, the zoom steps
  and a default that isn't one of them). `ThemeFramesContent` (theme_apply.cc) keeps
  Chromium's content corners off for a framed page, margin or not.
- Checked live in the QA build (Afterglow): Edge to edge ran the page to the window's edges,
  Square card kept the margin with square corners, Rounded card brought the corners back, and
  a new page opened at 125% after choosing it (`devicePixelRatio` 1.25 on a 1× display).
- Not exported with organization settings, like the theme itself; round-trip export is its own
  backlog item.

Onboarding completion summary (port plan later backlog, 2026-11-22): the last onboarding step
is now "Ready". Above the shortcuts it lists what setup did:
- the look (the browser's theme; Spectrum or Mono for Prism; sidebar or tabs on top);
- the Profile's Spaces with their icons (four, then "and N more");
- the import, for each source still chosen whose sheet opened: Profiles imported, so far, or
  not imported yet, read again when the step opens since an import can finish after its
  step; or "Nothing imported" (with where to import later when the importer is available);
- third-party cookies; website notifications (sites ask first, may ask, or can't ask, from
  the switch and the Profile's notification default);
- the default browser, once step 7 has checked: is, isn't, or waiting for the system's
  confirmation, updated when the answer arrives; left out if it couldn't be checked;
- on a first run, that Getting Started opens next.
The other lines come from the browser's state as last fetched by the page. Tested in the
onboarding QA (95 checks, 3 new, including a reopened Profile not being told about Getting
Started).

Onboarding Spaces step (port plan later backlog, 2026-11-22): onboarding gains a sixth
step, Spaces, between Look and Your rules (eight steps now).
- It lists the Profile's Spaces with their icons, read again when the step opens (an import or
  another window may have added some). An empty registry is listed as the first Space the
  toolbar's Spaces button would make ("Home"); a Space still being drafted in a Create Space
  panel isn't listed or counted as a taken name.
- The person adds Spaces from suggestions (🏠 Personal, 💼 Work, 🧪 Projects, 📚 Learning,
  ✈️ Travel, 🚀 Side project) or names their own with one of ten icons, and can take one back
  (×) before going on. A name already listed (ASCII letters in any case) is refused with a note
  and stays in the field to fix; up to eight are added at a time (then only adding stops, and
  Next still goes on). A name typed but not added yet is added by Next too.
- Next adds them in one write to the workspace registry (`AddOnboardingSpaces`,
  `crescent/onboarding_spaces.h`: all or nothing, names normalized as Create Space does, icons
  checked as Space icons) and refreshes the window's Spaces. A name the Profile already had
  by then is skipped and the step says so and stays. A managed registry, a private or Guest
  window, or a registry this build can't read hides the controls and says why; a full
  registry or an invalid name keeps the step with a note. Next, Back and the add controls wait
  while the Spaces are added.
- Keyboard and screen readers: notes are a live status, Spaces waiting to be added say so,
  focus moves to the next suggestion (or the name field, or Next at the limit) after adding
  one, and Enter on an icon adds the named Space.
- Tested: `settings_actions_smoke` (`ONBOARDING_SPACES_PASS`: order, icons, skipped names,
  drafts, an invalid name or icon, too many at once and a full registry, nothing written on
  error) and the onboarding QA (92 checks, 7 new:
  the step, a suggestion and a named Space waiting, an added suggestion leaving the
  suggestions, × taking one back, a duplicate refused and kept in the field, Next adding them
  with a typed name, and all three saved in the Profile's registry after quitting).
- Checked live in the QA build: adding ✈️ Travel from the step put it in every window's Space
  switcher.

Getting Started (port plan later backlog, 2026-11-22): a Getting Started tab
(`chrome://crescent-welcome/guide`, served by the onboarding page) teaches Crescent with a
practice window that never touches the Profile's own tabs.
- Three chapters:
  - Tabs and folders: Favorites, pinning, folders and nested folders, and Today tabs with Clear
    and Archive. Each lesson's button acts on a practice sidebar (Favorites, pins above the line,
    Today tabs below it, a Clear control on the line, an Archive count), and "Reset practice" puts
    it back.
  - Find anything: a practice command bar finds practice tabs by name (Switch to Tab) or offers
    a search, with arrow keys and Return. It only redraws its suggestions while typing, so an
    input method's composition isn't interrupted.
  - Split View and Peek: Split right and Close pane on a practice page (panes work from the
    keyboard too), and Shift-click or Shift-Return on its link opens a practice Peek. Escape or
    Close closes it; Open as Tab makes it a Today tab beside its source, or at the top of Today
    when the source is pinned, as in Crescent.
- The lessons name Crescent's real controls (Tab › Add or Remove Favorite; New Folder in the
  sidebar's + menu or the Space menu). The shortcuts it quotes are the current bindings, as
  Settings › Shortcuts shows them; ⌃Tab and Peek appear only while those settings are on, and
  the Today lesson quotes the Profile's "Archive tabs after" interval as Settings words it.
- Keyboard and screen readers: redrawing keeps focus on the control that acted (or the new
  lesson's title on Back and Next), a Peek takes focus and gives it back to its link, and each
  practice result is announced. Rings stay visible on the cut-corner controls.
- It opens when onboarding ends the first time ("Open Crescent" goes on to it; a later run of
  onboarding ends on a new tab, as before), from the command bar's "Getting Started" action
  (also "tutorial", "guide"), and from Settings (General and Appearance). An open Getting Started
  tab is switched to instead of opening another; the welcome page is found apart from it, by
  the file its address serves.
- Tested in the onboarding QA (85 checks, 16 new): finishing goes on to it, the four tab
  lessons' actions, Clear and Reset, focus staying on the acting button and Next focusing the
  new lesson, the practice bar's search and Return, Split right, a Peek taking focus and giving
  it back on Escape, and Open as Tab.
- Checked live in the QA build: the command bar's "Getting Started" action opened it, running it
  again switched to the same tab, and Settings › General › Getting Started… did too.

Getting Started, a fourth chapter (2026-11-23): "In your sidebar" follows the person's own
sidebar instead of the practice window.
- Six items tick by themselves: add a Favorite, pin a tab, put a pin in a folder, nest a folder,
  open a split view, make a second Space. Each says how in Crescent's own words (the + menu,
  Move Folder… in a folder's ⋯ menu, the pin and split-right shortcuts as bound now) and shows its
  count underneath ("2 pinned tabs", "6 folders, 1 pin inside").
- The browser counts (`getLiveFacts`, `onboarding_ui.cc`): the window's Favorites, pinned tabs that
  aren't Favorites, pins held in a folder, tabs shown in a split, plus the Profile's folders, nested
  folders and Spaces. Only numbers reach the page: no names or addresses. The page asks every 1.5
  seconds while the chapter is open and visible, and again when the tab or window comes back to the
  front; leaving the chapter stops it.
- A tick stays for the visit once earned (moving your only pin to the Favorites doesn't take the pin
  item back); the counts stay live. Entering the chapter again starts from what is real. A newly done
  item is announced ("Done: Pin a tab."). The practice window is hidden in this chapter and nothing
  here changes the sidebar.
- Review fixes (Codex review of the chapter): folder counts and the folder items follow the sidebar's own availability (a
  normal window of a Profile with valid, writable folder records; otherwise "Folders aren't available in this window.");
  a window with tabs on top gets a note saying the controls aren't there and how to bring the sidebar back; the list is
  updated in place so a selection inside it survives a poll; the lessons say to select a tab below the line before New Split
  and to make a second folder before nesting; the split count reads "N tabs in split views"; Tab › Add or Remove Favorite is
  offered on macOS only.
- Tested: onboarding QA now 127 checks (22 new): the browser's answer for a fresh Profile (no
  Favorites, pins, folders or splits; the Spaces added in onboarding tick the Space item), the six
  ticks and status lines from set counts, the announcement, all six done, ticks kept while counts
  update, polling stopping and starting with the chapter.
- Checked live in the QA build with a real pin (⌘D), Favorite (Tab › Add or Remove Favorite), a tab
  moved into a folder with Move to…, and a split view from the tab menu: each ticked its item and
  was announced, with the guide tab in the background in between.
- Known limits: the Getting Started tab counts like any other tab if it is pinned or a Favorite;
  folders and nesting are counted across the Profile's Spaces, not the active one, and splits and
  pins across the window's Spaces; a hidden guide tab doesn't ask, so its list catches up when it
  is shown again; drag and drop wasn't driven in the live check (the driver's synthetic drag acted
  as a click), which is why every item also names a menu route.

Start Page (port plan later backlog, 2026-11-22): a new tab shows Crescent's Start Page
(`chrome://crescent-start/`), not Chromium's New Tab Page.
- What it shows:
  - The tab's Space look: the sidebar's fill, top to bottom.
  - The Crescent mark, and the Space's name when the Profile has more than one Space.
  - A "Search or Enter URL…" field, drawn where the command bar's field sits and as wide. The bar
    and the page share the geometry (`kCommandBarCenterFraction` and the sizes in
    `crescent/start_page_policy.h`).
- What it does:
  - Clicking the field opens the command bar for that tab. When the theme hides the toolbar (the
    sidebar layout), the page has the keyboard, so typing anywhere on it opens the bar with the
    typed character in it. Keys typed before the bar has the keyboard are added to it. With the
    toolbar shown, the address field has the keyboard, as in Chromium.
  - ⌘V on the page opens the bar with the pasted text on one line (at most 2,048 characters).
  - An input method's or an accent key's first press opens the bar empty. With no text field on
    the page, macOS doesn't start an input method or an accent there: the first key of an input
    method can arrive as a plain letter, and an accent key's accent is lost (Option-E, E gives
    "e"). Clicking the field first avoids both.
  - Pasted text is cleaned as the address bar cleans a paste and isn't completed inline.
  - Enter on what was typed opens the page in that tab, instead of leaving an empty tab behind.
    Esc leaves the Start Page. Switching to another tab from the bar leaves it open.
- Private and Guest windows show it too, with a short note on what they don't keep.
- The page follows the theme, light or dark, and the Space. Its text keeps 4.5:1 contrast over the
  whole page in every theme, preset and scheme, and the field's focus ring 3:1, falling back to
  white or black where a theme's colour falls short (`StartPageReadable`, tested in
  `sidebar_policy_smoke`, `START_PAGE_PASS`). Its contents stay hidden until the Space's colours
  arrive; until then the background uses defaults for the system's light or dark setting.
- An extension's (`chrome_url_overrides`) or a policy's (`NewTabPageLocation`) new tab page
  still replaces it, since those rewrites run first. `--crescent-stock-new-tab-page` shows
  Chromium's page instead.
- Patch 0004:
  - `chrome/browser/search/search.cc` makes the Start Page every Profile's new tab URL. It shows
    as `chrome://newtab` in private windows too.
  - `BrowserWebContentsDelegate::ShouldFocusLocationBarByDefault` gives a new tab's keyboard to
    the page when the theme hides the toolbar. Before, Chromium focused the hidden address field,
    so typing in a new window went nowhere.
- Checked live in the QA build:
  - A new window showed the Start Page in the Afterglow Space look, with the mark and "Alpha".
  - A click on the field opened the bar within 5 px of the field. "example.org" and Return
    opened the site in that tab; the tab count didn't change.
  - Typing "w" in a fresh window opened the bar with it; after Esc, typing "e" opened it again.
  - A private window showed the note, and typing there opened the bar.
  - Switching the Profile to Lumen turned the open Start Page light, with a dark title.
  - With a test extension that overrides the new tab page, a new window showed the extension's
    page.
- Not changed: a New Tab Page tab saved by an earlier build reopens as Chromium's page
  (`chrome://new-tab-page/`) until it is closed or navigated.

Dragging the window from the top of the page (2026-11-22; removed 2026-11-28, when the page bars replaced it):
- "Allow window dragging from the top of webpages" (Settings › General) is now on by default on
  macOS. Windows and Linux take every click on a draggable point, so there it stays opt-in, and
  Settings says clicks there go to the window. While the theme hides the toolbar, the top 8 px
  of a website, and now of the Start Page, move the window. It reads the address of the page
  under the pointer (any pane of a split), so an extension's new tab page keeps its clicks, and
  so does anything drawn over the page (Peek, the floating sidebar) and the scrollbar. It stays
  off in full screen, and can be turned off.
- Only a plain left-button drag moves the window there. On macOS a draggable point over an
  embedded page reports a new hit-test result, `kDraggableSubView` (patch 0004,
  `native_widget_ns_window_host.mojom`, `NativeWidgetMacNSWindowHost::GetHitTestResult`).
  For it, scrolling, pinch, smart zoom, swipes, rotation, Look Up, and right, middle and
  Control clicks reach the page (`bridged_content_view.mm`, an explicit list), so a page's top
  strip keeps its context menu and scrolling. Mouse moves don't, so the page shows no hover
  there for a click it won't get. Draggable points over Crescent's own views (the sidebar, infobars)
  behave as before.
- An installed web app's `app-region: drag` area is over its page too, so the same listed events
  reach the app's page there; a right-click shows the page's menu, not the window's.
- An infobar at the top of the page ("Keep Crescent in your Dock", the default-browser bar, and
  the like) drags the window from its background, text and icon. Its buttons, links and close
  button keep their clicks (`IsInfoBarDragPoint`, matching any `InfoBarView` subclass).
- Checked live in the QA build:
  - Dragging the automation infobar's background moved the window by (−40, +30), and dragging
    its text moved it by (+40, −20). Its close button still closed it.
  - Dragging 4 px into example.org moved the window by (−40, +30). The same on the Start Page
    moved it by (−40, −20).
  - On a local http page, with the pointer 3 px into the page: a right-click and a Control-click
    both fired the page's `contextmenu`, a scroll moved the page from 0 to 400, and a left drag
    still moved the window. Moving the pointer along the strip while scrolling delivered no
    `mousemove` to the page there.
  - The window margin above the page card still drags, as before.
  - Not checked live: a right-click on an empty gap of the floating sidebar card (it didn't
    appear from a scripted hover).

Default browser in Settings (2026-11-22): Settings › General starts with a Default browser card.
- It says whether Crescent is the system's default browser. When it isn't, Make Default asks the
  system: macOS shows its own confirmation dialog, Windows opens its Settings page for default
  apps, and Linux sets it through xdg-settings (Chromium's shell integration,
  `DefaultBrowserWorker`). Each system gets its own line under the title.
- A policy that turns the setting off (`DefaultBrowserSettingEnabled` = false, managed) leaves no
  button and says the organization manages it. A build or system that can't change it says
  where to choose Crescent instead (System Settings › Desktop & Dock on macOS, Default apps on
  Windows, the desktop's default applications settings on Linux).
- macOS returns from Make Default before the person answers its dialog. So the card says to
  choose Crescent in the dialog and checks again every second, and when the Settings window
  becomes active again. Two minutes after the request, or three seconds after the person comes
  back to the window, it says the default didn't change; on macOS it keeps checking until the
  two minutes are up, so a late answer still shows. Linux reports the final answer itself.
  Windows reports once the choice changes in its Settings or after Chromium's two-minute wait
  (closing Settings doesn't count), so the card checks too. Coming back to Settings also picks
  up a change made in System Settings.
- Screen readers hear the new status when it changes. Make Default closes Chromium's own
  "isn't your default browser" prompt, and becoming the default resets it, as Chromium's
  Settings page does.
- The welcome page's default-browser switch uses the same status, worded for a switch rather
  than a button, and updates when macOS answers (`crescent/default_browser.h`; wording and the wait in
  `crescent/default_browser_policy.h`, tested in `settings_actions_smoke`,
  `DEFAULT_BROWSER_ROW_PASS`).

Now Playing, part 4 (port plan backlog item 7, 2026-11-22): seeking, muted pages, covered windows.
- A seek bar under the card's title for media with a known length that the page lets Crescent
  seek (the media session's "seekto"; Chromium offers it for any pausable, non-live player).
  It shows how far the media has played and moves on while it plays (about a pixel a step,
  `NowPlayingProgressInterval`). Click or drag it to seek (on release), or focus it and use the
  arrow keys (a tenth of the length a step). It thickens with a knob under the pointer or focus.
  For screen readers it is a slider named "Position" whose value reads "1:05 of 3:45"; moving on
  by itself fires no accessibility events. The title and subtitle move up 4 px to make room; the
  card's height doesn't change. Pressing the knob without moving doesn't seek; a drag that loses
  the mouse, whose card switches tabs, or whose bar is hidden ends without seeking. Once a tab's
  card has the bar it keeps it through a gap between tracks (up to ten seconds) while the tab
  stays on the site; meanwhile it doesn't seek, looks inactive, and a key or VoiceOver action
  puts the knob back. Live media lets go of it. The bar stops moving on while its window
  is minimized and starts again when it comes back.
- A page muted before it started playing now has Pause too. Patch 0004 used to keep a muted
  tab's players only when it was muted while playing; now a muted tab always keeps them, and
  players that start while it is muted join (`MediaSessionController::IsMediaSessionNeeded`).
  Its session is still left out as the active one (media keys, macOS Now Playing) while muted,
  now read from the tab's mute directly. The upstream unit and browser tests are updated. Its
  players still ask for audio focus, which macOS, Windows and Linux don't enforce; ChromeOS and
  Android do, and Crescent doesn't build for them.
- A page in a window behind others gets a card in the Profile's other windows once more than
  half of it is covered (`kNowPlayingShownFraction`). macOS only reports a window as hidden when
  it is minimized or fully covered. For a page in a window that isn't the key window, the
  tracker reads the frames of the windows in front of it, of any app (`WindowsAbove`,
  `crescent/now_playing_mac.mm`: bounds, layer, opacity and owner only, no titles or contents),
  leaves out the window's own child windows and display-sized windows of apps that aren't
  regular apps (overlays, usually transparent, which macOS doesn't count either), and samples
  the page on a 16 by 16 grid (`UncoveredFraction`). Windows can move without telling Crescent,
  so this is measured again every second while such a page could have a card, only on macOS
  and only while the Profile has another window. Other systems keep the previous behavior.
- Checked live in the QA build:
  - seek bar: the tone's bar moved on while it played; a click at three quarters moved it to
    0.76 and it played on from there; dragging to the middle gave 0.51; under the pointer it
    thickened and showed its knob;
  - muted before playing: muted from the card, reloaded and played again, the card had Pause;
    Pause paused the page, still muted;
  - media keys: with an audible track and a newer muted tone both playing, one play/pause key
    paused the track and left the tone playing; a second key resumed the track;
  - covered windows: with the track's window 61% covered by the key window, that window showed
    the track's card within a second; resizing it to cover 7% took the card away; dragging the
    covering window over the track and back did the same;
  - more than three playing tabs: five playing pages showed the three newest; closing the top
    card brought in the next (the track, resumed after the muted tone started);
  - Profile teardown: removing a second Profile whose window showed a card closed its windows
    with no crash, and the other Profile's card still paused and played; quitting with cards in
    two windows, and with Settings open, took about a second with no dump;
  - focus: pressing the card's Pause through accessibility left the same element, at the same
    place, now named Play (and back), so VoiceOver stays on it. Moving keyboard focus to the
    card needs macOS's Full Keyboard Access, which is a system setting and wasn't changed.
- Not built: a progress bar for media the page never lets Crescent seek (a tab whose page
  stops allowing it keeps its bar as progress only), and covered-window checks on Windows and
  Linux.

Now Playing, part 3 (port plan backlog item 7, 2026-11-19): several cards, from every window.
- Up to three cards (`kMaxNowPlayingCards`), from any window of the Profile, so a page playing
  in one window can be paused, skipped or closed from another. Closing a card, or pausing from
  one, counts in every window.
- Which pages get a card: `RankNowPlaying` (as before: playing beats paused, media that can be
  paused beats other sound, then the newest start). Where they sit: `StackNowPlaying`. Shown
  cards keep their places and order while their tabs still qualify, so pausing or playing one,
  or a gap between tracks, never moves it, and a second click lands on the same card. New
  playback (a tab that starts playing off screen, or that you leave while it plays, and didn't
  qualify in the last ten seconds) takes a free place at the bottom, else the place of the
  lowest ranked paused card, else of the playing card that started first. Other free places
  go to the best of the rest, oldest start first, at the bottom next to the Space bar.
- No card for a page you can see: a tab whose page shows in a window, or the front tab, or a
  page of the front split, of the card's own window. macOS counts a window as shown unless it
  is minimized or fully covered, so a page in a partly covered window gets no card elsewhere;
  a page playing in a minimized window gets a card in the other windows.
- A paused page keeps its card when it was paused while you weren't looking at it: not the
  front tab (or a page of the front split) of the key window. So a pause from a card, in
  another window, or by the page itself holds; a pause in front of you doesn't; visiting the
  tab while paused lets go. Visits, not what macOS reports as shown, which changes while a
  covering window is moved or resized.
- A tab moving to another window keeps its state (closed, held, artwork).
- Popups and normal windows get cards; app windows don't. With no cards the stack is hidden.
- Clicking a card for a page in another window brings that window forward, restoring it if
  minimized, then goes to the tab in its Space.
- Built as one `NowPlayingTracker` per Profile (in `crescent/now_playing.cc`). It watches every
  tab of the Profile's windows: their sound, their media sessions, and their pages'
  visibility, and the key window. Changes are gathered and handled once per turn. Each
  window's `NowPlayingStack` of three cards picks from it. The tracker is dropped with the
  last window that shows cards, or with the Profile; stacks and cards hold weak pointers, so
  windows that outlive the Profile empty their cards.
- Checked live in the QA build with two windows:
  - with the tone and the track page playing off screen, the sidebar showed both cards,
    "Test Tone" (one row) above "Track 1" (two rows);
  - a new window showed the same two cards; pausing Track 1 there kept it in place with Play,
    and the first window showed it paused too;
  - Play in the second window resumed it; making it the first window's front tab took its
    card out of the second window, which kept only "Test Tone";
  - with the first window minimized the second showed Track 1 again, and Go to tab restored
    the first window and opened the tab;
  - before the stacking order was fixed, pausing moved a card above the playing one; that is
    why cards are now ordered by start;
  - after review: with nothing playing, no Now Playing group was left in the sidebar; a track
    paused from the second window's card kept its card with Play; visiting it in the front
    window and leaving again showed no card; a closed card stayed closed after its tab moved
    to a new window that was then minimized, while it kept playing;
  - after the second review: pausing the top card and pressing Play again kept it on top.
- Still not built: seeking, and a card for a page muted before it started playing.

Now Playing, part 2 (port plan backlog item 7, 2026-11-19): the card's controls.
- Artwork: the media session's artwork (the best size for the card) in a rounded tile, cropped
  square; without artwork, the site's favicon on a faint tile.
- Previous and next track when the page handles them (its media session action handlers).
- Picture-in-picture when the page's video can enter it; once in, the same button leaves it.
- A card with only Pause and Mute stays one row. With track or picture-in-picture buttons it
  takes a second row: previous, Pause or Play and next on the left, picture-in-picture and Mute
  on the right (`LayOutNowPlaying` in `crescent/now_playing_policy.h`, tested in
  `sidebar_policy_smoke`). Once a tab's card has two rows it keeps them, so the tab list
  doesn't jump while those buttons come and go (a second player, a gap between tracks). A card
  narrower than 200 px always has two rows, so the title keeps its room.
- Each button is shown or hidden once per update, so keyboard and VoiceOver focus stay put.
- A page you mute while it plays can still be paused and skipped: patch 0004 marks its session
  (`MediaSessionImpl::OnWebContentsMutedStateChanged`, called by the controllers manager before
  the players are looked at again), and `MediaSessionController::IsMediaSessionNeeded` then
  keeps its players, and lets the next track's player join, until it is unmuted, stopped or
  navigated. Upstream drops a muted tab's players so it never holds audio focus. Here the
  muted session stops being the active one (`ignore_for_active_session`, and
  `AudioFocusRequest` re-picks the active session when that changes), so the media keys and
  macOS Now Playing go to a tab you can hear; in picture-in-picture or casting it keeps them,
  as upstream does for a muted tab. Unmuting asks for audio focus again, so it takes the media
  keys back from a tab that started meanwhile. Its players still ask for audio focus while
  muted, which macOS doesn't enforce, and automatic picture-in-picture still skips a muted tab.
  A page muted before it starts playing keeps its players out, as upstream, so its card has no
  Pause. The upstream unit and browser tests are updated, with a test for the
  muted-before-playing case. Muting a tab with no media no longer creates a media session for
  it.
- Checked live in the QA build with two local pages, one cycling three tracks with artwork and
  track handlers, one playing a recorded video with sound:
  - off screen, the track page's card showed its "1" artwork, "Track 1 · Crescent QA", and
    previous, Pause, next and Mute; Next showed "Track 2" with its artwork; Previous twice went
    to Track 1, then Track 3;
  - Mute kept Pause; Pause paused the muted page (the card showed Play, the tab stopped
    sounding), Play resumed it still muted, and Unmute brought the sound back;
  - after review, with each track a new load of the page's player: muted, Next showed Track 2
    with Pause and the track buttons, and Pause paused it;
  - a plain audio page's card is one row at the default width, two rows (Pause left, Mute
    right) with the sidebar narrowed, and one row again when widened;
  - the video page's card showed Pause, picture-in-picture and Mute; picture-in-picture opened
    the floating window (the tab said "playing in picture-in-picture mode") and the button
    became "Exit picture in picture", which closed it with the video still playing in its tab;
  - with the sidebar narrowed to a card of about 155 px, the two rows still fit;
  - Go to tab opened the video tab, and the card fell back to the paused track, artwork and all.
- Several cards at once and pages in other windows: part 3, above. Still not built: seeking.

Now Playing, part 1 (port plan backlog item 7, 2026-11-19; the Crest study's Now Playing row
and plan item F-PIP's sidebar media controls):
- A card at the foot of the sidebar, above the Space bar, for a page still playing after you
  leave it. It shows the media's title and artist (from the page's media session), else the
  tab's title and site, with Pause or Play, Mute and Close.
- Clicking the card goes back to the tab, switching to its Space first (a Favorite belongs
  to every Space, so going to one keeps the current Space; the command bar's Switch to Tab now
  does the same).
- Media that can be paused wins over other sound, then the newest start. A sound that can't
  be paused (a chat ping, a game) takes the card only after five seconds, so pings don't
  flicker over the music.
- A paused page keeps its card only when it was paused off screen (from the card, or by the
  page), so it can be resumed. Paused or visited on screen and then left: no card.
- Close hides the card until that tab starts playing again after at least ten seconds of
  quiet, so a gap between tracks doesn't bring it back.
- A collapsed or narrow sidebar (under 150 px) leaves the card out.
- No card for the tab on screen, or for any page of the split in front.
- Built as:
  - `crescent/now_playing_policy.h`, pure: `PickNowPlaying`, `HoldsPausedCard`,
    `StaysDismissed`, the card's two lines; tested in `sidebar_policy_smoke`
    (`NOW_PLAYING_PASS`);
  - `crescent/now_playing.cc`: the card. It watches the window's tabs, each tab's
    "recently audible" signal, and from the first sound on, that tab's media session (state
    and metadata), all event-driven. Pause and Play go through the media session; Mute is the
    tab's own mute;
  - patch 0004 adds the card to the sidebar (`vertical_tab_strip_region_view.cc`) and the
    source to the browser view target.
- Not in part 1:
  - artwork, previous/next track, seeking and picture-in-picture;
  - more than one card: other pages playing at the same time wait their turn;
  - pages in other windows;
  - a muted page leaves Chromium's media session (it keeps only players with audible sound),
    so its card offers Unmute and Go to tab but no Pause until it's unmuted.
- Checked live in the QA build (a local page playing a very quiet tone, with media
  metadata):
  - on screen: no card; switching to another tab showed "Test Tone · Crescent QA" with Pause,
    Mute and Close above the Space bar;
  - Mute muted the tab (the sidebar row showed it muted) and Unmute brought sound back;
  - Pause paused it and the card stayed, now with Play; Play resumed it;
  - in another Space the card still showed; clicking it switched back to Alpha and opened
    the tab, and the card went away;
  - paused on the page and then left: no card;
  - Close hid the card while it kept playing; pausing and playing again within two seconds
    kept it closed, and playing again after eleven seconds of quiet brought it back;
  - with a second page pinging (one-second sounds every four seconds), the card stayed on the
    tone, playing or paused; visiting the paused tone and leaving showed no card;
  - at the sidebar's 126 px minimum the card stayed out, and came back when widened;
  - closing the playing tab from the sidebar removed the card.

Split views of 3–4 pages, part 1 (port plan backlog item 6, 2026-11-19; the Crest study's
Split View row and E1):
- A split now holds up to four pages, side by side or stacked, in a row of equal columns.
- Right-click another tab while a split with room is in front: "Add to Split View" adds it as
  the split's last page. The tab must have the same pinned state and tab group, be in the
  window's Space, and be neither a Favorite nor already split.
- The dividers:
  - each divider resizes only its two neighbours, down to a tenth of the row;
  - a drag is measured from where it began, so it doesn't drift;
  - double-clicking a divider swaps two pages but does nothing with more;
  - keyboard nudges work on every divider.
- Closing one page of a split of three or four keeps the rest as a split. Its columns go back
  to even. So does moving one page out of it, or two of its pages closing in one step.
- Clicking any page makes it the active tab, as in a two-page split.
- Each split keeps its own divider positions while the window is open.
- Moving a page within the split (a tab drag or `chrome.tabs.move`) re-forms it in the new
  order. Duplicate copies a larger split as a whole split.
- The toolbar split button offers only Separate Views and Send Feedback for three or four
  pages. Its name reads "Split view - view 2 of 3 active".
- "Separate Split View" in the tab menu ends a split of three or four. Two-page splits keep
  Chromium's own Arrange menu.
- Sidebar: the split's row shares its width among up to four pages, and a link dropped on it
  goes to the nearest page.
- Session restore brings back splits of up to four pages, as splits.
- Two-page splits are unchanged and still use Chromium's ratio and layout.
- Built as:
  - the geometry in `crescent/split_layout.h`, pure:
    - `EvenFractions` and `SeedFractions`;
    - `ResizeDivider` (pair-local, with a floor);
    - `InsertPane` and `RemovePane` (a new page takes 1/(n+1) and the rest keep their
      proportions);
    - `PaneLengths` (pixel lengths that always fill the row exactly);
  - `MultiContentsView` (patch 0004):
    - keeps four page containers and three dividers;
    - lays out more than two pages from those fractions;
    - knows each divider's index;
    - generalizes the active-page and focus logic;
  - `TabStripModel`: accepts and restores up to four pages per split.
- Two-page assumptions are relaxed where a third page would have crashed:
  - the UKM loggers record only two-page splits;
  - tab accessibility names read "View 2 of 3" in a larger split;
  - closing a tab;
  - the last-active-page location;
  - the split tab menus;
  - tab restore records the pages of a larger split as single tabs;
  - Reverse and the swap and mute submenus stay two-page only;
  - side-panel animation clips every visible page.
- Not in part 1:
  - a 2×2 grid;
  - keeping pane widths across a restart or after a page closes (they return to even);
  - restoring a closed window or tab group brings a larger split back as loose tabs (quit
    and relaunch restores it as a split);
  - dragging a tab or link into an existing split;
  - moving a page left or right;
  - nested splits;
  - keyboard focus of pages 3–4 beyond what `keyboard_parity` already does;
  - the command bar still treats a split as two pages.
- Checked live in the QA build (throwaway Profile):
  - a two-page split, then "Add to Split View" twice, gave three and then four even columns,
    with a four-cell sidebar row;
  - clicking a page made it active;
  - dragging the first divider 100 px widened page 1 and narrowed page 2 by 100 px, leaving
    pages 3–4 alone;
  - closing a page of four left a split of three;
  - "Separate Split View" left three separate tabs;
  - a split of three survived quit and relaunch as a split;
  - closing one of its pages left Chromium's two-page split;
  - after review: clicking the third page made it active; the toolbar menu showed only
    Separate Views and Send Feedback; widths of 399 | 197 | 298 survived a switch to another
    three-page split and back; a `chrome.tabs.move` within the split re-formed it in the new
    order, and one out of it left the other two split; two pages closed in one
    `chrome.tabs.remove` left the other two split; Duplicate made a second three-page split;
    a two-page split at 637 | 277 that grew to three pages and shrank back returned even
    (457 | 457), since a re-formed split starts at Chromium's default ratio.
- Part 2 (2026-11-23): move a page within a split. The tab menu of a page in a split of three or four offers
  "Move Left in Split View" and "Move Right in Split View" ("Move Up" and "Move Down" in a stacked split), each
  only when there is a neighbour that way (the first page has no Move Left, the last no Move Right). The page
  swaps with its neighbour; the others stay. It goes through `TabStripModel::MoveWebContentsAt`, as swapping a
  pair does, so no header of the tab strip changed. Rules in `crescent/split_layout.h` (`CanMoveInSplit`,
  `MoveInSplitLabel`), tested in the sidebar policy smoke (SPLIT_MOVE_PASS); the entries are 2125 and 2126 in
  patch 0004 (`tab_menu_model.cc`). Live in the QA build: with a split of three (New Tab, docs, chat), the middle
  page's menu offered both, Move Right swapped docs and chat in the panes and in the sidebar row ("chat - View 2 of
  3", "docs - View 3 of 3"), and the last page's menu offered only Move Left.
- Part 3 (2026-11-24): saved widths. A split of three or four pages keeps the widths its dividers were left at, also
  after a restart (`crescent/split_widths.h`): when a divider drag ends, the pages' shares are kept in the Profile
  (`crescent.split_widths`, the newest 64 splits), keyed by the pages' identities in order. The split comes back
  with them when it is shown again with the same pages in the same order; a page more or fewer, or another
  order, is another split and starts even, as before. Shares that don't add up to one, or leave a page narrower
  than a drag allows, are not used; a private window keeps none. A split of two keeps Chromium's own ratio,
  which Chromium saves with the session. Tested in the sidebar policy smoke (SPLIT_WIDTHS_PASS). Live in the QA
  build: a split of three (docs, mail, chat) at 198 | 198 | 198; a drag of the first divider 60 px right gave 258 | 138
  | 198; after a quit and relaunch the split came back at 258 | 138 | 198 (read from each page's width).
  Moving a page within a split re-forms it (a new identity), so Move Left / Right first keeps the shares for the
  new order, the two pages swapping theirs: each page keeps its width as it moves (258 | 138 | 198 with the middle
  page moved right became 258 | 198 | 138 in the new order, where before it started even). In a right-to-left window
  the labels follow the mirrored layout.
- Found on the way: the third page crashed in the tab's accessibility name
  (`tab_accessibility.cc`, `NOTREACHED` for a page index above 1). Fixed.
- Also run:
  - sidebar policy smoke, including SPLIT_LAYOUT_PASS;
  - `settings_actions_smoke`;
  - the runtime, Profile, no-AI, extension-shortcut and keychain smokes;
  - onboarding QA 69/69.

Link routing (port plan backlog item 5, part 2, 2026-11-19; Arc's Air Traffic Control):
- Rules send a web link from another app straight to a Space, as a tab at the top of Today in
  the main window, which switches to that Space. No Quick Window opens.
- Two kinds of rule:
  - "Link contains" some text, case-insensitively. It searches the site, path and query as a
    person reads them, never the scheme, a login or the fragment. So "http" doesn't match
    every link, and `jira@evil.example` doesn't match "jira".
  - "Site is" a domain, which also covers its subdomains. Entry is forgiving and goes through
    Chromium's own URL handling:
    - `https://www.GitHub.com/x` becomes `github.com`;
    - an international name is stored as its punycode;
    - a link ending in a dot (`github.com.`) still matches;
    - an IP address matches only itself;
    - "www." stays when only a public suffix would remain (`www.com`);
    - a login is refused;
    - `github.com.evil.test` doesn't match.
- The first rule that matches wins. A rule for a deleted Space is skipped and listed as "a
  removed Space".
- Rules apply even with Quick Windows off. Links no rule matches open in a Quick Window, or as
  before with that off.
- They never apply to a private Profile, a file, or a link wrapped in the browser's own
  scheme.
- Settings › Links › Link Routing lists the rules in order, each with Remove, and has Add
  Rule… (When, Text or site, Open in). Up to 50 rules. They are kept per Profile and are in
  the settings export.
- If the Profile's window was switched to another Profile, it is switched back first, as for
  ⌘O in a Quick Window.
- Built as:
  - the rules in `crescent/link_routing.h`: normalize, match, route, read and write, and the
    description, all pure;
  - the choice between a routed Space, a Quick Window and Chromium's handling in
    `quick_window_policy.h` (`ExternalLinkDestinationFor`);
  - the tab in `crescent/quick_window.cc` (`MaybeOpenExternalLink`, renamed from
    `MaybeOpenQuickWindow`, the hook in patch 0004's `app_controller_mac.mm`);
  - the Settings card in `crescent/settings_view.cc`.
- Not in part 2:
  - reordering rules;
  - "remember this Space for this site" from a Quick Window;
  - the global hotkey;
  - auto-archive of Quick Windows.
- Checked live in the QA build (throwaway Profile):
  - Add Rule… with "Site is" and `https://www.IANA.org/domains` saved "Links to iana.org
    open in Beta";
  - an iana.org link from another app opened as a tab at the top of Beta's Today, the window
    switched to Beta, and no Quick Window opened;
  - an example.com link still opened a Quick Window;
  - with Quick Windows off, a "Link contains" "EXAMPLE" rule sent example.org to Alpha;
  - the list updated as soon as a rule was added or removed, and Remove cleared both rules;
  - `https://www.iana.org./about`, with a trailing dot, was routed to Beta;
  - `https://jira@example.com/` got a Quick Window, not the "jira" Space.
- At launch, a link that opened in a Quick Window at the 10 s restore deadline is routed once
  the session is back. With Quick Windows off, it becomes a tab.
- Also run:
  - sidebar policy smoke, including LINK_ROUTING_PASS (normalization, site and subdomain
    matching, lookalikes, order, removed Spaces, round-trip) and the destination rules in
    QUICK_WINDOW_POLICY_PASS;
  - `settings_actions_smoke` (empty by default, exported);
  - the runtime, Profile, no-AI, extension-shortcut and keychain smokes;
  - onboarding QA 69/69.

Quick Window, part 1 (port plan backlog item 5, 2026-11-19; Arc's Little Arc):
- A web link opened from another app (Mail, Slack, a terminal's `open`) shows in a small
  window of its own: a page area of up to 1000×720, centred on the screen with the pointer.
  Each further Quick Window steps down-right.
- Its bar shows the site and an "Open in <Space>" button, for the main window's current
  Space. ⌘O does the same. The chevron beside it lists every Space ("Open in Work").
  - Opening moves the page into the main window at the top of Today, in that Space, and
    brings the window forward. The page isn't reloaded, and it and its history are saved
    with the session.
  - If that Profile's window was switched to another Profile, ⌘O switches it back, as the
    Profile switcher does, instead of opening a second window. With only private windows
    on screen, it shows that window and records it as shown, so the next launch doesn't
    hide it again.
- ⌘W closes a Quick Window. Quick Windows are not restored with the session.
- Not used for files, internal pages, links wrapped in the browser's own scheme, `.webloc`
  shortcuts, or a private Profile. Those open as before.
- With no window of its Profile open, a link opens as a tab in a new window, as before. That
  window restores the session when the startup settings say so.
- At launch, a link that arrives while the session is restoring waits until the restore
  finishes. Otherwise the restored windows would open over it. After 10 s it opens in a
  Quick Window anyway, and comes forward again when the restore ends.
- Fixed on the way: a Peek opened as a tab was missing at the next launch. Inserting a page
  into a window records only the tab, not its history so far. Both Peek and the Quick Window
  now write that history, as a restored tab's is written.
- Settings › Links: "Open links from other apps in a Quick Window". It is on by default, as
  in Arc, and in the settings export. Off, links open as tabs.
- Built as:
  - the rules in `crescent/quick_window_policy.h` (which links, the window's place and the
    button label), a pure header;
  - the window and its bar in `crescent/quick_window.cc`. A Quick Window is a Chromium popup
    that isn't saved with the session;
  - hooks in patch 0004:
    - `app_controller_mac.mm` (`OpenStartupTabsInBrowserWithProfile`, which every link
      from another app goes through);
    - `ToolbarView` (the bar after a popup's location bar, hidden in other popups);
    - Peek's command hooks, which also carry ⌘O.
- Not in part 1:
  - link routing rules (Arc's Air Traffic Control);
  - remembering a Space per site;
  - the global hotkey for a new Quick Window;
  - auto-archive after a while;
  - back/forward buttons in the bar.
- Checked live in the QA build (throwaway Profile). Links were sent with `open -a`, as another
  app would:
  - a Quick Window opened in front, sized and centred, with "Open in Beta";
  - ⌘O moved the page to the top of Beta's Today, in front, without opening a file dialog;
  - the chevron's "Open in Alpha" moved the next one into Alpha, and the window switched
    Spaces;
  - a second open Quick Window stepped down-right;
  - ⌘W closed one;
  - with the setting off, the link opened as a tab;
  - after quitting, no Quick Window came back;
  - a cold start through a link restored the session, then showed the Quick Window in front;
  - a page moved out of a Quick Window, and a Peek opened as a tab, were both there after a
    relaunch;
  - after the window was switched to another Profile, ⌘O switched it back and put the page in
    it, with no second window;
  - with only a private window on screen and the Profile's window hidden by a switch, ⌘O
    showed that window with the page, and it was still shown after a relaunch;
  - with that Profile's last window closed, a link opened a window with the restored session
    and the link as a tab.
- Also run:
  - sidebar policy smoke, including QUICK_WINDOW_POLICY_PASS;
  - `settings_actions_smoke` (on by default, exported);
  - the runtime, Profile, no-AI, extension-shortcut and keychain smokes;
  - onboarding QA 69/69.

Multi-select, part 1 (port plan backlog item 4, 2026-11-19; the Crest study's Multi-select row):
- With several tabs selected (⌘-click or ⇧-click in the sidebar), the tab menu acts on all of
  them:
  - "Copy N Links": one link per line, in tab order, as Copy URL gives it (the page shown);
    an unloaded pin gives its saved page. N counts the links; a private window's copy is
    marked off the record.
  - "Move N Tabs to Folder…": only when every tab is a pin in the window's Space (not a
    Favorite or split pane). The dialog lists the Space's folders by path, without the one
    that already holds them all, and "Outside folders" when any is in a folder.
  - "Move N Tabs to Space…": pins, Today tabs and splits together (a split takes its other
    pane along). Not offered with a Favorite or a tab in a Chromium tab group. It leaves a
    focused tab group, as the one-tab move does, and opens the destination Space on the tab
    that was in front, or else the first moved one.
  - "Keep N Tabs Loaded": checked when all of them are kept; choosing it turns them all on,
    or all off when all were on.
  - "Unload N Tabs": counts the tabs it can release. The one on screen is never released, nor
    one that isn't loaded. With none left it reads "Unload Tabs", disabled.
- Every move is all or nothing. If a tab closed or left the window while the dialog was open,
  nothing moves.
- One tab keeps the single-tab entries. A selected split view keeps the one-tab moves (both
  panes go), and gets Copy, Keep Loaded and Unload for both panes, which it had none of.
- Built as:
  - the rules in `crescent/bulk_tabs.h`, a pure header;
  - the bulk moves in `crescent/folder_views.cc` (`BulkFolderChoices`, `MovePinsToFolder`)
    and in `browser_view.cc` (`BulkSpaceMoveChoices`, `MoveTabsToSpace`);
  - the entries in patch 0004 (`tab_menu_model.cc`). The menu keeps the selection it opened
    on and re-reads it when an entry runs.
- Not in part 1:
  - selecting folders, and selecting in sidebar order (Chromium's selection follows tab
    order; part 3 below);
  - a count of the selection in the sidebar.
- Part 2 (2026-11-23): "Archive N Tabs" in the menu of two or more selected tabs.
  - It closes the selection's Today tabs with Chromium's "create a historical tab" flag, so each
    lands in the Archive the same way a single closed tab does. Pins, Favorites and split panes
    stay: pins and Favorites are kept on purpose, and a split closes as a pair through its own
    row. The count in the label is the number it will close; with none that qualify, the entry
    reads "Archive Tabs", disabled.
  - Rules in `crescent/bulk_tabs.h` (`CanBulkArchiveTab`, `BulkArchivableCount`,
    `BulkArchiveLabel`), tested in the sidebar policy smoke (BULK_ARCHIVE_PASS); the entry is
    `kBulkArchiveCommand = 2116` in patch 0004 (`tab_menu_model.cc`). 2114 and 2115 already
    belong to the split-view entries; the first try used 2114 and the entry stayed greyed.
  - Checked live in the QA build: ⌘-clicked three pages, the menu offered "Archive 3 Tabs",
    choosing it closed all three, and Library → Archived Tabs listed them under Today.
  - Not built: folder selection (the tab strip's selection model holds tabs, not folders).
- Part 3 (2026-11-23): selecting in sidebar order, and selecting a folder.
  - ⇧-click on a row (a Today tab, a pin, a pin inside a folder) selects the rows from the anchor to it as the sidebar draws
    them (Favorites, pins, the pins of open folders, Today tabs), not in the tab strip's own order, which differs once folders
    hold pins. ⇧⌘-click adds that range to the selection already made. The rows are read from what is on screen, so a pin in a
    collapsed folder, a tab of another Space and anything hidden are left out; when the anchor or the clicked row isn't drawn,
    Chromium's own range runs. A split view's panes are selected together. Pins inside folders now take ⌘-click (add or take
    out one) and ⇧-click like Today tabs do; a plain click still opens the pin.
  - ⌘-click on a folder's title selects the pins it holds, and those of the folders inside it; again, with all of them
    selected, it takes them out (the tab in front stays selected when nothing else is). A folder that holds no pin keeps its
    plain click (open or close). Folders themselves are not selectable (the tab strip's selection holds tabs).
  - The selection then goes through the bulk entries of the tab menu: Copy Links, Move to…, Snooze, Keep Loaded, Archive.
  - Rules in `crescent/bulk_tabs.h` (`SidebarRange`, `FolderSelection`), tested in the sidebar policy smoke (BULK_ORDER_PASS);
    the rows and the selection in `folder_views.cc` (`VisibleSidebarTabs`, `ExtendSelectionInSidebar`, `ToggleFolderSelection`);
    the hook where Chromium extends a selection is `TabStripCollectionController::ExtendSelectionTo` and
    `AddSelectionFromAnchorTo` (patch 0006).
  - Checked live in the QA build: ⌘-click on a folder title selected its pin and, with the tab in front, the menu said "Copy 2
    Links"; ⇧-click from a Today tab to a pin inside a folder selected the pins between (the menu said "Copy 3 Links"); ⌘-click
    on a pin inside a folder added it to the selection and opened it.
  - Review fixes (Codex review of part 3): ⌘-click on a folder whose only pin was the active tab crashed (a selection
    left without an active tab); the pinned and Today regions scroll apart, so rows are ordered by region first; a range
    over a folder far from view (not built) falls back to Chromium's; the override only applies with the vertical sidebar
    shown; deselecting takes out the same split panes selecting adds; with a Favorite of another Space in front,
    ⌘-click on a folder in the window's Space keeps its pins (`TabStripModel::SetSelection` reads the window's Space
    then); the rows are found with one pass over the tabs. Live: ⌘-click on a folder whose only pin was in front no
    longer crashes.
  - After a second review: a range from a Favorite or pin to a Today tab also falls back when a folder below the pin is
    far from view; a Favorite of another Space stays selected when pins are selected in the window's Space; ⌘-click on a
    folder is the plain click while imported pins are still being added.
  - After a third review: a sleeping (snoozed) pin takes no part in selection gestures or ranges (selecting it would wake
    it); a range over a collapsed folder's header no longer falls back to Chromium's; rows in a right-to-left window are
    ordered right to left; a private window keeps split widths for the session in memory, so moving a page there keeps
    them too.
  - Known limits: ⌘-click on a folder whose imported pins are still being added (the progress line shows only from 100
    pins) or whose collapsed subfolders were never opened selects only the pins present; split widths and their changes
    are written without recording who made them (the project has no command layer yet to record that).
  - Not checked live: a case where the tab strip's order and the sidebar's order differ (the rule is tested; the QA Profile's pins
    were in the same order in both), ⇧⌘-click, and the keyboard's ⇧-arrow extension (Chromium's own, in tab order).
- Fixed on the way: clicking a Today tab low in a full sidebar dragged the window instead of
  switching tabs. Crescent hides the sidebar's New Tab button, so its bottom container has no
  size; a full sidebar leaves it no room. The layout then hides it but keeps its old bounds,
  which lay over the tab list. The window-drag test still counted those bounds. It now tests
  only containers that are on screen, so neither stale bounds nor the content area hidden
  under the Library drag the window (patch 0004, `vertical_tab_strip_region_view.cc`).
- Checked live in the QA build (throwaway Profile):
  - ⇧-click selected three Today tabs, and the menu showed the bulk entries. "Unload 2 Tabs"
    left out the tab on screen.
  - Keep 3 Tabs Loaded turned on, then off. Unload released the two background tabs, and the
    entry became disabled.
  - Move 3 Tabs to Space moved them to the other Space and opened it on the tab in front;
    moving them back worked the same way.
  - Two pins moved into a nested folder and back out with "Outside folders". The second
    dialog left out the folder they were in.
  - A pin with a Today tab offered Move to Space but not Move to Folder.
  - Plain clicks on low Today tabs switch tabs again.
  - Copy Links was not run: the QA keeps away from the clipboard.
- Also run:
  - sidebar policy smoke, including BULK_TABS_PASS (which moves apply, Keep Loaded, the
    Unload count, joined links and labels);
  - `settings_actions_smoke`;
  - the runtime, Profile, no-AI, extension-shortcut and keychain smokes;
  - onboarding QA 69/69.

Move to, and Snooze (2026-11-23):
- The tab menu's two dialogs (Move to Folder…, Move to Space…) became one "Move to…". It opens a
  panel where the menu was: the Spaces on the left; hovering one shows its folders on the right.
  - A box at the top filters that Space's folders as you type, matching a folder's name or any
    folder it sits in; results carry their full path ("Deep dive / Reading"). Return picks the
    first; ↑↓ move; → and ← open and close a folder; ⌥↑ and ⌥↓ change the Space; Esc clears the
    box, then closes.
  - "Pin at top level" is the first choice: the tab joins that Space's pins after the others,
    outside any folder. A Today tab moved to a folder becomes a pin there (as dragging does).
    "Keep in Today" moves an unpinned tab to another Space without pinning it.
  - Recent lists the last three folders used in that Space (kept in `crescent.move_recent`).
  - "New Space…" opens the Create a Space panel; the tabs follow the Space when it is created.
  - A selection of tabs uses the same panel, all or nothing. Split panes, grouped tabs and
    Favorites keep the older dialogs.
- Snooze: a pin can sleep until a time and then come back with a "Due" label.
  - The panel's "Remind me" row (Off, 1h, 3h, Tomorrow, Next week) pins the tab where you click and
    snoozes it. The pin's menu has "Snooze ▸" (In 1 hour, In 3 hours, Tomorrow 9:00,
    Next week's Monday 9:00, Custom…). Custom asks for a whole number of minutes, hours, days or
    weeks, up to a year. A snoozed or due pin's menu has "Wake Now" (or "Dismiss") and "Snooze Again".
  - A sleeping pin leaves its folder and shows in the "Snoozed" section between the pins and Today:
    soonest first, with its folder underneath and the time left ("45m", "5h", "2d"). Its page is
    unloaded. When the time is up, it goes back to its folder with a "⏰ Due" label; its folder
    and the folders above it show "N due". Opening it, Dismiss or Wake Now clears the label.
  - If the browser was closed at that time, the pin is due at the next start. The time is kept
    with the pin (session and saved pins) and travels between windows with it: a copy in another
    window leaves the front and unloads when its pin is snoozed elsewhere, and a split pane or a
    Favorite takes no snooze from another window.
  - What counts as opening a pin: clicking its row in the Snoozed section wakes it (that click, not
    whatever activates it). A due pin loses its label when it comes to the front. The window handing
    itself to another tab (snoozing, moving tabs, a new Space) never wakes or clears anything, and
    neither does a session restoring. A move that would open a Space on a sleeping pin opens an
    awake tab instead, or a new one.
  - Not for Favorites or split panes. A pin that is in front when it is snoozed hands the window to
    the nearest tab of the Space (or a new tab).
- Built as:
  - the rules in `crescent/move_to_policy.h` and `crescent/snooze_policy.h`, pure headers;
  - the tab menu's "Move To" submenu (2026-12-18: a real menu submenu, `MakeMoveToMenu`, that opens on hover; its
    "Find Folder…" item opens the panel, which has the folder filter a native menu cannot hold) and the panel in
    `crescent/move_to_panel.cc`, the move in `MoveTabsTo` and the snooze actions in
    `crescent/folder_views.cc` (with the Snoozed section and the Due labels), the entries in
    patch 0004 (`tab_menu_model.cc`, command ids 2117–2124) and the stash fields in
    `crescent_stash.cc` (`snooze_until`, `pin_added`, `pin_opened`).
- Known limits:
  - a due pin at the top of the pins shows the tab strip's attention dot, not the "Due" label,
    which folder rows and the Snoozed section show;
  - "New Space…" is greyed in the Move to panel while a Create a Space panel is open;
  - the label's time and "Due" are in each row's accessible name ("Open pin: Mail, snoozed, 3h left").
  - "Custom…" states the wake time only once it is made (the Snoozed section shows it);
  - the Move to panel has no "Custom" chip: choose Snooze › Custom… on the pin afterwards;
  - "Recently opened" times are kept per window.
- Checked live in the QA build (throwaway Profile): a Today tab filed into a nested folder by
  typing; a move to another Space and back; "Keep in Today"; New Space… with a tab following it;
  two selected tabs moved to a folder; Remind me 3h chip with a folder; Snooze from the menu and
  Custom; the section, the countdown, Due in a folder and at the top, "N due", Wake Now, opening
  a due pin, a snooze surviving a restart.
- Also run: sidebar policy smoke (MOVE_TO_PASS, SNOOZE_PASS).

Sort a folder (2026-11-23):
- A folder's "⋯" menu has "Sort ▸": Manual (my order), Name A→Z or Z→A, Website A→Z, Recently
  opened, Newest added first, Oldest added first. The folder row gets no new button.
  - A rule changes what the sidebar shows, never the order underneath. Choosing Manual brings
    your own order back untouched.
  - Name reads numbers as numbers ("Tab 2" before "Tab 10") and ignores case. Website sorts by the
    page's site (without "www."), then name; a pin with no site goes last. Recently opened sorts by
    when the pin was last in front (never opened: last). Added sorts by when the pin joined the
    folder, stamped from now on; pins without a date keep their manual order after the dated ones.
  - "Folders Above Tabs" (on by default, ticked in the same menu) keeps subfolders above the tabs,
    in their own order. Off, a subfolder sorts in among the tabs by its name or, for Recently
    opened, by its newest tab. The tick is greyed for the rules that give a folder no place
    (Manual, Website, Added).
  - "Apply to Subfolders" copies the rule and the tick to every folder inside once (each can then
    change on its own). "Keep This Order" turns the order you see into the folder's own (Manual):
    its pins move in the tab strip and its subfolders' places are written. It is greyed for a
    folder that holds a split view (moving its panes one by one would take the split apart), and it
    leaves out pins that are asleep, as the sidebar does.
  - Dragging a row inside a sorted folder is refused with "Choose Manual to reorder" next to the
    row, and nothing moves. Dragging a tab or a folder in from elsewhere still works: the whole
    folder is outlined (no gap is drawn) and it lands where the rule puts it (a folder joins the end
    of the subfolders); dragging out of the folder is not blocked. Dropping a pin on the middle of
    another pin still makes a new folder there, as in any folder: that is not a reorder.
- Built as:
  - the rules in `crescent/folder_sort_policy.h`, a pure header;
  - the menu, the ordering and the drag refusal in `crescent/folder_views.cc`
    (`SortedOutlineFor`, `KeepFolderOrder`, `ApplySortToSubfolders`);
  - the rule is two optional fields of a folder's record (`sort`, `folders_first`), checked with the
    rest of the record (`IsValidSidebarFolders`); an unknown value makes the whole list invalid, as
    other bad fields do.
- Known limits:
  - "Recently opened" and "Added" times are kept with each pin (they travel between windows with
    it), but a pin restored from before this feature has none, so it sorts after the dated ones;
  - an imported or older folder with no rule behaves as Manual.
- Checked live in the QA build (throwaway Profile): Name A→Z and Z→A on a folder of three pins;
  Keep This Order (the folder returns to Manual and keeps the order shown); Apply to Subfolders from
  a parent; a row dragged within a sorted folder is refused and the order stays; Recently opened
  moves a pin up when it is opened; the rule is saved with the folder.
- Also run: sidebar policy smoke (FOLDER_SORT_PASS).

Recent-tab switcher, part 1 (port plan backlog item 3, 2026-11-19; Crest study L2):
- Tapping ⌃Tab goes back to the tab used before this one.
- Holding ⌃ and pressing Tab shows up to five cards for the window's most recently used tabs,
  after 100 ms. Each card shows the site's icon, title and site.
  - In order of use, the current tab first, only in the window's Space (Favorites count). A
    split view counts once.
  - ⌃Tab starts on the previous tab, and ⌃⇧Tab on the one used longest ago.
  - Tab, ⇧Tab and the arrow keys move; 1–5 pick a card; a click picks one.
  - Releasing ⌃ or Return switches; Esc cancels; a click outside closes without switching.
  - A tab closing, or another way of switching tabs, ends it without switching.
  - The cards stay on the screen when the window is narrow or near the screen's edge. With
    both ⌃ keys held, releasing one doesn't switch. VoiceOver reads one option per card,
    with its position.
- Settings › Advanced: "Switch between recent tabs with ⌃Tab", on by default and in the
  settings export. Off, ⌃Tab is Chromium's own command (next tab, or Chromium's MRU when
  its setting is on).
- Built as:
  - the order and the session in `crescent/tab_switcher_policy.h`, a pure header;
  - the cards in `crescent/tab_switcher.cc`, a bubble over the page area that takes the
    keyboard while it shows;
  - an app-wide event monitor that watches for ⌃ being released, with
    `crescent/tab_switcher_mac.mm` reading whether ⌃ is held;
  - hooks in patch 0004 on the ⌃Tab commands (`IDC_CYCLE_TO_NEXT_TAB` and
    `IDC_CYCLE_TO_PREV_TAB`), both in their browser actions and in
    `BrowserCommandController`;
  - recency is the tab lifecycle unit's last focused time, which Chromium's own ⌃Tab MRU
    also uses.
- Not in part 1:
  - page previews on the cards (Crest's snapshot cache, H2);
  - refreshing the list while it's open;
  - outside macOS, every press switches at once (no hold detection).
- Checked live in the QA build (throwaway Profile). The hold was driven by a small
  CoreGraphics helper that holds ⌃:
  - a tap switched to the previous tab;
  - holding showed five cards with the previous one highlighted;
  - three Tab presses highlighted the fourth card, and releasing ⌃ switched to it;
  - Esc cancelled without switching;
  - with the setting off, no switcher.
- Also run:
  - sidebar policy smoke, including TAB_SWITCHER_POLICY_PASS (order, splits, Spaces, the
    limit, and the session's steps and wrap);
  - `settings_actions_smoke`;
  - the runtime, Profile, no-AI, extension-shortcut and keychain smokes;
  - onboarding QA 69/69.

Peek, part 1 (port plan backlog item 2, 2026-11-19; design in `research/crest/peek-design.md`):
- What opens a Peek:
  - Shift-clicking a link;
  - plainly clicking a link in a pinned tab or Favorite that leaves both the pin's site and
    the site the pin shows now.
  The page opens in a card over the page area, which is dimmed around it.
- The card's header shows the site and two buttons:
  - "Open as Tab" (⌘O): the same page becomes a Today tab beside its source, or at the top of
    Today for a pin. It isn't reloaded, and it takes the site's icon.
  - "Close" (⌘W, Esc, or a click on the dimmed page).
- A Peek belongs to its tab. Switching to another tab hides it, and coming back shows it again.
  Closing or unloading the tab closes it. Links inside a Peek load in the Peek, and a script
  popup (a sign-in window) opens as it would from a tab.
- Settings › Links: "Shift-click a link to open it in Peek" and "Open links that leave a pinned
  tab's site in Peek". Both are on by default, as in Arc; the defaults are to be confirmed
  against Arc's preferences in the real-data test. Both are in the settings export.
- Built as:
  - the rules in `crescent/peek_policy.h`, a pure header;
  - the card in `crescent/peek.cc`, a view in the source pane's `ContentsContainerView`, so it
    stays in the browser window;
  - hooks in patch 0004: `OpenURLFromTab` for Shift-click, a navigation throttle for pins,
    the ⌘W/⌘O reservation, and their handling on the key path only
    (`BrowserNativeWidgetMac` on macOS; elsewhere `BrowserView::PreHandleKeyboardEvent` for
    a focused page and `BrowserView::AcceleratorPressed` for focus in the sidebar or a text
    field), so File › Close Tab and File › Open File keep their meaning;
  - a Shift-click must be a trusted event, and a pin's link must be a real link click
    (`WasInitiatedByLinkClick`), not script, a form, history or a reload.
- Inside a tab group, "Open as Tab" puts the tab in the same group. A page can't go full
  screen inside the card; the request is refused.
- Not in part 1:
  - the card growing from the link, and dragging a link out into a Peek;
  - "Open Link in Peek" in the link menu, the size and dim settings, and "Test Peek";
  - in a Peek, until it becomes a tab: permission, sign-in and download prompts, the password
    manager, and find (⌘F finds in the page under the card);
  - a Peek isn't restored after a restart.
- Checked live in the QA build (throwaway Profile):
  - opening: Shift-click opened a Peek; ⌘W, Esc, the Close button and a click on the dimmed
    page each closed it; with no Peek open, ⌘O was File › Open as before;
  - ⌘O made the page a tab with its icon;
  - switching tabs hid the Peek, and switching back showed it;
  - a pin's link to another site opened a Peek while the pin stayed put, and a link within
    the site the pin showed navigated the pin;
  - with the pin setting off, the pin's link navigated the pin;
  - after review round 1:
    - "Open as Tab" from the first of two grouped tabs put the new tab in the group,
      beside its source, without the crash review found;
    - File › Open File showed the file dialog while a Peek was open;
    - ⌘W still closed the Peek.
- Also run:
  - sidebar policy smoke, including PEEK_POLICY_PASS (the truth table, sites, IPs,
    localhost, and where "Open as Tab" puts the tab);
  - `settings_actions_smoke` (defaults and export);
  - the runtime, Profile, no-AI, extension-shortcut and keychain smokes;
  - onboarding QA 69/69.

Fix, restored entries without a page state (2026-11-19):
- When a pin was restored, Crescent replaced its history with a fresh entry at the saved URL
  (`browser_tabrestore.cc`). That entry had never loaded, so its page state carried document
  sequence number -1.
- Loading such an entry, at once or after the session saved it and a later restore brought
  it back, made the renderer commit -1. Chromium then killed it ("Aw, Snap!",
  `RESULT_CODE_KILLED_BAD_MESSAGE`, bad message 332).
- `CreateRestoredTab` now gives any restored entry with sequence number -1 a URL-only page
  state, built from the rewritten URL. That number is 0, so Blink assigns a new one. This
  also repairs entries an earlier build already saved that way.
- The Space menu and the Arc import build their URL-only state from the rewritten URL too,
  so `chrome://newtab` gets the page it really loads.
- Checked live in the QA build:
  - before the fix, a restore killed two pins;
  - after it, restored web pins opened, and stepping back through a pin's history, with no
    renderer killed.
- Also run: the runtime, Profile, no-AI, extension-shortcut and keychain smokes; onboarding
  QA 69/69.

Keychain namespace (port plan PR 3, E1, 2026-11-18):
- Crescent keeps its Safe Storage key under its own keychain item ("Crescent Safe Storage";
  "Crescent QA Safe Storage" and "Crescent Dev Safe Storage" for those builds) instead of the
  "Chromium Safe Storage" item every unbranded Chromium shares.
- Each user-data directory records its item in two files (`Crescent Keychain`, `Crescent
  Keychain Backup`), with backups in Local State and each Profile's Preferences. The decision
  runs right after Local State loads, before anything encrypted opens
  (`crescent/keychain_startup_mac.mm`; the rules are in `crescent/keychain_namespace.h`).
- A fresh directory gets the build's own item. A directory used before this change, a
  conflict, or a build without names stops with an alert: Quit (the default, also Esc) or an
  explicit choice. Without a UI (`--headless`, `--noerrdialogs`) it exits with a code (43–46).
  `--crescent-keychain-namespace=legacy|crescent` makes the choice for a used directory.
- The mock keychain skips the decision, as stock does, unless `--crescent-keychain-test-records`
  is passed (tests only).
- Anything in the directory that can't be read counts against freshness, or as an unknown
  backup: a listing that fails never looks like an empty folder.
- Checked: `keychain_namespace_smoke` (including the directory readers on temporary folders);
  `tools/chromium-keychain-smoke.mjs` 11/11; by hand on a
  throwaway directory, the alert's Quit, Esc and "Use the shared Chromium item"; the runtime,
  Profile, no-AI and extension-shortcut smokes; onboarding QA 69/69.
- Not checked: the real macOS keychain (tests use the mock), VoiceOver on the alert (it runs
  before the app finishes launching; accessibility requests got no answer), "unknown build"
  and the initial-preferences launch live. See the design's test list.
- After this lands, the first non-mock launch of an existing directory shows the
  "unrecorded" alert once. "Use the shared Chromium item" keeps its sign-ins.

Drop zones, part 3: a tab dropped on a pin makes a folder (Crest study D1, 2026-11-18):
- A tab dropped on the middle half of a pinned tab makes a folder. The pin's
  top and bottom quarters still reorder. The dropped tab can come from:
  - Today, the Favorites or the pinned list (Chromium's tab drag);
  - a folder (part 2's row drag).
  The pinned tab can be loose or inside a folder.
- The new folder ("New Folder") takes the pin's place in its list, so a pin
  inside a folder makes a subfolder. It holds the pin and the dropped tabs,
  pinned and in that order, and the Rename dialog opens with the name
  selected.
- Split views and Favorites don't take this drop. A folder dragged onto a pin
  just reorders.
- Sidebar targets are all or nothing, for folders, pins and Space icons alike
  (review rounds 1 and 2):
  - a target lights up only while every dragged item is a single tab shown
    in the window's Space (Favorites count). Otherwise it's Chromium's plain
    drag with no target, which applies to split views, mixed selections, and
    tabs dragged in from a window on another Space (those keep their Space,
    so a folder here would hide them);
  - the drop applies only if every tab still qualifies, so nothing is filed
    partially;
  - a refused pin drop doesn't pin the tab or make it a Favorite, because a
    pin target cancels the "pin on drop" step, as a folder does;
  - a Favorite filed into a folder or a new folder joins the window's Space.
    A Favorite's stored Space can be another one, and it would otherwise
    vanish from this window.
- In the zone ranking (`crescent/sidebar_drop_resolver.h`), pins rank with
  folders. A pin inside an open folder is a level deeper, so its middle half
  wins over the folder. Chromium's drag never offers a tab being dragged as
  a target (`TabDragHandler::IsViewDragging`).
- `crescent::MakeFolderOnPin` (workspace_commands.h) does the work for both
  drags. It writes the folders preference once, then pins and orders the tabs.
- Checked live in the QA build:
  - Today's "Deep page" dropped on the pin "example.org/paper" inside Deep dive
    made a folder there holding both, and the dialog renamed it "Reading";
  - the pin "Example Domain" dragged out of Research onto "example.org/paper"
    made a "New Folder" inside Reading holding both;
  - after the round 1 fixes, a pinned split view dragged over the pin "Deep
    page" lit nothing and dropped back in place, and a Today tab dropped on a
    loose pin made a folder holding both and opened the Rename dialog.
- Also run:
  - sidebar policy smoke (DROP_ZONES_PASS with pin ranking, ROW_DROPS_PASS with
    the "onto" band);
  - the runtime, Profile, no-AI and extension-shortcut smokes;
  - onboarding QA 69/69.
- Understood while testing: dragging a loose pin reorders the pinned list
  live, so the folders below it shift up or down a row as it passes.
  Whatever is outlined under the pointer at release takes the drop.
- Still open for D1:
  - the landing animation and the 250 ms of ignored clicks after a drop;
  - autoscroll and refusal text for Chromium's own tab drag;
  - an empty row after a session restore, until the sidebar next rebuilds;
  - checking the page split drop live;
  - a tab dragged to a window on another Space keeps its own Space, so that
    window hides it until it shows that Space;
  - removing a Favorite in any other way (Tab > Add or Remove Favorite, or
    dragging it out of the grid) keeps the Space it was saved in, so in a
    window on another Space it vanishes.

Drop zones, part 2 (Crest study D1, 2026-11-18):
- Pins inside folders and folder headers can now be dragged. A pin can go:
  - to another place in any folder's list, or the Space's top level;
  - into a folder;
  - to Today (it is unpinned), including the empty space below Today's rows;
  - onto the Favorites;
  - onto another Space's icon.
  A folder can go before, after or into another folder, or to the top level.
- Placement follows the sidebar's rows (`crescent/sidebar_row_drop.h`):
  - on a pin row, the top half places before it and the bottom half after it;
  - on a folder header, the middle half drops into the folder;
  - the top quarter of a header places before the folder;
  - the bottom quarter places first inside an open folder, or after a closed one;
  - between rows, the nearer row decides;
  - below the last row, the drop goes to the end of the top level.
  A line or an accent outline shows where the drop will land.
- What can't be dropped shows why, next to the dragged row, and nothing
  happens on release:
  - "A folder can't go inside itself";
  - "Folders can't nest that deep";
  - "Folders can't be Favorites";
  - "Folders stay with the pinned tabs" (Today);
  - "Folders can't move to another Space yet".
- Near the top or bottom of a list, it scrolls. Esc puts the row back. The
  dragged row fades while it is lifted.
- Split views inside folders aren't draggable yet.
- Folders that sit next to each other between two pins keep the order of the
  saved folder list, so a drop now reorders that list too
  (`OrderFolderRecords`). Before this fix, a folder dropped above its
  neighbour landed below it.
- Code review 1 fixes:
  - a window closed mid-drag no longer removes the ghost from a sidebar
    that is being destroyed (`CHECK(!iterating_)`), or calls into a
    half-destroyed folder panel;
  - dropping a row in the slot it already holds (just after the row above
    it) leaves it there. Before, it moved to the end of its list;
  - whether a folder is open comes from its collapsed bit, not from
    whether rows show under it. A collapsed folder that shows kept tabs is
    closed; an empty open folder is open;
  - just under an open folder's header is the start of its contents;
  - while a drag autoscrolls, folders it brings into view are built, so
    the drop can land in them (`BuildIncoming`). Nothing already built is
    torn down until the drop.
- Checked live in the QA build, against the logged drop target each time:
  - a pin in Research dropped on the Favorites became a Favorite;
  - one dropped on the collapsed Deep dive joined it;
  - one dropped on Beta's icon moved to Beta;
  - one dropped in the empty space below Today went to the end of Today;
  - a pin moved into Research after its split, then above the split;
  - Deep dive moved out of Research to the top level, then above Research;
  - Research was nested into Deep dive;
  - the five refusals each logged their reason and changed nothing;
  - after the review fixes: Research dropped back into its own slot under a
    collapsed Deep dive stayed put, and dropped on the bottom quarter of
    the empty, open Deep dive it went first inside.
- Also run:
  - sidebar policy smoke (ROW_DROPS_PASS, including the folder-list
    reorder);
  - theme smoke;
  - the runtime, Profile, no-AI, extension-shortcut and Keychain smokes;
  - onboarding QA 69/69.
- Not checked live:
  - what shows mid-drag (the line, the outline and the refusal ghost): the
    test tool can't hold a drag still for a screenshot;
  - autoscroll and Esc, for the same reason;
  - closing a window mid-drag, and building folders during autoscroll:
    checked against Chromium's view destruction order and the panel's
    build code only.
- Seen while testing, not changed here:
  - after a session restore, an empty row stood between the pinned list and
    Today until the sidebar next rebuilt;
  - a loose pin dragged by Chromium's own tab drag onto the header of an
    open, nested folder joined the outer folder instead (part 1's hook).
    Part 3 looks at both.

Drop zones, part 1 (Crest study D1, 2026-11-17):
- A tab dragged in the sidebar (from Today, the pinned list or the Favorites)
  can drop on a folder: it joins that folder, pinned. Expanded folders take
  the drop anywhere in their block, and the innermost folder wins. A collapsed
  folder takes it in the middle half of its header row; the quarter-row bands
  at a folder's top and bottom still reorder.
- A tab can drop on another Space's icon in the footer: it moves to that Space,
  keeping its section. Favorites belong to every Space, so no icon takes them.
  Other Profiles' Spaces are not offered.
- The folder or icon under the pointer gets an outline in the Space's accent
  colour. While a target is shown, the dragged tab keeps its place in the list,
  so the folder doesn't slide out from under the pointer.
- The drop counts only if the pointer is still inside that zone when you let
  go.
- The resolver (`crescent/sidebar_drop_resolver.h`) ranks zones by kind (a
  Space icon, then a folder), then depth, then size; it is tested in
  `sidebar_policy_smoke`. The hooks are in Chromium's tab drag (patch 0004):
  the pending drop is set in `GetTabDragTarget` and applied after the drop,
  like the existing pin and unpin sections.
- Not included yet:
  - dragging pins out of folders, and dragging folders;
  - dropping a tab on a tab to make a folder;
  - refusal messages;
  - autoscroll while dragging;
  - the landing animation.
  Dropping on the page uses Chromium's own split drop zone (it needs a
  pause at the page's edge); I didn't confirm it live here.
- Checked live in the QA build:
  - a Today tab dropped on Research joined it, pinned;
  - a loose pin dropped on the nested, collapsed Deep dive joined Deep dive.
    Before the fix that holds tabs in place, the same drop landed in Research,
    because the pins reordered under the pointer;
  - a Today tab dropped on Beta's icon moved to Beta, and a pin dropped on
    Alpha's icon moved to Alpha, still pinned;
  - a screenshot mid-drag showed the outline around Research.
- Also run: sidebar policy smoke (DROP_ZONES_PASS), and the runtime, Profile,
  no-AI and extension-shortcut smokes.
- Onboarding QA 69/69 (a first run stopped after 11 checks while a macOS
  prompt for the dev build's access to the Downloads folder was waiting).

Space pager, part 3 (port plan U7, 2026-11-17):
- While you swipe, the neighbouring Space's lists slide in beside the current
  ones. Each Space's pinned list (below the Favorites) and Today list are
  pictured from their layers whenever the Space comes to rest or a swipe
  starts. The pager keeps the eight most recent pictures, for the session only. A
  Space not seen yet this session slides in after the switch instead.
- On release, the switch happens under the picture, then the live lists
  replace it. Across Profiles the same picture slides in, then the other
  Profile's window takes over.
- The sidebar backdrop blends toward the neighbour's look as far as it shows
  (its theme, or an imported Arc Space's colours). The switch then keeps that
  look, so nothing jumps back. A swipe that springs back fades the blend out.
  Text and accent colours still change at the switch.
- Fixed: a Space sliding in after a switch could show the old Space's
  neighbour beside it.
- Checked live in the QA build, slowed ten times (local build only):
  - Alpha to Beta: Beta's lists came in after the switch (no picture yet). In
    the mid-slide frame, the backdrop was a third of the way from Alpha's
    brown to Beta's blue.
  - Beta back to Alpha: Alpha's picture slid in, the backdrop turned brown,
    and Alpha came to rest with exactly its own colours.
  - Across Profiles: from Personal's Alpha to the Default Profile's Home and
    back, the neighbour's picture slid in first, then the other window took
    over.
  - Also run: theme smoke (4,008 checks), onboarding QA with no failures, and
    the runtime, Profile, no-AI and extension-shortcut smokes.

Split views inside folders (port plan U10, 2026-11-17):
- A pinned Arc split of two pages inside a folder now imports as a split view
  too, its panes in that folder (before, only splits at the top of a Space
  did). In the folder it is one row with its panes side by side; either pane
  opens the split, and it takes one place in the folder's order.
- The native pinned list no longer shows a split whose panes belong to a
  folder on screen; the folder shows it. Folder previews list split panes.
- Only splits of three or four pages still become folders (Chromium shows two
  panes); the review says "Crescent shows split views of two pages."
- Checked: `test-arc-import-shapes.py` (a pair inside Research is a pinned
  split with both panes in Research and no issue; a split of three pages is a
  folder with the issue); `test-browser-import.py` 38/38; onboarding QA 69/69;
  the runtime and Profile smokes. Live in the QA build with a synthetic Arc
  library holding a split inside Research: Research showed Deep dive,
  example.org, then North and South side by side in Arc's order; opening North
  showed the split at Arc's 60/40.

Space pager, part 2 (port plan U7, 2026-11-17):
- Favorites stay where they are while the Space's content slides: they belong
  to every Space. Each Favorite tile (and the empty Favorites card) gets a
  layer moved back by the slide's offset for as long as the content is away,
  then loses it.
- The sidebar's backdrop crossfades from the old look to the new one over
  240 ms whenever its look changes at the same size: a Space switch by
  swipe, keyboard or click, or a theme change. Reduce Motion switches at once.
- Still not included from Crest: the neighbouring Space visible while
  dragging, text and accent colours blended during the slide, and a
  snapshot slide across Profiles.
- Checked live in the QA build with the slides and fade slowed ten times (a
  local build only): mid-slide, Beta's and then Alpha's content were shifted
  while both Favorite tiles stayed put; each Space came to rest with its own
  backdrop (Alpha's warm gradient, Beta's grey). The fade itself finished
  between window captures. Theme smoke (4,008 checks), onboarding QA 69/69,
  the runtime and Profile smokes.

Space pager (port plan U7, first part, 2026-11-17):
- A sideways two-finger swipe over the sidebar moves the Space's content (the
  pinned and Today lists) with the fingers, one to one. On release it settles
  on Arc's curve, cubic-bezier(0.27, 1, 0.18, 1), at 320 ms a page: past 30% of
  the sidebar's width, or flicked towards a neighbour, the old content slides
  out, the Space switches, and the new content slides in from the other side;
  otherwise it springs back. Where there is no neighbour the content resists.
  Momentum after a swipe never moves or steps again
  (`crescent/space_pager_policy.h`).
- The content moves as layer transforms on the two lists' scroll contents, so
  no layout runs while it follows the fingers.
- Next and Previous (swipe and Opt+Cmd+Right/Left) wrap from the last stop to
  the first when there are more than two stops. Stops still span every Space
  of every Profile, so the wrap can hand over to another Profile's window.
- A horizontal wheel steps when its ticks pass 30% of the width (one tick of a
  macOS wheel is 80 DIP, so one tick steps on a 240 DIP sidebar, as before);
  a wheel never counts as a flick. With Reduce Motion it steps once past 60
  DIP, without motion, as before.
- Not included, from Crest's pager: the neighbouring Space's content visible
  while dragging, the backdrop crossfade and colour blend through crossed
  Spaces, the Favorites band held still (Favorites slide with the content),
  and a snapshot slide across Profiles.
- Checked: `sidebar_policy_smoke` SPACE_PAGER_PASS (one to one, resistance,
  the page clamp, distance and flick choices, a flick back, wrap only past two
  stops, durations). Live in the QA build with an imported Profile (Alpha,
  Beta) and the original one (Home): a wheel tick right went Alpha to Beta and
  Beta on to Home (the wrap, handing over to the other Profile's window); a
  tick left went Beta to Alpha; each time the content came to rest in place.
  The slide itself is too quick for window captures. Onboarding QA 69/69, the
  runtime and Profile smokes.

Pinned outline, split views (port plan PR 13, 2026-11-17):
- A pinned Arc split view of two pages at the top of its Space now imports as
  a split view: its panes become loose pins and are joined natively once, with
  Arc's layout (side by side or stacked, its ratio, the focused pane), or side
  by side at half when Arc's layout can't be read. Chromium keeps it from then
  on. It takes its place in the outline as one row, so folders around it keep
  Arc's order.
- Any other pinned split (inside a folder, or of three or four pages) still
  becomes a folder holding its pages, and the review says so; only those raise
  `split-view-imported-as-folder` now. The Arc import note reads "A pinned
  split view of two pages stays a split view; other split views become
  folders."
- Not included: split views inside folders, and three- or four-page splits
  (Chromium shows two panes). Import parity is still not complete (U10).
- Checked: `test-arc-import-shapes.py` (the fixture's Compare split is no
  folder, is listed as a pinned split, has no issue, and its panes are loose
  pins; a split inside a folder and a split of three pages become folders
  with the issue); `test-browser-import.py` 38/38; onboarding QA 69/69 (the
  new note); the runtime and Profile smokes. Live in the QA build, importing
  the synthetic Arc library: the preview had no split note (3 issues instead
  of 4); Alpha showed Research, My docs, then Compare as a native split row
  (Left and Right); opening it showed both pages side by side, half each.

Pinned outline, visible band (port plan PR 13, study A2, 2026-11-17):
- A top-level folder far from what the sidebar shows is an empty placeholder
  of its last height, so a large imported library doesn't keep every row
  built. It is built again within one screen of the visible area and released
  beyond two screens; the visible area is rounded to quarter-screen steps, so
  small scrolls change nothing (`crescent/sidebar_visible_band.h`). A folder
  holding keyboard focus, or while a row's menu or popup is open, is not
  released. Placeholders keep their height, so scrolling never jumps.
- Each folder keeps one view in the pinned section; a scroll or a layout that
  moves folders across the band builds or releases only those folders.
- The first build of a Space still builds every folder; far ones are released
  once the section has been laid out.
- Checked: `sidebar_policy_smoke` SIDEBAR_VISIBLE_BAND_PASS (rounding, the
  build and release distances, the gap between them, held folders, no visible
  area yet, small scrolls). Live in the QA build with a synthetic Arc library
  of 62 folders (186 pins), all expanded: at the top, Research to Folder 15
  were built and Folders 16 to 59 were placeholders (their rows absent from
  the accessibility tree); scrolled to Folder 20, Folders 07 to 32 were built;
  back at the top, the first ones were built again, with no jumps. Onboarding
  QA 69/69, the runtime and Profile smokes, and the Arc shape checks pass.

Pinned outline (port plan PR 13, 2026-11-17):
- A Space's pinned section is one ordered outline. Folders sit among the
  loose pins as they do in Arc, and inside a folder its subfolders sit among
  its pins. Before, every folder came above the loose pins and a folder's
  pins came before its subfolders, so an imported Arc library lost its order.
- Pins keep Chromium's own order, so dragging them works as before. A
  folder's place is stored in its record (`crescent/sidebar_outline.h`): the
  identity of the pin it sits before (or the end of the list), and a slot used
  while that pin is missing (not restored yet, unpinned, moved away). Nothing
  is written while the sidebar is drawn. Folders without a place, which is
  every folder made before this and every new one, keep the old order.
- The Arc import gives each folder its place from Arc's order.
- Each top-level folder is its own view in the pinned section and is built
  again only when what it shows changes (its folders' names, collapsed state
  and places; its pins' labels, pages, active and selected state; the tabs a
  collapsed folder keeps). Before, any change rebuilt every row. The folders
  no longer scroll inside their own 420 px area; they scroll with the pinned
  section, which Chromium caps at half the sidebar. Imported pages that
  aren't pins yet follow the pinned rows.
- Moving a folder into another folder drops its place, which was among the old
  list's pins.
- Known limits: a pin dropped just before the pin a folder sits before lands
  above that folder, because the folder stays with its pin; placing pins
  beside folders by dragging comes with drag and drop into folders (study
  D1). Keyboard and VoiceOver order still lists the folders before the loose
  pins. Far folders are not virtualized yet (study A2), and a pinned Arc split
  view still becomes a folder.
- Checked: `sidebar_policy_smoke` SIDEBAR_OUTLINE_ORDER_PASS (placing before
  a pin, at the end, by slot while the pin is missing, record order, no pins,
  import placements, record validation); `workspace_registry_smoke` (place
  validated, dropped by Move Folder); `test-arc-import-shapes.py` (Research
  before the loose pin, the Compare split after it, Deep dive before
  Research's own pin); the browser builds. Live in the QA build, importing the
  synthetic Arc library: Alpha showed Research, My docs, Compare in Arc's
  order, and Research showed Deep dive before example.org; opening a folder
  pin, unpinning one, pinning a tab (it joined the loose pins before Compare,
  which sits at the end), dragging a loose pin, and creating a folder (at the
  top, as before) all worked, with folder rows in the panel's margins.
  Also `test-browser-import.py` 38/38, onboarding QA 69/69, and the runtime,
  Profile, no-AI and extension-shortcut smokes.

Floating sidebar (port plan PR 12, 2026-11-17):
- With the sidebar hidden (⌘S), resting the pointer on the left 14 DIP of the
  page shows the sidebar as a card over the page: 7 DIP in from the page's
  edges, the docked width, rounded corners, an outline and Chromium's
  expand-on-hover shadow. It slides in over 200 ms and slides away 300 ms after
  the pointer is more than 30 DIP from it. With Reduce Motion it doesn't slide.
- Built on the vertical tab strip's own machinery. The same view is laid out
  over the page; it never moves to another widget. The hover locks Chromium
  already takes for the strip's menus and drags keep the card in, and the
  address suggestions' lock sends it away. A pointer that crosses the edge on
  its way into the window doesn't reveal it (expand-on-hover's speed test).
- Only the focused window reveals it, and not while a menu or the address
  suggestions are open. It stays while it is in use: a menu, drag or resize it
  started, a text field in it, a popup it opened under the pointer (a folder's
  tabs, a Favorite's preview), a native menu or a window resize. A click on the
  page beside it, the address suggestions opening or the window losing focus
  send it away at once; ⌘S docks it at once.
- The pointer is watched with a window event monitor (as Chromium's
  full-screen exit control does), so the page keeps every click on its edge.
  A pre-target handler on the browser view doesn't work: views hands pointer
  moves straight to the view under the pointer, so it never saw them.
- Settings › Advanced: "Show the hidden sidebar from the window edge", on by
  default (`crescent.sidebar_edge_reveal`; policy wins; in the settings export).
- Not included: Crest's dock/undock morph animation, the edge in full-screen
  video (it is off in content full screen), a sidebar on the right, a
  configurable strip width, and a reveal control for keyboard and VoiceOver
  users (they use ⌘S). Right-to-left mirroring is written but unverified.
- Checked: `sidebar_policy_smoke` FLOATING_SIDEBAR_PASS (card geometry, the
  strip beside a side panel, resting versus crossing, every reveal, stay and
  retreat rule, click-away); `settings_actions_smoke`
  SIDEBAR_EDGE_REVEAL_PREFERENCE_PASS (default on, user off, policy, corrupt
  value, export); the browser builds; onboarding QA 69/69.
- Live QA in the QA build (throwaway Profile, real pointer): with the sidebar
  hidden, resting on the page's left edge revealed the card below the toolbar;
  it stayed on the card and 20 DIP beside it, left about 0.3 s after the
  pointer moved away, and left on a click beside it; a tab's context menu held
  it with the pointer far away, and it left once the menu closed; ⌘S docked it
  at once and the docked sidebar was unchanged; a quick sweep across the edge
  into the page didn't reveal it; with the setting off nothing revealed, and
  turning it back on applied at once.
- Found and fixed in live QA: pointer moves never reached the first watcher
  (see above), and the card repeated the toolbar's back/forward/reload row; it
  now starts with its contents. Not checked live: Reduce Motion, a window
  resize or a folder popup holding the card, and the click rule apart from
  focus loss (the QA tool hands focus back after a click; the policy smoke
  covers it). On dark themes the card's shadow is faint against the frame.

Import review fixes, passwords (code review of PR 16, 2026-11-16):
- A never-save site that still carried a username (older Chromium kept one)
  crashed the browser: Chromium's password store CHECKs that such entries have
  none. Never-save sites now come across without a username or password.
- Importing again with passwords ticked no longer overwrites: Chromium's store
  replaces a login with the same identity, so a password changed in Crescent
  went back to the source's. Logins already in the Profile are left alone, and
  the summary says how many ("3 were already saved in Crescent and were left
  as they are").
- Android sign-ins are stored as HTML forms, so the scheme check let them
  through; they are now told by their `android://` realm.
- The browser checks the sandboxed parser's logins again (one function,
  `KeepImportedLogin`, used on both sides): scheme range, field sizes, count,
  never-save sites clean.
- Login Data and Favicons are read only while their browser isn't writing
  them (an empty `-journal` and an unchanged file), retried briefly, then left
  out and said.
- Decrypted passwords are wiped when dropped. A refused key still imports the
  never-save sites and no longer also reports passwords as unreadable.
- One parser process serves a Profile's icons and then its passwords, and each
  database copy is freed once handed over. Bookmark names for untitled tabs
  are gathered only when a tab needs one.
- Checked: `test-browser-import.py` 38/38 (new: a never-save row with a
  username, an HTML-scheme Android row, an unknown scheme, the browser-side
  checks, a refused key, a busy Login Data); onboarding QA 69/69; the four
  regression suites; live in the QA build (mock keychain) importing the test
  Chromium folder twice with passwords ticked: "3 saved passwords added", then
  "0 saved passwords added. 3 were already saved in Crescent and were left as
  they are." The Profile's store held the 3 passwords once each and both
  never-save sites without usernames.
- Not changed: the mojom struct is still copied field by field on each side
  (a typemap would list the same fields), and the docs' mentions of Crest's
  files stay (Crest is this project's assigned study source).

Import review fixes, breadth (code review of PR 15, 2026-11-16):
- Session replay: a command Chromium can't read now loses only itself. Each
  one is checked once on its own (reading one never depends on another), so a
  bad navigation no longer takes every navigation with it, and nothing is
  copied per round. A session left with nothing to show is reported as
  damaged, not empty. Left-out commands are reported
  (`session-commands-skipped`), as is an encrypted session cut short
  (`session-truncated-tail`).
- Keychain: the welcome page keeps one key per Keychain item while it is open
  and hands it to the import sheet, so Chrome, its Beta and Canary, and the
  sheet that follows ask macOS once. The Keychain check finds Profiles the way
  the read does (no Guest or System Profile), and Arc, whose tabs come from
  its sidebar, no longer asks for a session Crescent doesn't use. A missing
  Keychain item is said apart from a refusal; the wording lives in one place
  (`import_keychain.h`).
- Files: when a newer encrypted copy can't be decrypted, the older plain copy
  is used and said (`encrypted-bookmarks-older-copy-used`,
  `encrypted-session-older-copy-used`). Bookmarks Chrome keeps for the
  person's account (`AccountBookmarks`, `EncryptedAccountBookmarks2`) now come
  across into the same bar and folders. Opera's data-folder Profile is found
  even beside an empty `Default` folder.
- Also: the sheet opened from the welcome page for a browser not found selects
  that browser; the Chromium entry says that another browser's encrypted
  files and passwords stay behind; host-name titles count toward the text
  budget; the onboarding QA checks each source's preview on its own.

Saved passwords and open-tab names on import (2026-11-16):
- Saved passwords come across when the person ticks "Also import saved
  passwords" in the import sheet (owner decision 2026-11-16, reversing the
  port plan's exclusion; Crest does the same). It is unticked by default.
  - The source Profile's "Login Data" and "Login Data For Account" (Chrome's
    Google Account passwords) are read without parsing.
  - The sandboxed parser reads them with passwords still encrypted
    (`login_database.cc`). The browser decrypts them with the source's Safe
    Storage key, which the preview may already have unlocked, so macOS asks
    at most once per import (`login_import.cc`). They go into the new
    Profile's password store as imported entries.
  - A login in both files comes once, the most recently changed. Never-save
    sites come across; federated and Android sign-ins are left out. Firefox
    and Zen passwords stay behind (a different format).
  - The summary says how many were added, how many couldn't be read, and
    whether macOS refused the key. The wording that passwords are never read
    is updated in the sheet, its Keychain note and the welcome page.
- Open tabs are named as Crest names them: the session's title, else the
  host. Crest's own reader (`ChromiumSession.cs`, `SessionDraft.cs`) does the
  same and reads nothing else. Chromium 157 records a title in its session
  file only when it rewrites the file, so tabs opened since then have none.
  Crescent now goes one step further: such a tab takes the name of a bookmark
  of the same page in the same Profile.
- Checked:
  - `test-browser-import.py`, 38 checks. They now include two real-schema
    Login Data files: deduplication, v10 and v11 keys, accents, a never-save
    site, federated and Android rows left out, an undecryptable password
    counted, a refused key, and none read for Firefox. They also include the
    bookmark-named tab.
  - Onboarding QA 69/69 and the four regression suites.
  - **Live in the QA app** (mock keychain): importing a Chromium 160 folder
    with seeded passwords said "3 saved passwords added". The new Profile's
    store held the three passwords, the never-save site and the original
    creation dates.
- Not checked: the real macOS Keychain prompt (QA never touches the real
  Keychain), and real people's Login Data.

Import breadth (port plan PR 11, U10, 2026-11-15):
- One table of import sources (`chromium/crescent/import_sources.h`) now
  drives reading the data folder, favicons, the sandboxed parser, the import
  sheet and the welcome page. Each row gives the browser's name, family (Arc,
  Chromium or Firefox), usual folder, the file that identifies it, what comes
  across and what stays behind.
- New Chromium-family sources: Chrome Beta, Dev and Canary; Brave, Brave Beta
  and Nightly; Microsoft Edge, Beta, Dev and Canary; Vivaldi; Opera and Opera
  GX (including Opera's single-Profile layout from before version 104);
  Comet; and Chromium, which also covers any other Chromium-based browser
  once its folder is chosen. They import what Chrome imports: bookmarks, the
  last session's tabs, and extensions to review.
- Stated plainly rather than left out: what each browser leaves behind
  (Vivaldi's workspaces and tab stacks, Edge's Workspaces and Collections,
  Opera's workspaces, Dia's own tab store, Firefox and Zen bookmarks), that
  passwords, cookies and history are never read, and that Safari and other
  browsers can't be imported yet. Choosing a folder without that browser's
  Profiles names the folder it expects.
- Import parity is not complete: a pinned Arc split view still becomes a
  folder. The import review now says so ("1 pinned split view becomes a folder
  holding its pages. Crescent can't restore imported split views yet."), as
  does the welcome page, and the parser reports
  `split-view-imported-as-folder` for each one.
- The import sheet picks the source from a list (20 browsers) instead of five
  radio buttons. The welcome page lists the five main sources and any other
  browser found on this Mac.
- Checked: the table's invariants (`browser_import_smoke --sources`); every
  new Chromium-family source in its usual folder layout, Opera's older layout,
  the wrong-folder message and an unknown source
  (`tools/test-browser-import.py`, 37 checks, sources never modified); the
  Arc shape checks including the split-view issue; the onboarding QA (69
  checks, now with a detected Brave folder); the regression suites; and live
  on the packaged QA app with synthetic folders: the source list, each
  source's text, the Arc split-view note, the wrong-folder message, and a
  Brave import that created two Profiles recorded as imported from Brave.
- Not checked: a person's real browser data (never read in QA), and Comet,
  Dia or the beta channels' own files. The scripted user below ran through the
  real Chromium, Brave, Edge, Vivaldi and Opera builds.
- Edge-case testing (`tools/import-edge-cases`): one scripted user with three
  Profiles, awkward bookmarks (deep nesting, emoji, RTL and CJK names,
  duplicates, special schemes, credentials in a URL, an internationalized
  domain, oversized names and URLs) and windows (pins, named, unnamed and
  collapsed groups, history, Incognito, popups, closed tabs). It was replayed
  through a browser's own extension APIs into real Chromium-format files, then
  imported and compared with what went in. Found and fixed:
  - A title over 4096 bytes dropped the item, and for a folder everything in
    it. Titles are now shortened and the item kept (`title-shortened`).
  - An empty-title bookmark was named "Untitled"; it now shows its host, as
    the source browser does. An unnamed tab group was named "Folder"; it is
    now "Tab group".
  - The importer's test binary had neither ICU nor locale strings, so an
    internationalized domain or any tab group aborted it. These cases were
    therefore never tested before. The app's import parser was not affected:
    a live import of the same data worked. The test binary now loads both,
    and an in-memory Chrome session with named, unnamed and collapsed groups
    is part of `browser_import_smoke`.
  - Stays as designed: links other than http(s) and about:blank are kept but
    can't be opened; Incognito, popup windows and closed tabs never come
    across; a URL over 64 KB is skipped and reported.
  - Checked live: importing the replayed data created three Profiles with the
    group folders ("Research 🔬" collapsed, "Tab group", "Shopping"), the
    host-named bookmark and the shortened titles.
- Across browsers (2026-11-16, owner-approved): the same scenario replayed
  into official Chromium 160, Brave 1.99, Edge 157, Vivaldi 8.3 and Opera 140
  builds. They were unpacked in a scratch folder, never installed, and each ran
  with a throwaway data folder, a fake home and the mock keychain. Crescent
  then imported each browser's folder. Found and fixed:
  - Chromium 160 writes bookmarks and sessions only encrypted
    (`EncryptedBookmarks2`, `Sessions_Encrypted`): the last stage of
    Chromium's rollout, which also deletes the plain files. Crescent imported
    nothing from it. The reader now decrypts them with the browser's
    "<Browser> Safe Storage" Keychain key (`source_safe_storage.*`). It asks
    only when a Profile has no current plain copy, and the key never leaves
    the browser process. The import sheet and welcome page say why macOS will
    ask before it does, and say so plainly if the person declines
    (`encrypted-bookmarks-locked`, `encrypted-session-locked`).
  - Edge, Vivaldi and Opera write session commands of their own (unknown IDs,
    or Chromium's IDs with their own payloads: Vivaldi's IDs from 21 up are
    shifted by two). Chromium's replay rejects a whole session over one such
    command, so none of their open tabs came across. Unknown IDs are now
    skipped. When replay still fails, each command is checked on its own and
    those Chromium can't read are left out (see the review fixes above).
  - Opera keeps Speed Dials, Unsorted Bookmarks, its own Other Bookmarks and
    Pinboards under `custom_root`, which was reported as invalid; they now
    come across as folders. Vivaldi's and Opera's Trash no longer come back
    (`trash-not-imported`).
  - Opera keeps extension records under `extensions.opsettings`, so none were
    listed. Edge's placeholder records (nothing installed) and extensions a
    browser installed itself (`was_installed_by_default`) are no longer
    offered for import.
  - Each browser's own "Import from Chrome" (Brave, Edge, Opera, Vivaldi) was
    then run on the same Chrome Profile and imported into Crescent: every
    bookmark that browser kept came across. What was lost was lost in those
    browsers' importers. Edge merges duplicates and imports one window's
    tabs; Brave imports no open tabs; Opera keeps groups but not their names
    and offers only the last-used Chrome Profile; Vivaldi turns groups into
    its own tab stacks.
  - The browsers' own behavior, not Crescent's: Opera's bookmarks API dedupes,
    Vivaldi doesn't load tabs an extension opens in the background (no
    history, so nothing to restore), and Edge and Opera rewrite some internal
    pages (`edge://settings/profiles`, `chrome://startpageshared/`).
  - Still left behind, as the source table says: Vivaldi's tab stacks and
    workspaces, Edge's workspaces.

Crescent Cloud sign-in (2026-11-15):
- Settings > Account has a Crescent Cloud card: Sign in to Crescent Cloud, the
  code to check (with Copy Code, Open Page Again and Cancel), the signed-in
  name and email, and Sign Out. Cancelled, expired, offline and too-many-
  attempts states each say what happened and offer to start again.
- Device authorization grant (RFC 8628) with client `crescent-desktop`. The
  polling state machine keeps to the server's interval (at least 5 s), adds
  5 s per slow_down, backs off on errors up to 60 s, stops after three HTTP 429
  responses and never polls past the code's expiry.
- The token is sealed with OSCrypt into `<Profile>/Crescent Cloud/session` and
  never written to prefs; Incognito and Guest can't sign in. Requests omit
  cookies and Origin and refuse redirects; the network policy pins their
  annotation (`crescent_cloud_accounts`) to the accounts hosts. See
  docs/privacy.md.
- `--crescent-accounts-origin` selects dev or a local server; anything other
  than an accounts host falls back to production.
- Checked: `cloud_account_smoke` and `request_policy_smoke`;
  `tools/crescent-cloud-device-check.mjs` against the local accounts server
  (14 protocol checks); the regression suites; and live on the packaged QA app
  against the local server (throwaway Profile, synthetic account):
  - Sign in opened the approval page in a new tab; after website sign-in and
    Allow, the card showed the name and email. Polls were exactly 5 s apart.
  - Signed in after a restart; no accounts request until Settings > Account
    opened. Sign Out revoked only this device's session (the website session
    stayed) and deleted the sealed file.
  - Deny ("Sign-in was cancelled."), Cancel (no polls afterwards), offline
    (server stopped: "Still trying…", then recovered and signed in after
    Allow), and expiry ("The sign-in code expired…", no poll past the
    deadline).
  - NetLog: every accounts request carried the crescent_cloud_accounts
    annotation and none had a Cookie or Origin header. No session token from
    the server appears in any file of the Profile; the sealed file is 0600 in a
    0700 folder.
  - Fixed during the check: the expired state now shows without a redraw, and
    the card's buttons share one row.

Keep Loaded and Unload (port plan PR 10, U3, 2026-11-15):
- The tab menu has "Keep Loaded" (a check item) and "Unload Tab". When Unload
  can't run, the item names the reason ("Can't Unload: On Screen", "Can't
  Unload: Page Asks Before Leaving", "Already Unloaded" and so on).
- Keep Loaded is saved with the tab's session data, and survives restart. It
  stops automatic discards (Chromium reports "Tab is kept loaded"), freezing,
  and closing a pin: a kept pin is only left, and its page stays loaded. A
  kept pin also loads after a restart instead of coming back unloaded.
- Unload uses Chromium's explicit discard, which otherwise skips every check.
  Crescent checks these first, so they protect a page even from the user's own
  Unload: on screen (the active tab or a pane of the split on screen), camera,
  microphone or screen capture, picture in picture (playing or paused),
  playing sound, form input or other edits, and a page that asks before
  leaving. A page can ask only from a frame that has a beforeunload handler
  and has had a user gesture (Blink blocks the prompt otherwise, and unload
  handlers never ask), so a handler alone, as on GitHub, does not block
  Unload. Unload on that tab beats Keep Loaded; nothing else does.
- Crescent does not claim to stop macOS from ending renderer processes.
- Checked live on the packaged QA app, using chrome://discards (internal pages
  enabled in a throwaway Profile): Unload unloaded a background tab;
  Keep Loaded survived a restart; an urgent discard left the kept tab loaded
  while the same request discarded an ordinary tab; the beforeunload and
  on-screen reasons showed; closing the kept pin left it loaded while closing
  an ordinary pin unloaded it. Also checked live later: "Can't Unload: Playing
  Sound" while a page played a tone, and "Can't Unload: Picture in Picture"
  with the PiP window open and paused.
- Also checked live on 2026-11-15:
  - "Can't Unload: Capturing" while a page used the camera, granted through
    the real permission prompt.
  - Freezing, with its features turned on for a throwaway Profile: the
    ordinary background page kept being frozen, while the kept page received
    no freeze event after Keep Loaded and stayed active.
  - The beforeunload rule: a page that always asks offered Unload until it
    was clicked, then showed "Can't Unload: Page Asks Before Leaving"; a page
    with only unload and pagehide handlers offered Unload.
  - Unload while its folder was collapsed (see the sidebar entry below).

Notices, "Use Both" shortcuts and command bar (port plan PR 9, 2026-11-15):
- Notices use Chromium's toast system, informational only, and stay on screen
  for about as long as they take to read (1.5 s plus 60 ms per character,
  2.5–6 s). The zoom bubble has no anchor when the theme hides the toolbar, so
  the zoom level shows as a notice instead, updated in place on repeated
  presses. Chromium's own download bubble still appears without a toolbar, so
  downloads get no extra notice.
- Shortcuts have three priorities: Browser first, Use both, Website first.
  With Use both the page gets the key first; if it keeps it, "Press ⌘S again:
  Show / Hide Sidebar" appears after 250 ms, and a second press within 2 s runs
  the command before the page sees it. Show / Hide Sidebar (⌘S), Find (⌘F)
  and Print (⌘P) default to Use both. The saved settings move from a boolean
  (version 1) to a named priority (version 2) on the next change; version 1
  choices keep their meaning.
- The command bar finds every command in the shortcut catalog that can run on
  the current page, also by initials ("fip" finds Find in Page), plus Spaces
  and folders by name. The best matching command and place always keep a row. ⌘↩ opens a page in a
  background tab, ⇧⌘↩ in a new tab and ⇧↩ in Split View; Option does nothing
  (no Quick Window). Typed text that led to a page is remembered in the
  omnibox shortcuts store (this Profile only, never in Incognito, cleared with
  history). Shift+Delete removes the selected suggestion through its provider.
- Fixed during QA: showing the sidebar from the keyboard left the address field
  collapsed until something else relaid it out.
- Checked live on the packaged QA app (throwaway Profile, a synthetic page
  that keeps ⌘S): the zoom notice and its in-place update; the press-again hint,
  the second press hiding and showing the sidebar while the page counts only
  first presses, and a page that ignores ⌘S toggling at once without a hint; a
  catalog command found by initials and run; Space and folder rows (the folder
  row switches Space and expands the folder); ⌘↩, ⇧↩ and Shift+Delete; the
  three-way choice in Settings, saved as version 2. Also checked live later:
  Find (⌘F) as Use both on a page that keeps ⌘F (the second press opened the
  Find bar; the page counted only the first). Also checked live on
  2026-11-15: Print (⌘P) as Use both ("Press ⌘P again: Print", the second
  press opened print preview, the page counted only the first) and text
  editing shortcuts in a text field. Not checked live: IME (it needs a change
  of the system input source) and learning (only the shortcuts store write is
  new).

Sidebar polish (port plan PR 5), live checks on 2026-11-15, packaged QA app,
synthetic folder fixture (`tools/chromium-folder-preview-qa.mjs`):
- A collapsed folder kept listing its pins through Unload ("Already
  Unloaded", still shown), a switch to another Space and back, and closing a
  loaded pin (it became a saved pin and stayed listed). Moving a pin out of
  the folder dropped it ("2 tabs shown" to "1 tab shown").
- Collapsing the folder from a second window collapsed it in the first, which
  kept its active, loaded pin listed.
- Moving the pointer straight from one Favorite to the next switched the
  preview (GitHub to Linear, both signed out) instead of suppressing it.
- With the folder list rebuilt every 100 ms (a pinned page changing its
  title), hovering the folder row still opened the popup after the hover
  delay (530 ms after the pointer arrived; 164 ms right after another popup).
- Fixed during the check: a hovered folder popup stayed open when the pointer
  left the row straight into the page, because web content reports no exit to
  the sidebar. It now watches the pointer, as Favorites previews do, and
  closes about 200 ms after the pointer leaves.
- Not checked live: the macOS Reduce Transparency and Increase Contrast
  settings (system-wide, left alone) and Gmail or Calendar previews (they need
  a signed-in Google account).

Quarantine shutdown fix (QA58, 2026-11-13): a delayed report from the earlier
QA53 process revealed a real callback-drop SIGABRT during browser UI shutdown.
A deterministic real-Mojo regression reproduced the exact assertion before the
fix. QuarantineImpl now retains responders on its receiver sequence while worker
and reply tasks hold weak completions. Connection closure precedes destruction
of pending responders, and rejected annotation work reports failure. The tests
cover dropped/rejected replies, receiver closure, concurrent responses and worker
shutdown. Native A/B/C downloads keep macOS quarantine metadata, and both normal
quit and confirmed quit with an active transfer exit 0 without crash markers.
See [the crash and regression ledger](../research/chromium/quarantine-shutdown/qa.json).

Library multi-Profile regression (QA57, 2026-11-13): three disposable local
Profiles passed native Archive/search/filter/restore, download isolation,
open/reveal/delete/history removal/cancellation, Media counts, cross-Profile
Space navigation, icon/name refresh and normal restart checks. A third Profile
was created through the native UI. Fixed stale peer metadata/cards, command-ID
lookup collisions, collapsed-folder reveal, progress-time Cancel replacement,
and native/custom Profile name disagreement. The final automated CUA matrix has
explicit per-Profile assertions; normal exit returned code 0 without crashes.
See [the complete test ledger](../research/design/library-multiprofile/qa.json).
Account/Hub sign-in and sync are not implemented. A real long-idle auto-archive
soak and additional split/beforeunload stress were not completed in this pass.

Library visual redesign checkpoint (2026-11-13): footer groups share one baseline,
with Library at left, a centered emoji switcher and plus at right. Separate
Profile and Space icon choices persist; the hover label identifies both. Library
now has the screenshot-led category rail, rounded search/filter header, date
lists, local Media grid and gradient Spaces cards. Active downloads expose Cancel;
selected native tests verify row, partial-file and persisted-history removal.
Original supplied filenames and ordinary collision suffixes remain unchanged.

Native QA found and fixed picker modality, early crash-recovery anchoring, clipped
labels, stale Library refresh targeting, tooltip contrast/visibility and footer
scroll sizing. The selected macOS development checks and their limits are in
[the redesign ledger](../research/design/library-redesign/qa.json). Easels/Boosts
stay disabled. Spaces cards currently cover loaded Profiles with browser windows;
card drag reordering, hover shortcut chips, video frame previews and full Arc
pixel parity remain outside the completed gates.

Library / downloads / archive checkpoint (2026-11-13): the bottom-left archive-box
button opens a recent-downloads popover on hover and a replacement Library
sidebar on click. Downloads show original supplied filenames, relative age and
sandbox-decoded image thumbnails; opening, revealing, confirmed permanent file
deletion and separate history removal use native download commands. Chromium's
safe filesystem naming and numeric collision suffixes remain. No descriptive/AI
renaming was added. Lazy persisted download history now loads on either surface.

Archived Tabs groups local recovery records by date, searches titles/URLs, and
filters by automatic/manual closure and original Space. Restore revalidates
entry identities and the existing split/group integrity rules. Earlier records
without a reason remain visible as earlier records. The native per-Profile cap
is now 1000 entries; this is not a guaranteed retention period in days.

Automated policy/metadata/search checks and full Chromium builds pass. Native
QA verifies hover, file actions, search/filter/restore, Profile isolation and
restart persistence. The oldest of 31 newly closed synthetic pages remains
searchable. The accelerated inactivity test did not establish elapsed-time
closure because session restoration refreshed its activity timestamps; the
policy guards pass, but a long-idle runtime soak remains open. These are macOS
arm64 development checks, not full Arc Library parity or release certification.
See [the QA ledger](../research/design/library-parity/qa.json) and
Arc provenance (not distributed).

Creation-menu / Favorites checkpoint (2026-11-13, QA38): the row-wide new-tab
button is removed from the vertical sidebar. A small plus at its bottom-right
opens an upward-aligned menu for New Space, New Folder, New Boost,
New Split and New Tab (New Easel was removed with Easels; New Boost makes a Boost for the
active http(s) page and opens it, and is disabled on any other page). Native
commands and toolbar actions for New Tab now open the existing command bar in
normal browser windows; actual tab creation waits for acceptance. Selecting an
existing tab or Favorite reuses it. Non-normal windows keep the native fallback.

Every expanded vertical sidebar reserves one empty Favorites row when there are
no Favorites. Four quiet placeholder cells identify the drop area. Its hit area
matches its reserved height, and native dragging converts a today tab into a
Favorite. Favorites and the empty row precede all folder rows. Folder controls
use a distinct view ID from the theme backdrop so Space refreshes can locate them.

Verified with Cua and loopback state assertions: menu open/cancel leaves 3 tabs;
Enter creates exactly one; Switch to Tab reuses ordinary, pinned and Favorite
pages; New Folder/Space/Split execute their actions; split cancellation removes
its untouched pane; empty rows appear in two Profiles and return after removing
the last Favorite. QA38 also verifies dragging with an existing folder and clean
shutdown. The final preview is installed at `~/Applications/Crescent QA/` with
the same QA bundle identity, avoiding per-build notification identities.
See [the QA ledger](../research/design/sidebar-create-parity/qa.json).


Arc-style header checkpoint (2026-11-13): every normal expanded vertical sidebar
uses one compact toggle/back/forward/reload row beside the traffic lights, then a
wide address field above Favorites. The Chromium tab-group/search/collapse
header controls are suppressed in this layout. Archive, Spaces and the creation menu
now live in the footer (New Folder is in that menu). Existing theme colours remain; all five theme choices
use the same header controls. Hidden sidebars retain a leading Show Sidebar
button in the fallback toolbar. Both it and the header button use the same
native show/hide command as Cmd+S.

Verified on the installed QA34 build (`org.crescent.browser.qa`): pointer and
accessibility clicks on the toggle, physical Cmd+S from a webpage text input,
full hide/restore without closing tabs, Back/Forward/Reload against a synthetic
loopback page, address editing through the current-URL command bar, the footer
Spaces menu, all five live theme switches, and normal quit/relaunch. Nine address
presentation checks plus existing native shortcut mapping tests pass; full
Chromium build and patch reverse-application pass. `data:`, local-file and
extension addresses use readable labels rather than encoded content or paths.
See [the native receipt](../research/design/arc-header-parity/qa.json) and
the Arc header reference (not distributed).

Favorites checkpoint (Arc parity, 2026-11-13): pinned tabs flagged as
Favorites show as an icon grid (up to four per row, wrapping) above the pinned
rows, in every Space. Tab → "Add or Remove Favorite" adds the active tab
(pinning it first) or removes it; Cmd+D on a Favorite moves it back to the
pinned rows. Dragging works in every direction: a pinned row or an unpinned
(today) row dropped on the grid becomes a tile at the slot under the pointer;
a tile dropped below the grid becomes a pinned row, or a today row when
dropped among them; tiles reorder within the grid. Changes between today and
pinned are applied on drop (re-pinning mid-drag recreated the dragged view and
crashed). Cmd+1…9 select Favorites first. Favorites belong to every Space:
selecting one keeps the window in its current Space, and menus and commands
treat it as part of that Space. Tiles show the attention dot when a web app's
title carries an unread count ("(3) WhatsApp", "Inbox (12)", Slack's "* ").
The flag persists with pinned-tab state and session restore.

Verified on screen (unlocked Mac, live build, synthetic pages only):
- today → grid, grid → today, pinned → grid (lands in the slot dropped on),
  grid → pinned, and reorder within the grid; no crashes;
- Cmd+1/2/3 following the grid order after a reorder, and Cmd+1/2 from a
  second Space without leaving it;
- unread dots, restore after relaunch, and the Edit menu with a Favorite from
  another Space active (this crashed `WillContextMenuGroup` before the fix).

`pin_state_smoke` covers the unread parser. The grid now precedes folders and retains an empty drop row (QA38). Not yet:
a tab context-menu entry. Evidence: `research/design/favorites/`.

Content framing (2026-11-13): every theme shows the page as a rounded card
(12px in Afterglow and Meridian, 10px elsewhere); only the web page is
rounded, not the area behind it. Chromium's glass frame is now off by default
because Crescent paints its own opaque window. A small darker sliver can
remain where the card's top-left and bottom-left meet the sidebar.

Themes checkpoint (owner-approved 2026-11-13, `design/crescent-themes.html`):
each Profile picks a whole-window theme and customizes it. Prism (default,
Spectrum/Mono), Afterglow (closest to Arc), Lumen, Eclipse and Meridian
(closest to Dia). Our own names and assets only; no Arc or Dia branding. (Third-party brand marks that identify import sources and sync routes were added to the Welcome screen later; their provenance is in `chromium/crescent/PROVENANCE.json` and `THIRD_PARTY_NOTICES.md`.)

- Model: Profile prefs `crescent.theme.id` and `crescent.theme.options`
  (per-theme preset, custom colours, grain, glow, light/dark/auto), resolved
  to colour tokens in `chromium/crescent/themes.h`. `theme_smoke` checks
  contrast for every theme, preset, custom colour and light/dark state
  (3,764 checks), pref round-trips, managed-pref refusal, seed uniqueness and
  the import preselection.
- Whole window: each Profile gives ThemeService a seed colour unique to its
  theme settings plus its light/dark scheme, so Chromium's own surfaces (menus,
  bubbles, New Tab page) follow; `AddCrescentColorMixer` (appended to
  Chromium's mixers) looks the seed up and sets the frame, toolbar, omnibox and
  sidebar tab colours. Extension and policy themes win; unknown seeds (a colour
  chosen in Chrome's side panel) are left alone.
- Sidebar: one painter draws Prism facets, Afterglow's Space gradient with
  film grain and horizon glow, or the tinted fills of Lumen, Eclipse and
  Meridian. Command bar and the copy toast use the theme's panel colours and
  shape (Prism keeps the chamfer; the others are rounded).
- Layout: Afterglow hides the toolbar (as Arc does; the window behaves like a
  toolbar-less fullscreen window) and puts back/forward/reload and a URL pill
  (opens the ⌘L command bar) in the sidebar. Afterglow and Meridian frame a
  single tab as a rounded card inset 8px. With tabs on top or a collapsed
  sidebar the toolbar returns, so the URL is never lost.
- Picking: Settings → Appearance lists the five themes with native previews,
  each theme's preset, light/dark, grain and glow, and "Customize…" which
  opens the onboarding Look step (`chrome://crescent-welcome/#look`) with
  colour pickers and sliders. Onboarding preselects Afterglow when importing
  from Arc and Meridian when importing from Dia.
- Verified: full `chrome` build, `theme_smoke` (3,764 checks) and the other
  smoke targets, exported patches that reverse-apply, the headless onboarding
  QA (now 68 checks: five themes offered, Arc import preselects Afterglow,
  presets, light/dark, grain, custom colours, per-theme memory, Prism Mono,
  `#look` entry, persisted prefs), and a locked-screen window-capture pass of
  every theme on a page, the command bar in each, and the Afterglow copy toast
  (no crash dumps). Evidence: `research/design/themes-apply/` (synthetic
  data and example.org only).
- Verified on screen (unlocked Mac, 2026-11-13):
  - Afterglow: the URL pill opens the command bar, back/forward work,
    collapsing the sidebar brings the toolbar back, and ⇧⌘E splits a today
    tab (pins and Favorites stay out of splits by design).
  - Settings → Appearance: switching to Lumen, Eclipse and Meridian live, a
    preset change (Meridian Moss), and Customize… opening the Look step with
    the current theme preselected.
  - Copy toasts in Lumen, Eclipse and Meridian.
  - Fixed during this pass: text typed in Afterglow light's dark command bar
    was dark on dark. Bubbles used their anchor window's colours and ignored
    their own light/dark override; the mixer now also resolves per light/dark
    mode. `theme_smoke` adds checks for that pairing (4,008 checks).
- Not yet built from the design: Afterglow's crescent edge on the selected tab
  (it is a white pill), per-pane split headers, Meridian's page-title
  breadcrumb, Share button, folding group headers and two-column pins (its
  omnibox is restyled to read as a title instead), and Eclipse's compact rows.
  Small issues seen on screen: a collapsed sidebar shows the folder panel's
  "New Folder" and "Archive" rows truncated ("+…", "Ar…"); the Afterglow URL
  pill shows the end of a `data:` URL; the card's left-edge sliver remains.

Prism design checkpoint (owner-approved design system v0.2, `design/`): the
Prism mark, colour modes, native surfaces and a seven-step onboarding are
applied to the Chromium build. Verified: full `chrome` build, the four smoke
targets (new appearance-pref, icon and Prism surface-painter checks), the 26
native import checks, exported patches that reverse-apply, and a headless
CDP onboarding QA (52 checks at that checkpoint) (`tools/chromium-onboarding-qa.mjs`). Evidence
is in `research/design/prism-apply/` (synthetic data only).

- Icons: `tools/render-prism-icons.mjs` renders the mesh from
  `design/prism-engine.js` (Spectrum and Mono) and installs the product logos,
  vector `product_logo.svg`, iconutil `app.icns`, asset-catalog bitmaps, an
  Icon Composer `AppIcon.icon` and a compiled `Assets.car` through the new
  binary patch `0005-crescent-prism-brand-assets.patch`. macOS renders the
  built bundle's icon as the Prism mark. App-icon styles are now Match Colour
  Mode (default), Spectrum and Mono, drawn natively by a Skia port of the mesh
  (`chromium/crescent/prism_mark.cc`); the old flat styles were retired under
  a new Local State key. The Dock follows the colour mode of the Profile in use.
- Colour mode: Profile pref `crescent.appearance.mode` (`spectrum`/`mono`) in
  Settings → Appearance, exported with organization settings.
- Native restyle: command bar (void chamfered panel, bevel, spectral/titanium
  hairline, facet-split selection, macOS native shadow following the cut
  corners), the "Copied Current URL" toast (Crescent toast only), and a
  paint-only facet wash in the vertical sidebar. These painters are checked by
  pixel assertions and a painter preview, and the live surfaces by the
  foreground QA below. Floating panels are opaque (`prism::kPanel`) because
  native Views have no backdrop blur. Spaces have no colour field, so Spectrum
  uses #8B6CFF and Mono #C4CCD8.
- Onboarding: `chrome://crescent-welcome` replaces Chromium's intro and
  sign-in on first run, and reopens from Settings or the command bar ("Welcome
  to Crescent"). Every control is real: detected sources (existence checks of
  default folders), per-Profile review through the existing reader and
  sandboxed parser, hand-off to the native import sheet with progress from its
  journal, colour mode, sidebar/tabs-on-top, third-party cookie blocking,
  notification opt-in (asks macOS only when switched on; sites then ask) and
  default browser via shell integration. No ad blocker or crash-report option
  is shown because Crescent has neither. Import steps need the
  `CrescentBrowserImportPreview` feature; without it step 2 says so and skips.
  Fonts (Geist, Geist Mono, Instrument Serif; OFL) are bundled and listed in
  `THIRD_PARTY_NOTICES.md`.
- Foreground QA (QA18–QA20, `research/reviews/qa18-cua-round.json`): the
  onboarding, a confirmed import from it (synthetic sources), the command bar
  and toast in Spectrum and Mono, and Settings → Appearance were checked on
  screen. It found and fixed two browser crashes on Shift+Cmd+C (a CHECK when
  mixing toast button colour overrides, then a DCHECK on subpixel text in the
  transparent toast), a renderer DCHECK on the Shortcuts step with
  accessibility on, Enter not continuing from a clicked option, translucent
  native panels, and smaller layout/copy issues. The headless onboarding QA
  now forces renderer accessibility (52 checks). Open: Appearance column
  alignment, toast overlapping the toolbar end, the stock New Tab Page after
  onboarding, an unstyled import sheet, and onboarding in a normal tab.
- Not verified: the macOS notification prompt itself, setting the default
  browser, the Dock icon swap with Match Colour Mode, an automated native test
  for the Prism toast, and non-macOS platforms. Headless QA honours an explicit
  `--force-first-run` (Crescent change to headless init) and reads import
  sources only from `--crescent-import-source-root`.

## Earlier checkpoint — 2026-11-12

Arc keyboard parity, command bar and launch-prompt checkpoint (QA16+): Crescent
no longer starts the macOS notification service at launch (upstream forced it
on every start, and each QA bundle identity plus its Alerts helper prompted
once). The service now starts on the first displayed notification; QA builds
share one bundle identity (`org.crescent.browser.qa`) installed by
`tools/install-qa-app.py`, and automated launches pass
`--disable-features=SystemNotifications`. This is code-verified; the system
prompt itself was not observed. First-run and other branded product strings now
say Crescent (644 messages; Chromium project credits kept). A DevTools check
(`tools/chromium-first-run-strings-qa.mjs`) read "Set Crescent as your default
browser" and "Start Crescent" on chrome://intro; non-English locales fall back
to English until translated.

New Arc-parity shortcuts (macOS): the native command bar on ⌘T (new tab on
Enter, nothing on Esc), ⌘L (prefilled, navigates in place), ⇧⌘E and ⌃⇧= (blank
right split pane targeted by the bar; Esc on an untouched pane removes it) and
⌃⌘N (new window with the bar); ⌃1–9 and ⌥⌘←/→ Spaces; ⌥⌘↑/↓ tabs; ⌃⇧[ ] and
⌃⇧1–4 split panes; ⌃⇧- closes only the focused pane; ⇧⌘2 capture; ⌘E
Extensions; ⇧⌘C shows a top-right "Copied Current URL" toast with Share.
Bindable commands without default keys: collapse/expand all folders, view
archive, separate split, duplicate tab. A read-only review found ten issues in
the command bar and parity wiring (retired-bar null use, keys swallowed while
disabled, stray blank panes, open-tab folding in pane modes, pinned splits via
⌃⇧=, multi-selection close, off-Space activation, inactive-window dismissal,
destructive actions outranking search, repeated accessibility focus); all are
fixed. Native CUA covered the command-bar modes in background delivery only;
appearance, toast placement, Share on macOS and the full parity set still need
a foreground test pass. Little Arc, Peek, Library, toolbar toggle, Developer
Mode, the recent-tabs switcher overlay, reveal current tab and Join Meeting
remain unimplemented. Design system v0.2 "Prism" (`design/`) was then awaiting
owner approval; it was approved and applied on 2026-11-13 (see above).


Import implementation checkpoint: [the import plan](../import-plan.html) now
records the native preview and its remaining requirements. The preview is
hidden by default and requires `--enable-features=CrescentBrowserImportPreview`.
Synthetic source readers/converters and lock/identity/graph checks pass; native
Profile publication, extension Store installation and complete source fidelity
remain unverified. CUA reached the QA01 Import sheet and folder picker; macOS
Downloads access is awaiting user action, and Dia starts at sign-in.
See [the evidence and limits](../research/import/implementation-preview.json).
The full requested import milestone is unfinished.

Latest-three-commit review: three P2 findings are fixed in QA32, installed as
`org.crescent.browser.qa.settingsnext32`. Quote selection survives switching
tabs and same-document navigation, while renderer validation still rejects
editable/password/stale selections. Windows/Linux quote copy now uses
Ctrl+Shift+Q, avoiding the Markdown-copy binding; that table has a regression
test, but those platforms have not been run. Idle folder rows no longer each
validate the full registry during every sidebar refresh.

The complete Chromium build, focused policy/shortcut/manifest/download checks,
five extension-command cases and normal/forced-flag no-AI checks pass. Native
macOS QA32 verifies quote copying through the button and physical shortcut,
background selection clearing, navigation, nested Unicode folder search,
saved-pin opening and quit with a popup active. All exercised synthetic Profiles
saved Normal exit state. This does not establish full settings parity or a
measured large-folder speedup. See the
[review and validation report](../research/reviews/settings-latest-review.json).

Folder previews/no-AI checkpoint: QA31 is packaged and installed as
`org.crescent.browser.qa.settingsnext31`. The Previews sheet and searchable
folder popup pass selected automated/native cases: hover without page loads,
nested/custom-title/URL search, saved-pin opening, On/Off, same-Profile window
updates, separate Profile/empty state, and restart/quit lifecycle. Live QA found
and fixed AX-set text failing to filter and an incorrect modal type that
aborted sheet creation. Both exercised Profiles finish with Normal exit state.
Exact Arc visuals/timing, direct Space mutation with the popup active, hostile
reentrant callbacks, provider previews and cross-platform behavior remain open.
See preview cases (not distributed).

Normal/forced-flag startup, native eligibility and UI tests pass for the listed
built-in AI components, Glic, Contextual Tasks, composebox, Settings/NTP and
omnibox gates. Native QA caught an address-bar entrypoint missed by metadata
checks; the shared eligibility gate, popup gate and macOS menu item are now
disabled/removed. PDF stays registered and all five ordinary extension command
regressions pass. This is bounded coverage, not proof that every inherited AI
service or compiled ML library is absent.
See no-AI scope (not distributed).

Earlier local quotes and interactions: that package was
`build/qa-settings-next-23/Crescent Browser.app`, installed as
`org.crescent.browser.qa.settingsnext23`. Local Shared Quotes uses standard
highlight links, an optional automatic selection action and the independent
Control+Shift+Command+C shortcut. Renderer text validation rejects stale or
editable selections. Live QA found and corrected missing selection-clear
notification; clear/navigation, private suppression, manual copy while Off,
asynchronous text mutation, two-Profile isolation and restart checks pass.
Arc hosted image/share-link, copy-image and context-menu parity remain open.

Profile-local native sound/haptic preferences now gate pin/reorder feedback.
The macOS Pop sound is used; no Arc assets are copied. Preference policy,
On/Off, native pin/context-menu/reorder, isolation and restart checks pass;
physical audio/tactile output is unverified. Opt-in webpage-top dragging passes
native On/move, Off/no-move and outside-strip/no-move checks. Exact Arc hit
regions and full split/PWA/fullscreen/cross-platform behavior remain open.
Nine focused settings markers, quote/shortcut/PWA checks, 13 manifest tests,
three download tests and the complete browser build pass. The latest editable
catalog has 42 commands. See interaction cases (not distributed)
and quote cases (not distributed).


The observed Arc More menu contains Extension Shortcuts. Crescent now exposes
that route in its native Shortcuts panel. Five headless checks cover the empty
message, actual MV3 command display/update, binding restart with explicit CLI
fixture reload, Profile-specific binding preferences, narrow layout and Crescent
scope wording. Native QA23 verifies source-Profile routing and real recording;
the visible empty status message was screenshot-verified after an AX matcher
miss. This does not certify Web Store installation or Arc extension import.
See extension shortcut evidence (not distributed).

Earlier shortcut customization: that package was
`build/qa-settings-next-16/Crescent Browser.app`, installed as
`org.crescent.browser.qa.settingsnext16`. The 41-command editor supports native
recording, validation/conflicts, unassign, browser/website priority and reset.
Focused settings tests, existing shortcut/PWA checks, 13 manifest tests and
three download regression tests pass. Native QA16 verifies recording existing
menu keys, repeated recording, Escape, two-Profile updates, website consumption
and fallback, post-record typing, reset and focused restart/default dispatch.
QA found and corrected an accessibility assertion, cursor timer/focus behavior,
and native menu keys escaping recording. Closing a recording editor and an
ordinary quit/relaunch pass. Direct quit during recording, complete Arc command
inventory/overflow, other layouts and Windows/Linux remain unverified. See
cases and limits (not distributed).

Earlier shortcut search: its package was
`build/qa-settings-next-08/Crescent Browser.app`, installed as
`org.crescent.browser.qa.settingsnext08`. A 41-command catalog and native
seven-shortcut guide use platform primary bindings. Automated modifier/mapping
checks and native accessibility/physical-key search, no-match, clear and panel
lifecycle checks pass. QA caught and fixed accessibility-set text not filtering
and legacy hidden aliases taking precedence over Cocoa menu labels. Profile
removal with the new metadata observers also passes Cancel, acceptance,
survivor and deferred cleanup checks. At that checkpoint, remapping, recording, website priority,
reset/overflow and complete Arc command inventory remained unfinished. See
shortcut evidence (not distributed).


Earlier additional local settings: that QA package was
`build/qa-settings-next-05/Crescent Browser.app`, installed as
`org.crescent.browser.qa.settingsnext05`. Document-provider routing, direct
confirmed Profile removal, saved unloaded Space counts, a restore-session
switch, automatic Picture in Picture, translation-prompt reset, allowlisted
local organization/tab export and vertical icon radio rows have selected
automated/native coverage. QA caught a native Profile-creation accessibility
title regression; metadata observation now updates the visible and accessible
names immediately. See cases and limits (not distributed).
This is still partial settings parity: provider authentication, complete export
restore, full shortcut editing/search, ordinary previews, Little Crescent/Peek,
Account continuity, signed updates and additional Advanced behavior remain.


Earlier settings review fixes: that QA package was `build/qa-settings-fixes-01/Crescent Browser.app`,
installed as `org.crescent.browser.qa.settingsfixes01`. The four findings from
`e7b089b` are fixed, plus cross-window rename accessibility. Automated checks
and native two-window/two-Profile, unload/reload, restart, fresh-download,
collision and Save-cancellation checks passed. Native downloads used the
repository’s synthetic mock-keychain setup; Windows/Linux and production
Keychain behavior remain unverified. See regression evidence (not distributed).

Earlier settings controls batch: the QA app was
`build/qa-settings-controls-04/Crescent Browser.app`, installed with identity
`org.crescent.browser.qa.settingscontrols04`. Explicit Profile Rename, the
combined default/custom/Ask download selector and Space counts for loaded
Profiles have selected automated/native coverage. Native tests verify real
download destinations, supplied names and response bytes; picker/Save cancel;
two-Profile isolation; restart; and current-Profile Space-count updates without
reopening settings. QA found and fixed duplicate Rename sheets and a stale
accessible window name. Unloaded Profile counts and full Arc settings parity
remain unfinished. See cases and limits (not distributed).

Native settings foundation (2026-11-11): the separate macOS settings window
matches the observed Arc frame of 684 × 650. Existing Profile selection,
default search selection, suggestions, download prompts, archive intervals,
startup behavior, full URLs, quit warning and selected native settings routes
passed synthetic Cua checks, including restart and Profile isolation. Six
original Crescent icon styles pass raster tests and native selection/restart
checks. That foundation milestone used `build/qa-settings-06/Crescent Browser.app`, installed with
the isolated identity `org.crescent.browser.qa.settings06`; all 518 installed
component-library hashes match the signed package.

This is **partial settings parity**. Account continuity, previews, smaller link
windows, Peek, routing, editable shortcuts, automatic updates and additional
Advanced behavior remain. Auto-archive policy tests protect active, pinned,
grouped/split, media/capture and unload-sensitive tabs; an actual 12-hour timer
expiration and whole-composite expiry have not been live-tested. The icon
changes the running macOS app icon, not signed bundle/Finder artwork. The Dock
image itself was not visually inspected. Windows/Linux runtime remains
unverified. The 67-control ledger distinguishes every implemented, pending
and owner-excluded control:
settings parity (not distributed),
native QA evidence (not distributed).

The follow-up understanding review (not distributed)
records 12 gaps in our Arc reference model. Existing Crescent QA remains valid
for its stated cases; it does not establish Arc behavioral or visual parity.
The bottom Arc Profile action is AX-labeled “Autofill,” but its purpose has not
been verified. The expanded REA pass remains truncated and supplies no
decompiled settings algorithms. No browser implementation changed in this
review.

Repository review follow-up (2026-11-11, baseline `ff20fc1`): all five
findings are fixed. Split replacement preserves the destination Space, live
split-swap unpin clears saved metadata, already-discarded pins keep their stash
marker, close fallback selects collapsed tabs in the same Space, and sidebar
filtering validates/indexes folders once per pass. The full Chromium target
rebuilt successfully (58 actions); all focused automated checks and synthetic
native Cua cases passed. The signed QA bundle is
`build/qa-review-fixes/Crescent Browser.app`. Evidence and explicit limits:
[review-fixes-2026-11-11.json](../research/chromium/review-fixes-2026-11-11.json).

## Implemented and tested

- Full Chromium `chrome` browser target, with Crescent macOS identity, native
  left-side tabs by default and Cmd+D/Ctrl+D pin mapping. The macOS native UI
  verifies Cmd+D's key equivalent and pin/unpin state through background
  accessibility; hardware key delivery and Windows/Linux runtime are untested.
- Current self-contained QA app: `build/qa-settings-fixes-01/Crescent Browser.app`,
  with the installed isolated copy using `org.crescent.browser.qa.settingsfixes01`.
  Earlier QA builds have separate historical receipts.
  Its nested code and component libraries pass strict ad-hoc signature checks.
  It opens a native window with Crescent title/About/Hide/Quit labels. This is
  not notarized, auto-updating, a daily-use release or complete Arc behavior.
- Earlier full-Chromium gate builds passed selected MV3 service-worker, native two-pane
  split, content-script, scripting/storage and navigation tests. Two fresh Profiles
  preserve cookie/extension-storage isolation and reopening persistence.
  Evidence is in `research/chromium/crescent-*-result.json`, with native UI images.
- Portable C++20 model: Profile/Space identities, tabs, saved/current URLs, pin/unpin,
  split groups and ratios, close/promotion behavior and graph validation.
- Core test executable passes. Tests cover corrupted relationships, path-safe IDs,
  four-pane limits, focused-pane close/ratio normalization and nested-folder
  split promotion without removing a folder that has one remaining tab.
- Preliminary Arc sidebar importer, based on existing sanitized schema and the
  previously REA-authenticated Zen packaged-source study. No new private Arc data was read.
  Synthetic parser probe reports `IMPORT_TEST_PASS`: one Profile, one Space, six items,
  nested folder, Today tab, 30/70 split and malformed-identity rejection.
- The same parser now has a native Chromium `base::Value` adapter, built through
  GN/Ninja against the pinned browser dependencies. `import_smoke` exited 0 with
  `CHROMIUM_IMPORT_PASS`, including source immutability, split focus/order/ratios,
  item/Space identity rejection, dangling focus and cyclic-folder rejection.
  Source-to-Crescent Profile mappings pass default/custom cases and reject path
  traversal. They provide the local join needed for per-Profile extension restore.
  The CEF adapter also passes a compiler syntax check after the shared-parser move.
- Native extension import planning compiles and exits 0 with
  `EXTENSION_IMPORT_PLAN_PASS`. Synthetic tests preserve Profile binding and
  disabled state, omit browser-internal components, flag unpacked/blocked/legacy
  entries and reject malformed identities. This inventories source metadata only;
  package download, verification, permissions and installation are not implemented.
- SQLite Hub storage component: durable receipts, duplicate request idempotency,
  conflict rejection, vault-scoped ordering/replay and membership revocation.
  Three Node tests pass, including 100 duplicate retries and reopening the database.

## Native stash milestone

Next-20 part 1 is complete: a single loaded pin's native context menu offers
"Replace Pinned URL with Current Page". It captures the committed visible page,
rejects pending/unsafe/split/unloaded states, and preserves the replacement
through close/reopen and restart. Automated policy tests, GPT-6 Astra review,
the review's dry-run-format fix, and native Cua checks are recorded under
`research/steps/01`. The local feature commit is tagged `crescent-part-01`.

Next-20 part 2 is complete: "Reset to Saved URL" navigates a single loaded pin
back to its saved destination without replacing that destination. Compiled policy
tests and import regression probes pass; GPT-6 Astra found no actionable defects.
Native Cua verified reset, saved-URL preservation through close/reopen, and reset
after quit/session restore. Evidence is under `research/steps/02`; local tag
`crescent-part-02`. Synthetic QA uses the mock keychain. Beforeunload, redirects,
pending navigation and stale-menu runtime stress remain unverified.

Next-20 part 3 is complete: single non-split pins have a native rename editor,
Unicode names, cancel, and empty-name reset to the page title. Names survive
navigation, unload/reopen, normal startup and session restore. Expanded vertical
pins use readable rows; collapsed pins retain icons. Five Astra review findings
were fixed across two reviews. Compiled policy tests, two automated non-session
startup/shutdown round trips and native Cua checks are recorded under
`research/steps/03`; tag `crescent-part-03`. Background drag attempts had no
observable effect, so runtime drag reordering remains unverified.

Next-20 part 4 is complete: single pins support a custom Unicode emoji, cancel,
and clearing back to the site icon. The emoji survives unload/reopen, session
restore and two automated non-session startup/shutdown round trips, alongside
the name and saved URL. Background edits leave unloaded pins discarded. Two
Astra findings were fixed: site-icon recoloring and malformed keycap validation.
Native Cua verified colored emoji on an internal Settings pin and clearing on
explicit unpin. Evidence: `research/steps/04`; tag `crescent-part-04`. Theme/DPI
switching, crash-indicator priority and stale modal targets remain runtime gaps.

Next-20 part 5 is complete: loaded single pins show a slash and an explicit
accessible label when their committed URL differs from the saved destination.
Canonical URL, fragment, invalid URL, split, unload and replacement policy tests
pass. Native Cua verifies navigation/return, immediate replacement clearing,
reset and session restore. Astra's split-cache finding was fixed; native split
creation/separation verifies the marker refreshes without another navigation.
Evidence: `research/steps/05`; tag `crescent-part-05`. Split contents swapping
and redirect/error races remain runtime gaps.

Next-20 part 6 is complete: Crescent-unloaded pins have explicit visible and
accessible labels, using actual discard state. Native close, background rename,
collapse/expand, reopen and restored labels pass. Restore uses the native desktop
lifecycle discard route for deferred pins, refreshes their titles, and fetches
cached favicons independently of page loading. Stale unload metadata clears on
a committed primary navigation. Six Astra findings were fixed after expanded
restore QA. The exact signed package passes a synthetic integration test that
checks restored discard state, one unambiguous activation target, a complete
saved document and its active extension marker. Evidence: `research/steps/06`;
tag `crescent-part-06`. The first temporarily visible restore pin may preload;
beforeunload cancellation, untitled pages and cached-favicon appearance remain
runtime gaps. Older completed step bundles were retired; receipts are retained.

Next-20 part 7 is complete: Cmd+S/Ctrl+S toggles the normal browser sidebar,
with a persistent toolbar control and Save Page moved to Cmd/Ctrl+Shift+S.
App windows retain Save Page on Cmd/Ctrl+S. Compiled native accelerator tests
pass in both singleton initialization orders. Astra review findings on fullscreen
parenting and app-window shortcuts are fixed. Native macOS QA verifies full-width
content, intact caption controls, shortcut menu dispatch, compact-state restoration
and unchanged tab lifecycle telemetry. Physical HID delivery, fullscreen transitions,
Windows/Linux and app-window runtime remain unverified. Visibility is window-local.
See `research/steps/07/` and local tag `crescent-part-07`.

Next-20 part 8 is complete: Clear Today (Cmd/Ctrl+Shift+K) closes this
window's unpinned tabs while preserving pins. It captures weak tab identities,
rechecks ownership/pin eligibility, records split history once, and retains a
fresh tab when there are no pins. Astra findings on split history and button
eligibility are fixed. Native QA confirms both fixes, restored two-pane layout,
beforeunload cancellation and the no-pin fallback. Chromium's normal selection
may load a retained pin. The dedicated Crescent Archive UI remains Part 20.
See `research/steps/08/` and local tag `crescent-part-08`.

Next-20 part 9 is complete: Copy Clean URL (Cmd/Ctrl+Shift+C) removes known
tracking parameters while preserving raw functional query parts and fragments.
Common signed queries remain intact; credentials are omitted, including inside
source-view wrappers. Private writes carry Chromium's off-the-record clipboard
protections. Astra's three findings are fixed with URL regressions. Native macOS
clipboard QA passes for ordinary, signed and source-view links; navigation stays
unchanged. Windows/Linux inspect moves to Ctrl+Alt+C to avoid the copy binding.
OS clipboard-history exclusion and physical shortcuts are not runtime-certified.
The legacy Part 1 evidence field is now a list so the HTML progress table renders.
See `research/steps/09/` and local tag `crescent-part-09`.

Next-20 part 10 is complete: Copy Clean Link as Markdown
(Cmd+Shift+Option+C / Ctrl+Shift+Alt+C) shares the URL cleaner and private
clipboard path. Literal title escaping and angle-delimited destinations retain
Markdown punctuation, emoji, encoded parameters and entity-looking URL values.
Eight compiled outputs pass a CommonMark parser roundtrip. Astra's title-fallback
finding is fixed by reading the committed entry's raw title. Native QA confirms
both punctuation-rich titles and clean-URL fallback for untitled pages. Physical
shortcuts, other Markdown dialects and private clipboard OS behavior remain gaps.
See `research/steps/10/` and local tag `crescent-part-10`.

Next-20 part 11 is complete: Create Space stores a local, unsynced UUID/name
registry in the current Profile, with a native browser-modal name dialog.
Malformed/newer data is preserved and invalid Unicode names cannot poison the
registry. Astra's two findings are fixed with actual PrefService regressions.
Native QA confirms empty-name feedback, Unicode creation, restart persistence,
two independent Profiles in one data root, and disabled creation with unchanged
wrong-type saved data. This is registry creation; tab-set switching/assignment
remain Parts 13–15. Capacity is 1024 Spaces per Profile, with 256 UTF-16-unit names.
Windows/Linux and concurrent native dialog acceptance remain unverified.
See `research/steps/11/` and local tag `crescent-part-11`.

Next-20 part 12 is complete: Rename Space uses a native saved-Space chooser
and preserves its UUID, sibling records and Profile boundary. Create/Rename
share one Spaces toolbar popup; default Home initializes once for immediate
renaming. Astra reported no findings. Core identity/atomicity tests and native
rename, invalid-name, actual cancellation, restart, default-Home and malformed-data
regressions pass. Popup windows required exact Cua targets. A premature test flag
was replaced with an actual Cancel receipt and persisted-state verification.
Tab-set switching remains Part 13; Windows/Linux and native permission-change
races remain unverified. See `research/steps/12/` and `crescent-part-12`.

Next-20 part 13 is complete: the Spaces popup switches a window between
separate visible tab sets and remembers each Space’s active tab. New tabs inherit
the selected Space; membership survives session, closed-window/saved-group and
non-session pinned-tab restoration. Clear Today, tab-menu bulk operations,
numbered/relative selection and keyboard reordering respect Space boundaries.
Group insertion keeps one Space per native group, and split creation uses its
pivot/destination membership. The unified horizontal strip is now enabled by
default and shares filtering with the vertical sidebar.

Two GPT-6 Astra reviews produced eleven findings, all addressed. Native Cua then
caught early root registration, orientation-refresh and saved-group restore gaps;
all three were fixed and retested. Cua verified separate Home/Work tab sets,
group-focus exit when creating an empty Space, same-ID pin discard/reopen,
Space-scoped Today clearing, another window surviving a clear, orientation changes,
and a closed window restoring its saved group into Home while Work stays selected.
Five final regression executables and two non-session startup round trips pass;
both pins keep their membership IDs. Evidence: `research/steps/13`; local tag
`crescent-part-13`. Background Cmd+W resolved to Close Window, so the successful
unload check used explicit tab-menu Close. Physical shortcuts, Windows/Linux,
grouped-split collapse and cross-window split drag remain runtime gaps. Explicit
selected-Space persistence, tab moves and folders remain Parts 14–19.

Part 14 persists selected Space per native window through session rebuild and closed-window history. Compiled policy tests pass. Native Cua quit/restart restored Home and Work independently; reopening a focused Home window and a second full restart retained compatible group focus after fixing Astra’s finding. The read-only session probe confirms two independent Space keys, excluding closed windows. Existing-window merge and crash recovery remain untested. Evidence: `research/steps/14`.

Part 15 adds native Move to Space for a captured tab or complete split. The destination is validated by Profile-scoped ID; native saved-group deletion confirmation is retained, with weak identities and current indices rechecked after confirmation. Native Cua covers pin metadata, cancel/accept group removal, grouped-split identity/geometry and quit/restart. Non-default ratios and stale-dialog races remain untested. Evidence: `research/steps/15`.

Part 16 adds flat native sidebar folders scoped to Profile and Space, with single-pin organization and native pin context menus. All five Astra findings were fixed. Native Cua verifies active/selected rows, dynamic titles and / markers, saved close/reopen, orientation changes, grouping-unpin and Space-move cleanup, session restoration, empty-Profile initialization, creation at 1,024 Spaces, and corrupt-pref read-only fallback. Two automated non-session startup rounds preserve an actual folder assignment; an unseeded proof is rejected. The first launch exposed a translucent-label paint assertion; grayscale text rendering fixed it and subsequent launches passed. Split assignment, folder drag/drop and multiselection gestures remain unfinished; nesting, rename and collapse follow in Parts17–19. Evidence: `research/steps/16`.

Next-20 part 17 is complete: native folder options move a folder and its subtree
under another folder or back to the top level. UUIDs and assigned pins stay intact;
current graph validation rejects cycles, cross-Space parents and excessive depth.
Astra's repeated-scan finding was fixed with a per-render child index. Native
three-level nesting, detach/re-nest and final signed-app restart pass. A panel
rebuild/menu lifetime defect found during QA was fixed. Cross-window stale-modal
GUI stress remains unverified; the corresponding policy race test passes.
Evidence: `research/steps/17`; local tag `crescent-part-17`.

Next-20 part 18 is complete: native folder options rename a folder by UUID.
Unicode names and child folders retain parent/child identity and assigned pins.
Atomic helper tests, Astra review, native Cancel/blank rejection/save, exact
saved-state comparison and signed-app restart pass. Evidence: `research/steps/18`;
local tag `crescent-part-18`. Stale dialog and concurrent edits remain UI gaps.

Next-20 part 19 is complete: native folder headers collapse or expand their
contents. Each folder stores its own local collapse state; ancestor toggles leave
child choices intact, including across restart. Automated policy tests, Astra
review and signed native collapse/restart/expand checks pass. Astra's keyboard
focus finding was fixed by restoring disclosure focus by UUID after rebuild.
Physical keyboard delivery remains untested. Evidence:
`research/steps/19`; local tag `crescent-part-19`.

Next-20 part 20 is complete: a local Archive lists recently closed supported
pages in the current Profile and Space, including pages closed by Clear Today.
Logical tab identity excludes still-open beforeunload survivors; eligible whole
splits/groups use native structural restoration. Astra found saved-group reuse
could relocate live tabs or overrun a changed backing group. Both paths now
revalidate saved-group identity and exact backing count/order/URLs; fragments
and changed snapshots are omitted. Native QA verifies ordinary restore,
consumption, cross-Space filtering, and two-page split recovery after restart
with matching order and default divider geometry. The 518 installed component
libraries match the signed source package. Policy/build tests, GN header checks
and all 13 build-manifest tests pass. Evidence: `research/steps/20`; local tag
`crescent-part-20`. The next-20 batch is 20/20 complete within recorded gates.

Archive limits: pinned/legacy/whole-window/unsupported entries and partial or
mixed-Space composites are omitted; native History remains separate. Background
split-chooser attempts replaced the leading pane, so that creation path remains
unverified; recovery used an existing synthetic split. Saved-group mutation and
beforeunload/service-teardown live stress, custom ratios/layouts and active-pane
restoration remain QA gaps. Native signed QA produced no later crash report;
the 11:29 headless abort occurred during macOS application registration under
the restricted shell, and the equivalent startup test passed with host access.
The older sidebar subpixel paint crash was fixed in Part16.

`0004-pinned-stash-lifecycle.patch` now keeps a single pinned tab when explicitly
closed from the UI, discards its live page, and restores its saved URL when
selected. Unpin/repin captures a new saved destination. Local session commands,
rebuilds, discard replacement and restore carry the per-tab metadata; cookies
and site storage remain outside Crescent continuity.

Live Cua testing found and fixed a shutdown bug: collection removal clears
Chromium's pinned flag, which originally erased Crescent's saved destination.
Only explicit unpin now clears it. The final quit/restart/close/reopen test
asserted the original saved URL and active fixture content script. Other native
checks confirmed retained-tab `discarded: true`, ordinary tab deletion, and a new
tab appearing when the only live pin is closed. Repin was verified before the
shutdown correction. Receipt: `research/chromium/stash-native-qa-result.json`.

The app was tested from an identical signed copy in a dedicated local Applications
folder after Downloads access/helper failures. Strict package signing, full
Chromium compilation, focused C++/Python tests and two-Profile isolation/reopen
checks pass. Selected extension/two-pane probes have a separate runtime receipt.

Native shortcuts remain a test gap: Cua sometimes injected keys without an effect
and once resolved Cmd+W to Close Window. Final stash assertions use actual tab
context-menu UI actions. The single-pin Cmd+W confirmation bypass is compiled,
but physical keyboard delivery is not certified. The implemented Saved and `/`
title markers were not observed in the pinned layout. Split/bulk pin close,
beforeunload cancellation, window moves and crash recovery are unverified.

## Compiled, not verified as a usable browser

The macOS arm64 CEF experiment previously compiled at
`build/native/native/bootstrap/Debug/Crescent.app`. Its generated distribution,
bundle and inactive code-sign clone were removed to free Chromium build space;
the source, dependency pin, notices and recorded results remain available.
A local ad-hoc signing/verification step is available in `tools/build-native.py`.
It is not a notarized release or the production foundation.

Its UI code includes sidebar, address/search input, tabs, Cmd+D, new Profiles/Spaces,
custom multi-pane CEF views, selected-file sidebar import and download save-dialog handling.
UI interaction, cookie isolation, download collisions and crash recovery remain unverified.
State currently uses a JSON file plus previous-write backup; this is not the planned
transactional browser model/outbox and is not claimed crash-safe or power-loss-safe.

The code-review fixes prevent all writes for a session whose state load is rejected,
preserving both the original and backup until manual repair and restart. Navigation
waits for an initializing Profile/browser, and closing a nested folder unloads all
descendant views. Focused C++ tests exercise the shared persistence guard, null-view
navigation and nested/pinned subtree collection. The CEF SDK is no longer cached,
so these changes have not been rebuilt or exercised in the full CEF runtime.

Chromium development packaging now requires a successful build manifest and
verifies current inputs plus app/library hashes before producing a receipt.
Ten synthetic Python regression tests cover stale/missing manifests, changed
patches/pins/outputs, unstaged source, input changes during compilation, wrong
targets and overlapping build/package operations.
The browser target was rechecked successfully (`ninja: no work to do`), producing
its first verified build manifest. Packaging first rejected the old unmanifested
output, then produced `build/review-fixes/Crescent Browser.app` with strict ad-hoc
signature verification for 534 Mach-O files and 518 component libraries. Its
receipt records the completed build-manifest hash. Both CTest executables pass.
This packaging-only change does not alter the Chromium browser UI or claim a new
runtime compatibility result. The superseded app bundles were later retired for
disk space; their historical receipts are preserved.

## Failed runtime checks

- Initial tests caught a nested Profile-directory error and asynchronous context
  initialization error; both were corrected.
- Single-window Chrome-style views failed the documented one-Chrome-view-per-window rule.
- The custom-view startup reached browser creation and a load callback, but the full
  extension probe has not passed. A separate single-pane Chrome-style control probe
  also did not reach the expected extension title before timeout.
- Some probes left a GPU helper after main-process termination and logged macOS
  process signature-validation errors. A parser-only native run printed its pass
  marker, then exited 2 after the CEF teardown watchdog. The overall native run is
  therefore a failure, even though the parser assertions passed.
- The latest runtime smoke script terminates its own process group on completion.
  No renderer sandbox was disabled to force a pass.

## Production architecture consequence

Opus 5.5 at xhigh completed an independent plan review. Its report is
`research/reviews/opus-plan-review.md`. Source-backed CEF constraints on extension
APIs in split panes and programmatic extension installation mean that stock CEF is
not the production base. Chromium's full `chrome/` browser layer is the selected
implementation direction. A pinned checkout, toolchain hooks and native parser
build now work; the full browser target compiled successfully and native UI integration
remains unfinished. The C++ model, import rules/fixtures and Hub journal
can be reused through explicit adapters. No general extension compatibility waiver
was taken and no full Arc parity or performance claim is made.

## Outstanding work

Refreshed 2026-11-23. The list written on 2026-11-12 was a checkpoint of a browser that had one window and no Spaces;
most of it has since been built, and it is kept here as what is true now.

1. **Native Crescent UI on the compiled Chromium browser**: built widely (sidebar, Spaces, folders, Favorites, the command
   bar, split views, Peek, Quick Window, the Library and Archive, onboarding, the theme editor, Settings). What is left is
   listed per feature above under "Left" (for example the sidebar on either edge, tab scale and spacing, a 2×2 split
   grid, Peek's size settings, keychain-loss resilience).
2. **The sidebar model on the TabStripModel and Profile services**: done (stash metadata on each tab, Space and folder
   records in the Profile's prefs, pins kept in step across windows).
3. **Transactional browser persistence, recovery and undo**: not done as a journal in the browser. Crescent's state is
   Profile prefs, session-service extra data and Chromium's own restore; the Hub's journal is transactional but is not
   connected to the browser.
4. **Arc import**: Spaces, pins, folders, Favorites, split views, looks and the review of what comes are done, including
   a round trip through Crescent's own export (now with the Archive). History, shortcuts, extension lifecycle and the
   rollback of an import are partial; see the import checkpoint below.
5. **Extension APIs, store and update paths, native helpers, source-version limits**: tested on selected MV3 and native
   cases only; no general compatibility claim.
6. **Download-name policy**: done (2026-11-22).
7. **Codecs and DRM, signed updates, permissions, threat protection**: codecs and DRM are owner decisions, not built.
   Signed updates: the release builder signs from a plan, makes the DMG, drives notarization and signs and checks update
   manifests (all dry-run by default, never run with a real identity); the browser's own updater and verifier are not
   written.
8. **Hub, pairing, encryption, mobile clients, managed hosting**: the protocol, a self-hosted service and a client library
   are built and tested on loopback (`docs/hub.md`); the browser does not use them, there are no mobile clients, no
   Workers adapter, no Crescent Cloud and no independent crypto review.
9. **Windows, Linux, Android, iOS**: not built. `docs/portability.md` maps the macOS dependence of the code.
10. **Benchmarks**: a harness exists and has run once on the development build, which is not a budget result; Arc does not
    start on this macOS, so no comparison with it has been or can be made here.

The before-December target remains an owner target, not a validated delivery promise. No deployment, domain purchase,
publication or source-browser data modification occurred. No source-browser credentials were read.

## Source engine follow-up

REA's static framework plist inspection records Arc 1.170.0 build 89123 on declared
Chromium 156.0.8078.48. Evidence is Arc ledger engine-plist.evidence.json (not distributed)
(`ev_c1a90f77fb59c7d4b84720835ebf0d8c17c0c0af053924123c5b1e37fcd31fd8`).
The source-build receipt is Arc ledger source-build.json (not distributed). This is declared
metadata, not an executed-engine digest or proof of migration compatibility.

## Build-environment follow-up

Xcode 27.2 (27B52), macOS SDK 27.2 and Metal Toolchain 27B47 are installed. License
acceptance and first-launch setup passed; an Objective-C++ program ran and a small
Metal shader compiled successfully. Global developer selection remains unchanged.
The official Chromium Mac Stable feed and tag resolve 157.0.8103.51 to commit
`653674df293788cf4932c40d914e9e15b41a2d31`; this pin and the downloaded official
depot_tools revision are in `tools/chromium-target.json`. The initial recorded hash
was malformed and was corrected against the feed, tag and cached VERSION file.
The small/shallow checkout is complete. All 143 Git dependency revisions match
the gclient manifest after repairing one interrupted dependency checkout. Hooks
and GN generation passed. The full `chrome` target exited 0 at 13:56:45 UTC.
Compilation uses a local six-job component build and a 15 GiB free-space stop.
This is a development component build, not a signed or benchmark-ready release.

The first attempts exposed an incomplete dependency, inherited CLT SDK/library
overrides, missing Metal tools and an inappropriate compile deployment-target
override. These were corrected without weakening compiler warnings or the renderer
sandbox. The accepted macOS 15.4 app minimum is set separately from Chromium's
supported compile deployment target.

About 17 GiB of redundant, Crescent-generated seed mirrors were removed only after
checking that all repositories owned independent objects and upstream remotes.
Inactive generated CEF distribution, bundle and code-sign clone were removed later. No unrelated
files were removed. The locally compiled browser passes the selected MV3/native
two-pane split probe and the two-Profile cookie/storage isolation and reopening
probe. Receipts are `research/chromium/local-upstream-*-result.json`.
The native vertical-tab/Cmd+D and Crescent macOS branding/product-label patches
are applied, compiled and checked in the native UI. See `docs/chromium-build.md` and
`research/chromium/native-browser-layer.md` for commands, evidence and limits.

## Upstream control tests

Chrome for Testing 157.0.8103.50 passes selected MV3/native two-pane split, scripting,
storage and tab-navigation checks. A second probe verifies cookie and extension
storage isolation between two fresh native Profiles and persistence after reopening
the first. These controls use the official upstream test browser, not the local
Crescent build. Receipts are in `research/chromium/reference-*-result.json`.
The same probes now also pass against the locally compiled unmodified browser.
They also pass after the Crescent patches and self-contained development packaging.
The first isolated launch probe
timed out before writing logs; a diagnostic launch reached the normal event loop,
and the repeated tests passed. Its cause is not established. Later Launch Services
probes independently exposed a Downloads privacy denial for external component
libraries and a slow code-validation path. Packaging now keeps libraries inside
the app; the final native launch succeeds. No privacy permission, Gatekeeper
exception or sandbox-disabling flag was used.

Temporary relocated runtimes and the intermediate package were removed after
their test processes exited. The original QA app was in `build/qa`; the current generated bundle is listed
above. Superseded bundles were retired, with their evidence retained.


## Import checkpoint · 2026-11-12

The default-disabled `CrescentBrowserImportPreview` now has selected native
publication tests for synthetic Arc and disposable Chrome, Dia and Zen data.
A dedicated `kUtility` service decodes brokered source bytes; the browser
revalidates the result before creating isolated target Profiles. Native bookmarks,
selected Arc editing/retry behavior and a two-pane reopen/startup identity
regression pass their documented checks. The current import QA app is
`build/import-qa15/Crescent Browser.app` (`org.crescent.browser.qa.import15`).

The 26 reader/converter checks pass. `tools/check-native-import-startup.py`
checks actual protected startup output after native quit/reopen; it detects the
old four-pin regression and passes the corrected original two identities.
See [the evidence index](../research/import/implementation-preview.json),
[the import plan](../import-plan.html) and
Dia onboarding captures (not distributed).

One source-disabled Store installation also passes in QA10: Google Translate
2.0.18 stays Off through normal quit/restart after explicit native permission
approval in the disposable Profile. Its source inventory was synthetic. No
instrumented first-activation or complete extension lifecycle result is claimed.

Complete import remains unfinished: complete extension lifecycle/permission portability,
full Dia native organization and Arc current-URL joining, Gecko bookmark/container
coverage, three/four-pane and nested rendering, every recovery/undo gap,
authoritative native bookmark/folder editing and heavy-library search/performance still need
implementation or verification. No personal Arc import or release certification
is claimed.

QA11/QA12 add 50-item catalog pagination. Native tests traverse a 603-item
library and open item 600; normal shutdown retains all records and only one
selected native pin. Empty imported-Profile cancellation/removal and retry pass.
A stale-result-control bug found during deletion is fixed using Profile-removal
observation, receipt cleanup and target ownership checks. Edited/open-Profile
removal and broader crash recovery remain unverified. See
[the native receipt](../research/import/qa11-12-live-result.json).

QA13 reconciles a lost extension-completion receipt against the native target
registry without reinstalling or changing its current enabled state. Native CUA
kept the approved Google Translate package Off; the after-shutdown check confirms
the disable reason and package hashes stayed unchanged. Malformed extension
inventory is rejected by browser-side revalidation. This simulates receipt loss,
not every real installer/process crash. See
[the extension retry receipt](../research/import/qa13-live-result.json).

Review of `40a7268^..da31ecf` found seven defects, now fixed: reinstall quarantine,
unverified preference writes, malformed parser diagnostics, blocking special
files, silently skipped linked inputs, removal missing other same-Profile
windows, and saved focus lost when reopening an existing split. See
[the findings and fixes](../research/reviews/import-40a7268-review.json).

QA15 passes native two-Profile publication, saved left-pane focus on repeated
split opening, and removal of a folder whose page is open in two windows. Both
occurrences become unpinned; shutdown retains the tombstones and the split's two
original identities. A real Store uninstall/reinstall in the previously approved
disposable Profile stays Off through restart. An injected origin write failure
in QA14 withheld publication. QA14 also caught an ordering DCHECK introduced
during this fix; the corrected QA15 publication path passes. Native checks use
the existing mock-keychain test setup. See
[the regression receipt](../research/import/qa15-live-result.json).

## Settings window redesign (2026-12-07, branch `desktop/settings-sidebar`)

The desktop Settings window (`chromium/crescent/settings_view.cc`, native Views) now has a sidebar of nine pages instead of a row of seven tabs,
laid out as a grouped sidebar settings window: a 196 pt sidebar full height (on a Mac it runs under the traffic lights: full-size content view,
transparent title bar, hidden title, an empty unified toolbar so the lights are centred in the 52 pt bar), a bar with Back and Forward through the pages
seen in this window and the page's name, inset grouped lists with section headers above them, toggles and pop-up values at the end of a row, small secondary
buttons, and 11 pt notes as a row's subtitle or a footnote under a group.

Pages, in order, and what moved: **General** (default browser, Help: Welcome and Getting Started, Updates), **Account** (account, phones and Macs, Away from home, Manage Profile),
**Tabs** (Archive tabs after, Peek, sidebar edge reveal, tab switcher, haptics, sounds, Picture in Picture, Shared Quotes, Create and Rename Space), **Privacy** (content blocking, then Clear
Browsing Data, Passwords, Credit Cards, Autofill, Notifications, Privacy and Security, Site permissions), **Profiles** (the list of Profiles, each opening that Profile's own page with
its search, downloads, new documents, Extensions, Rename, Choose icon and Remove; Create and Manage Profiles; Import from Browser and Restore imported extensions), **Links**
(protocol handlers, Little Crescent, link routing), **Appearance** (unchanged contents), **Shortcuts** (search, a grouped list where each row opens the shortcut editor), **Advanced**
(Quitting, Previews, Translation, Export, Snapshots, Performance, Config folder). The Profile page of another Profile is that Profile's own Settings window, opened on it.
Accessible names of the sidebar items and of the buttons and toggles are unchanged; `tools/settings-ui-cases.json` has the new routes. See below.

Verification (2026-12-07). Signed QA build `89af28a6` was installed on both Macs and the layout was looked at on both with real sync data. On a dev build on the mini (throwaway Profile)
every page, a Profile's own page, the edit-shortcut sheet, a pop-up menu, Back and Forward (also with real HID clicks) and a Profile rename were driven through the accessibility tree and screenshotted;
those screenshots are local files (`/tmp/crescent-shots/dia/`), not part of the repository. Not verified: Windows and Linux (the window uses the platform's own frame there; not built), the Away from home options with a
saved provider's logo, every phone-sync state with devices on screen, the Remove Profile and Reset All Shortcuts sheets, and a release build.

## Theme cards on each Profile's page (2026-12-08, issue #281, branch `feat/profile-theme-cards`)

A Profile's theme is chosen on that Profile's page in Settings (Profiles > *name*), whose first section is **Theme**: a card for each built-in theme and each of the
person's own (tagged "yours"; a theme that did not load has none), then **Custom…**; under it the chosen theme's shades as round dots (Prism keeps Spectrum and
Mono), Appearance (the same pop-up as before: Settings has no segmented control), Texture, and the theme editor's grain dial and glow wave where the rules paint them
(Afterglow and palette). The selected dot (pressed again, or its "Edit colours…" menu item), **+** and **Custom…** open a colour bubble with the editor's
colour field, one to three colours, Shuffle, Undo, glow and grain, an exact colour and Save as Theme…, which here saves the Profile's look and switches the Profile to
the new theme. Settings > Appearance keeps one "Theme" row with **Change…**; its theme list, theme options and "Customize…" are gone. The stored prefs are
unchanged. Rules that take picked colours: Afterglow (up to three), Lumen, Eclipse, Meridian and palette (one); Prism takes none, so Custom… moves it to
Afterglow. The card, dot and colour rules are `chromium/crescent/theme_choices.h`, checked by `settings_actions_smoke` (PROFILE_THEME_SECTION_PASS);
`tools/settings-ui-cases.json` has the routes through the window.

After review (same date): the bubble has Undo (the Space editor's history), which puts the stored theme back as it was; picked colours keep an unselected dot while
the Settings window is open (memory only, no new prefs); 2 or 3 colours on other rules move to Afterglow but never replace colours picked there; a write merges into
the theme's stored entry, so keys and shades this version does not know survive. The draft and its timing are `chromium/crescent/profile_look.h`
(PROFILE_THEME_EDITS_PASS).

Not verified: the section and the colour bubble have not been looked at or driven in a running browser (the views are compiled, not exercised by the smoke).
Keyboard traversal of the cards and dots, where focus lands as the bubble closes, and the new UI cases have not been run in a browser.

## Site icons travel with sync (2026-12-09, branch `desktop/sync-favicons`, design `docs/plans/sync-favicons.md`)

Pins and Favorites on a Mac that joined a Hub show their site icons without opening each page. Records `icon.<img>` (a 32 x 32 PNG, a value of at most 4096 bytes) and
`iconpage.<page>` (the hash of the synced Profile id and the canonical saved address) in the `settings` collection: no new op or reader version (SPEC 6.12;
`packages/protocol/src/icons.mjs`, `schema/icon-records.json`, `vectors/icon-records.json`). The core (`native/core/sync/icon_sync.{h,cc}`) holds the keys, the reading, the joined
computer's put-only guard (`IconOpsAllowed`, queue and send), the publish plan (missing or broken mappings only, 256 ops and 124 KiB a command, 2048 pages, 1024 pictures, 3 MiB,
the 16 MiB budget) and the Hub computer's clean-up (7 days, once a day). `DesktopHub` and `DesktopReplica` answer `iconRecords`. The browser's part is
`chromium/crescent/site_icon_sync.cc` (reads the vault, the icon store and the windows; decodes in the sandboxed parser, `DecodeSyncIcons` in `browser_import_parser.mojom`,
limits in `favicon_import.cc`; offers it with `FaviconService::SetOnDemandFavicons` under `crescent-sync-icon://<img>`, which the icon store writes only where the page has no icon; repaints through `ShowSavedLook`, the stored-icon callback of patch 0004, and
`RefreshSpaces`), started from `EnsureSettingsServices`, after the last apply chunk of a joined Mac's round (`MacSync::SendStep`) and at the end of the Hub computer's own
apply round (`PhoneSync::OnApplyRead`). What travels is in `docs/privacy.md`.

Checked on this computer: `npm run test:protocol` (68 tests, 7 of them for icons), `npm run test:sync` (15 of 15 CMake tests, among them `crescent_sync_icon` with 147 checks,
`crescent_sync_vectors` with the new vector file, and `crescent_desktop_replica` with the icon guard at queue and at send), and the browser's pure policy
(`site_icon_sync_policy.h`) with its 23 checks compiled outside the Chromium tree. **Not checked: nothing of the Chromium side has been compiled** (`site_icon_sync.cc`, the
parser's new call, `favicon_import_smoke.cc`'s new cases, `mac_sync_smoke.cc`'s `SiteIcons`, `site_icon_store_smoke.cc` and their BUILD.gn targets), **and nothing has been run in
a browser.** Not verified in a browser: that the sidebar rows and the Favorites grid of a Mac that has just joined show the icons before any page is opened, that a pin that
has gone to another page keeps its own icon, that the synthetic address reads back after a restart and is replaced by a visit (`site_icon_store_smoke` asks Chromium's icon
store; it has not been built), and the cost of a pass for a library of a few thousand pins.

**Code review fixes (2026-12-10, plan section 10):** the vault's answer is read and hashed on a worker thread and the pass compares the icon records and waiting icon commands only (not `stateBytes` or `held`); a
page's PNG is made only when the vault has no working mapping for it; icons stop 2 MiB short of the 16 MiB state budget (`kIconStateHeadroomBytes`, SPEC 6.12, vectors `limits.stateHeadroomBytes`); a received
picture is offered with `SetOnDemandFavicons`, so a real icon (also on the fragment-less address, or one a visit stored after the lookup) is never overwritten; a picture the sandbox cannot decode is not retried in
a session; the sender takes the largest stored picture and sends nothing from one under 32 px; settled pages are forgotten on the 10-minute full look; the Hub computer's clean-up counts its own browser's
spellings of a page as held and forgets "unreferenced since" after a gap of more than 2 days between passes; `MacSync::LinkedFolders()` is read as each pass begins. **Downgrade:** a joined Mac that has queued an
icon command and is then run on an older build without icon support is blocked from sending while that command is queued (the older build does not know the keys); it sends again when the Mac
runs a build with icon support.

## This computer publishes its open Today tabs (2026-12-09, issue #334, branch `feat/open-tabs-publish`)

The computer that hosts the Hub shares its open Today tabs with its other computers and phones (SPEC 6.10, reader version 4; tasks 2, 3, 5, 6 and 7 of
`docs/desktop-open-tabs-handoff.md`). Sharing is on by default; Settings > Account (phone sync card) has a switch and "This computer's name" (default "Computer"), kept in
`Crescent Sync/share.json`. Each unpinned page of a normal window of a regular Profile that is on the web becomes a held `tab` row under its Space's Today, with the id its
pin would have (Cmd+D is one `node.move`, never a close and a new row); a navigation is a `node.setContent`, a close or a close into the Archive is a `tab.close`, never a
`node.trash`. Never published: pinned pages, a Space's empty state, Little Crescent, Peek (not in a tab strip), Private and Guest, pages that are not http(s). 200 a Space, 500
and 256 KiB in all, the most recently used first. A pin that another computer or a phone unpins is unpinned here too and the page stays open in Today under an id of its own
(`ApplyAction::Kind::kUnpin`, `phone_sync_apply.cc`): there is never a second row for one page. Turning sharing off, or removing a device, sends `tab.forget` once. The Hub takes a
snapshot and compacts after 500 new entries or a day with changes (`CompactionDue`). With sharing off the plan is byte for byte what it was.

Tested: the core's ctests (`publisher_test` OpenTabs*, `apply_test`, `desktop_test`, `e2e_test` OpenTabsAcrossDevices) pass, mutation-checked. The browser half (collector, host,
Settings, executor, smokes `phone_sync_collect_smoke` and `phone_sync_smoke`) is written and not built or run in this work: it needs the Chromium build.
Not done: the view of other computers' tabs (task 8); `dev_hub` commands for the live check
(`crescent_fake_phone` can name a tab with `@tab:TITLE`). Judgement call: a Profile whose last window was closed while the browser goes on has its rows closed
(`PublishSnapshot::no_open_tabs`); with every window closed nothing is sent, and the rows stay.

**Round 2 (2026-12-09, on the reviewed core `b858f96b`).** The core's rule is that `PlanPublish` writes no op on a node the Hub says is held by anyone, so the planner is split:
the open-tab planner owns this computer's own held rows, the browser planner never writes them. A pin made from an own held tab (Cmd+D, or a phone's unpin that came back as a pin)
is worked out as a pin's place and its ops go to the open-tab planner (`release`), the same id, no second row; `Confirm` puts the record back when the Hub did not take the move.
A pin another device holds is let go (`released`, no op). A purge no longer waits on this computer: its own held tabs under the Space are closed first (`tab.close`, no
tombstone), and only another member's tabs make it wait (`IN_USE`). **A joined computer shares too:** its replica now lets exactly its own `tab.close`, `tab.forget` (itself only),
`hold` on a create/move under a Today, and the `devices` put or delete of its own id through its send path; anything else about another device's rows is `UNSAFE_OP`. `mac_sync`
reads and writes the same `Crescent Sync/share.json` as the host (beside the sync data, so the setting follows the computer, not the Profile), puts the tab fields into every snapshot
it plans, and Settings > Account shows the same switch and name on the joined card. `SnapshotKey` ignores tabs while sharing is off. Tests: `publisher_test` (kind changes,
purge closes first), `two_desktop_test` `OpenTabsOnTwoComputers` (host and joined each publish a tab and each reads the other's; sharing off on the joined computer forgets its rows
on the host); each new rule broken on purpose and caught. **Not done:** a joined computer with no linked Profile never reaches its send step, so turning sharing off there does not
forget its rows until a Profile is linked (the core allows it); the Chromium side (`mac_sync`, Settings) is written and was not compiled or run here.

**Round 3 (2026-12-09, on core `6d20c798`; review findings 1 to 13).** *Core:* the planner decides an opt-out from the Hub (own rows or its label), never from `published.json`; a plan with no
verified device id writes no held op; holders are compared exactly; the label is confirmed against the Hub (a refused rename or delete is not recorded as sent); two full Spaces exchange
tabs by planning each move against the state the earlier ones leave (rest one in a Space with room, else close and create, losing the id and never the page); `CloseProfileTabs` and
`ForgetThisDevice` (new) close this computer's rows of a Profile, or all of them, and confirm it from the Hub; `PublishedOpenTabIds` lists what a send publishes; `moveStatus` also
answers `compactedThrough`. *Browser (written, not compiled here):* **one `ShareStore`** (`phone_sync.{h,cc}`, `phone_sync_collect.h: ShareState`) holds the sharing choice and name for both
roles on one sequence, in `<user data>/Crescent Share/share.json`, outside every folder a move of the Hub swaps (so moving the Hub keeps each computer's own choice), read once, never undone
by a late read, a failed write said in Settings; Settings uses it on every platform (it no longer names the macOS-only `MacSync`) and its controls stay disabled until it is read. A joined
computer closes its rows of a Profile before unlinking it (`ReleaseTask`), forgets itself before a sign-out closes the pairing (best effort: with the Hub unreachable the rows stay until it signs
in again), and forgets when sharing is turned off even with no Profile linked or open; a known last-window closure closes that Profile's rows with no Profile covered (never at quit, never
while a Profile restores: `OwnTabsWithoutCoverage`). `SnapshotKey` includes the published ids, so bringing an omitted tab to the front is a change. The compaction schedule
(`CompactionClock`) counts only a compaction that worked, asks again for what failed or went part of the way, and keeps its age across a restart (`Crescent Sync/compaction.json` plus the Hub's
`compactedThrough`). A remote unpin leaves exactly one Today tab (`PlanRemoteUnpin`): one survivor gets the fresh identity, the other mirrored copies close (the "opens one tab from its saved address" rule this paragraph
once had was removed in round 15), and the action is acknowledged only when exactly one stands. Tests: core `publisher_test` (new OpenTabs* tests, mutation-checked), `phone_sync_collect_smoke` and
`sidebar_policy_smoke` (new checks; the pure rules were compiled and mutation-checked on their own, the smokes themselves need the Chromium build).

**Round 4 (2026-12-09, rebased onto core `bd880486`).** The reviewed core dropped the file sweep (`SweepFiles`, the 7-day grace, `BlobStore::UploadedAt`): a purge deletes the files of the nodes
it removes as before (wait `FILES`), `purge` takes `{profile, head, commands, nodes, files}`, `compact` `{profile, through}` and answers `{compactedThrough, pending}`, and a Hub made by a move or a
hash an open tab ever named deletes nothing. Reconciled here: the purge's own first step (this computer's open tabs closed with `tab.close`) uses the new `purge` call with no nodes and no files, and
`FILES` is a known reason of `PurgeHold`. **`REMOVED_IN_COMMAND`:** no command may close an id and make a node under it; `PlanPublish` now starts a new command at the first `node.create` of an id a
`tab.close` of the command being filled took (the close-and-make-again of a row in a ring of full Spaces; a row under a fresh identity is a different id and needs nothing). **Judgement call:**
the core's `compact` required a Profile; the host's own schedule (task 7) has no purge behind it, so `compact` takes none for it (`profile` stays required for `purge`; `pending` is then 0).
Tests: every core ctest passes; `publisher_test` (two full Spaces: no command closes and makes one id, the close and the new row are in commands of their own; a pin another computer
unpinned and a page under a fresh identity close/make no id twice), `desktop_test` (compact with no Profile); the new rule broken on purpose and caught. The Chromium-side pure rules
(`CompactionClock`, `ShareState`, `OwnTabsWithoutCoverage`, `PlanRemoteUnpin`) were compiled and run on their own again after the rebase: 54 checks pass. The browser half still needs the Chromium build.

**Round 5 (2026-12-09, rebased onto core `8af759e7`; review findings of round 4).** *Build:* the host's read of `compaction.json` now passes `JSON_PARSE_RFC` (Chromium 160's `JSONReader::Read`
has no one-argument form; no other call of the branch lacks it), and `SettingsView::share_subscription_` is declared outside `BUILDFLAG(IS_MAC)` (the share rows run on every platform). *Sharing off
can no longer leave tabs visible:* neither cleanup path (`OwnTabsOp` in `phone_sync.cc`, `OwnTabsTask` in `mac_sync.cc`) treats a missing or empty `published.json` as "nothing on the Hub" (a first
send can reach the Hub and the browser quit before the record was saved); `ForgetThisDevice` and `CloseProfileTabs` take an empty record and ask the Hub for this device's rows, and a
forget that finds nothing for an empty record writes no record. *Two full Spaces keep their saved pages:* a tab row is a node with a `capture`; the close-and-make-again fallback made the row
with `content` only. `HubNode` now carries the capture, `Published::Tab` keeps it (`cp`, the Hub's word as of the plan) and the new row is made with it; `Confirm` keeps it in the record when
the making was refused, and a row the record has and the Hub lacks is made again with it. Limit: a capture set on the Hub after the last plan that saw the row, and lost before the next
plan if the browser quits between the close and the making, is not recoverable (the record is as old as the last plan). *Daily compaction:* `CompactionClock::Restore` says when the baseline is new
(none, or one from the future); the host writes it to `compaction.json` at once, so a Hub restarted every day counts its day from the first start. Tests: `publisher_test`
(`OpenTabsRecordLostAfterFirstSend`, the two-full-Spaces test with a page on each exchanged tab, plain and with the making refused after the close), `phone_sync_collect_smoke`
(`Compaction`: three starts a day and a half apart). Each new rule was broken on purpose and caught (the empty-record shortcut, the capture dropped in the fallback, in the retry and in
`Confirm`; `Restore` never saying new, accepting a future baseline, ignoring the baseline). The Chromium files were not compiled here; the smoke's clock rule was compiled and run on its own.

**Round 6 (2026-12-09, review findings on `f73e29e4`).** *A. No saved-page key in `published.json`:* the `cp` field of round 5 is gone (it put a saved page's decryption key in plaintext
beside the sealed Hub and replica stores, kept a stale capture on retry, and a corrupt `cp` blocked publishing). `Published::Tab` has no capture; a record that still has a `cp` is read
and written back without it. In the two-full-Spaces exchange (no Space with room: the row is closed and made again) the capture is carried in memory only, from the `HubNode` the planner
already has, into the making in the same plan. **Accepted limit:** if the browser quits between the close and the making, or the Hub refuses the making and a later plan makes the row again, that
row comes back without its saved page (never with a wrong or old one); the page's file stays on the Hub (the held-file set), only the row's link to it is lost. *B. The 256 KiB selection
counts saved pages:* `WithinOpenTabLimits` adds each row's capture (canonical JSON length, as the reducer's `NodeBytes` counts it) for rows the Hub already shows; a new row has none. With 69 rows
that each carried a page, the publish used to report success while the newest tab was refused by the reducer and older tabs stayed. *C. QA traces:* the joined computer's `QaState`
(`mac_sync.cc`) no longer lists open-tab rows with their address and title; it traces how many there are and whether sharing is on (`IsQaTracedNode`, `phone_sync_qa.h`). Every other trace
writer was read: the Hub's own `PhoneSync::Qa` is a field allowlist (counts and codes), and every `MacSync::Qa` event of the branch carries counts, codes and booleans only. *D. `compaction.json`
is never replaced when it cannot be read:* `ReadCompactionBaseline` (`phone_sync_collect.h`) tells missing, unreadable (an I/O error, an empty file, text that is not JSON, JSON that is not an
object with a number, a number outside 1 .. year 9999), future-dated and known. Only a missing file gets a baseline at once; an unreadable one is never written, not even after a compaction that
worked (the day counts from the start, in memory, and the file is read again at the next start); a future-dated one is not written at once and is replaced by the next compaction that worked.
*Judgement:* a corrupt file is not renamed aside or recreated: it may be the person's own repair or the only copy of the real baseline, and a Hub that cannot keep its day still compacts at 500
entries. Tests: `publisher_test` (two full Spaces: both pages survive in one plan, the retry never restores a wrong one, no record holds a capture or key, an old `cp` is read and dropped;
`OpenTabsLimitCountsSavedPages`), `phone_sync_collect_smoke` (`CompactionFileCases`, `IsQaTracedNode` in `QaTrace` of `phone_sync_smoke`). Each new rule was broken on purpose and caught. The
Chromium files were not compiled with Chromium; the pure rules were compiled and run on their own against a stand-in for `base::JSONReader`.

**Round 7 (2026-12-09, two review findings on `d7c1a334`).** *A. The look counts saved pages as the plan does:* round 6 counted each row's saved page in the planner's 256 KiB selection, but
the gate (`SnapshotKey` -> `PublishedOpenTabIds`) chose from the snapshot alone, so with 70 tabs of which the plan keeps 69, bringing the omitted one to the front changed the plan's choice and not
the gate's list: nothing was sent. `PublishSnapshot::open_tab_captures` (tab id -> length of the saved page the Hub shows on this computer's row) now feeds the same `CleanedOpenTabs` ->
`WithinOpenTabLimits` the plan uses, and `OpenTabCaptureSizes(hub, device)` is the one rule for which Hub rows count (this device's tab, or a pin that becomes one; never another device's row;
none with no verified device): the planner takes its page sizes from it too. The hosts (`PhoneSync`, `MacSync`) keep the sizes of the last tree they read on the UI thread and give them to the
look (`SetOpenTabFields(..., &open_tab_captures_)`); a send and an apply round pass none (the plan reads the Hub itself). **Accepted limit:** the sizes are those of the last read, so a page a phone
saved is counted by the gate at the next read (the apply rounds read the tree on every pull), not at the look right after it; the plan is always right, only the look can be a read behind.
The gate still does not know the plan's other skips that need the Hub (`ID_TAKEN`, `HELD_BY_OTHER`), as before. *B. The joined computer's QA `state` says what the setting is:* `QaState`
(`mac_sync.cc`) took `sharing` from a fresh collector snapshot, whose `open_tabs` is never set, so it always said off. It now reads the loaded `ShareStore` setting (`QaSharing`,
`phone_sync_qa.h`) and leaves the field out until the setting's file has been read. Pin `url`/`title` in that trace are unchanged (existing QA tooling asserts them). Tests: `publisher_test`
`OpenTabsGateCountsSavedPages` (69 on the Hub with a page on one, the 70th opened, the gate and the plan name the same 69; the 70th brought to the front, both name the same new 69; the gate with
no pages keeps 70; which rows count), `phone_sync_collect_smoke` (key and ids with a page, `SetOpenTabFields` carries the sizes), `phone_sync_smoke` (`QaSharing`). Each new rule was broken on
purpose and caught (the gate ignoring pages, another device's rows counted, the planner ignoring pages, `QaSharing` always answering or always off). The Chromium files were not compiled here; the
two pure rules were compiled and run on their own.

**Round 8 (2026-12-09, two review findings on `42eb3004`).** *A. The joined computer's look uses the Hub's ids:* `MacSync::Tick` collected the look with no id mapping, so a remapped tab was
looked at under the browser's own id while the saved pages are keyed by the Hub's id and a send names the tab by it (`r.ids`): with one remapped captured tab the gate kept 70 where the send kept
69, and focusing the omitted tab left the key unchanged. It now passes `&ids_cache_` (the ids as the last round left them, as the send's collection does at the same place). `PhoneSync`'s look
already passed `&node_ids_`; the other `nullptr` collections in `mac_sync.cc` are Profile-readability checks that read no tab. *B. One rule for a row, titles included:* a blank title was
counted as empty by the gate and as the saved title, else the address, by the plan (70 untitled tabs with long addresses: 70 against 46). `MakeOpenTab` (`publisher.cc`) is now the one place a
tab's row is made (title rule, content, saved page), and both `CleanedOpenTabs` (the gate) and `PlanOpenTabs` call it. Its inputs that the snapshot does not carry are one value,
`OpenTabSaved` (the record's and the Hub's content for the id, and the saved page), built by `OpenTabSavedRows(record, hub, device)` from the same record and tree for both: `PublishSnapshot::
open_tab_captures` became `open_tab_saved` (the hosts fill it at the read, `open_tab_saved_`, and a send passes none). Tests: `publisher_test` `OpenTabsGateCountsUntitledTabs` (70 untitled tabs:
the gate keeps what the plan sends, a focused one comes in; untitled again after a send with long titles: the saved title is counted by both) and the updated `OpenTabsGateCountsSavedPages`;
`phone_sync_collect_smoke` (`SetOpenTabFields` carries the saved rows). Broken on purpose and caught: no address fallback, the gate with no saved rows, the gate counting the title as empty. The
Chromium files were not compiled here (the coordinator builds and live-tests); the core tests ran in a scratch build.

**Round 9 (review on `72a440a7`, Chromium plugins on).** *Build:* `UnpinPin::Copy` (`phone_sync_apply.cc`) held a raw `tabs::TabInterface*` and `BrowserWindowInterface*` as fields, which the raw-ptr plugin
rejects. It now holds a `tabs::TabHandle` (reads as gone once its tab has closed, so nothing dangles across the closes the function does) and the window's index in `place.windows`; the close list
is handles too, and a handle that no longer resolves is skipped (a survivor that is gone is "not done"). The audit of every Chromium file this branch adds or changes found no other raw `T*` class or
struct field (the rest are locals and container elements). *Titles:* a title of spaces was seen as blank but kept as it was when nothing was saved for the tab; `MakeOpenTab` (`publisher.cc`) now
clears a blank title first, so it falls back to the saved title, else the address, as an empty one does. `publisher_test` `OpenTabsGateCountsUntitledTabs` publishes "", "   " and " " titles with
nothing saved and expects the address; broken on purpose (no clear) it fails for the two blank ones, and passes restored. *Looks:* `SetOpenTabFields` (`phone_sync_collect.cc`) no longer copies the
saved rows while sharing is off (nothing reads them then); `phone_sync_collect_smoke` checks it. The Chromium files were not compiled here (the coordinator builds and live-tests); the core tests ran in
a scratch build.

**Round 10 (review on `0078c292`).** *`UnpinPin` is acknowledged only when its copies are gone (`phone_sync_apply.cc`, rules in `window_pins_policy.h`).* A copy of the pin whose page asks "leave this
page?" is still in its tab strip, and "Stay" turns it back into a pin: the old code did not count it (it skipped copies being closed), said "done", and the apply record forgot the action, leaving the
pin beside the Today tab. Now the action is done (`RemoteUnpinDone`) only when no tab of the pin's Hub identity is left in any strip (one waiting on its question counts) and, for a first try, the
chosen survivor is open and no pin; until then it answers "not done" and the next apply round tries again. The retry is idempotent: the survivor's fresh identity is remembered for the life of the
browser (`UnpinSurvivors`, keyed by Profile and pin id) and found again by that identity (`PlanRemoteUnpinRound`: `kStands` closes every copy that is left and never picks a survivor or opens a tab from
the saved address; `kGone`, the person closed the Today tab, takes a copy that is left as the one Today tab, and with none left does nothing). *Choice:* after "Stay" the next round **closes the copy
again** (asks again) rather than leaving it a pin or turning it into a second Today tab: a pin under the Hub's id would be published as the other computer's pin and fight the Hub's row, a second
Today tab would be two rows, and a close never loses the page (its own "leave this page?" still protects unsaved work). The cost is that the question can come back each round until the person
leaves. *Limit:* the memory is not kept across a restart (the question dies with the process); a copy that survived a restart as a pin would then become the survivor of a new try, beside the earlier
Today tab. `sidebar_policy_smoke` has the new rules (kStands/kGone/kNone, done with and without a waiting copy); broken on purpose (done ignoring copies in strips, kStands re-planned as a first
try, kGone not re-planned, survivor not required) each fails the standalone run of those checks. *Titles:* a saved title of spaces (in the record or the Hub) is now unknown at each fallback step
(`KnownTabTitle`, `publisher.cc`), so a tab with no title falls through record, then Hub, then address, and never keeps the spaces. `publisher_test` (`OpenTabsGateCountsUntitledTabs`) has six cases
through the plan with the record's and the Hub's content set; with the fix removed four fail. The Chromium files were not compiled here (the coordinator builds and live-tests); the core tests ran in
a scratch build.

**Round 11 (a remote unpin is the local unpin; coordinator decision on `a3fbcb05`).** *`UnpinPin` (`phone_sync_apply.cc`) lost its own machinery.* Gone: the survivor map (`UnpinSurvivors`),
the copies closed with `CLOSE_NONE` (which ran `beforeunload`), late acknowledgement and the retry rounds, `PlanRemoteUnpinRound`, `RemoteUnpinDone` and their smoke checks. Now one window's
copy is unpinned with `TabStripModel::SetTabPinned(index, false)`, the call the sidebar's Unpin makes (`archive_views.cc`), and the action is acknowledged once that call has returned (and the Profile
stops keeping the pin: `ForgetRetainedPin`, the import's record). The copy is chosen by `PlanRemoteUnpin` (`window_pins_policy.h`): a pin before a page that is an ordinary tab already, a loaded
page before a placeholder, a window that shows the pin's Space before one that does not, the page in front, then the window used most recently. *Judgement:* loaded first, ahead of "the active
window": a placeholder unpinned in the front window beside a loaded copy elsewhere leaves two Today tabs (two rows), the loaded one leaves one. With no copy open, the page is opened from the saved
address as one Today tab if the Profile keeps one; otherwise nothing is done and it is acknowledged. The chosen tab gets a fresh identity **after** the unpin (never before: window_pins' pass names the
pin by the identity it had when it was reported, and a renewed one would leave the other windows' copies alone), because the Hub's id is the other computer's row now and a tab under it is never
published as this computer's (`HELD_BY_OTHER`). *What the local unpin does with the other copies (the answer to "Stay"):* `FlushNotes` (`window_pins.cc`, 150 ms later) closes the placeholders (never
loaded, so no `beforeunload`) and unpins a loaded copy in another window, which stays open (`PinSyncAction::kUnpin`). Nothing loaded is closed, so no page can ask to leave and there is no "Stay":
findings 1 to 3 of the review of round 10 (a publish dropping the entry of a copy that waits on its question; a stale survivor-map entry closing another page; the saved-address path skipping the
completion check) have nothing left to attach to. *Pre-existing limit, local and remote alike:* with the pin loaded in two or more windows, each loaded copy that is not the chosen one stays open as a Today tab of its own with its own fresh
identity, so each is a row of this computer's. Not fixed: closing a loaded copy asks its page and can be answered "Stay", and merging them would change what the person's own Unpin does in other windows. *Queued fill (finding 4):* a fill
planned earlier (the later batches of more than 25 pins, a frame apart) checked only what its window held, so it could bring back a pin that had been unpinned or removed since. `AddBatch` now asks the Profile's
present truth: `DroppedPins` (`window_pins_policy.h`), kept per Profile beside the snapshot, drops an identity when `SnapshotRemove` removes it (unpin, removal, a Space deleted, another computer's
unpin) and keeps it again when `SnapshotUpsert` reports it as a pin; `FillAddsPin` adds a pin only when the window does not hold it and the Profile has not dropped it. It protects the person's own Unpin and
removals too. *Kept:* the blank-title fix (`KnownTabTitle`, `publisher.cc`). *Tests:* `sidebar_policy_smoke` (the new rules: copy choice in nine cases, the saved-address and nothing cases, `DroppedPins`,
`FillAddsPin`); the checks were compiled and run on their own and each rule was broken on purpose and caught (pin, loaded, Space and front ranks dropped, ties to the last, a saved address opened beside a copy,
nothing-to-do opening anyway, `Keep` or `Drop` doing nothing, the fill ignoring the dropped set or the held set). The wiring (`UnpinPin`, `AddBatch`) needs the Chromium build and a live check. The
core is unchanged; its tests were run in a scratch build.

**Round 12 (Astra's five findings on `8c5c1cae`).** *Compile (P1):* `DroppedPins` was a class holding a `std::set`, which Chromium's style plugin rejects (no out-of-line constructor and destructor), so no unit including
`window_pins_policy.h` compiled. It is gone: `FillLedger` is a `std::map` of plain `FillPinRef` structs with free functions (`window_pins_policy.h`), and `FillRefs` (`window_pins.cc`) has its constructor and destructor
out of line. This round compiled `window_pins.cc`, `phone_sync_apply.cc`, `folder_views.cc`, `space_menu.cc`, `archive_views.cc`, `phone_sync.cc`, `mac_sync.cc` and `sidebar_policy_smoke.cc`, one at a time, with the
Chromium-style and raw-ptr plugins (the object's own command, output under `/private/tmp`), after checking that the plugin does reject the old shape. *Overlap (P2):* with a loaded ordinary page under the pin's identity
and only placeholders pinned (the person unpinned the loaded copy a moment before the other computer's unpin), `PlanRemoteUnpin` keeps that page; `UnpinPin` reports it (`NotifyPinChanged(kPin)`) before renewing its
identity, so the pass closes the placeholders by the old one: one Today tab. *Queued edit (P2):* `ForgetQueuedPinReports` throws away reports still waiting for the pass that say "pinned" and whose page has gone
(`QueuedReportDiesWithRemoteUnpin`); the report of the unpin and reports with a live page stay. *Growth (P2):* the ledger holds only pins an outstanding fill names (a count per pin, the dropped mark beside it); a
fill's `FillRefs` is owned by its plan and releases them when the last batch has run, the fill is given up or its tasks are dropped. *Comment (P3):* the remote-unpin comment names the last-tab exception (a placeholder
that is its window's only tab is unpinned and given an identity of its own, one more Today row) and the two-loaded-copies case. *Tests:* `sidebar_policy_smoke` (the rank cases changed: a placeholder pin no longer beats
the loaded page; the ledger; the report rule); linked and run outside `.cache`; eight mutations (page rule off, loaded pin ignored, `Drop` creating an entry, no release, `Keep` doing nothing, a new fill leaving the dropped
mark, the report rule without the page-gone or the pinned-state test) each failed a check. The wiring needs the Chromium build and a live check. The core is unchanged; its ctests (34, and the 15 sync ones) and `npm test` passed.

**Round 13 (Astra's three findings on `f33004dd`).** *Remote unpin of a page already out of the Pinned part (P2):* an extension can move a loaded pin into another window with `tabs.move`; it arrives there as an ordinary
tab but its stored `pinned_for_store` flag survives, so `NotifyPinChanged(kPin)` in `UnpinPin` read it and queued a report naming the old identity as pinned. That branch now calls `crescent::SetPinned(contents,
false)` (clears the flag, folder, Favorite, snooze, and reports as it does, exactly as the person's Unpin does) in place of the bare notification, before `RenewIdentity`. *Queued edit after a move into a popup (P2):*
`ForgetQueuedPinReports` now drops every earlier report for that Profile and pin that says "pinned", whether its page is gone or alive (a pin's page moved into a popup stays alive, and its queued rename would
otherwise apply its pinned state to the normal windows and bring the pin back); `QueuedReportDiesWithRemoteUnpin(for_the_pin, says_pinned, only_rows)` lost its `page_gone` argument. The report of the unpin
stays, and a pin made again later queues as usual. *Judgement:* loads (`kLoad`, rows only) are still left alone, since they never decide a pin's state. *Second fill (P2):* `FillNamesPin` only counts the fill
and leaves the dropped mark; the mark is cleared only by a report of the pin as a pin again (`LedgerKeepsPin`, from `SnapshotUpsert`), so a window opened between an archived split's drop and the queued unpin pass can
no longer re-insert its panes, for its own fill or for an older one between batches. *Tests:* `sidebar_policy_smoke` (the ledger checks changed: a second fill keeps the mark, a re-pin clears it for both fills; the
report rule: a pinned report dies whether or not a page stands behind it, the unpin's report and a load stay); linked and run as a standalone harness outside `.cache` (the three round-13 blocks); eight
mutations (a fill clearing the mark, `Keep` or `Drop` doing nothing, the report rule never dying, ignoring the pinned state, rows-only or the pin test) each failed a check. `window_pins.cc`,
`phone_sync_apply.cc`, `folder_views.cc`, `space_menu.cc`, `archive_views.cc`, `phone_sync.cc` and `mac_sync.cc` were compiled one at a time with the Chromium-style and raw-ptr plugins. The wiring (the unpin
of a moved page, the popup case) needs the Chromium build and a live check. The core is unchanged.

**Round 14 (Astra's finding on `1a027dbc`), accepted as a limit.** While a fill planned earlier holds a dropped mark, a tab the person makes a pin again keeps the mark until the 150 ms report pass; a window
opened in that interval leaves the pin out until the pass brings it, and if the source window also closes before the pass, the re-pin is lost. That takes three actions inside 150 ms (re-pin, open a window, close
the source window). A fix that cleared the mark as soon as the re-pin was reported was tried and reverted: Astra showed that an extension re-pinning a tab whose delete waits on `beforeunload`, or a fill
carrying older Favorite state, could then bring back a pin or stale fields. The mark is cleared only by the pass, as in round 13.

**Round 15 (owner decision after the two-computer live test, 2026-12-10: "Only where it's open"; and a title bug).** *Live test:* a pin made on one computer with its page loaded reached a second computer as an unopened
placeholder; a phone unpinned it. The first computer kept it as a Today tab (right), and the second computer's never-opened placeholder also became a Today tab, published with its address as the title.
*Rule:* when another device unpins a pin, only a computer that has the pin's page keeps it, as an ordinary Today tab. `PlanRemoteUnpin(copies)` (`window_pins_policy.h`) now takes the copies alone. Any
copy that is loaded, or an ordinary tab already under the pin's identity (the person's own page, never closed here, loaded or not), keeps the round 11 to 13 behaviour (`kUnpinCopy`). With only
placeholders it answers `kClosePlaceholders`: `UnpinPin` closes every placeholder (`ForgetPinWhenClosed`, then `CloseWebContentsAt`; a placeholder has never loaded, so no `beforeunload`), forgets the pin in
the Profile and in an import's record as before, and acknowledges. With no copy at all it does nothing, forgets the pin and acknowledges. *Removed:* the saved-address path (`kOpenFromSaved`, `SavedPinOf`
and its smoke cases): nothing else used the saved-address data, which is the Profile's own kept pin and an import's record and stays where it is. *Last-tab exception (judgement):* a placeholder that is its
window's only tab is closed through `KeepATab`, the way a pin removed by another computer is (`RemovePin`), so the window is left with the Space's empty page, as after the person closes its last tab,
and not with a Today tab of the pin. *Limit kept:* when a copy is kept in one window, another window whose only tab is a placeholder is still unpinned by the pass (`PlanPinSync` keeps a window open) and
shows one more Today tab there; the decision's case 1 says to keep that behaviour. *"Loaded" is "not a stashed placeholder":* a pin Chromium has discarded to save memory is still counted as loaded, so it
keeps the pin. *Title bug:* `TabOf` (`phone_sync_collector.cc`) published a title only for a "loaded copy". A tab made from a pin holds the pin's title until its page loads (the placeholder's navigation entry
carries it), but its new identity has no record entry and no Hub row, so the planner's fallback (record, Hub, address) ended at the address. The tab now publishes the real title it holds, whether or
not its page has loaded (`TitleUnlessAddress`, `phone_sync_collect.h`: a title that is none, or only the address as the browser shows it, is left out, so a tab with no title still falls back as before).
*Tests:* `sidebar_policy_smoke` (the plan: placeholders only, one placeholder, one loaded copy among placeholders, an ordinary page that is unloaded, no copy; the old saved-address cases are gone) and
`phone_sync_collect_smoke` (the title rule, and a made-from-a-pin tab reaching the snapshot with the pin's title); the pure rules were compiled and mutation-checked on their own. The wiring (the close of the
placeholders, the last-tab window, the title read from a placeholder) needs the Chromium build and a live check. The core is unchanged.

## The desktop Hub reclaims saved pages nothing names (2026-12-10, issue #345, branch `feat/reclaim-files`)

**What exists (core, tested):** the desktop Hub deletes a saved page's file once **no node of the tree has named it for 30 days** and the file was last put that long ago (SPEC 6.9 "Deleting", the 6.10 paragraph on open tabs' files, and 8.8 "The desktop Hub's sweep of unused files").
Owner decisions 2026-12-10: no lease lists; each phone's Archive is local to the phone and keeps its own copy (a separate iOS change); the desktop's own Archive is Chromium's tab restore and holds no Hub file; the TypeScript Hub (`packages/hub`) is unchanged and keeps every file.
* `Hub` (hub.h/.cc) keeps a durable note per stored file in the store's `hub.blobs` (and the time of its last sweep, key `_sweep`): how long the file has been **put** (since the last successful `putBlob`, even of a file already there, which also clears the other note) and how long **no node has named it**. Both are **observed** time, never differences of dates: each sweep adds the time it saw pass since the previous sweep (never negative, at most 12 hours, nothing at the first sweep; a put since then counts only the time after it), so a clock that jumps forward or back shortens nothing. The rule is the pure `PlanBlobSweep`: a file with no note counts as put now; named → the unnamed time is cleared; first found unnamed → it starts at that sweep; unnamed ≥ 30 days **and** put ≥ 30 days ago, both observed → deleted with its notes; a note of a file that is not stored is dropped. A file that cannot be deleted keeps its notes and is tried again. Files go before their notes, so a crash between the two loses nothing.
* `SweepFiles` (desktop.h/.cc; `DesktopHub`'s action `sweepFiles` and the dev Hub's `sweep` both run it): a Hub that keeps no files answers `{ok:true,files:false}` at once, before any sync; it is `MOVING` while **any** move of the Hub is under way (not just a frozen one); it brings the desktop level with its Hub (else `NOT_SYNCED`), reads which hashes the tree names from the Hub's **own journal at its head** (`ReadHistory`, as `history` and `purge` do; `CHANGED` if the head moved), and **also every hash any node named in an entry after the previous sweep's journal head** (kept in the device store, `desktop.history` "sweep": the head and the hashes, grown by every look at the journal, cleared by a sweep, surviving restarts and compactions), so a file named and let go between two sweeps starts over; when the journal had to be read from the Hub's snapshot and cannot say what was named after the previous sweep, every file counts as named at that one sweep. A node names its file in any container (Space, folder, Today, Favorites, the Archive, a split, the Trash, an open tab). The grace (`kUnusedFileGraceMs`, hub.h), the step cap (`kFileSweepMaxStepMs`, 12 hours) and the schedule (`kFileSweepFirstSeconds` = 10 minutes, `kFileSweepEverySeconds` = 6 hours, publisher.h) are named constants. `StageFromReplica` also refuses a new Hub whose `hub.blobs` is not empty.
* It reclaims what the purge keeps: closed open tabs' files (`heldFiles`) and every file of a `keepFiles` Hub (made by a move, or read from the Hub's snapshot). A Profile's purge, a compaction and the history's `heldFiles`/`keepFiles` are unchanged.
* **Chromium host (not built or run here):** `FileSweepClock` (phone_sync_collect.h, pure: first sweep 10 minutes after the Hub starts, then every 6 hours, 10 minutes' retry after a failure or refusal, never while the Hub is not serving or a move holds) and `PhoneSync::CheckFileSweep` (phone_sync.cc, called from the 5-second look) ask the Hub with `sweepFiles`. The QA trace says `swept` with the error code and the counts `deleted` and `unnamed` (no hash, address or title).
**Tests:** `crescent_sync_publisher` scenarios `TheFileSweepRules` (the rule at its edges, exactly 30 days and one millisecond short), `TheFileSweepWaitsThirtyDays` (29 days 23 hours kept, 30 days deleted; every container; a year on; a sweep every 6 hours), `AFileNamedThenNotThenNamedKeepsNoStaleTime`, `ARecentlyPutFileIsKept` (a file with no note counts from the first sweep), `AClosedTabsFileGoesAfterThirtyDays` (with and without `keepFiles`; a pin that shares the page keeps it), `ADeletedFilePutAgainStartsFresh`, `TheFileSweepsNotesSurviveARestartAndACompaction` (also a stuck file and a note of a missing file), `AClockThatGoesBackwardsDeletesNothingEarly`, `NoFileSweepDuringAMove` (all four move states) and `APurgeLeavesAFileTheTreeStillNames`; run alone with `CRESCENT_ONLY_FILE_SWEEP=1`. `phone_sync_collect_smoke` `FileSweepSchedule` (the clock) and `phone_sync_smoke` (the two new trace fields) need the Chromium build; the clock (with the generation that drops an answer from before a Hub restart) was compiled and mutation-checked on its own.
**Mutation checks:** 27 breaks of the core rules (grace short by a day, `>` for `>=` on each of the two times, the put time ignored, named not clearing, a future note not reset, a missing note counted as old, a put not noted, the Trash, Archive, Favorites/Today, folder or open-tab node not naming its file, both move checks, notes not written or not read back, a delete keeping its note, a stuck file losing its notes, the sweep sparing `heldFiles`, a `keepFiles` Hub not sweeping, notes of absent files kept, `named` ignored, a deleted file keeping its note, a put keeping the unnamed time) were each caught; the one break that survived is the desktop layer's own move check alone, which the Hub's identical check backs up. The 9 breaks of `FileSweepClock` were each caught.
**Not done / limits:** the 60-day Archive expiry and any UI are not in this change. iOS: the Archive's own copy is owed (separate iOS PR); until then a snapshot in the phone's Archive that the phone never opened can lose its file 30 days after the close. Today the browser's Hub keeps no files (page-snapshots step 5), so nothing is affected yet. The wiring in the browser, and the live behaviour on two computers, are not tested here (see the live-test recipe in the pull request). A Hub made by a move starts with no notes, so each file it has is first seen at its first sweep (30 more days at least). A file only a phone's Archive used to depend on is no longer kept alive by the Hub: the phone must keep its own copy.

## Archived tabs are kept for 60 days, and snapshot files nothing uses go after 30 more (2026-12-10, issue #345 part 2, branch `feat/archive-expiry`)

Owner decisions of 2026-12-10: archived tabs expire after **60 days, like Arc**, on each computer (each computer's Archive is its own), and a snapshot file nothing refers to is deleted only
after nothing has referred to it for **30 days**. Pins, Favorites and open tabs are never affected. No protocol and no SPEC change. The rules are pure and tested; the wiring (`archive_views.cc`,
`snapshot_store.cc`, `settings_services.cc`) was **syntax-checked with the build's own compiler flags** (`archive_views.cc`; nothing linked or run in a browser) and still needs the Chromium build and the live check below. Review fixes (the second round of this branch) are described at the end of this section.

- **The 60 days** (`archive_expiry_policy.h`, `kArchiveKeepDays`; `IsArchiveEntryExpired`). An entry is expired when `now - closed >= 60 days` exactly (59 days 23 hours stays). An entry with no time
  (0: a window read back from the last session has none), a time before 1970, or a time in the future (the clock was set back) is never old; an unreadable clock removes nothing.
- **What goes.** Every entry of the closed-tab history (`sessions::tab_restore`: tabs, splits, groups and windows) and every page an import brought to the Archive (`kImportedArchivePref`, records with a
  closing time; one with none stays). `ExpireArchive(profile)` removes them and has the history written out in full (stock `RemoveEntryById` is only in memory until the browser quits, so a
  change that changes nothing, `ReplaceTabData(k, v, v)` on a tab the history holds, asks for the full rewrite; when every entry is expired, `ClearEntries()`; with no tab data to ask by it warns and the
  next start removes them again). No patch changes: the one call that persists is already in `0004`. `kMaxArchiveRecords` and the other caps are untouched.
- **When.** Once for each Profile, 45 seconds after its first window (`EnsureSettingsServices` → `StartArchiveKeeping`; it waits, asking again every 30 seconds up to 20 times, until the session has
  restored and the closed-tab history is read), then a watch every 10 minutes the browser runs (and 30 seconds after the computer wakes, through `base::PowerMonitor`, as `mac_sync.cc` does): each tick removes what has expired from the Archive (cheap), and asks by the wall clock whether a day has passed since the last snapshot cleanup (`ArchiveSweepIsDue`, so a computer that slept is not late by the sleep). The Archive is also checked when it opens, when the closed-tab history is first read (the keeper observes `TabRestoreServiceLoaded`, and was added first, so it removes before the browser's own reopen that waited for the load restores the newest entry), and first thing in Reopen Closed Tab (Shift+Cmd+T), before the window is asked whether it can use the Archive, so the stock reopen cannot bring an expired entry back either.
  The panel also skips an expired entry before it is removed, so one never shows.
- **Judgement: Recently Closed (History menu) is the same list, and expires too.** Splitting them would need a second store of the Archive's own entries, which this work has no reason to build: Chromium's
  list has no age limit (only 1,000 entries), the History menu shows ten, and an entry older than 60 days is only reachable by pressing Shift+Cmd+T dozens of times. The browser's History (pages
  visited) is a different store and is never touched. A closed window of pins is a record, not the pins (the Profile keeps its pins; `RetainedProfilePins`); it expires like any other.
- **Limits.** An entry or imported record with no closing time never expires (an Arc import that carried none; a window read back after a crash). `closed` is the time the entry was recorded.
- **Snapshot files** (`snapshot_cleanup_policy.h`, `SnapshotCleanupStep`; docs/page-snapshots.md sections 6 and 8). A file in a Profile's `Crescent Snapshots/` goes only when nothing refers to it, it has been
  watched unreferenced for 30 days, and its own file time is 30 days old. Each check adds the time since the last, at most **two days** (a sleep or a forward jump counts two), none at the
  first check or when the clock went back; the first finding is kept in the note (`crescent.snapshots.cleanup_note` in the Profile's preferences: ids and numbers only). A reference resets it.
  Checks run at the same times as the Archive's (not when the Archive opens), only when the session has restored, a window holds its tabs and the history and bookmarks are read.
  **What refers to a file** (`ReferencedSnapshots`): the tabs, pins, Favorites, kept pins and unopened imported pins `SnapshotIdsHeldBy` already counted for deleting a Profile, plus every page the
  back button of an open tab reaches, every page of every closed-tab entry of every kind (and a pin given to the Archive at its saved address) and bookmarks. Not yet: the Hub's
  pins (nothing publishes a snapshot until the owner says so; step 5 adds them). History of visited pages is not a reference (the viewer falls back to the live page). Settings › Advanced ›
  Snapshots' Delete and Delete All are unchanged and immediate. An expired Archive entry's snapshot goes 30 days after the entry did, if nothing else refers to it.
- **A QA-only switch:** `--crescent-qa-archive-clock-days=N` (not in official builds) runs the clock these rules count against N days ahead; recorded closing times stay real. `tools/qa-archive-seed.py` seeds a test profile's imported Archive records (added to those there), snapshot files (with ages), cleanup note and Archive clock for the live check (browser quit, own `--user-data-dir`; it refuses a folder under `~/Library/Application Support/Crescent*` unless that folder holds a file `.crescent-qa-profile`, so `touch <dir>/.crescent-qa-profile` on a test profile first; `clock --clock-days K` before running the browser with `--crescent-qa-archive-clock-days=K`).
- **Tests (first round):** `archive_expiry_smoke` (`ARCHIVE_EXPIRY_PASS 43`) and `snapshot_cleanup_smoke` (`SNAPSHOT_CLEANUP_PASS 170`), std-only headers compiled and run outside `.cache`; 31 mutations (a future time
  treated as old, 60 days kept, 59 or 61 days, an unreadable clock, the record filter inverted, the credit uncapped or capped at three periods, credit at the first check or when the clock went
  back, a reference that does not reset, a referenced file deleted, 29 or 31 days, the file's age ignored or 29 days, a file in the future or with no time, the first-finding clamp, the clock-back
  anchor, a gone file kept in the note, a new note with credit, a deleted file kept in the note, an unreadable clock acting, an upper-case id, any suffix after an id, any host) each failed a check.
- **Not run:** the wiring in a browser (needs the Chromium build); the live recipe was handed to the coordinator. Unchecked by design: what the closed-tab history does on a computer whose `tab_restore` file is damaged.

Review fixes (6 findings, all P3, from an independent review of the first round):

- **What refers to a file, completed.** `ReferencedSnapshots` now also reads, for every tab of every closed-tab entry and every open tab, the three addresses its session data can hold besides the one it already read (`crescent.archive_at.v1`): a pin's saved address (`crescent.saved_url.v1`) and the saved address a tab that left the pins waits with (`crescent.kept_pin.v1`, read with `ReadKeptPin`); an open tab's data comes from `PopulateStash`, which is what the browser writes for it. Each kind is a list in `SnapshotReferenceSources` (`snapshot_cleanup_policy.h`) and `ReferencedSnapshotIds` reads them all, so each is tested alone.
- **Saved tab groups (removed again in the next round: see "Review fixes, round 2").** The cleanup now waited until the saved tab groups had loaded (`TabGroupSyncService` lists none before; the keeper observes the service, whose `AddObserver` calls `OnInitialized` at once when it already has; no service for the Profile means nothing to wait for). Hidden groups are not in `GetAllGroups()` and there is no public way to list them, so each saved group that an open or closed tab belongs to is also asked for by id (`GetGroup(id)` is not filtered). A hidden group no tab belongs to cannot be reached; its tabs would hold a snapshot only by being a copy of a listed group's.
- **Incognito.** The window scan also reads the windows of `profile->GetAllOffTheRecordProfiles()` (`WindowCountsForProfile`, pure). `SnapshotIdsHeldBy`/`SnapshotAddressesOf` are unchanged (they also serve deleting a Profile and moving a Space).
- **Expired entries are not restorable for a while.** `ExpireArchive` runs first in `ReopenClosedHere`, before `CanUseArchive`. **Recently Closed in the History menu** is Chromium's `HistoryMenuBridge`, which no Crescent patch touches: there is no cheap hook (one would be a new Chromium patch). (Round 2: expiry now runs on every watch tick, not only the daily look, so an expired entry can show there for at most 10 minutes of running time, or 30 seconds after waking; before that it was up to a day.)
- **The note.** `kMaxSnapshotNotes` is 5,000 (about half a megabyte at most); a file not in a full note is never deleted, and takes a place as soon as a watched file leaves (tested: 5,000 watched files, a 5,001st ancient one is not noted and goes only 30 days after it was). Reading a note from the preference drops anything out of range or malformed (`NoteFromPlain`, pure; the preference code only turns the dictionary into plain numbers), including a watched time above what the rule can reach (120 days).
- **The memory-only fallback** in `ExpireClosedTabHistory` (no tab with data to ask the history to save by) is commented as unreachable in practice, with why no safe API replaces it. The removal code moved to `archive_expiry_history.h` (components/sessions only), so that `archive_record_smoke` drives it on a real `TabRestoreServiceImpl`.
- **A compile error found and fixed:** `ReadCleanupNote` bound a structured binding by reference to a temporary of a `base::DictValue` range (`-Werror=range-loop-bind-reference`). The first round had not been compiled.
- **Tests (this round):** `archive_expiry_smoke` `ARCHIVE_EXPIRY_PASS 55` (the wall-clock look), `snapshot_cleanup_smoke` `SNAPSHOT_CLEANUP_PASS 361` (each source alone, tab data keys, Incognito, a full note, the note round trip with its rejected values), and `archive_record_smoke` `ARCHIVE_EXPIRY_HISTORY_PASS` (a real closed-tab history: the oldest of four entries goes at day 61 and not at day 59, the rest stay in order, a restart reads the same, a later expiry and a total one are removed and stay removed). The pure ones were compiled and run outside `.cache`; `archive_record_smoke` was compiled with the build's flags and linked against the existing build's libraries into `/private/tmp` (nothing written in `.cache`) and run. 29 mutations of the pure headers and 5 of the history code each failed a check. **Not run:** the wiring in a browser.
- **Live-check additions:** the daily look is now due by the wall clock and asked every 10 minutes: to see it run again without restarting, change the computer's clock forward a day (or sleep the computer for a day); the next watch, or the wake 30 seconds after, runs it. The QA clock switch is a fixed offset on the same clock, so it does not make a look due by itself.

Review fixes, round 2 (7 findings, from a read-only review of the first fix round):

- **The Archive's own clock (P2).** Expiring against the raw wall clock meant one forward jump (a wrong clock setting, a correction, a restored backup) wiped the Archive. Each Profile now keeps `crescent.archive.expiry_clock` (a dictionary of two numbers): E, the Archive's "now", and W, the wall clock at the last tick. A tick (`StepArchiveClock`, pure, in `archive_expiry_policy.h`) starts both at the wall clock the first time; when the wall clock went back it moves W only; otherwise E gains the time since W, but at most **2 days** (`kArchiveMaxStepMs`), and W becomes now. Entries expire against min(E, wall clock) (`ArchiveExpiryNow`). Each `ExpireArchive` ticks it; the panel and the export only read it. **Consequence, plainly: a computer asleep, or the browser quit, for longer than 2 days counts only 2 days of that gap, so entries are kept longer, never shorter** (a computer left off for a month gives the Archive 2 more days, not 30). A jump of a year forward adds 2 days; a clock set back changes nothing and entries stay, as before. `--crescent-qa-archive-clock-days` is applied to the wall clock before the step (still compiled out of official builds); because the step is capped, a test profile that ran without the switch must have its clock seeded (`qa-archive-seed.py clock`) before it runs ahead.
- **Expiry on every watch tick (P3).** `ArchiveKeeper::Watch` calls `ExpireArchive` every 10 minutes; only the snapshot cleanup waits for its daily due. The keeper observes `TabRestoreServiceLoaded` and expires then (`ReopenClosedHere` returns false while the history is not loaded, and Chromium's `BrowserTabRestorer` restores the newest entry after the load; the keeper is added as an observer when it starts, ahead of the restorer). The "at most 10 minutes" wording above is now true for Recently Closed too.
- **No endless 30-second asks (P3).** The 20 asks every 30 seconds begin once a day (`Begin`, with its own time `cycle_ms_`, apart from `last_look_ms_`, which advances when the cleanup starts); a watch tick that finds the day's asks used up looks once, which is enough to clean up once a window opens.
- **The saved tab group source is gone (P3).** `IsURLValidForSavedTabGroups` (`components/saved_tab_groups/public/utils.cc`) accepts only http(s) and the New Tab page, so a saved group cannot hold a snapshot viewer address and the source never matched. `saved_groups`, the `TabGroupSyncService` observer and the wait for it left the keeper and `SnapshotReferenceSources` (a closed tab is protected by its closed entry).
- **Docs (P3).** The split sentence at the end of the first section is joined; `docs/manual/archive.md` says "60 days" (the code removes at exactly 60); `docs/page-snapshots.md` says the first check after a restart can credit up to 2 days of not-running time, and that a closed tab is protected by its closed entry, not a saved tab group.
- **`qa-archive-seed.py` (P3).** Refuses a user-data-dir under `~/Library/Application Support/Crescent*` unless the folder holds a file named `.crescent-qa-profile`; `imported` merges into the Profile's existing records (it replaced the list); a new `clock` command seeds the Archive clock.
- **Export (P3).** `ArchiveRecords` skips an expired entry and an expired imported page, as the panel does, against the same effective clock.
- **Tests (this round):** `archive_expiry_smoke` `ARCHIVE_EXPIRY_PASS 85` (the forward-jump assertion is replaced; the step: normal running tracks real time, a one-year jump adds 2 days, the clock back then forward, the first tick, an unreadable clock, a damaged state), `snapshot_cleanup_smoke` `SNAPSHOT_CLEANUP_PASS 358`, `archive_record_smoke` all passes; 9 mutations of the step function (8 failed a check; the ninth, dropping the unreadable-clock line of `ArchiveExpiryNow`, is equivalent: min(E, 0) is 0 anyway). `archive_views.cc` and `settings_services.cc` syntax-checked with the build's flags. **Not run:** the wiring in a browser (the Chromium build; another build was running).

### Simplified 2026-12-13 (owner's lead; second live test and Astra's re-review of `516909e1`)

**Three- and four-page pinned splits (Chromium makes only two-pane splits).** The special "listed" path is gone (`ListedSplitPanes`, the three/four-page rows in Imported pages, `OpenPendingImportedSplit` for them).
A pinned Arc split of two openable pages is one native split row. A pinned split of more pages becomes, **in its original folder and position**, a native two-pane split row of its first two openable pages followed
directly by the remaining pages as ordinary pins of that folder (`PinnedLayout`, `imported_state.cc`; the order comes from the source's node order, so the folder keeps it). A split with fewer than two openable pages is
still a folder of what opens. Import review (`split-view-first-two-kept`): "1 pinned split view of more than two pages keeps its first two as a split view; the other pages become pins beside it." (Arc source note:
"a split of three or four pages keeps its first two as a split view, and the others become pins beside it".) `split-view-imported-as-folder` now means fewer than two openable pages.
Today splits stay one row in Imported pages (`ImportedSplitRow`), whose pages are not rows of their own (`BuildImportedCatalogPage` leaves them out, so a page never shows alone on the next list page), and a page that
follows a split row is listed level with it. The Cmd+T bar also finds unopened Today splits (`PendingImportedSplits`, `today`) and opens them as the row does (`OpenImportedSplitView`).

**Live-test findings.** L1 (order): choosing a pending pinned split in Cmd+T now makes every pin waiting in that folder with it, in the import's order, so the split row no longer lands above the pins before it
(`OpenPendingImportedSplit`); Move already made them in the import's order. L2 (folder lost / sidebar not refreshed): a three-page split is a normal folder holding the split row and a pin; `OpenImportedSplit`
refreshes the sidebar on every exit.

**Astra.** (1) *(Superseded 2026-12-13, below: no receiver rules.)* (2) "Has pins" counts every pending imported
pin, so a Space with only an unopened split asks first and Manage Spaces lists it; Today pages still go to the Archive without a question, as always. (3) `MoveImportedSpaceNodes` moves a retired page that hangs under a
folder that moves, returns `kInvalid` instead of a half result, and `DeleteSpaceMoving` checks the library move on a copy **before** changing anything (a refusal says so and leaves the Space whole). (4) A Move between
import batches joins a pair whose one pane is already open (`SplitsMadeWith`). (5) A chosen target that is gone stops the deletion with a note (`DeleteAsk::target_gone`), never the Archive. (6) A Live Folder item keeps
its stored identity through the move (`ApplyFeed`), so nothing is closed, recreated or resurrected. (7) Autocomplete no longer repeats a pending split's page as a plain Open row.

### Delete Space -> Move is ordinary operations only (owner and parent decision, 2026-12-13)

Four review rounds kept finding bugs in special receiver rules, so **every receiver-side change this PR made is reverted** (`phone_sync_apply.cc` and `phone_sync_collect_smoke.cc` are back to main; `phone_sync_move_rules.h`,
its PROVENANCE entry and `MOVE_RULES_PASS` are gone; the `ASpaceMovedWithItsFolders` test in `native/core/sync/test/apply_test.cc` is gone; `native/core/**` is untouched). Move is a sequence of operations every
computer and phone on main already applies, done on the computer where the person asked (`DeleteSpaceMoving`, `space_menu.cc`; the order is `MoveSpaceStep`, `space_delete_policy.h`):

1. Pending imported pins and split views, and pins only the Profile keeps for closed windows, are made native first (as before).
2. Each destination folder is made as an ordinary new folder in the target Space (`MoveSpaceFoldersInto`): new id, same name, nesting, order, collapsed state, sort and Live Folder feed (and a Live Folder's items'
   stored identity) **on this computer**. The old folders stay until step 5, so the Space is whole if a move fails.
3. Each pin and split view is moved into its new folder or the target's top level with `SetTabSpace` / `SetTabFolder`, as Move to Space does (the person's own change), keeping when it joined its folder here.
4. Today tabs move the same way (`SetTabSpace`).
5. The old folders and then the Space are removed. **The Space is never removed unless every move was made** (`MayRemoveSourceSpace`: no tab left in it, every pin in its new folder, every kept or imported pin a tab
   now); otherwise the Space stays with what is left, the folders made so far stay, and a note says so.
Kept source-side fail-safes: the imported library is validated first, Move is not offered while the Profile's import is still making pins, a target gone at commit deletes nothing and says so. Also fixed: Cmd+T
marks the requested split as made only when `JoinedSplitNodes` says its panes are one split view now.

**Other devices (known limitations, not fixed here):** a computer or phone sees plain creates, pin moves and removals. Whatever the ordinary path does there is the behaviour: a pin no window of that computer holds
may not move; a folder's collapsed state, sort order and Live Folder feed and a pin's time in its folder are not in the sync contract; split views are two pins on a receiver (as for any Move to Space). Several
removals in one round are limited to 150 actions a round.

## A Profile with no Spaces has no icon; drafts left without their panel (2026-12-14)

Found on a signed build of main 1ab89e1d. **Compiled and smoked on the mini only; not run in a browser.**

- **Causes.** (1) `SpaceRowProfiles` (`space_row.h`) showed a Profile whose registry had no real Space as a collapsed "Profile" placeholder (clicking it opened an empty window that FirstSpaceGuard gave a Home), at the end of the saved order. (2) A draft Space (`"draft": true`) was removed only by the panel's destructor, through the first window of its Profile, and only when that removal went through; a panel that went with its window, or a removal that was refused, left it, and `MainSpaceExcept` / the hand-off could then land a window in it with no panel.
- **Fixes.** A Profile with no real Space, loaded or read from its Preferences file (`UnloadedSpaceCounts`, read by the footer), has no icon in the row (`ProfileHasRowIcon`); everything that reads the row (Cmd+T Spaces, Next/Previous, Go to Space N, the Spaces page, the hand-off) follows. A Profile whose registry cannot be read keeps its icon. Opening such a Profile by the Profiles menu or the dock still gives it a Home; Create a Space (Profile picker) and Settings > Profiles make its Spaces. Archived Tabs' "From <Profile>" still reads the Profile's Archive. Drafts: the panel's teardown, Cancel/Leave, Space switches (`RefreshSpaceSwitcher`), a Profile hand-off, the Library opening, a Profile loading, and startup run `SweepOrphanDrafts`: a draft no live panel of its Profile makes is removed (through a window, else from the registry itself) and a window showing it moves to the first real Space (`MainRealSpaceExcept`, never a draft). The hand-off never switches into a draft; Cmd+T and Move to do not list one.
- **Not verified.** The sweep and the row were not run in a browser. A Profile that is never loaded is not swept (nothing shows it) until it loads. A hidden sidebar keeps its panel and draft.
- **Round 2 (Astra's review of 51f0c60f): a draft is invisible to everything but its own Create panel.** One rule, in `workspace_registry.h` (`IsDraftSpaceRecord`, `IsDraftSpaceId`, `HasRealSpaceID`, `RealSpaceCount`, and `MainSpaceExcept`, which now never picks a draft) and `space_create_policy.h` (`ExportDestinations`, `DeleteDestination`, `PromoteSoleOrphanDraft`). (1) Export ▸ lists only real Spaces and `ExportSpaceIntoFolder` / `MoveSpaceFoldersInto` / `IsValidSpaceMove` refuse a draft target when they commit; `RemoveSpace` refuses to remove the last real Space while only a draft would be left; and the sweep turns a draft that is a Profile's only record, with no panel, into a real Space (its draft flag goes; "New Space" becomes "Home"). (2) The native tabs-on-top Spaces menu and the split tab's Move to Space list (patch 0006) skip drafts. (3) The Preferences read that backs the footer and Settings counts only real Spaces; a changed count queues every window's row, and the parsed file is cached by path, size and modification time. (4) Sync's Space deletion and `DeleteSpaceOf` (whatever Space was supplied) never keep pages under a draft, and sync's "last Space" check counts real Spaces. Compile and smokes only; not run in a browser.
- **Round 2b (live test of 51f0c60f: "Switch to Second — Profile" stayed after the Profile's last Space was deleted).** The Space row asked `HasWritableWorkspaceRegistry` of a loaded Profile and, when that said no, took the Profile as "unreadable" and kept its icon; and the unloaded fallback re-read the Preferences file, which can still hold the old registry until it is written. The empty dictionary `{}` is the valid registry of a Profile with no Space (`IsValidWorkspaceRegistry`; sync, Settings and the smokes all rely on it), so it is not changed. Now the row reads what a loaded Profile holds whether or not it can be written (`{}` or no real Space: no icon; only a wrong type or an unknown version is unknown), `kProfileSpacesRemovedPref` with no real Space means no icon, and the count a loaded Profile held is kept for when it unloads (the file is read only for a Profile the row has never seen loaded). Compile and smokes only; the live test above needs repeating.

## Space card footer, one tab-list scroller, pins in a torn-off window (2026-12-14, branch `desktop/spaces-card-footer`)

Three owner requests in one branch, in three commits. **Compiled and smoked on the mini only; none of it has been run in a browser by the agent that wrote it** (the drag feel, the menu placement, the scroll behaviour and the torn-off window are for a person to try).

**1. Each Space card on the Spaces page has a footer** (`SpacesBoard`, `library_views.cc`; decisions in `space_card_footer_policy.h`, `SPACE_CARD_FOOTER_PASS`). Its own row under the list with a thin line above it; a drag handle (the four-way move cross, `kMoveCrossIcon`, drawn in `library_views.cc`) at its start and "⋯" (`views::kMoreHorizIcon`) at its end.
- "⋯" opens the Space's own menu, the one a right-click on its icon in the Space bar opens (`ShowSpaceMenu`), above the button and back from it (`SpaceMenuPlacement::kAboveBack`: the anchor reaches the display's bottom so that the menu has no room below; `kTopRight`, which a right-to-left window mirrors). Named "Space options: name".
- The handle ("Move name", focusable, grab cursor) lifts the card with a shadow, the others slide into the place it leaves, a release saves, Esc puts it back, and near the board's edges the board scrolls. The Left and Right arrows move the card one place (mirrored in a right-to-left window). Both save through `SaveSpaceRowOrder`, **the Space bar's own drop** (now declared in `space_row.h`), so the Profile and registry rules are the same; the geometry is `space_drag_policy.h`'s (the lift transform moved there). The cards are a subset of the Space bar's row (an unloaded Profile has an icon but no card), so a move of cards is turned into places of the whole row (`SpaceCardRowIndices`).
- Disabled when there is a single card, the saved row cannot be written, the window cannot save it (a private window), or the Space is being moved to another Profile. The page is not rebuilt under a press or a drag; the rebuild a drop causes keeps the page's scroll and focus (`SpacesPageState`; the handle and "⋯" are tracked as `move:` and `more:`).
- Presses on the handle are not window drags: the Library fills the sidebar below the (hidden) top container, `VerticalTabStripRegionView::IsPositionInWindowCaption` returns false for any visible child it covers, so no HTCAPTION. Read, not run.

**2. The tab list is one scroller** (patch `0006`, `sidebar_list_scroll.h`, wiring guards in `tests/sidebar_list_scroll.test.mjs`). Chromium's vertical strip gives the pinned rows and the Today rows a scroll view each and squeezes both into the strip's height. The strip now sits in one scroll view of the sidebar's (`VerticalTabStripRegionView::AddTabStripView`), inside `crescent::SidebarListBox`, which asks the strip for its height with **no bound** (a box layout would pass the viewport's height on and the strip would squeeze again); each of its two scroll views then gets all its content and never overflows. The active tab is brought into view in the new scroller (`TabStripView::EnsureViewsVisibleInViewportPostLayout`), a drag's auto-scroll and scroll synchronisation use it (`GetScrollViewForContainer` of the pinned, Today and group containers, `TabDragHandler`), and the Space-swipe pictures (`profile_handoff.cc`) take only what it shows. **The Favorites and the Space title row are the first rows of the pinned container, so they scroll with the list, as they scrolled with the pinned box before; they are not fixed at the top.** The footer, the Space bar, "Clear" and the other sections under the list are outside it and stay.
- Not covered: keyboard focus moving along the rows no longer scrolls the new scroller (the strip's two scroll views take `ScrollRectToVisible` and stop it); the hover card is not hidden when the new scroller scrolls.

**3. A window made by dragging a tab out gets the Profile's pins** (`window_pins.cc`, `PlanNewWindowFill` in `window_pins_policy.h`, `WINDOW_PINS_POLICY_PASS`). `FillNewWindowPins` used to skip every window `TabDragController` made. Such a window now gets unloaded copies like a requested window, without a request and without using one up, once the drag is over (it asks `TabDragController::IsActive()` every 200 ms; a drag that ends in another window's tab strip closes the new window, which must not have been filled meanwhile). The tabs it holds are its own: a dragged pin is held already, so it is not added twice (`FillAddsPin`) and the source window gets its copy through part 2 (`PlanPinSync`: a pin put into a window); it is never watched as "only copies" (`HoldsOnlyPinCopies` is false for a window with no watch); private windows, restored windows and a window that holds no tab get nothing; dragging into an existing window makes no new window. Not verified live: the order of the copies against a dragged pin, and a dragged split view.

**Review round on the branch (Astra, PR #388 at 8c5afc73).** Fixed: (1) no callback pointing at the strip is left on the list scroller (the next scroll pass is asked of the strip's own scroll view); (2) a window torn off a restored window is a tear-off first (`PlanNewWindowFill` checks `dragged_out` before `restoring`); (3) a pin torn out of a window comes back to it when another window holds a copy (`ReconcileAfterTearOff`, `TearOffCopiesToRestore`; a pinned split is joined again from the Profile's snapshot); (4) the pins a fill adds go next to their template neighbours (`PinInsertionIndices`, `SpaceTabSpec::pinned_index`); (5) outside refreshes of the Spaces page wait for a held card (`RefreshLibrarySpaces` asks the page; `RebuildLibrarySpaces` rebuilds); (6) the drop area starts at the list's viewport; (7) `CurrentLists` skips a section the list shows none of; a focused row scrolls into view in the list and the hover card goes when it scrolls.
**Not done: Favorites and the Space title fixed at the top.** They are children of the pinned container (`PinnedTabContainerView`, the Favorites' tab views and the folders panel that holds the title row) inside the list that scrolls, so they scroll with it. Keeping them put needs them outside the scrolled clip: a clip that cuts the rows off below them cannot leave them (their ancestors' layers are the rows'), and counter-translating them cannot hide the rows scrolling under them (the backdrop behind is painted per window). It needs the Favorites tab views and the title row to be laid out outside the pinned container, which is a change of the tab collection's views, not of the scroller.
**Found live on 8c5afc73 (signed build, 30 pins):** the wheel did not scroll the sidebar. The strip's pinned and Today scroll views took every scroll event (a `ScrollView` with layers answers any `ui::ScrollEvent` through the compositor and stops it; a wheel event counts as handled whenever its bar exists) and never overflowed, so the list above never saw one. The region now holds `EnableScrollSynchronization()` on both while the strip is in it (they leave scroll events to what is above them). The handle is the four-way move cross (`kMoveCrossIcon`), not diagonal arrows. **Not tested natively:** a views unit test that sends a wheel or scroll event to a row and checks the list's offset needs `views_unittests`, which this repo's mini flow does not build; the wiring is guarded in `tests/sidebar_list_scroll.test.mjs`.
**Second review round (Astra, 207b1859).** (1) The animation path of the scroll-into-view pass asks again with the strip's own scroll view too. (2) A torn-off pinned split is joined again from everything that moved, whether or not part 2 had put its panes back already. (3) The fill of a window made by a drag takes the order from the snapshot the Profile keeps (a template window that lost the dragged pin has no place for it): `MergePinOrders`. (4) to (6) `folder_views.cc`: a folder or folder-pin drag auto-scrolls at the list's viewport (`ScrollAncestor` returns the list), both drop-zone builders are cut to the list's viewport, and `CrescentFolderPanel` watches the list (it is built before the strip is put in it, so it looks again in `AddedToWidget`). The fixed header for the Favorites and the Space title is not part of this PR.
**Found live on 207b1859: the hover card stayed through a wheel scroll** (and travelled up with its row over the title-bar area). The list scrolls in the compositor, which runs no callback of the scroll view, so the callback hid it only for programmatic scrolls. `SidebarListScrollWatch` (a pre-target event handler on the list, `subtle_scroll.cc`) hides it on any wheel, trackpad (momentum too) or scroll-gesture event over the list.
**Third review round (Astra, e1410389).** A tear-off now keeps its own record (`TearOffRecord`, `window_pins.cc`): the source window's pins, their order, split views and layouts as `OnTabWillBeRemoved` finds them, before anything changes. The source window is repaired from it (the pins that left, put back in their place, and the split joined again from the whole moved set), the window made by the drag is filled in its order (`PinOrderForFill`, the snapshot only when there is no record), and the sync that gives the source its copy back inserts by it instead of appending (the snapshot is read again from the source after sync has appended the pin and loosened the split). The region takes the scroll watch off the list before the list goes; a scroll cancels a hover card that is still waiting; Today takes a folder-pin drop only where the list shows it.
**Fourth review round (Astra, 6341832a).** The tear-off record is one session per drag (`TearOffSession`, `DragSessionCapture`): taken once, at the first removal of a tab drag (nothing for closing a tab); later detaches of the same drag only add to what moved; read only by the source window (repair, and the sync that gives it its pin back) and by the one window the drag made (the fill, which claims it); let go when both are done. No Profile-wide, time-windowed record any more. The source repair asks what the Profile keeps at that moment (`PinsKeptNow`: the snapshot and every pin a window holds, minus the ledger's drops) so a pin unpinned since the detach stays unpinned. The Today fallback drop clips its rows to the list's viewport and does not extend to the footer when rows are hidden below it (`TodayDropBottom`).
**Found live on 4315f6dc: a torn-off split came back above the folders** (both the new window and the repaired source). Cause: a drag of loose pinned rows makes the folders placed just before them leave them (`PinRowDrag`, `DraftLeavingFolderPlaces`: they are re-anchored to the pin after, so none follows the row), and `FinishPinRowDrag` kept them gone when the drag ended with the pins no longer in the window. The window gave the pins back in their strip places, but the folders were now anchored to the pin after them (the profile's pref, so in every window): the split showed above Welcome and Research. A single mid-list pin has no folder before it, which is why it was fine. Now a drag that took the pins into another window puts the folders back (`PinRowFoldersAfterDrag`, `sidebar_row_drop.h`; `PinRowDrag::dragged` names the pins). Not tested live.

## 2026-12-14: no made-up Home after a Profile's last Space is deleted

- **Found on the owner's two Macs.** The MacBook (a joined client) deleted the last Space of a Profile; the Mac mini (the Hub) then showed a new empty "Home" in that Profile, fifth in its Space bar. Cause: the collector made up a Space `home-<profile>` for any Profile with no Space and published it, and `apply.cc` made every Hub Space the browser lacked into a real one.
- **The design (small, on purpose).**
  1. *The collector never makes up a Home.* A Profile with no Space is its Profile node and its Favorites; what is in no Space (pins, folders, open pages) is not published (`AppendProfile`). It has no window in normal use after a Delete Space.
  2. *The publisher never trashes a `home-<profile>` on its own initiative.* When a browser stops listing one (an upgrade, a first real Space of its own) the record lets go of it and the Hub keeps it, with whatever another device put in or on it. Only a real Space of the browser that is bound to that id (`PublishSnapshot::bound_homes`, from the host's id binding) goes to the Trash when the person deletes it, and so does one named in `removed_spaces` for its Profile (the last Space).
  3. *The applier makes a Space of a Hub `home-<profile>` unless it is pristine:* named Home, no icon or theme, no pin, folder, Today row or Archive row (skip reason `EMPTY_MADE_UP_HOME`, which Settings' "could not be placed" line does not count). A renamed, restyled or filled Home is a Space like any other. A computer whose Profile has no Space makes no Space or Favorite from the Hub (`lacks_a_space`): its registry has nowhere to put one.
  4. *There is no automatic repair.* The mini's leftover Home is deleted by hand once this ships; by 1 and 2 it stays gone.
  5. *A Profile's last Space deleted on another computer is deleted here too,* by the rules of any remote Space deletion plus one: the Space must be in the Hub's own Trash (never merely missing from a tree), and the Hub must show the Profile with no live Space (`ApplyOptions::last_space_follows_trash`, `ApplyAction::may_be_last`). The host runs the ordinary Delete Space for a last Space (`RemoveLastSpaceNow`): the window moves to another Profile's Space first, every tab of the Space, Today tabs included, goes into the Archive of the same Profile (`DeleteSpaceOf` closes `SpaceTabs`, pinned and Today, into the Archive), and the Profile is left with no Space and no icon in the Space bar. A pin the Mac made that the Hub was never told of keeps the Space, as it keeps any removed Space. Sync asks every round, so the same Space is tried once in five minutes (`MaySyncTryDeletion`): a refusal (no other Profile here has a Space; a Space being made) says its note once.
  6. *`removed_spaces` names the Profile it was deleted from,* in the planner and in the publisher.
  7. *iOS:* a Profile the Hub shows with no Space gets a stand-in Space (`Space.standIn`) that is never in the sync projection until the person renames it or pins in it; a fresh phone's born-with Space paired to such a Profile is one too.
- **Review of the redesign (Astra, 755f67de), fixed.** (a) A released `home-<profile>` takes the whole recorded subtree with it (a folder of the older build's and a pin in it): a phone's pin in that folder is not trashed. (b) A pristine Home does not count as a live Space when deciding whether the Hub shows the Profile with none, so a deleted last Space is deleted on every computer, also while an older build still publishes its Home. (c) A Space another computer deleted is deleted here only if every page of it can go into the Archive (the Archive usable, no data: or extension page in it): `SpaceMayBeDeletedBySync`; the person's own Delete Space is untouched. (d) Right before a last Space goes, after the window has moved, the host reads the Profile again and keeps the Space if it holds a pin or folder the plan did not know (`SpaceHoldsOnlyWhatThePlanKnew`, `ApplyAction::covers`). (e) The Hub Mac schedules a round for when the five-minute wait is over (a joined Mac's pull rounds come on their own). (f) A joined Mac that links a starter Profile to a Hub Profile with no Space keeps the starter's Space as a stand-in (`standin` in its registry record; rename or icon takes it off, a pin or folder in it publishes it): `StarterSpaceIsStandIn`. Theme edits do not clear it on the desktop (the desktop keeps a Space's theme apart from the registry). (g) iOS: Edit Space → Save with nothing changed no longer makes a stand-in the person's.
- **Round 4 (Astra, a06fdf51), fixed.** (1) "Shows nothing" for the Archive check is Crescent's `IsSpaceFiller` (history and the committed document) or a blank page with no history: an extension's new-tab page and a blank page with history are pages (`PageShowsNothing`). (2) Both registry readers (the open window's and the Preferences file's) read a Space through `CollectedSpaceOf`, so the live join path keeps the `standin` flag. (3) Welcome's guide pins and folder do not claim a stand-in (`StandInIsClaimed`); the open-window reader clears the registry flag when a pin or folder claims it; Rename with the same name, or the same icon, does not. (4) A joining Mac uses the applier's pristine-Home rule (`IsHubSpaceOf`) for "the Hub's Profile has a Space" and for the Space it binds its starter to (the Hub Mac's `PlanLibrary` is unchanged). (5) Right before a last Space goes, the Profile must be read (covered) now and have the Space (`SpaceHoldsOnlyWhatThePlanKnew` takes the Profile). (6) The same look includes the Space's name and icon (`ApplyAction::name`/`icon` for a last-Space removal). (7) The Hub Mac schedules the retry round for every refused Space deletion, not only a last Space (`SyncDeletionWaits`). No new UI: "show why a synced Space deletion is waiting" is a separate issue.
- **Round 5 (Astra, 9921fca5), fixed.** (1) A tab that has not loaded (restored, never selected) is judged by the controller's saved last entry (`UnloadedPageShowsNothing`): a saved data: or extension address blocks a synced deletion; the check uses the Archive's own `Listable`. (2) The removal carries the Space's untruncated local name (a 300-byte name no longer refuses the deletion forever). (3) The Default dot (`""` for a missing icon key) does not clear a stand-in. (4) Open tabs of an unclaimed stand-in are not published, under it or under another Space. (5) `PlanLibrary` (Hub Mac) and the iOS tree reader use the pristine-Home rule: a pristine `home-<profile>` is never bound or made a Space (`hub_link_policy.h: IsPristineHome`; `SyncedTree.init(view:)`). `TreeNode` has no theme, so a Home someone only gave a theme is the one case the Hub Mac's link cannot see.
- **Round 6 (Astra, 840951e5), fixed.** iOS: a pristine legacy Home is skipped by the tree reader only for a phone with no binding to it yet (`SyncedTree.init(view:bound:)`, `bound` = the id map's synced ids). A Home the phone is already bound to keeps being tracked, so a later desktop deletion arrives as a deletion and the phone no longer moves the Space back out of the Trash (`testAHomeThePhoneIsBoundToStaysTrackedAndItsDeletionIsNotUndone`; fails without the fix). A Home that only has a theme is still skipped by the Hub Mac's link: a follow-up.
- **Checked.** Native, 17 of 17: `apply_test` (`APristineHomeIsNeverMadeASpace`, `AHomeIsNotTrashedByTheBrowserThatStoppedClaimingIt`, `AProfilesLastSpaceNeedsTheHubsTrash`, `AProfileKeptWithNoSpaces`), `two_desktop_test` (`LastSpaceDeleted` with and without an older build's Home, no hand-off; its "Archive" is a model written by the test, not the browser's own). iOS simulator: `SyncBridgeSafetyTests`. Chromium smokes on the Mac mini: see the PR.
- **Not run:** a real two-Mac run; `RemoveLastSpaceNow` and the window hand-off in a real window. The native "restart" test only models the Archive's rule (the Archive is the browser's): no native test can run the browser's own Archive.

## Boosts: a per-site look in the Library, and the Easels button is gone (2026-12-16, branch `desktop/library-boosts`)

Library, Boosts (formerly a disabled placeholder) is now a page, and Library, Easels (which opened nothing) is removed from the rail (`LibraryPage::kEasels` too). The Arc import still says Easels stay behind (`import_review.cc`). A **Boost** is a look and a behaviour of one site in one Profile: it changes how pages of that exact host (for example `docs.example.com`; `www.` and sub-hosts are other sites) look in that Profile's tabs, Quick Windows and Peeks, and only while it is on. Never in Incognito or Guest, never on a page that is not http or https, never on Crescent's own pages.

- **Data (`boost_policy.h`, `boost_store.h`).** Profile preference `crescent.boosts`: a list of `{id (UUID), name (default "My Boost", at most 60 characters), host, enabled, created_ms, color {mode off|tint|invert, hue 0-360, saturation 0-1}, font ("" or a name from the fixed list of 18), font_scale_percent (90/100/110/125/150), text_case ""|upper|lower, zapped [CSS selectors], css, js}`. At most 200 Boosts, 64 KiB each of CSS and script, 500 zapped selectors of at most 512 characters, and 1 MiB of CSS, script and selectors in all (the Preferences file stays far below the 16 MiB the phone-sync collector accepts; a save over it is refused with a message in the editor, and a read past it keeps the record but drops its code). The rules run when a record is read (what can be put right is put right, what cannot, a record without a usable id or host, is left out) and when it is written (a list that breaks one is refused whole). **Boosts are local to the computer: the preference is registered without a sync flag, nothing in the sync collectors or in the export writers reads it, and `tests/boost_wiring.test.mjs` fails if another file starts to.** (So a Boost is not on a phone, not on another computer of the same Hub, and not in a Crescent export.)
- **Engine (`boost_engine.cc`).** A page helper (`WebContentsUserData`) on every tab of a regular Profile: windows get it through a tab-strip watcher started from `EnsureSettingsServices`; a Quick Window's page and a Peek's page (which are in no tab strip) get it where they are made. One function (`EligibleHost`) decides which pages Boosts may act on: a regular Profile, a live primary main frame that is not an error page, an http or https address with a host a Boost can name, and an HTML document (a PDF or another plugin document is not). A per-Profile hub builds each host's stylesheet once for each change of the preference and tells only the pages of hosts whose stylesheet changed. On each committed main-frame document (a page back from the back-forward cache too), on DOMContentLoaded, and when its host's stylesheet changes, the helper puts the Boosts' stylesheet on the page with `ExecuteJavaScriptInIsolatedWorld` in a world of its own, `ISOLATED_WORLD_ID_CRESCENT_BOOSTS`, a named id that `0008` adds to `chrome/common/chrome_isolated_world_ids.h` (the call CHECKs the id is at most `ISOLATED_WORLD_ID_MAX`, 11; the compiler checks it here with `static_assert`s). What was put on each document is kept per document, so a Boost turned off while the page was in the cache is taken off when it comes back. The stylesheet is a constructed stylesheet (`adoptedStyleSheets`), not a `<style>` element, so a page's Content-Security-Policy cannot refuse it (a `<style id="crescent-boost-style">` is the fallback where constructed sheets do not exist). **Known limitation:** a page's own scripts can read that sheet (so a Boost's CSS and zapped selectors) and remove it, through `document.adoptedStyleSheets`; Chromium has no browser-side way to add a user-origin sheet to an ordinary page except the extensions' renderer path, which needs an extension host. Nothing the page does reaches the preference. The person's own script runs once for each document (DOMContentLoaded), in the same isolated world: it sees the page's DOM, not its variables. Every injected script also checks `location.hostname` against the Boost's host. **The isolated world uses the page's own Content-Security-Policy** (it has none of its own): the stylesheet is not affected (constructed sheets are not CSP-checked), but a person's script that uses `eval`, `new Function`, `innerHTML` under Trusted Types, or loads resources through CSS `url()`, can be blocked by the site's CSP, and nothing in Crescent works around that. `view-source:` pages and PDFs get no Boost, a prerendered page gets its script when it is activated, and the picker's preview rules are taken off with the picker (Esc in the page keeps them until the click is saved; the editor closing, Reset, Open as Tab and the page leaving clear them). The Android Java copy of the world ids (`ChromeIsolatedWorldIds.java`) is in step with the patched enum.
- **Looks.** Tint: a full-page layer that multiplies a light wash of the colour plus a faint wash under it (neither takes a click); saturation 0 means no layer. Invert (dark): `filter: invert(1) hue-rotate(180deg)` on the page, with pictures, video and canvases turned back. Font: every element except code, icon fonts and symbols (so fonts that are icons stay icons), each stack ending in a generic family so a computer without the first ones falls back. Size: CSS `zoom` (it also scales sites whose sizes are in pixels; a page laid out in viewport heights can overflow a little). Case: `text-transform`. Zapped elements: one `display: none !important` rule each. Custom CSS comes last.
- **The page (`boost_views.cc`).** Library, Boosts, 440 wide like the others: a "Search Boosts…" field (name and host), "New Boost" (for the active tab's site; disabled with a tooltip when that tab is not an http(s) page, or at 200 Boosts), rows with the site's icon in a rounded light tile (a Boost that is off shows it faded with a diagonal stroke), the name, the host, and a switch at the trailing edge that shows while the pointer is over the row or the row or the switch has the keyboard. A click opens the editor. Right-click: Rename (a dialog, 60 characters) and Delete, which asks first (a confirm dialog, "Delete" or "Cancel"; there is no undo). Two empty states: no Boosts, and no match.
- **The editor (`boost_editor.cc`, `OpenPeekWithPanel` in `peek.cc`).** A Boost opens its site (`https://<host>/`) in a Peek over the window's active tab (a Peek that no link opened; the Library stays open beside it), and beside the card (at the trailing side, 200 wide) a panel: close, the name with a menu (Rename, Delete), Reset; a hue and saturation field with a draggable handle (arrow keys move it) and Tint / Invert / Off; 18 font tiles ("Aa" in each family; the chosen one again clears it); a Size button (cycles 90 to 150, highlighted when not 100%) and a Case button (as written, UPPER, lower); Zap (an outline follows the pointer in the card's page, a click hides the element and records a selector: its id, else tag and classes, else an `nth-of-type` path, each only if it is unique; only clicks the person made count (`event.isTrusted`), so a page cannot make Crescent keep a selector, and the picker holds at most 64 picks; Esc or the button ends it; "Zapped: N, Undo" shows when N is above 0). A picker session belongs to one document: if the card navigates, nothing more is run in it and an answer that was on its way is dropped, and Reset also drops a late answer; Code… (a dialog with a CSS and a JavaScript text area, Save or Cancel). Every change is applied through the preference onto the latest stored record (so two editors of one Boost, or a rename elsewhere, do not undo each other), and the card's page and every open page of that host in the Profile follow at once; a drag writes at most every 100 ms. The panel scrolls when the card is shorter than its controls. The card's Open as Tab makes it a tab as a Peek's does and the panel goes; Close and Esc close it. The picker's answer is read by asking every 250 ms (`ExecuteJavaScriptInIsolatedWorld` here does not wait for promises).
- **Not done.** The command bar's "New Boost for This Site" and "Boosts": a command needs an entry in `native/core/config/command_registry_table.h` (the registry that `commands.jsonc` and `keybindings.toml` read), which another agent owns. Boosts are not on a phone.
- **Checked.** `boost_smoke` (`BOOST_PASS`): the limits, hosts, ids, names, selectors, validity, put-right-on-read, the list operations, the search, the zap list, the cycles, the font list, every stylesheet, the scripts' text, and a round trip through a preference. `tests/boost_wiring.test.mjs`. The generated scripts were run in desktop Chrome against a page with `style-src 'self'` (the sheet still applied; tint, invert, font, size, case and a zapped element looked right; the picker found unique selectors, ended on Esc, and the person's script ran once).
- **Compiled, not seen live.** The Boosts page and its switch, rows, menu, Rename, Delete and New Boost; the editor panel and its colour field, tiles, buttons, Code dialog and Esc; the Peek's room for the panel; the helper on real tabs, Quick Windows and Peeks and the live restyle of other tabs; the zap picker through the 250 ms poll inside the browser. The CSS and scripts were seen in Chrome, not in Crescent.
## The Spaces page's cards work like the sidebar (2026-12-16, branch `desktop/spaces-board-interactive`)

**What exists:** each Space's card on the Library's Spaces page (`SpacesBoard`, `library_views.cc`):

- **Header.** The Space's icon is a button of its own (the icon picker), then the name (shows the Space), a compact Profile chip (the Profile's emoji and short name; it opens the Space menu's own "Set Profile" list with New Profile…, `ShowSpaceProfileMenu` in `space_menu.cc`, so a choice does what the menu's does), and a brush button that opens the Space's theme editor at the button (`ShowSpaceThemeEditor(..., show_space=false)`: the window is not moved to the Space, and the editor keeps its place and stays usable when the card is in another window than the one the editor edits). The second row with the Profile name and the pencil are gone. The icon and brush buttons are disabled, with a tooltip, while the card's Profile has no normal window.
- **Look.** A card is painted with `SpaceThemeTokens(profile, space)` (the Space's own look, or its Profile's theme, a preview included). Previews, their end, saves and a change of the shown tokens call `RefreshAllLibrarySpaces`; the page is built again only when a card's tokens changed.
- **List.** The Space's pinned section as the sidebar draws it (`SpaceOutline` in `folder_views.cc`, for any Space of a Profile, using `OrderOutlineList`, `SortedOutlineFor` and the folders' places): loose pins and folders interleaved, folders nested and indented, a split view one row, imported pins not made yet at the end of the folder they wait in; sleeping pins and Favorites are not listed (as in the sidebar). Rows use the sidebar's height, hover shape and glyphs. Every folder starts shut; a click opens or shuts it in the card (not saved, kept across rebuilds in `SpacesPageState::open_folders`; it neither switches Space nor touches the sidebar's own open folders). A pin row has the sidebar's own hover button ("−" closes the page and keeps the pin, "×" removes an unloaded one: `PressPinRowButton`).
- **Drag and drop** (a press and drag on a pin or folder row; imported pins not made yet are not draggable): the dragged copy follows the pointer, the drop place shows as a line or an outline (`ResolveRowDrop` and `RowDropPlace` of the sidebar, in `sidebar_row_drop.h`), a refused place says why on the copy, Esc cancels, the board scrolls sideways and a card's list up and down near its edges. The drop (once the release is over) is: in the same card, the sidebar's own placement (`PlaceRowInSpace`, now shared by the sidebar's drop and the cards); on a card of another Space of the same Profile, a pin's move (`MovePinToSpaceAt`: Move to Space's `SetTabSpace`/`SetTabFolder` and a place, without moving the window; a window that had the pin in front shows another tab of its Space, `KeepSpaceTabInFront`) or a folder's (`MoveFolderToSpaceAt`: the folder and its subfolders are made again in the Space under new ids, imported pins not made yet are made first, every pin moves keeping when it joined its folder, and the old folders go only when every pin has moved); on a card of another Profile, the pin or folder is made again in that Profile's Space (`MoveRowToOtherProfile`: address, title, name, emoji, folder names and nesting under new ids) and removed here only when every page arrived, without a record in the Archive. Cookies and site data do not move: the pages load with the other Profile's sign-ins. A split view's row can only be reordered in its Space (the sidebar's refusal text); a folder with a split view inside cannot go to another Profile.
- **Rules** are in `spaces_board_policy.h` (`BoardRowsShown`, `ShortProfileName`, `FolderSubtreeIds`, `CopyFolderSubtree`, `BoardDropRefusal`, `BoardListScrollStep`), checked by `sidebar_policy_smoke` (`SPACES_BOARD_PASS`); the wiring by `tests/spaces_board.test.mjs`.

**Right-click** on a pin or folder row is not changed: the sidebar's own pin menu works only for the Space the window shows (`CanMoveTabToSpace` needs `IsTabInActiveSpace`), so for other Spaces it would open nothing.

**Not checked live:** every interaction above (a build only compiles it): the chip menu and its refusals, the theme editor from a card of another Profile and its live preview on the card, the folding, the hover button, each kind of drop (same card, another Space, another Profile), the refusal texts on the copy, the edge scrolls, Esc, a drop into a shut folder, a hidden window as the target, RTL.

## A refused Keychain is asked again at Try again (2026-12-18, branch `desktop/keychain-retry`)

**The fault:** on a first run the Welcome page's "Use this Mac as my Hub" said the Keychain would not protect the sync keys, and Try again failed at once with no macOS prompt. Chromium reads its Safe Storage key from the Keychain once, as the browser starts (`OSCryptAsync::GetInstance`, from `BrowserProcessImpl::PreMainMessageLoopRun`), and keeps the answer for the whole run: a refused prompt leaves an Encryptor whose key ring holds the provider with no key, and every later `GetInstance` hands out that same Encryptor without asking anything. Crescent seals the Hub's and the replica's sync keys and the account session with it, so every try after one refusal failed (`SECRETS_UNAVAILABLE`, and the session "Secure storage isn’t available") until the browser was quit.

**What changed (Crescent's own code; no Chromium patch beyond one dependency line in patch 0006):** `keychain_retry.{h,cc}` hands out the Encryptor, and `keychain_retry_policy.h` is the rule. Work nobody is waiting for (a start at launch, a step of a move, a timer) gets what Chromium has and never asks. Work a person is waiting for (Turn On, Try again, "Use this Mac as my Hub" and its Try again, pairing or resuming a replica, a new sign-in) asks the Keychain again, with a new `OSCryptAsync` made with the same providers as the browser's (so what it seals the browser's own Encryptor opens at the next launch), once however many callers are waiting. A refusal is handed to the callers and forgotten; a key that can seal is kept for the run and serves the Hub, the replica and the account together. `PhoneSync::TurnOn` is the person's action; `TurnOnQuietly` is for the automatic starts. The account keeps no Encryptor of its own any more, and a session that could not be saved is saved again at the next session check, at a new sign-in, and when a key is first gained.

**What is never done:** a key row is never replaced: with a refused or different Keychain a stored key is "unreadable" (`SECRETS_UNREADABLE`), nothing is written, and the Keychain that allowed it before opens it again. The words for `SECRETS_UNAVAILABLE` now say what to choose and what to answer when macOS asks (`phone_sync_model.cc`).

**Cannot be retried:** other platforms (there is nothing to ask); a Keychain item whose key changed or was deleted; the rest of Chromium (cookies, passwords) keeps its own refused Encryptor until the next launch; a launch-time start never prompts by design.

Checked by `keychain_retry_smoke` (the rule, no Chromium: `tools/check-policy-smokes.sh`), and with a real "refused" key ring then an "allowed" one (`keychain_test_encryptors.h`) in `sync_hub_service_smoke` (a first run refused three times, then started; an existing Hub refused is unreadable and byte for byte unchanged, then opened), `sync_sealed_store_smoke` and `cloud_account_smoke`; the words by `phone_sync_smoke`. **Not checked live:** the real macOS prompt on a Mac whose first prompt was closed, and a launch after the person chose Always Allow.

## Move To lists every Space of every Profile (2026-12-24, branch `desktop/move-to-other-profiles`)

The tab menu's Move To and its Find Folder panel used to list only the Spaces of the window's own Profile. They now list every real (not draft) Space of every loaded, ordinary Profile, in the sidebar footer's order (`CurrentSpaceRow`, then `MoveListedSpaces` in `move_to_policy.h`). The tab's own Space keeps the tick. A Space of another Profile reads `icon  name  —  Profile name`; a Space of the tab's own Profile reads as it did, so a person with one Profile sees the menu they always had. Its submenu is the same (Pin at Top Level, Keep in Today for Today tabs, Recent, Folders nested, Remind Me), read from that Profile's own preferences (folders, Recent). A Space and a folder are always matched together with their Profile (`MoveHere`, `MoveCurrentFolder` take it), so a restored or imported Profile holding the same id is not mistaken for the tab's own.

**Which Profiles.** A Profile that is not loaded is left out: its Spaces and folders cannot be read without loading it (the footer shows an icon for it and loads it on a click; a menu cannot wait for that). A loaded Profile with no normal window open is shown but cannot be chosen (`(no window open)`, the panel row is dimmed): the move makes the pages in one of that Profile's windows and writes its session, and there is no honest way to make a window nobody sees (a never-shown window would stand in place of the session the Profile had). In practice Chromium unloads a Profile when its last window closes, so such a Profile is left out like an unloaded one (seen in the real browser); the dimmed row is for a loaded Profile that keeps no window. Private and guest windows never get other Profiles' Spaces (`CanMoveTabsTo`, as before) and a private or guest Profile is never a target.

**The move.** Within the Profile it is `MoveTabsTo`, unchanged. To another Profile it is `MoveTabsToOtherProfile` (`space_menu.cc`), the Library Spaces page's safe row move made to take a list of tabs: all the selected tabs are one move, in the strip's order, all or nothing. The pages are made in the other Profile's window, its session is written, and only then do the pins and tabs leave here, without an Archive record; otherwise everything made there is taken back, with the existing note. The refusals of the row move stay (a saved page, a page that asks before it closes (one that has had a click), a page already in that Profile (the same page record, not just the same address), a Profile waiting for "Restore pages?", being deleted, an import running, a Space being moved). The page loads with the other Profile's sign-ins; no cookie or site data moves. Remind Me puts the pins in the other Profile asleep (`SpaceTabSpec::snooze_until_ms`) and the window stays where it is. Otherwise, once the move has really finished, the window goes to that Space with the moved page in front (the one that was in front, else the first awake: `MovePageToShow`), through the ordinary hand-off to the other Profile's window. A move that is refused or taken back leaves the window where it is. The folder used is written to the target Profile's own recent list.

**What leaves is what was copied.** In the very task that closes the pages here, the row is collected again (`ReadRowNow`: every open copy of a pin in every window, a window opened meanwhile and a tab whose page was replaced included; a Today tab by its tab; for a folder its folders, open pins, kept pins and imported pins not made yet) and compared with what was copied (`RowChangedSinceCopy`: the address carried, pinned or not, Space, folder, name, emoji and reminder; not the title). Any difference, a tab that is gone, or a page that would now ask before it closes takes everything back with a note; the fresh list is what closes. A take-back looks for the staged pages pinned and not, and forgets their kept records. Two selected tabs of one page record, and a page the target holds unopened, are refused before anything is made. `RowMoveToProfile::Finish` is the one end of a move (success, take-back, watchdog): it lets go of the Spaces' keys and phone sync's hold and tells `done` once; a late reply does nothing, and the watchdog holds the move so it answers even if the session never calls back. A row of the Spaces page carries no reminder; Move To does. After a move the window follows only if the person is still where they started (the window shows the Space it showed and is the window in use); otherwise no window is touched. The menu leaves out a Profile whose Space or folder preferences are damaged, and shares its 10,000 command ids (`MoveSpaceIdBudget`) so that every Space's row, New Space… and Find Folder… keep theirs.

**Also (second review).** A pin edit still queued when a pin leaves (a sleeping pin woken, a rename) is dropped with `ForgetQueuedPinReports` for every page that leaves (and for the staged pages of a take-back), or it would be reported about 150 ms later and make the pin the old Profile's again. The row is looked at again with the rules of the start (a page made a Favorite, joined to a split view or a tab group stops the move), and a tab that held the row at the start and is still open but no longer counted (unpinned in another window) stops it too. Copies of one pin that differ (another saved address, one copy in a folder outside the moved one) are refused before anything is staged ("This pin is not the same in all windows yet"); every copy of every pin of a folder is looked at, in all windows. A take-back of a folder move removes only the folders the move made (one that holds a folder the person moved into it meanwhile stays, with the folders above it), and a success checks that those folders are still where they were put. A Today tab carries its own name and emoji (as a Space's move does), and a pin that goes to Today keeps them (what Unpin keeps inside a Profile). Kept and imported pins use the Space of the folder in the comparison. The menu reserves each Space's fixed rows and Remind Me times before sharing the rest of its ids among the folder lists.

**Known limits (not fixed).** A Today page that redirects while the other Profile saves cancels the move (nothing is lost; try again). A staged copy the person opened, typed into and then answered Stay on during a take-back stays in both Profiles. The window follows when only the tab, not the Space, was changed meanwhile.

Checked by `sidebar_policy_smoke` (`MOVE_TO_PASS`: the list and its order, the same id in two Profiles, the titles, the follow rule, the page shown) and `tests/spaces_board.test.mjs`. Real-browser results are in the branch's report.

## Shift+Cmd+C copies the page you see, and a double click renames a tab in its row (2026-12-25, branch `desktop/tab-rename-pin-copy`)

### Shift+Cmd+C (Copy Clean URL, Copy URL as Markdown)

**The fault (v0.1.5):** patch 0004 enabled the command only when `GetVisibleURL() == GetLastCommittedURL()`. While a page loaded, when a navigation hung or failed, and on a pin that was not loaded yet, the command was greyed, and a greyed menu item takes no key: macOS asked the hidden shortcuts next and `CRESCENT_MAC_FALLBACK_KEY` ran Inspect Element. Real result in the first baseline run on the mini: with the page still loading Shift+Cmd+C opened DevTools and copied nothing.

**What it does now.** One rule, `CopyableAddress` (`keyboard_parity.cc`, on `ShownAddress` / `HasCopyableAddress` in `link_copy.h`): the visible address (what the bar shows; `GetVisibleURL` already keeps a page a script started out of it: only a browser-started pending address is visible), else the committed one, cleaned by `CleanCopyURL` (no user name or password, no tracking parameters). A blank page, `about:blank`, a new tab page, `data:`, `javascript:` and an error page's own `chrome-error:` address have no link: the key shows "This page has no link to copy" and does nothing else. The command is enabled on every page (a greyed item cannot take the key), and the same rule serves the key, the menu, the command bar, the page bar's Copy Link button (`link_->SetEnabled`), the share sheet and Copy Split Links. In a Peek that shows, the key copies the card's page (`ShownPeekPage`), which is the page the person sees. A web app's window reserves the key too (patch 0004, `IsReservedCommandOrKey`); every other window kind already did (`IsCrescentWindowCommand`). The private-window mark on the clipboard is kept. `CRESCENT_MAC_FALLBACK_KEY`, `config::MacFallbackKeys`, `IsFallbackKey` / `HasKey` and their tests and docs are gone; Inspect Element keeps Option+Cmd+C. Why the old condition existed: a renderer-initiated pending address is not shown and must not be copied; `GetVisibleURL` already follows that rule, so the extra comparison only cost the cases above.

**Checked** natively by `link_copy_smoke` (`COPY_ADDRESS_PASS`), `command_registry_smoke`, `file_keybindings_menu_smoke` and `tests/command_registry_defaults_test.py` / `command_registry_test.cc`, and in the real browser (mini, throwaway Profile, loopback pages, real key presses in the foreground: with the driver's background key delivery a page that catches the key got it and nothing was copied, which is not how a person's keyboard reaches the window). Clipboard read back each time (a sentinel is put there first). Before = main at `74b47a0a` (v0.1.5 behaviour), after = this branch.

| State | Before | After |
| --- | --- | --- |
| loaded page | copies | copies |
| focus in the page's input; page catches the key (preventDefault, as Figma, Docs, Slack do) | copies; page does not see the key | same |
| browser-started load that never answers (new tab to a hanging page) | nothing | copies the address shown |
| a tab showing a page goes to a hanging address (typed) | opens Inspect, copies nothing | copies the address shown |
| the page starts a navigation by script (pending, not shown) | opens Inspect | copies the page shown, not the pending one |
| failed navigation (error page); redirect | copies | copies |
| `about:blank`; new tab page | copied `about:blank`, `chrome://newtab/` | toast "This page has no link to copy", clipboard untouched |
| `data:` page | nothing | the toast |
| `chrome://version` | opens Inspect | copies |
| `file:`, `view-source:`, PDF, address with user:password and `utm_` | copies, credentials removed | same |
| focus in an iframe; in the page bar's address field; in the command bar | copies (first run, page still loading: Inspect) | copies |
| docked DevTools focused | copies | copies |
| browser full screen; page (HTML) full screen | copies | copies |
| popup window; app window (`--app`); Little Crescent window | copies | copies |
| a Peek showing | copied the tab under it | copies the card's page |
| split view, left or right pane active | the active pane's page | same |
| a pin just opened, its page still loading | copies the saved address | same |
| snapshot tab | not tested | not tested |

### Rename a tab in its row

**What it does.** A double click on a row of the sidebar (a Today tab, a pin at the top level, a pin in a folder; loaded or not, in the background or not) turns the title into a text field in place, with the present name selected (`row_rename.cc`; the rules are `row_rename_policy.h`, checked by `sidebar_policy_smoke`, `ROW_RENAME_PASS`). The first click selects the tab as before, with no added delay; the second starts the rename when its release follows on the row without a drag. Return, or a click elsewhere, saves; Escape cancels; an empty field gives the page's own title back; text that is what the field began with changes nothing (a page with no name of its own keeps taking its title). Not renamed: a Favorites tile (it has no title), a page of a split view (`CanEditPageLook` in `pin_state.h` refuses `SetName` for a split on purpose, "a split view offers neither"; a split's row is one row for several pages, so a field on it would also have to say which page it names; the page under the pointer could be named safely in principle, but that is a rule change for the owner to make, not a side effect of this one), a row of the collapsed sidebar, tabs on top, a click with Shift, Cmd, Ctrl or Option held. The field has the row's font and text colour, starts where the title's text starts (an emoji or the "/ " mark stays written before it), takes the keys (Cmd+A, Cmd+C, Cmd+V, arrows, Space, emoji; Tab moves no focus and no key reaches the list: the field sits in a parent that takes every key it leaves) and is named "Tab name" for accessibility. It saves through `SetPinName` and the same notifications as the dialog, so a name syncs as the dialog's does. Rename Tab… in the tab menu uses the same field when the tab's row is on screen, else the dialog.

**Rows.** `TabView` (a Today tab, a pin at the top level; patch 0006) and `FolderPinButton` (a pin in a folder; `folder_views.cc`) both implement `crescent::RenameRow` (`row_rename.h`). The field belongs to the tab, not to the row: the session holds the tab by weak pointer, and a row that is made again (the sidebar refreshes often) takes the field back with its text and selection (`RowGone` / `RowAdded`); a tab whose row is lost for 800 ms saves what was typed; a tab that closes ends it; a title change or a navigation while typing leaves the field alone (the row keeps only the start of its title meanwhile). A click on another place or the window going to the background: a click saves, the background does not end it.

**Checked in the real browser** (mini, throwaway Profile, loopback pages; pixel double clicks, real Cmd/Return/Escape/arrow/Tab key events, Cmd+V pastes; letters and the emoji went in through the driver's text insertion, which cannot send a letter as a key event):

| Check | Result |
| --- | --- |
| Today tab in the background: double click selects it and shows the field with its title selected; typing + Return renames; the page renamed is the active one | pass |
| Escape cancels; an empty field gives the page title back; a click on another row saves; the field is gone after each | pass |
| unloaded Today tab (bench): field; rename | pass |
| pin at the top level: field; rename | pass |
| pin in a folder, unloaded (the first click opens it): field; rename | pass |
| Favorites tile: no field | pass |
| triple click: ends with the field | pass |
| split view's row: no field | pass |
| keys: Cmd+V replaces the selection; Left moves the caret; Tab does not leave the field; Space and an emoji are typed; Cmd+A, Cmd+C copy the field's text; Up and Down leave the field; Return saves; a name is cut at 256 | pass |
| title changes every 700 ms while typing; the page navigates while typing: field and text stay; Return saves the typed name | pass |
| background tabs are added while typing in a folder pin (the sidebar refreshes): field and text stay, saves on the same pin | pass |
| the tab closes while typing: no field, no name on another tab | pass |
| tab menu > Rename Tab… on a visible row: in place | pass |
| names of a Today tab, a top-level pin and a folder pin are there after a restart | pass |
| light (Lumen) and dark (Eclipse) pictures of the field in a Today tab, a top-level pin and a folder pin | `shots-2026-12-25-tabs/field_*` |

**Not tested** (and why): a click with a modifier held (the driver does not deliver `modifier` to the browser; the rule is in `PressStartsRename`, smoke-tested), letters typed as key events (same driver limit), a snoozed pin's row and the dialog fallback for a hidden or collapsed row (read from the code, not run), tabs on top, Windows and Linux, a snapshot tab (`chrome://snapshot` copies its viewer address, as before: Copy Live Page Link is the command for the live one). **Known limit:** a new foreground tab (or anything that moves the keyboard focus) while typing ends the edit as a click elsewhere does: the text is saved, the field closes.

### Visible field and the review's fixes (same branch, 2026-12-25)

**The field shows on every row colour.** The text and the selection come from the row's own text colour (`label->GetEnabledColor()`): the selection is that colour at 30 % behind the text, the caret takes the row's foreground, and a faint rounded fill (the same colour at 14 %, 4.5 px radius, 4 px beyond the text left and right) reaches round the field; the text stays exactly where the title was. Pictures (`shots-2026-12-25-tabs/v2_{light,dark,prism}_{today,pin,folderpin}_{selected,caret_a,caret_b}.png`, cropped to the sidebar; light is Lumen, dark Eclipse, prism the default) show an active and an inactive row in all three. Not pictured: a Space with a strong own colour of its own and a private window (they use the same colours the row uses).

**Saved before anything acts.** A typed name is saved at once (`CommitRowRename`, then `FlushPinSync` so the pin sync's delayed pass cannot lose it) before: any browser command (`ExecuteCommandWithDisposition`, except Cut, Copy and Paste, which run in the field), a window that is closed by the close button (`OnWindowCloseRequested`) or by a command (`BrowserView::Close`), and a quit (`CloseAllBrowsers`). Escape pressed before still cancels. The field's controller is cleared with its session; a row that goes hands the field to another row of the tab at once; a TabView press dragged away (or whose capture is lost) no longer renames on release. Known limit: a row that is made again after the old one went has a gap of up to 40 ms with no field (Escape pressed in it does nothing).

**One copy rule everywhere.** A Peek counts only over the active tab; the command bar starts with the address the page bar shows (an unloaded pin keeps its saved one; tab search unchanged); the page bar panel's Copy Link and Share and the menu's Copy Links for several tabs use `CopyableAddress` / `CopyableTabAddress` (saved address for a pin that is not loaded, no blank pages, no tracking parameters). Copy Links for several tabs could not be clicked in the real browser (selecting several rows needs a modifier the driver does not deliver): node guards only.

**Real browser, this build** (every row a pass): name typed then Cmd+W and Reopen Closed Tab (name there); then Shift+Cmd+E (name saved on the split's row); name typed then the window closed by command, opened again (name there); name typed then Quit from the menu, started again (name there); Escape in a Today tab, a top-level pin and a folder pin (nothing saved, no field); a press dragged away (no field); Cmd+L while a page loads (the bar shows the address being loaded, the key copies the same); a Peek over the left pane with the right pane active (copies the right pane's page). All earlier tables (key, rows, keys, live events, persistence) pass again on this build; the Rename Tab… menu case was flaky in the harness once and passed on a rerun.
