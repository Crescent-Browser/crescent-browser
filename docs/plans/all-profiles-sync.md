# Every Profile, on every computer, whatever windows are open

Status: plan, 2026-12-23. **Step 0 is done another way (2026-12-25, #167):** deletions carry their own marks (removals-without-questions.md), so there is no careful mode; read what follows about it as history. Step 7 is built (#135). Step 8 is built behind a switch (section 11). Written against main 8f307aeb. Reviewed by Fable 5.2 against the code the same day ("go with changes"); its findings were checked and are in this version (section 8). A second review the same day passed it with changes, also in here, and let step 0 start.

**The owner's decisions (2026-12-23).** Sync runs whenever Crescent runs, from launch on, with or without a window of the Profile the account is signed in on. Every Profile on the account syncs across the person's computers on one Crescent Cloud, not only the signed-in one. The person's tabs, pins, folders and Spaces must never be lost or changed by this work.

## 1. What is true today

Read in the code, and seen on a Mac with v0.1.5, a Crescent Cloud library and four Profiles with one Space each.

- **All Profiles already sync,** except one managed by an organization and any other Profile that is itself signed in. `MacSync::KeepLibraryWhole` puts every Profile of the Mac that made a Cloud library into it, and makes the library's Profiles on the other Macs (mac-to-mac-sync.md section 19).
- **One pull covers them all.** The replica on disk (`SyncReplicaService`) holds the whole library, whichever Profiles are loaded.
- **The engine runs only while the signed-in Profile is loaded** (`MacSync::Eligible`). Since #132 it stays loaded after its last window closes, unless another loaded Profile is signed in too.
- **A Profile is read, and written to, only through a window.** `CollectPublishSnapshot` lists a Profile with no window but does not cover it, so nothing of its pins is sent. A round with no linked Profile in a window ends as `kNeedsWindow` before anything is applied. What others changed waits in the replica until a window opens. Then it is applied in the same round, before anything is sent.
- **A send goes through a queue on disk.** The round puts its commands in the replica's outbox, and `published.json` moves on once the replica has them, sent or not.
- **Today tabs of a closed Profile come back** after a quit and a relaunch, opened by its Space icon, by the Profiles menu or from the command line (tried on a build of this main, two Profiles, 2026-12-23).

## 2. The gaps

| # | Gap | What the person sees |
|---|---|---|
| G1 | Nothing starts the account at launch but a window of the signed-in Profile (`settings_services.cc`: `ForProfile(browser->GetProfile())->StartLinking()`) | Crescent opens on Work only: nothing syncs, in any Profile, and nothing says so |
| G2 | A pin change is sent after it has held still for two looks more (about 10 s, longer with a big library), and at least 15 s after the last send. A Profile whose last window closes first is no longer covered | Pin a page in Home, close Home: other computers get it only when Home is opened here again |
| G3 | The names and icons of Spaces in a Profile with no window are not brought up to date | The Space row shows an old name |
| G4 | Two Profiles signed in to the same account stop sync (`SignedInProfile` wants exactly one), and on a Hub neither can sign out | Sync is off with no reason given |
| G5 | A computer that joined an existing library keeps its earlier Profiles to itself (`LibraryMemory::local_only`), found only in each Profile's own Settings | A Profile that never reaches the other computers |
| G6 | A computer joined to a self-hosted Hub cannot add Profiles of its own (`CloudAccount::AddHostedProfile` is for Cloud) | The same, and with no button |
| G7 | "Unreachable" stands for nearly any failed pull | As on 2026-12-23: a local fault read as a network one |

**A danger that is there already.** After a start that restores only part of a Profile's pins, the missing ones read as unpinned and are sent as removals (#124, open, not yet built on a Mac). The limit that makes sync ask is more than 25 things **and** more than a quarter of the Profile, in both directions. In a Profile of 740 pins up to 185 can go without a question, and in one of 25 or fewer all of them can. Everything below makes more Profiles sync more of the time, so this is fixed first.

## 3. Rules that hold throughout

1. **A removal is sent only for something the person removed.** "Not seen" is never "removed".
2. **A send never undoes what the replica holds and the Profile has not taken in yet.** With a window it is applied first. Without one, a change is compared with what was last published, so only what this computer changed is sent.
3. **No window is made for a Profile that has saved tabs on disk** (`WantsNeverShownWindow`): it would stand where its tabs belong.
4. Today tabs stay each computer's own. Other computers see them in the list of open tabs, as now. Only the computer that has a tab closes it; another may ask (step 8).
5. Private windows, passwords, cookies and site data never sync, as now.
6. A Profile managed by an organization, signed in to another account, ephemeral, or being deleted does not join by itself, as now.

## 4. The work, in order

Each step is its own pull request with its tests, and is useful alone.

**Step 0. Safety.**
- **#124.** Build and test it on a Mac, and merge it. It keeps each Profile's pin list on disk (`crescent.kept_pins`), and only a real unpin, a deleted Space or folder, or a move takes a pin off it. On the first start after that update, a pin the browser lacks is brought back until the Profile has been planned once. So a pin unpinned in the old version's last seconds may come back; none is lost.
- **Careful mode** holds *every* removal for the person, in both directions, and shows the list. Built on #124, which changes the same lines.
  - **What it holds.** The hold that exists counts pins, folders and Spaces and nothing else. Careful mode adds the two it misses: a pin another computer unpins (`kUnpin` in `apply.cc`, outside the set the hold counts), and the deletion of a whole Profile (`CountDropped` skips it).
  - **On send,** the Profile with a removal in it waits whole, so one deliberate unpin stops everything that Profile sends until it is answered. So the question is shown in the window, not only in Settings, and names the pages. **On arrival,** only the removals wait, and the rest of the Profile is applied.
  - **When.** A value in Local State, on when it is absent, read before the first round. It is on after an update that changes sync (a sync version number says which), until two starts have each had a round that reached every linked Profile. A crash loop does not use the two up. A switch in Settings > Account turns it on or off at any time.
  - **How.** One field in `ApplyOptions` and one argument of `FilterSend`, used by the joined computer (`mac_sync.cc`) and by the one that hosts a Hub (`phone_sync.cc`).
  - **A long wait** loses and doubles nothing, by reading: held things are neither removed nor sent back, and a larger set than the one answered is asked about again. One case to test: a thing purged from the vault while it waits stays on this computer only.
- What a removal does at worst, as now: a pin removed elsewhere is unpinned here and its tab stays open; the pages of a deleted Space go to the Archive.

**Step 1. The account starts with the browser (G1), one per browser (G4).**
- **Which Profile.** One rule, as a pure policy: the one that hosts the Hub, else the one recorded for the pairing, else `Default`, else the lowest folder. `SignedInProfile` uses it instead of wanting exactly one, and the hold of #132 follows it. Other Profiles signed in to the same account sync as ordinary Profiles (`LibraryWorkNow` leaves every signed-in one out today) and may sign out at any time. Profiles signed in to different accounts stay a conflict.
- **When.** At the end of startup, with a window or without one, once no Profile is restoring. If Local State has a saved pairing or a Hub, and the Profile the rule picks is not loaded, it is loaded with `LoadProfileByPath` under a keep-alive of the loader's own, and `StartLinking` is called. No window is made; `LoadForLibrary` does the same today.
- **After the load** the account id of its session must be the pairing's. Then `HoldProfileForSync` takes over. Otherwise the Profile is let go.
- A failed load rests 15 s, doubling to 10 min. Not while Welcome is open, and not for a Profile that is marked for deletion, ephemeral or gone.
- The last-active Profiles in Local State and the windows that open at startup must be the same with and without this.
- Cost: one more Profile in memory, with its extensions, which start with it. Limit: no slower first window, and under 150 MB more with the account Profile's own extensions.

**Step 2. The last change is not left behind (G2).** A round may cover a linked Profile that is loaded with no window: its Spaces and folders come from its preferences, as they do now, and its pins from `crescent.kept_pins`. When its last window closes, the Profile is kept loaded until a round has put its changes in the outbox, or for at most 2 minutes. It is the same round and the same queue as today.
- Covered only if the kept list exists and `FlushPinSync` has run.
- **It speaks for pins, folders and Spaces only, never for open tabs.** A covered Profile that lists no tabs closes all its rows on the other computers (`publisher.cc`), and one with no window lists none.
- **Split views.** The kept list drops them, so such a Profile must leave the splits the library has untouched. Otherwise they become loose pins on the other computers.
- Not a snapshot in the moment the window closes, as this plan first had it. The page can still cancel the close, the collector leaves out a window that is going, and a second writer would race with a round for `published.json`.
- A quit needs nothing: the next start restores the windows and sends the difference.

**Step 3. A Profile with no window is up to date the moment it opens (G3).**
- Names, emoji and icons of Spaces and Profiles come from the replica for Profiles with no window, for display in the Space row and the Spaces board. Preferences of a Profile that is not loaded are never written.
- When a window opens, its waiting changes are applied before its first send, as today. New is only the goal: shown within 2 s for 1,000 pins.
- Opening a window for every Profile in the background is **not** proposed (rule 3, and memory).

**Step 4.** Moved into step 1, which does not hold without it: with two Profiles signed in, sync would start at launch and stop when the second one opens.

**Step 5. All Profiles by default (G5, G6).**
- **A Profile made after a computer joined** goes in by itself, as now.
- **Profiles it had before it joined** are asked about once, in the join screen: a list with every one ticked, "These will be added to your library", and one button. What is unticked stays on that computer and keeps **Sync this Profile** in its Settings. One whose name matches a Profile of the library asks: merge, or keep both (owner rule of 2026-12-11). *Keep both* is chosen, as a merge cannot be undone. With more than 8, the first 8 are ticked and the list says why.
- **A computer that joined with an earlier version** and still keeps Profiles to itself gets the same list once, in a card in the window. Nothing is uploaded before the button is pressed, and closing the card adds nothing.
- **A self-hosted Hub, later:** a joined computer may add a Profile, as on Cloud. It has a publisher of its own (`phone_sync.cc`), so it is planned by itself. Needs a check of what the Hub accepts from a member (`HubServer`), and an older Hub must refuse it cleanly.
- The limit of 8 Profiles made by themselves stays. The rest are **Add** rows.

**Step 6. Settings says what is true (G7).** Its first half, the state of each Profile and the real reason of a failure, ships with step 1: without it nobody can see the gaps close. Settings > Account lists every Profile of this computer as *Synced*, *Updates when you open it*, *Only on this computer* (with **Add**) or *Not synced, because…*. "Unreachable" is said only when a request got no answer. Other failures say what failed.

**Step 7. Rows of other computers' tabs (owner, layout A).** The section "On your other computers" stays under Today. The heading of each computer goes; each row has an icon of the device at its right end (a screen, or a phone), with the tooltip "Open on <name>" and the same in its accessible name. With the pointer or the keyboard on the row, the icon moves left and "×" takes the end. Rows stay in the order of the computers. A click opens the page here, as now. The "last updated" words of a silent device move to the tooltip.

**Step 8. "×" archives the tab where it is open (owner).** This replaces rule 3 of `docs/device-open-tabs.md` ("no remote control of another device's tabs"), by the owner's decision, for this one act.
- **Asking first.** "Archive “<title>” on <name>? It is open on <name>. Archiving it closes the page there too." Buttons *Archive* and *Cancel*; *Cancel* and Escape change nothing.
- **A request, not a command.** The reducer goes on refusing one device's write to another's tab (`NOT_OWNER`). The asking computer puts a record in the `settings` collection, as icons and looks do (SPEC 6.11 to 6.13): `closetab.<32 hex>` = `{v:1, tab, holder, url_hash, asked_by, at}`, sealed as everything is. The hash is SHA-256, as an address may be longer than a record. It needs no new op, collection or reader version, so v0.1.5 and today's phones keep it and pass it on. A new op or a higher `minReaderVersion` would stop them at that command, and is ruled out.
- **The holder acts, once.** Only the device named as `holder` does anything. It archives the tab with `CloseTabsIntoArchive` if exactly one tab has both that id and that address, and it is a Today tab of its own (never a pin, a Favorite or part of a split). The keys it has handled are kept on disk, so a tab taken back out of the Archive is not closed again by an old request.
- **The answer.** The holder writes `done` or `refused:<why>` in the record. The asking computer then deletes it. "The record is gone" is never read as an answer.
- **Pages with something to lose** are not closed: what tab discarding protects (typed text, sound, a capture, a call, a download), a page with a "Leave site?" question, and a tab used in the last few minutes. The asking computer says "<name> kept it open. It may have unsaved changes."
- **A Profile with no window** on the holder: `CloseTabsIntoArchive` needs one, so the request waits.
- **A holder that is away.** The row reads "Will be archived when <name> is online", with *Undo*, which deletes the record. A request older than 7 days is dropped by both (an hour is allowed for clocks that differ).
- **A holder that cannot do it** (an older version, a phone until its app has it): the holder says that it can in a record of its own, `closetab.can.<device>`, with its version and a date. Without it, or when the device has been silent for 14 days, the row has no "×".
- **Where it goes.** Into the Archive of the computer that had it, and, once it has answered `done`, an entry in the Archive here, so that the person who archived it finds it.
- Limits: at most 100 open requests; a request made twice for a tab is one. Nothing is ever asked by a rule or a timer, only by a person's click.
- SPEC gets a section 6.14 with vectors before any code. It adds the put and the delete of these keys to what a joined desktop may send.

## 5. Tests

**A. Rules** (`mac_sync_smoke`, `cloud_account_smoke`, `phone_sync_collect_smoke`, core tests): which Profile is started at launch; which is the account's; what a closing Profile may send; that no list, restore state or missing file ever yields a removal.

**B. Two browsers on the Mac mini.** Two user data folders of one packaged build stand for two computers. `tools/chromium-all-profiles-qa.mjs` does that against the headless Hub, and `tools/chromium-all-profiles-cloud-qa.mjs` drives one browser against the real sync Worker, with a native replica as the other computer.
- The browser takes only the production and dev addresses for Cloud sync. The stand-in accounts service is served as `accounts-dev.crescentbrowser.com` and the real Worker under Miniflare as the sync-dev host, both on loopback with a certificate and host rules, as `chromium-hosted-lookup-qa.mjs` does for accounts. The rule for every other host is `MAP * ^NOTFOUND`.
- Pinning, unpinning, closing the last window and reopening from the Dock or a menu are done as real input in a visible window. The QA edits of today go around them.
- What was sent is read by a third member, a native-core replica in the same vault. The vault is encrypted, so the Worker cannot be asked.
- A large library: four Profiles with one Space each, 600, 630, 740 and 10 pins, 135 folders, some split views, Favorites, the same address in two Profiles, and about 1,100 Today tabs. All synthetic.
- Cloud only. The self-hosted Hub gets the tests it has (`chromium-mac-sync-qa.mjs`) and the no-window test of #132.

After every scenario one checker compares, on A, on B and in the vault, the full list of pins, folders, Spaces, Favorites, order and names per Profile. It also reads every command the third member received and fails on any removal the scenario did not make, and compares Today tabs with those before.

| Scenario | Passes when |
|---|---|
| Launch A with a window of Work only; change Work, and change Home on B | Both arrive; no window of the signed-in Profile was made |
| Close each Profile's last window 1 s after a pin, a rename, a move and an unpin | B has all four changes without A opening that Profile |
| The same, then quit at once; and then kill the process | They arrive now or after the next start; never lost, never doubled |
| B edits all four Profiles while A has none open; then open each on A | Shown within 2 s, and A's first send undoes nothing |
| Kill A at random moments, 50 times, during restore, close and send | The checker finds the same library every time |
| Restore that brings back only part of the pins (#124) | No removal is sent; the missing pins come back |
| Two Profiles signed in; sign one out; sign out the last | Sync goes on; then stops, with everything still on this computer |
| B joins with Profiles of its own, one with a matching name | Asked once; nothing merged or uploaded without an answer |
| Offline for an hour, both sides edited, back online | The union of both, no duplicates |
| A new build on A and v0.1.5 on B | The same library; this is what the owner has while updating |
| The phone's client edits during all of this | Nothing lost |
| Two windows of one Profile; one closes | No change is sent that nobody made |
| B deletes a Space, then a Profile, that has no window on A | A shows it on opening, and never sends it back |
| "Leave site?" cancels the close of the last window | Nothing is sent as if it had closed |
| The first start after #124, with no kept list; `published.json` damaged; the disk full | No removal is sent |
| A split pair in a Profile, whose last window closes | Still a split on B |
| A Profile closed, the app quit and started again, the Profile opened by icon, menu and Dock | Its Today tabs are back (icon and menu pass today) |
| Archive a tab from B: A online; A asleep, then awake; A on v0.1.5; undone before A wakes | Closed on A once and in its Archive; the same later; no "×" offered; nothing closed |
| The same where A's tab has moved to another page, was pinned, is in a split, has typed text, or was closed already | A keeps it (or has nothing to do), and B says so |
| Two computers ask for the same tab; the request is replayed; the record is damaged or names another device | At most one close, of that tab only |
| A tab archived from B is taken out of the Archive on A | It stays open |
| Two tabs with one identity; a Profile with no window on the holder; the holder is a Hub Mac | Neither is closed; it waits; it works the same |
| Careful mode on a Hub Mac, both directions; a hold across a restart; a pin another computer unpins; a deleted Profile; a thing purged while it waits | Each is held and listed |
| A Profile's last window closes with its tabs shared | Its pins are sent; its rows on the other computers follow the rule of today, and no other row goes |
| Every scenario with careful mode on | No removal passes without an answer |
| 12 hours with edits every few minutes and Profiles opened and closed | Same library; memory and request counts level |

Each run is also made on the build before the change, where the matching gap must show. A test that cannot fail proves nothing.

**C. Two real Macs** (the mini and the MacBook) with a synthetic account on accounts-dev and sync-dev, in test folders: sleep and wake, a change of Wi-Fi, a day of use.

**D. The owner's library, last.** Only after A to C pass, and with the owner's go-ahead:
1. Careful mode is on by itself on each updated Mac. Leave it on until the owner turns it off.
2. In the version in use, export every Profile to a file (the export Crescent has). A copy of files cannot take back a removal that has reached the vault; the export and the vault's Trash can. Write down the steps to restore from each, and try them on a test library first.
3. With Crescent quit, copy its whole data folder and keep the copy closed. It has the same device identity and session as the original, so opened online it would sync as an old twin. If it must be opened, then only with every host blocked by rule (not by turning Wi-Fi off), and with the real Keychain, as a stand-in one cannot read it.
4. Count tabs, pins, folders and Spaces per Profile.
5. Update one Mac. The one still on v0.1.5 has no careful mode, so leave it closed meanwhile. Count again after 1 hour and after 24 hours, then update the second Mac. The export and the copy are kept until the owner says otherwise.

## 6. Shipping

1. **First:** #124 and careful mode. Then the harness of 5B, run on the build of today, where G1, G2 and G4 must show.
2. **Release 1:** steps 1 and 2, with the first half of step 6.
3. **Release 2:** step 3, step 7 and the rest of step 6, then step 8 behind a switch until C passes.
4. **Release 3:** step 5 for Crescent Cloud, the only one that adds data to the library that was not there. The self-hosted Hub's part after it.

Each can be taken back by an older version, as no step changes the format of what is stored in the vault. If one must, it is said in its pull request and needs SPEC changes and vectors first.

## 7. The owner's answers (2026-12-23)

1. A Profile made after a computer joined goes in by itself. The ones it had before are asked about once, with everything ticked.
2. Today tabs stay on each computer and are listed on the others, in layout A (step 7).
3. "×" on such a row asks, and then archives the tab and closes it on the computer that has it (step 8).
4. Step 0 may start once this plan has passed its review.

## 8. What the review changed

Taken: step 2 redesigned; the choice of the account's Profile moved into step 1; careful mode in place of a file of would-be removals; the harness described as the switches allow it; more scenarios; the owner's steps with an export and an unopened copy; the first half of step 6 in release 1; the self-hosted part of step 5 put off; facts in sections 1 and 2 corrected.

Not taken as written:
- *Today tabs of a Profile that was not open at quit may not come back.* Tried on a build: they do, by icon, by menu and from the command line. The Dock, with that Profile the last one used, was not tried and is in the scenarios.
- *The rule with a tilde in place of the caret in the catch-all.* The tilde is read as a host name and may ask the network (`chromium-test-process.mjs`). It is the caret.

**The second review** (steps 7 and 8 new, step 0 in detail): "pass with changes". Checked in the code and taken: the two kinds of removal careful mode missed, its trigger, and how the two directions differ; the open tabs of a Profile with no window; the hash, the answers, acting once, the exact match, and the pages that are never closed in step 8; *keep both* as the default in step 5; more scenarios.

## 9. Design note for steps 1, 2 and the first half of 6 (2026-12-25, written against main 8e404ef1, before the code)

**What is there.** The account is a `CloudAccount` that exists only for a Profile that was handed to `ForProfile`, and today that happens only for a Profile that has a window (`settings_services.cc`: `StartLinking`) or is in Settings or Welcome. A signed-in Profile is therefore unknown until a window of it opens, and `MacSync::SignedInProfile()` wants exactly one loaded and signed in (`SignedInPaths().size() == 1`). The joined role (`MacSync`) reads and sends only through windows and loaded Profiles; the host role (`PhoneSync`) also lists unloaded Profiles from their Preferences (`RefreshWindowlessProfiles`, `DiskReads`) but, like the joined role, lists them without pins and does not speak for them (`AppendProfile` with `covered == false`).

**Step 1: the rule that picks the account's Profile.** A pure function, `AccountProfileFolder` in `cloud_account_policy.h`, over what Local State knows without loading anything (`crescent.profile_accounts`: folder to account id, written at every sign-in) and what a loaded Profile adds (hosts the Hub). Candidates are the folders recorded as signed in. Two different account ids among them: no Profile (a conflict, as today; nothing is loaded and Settings says why). One account: the Profile that hosts the Hub when it is loaded and says so, else `Default`, else the lowest folder (`Profile 2` before `Profile 10`). The pairing is the account's (its slot is keyed by the account), so "the one recorded for the pairing" is the same Profile as "the one recorded as signed in to that account". `MacSync::SignedInProfile` uses it instead of wanting exactly one, and `KeepsProfileForSync` holds only that Profile (the others no longer count as "another signed in", so they sync as ordinary Profiles and may sign out). At launch, from the first window of any kind (that is the end of startup that exists: nothing here runs windowless at start), if Local State has a pairing or a Hub and the rule names a Profile that is not loaded, `LoadProfileByPath` loads it under a keep-alive of its own, with no window, and `ForProfile(...)->StartLinking()` is called. When the session turns out to belong to another account than the pairing's, or the load fails, the keep-alive is let go (a failed load rests 15 s, doubling to 10 min). Not for a Profile that is ephemeral, omitted, managed, marked for deletion or gone, and not while Welcome is open. Once the account is loaded, `HoldProfileForSync` takes over the hold and the loader's own is dropped.

**Who holds what.** The loader's keep-alive (launch only, until `HoldProfileForSync` has the Profile) and `kBackgroundSync` (the account's Profile, as since #132). Windows hold their Profiles as ever. Nothing else is loaded: Profiles with no window are read from their Preferences files on the disk, which costs no memory and no extensions (step 2).

**Step 2: what a round may cover.** One way for both roles. A new set `PublishSnapshot::send_only` holds the Profiles that are read from disk or from preferences with no window: their Spaces, folders, names and pins (the kept list `crescent.kept_pins`, which `FlushPinSync` writes, and the notes `removed_pins` and `removal_markers`), and nothing else. The core planner for a send treats `covered` plus `send_only` as covered, with three limits: their open-tab rows are never closed by this (only the existing `no_open_tabs`, a last window closed in this run, does that), a pin the record has that the read lacks is let go and never trashed (as for any lost pin), and nothing is applied to them: `PlanApply` reads `covered` alone, so what arrives waits and is applied when a window opens, before the first send of that Profile (as now: the apply step comes first in the round). A Profile is `send_only` only when its kept list exists on disk (or is in memory for a loaded one that has no window) and it is not restoring. The joined role calls `RefreshWindowlessProfiles` before a look and a round (a stamp check per file, a read only when a file changed); an unloaded Profile's file changes only when it is loaded, so the cost is a `stat` per Profile. A round with `send_only` Profiles and no window runs its send (the "waiting for a window" end applies only when nothing at all can speak). Deletions of a Profile with no window go from its markers on disk (`ParseWindowlessProfile` reads them), whether the Profile is loaded or not. Split views: the kept list holds a split's pages as pins and the snapshot has no notion of a split, so a covered Profile with no window says exactly what a windowed one says; the scenario "a split pair whose last window closes" checks that B still has the split.

**Quit.** Keep-alives are released by the browser's shutdown; no round starts after `HasShutdownStarted`; nothing is added to the quit. What was not sent is sent at the next start from the kept list and the markers (they are on disk). **Sign-out.** Closing the pairing drops the hold and the loader's keep-alive, and the Profile unloads when nothing else holds it; the Profile's pins stay where they are. **Two accounts.** No account Profile is chosen, nothing is loaded for sync, Settings says which two. **Managed, ephemeral, deleted.** Never the account's Profile at launch; never `send_only` (the existing `FolderMayBeRead` and `ProfileMayBePublished` rules already leave them out). A deleted Profile has no folder: the load answers null and rests. **Memory.** One more loaded Profile only when the account's Profile has no window (its profile services and extensions start: to be measured, limit 150 MB), and none for the rest. A person who does not sync has no pairing in Local State and no session: nothing is loaded and no file is written.

## 10. The rules as built (2026-12-26, after three reviews; they replace what section 9 says otherwise)

**One rule for what is sent.** A Profile that is not read from a window (its preferences are read, or it is only listed) is as this computer's disk has it, which may be behind the Hub. It sends only what can be shown to be a change made here: a new thing; a removal with its own marker; or a change to a thing the Hub still has exactly as `published.json` says it was told. Everything else waits for a window, where the Hub's changes are taken in first. The core decides it in one place (`publisher.cc`: `WaitsForAWindow`), on both roles.

- What is compared is what the Hub was given, not the browser's own form of it (a theme, an address with a slash).
- What a list merely lacks is neither trashed nor let go of.
- A new page in a folder or Space that was deleted elsewhere goes to the live place above it.
- A thing moved into a place that the Hub has inside it by now waits: that move makes a circle.
- A Profile whose window opened after the last apply round counts as one with no window until a round has reached it.
- The list of Profiles itself is never behind: a Profile whose deletion was called off comes out of the Trash at once.
- An open tab of this computer's own that is a pin here now was pinned here, also in the second before the last window closed.
- What was purged elsewhere goes from here too. Only a thing this computer's person has put back after that gets a new id. A folder that was purged while something was put in it here stays for that one thing; the pages deleted with it stay deleted.
- A thing that is listed in another Profile here (its Space was moved elsewhere) is never made a second time.
- A Profile that was just put in a library by this computer as a new one ("Sync this Profile", or the other Profiles of the computer that founds the library) is sent for at once with no window: the Hub has nothing of it that is not known here. The link carries the mark of its lists (below), and the next round writes the Profile's own entry in the record with it before anything is sent (`publisher.cc`: `NoteNewProfile`; `mac_sync.cc`: `ReadTask`). Only the first link: a Profile that is added again may have gone on on both sides, and waits for its window.
- A page that is open in a Space that is in the Hub's Trash is not shared. Its row would be refused, and everything sent with it would wait.

**One rule for a pin that has the id of an open tab.** A pin keeps the id of the open tab it was made from, and the Hub has one thing per id. So a row that ended, or that is there, may be this very pin's past. A pin that is in the browser goes away only when another computer that is in the vault now holds its id as its own open tab, or closed it: that takes unpinning it first. This computer's own rows count for nothing, nor do rows that were forgotten, nor those of a computer that is no longer in the vault, which is what this computer was if it was removed and joined again (`removals.h`: `RemovalEvidence::Unpinned`). The core notes who closed each row. The case that showed it: a page is open and shared; its Profile is signed in to another account by mistake, so the link ends and this computer closes its rows; the page is pinned; the account signs out and the person chooses Add. The pin used to go to the Archive.

- After a removal in Crescent Cloud the old rows stay in the vault and nobody may write them. Such an id is as good as purged: the pin that has it here gets a new one, once.
- When a removed computer joins again, what has come of its deletions (`removals.json`) goes along to the new pairing. A Profile that was closed all the while still has the markers of deletions that are done, and they must not count a second time.

**One rule for lost and old files.** What this computer knows of a Profile is three things that belong together: the record (`published.json`), the ids (`ids.json`) and the Profile's own lists (its Preferences). When one of them is lost, or is from another time than the others, this computer does not know what was changed here and what elsewhere, so it says nothing for that Profile, its deletions included. A window settles it: the Profile is joined to the Hub again exactly as Add does it. Where the two differ the Hub's name and place stand, what was removed elsewhere goes here too (into the Archive), and only what the Hub has never heard of is new. A person has nothing to do but open the Profile, and an ordinary change waits for nothing. The core decides it in one place for both roles (`publisher.cc`: `UnsettledProfiles`, `SettledRecord`).

- *How a file is known to be old.* Each stretch of changes of a Profile's Spaces, folders and pins has a random mark with a count, written with every change in the same write (`crescent.sync_marks`, `profile_id_service.cc`). The record has the mark it was made with, and once it is written the Preferences remember which that was. The record's mark is among the remembered ones, or one of the two is from before the other. No copy from before can have a later mark, whatever is changed in it since. `ids.json` has a number that grows with each change, and the record notes it: a lower one is an old copy and counts as lost.
- *Ids that are lost* are made again by id only, over every Profile that can be read, from the record or, when that is lost too, from what the Hub has. (One thing more, only then: a pin with the address and the place of one the record has here is that pin.) A Profile with no window in which something is not found and something is unknown waits; so does one that cannot be read. A marker of a Profile that is not loaded is used only once its binding is in `removals.json`.
- *An old deletion.* When the Hub has done what a marker asked, the record says so (`Entry::mark_done`), and that marker does nothing any more, also when `removals.json` is lost, damaged or old and the thing was put back elsewhere since. In a Profile that has to be settled no marker counts: it cannot be shown to be newer than what the Hub has.
- *With a window*, a single thing the Hub has and the record has never heard of (a crash between a send and its record) is taken as the Hub has it, by the same rule: its place and name, or that it is in the Trash, where it stays.
- *The first round of a run* applies and sends nothing before every linked Profile that is not loaded has been read once.
- *What it cannot tell.* A whole earlier time of one computer (all its files from a backup) that held an unsent change sends that change. `published.json` alone, put back to before a send that was made with no window, sends that one change again. A deletion that was not sent when the files were lost is undone once: the thing is there again. A folder list that cannot be read for a while, in which another computer deletes the folder or a page of it and empties the Trash: that comes back once. Going back to an older version and forward again: closed Profiles wait until they are opened once, and deletions and renames that were not sent yet are undone. This computer's own sync folder lost, not by a removal: its old open-tab rows look like another computer's, so a page that was shared then and pinned since is taken for a pin that was unpinned there. (Older than this work: a move, or another place in its list, that waits in the queue of an offline computer brings the thing back once when somebody deletes it meanwhile.)

**A new place in a list gives way to a move out of it.** Pinning between two pins can number the whole list again. That no longer writes back a pin that somebody moved elsewhere meanwhile.

**A computer that was removed comes back only by a real sign-in by a person**, in any Profile, after any restart, crash, update or retry. The removal is written down before anything else is done about it (Local State `crescent.removed_by_hub`), and every session of the account on this computer ends with it: the loaded Profiles sign out, and the saved sessions of the others are deleted. A session that is found on the disk later is no sign-in: it is ended when its Profile is loaded, no Profile is loaded for it, and it is not counted. Only signing in, in a Profile, lets that Profile join again (`crescent.signed_in_after_removal`, written in one place: `CloudAccount::SetSignedIn`; `mac_sync_policy.h`: `StepForRemovedMac`).

**Left out means not there.** A Profile that is another account's, managed, not written to disk or resting after a refusal is not in the send at all: no Space name, no deletion. Site icons and looks follow the same list (`MacSync::SourceFolders`, `PhoneSync::FoldersNotToRead`).

**Reads.** A Profile that is not loaded is read from its Preferences file, never while something it wrote is on its way to the disk, and never from before it was loaded. The read writes nothing. A Profile with an import that has pages left to make, lists that do not fit each other, or no kept list is only listed.

**Which account.** One list of the Profiles that are signed in, from Local State and from what is loaded; a record whose saved session is gone, or cannot be opened with the Keychain's key, counts for nothing (looked at once at the start; a Keychain that only refuses says nothing), and which account it was stays known. One Profile carries the account: the one that hosts the Hub, else the one held already, else a loaded one, else `Default`, else the lowest folder. It is loaded at the start with no window and held; when it signs out or is deleted, another one of the account takes over. A managed Profile carries the account only when no other does.

- Two accounts at once stop sync on a joined computer until one signs out. Settings says so and names the Profiles. The Hub's computer goes on for its owner's Profiles.
- **Signing in to another account ends a Profile's link** (`crescent.profile_accounts_since_link`). Nothing is removed on the Hub, on other computers or here. Settings shows it as "Only on this computer" with Add, and only Add puts it back. A notice says so once, also on the Hub's own computer, names the Profile and points to Add. Pages that went elsewhere while the link was ended do not come back with Add.
- When every Profile's link has ended that way (also the only one of a computer with one Profile), there is no Add: the Profile that is back in the library's account is asked, once, as one with a library of its own is (Settings > Account: add its Spaces to the Hub, or keep them here). Nothing is sent before the answer. After it the other Profiles have their Add.
- A second account counts until its Profile is signed out or deleted. A session that has ended at the account service is only seen when that Profile is opened: until then sync stays stopped, and Settings names the Profile. Deletions are watched from the start of the browser, so that sync goes on in the same run whichever window is open (`CloudAccount::StartAtLaunch`; before 2026-12-28 only from the first Profile that was loaded or held for sync, so with two accounts not at all).
- The account's own Profile joins like any other when another Profile was linked first, and so does a second Profile that is signed in to the same account. One of them, the account's, pairs for the computer.
- A Profile of the Hub's computer may sign out only beside another one whose session the account service has confirmed in this run.

**When.** The last window of a Profile that closes asks for a send at once; if the Profile unloads, as soon as it has been read again. A round that failed before it could send is owed, and sends when the Hub answers. While pins, folders, Spaces or deletions are unsent only they have to hold still, not the open tabs.

**Settings** says Synced only of a Profile a send spoke for with nothing left to send, each Profile by its own library (page titles and open tabs do not count); "Updates when you open it" for one with no window, and "Open it to finish syncing" when something in it waits; and names a fault of this computer as one. **The blocking pack** is not given to a Profile that has no window yet.

**Known, not part of this:** the Today tabs of Profiles with no window that are lost after a kill (also on main; another branch).

## 11. Step 8 as built (2026-12-26)

The contract is SPEC 6.14 (`packages/protocol/SPEC.md`) with `vectors/archive-requests.json`. The rules are `native/core/sync/archive_request.*`; the browser's part is `chromium/crescent/archive_elsewhere.*`, and the row and the question are in `other_computers.cc`.

**The switch.** The feature `CrescentArchiveElsewhere` is on in every build that is not an official one, and off in release builds. For one start: `--enable-features=CrescentArchiveElsewhere` (or `--disable-features=`). For everyone, once section 5 C has passed: make it enabled by default in `archive_elsewhere.cc` (the `OFFICIAL_BUILD` branch). A computer where it is off takes back what it said, so no other computer shows "×" for its tabs.

**Where it differs from step 8 above, and why.** Each time the safer way was taken.
- *The key is made from the request* (a hash of its members), not drawn at random. A request copied under another key, or changed under its own, is then not a request, so a handled one cannot come back under a new name.
- *The holder acts only on what it read right after a pull that reached the end of the journal.* Without it a computer that wakes up could close a tab whose request was taken back while it slept.
- *"Exactly one tab has both that id and that address"* is "exactly one tab of the browser has that id, and it is at that address". Two tabs with one id at different addresses are left alone too, and so are a tab and its twin in a copy of the Profile's folder, although the copy has an id of its own.
- *It closes as the sidebar's own "×" does* (`CloseTodayRow`), not with `CloseTabsIntoArchive`, which is made for the deletion of a Space: with it the window goes when its last tab does. The page goes to the same Archive, and the checks `CloseTabsIntoArchive` makes are made first.
- *An old request* closes no page that was used, or taken back out of the Archive, after it was made (review, 2026-12-26). The computer keeps when each tab was last used for as long as a request lives, and counts a time it does not know as a use.
- *A page in front* is archived when nobody has touched that computer for 30 minutes with its screen on and unlocked, and never from a full-screen window; a page in the background, or one behind a locked or dark screen, after 5 minutes (coordinator, 2026-12-26; the owner may change it). Waking the computer is not a use,
  a press in the page is. "Used" is the last time the page was in front with somebody there, not when it was shown: one read for an hour and left just now is in use, and one that came back with its window is not.
- *Something to lose* is typed text, also in a tab that is not loaded or whose page got its text back after a start (that it would survive the Archive too is not certain); a page that may ask before it is left; a PDF somebody pressed or typed in (Chromium's viewer does not tell the browser whether a form was filled in, so one that
  was only looked at is archived and any other kept); Keep Loaded; and what keeps the browser from unloading a page: sound up to a minute ago, a call, a Peek over it, a USB or Bluetooth device, developer tools, an extension that protects it, a download under way, a page on its way to another address (not one that loads its
  own again, as every tab does after a start).
- *A request whose row is gone* at two complete reads, three minutes apart, is taken back by the computer that made it, and said ("is no longer listed on …": why is not known): with no row nobody could undo it. So a Profile whose last window closes loses its requests with its rows; the other side still waits for a window if one stays.
- *Undo holds* through any quit, kill or lost connection, on any computer (review, 2026-12-26). A request is one command, by an id made from its key, so sending it again after a quit never brings back one that was taken back; an Undo is remembered on disk, for another computer's request too, and deletes again until the record is gone; and it takes the
  command id of a request that was never queued. `UndoHolds` in `archive_request_test.cc` plays it in random order. What is left: a press followed within milliseconds by a kill, before anything is on the disk.
- *After a crash* a Profile whose saved tabs are still to come back is one whose tabs cannot be looked at: the request waits, so nothing is called closed that is about to return.
- *With section 10 (2026-12-27):* what a computer remembers of requests is kept by the library's id, whichever computer hosts it, so moving the Hub loses nothing. A tab's id is known only once the first round of a run has read `ids.json` (it waits for the closed Profiles), and not while that file is lost: until then a request waits, or a tab
  with an id from elsewhere would be called gone. A Profile that must be settled first says nothing, so its rows stay and a request waits; one whose link ended by another sign-in is no longer looked in, its rows go and the request is taken back; nothing of a request is listed or shown in a Profile of another account. A computer that
  was removed and is back is another device, for which nothing old waits. An archived tab ends as this computer's own row, which is never taken for a pin that was unpinned (`AnArchivedTabAndAPin` in `two_desktop_test.cc`).
- *Two clocks:* the vault gives no time both computers share, and its order says when a request arrived, not when the person asked. So a use up to ten minutes before the request counts as after it (each computer is at most five minutes from the Hub's clock, or it cannot sync). A tab used on one computer is therefore kept when it is archived from another within ten minutes.
- *A disk that takes nothing:* nothing is closed, and it is tried again after a minute, doubling up to an hour.
- *The computer that loses the tab* shows one quiet notice, "Archived from <name>: <title>", one for several, and its Archive entry says the same (coordinator, 2026-12-26). The page listed on the computer that asked says "Archived on <name>".
- *Left-over records* of removed computers, and broken ones, are deleted by any computer that does this, after 30 days.
- *With the feature off* nothing runs and nothing is kept; what an earlier start told the others is taken back once.
- *The memory of handled requests is damaged:* what is open then is answered with "kept", never acted on.
- *Undo a moment too late:* the page is closed already. The answer is written all the same, and the person is told.
- *More answers in words* than the plan's one, each saying only what is known: another page, pinned, in a split view, busy, set to Keep Loaded, used recently, closed already, no answer in 7 days. The row says it for a day; a notice says it once, and several at once in one. "When <name> is online" is said only while nothing was heard from it since.

## 12. A page or folder moved to another Profile (2026-12-27)

A move between Profiles is not one write: two Profiles have two Preferences files and two session files, and other computers hear of it from two places. A page is made again in the other Profile under a new id, and the old one goes. Two rules carry all of it:

1. **The old page goes only when the new one is on the disk**, read back from the file in this run; and, for other computers, only when the Hub has the new one.
2. **Nothing throws a page away because of a move**, at a start or behind a closed window. Where it cannot be known what is true, both pages stay, as ordinary pages. A second copy is the person's to close.

**On this computer** (`space_menu.cc`: `StartRowMove`, `LetGoOfRow`, `TakeBackRowMove`). Each step begins when the one before was read back.

| Step | What is on the disk | A kill after it |
|---|---|---|
| 1. made | Nothing yet: the pages and folders are in the other Profile's window, each in its place | Only the old Profile has them |
| 2. counted | One write of the other Profile's Preferences (the pins it keeps, its folders, their places), and its session | Both have them |
| 3. closed | The old Profile's Preferences: its lists without the pages, a deletion marker for each that says where it went | Both, or only the new one (the old session may bring a page back; its marker then ends) |
| 4. saved | The old Profile's session | Only the new one has them. An empty folder may be in the old one still: it goes last |

- **Text that somebody typed** and that is not sent or saved does not go with a page, which is opened anew there. Before anything is made it is asked once for the whole move: "Move “Tickets” to Work? It may have text you typed that isn't sent or saved. …", Move or Cancel (the default). It is not refused, since a page counts as typed into until it is loaded again. A tab that is not loaded counts when its history has a draft.
- **Before step 3 everything is looked at again**, here and there. If a page was renamed, moved, put to sleep, closed, put in a tab group, set to Keep Loaded, or has gone on to another page, or is on its way to one (a link was pressed and the answer has not come: the tab still shows the old address), if something was typed into it since, if a window is gone, or if a file could not be written, the person's change wins and the move is taken back.
- **A take-back** removes only copies that are in an open window of the other Profile and exactly as they were made (the same list), and that do not ask before they close. Folders beside them get the places back that they had. Everything else stays, also when that window is gone or its file cannot be written, and the person is told: "Nothing was moved. … A copy may have stayed in Work."
- **After step 3** the same holds for the old folder: renamed meanwhile, or with something new in it, it stays.
- There is no note of a move on the disk, and a start does nothing about one. Only the move that is under way knows what it made.

**On other computers** (`publisher.cc`). The deletion marker of a moved thing says which id it has now, and in which Profile (`to`, `to_profile`). Such a deletion is sent when the Hub has the copy. The copy goes first, in a command of its own; then the Hub's confirmed state is looked at (on a joined computer: not what is still in its own queue); then the old page goes to the Trash, last of all. Nothing else of the old Profile waits. A folder or Space that still holds a waiting page on the Hub waits with it.

*While a move is under way* this computer sends nothing, and a round that had begun goes no further. That hold lapses after 60 seconds. A move ends by itself before that: 40 seconds at most until the pages leave, and 15 for the last writes. If it lapsed all the same, the copy would be told while the old page is still there, so both would be on the Hub for a moment; the old page still goes only by its marker.

*How the wait ends.* The copy is on the Hub. It was deleted, or unpinned. It was moved on: then its next copy counts, any number of times, also back to where it began. Its address is not one that is sent. Its Profile is deleted, is only on this computer, or belongs to another account. The Profile was read and has no such page, and no marker of it (its files are from before the move): the old page stays, and comes back here. A Profile that is closed is read from its file and holds up nothing. One that cannot be read, is not settled (section 10), or is being joined makes the page wait, and Settings says to open it. A marker that a send had to leave out counts as one that is there. Nothing is sent again and again meanwhile.

*A deletion that was lost* (the sync file was put back, or the answer never came) is made again, as long as nobody has changed the old page since.

*What somebody does to the old page elsewhere while it waits.* It goes only as this computer last told it.

| Elsewhere | In the end, on every computer |
|---|---|
| Another address, a reminder, moved to another list or folder, made a Favorite | Two pages: the copy where it was put here, and the old one as it was changed there |
| Another title | One page, the copy. A page changes its title by itself, and the Hub's record does not say who did |
| Another place in the same list | One page, the copy |
| Its folder renamed | The copy of the folder with the pages, and the renamed folder without them |
| Its folder moved by a phone, or into another folder | One folder, the copy |
| Its folder moved to another Space by a computer (a new folder is made there, with the same pages) | Two: that folder with the pages, and the copy |
| Taken out of a folder that was moved here, also when that folder is deleted then | It stays where it was put there; the copy of the folder has it too |
| A page added to a folder that was moved here | It goes to the live place above; the rest is in the copy |
| Unpinned (it is that computer's open tab now) | The copy, and that tab |
| Deleted, or its Space deleted | The copy stays: the person moved it here |

*Limits.*

- A page can be in both Profiles after a kill in the middle of a move, or after a take-back whose window was closed. It is never in neither.
- A name that a person gave the old page on another computer while it waited goes with the old page.
- A change made elsewhere while the deletion is on its way (in the second of the send, or while either computer is offline and its queue waits) goes with the page into the Trash. The copy stays.
- When somebody elsewhere takes a page out of its folder to the place just above, and the folder is deleted later, the page is where such pages go by themselves. Nothing says that a person put it there, so it goes, and the copy stays.
- A page that is moved to Today is a tab of this computer: the old pin is deleted at once.
- If a new place was already told to the Hub, the sync file is then put back to before that, and the page is moved on, the place in the middle can stay as a second page.
- A page somebody took out of a Space, when its Profile has no Space left to bring pages out to, can be in both Profiles.
- At most 4,096 deletions can wait in a Profile. A move that would not fit is refused: "That is too much to move to another Profile at once. Move it in smaller parts."
- A page with an address of more than 60 KB is not moved: a Profile's session cannot keep it.
- A click that the page has not handed to the browser yet, in the few milliseconds of a move, cannot be seen.
- A move is refused while either Profile asks "Restore pages?" or is still opening its windows, and while the other Profile has no sync id yet.
- An older version does not know `to`: it sends the deletion at once.

## 13. A whole Space moved to another Profile (2026-12-29)

After the move there is one Space, on every computer (owner). It is made anew in the other Profile, and the old one is deleted: section 12, for a Space with all that is in it. The Space, its folders, its pins and its Today pages get new ids there; no id is ever in two Profiles. Before this the Space kept its ids, and only the Hub's own computer could tell the Hub so: from any other computer the Space came back in the old Profile and was doubled everywhere.

**On this computer** (`space_menu.cc`: `MoveSpaceToProfile` to `CommitOldProfile`).

| Step | What is on the disk | A kill after it: the next start |
|---|---|---|
| 1. written down | An entry in Local State: both Profiles, the Space's id in each | Clears the entry |
| 2. taken in | The other Profile's Preferences: the Space and its folders | Takes the Space out of the other Profile again |
| 3. made | The other Profile's session: the pages | The same. Pages that its session brings back stay, in its first Space |
| 4. let go | After a last look at the old Profile, its Preferences, in one write (`ScopedOneRemoval`): without the Space, its folders and its pins, with a deletion marker for each that says where it went | Clears the entry. A page that the old session brings back stays, in the first Space |

Sync holds still from step 1 until the entry is cleared. A move that is taken back closes only the copies that nobody has used, and deletes the new Space with a marker, in case the Hub has heard of it. A page that asks "Leave site?" and stays is left where it is, in the Profile's first Space; it does not go along with the next Space that moves. A move that an earlier version had finished without clearing its entry gets the markers that it lacks.

**On other computers.** The copy goes first and the old Space last, as in section 12. Two things are different for a Space:

- **A new name or color that the old Space gets elsewhere meanwhile does not keep it.** It stays only when somebody has put it in yet another Profile. What is in it is looked at thing by thing, by the table of section 12.
- **Names and saved pages go along.** The Hub has one title for a pin and cannot say whether somebody gave it. A computer that makes a pin with the address and the name of one that it has, or had, takes the title for a name (`ApplyAction::named`). A page that a phone saved for the old pin is given to the new one before the old one goes (`node.setCapture`, all that a joined computer may do with it: pass on one that is there), when both are pins of the same address and the new one has none of its own.

**The other Profile may not sync** (`mac_sync.h`: `Library`).

- It comes into the library by itself, on Crescent Cloud a moment after it was made: the old Space waits for that (`PublishSnapshot::library`).
- It never does (it is kept on this computer, managed, signed in to another account; and every new Profile on a computer that joined a Hub): the person is asked before anything is touched. "“Work” is only on this computer. “Home” will leave your Hub, your other computers and your phones.", Move or Cancel (the default).
- That cannot be told (signed out, or the lists cannot be read): the same question, and it says so.
- An empty Space, as one just made for another Profile, is moved without a question.

- Signed out it cannot tell what holds the library, and says "your other computers and your phones". A pairing that was only set aside is none: nothing is asked, and nothing is waited for.

**Delete Profile.** What was moved out of a Profile is deleted in it, and the Profile's own preferences are all that says so. So there is one rule (`HoldsMovedThings` in `removal_markers.h`), on the Hub's computer and on any other, connected or not, signed in or not, and whoever moved the thing and when: **a Profile is not deleted while something that was moved out of it is not over.** It is sent for, waited for (30 seconds at most, not at all when nobody can be told), and looked at once more right before the deletion begins. A Profile that is only on this computer is not held. The person is told what is so:

| | The Profile was not deleted |
|---|---|
| The dialog moved the Spaces, and the Hub was asked and does not answer | The Spaces were moved. The Profile could not be deleted yet, because your Hub does not answer. Try again later. |
| It moved them, and that waits for something else | The Spaces were moved. That has not reached your other computers yet, so the Profile was kept. Try again later. |
| Something was moved before | Something that was moved out of this Profile has not reached your other computers yet, so the Profile was kept. Try again later. |
| The same, signed out, or with the Hub on this computer turned off | … Sign in first, then try again. / … Turn sync on first, then try again. |

A joined computer that cannot tell the Hub when the dialog opens does not offer to move the Spaces, and says why: the Hub does not answer, or the person is signed out. Profiles that sync come first in the list, and one that does not is asked about as above.

**Known.**

- Another computer's own open tabs of the Space go to its Archive there, as when a Space is deleted. They cannot go to the other Profile, where their sign-ins and typed text are not.
- Another computer that has the new Profile closed shows the Space once that Profile has a window. Until then it is out of sight there, in the Hub all the time.
- A phone keeps the pages that it had open or archived in the old Space.
- Two computers that move the same Space to two Profiles before either has heard of the other: two Spaces, and both are whole.
- A window that was closed before the move and is opened again after it brings its old pins back, in the old Profile's first Space. After a kill in the middle of a move, pages can be in both Profiles, in the first Space of one of them. Nothing is closed for that: a page may have been used.
- Something added to the old Space on another computer while the move is on its way goes to the old Profile's first Space. When that Profile is deleted then, it goes with it.
- Spaces that were doubled by an earlier version stay as they are. Deleting one deletes that one, everywhere.
- A computer with v0.1.5 or older still doubles a Space that is moved on it. As the other computer it follows a move, but takes a name for the page's own title.
- The Archive of the old Profile keeps what it had of the Space. A rule that sends links to the Space is the old Profile's own: it does not go along, and does not find the Space again when it comes back.
- When the Hub is full it does not take the copy; the old Space stays there and on the other computers until it does.
- A move that an older version left unfinished after the Space had gone from its old Profile: its deletions name no copy. They can go before the copy does, and a page that a phone saved goes with them.
- A computer that was offline while the Hub's computer deleted a Profile keeps its own old copy of that Profile, as before, also the Spaces that were moved out of it.
- When more than 4,096 things are deleted in a Profile while a move out of it waits, the oldest markers go, and what they were for can come back.
- The emoji of a pin and its split view are on the computer where they were made. On the others the moved pin is a new one, and has neither.
- A Profile that is signed in to another account is called "only on this computer" too. It does not sync here, but that account's own library may have it on other computers.
- A page with an address of more than 60 KB stops the move, as for a single page.
