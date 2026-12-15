# Chromium browser-layer integration — 2026-11-10

This is a new study of public upstream source and local synthetic tests, separate
from the earlier REA work on Arc and Zen. No personal browser Profile was opened.
The pinned source is Chromium 157.0.8103.51, commit
`653674df293788cf4932c40d914e9e15b41a2d31`.

## Observed source facts

- Native vertical tabs already have a per-window controller, Profile preferences,
  session serialization and a Views implementation. `SetVerticalTabsEnabled` and
  `RequestCollapse` are public controller methods. Collapsed width is 56 pixels;
  collapsing is therefore not Arc's fully hidden sidebar behavior.
- `TabStripModel` owns real browser tabs, pinning, groups and native split membership.
  `AddToNewSplit` checks for one or two supplied indices; `RestoreSplit` requires
  exactly two. Existing support must be extended to preserve Arc's three/four panes.
- Native extensions expose `tabs.createSplit`, `tabs.unsplit` and `Tab.splitViewId`.
  `ApiTabsSplitView` is enabled by default in this revision. This avoids CEF's
  public multi-view limitation but does not prove complete extension compatibility.
- Chromium's split security guidance requires unambiguous active-pane attribution,
  per-pane dialogs and camera/microphone/screen indicators for every visible page.
  These protections must remain when extending the layout.
- `IDC_WINDOW_PIN_TAB` already invokes the browser's pin/unpin command. An applied
  patch maps Cmd+D/Ctrl+D to that command and defaults new Profiles to vertical tabs.
  The branded browser compiles; a native UI probe toggled pin/unpin. Native Chrome pinning
  alone does not implement Arc's saved URL, unload-on-close and stash semantics.

Primary source references, pinned to the studied release:

- [Vertical tab controller](https://chromium.googlesource.com/chromium/src/+/refs/tags/157.0.8103.51/chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h)
- [Vertical tab state and widths](https://chromium.googlesource.com/chromium/src/+/refs/tags/157.0.8103.51/chrome/browser/ui/tabs/vertical_tab_strip_state.h)
- [TabStripModel implementation](https://chromium.googlesource.com/chromium/src/+/refs/tags/157.0.8103.51/chrome/browser/ui/tabs/tab_strip_model.cc)
- [Extension tabs schema](https://chromium.googlesource.com/chromium/src/+/refs/tags/157.0.8103.51/chrome/common/extensions/api/tabs.json)
- [Extension feature defaults](https://chromium.googlesource.com/chromium/src/+/refs/tags/157.0.8103.51/extensions/common/extension_features.cc)
- [Split security requirements](https://chromium.googlesource.com/chromium/src/+/refs/tags/157.0.8103.51/chrome/browser/ui/tabs/docs/split_view_security_faq.md)

## Executed tests

The portable C++ core tests pass, including four-pane limits, focus/ratio updates,
nested-folder split promotion and preservation of a folder with one remaining tab.

`//crescent:import_smoke` compiled against the pinned Chromium `base` implementation
and exited 0 with `CHROMIUM_IMPORT_PASS`. It imports the synthetic sidebar fixture,
checks Profile/Space/item counts, split order/ratios/focus and input immutability,
then rejects inconsistent item/Space identities, dangling focus and a cyclic folder.
The parser is shared between a CEF reader and a Chromium `base::Value` reader;
the CEF adapter also passed a compiler syntax check. It remains a sidebar-only parser,
not a completed browser import, extension installer or transactional commit system.

Xcode 27.2, SDK 27.2, license/first-launch setup and Metal Toolchain 27B47 are ready.
An Objective-C++ program ran and a small Metal shader compiled successfully. All
143 Git dependencies matched the generated gclient manifest after repairing one
interrupted dependency checkout. Build hooks and GN generation passed. The full
browser target exited 0; selected runtime checks pass on both unmodified local
Chromium and the Crescent build, as recorded below.

## Extension metadata follow-up

A separate REA framework metadata inspection now records Arc 1.170.0 build 89123
on declared Chromium 156.0.8078.48; see Arc ledger source-build.json (not distributed) and its
Evidence reference. This does not establish the state/schema version of every
Profile. The public Chromium 156 extension-pref implementation uses
`disable_reasons` lists. Crescent's native metadata planner is deliberately scoped
to that source major version and has passed synthetic tests for Profile labeling,
disabled/blocked/legacy/unpacked entries, browser-component omission and malformed
identities. It does not install packages, copy source permissions or extension
secrets, or prove full direct extension import.

[Source extension preferences](https://chromium.googlesource.com/chromium/src/+/refs/tags/156.0.8078.48/extensions/browser/extension_prefs.cc)

## Proposed next checks

`tools/chromium-runtime-smoke.mjs` uses
a new task-owned Profile and MV3 extension to create a native two-pane split,
exercise content scripts in both panes, scripting, storage and tab navigation.
The harness passes on the upstream reference control and local Crescent browser.
The separate Profile probe also passes. Web Store installation/import, extension
popups, native messaging, additional APIs and four-pane behavior
remain separate required gates.

## Upstream runtime controls

Google's official Chrome for Testing 157.0.8103.50 (one patch behind the pinned
source) passed the selected MV3/native split probe and separate two-Profile cookie
and extension-storage isolation/reopen-persistence probe. Receipts are
`reference-runtime-result.json` and `reference-profile-result.json` in this directory.
The archive URL/SHA-256 and limitations are retained. The test browser was run
unmodified with fresh local data, mock keychain and loopback fixtures. These
results validate the harness and upstream behavior, not full extension parity,
native messaging, Store import, four panes or
production signing/keychain behavior.

## Local browser runtime and native UI

The full locally compiled Chromium 157.0.8103.51 passes the same selected MV3,
native two-pane split, scripting/storage/navigation and two-Profile cookie/storage
isolation plus reopen-persistence checks. The branded Crescent build also passes.
Receipts are `local-upstream-*-result.json` and `crescent-*-result.json`; these are
separate from the downloaded upstream control.

A task-owned native UI test observed a left-side tab strip by default. The Cua
background Cmd+D action changed the active tab's accessibility label to `Pinned`;
the second action removed that state. These checks used only a synthetic loopback
page, fixture extension and fresh Profile, not personal browsing data. They cover
the native command mapping and visible pin transition, not hardware-keyboard
delivery or Arc's saved-URL/unload-on-close semantics.

Launch Services initially waited in dyld before Profile creation. Targeted macOS
logs recorded a privacy denial for external component libraries in Downloads; a
relocated copy then spent time in code validation before its window appeared.
No system privacy permissions or code-validation policies were changed.
`tools/package-macos-dev.py` now assembles a self-contained development app with
component libraries under `Contents/Frameworks` and verifies ad-hoc signatures.
The packaged app passes the extension/split fixture. This is not notarization,
shipping configuration, a performance benchmark or full Arc parity.
