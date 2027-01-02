# Setup ends with your library already there (design)

Status: design, 2026-12-09. Owner requests of the same day:

- **A. A Mac that joins a Hub** finishes every Welcome step, including connecting to
  the Hub, and then sees a new step window that shows the one-time pull of the
  Hub's Profiles and data. The browser opens only after that, already holding the
  Hub's library, not as an almost empty browser with one default Profile.
- **B. A Mac that imports from other browsers** during Welcome does not keep an
  extra empty default Profile ("Your Crescent"). The Welcome folder (the guide
  pages) goes into the first Space of the first imported Profile.

This reverses one recorded rule: `docs/qa/two-mac-hub-setup.md` J1 says Continue
on a joining Mac "is never held back". The owner now wants setup to wait for the
first pull. Everything else in `docs/design/mac-to-mac-sync.md` stands
(linking by id, the starter rule, no leaving the Hub while signed in).

## What happens today (verified by reading)

- Welcome is the WebUI `chrome://crescent-welcome` in Chromium's first-run window
  (`first_run_flow.cc`, `onboarding_ui.cc`, `onboarding/welcome.js`), running on
  the startup Profile, **Default** on a fresh install. `WelcomeHandler::Finish`
  (`onboarding_ui.cc` ~1562) seeds the Welcome library, sets
  `crescent.onboarding.completed`, and exits the flow; the first browser window
  opens on Default.
- Join path: step 11 (Existing Hub) already shows "Bringing in your Spaces and pins
  from X. n of m" but never holds Continue (`welcome.js` ~1492, ~2574).
- Default is the signed-in Profile. As a starter Profile it links to the Hub's own
  Profile with no question, adopts its name, and its first Space binds to the
  Hub's first Space (`mac_sync.cc` ~1126–1273). Other Hub Profiles (at most 8)
  are made once by `FinishLink` → `MakeProfileFor`, visible, and linked later.
- **Applying needs a regular window of the linked Profile** (`ProfileReadable`,
  `FactsOf`, `ApplyRoundMayRun`): without one the phase is `kNeedsWindow`. During
  the first-run window nothing is applied. That is why the browser opens nearly
  empty and the other Profiles show as dots until each is opened.
- Import: each source Profile becomes a **new** Profile
  (`browser_import_view.cc` ~624, `CreateMultiProfileAsync`, hidden until
  `Publish`). Nothing imports into Default. Default keeps the sign-in (sealed
  session file in its directory), the Hub-hosting identity (`crescent.profile_id`,
  `phone_sync.cc` ~2506) and the import journal (`kJobs`, `ImportedSources`).

## A. Joining Mac: a "Bringing in your library" window

1. Welcome runs as now up to its last step (Mac settings). On a joining Mac,
   Finish completes the first-run flow, but the first browser window does not
   show yet.
2. A new small window, **Bringing in your library**, opens in its place (same
   look as Welcome, 560 × 420; a native widget hosting a small WebUI page
   `chrome://crescent-welcome/pull`, or a step of the same page in a standalone
   widget). It shows:
   - the Hub's name and the route (same network / Tailscale);
   - one row per Hub Profile (name and its first Space's icon), each with a
     state: waiting, bringing in *n of m*, done;
   - a total bar (items applied of items on the Hub).
3. Behind it, each Profile that needs applying gets a regular browser window that
   is **created hidden** (never shown, same mechanism as a handed-off window,
   `profile_handoff.cc` `HideWithoutAnimation`/`MarkHidden`) so `MacSync` can read
   and apply. Order: the signed-in Profile (linked to the Hub's own Profile) first,
   then the first-join Profiles as `FinishLink` makes them.
4. **Done** = `MacSync` reports up to date for every linked Profile, no
   `waiting_profiles`, no pending first-join Profile, and the last round applied
   everything it read (`hub_nodes` reached). Then the window closes and the
   browser shows: the window of the Hub's first Profile at its first Space; the
   other Profiles' windows stay hidden behind it as handed-off windows (one visible
   window, as after any Space switch).
5. **Slow or failing pull:**
   - Hub unreachable (`kHubSilent`, route error): the window says so in words
     ("Your Hub on <name> isn't answering. Make sure it's awake and on the same
     network or Tailscale.") with **Try again**. It keeps retrying on the existing
     back-off.
   - After 2 minutes without progress, a **Open the browser now** button appears:
     the pull continues in the background exactly as today (no data lost). This is
     the only way past it besides finishing; there is no "without sync" (a joined
     Mac can't leave the Hub while signed in) and **Sign out** stays where it is in
     Settings.
   - A merge question (`kChoose`) can't happen on a fresh join (Default is a
     starter); if it does, the window hands over to the browser and the existing
     question.
6. Quitting during the pull: on the next start the pull window shows again until
   done (a Local State flag `crescent.first_pull_pending`, cleared at done or at
   "Open the browser now").
7. Step 11's "never held back" text and J1 change accordingly.

## B. Importing Mac: no extra empty Profile

1. When Welcome imports from other browsers (Hub route **and** the local route),
   the **first imported source Profile is imported into Default** instead of a new
   Profile. Default is still a starter at that point (only the local Welcome
   folder), so nothing of the person's is merged with anything. Default takes the
   source Profile's name and icon. The other source Profiles become new Profiles as
   now.
   - Default keeps the sign-in, the Hub-hosting identity and the import journal,
     so none of them moves.
   - Undo of that first source returns Default to a starter (its imported Spaces,
     folders and pins removed, name back to "Your Crescent") instead of deleting
     the Profile.
2. The Welcome folder goes into the first Space of that Profile (the first imported
   Space), at the top, as today in the home Space. `SeedCrescentWelcomeLibrary`
   takes the target Space instead of `EnsureHomeSpace`; the Favorites staging and
   the guide follow the same Profile. The folder stays local (`local_welcome`, not
   synced), as now.
3. Without an import, nothing changes: Default with its Home Space and the Welcome
   folder.
4. On a joining Mac the same holds already: Default becomes the Hub's own Profile
   (starter link), and the Welcome folder stays in its first Space.

## Tests

- Smoke: the pull window's "done" rule from `MacSync::View` facts; the 2-minute
  escape; the flag across restart; import-into-Default planning (first source
  targets Default only while it's a starter; undo restores a starter); Welcome
  folder target Space.
- Update J1 in `docs/qa/two-mac-hub-setup.md`; QA scripts that assume Continue is
  never held.
- Live: a fresh Mac joins the owner's dev Hub over Tailscale: the pull window lists
  the Hub's Profiles, finishes, and the browser opens with every Profile's Spaces,
  icons and pins already there. A fresh Mac sets up a Hub importing Arc with
  several Profiles: no "Your Crescent" Profile; the Welcome folder sits in the
  first imported Space.

## Out of scope

Site icons arriving with the pull (separate PR, `docs/plans/sync-favicons.md`);
changing which Profile hosts the Hub; extensions installed by import.

## Revisions after Astra's design review (2026-12-09) — these override A and B above

**A1. The pull is the first-run window's last screen.** Finishing the first-run
flow runs Chromium's `OpenNewWindowForFirstRun` continuation; a separate window
after it would race the normal launch. So on a joining Mac the pull is the final
screen of the same first-run (picker) window, after Mac settings; the flow is not
finished until the pull is done. On success the prepared window of the
**Hub-hosting Profile id** is revealed and the original startup URLs are
delivered once. Reopening Welcome from Settings never shows this screen.

**A2. Never-shown windows.** One regular browser window per target Profile is
created **without being shown** (not the handoff path, which shows its target
first), including Profiles made asynchronously by `FinishLink`. While the pull is
pending: session restore, Dock reopen and menu activation do not show them; the
0007 Mac guards learn that browser windows can exist hidden. At reveal, the
primary window's hidden mark is cleared; the others are marked handed off so a
restart restores them hidden, as after a Space switch.

**A3. Done is defined against one Hub snapshot.** Before any Profile is made, the
relationship, the snapshot (upTo) and the expected remote Profile ids are saved
(the Hub's own Profile alone when it has no others; at most 8 others). The
first-join marker is written only after the creation callbacks have saved their
mappings; restart reconciles each id, including failed creations. Done = every
target linked, covered and durably applied through that snapshot, with no
applicable actions left (all 150-action batches drained, across rounds). Items
refused, unplaceable or held are listed on the screen, not silently waited on.

**A4. Blocked states have a way forward on the screen.** `kChoose` (Merge/Keep,
Keep making a separate Profile) is asked there; `kUpdateHub` shows how to update
the Hub; an offline Hub shows Try again with the existing back-off; a revoked
sign-in asks to sign in. Closing or quitting keeps everything and the next start
goes straight back to this screen. After 2 minutes without progress the screen
offers diagnostics and Try again, and **"Open the browser now"** next to them.
**Owner decision (2026-12-09): yes.** It is an exception to the owner's rule (the
browser opens only once the pull is done): it ends setup as it always did, and the
pull keeps running in the background with nothing lost. The record then says
`escaped`: no screen at the next start, nothing gated, and the Hub's missing
Profiles are still made once.

**B1. Importing into Default, recoverably.** Only during genuine first setup on
the Hub or local route: the first eligible, not-skipped source across all Welcome
import sheets is reserved for Default. Default must be pristine by its own check
(no Spaces beyond its first, no folders but the local Welcome folder, no pins,
Favorites, bookmarks or extensions), independent of the sync starter test (which
needs a window). Default keeps its sign-in, Hub id, import journal and Welcome
prefs (it is never deleted or omitted). A dedicated in-place import path: token
→ directory lookup and `Existing` duplicate detection stay; commit and retry work
in place (`Created` must not replace Default's registries wholesale, a failed
save must not make Default ephemeral/omitted). Undo of that source restores the
name, icon and starter organisation where later edits allow, and removes what the
import added (bookmarks and optional stores tracked). Later sources and
extension queues stay in their own Profiles. On the Hub route, the imported
library is published under the existing hosting id only after the commit. On the
local route, a later join offers Merge/Keep (an imported Default is no starter).

**B2. Welcome placement.** `EnsureHomeSpace` already resolves to the first
registry Space and import keeps source order, so after the commit the Welcome
folder is seeded there, placed at the top explicitly (folder creation appends),
and that Space is selected before the guide opens. Favorites suppression (an
import brought Favorites) survives a restart. The folder stays local
(`local_welcome`).

**Records to amend:** QA J1 and J24 (`docs/qa/two-mac-hub-setup.md`; J24 expects
an empty secondary Profile until opened), `docs/design/mac-to-mac-sync.md`,
plan.json DEC-SYNC-MACS and its plan.html mirror, import-plan.json's
new-Profile rule and its mirror. Later Hub Profiles keep the **Add** row.

**Tests added:** an interrupted multi-batch pull; a Hub with no other Profiles;
failure, retry and Undo of the first import on both routes.

## Built (2026-12-09) and what was not run

Written on a computer with no Chromium build: the pure rules (`chromium/crescent/first_pull_policy.h`, `import_default_policy.h`) and the screen's words (`onboarding/pull.js`) are tested here; the Chromium glue was written against the design and **has not been compiled or run**.

- **A.** `MacSync` keeps the record in Local State (`crescent.first_pull`), begins it in `FinishLink` before any Profile is made, reconciles missing Profiles each pull round, writes the marker after the mappings, notes each durably applied round, decides done, and makes one never-shown window per target Profile (`profile_handoff.cc: CreateNeverShownWindow`). The pull screen is step 14 of the first-run page (`welcome.js`, `pull.js`); `Finish` answers `pull` instead of finishing while it is pending. `FirstRunFlow` ends with `kAbortTask` (no continuation) when the pull's windows are to be revealed, and quits when the window is closed during the pull. Patch 0007 gates the Dock click and the menu commands. Deviation: the startup URLs are delivered by Crescent (the command line's http and https arguments, once) because the flow's own continuation does not run.
- **B.** `ImportView` imports the first eligible source into the Profile Welcome runs in (`TakesDefault`, `ImportIntoDefault`), holds it back from sync until the save (`import_in_place_gate.h`, read by `ProfileIsRestoring`), rolls it back on failure, and offers *Undo the import into this Profile*. The Welcome folder is moved to the top of the first imported Space and that Space is selected before the guide opens; an import that brought Favorites is remembered across a restart.
- **Known limits.** Undo does not restore the imported theme after a restart (it is restored only by a rollback in the same session). A first-run restart while the pull is pending can leave one extra never-shown window per Profile in the saved session (each is marked handed off, so a normal start restores it hidden).

## Review round (2026-12-09, after the first build review)

Nine findings, all fixed; the pure rules are in `first_pull_policy.h` and `import_default_policy.h` with smoke cases, the Chromium glue was written against the pinned revision and **has not been run** (compiled on the mini only).

1. **Compile.** `Browser::Create` is private at the pin: the never-shown window is made with `CreateBrowserWindow(BrowserWindowCreateParams(*profile, false))`; tabs are added with `chrome::AddTabAt(BrowserWindowInterface*, …)`; no `Navigate` call remains in `mac_sync.cc`.
2. **A fresh join.** The record (the joining Profile's folder, the screen state and the Hub snapshot, the journal's cursor) is saved **before the first link** (`MacSync::BeginJoinBeforeLink`); the joining Profile gets its hidden window then (it could never be read, and so never linked, without one); the Hub's other Profiles are made only after the Hub's own Profile is linked, so the snapshot is taken first. When the cursor cannot be read nothing is begun and the next round asks again (the old fallback that made Profiles and wrote the marker at once is gone). After a restart the mapped Profiles are loaded asynchronously (`LoadProfileByPath`) before their windows are made. Closing the first-run window quits also while the pull has not begun on a joining Mac (`PullHoldsClose`).
3. **Reveal.** A successful reveal ends the flow as `kAbandonedFlow` (first run finished, `crescent.first_run_pending` cleared by `FinishFirstRun`, the resume task told not to proceed), not `kAbortTask`.
4. **Done.** A round counts only when its ids, prefs and record writes all succeeded (the ids callback's result is now checked) and the plan made after the last batch was empty (`RedoPlan`: the plan is made again after each batch). Actions that ran and were not made are retryable and hold the pull (`OutstandingAfter`); skipped, held and refused items stay listed on the screen.
5. **Crash-idempotent creation.** The folder for each other Hub Profile is reserved (`GenerateNextProfileDirectoryPath`) and saved in the record before anything is made; a retry adopts the folder (`CreateProfileAt`: the storage entry first, then `CreateProfileAsync`, never the browser's own nuking path). The record and the replica's pending list are reconciled in both directions (`PlanReconcile`); the pending list's writer is idempotent.
6. **Held-back browser.** While the pull is pending, and until the prepared window is revealed, nothing shows a window: `BrowserView::Show`, `ShowInactive` and `Activate` are guarded; the Dock click is swallowed and answers NO; menu commands are swallowed first (Quit and the task manager excepted); links and files from other apps, a notification's settings and Chromium's original startup request (kept where `OpenNewWindowForFirstRun` drops it: the command line's pages and files via `StartupTabProviderImpl::GetCommandLineTabs`, and the first-run pages) are queued and delivered once, in order, into the revealed window. Untrusted launches open only web pages.
7. **Interrupted import.** The in-place import is an object that owns itself (`InPlaceImport`), so closing the sheet never skips its rollback; its commit is saved and read back from disk before sync may read the Profile; a reservation left on disk is rolled back when the Profile's first window starts and when Welcome opens (`RecoverInPlaceImport`), and the Profile is held back from sync until then; the bookmarks step is recorded as begun, so bookmarks added before a later bookmark operation fails are removed.
8. **Undo.** The starter Space comes back, the Welcome folder returns to it with its references, folders the person made later in imported Spaces move to the starter Space instead of being deleted, bookmarks they added inside imported folders are moved out before the folder goes, and every page icon and saved password the import stored was recorded (before it was stored) and is removed one by one.
9. **Escape clock.** It starts when the person enters the screen (the first `pullFacts`), never in `Tick`, and only a signature that grew (items never above what the Hub holds, rows done, mappings, links, applied cursors) restarts it.

Also: the pull screen shows how this Mac reaches the Hub and each Profile's first Space icon; Favorites suppression follows the Favorites that were actually imported (a favorite pin in the imported library), not the source's capability.

## Review round 2 (2026-12-09, after the second build review)

Eight findings and one clean-up, all fixed; the pure rules are in `first_pull_policy.h` and `import_default_policy.h` with smoke cases. **Build status of that commit (a53884c0): no build receipt exists.** A build of it was queued on the mini but had not started when this was checked (the mini's checkout read 8e2967e, an unrelated build that exited 0), so its glue was neither compiled nor run; round 3 below carries the first build result for this branch. The glue has not been run.

1. **Quit, then relaunch.** The picker's Quit shortcut reports an abandoned flow before its window closes, which cleared `crescent.first_run_pending` while the pull still said pending. `FirstRunService::FinishFirstRun` (patch 0004) now does nothing while `FirstPullHoldsClose()` is true, so first run stays unfinished and the next start shows Welcome on the pull screen again. The hold on browser windows is bound to a **live** first-run flow (`ProfilePicker::IsFirstRunOpen()`): a pending record with no flow and no first-run flag is treated as Open the browser now (`ReleaseOrphanedPull`, every tick), so no Profile's windows stay hidden with nothing to show them.
2. **Undo keeps later work.** Each stored page icon is recorded as the page and the icon written for it, and only for a page that had none; each saved login as its identity and the time its password was set (the password itself is never recorded; the import only adds an identity the store lacks, so the previous value was none). Undo asks the store what each entry is now and removes it only if it is still what was written.
3. **Bookmark rollback waits.** Removal waits for the bookmark model to load and for a verified flush (`FlushLocalForImport`); the receipt (undo record and reservation) is cleared only after that, and the Profile stays held back from sync until then. A recovery that cannot finish retries every 15 s (8 times), then at the next start. Undo uses the same order and says so when it could not finish.
4. **Keep.** The decision (`kept <folder>`) and the Hub's own destination (`reserve <hub id> <folder>`) are one saved record, read back from disk, before the exclusion is noted and before the Profile is made. `PlanReconcile` makes or adopts that destination first and alone; the record lets go of it once the Hub's own Profile is linked.
5. **Completion.** The Local State record is read back from disk (`SavePull`); the Profile prefs an apply round changes (Spaces, folders, stored library) are committed and read back before the round's record is written, and a failure is remembered so that the next round verifies first; a pull that is done is revealed only after the record that says so is read back. The first-join marker is written after the record that begins the pull (and, with other Profiles, after their mappings) is read back, its result is checked, and only then does the record say so.
6. **Launch order and destination.** Chromium's startup request is put in front of whatever was asked during setup, kept only by the pull that owns the continuation, with the Profile it was launched in; an external link keeps the Profile it named. Held requests are tabs in a prepared window (never a Quick Window, never a window of their own). Deviation: link-routing rules (a Space's rule) are not applied to held requests.
7. **Reserved folders.** A folder is reserved by creating it, with a marker file naming the Hub Profile, in a task that may block; a folder that exists on disk is never reserved, whatever the Profile Attributes say. A retry adopts a folder only when its marker names the same Hub Profile.
8. **Windows that cannot be made.** `GetBrowserWindowCreationStatusForProfile` is asked before the factory that ends the process; when it says no, the window is deferred and the pull screen says so, with Try again.
9. `native/core/config/test/config_test.cc` is back to its previous text (it belongs to another area).

## Review round 3 (2026-12-09, after the third build review)

Eight findings, all fixed; the pure rules are in `first_pull_policy.h` and `import_default_policy.h` with smoke cases (`FirstPullForeignFolder`, `FirstPullMarkerRefused`, `FirstPullHoldTargets`, `CheckBookmarkUndoRetryAfterFailedFlush`, extended `FirstPullOrderedLaunches` and `CheckUndoKeepsLaterReplacements`).

1. **A launch in the wrong Profile.** A request that named a Profile with no prepared window (Default after Keep) is no longer given the revealed Profile's window. `first_pull::PlaceRequest` returns primary only for a request with no destination; a named one waits (`first_pull::Defer`, `MacSync::DeliverWaiting`) until that Profile's ordinary window exists (loaded, then a window made when the browser may make one; checked each Tick and when its load ends), and is dropped, never moved, only if the Profile is gone from disk.
2. **Bookmark Undo after a failed flush.** Undo and rollback remove by the RECORDED ids (`BookmarksToRemove`), not by the nodes found now, so a retry after a failed write still reaches `RemoveImportedBookmarks`, which always flushes (the model's own mark check keeps the person's bookmarks out). The receipt clears only after a successful flush.
3. **A foreign Profile.** A folder is a Hub Profile's only when its reservation marker names that Hub Profile (`first_pull::OwnedFolder`); the markers of the folders the stores name are read off the UI thread first (`FoldersToVerify`, `ReadReservationOwners`), and `StepFor` never returns a note or adopts for a folder without a matching marker, so no pending link is recorded for one. A new claim is an exclusive `mkdir` (`MakeNewDirectory`), not check-then-create; a claim that cannot write its marker removes its directory.
4. **Undo and replacements.** Icon entries record the page, the icon address and a SHA-256 of the stored bytes; login entries record the identity and a SHA-256 of the password and the fields the import sets. Undo compares those at deletion time. The receipt is kept unless removal is confirmed: the stores are asked again after removal, and an unavailable favicon or password store is "retry later" (`StoreStepConfirmed`), never success.
5. **Completion and Profile names.** The apply round's read-back covers every pref it can change, including the Profile name and the default-name flag, and a cleared value must be absent from the file (`VerifyImportPreferences` with an `absent` list); the Profile Attributes' copy of the name in Local State is committed and verified too (`VerifyProfileNameInLocalState`).
6. **A refused marker task.** `MarkerBegin` / `MarkerSubmitted` / `MarkerReplied` (`first_pull::MarkerPost`): a refused post clears the flag and asks for a retry. The same was fixed for the other replica posts of the pull (note, Keep exclusion, new Profile) that set an in-flight flag before posting.
7. **The window hold.** The Show/Activate guard and the restored-window guard hold only a window whose Profile folder is one of the pull's targets (`first_pull::TargetFolders`: expected, mapped, reserved, joining, kept apart, and the Profile Welcome runs in).
8. **This document** no longer claims a build it has no receipt for.

Known limits: a request waiting for a named Profile is not saved across a quit; an icon's fingerprint is of the stored PNG bytes, so an icon the history database re-encodes would be kept (never wrongly removed); the login fingerprint leaves out the last-used time and use count, so a login that was only used is still removed.

**Build status (2026-12-10, on the mini, commit `9ee2849`; the commit after it changes only this document):** `chrome` built, exit 0, and so did `sync_core_smokes` and `browser_import_smoke`. Run on that tree: `mac_sync_smoke` 450 checks, 0 failures; `browser_import_smoke --import-default` exit 0; `--sources` `IMPORT_SOURCES_TABLE_PASS`; `apply-chromium-patches.py --check` (all patches already applied) and `--reverse --check` (all 10 can be undone) pass. Earlier commits of this round failed to compile (`f5b98355`: five errors; `6c5b7ce2`: one, a `const Profile*`) and were fixed. **Nothing was launched or run in the browser**: this is a compile and smoke receipt only.

## Review round 4 (2026-12-10, after the fourth review)

*Items 2 and 3 below (the fingerprint of a login and its sealed key) are superseded by review round 5: Undo no longer removes saved passwords, and `import_login_key.{h,cc}` no longer exists.*

Five findings and one minor item, all fixed; the pure rules are in `first_pull_policy.h` and `import_default_policy.h` (smoke cases `FirstPullStalePendingLink`, `FirstPullRevealIndex`, extended `CheckUndoKeepsLaterReplacements` and `CheckUndoKeepsLaterWork`), the key handling is in `import_login_key.{h,cc}` and is exercised by `browser_import_smoke`.

1. **A stale pending link.** `first_pull::PendingLinkMayRun`: a pending entry for a Hub Profile the pull claims (expected, the Hub's own, reserved or mapped) is linked only when its folder exists and its reservation marker, read off the UI thread, names that Hub Profile. `DoLinkStep` filters the replica's pending list through it before anything (including the "spoken for" test), and `OnRead` ends the round without linking while `ReconcilePull()` is not settled (the record not durable, or markers still being read: it returns false); the round is asked for again when the reconcile settles (`reconcile_blocked_round_`).
2. **Undo and password notes.** The fingerprint covers every field the person can edit (username, password, every note with its name, value, date and hide flag) and what the import sets; any difference keeps the login. Counters of mere use (last used/filled, times used) stay out.
3. **Saved-password protection.** The receipt no longer holds an unkeyed hash. Each login's fingerprint is `hmac1:` + HMAC-SHA256 under a random 32-byte per-Profile secret that is stored only as bytes sealed by the OS encryptor (`os_crypt_async::Encryptor`, the macOS Keychain behind it; API read at the pinned revision), inside the undo receipt, so it goes when the receipt does. Without a usable encryptor nothing password-derived is recorded: the logins stay, `logins_unverified` counts them and Undo says how many it kept. A locked Keychain at Undo time keeps the receipt for a retry; a key that cannot be opened keeps the logins and finishes. Old plain fingerprints are removed wherever found (Undo, Profile start via `RecoverInPlaceImport`); the logins they named stay and are counted. Tested: sealed bytes differ from the key, reopen gives the same key, no encryptor means no key, an altered value is not replaced, another key, password or a later note gives another fingerprint, legacy entries are scrubbed once and counted.
4. **Windows at the reveal.** Each prepared window is indexed under the folder of the Profile it actually belongs to (the fallback window under the signed-in Profile's folder). A request that named the planned Profile has no window and waits (`PlaceRequest` returns `kNamed`).
5. **Managed Profile names.** The apply round's Local State check compares the stored `name` against the name pref the round wrote (and the default-name flag from the pref), never the entry's display name (which is an enterprise label for a managed Profile). Smoke: a Local State entry with `name` "Work" and `enterprise_label` "Acme Corp" verifies as "Work" and not as "Acme Corp".
6. **Minor: a deferred named launch survives a quit.** `crescent.first_pull_waiting` (Local State, JSON list of url, untrusted, profile) is written when a request is deferred or delivered and loaded with the record; the next start's `DeliverWaiting` opens it in its Profile's own window (untrusted launches only web pages, never another Profile's).

Known limits: usage counters are not part of the fingerprint, so a login that was only used is still removed by Undo; a deferred launch survives only a normal quit (Local State is written at quit).

**Build status (2026-12-10, on the mini, commit `6db4517e`; the commit after it changes only this document):** `chrome` built, exit 0, and so did `sync_core_smokes` and `browser_import_smoke`. Run on that tree: `mac_sync_smoke` 469 checks, 0 failures; `browser_import_smoke --import-default` exit 0; `--sources` `IMPORT_SOURCES_TABLE_PASS`; with the Arc snapshot fixture `BROWSER_IMPORT_PASS` (this run holds the new key, scrub and Local State name checks); `apply-chromium-patches.py --check` (all patches already applied) and `--reverse --check` (all 10 can be undone) pass. Earlier builds of this round failed: `a410466e` (two compile errors: an overload that differed only in return type, a shadowed name) and `5b2aef23` compiled but its smoke caught a real bug (the sealed key's read-back compared signed chars with bytes, so no key was ever made), fixed in `6db4517e`. **Nothing was launched or run in the browser**: this is a compile and smoke receipt only.


## Review round 5 (2026-12-10, after the fifth review)

Decision (owner-approved direction, to cut risk): **Undo of a first-setup import no longer deletes saved passwords.** Undoing an import is rare, deleting a credential safely needs a store transaction that does not exist (a password or note edited at the same moment could be removed), and the fingerprint machinery was a security surface of its own. This supersedes what rounds 2-4 above say about removing logins and fingerprinting them (items "Undo keeps later work", "Undo and replacements", "Undo and password notes", "Saved-password protection").

1. **Password Undo.** `import_login_key.{h,cc}` (the `hmac1:` fingerprints, the per-Profile secret sealed by OSCrypt, `login_key` in the receipt), the login fingerprint fields and the login half of `InPlaceCleanup` are gone, with their `BUILD.gn` and `PROVENANCE.json` entries and the OSCrypt deps. The receipt records only **how many** saved passwords the import added (`logins_added`, a number, written before they are stored); nothing password-derived is recorded anywhere. Undo removes bookmarks and page icons as before (those keep their verified, read-back removal), leaves every imported login in the store, and its completion text says so: "N saved password(s) from the import were kept. You can remove them in Settings › Passwords." The scrub stays: `ScrubLegacyLoginRecords` (`import_persistence.{h,cc}`) removes `login_keys` (old plain or keyed fingerprints), `login_key` (a sealed secret) and `logins_unverified` from any receipt it finds, at Undo and whenever Welcome or a Profile start recovers, and counts the logins they named into `logins_added`. Resolves the two findings that Undo could delete a password or note edited at the same moment and that the muted-warning field was missing from the fingerprint.
2. **A rejected Profile link.** A pending entry for a Hub Profile the pull claims whose folder is not ours (gone, or a marker that names another Hub Profile or none) is rejected, as before, and now also **removed durably**: `DropPendingTask` rewrites the replica's `pending-links.json` without it on the replica's thread and reads it back, and `ForgetRejected` takes any reservation or mapping of the record that names that folder out of it (the record is read back from disk like every save). The reconcile reads the markers of every entry of the list for a claimed Hub Profile (a rejected one beside its replacement), and judges an entry only once its marker was read. The reconcile also keeps running after the pull is **done**: an entry the pull created itself (its record names the folder) stays validated by marker, and one whose folder was re-made as an unrelated Profile is rejected and dropped; an entry the pull did not create (a Hub Profile the person adds later) keeps its own rules, so Add still works. Last, a pending entry for a Hub Profile that already has its Profile (it is linked) can never be linked a second time.
3. **"Open the browser now" with no window.** Safer option chosen: **setup stays open**. If no window can be shown for the reveal (the planned Profile's and the Welcome Profile's are neither open nor allowed to be made: a policy that forbids browser windows, forced private browsing, a Profile being deleted), `MacSync::RevealRestricted` makes `PullHoldsFinish` answer true, so the page stays on the pull screen (state pending, `restricted` names the Profile), "Open the browser now" is refused and does not mark the pull escaped, first run stays unfinished, and the queued requests are kept in memory and in Local State (`crescent.first_pull_waiting`, pages only, whatever Profile each named, `""` when none) so that they survive a quit. Why this and not Chromium's own continuation: that continuation runs the same window creation and the same policy, so it would end setup with the same missing window, close first run for good, and lose the queued pages; staying on the pull screen loses nothing and says what to fix. If the window goes away between that check and the end of the flow, `TakeRevealOwed` answers no, Chromium's continuation runs, and the pages are kept as above and open in the Welcome Profile's window as soon as it has one (`DeliverWaiting`); `PullReveal` never drains the queue without a window receiving it.
4. **Minor.** `PairingRetired` clears `crescent.first_pull_waiting` from Local State as well as the deferred launches in memory.

Smoke: `FirstPullRejectedPending` (rejection, removal list, record forgetting, after-done validation, Add unaffected, a linked Hub Profile never relinks), `FirstPullNoWindow` (blocked reveal, queue kept with its Profile or none), a changed `FirstPullStalePendingLink`; `CheckUndoKeepsLaterReplacements` now covers the kept-passwords count and note, and `browser_import_smoke` the scrub (old fingerprints, sealed key and unverified count removed, counted, idempotent, a clean receipt untouched). Risk: passwords an import added stay after Undo (said in its text); the new reconcile after done reads at most a few reservation markers once.

**Build status (2026-12-10, on the mini, commit `4f89fed8`; the commit after it changes only this document):** `chrome` built, exit 0, and so did `sync_core_smokes` and `browser_import_smoke`. Run on that tree: `mac_sync_smoke` 493 checks, 0 failures; `browser_import_smoke --import-default`, `--sources` (`IMPORT_SOURCES_TABLE_PASS`), `--crescent-export` (`CRESCENT_EXPORT_IMPORT_PASS`), `--review` (`IMPORT_SPLITS_PASS`) and `--arc-looks` (`ARC_SPACE_LOOKS_PASS`) exit 0; with the Arc snapshot fixture `BROWSER_IMPORT_PASS` (this run holds the new receipt scrub checks); `tools/test-browser-import.py` 42 native import checks and `tools/test-arc-import-shapes.py` `ARC_CURRENT_SHAPES_PASS`; `apply-chromium-patches.py --check` (all patches already applied) and `--reverse --check` (all 10 can be undone) pass. The first build of this round (`8b55fe42`) built `chrome` but failed `browser_import_smoke` on one `-Wshadow` error in the new scrub smoke (a variable named `text`), fixed in `4f89fed8`. **Nothing was launched or run as a browser:** the drop of a rejected pending entry, the blocked-reveal screen and the kept launches are compiled and covered by the policy smokes only, not run in a live setup.

## Windows (2027-01-02)

The arrival screen and everything it holds back work on Windows too: patch 0020 widens the guards of the macOS hooks (`first_run_service.cc`, `startup_browser_creator.cc`, `notification_common.cc`, `browser_view.cc`), and `first_run_flow.cc` and `profile_handoff.cc` no longer ask for macOS. What is macOS's own (the Dock click, the menu commands) has no counterpart there: a second start of the program, with or without a link, is held back and delivered at the reveal like the other requests.

Found on the way, for both systems: a browser that was quit on the arrival screen and started again did not sync, because what starts the sync ran only when the library was joined. The page's own question for the facts starts it now (`PullFactsMessage` in `onboarding_ui.cc`).

`tools/windows-first-pull-qa.mjs` runs it with a real browser: no window before the library is there, closing and coming back, a link asked for meanwhile, one window with everything in it, nothing moved in the library, looks and the order of the Spaces, and the next device's question.
