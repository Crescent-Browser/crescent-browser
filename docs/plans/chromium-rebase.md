# Plan: move off Chromium 157, then follow Extended Stable

Status: 2026-11-26. **Decided by the owner: go straight to Chromium 160, and no Intel.** The tooling (PR 1) is built in this change; the rebase itself (PR 2) is next. Measurements without a build were made on 2026-11-26.

**Now on 160.0.8195.45 (2026-12-29).** Moved from the Dev build 160.0.8171.0 to the current Extended Stable build of the same milestone,
patch by patch, so that each patch file keeps its own edits: 494 files, 218 changed upstream, 30 conflicts resolved by hand and three
Windows icons kept as Crescent's. A development build compiles, its smokes pass, and Profiles of the old build open with nothing lost
(docs/implementation-status.md); a linked production build and the gates below are to be run before a release. What moved, and what the compiler and the running browser found:

- Upstream moved whole functions that Crescent edits: `BaseTabStripRegionView::GetTabDragTarget` (now with room above and below a
  horizontal strip), the height of a sidebar row (`TabViewVerticalLayout::GetPreferredSize`), the question whether a row is dragged (the
  layout manager's new `Controller`), and the place where `settings.toml` enters Local State
  (`ChromeFeatureListCreator::GetOrCreateMetricsServicesManager`).
- `browser_view.cc` includes `browser_process.h` for Crescent's own code, which upstream no longer needs there.
- A new component, scripts that fill custom form controls, is not registered (docs/privacy.md, "Components").
- Linux no longer has Alt+F4 in the browser: Chromium leaves it to the window manager.
- Web Data goes from version 162 to 163; its compatible version is unchanged.
- Clang now checks raw pointers inside containers that are class fields too: they are `raw_ptr`.
- The old avatar pictures are gone, number 0 with them: a Profile made with it fails a CHECK, so an import uses the placeholder.
- The model that judges notification requests became a component: `kPredictionModelComponentDelivery` is off.
- Related Website Sets no longer exist, and `set_shadow()` is `set_shadow_config()`.

## Why now

- **157 is the pin, and Google no longer fixes it.** Crescent pins Chromium 157.0.8103.51 (`tools/chromium-target.json`).
- **The release pattern changed.** Chrome moved to a two-week milestone cycle from M153 (8 Sep 2026). Every fourth milestone (156, 160, 164, 168, 172…) is an Extended Stable milestone, which gets weekly security backports for eight more weeks. Sources: chromiumdash `fetch_milestone_schedule`, https://developer.chrome.com/blog/chrome-two-week-release and https://support.google.com/chrome/a/answer/16942104.
- **157 is already behind on fixes.** Mac Stable shipped these after the pin:
  - 157.0.8103.79 (11 Nov: 83 security fixes, 5 Critical), then .80 and .81;
  - 158 (17 Nov: 204 fixes, 6 Critical);
  - 158.0.8127.88/.90 (23–24 Nov: one Critical, in Variations).
- **Who is exposed.** No public release exists yet. But the owner uses a Crescent QA build on 157 for daily browsing, including Microsoft sign-in, so the exposure is real for that person today.
- **Peers move in days.**
  - Arc shipped 158 two days after Stable.
  - Brave shipped it in one day.
  - Helium shipped before Stable day.

## Target and track

**Decided (owner, 2026-11-26): rebase directly to 160, skipping 158.** 160 is an Extended Stable milestone, so one rebase lasts through the 164 hand-over on 2 Mar. Options that were weighed (conflict counts from a 3-way merge of our patches against each tag, see "Size of the job"):

| Option | Conflicts | Gains | Costs |
|---|---|---|---|
| A. 158.0.8127.90 first | 22 files, 40 regions, 2 upstream files deleted | Fixes for daily use now; level with Arc | 158 stops getting fixes when 159 ships (8 Dec): another rebase within weeks |
| B. 159 | 34 files, 59 regions, 3 deleted | — | Two milestone rebases in six weeks, and three weeks without fixes over the holidays |
| **D. 160 directly (chosen)** | **40 files at the 160 Dev build of 20 Nov (160.0.8171.0)**; the final count comes at Beta | One rebase until 164 | The daily QA build stays on 157 until the 160 rebase is done (see below) |
| C. Every Stable (every two weeks) | — | — | Too much for one maintainer with a 98k-line patch stack |

**What 160 looks like today.** The milestone branches on **30 Nov**, Beta is **2 Dec**, early stable **9 Dec** and Stable **5 Jan 2027**. Until the branch, only Canary and Dev builds exist (Dev 160.0.8171.0, Canary 160.0.8184.0). So the rebase starts on a Dev tag and moves forward in three steps, each a small re-merge because the rebase tool's report shows exactly what moved:
1. **Now: the Dev tag.** Resolve conflicts and get a building, tested browser. The pin says `channel: Dev`.
2. **2 Dec: the first Beta tag.** Re-run the merge, resolve what changed, rebuild.
3. **9 Dec: the early-stable build,** then the **5 Jan** Stable build. From then on Extended Stable only: weekly patch-level refreshes, and one milestone rebase every eight weeks (164: Beta 10 Feb, Stable 2 Mar; 168: Stable 27 Apr; 172).

**The cost of skipping 158.** The owner's QA build is on 157, which lacks the fixes of the 157.0.8103.79 refresh (83 fixes, 5 Critical), of 158 (204 fixes, 6 Critical) and of 158.0.8127.88/.90 (one Critical). Until the 160 build is ready (early stable, 9 Dec, at the earliest), that browser stays exposed to them. Mitigation until then: use another browser for risky sites and sign-ins, and keep Crescent for the sidebar and Spaces work. If the 160 rebase stalls, the abort procedure (below) falls back to a 157 refresh (157.0.8103.81 is the last 157 build).

The other trade-offs of Extended Stable:
- Some fixes Google calls "complex" ship on Stable only.
- Features lag by up to eight weeks.
- An Extended build can sit up to four milestones behind Stable. Web Store items that need a newer `minimum_chrome_version` then won't install or update ("Gates", below).

**Decisions:**
- ~~Decision 1: the target~~ Settled: 160 directly.
- **Decision 2:** Extended Stable as the long-term track, to revisit once the patch stack is smaller.

## Size of the job (measured 2026-11-26, without building)

**Method.** The 157 originals from `.cache/chromium/src` were 3-way merged against each target's files fetched from gitiles, patch by patch, in a scratch repository (the 158 and 159 columns). The **160 column** was made by `tools/rebase_chromium_patches.py` on 2026-11-26 against 160.0.8171.0: it merges each file's whole stack at once with `git merge-file`, which splits a conflict into finer blocks than a patch-hunk 3-way, so its block counts are *not* comparable with the 158 and 159 columns. Compare files, not blocks.

**What upstream changed.** The stack touches 241 paths: 238 upstream files and 3 new ones, 44 of them 0005 assets. Upstream changed 118 of them between 157 and 158.

| Patch | Conflicts on 158 | Conflicts on 159 | **Conflicts on 160.0.8171.0 (files, blocks)** |
|---|---|---|---|
| 0001 / 0002 / 0005 / 0009 | 1 region (`accelerator_table.cc`) | same | 0001: 1 file; the rest 0 (0005's 44 assets and 0009's 15 files are clean) |
| 0003 product strings | 2 files, 4 regions | 2 files, 5 regions | 2 files, **49 blocks** (the two `.grd`/`.grdp` string files) |
| 0004 tabs and stash | 6 files, 12 regions | 12 files, 23 regions | **12 files**, 25 blocks (of 61 files, 50 changed upstream) |
| 0006 views | 8 files, 16 regions, 2 deleted | 10 files, 19 regions, 3 deleted | **15 files**, 27 blocks, 2 deleted (`tab_group_view_layout.cc`, `unpinned_tab_container_view_layout.cc`) |
| 0007 macOS | 2 files, 4 regions | same | **2 files**, 4 blocks |
| 0008 services | 3 files | 7 files | **8 files**, 8 blocks, 1 deleted (`security_page.html`) |
| **All** | 22 files | 34 files | **40 files, 114 blocks, 3 files deleted upstream** (150 of 241 patched files changed upstream) |

What else the measurement shows:
- **The most volatile area is `chrome/browser/ui/views/tabs`.** 23 of its 29 patched files changed in one milestone. Upstream is reworking vertical tabs, which overlaps Crescent's sidebar.
- **Today's tool can't do this.** `tools/apply-chromium-patches.py` uses plain `git apply`. On 158 that rejects 69 hunks in 34 files.
- **Crescent's own code will need fixes.** `chromium/crescent` includes 506 distinct upstream headers that exist at 157; **176 of them changed by 160.0.8171.0** (the report lists each). Compile breakage is unknown until a build.
- **CHECKs turn fatal.** About 1,055 `NotFatalUntil::M158` CHECKs become fatal on 158, and 9,169 by 160 (counted in the 157 tree). A CHECK that Crescent's tab, stash or session code already trips silently today becomes a crash.
- **The toolchain stays.** `build/config/mac/mac_sdk.gni`, `mac_sdk_overrides.gni` and `build/mac_toolchain.py` are byte-identical from 157 to 159. Xcode 27.2 locally and the `xcode-27` CI images are fine. Re-check at the 160 Beta.
- **Profile schemas: Web Data changes.** The report compares the database version constants. Cookies (24), history (70) and logins (43) are unchanged from 157 to 160.0.8171.0, but **Web Data goes from 160 to 162, and its compatible version too**: a 157 build cannot open a Web Data database that 160 has upgraded. That makes the "roll forward only" rule a fact, not a preference, and the upgrade gate (a recorded 157 profile opened by the new build) essential.
- **Estimate (inferred).** 1–2 days of conflicts, 1–3 days of compile fixes, 1–2 days of QA, and about 2 h for each official build.

## Order relative to the other plans

1. **Benchmark harness PR** (shared by the startup and memory plans), and **157 baselines** taken with it: startup, memory and app size, from the 157 official build in `out/Release`. Archive the 157 app and its results under `research/` before anything deletes `out/Release`.
2. **Rebase tooling** (PR 1 below).
3. **The 160 rebase** (PR 2), starting on the Dev tag and moving to Beta (2 Dec), early stable (9 Dec) and Stable (5 Jan). Then each Extended milestone (PR 3).
4. **Release CI.** The workflows on the local branch `release/three-platform-ci` are merged, and one green macOS test build on CI runs before CI is a gate for a pin. Until then, the gate is the local official build.

## Work, as pull requests

### PR 1: rebase tooling (no Chromium change): built

1. **`tools/apply-chromium-patches.py --reverse`** undoes the whole stack as one unit (`patch_stream.unapply`: it touches nothing unless the whole stack reverse-applies), and `--reverse --check` only verifies. Before this, `checkout-chromium.py --fetch` refused the modified checkout (242 dirty paths) and nothing could return it to a clean tree.
2. **`tools/rebase_chromium_patches.py`**:
   - **`merge --to <tag> --work DIR`.** For each file the stack touches: the pinned revision's original (base), the file with the whole stack on it (ours: the base's blobs read with `git cat-file` and the stack applied with `git apply` in a scratch folder, so the checkout's own state does not matter), and the same path at the new tag (theirs). `git merge-file --diff3` carries our changes onto theirs.
   - **Reading the new tag.** The default provider fetches the tag (depth 1) into the checkout's object store under `refs/crescent/rebase/` and reads from there; the work tree, index and HEAD are untouched. `--provider gitiles` reads over HTTPS with backoff on 429.
   - **Output.** `DIR/merged/<path>` (markers `<<<<<<< crescent-patched` where both sides changed the same lines) and `DIR/report.json`: per file the owning patch and the status; counts per patch; the upstream headers that Crescent's own code includes that changed; and the version constants of the cookie, history, login and web-data databases.
   - **`install --work DIR`.** Writes the merged files into a checkout, and refuses unless the checkout's HEAD is the report's commit, its tracked files are unmodified, no marker is left, and no file needs a manual port (unless `--allow-manual`). A file both sides added is never written (it needs a person). Every target is checked before anything is written (a safe relative path, no symbolic link in it, no file where a folder is needed), and a journal of the files about to change lets the same command be repeated after a failure halfway.
3. **`tools/bump_chromium_pin.py`**: `--version V` or `--latest`, a dry run unless `--write`. It fills `tools/chromium-target.json` (version, the tag's commit by `git ls-remote`, `milestone`, `track`, `channel`) and, for Stable and Extended builds, `tools/chromium-tarball.json` from Google's `.hashes` file. It only accepts a build of the pinned milestone; a milestone change needs `--milestone N`. `--latest` cross-checks chromiumdash's commit against the tag.
4. **Tests,** in CI's tooling job: `tests/rebase_chromium_patches_test.py` (45: every status, both providers' failure modes, install's refusals and its repeat after a failure, marker lookalikes, more than 127 conflicts), `tests/bump_chromium_pin_test.py` (17), `tests/patch_stream_test.py` (15, ten new: unsafe and quoted paths, a half-undone tree, relative paths).

**Moved to PR 2** (they can only be proven by a real sync): the `checkout-chromium.py` fixes (accept the current `.gclient`, `checkout_pgo_profiles`, `gclient runhooks`). **Dropped:** a pref-registration diff; changed prefs show up as conflicts or as changes in the files the report lists.

### PR 2: the 160 rebase

0. **Before touching the checkout.**
   - Baselines exist (Order, step 1).
   - Every conflict is resolved in the work folder (`merge` has run against the target tag and the report has no conflict marker left).
   - The pre-rebase CHECK triage is done: every QA suite has run on 157 with crash-dump collection, and every "dump without crashing" report has been triaged.
   - Patch-touching work on `main` is frozen until this PR merges.
1. **Resolve conflicts away from the checkout,** hardest first: 0006, 0004, 0008, 0003, 0007. Port the edits from the two deleted layout files into the new `*_vertical_layout.cc` or `*_horizontal_layout.cc`, working out which one carries the sidebar.
2. **Disk.** A second checkout needs about 75 GiB, so the rebase happens in place.
   - **Done (owner, 2026-11-26):** `out/Release` (11 GB) was deleted after the 157 app, its DMG and its old-harness numbers were archived in `build/baselines/157.0.8103.51/`. That gave 44 GiB free, above the 30 GiB sync floor.
   - Keep `out/Crescent`, but expect a near-full rebuild: most core headers changed.
3. **Undo 157.** `stage-chromium.py --remove`, `apply-chromium-patches.py --reverse`, then remove the files the stack added. `git status` in `src` must be clean.
4. **Bump and sync.** `bump_chromium_pin.py --version <tag> --milestone 160 --channel Dev --track extended --write`, then `checkout-chromium.py --fetch` (with hooks), then `git gc --prune=now` in `src`. Record how much disk the sync used.
5. **Apply and regenerate.** Apply the rebased patches, run `stage-chromium.py`, then `export-chromium-patches.py`. `--check` must pass: the regenerated stack reverse-applies as one unit.
6. **Build, in order:**
   - every `tools/build-chromium.py --target` smoke, which compiles Crescent's code with less of the browser;
   - then `chrome`;
   - then one local official build (`ci_build.py args --platform macos` in `out/Release`).
7. **Abort procedure.**
   - The time box: `chrome` links within 5 working days of the sync, or the rebase is abandoned.
   - To abandon: re-sync to the 157 pin with the old patches from `main` (or its last refresh, 157.0.8103.81), build, and record what blocked in the rebase report.
   - Hotfixes in the meantime are built from that re-synced tree.
8. **Gates, each with a pass rule:**
   - **Tooling:** every `tests/*.py` in `ci.yml` and `npm test` pass.
   - **Runtime smokes** pass: `npm run test:runtime`, `npm run test:profiles`, and `tools/chromium-no-ai-smoke.mjs`, `chromium-pin-startup-smoke.mjs`, `chromium-unloaded-restore-smoke.mjs`, `chromium-keychain-smoke.mjs` and `chromium-extension-shortcuts-smoke.mjs`.
     - The keychain smoke hard-codes exit codes 43–46. Confirm the result enum is unchanged at the new pin (it was at 159).
   - **Interface QA** passes: `chromium-stash-qa.mjs`, `chromium-shortcut-qa.mjs`, `chromium-library-qa.mjs`, `chromium-settings-qa.mjs`, `chromium-command-bar-qa.mjs`, and the onboarding QA.
   - **No new crash dumps** across all the QA runs.
   - **Upgrade gate (new).** A recorded 157 profile fixture, opened by the new build, asserting nothing was lost. It holds:
     - Spaces, 200 pins and stash data;
     - an MV2 and an MV3 extension;
     - a keychain record.
   - **Extensions (new):**
     - an MV2 fixture loads and runs (patch 0008 keeps MV2 alive and says it "needs re-checking on every Chromium pin");
     - a real Web Store install and update check, run by the owner because it needs the network.
   - **Privacy:** `tools/chromium-network-observe.mjs` against `docs/privacy.md`'s allowlist shows no new entries. That includes the component-updater pings-off hunk.
   - **Provenance:** `tools/check-provenance.mjs` passes, and `chrome://credits` is diffed against 157.
   - **Performance:** within 5% of the 157 baselines on the same machine with the same harness, or the difference is explained in the PR. *Result for 160.0.8171.0 (2026-11-27): passed; see `research/benchmarks/README.md`.*
9. **Update every file that names 157:**
   - **Docs:** `docs/chromium-build.md`, `docs/implementation-status.md`, `docs/releases.md` (the PGO profile name), `chromium/patches/README.md`, `AGENTS.md`.
   - **Plan files:** `plan.json` (`sourceTarget`) and `plan.html`.
   - **Smoke:** `tools/chromium-no-ai-smoke.mjs`.
   - **Provenance:** `PROVENANCE.json`'s dated sentence.
   - **Tests:**
     - `tests/fixtures/crescent-app-layout.json`, re-recorded from the new build;
     - `tests/sign_apply_test.py`, `tests/sign_plan_test.py`, `tests/make_dmg_test.py`;
     - `tests/ci_build_test.py` (on the release branch).
10. **Review.** The PR carries the rebase report. The reviewer reads an inter-diff (old patch against new patch) for each area, not the 98k-line patches. Conflicts per patch are recorded in `docs/implementation-status.md`.

### PR 3: every Extended milestone after 160 (164 next)

- **Same procedure,** with the tooling from PR 1.
- **Milestone target:**
  - start at the branch point (Beta);
  - a build passing the gates by early stable;
  - a release within 3 days of Stable.
- **On a miss,** publish a notice in the release notes, keep shipping the old Extended milestone's last build, and take the next Stable build as an exception. The previous Extended milestone stops getting fixes the day the next one ships, so there is no overlap to fall back on.
- **Intel.** Once the Intel plan lands, each rebase also checks that `chrome/build/mac.pgo.txt` resolves at the new pin and that an x64 build compiles.

## Ongoing: patch-level refreshes

- **Watch.** A scheduled, read-only Linux job (seconds, no build) reads chromiumdash for the pinned track and milestone only, never the next milestone. When the pin is behind, it opens or updates one issue naming the new build, its security fixes and whether any are exploited in the wild.
- **Response times**, counted from the owner's approval to publish (there is one publisher; a backup owner is **Decision 5**):
  - 72 hours after a refresh;
  - 24–48 hours for a Critical or exploited bug.
  
  The steps: `bump_chromium_pin.py`, `apply-chromium-patches.py --check`, an incremental build, the runtime smokes, a release.
- **Cost so far is one data point.** At 157.0.8103.81, 1 of 214 checked patched files had changed, and 0008 still applied. Record each refresh's changed-file count to learn the real cost.
- **CI.** Every refresh is a full official build per platform. Until Windows and Linux ship, refresh builds are macOS only (**Decision 4**). Each milestone also means a large updater delta (60–110 MB estimated, in the updater plan).

## Downgrades

Chromium does not refuse a downgraded profile on an unmanaged Mac. The browser's `DowngradeManager` takes snapshots only for enterprise devices.

So the policy is **roll forward only across milestones**: a bad 160 build is fixed with a newer 160 build, never by shipping 158 again. The updater plan's manifest v2 carries the engine milestone and refuses cross-milestone downgrades.

## Making the next rebase cheaper

Track conflicts per rebase: files, regions and deleted files, from the rebase report.

1. **Follow Brave's order.** Code goes in `chromium/crescent` first, then a subclass or delegate, then a one-line hook. An upstream edit is the last resort. Start with 0006: 38 of its 51 files changed upstream in one milestone.
2. **Keep Chromium's notice on moved code.** Code moved out of upstream files is still Chromium-derived, so it keeps `chromium` provenance and its `upstream` path in `PROVENANCE.json`, not an MIT header.
3. **Generate 0003** (733 lines of product strings) from a substitution table at apply time.
4. **Collect command and toast IDs** in one block appended per file, instead of IDs inserted mid-list.

## Risks

- **Upstream vertical tabs** may need sidebar redesign, not just conflict resolution.
- **Compile breakage in `chromium/crescent`** (51 changed headers).
- **CHECKs turning fatal** on 158–160 (all of them land in one hop now).
- **Stable-only fixes** while on Extended. The watch job flags exploited bugs, so the owner can decide to move early.
- **Web Store `minimum_chrome_version`** on an Extended build late in its life.
- **Upstream may delete the MV2 path.** Arc-imported MV2 extensions would then stop at startup. The decision belongs to the owner.
- **`main` cannot build** while the checkout is on the new pin. The abort procedure covers it.
- **Disk sits near the tools' floors** during the sync.

## Owner decisions

1. ~~Target~~ Settled: 160 directly.
2. Extended Stable as the long-term track.
3. ~~Delete `out/Release`~~ Done.
4. Refresh builds on macOS only until Windows and Linux ship.
5. Who approves a pin bump, and a backup publisher when the owner is away.
6. What to do if upstream removes MV2.

## Out of scope

Windows and Linux builds, not made yet. Moving local work to the lite tarball: the build tools need git.
