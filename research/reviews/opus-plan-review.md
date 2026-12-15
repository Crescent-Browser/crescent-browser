# Crescent plan review: engine fit and launch risks

Reviewer: Opus review sub-agent · Date: 2026-11-10
Files reviewed: `plan.json` v0.4.2 (2,613 lines), `plan.html` (3,152 lines), `AGENTS.md`.
Owner inputs taken as given (from the review brief): build authorized now (no deployment, no credentials, no changes to source browser data); Chromium chosen; Firefox/Gecko only as fallback; full Chrome extensions and direct per-Profile Arc extension import are hard requirements; CEF 156 stable prebuilt is being evaluated by the parent.

**Method.**
- Checked that `plan.html` `#plan-data` (lines 449–3063) matches `plan.json`. A programmatic deep compare found them identical.
- Read the CEF archive the parent downloaded, `.cache/cef/runtime.tar.bz2`. Its `README.txt` gives the version as `156.0.27+ga10dae3+chromium-156.0.8078.88`, macOS arm64, Standard Distribution. I extracted only the headers and README into the scratchpad. Nothing was built or run.
- Consulted official CEF docs, CEF GitHub issues (including maintainer statements), Chrome developer docs, Chromium source docs, Apple Developer and Android Developers pages.
- Did not read any Arc profile data, credentials or sibling projects.

**Labels.**
- **Observed:** verified in a cited file or document.
- **Inference:** my reasoning from observed facts. Not yet tested.
- **Proposal:** a suggested correction. The plan files were not edited.

## Verdict

CEF 156 Chrome style looks like a workable base for one desktop browser pane with Chrome's extension system. As shipped, it does **not** meet three hard requirements:

1. Full extensions in split panes and in Peek inside one window (C1).
2. Programmatic, per-Profile extension import (C2).
3. Normal consumer media: official builds have no H.264/AAC (C3).

It also covers no mobile platform (H1).

**Recommendation:**
- Do not record CEF as the engine decision yet. Run the 10 gate tests in §Gates (≤3 days) on the downloaded 156 build.
- If G1, G2 and G5 fail as the headers and issues predict, the owner must choose one of these:
  - (a) A maintained CEF patch set.
  - (b) A fork of Chromium's `chrome/` browser layer.
  - (c) A written waiver of extension parity in split panes and Peek.
- Reframe the pre-Dec-1 release as a gated macOS release candidate (H5).

---

## Critical

### C1. CEF allows one full Chrome browser per window, which breaks split view, Peek and full extension parity

**Observed**
- CEF 156 header `include/internal/cef_types_runtime.h:56`: "a Chrome style Window can host at most one Chrome style BrowserView but potentially multiple Alloy style BrowserViews."
- The CEF architecture page says the Chrome runtime "adds implementations for many advanced features (including datalist/autofill, extensions, …)".
- CEF maintainer on #4011 (2025-10-06): "Alloy style only supports Browser/Tab extension APIs to the extent necessary to load the PDF viewer. There are no plans for general-purpose Tab API support with Alloy style."
- CEF maintainer on #4256 (2026-08/09): Alloy style supports only the extension APIs that embedded components need. An Alloy lookup returns a WebContents "without a Browser/tab-strip entry".
- CEF #3376 (open since 2022): closing one CefBrowserView without closing its CefWindow is not supported.
- The plan requires:
  - up to 4 panes in one window (REQ-3.1 `plan.json:190`, F-SPLIT `:317-322`);
  - Peek overlays (F-PEEK `:365-370`);
  - switching Profiles in the same window in under 100 ms (REQ-3.3 `:198-201`);
  - full extensions (REQ-8 `:233-236`).

**Inference**
- At most one visible pane per window can be a full Chrome-style browser. Split panes 2–4 and the Peek overlay would be Alloy style. Alloy style lacks the tabs and action extension APIs and Chrome's permission and autofill UI.
- Each Chrome-style BrowserView is a separate Chrome `Browser`. The tab and window layout that extensions see through `chrome.tabs`, `chrome.windows` and `chrome.tabGroups` will probably not match the sidebar. Not tested; this is gate G3.

**Proposal**
- Change DEC-ENGINE (`:8-19`) status to "CEF 156 under gate test; not selected".
- Add the one-Chrome-view-per-window constraint and its sources to RISK-EXT (`:1676-1680`).
- If G1 or G2 fails, the owner chooses one option and records it:
  - (a) Patch CEF to host several Chrome-style views per window, backed by one Chrome TabStripModel. Keep that patch current on every CEF branch.
  - (b) Build directly on Chromium's `chrome/` layer, which keeps TabStripModel-backed extension APIs. The build and UI cost is higher, but the extension APIs are native.
  - (c) Accept, in writing, that split panes and Peek lack extension parity. This conflicts with the "full Chrome extensions" requirement, so it needs an explicit waiver.

### C2. No supported way to import installed Arc extensions per Profile

**Observed**
- The CEF 156 `include/` tree has no public extension API: no `cef_extension*.h`. Extension strings appear only as Chrome UI resources in `cef_pack_strings.h`.
- CEF #3450 (open since 2023-02-16): "Extensions with the Chrome runtime can currently be installed and managed via chrome://extensions and various existing admin mechanisms." The issue asks for programmatic pre-install, silent install and allow/block. None of these exist yet.
- CEF #3877 (open, `chrome-style`): adding an extension by writing the `extensions.settings` preference only takes effect after the app restarts.
- Chrome docs, "Alternative installation methods":
  - On Windows and macOS, an external install must point to a Chrome Web Store `update_url`.
  - Local-CRX external installs are Linux-only: blocked on Windows since Chrome 33 and on Mac since Chrome 44.
  - Windows and macOS users must confirm an enable dialog.
- Chrome's Manifest V2 timeline:
  - Chrome 138 is the last version that supports MV2.
  - "Aug 31st 2026: All remaining Manifest V2 extensions removed from the Chrome Web Store … can no longer receive updates or be reinstalled."
- Open Chrome-style extension bugs in CEF:
  - #4350 (opened 2026-11-07): every extension action popup is delayed by 2 s.
  - #4327 (2026-10-26): `use_dynamic_url` web-accessible resources fail to load. SponsorBlock is the example given.
- The plan:
  - IMP-EXT (`:1194-1199`): "preserve identity … validated local package intake".
  - F-EXT (`:501-507`).
  - profileImprovements (`:932`) and syncScope (`:1067`): "Each device installs from the store itself".
  - IMPORT-6 (`:2460-2462`).

**Inference**
- Without patching, the importer has three options:
  - (i) Inject per-Profile prefs, copy `Extensions/<id>/<version>`, then restart. This is unsupported. Chrome's tracked-preference protection may also reset the entries (not tested).
  - (ii) Force-install through policy. The extension then shows as managed by an administrator and the user cannot remove it.
  - (iii) Add an install API in an engine patch.
- MV2 extensions from Arc cannot be downloaded again and will not run on Chromium 156.
- No official source confirms that Chrome-style CEF can install from the Chrome Web Store or auto-update extensions. This is gate G4.

**Proposal**
- Set IMP-EXT fidelity to: "required; MV3 only; MV2 reported as unsupported since Chrome 139".
- Give the import report one category for each case:
  - Web Store MV3
  - removed or unlisted from the store
  - MV2
  - unpacked or developer
  - native-messaging host
  - policy-managed
- Prefer a Crescent-owned install API in the same engine patch set as C1, rather than pref injection. Acceptance gates: G4–G6.
- Rewrite `:932` and `:1067` as: "Install from the original store when available. Otherwise use the verified imported package where the platform permits it. Otherwise report the extension."
- Add these limits to the extension report. Both are inference and not yet tested:
  - `chrome.storage.sync` and `chrome.identity.getAuthToken` rely on Google account and Sync services.
  - Chromium's `docs/api_keys.md:152-153` says "Many of the Google APIs used by Chrome are specific to Google and not intended for use in derived products".

### C3. Official CEF builds play no H.264/AAC, which blocks a consumer release before Dec 1

**Observed**
- CEF maintainer on #3820 (2024-11-04): "We don't provide builds with proprietary codecs due to licensing reasons."
- CEF #3559 (open): "By default, CEF/Chromium builds have proprietary codecs (H.264/AAC) disabled". Turning them on with `proprietary_codecs=true ffmpeg_branding=Chrome` brings patent-licensing obligations, with a link to Via LA.
- The parent's archive is the official Standard Distribution (see Method).
- The plan:
  - RISK-DRM (`:1682-1686`) is rated "medium".
  - PH-1 (`:1639-1645`) assumes an "existing browser foundation".

**Inference**
- With the prebuilt, MP4 and H.264/AAC playback fails on many mainstream sites.
- Fixing this needs a custom Chromium/CEF build (build infrastructure plus per-platform signing) and a codec-licensing decision. Both are on the critical path to Dec 1.
- Widevine production distribution terms were not verified in this review.

**Proposal**
- Split RISK-DRM into RISK-CODECS (critical while the Dec 1 target stands) and RISK-DRM.
- Add gate G9.
- The owner decides this week:
  - (a) custom build plus licensing;
  - (b) a labeled preview that states "no H.264/AAC playback";
  - (c) a later date.

## High

### H1. CEF covers no mobile platform, and iOS without WebKit is limited to the EU and Japan

**Observed**
- The CEF branches page lists build and deployment requirements only for Windows, macOS and Linux.
- Chromium `extensions/buildflags/buildflags.gni` (main): `enable_extensions = !is_android && !is_ios && …`. Desktop-Android extensions sit behind the experimental `enable_desktop_android_extensions`.
- Apple's EU page, Web Browser Engine Entitlement. The app must:
  - be "distributed solely on iOS and/or iPadOS in the European Union";
  - hold the default-browser entitlement;
  - pass ≥90% of Web Platform Tests and ≥80% of Test262, also without JIT;
  - use memory-safe code for web content and process separation;
  - fix actively exploited vulnerabilities in about 30 days;
  - not sync state with other apps without explicit permission.
- Apple's Japan page offers the same route from iOS 26.2.
- Android: androidx.webkit `ProfileStore` (gated by `MULTI_PROFILE`, added in 1.9.0) gives each WebView profile its own data.
- The plan:
  - REQ-9 (`:238-241`) and F-MOBILE (`:477-483`).
  - `F-SIDEBAR`/`F-FAV`/`F-PIN`/`F-TODAY`/`F-ARCHIVE`/`F-FOLDER`/`F-SPACES`/`F-PROFILES`/`F-CMDBAR`/`F-PEEK`/`F-COPY`/`F-DL`/`F-SHARE` list `ios` but not `android` (for example `:250`).
  - `plan.html:340`: "Start with iPhone/iPad … Shared Swift model".
  - diaComplaints (`:167`): "iOS companion in Phase 2 using the same core".

**Proposal**
- Name the per-platform engines:
  - Desktop: CEF or Chromium.
  - Android: a separate Chromium-family client. I recommend Android System WebView with `ProfileStore` for Profile isolation and no Android extensions in v1. A Chromium Android fork only makes sense if Android extensions become required.
- Split iOS in two:
  - (a) A worldwide Crescent Mobile companion that renders no web content. It shows Spaces, Pinned and Today, supports pin/unpin and send-to-device, and opens pages in the user's default browser.
  - (b) A later, separate Blink browser for the EU and Japan, gated by Apple's entitlement.
- SFSafariViewController and ASWebAuthenticationSession are WebKit, so pairing and Cloud sign-in would need native UI. This is inference; confirm that it matches the owner's intent.
- Add `android` to the mobile-applicable `F-*` rows.

### H2. CEF 156 has a short support window, and the plan has no Windows or Linux updater

**Observed**
- CEF branches page, CEF 156 (branch 8078):
  - channel: Stable, branched Oct 2026, "Last Refresh Jan 4, 2027";
  - "Updating CEF branches is currently a manual process so there will likely be a delay";
  - CEF 150 is LTS, last refresh Apr 13, 2027, with "platform-agnostic security fixes".
- Chromium `docs/security/updates.md`: security refreshes ship weekly, and users should "apply all updates … as soon as they are available".
- The CEF Installer (from 151.1) manages a shared CEF runtime for **Windows** apps only.
- The plan:
  - `plan.html:410` names only Sparkle 2.
  - PH-1 (`:1642`) asks for "signed updates".

**Inference**
- A Dec 1 build on 156 must move to the next CEF branch by early January 2027.
- After that, every rebase also carries the C1, C2 and C3 patches.

**Proposal**
- Make these PH-1 exit gates:
  - auto-update on every shipped platform, with a defined update mechanism per OS (macOS: Sparkle 2; Windows: own signed updater or the CEF Installer; Linux: package repo, AppImage or Flatpak);
  - a written rebase target, such as "within N days of each CEF stable refresh".
- Do not pick 150 LTS for its longer window until "platform-agnostic" fixes are confirmed to cover macOS-specific issues.

### H3. "Never renamed downloads" conflicts with Chromium's defaults and with the extensions requirement

**Observed**
- Chromium `net/base/filename_util.h`:
  - lines 58-63: illegal characters are replaced with `-`; if there is no extension, the MIME type's preferred extension is appended; Windows reserved names get `_` prepended;
  - lines 114-124: on Windows, shell-integrated extensions are replaced with `download`.
- CEF `cef_download_handler.h:109-117`: `OnBeforeDownload` receives a `suggested_name`. Returning false with Chrome style uses Chrome's default handling.
- `chrome.downloads.onDeterminingFilename` lets extensions override a download's filename.
- The plan:
  - REQ-2 (`:183-186`): byte for byte.
  - DL-1 (`:876`): the only change allowed is removing `/` and `:`.
  - DL-4 (`:888`): a `.name.partial` temporary file.
  - DL-5 (`:892`): only `com.apple.quarantine`.
  - `plan.html:174` and `:286`.
  - By contrast, `AGENTS.md:7` says "subject to safe filesystem handling".

**Proposal**
- Rewrite REQ-2 acceptance as per-OS expected-name fixtures:
  - Crescent computes the name from Content-Disposition or the URL itself.
  - MIME-extension appending is turned off.
  - Only changes from a listed per-OS safety table are allowed: Windows reserved names, `<>:"/\|?*`, trailing dot or space, length limits; `:` on macOS; `/` and NUL on Linux.
  - Every such change is shown to the user.
- Owner decides the extension policy:
  - Allow renames by user-installed extensions, but label each one "renamed by ⟨extension⟩". This keeps REQ-8.
  - Or block them, which breaks some extensions.
- DL-4: either patch Chromium, or state that the engine's temporary file (Chromium uses `.crdownload`) never appears under the final name.
- DL-5: add Windows Mark-of-the-Web and say Linux has no equivalent.
- Gate G8 must confirm that the Ask collision policy (DL-3) works in Chrome style.

### H4. `plan.html` still prescribes the old WebKit, Swift and AppKit implementation

**Observed**
- In `plan.html`:
  - `:292`: "each Profile maps to its own persistent WKWebsiteDataStore(forIdentifier:) … WKWebExtensionController".
  - `:340`: iOS first, shared Swift model.
  - `:392`: GRDB.
  - `:398`: "UI.Mac AppKit window and sidebar".
  - `:399`: UIKit/SwiftUI for iOS.
  - `:405`: "Swift Codable types are generated".
  - `:410`: Sparkle only.
- In `plan.json`:
  - F-DEV (`:432`) and K-DEVTOOLS (`:799`): "Web Inspector".
  - F-BLOCK (`:498`): platforms `mac,ios`, although it is P0.
  - F-READER (`:354`): `mac,ios`.
  - Energy budget (`:1564`): "Within 10% of Safari".
- CEF, on embedding:
  - The architecture page says the Chrome runtime "requires use of the Views framework" (as of its writing).
  - #3685's test notes list Chrome-style "External (native) parent" as "Windows/Linux only".
  - #3294, Chrome-style embedding in non-Views windows, is still open.

**Inference**
- On macOS, an AppKit sidebar around a Chrome-style browser is not a supported setup.
- The UI needs CEF Views (C++), or a web UI in an Alloy-style view inside the Chrome-style window.

**Proposal**
- Replace `:292` with one `CefRequestContext` per Profile, each with its own `cache_path` under `root_cache_path`.
- Replace the module block at `:390-410` with a CEF Views toolkit and a decision on the shared-core language.
- F-DEV: "Chrome DevTools", on all desktop platforms.
- F-BLOCK: desktop platforms. Choose between an MV3 blocker extension and a native engine.
- Energy budget: measure against Chrome on the same machine.

### H5. The pre-Dec-1 release scope cannot be delivered as written

**Observed**
- Today is 2026-11-10, 21 days before the target.
- PH-1 (`:1639-1645`) includes integrated Arc import with extensions, signed updates and recovery.
- `plan.html:175` says "Arc parity in the first release". DEC-LAUNCH (`:96`) says it is "not a promise of full Arc parity".
- C1–C3 and H2 each need engine patches or a custom build.
- Arc deadlines: Dec 15 for data requests, Dec 22 for shutdown (`:111-118`).

**Proposal**
- Go/no-go dates:
  - **2026-11-14:** gates G1–G10 reported.
  - **2026-11-20:** a codec-enabled, signed and notarized build with auto-update is running, or the owner decides to ship a labeled preview.
- Smallest credible Dec 1 candidate:
  - macOS (arm64 and x64);
  - sidebar, Spaces, Profiles, Cmd+D, folders;
  - import of the sidebar tree, splits and history;
  - an extension import report, plus MV3 installs in the main pane;
  - split view only if G1/G2 pass, otherwise disclosed under an owner waiver.
- Replace `plan.html:175` with PH-1's narrower wording.

## Medium

### M1. The macOS 15.4 minimum is left over from the WebKit design

**Observed**
- DEC-MINOS (`:45-49`) and RISK-MACOS (`:1694-1698`) keep 15.4.
- CEF 156 deploys to macOS 13.0+.
- Installed Arc declares `LSMinimumSystemVersion` 13.0.0 (`Arc ledger plist.evidence.json (not distributed):1`).

**Proposal**
- Set the minimum to macOS 13.0, unless a specific Crescent feature needs a newer OS. The owner should re-confirm, because 15.4 was accepted under the WebKit rationale.

### M2. The shortcut table has conflicts and no Linux column

**Observed**
- Windows keys used twice:
  - Ctrl+S: K-SIDEBAR (`:596`) and K-SAVEPAGE (`:807`).
  - Ctrl+H: K-HIST (`:789`) and K-FINDREPLACE (`:813`).
  - Ctrl+Shift+C: K-COPYURL (`:608`) and DevTools inspect in K-DEVTOOLS (`:801`).
- Rows have only `mac` and `win` keys, no Linux column.
- In CEF, Chrome-style accelerators go through `CefCommandHandler::OnChromeCommand` and `SetPreferAccelerators` (`views/cef_browser_view.h:94-108`).

**Proposal**
- Resolve the three conflicts. For example: Save Page As becomes Ctrl+Shift+S, find-and-replace becomes Ctrl+Shift+H, and inspect element stays F12 only.
- Add a `linux` column that defaults to the `win` binding.
- Gate G7 checks that Cmd/Ctrl+D runs Crescent's pin action and not Chrome's bookmark command. That Chrome command is the default is inference.

### M3. Import fidelity for Arc profile data is overstated

**Observed**
- IMP-PROFILES, IMP-HIST and IMP-FAVICON are marked "full" (`:1152-1212`).
- IMP-COOKIES decrypts with "Arc Safe Storage" (`:1160`).
- The research ledger does not record which Chromium version Arc 1.170.0 is built on.

**Inference**
- Chromium profile stores only migrate forward. Data from a newer Chromium may fail on 156.
- Cookies and passwords encrypted with Arc's OS key must be re-encrypted with Crescent's key, which needs the user's Keychain consent.

**Proposal**
- Record the source Chromium version in the import manifest. Block import when the source is newer than the target.
- Mark IMP-PROFILES "full pending G10".

### M4. Dependencies on Google services are not planned

**Observed**
- Chromium `docs/api_keys.md`:
  - `:93`: keys are "not for distribution";
  - `:152-153`: many Google APIs are "not intended for use in derived products";
  - `:55`: Safe Browsing API is one of the listed APIs.

**Proposal**
- Add a risk entry, RISK-GOOGLEAPI, that covers:
  - phishing and malicious-download protection: a licensed service or none, disclosed either way;
  - spellcheck and geolocation;
  - the limits of Google-account extension APIs in the extension report.

## Low

### L1. Stale or contradictory text

- `plan.html:157` says "v0.3"; the meta tag says 0.4.2.
- `:198` says "five requirements"; the JSON has 13.
- `:284` says Tidy Tab Titles "stays optional and off by default". SCOPE-01 (`:2470`) says "No … automatic title cleanup".
- "Hosted Hub" (`:54`, `:155`, `:1607`) should be "Crescent Cloud".
- `:149` says open source is "under consideration"; DEC-OSS records it as decided.
- `:161` answers the "no Linux" complaint with "Universal binary".

### L2. Governance wording

- `AGENTS.md:9` and DEC-LAUNCH (`:96`) still say planning-only. Update them to: building is authorized; no deployment, credentials or changes to source browser data.
- DEC-NAME (`:70`) and `brand.importer` (`:1966`) list Crescent Rescue as a product. SCOPE-15 (`:2566-2569`) excludes a standalone app, and `plan.html:374` calls it the built-in component. Make the wording match `:374`.

### L3. Unverified items and distribution housekeeping

- F-PWA (`:565-571`): Chrome's web-app OS integration under CEF (for example macOS app shims) was not confirmed by any official source. Test it before calling it P1.
- `.cache/cef` holds only the `macosarm64` build. A universal app also needs `macosx64`.
- Ship the archive's `LICENSE.txt` and `CREDITS.html`.
- Keep the 113 MB `.cache/` out of commits.

---

## Gates: CEF 156 tests to run before choosing the engine

Use synthetic fixture profiles only, never real Arc data.

| ID | Test | Pass condition |
|---|---|---|
| G1 | Two to four visible panes in one CefWindow, all Chrome style | Works without CEF patches. The header predicts failure. |
| G2 | Alloy-style split pane or Peek overlay | Content scripts, action popup, `chrome.tabs` and permission prompts all behave as in the main pane |
| G3 | 10 tabs in 2 Profiles in one window | `chrome.tabs.query`, `chrome.windows.getAll` and `tabGroups` match the sidebar |
| G4 | Install an MV3 extension from the Chrome Web Store | Installs, then auto-updates to a newer version |
| G5 | Import 3 MV3 fixture extensions (package, `Local Extension Settings`, IndexedDB) into 2 request contexts | Enabled state and settings survive two restarts and are not reset |
| G6 | `CEF_CTT_NONE` (no Chrome toolbar) | Extension actions reachable from Crescent UI; popup opens in <300 ms (CEF #4350) |
| G7 | Cmd/Ctrl+D, Cmd+S, Cmd+T, Cmd+L | Crescent actions run, not Chrome commands; the page-first setting is honored |
| G8 | Download fixtures, including collisions and an `onDeterminingFilename` extension | Matches the per-OS table from H3; Ask policy works |
| G9 | H.264/AAC MP4, HLS through MSE, Widevine test page | Plays on the candidate build (official vs custom) |
| G10 | Profile switch with live pages; idle RAM with 10 tabs (8 suspended) | Switch <100 ms in the same window; RAM figure recorded against the budget at `:1544` |

## Sources

- CEF 156 Standard Distribution headers and README, `.cache/cef/runtime.tar.bz2`: `include/internal/cef_types_runtime.h:39-56`, `include/views/cef_browser_view.h:84-116`, `include/cef_download_handler.h:93-133`, `include/internal/cef_types.h:474-487`.
- CEF Architecture: https://chromiumembedded.github.io/cef/architecture
- CEF branches and support channels: https://chromiumembedded.github.io/cef/branches_and_building
- CEF Installer (Windows only): https://chromiumembedded.github.io/cef/installer
- CEF issues: [#3450](https://github.com/chromiumembedded/cef/issues/3450), [#3877](https://github.com/chromiumembedded/cef/issues/3877), [#4011](https://github.com/chromiumembedded/cef/issues/4011), [#4256](https://github.com/chromiumembedded/cef/issues/4256), [#4350](https://github.com/chromiumembedded/cef/issues/4350), [#4327](https://github.com/chromiumembedded/cef/issues/4327), [#3376](https://github.com/chromiumembedded/cef/issues/3376), [#3294](https://github.com/chromiumembedded/cef/issues/3294), [#3681](https://github.com/chromiumembedded/cef/issues/3681), [#3685](https://github.com/chromiumembedded/cef/issues/3685), [#3559](https://github.com/chromiumembedded/cef/issues/3559), [#3820](https://github.com/chromiumembedded/cef/issues/3820)
- Chrome MV2 timeline: https://developer.chrome.com/docs/extensions/develop/migrate/mv2-deprecation-timeline
- Chrome alternative extension installation: https://developer.chrome.com/docs/extensions/how-to/distribute/install-extensions
- `chrome.downloads` API: https://developer.chrome.com/docs/extensions/reference/api/downloads
- Chromium `net/base/filename_util.h`: https://chromium.googlesource.com/chromium/src/+/main/net/base/filename_util.h
- Chromium `extensions/buildflags/buildflags.gni`: https://chromium.googlesource.com/chromium/src/+/main/extensions/buildflags/buildflags.gni
- Chromium API keys: https://chromium.googlesource.com/chromium/src/+/main/docs/api_keys.md
- Chromium security update FAQ: https://chromium.googlesource.com/chromium/src/+/main/docs/security/updates.md
- Apple, alternative browser engines (EU): https://developer.apple.com/support/alternative-browser-engines/
- Apple, alternative browser engines (Japan): https://developer.apple.com/support/alternative-browser-engines-jp
- Android `ProfileStore`: https://developer.android.com/reference/androidx/webkit/ProfileStore
- Local: `plan.json`, `plan.html`, `AGENTS.md`, Arc ledger plist.evidence.json (not distributed).
