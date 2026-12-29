# Crescent privacy contract

What Crescent sends over the network on its own, and what it changes from
Chromium's defaults, plus what the optional Crescent Cloud account sends. "On
its own" means requests the browser makes without the user asking for a page.
Pages, extensions and searches you run are not listed.

This document only promises what has been checked. Each row says whether it was
verified, and how. Anything marked *not verified* is a design statement, not a
measured fact. PR 7 of the port plan (`research/crest/port-plan.md`) observes
the real traffic with NetLog and turns this inventory into an enforced allowlist.

## Build settings

Set in `tools/chromium-args.gn` (see `docs/chromium-build.md`):

| Setting | Effect |
| --- | --- |
| `disable_fieldtrial_testing_config = true` | Feature defaults are Chromium's shipping defaults, not the testing config's ~670 experimental features. |
| `use_official_google_api_keys = false`, empty key and client args | No Google API key or OAuth client is compiled in. Services that need one cannot authenticate. |
| `enable_hangout_services_extension = false` | No hidden component extension that gives Google Meet sites access to WebRTC logs and CPU data. |

The build has no field-trial server (variations) seed. Unbranded Chromium does
not fetch one.

## Safe Browsing

Where Safe Browsing's lists come from decides what it does
(`crescent/safe_browsing_availability.h`):

- **Crescent's proxy** (`packages/safe-browsing`, [plan](plans/safe-browsing.md)):
  list updates and hash lookups (Chromium's v4 protocol) go to Crescent's
  server, which answers from Google Cloud Web Risk. The browser sends no Google
  key; Google sees only the proxy, and only 4-byte hash prefixes; the proxy
  logs nothing and stores only shared per-prefix answers and how many billed
  lookups there were in total, by day and in the current hour. It counts each
  address's lookups of the day in memory, so that nobody can use up everyone's,
  and never writes them down. Standard protection
  only: pages and download addresses are checked against the malware, phishing
  and unwanted-software lists. `GoogleSafeBrowsingServicesAvailable()` is false,
  so Enhanced protection, extended reporting, download and File System Access
  pings, password-reuse pings and the phishing classifier stay off, and
  Settings offers Standard and None with a description of the proxy. Releases
  use the production proxy and every other build the dev proxy;
  `--crescent-safe-browsing-proxy=<prefix>` chooses another (either of them, or
  one on this computer for tests) or none (`off`).
- **A Google key at run time** (`GOOGLE_API_KEY`, development only):
  Chromium's own Safe Browsing, unchanged.
- **Neither** (`--crescent-safe-browsing-proxy=off`, as automated runs use): `crescent::SafeBrowsingAvailable()` is false.
  `IsSafeBrowsingEnabled()` and `GetSafeBrowsingState()` report off. The Safe
  Browsing service, download protection pings, SCT auditing, the generated
  settings pref and Safety Check all see the real state. Nothing is sent to a
  Safe Browsing service. Settings hides the protection choices and explains
  why. The stored `safebrowsing.enabled` value is not changed.

In every case but Google's own services, a download is not held for its file
type alone (disk images, installers, scripts): only Google's download checks
could clear such a warning, so it only said that the file could not be
verified. On macOS the file is quarantined and Gatekeeper checks it when it is
opened. Still held: a file type that Chromium's file type policies call
dangerous outright (none on a Mac today), a file whose server calls it something else (a disk image
sent as a PDF), a download over an unencrypted connection, whatever a download
policy blocks, and, with the proxy, a download from an address on the malware
list.

Status: verified on the packaged QA app (see Verification).

## Preference defaults

Applied in `chromium/crescent/privacy_defaults.h` at the end of
`RegisterProfilePrefs()`. These are defaults only: a value the user chose, or a
policy, still wins. Profiles that never changed a setting get the new default.

| Preference | Chromium | Crescent | Cost |
| --- | --- | --- | --- |
| `enable_a_ping` (hyperlink auditing) | on | off | Sites that count clicks with `<a ping>` lose that count. |
| Alternate error pages | on | off | Network error pages no longer suggest a corrected address from Google. |
| Related Website Sets | on | off | Only matters when third-party cookies are blocked (Incognito, or by choice). Sites that share sign-in across a declared set may ask you to sign in again. |
| `canMakePayment` | on | off | Sites can't probe for saved payment methods, so some checkouts show a generic button. Payment Request itself still works. |

Kept as Chromium has them, deliberately:

- **Search suggestions:** on, like Arc. They go to the default search engine.
- **Preloading:** Chromium's standard preloading stays on for speed. It only
  fetches pages a search engine or the page itself asked for. To be revisited
  with the PR 7 traffic observation.
- **Password manager and autofill:** on, like Arc. Crescent has native prompts.
- **WebRTC IP handling:** Chromium's default, which hides local addresses behind mDNS names.

## Search and visited icons on Crescent Mobile

Settings › Search Engine offers **Search suggestions** and **Also in Private Browsing**. The first setting
defaults on. The second defaults off and depends on the first. After 300 ms without an edit, the app may send
eligible typed search terms to the selected built-in engine (Google, DuckDuckGo, Bing, Brave Search, Ecosia or
Kagi). The selected provider receives the text, the connection IP and timing. Requests omit cookies, account
and installation identifiers, authorization, device-language values, browsing history and the referring page.
The suggestion session is ephemeral and rejects redirects. Addresses, local names, credentials, pairing
material and pasted text are held back from live suggestions. Choosing Search sends the selected terms as a
regular navigation, including when the person explicitly searches for an address.

Earlier searches stay on this device, up to 200 distinct searches per Profile in each data set. Private
Browsing never uses or records earlier searches or visited icons. A successful ordinary page visit can
capture a declared icon from the page. At visit time Crescent may make one same-origin image request
without credentials or a referrer. Typing an address uses only the local icon cache. The cache keeps a
salted digest of the exact address and the icon for up to 30 days. The two stores are excluded from backups
and sync. **Clear Earlier Searches** erases the selected Profiles’ searches. **Clear Browsing Data** for a
Profile and removal of a Profile clear both stores.

Before the next TestFlight or store build, the owner must confirm the App Store privacy answers and each
enabled provider’s retention, including its handling of IP addresses and query text.

## Site icons that travel with sync

Pinned pages and Favorites on a Mac that joined the Hub show their site icons before the pages are opened. For that, a Mac sends the icon it already holds for a page it keeps, to your own Hub, and the
other Macs store it in their own icon store. The design is `docs/plans/sync-favicons.md`, the records are SPEC 6.12 (`packages/protocol/SPEC.md`).

| | |
| --- | --- |
| What travels | For each pin in a Space or folder, each pin of a split under them, and each Favorite: a record `iconpage.<page>` (32 hex digits, a hash of the Profile's sync id and the page's address without its fragment, user name and password) that names a picture, and a record `icon.<img>` (a 32 × 32 pixel PNG of at most 3,051 bytes, the same picture stored once for every page that shows it). Both are in the `settings` collection and sealed like every other record: the Hub keeps ciphertext it cannot read; your Macs can read them, and so can your phones, which ignore them. |
| What does not | Today tabs, the Archive and the Trash. Pictures from the network: a Mac sends only an icon its own icon store already has for that exact page in that Profile, never fetches one for this, and never changes a mapping another Mac wrote because it has a newer picture. Cookies, site storage, history and page titles are not part of it. The address itself travels as it always has, in the pin. The key is a hash of the address, not a new copy of it. |
| Who sends | Any Mac that holds an icon for a page the vault has none for (or a broken record for), as puts only: a joined Mac's guard refuses any other op, checked when the command is queued and again before it is sent. Only the Hub Mac deletes: once a day at most, records whose page nothing keeps any more (not in a Space, folder, split or Favorites of a live Profile, nor under the Archive or the Trash), seven days after it first saw them unreferenced. |
| Limits | 2,048 pages, 1,024 pictures and 3 MiB of pictures in a vault; a command of at most 256 ops and 124 KiB; never past the synced state's 16 MiB budget. |
| On the receiving Mac | A picture is read only if the record has exactly the expected shape, canonical base64, a hash equal to its key and a 32 × 32 PNG header. It is then decoded in the sandboxed parser (the same process the importer uses for icons), which checks the size before it allocates anything, and encoded again from its pixels. It is stored in that Profile's icon store for pages that have no icon there, under the made-up address `crescent-sync-icon://<hash>`, which the page's own icon replaces on its next visit. An icon the Mac already has is never overwritten. |
| Network | None of its own: the records travel in the Hub's ordinary journal. No request is made to any site for an icon. |
| Phones | Crescent Mobile for iOS keeps its own visited-icon cache (section above) and ignores these records. |

## Background services

One commit per service. Defaults are set in `chromium/crescent/feature_defaults.h`
(feature overrides: an explicit `--enable-features` or `--disable-features`
still wins), except where noted.

| Service | Crescent | Cost |
| --- | --- | --- |
| Certificate Transparency | Enforced, as in Google Chrome | Sites with certificates that were never logged fail. The CT log list must stay under 70 days old, so the PKI metadata component must keep updating. |
| SCT auditing ("hashdance" lookups) | Off, even if a Safe Browsing key is supplied | No reports of unlogged certificates to Google. |
| Network time queries | Off | Clock-error pages rely on the system clock and the build date. |
| Autofill server (form signatures, field predictions) | Off | Local heuristics only, so unusual forms may be recognised less well. |
| Component updater event pings | Off unless `--component-updater=enable-pings` (in `component_updater_command_line_config_policy.cc`) | Google's update server no longer learns install and update results. Update checks still carry per-component roll-call data; not yet changed. |
| AI Mode eligibility (`www.google.com/async/folae`) | Never requested (hard gate in `aim_eligibility_service.cc`, like Crescent's other built-in AI gates) | None: Crescent has no AI Mode. |
| Intranet redirect detector | Already off upstream since M97 | None. |
| Gaia `ListAccounts` | Blocked by the network policy below; the caller itself is unchanged until its callers are audited | Chromium-level Google sign-in (not signing in on web pages) can't list accounts. It retries with backoff. |

## Network policy

`chromium/crescent/request_policy.{h,cc}`, applied in the network service
(`NetworkServiceNetworkDelegate::OnBeforeURLRequest`, which also sees every
redirect):

- Requests made by pages (renderer processes) are never restricted.
- The browser's own requests to Google-owned sites (by registrable name:
  google, gstatic, googleapis, gvt1, googleusercontent, doubleclick, youtube,
  and others, in every country domain, plus the .google and .goog top-level
  domains) fail closed with `ERR_BLOCKED_BY_CLIENT`. They pass only if their
  traffic annotation is either:
  - directed: navigation, downloads, DevTools, DNS over HTTPS, certificate
    fetches, service workers, prefetch, search suggestions, favicons, payment
    manifests, translation, Live Folders; or
  - a reviewed service: component updates, extension updates and Web Store
    installs, content verification, push messaging, spellcheck dictionaries,
    and Safe Browsing lists (which only run when a key is configured; with
    Crescent's proxy they go to Crescent's server, not to Google).
- Crescent's own first-party endpoint is pinned the other way round: requests
  with the `crescent_cloud_accounts` annotation carry an account token, so they
  pass only to the Crescent Cloud accounts service (see Crescent Cloud account
  below) and are blocked to any other host.
- Requests to other sites are unchanged.
- Blocked requests are logged at `VLOG(1)`. `--disable-features=CrescentRequestPolicy`
  turns the policy off for debugging.

Allow and deny fixtures live in `request_policy_smoke`. On each Chromium pin
change, `tools/chromium-annotation-diff.py OLD_REV NEW_REV` lists new
annotations, which are blocked for Google sites until classified. It also lists
allowed annotations that no longer exist, and names Crescent's own
annotations (`crescent_live_folder`, `crescent_cloud_accounts`), which are
defined in Crescent code rather than upstream. `tools/chromium-network-observe.mjs`
records what an idle build contacts.

## Crescent Cloud account

An account is optional. Browsing, import and the self-hosted Hub work the same
without one. Connecting Crescent Mobile does not: since 2026-12-02 a phone pairs
only through the account (no QR code or typed code), so it needs a free account,
signed in on the phone and in one Profile here. To ask to be linked, the phone tells
the accounts service its model (for example "iPhone 12 Pro Max", or just "iPhone" or
"iPad") and the platform, so the approval can say which phone it is; a name typed in
Settings > Sync, or the name the person gave the phone, goes only to their own
computer, in the pairing request, and never to the accounts service. A phone already paired keeps
syncing if either side signs out. Sync encryption keys never go to the accounts service. A phone
signed in to the same account as a Profile here links itself to this browser's
phone sync (owner decision 2026-11-25: the same account is the same person):
the accounts service carries a one-time pairing code between them, so whoever
controls the account, or the service, can add a device. The Phone sync card
says which phone joined, with Remove.

A computer that shares its open tabs tells the person's other devices its name: the
one typed in Settings > Account, or the name its system has for it, which can hold a
person's name. For this it travels sealed, as the tabs do, so the Hub or Crescent Cloud keeps
ciphertext only. (Separately, and as before, a signed-in Mac tells the accounts service
its name, so that the account can list the person's computers.)

When a person archives a tab that is open on another of their computers, the request (which tab, a hash of
its address, which computer asked and when) and its answer travel the same way, sealed. Both are deleted
once the answer has been read, or after a week. On the computers themselves, in the browser's own settings file:

- **The one that asked** keeps the page's title and address and the other computer's name until the answer
  has been told and the page is listed in its own Archive, also when the request was taken back on another
  computer, and never for more than 8 days after the request was made. An archived page is then listed in its Archive, with the other computer's name, as long as any
  archived tab.
- **Any computer where a request was taken back** keeps which one it was (no title and no address, unless it
  also made it) for at most 8 days, so that it stays taken back.
- **The one that had the tab** keeps which requests it handled (no title and no address) for 8 days, and the
  name of the computer that asked with the page's Archive entry.
- **A computer that has a library and shares its open tabs** keeps when each tab was last used, for at most
  8 days, so that an old request never closes a page that was used since. Only the tab's own random id and
  the time are kept, and they never leave the computer.

These limits also hold for a library the computer has left and for one that no longer shares its open tabs.
What is past its time is deleted when the browser starts and once an hour while it runs.

None of this is kept while the feature is off, as it is in the released versions so far.

A signed-in phone also reads its account each time the app is opened, which says
where a Crescent Cloud plan stands. After its library has moved, it reads the
published records of the move, and, when the library went to a computer, may ask
to be linked again only to learn that computer's addresses.

| | |
| --- | --- |
| Endpoint | `https://accounts.crescentbrowser.com/api/auth/*` and `/api/link`, plus `/api/hub-setup` for signed-in Mac setup (dev and local origins only with `--crescent-accounts-origin`) |
| Annotation | `crescent_cloud_accounts`, pinned to the accounts hosts by the network policy |
| When | When the user acts: Sign in to Crescent Cloud (one code request, then a poll every 5 s or slower until they allow or deny, at most 10 minutes), opening Settings > Account while signed in (a session check, at most once a minute), and Sign Out. And, only while a Profile is signed in **and phone sync is on**, a look for phones of the same account asking to be linked: `GET /api/link` every 15 s for ten minutes after the browser starts or signs in, then every minute; a request is answered once with `PUT /api/link/<id>/code`. Nothing else at startup or in the background. |
| Sent | The public client ID `crescent-desktop`, the device code while signing in, then the access token as a Bearer credential. To link a phone: a one-time pairing code of the Hub (its public key, a one-time secret, the vault ID and this computer's private network or tailnet addresses), which ends after three minutes or its first use. No cookies (credentials are omitted), no Origin header, no browsing or sync data. Redirects are refused, so the token can't follow one elsewhere. |
| Stored | The access token, sealed with OSCrypt (the key is in the macOS Keychain) in `<Profile>/Crescent Cloud/session`, readable only by the user. Never in prefs, Export Data, logs, crash keys, URLs or sync data. The device code is kept in memory only. Incognito and Guest windows can't sign in. |
| Telemetry | None. |

Signed-in Mac setup registers one hosting choice per account. The service stores the account ID,
hosting type, opaque relationship ID, a hash of the personal host’s installation identifier,
and flags for Hub readiness and initial setup completion. The browser stores its installation
identifier in Local State. Signing in on another Mac starts a short-lived device-link request
to the registered personal Hub. Import contents stay on the computers. Account deletion removes
the registration. For an account that chooses Crescent Cloud, see "Crescent Cloud hosted sync" below.

Sign Out revokes this device's session on the server and always deletes the
local token, even when offline. Implementation: `chromium/crescent/cloud_account*`
and `cloud_session_store.*`; the protocol is the device authorization grant
(RFC 8628), as documented by the Crescent Cloud accounts service.

## Crescent Cloud hosted sync

Only for a signed-in macOS Profile whose person chose Crescent Cloud (a paid plan), or whose account's library is already there.
Verified by the native core tests, the policy smokes and an interop run against the sync Worker under local workerd; **not verified**
in a running build.

| | |
| --- | --- |
| Accounts endpoints | Added to the row above: `GET`/`POST /api/hosted-hub`, `/api/hosted-hub/enroll*` and, while Welcome waits for a plan, `GET /api/billing` and `get-session`, and, when the person presses a plan's button, `POST /api/computers/checkout` with the plan and its interval. It answers Stripe's payment page, which opens in a small Crescent window of the Profile. From there the page talks to Stripe like any website; the app sends Stripe nothing itself and never sees the payment details. |
| Sync endpoint | `https://sync.crescentbrowser.com` for the production accounts service, `https://sync-dev.crescentbrowser.com` for the development one. No other origin; a local accounts server has none. |
| Annotation | `crescent_hosted_sync`, pinned to those two hosts by the network policy. |
| Socket | A WebSocket to the same host says "something changed", so the Mac need not ask often. It is opened with `NSURLSession`, **not** Chromium's network stack: the request policy, NetLog and Chromium's proxy and DNS settings do not apply to it (the system's do). The code refuses any other host, follows no redirect, and uses no cookies or stored credentials. |
| When | While the Profile is signed in: a journal pull every 30 s without the socket and every 5 min with it (a ping every 45 s), one at once after a change on either side, and the account's vault and devices waiting to join about once a minute, at once when the socket says one is waiting. A paused or lapsed plan refuses writes; unsent changes stay on the Mac. |
| Sent to sync | Requests signed by this computer's own key (never the account token, no cookies): the vault ID, the device ID and public keys in the membership records, and end-to-end encrypted changes. The service can see sizes, times and the network address. |
| Sent to accounts | For the first computer: the signed founding record (public), a signature tying it to the account and this installation, and the installation identifier. For a joining computer: its public key and a random number; the approving computer answers with membership records, whose vault key is wrapped for the new device only. The library stays end-to-end encrypted: the sync and accounts services never hold its key, so a computer already in the vault has to wrap it for the new one. **Such a computer asks the person first**, in a window (Allow / Don't Allow) with a number that the new computer shows too; being signed in to the account is not enough. A device that is turned away is told so, and asks again only when its own person says so. Settings > Account says when a device joined. The computer that hosts a Personal Hub asks in the same way. (A version of Crescent from before 2026-12-29 lets a device in without asking: update every computer.) |
| A move of the library | Only after the person confirms one, or by itself when their plan ends (below). To accounts: `POST /api/hosted-hub/move` and `GET /api/hosted-hub/handover`, with the move's ID, the library's ID and public keys and signatures. To sync: the encrypted library itself, and signed requests about the move. |
| A library another computer moved | This Mac follows it by itself. To accounts: the `POST /api/hub-setup` lookup, `GET /api/hosted-hub/handover` and, when the computer that has the library is not found on the local network, `/api/link` (a request for that computer's addresses, as a joining Mac makes). On the local network: one Bonjour look for that computer. |
| A plan that ends | A signed-in Mac tells the accounts service that it exists (`PUT /api/computers/this`): its name as other devices see it, its platform, and the ID and size of the library it syncs through Crescent Cloud, if any. Sent when one of these changes; signing out takes the Mac off the list (`DELETE`). It asks `GET /api/plan-end` every 15 minutes (every minute while an ended plan covers the browser), and when a window comes to the front, at most once a minute. Before a plan's library comes to this Mac it also sends how much disk space is needed and free (`POST /api/plan-end/space`). Choosing a computer, ending a plan or keeping it are `POST`s to the same address, sent only when the person chooses them. |
| Stored | The vault key, device key and Recovery Kit (until the person says it is saved) sealed with OSCrypt in the account's own client folder; the Cloud choice (an account ID) in the Profile's prefs. Production and development state do not open for each other. |

## Blocking pack

The ad blocker's rules, in a separate program that updates itself (`docs/plans/blocking-pack.md`). Only while "Block Ads & Trackers" is on:

| | |
| --- | --- |
| Endpoint | The releases of the pack's own repository on `github.com`, which redirects to `release-assets.githubusercontent.com` or `objects.githubusercontent.com`. Nowhere else: the network policy pins the annotation `crescent_blocking_pack` to them |
| When | Usually a minute after the browser starts and every 4 to 6 hours; again after 2, 10 and 30 minutes when that did not work, and shortly after ad blocking is switched on: a file of about 1 KB. The pack, about 9 MB, only when that file names another one than the one in use (a newer one, or an older one that is to be used again), or when the copy here is missing or damaged |
| Sent | Plain requests for public files: no cookies, no account, no identifier, and not which version is installed. GitHub (Microsoft) sees the network address, the time and the browser's ordinary User-Agent |
| Google | Chromium's own extension updater skips the pack, so its id and version are not in the update checks |
| Pages | The pack works inside the pages, on this computer. It sends nothing about them to anybody |
| Stored | `Crescent Blocking Pack` in the user data folder, and an unpacked copy in each Profile |

## Components

Components update over the component updater (update checks to Google's update server). The owner's decision of 2026-11-30, from
`research/content-blocking/components-review-2026-11-30.md` and built on 2026-12-02: of the 19 components a fresh Profile fetched, the nine that protect the person
stay and the rest are not registered, so they are never asked about or downloaded; no AI is offered to web pages; and files an earlier start downloaded are deleted
when the browser starts. `--disable-component-update` is not used (it would freeze the certificate data). `tools/chromium-components-smoke.mjs` points the updater at a
loopback server and checks the update check names exactly the kept ones, that no Google download host is reached, that the old folders are gone and that opening a scanned
PDF raises nothing.

| Component | Purpose | Decision |
| --- | --- | --- |
| CRLSet | Certificate revocation | Keep (security) |
| PKI metadata (CT log list, pinning) | CT enforcement | Keep (security; required by CT) |
| Certificate error assistant | Better certificate-error pages | Keep (security) |
| Safety tips | Look-alike address warnings | Keep (anti-phishing) |
| File type policies | Download danger levels | Keep (they say which files count as risky when a server mislabels one, and which never open by themselves) |
| Origin trials | Google's switch for experimental web features | Keep (safety) |
| Zxcvbn data | Local password strength | Keep |
| Trust Token key commitments | Anti-fraud key list for sites that use it | Keep |
| Media engagement preload | Autoplay defaults | Keep |
| Subresource filter | Google's abusive-ad list (never applied without Safe Browsing) | **Off**; Crescent's blocking uses EasyList, shipped in the app |
| Optimization guide models manifest, geolocation permission predictions, actor safety lists, optimization hints | Google AI and Google-service data | **Off** |
| On-device head suggest, crowd deny, captcha providers, amount extraction regexes | Google services that do nothing here | **Off** |
| WASM TTS voices, ScreenAI, Translate Kit and language packs | Google's on-device speech synthesis, text recognition and translator | **Off** (Live Caption's own speech component stays, and is fetched only when Live Caption is switched on) |
| Widevine | Protected video | Owner decision (not built into this build) |
| Prompt, Summarizer, Writer, Rewriter, Proofreader, Translator, Language Detector, on-device speech install | AI offered to web pages | **Removed**, whatever a command line asks for |

## Verification

What has been verified, and how, is recorded in the PR that changed it, and
summarised here when checked:

- CT enforcement: NetLog shows SCT and CT-compliance checks on HTTPS loads by
  default, and none with `--disable-features=CertificateTransparencyAskBeforeEnabling`.
  Checked on the packaged QA app (PR 2).
- Build settings: generated build flags confirm the testing config and the
  Hangouts extension are off (PR 4).
- PR 6, on a fresh synthetic Profile in the packaged QA app:
  - `chrome://prefs-internals` shows `enable_a_ping`, `alternate_error_pages.enabled`,
    `privacy_sandbox.first_party_sets_enabled` and `payments.can_make_payment_enabled`
    all false by default. `safebrowsing.enabled` stays stored as true (untouched),
    and `search.suggest_enabled` stays on.
  - Settings > Security shows the "isn't available" notice, and the protection
    choices are hidden.
  - 45 idle seconds on about:blank, before and after (NetLog, counts only):
    - Before: update checks (8), component downloads (4), Google's time server
      (4), `ListAccounts` (4), AI Mode eligibility (8), `www.google.com/` (6).
    - After: update checks (4), component downloads (4), `ListAccounts` (4),
      `www.google.com/` (6).
    - The time server and the AI Mode eligibility requests are gone. No Safe
      Browsing host appears in either run.
  - The `www.google.com/` entries are connections to the default search engine.
    `ListAccounts` and the update checks are classified in PR 7.
- PR 7, packaged QA app, 60 idle seconds on a fresh synthetic Profile
  (`tools/chromium-network-observe.mjs`):
  - Remaining traffic: update checks, component downloads, and connections to
    the default search engine.
  - `ListAccounts` is blocked (`ERR_BLOCKED_BY_CLIENT`); its retries were
    blocked too.
  - A Google search page loads the same with the policy on and off; only
    `ListAccounts` was blocked during the load.
  - Regression suites and the CT check pass.
  - Web Store installs could not be exercised live: the Chrome Web Store shows
    Crescent "Switch to Chrome to install extensions and themes" and no Add
    button (it checks the browser's identity), so no install request is made.
    This is a store-side gate, not the network policy.
- Native messaging (PR 8), packaged QA app: an extension's
  `sendNativeMessage` reached a synthetic host registered in Crescent's
  user-level `NativeMessagingHosts` folder and got its echo back; an
  unregistered name failed with "host not found". The Chrome and Arc fallback
  folders were then exercised under a temporary home folder
  (`CFFIXED_USER_HOME`; the real Chrome and Arc folders were not read or
  written): a host only in the Chrome folder and one only in the Arc folder
  answered; with the same host in Crescent's and Chrome's folders, Crescent's
  answered; with Chrome's and Arc's, Chrome's answered; an invalid manifest in
  the Chrome folder was refused ("forbidden") rather than falling through to a
  valid one in the Arc folder.
- Certificate Transparency against a public certificate with no SCTs was not
  checked: badssl.com's `no-sct` certificate expired on 22 December 2025, so
  any browser refuses it as expired before CT applies.
