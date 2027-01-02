# Application identifiers (DEC-IDS)

Decided by the owner on 2026-11-24, before any build was uploaded or released on any platform. Read this before you
create, rename or reference an app, extension, App Group, package or store identifier. `plan.json` carries the
decision as `DEC-IDS`.

## The rule

Every Crescent application identifier is the reverse of the domain we own, `crescentbrowser.com`, plus **one sibling
leaf per platform**:

```
com.crescentbrowser.<platform>[.<variant-or-extension>]
```

1. **Root `com.crescentbrowser`.** Never `org.crescent.*`: that is the reverse of `crescent.org`, which we do not own
   (assumed; the owner has not said otherwise). Never `com.crescent.*` either.
2. **Platforms are siblings.** `com.crescentbrowser.ios`, `.macos`, `.android` sit side by side. An identifier is never
   a child of another platform's identifier (no `…macos.ios`, no `…browser.ios`).
3. **Variants and extensions are children of their own platform's ID**: `com.crescentbrowser.macos.dev`,
   `com.crescentbrowser.macos.qa.<run>`, `com.crescentbrowser.ios.share`. An iOS app extension must be a dot-descendant
   of its app's ID, so this is also an Apple rule.
4. **Characters: lowercase `a-z0-9`, each dot-separated segment starting with a letter.** That is the only set valid on
   every platform at once. No hyphen (invalid on Android), no underscore (invalid for Apple bundle IDs and MSIX
   names), no capitals.
5. **IDs on different platforms do not have to match, and no store requires them to.** Do not try to unify them.
6. **Never reuse or recycle an ID** and never register one speculatively under another root.

## The identifiers

| What | Identifier | Where it lives |
| --- | --- | --- |
| iOS app | `com.crescentbrowser.ios` | `ios/project.yml`; App Store Connect record (Apple ID 6838622148, SKU `crescent-ios-002`); developer portal App ID |
| iOS Share extension | `com.crescentbrowser.ios.share` | `ios/project.yml`; developer portal App ID |
| iOS unit / UI tests | `com.crescentbrowser.ios.tests`, `.uitests` | `ios/project.yml` |
| iOS App Group | `group.com.crescentbrowser.ios` | `ios/CrescentMobile/Model/AppGroup.swift`, both `.entitlements` files; developer portal |
| iOS background refresh task | `com.crescentbrowser.ios.sync` | `ios/CrescentMobile/Sync/BackgroundSync.swift`, `Info.plist` (`BGTaskSchedulerPermittedIdentifiers`) |
| iOS other namespaces | `…ios.window` (scene activity), `…ios.device-key` (keychain service), `…ios.block.<list>` (content rule lists), `…ios.tests.<uuid>` (test keychain services) | `WindowState.swift`, `DeviceKey.swift`, `ContentBlocker.swift`, tests |
| macOS release | `com.crescentbrowser.macos` (name "Crescent Browser", `Crescent Browser.app`, data in `~/Library/Application Support/Crescent`) | `tools/release/build_release.py` (`PRODUCTION_ID`), `tools/release/verify.py`, `chromium/crescent/keychain_namespace.cc` (`kPrefix`) |
| macOS development build | `com.crescentbrowser.macos.dev` (helpers `…dev.helper`, `…dev.framework`); packaged copy named "Crescent Dev" (`Crescent Dev.app`), data in `Application Support/Crescent Dev` | `MAC_BUNDLE_ID` in `chromium/patches/0002-…patch`, `native/bootstrap/mac/*.plist.in` |
| macOS QA build | `com.crescentbrowser.macos.qa[.<run>]`; named "Crescent QA[ <suffix>]" (installed as `~/Applications/Crescent QA/Crescent QA.app`), data in `Application Support/Crescent QA[ <suffix>]` | `tools/package-macos-dev.py`, `tools/install-qa-app.py` |
| Android | `com.crescentbrowser.android` (`applicationId`) | Not created yet. Debug or internal variants are an `applicationIdSuffix` such as `.dev`, never another root. |
| Crescent Cloud sign-in (web client) | `com.crescentbrowser.accounts` (Apple Services ID) | Planned, not registered. See "Sign in with Apple for Crescent Cloud". |
| Windows development build | Name and data folder `Crescent Dev` (`%LOCALAPPDATA%\Crescent Dev\User Data`), AppUserModelID `CrescentBrowser.Dev`, ProgIDs `CrescDevHTM` and `CrescDevPDF`, link scheme `crescent-dev`, policies under `SOFTWARE\Policies\Crescent Dev`. It cannot be made the default browser: Windows registers a browser by its program's name, `chrome.exe`, so it would take Chrome's entry | `chrome/install_static/chromium_install_modes.h` and `components/policy/tools/generate_policy_source.py` in `chromium/patches/0020-windows.patch` |
| Windows release | Name and data folder `Crescent` (`%LOCALAPPDATA%\Crescent\User Data`), AppUserModelID `CrescentBrowser.Crescent`, ProgIDs `CrescentHTM` and `CrescentPDF`, link scheme `crescent` (registered by the installer), policies under `SOFTWARE\Policies\Crescent`, class IDs and sandbox SID prefix of its own. For one account only, and not to be made the default browser while the program is called `chrome.exe`. **Permanent once published** | `WINDOWS_RELEASE_IDENTITY` in `tools/release/ci_build.py` |
| Linux | Not decided | See "Not decided yet". |

**Registered in the Apple developer portal on 2026-11-24** (team `RKS6P2346W`): App ID `com.crescentbrowser.ios`
(explicit, App Groups enabled) and App Group `group.com.crescentbrowser.ios`. **Not registered**:
`com.crescentbrowser.ios.share` (Xcode's automatic signing creates it on the first signed build), the macOS IDs (a
Developer ID app needs no registered App ID unless a profile is needed), and the Services ID above. The earlier App ID
`org.crescent.browser.ios` also still exists, unused (see "Open items").

The iOS default-browser entitlement (`com.apple.developer.web-browser`) is requested per App ID, so it must be requested
for `com.crescentbrowser.ios`, and only after a TestFlight build meets Apple's checklist (issue #63).

## Why

The owner asked on 2026-11-24 whether `org.crescent.browser` (desktop) and `org.crescent.browser.ios` were the right
scheme for iOS, Android, macOS, Windows and Linux. Three read-only research passes (a survey of real products, a read of
each store's primary documentation, and an analysis of what a Chromium browser bakes into its ID) found:

- **The surveyed products use the reverse of a domain they own** (16 products: Firefox, Chrome, Edge, Brave, Vivaldi,
  Opera, DuckDuckGo, Arc, Dia, Orion, Zen, Signal, Bitwarden, 1Password, Tailscale, Obsidian; 14 have a mobile app).
  The exceptions are legacy IDs kept from an earlier company name, such as Bitwarden's `com.8bit`. Only Mozilla and
  Signal use `org.*`, and they own `.org` domains. Domain ownership was judged from company websites, not WHOIS.
- **None nests the mobile ID under the desktop ID.** Seven use siblings, for example Brave's `com.brave.ios.browser`
  next to `com.brave.Browser`, DuckDuckGo's `…mobile.ios` and `…macos.browser`, Tailscale's `…ipn.ios` and `…ipn.macos`.
- **Apple and Google Play do not check domain ownership**, so `org.crescent.*` would have been accepted there.
  **Flathub does**: an app ID must come from a domain the author controls, verified by a token served from that domain.
  `org.crescent.*` could never be a Flathub ID; `com.crescentbrowser.*` can.
- **No store requires IDs to match across platforms.** The only same-ID mechanism is Apple's universal purchase, which
  needs one App Store Connect record and does not apply to a Developer ID Mac app. Passkeys and associated domains are
  bound per platform (`apple-app-site-association` lists `TeamID.BundleID`; `assetlinks.json` lists package plus
  certificate).
- **Renaming is cheap before release and expensive after.** An iOS bundle ID cannot change once a build is uploaded, and
  the explicit App ID cannot be deleted after that. A Google Play `applicationId` is permanent. On macOS a new bundle ID
  is a different app: keychain prompts return, default-browser status and permissions reset, and an old app cannot
  update in place to a new-ID app without a bridging release.

Sources (primary): Apple `CFBundleIdentifier` documentation; Apple Developer Forums threads 123198 and 700818; App Store
Connect help, "Add platforms" and "App information"; `developer.android.com/build/configure-app-module`;
`docs.flathub.org/docs/for-app-authors/requirements` and `…/verification`; the D-Bus specification;
`learn.microsoft.com` package identity and AppUserModelID pages; the winget manifest schema.

## Constraints to remember

| Platform | Rule | Permanent? |
| --- | --- | --- |
| Apple | Characters `A-Za-z0-9-.`; first registered wins; no domain check. Extension IDs must be dot-descendants of the app ID. `group.*` App Group names are unique across all developers. | Locked at first build upload |
| Google Play | At least two segments, each starting with a letter, characters `[A-Za-z0-9_]`; unique; same signing certificate needed for updates. | Yes |
| Flathub | Reverse-DNS from a domain you control (token at `https://<domain>/.well-known/org.flathub.VerifiedApps.txt`); the ID must equal the AppStream `<id>`, the `.desktop` file name and the D-Bus name; 3 to 5 components. Fallback `io.github.<org>.<repo>`, with the hyphen in `Crescent-Browser` turned into an underscore. | Renames are resubmissions |
| Snap | Not reverse-DNS: 40 characters or fewer, lowercase, digits and hyphens. | Yes |
| Windows | MSIX package `Name` 3 to 50 characters `[A-Za-z0-9.-]`; AppUserModelID `Company.Product.…`; winget `Publisher.Package`. None is reverse-DNS. | Hard to change once published |

macOS specifics that depend on the bundle ID (all in `chromium/crescent/` and `tools/`): the Keychain item name table
(`NamesForBundle`: an ID that matches no row stops a fresh install at startup), the release gate that rejects any DMG not
exactly `com.crescentbrowser.macos`, helper and shortcut-copier signing identifiers derived from it, and per-ID
permissions. The user data directory is **not** tied to the ID, but only the release uses `Crescent` (set by `tools/release/ci_build.py`
for a release build). A raw development build and a packaged dev copy use `CrProductDirName=Crescent Dev` (patch 0002), a QA
copy `Crescent QA[ <suffix>]`, and a test build made by release CI `Crescent CI Test`, so no test copy shares the release's data
or its keychain item. The visible names follow the same rule: no development or QA copy is called "Crescent Browser" or named
`Crescent Browser.app` (`tools/package-macos-dev.py` refuses that output name).

## The domain behind the IDs

`crescentbrowser.com` is owned by the project. **Registrar: Namecheap. Authoritative DNS: Cloudflare** (the zone was
moved on 2026-11-14; the live nameservers are `boyd.ns.cloudflare.com` and `daisy.ns.cloudflare.com`, checked
2026-11-24). So DNS changes are made in Cloudflare, not in Namecheap; Namecheap only holds the registration and the
nameserver delegation. The landing site is served from GitHub Pages (`crescent-landing`); `accounts.crescentbrowser.com`
and `accounts-dev.crescentbrowser.com` are Cloudflare Worker custom domains (`crescent-cloud`). The mail records
(Google Workspace, Sender.net, SPF, DKIM, DMARC) are listed in `crescent-cloud/docs/setup-runbook.md` section 2.

The identifiers above need the domain in these places, none of them set up yet:

| Need | File or record | Served from |
| --- | --- | --- |
| Flathub verification (Linux, later) | `https://crescentbrowser.com/.well-known/org.flathub.VerifiedApps.txt` | landing site |
| iOS passkeys (`webcredentials`) | `https://crescentbrowser.com/.well-known/apple-app-site-association` listing `RKS6P2346W.com.crescentbrowser.ios`. Do not declare `applinks` (universal links): Apple's default-browser entitlement checklist forbids them for specific domains (issue #63). Whether `webcredentials` is allowed alongside the entitlement is unverified. | landing site |
| Android app links and passkeys | `https://crescentbrowser.com/.well-known/assetlinks.json` (package `com.crescentbrowser.android` plus the signing certificate SHA-256) | landing site |

GitHub Pages ignores directories that start with a dot unless the site has a `.nojekyll` file (unverified for this
site): check that the `.well-known` files actually return 200 after publishing.

## Sign in with Apple for Crescent Cloud (planned, nothing registered)

Crescent Cloud (`crescent-cloud` repo, `apps/accounts`) already contains the server half: `src/apple.ts` builds Apple's
ES256 client secret itself, `src/env.ts` reads `APPLE_SERVICE_ID`, `APPLE_TEAM_ID`, `APPLE_KEY_ID`,
`APPLE_PRIVATE_KEY` and `APPLE_APP_BUNDLE_ID`, and the Apple button stays hidden until all four of the first group are
set. Crescent Cloud itself ships after December 1 (plan.json DEC-SYNC-V1), so none of this blocks the first release.
It runs under the **same Apple Developer membership** (Individual, team `RKS6P2346W`): Apple user IDs are scoped to the
team and identifiers cannot move between teams, so a different team would make every Apple user re-link. Apple can later
convert the membership to an Organization and keep the team.

**The runbook needs one correction.** `crescent-cloud/docs/setup-runbook.md` (section 4, Apple) plans an App ID
`com.crescentbrowser.app` for "the future native client". The native client is the iOS app, so under DEC-IDS the
primary App ID is `com.crescentbrowser.ios`, and `APPLE_APP_BUNDLE_ID` is `com.crescentbrowser.ios`. Do not register
`com.crescentbrowser.app`. The Services ID in the runbook, `com.crescentbrowser.accounts`, already follows the rule.

| Step | What | Value |
| --- | --- | --- |
| 1 | Edit the App ID `com.crescentbrowser.ios` (registered 2026-11-24): enable **Sign in with Apple** as a primary App ID | App ID `com.crescentbrowser.ios` |
| 2 | Register a **Services ID** | `com.crescentbrowser.accounts` is `APPLE_SERVICE_ID`; domains `accounts.crescentbrowser.com` and `accounts-dev.crescentbrowser.com`; return URLs `https://accounts.crescentbrowser.com/api/auth/callback/apple` and the `accounts-dev` twin |
| 3 | Create a **Key** with Sign in with Apple, primary App ID `com.crescentbrowser.ios` | Key ID is `APPLE_KEY_ID`; Team ID `RKS6P2346W` is `APPLE_TEAM_ID`; the `.p8` file is `APPLE_PRIVATE_KEY` |
| 4 | Register **Sign in with Apple for Email Communication** | domain `crescentbrowser.com` and sender `accounts@crescentbrowser.com`; SPF, DKIM and DMARC already exist in Cloudflare |
| 5 | Set the Worker secrets on `accounts-dev` first, then production, and test on `accounts-dev` | Apple rejects `http` and `localhost` return URLs, so there is no local test |

Rules for whoever does it:

- **The `.p8` private key can be downloaded once.** It never goes into either repository, a chat message, a log or a
  screenshot. Hand it over through the secure secret prompt, store it in the password manager, and put it into the Worker
  with `wrangler secret put` (the runbook shows the pattern). The Team ID and Key ID are not secret.
- **Apple may ask to verify the domain** by serving a file under `/.well-known/` on `accounts.crescentbrowser.com`.
  Whether it still does is unverified; read the Services ID screen. The Worker runs first for every path
  (`run_worker_first = true`), so such a file must be added to the Worker's assets or routes.
- **Name and email arrive only on the first authorisation.** The Worker has to store them then. With "hide my email" the
  address is an `@privaterelay.appleid.com` relay, which only forwards mail from the registered sender (step 4).
- **Crescent Cloud never auto-links Apple by email**, like Microsoft, unless the owner decides otherwise.

What it changes for the iOS app, once Crescent Cloud sign-in is added to it:

- The **"Data Not Collected" App Privacy label stops being true** the day the app has an account: add Contact Info
  (name, email) and Identifiers (user ID), and publish again. Also add an iOS section to the privacy policy. Review notes
  need a demo account, and the "Sign-in required" box in App Review Information has to be ticked.
- App Store guideline 4.8 (login services): because Crescent Cloud also offers Google and Microsoft sign-in, the app must
  offer an equivalent login that limits data to name and email, can hide the email and does not track. Sign in with Apple
  meets that, so the Apple button is required in the app wherever the other two appear.
- Guideline 5.1.1(v): an app that lets people create an account must let them delete it inside the app, and deleting an
  Apple-linked account should revoke the Sign in with Apple token with Apple's `/auth/revoke` endpoint. The privacy
  policy currently says deletion is by email to `admin@crescentbrowser.com`, which is not enough for the app.
- Android and the web use Apple's web flow with the Services ID. Only the iOS app uses the native flow and the extra
  token audience `APPLE_APP_BUNDLE_ID`.

## Adding a platform, a variant or an extension

1. Pick the leaf from the rule above and add a row to the table in this file in the same change.
2. Register it where it must exist: Apple developer portal (App ID, and App Group if shared), Google Play Console,
   Flathub or Partner Center. Register early; Apple IDs are first come, first served.
3. If the ID is a macOS variant, check `NamesForBundle` in `chromium/crescent/keychain_namespace.cc`. Add a smoke-test
   line in `keychain_namespace_smoke.cc`: a build whose ID matches no row cannot start on a fresh profile.
4. Never edit `research/` evidence or the dated entries in `docs/implementation-status.md` to the new IDs. They record
   what was built at the time (`org.crescent.browser.qa…`), and rewriting them would falsify the evidence.

## Not decided yet

- **Linux identifiers, and the Windows package names.** When they are published, Flatpak should be `com.crescentbrowser.<name>` in lowercase
  (rule 4; Flathub accepts it), which needs the verification token hosted on `crescentbrowser.com`; Windows needs a winget `Publisher.Package` and an
  MSIX `Name`. Decide them with the owner then, and add rows above. A Windows release still needs a program name of its own
  instead of `chrome.exe` before it can be the default browser, and class IDs of its own for the elevation and tracing services before it can be installed for the whole computer (issue #103).
- **Android `applicationId`** is chosen but not reserved; it becomes permanent at the first Play upload.
- **`apple-app-site-association` and `assetlinks.json`** are not hosted on `crescentbrowser.com` yet. They are needed for
  passkeys and app links, not for the browser to ship.

## Open items (as of 2026-11-24)

- **The App Store Connect record was recreated and now uses `com.crescentbrowser.ios`.** The first record (Apple ID
  6838550119, SKU `crescent-ios-001`) was created as `org.crescent.browser.ios`, and its Bundle ID could not be changed.
  The owner approved replacing it. The new record is **Apple ID 6838622148, SKU `crescent-ios-002`, name
  `Crescent Browser`**, Bundle ID `com.crescentbrowser.ios`. The old record was removed from App Store Connect and Apple
  released its name; it sits in Removed Apps. The text, art and screenshots were re-entered from the owner's
  saved store text and art (the owner keeps a checksummed copy).
  The new record has no build yet. Use the new Apple ID and SKU in any tooling; never the old ones.
- **The record's App Privacy label is not "Data Not Collected".** The owner decided on 2026-11-24 that the app will
  collect data, and the label was published as: Name, Email Address and User ID (Crescent Cloud account) used for App
  Functionality and linked to the user's identity; Product Interaction used for Analytics, and Crash and Performance
  Data used for App Functionality, all not linked to identity; nothing used for tracking. **The iOS code collects only the
  account part so far** (Crescent account sign-in, 2026-11-25: name, email and user ID, declared in `PrivacyInfo.xcprivacy`;
  no analytics or crash reporting), and Apple compares the label with
  the app's behaviour. Either build it to match, in particular the not-linked, no-tracking answers, or change the label
  before submitting. Update the review notes too (a demo account for the account screens; signing in is optional in the app).
  **The published policy contradicts the label.** `crescentbrowser.com/privacy.html` (source: `public/privacy.html` in
  the `crescent-landing` repo, dated 2026-11-15) says Crescent Cloud does not "add analytics or tracking", and the
  desktop contract in `docs/privacy.md` and `chromium/crescent/cloud_account.h` says "no telemetry". Both must change
  with the collection, not after it. The policy also says account deletion is by email to `admin@crescentbrowser.com`,
  while guideline 5.1.1(v) needs deletion the user can start in the app.
- **CI job `core (ubuntu-latest)` is red on `main`** (found 2026-11-24 on PR #95, which touches none of the files): GCC
  rejects `native/core/sync/tools/dev_hub.cc` lines 252 and 373 under `-Werror=unused-result`. It is not an identifier
  problem; the desktop builder owns the fix.
- **The old App ID `org.crescent.browser.ios` is still registered** in the developer portal and nothing uses it. Delete
  it if no profile references it.
- **The Share extension App ID `com.crescentbrowser.ios.share` is not registered yet.** Xcode's automatic signing
  creates it on the first signed build.
- **iPhone Duo's unfolded display (2007x2853) has no screenshots uploaded**; the owner keeps the five files
  with the rest of the store art.
- **Screenshots are design renders**, not captures of the real app. Replace them before review.

## Changes

| Date | Change |
| --- | --- |
| 2026-11-10 to 2026-11-23 | Desktop development and QA builds use `org.crescent.browser.dev` and `.qa.<run>`. `ios/README.md` proposes `org.crescent.mobile`. |
| 2026-11-24 (PR #94) | The App Store Connect record was created as `org.crescent.browser.ios`; iOS code moved to it. No build was uploaded. |
| 2026-11-24 (DEC-IDS) | Everything moved to `com.crescentbrowser.*`: iOS `com.crescentbrowser.ios`, macOS `com.crescentbrowser.macos`, Android `com.crescentbrowser.android` chosen. The old IDs were never released. App ID `com.crescentbrowser.ios` and App Group `group.com.crescentbrowser.ios` registered in the developer portal. The App Store Connect record could not be moved, so it was removed and recreated under `com.crescentbrowser.ios` (Apple ID 6838622148); see "Open items". |

Existing local QA installs keep their old `org.crescent.browser.qa…` identity until rebuilt. A fresh dev build gets
`com.crescentbrowser.macos.dev` only after patch 0002 is re-applied to the Chromium checkout, and
`tests/fixtures/crescent-app-layout.json` records the new identifiers, so `test_the_built_app_matches_the_recorded_layout`
(skipped when no built app is present) will fail on a build made from the old patch. `tools/package-macos-dev.py` now says so
when it finds an old identifier, and `tools/install-qa-app.py` still unregisters QA copies installed under the retired
`org.crescent.browser` prefix. An existing development install of the iOS app keeps its content rule lists, compiled
under the old identifier `org.crescent.block.<name>`, in WebKit's `WKContentRuleListStore`; nothing was ever uploaded, so
reinstall the app rather than migrate them.
