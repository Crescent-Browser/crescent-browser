# Crest vs Crescent: security and privacy scan

Crest source: `crescent-browser/Crest` (MPL-2.0, read-only). Crescent source: `new-arc`.
Paths below are relative to those roots. Nothing was built or run. No secrets were seen. The only
key-like value is the public Sparkle EdDSA key in `CrestMac/Configuration/Crest-Info.plist`
(`SUPublicEDKey`), which is meant to be public.

Adoption rule for every item: reimplement it in Crescent's Chromium tree (`chromium/patches`,
`chromium/crescent`) from the Chromium sources and this description. Do not copy Crest code.
Crest's own credits say several of its Chromium patches are adapted from ungoogled-chromium
(BSD-3-Clause). If we use ungoogled-chromium directly, keep its license notice.

Legend: Effort S (under 2 days), M (under 2 weeks), L (more). Value high, med or low.

---

## 1. Fail-closed allowlist for the browser's own requests to Google

- **What Crest does:** The network service blocks every request the browser process makes to a
  Google-operated host (google.*, gstatic, googleapis, gvt1, doubleclick, youtube and so on, under
  any public suffix), redirects included, with `ERR_BLOCKED_BY_CLIENT`. Exceptions: renderer
  requests (pages, workers, extensions); traffic annotations for things the user or a page
  directs (navigation, downloads, DevTools, DNS-over-HTTPS, certificate fetching and others); and a
  short list of annotation+host pairs for services it keeps (component updater, extension
  updates, Web Store downloads). Requests that Chromium adds in a new version are blocked until
  someone reviews them. Every milestone has a written review step: diff
  `tools/traffic_annotation/summary/annotations.xml`, read each new annotation's semantics, then
  capture a NetLog over startup, ten idle minutes, a Web Store install and an extension update.
- **How:** `CrestEngines/Chromium/Patches/google-request-allowlist.patch` adds a hook in
  `services/network/network_service_network_delegate.cc`. The policy is in
  `CrestEngines/Chromium/Overlay/services/network/crest_request_policy.cc` (`kDirected`,
  `kServices`, `kGoogleNames`, `IsGoogleHost` via `registry_controlled_domains`). The procedure is
  in `CrestEngines/Chromium/ForkMaintenance.md`, sections "Browser requests to Google" and "Crest's
  patches".
- **Crescent status:** **Missing.** `chromium/patches/0001`–`0005` touch UI, sessions, bookmarks,
  quarantine and the AI kill switches (glic, lens, contextual_tasks, aim_eligibility), but nothing
  in `services/network`, `component_updater` or `safe_browsing` (checked by grepping the `+++`
  lines of every patch). `tools/chromium-args.gn` is a development config with no privacy flags.
- **Why it's better:** A non-branded Chromium without API keys still makes background calls to
  Google: component update checks, GCM check-in, network time, `/ListAccounts`, optimization
  hints, origin trials and others. Turning off individual features misses whatever the next
  milestone adds. An allowlist on annotation and host fails safe, and the review step makes each
  upgrade examine new requests.
- **How to adopt:** Write our own `crescent_request_policy.{h,cc}` under `services/network` and call
  it from `NetworkServiceNetworkDelegate::OnBeforeURLRequest`. Use `URLLoader::ForRequest` to check
  the process ID (allow renderers) and `request.traffic_annotation().unique_id_hash_code` against
  our own lists. Build the lists from `annotations.xml` in our pinned 157 tree. Add the review
  checklist to `docs/chromium-build.md`. Pair it with item 7 (automated NetLog check).
- **Effort:** M. **Value:** high.

## 2. Turn off specific background services that send data to Google

- **What Crest does:** Small, targeted patches:
  - No active-day or roll-call counters and no install/update event pings in component and
    extension update checks (`update-pings-off.patch`: `update_checker.cc`,
    `configurator_impl.cc`, `manifest_fetch_data.cc`).
  - No network-time queries (`network-time-off.patch`).
  - No `/ListAccounts` call carrying google.com cookies each time those cookies change
    (`gaia-list-accounts-off.patch`).
  - No intranet redirect detector probes of random hostnames (`intranet-redirect-detector-off.patch`).
  - No Autofill form signatures or votes uploaded (`autofill-crowdsourcing-off.patch`).
  - `PushManager.subscribe()` fails at once, so no GCM device identity is created (`web-push-off.patch`).
  - Safe Browsing never sends reports: no download pings, extended reporting, enhanced protection,
    client-side phishing detection or SCT auditing, whatever the setting
    (`safe-browsing-reports-off.patch`).
  - The component updater registers only the CRLSet, PKI metadata (CT logs, pins, root store) and
    file-type policies (`component-updater-services.patch` on `registration.cc`).
- **Crescent status:** **Missing.** None of these files is patched. Crescent inherits upstream
  Chromium defaults.
- **Why it's better:** Each patch removes a specific identifier or data flow, and the reason is in
  the patch header. Without item 1 these flows reach Google whenever they work without keys.
  With item 1 they are still worth having as defense in depth and to avoid wasted retries.
- **How to adopt:** One small patch per concern in `chromium/patches`, each with a header stating
  what it stops. Decide on web push separately: turning it off breaks web-app notifications.
  Arc users may expect push for PWAs (approved scope), so the alternative is a documented opt-in.
  Keep Widevine as a product decision; Crest drops it only because it has WebKit to fall back on.
- **Effort:** S–M. **Value:** high.

## 3. Enforce Certificate Transparency and keep the trust components current

- **What Crest does:** Turns `kCertificateTransparencyAskBeforeEnabling` on by default. Upstream
  Chromium enforces CT only in Google Chrome builds. Crest keeps the CRLSet and the PKI metadata
  component (CT log list, pins, Chrome Root Store) updating through the component updater, because
  Chromium stops enforcing CT 70 days after the built-in log list's date. It also backports
  upstream root-store distrust changes, hunk for hunk, when the pinned source lacks them.
- **How:** `Patches/certificate-transparency-enforced.patch` (`chrome/browser/browser_features.cc`),
  `Patches/component-updater-services.patch`, the `native-host.patch` hunks on
  `net/data/ssl/chrome_root_store/*`, and the "Certificate trust" section of `ForkMaintenance.md`.
- **Crescent status:** **Missing.** `is_chrome_branded = false` and there is no CT patch, so Crescent
  does not enforce CT. Whether the component updater runs in Crescent's builds is unverified.
- **Why it's better:** CT is a main defense against misissued certificates. A rebranded Chromium
  quietly loses it.
- **How to adopt:** Patch the feature default. Make sure `RegisterCRLSetComponent` and
  `MaybeRegisterPKIMetadataComponent` stay registered and on the item 1 allowlist
  (`update_client` → update.googleapis.com, dl.google.com, gvt1.com). Add a test that
  `SystemNetworkContextManager::IsCertificateTransparencyEnabled()` is true in a packaged build.
  Track Chrome Root Store distrust changes at each milestone.
- **Effort:** S. **Value:** high.

## 4. Privacy-preserving default preferences, and a truthful Safe Browsing state

- **What Crest does:** Changes only the starting values of these prefs; a user's choice still wins.
  - `<a ping>` (hyperlink auditing) off.
  - Preloading `kDisabled`.
  - Alternate error pages off.
  - Search suggestions off.
  - Offer to translate off.
  - WebRTC IP policy `default_public_interface_only`, because the build has no mDNS.
  - Autofill addresses and cards off.
  - Chromium password saving and auto sign-in off; it defers to the system or user's password
    manager.
  - `canMakePayment` off.
  - Related Website Sets off.
  - Safe Browsing off. Crest has no API key, so leaving it on would show protection that is not
    working.

  The patch also makes every off-the-record profile block third-party cookies (see item 12).
- **How:** `Patches/privacy-defaults.patch` (files listed in the patch header).
- **Crescent status:** **Missing.** Upstream defaults apply. `chromium/crescent/settings_view.cc:1374`
  exposes `kSearchSuggestEnabled` with the upstream default (on). Safe Browsing is upstream-on, but
  without a Google API key its list updates cannot work. The settings strings in
  `chromium/patches/0003-crescent-product-strings.patch` still describe Standard protection.
- **Why it's better:** Users who expect privacy get safe defaults without visiting settings. Showing
  Safe Browsing as on when it cannot update is a false security claim.
- **How to adopt:** Make a defaults patch with our own choices. Decide password-manager policy for
  Arc parity (Arc kept Chromium's password manager, so we may keep it). For Safe Browsing, choose
  one: (a) get a commercial threat-intel source (Google Web Risk or similar) and allowlist only the
  list-update annotation; or (b) default it off, say so honestly in settings, and keep the local
  `FileTypePolicies` download warnings.
- **Effort:** S. **Value:** high.

## 5. Keychain Safe Storage item named per bundle ID, and frozen

- **What Crest does:** Patches `components/os_crypt/common/keychain_password_mac.mm` so each bundle
  ID gets its own keychain item (product "Crest Safe Storage", review builds "Crest Review Safe
  Storage", other bundles "Crest <suffix> Safe Storage"). It never falls back to "Chromium Safe
  Storage". The comment explains why the names are frozen once shipped: the OSCrypt key encrypts
  every profile's `Secure Preferences` validators (`protection.macs.*`,
  `super_encrypted_hash`). Renaming the item rotates the key, `PrefHashStoreImpl` resets the
  enforced tracked prefs, and `extensions.settings` is reset, which silently uninstalls every
  extension. This happened to Crest once (0.6.96).
- **How:** `CrestEngines/Chromium/Patches/native-host.patch`, the hunk on `keychain_password_mac.mm`
  (`CrestKeychainName`). The profile-adoption logic that retires encrypted validators is described
  in `CrestEngines/Chromium/README.md`.
- **Crescent status:** **Missing.** `chromium/patches/0002-macos-crescent-brand-and-data-directory.patch`
  changes `BRANDING` and `CrProductDirName` only. No patch mentions keychain or os_crypt. Crescent
  therefore uses "Chromium Safe Storage" / "Chromium". That item is shared with any stock or
  ungoogled Chromium on the Mac, and with every Crescent dev and QA identity
  (`org.crescent.browser.dev`, `.qa`, `.qa.next20`, …). `docs/implementation-status.md` (around line
  415) says QA used the mock keychain and that "production Keychain behavior remain[s] unverified".
- **Why it's better:** It isolates Crescent's cookie and password encryption key from other
  Chromium builds. It avoids login-password prompts when differently signed builds open the same
  item's ACL. It also avoids a migration that would destroy data later. This choice must be made
  before the first public release.
- **How to adopt:** Patch `KeychainPassword::GetServiceName/GetAccountName` to derive names from
  `base::apple::BaseBundleID()`: "Crescent Safe Storage" for `org.crescent.browser`, and distinct
  names for `.dev` and `.qa`. Write down that the names must never be renamed. Add a packaged-build
  check that reads the service name. Make the equivalent decision for the Linux libsecret
  application name.
- **Effort:** S. **Value:** high.

## 6. Signed in-app updates (Sparkle EdDSA)

- **What Crest does:**
  - Sparkle 2 with `SUPublicEDKey`, `SURequireSignedFeed=true` and
    `SUVerifyUpdateBeforeExtraction=true`, plus hourly automatic checks.
  - A unit test asserts these Info.plist keys and the official feed URL
    (`CrestTests/BrowserSoftwareUpdateTests.swift`).
  - The release workflow downloads a pinned Sparkle version and checks its SHA-256. It signs the
    appcast with the EdDSA key, which comes from a secret in the `production` environment and is
    piped on stdin. It checks that each appcast URL points to this release's asset.
  - Appcasts live on a separate `updates` branch that only the workflow writes, and each advances
    in one commit with its release-note cursor.
  - Build numbers never decrease. Rollback means shipping a newer build with the old pins.
  - Separate stable, development and experimental channels.
- **How:** `CrestMac/Configuration/Crest-Info.plist`, `.github/workflows/release.yml` (step "Publish
  signed Sparkle appcast", around lines 575–700), `Scripts/Tests/test_direct_distribution_contract.py`
  and `test_release_workflow.py`, and `ForkMaintenance.md` (rollback rules).
- **Crescent status:** **Missing.** `docs/releases.md` says: "This mechanism downloads installers;
  it is not an in-browser automatic updater. Browser update signing, feed format, rollback
  protection, and updater integration remain separate release work."
- **Why it's better:** A browser without signed automatic updates leaves users exposed to every
  Chromium security fix it hasn't delivered. EdDSA-signed feed and archive, verified before
  extraction, protects against a compromised host or feed. Monotonic build numbers prevent
  downgrade.
- **How to adopt:** Integrate Sparkle 2 into the Chromium mac app: link the framework, add the
  Info.plist keys through `chrome/app/app-Info.plist`, and start it from a `chromium/crescent`
  startup hook. Consider WinSparkle (EdDSA) for Windows and signed repositories or AppImage
  signatures for Linux. Keep the EdDSA private key in the protected release environment only.
  Extend `tools/release/verify.py` to verify the appcast signature and the asset URL. Add a plist
  contract test like Crest's.
- **Effort:** M (macOS), L (all platforms). **Value:** high.

## 7. Automated egress check, plus a written telemetry policy

- **What Crest does:** `ForkMaintenance.md` lists what is already off in a Chromium build and is
  checked again at each milestone: metrics and crash upload, the variations seed, domain
  reliability, RLZ, sign-in and sync, the Optimization Guide and on-device AI, the Privacy Sandbox
  ad APIs, and the hangout services extension. It requires a NetLog review per milestone. The
  privacy manifest declares no tracking and no collected data
  (`CrestShared/Resources/PrivacyInfo.xcprivacy`). Privacy tests cover favicon fetching:
  `CrestTests/BrowserFaviconPrivacyTests.swift` checks that the fallback fetch sends no URL
  credentials, cookies or referrers, and that capture keeps the Space's cookie scope across
  redirects.
- **Crescent status:** **Partial.** `tools/chromium-no-ai-smoke.mjs` is a good model: it checks
  that AI settings keys, NTP keys and component IDs stay off, even with forced feature flags. But
  there is no network-egress check and no written telemetry or "what leaves the device" policy.
  `AGENTS.md` covers sync scope ("Cookies and site storage never sync") only.
- **Why it's better:** Privacy claims become testable and survive upgrades.
- **How to adopt:** Add `tools/chromium-egress-smoke.mjs`. Launch the QA build with a temporary
  profile and `--log-net-log`, stay idle for N minutes, open a few local pages, then parse the NetLog
  and fail on any browser-process host outside the allowlist from item 1. Add
  `docs/privacy.md` listing every outbound service, why it exists and what it sends. Run the check
  at each Chromium bump.
- **Effort:** M. **Value:** high.

## 8. Release packaging contract: entitlements, helpers, provenance

- **What Crest does:**
  - After export, the release job asserts the exact entitlements (application identifier,
    `aps-environment`, iCloud container, `keychain-access-groups`) and fails if `app-sandbox`
    appears.
  - Signs with `--options runtime --timestamp`. Only renderer and GPU helpers get
    `com.apple.security.cs.allow-jit`, mirroring Chromium's `chrome/installer/mac/signing/parts.py`.
    Packaging refuses any helper app whose type is not known (`ENGINE_HELPER_KINDS`), so a new
    Chromium helper cannot ship with the wrong entitlements.
  - Distribution packaging runs the signed package's own helpers and refuses one that cannot load
    a page.
  - Verifies the prebuilt engine against its `.sha256`. Engine artifacts are keyed by a hash of
    every engine input, and a published release is never replaced.
  - Notarizes and staples the app and the DMG, and runs `spctl` on both.
  - Generates a build-provenance attestation for the DMG with `actions/attest`, and publishes a
    SHA-256 checksum file.
- **How:** `.github/workflows/release.yml` (around lines 380–480),
  `Scripts/control-plane/package-chromium-host.py` (`sign_for_distribution`,
  `require_helper_entitlements`), `Scripts/control-plane/chromium_engine.py` (`ENGINE_HELPER_KINDS`,
  `engine_key`), and `Scripts/Tests/test_direct_distribution_contract.py`.
- **Crescent status:** **Partial.**
  - Present: `tools/release/verify.py` checks stapling, `spctl`, identity, team, version and
    architecture. `release.yml` pins actions by SHA, uses `persist-credentials: false`, accepts only
    a trusted same-repo main run, refuses to overwrite a release, and uses the `browser-release`
    environment.
  - Missing: entitlement and hardened-runtime assertions, per-helper entitlement policy, the
    unknown-helper refusal, a signed-package smoke load, and an attestation step. The production
    builder does not exist yet; `tools/package-macos-dev.py` signs ad hoc.
- **Why it's better:** It catches wrong entitlements, such as a stray
  `disable-library-validation` or JIT on every helper, before users get them. Provenance lets
  users and mirrors verify the build source.
- **How to adopt:** In our future production packager, sign each helper with an explicit
  per-type entitlement map and refuse unknown helper names. In `verify.py`, read
  `codesign -d --entitlements` for the app and every helper and compare with
  `release/contract.json`; require the runtime flag (`codesign -dv` shows `flags=0x10000(runtime)`).
  Add `actions/attest` to the builder.
- **Effort:** S–M. **Value:** med-high.

## 9. Repository security hygiene

- **What Crest does:**
  - `SECURITY.md` asks for private reports through GitHub and lists in-scope boundaries: Space
    isolation, engine profiles, Keychain, extension install and native messaging, update
    signatures, archive import, external navigation, sync.
  - `.github/CODEOWNERS`.
  - `.github/dependabot.yml`, monthly and grouped, for GitHub Actions and npm.
  - `codeql.yml` (Swift; manual trigger only) and `actionlint.yaml`.
  - All actions pinned to SHAs with version comments, and least-privilege `permissions:` per job.
  - `Scripts/check-public-source.py` inspects the Git index and rejects signing material (`.p12`,
    `.p8`, `.mobileprovision`, `.provisionprofile`, `.csr`), `.env*`, machine-local editor state,
    and private assistant-instruction files.
  - `Scripts/validate-cache-hygiene.sh`.
  - The self-hosted Chromium runner has no pull-request trigger ("never run untrusted
    pull-request code on this persistent personal Mac").
  - Contribution checks for DCO and AI usage declaration (`contribution.yml`).
- **Crescent status:** **Partial.** Actions are pinned by SHA with least-privilege permissions, and
  `docs/releases.md` warns against personal-machine PR runners. Missing: `SECURITY.md`,
  `CODEOWNERS`, Dependabot, any static analysis, and an index-level check. `.gitignore` covers
  `.env`, `*.pem` and `*.key` but not `.p12`, `.p8` or provisioning profiles, and does not run as
  a check.
- **Why it's better:** It is the minimum for a public open-source browser. The index check matters
  here because the workspace rules require keeping signing material and private context out of
  commits; a check enforces that at commit time.
- **How to adopt:** Add `SECURITY.md` with our own boundaries (Profile/Space isolation, import
  parser sandbox, update signatures, extension import, external links). Add `CODEOWNERS` and a
  Dependabot config for `github-actions` and npm (`packages/hub`). Add
  `tools/check-public-source.py`, run in `ci.yml`, that rejects signing suffixes, `.env*`,
  editor/assistant state and `build/`/`output/` artifacts in the index. Consider CodeQL for the
  C++ core and Hub JavaScript only; Chromium itself is too large.
- **Effort:** S. **Value:** med.

## 10. Optional per-Space isolation, and Space lock

- **What Crest does:**
  - Every persistent Space owns its own engine profile (a WebKit data store or a Chromium profile):
    cookies, cache, sessions, Crest Passwords, permissions, content blocking, extensions, history
    and sync records. Deleting a Space is coordinated across website data, credentials, sync
    tombstones and window restoration.
  - A Space can be locked behind Touch ID or the password (`LAContext`), and relocks when Crest goes
    to the background.
  - Locked Spaces: incoming links from other apps never open there (they go to a Quick Window on an
    unlocked Space, or nowhere); extensions are not listed; password import skips them; permission
    lookups answer Ask; agents cannot reach them.
- **How:** `Documentation/ARCHITECTURE.md` ("Space isolation", "Credentials and privacy"),
  `CrestShared/Features/Settings/BrowserSpaceSettingsSections/{Models/BrowserSpaceLockMethod.swift,
  Components/BrowserSpaceAccessPolicySection.swift}`,
  `CrestCore/src/CrestCore/Application/Device/Queries/RouteExternalLink.cs`,
  `CrestCore/src/CrestCore/Domain/SitePermissions/SitePermissionLedger.cs`,
  `CrestTests/BrowserSpaceAccessTests.swift` (`testDeniedAuthenticationNeverUnlocksAPrivateSpace`).
- **Crescent status:** **Partial, by design.** Profiles are isolated Chromium profiles, and
  two-Profile isolation probes pass. Spaces live inside a Profile and share its cookies, storage,
  permissions and passwords (`chromium/crescent/workspace_registry.h`). That matches Arc. There is
  no Space lock.
- **Why it's better:** Users get Space-level separation of accounts, for example work and personal
  Google sessions, without managing Profiles. A lock protects sensitive Spaces on a shared or
  unattended Mac.
- **How to adopt:** Offer "Isolated Space" as an option that creates a hidden dedicated Chromium
  Profile and binds it to the Space. That reuses Crescent's existing per-Profile isolation and
  window hand-off (`profile_handoff.cc`). A Space lock is a separate, smaller feature: gate showing
  the Space on `LAContext` (macOS) or the platform equivalent, relock on app deactivate, and make
  link routing, the command bar and Library skip locked Spaces.
- **Effort:** L (isolated Spaces), M (lock). **Value:** med.

## 11. Passkeys in the system keychain

- **What Crest does:** Declares Apple's `com.apple.developer.web-browser.public-key-credential`
  entitlement. Defaults Chromium's WebAuthn to iCloud Keychain, skipping the staged-rollout gate.
  Makes the system passkey sheet attach to the right window. Asks for system passkey consent at
  the first foreground HTTPS page, only when the system decision is undetermined.
- **How:** `CrestMac/Configuration/Crest.entitlements`; `native-host.patch` hunks on
  `chrome/browser/webauthn/chrome_authenticator_request_delegate.cc` and
  `chrome_web_authentication_delegate.cc`; `Documentation/ARCHITECTURE.md` ("Credentials and
  privacy").
- **Crescent status:** **Missing / unverified.** There are no entitlements files and no WebAuthn
  patches. Crescent uses normal Views windows, so Crest's NSWindow fix does not apply. Chromium's
  iCloud Keychain support still needs the browser entitlement (approval from Apple).
- **Why it's better:** Passkeys stay in the OS-protected, synced store instead of a browser-only
  store, matching what users get in Safari and Chrome.
- **How to adopt:** Apply to Apple for the browser entitlement. Add it to the production
  entitlements. Patch `ShouldCreateInICloudKeychain` (or its 157 equivalent) to default to iCloud
  Keychain. Test with the hybrid flow and with iCloud Keychain off.
- **Effort:** M (most of it is the Apple approval wait). **Value:** med.

## 12. Private windows: a separate off-the-record profile per window

- **What Crest does:** Each private window gets its own off-the-record profile
  (`Crest::Private::*` OTR IDs allowed to open browser windows). Third-party cookies are blocked in
  every OTR profile, not only the primary incognito one. Private windows are never restored, never
  receive links from other apps, never lock, and are invisible to agent tools.
- **How:** `native-host.patch` (hunk on `chrome/browser/profiles/profile.cc`
  `OTRProfileID::AllowsBrowserWindows`), `privacy-defaults.patch` (hunk on
  `cookie_settings_factory.cc`: `IsPrimaryOTRProfileWithRegularParent()` → `IsOffTheRecord()`),
  and `RouteExternalLink.cs`.
- **Crescent status:** **Partial.** Crescent uses Chromium incognito, where all incognito windows of
  a Profile share one session. Crescent features skip OTR correctly (`IsOffTheRecord()` checks in
  `archive_views.cc`, `folder_views.cc`, `live_folders.cc`, `command_bar.cc`, `library_views.cc`).
- **Why it's better:** Two private windows cannot link activity through shared cookies. If we ever
  create non-primary OTR profiles, the cookie fix prevents third-party cookies from being silently
  allowed in them.
- **How to adopt:** Only if the product wants per-window private sessions, like Arc's private
  windows. Then do both parts: allow windows for our own OTR IDs, and treat all OTR profiles as
  incognito in `CookieSettingsFactory`.
- **Effort:** M. **Value:** low-med.

## 13. Download safety beyond Chromium defaults

- **What Crest does:**
  - The core's `DownloadFilename.Safe` keeps only the last path component. It normalizes to NFC,
    strips C0/C1 controls, bidi overrides and isolates (U+202A–E, U+2066–9), zero-width characters
    and the BOM. It replaces `/ \ :`, trims edge dots and spaces, and caps the name at 240 UTF-8
    bytes while keeping the extension.
  - Risk reasons: `ExecutableOrInstaller` (prompts only for downloads the user did not start);
    `DeceptiveFilename` and `DangerousTypeMismatch` (prompt even when the user started the
    download).
  - Automatic downloads: the first is allowed, later ones ask. Quarantine xattrs carry the origin
    and data URLs.
- **How:** `CrestCore/src/CrestCore/Domain/Downloads/DownloadFilename.cs`,
  `CrestCore/src/CrestCore/Contracts/Downloads/DownloadRiskReason.cs`,
  `CrestMac/Infrastructure/Downloads/BrowserPlatformDownloadQuarantine.swift`,
  `SitePermission.AutomaticDownloads`.
- **Crescent status (at the study):** **Partial.** Crescent has Chromium's download pipeline,
  quarantine (fixed in QA58, `components/services/quarantine/quarantine_impl.cc` in patch 0004)
  and its dangerous-file-type checks. Chromium sanitizes the on-disk name; the Library's display
  was unverified. Also, without Safe Browsing
  (item 4), mismatch detection between server MIME type and extension is weaker.
- **Why it's better:** It closes RLO extension spoofing (`invoice‮fdp.exe`) in our own UI, and
  it warns on a mismatch between content type and extension even for downloads the user started.
- **How to adopt:** Add a filter in `library_views.cc` and the downloads popover so display names
  drop bidi-control and zero-width characters, and add a smoke test with an RLO filename. Consider
  adding a warning in `DownloadTargetDeterminer` when the MIME type and extension disagree and one
  of them is executable.
- **Effort:** S. **Value:** low-med.
- **Built (2026-11-22):** `crescent/download_names.h` (details in `docs/implementation-status.md`,
  "Deceptive download names"). The Library shows names without control or format characters,
  keeping the extension in view, and sorts media by extension. A type Chromium allows on a user
  gesture whose declared type contradicts it is marked dangerous; scripts served as text aren't.

## 14. Incoming links from other apps and outgoing scheme hand-off

- **What Crest does:**
  - Links handed in from other apps, the share extension or drops must be http/https with a host of
    1–1024 characters (`ExternalWebLink`). Local documents go through a separate
    `ExternalLocalDocument` check.
  - Navigations from pages use a scheme table: http, https, about, blob, data and extension schemes
    stay in the engine; `javascript:` is always blocked; `file:` is allowed only for loads Crest
    itself starts; any other scheme is handed to another app.
  - Handing off always prompts unless the user has made a choice for that origin + scheme in this
    Space, and a missing origin means do nothing.
  - Routing rules (Contains / Is Exactly on the normalized address) send incoming links to Spaces,
    never to locked, private or deleting Spaces.
- **How:** `CrestCore/src/CrestCore/Domain/ExternalNavigation/UrlScheme.cs`,
  `CrestCore/.../Contracts/.../ExternalWebLink` (query), `CrestMac/App/Shell/BrowserMacShell.swift`
  (`openExternal`), `CrestShared/Application/BrowserNavigation/BrowserExternalSchemeCoordinator.swift`,
  `CrestCore/.../Application/Device/Queries/RouteExternalLink.cs`, and
  `Documentation/LinkOpeningPolicy.md`.
- **Crescent status:** **Partial.** It inherits Chromium's AppController URL handling and
  `ExternalProtocolHandler` prompts (per origin and scheme, with "always allow"). Advanced routing
  is deferred ("All-tabs overview and advanced routing are later").
- **Why it's better:** The policy is explicit and testable, and other apps cannot steer the browser
  to local paths or odd schemes.
- **How to adopt:** When building routing, write the accept rule (http/https with a host) as a pure
  function with unit tests in `chromium/crescent`. Exclude private windows and any future locked
  Spaces. Keep Chromium's external-protocol prompt.
- **Effort:** S (when routing is built). **Value:** low-med.

## 15. Local IPC peer verification (agent helper model)

- **What Crest does:** The optional MCP helper `crest-browser` reaches the app over a Unix socket:
  - The socket lives at `~/Library/Application Support/Crest/Agents/<bundle-id>.sock` in a 0700
    directory and is itself 0600. Stale sockets are tracked by device and inode.
  - The app checks the peer's UID with `getpeereid`. It reads `LOCAL_PEERTOKEN` (the audit token)
    and requires the peer to satisfy the designated requirement of the helper bundled inside this
    app, at this exact path.
  - It then walks up to four ancestors to find the agent program. A program's identity counts only
    if its signature is valid and anchored in Apple. Interpreters (node, python, osascript and
    others) are identified by the client name they declare.
  - The user approves each program. Tools never touch private windows or locked Spaces, and
    destructive tools ask for confirmation.
- **How:** `CrestMac/Infrastructure/Agents/BrowserAgentPeer.swift`, `BrowserAgentListener.swift`,
  `CrestMac/App/Agents/BrowserAgentApprovals.swift`, `CrestAgentHelper/*`,
  `CrestAgents/AgentSocketLocation.swift`.
- **Crescent status:** **Not applicable for now.** The owner excluded built-in AI. Crescent's only
  process boundary of note is the Mojo utility parser, which is good (see "Crescent is ahead").
- **Why it's better:** If Crescent adds any local IPC (Hub daemon bridge, continuity helper, native
  messaging host), this is the right pattern: trust what macOS vouches for (audit token plus code
  requirement), not what the peer says about itself.
- **How to adopt:** For any future local socket or XPC: use owner-only permissions; check the audit
  token with `SecCodeCheckValidity` against a pinned requirement; require explicit user approval.
  Never expose `--remote-debugging-port` in production builds.
- **Effort:** M (when needed). **Value:** low now.

## 16. Credential storage details

- **What Crest does:**
  - Crest Passwords live in the data-protection keychain (`kSecUseDataProtectionKeychain`) under a
    team-scoped `keychain-access-groups`, with `kSecAttrAccessibleWhenUnlocked`. Each Space has its
    own service name (`<prefix>.space.<uuid>.credential`).
  - Reveal and export need device authentication.
  - Copied passwords go on a concealed, transient pasteboard that expires.
  - Messages from the page to the app are schema-checked and bound to the origin. A web view sharing
    the bridge is ignored.
  - Save prompts warn when the form is in a cross-origin frame.
  - Each Space can turn off suggestions, generation, save prompts and HTTP-auth reuse.
  - Chromium's own password saving is off by default (item 4).
- **How:** `CrestShared/Application/Credentials/Keychain/Policies/CredentialKeychainNamespace.swift`,
  `CrestShared/Infrastructure/Credentials/Keychain/SecurityCredentialKeychainStore+CredentialKeychainStoring.swift`,
  `CrestShared/Features/Credentials/BrowserCredentialChrome/Components/BrowserCredentialCrossOriginNotice.swift`,
  `CrestTests/BrowserCredentialClipboardTests.swift`, `CrestTests/BrowserCredentialMessageRoutingTests.swift`.
- **Crescent status:** **Partial.** Crescent uses Chromium's password manager per Profile,
  encrypted with the OSCrypt key from item 5. On macOS it requires OS re-authentication to reveal.
  Whether it marks copied passwords as concealed on macOS is unverified.
- **Why it's better:** Most of this is WebKit-specific. The parts that transfer are: per-Space
  scoping, if item 10 is adopted; a concealed and transient clipboard; and a data-protection
  keychain with an access group for any secrets Crescent itself owns (Hub/Cloud tokens).
- **How to adopt:** Store Crescent-owned secrets (future Hub pairing or Cloud tokens) in the
  data-protection keychain with an access group, never in prefs. Check what Chromium 157's
  password copy writes to the pasteboard (look for `org.nspasteboard.ConcealedType`).
- **Effort:** S. **Value:** low-med.

## 17. Smaller items

- **Code-sign-clone helper keeps the user data dir:** Crest's `native-host.patch` hunk on
  `chrome/browser/mac/code_sign_clone_manager.mm` passes `--user-data-dir` to the cleanup helper.
  Otherwise the helper "creates the default one". For Crescent QA runs with a temporary
  `--user-data-dir`, that means touching the real `~/Library/Application Support/Crescent`.
  **Missing.** S, low-med (QA isolation).
- **Content blocking:** Crest has a built-in filter (adblock-rust), keeps MV2 extensions loading
  (`manifest-v2-extensions.patch`), and puts content-filter user stylesheets out of the page's
  reach. Its prebuilt filter library is pinned by a digest over every file and rebuilt and
  compared in CI (`CrestCore/native/ContentFilter/README.md`, `.github/workflows/content-filter.yml`).
  **Missing in Crescent** (extensions only). Importing Arc users' uBlock Origin (MV2) depends on
  MV2 support. L, med.
- **Pinned toolchain digests:** Crest pins the Chromium source tarball SHA-256 and each CIPD package
  instance digest (`CrestEngines/Chromium/source.lock.json`), and checks the runner archive
  checksum. **Partial in Crescent:** git revision plus depot_tools revision pinned
  (`tools/chromium-target.json`), and DEPS pins the rest.
- **Isolated validation launches never read the real Keychain:**
  `LaunchScopedBrowserSafeStorage` returns nothing under `CREST_ISOLATED_SESSION`. **Have**
  (Crescent uses mock keychain, temporary profiles and separate QA bundle IDs).
- **Password import from other browsers:** Crest decrypts Chromium-family password databases with
  the source's Safe Storage secret (a keychain prompt), only after an explicit user action and never
  in isolated launches. It routes passwords to Spaces, skipping locked ones, and shows a
  merge/review before writing. Crescent now does this on request (owner decision 2026-11-16):
  an explicit opt-in in the import sheet, read-only, SQLite parsing inside the sandbox and
  decryption outside it (`chromium/crescent/login_import.h`). It imports no cookies. Unlike Crest
  it runs under the mock keychain in tests rather than refusing isolated launches.

## Crescent is ahead (do not regress)

- Untrusted import parsing runs in a sandboxed utility process
  (`chromium/crescent/browser_import_parser.mojom`, `[ServiceSandbox=kUtility]`). The parser gets
  bytes only, no paths, handles or keys. Crest parses imports in its in-process .NET core
  (`CrestCore/.../Portability/ImportFile.cs`, which checks size only).
- Source reads resist symlink and TOCTOU attacks: they walk from `/` with `openat(O_NOFOLLOW)`,
  require `fstat` to show a regular file, re-read on change, use a 64 MB per-file and 128 MB
  snapshot budget, check locks without taking them, and cap the number of Profiles
  (`chromium/crescent/browser_import_files.cc`).
- Extension import reinstalls from the Web Store. It never copies extension secrets, permissions or
  protected-pref hashes (`chromium/crescent/extension_import_plan.h`).
- Import diagnostics record counts only, never titles or URLs.
- The no-AI smoke test checks kill switches even when feature flags are forced.

---

## Ranked top 10

1. **Fail-closed allowlist for the browser's own requests to Google** (item 1), together with the
   targeted background-service patches (item 2). M. High.
2. **Enforce Certificate Transparency and keep the CRLSet, PKI metadata and root store updating**
   (item 3). S. High.
3. **Name the Safe Storage keychain item per bundle ID and freeze it before the first release**
   (item 5). S. High. Renaming after release silently uninstalls extensions.
4. **Signed in-app updates: Sparkle EdDSA, signed feed, verify before extraction, monotonic builds,
   a feed branch only the workflow writes, and a plist contract test** (item 6). M/L. High.
5. **Privacy-preserving defaults, and stop showing Safe Browsing as on when it cannot work**
   (item 4). S. High.
6. **Automated NetLog egress check plus `docs/privacy.md`** (item 7). M. High.
7. **Release packaging contract: entitlement assertions, per-helper JIT only, unknown-helper
   refusal, signed-package smoke load, `actions/attest`** (item 8). S–M. Med-high.
8. **Repository hygiene: `SECURITY.md` with scope, `CODEOWNERS`, Dependabot, and an index check for
   signing material, env files and private state** (item 9). S. Med.
9. **Optional isolated Spaces (hidden Profile per Space) and a Space lock that routing, Library and
   the command bar respect** (item 10). L/M. Med.
10. **Passkeys in iCloud Keychain through Apple's browser entitlement** (item 11). M. Med. A close
    runner-up is the code-sign-clone `--user-data-dir` fix (item 17), which is quick.
