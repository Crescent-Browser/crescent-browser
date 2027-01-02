# Plan: the in-app updater (macOS and Windows)

Status: phase 1 written 2026-12-16, revised the same day after review. The portable core (`native/core/update`) and the swap script are tested. The Chromium half (`chromium/crescent/updater`, `chromium/patches/0011-in-app-updater.patch`) is written but has **never been compiled or run**. Phase 2 compiles it and runs the live test below. (Done: every macOS release since v0.1.2 updates itself.)

**Windows** was added on 2027-01-02 ([Windows](#windows), below). What the rest of this plan says about finding, checking and offering a release holds there too; only the installer and how it is put in place differ.

Owner decisions (2026-12-16): this in-house updater stands and Sparkle does not (`updater.md` is superseded); manifests are valid for 90 days; the release tool writes the manifest build number into the app as `CrescentUpdateBuild`; a staged update is applied on an ordinary quit, without relaunching.

Owner decision (2026-12-20): match Arc. Arc updates through Sparkle with automatic checks every 8 hours and `SUAutomaticallyUpdate` on (read from its `Info.plist`, Arc 1.176.1): it downloads in the background and asks only for the restart. So Crescent checks every 8 hours, and a check that finds an update downloads and stages it without a click. The sidebar row shows the download, then "Restart to update"; an ordinary quit installs it as before. A version hidden with the row's × is not downloaded; a newer one is.

## The problem

- Settings > About shows Chromium's "An error occurred while checking for updates: 0 (error code 0)": the Keystone path it calls does not exist in Crescent.
- A person on an older release is never told about a newer one.
- **Users of `desktop-v0.1.1` have no updater.** They must download the next release by hand, once. Every release after that updates in the app. This should be said in that release's notes.

## How this relates to the Sparkle plan

[`updater.md`](updater.md) (2026-11-26) decided on Sparkle 2, with deltas, a second gate bound to the bytes, and a soft rule for expired manifests. **This plan supersedes it** (owner decision, 2026-12-16): Sparkle is not used. The differences:

| | `updater.md` (superseded) | this plan |
| --- | --- | --- |
| Engine | Sparkle 2 (`Autoupdate` helper) | the browser itself downloads and checks; a short shell script swaps the bundle |
| Download | full and delta | full DMG only |
| Trust | manifest v2 + Sparkle signature + designated requirement | manifest v1 (the format that is published today) + SHA-256 + `codesign` with Team ID and identifier, `spctl` and a re-check right before the swap |
| Expired manifest | soft (still installs) | hard (`expired`) for a manifest that would be offered, as `docs/releases.md` "Verification" says; one that is not newer than this app is just "up to date". Manifests are valid for 90 days |

Everything the core decides (manifest, pointer, offer, state machine) is independent of the engine, so a later move to Sparkle would keep it.

## What it does

1. A short while after launch (60 s) and then every 8 h, or at once for **Check for Updates** in Settings > About, the browser reads `https://crescentbrowser.com/releases.json` (the website's pointer, refreshed after every publish). The pointer is used only to find the newest `desktop-vMAJOR.MINOR.PATCH` tag. `releases/latest` is never used (an `ios-v*` release would win).
2. It fetches the signed manifest of that release from GitHub: `https://github.com/Crescent-Browser/crescent-browser/releases/download/<tag>/<installer>.update.json`, where `<installer>` is the DMG's name from the pointer (`Crescent-Browser-v0.1.1-macos-arm64.dmg`, so the real asset is `Crescent-Browser-v0.1.1-macos-arm64.dmg.update.json`). Only the signed manifest is trusted.
3. It verifies the manifest (rules of `docs/releases.md`), decides whether to offer it (newer, macOS new enough, in the rollout), and shows the sidebar row.
4. As soon as a check finds the update (or on a click on the row, after a download that failed), it downloads the DMG (off the UI thread), checks its size and SHA-256, mounts it read-only, checks the app inside, copies it next to the running app, checks the copy (`codesign`, and `spctl --assess` for notarization and revocation), and unmounts.
5. The swap helper starts as soon as the update is staged and waits for the browser to exit. **Any ordinary quit applies the update and opens nothing.** "Restart to update" first asks the helper to open the new app after the swap, then quits normally; the helper opens it once, with `--restore-last-session`, and the previous session comes back.

## State machine (`native/core/update/updater.h`)

```
              launch+60s / 8 h / Check now
 idle ──────────────────────────────────────▶ checking ──▶ upToDate ──(8 h)───▶ checking
                                                 │ └────▶ error ──(1 h or Check now)──▶ checking
                                                 ▼
                                             available(v) ──at once─▶ downloading(%) ──▶ preparing ──▶ ready(v) ──click──▶ (quit, swap, relaunch)
                                                 ▲                       │                 │
                                                 └───── failed (reason) ─┴─────────────────┘     ready ──▶ ready (swap could not start; reason)
 disabled (a test copy): never leaves
```

- `available` moves on to `downloading` at once: the check that found it asks for the download (`CheckFinished` returns `kDownload`), unless the person hid that version, or `download_automatically` is off. A click on the row starts it otherwise.
- `preparing` is verifying and staging after all bytes are in. A failure there or in `downloading` goes back to `available` with the reason (the row still offers it, so one click retries, and the next check tries again by itself); nothing is left staged.
- A check that starts while an update is on offer keeps the row in view; a failed check changes nothing; a check that finds nothing newer (a paused rollout, say) withdraws the row.
- No new check while downloading, preparing or ready. A staged update waits for a quit; if the browser dies first, the helper still swaps (it waits for the process, not for a message). A staging folder whose helper or staging browser is gone is removed at the next launch; one that another browser or a pending swap still holds is left alone (pid files in the folder).
- `Dismiss` hides the row for the offered version (kept in Local State); a newer version shows it again. Settings > About still says an update is available.
- Manual install (`ready` with `manual_install`): the app's folder is not writable, so "ready" means "open the installer".

## Checks, in order

**Manifest** (`docs/releases.md`, "Verification"; `native/core/update/manifest.cc`):

1. Envelope and fields: `malformed`, `unknown-field`, `missing-field`, `invalid-field`.
2. Signatures by pinned keys (`pinned_keys.h`, from `release/update-signing-keys.json`): `bad-signature`, `retired-key`, `untrusted-key`.
3. Target (`Crescent Browser`, `stable`, `macos`, this Mac's arch): `wrong-target`. 4. Time: `not-yet-valid`, `expired`. 5. Rollback: `rollback`.
6. After the download, before anything opens the file: `size-mismatch`, `sha256-mismatch`.

Then, in the service: the manifest's `version` equals the pointer's tag version; its `url` is `https://github.com/Crescent-Browser/crescent-browser/releases/download/<tag>/<file>` (a later manifest that points elsewhere needs a new browser first); then the offer: newer than the installed version, the running macOS at least `minimumSystemVersion`, and `bucket < rollout` (`bucket` = first 8 bytes of SHA-256(per-installation salt ‖ version) / 2^64; the salt is made once and never synced).

**Order.** "Is it newer" is decided before "is it in date" (`update::Evaluate`): a signed manifest that is not newer than this app, or needs a newer macOS, is "up to date" even when its time has run out (a release's manifest expires 90 days after it was signed, and the running release is the usual case). Only a manifest that would be offered goes through the time and rollback rules. A manifest that is expired or not yet valid gives "the update information is out of date for this computer's clock; check the date and time". When the pointer names the running version (or an older one) no manifest is fetched at all.

**Installed build.** The release tool writes the manifest build number into the app's `Info.plist` as `CrescentUpdateBuild` (a plist integer, by `ci_build.py product --update-build N`, before the app is signed, so the signature covers it; `build_release.py` refuses an app that names another build than `--build`). The updater prefers that signed value; for a build without it (v0.1.1 has none) it falls back to Local State, which the updater fills in when it stages an update (the version and the build it belongs to).

**Arch.** The manifest arch is the one of the chosen download: `Crescent-Browser-v<ver>-macos-universal.dmg` (the pointer's fallback when it has no installer for this Mac's arch) expects a manifest with `arch: "universal"`.

**The app inside the installer** (`updater_install_mac.mm`, all on a thread pool that may block, every tool with a time limit and cancelled when the browser quits):

- `hdiutil attach <dmg> -nobrowse -readonly -noautoopen -mountpoint <private folder>/installer` (a private mount point: no `/Volumes` name to mistake). The app inside must be a real folder, not a link.
- `Info.plist`: `CFBundleIdentifier` is the running app's (`com.crescentbrowser.macos` for the release) and `CFBundleShortVersionString` is the manifest's `version`.
- `codesign --verify --deep --strict -R="=anchor apple generic and identifier "com.crescentbrowser.macos" and certificate leaf[subject.OU] = "RKS6P2346W" and <Developer ID chain>"`. The requirement is built only from validated team and identifier text.
- `ditto` copies the app into a new, uniquely named hidden folder next to the running app (`.CrescentUpdate-<random>/Crescent Browser.app`, made like `mkdtemp`, same volume, so the swap is a rename; links are refused); the copy is verified again with `codesign` and, for the release, `spctl --assess --type execute` (notarization and revocation); then its `com.apple.quarantine` mark (inherited from the downloaded DMG) is removed, so macOS does not stop the updated app at its next start to ask (found in the live test: an ad hoc test copy was refused outright); the DMG is unmounted and the download folder removed.
- A staging folder holds `.staging.pid` (the browser) and, once the helper runs, `.swap.pid` and the `relaunch` request.

## The swap (`swap_app.sh`)

The helper is started when the update is staged, detached (`/bin/sh swap_app.sh PID CURRENT STAGED BACKUP LOG MODE REQUIREMENT`), and waits for the browser's PID to exit (no time limit: it polls, then more slowly). It then:

1. writes nothing until the browser is gone; reads whether the `relaunch` request exists (**"Restart to update" creates it; a quit that is called off, or that does not happen within two minutes, removes it**, through `AddClosingAllBrowsersCallback`, so no flag stays set and a later quit does not relaunch);
2. checks both bundles exist and are not links, and the backup path is free;
3. re-checks the staged bundle with `codesign --verify --deep --strict -R<requirement>` (the release's Team ID and identifier), right before the swap;
3b. looks for the app's executable running from `CURRENT/Contents/MacOS/` (Chromium's own relaunch, a click on the Dock, between the quit and now): if it runs, nothing moves and nothing is opened; the staged update stays, the relaunch request goes, and the helper writes that browser's process id into `.staging.pid` and waits for it instead. Two seconds after its start that browser looks for a staging folder that names it (`FindPendingUpdate`) and shows "Restart to update" at once, without a download (`Updater::Adopt`).

   **Nothing else is waited for.** Other processes that still run from `CURRENT/Contents/` are what the quit browser left, such as its crash reporter: a rename does not disturb them, and step 6 keeps the previous bundle while one has its files open. Until 0.1.6 the script waited for them, at most 150 polls, which was meant for the two and a half seconds the crash reporter was seen to stay. In the owner's update from 0.1.5 to 0.1.6 (2027-01-02, from the script's log and launchd's) something outlived the whole wait: 32 seconds until a click on the Dock opened the old app, which then **deleted the finished update and downloaded it again**, and 44 seconds from the quit to the new app the second time. `codesign` took 0.2 seconds of that, Gatekeeper's look at the first start 0.9. Which process stayed is not known. (0.1.3 and 0.1.4 took the crash reporter for a launch, so no update ever went in, on Restart or on a plain quit; found in the release, 2026-12-20.) **0.1.6 has the old script, so the update from 0.1.6 is the last slow one.**
4. `mv CURRENT BACKUP` (TERM, HUP and INT are ignored around the two renames, so a signal cannot leave nothing at `CURRENT`); if that fails, nothing changed (and the old app is opened if a restart was asked for); it checks that nothing appeared at CURRENT, then `mv STAGED CURRENT`; if that fails, `mv BACKUP CURRENT` restores the previous app;
5. only if the request exists, opens the new app **once** (`open CURRENT --args --restore-last-session` plus the switches the request file lists: the browser writes its own switches into it, filtered as Chromium filters its restarts, so a copy started with `--user-data-dir` comes back with it; found in the live test) and keeps the previous one until the new one has started and stayed up for five seconds; if it does not, the previous one is put back and opened;
6. deletes the previous bundle only when no process has a file of it open (`lsof` on its executables, framework binary and helpers: a renamed bundle keeps its old arguments, so a look at process arguments would never find it; without `lsof` it falls back to the arguments), then the staging folder and, after a success, its own folder (the script and its log; a failure keeps them).

The timing knobs the tests use (`CRESCENT_SWAP_LAUNCH_POLLS`, `_STAY_UP`, `_BACKUP_POLLS`) are read only when the mode is not `normal`; the release's helper ignores the environment.

Nothing is set in Local State for the relaunch (the earlier plan set Chromium's restart-last-session preference: a quit that did not happen would have left it set). Arguments are passed as arguments, never as shell text (`tests/update_swap_script_test.py` uses names with spaces, quotes and `$(...)`). It is two renames, not one atomic exchange: for a moment `CURRENT` does not exist. `renamex_np(RENAME_SWAP)` would close that gap and can replace the script later.

If the app's folder is not writable by this person (or the app is not at a path named `Crescent Browser.app`, for a test copy `Crescent Dev.app` or `Crescent QA.app`, or is mounted or translocated), the verified DMG is left in the download folder and **opened in Finder**; the row says "Open the installer for v0.1.2" and Settings says to drag Crescent Browser to Applications.

## Windows

The release is installed per user, in `%LOCALAPPDATA%\Crescent\Application`, by Chromium's own installer (`mini_installer.exe`, which unpacks `setup.exe` and runs it). Chromium's installer does its work in two parts of very different length: unpacking, about half a minute, and putting the files and registry entries in place, about a second. So the update runs the first part while the person browses and only the second after the browser has quit.

**Staging** (`updater_install_win.cc`): the release's `.exe` is downloaded and its size and SHA-256 are compared with the signed manifest, as on macOS. The browser makes a folder `%LOCALAPPDATA%\Crescent\.CrescentUpdate-<random>` (on the volume of the installation, so that the later moves are renames) and runs the installer with `--crescent-stage=<folder>`, at a lower priority, in a job that ends with the browser. `setup.exe` unpacks into `<folder>\source`, copies itself to `<folder>\setup.exe` and writes the file `staged` last: the application id, the release and its build number. A folder without that file was not finished. The browser compares these facts with its own application id and with the manifest's version. Nothing that is installed is touched, and nothing is written to the installation's registry entries.

**The installation** (`staged_setup_win.cc`, in `setup.exe`): the staged `setup.exe` starts at once with `--crescent-apply=<folder>` and waits for the browser's process to end, then until no program runs from the installed files (Windows refuses to open a program in use for writing). It then runs Chromium's ordinary installation from the unpacked files, with its checks, its registry entries and its way back when a step fails, and, only if the request file exists, opens the browser once with `--restore-last-session` and the switches the last one had. An installation that fails (a virus scanner holds a new file for a moment) is tried again for a few seconds; then the browser opens as it was.

| Case | Result |
| --- | --- |
| The browser is opened again before its files are replaced | nothing is changed; the update waits for that browser, which offers the restart two seconds after its start (`FindPendingUpdate`) |
| Windows shuts down | nothing is begun while it does (`SM_SHUTTINGDOWN`); the next start finds the finished folder, starts its `setup.exe` again and offers the restart, without a download |
| Another Crescent with its own data folder runs from the same files | the person who asked for the restart gets the browser back, not updated, after 15 seconds; the update goes on waiting |
| Two browsers staged the same release | the second `setup.exe` finds it installed and ends |
| The browser is uninstalled while an update waits | the uninstaller removes the staging folders first, and a waiting `setup.exe` ends |
| Less than 2 GB free | "The update could not be installed. (there is not enough free disk space: it needs 2 GB)" |

**Two traps in Chromium's installer**, both changed by patch 0020. It compares the new version folder with the installed one by file names and sizes only, and does nothing when they match; two Crescent releases often share Chromium's version, and with it the folder's name, so an update could have been skipped without a word. The comparison is now made only between copies of the same release (`crescent-version` and `crescent-update-build` in the two folders). And it calls an installation of the same Chromium version a repair that the person asked for, which makes every shortcut again, also those they deleted; an in-app update does not.

**Who is the release.** The application id (AppUserModelID) takes the place of the bundle identifier: `CrescentBrowser.Crescent` updates itself. A development build, installed or run from its build folder, does not, and honors the three test switches as on macOS. The release tools write the two files beside `chrome.dll`; the browser reads its version and build number there.

**Trust.** There is no Windows signing certificate yet, so Windows itself vouches for nothing. An update is trusted by the signed manifest alone (its Ed25519 signature and the SHA-256 of the whole installer), which is checked before anything of the file runs. With a certificate nothing here changes: the manifest is made after the installer is signed.

**What macOS has and Windows does not:** the previous version is not kept until the new one has started. Chromium's own updates on Windows do not do that either.

**v0.1.6 has no updater on Windows**: the release after it must be installed by hand once, over v0.1.6.

**Tests:** `staged_setup_smoke` (whose turn it is, reopening, uninstalling, a second browser; in temporary folders), `updater_smoke` and `update_logic_smoke` (the rules), and `tools/windows-updater-qa.mjs`, which installs one release, updates it to the next by About's button, by a plain quit, by ending the browser and after a shutdown in between, and uninstalls.

## Only the release updates itself

`com.crescentbrowser.macos` updates. `.dev`, `.qa` and `.qa.<run>` copies show "Updates are off for test copies" and never fetch. For tests, a non-release copy honors `--crescent-update-test` (turn it on), `--crescent-update-pointer-url=<url>` (a local server; the manifest and the installer are read next to it) and `--crescent-update-test-key=<id>:<base64>` (one more active key, for a throwaway signer). **The release identity ignores all three.**

## Network

Two traffic annotations, pinned in `request_policy.cc`:

- `crescent_updater`: HTTPS only, to `crescentbrowser.com` (the pointer), `github.com` **under `/Crescent-Browser/crescent-browser/releases/download/` only** (manifest and installer URLs), and the hosts GitHub redirects release downloads to: `release-assets.githubusercontent.com` (today: `curl -sI` on the `desktop-v0.1.1` installer answers 302 to it) and `objects.githubusercontent.com` (GitHub's older host, so a switch does not break updates). Never loopback.
- `crescent_updater_test`: loopback only. The service uses it only when the running app is a test copy started with `--crescent-update-test`; the release identity never makes a request with it, and the policy lets it reach nothing else.

The policy otherwise only restricts Google-owned hosts, so these hosts were already reachable; the pin makes the updater's annotations unable to reach any other. Requests send no cookies and no identifier; a cache bypass keeps a stale pointer from hiding a release. The redirect's final URL is checked too. An HTTP error status is reported as "Couldn't check for updates (the server answered 404)", not as "offline"; a request the browser's own policy blocked says so.

## UI

- **Sidebar row** (`updater_row.cc`, added in `vertical_tab_strip_region_view.cc` below Now Playing and above the Space bar; an empty never-visible view on Linux): visible for `available`, `downloading`, `preparing`, `ready`, and during a re-check while an update is on offer. A found update downloads by itself: "Downloading v0.1.2 (45%)" → "Preparing v0.1.2" → "Restart to update to v0.1.2" → click restarts. "Update available · v0.1.2" is what a download that failed leaves; a click retries. A small × hides it until a newer version. It is a button with an accessible name equal to its text; the × has its own name.
- **Settings > About** (`crescent/updater/version_updater.cc`, in place of Chromium's files for each platform): the status maps onto Chromium's own strings, so no WebUI edit. "Checking for updates…" (spinner), "Crescent Browser is up to date", "Updating Crescent Browser (45%)" (spinner) while downloading, "Nearly up to date! Relaunch Crescent Browser to finish updating" with the Relaunch button (which restarts to update) once staged. An update that is on offer is shown as `DEFERRED`: its message ("Crescent Browser v0.1.2 is available"), **no spinner and no icon**; About starts the download itself when a check it asked for finds one (once, `install_when_found_`), and the sidebar row offers the click. When only the installer could be staged the message is "Open the installer and drag Crescent Browser to Applications to update to v0.1.2" with no Relaunch button. Test copies show "Updates are off for test copies" as a plain message, not the enterprise icon `DISABLED_BY_ADMIN` draws. Errors use `FAILED_HTTP`/`FAILED_DOWNLOAD`, which have no icon and no "Learn more" link to Chrome's help. A "Download v0.1.2" button in About would need a change in the WebUI page (`about_page.ts`): not done. The version line reads "0.1.1 · Chromium 160.0.8171.0 (…)".

## Failure cases

| Case | Result |
| --- | --- |
| Offline or timeout | "Couldn't check for updates. Crescent Browser couldn't reach the network."; retried in 1 h |
| The server answers an error (404, 500) | "Couldn't check for updates (the server answered 404)." |
| A redirect to another host, or the browser's own network policy blocks the request | "Couldn't read the update information" with the reason |
| Pointer not schema 1, wrong repository, wrong tag shape, or over 64 KiB | "Couldn't read the update information." |
| No installer for this Mac's arch in the pointer | the same, with the reason |
| Manifest does not verify (any reason code) | "The update information could not be verified, so it was ignored (bad-signature)." Nothing is offered |
| Manifest expired or not yet valid, and newer than this app | "... out of date for this computer's clock. Check the date and time in its settings." |
| Manifest expired but not newer than this app | up to date, no message |
| Manifest older or equal (`rollback`) | treated as up to date |
| macOS too old, or not in the rollout yet | nothing offered, no error |
| Download fails, is cut off, or is larger than the manifest says | "The update could not be downloaded."; back to available; folder removed |
| Size or SHA-256 differs (a body larger than the manifest's size is `size-mismatch` too) | "The downloaded update failed its safety checks and was thrown away (sha256-mismatch)." |
| Mount, identifier, version or `codesign` check fails | the same, with the reason; unmounted; nothing staged |
| Copy fails (disk full) | "The update could not be installed." |
| Swap script cannot start | the staged update stays; "could not be installed" |
| Quit is cancelled (an unsaved-work prompt) | the relaunch request is taken back; the update stays staged and applies at the next quit |
| Browser crashes or is killed while staged | the helper swaps when the process is gone (no relaunch) |
| The new app does not start or does not stay up (relaunch) | the previous app is put back and opened |
| The staged bundle fails the re-check before the swap | nothing changes; the old app opens again if a restart was asked for |
| `mv STAGED CURRENT` fails | the previous app is moved back and opened |
| Both moves fail | the log names where the previous app is (exit 2). This is the one case without a clean answer; it needs a writable parent, which was checked before staging |

## Phase 2

**What is not compiled:** every file in `chromium/crescent/updater/` except `updater_policy.h`, `updater_smoke.cc` and `swap_app.sh`, and every hunk of `chromium/patches/0011-in-app-updater.patch`. The patch was written by hand against the pinned tree's current files and applies cleanly to them (`git apply --check`); after it compiles, `tools/export-chromium-patches.py` folds the hunks into the area patches and removes `0011`. The service, the row and the macOS half are compiled only on macOS (`BUILDFLAG(IS_MAC)` guards and Mac-only sources; off macOS the row is an empty hidden view and the preferences still register), so Windows and Linux link without them.

**The risky parts:**

0. **Chromium's own restart paths.** Only the About page's Relaunch is routed to "Restart to update". `chrome::AttemptRestart` (chrome://restart, the flags page's Relaunch) still relaunches the old app on its own; the swap script notices that app running from `CURRENT` and leaves the staged update for the next quit, so nothing is lost, but that restart does not apply the update. Routing `AttemptRestart` needs a change in Chromium's lifetime code; not done.

1. Where the service is linked: its sources are added to `//chrome/browser/ui/views/frame:browser_view` with a separate `sources +=` (so a rebase of the long source line does not conflict); other targets (`help`, `settings`, `prefs`, `chrome_browser_main`) only include its headers. Undefined symbols or a dependency cycle are possible.
2. `SimpleURLLoader` with `g_browser_process->shared_url_loader_factory()`: whether a redirect hop passes through the request policy, and whether `GetFinalURL()` is the final host. Both annotations (`crescent_updater`, `crescent_updater_test`) must be added to `tools/traffic_annotation/summary/annotations.xml`, and the auditor must accept them.
3. Thread-pool use of `Process::WaitForExitWithTimeout` (needs `base::WithBaseSyncPrimitives()`), `base::LaunchProcess` with the `sh -c 'exec "$@"'` wrapper, and unsafe-buffer warnings in `//crescent` code compiled inside `browser_view` (the code avoids raw pointer arithmetic and uses the span `ReadAtCurrentPos`).
4. `hdiutil attach -nobrowse -readonly -noautoopen`: macOS 27 prints a deprecation notice for its options ("use `diskutil image attach`"); it still worked on the `desktop-v0.1.1` DMG, but check the exit code and output, and have `diskutil image attach` as the next choice.
5. The `codesign -R` requirement text, and `spctl --assess --type execute`, against the real `desktop-v0.1.1` app (does `spctl` accept the copy offline? is the ticket stapled to the app or only to the DMG?).
6. `AttemptExit()` with the relaunch request: that the windows come back through `--restore-last-session` (pins, Spaces, split views); that `AddClosingAllBrowsersCallback(false)` really fires for a cancelled quit; that `open` of the swapped bundle from the detached helper starts the app once.
7. Whether Chromium's Mac `AppController` or a "Relaunch" prompt competes with the helper (it should not: it is a normal quit).
8. The BoringSSL `ED25519_verify` header path, `base::apple::OuterBundle()`, and a plist integer for `CrescentUpdateBuild`.
9. The sidebar layout: the row's height and margins above the Space bar, its look in each theme, VoiceOver reading.

**Phase 2 steps (the build queue on this Mac: one Chromium build at a time, `--jobs 4`, the build lock taken first; the builder never touches `out/` other than through the queue):**

1. Apply the patch, compile, fix errors. Run `request_policy_smoke`, `updater_smoke`, `update_logic_smoke` and the CMake tests.
2. **The live test runs on test copies only**, because a test copy (`com.crescentbrowser.macos.dev`, from `tools/package-macos-dev.py`) never updates by default and the release identity (`com.crescentbrowser.macos`) never reads a test switch. The build makes one dev-identity app; the test needs two versions of it, and the second is a repackaging, not a second Chromium build:
   1. Make a **throwaway signing key** outside the repository (`update_manifest.py keygen`). It is never pinned in the browser: a test copy adds it for its own run through `--crescent-update-test-key=<id>:<base64 public key>`, and `UpdaterService` adds it to the built-in keys only when `HonorsTestSwitches` (test identity and `--crescent-update-test`); the release identity builds `keys_` from `BuiltInKeys()` alone, so it can never accept a test key (`updater_smoke` and the code review check the gate; the real key is `release/update-signing-keys.json`).
   2. In a scratch folder outside `~/Downloads` (on the internal SSD; delete it afterwards): copy the dev app twice, `A/Crescent Dev.app` and `B/Crescent Dev.app` (a test copy is never named like the release; it updates in place under its own name), and set their `CFBundleShortVersionString` to `0.1.1` and `0.1.2` and (to test the signed build number) `CrescentUpdateBuild` to `1` in A and `2` in B (one run with A's key missing, to test the Local State fallback). Re-sign both ad hoc (`codesign --force --deep --sign -`). Both keep the `.dev` identifier, which a test copy requires of the app inside the installer. Put B in a DMG as `Crescent Browser.app`, the name the installer must hold (make an empty read-write image, attach it with `-nobrowse`, `ditto` B into it under that name, detach and convert, so no folder outside the image ever holds a test copy with the release's name; no notarization: a test copy skips `spctl` and checks `codesign --verify --deep --strict` only).
   3. Serve a folder on `127.0.0.1:PORT` (a plain static server) with `releases.json` (`schemaVersion 1`, the repository, `release.tag` `desktop-v0.1.2`, a macos-arm64 download named `Crescent-Browser-v0.1.2-macos-arm64.dmg`), `Crescent-Browser-v0.1.2-macos-arm64.dmg.update.json` (made by `update_manifest.py create`, signed with the throwaway key: build 2, version 0.1.2, platform `macos`, the real size and SHA-256, a 90-day validity, a `url` that is a valid https GitHub release URL, because the test copy fetches the file next to the pointer instead) and the DMG.
   4. Install A in `<scratch>/Apps/Crescent Dev.app` (a test copy's own name, not under `/Volumes` or translocated, in a writable folder: the in-place path) and start it with `--user-data-dir=<scratch>/profile --crescent-update-test --crescent-update-pointer-url=http://127.0.0.1:PORT/releases.json --crescent-update-test-key=...`. Give it data: two Spaces, a pin, an open page, a cookie, a downloaded file.
   5. About says "up to date" while the pointer names 0.1.1. Serve 0.1.2: within a minute (the test copy's first check delay is one second, then the 8 h timer; Check for Updates is immediate) the sidebar row appears above the Space bar; check the accessible names.
   6. The download starts by itself: progress shows; the staging folder `.CrescentUpdate-*` appears next to the app with `.staging.pid` and `.swap.pid`; nothing else in the app folder changed; "Restart to update to v0.1.2" appears; a second browser start with the same app folder (another `--user-data-dir`) does not delete the staging folder.
   7. **Plain quit:** quit with Cmd+Q. The helper swaps; nothing opens; `Info.plist` on disk says 0.1.2; the previous bundle and the staging folder are gone; open the app by hand: the windows, Spaces, pin, page, cookie and file are as they were (the staged copy was verified, nothing is migrated).
   8. **Restart:** repeat from A; click "Restart to update": the app quits, comes back **once** as 0.1.2 with its windows (`--restore-last-session`); About says 0.1.2. Then: a cancelled quit (a page with a `beforeunload` prompt, answer Stay): the `relaunch` file is gone, and a later Cmd+Q applies the update without opening anything.
   9. Failures, each from a fresh A: a flipped byte in the DMG (`sha256-mismatch`, nothing staged, the row offers a retry); a DMG one byte longer or much longer (`size-mismatch`); a manifest signed by another key (`bad-signature`); a manifest whose arch is `x64` (`wrong-target`); an expired manifest for a newer version (the clock message) and for the running version (no message); an app with another bundle identifier or version inside the DMG; a symlink as `Crescent Browser.app` in the DMG; a read-only app folder (the installer opens in Finder, the row says to open it); killing the browser during the download, during "Preparing" (the next launch detaches the mount, however young: the download folder names its owner process in `.owner.pid`, and a folder whose owner is gone is cleaned at once) and while staged (the helper swaps; no relaunch); a staged bundle whose signature is broken after staging (the helper's re-check refuses, A stays); a new app that does not start (rolled back); Dismiss, restart the browser (the row stays hidden), then serve 0.1.3 (it returns); the server answering 404 for the manifest ("the server answered 404").
   10. With no test switches the dev copy shows "Updates are off for test copies" in About (plain message, no enterprise icon), no row, and no request in the network log. The release-identity gate is checked by the policy smoke (`HonorsTestSwitches` is false for it) and, once, by running an official build from a scratch location with the switches: nothing changes.
3. After the first release that carries the updater is published, and a **spare** Mac or user account has the previous release installed in `/Applications`: the real path, from the real GitHub release, once: pointer on the website, manifest and DMG from GitHub (302 to `release-assets.githubusercontent.com`), the real Team ID, `spctl`, then both a plain quit and a restart. This is the only test of the release identity and the real signature, and it cannot be done earlier. Users of `desktop-v0.1.1` have no updater, so that machine must have the first updater release installed by hand and then be offered the next one.

## Decisions still open

1. **About's wording.** Chromium's strings are kept; "Download v0.1.2" in About, or "Downloading v0.1.2 (45%)", needs a change in `about_page.ts`.
2. **The 90-day validity** means a release that is more than 90 days old and not replaced stops being offered by a person who has not yet updated to it (they see the clock message). Re-signing an old release's manifest extends it; the release tool's `--valid-days` is capped at 90 by the format.
3. **`spctl` offline.** If `spctl --assess` rejects a staged copy whose ticket is stapled only to the DMG, phase 2 must pick between `spctl` on the mounted app, `codesign --check-notarization`, or dropping the gate.
