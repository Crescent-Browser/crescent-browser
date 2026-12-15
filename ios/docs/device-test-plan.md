# Device test plan: Crescent Browser on macOS, linked to Crescent on the iPhone

Drafted 2026-11-27 for the owner's request: a proper dev-environment round with the **real macOS browser** as the computer and the **latest iOS build on the iPhone**,
covering every edge case before a release. The rig that runs the Hub side is in [`../Tools/device-rig/README.md`](../Tools/device-rig/README.md).

## What "done" means

Every row below has a result written next to it (pass, fail with the evidence, or "cannot be run" with the reason). A failure becomes an issue before the round ends. Nothing is
called tested that was only read in the code.

## What the round needs

| Need | State on 2026-11-27 |
| --- | --- |
| **A macOS Crescent Browser built from current main** (Chromium 160 pin, #152) with phone sync (Settings › Account › Phone sync) | **None on this MacBook.** No checkout, no `.app`, no release (`gh release list` is empty; the production installer builder is not implemented). Desktop builds are made on the release Mac mini by the desktop agent. |
| The browser run on a **synthetic Profile** (`--user-data-dir` in a scratch directory), never the owner's own Profile or browsing data | Rule (AGENTS.md: implementation does not authorize modifying the user's browser data). |
| The **latest main** (#160 included) installed on the iPhone | Needs the cable once. The phone holds the pre-#160 build. |
| The owner's hands and eyes on the phone | A physical phone cannot be screenshotted from here. Rows marked **P**. |
| The cable **unplugged** for network rows (it is a network path) | Rows marked **U**. |
| The dev Hub (`crescent_dev_hub`) as the stand-in until a browser build exists, and as the cross-check after | Build it from main first: `ninja -C build/sync crescent_dev_hub` (see the rig README); a stale Hub fails in ways that look like phone bugs. |

Legend: **M** needs the real browser · **P** the owner reads the phone · **U** cable unplugged · **D** the dev Hub's own commands (`pin`, `snooze`, `wake`, `revoke`, `pair`, `tree`, `status`, `y`/`n`) can drive it today · **D\*** needs a *scripted fake desktop* that sends arbitrary tree commands (rename, folders, Spaces, bulk, an entry that needs a newer app), which the dev Hub cannot do: a small tool built on `seed-hub`'s fake-phone code, **not built yet** · **S** also coverable on the Simulator first.
Status: ✅ passed before (what and when) · ◻ not run · ⛔ cannot be run here (why).

## A. First pairing

| # | Scenario | Expect | Needs | Status |
| --- | --- | --- | --- | --- |
| A1 | Sign in to the same (dev) account on the phone and in **one** Profile of the browser, Phone sync on, Recovery Kit saved | The phone links and pairs by itself; the browser lists it; a pin made on each side arrives on the other | M P | ◻ (since 2026-12-02 the only way to pair; history: the QR code paired against the dev Hub 2026-11-24/25, and a pasted code against browser `83322ad` on the Simulator 2026-12-02) |
| A2 | Two Profiles of the browser signed in to Crescent Cloud; or the Recovery Kit not saved | The browser says why; the phone keeps "Waiting for your computer" naming those conditions; signing out of the other Profile (or saving the Kit) links it | M P | ◻ |
| A3 | Sign out on the phone (signed in, paired); then sign in to the same account | No Disconnect on a signed-in phone. Signed out: tabs stay, no sync, the Sync screen says to sign in; signing in carries on with the same pairing (no new phone listed on the browser). Removed on the computer: the phone is signed out and says "Your computer signed this phone out…"; signing in again joins as a new phone | M P | ◻ (unit: OneHubPerAccountTests; owner rule 2026-12-06) |
| A4 | Browser not running, or Phone sync turned off, while the phone pairs | "Unreachable" in words, no spinner forever | M P D | ◻ |
| A5 | A fresh phone (only its born Profile and Space, no pins) pairs with a desktop that has 3 Spaces | The phone becomes the desktop's first Profile and Space and keeps its open Today tabs and Archive | M P D | ◻ (design: README) |
| A6 | A phone with its own pins pairs | The phone's Profile sits beside the desktop's; nothing lost; nothing doubled after the second sync | M P D | ◻ |
| A7 | Pair when the desktop has 300 pins and 20 Spaces | Bootstrap completes; time recorded; the tabs UI stays responsive | M P D | ◻ |
| A8 | Local Network: deny at the first prompt, then allow in Settings | The denial is explained; allowing it makes discovery work without reinstalling | M P U D | ◻ |
| A9 | If the Mac's firewall is on, macOS may ask "accept incoming connections" the first time the browser listens | Document what the person sees; pairing works after Allow; after Deny the phone says why | M | ◻ (new: a possible real-world blocker nobody has run) |
| A10 | The browser removes the phone; the phone offers Reconnect as a New Phone | Confirmed, it joins again as a new device; signed out, it asks to sign in first | M P | ◻ (`ios/Tools/account-signin-test.mjs` covers sign-in → link on the Simulator against a local accounts service) |

## B. The tree, both directions (pins, folders, Spaces, Profiles, Favorites)

| # | Scenario | Expect | Needs | Status |
| --- | --- | --- | --- | --- |
| B1 | Create, rename, change the URL of a pin on each side | Arrives on the other within one poll (15 s) | M P | ✅ a pin or Space made on one side reaching the other, against the dev Hub (2026-11-24/25) · ◻ renames and URL changes · ◻ browser |
| B2 | Folders: create, nest three deep, rename, collapse, move pins in and out | Same structure on both | M P | ◻ |
| B3 | Reorder: 50 drags in a row on the phone, then on the desktop | Order matches; no position-key collision; **the position-key reindex against a Hub** (listed in "Not done") | M P D (phone side) · D\* (desktop side) | ◻ |
| B4 | Spaces: create, rename, reorder on both; the phone cannot delete a Space (owner decision) | Matches; the delete is desktop-only | M P | ◻ |
| B5 | **Both sides edit the same pin's title while the phone is offline** (airplane), then reconnect | Per-field merge; the phone never reverts what the desktop changed | M P U D\* | ◻ |
| B6 | The desktop trashes a folder while the offline phone pins into it | The phone's pin moves up to what is left and is sent | M P U D\* | ◻ |
| B7 | The desktop removes a Space while the phone has Today tabs in it | The Space stays on the phone until its tabs are gone | M P D\* | ◻ |
| B8 | Unpin on the phone, then pin again | Same identity; desktop shows it in the Space's Today between | M P | ◻ |
| B9 | Favorites on both sides | Same list | M P | ◻ |
| B10 | One change over 128 KiB (import 1,000 pins on the desktop; 300 on the phone) | Cut into commands by count and size; nothing refused; all arrive | M P D\* | ◻ |
| B11 | Odd content: emoji, RTL, a 10,000-character title, IDN and Unicode URLs, a 2 KB URL, `javascript:` / `data:` / `file:` pins made on the desktop | The phone shows or refuses them safely; never runs a script; never crashes | M P D (URLs, with `pin`) · D\* (titles) | ◻ |
| B12 | Quit and reopen the browser with 200 pins (restoring windows add pins in batches) | The phone never sees a half-published tree and deletes nothing | M P | ◻ (the publisher waits for two still looks and 15 s) |
| B13 | Today tabs, splits and the Archive | **Today tabs: the owner's decision (DEC-SYNC-V1, 2026-11-23) is that they sync, and this build does not** (the desktop does not publish them), so this row records a gap, not a pass. Splits and the Archive are not synced. In every case a sync must **not delete** them on either side | M P | ◻ · **open release gap: Today tabs** |
| B14 | A pin inside a desktop split | The phone leaves it where it is | M P | ◻ |
| B15 | A pin from the Share sheet while the app is closed, then the app opens twice | One pin, however many times the extension's file is read | P | ◻ (unit-tested) |
| B16 | A Hub entry that needs a newer app | Sync stops **at that entry**, says so, and recovers after an update | D\* | ◻ |

## C. Reminders (snooze)

| # | Scenario | Expect | Needs | Status |
| --- | --- | --- | --- | --- |
| C1 | Remind me on the phone; wake it on the desktop; the reverse | Both agree; due pins show as due | M P | ◻ |
| C2 | A reminder due while the phone is asleep or offline | Shows as due at the next open; a time-zone or daylight-saving change does not lose it | P | ◻ |

## D. Snapshots (phone publishing stays off until the owner says phones are updated)

| # | Scenario | Expect | Needs | Status |
| --- | --- | --- | --- | --- |
| D1 | Read a snapshot from the computer: small, 1.3 MB, ~9 MB on a slowed link (the rig's old proxy was not in the phone's path: see its README) with progress and Cancel | Progress, Cancel stops the transfer, nothing half-saved | P U D | ◻ (exercised in the snapshot rounds 2026-11-26/27; the outcomes are in the PR threads, not in these notes) |
| D2 | "File gone": the sealed file is deleted on the Hub | The phone says so in words | P D | ◻ (exercised in the same rounds) |
| D3 | A kept snapshot with the computer off | Reads offline | P U D | ◻ (exercised in the same rounds) |
| D4 | A desktop Take Snapshot (articles, PDFs, pictures opened as pages, #138/#140) read on the phone | Same text, images, order; a PDF opens as a PDF | M P | ◻ |
| D5 | More Hub files than one page (the listing is paged since 4f41a9d) | All found; none twice | D (seed in several runs) | ◻ |
| D6 | Delete-all on one side | The cutoff holds on the other; nothing reappears | M P | ◻ |
| D7 | Phone upload ("Take" on the phone) | **Stays off** (`SnapshotPublishing.enabled = false`) | — | ⛔ by owner rule |

## E. Network and the Mac's own behaviour

| # | Scenario | Expect | Needs | Status |
| --- | --- | --- | --- | --- |
| E1 | Airplane mode (twice), computer off (short, long), Wi-Fi off, Local Network off | Each in words; recovers on its own | P U D | ✅ dev Hub 2026-11-27 (six tests) · ◻ browser |
| E2 | The Mac sleeps (lid closed) 10 minutes, then wakes | The phone backs off, then finds it again within a minute | M P U | ◻ |
| E3 | The Mac's address changes (join another Wi-Fi, DHCP renew) | Bonjour finds the Hub again; no re-pairing | M P U | ◻ |
| E4 | Wi-Fi → cellular while a sync is mid-flight, and back | No duplicate commands, no lost ones | P U | ◻ |
| E5 | Only the tailnet (phone off Wi-Fi, on Tailscale) | The engine races every known address (#151) and syncs over whichever answers; `RoutePlanner` is not wired into the engine (tests only) | M P U | ◻ |
| E6 | A VPN on the Mac | The Hub is still reachable on the LAN, or the failure is explained | M P | ◻ |
| E7 | A captive-portal or isolated Wi-Fi (client isolation) | In words; no hang | P | ◻ |
| E8 | The cable in and out mid-sync | Does not matter to the result; document which path was used | P | ◻ · a **finding**, not a pass: on 2026-11-27 the cable turned out to be a network path |
| E9 | The Hub frozen (accepts, never answers) | Cancel works; nothing queued is lost | P D | ◻ (exercised in the snapshot rounds) |

## F. The desktop's lifecycle

| # | Scenario | Expect | Needs | Status |
| --- | --- | --- | --- | --- |
| F1 | Turn Phone sync off while a phone is paired, then on again | The phone says what happened; the way back is re-pairing, in words | M P | ◻ |
| F2 | Quit the browser mid-sync | The vault closes cleanly (#127); the next start has all data; the phone catches up | M P | ◻ |
| F3 | `kill -9` the browser mid-write | The next start recovers from the WAL; no duplicate or missing pin after the phone syncs | M P | ◻ |
| F4 | Update the browser (replace the app) | The vault and pairing survive | M P | ◻ |
| F5 | A second window and a second Profile | One Hub per browser; both Profiles' pins reach the phone; none cross | M P | ◻ |
| F6 | Revoke the phone on the desktop | The phone is told, stops writing, says so | M P | ◻ (unit: a revoked phone) |
| F7 | Wipe the Hub's data on the computer (a new vault), the phone still paired to the old one | The phone says it cannot trust this computer / needs pairing, and does **not** push its tree into the new vault unasked | M P D | ◻ (new: the situation the owner has right now) |
| F8 | The Recovery Kit | **Not built on the phone**; the desktop's flow only | M | ⛔ |

## G. The phone's lifecycle

| # | Scenario | Expect | Needs | Status |
| --- | --- | --- | --- | --- |
| G1 | Force-quit the app mid-sync; reopen | The tab model and the agreement stay one generation; nothing looks deleted | P D | ◻ |
| G2 | Background refresh | Runs when iOS allows it; the next open shows it | P | ◻ (iOS decides when: needs a day) |
| G3 | Low Power Mode | Syncs on open; the poll may slow; no errors | P | ◻ |
| G4 | Delete the app and install again | The device key is gone (Keychain, this device only): it must be paired again, and the old device stays listed on the desktop until revoked | M P | ◻ |
| G5 | Update over a build (what testers do) | Pairing and data survive | P | ✅ every install so far |
| G6 | Private tabs and the Face ID lock | **No private tab, title or URL ever appears in the Hub's tree**; the lock does not stop sync of the rest | M P D | ◻ (the privacy rule: verify in the Hub's tree and in `state.json`) |
| G7 | Phone locked, app in the background, desktop edits | Applies at next open or refresh; no Keychain error (after first unlock) | P | ◻ |

## H. Privacy and security

| # | Scenario | Expect | Needs | Status |
| --- | --- | --- | --- | --- |
| H1 | Search the Hub's vault and `files/` for a title and a URL you synced | Not found (ciphertext) | D | ◻ |
| H2 | Cookies and site storage | A site signed in on the phone is not signed in on the desktop, and the reverse | M P | ◻ |
| H3 | Another device on the LAN asks the Hub for anything | Unsigned or unpaired requests get nothing useful | M | ◻ |
| H4 | A Hub that signs with another key (an impostor on the LAN) | The phone refuses its answers | unit · live: D\* | ✅ unit (package test against a Hub that signs with another key, loopback) · ◻ live |
| H5 | The browser's listener serves only private, loopback, link-local and carrier-grade-NAT addresses | A request from a public address is refused | M | ◻ (desktop unit tests cover the rule; this is the live check) |

## I. Versions

| # | Scenario | Expect | Needs | Status |
| --- | --- | --- | --- | --- |
| I1 | A Hub that asks for a newer app | Shown in words; the app keeps working locally | D\* | ◻ |
| I2 | The newest phone against the oldest desktop in use (before #141) | The failure names the computer as out of date | M | ◻ (this exact case has bitten before: the probe `/v2/blobs` failed on desktops before #141) |

## J. Scale and time

| # | Scenario | Expect | Needs | Status |
| --- | --- | --- | --- | --- |
| J1 | Latency, same Wi-Fi: a pin made on one side, seen on the other (20 runs) | Median and worst recorded (the Hub's loopback median is about 6 ms; the phone polls every 15 s) | M P | ◻ |
| J2 | First sync of 500 pins and 30 snapshots | Time and memory recorded | M P | ◻ |
| J3 | An overnight soak: both devices on, 15 s polls | No growth in the browser's memory or the phone's database, no duplicate pins in the morning | M P | ◻ |

## Order of work

1. **Now, with the dev Hub and the phone:** the rows marked **D**: first pairing (A2–A8), the phone side of B3, B11's URLs, D5, E1, E9, F7, G1, G6, H1. They need the cable once for the install, then unplugged for the network rows.
2. **A scripted fake desktop** (a small tool on `seed-hub`'s fake-phone code that sends arbitrary tree commands), to run the **D\*** rows (B5–B7, B10, B16, I1 and the desktop side of B3) deterministically, whatever the browser build does. Not built; the real browser can drive the same rows through its UI, slower.
3. **When a desktop build is on this Mac:** A–C and E–H with the browser; run row A9 first (the Mac's firewall prompt decides whether anything else can pair).
4. Cross-check any row that fails on the browser against the dev Hub: the same failure means the sync core or the phone, a different one means the browser's host.
5. Keep each round's logs (`hub.log`, `net-diag.log`, the browser's own log) next to the results.
