# Crest scan: Chromium engine, fork maintenance, performance, release

Scope: Crest (MPL-2.0) at `crescent-browser/Crest`, read-only: `CrestEngines/Chromium/**`, `CrestNative`,
`Scripts/control-plane/**`, `.github/workflows/**`, `Documentation/{ARCHITECTURE,Distribution,LinkOpeningPolicy}.md`,
`Documentation/Architecture/*`. I also looked at a few core files (memory pressure, protected media) to follow
engine hooks to the place where decisions are made. Compared against Crescent's `docs/chromium-build.md`,
`docs/implementation-status.md`, `docs/releases.md`, `chromium/patches/*`, and `tools/*.py`. I ran read-only `du`/`grep`
on Crescent's `.cache/chromium/src` to measure disk use and confirm GN defaults.

**Key coincidence:** Crest pins the **same Chromium, 157.0.8103.51** (`source.lock.json`) as Crescent
(`tools/chromium-target.json`). Its patches, build arguments and dependency list therefore map directly onto our tree.

**Licensing note, applies to every "how to adopt" below.** Crest's repo is MPL-2.0 (NOTICE). That covers its overlay
files, scripts and the lines it authored in its `.patch` files, even when those lines edit BSD Chromium files. The
Chromium context lines are BSD. Five patches say they are "adapted from ungoogled-chromium" (BSD-3-Clause):
`network-time-off`, `intranet-redirect-detector-off`, most of `privacy-defaults`, `certificate-transparency-enforced`
and `manifest-v2-extensions`. For those, each privacy change records its actual source, and anything adapted from
ungoogled-chromium must carry its BSD-3 notice. For everything else, use the description below and Chromium's code as the spec, and write our own
implementation. Most privacy patches are 1–20 line edits to Chromium functions, so the obvious reimplementation is
essentially forced by Chromium's own code. Do not copy Crest's overlay `.cc/.mm`, Swift or Python.

Patches that **touch only Chromium-licensed files** (no Crest overlay dependency): `component-updater-services`,
`update-pings-off`, `autofill-crowdsourcing-off`, `gaia-list-accounts-off`, `network-time-off`,
`intranet-redirect-detector-off`, `web-push-off`, `privacy-defaults`, `safe-browsing-reports-off`,
`certificate-transparency-enforced`, `manifest-v2-extensions`, `framework-apple-unwind`, `v8-generator-apple-unwind`.
`google-request-allowlist` edits Chromium files but calls a new Crest file (`services/network/crest_request_policy.cc`,
MPL). `content-filter` and `native-host` depend on Crest's overlay.

---

## A. How Crest embeds Chromium

### A1. Native SwiftUI host: a replacement `BrowserWindow`, not content_shell or CEF
- **What Crest does:** It runs the full `chrome/` browser: Browser, TabStripModel, Profiles, the extension system,
  Web Store, DevTools. It never creates Views browser frames. Chromium keeps the process, `NSApplication`, the run loop
  and `AppController`. Crest's SwiftUI shell owns windows, menus and quit.
- **How:**
  - `native-host.patch` edits `chrome/browser/ui/views/frame/browser_window_factory.cc`. For TYPE_NORMAL, POPUP, APP and
    APP_POPUP it returns `new CrestBrowserWindow(browser)` (`Overlay/chrome/browser/ui/crest/crest_browser_window.{h,mm}`,
    adapted from the MIT-licensed Mori browser at commit b5b29c2e). That class implements `BrowserWindow` with no-op
    `CrestFindBar`/`LocationBar` and similar stubs. DevTools-undocked and PiP keep Views windows.
  - Each page's `WebContents::GetNativeView()` NSView (RenderWidgetHostViewCocoa with Chromium's normal GPU-process
    CALayer compositing, unchanged) is handed out by `-[CrestMacShell viewForPage:]` (`crest_chrome_host.mm`).
    `Apple/ChromiumNativePage.swift` reparents it into a SwiftUI `NSViewRepresentable` page card.
  - Extension popups, side panels and docked DevTools are also raw NSViews put into Crest containers.
  - The Swift↔C++ boundary is one ObjC protocol header (`Apple/CrestChromiumHost.h`: `CrestMacUI`, `CrestMacShell`)
    plus a C ABI engine contract (`CrestContracts/include/crest_engine*.h`). Commands travel as byte buffers to the
    .NET core.
  - About 100 Chromium files are patched to route Views-only UI to Crest instead: toasts, sad tab, the profile picker,
    infobars, the permission prompt factory, the translate bubble, login handler, autofill save prompts, Dock tile,
    notifications, context menu, drag and drop, webauthn sheet, NTP footer, `window.close()`, and others.
- **Crescent status:** Different architecture. Crescent keeps Chromium's **Views** UI and patches it directly (0004
  touches about 90 files under `chrome/browser/ui/views`, `tabs`, `toasts` and similar). This is valid and much cheaper
  for extension and Web Store parity.
- **Better?** For a SwiftUI-first product, yes. For Crescent, no wholesale switch: L effort, it re-implements every Views
  surface, and Crest's 3,670-line host patch shows the cost. The transferable lessons are A2 (narrow ABI and a separately
  built UI) and the "Views-only feature → own notice" pattern.
- **Adopt:** Only if Crescent ever wants native AppKit chrome. In that case, study Mori (MIT) directly, not Crest.
  **Effort L, value low (for now).**

### A2. Chromium built once, UI built separately against a header ABI
- **What:** CI builds the Swift UI framework (`CrestChromiumUIProduct`) on hosted `xcode-27` runners in about 60 minutes
  without Chromium. It compiles against `CrestChromiumHost.h` and the C contract only (`ci.yml` job `chromium-host`, plus
  `native_abi.c`/`engine_abi.cc` ABI checks). At runtime `chrome_exe_main_mac.cc` `dlopen`s the UI framework and calls
  `crest_native_host_run`. Engine and UI meet only in the packaged bundle.
- **Crescent:** Missing. All Crescent UI is C++ inside `//crescent` and `chrome/browser/ui`, so every UI change is a
  Chromium compile.
- **Better because:** UI iteration doesn't touch the 6 GB out dir, and PR CI never needs a Chromium build. **Adopt (partial):**
  Crescent can't move its Views UI out. It can still keep non-UI logic (import parsers, model, Hub journal) in its
  portable `native/core` libraries, which are already built with CMake and tested separately. Keep the `//crescent`
  BUILD.gn smoke targets small. **Effort L for real decoupling; value med.**

### A3. Lazy engine start (startup)
- **What:** The launcher runs Crest's AppKit loop *before* loading `Chromium Framework`. `ChromiumRuntime.swift` queues
  engine commands and only `NSApp.stop`s into Chromium's `ChromeMain` when the first Chromium page or extension action
  needs it. A WebKit-only session never maps the 300+ MB framework. `chrome_browser_main_mac.mm` adds a
  `--crest-app-owned-host` mode: Chromium adopts the existing NSApp delegate, builds no main menu, and fires
  `applicationDidFinishLaunching` itself after the initial profile.
- **Crescent:** N/A (Chromium-only). There is an analog: Crescent already defers the macOS notification service.
  **Value low.** One idea worth keeping: Crest disables Chromium session restore and its own core restores windows, so
  there's no flash of Chromium-created windows. Crescent relies on Chromium session restore, which is fine for Views.

### A4. Page reports its own frame as its window
- **What:** `RenderWidgetHostViewMac::SetReportsViewAsWindow` (content patch) makes `outerWidth/outerHeight/screenX/Y`
  describe the page card, not the window with its sidebar. Crest found that some sites treat the size gap as docked
  DevTools and hide sign-in.
- **Crescent:** Same exposure with a wide Arc sidebar (Views). Unverified whether any site breaks. **Adopt:** Only if a
  site regression appears. It's a 2-file content patch (BSD files) and reimplementation is trivial.
  **Effort S, value low.**

---

## B. Privacy and Google-service changes (complete list)

Crest's stance (`ForkMaintenance.md`): "plain Chromium" from Google's tarball, with no third-party patch set or domain
substitution, plus 14 ordered patches (`Patches/series`). Crescent applies **none** of these. Its only privacy-adjacent
changes are the no-built-in-AI gates in 0004: Glic, Lens, contextual tasks, composebox, AIM eligibility.

| # | Crest patch | What it changes (Chromium files) | Crescent |
|---|---|---|---|
| P1 | `google-request-allowlist` | Hook in `NetworkServiceNetworkDelegate` (OnBeforeURLRequest path, redirects included). It blocks any **browser-process** request to a Google registrable name (list of about 30: google, gstatic, gvt1, googleapis, doubleclick…, any public suffix) unless its traffic annotation is in a "directed" list (navigation, downloads, workers, devtools, DoH, cert fetch, about 50 IDs) or in a per-service {annotation, host} allowlist (update_client, extension_manifest_fetcher/crx_fetcher, content_hash_verification_job, crest_web_store_download). Renderer requests always pass. Fails closed with `ERR_BLOCKED_BY_CLIENT`. | missing |
| P2 | `component-updater-services` | `RegisterComponentsForUpdate` keeps only CRLSet, PKI metadata (CT logs, pins, Chrome Root Store) and FileTypePolicies. It drops Widevine, subresource filter, on-device head suggest, optimization hints, trust tokens, first-party sets, privacy-sandbox attestations, actor safety lists, SSL error assistant, origin trials, MEI preload, safety tips, crowd deny, hyphenation, dictation, IWA keys, zxcvbn, ScreenAI, commerce heuristics, TranslateKit, amount extraction, WASM TTS, captcha provider, platform runtime, AI embeddings, AIM eligibility and recovery. | missing (stock: all register) |
| P3 | `update-pings-off` | `update_checker.cc` sends no active-day/roll-call ping. `configurator_impl.cc` sets `pings_enabled_=false`. `manifest_fetch_data.cc` sets `ping_mode_=NO_PING`. | missing |
| P4 | `autofill-crowdsourcing-off` | `kAutofillServerCommunication` disabled by default, so no form signatures or votes go to content-autofill.googleapis.com. | missing |
| P5 | `gaia-list-accounts-off` | `GaiaCookieManagerService::TriggerListAccounts` is a no-op, so google.com cookies are never sent to /ListAccounts on cookie change. | missing |
| P6 | `network-time-off` (ungoogled) | `NetworkTimeTracker::AreTimeFetchesEnabled` returns false. | missing |
| P7 | `intranet-redirect-detector-off` (ungoogled) | Removes the detector's start in `chrome_browser_main.cc` (random-hostname DNS probes). `RedirectOrigin()` returns an empty GURL. | missing |
| P8 | `web-push-off` | `PushMessagingServiceImpl::SubscribeFromWorker` fails at once with SERVICE_NOT_AVAILABLE (no GCM registration or device identity). **Product trade-off:** breaks web push. | missing (and a product decision) |
| P9 | `privacy-defaults` | Pref defaults: `<a ping>` off; alternate error pages off; preloading `kDefault=kDisabled`; search suggest off; translate offer off; WebRTC `default_public_interface_only` (needed because Crest builds `enable_mdns=false`); address and card autofill off; password manager and auto sign-in off; `canMakePayment` off; Related Website Sets off; Safe Browsing off. Also treats **every** OTR profile as incognito for 3PC blocking (`cookie_settings_factory.cc`). | missing |
| P10 | `safe-browsing-reports-off` | Regardless of the pref: enhanced protection false, extended reporting false, download pings and File System Access write checks false, no ClientSideDetectionService, SCT auditing disabled. | missing |
| P11 | `certificate-transparency-enforced` (ungoogled) | `kCertificateTransparencyAskBeforeEnabling` enabled for non-Chrome-branded builds. **Stock Chromium does not enforce CT.** | missing (security gap) |
| P12 | `manifest-v2-extensions` (ungoogled) | `ShouldDisableLegacyExtensions()` returns false. Removes the MV2 unpacked warning and the developerPrivate deprecation flag. | missing (157 disables MV2) |
| P13 | `content-filter` | Native adblock (adblock-rust in the .NET core). URLLoaderFactory interception in `WillCreateURLLoaderFactory`, scriptlets via the `js_injection` component at document start, and cosmetic rules as renderer user style sheets. | missing; plan.json wants a built-in blocker |
| P14 | (in `native-host`) | `chrome_browser_field_trials.cc` feature overrides when hosted: FedCM off, HTTPS-First balanced/incognito/dialog off, Lens overlay/standalone off, SCContentSharingPicker on. Also: no extension in private windows (`extension_util.cc`); per-bundle keychain item; Chrome Root Store distrust backport (emSign ECC Root CA-G3). | partial (Lens off in 0004) |

Build-argument privacy (`source.lock.json buildArguments`): `google_api_key=""`, client id and secret empty,
`use_official_google_api_keys=false`, `enable_reporting=false`, `enable_mdns=false`, `enable_service_discovery=false`,
`enable_remoting=false`, `enable_hangout_services_extension=false`, `enable_updater=false`, `enable_widevine=false`,
`disable_fieldtrial_testing_config=true`. Crescent's `tools/chromium-args.gn` sets **none** of these.

They also document what is *already* off in a non-branded build and re-verified at each milestone (ForkMaintenance.md):
metrics and crash upload, variations seed, domain reliability, RLZ, sign-in and sync, Optimization Guide and on-device
AI, translate, Privacy Sandbox ad APIs, the hangout extension.

### B1. Fail-closed Google request allowlist keyed on traffic annotations (P1)
- **How it works:** About 40 lines of Chromium-file patch call `network::crest::BlocksRequest(request, url)`. The policy
  compares `request.traffic_annotation().unique_id_hash_code` against compile-time `StringLiteralToHash` arrays and
  checks the loader's process id (`URLLoader::ForRequest(request)->GetProcessId() != kBrowserProcessId` means a renderer,
  which is allowed). Milestone process: diff `tools/traffic_annotation/summary/annotations.xml`, classify new IDs, then
  capture a NetLog over startup, 10 idle minutes, a Web Store install, an extension update and some page loads. Every
  non-page host must be on the list.
- **Better because:** It doesn't hunt for each Google feature. New upstream background traffic is blocked by default and
  shows up in review. It complements P2–P10 and catches what they miss.
- **Adopt:** Write our own `crescent_request_policy.{h,cc}` in `//services/network` (BSD-style header, our code). Add the
  hook in `network_service_network_delegate.cc` (the Chromium file, so a small patch). Allowlist: component updater
  hosts, extension update, Web Store CRX, plus anything Crescent keeps (Safe Browsing if we license a key). Add a
  `tools/chromium-netlog-audit.py` that diffs annotations.xml between pins. Also log blocked requests at VLOG(1).
  **Effort M, value high.**

### B2. Trim component updater (P2) + update pings (P3)
- **Adopt:** Reimplement `RegisterComponentsForUpdate` keeping CRLSet, `MaybeRegisterPKIMetadataComponent` (required for
  CT freshness; see B5) and FileTypePolicies. Decide on Widevine (see D1). Remove ping fields in the three files.
  Chromium-only edits. **Effort S, value high.**

### B3. Privacy defaults + Safe Browsing reporting off (P4, P5, P6, P7, P9, P10)
- **Crescent status:** Stock. Today Crescent has Safe Browsing on by default **with no API key**, so list updates fail
  (no protection) while users believe they are protected. Download-protection pings and CSD reports are still wired.
- **Adopt:** Pick our own defaults. Arc users expect search suggestions from *our* omnibox; Crescent uses Chromium's
  omnibox, so maybe keep `kSearchSuggestEnabled` on and point it at our default provider. One product decision is needed:
  password manager and autofill (Arc used Chromium's). Crest turns them off because its prompts need Views, but Crescent
  *has* Views, so keep them. The rest are clear wins: `<a ping>`, alternate error pages, preloading, Related Website Sets,
  `canMakePayment`, ListAccounts, network time, intranet detector, autofill crowdsourcing, SB reports, SCT auditing.
  Network time and intranet detector: each change records its actual source; anything adapted from ungoogled-chromium carries its BSD-3 notice. **Effort S, value high.**

### B4. WebRTC IP policy and mDNS
- `default_public_interface_only` plus `enable_mdns=false` hides local IPs without mDNS ICE candidates. Crescent keeps
  Chromium's default (mDNS obfuscation), which is acceptable. **Value low.**

### B5. Enforce Certificate Transparency (P11)
- **Crescent:** Not enforced (non-branded default). This is a real security regression versus Chrome and Arc.
  **Adopt:** Flip `kCertificateTransparencyAskBeforeEnabling` (record the actual source; anything adapted from ungoogled-chromium carries its BSD-3 notice). Keep the PKI metadata component
  updating. Note Crest's warning: enforcement stops 70 days after the built-in log list date unless the component
  updates, so the release cadence must stay under that window or the component must update.
  **Effort S, value high.**

### B6. Keep MV2 extensions (P12)
- **Crescent:** Chromium 157 disables MV2 (`ShouldDisableLegacyExtensions()==true` unless testing). Arc (156) users
  importing uBlock Origin (MV2) and older extensions will see them disabled. Crescent's extension import marks
  "legacy" entries for review (implementation-status), but nothing keeps them working.
- **Adopt:** the extensions-manifestv2 behavior (record the actual source; anything adapted from ungoogled-chromium's patch carries its BSD-3 notice). Expect it to get harder each milestone as upstream
  deletes MV2 code. Track it as a scheduled-to-expire capability. **Effort S, value high (Arc import parity).**

### B7. One place for feature overrides (P14 pattern)
- **What:** Crest overrides features centrally in `ChromeBrowserFieldTrials::SetUpFeatureControllingFieldTrials`
  through `variations::FeatureOverrides`, gated by its switch. It doesn't edit `BASE_FEATURE` definitions across
  components.
- **Crescent:** The no-AI work edits feature definitions and gates in many files (`glic_enabling.cc`, `lens_features.cc`,
  `contextual_tasks/public/features.cc`, `composebox_fieldtrial.cc`, `aim_eligibility_service.cc`,
  `omnibox_next_features.cc`…). Each edit is a separate rebase conflict point.
- **Adopt:** Move every "feature X off/on" decision into one Crescent function called from
  `chrome_browser_field_trials.cc`, or from a `//crescent` hook it calls. Keep code edits only where a gate isn't a
  feature. **Effort S, value med (rebase cost).**

### B8. Per-bundle OSCrypt keychain item ("Safe Storage")
- **What:** `keychain_password_mac.mm` gives each bundle ID its own service name ("Crest Safe Storage", "Crest Review
  Safe Storage"…) and never the shared "Chromium Safe Storage". The reasons: a keychain item's ACL trusts the signer that
  created it, and a profile dir does not namespace it, so differently signed builds trigger login-password prompts.
  **Hard lesson they record:** renaming the item later rotates the OSCrypt key. Stale `protection.macs.*_encrypted_hash`
  validators then reset tracked prefs, `extensions.settings` among them, which silently uninstalls every extension
  (happened in their 0.6.96).
- **Crescent:** Missing. 0002 only sets `CrProductDirName`. Crescent dev, QA and future release builds all use
  "Chromium Safe Storage", shared with any other Chromium on the Mac. QA runs use the mock keychain, so this is untested.
- **Adopt now, before any public release** (later is a destructive migration): derive the service name from the bundle ID
  (`org.crescent.browser` → "Crescent Safe Storage"; `.qa`/`.dev` get their own). Reimplement: it's a small function in
  a Chromium file. **Effort S, value high (and time-critical).**

### B9. Native-messaging fallback to Chrome's registrations
- **What:** In `launch_context_posix.cc`, when no manifest exists in the browser's own NativeMessagingHosts, look in
  `~/Library/Application Support/Google/Chrome/NativeMessagingHosts`, then the global Chrome one. Chromium still
  validates the manifest and `allowed_origins`.
- **Why it matters:** 1Password, Apple Passwords (iCloud Passwords), Bitwarden desktop and Claude register only for Chrome.
  Apple's helper also checks the browser identity, which needs the `com.apple.developer.web-browser.public-key-credential`
  entitlement plus Apple approval (see H5).
- **Crescent:** Missing (research notes "native messaging" as untested). Arc itself registers its own dir, so imported
  users may lose their password-manager bridge. **Adopt:** About 20 lines in a Chromium file. Also consider Arc's
  directory as a third fallback for migrators. **Effort S, value high.**

### B10. Private window semantics
- Crest: every OTR profile blocks 3PCs like incognito, and no user extension runs in private windows. Crescent uses
  Chromium's incognito unchanged, which is fine. **Value low.**

---

## C. Extensions and Chrome Web Store

### C1. Web Store install path
- **What:** An isolated-world script, injected only on `chromewebstore.google.com` main frames in regular profiles,
  relabels the store button ("Add to Crest"/"Remove from Crest"), works across store languages by markup rather than
  text, and passes the click through the listing URL fragment (the host installs only the ID the URL names).
  `crest_engine_store.cc` downloads the CRX3 from the update URL (`?response=redirect&...&x=id%3D<id>%26installsource%3Dondemand%26uc`)
  cookie-less, retries with Space cookies on 401/403 (private and trusted-tester items), then runs Chromium's
  `CrxInstaller` once per selected Space, each with its own signature check. It has a custom traffic annotation
  `crest_web_store_download`. Install review uses Chromium's permission warnings and withholding.
- **Crescent:** Have (stock Chromium Views Web Store flow; Store install passed in QA10). **Learn:** If Crescent adds
  "install into several Spaces/Profiles", reuse one CRX download and run one CrxInstaller per profile. Also note the
  cookie-less first attempt. **Effort M, value low-med.**

### C2. Extension UI presentation
- Popups go in a **borderless child NSWindow, not NSPopover**: on macOS 27 the popover's material tints extension
  rendering, so the popup is a clear layer-backed container with 12 pt corners, auto-resize following the document,
  and dismissal on outside click, Esc, move or resize. `chrome.action.openPopup()` is anchored to the pinned tile or the
  pointer. Side panels are cards beside the page through `SidePanelService` and `CreateSidePanelHost`. Tab groups from
  `chrome.tabs.group` become folders. `chrome.commands` are matched after app shortcuts. Missing extension dirs are
  "unavailable", not broken.
- **Crescent:** Views has all of these natively. **Learn only:** If Crescent ever replaces Views bubbles with AppKit,
  avoid NSPopover vibrancy over web content. **Value low.**

---

## D. Dual engine, DRM, codecs

### D1. Widevine absent; protected-media handoff to WebKit
- **What:** Built with `enable_widevine=false`, and the component updater never fetches Google's CDM. Their reason:
  Chromium's unsigned module fails on most services, because Widevine VMP needs Google-issued signing. The patch adds
  `KeySystemConfigSelector::WebLocalFrameDelegate::KeySystemUnavailable` (blink). On `kUnsupportedKeySystem` the
  renderer sends `frame.mojom CrestKeySystemUnavailable`, which goes through `RenderFrameHostImpl` to
  `WebContentsObserver` and then the core. The core intent `ProtectedMediaUnavailable` moves the page to WebKit
  (FairPlay) after before-unload checks, unless the user pinned an engine for the site. `ProtectedMediaService.cs` opens
  Netflix, Disney+, Max and Prime Video in WebKit from the start.
- **Crescent:** Missing. In 157, `enable_widevine` defaults to `is_chrome_branded`, so Crescent has **no Widevine**, and
  docs list "codecs/DRM" as an open gate. Crescent has no second engine.
- **Options:** (a) License Widevine through Google with VMP signing via castlabs EVS: real parity with Arc, L effort,
  plus legal and contract work. (b) Crest-style fallback: reimplement the key-system-unavailable signal (blink and content
  edits, BSD files, about 60 lines) and open protected-video sites in a WKWebView window or tab. FairPlay works in
  WKWebView. You get no extensions there, but it's honest. M–L effort. (c) "Open in Safari" infobar on the same signal:
  S effort. **Value high (Netflix-class sites are table stakes).**

### D2. Proprietary codecs
- **What:** `proprietary_codecs=true`, `ffmpeg_branding="Chrome"`, `enable_mse_mpeg2ts_stream_parser=true`.
- **Crescent:** **Missing.** I checked `build/config/features.gni`: `proprietary_codecs = is_chrome_branded || …`, and
  `chromium-args.gn` doesn't set it, so Crescent cannot play H.264, AAC or MP4. Many sites will be broken: X/Twitter
  video, news sites, some HLS-over-MSE players.
- **Adopt:** Add the two args. A rebuild is needed. Review H.264/AAC patent-licensing posture (common practice for
  Chromium forks, but an owner decision). **Effort S, value high.**

### D3. Engine switching semantics
- Pages opened by another page stay on the opener's engine. A site engine rule moves pages only after the core validates
  and completes before-unload. Cancelling leaves everything unchanged. Relevant only if Crescent adds a WKWebView
  fallback (D1b). **Value low otherwise.**

---

## E. Process model, memory, discard

### E1. Who unloads tabs
- **What:** Crest stops Chromium from discarding its pages: `TabLifecycleUnit::CanDiscard` returns false when
  `crest::KeepsPageResident`, because a discard swaps the WebContents. The core's `ReportMemoryPressure` (.NET) unloads
  off-screen pages oldest-hidden-first, as many as the platform's per-level budget allows. It skips pages running media
  (playing, paused PiP, capture), Keep-Loaded tabs, agent-held tabs, and pages that never showed a document (popups keep
  their opener). Beforeunload handlers run silently first. Crest also patches `performance_manager/freezing/freezer.cc`
  to never freeze a media page, PiP included. The process model is unchanged: site-per-process and the normal sandbox,
  with no `--renderer-process-limit`.
- **Crescent:** Uses Chromium's discard for stashed pins (0004), which is correct for Views because WebContents swap is
  handled in-tree. **Learn:** Two cheap guards. (1) Don't let the freezer or memory saver freeze or discard a page with
  paused PiP or an active capture; verify Chromium's own heuristics cover "paused PiP". (2) Never discard a page that
  hasn't committed a document yet (popup/opener breakage). **Effort S, value med.**

### E2. DCHECKs and debug cost in dev builds
- **What:** Crest notes that in this revision `is_debug=false` still enables DCHECKs in non-official builds. I confirmed
  `dcheck_always_on = (build_with_chromium && !is_official_build) || …` in Crescent's tree. Crest's dev preset sets
  `dcheck_always_on=false` and `enable_expensive_dchecks=false`, and keeps DCHECK builds separate for diagnosis. It also
  warns not to benchmark dev builds, and that native AX inspection (CUA!) turns on full screen-reader mode and moves
  Speedometer.
- **Crescent:** Dev builds run with DCHECKs (that's how QA14 caught an "ordering DCHECK", so they're useful).
  **Adopt:** Keep DCHECKs in QA builds, and add a separate perf/benchmark preset (F7). When measuring, remember that CUA
  forces AX, which affects performance. **Effort S, value med.**

---

## F. Fork maintenance, rebasing, disk

### F1. Source from the official lite tarball, not a gclient checkout (biggest disk win)
- **What:** `prepare-chromium.py` downloads `chromium-<ver>-lite.tar.xz` (sha256 pinned from the published `.hashes`
  manifest) and safely extracts it into `src.partial`, then renames it. It evaluates the archive's own `DEPS` with
  `{host_os: mac, host_cpu: arm64, checkout_mac, checkout_arm64, non_git_source: True}`. It fetches **only four GCS
  deps** (llvm-build, rust-toolchain, llvm-libclang, node/mac_arm64) by their DEPS sha256, and **five CIPD packages** by
  pinned instance digest (cpython3, esbuild, typescript, angle-metal shaders, go). It builds `gn` from source. It needs
  no depot_tools, no git and no hooks. The content-addressed `downloads/` cache is reused across versions. Source is
  "roughly 13 GB" expanded, and preparation requires 50 GiB free.
- **Crescent:** gclient `--no-history`, `checkout_configuration=small`. Measured now: `.cache/chromium/src` = **35 GB**,
  of which 3.3 GB is `.git` dirs, **3.8 GB `third_party/swift-toolchain` (iOS-only:
  `_can_use_hermetic_swift = build_with_chromium && is_ios` in `build/toolchain/apple/toolchain.gni`)**, 1.4 GB
  `blink/web_tests`, 655 MB `third_party/depot_tools`, 470 MB webpagereplay. Fresh sync needs 75 GiB. **The volume has
  8.3 GiB free right now (99% full), below Crescent's own 16/17 GiB build floors.**
- **Better because:** About 20 GB less source, a smaller free-space floor, no git or gclient failure modes (the
  "interrupted dependency checkout" Crescent hit), and the update path is mechanical.
- **Adopt:**
  1. **Immediate (S):** Delete `third_party/swift-toolchain` and add `custom_deps = {"src/third_party/swift-toolchain": None}`
     to `.gclient` so it never returns. That's 3.8 GB back. Verify with `gn gen` and an incremental `ninja chrome`.
  2. **Next (M):** Write `tools/prepare-chromium-tarball.py`, our own implementation of the same recipe: tarball plus
     `.hashes`, a DEPS evaluator for gcs/cipd deps, and a CIPD instance-digest download URL
     (`chrome-infra-packages.appspot.com/dl/<pkg>/+/<instanceid>`). Put the pin in
     `tools/chromium-target.json` (archive sha256, dep list, CIPD digests). Crescent's patches currently use
     `git apply` and `git diff` (export tool). Switch to `patch --fuzz=0` application, and generate exports by diffing
     against a pristine extracted copy (or `git init` the extracted tree once and commit it as the baseline, which is
     cheap and has no history). Keep the existing staging and manifest tools.
  - **Effort S (step 1) / M (step 2), value high.**

### F2. Patch series: one concern per patch, reason header, fuzz 0, per-file before/after hashes
- **What:**
  - `Patches/series` is ordered. Each patch starts with a `# Crest: …` reason header and must change each file once.
    Several patches may change the same file, and each later patch applies to the earlier result.
  - `host-inputs.json` records sha256 `before` (pristine) and `after` (all patches) for each of the 131 touched files.
  - `apply-chromium-host.py` classifies each file as before or after, applies the pending sections in a temp scratch
    copy with `patch --fuzz=0`, and verifies `after` hashes before copying into the tree. A file matching neither hash
    stops the run ("changed Chromium input").
  - `restore_host_base` reverses an old host by applying the sections reversed (`patch -R`) before applying a new one,
    and refuses local edits.
  - Overlay (new files only) is copied with fresh mtimes so Ninja relinks correctly. Overlay files removed from the repo
    are deleted from the tree only if unmodified.
- **Crescent:** 5 patches. **0004 is a 7,219-line catch-all over 126 files**, regenerated from `git diff` by
  `export-chromium-patches.py`, with stacked diffs for files shared with 0001/0002. **0005 is an 81,899-line git binary
  patch of icons.** Applied with `git apply --check`, all-or-nothing.
- **Better because:** On a milestone rebase you see *which feature* broke (e.g. `stash-lifecycle`, `keyboard-parity`,
  `no-ai`), can drop or rewrite one concern, and the hash ledger proves the tree is exactly reviewed state.
  Crescent's single 0004 hides that. (Crest still has one 3,670-line `native-host.patch`; their privacy items are the
  well-split part.)
- **Adopt:** Add `chromium/patches/series` and a `chromium/patches/owners.json` mapping file → patch (feature). Teach
  `export-chromium-patches.py` to emit one patch per feature from that map. Files touched by two features get stacked
  diffs, which the tool already supports for 0001/0002. Add a `# Crescent: <reason>` header to each patch. Record
  before/after hashes in `chromium/patches/inputs.json` and verify them in `apply-chromium-patches.py`.
  **Effort M, value high.**

### F3. Keep binary branding out of patches
- **What:** Crest leaves Chromium's built product name and icons intact inside the engine. Packaging
  (`package-chromium-host.py`) injects `Crest.icns`, sets `CFBundleIconFile/Name`, rewrites `*.lproj/InfoPlist.strings`
  `*UsageDescription` (so camera, mic and location prompts name the product), localizes helper display names
  ("Crest Helper (Renderer)") without changing bundle or executable names, removes the Alerts helper (it would appear
  in Notification Center as "Chromium"), and strips `NSAppleScriptEnabled` and `OSAScriptingDefinition` so Sparkle's
  quit Apple Event works.
- **Crescent:** 0005 (82k-line binary patch) and 0003 (3.7k-line strings patch). Crescent shows Chromium's own WebUI
  (settings), so the strings patch is legitimately needed.
- **Adopt:** Move icon and asset files into the staged overlay (`stage-chromium.py` already hash-tracks copies; extend
  it to copy `chromium/assets/theme/**` over `chrome/app/theme/chromium/**` with a before-hash check). Alternatively,
  install them at packaging time like Crest. This removes the largest patch from every rebase. Also adopt the
  usage-description rewrite (or patch the GRD strings) so TCC prompts don't say "Chromium". **Effort S, value med.**

### F4. Engine key + prebuilt engine artifact
- **What:** `chromium_engine.py` hashes every engine input: source lock, host-inputs, Patches/, Overlay/, the host
  header, contract headers, and the prepare, apply, configure and build scripts. That gives a key and a tag
  `chromium-engine-<key16>`. `publish-chromium-engine.py` publishes only when the tree has exactly this branch's patch
  output and overlay, uses the pinned performance args, and `ninja -n chrome` reports "no work to do". It zips
  `Chromium.app` (ditto), adds a sha256 and a provenance JSON, uploads to a *draft* release, then flips it public. It never
  overwrites a published key. Release jobs (`chromium-engine.yml`, reusable) look for the key and build only on a miss.
  The signing job then downloads and verifies the engine and never reads a mutable build dir.
- **Crescent:** `chromium_build_manifest.py` binds a local package to inputs and outputs, which is a good local
  consistency check, but there is no published artifact.
- **Adopt:** Extend Crescent's manifest into an "engine key" and publish built `Crescent Browser.app` zips to a private
  release or storage by key. QA installs and release signing then consume artifacts, not `.cache/chromium/src/out`.
  Because Crescent's UI is in-engine, the key changes on every UI change. That's still useful for release reproducibility
  and to let a second machine QA without building. **Effort M, value med-high.**

### F5. Automated upstream tracking (Stable/Mac), update PRs, guarded auto-release
- **What:**
  - `chromium.yml` runs every 6 h. It queries chromiumdash `fetch_releases?channel=Stable&platform=Mac` and picks the
    newest patch on the pinned milestone. Milestones need `--allow-major`, or `automaticMajorUpdates` in `fork.json`.
  - `candidate_lock` fetches the new tarball's `.hashes`, reads DEPS from inside the archive (src, dawn,
    devtools-frontend), re-resolves changed CIPD versions to SHA-256 digests via the pRPC `ResolveVersion`, and pins the
    new PGO profile named in `chrome/build/mac-arm.pgo.txt`.
  - It refreshes host hashes only if every hunk applies with fuzz 0, restores lock and hashes on failure, builds the
    performance preset, and smoke-tests.
  - It publishes the engine *before* pushing the branch, opens one PR per release (it waits while one is open, and a
    closed PR stays closed), bumps the patch version and appends a release note.
  - With `CHROMIUM_AUTO_RELEASE`, it squash-merges with `--match-head-commit` and dispatches the Development release.
  - The engine runner is self-hosted with the label `crest-chromium` and has **no pull_request trigger**
    ("never run untrusted PR code on this persistent personal Mac").
- **Crescent:** Manual pin and `checkout-chromium.py`. No upstream watcher.
- **Better because:** Chrome Stable ships security fixes roughly weekly. Without automation a fork falls behind, and Arc
  itself was criticized for engine lag.
- **Adopt:** Start with an S version: a scheduled job (hosted, no secrets) that compares the chromiumdash Stable Mac
  version to `chromium-target.json` and opens an issue. Then build an M–L "update candidate" script: new lock, apply
  patches fuzz 0, build, smoke. That needs a build machine with disk, which ties back to F1. Follow Crescent's own
  CLAUDE/AGENTS rule: no public-PR triggers on a personal Mac runner. **Effort S→L, value high.**

### F6. Workspace hygiene: per-recipe source dirs, pruning, adoption, locks
- **What:** The workspace is `~/Dev/CrestChromium/{sources/<prepKey20>/src, downloads, profiles, tools, runner}`. There
  is one dir per preparation key, so an update gets a new dir and keeps the last working engine. Before preparing an
  update, it **prunes every other prepared source except the current and the candidate** (at most two trees).
  `adopt` moves an existing build into the workspace with a same-volume `rename` (no copy) and leaves a compat symlink.
  It refuses while ninja, clang or rustc are running. There's an flock workspace lock, `src.partial` must be inspected
  before resuming, and a 15 GiB reserve kill-switch stops only its own ninja process group.
- **Crescent:** Similar disk guard and output lock, with a single checkout. **Adopt:** When F1/F5 land, use the
  two-trees-max pruning rule and same-volume rename. **Effort S, value med.**

### F7. Performance preset (official + ThinLTO + PGO) with pinned inputs
- **What:** `performanceBuildArguments`: `is_official_build=true`, `use_thin_lto=true`,
  `thin_lto_enable_optimizations=true`, `use_lld=true`, `chrome_pgo_phase=2` with a pinned mac-arm `.profdata` (name
  plus sha256, downloaded from `gs://chromium-optimization-profiles/pgo_profiles`), `v8_enable_builtins_optimization=true`,
  `symbol_level=1`, `enable_dsyms=false`, `is_component_build=false`. `configure-chromium.py` verifies SDK version 26.5
  (pinned; Crest symlinks it under `out/…/xcode_links/crest/` because Chromium treats SDK inputs as build outputs, and V8
  metagen copies only `xcode_links`) and the PGO checksum. It rewrites only lock-owned GN args, keeps a contributor's
  extra args, and restores args.gn if `gn gen` fails. The "reuse equivalent absolute paths" check avoids a full rebuild
  when the PGO path text alone changes. The dev preset is non-component with ld64, PCH off and DCHECKs off.
- **Crescent:** Component dev build only (`chromium-args.gn`), with `symbol_level=0`, which docs call unsuitable for
  shipping or benchmarks. No release preset exists.
- **Adopt:** Add `tools/chromium-args.release.gn` and a `--configuration release` switch. Pin the PGO profile name and
  sha256 in `chromium-target.json` and verify it. **Caveat:** an official ThinLTO link of Chrome Framework on a 16 GiB-RAM
  host is risky (Crest uses `CHROMIUM_BUILD_JOBS` 4 by default and "allow additional time and memory"). Consider
  `use_thin_lto=false` with PGO as a first release, or a bigger build machine. **Effort M, value high (release).**

### F8. Apple-linker unwind patches and the component-build warning
- **What:** For the non-component dev preset with ld64, two tiny GN patches (`framework-apple-unwind`,
  `v8-generator-apple-unwind`) add `-Wl,-no_compact_unwind -Wl,-keep_dwarf_unwind`. The reason: the mixed
  C++/ObjC/Rust build has four personality routines, and compact unwind has three slots. Crest also says not to enable
  component builds with the prebuilt Rust std (allocator symbol issues, `build/rust/std/BUILD.gn`).
- **Crescent:** Component build works today (522 dylibs). The pain points were Launch Services slow validation and
  Downloads TCC denial, which Crescent solved by bundling dylibs. **Learn:** If Crescent moves dev builds to
  non-component (closer to release, one framework to sign), expect this unwind issue with ld64, or use `use_lld=true`.
  These are BSD-file GN edits, trivial to rewrite. **Effort S, value low-med.**

### F9. Smoke tests that run the *signed* package
- **What:** `check_renders_page` runs headless with a throwaway profile and `--use-mock-keychain`, loads
  `data:text/html,<script>document.title='crest-'+(6*7)</script>` with `--dump-dom`, and waits for `<title>crest-42`.
  It kills its own process group because macOS helpers keep pipes open. `require_package_renders_pages` clones the
  *signed distribution package* with ditto, removes the host markers, gives it a `.package-probe` bundle ID, re-signs
  only the outer app (so the real signed helpers run), and runs the same check. It catches hardened-runtime and JIT
  entitlement mistakes "that pass everything unsigned". `require_helper_entitlements` asserts that exactly the
  Renderer, GPU and Aperitif helpers carry `com.apple.security.cs.allow-jit`.
- **Crescent:** Has CDP runtime smoke tests on dev builds, but no signed-package probe (no signed builds yet).
  **Adopt:** Add a signed-package probe as a hard gate in the future installer builder. **Effort S, value high (when signing).**

---

## G. Release, signing, notarization, updates

### G1. Signing a Chromium bundle for notarization
- **What (`package-chromium-host.py --distribution`):**
  - It APFS-clones `Chromium.app` (`cp -cR`) and embeds the UI framework, `CrestCore.Native.dylib`, Sparkle.framework,
    a Dock tile plugin and an agent helper.
  - It signs **innermost first**: loose Mach-O files first, then bundles by depth (.app, .framework, .xpc, .appex,
    .plugin, .bundle), then the app. Every signature uses `--options runtime --timestamp`. JIT goes only to helper kinds
    flagged in `ENGINE_HELPER_KINDS`, and packaging **refuses any unknown helper kind** (157 added "Aperitif" helpers),
    following `chrome/installer/mac/signing/parts.py`.
  - App entitlements are Chromium's device entitlements (`audio-input`, `camera`, `bluetooth`, `usb`, `print`,
    `location`, `photos-library`) overlaid with the product's (from a Developer ID Xcode export, which resolves
    CloudKit, push and keychain groups).
  - It rejects ad-hoc signatures, because keychain trust must survive rebuilds.
- **Crescent:** `package-macos-dev.py` signs ad-hoc with `--deep`-style loops. `release.yml` *verifies*
  notarized artifacts, but there's no builder (docs/releases.md).
- **Adopt:** Write a Crescent `package-macos-release.py`: non-component input; innermost-first signing; hardened runtime
  plus timestamp; JIT only for renderer and GPU-family helpers; an allowlist of helper names derived from
  `chrome/installer/mac/signing/parts.py`; refuse unknown helpers; then the F9 probe. Chromium's own
  `chrome/installer/mac/signing/` (BSD) is an alternative base. **Effort M, value high.**

### G2. Notarize, staple, DMG, attestation
- **What (release.yml):** A temporary keychain with a random password and partition list, restored and deleted in
  `trap`. The profile name is asserted. The identity is selected by Team ID. Then `notarytool submit --wait` on the app
  zip, staple and validate, and `spctl --assess`. Next a DMG from a staging dir (with an /Applications symlink) via
  `diskutil image create from --format ULFO`, codesign the DMG, notarize, staple and `spctl --type open`. Then
  `actions/attest` build provenance, a sha256 file, and a dSYM zip.
- **Crescent:** Gate checks exist (`release/contract.json`, `release_gate_test.py`). The producing builder is missing.
  **Adopt:** Write the builder steps ourselves, matching Crescent's existing `release-installers` artifact contract.
  **Effort M, value high.**

### G3. Sparkle 2 auto-update with per-channel appcasts
- **What:**
  - Sparkle 2.9.5 is downloaded with a pinned sha256.
  - `generate_appcast` gets the EdDSA key piped on stdin, `--download-url-prefix` pointing at the GitHub release,
    `--channel` for non-stable channels, `--embed-release-notes` and `--maximum-versions`. The appcast must contain the
    exact asset URL.
  - Appcasts live on a workflow-owned `updates` branch, served via raw.githubusercontent:
    `appcast.xml`, `appcast-development.xml`, `appcast-experimental.xml`, plus `-webkit` twins.
  - The feed advances **only after** assets are uploaded and digest-verified.
  - Build numbers are epoch plus run number, raised above every build in published appcasts so Sparkle ordering never
    regresses. Rollback means publishing a newer build with old pins, never reusing an engine artifact or lowering the
    build number.
  - Channels: Stable (tag), Nightly (daily, only if the commit changed, deduplicated against the appcast), Development
    (PR merge to main, building the merge commit, never PR code), Experimental (branch dispatch).
  - A release-note catalog (`Documentation/ReleaseNotes.json`) with per-channel cursors stored on the updates branch
    survives rebases.
  - The bundle's `NSAppleScriptEnabled` is removed so Sparkle relaunch quit works (F3).
- **Crescent:** Missing ("not an in-browser automatic updater… remain separate release work"). Chromium's own
  `enable_updater` needs an Omaha server, which is heavy.
- **Adopt:** Sparkle 2 (MIT) embedded in the Chromium app bundle, driven from a Crescent menu item and settings. It must
  be signed in G1 order (Sparkle's XPC services and Autoupdate helper). Watch for the AppleScript quit issue. Host the
  appcast on the landing site or GitHub. Crescent's landing repo already reads releases.
  **Effort M, value high.**

### G4. CI split and trust boundaries
- **What:** Hosted runners run core tests, contract tests, Swift format and the UI framework build. The self-hosted
  engine Mac only runs trusted dispatch, schedule or main. The `production` environment holds 7 secrets.
  `pull_request_target` (closed+merged) builds the *merge commit*. Releases are serialized via a concurrency group.
- **Crescent:** `ci.yml` (core only) and `release.yml` (verify-and-draft). This matches the principles already in
  Crescent's docs. **Value med.** Adopt the "engine Mac never takes PR triggers" rule and the merge-commit-only publishing.

### G5. Entitlements for passkeys and password helpers
- **What:** Passkeys go straight to the macOS system sheet (iCloud Keychain and every provider, Touch ID) when the
  browser holds `com.apple.developer.web-browser.public-key-credential`. Patches in `webauthn/*` find the NSWindow
  without a `views::Widget`, default creation to iCloud Keychain, and fall back to Chromium's mechanism list (QR, USB)
  when the sheet finds nothing.
  `isUserVerifyingPlatformAuthenticatorAvailable()` answers yes when the Mac can keep passkeys. Apple's Passwords
  native-messaging helper also checks this identity.
- **Crescent:** Views Chromium already has the iCloud Keychain authenticator path when the entitlement is present, as
  Chrome does. The missing piece is the **managed entitlement and its provisioning profile from Apple** for
  `org.crescent.browser`. **Adopt:** Request it early (Apple approval takes time). Then B9 works with Apple Passwords.
  **Effort S (paperwork) + verify, value high.**

---

## Ranked top 10 for Crescent

| Rank | Item | Why | Effort | Value |
|---|---|---|---|---|
| 1 | **Disk: drop iOS-only `third_party/swift-toolchain` now (3.8 GB), then move to lite-tarball source prep** (F1) | Volume is at 8.3 GiB free, below our own 16/17 GiB build floor. Tarball source is about 13 GB vs our 35 GB checkout, with no gclient or git failure modes. | S then M | high |
| 2 | **`proprietary_codecs=true` + `ffmpeg_branding="Chrome"`** (D2) | Crescent can't play H.264/AAC/MP4 today (confirmed GN default). | S (rebuild) | high |
| 3 | **Per-bundle "Crescent Safe Storage" keychain item** (B8) | Must land before any public build. Renaming later silently wipes extensions and passwords. | S | high |
| 4 | **Privacy patch set: CT enforcement, component-updater trim, pings off, privacy defaults, SB reports off, network-time and intranet detector off, `disable_fieldtrial_testing_config=true`, API-key args** (B2, B3, B5, build args) | CT is a security gap vs Chrome. fieldtrial testing config currently force-enables experiments in our builds. Mostly Chromium-only small edits; ungoogled (BSD) sources exist for several. | S–M | high |
| 5 | **Split 0004 into per-feature patches with `series`, reason headers, fuzz-0 apply and before/after hashes; move icons out of the 82k-line binary patch** (F2, F3, B7) | Milestone rebases become per-feature, and the tree is provably the reviewed state. | M | high |
| 6 | **Keep MV2 extensions working** (B6) | Arc (156) imports with uBlock Origin MV2 etc. break on 157 without it. | S | high |
| 7 | **Release builder: performance preset (official, PGO, ThinLTO or not) + innermost-first hardened signing with helper allowlist + notarize/staple/DMG + signed-package render probe** (F7, G1, G2, F9) | Fills the gap `docs/releases.md` names. Crest's helper-JIT and probe gates prevent the classic "signed build crashes every page" failure. | M | high |
| 8 | **Sparkle 2 updates with per-channel EdDSA appcasts and monotonic build numbers** (G3) | No updater exists. Security fixes need to reach users. | M | high |
| 9 | **Fail-closed Google request allowlist on traffic annotations + per-milestone NetLog review** (B1) | Catches new background Google traffic automatically. It's a strong privacy guarantee Arc never had. | M | high |
| 10 | **Native-messaging fallback to Chrome's registrations + apply for the web-browser public-key-credential entitlement** (B9, G5); **DRM plan: key-system-unavailable signal to a WKWebView/Safari fallback, or a Widevine license** (D1) | Password managers (1Password, Apple Passwords) and Netflix-class sites are daily-driver must-haves for Arc migrants. | S / M–L | high |

Also worth scheduling: a Stable/Mac upstream watcher job (F5, S to start), and media-page freeze/discard guards (E1, S).
