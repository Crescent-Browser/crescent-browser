# Clicking a Space in the desktop sidebar

Tested December 3, 2026 on the macOS Chromium development build. The baseline was built from `a220e11`. The package used for the original animation measurements contains `68bb42b`. Its verified build-manifest SHA-256 is `639dcd1c797aa41a1ee727642c1627aad96dce7bc92d7efbeb55e3e043fbf2d7`.

## What the click did

Studio and Garden belong to one synthetic Profile. Orchard and Maple belong to a second. The fixture located each footer button through the running test window's accessibility tree and delivered a window-local mouse press and release. It checked the selected Space's accessible heading and sampled the Today scroll contents' applied layer transform. Positive offsets enter from the right. The sidebar was 240 device-independent points wide.

| Packaged case | Measured result |
| --- | --- |
| Studio → Garden | +240 → 0 points, 344.9 ms from first to last sample |
| Garden → Studio | −240 → 0 points, 341.9 ms |
| Garden, then Studio before Garden settled | The last moving sample was +126.967 points. The interrupted list reset within the switch task. The incoming list started at −126.967 and settled at zero. |
| First click on the unloaded second Profile | Opened its window. Its incoming list moved +240 → 0 in 336.7 ms. |
| Return to Studio | The original window took over and its list moved −240 → 0 in 325.7 ms. |
| Click Maple in the loaded second Profile | Maple's heading appeared in the destination window. Its list moved +240 → 0 in 320.7 ms. |
| Reduce Motion forced for the test process | Both directions selected their destination with zero slide samples. |
| Click the selected icon | Zero slide samples. |
| One published Space | Its only icon selected Studio with zero slide samples. |
| Activate a Garden tab from Studio using the page debugger | The heading changed to Garden with zero slide samples. |
| Resize the sidebar during entry | Changing the window height changed the sidebar height. The transform reset to zero 58.2 ms after entry began and stayed there. A window-width change that preserved sidebar size allowed the slide to finish. |

The full-page timing constant is 320 ms. The timestamps include timer scheduling. A rapid reversal uses the pager's shorter remaining-distance duration. The hidden development switch `--crescent-trace-space-slide` writes only monotonic timestamps and horizontal offsets to the local process log. Official builds exclude the hook. [Applied transform samples](offsets.csv)

## Interrupting entry and closing the source window

The follow-up used the previous package recorded in `aaf0751` and a fixed package with verified build-manifest SHA-256 `08e534ec61b4c3fd7ef1a8cce4910ba6fe346eb157e48df62c6753c58d3dde2b`. Each browser, its synthetic Profiles and its preconfigured download directory ran from a private temporary directory. The harness confirmed the private pasteboard for each browser PID before sending input and checked that the GUI browser loaded its libraries from the package.

| Packaged case | Previous package | Fixed package |
| --- | --- | --- |
| Vertical scroll during Studio → Garden | At 34.1 ms the sidebar had marked the event handled before it reached Today. The horizontal offset stayed at +191.3 points. | With 22 synthetic tabs added to Garden, the event arrived 33.6 ms after the click. Today received it unhandled. Its horizontal offset reset from +187.6 to zero and its vertical scroll position changed from 0 to 72 points in that dispatch. The 466-point viewport showed 790 points of content. |
| Horizontal swipe during Studio → Garden | At 36.1 ms the pager swallowed the first event. The offset stayed at +182.1 points and Garden remained selected. | At 36.1 ms the first event took the list from +190.6 to −96 points for 96 points of leftward travel. Releasing it selected Library desk, the next Space. |
| Close the source while the second Profile loads | The source pager was destroyed and the destination window never appeared during the 1.6-second observation after the load resumed. | The test observed destruction of the source pager before allowing the read to finish. The destination window then showed Orchard. |
| Click an unloaded Profile, then Garden from the same source while the load is pending | Fixed package only | Garden remained selected after the second Profile finished loading and Orchard appeared in the footer. |

The scroll fixture delivered the footer click through its native window and dispatched the first two-finger `ui::ScrollEvent` through that window’s Views widget at a point inside Today. A list observer recorded whether the event arrived handled. The probe read the actual Today layer translation and scroll viewport before and after dispatch. The normal pager processed the release. On macOS the native scroll-wheel entry calls this same widget method. The sidebar pager has no separate mouse or gesture override. The uninterrupted animation’s timing and curve are unchanged, so the original strip and offset table still apply to it.

The handoff fixture held a secondary preferences read open using a named pipe in the synthetic destination Profile. Its normal Preferences file already contained its download directory. After the footer click started the read, the fixture closed the source window and a native view tracker verified destruction of its sidebar pager. Only then did the fixture release the read. This exercised the packaged asynchronous handoff without a product hook.

The Favorite tiles’ counter-transforms preserve their visual origins, but their parent’s translated hit area can miss a click on a left-side Favorite early in rightward entry. The fixture’s tiles had zero width, so a populated-tile click during entry remains unverified.

## Seven frames from the incoming list

The strip shows the same Studio → Garden click with Chromium's animation-duration multiplier set to ten. An in-process test probe painted the live native Views at their current positions, including their layer translations and viewport clips. It sampled on the UI thread. Each panel retains the header, Favorites tip, content rows and footer. Each omits the same empty vertical band. The offset is the last applied Today transform at the instant the probe started painting. [Frame strip](frame-strip.png)

| Time at 10× duration (ms) | 8 | 245 | 525 | 749 | 1,099 | 1,653 | 3,308 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Horizontal offset (points) | +240.0 | +173.8 | +94.2 | +53.6 | +20.1 | +4.7 | 0.0 |

Window-server screenshots returned black browser content. These frames document native view placement. Physical display presentation, refresh cadence and how the motion feels on a trackpad or mouse remain unobserved.

## Baseline and test conditions

On the base build, the footer row had 152 × 30 points of space but newly rebuilt icons could keep 0 × 0 hit bounds in this session. After a resize laid them out, clicking Garden selected it immediately. Source inspection found no icon entry into the pager on that build. In the feature build the posted icon rebuild completes layout. Native clicks, including the rapid pair, worked without a preparatory resize.

The runs used a plain, ad hoc packaged `.dev` copy, new synthetic user data, a download directory configured before launch, the mock keychain, forced renderer accessibility and disabled MacAppCodeSignClone. The resolver used `MAP * ^NOTFOUND` and loopback exceptions. All test pages came from the local fixture. The harness required the private pasteboard's installation record for the browser PID before driving input. The running browser loaded its component libraries from within the package. Its loaded executable paths contained no compiler-output directory.

The strip shows the empty Favorites tip. A separate imported-pin fixture exposed two Favorite tiles in the accessibility tree. Their horizontal origins stayed at 12 and 67 points during entry. Both measured zero width in this session, including on the unmodified base. The pixels of populated tiles and restored Saved rows remain unverified. The native animation was also not driven during sidebar collapse, Space deletion, switch refusal, sync apply, session restore, a physical trackpad gesture or a right-to-left layout. The file list for #241 places its snooze swipe in the iOS pager.

## Initial policy mutation checks

An isolated copy of the changed header and the actual 20 Space slide assertions was compiled with Chromium's compiler and flags. Each mutation was applied alone and had to fail an assertion. The original and restored copies passed. All 18 mutations were caught.

| Group | Individual changes caught |
| --- | --- |
| Invalid indices (4) | Accept a missing source, a missing target, a source at the end index, or a target at the end index. |
| Direction (3) | Animate equal indices including the sole icon, reverse rightward entry, or reverse leftward entry. |
| Eligibility (5) | Animate without an icon direction, ignore Reduce Motion, ignore visibility, reject a left click, or reject a right click. |
| Starting offset (6) | Start at zero, always enter from the right, restart a retarget at full width, keep the old sign on reversal, ignore a narrower destination, or restart a zero-distance retarget. |

## Initial regression sweep

| Check | Result |
| --- | --- |
| Chromium | The macOS `chrome` target compiled. The self-contained `.dev` package passed strict signature verification. |
| Sidebar policy | 47 pass markers, including both the existing pager and the 20 new slide assertions |
| All Snoozed policy | 101 checks passed |
| Sync core | 23 suites passed, with 1,060,998 counted checks and the separate header test. The Bonjour fixture used loopback. The standard sync target and browser were rebuilt from restored source afterward. An earlier sandboxed run failed to reach its test Hub. |
| Split-close on the final package | 60 of 60 passed. One session-restore case timed out in an earlier 59-of-60 run that overlapped packaging. |
| Repository | 172 npm tests passed. Provenance covered 377 files. Both index checks passed. Patch export found nothing to update and all nine patches were already applied. |

The signing-key-generating release, manifest and filter-list tests were excluded as requested.

## Follow-up mutation checks

All 22 header mutations were caught by the 25 Space slide and ticket assertions. The original 18 cases above were repeated. Four new mutations made a fresh ticket already superseded, kept the previous ticket valid after a new icon click, ignored explicit supersession, or shared a ticket between source sidebars. The unmodified header passed before and after the mutations.

Two additional mutations were each compiled into a separate browser package.

| Single change | Observation on its own packaged copy |
| --- | --- |
| Remove the scroll handler’s call to cancel the icon slide | Both input checks failed. The vertical event was already handled at Today and the horizontal event left Garden selected. |
| Supersede the ticket in the source pager’s destructor | The source-close check confirmed destruction during the held read, then timed out waiting for Orchard after releasing the read. |

The normal source and compiler output were restored after each mutation.

## Follow-up regression sweep

The sidebar smoke reported 47 pass markers including 25 slide and ticket assertions. All Snoozed passed 101 checks. The loopback sync run passed all 23 suites, with 1,060,998 counted checks plus the header test. The standard sync target and `chrome` were rebuilt from restored sources. All 172 npm tests passed, provenance covered 377 files, both index checks passed, patch export had nothing to update and all nine patches were already applied. The delivered ad hoc package passed deep strict verification. Its bundle and browser-library code hashes matched the tested copy. The packaged split-close sweep passed all 60 cases in one run. All browser runs used the mock keychain and download preferences seeded before launch. No new Downloads or keychain prompt was observed during these checks.
