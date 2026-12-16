# Plan: an in-browser updater with delta updates (macOS first)

**Superseded (owner decision, 2026-12-16): Crescent uses the in-house updater of [`in-app-updater.md`](in-app-updater.md), not Sparkle.** This plan stays as the record of the Sparkle analysis (deltas, Autoupdate, the soft expiry rule); none of it is built.

Status: plan, 2026-11-26; updated 2026-11-27. Nothing here is implemented yet. Since it was written, the Chromium rebase to 160 (#152) and the benchmark harness (#155) are merged; the release workflows are still on a local, unpushed branch, so no release has been built by CI yet. Owner decisions are marked **Decision**. The Sparkle behaviour described was checked against Sparkle's `2.x` source (`SUUpdateValidator.m`, `SPUUpdaterDelegate.h`, `Autoupdate/AppInstaller.m`, `SPUUpdater.m`) and its documentation on 2026-11-26.

## Why

- **No updater today.** Every update means downloading a 162.6 MiB DMG and dragging it in by hand.
- **Arc updates itself.** Arc uses Sparkle 2: it checks every 8 hours and installs on quit. Its delta from 1.174.2 to 1.174.3 (a Chromium security bump) is 26.3 MB, against a 470 MB full download (https://releases.arc.net/updates.xml).
- **Chromium now ships security refreshes weekly** (see the rebase plan), so updating by hand cannot keep up.

What already exists:
- **The manifest spec.** A signed update-manifest format is specified in `docs/releases.md` ("Update manifest format (version 1)").
- **Tooling and keys.** `tools/release/update_manifest.py`, the pinned public key in `release/update-signing-keys.json`, and conformance vectors in `tests/fixtures/update-manifest-vectors.json`.
- **Not built, and no longer planned:** the Sparkle integration. The in-house updater (the verifier, the download, the install and the UI, without Sparkle or deltas) supersedes it: see [`in-app-updater.md`](in-app-updater.md).

## Options considered

| | Sparkle 2 | Chromium's updater (Omaha 4) | Our own |
|---|---|---|---|
| Used by Chromium browsers on macOS | Arc (2.9.4), Brave (most users), Vivaldi | Chrome; Brave behind a flag since 2024 | — |
| Deltas | BinaryDelta (bsdiff per file); falls back to the full update | Zucchini: no Mach-O support, so macOS gets raw byte matching | Write ourselves |
| Admin rights, moved apps | Handled | Handled, by a separate updater app, launchd jobs and a privileged helper | Write ourselves |
| Server | Static files | A protocol 4.0 server that signs every response online (CUP); no maintained open-source server found | Static files |
| In a fork | A framework in the bundle (MIT, about 3 MB) | Off unless `is_chrome_branded`; we would replace all of `chrome/updater/branding.gni` and the CUP keys in shared `components/update_client` code (about 110k lines) | — |
| Privacy | IP, time, feed URL, `User-Agent: Crescent/<v> Sparkle/<v>` | Hardware, OS, cohort, per-day counting fields | Ours to choose |

**Decision 1: Sparkle 2 on macOS.** Omaha needs an online signing server and a large fork. Our own updater would re-implement the security-critical parts Sparkle already fixed: 2.9.2, 2.9.5 and 2.9.6 were security releases.

## Trust model

### What Sparkle checks, and what it doesn't

- **Either one passes.** Sparkle accepts an update if its Ed25519 signature (`SUPublicEDKey`) verifies, *or* if Apple code signing matches ("Either DSA must be valid, or Apple Code Signing must be valid", `SUUpdateValidator.m`).
- **The keychain is unprotected.** When EdDSA passes, Sparkle does not insist on the same team or designated requirement. So Sparkle alone does not protect the Safe Storage keychain continuity that `docs/signing.md` relies on.
- **A Developer ID-signed DMG with a matching team passes Sparkle's pre-check with no Sparkle key at all** (`validateDownloadPathWithFallbackOnCodeSigning`). Signing the DMG, which `docs/releases.md` already asks for, therefore makes the Developer ID alone enough for Sparkle.
- **The browser never sees the file.** No delegate method sees the downloaded or extracted file. Download, extraction and validation run in Sparkle's separate `Autoupdate` process, and every delegate callback gets only an `SUAppcastItem`.

### Crescent's second gate, bound to the bytes

- **Manifest v2 lists every enclosure** of the update: the full DMG and each delta, each with its URL, exact length and `sparkle:edSignature`. It also carries:
  - the build;
  - the engine milestone (the rebase plan's roll-forward-only rule);
  - the minimum OS;
  - the hardware architectures it is for (from the Intel plan);
  - optionally `appTreeSha256`, the installed app's hash tree, which `make_dmg.py` already computes.
- **The delegate checks the manifest before Sparkle downloads anything.** `bestValidUpdateInAppcast:` verifies the manifest (Ed25519 with BoringSSL against keys compiled into the browser, plus the existing vectors and new v2 vectors). It then rejects any appcast item whose enclosures, lengths or Sparkle signatures are not exactly what the manifest lists.
- **Sparkle then checks the bytes** against that same signature, before extraction (`SUVerifyUpdateBeforeExtraction = YES`). The bytes Sparkle installs are therefore the bytes the manifest key vouched for.
- **The designated requirement is checked where the app is installed.** Requiring the new app to keep the running app's designated requirement can only happen inside `Autoupdate`. That needs a small patch to Sparkle (MIT) that requires both checks. **Decision 2.**

### What an attacker needs

Control of the feed, plus:
- **the manifest key,** which is offline (below);
- **and** either the Sparkle key or the Developer ID;
- **and**, once the Decision 2 patch lands, a build that matches the designated requirement.

### Keys

| Key | Purpose | Where it lives |
|---|---|---|
| `crescent-update-key` | Manifest signing | **Offline.** It never goes into CI: the owner signs manifests on the release Mac when publishing. A standby key is pinned and backed up before the first updater release (`docs/signing.md` already asks for it). |
| Sparkle EdDSA key | Archive and delta signing | Separate from the manifest key. It may live in the `browser-release` environment, because it is not enough alone. |
| Developer ID | Code and DMG signing | As in `docs/signing.md`. |

There is one runbook per key, covering loss and compromise.
- **A lost manifest key with no standby** strands every install, because only the browser can update its own pinned keys.
- **A compromised Sparkle key** is rotated with Sparkle's one-factor-at-a-time rule.

### Freshness and replay

- **The feed is signed.** `SURequireSignedFeed = YES` (Sparkle 2.9+). The text and links shown to the person come only from the signed manifest.
- **Expiry is soft (Decision 6, recommended).** An expired but newer manifest still installs, and the browser marks itself "update information is stale". A hard block would leave the person on an older, less safe build, and a wrong clock or a month without a release would stop all updates.
- **The real alarm for a frozen feed** is Chromium's outdated-build detector (8 weeks in `upgrade_detector_impl.cc`). It is off in unbranded builds, because `enable_update_notifications = is_chrome_branded` in `chrome/browser/buildflags.gni`, so a patch must turn it on.
- **Re-signing.** If no release ships for 3 weeks, the owner re-signs the current manifest. A reminder issue is opened by the same read-only watch job as in the rebase plan.

## Versions and loops

- **`CFBundleVersion` must change.** Chromium writes `@BUILD@.@PATCH@` (`build/apple/tweak_info_plist.py`), so two Crescent releases on one Chromium patch look equal to Sparkle. Set it to the Crescent build number, and audit what reads it first.
- **Three copies of the build number must agree:** `CFBundleVersion`, `sparkle:version` and the manifest's `build`. `verify.py` asserts all three from the built DMG.
- **No retry loop.** The client stops after one failed install of the same build, and shows "update failed" with a log, instead of downloading 163 MiB every day.
- **Channel switching.** Moving from beta to stable keeps the installed beta until stable's build passes it. Moving the other way is a fresh install.

## Delivery

### Hosting (Decision 3)

- **Why a separate host.** The repository is private: its release assets need a token, and `releases/latest` returns 404 without login.
- **Recommended:** `updates.crescentbrowser.com` on the project's own Cloudflare account (R2 and a custom domain).
- **Layout:**
  - `/<channel>/macos-<arch>.xml`, the appcast: `arm64` and `x64` (Intel plan), `stable` first;
  - `/<channel>/<version>/<file>.dmg`;
  - `/<channel>/<version>/deltas/<from>-<to>.delta`.
- **Publish order.** Archives and deltas first, then the appcast. Archive URLs never change, and the appcast is served with `Cache-Control: no-cache`.
- **Who publishes.** A dedicated job, run when the owner publishes the draft. It uses upload credentials scoped to the update bucket and kept in the `browser-release` environment.
- **Host logs.** Retention is stated in `docs/privacy.md`. Aggregate request counts by appcast path (version and architecture) are disclosed if used; the Intel sunset trigger needs them.

### Deltas

- **How they're made.** BinaryDelta format 4. Each delta is applied and checked against the full build before signing (`BinaryDelta apply`, then compare tree hashes). Sparkle falls back to the full DMG when a delta fails.
- **Which builds get one.** Every published build of the same target from the last **30 days**, not "the last 3 builds": at a weekly cadence, three builds is three weeks. Keep the published DMGs on the update host for this.
- **Expected sizes (inferred).** About 10–30 MB for a security refresh, 60–110 MB for a Chromium milestone. For comparison, Vivaldi's, Brave's and Arc's are 8.4%, 11.7% and 5.6% of their full downloads.
- **Memory.** bsdiff needs about max(17n, 9n+m) bytes, roughly 4.4 GB for our 256 MB framework. Measure time and peak memory on the release runner before committing to it. The Intel plan keeps updates thin per architecture, so the 500 MB universal framework is never diffed.

### Notarization

- **The app gets its own ticket.** Staple the app itself before building the DMG, so an app installed by Sparkle carries a ticket and passes Gatekeeper offline.
- **Test.** `spctl --assess` on a delta-patched app, offline.

## In the browser (`chromium/crescent/updater_mac.{h,mm}`, plus a small patch)

### Embedding

- Vendor the current Sparkle `2.x` stable (2.10.1 today; 2.11, in beta, adds `sparkle:bundleIdentifier` for signed feeds). Pin it by SHA-256 and put its LICENSE in the credits.
- Thin it to the build's architecture, so the strict per-file architecture check in the Intel plan still holds.
- Embed it in `Crescent Browser Framework.framework/Versions/<v>/Frameworks/Sparkle.framework`, where Brave loads it.
- Remove the XPC services, which only sandboxed apps need.

### Glue

- One `SPUUpdater` lives in the browser process, with a custom `SPUUserDriver`: Crescent's own UI, not Sparkle's windows.
- `feedURLStringForUpdater:` returns the channel and hardware-architecture URL.
- `bestValidUpdateInAppcast:` is the manifest gate (above).

### Staged updates and the kill switch

- **Don't take over install-on-quit.** Returning YES from `updater:willInstallUpdateOnQuit:immediateInstallationBlock:` "stalls the current update cycle and prevents future update cycles", and Sparkle "will always attempt to install the update when the app terminates". Holding that block would mean a person who never quits never learns of a newer fix, and a withdrawn build still installs.
- Instead, "Relaunch to update" uses the user driver's ready-to-install reply.
- **Superseding a staged build.** On each check, a staged build that the signed feed no longer lists, or that the manifest marks `withdrawn` (a new v2 field), is discarded and replaced.
- **Prove it first.** That this is possible in Sparkle must be shown by a spike. The end-to-end test: build N staged, N withdrawn, N+1 published.

### Upgrade notification

- **What has to be switched on.**
  - A patch enables `enable_update_notifications` for Crescent.
  - The upgrade detector gets its signal from the updater, with Chrome's escalation at 1 h, 2 d, 4 d and 7 d.
  - `CurrentlyInstalledVersion()` (replacing `updater_no_updater.cc`) reports the staged version.

### Relaunch

- **One relaunch path.** Chromium's relauncher, which waits for exit and then launches the old path, must never run alongside Sparkle's install. Brave relaunches through Sparkle for this reason.
- **The session is restored.** The quit that installs saves the session. `kWasRestarted` is set only at the point of no return (`OnAppExiting`), never when the person asks.
- **A cancelled quit disarms everything.** If a `beforeunload` prompt, a download prompt or an unsaved-edit prompt cancels the quit, both the flag and the install are cleared, so a quit hours later does not relaunch unexpectedly.
- **Test:** relaunch keeps `--user-data-dir` and the other arguments when present.

### Several users, several instances, several copies

Sparkle's state is per macOS user and per bundle ID, while the bundle is shared.
- **Another user or instance is running.** Before installing, the browser lists every running process from this bundle path, for all users. If another one is running (fast user switching, or a second instance on another data directory), the install waits.
  - The `code_sign_clone_manager` already keeps a running browser's own code valid. Helpers newly started from a replaced bundle are the risk this guards against.
- **Two copies installed.** A second copy of the app is detected and reported in About.

### No admin rights, MDM

- **No admin rights.** If the person can't write to the app's folder, Sparkle asks for an administrator password. If no install can happen for 7 days, the browser shows a persistent "Crescent can't update itself" banner with the reason and a link to the DMG.
- **MDM.** Managed defaults on `com.crescentbrowser.macos`:
  - Sparkle's `SUEnableAutomaticChecks` and `SUAutomaticallyUpdate`;
  - a Crescent key, `UpdatesDisabled`, that hides the UI and stops checks.
  
  A published page describes managed deployment.

### Where the app lives

- **Not in Applications.** A translocated or DMG-run app is refused with a "Move to Applications" message. Chromium's own offer to copy itself out of a disk image (`MaybeInstallFromDiskImage`) stays.
- **Low disk.** Check free space for the download, the extracted copy and the old app before downloading, and stop with a message if there isn't enough.
- **Tests:** a small writable volume, and an app on an external drive.

### A bad update that crashes at launch

- **The problem.** The updater runs inside the browser, so a build that crashes at launch can never fetch its own fix.
- **Detect it outside the framework.** The outer executable (`chrome_exe_main_mac.cc`, a 52 KB stub that loads the framework) counts launches that end before the first window, using a marker file in the user data directory.
- **Recover through Sparkle alone.** After 3 such launches in a row, the stub starts Sparkle's standalone updater against the feed, without loading the browser.
- **Roll forward only.** The fix is a newer build; profiles are not downgraded (rebase plan).
- **Limit the blast radius.** Rollouts start small (`rollout` 0.1), and publishing needs one update installed over a real profile.

### Observability without telemetry

- **A local log.** A local update log (`chrome://crescent-update` or an About page "Details" view) shows the last checks, downloads, delta failures and install results, with no network reporting, for people to attach to bug reports.
- **Unseen network traffic.** Sparkle's traffic does not go through Chromium's network service: in-browser proxy settings and `tools/chromium-network-observe.mjs` don't apply. `docs/privacy.md` says so, and lists the endpoint, the exact headers seen (checked with a proxy or `nettop`) and the host's log retention.
- **No system profiling:** `SUEnableSystemProfiling = NO`.
- **Check interval.** 24 hours or 8 hours (**Decision 5**).

### Settings

About › Updates: "Update automatically" (default on, as in Arc), the channel, and the last check. **Decision 4:** automatic install on quit by default.

### Signing and packaging

- **Signing rules.** Add rules for `Sparkle.framework`, `Autoupdate` and `Updater.app` (no entitlements) to `release/signing-policy.json`, `tests/fixtures/crescent-app-layout.json` and `tests/sign_plan_test.py`.
- **Library validation.** Every part needs the same team.
  - An ad hoc hardened build can't load its own framework, so the update path can only be tested with a Developer ID build.
  - Add a team-signed **test channel**, with its own feed and test keys.
  - Assert that test keys and feed overrides cannot reach a release build: the release preflight refuses them.
- **The render probe** (open in `docs/releases.md`) also shows Sparkle loading under library validation.

## Work, as pull requests

1. **The architecture rule and manifest v2 spec.** Agreed with the Intel plan before any verifier is written: the client's architecture is its hardware's. Add the v2 fields, and vectors for all the new rules.
2. **The C++ manifest verifier.** BoringSSL Ed25519 and the canonical serializer, passing every vector, in a smoke target.
3. **Version plumbing.** `CFBundleVersion` set to the build, the Sparkle plist keys, the triple-equality check in `verify.py`.
4. **Sparkle vendoring and the signing policy.** Includes the stapled app and the render-probe extension.
5. **Release pipeline.**
   - A `sparkle` step in `build_release.py`: `sign_update`, deltas for 30 days of builds with apply-and-verify, and an appcast item with the manifest.
   - Manifest signing happens offline at publish.
   - Publishing to the update host, in order.
   - Tests in `build_release_test.py`.
6. **Browser integration.**
   - Glue and the custom user driver.
   - The kill switch.
   - The upgrade detector patch.
   - Relaunch.
   - Multi-instance detection.
   - The no-admin banner, MDM keys, the update log and settings.
7. **Launch-crash recovery** in the outer stub.
8. **End to end, on the test channel:**
   - a delta between two team-signed builds;
   - an install as admin and as a standard user;
   - a translocated app;
   - another user logged in;
   - low disk;
   - a staged build withdrawn and superseded;
   - a crash-at-launch build recovered;
   - an expired, malformed, rolled-back or wrongly signed manifest;
   - a delta that fails;
   - offline `spctl` on the result.
9. **Later.**
   - **Windows:** WinSparkle (Sparkle's appcast and EdDSA) or Omaha 4, with `mini_installer` differential packages (`create_installer_archive.py --diff_algorithm ZUCCHINI`).
   - **Linux:** an AppImage `zsync|https://…` with the existing `.asc`, then apt and rpm repositories.

## Risks

- **Superseding a staged update in Sparkle** may need a patch; PR 6's spike decides.
- **Delta generation** time and memory on a 256 MB framework.
- **Side effects of changing `CFBundleVersion`.**
- **Keeping up with Sparkle's security releases.**
- **Sparkle's traffic is unobserved:** it is outside Chromium's network stack and proxy.
- **The update path can't be tested without a Developer ID build.**
- **The browser repository is private,** so updates need the separate host.

## Owner decisions

1. Sparkle 2 on macOS.
2. A small Sparkle patch requiring both the EdDSA signature and the designated requirement.
3. The update host (`updates.crescentbrowser.com` recommended) and its log retention.
4. Automatic install on quit by default.
5. Check interval.
6. Soft expiry (recommended) or hard.
7. Manifest signing offline on the release Mac (recommended), or in CI.

## Depends on

- Developer ID signing and notarization working, the open signing work.
- The release workflows (local branch `release/three-platform-ci`).
- The Chromium rebase: the first updater release should ship on a supported Chromium.
- The Intel plan's architecture rule.
