# Plan: the in-app updater (macOS, first release train)

Status: phase 1 written 2026-12-16. The portable core (`native/core/update`) is tested on every platform. The Chromium half (`chromium/crescent/updater`, `chromium/patches/0011-in-app-updater.patch`) is written but has **never been compiled or run**. Phase 2 compiles it and runs the live test below.

## The problem

- Settings > About shows Chromium's "An error occurred while checking for updates: 0 (error code 0)": the Keystone path it calls does not exist in Crescent.
- A person on an older release is never told about a newer one.
- **Users of `desktop-v0.1.1` have no updater.** They must download the next release by hand, once. Every release after that updates in the app. This should be said in that release's notes.

## How this relates to the Sparkle plan

[`updater.md`](updater.md) (2026-11-26) decided on Sparkle 2, with deltas, a second gate bound to the bytes, and a soft rule for expired manifests. This plan is the smaller step the first release train needs now, and it does not use Sparkle:

| | `updater.md` | this plan |
| --- | --- | --- |
| Engine | Sparkle 2 (`Autoupdate` helper) | the browser itself downloads and checks; a short shell script swaps the bundle |
| Download | full and delta | full DMG only |
| Trust | manifest v2 + Sparkle signature + designated requirement | manifest v1 (the format that is published today) + SHA-256 + `codesign` with Team ID and identifier on the app inside the DMG |
| Expired manifest | soft (still installs) | hard (`expired`), as `docs/releases.md` "Verification" says |

Everything the core decides (manifest, pointer, offer, state machine) is independent of the engine, so a later move to Sparkle keeps it. The two differences above need a decision (see the end).

## What it does

1. A short while after launch (60 s) and then every 24 h, or at once for **Check for Updates** in Settings > About, the browser reads `https://crescentbrowser.com/releases.json` (the website's pointer, refreshed after every publish). The pointer is used only to find the newest `desktop-vMAJOR.MINOR.PATCH` tag. `releases/latest` is never used (an `ios-v*` release would win).
2. It fetches the signed manifest of that release from GitHub: `https://github.com/Crescent-Browser/crescent-browser/releases/download/<tag>/<installer>.update.json`, where `<installer>` is the DMG's name from the pointer (`Crescent-Browser-v0.1.1-macos-arm64.dmg`, so the real asset is `Crescent-Browser-v0.1.1-macos-arm64.dmg.update.json`). Only the signed manifest is trusted.
3. It verifies the manifest (rules of `docs/releases.md`), decides whether to offer it (newer, macOS new enough, in the rollout), and shows the sidebar row.
4. On a click it downloads the DMG, checks its size and SHA-256, mounts it read-only, checks the app inside, copies it next to the running app, and unmounts.
5. On "Restart to update" it quits normally; a detached script swaps the bundles and opens the new one; the previous session comes back.

## State machine (`native/core/update/updater.h`)

```
              launch+60s / 24 h / Check now
 idle ──────────────────────────────────────▶ checking ──▶ upToDate ──(24 h)──▶ checking
                                                 │ └────▶ error ──(1 h or Check now)──▶ checking
                                                 ▼
                                             available(v) ──click──▶ downloading(%) ──▶ preparing ──▶ ready(v) ──click──▶ (quit, swap, relaunch)
                                                 ▲                       │                 │
                                                 └───── failed (reason) ─┴─────────────────┘     ready ──▶ ready (swap could not start; reason)
 disabled (a test copy): never leaves
```

- `preparing` is verifying and staging after all bytes are in. A failure there or in `downloading` goes back to `available` with the reason (the row still offers it, so one click retries); nothing is left staged.
- No new check while downloading, preparing or ready. A staged update waits; the next launch starts over (the staging folder is removed at launch and the update downloaded again), so no state survives a crash.
- `Dismiss` hides the row for the offered version (kept in Local State); a newer version shows it again. Settings > About still says an update is available.
- Manual install (`ready` with `manual_install`): the app's folder is not writable, so "ready" means "open the installer".

## Checks, in order

**Manifest** (`docs/releases.md`, "Verification"; `native/core/update/manifest.cc`):

1. Envelope and fields: `malformed`, `unknown-field`, `missing-field`, `invalid-field`.
2. Signatures by pinned keys (`pinned_keys.h`, from `release/update-signing-keys.json`): `bad-signature`, `retired-key`, `untrusted-key`.
3. Target (`Crescent Browser`, `stable`, `macos`, this Mac's arch): `wrong-target`. 4. Time: `not-yet-valid`, `expired`. 5. Rollback: `rollback`.
6. After the download, before anything opens the file: `size-mismatch`, `sha256-mismatch`.

Then, in the service: the manifest's `version` equals the pointer's tag version; its `url` is `https://github.com/Crescent-Browser/crescent-browser/releases/download/<tag>/<file>` (a later manifest that points elsewhere needs a new browser first); then the offer: newer than the installed version, the running macOS at least `minimumSystemVersion`, and `bucket < rollout` (`bucket` = first 8 bytes of SHA-256(per-installation salt ‖ version) / 2^64; the salt is made once and never synced).

"Installed build": the app does not know its manifest build (its `CFBundleVersion` is Chromium's `8171.0`). It is known only after an update by the updater (remembered in Local State with the version it belongs to), or if the release tool one day writes `CrescentUpdateBuild` into `Info.plist`. Without it the offer is decided by version alone and the `rollback` check is vacuous; an older release's manifest is still never offered because its version is lower.

**The app inside the installer** (`updater_install_mac.mm`):

- `hdiutil attach <dmg> -nobrowse -readonly -noautoopen -mountpoint <private folder>/installer` (a private mount point: no `/Volumes` name to mistake).
- `Info.plist`: `CFBundleIdentifier` is the running app's (`com.crescentbrowser.macos` for the release) and `CFBundleShortVersionString` is the manifest's `version`.
- `codesign --verify --deep --strict -R="=anchor apple generic and identifier "com.crescentbrowser.macos" and certificate leaf[subject.OU] = "RKS6P2346W" and <Developer ID chain>"`. The requirement is built only from validated team and identifier text.
- `ditto` copies the app to a hidden folder next to the running app (`.CrescentUpdate-<version>/Crescent Browser.app`, same volume, so the swap is a rename); the copy is verified again; the DMG is unmounted and the download folder removed.
- Gatekeeper (`spctl`) is not asked: nothing here is quarantined. A phase 2 question.

## Restart to update (`swap_app.sh`)

`RestartToUpdate` writes the script to a private folder, starts it detached (`/bin/sh swap_app.sh PID CURRENT STAGED BACKUP LOG`), sets Chromium's "restart last session" flag, remembers the new build number, and quits normally (`chrome::AttemptExit`, so unsaved-work prompts and session saving run). The script:

1. waits for the browser's PID to exit (at most 120 s; then it leaves the update staged and exits);
2. checks both bundles exist and the backup path is free;
3. `mv CURRENT BACKUP`; if that fails, nothing changed;
4. `mv STAGED CURRENT`; if that fails, `mv BACKUP CURRENT` (the running app is restored) and it opens that;
5. opens the new app, then deletes the backup.

Arguments are passed as arguments, never as shell text (`tests/update_swap_script_test.py` uses names with spaces, quotes and `$(...)`). It is two renames, not one atomic exchange: for a moment `CURRENT` does not exist. `renamex_np(RENAME_SWAP)` would close that gap and can replace the script later.

If the app's folder is not writable by this person (or the app is not at a path named `Crescent Browser.app`, or is mounted or translocated), the verified DMG is left in the download folder and **opened in Finder**; the row says "Open the installer for v0.1.2" and Settings says to drag Crescent Browser to Applications.

## Only the release updates itself

`com.crescentbrowser.macos` updates. `.dev`, `.qa` and `.qa.<run>` copies show "Updates are off for test copies" and never fetch. For tests, a non-release copy honors `--crescent-update-test` (turn it on), `--crescent-update-pointer-url=<url>` (a local server; the manifest and the installer are read next to it) and `--crescent-update-test-key=<id>:<base64>` (one more active key, for a throwaway signer). **The release identity ignores all three.**

## Network

One traffic annotation, `crescent_updater`, pinned in `request_policy.cc` to: `crescentbrowser.com` (the pointer), `github.com` (manifest and installer URLs) and `release-assets.githubusercontent.com` (where GitHub redirects release downloads today: `curl -sI` on the `desktop-v0.1.1` installer answers 302 to it), over HTTPS; loopback over HTTP for tests. The policy otherwise only restricts Google-owned hosts, so these hosts were already reachable; the pin makes the updater's annotation unable to reach any other. Requests send no cookies and no identifier; a cache bypass keeps a stale pointer from hiding a release.

## UI

- **Sidebar row** (`updater_row.cc`, added in `vertical_tab_strip_region_view.cc` below Now Playing and above the Space bar): visible only for `available`, `downloading`, `preparing`, `ready`. "Update available · v0.1.2" → click downloads → "Downloading v0.1.2 (45%)" → "Restart to update to v0.1.2" → click restarts. A small × hides it until a newer version. It is a button with an accessible name equal to its text; the × has its own name.
- **Settings > About** (`version_updater_mac.mm` replaces the Keystone version): statuses map onto Chromium's own strings, so no WebUI edit: "Checking for updates…", "Crescent Browser is up to date", "Updating Crescent Browser (45%)" while downloading, "Nearly up to date! Relaunch Crescent Browser to finish updating" with the Relaunch button (which restarts to update), and errors and "Updates are off for test copies" as the message. The exact wording "Downloading v0.1.2 (45%)" needs a change in the WebUI page (`about_page.ts`): not done. The version line reads "0.1.1 · Chromium 160.0.8171.0 (…)".
- Checking from About also starts the download when it finds an update (the person asked for it).

## Failure cases

| Case | Result |
| --- | --- |
| Offline, timeout, HTTP error, or a redirect to another host | check fails: "Couldn't check for updates. Crescent Browser couldn't reach the network."; retried in 1 h |
| Pointer not schema 1, wrong repository, wrong tag shape, or over 64 KiB | "Couldn't read the update information." |
| No installer for this Mac's arch in the pointer | the same, with the reason |
| Manifest does not verify (any reason code, including `expired`) | "The update information could not be verified, so it was ignored (bad-signature)." Nothing is offered |
| Manifest older or equal (`rollback`) | treated as up to date |
| macOS too old, or not in the rollout yet | nothing offered, no error |
| Download fails, is cut off, or is larger than the manifest says | "The update could not be downloaded."; back to available; folder removed |
| Size or SHA-256 differs | "The downloaded update failed its safety checks and was thrown away (sha256-mismatch)." |
| Mount, identifier, version or `codesign` check fails | the same, with the reason; unmounted; nothing staged |
| Copy fails (disk full) | "The update could not be installed." |
| Swap script cannot start | the staged update stays; "could not be installed" |
| Quit is cancelled (an unsaved-work prompt) | the script gives up after 120 s; the update stays staged |
| Browser crashes or is killed while staged | the staging folder is removed at the next launch; downloaded again |
| `mv STAGED CURRENT` fails | the previous app is moved back and opened |
| Both moves fail | the log names where the previous app is (exit 2). This is the one case without a clean answer; it needs a writable parent, which was checked before staging |

## Phase 2

**What is not compiled:** every file in `chromium/crescent/updater/` except `updater_policy.h`, `updater_smoke.cc` and `swap_app.sh`, and every hunk of `chromium/patches/0011-in-app-updater.patch`. The patch was written by hand against the pinned tree's current files and applies cleanly to them (`git apply --check`); after it compiles, `tools/export-chromium-patches.py` folds the hunks into the area patches and removes `0011`.

**The risky parts:**

1. Where the service is linked: its sources are in `//chrome/browser/ui/views/frame:browser_view`, other targets (`help`, `settings`, `prefs`, `chrome_browser_main`) only include its headers. Undefined symbols or a dependency cycle are possible.
2. `SimpleURLLoader` with `g_browser_process->shared_url_loader_factory()`: whether a redirect hop passes through the request policy, and whether `GetFinalURL()` is the final host; the annotation must be added to `tools/traffic_annotation/summary/annotations.xml`.
3. `hdiutil attach -nobrowse -readonly -noautoopen`: macOS 27 prints a deprecation notice for its options ("use `diskutil image attach`"); it still worked on the `desktop-v0.1.1` DMG, but check the exit code and output, and have `diskutil image attach` as the next choice.
4. The `codesign -R` requirement text against the real `desktop-v0.1.1` app.
5. `AttemptExit()` plus the restart-last-session flag: that the windows come back (pins, Spaces, split views) and the new process sees the preference.
6. Whether Chromium's Mac `AppController` or a "Relaunch" prompt competes with the script (it should not: it is a normal quit).
7. The BoringSSL `ED25519_verify` header path, and `base::apple::OuterBundle()` for the version.
8. The sidebar layout: the row's height and margins above the Space bar, its look in each theme, VoiceOver reading.

**Phase 2 steps:**

1. Apply the patch, take the build lock, compile (`--jobs 4`, one Chromium build at a time), fix errors. Run `request_policy_smoke`, `updater_smoke`, `update_logic_smoke`.
2. **Live test, in test copies only** (a `.dev` identity packaged by `tools/package-macos-dev.py`, run from a scratch folder outside `~/Downloads`, a new `--user-data-dir`; never the release's data folder, never the default browser):
   1. Make a throwaway signing key outside the repository (`update_manifest.py keygen`). Build two packages from the same tree with versions 0.1.1 and 0.1.2 (`CFBundleShortVersionString`), the same `.dev` identifier, signed ad hoc or with the development identity.
   2. Serve a folder on `127.0.0.1:PORT` with `releases.json` (`desktop-v0.1.2`), `<installer>.update.json` (signed with the throwaway key; its `url` must still be an https URL, the test copy fetches the file next to the pointer) and the 0.1.2 DMG.
   3. Install 0.1.1 in a test location. Start it with the three test switches and some data: two Spaces, a pin, an open page, a cookie, a downloaded file.
   4. Settings > About: "up to date" (point the pointer at 0.1.1 first). Then serve 0.1.2: within a minute the sidebar row appears above the Space bar; check accessibility names.
   5. Click: progress shows; "Restart to update to v0.1.2" appears; the staging folder exists next to the app and nothing else changed in the app folder.
   6. Click: the app quits, comes back as 0.1.2 (`Info.plist` of the bundle on disk; About says 0.1.2); the windows, Spaces, pin, page, cookie and file are all still there; the previous bundle and the staging folder are gone.
   7. Failures, each from a fresh 0.1.1: a flipped byte in the DMG (`sha256-mismatch`, nothing staged, row offers a retry); a manifest signed by another key (`bad-signature`); an app with another bundle identifier or version inside the DMG; a read-only app folder (the installer opens in Finder, the row says to open it); killing the browser during the download and during the staged wait (next launch removes the folder and downloads again); `chmod` the staging folder read-only before restarting (the swap fails, the old app is restored and opens); Dismiss, then restart the browser (the row stays hidden), then serve 0.1.3 (it returns).
   8. With no test switches the `.dev` copy shows "Updates are off for test copies" in About, no row, and no request in the network log. The same switches given to a release-identity build change nothing (check the policy test, or run an official build in a scratch location with `--user-data-dir`).
3. After the first release that carries the updater is published, and a **spare** Mac or user account has the previous release installed in `/Applications`: the real path, from the real GitHub release, once. This is the only test of the release identity and the real signature, and it cannot be done earlier.

## Decisions needed

1. **Sparkle or this?** [`updater.md`](updater.md) chose Sparkle 2 (Decision 1) for deltas and Autoupdate's privilege handling. This plan is the smaller step; say whether it ships in the release train or only Sparkle does.
2. **Expired manifests.** `updater.md` Decision 6 recommends a soft expiry; `docs/releases.md` says `expired` is a failure and the tool's default validity is 30 days. As written, 30 days after a release with no newer one, the check fails with a reason instead of saying "up to date". Either use `--valid-days 90` and re-sign, or adopt the soft rule.
3. **The build number in the app.** Write it into `Info.plist` (`CrescentUpdateBuild`, or make `CFBundleVersion` the build as `updater.md` proposes) so a build that was not installed by the updater can compare builds. This needs a change in `tools/release/`.
4. **About's wording.** Keep Chromium's strings, or change `about_page.ts` for "Downloading v0.1.2 (45%)".
5. **Quitting while staged.** Should an ordinary quit apply a staged update (as Arc does) instead of only "Restart to update"? Not done: it makes a quit slower and riskier.
