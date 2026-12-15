# Closing the last page of a window

## Round 8 on December 3

Implementation `fc76dcf`. The Round 7 package retained the blank behind a command-bar destination that ran `history.replaceState({route: 'home', revision: 1}, '', location.href)` during startup. Round 8 keeps the observer attached through that replacement. Once the destination has loaded, its sole entry retains the router's state.

The observer evaluates the decision after leaving a marked blank and only for committed primary-main-frame navigations. Its cancellation signal is `IsSameDocument() && !DidReplaceEntry() && !IsHistory()`. The last condition excludes traversal of existing entries. A startup push or fragment navigation that adds an entry still cancels the prune to protect renderer Back.

In the pinned source, Blink's `History::replaceState` uses `kReplaceCurrentItem`, including for the current URL. Ordinary `History::pushState` uses `kStandard`. `DocumentLoader::UpdateForSameDocumentNavigation` records whether the effective load type replaces the current item. `RenderFrameImpl` sends this bit with the same-document commit. `NavigationControllerImpl::RendererDidNavigate` records the resulting replacement decision in `LoadCommittedDetails`, and `Navigator::DidNavigate` passes it to `NavigationRequest::DidCommitNavigation`. The public handle then exposes `DidReplaceEntry()`. Chromium's `NavigationControllerTest.SameDocument` also checks that a new fragment entry reports false.

The pre-prune close and unmarked-session limits documented in Round 7 still apply. Physical shortcuts, native close buttons during downloads, the warning sheet and Archive visuals were **NOT DRIVEN** in Round 8. The command-bar fixture uses the native Views field with the browser command assigned to Cmd+T.

### Round 8 verification

The packaged development app passed strict signature verification. Its build manifest SHA-256 was `852f3cd9f59c17248882c0740972ca2d9ac8054195c0dd5cbe42f64937a74ba1`.

| Live case | Result |
| --- | --- |
| Command bar replaces the blank | PASS |
| Command-bar navigation consumes the blank after switching tabs | PASS |
| Held navigation with pin | PASS |
| Held navigation with split | PASS |
| Held navigation with error after switching tabs | PASS |
| Held navigation with cancel | PASS |
| Held navigation with download | PASS |
| Reopen restores the page in its window | PASS |
| Second close and Recently Closed | PASS |
| Home keeps the page behind it in Recently Closed (Start Page) | PASS |
| Home keeps the page behind it in Recently Closed (Chromium page) | PASS |
| Home keeps the page behind it in Recently Closed (Blank page) | PASS |
| Sidebar Favorite selects its own page beside the generated blank | PASS |
| Overlapping navigations preserve both commits and Back (browser) | PASS |
| Overlapping navigations preserve both commits and Back (extension) | PASS |
| Overlapping navigations preserve both commits and Back (command bar then extension) | PASS |
| Overlapping navigations preserve both commits and Back (held second response) | PASS |
| Extension navigation consumes only the generated blank | PASS |
| Beforeunload Leave | PASS |
| Beforeunload Cancel | PASS |
| Two windows, explicit close window | PASS |
| Closing a Today tab selects its surviving sibling | PASS |
| An ordinary new tab still follows Settings and removes the last-page blank | PASS |
| Pin remains when Today closes | PASS |
| Other Space keeps its configured new tab page | PASS |
| Script closes its own tab beside a page and alone | PASS |
| Private window closes | PASS |
| Popup closes | PASS |
| Discarded background blank prunes after reactivation | PASS |
| Discard rechecks a copied mixed history before reload | PASS |
| Command bar router replaceState keeps its state and has no Back entry | PASS |
| Startup pushState keeps browser and page Back in sync | PASS |
| Startup hash change keeps browser and page Back in sync | PASS |
| Duplicate of a generated blank prunes its own entry | PASS |
| Restart restores just the blank window | PASS |

The command bar loaded the router page into the original blank tab. After the page replaced the current URL with itself, both browser and renderer histories had one entry at index zero. The browser Back command was disabled, and the page still had its route and revision in `history.state`.

The startup pushState and fragment cases each retained [blank, A, A#details]. The fragment case followed a same-page anchor during startup. Clicking the page's own Back button returned to A at index one, with three entries in both browser and renderer. All three router cases also passed in a separate repeat.

| Regression suite | Result |
| --- | --- |
| Packaged last-tab, Clear Today, split-close | 35/35, 11/11, 60/60 |
| Last-tab policy | 33/33 standalone and in Chromium. All 25 mutations failed their expected assertions. Restoring the old replacement rule failed the replaceState case. Ignoring newly added routes failed both the pushState and fragment cases. |
| Archive | 17 record pass markers and 111,901 sequence cases |
| Workspace and closing groups | 32 registry pass markers and 1,564 group checks |
| Command bar, sidebar and page-bar policies | 4, 46 and 13 pass markers |
| Themes | 5 groups including 5,412 token checks |
| Chromium sync core | 23 suites, 1,060,998 counted checks plus the header test. Bonjour ran on loopback. The standard sync group and browser rebuilt from restored sources. |
| Repository | npm 171/171. Provenance covered 375 files. Both index checks passed. Patch export found no drift. The nine patches applied forward from the pinned Chromium commit with all 331 resulting paths matching the staged checkout. The stack also reverse-applied cleanly, and patch 0009 matched main. |

## Round 7 on December 3

Implementation `100241a`. A desktop discard copies the controller to a replacement WebContents. `TabModel::DiscardContents` now attaches the observer after installing that replacement. Every attachment scans the committed entries. If the selected entry follows the marked blank, it posts a prune immediately. A discarded controller can finish this work while its renderer is absent.

For a live destination, the observer waits for the primary document's load handlers to finish. It checks the load state again in the posted task. A committed primary-frame same-document navigation after leaving the blank cancels cleanup and invalidates the task. In particular, an early `pushState` can retain `[blank, A, A#details]`. This preserves the page's Back operation. The existing lone-entry filters still govern Recently Closed and Archive, so a mixed history can be recorded in full. A destination that is still loading can temporarily expose the blank in Back history. Closing the tab before pruning can also preserve that history. The load barrier covers startup scripts. Arbitrary later script activity has no general synchronization guarantee.

**Persisted histories.** If a lazily restored background tab already contains `[marked blank, A]` with A selected, a close before the posted prune runs, or while it waits for a live document to load, can copy both entries into Recently Closed. Older sessions without a creation mark still retain the blank after direct navigation. Command-bar Enter keeps its explicit replacement for an unmarked lone filler.

**Packaged controls.** The Round 6 package retained the blank behind A after an extension discarded and reactivated its background tab. The held startup script produced two browser entries and a renderer history length of one. The Round 7 fixture waits for the startup script to commit its fragment, compares both histories, clicks the page's own Back button and verifies the new URL and selected index. The four overlap paths use Chromium's existing browser-process ready-to-commit histogram in the isolated process, the observed start of B and the observed commits of A and B. They wait for the pruned controller and renderer history before testing Back.

Physical shortcuts, native close buttons during downloads, the warning sheet and Archive visuals were **NOT DRIVEN** in Round 7. The coordinator's real-key check used the Round 6 package. The approved default muted palette and its contrast limits are recorded below.

### Round 7 verification

The packaged development app passed strict signature verification. Its build manifest SHA-256 was `68acb1e4c3c0dc87800efae88734a7093c207f5c14cb2616c19d39545f1ea12a`.

| Live case | Result |
| --- | --- |
| Command bar replaces the blank | PASS |
| Command-bar navigation consumes the blank after switching tabs | PASS |
| Held navigation with pin | PASS |
| Held navigation with split | PASS |
| Held navigation with error after switching tabs | PASS |
| Held navigation with cancel | PASS |
| Held navigation with download | PASS |
| Reopen restores the page in its window | PASS |
| Second close and Recently Closed | PASS |
| Home keeps the page behind it in Recently Closed (Start Page) | PASS |
| Home keeps the page behind it in Recently Closed (Chromium page) | PASS |
| Home keeps the page behind it in Recently Closed (Blank page) | PASS |
| Sidebar Favorite selects its own page beside the generated blank | PASS |
| Overlapping navigations preserve both commits and Back (browser) | PASS |
| Overlapping navigations preserve both commits and Back (extension) | PASS |
| Overlapping navigations preserve both commits and Back (command bar then extension) | PASS |
| Overlapping navigations preserve both commits and Back (held second response) | PASS |
| Extension navigation consumes only the generated blank | PASS |
| Beforeunload Leave | PASS |
| Beforeunload Cancel | PASS |
| Two windows, explicit close window | PASS |
| Closing a Today tab selects its surviving sibling | PASS |
| An ordinary new tab still follows Settings and removes the last-page blank | PASS |
| Pin remains when Today closes | PASS |
| Other Space keeps its configured new tab page | PASS |
| Script closes its own tab beside a page and alone | PASS |
| Private window closes | PASS |
| Popup closes | PASS |
| Discarded background blank prunes after reactivation | PASS |
| Discard rechecks a copied mixed history before reload | PASS |
| Startup pushState keeps browser and page Back in sync | PASS |
| Duplicate of a generated blank prunes its own entry | PASS |
| Restart restores just the blank window | PASS |

The discard fixture verified that the old and replacement targets had different IDs, then reactivated the tab, navigated to A and checked a one-entry history in both browser and renderer with Back disabled. A second discard case held an image so the controller still contained [blank, A]. The copied controller disabled Back while still discarded. Closing it before reload and restoring its Recently Closed record recovered just A.

The startup case retained [blank, A, A#details]. Clicking the page's Back button selected A at index one, and the browser and renderer each reported three entries. A separate startup replaceState probe kept [blank, A#details] and the page Back button returned to the blank with both history lengths at two. Two restart controls confirmed the legacy unmarked blank stayed in history after an extension navigation and was replaced by command-bar Enter. All four overlap cases passed again in a separate run with the commit condition replacing the timer.

| Regression suite | Result |
| --- | --- |
| Last-tab, Clear Today, split-close | 33/33, 11/11, 60/60. The first last-tab sweep passed 32/32 before the mixed discard case was added. |
| Native last-tab policy | 28/28 in Chromium and standalone. All 21 existing policy mutations failed their expected assertions. |
| Archive | 17 record pass markers and 111,901 sequence cases |
| Workspace and closing groups | 32 registry pass markers and 1,564 group checks |
| Command bar, sidebar and page-bar policies | 4, 46 and 13 pass markers |
| Themes | 5 groups, including 5,412 token checks |
| Chromium sync core | 23 suites, 1,060,998 counted checks plus the header test. Bonjour ran on loopback, and the standard sync group and browser rebuilt from restored sources. |
| Repository | npm 171/171. Provenance covered 375 files. Both index checks passed. Patch export found no drift and the nine-patch stack reverse-applied cleanly. Patch 0009 matched main. |

## Round 6 on December 3

The Round 5 package retained the generated blank in Back history when the fixture pinned the tab or put it in a split before releasing its first response. Round 6 moves cleanup into the desktop browser. Creating, restoring or cloning a marked entry attaches a tab observer. A cross-document commit in the primary main frame, including a network error, schedules a task to delete the old entry by its creation mark and unique ID. The current entry always survives. A cancelled load or download leaves the blank in place. Command-bar Enter retains explicit replacement for an unmarked lone filler.

The navigation request no longer carries a Crescent claim or a replacement veto. Pin, split, window and foreground state do not participate in pruning. The nine-patch stack has the same engine/media/network patch as main. The original lone-entry Recently Closed filters, group exceptions, crash conversion and selected-tab adjustments still apply.

The intermediate observer passed the browser's two-entry history check, but a broadcast from pruning during B's commit left B's renderer with length one. Chromium broadcasts the new history index and length to the speculative renderer as well as the active renderer. The final observer waits for any primary-frame commit already sent to the renderer to finish before pruning. It observes commit acknowledgements without changing any navigation parameters. Chromium's two-entry deletion path preserves a newly pending destination. Partial deletion can discard a pending destination, and an indexed history traversal precludes pruning. The observer retries when those operations settle. A deletion also sends `NavigationEntriesDeleted` through `SessionTabHelper` to `SessionServiceBase`, which rebuilds the saved window history. Recently Closed reads the live controller when a tab closes.

**Limits.** A legacy blank restored without the creation mark can remain in Back history after direct navigation. Explicit command-bar replacement still works on a lone legacy filler. The approved default muted palette has minimum label and enabled-icon contrast ratios of 4.28:1 and 2.90:1 across the 11 reviewed configurations. Increase Contrast cleared both thresholds in Round 5. Physical shortcuts, native close buttons during downloads, the warning sheet and Archive visuals were **NOT DRIVEN** in Round 6. The earlier physical-key and screenshot evidence is dated below.

### Round 6 packaged results

Implementation `d8ea22e` on the packaged Chromium 160 development build. Strict signature verification passed. The package manifest SHA-256 was `9ef3e4f87d5bca3f7fd7c729f6944cdcc1ba18ce7ca4e3bb9349c868fec2099a`. The fixture used disposable Profiles, private pasteboards and loopback destinations.

| Packaged last-tab case | Result |
| --- | --- |
| Command bar replaces the blank | PASS |
| Command-bar navigation consumes the blank after switching tabs | PASS |
| Held navigation with pin | PASS |
| Held navigation with split | PASS |
| Held navigation with error after switching tabs | PASS |
| Held navigation with cancel | PASS |
| Held navigation with download | PASS |
| Reopen restores the page in its window | PASS |
| Second close and Recently Closed | PASS |
| Home keeps the page behind it in Recently Closed (Start Page) | PASS |
| Home keeps the page behind it in Recently Closed (Chromium page) | PASS |
| Home keeps the page behind it in Recently Closed (Blank page) | PASS |
| Sidebar Favorite selects its own page beside the generated blank | PASS |
| Overlapping navigations preserve both commits and Back (browser) | PASS |
| Overlapping navigations preserve both commits and Back (extension) | PASS |
| Overlapping navigations preserve both commits and Back (command bar then extension) | PASS |
| Overlapping navigations preserve both commits and Back (held second response) | PASS |
| Extension navigation consumes only the generated blank | PASS |
| Beforeunload Leave | PASS |
| Beforeunload Cancel | PASS |
| Two windows, explicit close window | PASS |
| Closing a Today tab selects its surviving sibling | PASS |
| An ordinary new tab still follows Settings and removes the last-page blank | PASS |
| Pin remains when Today closes | PASS |
| Other Space keeps its configured new tab page | PASS |
| Script closes its own tab beside a page and alone | PASS |
| Private window closes | PASS |
| Popup closes | PASS |
| Duplicate of a generated blank prunes its own entry | PASS |
| Restart restores just the blank window | PASS |

The pin action dispatched the same browser command as Cmd+D. The split used the extension split API and verified membership before and after the page committed. The error case redirected a held response to a closed loopback port while the sibling was active and verified the error document's unreachable URL. A 204 and an actual downloaded attachment each left only the blank, and closing it left only the original real page in Recently Closed.

All four overlap cases observed A and B commit in order, verified browser and renderer history length two, went Back to A, went Forward to B, closed B and restored exactly [A, B] with B selected. Two further runs passed all eight overlap cases. With B's network response held, the browser already exposed exactly [A] and disabled Back. Page script evaluation is suspended during that cross-site navigation, so the fixture checks renderer history after B commits. The restart case first reopened the marked blank, then navigated it through the extension. A second restart recovered the single destination entry with Back disabled.

The final fixture waits for a committed command-bar destination in the original target, activates the target before opening the field and waits for the extension API before invoking an action. The destination target can advertise a provisional URL before it finishes loading. The final run passed all 30 cases.

| Regression suite | Result |
| --- | --- |
| Last-tab, Clear Today, split-close | 30/30, 11/11, 60/60 |
| Last-tab policy | 28/28 in both standalone C++ and the Chromium build. All 21 mutations detected, including each of the seven observer decision mutations. |
| Archive record and sequence | 17 pass markers and 111,901 sequence cases |
| Workspace registry and closing groups | 32 pass markers and 1,564 checks |
| Command bar, sidebar policy and page-bar policy | 4, 46 and 13 pass markers |
| Themes | 5 groups including 5,412 token checks |
| Chromium sync core | 23 suites, 1,060,998 counted checks plus the header test. DNS-SD used loopback. The standard sync group and browser rebuilt after restoring production sources. |
| Repository | npm 171/171 on both runs. Provenance covered 375 files. Both index checks passed, patch export found no drift and the nine-patch stack reverse-applied cleanly. |

### Diagnostic runs

| Package or fixture under test | Result |
| --- | --- |
| Round 5 controls | 2/4 held-load cases passed. Pin and split reproduced the retained blank. Extension overlap passed 1/1. |
| First observer package | Last-tab 25/27, Clear Today 11/11, split-close 59/60. The failed split-close case timed out waiting for crash session restoration. |
| Intermediate observer with early two-entry prune | 1/4 overlap probes passed. Three found the stale renderer history length. Clear Today passed 11/11 and split-close passed 60/60. |
| Final observer during fixture development | Initial overlap probe 3/4, then the held-B and clone checks each passed 1/1 independently. Successive complete fixture runs passed 27/29, 29/30 and 29/30 before the final 30/30. The fixture changes covered field focus, suspended page evaluation, extension API readiness and provisional target URLs. |

One preliminary native sweep stopped when the staged source guard detected an edit. Its background archive run then lost the runner's temporary directory. The complete nine-suite rerun and the final run against the rebuilt components passed.

## Round 5 on December 3

Implementation `f177dd4`. The previous package reproduced the background-commit regression. Enter in the command bar started a held loopback request from the generated blank. A sibling took the foreground before the response was released. When the original tab finished loading, its Back history contained the blank and the destination.

### Claim lifetime and restoration

An active tab can claim its sole marked entry when the navigation starts. The request stores that entry’s unique ID. At commit, Crescent rechecks the ID, count, mark and desktop eligibility in the request’s own tab. A change of foreground tab leaves the claim valid. A changed entry, pin, split or ineligible window prevents Crescent from requesting replacement. Both phases require a normal, non-private, non-Guest, non-app window. Command-bar Enter on a marked blank delegates to this shared decision.

On the new package, the fixture confirmed the sibling was still active in the same window after the held page committed. Returning to the original tab showed only the destination at index zero. The extension’s browser Back command reported no available entry. Three further held-response runs passed (3/3). Restoring the obsolete commit-time active check failed the unit test for that sequence.

Both committed overlap cases now also go Forward to B, close the tab, find its matching Recently Closed record and restore it. Each recovered exactly A and B, with B selected at index one.

**Legacy sessions.** A restored blank from a session that never saved a creation mark cannot receive a content-layer claim. Direct navigation can therefore keep `[blank, A]` in history. Command-bar Enter on an unmarked lone filler retains its pre-existing explicit replacement. Existing multi-entry histories remain recoverable. Two packaged restart probes reproduced the distinction with an explicitly opened, unmarked blank saved in a disposable session. The extension update retained a Back visit to the blank, and command-bar Enter left one destination entry.

### Increase Contrast

The native bar keeps the top colour of the generated blank’s Space. Under Increase Contrast it uses the adjusted label and enabled-icon colours and checks them against that backdrop. When an adjusted colour would fall below 4.5:1 for the label or 3:1 for an enabled icon, it chooses the more legible black or white. The disabled-button alpha treatment and the ordinary muted palette are unchanged.

The policy smoke resolved all five shipped themes for both system appearances and a custom light Afterglow Space. The lowest adjusted ratio across those 11 configurations was **8.3764:1** for both foregrounds. Removing the accessibility branch failed the test at **4.282274:1** on an Afterglow label.

The packaged probe used Chromium’s process-local high-contrast switch and checked the page’s `prefers-contrast: more` media query. It sampled the strongest foreground pixel in the address and enabled Reload controls against the native bar backdrop, using window-local screenshots converted to sRGB. The switch also forces WebUI colours. The ordinary-display captures used the standard rendering path. The system-wide accessibility setting was **NOT DRIVEN**.

| Packaged theme | Address | Enabled Reload | Layouts |
| --- | --- | --- | --- |
| Prism | 17.574:1 | 17.574:1 | Sidebar and tabs on top |
| Lumen | 13.118:1 | 13.118:1 | Sidebar and tabs on top |
| Custom Afterglow Space | 12.332:1 | 12.332:1 | Sidebar and tabs on top |

The previous package’s Lumen sidebar measured **3.493:1** and **2.439:1** with the same probe. The address opened the command bar and accepted a loopback URL in all six high-contrast captures. Six additional default-display captures matched the approved Round 4 bar, edge and page RGB samples in both layouts. All six address clicks also passed.

### Packaged last-tab cases

| Case | Result |
| --- | --- |
| Command bar replaces the blank | PASS |
| Command-bar navigation consumes the blank after switching tabs | PASS |
| Reopen restores the page in its window | PASS |
| Second close and Recently Closed | PASS |
| Home keeps the page behind it in Recently Closed (Start Page) | PASS |
| Home keeps the page behind it in Recently Closed (Chromium page) | PASS |
| Home keeps the page behind it in Recently Closed (Blank page) | PASS |
| Sidebar Favorite selects its own page beside the generated blank | PASS |
| Overlapping navigations preserve both commits and Back (browser) | PASS |
| Overlapping navigations preserve both commits and Back (extension) | PASS |
| Extension navigation consumes only the generated blank | PASS |
| Beforeunload Leave | PASS |
| Beforeunload Cancel | PASS |
| Two windows, explicit close window | PASS |
| Closing a Today tab selects its surviving sibling | PASS |
| An ordinary new tab still follows Settings and removes the last-page blank | PASS |
| Pin remains when Today closes | PASS |
| Other Space keeps its configured new tab page | PASS |
| Script closes its own tab beside a page and alone | PASS |
| Private window closes | PASS |
| Popup closes | PASS |
| Restart restores just the blank window | PASS |

The initial packaged run passed 21/22. The Favorite view was present with zero height during layout after moving the pin into the destination window. The final fixture waits for the 44-point tile with positive width, then clicks it and checks its selection, history and the removal of the generated blank. The full rerun passed 22/22.

The default ad hoc development package used verified build manifest `26c45c38ff8f7e9383ceb655738de78a050bad91c93da28e3aee4c710f654e90`. Live cases used disposable Profiles, mock keychains, private pasteboards and loopback traffic. Physical shortcuts on this revision, native close buttons during downloads, the warning sheet and Archive panel visuals were **NOT DRIVEN**. The coordinator’s earlier screenshots and physical-key results are recorded below.

### Regression sweep

| Check | Round 5 result |
| --- | --- |
| Packaged last-tab, Clear Today, split-close | 22/22, 11/11, 60/60 |
| Last-tab native policy | 26/26 standalone and in Chromium. All 21 policy mutations failed their expected checks. |
| Page bar and themes | 13 page-bar pass markers including contrast. Removing the accessible palette failed the new smoke. The theme suite passed 5 groups including 5,412 token checks. |
| Archive records and sequences | 17 pass markers, 111,901 sequence cases, zero failures |
| Workspace registry and closing groups | 32 pass markers, 1,564 checks |
| Command bar and sidebar policy | 4 and 46 pass markers |
| Sync core | 23 suites, 1,060,998 counted checks plus the header test. Bonjour used loopback; the standard sync group and browser were rebuilt from restored production sources. |
| Repository and package | npm 171/171 on both runs, 374 provenance entries, staged and tracked index checks, all nine patches verified in both directions, strict package signature verification passed |

## Round 4 on December 3

Implementation `64cf8cf`. The comparison package was the Round 3 build used for the coordinator’s real-key screenshots below. Both overlap cases on that build committed A and B in order, then reported a single history entry, B.

### Overlapping navigations and closed tabs

At navigation start, a primary main-frame request may claim the unique history entry ID of the sole eligible marked blank. Immediately before sending commit parameters to the renderer, after Chromium’s queue and commit deferrals, the request checks the current entry ID, mark, entry count and desktop eligibility again. Only a matching claim sets Crescent’s replacement flag. Chromium and caller-requested replacements keep their own semantics. Command-bar Enter on a marked filler uses the same claim. Enter on an unmarked lone filler retains its older command-bar behaviour.

The loopback fixture holds the first destination’s renderer in a synchronous request, delivers its navigation response, and starts the second navigation before releasing the renderer. It checks the observed start and both main-frame commits, the second document title, both history URLs and the index before and after Back. When the browser initiated B, the extension’s Back command returned to A. With two extension updates, document `history.back()` returned to A. Chromium classifies extension updates as renderer-initiated, so its ordinary toolbar Back intervention can skip an unactivated A. Both overlap cases also passed in five consecutive repeat runs (10/10). In two follow-up runs, closing B and restoring its Recently Closed record recovered both entries with B selected. A separate page-authored `location.replace()` probe verified the requested replacement. Concurrent page-script replacement and toolbar Back during a two-extension sequence with a mid-navigation user gesture were **NOT DRIVEN**. The debugger could not start the former script or deliver the latter interaction while the corresponding navigation was pending.

An individual close of a lone blank in an ephemeral group now retains the tab and the group ID. The current archive smoke failed at that exact close when run against the previous package’s sessions component. Selecting a Favorite also removed the generated blank target. The fixture checked the active Favorite, its history, the old target ID and all open blank URLs.

### Measured page-bar colours

Both layouts use the native page bar. It takes the top colour of the active filler’s own Space gradient, omits its bottom line, and mixes the label and icons toward that backdrop. The styling requires an active, marked tab that still passes `IsSpaceFiller`. The WebUI paints its existing gradient.

The probe captured only the scratch browser’s window by its AppKit window number. At 30% of the measured native bar width it sampled five points above the bottom, one point above the bottom, and five points into the page. Values below are screenshot RGB converted to sRGB. The previous sidebar Prism package measured **(32, 38, 53)** in the bar and **(11, 15, 26)** in the page.

| Layout and theme | Bar | Bottom edge | Page |
| --- | --- | --- | --- |
| Sidebar, Prism | 11, 15, 26 | 11, 15, 26 | 11, 15, 26 |
| Tabs on top, Prism | 11, 15, 26 | 11, 15, 26 | 11, 15, 26 |
| Sidebar, Lumen | 240, 240, 241 | 240, 240, 241 | 240, 240, 241 |
| Tabs on top, Lumen | 240, 240, 241 | 240, 240, 241 | 240, 240, 241 |
| Sidebar, custom Afterglow Space in a Prism Profile | 220, 239, 202 | 220, 239, 202 | 220, 239, 202 |
| Tabs on top, same custom Space | 220, 239, 202 | 220, 239, 202 | 221, 239, 203 |

In all six windows, clicking the address text through the window’s AppKit event path opened the command bar. Entering a loopback URL there loaded the page in place. As controls, the old and new packages each showed the same **(32, 38, 53)** bar on a web page, the normal Start Page and Chromium’s NTP in both layouts. The photographed bar, edge and page samples matched the old package for all six controls.

### Packaged last-tab cases

| Case | Result |
| --- | --- |
| Command bar replaces the blank | PASS |
| Reopen restores the page in its window | PASS |
| Second close and Recently Closed | PASS |
| Home keeps the page behind it in Recently Closed (Start Page) | PASS |
| Home keeps the page behind it in Recently Closed (Chromium page) | PASS |
| Home keeps the page behind it in Recently Closed (Blank page) | PASS |
| Sidebar Favorite selects its own page beside the generated blank | PASS |
| Overlapping navigations preserve both commits and Back (browser) | PASS |
| Overlapping navigations preserve both commits and Back (extension) | PASS |
| Extension navigation consumes only the generated blank | PASS |
| Beforeunload Leave | PASS |
| Beforeunload Cancel | PASS |
| Two windows, explicit close window | PASS |
| Closing a Today tab selects its surviving sibling | PASS |
| An ordinary new tab still follows Settings and removes the last-page blank | PASS |
| Pin remains when Today closes | PASS |
| Other Space keeps its configured new tab page | PASS |
| Script closes its own tab beside a page and alone | PASS |
| Private window closes | PASS |
| Popup closes | PASS |
| Restart restores just the blank window | PASS |

### Regression sweep

| Check | Result |
| --- | --- |
| Last-tab, Clear Today, split-close | 21/21, 11/11, 60/60 |
| Last-tab policy | 20/20 standalone and 20/20 in Chromium |
| Mutations | 16/16 policy mutations caught, including stale entry ID, eligibility and all three page-bar gates. The previous package also failed both overlap cases, the ephemeral-group assertion and the Prism pixel comparison. |
| Archive record and sequences | 17 pass markers and 111,901 sequence cases, zero failures |
| Workspace registry and closing groups | 32 pass markers and 1,564 checks |
| Command bar, sidebar and page-bar policy | 4, 46 and 12 pass markers |
| Sync core | 23/23 suites, 1,060,998 counted checks plus the header test |
| npm and repository checks | 171/171 on both runs, 374 provenance entries, staged and tracked index checks, nine-patch reverse/application and clean export |

The package used the packager’s default ad hoc development identity. Its guarded build manifest digest is `cc499d86520b2c9313e45451e653cfc48cd81367f5b30552e65a022460beda17`. Live tests used disposable Profiles, mock keychains, a private pasteboard, and loopback traffic. The sync test run confined Bonjour to loopback and the subsequent standard sync and browser builds used the restored production sources.

Physical shortcuts on this revision, native close buttons during downloads, the download warning sheet and Archive panel visuals were **NOT DRIVEN** in Round 4. The coordinator’s four committed images record the previous package. The Round 4 screenshots were taken for colour measurements only.

## Round 3 on December 3

The previous package at `98a9cee` reproduced both review findings. After native History → Home and Close Tab, Recently Closed contained no tab record. An extension updating the generated blank retained both the blank and the web destination in the same tab’s history.

### History and navigation

Crescent marks the navigation entry it creates for the last page. Chromium copies the mark when cloning the entry and the desktop session driver saves and restores it. When navigation starts, the shared history decision checks the mark, the explicit blank URL and the single committed entry. The desktop predicate checks that the tab is active, unpinned and unsplit in a normal, non-private, non-Guest, non-app window. A new primary main-frame navigation replaces the entry as it commits. Chromium handles reloads, traversal and session restoration through their existing paths. This covers the browser navigator and direct controller calls such as `chrome.tabs.update()` before either path appends a visit. No asynchronous deletion is required.

Recently Closed and the previous-session crash converter omit the single explicit blank from an unpinned, ungrouped, unsplit tab. Multi-entry history is retained with its selected index. Pre-round-3 sessions have no creation mark. The shared navigation hook treats their unmarked entries as ordinary entries because their origin cannot be recovered from the address. A direct navigation of a restored, unmarked blank can therefore retain both the blank and the destination in Back history. The command bar’s pre-existing lone-filler rule still replaces an unmarked filler when Enter navigates it. Existing multi-entry histories retain every visit, including a blank selected with a forward visit. The live and recovered mixed-window indexes still refer to the compacted list of recoverable tabs.

### Packaged checks

The final package passed all 90 live cases. Last-tab passed 19/19, Clear Today passed 11/11 and split-close passed 60/60.

| Last-tab case | Result |
| --- | --- |
| Command bar replaces the blank | PASS |
| Reopen restores the page in its window | PASS |
| Second close and Recently Closed | PASS |
| Home keeps the page behind it in Recently Closed (Start Page) | PASS |
| Home keeps the page behind it in Recently Closed (Chromium page) | PASS |
| Home keeps the page behind it in Recently Closed (Blank page) | PASS |
| Sidebar Favorite selects its own page beside the generated blank | PASS |
| Extension navigation consumes only the generated blank | PASS |
| Beforeunload Leave | PASS |
| Beforeunload Cancel | PASS |
| Two windows, explicit close window | PASS |
| Closing a Today tab selects its surviving sibling | PASS |
| An ordinary new tab still follows Settings and removes the last-page blank | PASS |
| Pin remains when Today closes | PASS |
| Other Space keeps its configured new tab page | PASS |
| Script closes its own tab beside a page and alone | PASS |
| Private window closes | PASS |
| Popup closes | PASS |
| Restart restores just the blank window | PASS |

All three Home appearance settings were driven through the native macOS History menu. The fixture closed the tab, restored the matching Recently Closed record and traversed Back to the original web page. A native Bookmarks menu item and the command bar each replaced a generated blank in its own target. The extension updated a fresh generated blank and one restored after restart. Both histories contained just the destination. The fixture also verified that closing an explicitly opened blank with Back selected created a Recently Closed record. The native archive smoke read the forward visit and the selected index back from disk.

For the sidebar case the fixture created a Favorite with the Tab menu. It moved that tab beside the active generated blank and re-pinned it after the cross-window transfer. It located the pinned sidebar view, verified its 44-point Favorite tile height, sent the mouse press and release inside Views, and checked the selected target and the Favorite’s one-entry history. The popup case matched the original extension window ID before and after the native File menu command.

The development package used the packager’s default ad hoc signature, disposable Profiles, mock keychain, scratch downloads and a PID-verified private pasteboard. All web traffic in the fixtures stayed on loopback. The guarded build manifest digest is `6a6b7c09b834b7255e69bd0909fb422705f4bcffcf604129c3128f66cd2c9939`.

Physical shortcuts, close buttons during downloads, the download warning sheet, sidebar and horizontal strip paint, and Archive panel visuals remain **NOT DRIVEN**. No screenshots were captured. Dragging an external URL and opening a link from another application were not separately driven.

### Native and repository verification

| Check | Result |
| --- | --- |
| Guarded Chromium build, default ad hoc package and signature verification | Passed |
| Last-tab policy | 13/13 standalone and 13/13 in the Chromium executable |
| Policy mutations | All 11 variants failed the expected checks |
| Archive mutations | The previous broad filter failed the Home-with-Back assertion. Independently broadening only the crash converter lost the selected Home tab in its saved group. The previous packaged browser also failed the extension-update history assertion. |
| Archive records and sequence sweep | 17 pass markers and 111,901 sequence cases, zero failures |
| Workspace registry and closing groups | 32 pass markers and 1,564 checks |
| Command bar and sidebar policy | 4 and 46 pass markers |
| Chromium sync core | 23 suites, 1,060,998 counted checks, zero failures, plus the unnumbered header test |
| npm | 171/171 on both runs |
| Provenance, index and Chromium patches | 374 provenance entries. Staged and tracked-path checks passed. Export found no drift and the nine-patch stack passed the reverse and application checks. |

The first expanded package run passed 15/17. The two fixture failures came from attaching the debugger during restore and assuming a cross-window extension move kept the tab pinned. The final fixture uses the restored extension tab ID to traverse Back and verifies the Favorite tile before clicking it. With all three Home settings included, both complete 19-case runs passed.

The sync test build bound Bonjour registration and discovery to loopback. The standard sync group and browser were rebuilt after the tests with the production sources restored.

## Historical round 2 results, December 3

The sections below describe the preceding implementation. Round 3 supersedes its selected-URL filtering rule and its browser-navigator-only bookmark hook.


The reviewer's package at `5f93f03` passed 10 of 14 last-tab cases, all 11 Clear Today cases and all 60 split-close cases. The December 2 implementation pass had reported the packaged checks as NOT DRIVEN because the pinned signing keychain was locked. On December 3 the owner specified the packager's default ad hoc signature. The verified development package was assembled with `python3 tools/package-macos-dev.py --output <directory>/"Crescent Browser.app"` and passed strict signature verification. Its build manifest digest is `6336e6002dc375725443ff2af5a7cfbf1a2b6dd4f9df732d459b9736ee6fbcd6`.

The final package passed all **85 live cases** across last-tab (14/14), Clear Today (11/11) and split-close (60/60).

Each browser used a disposable Profile, mock keychain, scratch download directory, loopback fixtures, renderer accessibility, disabled code-sign clone and private pasteboard. Each launcher waited for the pasteboard acknowledgement from its own browser PID. The last-tab fixture also checked that the browser loaded its packaged component library. Two cases used the development app's native AppKit menus. All other cases ran headless. No fixture sent system-wide input.

### Diagnosis and regression evidence

- **Command bar.** The spare key opened the bar. Views' `DOM.dispatchKeyEvent` then refused synthetic text. Enabling the Views synthetic-events feature for this case let the fixture type into the native field and press Enter. It checks target identity and history length.
- **Reopen and Recently Closed.** The fixture could close its launch target as soon as DevTools advertised its URL, before the first document committed. Both original assertions passed on the pre-fix package once the fixture waited for the complete synthetic document and its title.
- **Popup.** The test extension confirmed a separate window of type `popup`. Neither a renderer-dispatched spare key nor a renderer-dispatched Command-W invoked its Cocoa menu equivalent. The fixture now selects the popup and invokes its enabled File menu item inside the test process. It requires the Close Window command with the unshifted Command-W equivalent, then verifies that only the opener remains.
- **Bookmark navigation.** The fixture creates a synthetic web bookmark, opens the actual macOS Bookmarks menu item on the blank, and checks that the same target contains only the bookmark navigation. The pre-fix package retained both the blank and the bookmark. The current-tab browser navigator now replaces the untouched explicit blank.
- **Older two-entry history.** A direct DevTools navigation can construct the earlier history shape. The fixture selects the blank with Back and closes the tab. The pre-fix package returned the blank alongside the original page in `chrome.sessions.getRecentlyClosed()`. The fixed package retained the original page alone. A separate assertion still sends two consecutive Close Tab commands and checks the zero-window application.
- **Archive and crash conversion.** The native smoke closes synthetic two-entry tabs through the production service with each entry selected in turn, using both blank virtual URLs. It reads the accepted bookmark records back from disk. It also feeds the service a previous session with a blank-only window and a mixed window, and checks the surviving selection and strip index. A separate mixed closed-window record keeps its selected index after a disk round trip. The original one-entry filter failed the forward-history assertion. The mutation receipt is in `mutations.json`.

### Last-tab results

| Packaged last-tab case | Result |
| --- | --- |
| Command bar replaces the blank | PASS |
| Reopen restores the page in its window | PASS |
| Second close and Recently Closed | PASS |
| Beforeunload Leave | PASS |
| Beforeunload Cancel | PASS |
| Two windows, explicit close window | PASS |
| Closing a Today tab selects its surviving sibling | PASS |
| An ordinary new tab still follows Settings and removes the last-page blank | PASS |
| Pin remains when Today closes | PASS |
| Other Space keeps its configured new tab page | PASS |
| Script closes its own tab beside a page and alone | PASS |
| Private window closes | PASS |
| Popup closes | PASS |
| Restart restores just the blank window | PASS |

The script-close case also removes the sole ordinary page through the extension API and checks the replacement blank in the same native window.

### Manual coverage

Physical Command-W, Command-T and Command-Shift-T, sidebar and horizontal close buttons during a download, the download warning sheet, sidebar and horizontal row paint, and Archive panel visuals were **NOT DRIVEN**. No screenshots were captured. The coordinator reserved those for a GUI run on the final package. The native popup menu check exercises AppKit's command and key assignment inside the test app.

### Close semantics

Closing the last ordinary page through a history-producing tab close keeps its normal window alive. A script calling `window.close()` on its own page and an extension calling `chrome.tabs.remove()` use this policy. An explicit window close records eligible Today pages as a window in Recently Closed. Reopening can restore that window. The Archive lists eligible individual tab records and omits window records. Profile-retained pins continue to use the window-pin mechanism.

## Native and repository checks

The loopback-only sync test build bound DNS-SD registration and discovery to `lo0`. The production Bonjour sources were restored, the standard sync group rebuilt, and the final guarded browser build completed before packaging. The previous December 2 run also passed all 23 suites with that test setup.

| Check | December 3 result |
| --- | --- |
| Last-tab policy | 13/13 in both the standalone C++20 build and guarded Chromium target |
| Mutation testing | All 11 policy mutations failed their expected assertions. The one-entry archive filter also failed the selected-blank regression. |
| Workspace registry | 32 pass markers |
| Closing groups | 1,564 checks passed |
| Archive record | 17 pass markers, including previous-session conversion and the 18 three-page split restore cases |
| Archive sequences | 111,901 cases, zero failures |
| Command bar and sidebar policy | 4 and 46 pass markers respectively |
| Chromium sync core | 23 suites, 1,060,998 counted checks, zero failures, plus the unnumbered header test |
| npm | 171/171 on both runs |
| Repository checks | Provenance covered 373 files. The index and tracked-path checks passed. Patch export found no drift. The nine-patch stack reverse-applied and the patch application check recognized all nine. |

The Archive sequence run used Chromium’s macOS test temporary-directory override for a fresh workspace directory. Two earlier attempts stopped while macOS was resolving its temporary directory.

The earlier review-package failures and intermediate fixture diagnostics are recorded above. The reference package also passed Clear Today (11/11) and split-close (60/60). Clear Today and split-close used the repository scripts with a launcher wrapper to provide and verify a private pasteboard on each new browser process.

## Real-keystroke check on the packaged build (coordinator, 2026-12-03)

Packaged `.dev` copy of head 2792180, scratch Profile with one Space ("Home"), loopback pages only, mock keychain, offline rule with the `^NOTFOUND` sentinel, no clipboard use. Keys were real Cmd shortcuts sent to the foreground window (File menu key equivalents), not the headless harness. Screens in `screens/`.

| Step | Observed |
| --- | --- |
| `01-page-open.png` | One window, one page ("Page one"), one tab row. |
| Cmd+W on that last page (`02-after-cmd-w-blank-window.png`) | The window stays (title "New Tab"), the sidebar has no tab row, the page area shows only the Space's colours. |
| Cmd+T (`03-cmd-t-command-bar-over-blank.png`) | The command bar opens over the blank window. |
| Escape, then Cmd+Shift+T (`04-cmd-shift-t-page-back-same-window.png`) | "Page one" comes back in the same window; still one window. |
| Cmd+W again | Blank window again. |
| Cmd+W a second time | The window closes (no windows left); the browser process keeps running. |

Not driven here: Cmd+W with other tabs open and the native close buttons with a download (covered by the headless suites), and the Archive panel visuals.

## Blank window look after the owner's feedback (coordinator, packaged round-4 build)

`screens/05-blank-window-bar-blended-round4.png`: the same real Cmd+W on the last page. The page bar no longer shows a lighter strip: it takes the blank page's colour (compare `02-after-cmd-w-blank-window.png`, the previous look).
