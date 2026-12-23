# Mac-to-Mac sync: applying the Hub's library on a joined Mac

Design of 2026-12-05, written against `desktop/release-pending-hub` at `d3fdac50`. The owner accepted all twelve recommendations in section 10 on 2026-12-05. **Phase A (the engine and one linked Profile, both directions) was built on 2026-12-06; Phase B and Phase C were not.** Section 11 says exactly what is built, what was left out, how each part is tested and where it differs from this text; the rest of the document is the design as written.
Paths are relative to the repository root. Each statement is marked **F** (found in the code), **P** (proposed here) or **U** (assumed, not verified). **F** statements describe `d3fdac50`; the line numbers in them have moved. Since then the code has gained per-account pairings (`crescent.account_replicas`, a `Crescent Sync Client <key>` folder per account), `crescent.hub_owner`, the host/join rule and `signOut` (commits `75afe2a5`..`aa072332`), and in Phase A the replica's single QA binding became links (item 3 of section 2 no longer describes `desktop_replica.cc`).

## 1. The design in one page

| Question | Answer |
| --- | --- |
| Engine | **P** Run the same pair the Hub Mac already runs for phones, `PlanPublish` and `PlanApply` with the `Published` record as the three-way base, on the joined Mac. Its backend is the replica (`DesktopReplica`) instead of the in-process Hub. |
| Hub Mac changes | **P** Small. The Hub Mac already applies any member's changes into its browser, so a joined Mac looks like a phone to it. It needs three additions: follow Space deletions, write one `settings` record (`hub.mac`), and name Macs in its device list. |
| Which Profile | **P** A local Profile is *linked* to a Hub Profile by taking that Profile's id as its `crescent.profile_id`. The Profile signed in on this Mac links to the Profile that hosts the Hub. A Profile in starter state links with no question. A Profile with its own Spaces or pins gets one choice: add them to the Hub (default) or keep that Profile only on this Mac. |
| Pre-join data | **P** Never removed. Linking is a union: what is only here goes up, what is only on the Hub comes down, what both have (same id) takes the Hub's version. |
| Protocol | **P** No wire change for Spaces, folders, pins, Favorites and snooze. Today tabs need no wire change either, but they need new publisher, collector and sidebar work (section 4.5). |
| Offline | **P** A joined Mac sends only right after a successful pull. While the Hub is off, nothing is queued; the difference is computed when the Hub answers again. |
| Order of work | **P** Phase A (engine, link, both directions), Phase B (deletions, Profiles, safety), Phase C (Today tabs). A and B make the two Macs agree on everything the Hub Mac syncs to phones today. |

## 2. What the code does today

1. **F** The Hub Mac's loop is in `chromium/crescent/phone_sync.cc`: `PublishTick` (461) collects a snapshot and sends it through `PublishNow` (`PostSend`, 547-582); the Hub's `changed` event (1848) starts `ApplyRound` (651), and `OnApplyRead` (682-757) plans on the UI thread with `PlanApply` (716), makes the changes with `ApplyToBrowser` (719) and keeps `RecordTextAfterApply` (732). The record is `Crescent Sync/published.json`, the ids are `ids.json` (70-73).
2. **F** `PublishNow` reaches the Hub only through a `HubCall` with four actions: `status`, `tree`, `command`, `sync` (`native/core/sync/publisher.cc:1283-1369`). `PlanApply` needs only the tree (`native/core/sync/apply.h:94`).
3. **F** (before Phase A) The replica is a narrow QA slice. It binds one Profile (`native/core/sync/desktop_replica.h:73-75`), refuses every push that is not one Favorite create (`desktop_replica.cc:584-602`), tracks a projection cursor (`695-707`), and limits each sync to 4 pages, 3 rounds, 8 envelopes (`191`). Settings can only preview (`chromium/crescent/settings_view.cc:2322-2345`), and the class says so (`chromium/crescent/desktop_sync_join.h:26-28`).
4. **F** Nothing on the joined Mac reads the replica's tree into the browser. The only periodic pull is the account setup poll, once a minute (`chromium/crescent/cloud_account.cc:1302-1304`).
5. **F** A Hub node id is `<profile id>_<the browser's own id>`; a node made elsewhere keeps its id through `NodeIds` (`chromium/crescent/phone_sync_collect.h:77-79, 101-103`). The Profile id is the pref `crescent.profile_id` (`chromium/crescent/workspace_registry.h:16`), used only by sync, the delete dialog and Space moves (`profile_delete_view.cc:167`, `space_menu.cc:1684`).
6. **F** The collector reads regular Profiles only (`phone_sync_collector.cc:486`), and apply changes only regular Profiles with a normal window open (`phone_sync_apply.cc:65-84`). An Incognito or Guest window is never read or written.
7. **F** The publisher sends Profiles, Spaces, folders and pins, with a pin's snooze (`publisher.h:25-39`). It does not send Today tabs, splits, the Archive or a Space's colour (`phone_sync_collect.h:28-30` has no theme). The iOS app says the same: "Today tabs, splits and Archive are not synced (the desktop does not publish them)" (`ios/CrescentMobile/Sync/SyncBridge.swift:14`), and so does `docs/page-snapshots.md:14`.
8. **F** A Space or Profile that another device put in the Trash is kept and sent back (`apply.h:10-13`; only pins and folders are removed, `apply.cc:466`). A Profile's name was not applied (`apply.cc:323-324`; since 2026-12-07 it is, behind `ApplyOptions::profile_names`: section 17). A Space moved to another Profile is not applied (`apply.cc:254-261`).
9. **F** Welcome on a joining Mac skips Import and Favorites (`cloud_account.cc:748-754`, `docs/qa/two-mac-hub-setup.md:141`), so a Mac that joins during Welcome has a starter Profile. The `joined` fact is written once the first pull finished (`desktop_sync_join.cc:457-462`).
10. **F** The browser has no executor for the command layer yet (`chromium/crescent/content_blocking_policy.h:16`). The publisher labels its commands `user` or `import`, name `browser` (`publisher.cc:1201-1202`).
11. **F** The transport can long-poll: `GET /v2/ops?...&wait=S`, at most 30 s (`packages/protocol/SPEC.md:348`).
12. **F** `docs/plans/multi-mac-sync.md` already set the gates this design follows: reuse the collector and both planners against the client's core, bind Profiles by id and never by name, keep the client from purge and repair.

## 3. Which Profile receives the Hub's data

### 3.1 Linking

**P** A link is one row in the replica's sealed store: `{hub profile id, local Profile folder}`. Making the link sets the local Profile's `crescent.profile_id` to the Hub Profile's id. From then on every id the collector makes for that Profile is the Hub's own (finding 5), so both Macs name the same Space and pin the same way with no mapping table.

This replaces the single `localProfile`/`remoteProfile` pair and the projection cursor of the QA slice. The rule in `desktop_replica.h:73` ("a dedicated, empty regular local Profile") stays true for the automatic case and becomes one of two choices in the other.

**P** Which Hub Profile is "this one": the Hub Mac writes a `settings` record `hub.mac` = `{v:1, profile:<id of the Profile that hosts the Hub>, name:<computer name>}`, the way it writes `hub.vpn` (`phone_sync.cc:2184-2197`). The joined Mac links the Profile that is signed in to the account to that Profile. The record also tells the joined Mac that the Hub Mac runs a build that knows about joined Macs; without it the joined Mac does not link and says "Update Crescent Browser on your Hub Mac to sync this Mac."

### 3.2 The three cases

| The local Profile | What happens | What the person sees |
| --- | --- | --- |
| **Starter state**: one Space, no folders but the Welcome folder, no pins, no Favorites, no import library (the test `EmptyProfileForJoin` already makes, `settings_view.cc:2225-2243`). This is every Mac that joins during Welcome. | Linked at once. The starter Space becomes the Hub Profile's first Space (same id, the Hub's name and icon), so open Today tabs stay where they are. | Welcome step 11, under "Your Hub is here.": "Bringing in your Spaces and pins from Mac mini. 128 of 412." then "Your library is on this Mac." **Continue to appearance** is not held back. |
| **Has its own Spaces or pins** (a Mac used signed out, one that chose "Just this Mac" (called "Use without multi-device sync" before 2026-12-18), or one that retired its own Hub). | Nothing is linked until the person chooses. | Step 11 shows two radio rows in the same card: **Add this Mac's Spaces to my Hub** ("Your 3 Spaces and 41 pins join the ones on your Hub and appear on your other devices. Nothing is removed.") and **Keep this Profile on this Mac only** ("Your Hub's library opens in a new Profile. This one stays as it is and does not sync."). The first is selected. |
| **Not linked** (the second choice above, or any other Profile that existed before joining). | Not read, not sent, not changed. | Settings › Account lists it: "Side project · only on this Mac" with **Add to Hub**. |

**P** Other Hub Profiles: at the first join each one (at most 8) is made as a new local Profile with the Hub's name and emoji, already linked. Later, a Hub Profile this Mac lacks is a row in Settings › Account: "Research · on your Hub, not on this Mac" with **Add**. Sync never creates a Profile on its own after the first join. (2026-12-09: the first join's Profiles are made once from a record saved before any is made, and the browser opens only after they were pulled; see section 18.) A Profile made on a joined Mac after joining is linked at birth and published like any Profile on the Hub Mac.

### 3.3 What "Add this Mac's Spaces to my Hub" does

**P** One new pure function seeds the record for the Profile (`LinkBaseline`, section 6.2):

- A node only this Mac has: no record entry, so the publisher creates it on the Hub.
- A node only the Hub has: no record entry, so apply makes it here.
- A node both have under the same id (the Profile itself; the same Arc import made on both Macs, since an imported Space has one id wherever it is imported, `phone_sync_collect.h:133-135`): the record is seeded with this Mac's own form, so apply sees "the Hub differs and the browser has not changed" and takes the Hub's.

So the Hub's version wins for anything both have, and nothing is removed on either side. The commands this first send makes carry the actor `sync` / `mac-link`, so the journal shows they came from linking and not from the person's gestures.

**P** Before the first link of a Profile that is not in starter state, the existing Crescent export (Settings › Advanced › Export Crescent Data, format `crescent-local-export/v2`, `chromium/crescent/crescent_export.h:1-7`) writes a file into that Profile's folder, and Settings shows where it is. **F** The writer is inside `settings_view.cc` today, so it has to be moved out to be called from here. **U** That it can run without its save dialog.

### 3.4 Settings › Account on a joined Mac

**P** The production rows replace "Waiting for your registered Hub to connect." and the QA preview stays behind the QA switch (`settings_view.cc:2288-2345`):

- "Syncing with Mac mini · Up to date" / "12 changes to send" / "Your Hub isn't answering. Changes on this Mac sync when it does." with **Sync now**.
- One row per Hub Profile and per unlinked local Profile, as above.
- Notices that stay until dismissed, the pattern `PhoneSync::SetNotice` uses (`phone_sync.h:131-133`).
- **Stop syncing this Mac**, which is today's pause ("Use without multi-device sync"). It keeps the pairing, as the owner asked. *(Superseded 2026-12-06, section 16: a joined Mac cannot stop; it signs out.)*

## 4. Data flow

```
 Hub Mac browser ── PhoneSync (unchanged loop) ── DesktopHub ── journal (ciphertext)
                                                        ▲
                                      signed HTTP, LAN or tailnet, long-poll
                                                        ▼
 Joined Mac browser ── MacSync (new loop) ── DesktopReplica (HubCall facade) ── replica.sqlite
        ▲                    │
        └── collector, ApplyToBrowser, NodeIds, PublishGate: the same code both Macs run
```

### 4.1 The loop on the joined Mac (`MacSync`)

**P** A new class in new files, so the shipping host path is not refactored this week. It reuses the collector, `ApplyToBrowser`, `NodeIds`, `PublishGate` and `ApplyCoverage` as they are. Its files are in `Crescent Sync Client/` next to `replica.sqlite`: `published.json`, `ids.json`. `ForgetAccountReplica` already deletes that folder whole (`desktop_sync_join.cc:151-188`).

One round, never overlapping another:

1. **Pull** on the replica's sequence: `SyncPull` (the journal only, nothing pushed). Read the record, the tree (`DeviceCore::ViewJson`) and the tree's hash.
2. **Apply** on the UI thread, only when the hash changed or a linked Profile became readable (`ApplyCoverage::Due`): collect the linked Profiles, `PlanApply`, make at most 150 actions, save `ids.json`, ask each changed Profile's prefs to commit (`PrefService::CommitPendingWrite`), then keep `RecordTextAfterApply`. More than 150 actions: the rest are "not done" and the next round continues, which the record already supports (`apply.h:96-98`).
3. **Send**, only when step 1 reached the Hub in this round and `PublishGate` says the snapshot has held still: `PublishNow` with the replica as `HubCall`. Its `sync` pushes and pulls again; its record is kept.

What starts a round: the long-poll returning entries, a look at the browser every 5 s (the Hub Mac's interval), a network change, wake from sleep, a window opening for a linked Profile, **Sync now**, and a 60 s fallback. A failed pull backs off to 5 minutes at most.

**P** The loop runs only while the replica is `ready`, the `joined` fact is set, the signed-in account owns the saved replica (`CloudAccount::SavedReplicaOwner`), and the join is not paused.

### 4.2 Hub to joined Mac

| What | How it arrives | Notes |
| --- | --- | --- |
| Spaces: made, renamed, icon, order | `kCreate`, `kSetMeta`, `kOrder` (`apply.h:33-56`), made by `phone_sync_apply.cc:215-297` | The colour is not carried (finding 7). |
| Folders: made, nested, renamed, moved within a Space, order | `kCreate`, `kMove`, `kSetMeta`, `kOrder` | Collapse state stays per Mac (`SPEC.md:26`). |
| Pins: made, moved, address, name, order | `kCreate` makes an unloaded tab in every window of the Profile (`phone_sync_apply.cc:403-426`) | A live pin's page is never navigated by sync; only its saved address changes. |
| Favorites | The same actions under `fav:<profile>` | Per Profile, as today. |
| Snooze and wake | `ApplyAction::snooze` (`apply.h:50-54`) | A Favorite never snoozes. |
| Removed pins and folders | `kRemove`; a folder goes only with everything in it | The pages go where a local delete puts them. |
| Removed Spaces | **P** new: `kRemove` for a Space (section 5.3) | Through the browser's own Delete Space, so the pages are in the Archive of the Profile's main Space (the first Space that is not the one going; owner decision 2026-12-06). *(Extended 2026-12-12 for a Delete Space made by the person on this computer: with pins in it they may choose to move its tabs and folders to another Space of the Profile instead; a Space removed by sync always archives.)* |
| Split views | Each page is a separate pin; the layout is not carried | A pin that is in a split here is not moved by sync (`phone_sync_apply.cc:436-440`). |
| Today tabs | Section 4.5 | New work. |

Order inside a plan is already right: parents first, removals after the moves out of them, orders last (`apply.h:79`).

### 4.3 Joined Mac to Hub

**P** Nothing new in kind: the collector reads the linked Profiles (one new argument limits it to them), `PlanPublish` turns the difference from the record into commands, the replica seals and sends them. A removed pin, folder or Space becomes `node.trash`, never `node.purge` (`publisher.h:6-8`).

**P** The replica's push guard changes from "one Favorite create" to a general rule, checked when a command is queued and again before it is sent: only `node.create`, `node.move`, `node.setMeta`, `node.setContent` and `node.trash`; never `node.purge` or a `collection.*` op; never the Trash of a Profile; every node under a linked Profile. An outbox left by an earlier QA build stays refused, as now.

### 4.4 Echo and who made a change

- **Echo.** **F** The record is the echo filter. After apply, the browser's own form of what it took is read in the same UI task and kept (`phone_sync.cc:723-732`), so the next look finds nothing to send. **P** `MacSync` does the same. A joined Mac's own commands come back in its pull and change nothing in the view, so the hash test in step 2 skips the round.
- **On the wire.** **P** Every command already carries the device (the envelope), an actor and a cause. The publisher's `user`/`import` and `browser` stay; the link merge is `sync`/`mac-link`; one cause per send, so one send's commands group together.
- **In the browser.** **P** `ApplyToBrowser` runs inside a scoped marker, `ScopedChangeOrigin(ActorType::kSync, "hub")` (a new small header using the actor types of `native/core/command/command.h:23`). Feedback sounds, the "window follows its page" rule and Archive records can read it, and the command layer's executor has its hook when it exists. It is not what stops echo; a missed marker cannot cause a loop.

### 4.5 Today tabs

**F** No desktop publishes Today tabs today and no phone reads them (finding 7). The protocol has the place (`today:<space>` holds `tab` nodes, `SPEC.md:160-166`) and one sentence that limits what sync may do with it: "per-device tab instances (closing a tab on one device never closes it on another)" (`SPEC.md:26-27`).

**P** Each Mac publishes its own open Today tabs and shows the other Mac's as rows it can open:

- A Mac's Today tab is a `tab` node under `today:<space>` whose id starts with that Mac's device id (`mt_<first 8 of the device id>_<uuid>`). A Mac creates, changes and trashes only nodes with its own prefix. No wire change; a note in SPEC and one reducer vector record the convention.
- The other Mac shows them in the same Space's Today, after its own tabs, as a group "On Mac mini" of unloaded rows. Pressing one opens the page here as this Mac's own tab. A row whose address is already open here is hidden.
- Closing, archiving and auto-archive stay per Mac. A row goes when its Mac closes the tab, and this Mac stops showing a row it has had for longer than its own auto-archive time.
- Only http and https pages of linked Profiles, at most 200 per Profile, sent through the same gate as everything else. Private windows are never read (finding 6).

Why not one shared list: a tab closed on one Mac would have to close on the other (against the SPEC sentence, and auto-archive on an idle Mac would close a tab in use on the other), or come back within seconds because the other Mac still has it. Per-Mac rows have neither problem.

**U** Arc itself does not sync Today tabs between Macs (from memory, not checked against the Arc research ledger, which is not distributed).

## 5. Conflict and identity rules

### 5.1 Identity

- **F** Profile: its id. **P** Linked by id only; a name never links anything.
- **F** Space, folder, pin: `<profile id>_<own id>`, or the id another device gave it, kept in `ids.json`. A node the Hub Mac made arrives as `<profile>_<raw>` and the joined Mac uses that same raw id (`phone_sync_collect.h:103`), so it publishes it back under the same Hub id.
- **F** An id the Hub purged is never reused; the node gets a new id (`ReissuePurged`, `phone_sync_collect.h:185-196`). **P** `MacSync` runs the same step.

### 5.2 Edits on two Macs

**F** The rules are the ones the Hub Mac and a phone follow, group by group (place, name, address and title, snooze): unchanged here and changed on the Hub, take the Hub's; changed on both, mine stands and is sent (`apply.h:6-15`). **P** With two Macs both send, the Hub orders the two commands, the later one in the Hub's order wins (`SPEC.md:181-183`), and the other Mac then sees "the Hub differs and I have not changed it since" and takes it. No clock decides.

| Case | Result |
| --- | --- |
| Both rename the same pin | The rename the Hub ordered later is on both. |
| One renames, the other snoozes | Both are kept (`publisher.h:143-146`). |
| One moves a pin, the other deletes it | The pin stays where it was moved; the Hub gets it back (`apply.h:10-13`). |
| One edits a pin's address, the other deletes it | The pin is deleted on both. |
| One deletes a folder, the other adds a pin to it while offline | The folder and the pin stay on both: the pin was never sent, and a folder is removed only with everything in it (`apply.cc:473`). This is why a joined Mac does not queue while the Hub is off. |
| The same, and the one that added the pin was first | The same: the one that deleted the folder sends the removal of what it had in it, each on its own, and keeps the folder, which comes back with what it never had there (`publisher.cc`, `PlanPublish`). A Space or a Profile that is deleted takes everything in it. |
| Both reorder a list | The order the Hub ordered later. |
| Both rename the same Profile (2026-12-07, section 17) | Each Mac's own rename stands and is sent; the rename the Hub got last is then on the Hub and both Macs. |

### 5.3 Deleting a Space, and a Profile

**P** A Space in the Hub's Trash is removed on a Mac under the rules a folder follows: not if this Mac moved or changed it since, not if it holds something this Mac has and the Hub was never told of, not if it is the Profile's last Space. Otherwise the browser's own Delete Space runs, so the pages are in the Archive of the Profile's main Space (the first Space in registry order that is not the one going, whichever Space a window shows; any window of the Profile that can use the Archive does it, and with none the Space is kept, never removed with its pages dropped). This is one option on `PlanApply`, turned on for both Macs.

Without it, Delete Space on either Mac is undone by the other within seconds (finding 8). Phones do not delete Spaces (owner decision, Delete Space is desktop-only), so the rule changes nothing for a phone's ordinary use.

**P** A Profile is never deleted by sync:

- The Hub Mac deletes a Profile: the joined Mac unlinks its copy, gives it a new id, keeps everything in it and shows "Work was deleted on your Hub. It stays on this Mac and no longer syncs."
- A joined Mac deletes a linked Profile: only this Mac's copy goes. The record forgets the Profile without sending a Trash (`ReleaseProfile`, section 6.2), and Settings offers **Add** again. Deleting a Profile everywhere, and purging it, stays with the Hub Mac (`publisher.h:186-258`).

### 5.4 Offline, replays, cursors

- **Hub off.** **P** The joined Mac keeps working. Nothing is queued (section 4.1, step 3). When the Hub answers: pull, apply against the unchanged record, send the difference. A restart in between changes nothing, because the difference is computed from the browser's state and the record, both on disk.
- **Lost answer.** **F** The outbox resends the same bytes and the Hub answers with the same receipt (`SPEC.md:77-81, 260`).
- **Replay.** **F** A command id already made on a device is not made again (`SPEC.md:228`), and a create the Hub already has is set to the browser's state instead of being made twice (`publisher.h:61-63`).
- **Stale cursor.** **F** `HubClient::Sync` bootstraps again by itself (`hub_client.h:34-38`), which needs a Mac to be away more than 90 days (`SPEC.md:278-280`). **P** The record is independent of the cursor, so the next round is an ordinary three-way round.
- **Revoked.** **F** The replica reports `revoked` (`desktop_replica.cc:217`). **P** `MacSync` stops; nothing local is removed.
- **Clock more than 5 minutes off.** **F** The Hub refuses every signed request (`SPEC.md:354-355`). **P** Settings says so in words.

## 6. Changes in the core (`native/core/sync`)

No wire change. Every item is a pure function or an option, with the Hub as the oracle in its test.

1. **`DesktopReplica`** (`desktop_replica.{h,cc}`): links for several Profiles in place of the single binding and `appliedCursor` (state version 2; a version 1 QA binding is read as one link); `CallText(action, args)` with `status`, `tree`, `command`, `sync`; `SyncPull`; the general push guard; `HubMacRecord()` beside `HubVpnRecord()` (`541-559`); the default sync limits for a first pull; a long-poll call. `CapturePin` and `ConfirmProjection` stay for the QA switch only.
2. **`publisher.{h,cc}`**: `LinkBaseline(record, profile, snapshot, hub)`; `ReleaseProfile(record_text, profile)`; an actor override for one plan.
3. **`apply.{h,cc}`**: `ApplyOptions{spaces_follow_trash}` and `kRemove` for a Space (`apply.cc:466`); the skip reason `PROFILE_GONE`.
4. **Phase C**: `tab` nodes in `PublishNode` under `today:<space>`, owned by device prefix; `RemoteTodayTabs(tree, self)` as a read-only list.

## 7. Safety

| Topic | Rule |
| --- | --- |
| Never synced | **F** Cookies, site storage, passwords, history, downloads, extensions, window geometry, collapse state (`SPEC.md:26-27`); a user name or password in an address (`publisher.h:32`); a page that is not http or https. **P** Appearance, protections and Mac settings: the `settings` collection gets only `hub.vpn` and `hub.mac`, and the replica's guard refuses any `collection.*` op from a joined Mac. |
| Private windows | **F** Not regular Profiles, so never collected and never applied to (finding 6). **P** A smoke and a real-browser check assert it for Incognito and Guest. |
| A Profile that is not linked | **P** Not in the snapshot at all (neither listed nor covered), and apply refuses any action outside the covered Profiles (`phone_sync_collect.h:213-216`). |
| Pause, account switch | **P** The loop stops; the pairing folder, the links and the record stay (`workspace_prefs.h:31-34`). On resume the round is an ordinary three-way round. |
| The Hub is gone (account service) | **F** `ForgetAccountReplica` deletes the client folder and touches no Profile (`desktop_sync_join.h:86-90`). **P** `MacSync` stops first. Every Profile keeps what it shows. |
| Retired Hub joins another | **P** Its Profiles have their own content, so the choice in section 3.2 is shown. Its old Hub folder is left where `RetireHub` put it. |
| Revoke | **P** The Hub Mac's device list names Macs ("MacBook Pro · Mac"), kept in a small file at approval, since the platform is otherwise lost a day after pairing (`core.h:27`). Remove is today's `Revoke`. |
| Large libraries | **P** 150 actions per UI task with progress in Welcome and Settings; the hash test skips idle rounds; the state budget is the protocol's 16 MiB (`SPEC.md:201-203`). |
| Crash in the middle | **P** Order of writes: `ids.json`, then the Profiles' prefs, then the record. A crash before the record means the next round plans the same actions and finds them made (`phone_sync_apply.cc:222-224, 411-413`). A record is never written ahead of the prefs it describes. **F** Today's host writes the record right after the change with no prefs commit (`phone_sync.cc:732-741`; the only `CommitPendingWrite` near sync is the Space move's, `space_menu.cc:667`). **U** That a crash in that window makes the next send read the lost changes as deletions, and whether tab state has the same exposure. Not reproduced. |
| Mass removal | **P** A round that would remove more than 25 nodes and more than a quarter of a Profile holds the removals and asks in Settings: "Your Hub removed 212 pins since this Mac last synced." with **Remove them here** and **Keep them** (which sends them back). Everything else in the round is applied. Both Macs. |
| Undo | **P** A page removed by sync is in the Archive or Recently Closed, and bringing it back sends it back. A Space removed by sync has its pages in the main Space's Archive. A merged Profile cannot be un-merged; the export from before the link is the way back. **Stop syncing this Mac** removes nothing. |
| Encryption | **F** Unchanged: a joined Mac is an ordinary member, every command is sealed and signed, the store's secret spaces are sealed (`sync_replica_service.cc:27-30`). The record and ids files hold names and addresses in plain text, as `Crescent Sync/published.json` and Chromium's own Preferences do. |

## 8. Implementation plan

Sizes: S under half a day, M about a day, L more. New files keep clear of the files PR #260 is editing.

### Phase A: the engine, one linked Profile, both directions

| # | Commit | Files | Tests | Size |
| --- | --- | --- | --- | --- |
| A1 | Replica: links, the `HubCall` facade, pull-only sync, the general push guard | `native/core/sync/desktop_replica.{h,cc}`, `hub_client.{h,cc}` | `test/desktop_replica_test.cc`: link, unlink, restart; guard refuses purge, collection ops, a Profile's Trash, a node outside a link; a pull pushes nothing; a version 1 binding reads as a link; the old QA outbox is still refused | M |
| A2 | `LinkBaseline`, `ReleaseProfile`, actor override | `native/core/sync/publisher.{h,cc}` | `test/publisher_test.cc`: after link, apply and send the Hub holds both sides' nodes; the starter Space becomes the Hub's first; the Hub Profile's name is untouched; a release sends no Trash; a second link after a release trashes nothing | M |
| A3 | Two desktops against one Hub, random | new `native/core/sync/test/two_desktop_test.cc`, `CMakeLists.txt`, `chromium/crescent/BUILD.gn` (`sync_core_smokes`) | A `DesktopHub` with a model browser, a `DesktopReplica` with a second model browser, and a fake phone: random changes, offline spells and failed calls on each; at rest all three trees are equal; a round where one side changed sends nothing from the other. Seeds through `CRESCENT_APPLY_SEEDS` | L |
| A4 | Collector limited to given Profiles | `chromium/crescent/phone_sync_collector.{h,cc}` | `phone_sync_collect_smoke.cc`: an unlinked Profile is neither listed nor covered; a node made on the other Mac is published under the same Hub id | S |
| A5 | Replica service: `Call`, `SyncPull`, `Watch`, links; an interrupt for the long-poll | `chromium/crescent/sync_replica_service.{h,cc}`, `native/core/sync/desktop_transport.{h,cc}` | new `sync_replica_service_smoke.cc` against a loopback Hub: a publish round trip; a watch that a local change interrupts; cancel at quit | M |
| A6 | `MacSync` and its rules | new `chromium/crescent/mac_sync.{h,cc}`, `mac_sync_policy.h`, `change_origin.h`; `desktop_sync_join.{h,cc}` (start, stop, forget); `BUILD.gn` | new `mac_sync_smoke.cc` for the pure rules: when a round runs, no send without a pull, the write order, the 150-action budget, the starter-state test, the owner and pause gates | L |
| A7 | `hub.mac` written and read; automatic link of a starter Profile | `chromium/crescent/phone_sync.cc` (beside `PublishVpnRoute`), `mac_sync.cc` | `phone_sync_smoke.cc`: the record's shape; `mac_sync_smoke.cc`: no record means no link and the "update your Hub Mac" state | S |
| A8 | Welcome step 11 line and choice; Settings rows | `chromium/crescent/onboarding/welcome.{html,js}` (292-323; 1910-1930), `onboarding_ui.cc` (396-411), `settings_view.cc` (2288-2345) | `tools/chromium-standalone-onboarding-qa.mjs`: progress line, the choice shown only for a Profile with content, both answers; `tools/chromium-settings-qa.mjs`: the rows | M |
| A9 | Real-browser test on one Mac, and the write-up | new `tools/chromium-mac-sync-qa.mjs` (two instances, two user data folders, loopback, the QA switches `tools/multi-mac-hub-qa.sh` uses); `docs/qa/two-mac-hub-setup.md` section J; `docs/implementation-status.md`; `plan.json` and `plan.html` (a decision that amends DEC-SYNC-V1) | The script: a Space, folder, pin, Favorite and snooze made on each side appear on the other; quit and reopen each side; an Incognito pin on neither Hub nor other Mac | M |

### Phase B: deletions, Profiles, safety

| # | Commit | Files | Tests | Size |
| --- | --- | --- | --- | --- |
| B1 | Spaces follow the Trash, on both Macs | `native/core/sync/apply.{h,cc}`; `phone_sync_apply.cc` (through Delete Space); `phone_sync.cc`, `mac_sync.cc` (the option) | `test/apply_test.cc` and A3: a deleted Space goes on the other side and is not sent back; kept when changed, when it holds something unsent, when it is the last; `phone_sync_delete_smoke.cc`: the pages are in the Archive | M |
| B2 | Profiles: unlink when the Hub's is deleted; a local delete releases; **Add** and **Add to Hub**; the other Hub Profiles at first join | `mac_sync.cc`, `mac_sync_policy.h`, `settings_view.cc`, `phone_sync.cc` (pass a Profile deletion on to `MacSync`) | `mac_sync_smoke.cc`; A3: no Profile Trash ever leaves a replica; `tools/chromium-mac-sync-qa.mjs` | L |
| B3 | Mass-removal hold | `mac_sync_policy.h`, `phone_sync_gate.h`, `phone_sync.cc`, `mac_sync.cc`, `settings_view.cc` | smokes for the threshold and both answers | M |
| B4 | Macs named in the Hub Mac's device list; the revoked state on the joined Mac | `phone_sync.cc`, `phone_sync_model.{h,cc}`, `settings_view.cc` | `phone_sync_smoke.cc`; `tools/chromium-mac-sync-qa.mjs`: remove the Mac, it stops and keeps everything | S |
| B5 | Export before the first link of a Profile with content | `mac_sync.cc`, the export writer moved out of `settings_view.cc` | `tools/chromium-mac-sync-qa.mjs`: the file exists before any change | S |
| B6 | Wake sources: long-poll, network change, wake from sleep, back-off | `mac_sync.cc` | `mac_sync_smoke.cc` for the back-off; the rest on two Macs | S |
| B7 | A Space moved to another Profile on the other Mac: removed there, made here | `native/core/sync/apply.{h,cc}`, `phone_sync_apply.cc` | `test/apply_test.cc`, A3 | M |

### Phase C: Today tabs

| # | Commit | Files | Tests | Size |
| --- | --- | --- | --- | --- |
| C1 | SPEC note, vector, core | `packages/protocol/SPEC.md`, `packages/protocol/vectors/reducer.json`, `native/core/sync/publisher.{h,cc}` | `npm run test:protocol`; `test/publisher_test.cc`: a Mac touches only its own prefix | M |
| C2 | Collector reads Today tabs of linked Profiles | `phone_sync_collector.cc`, `phone_sync_collect.{h,cc}` | `phone_sync_collect_smoke.cc`: the cap, http only, nothing from a Private window | M |
| C3 | "On Mac mini" rows in Today | the sidebar's Today list, `mac_sync.cc` | a new real-browser check: the rows, opening one, the address rule, the row going after its time | L |
| C4 | A phone is not disturbed | `native/core/sync/tools/fake_phone.cc` script; one real iPhone run | the phone's tree and screen are unchanged with 200 Mac tabs in the vault | S |

### The Hub's address changes on the home network (issue #377)

A joined Mac keeps the Hub's address from pairing (`host` and `port` in the replica's sealed relationship record, `DesktopReplica::ReplaceRoute`). A Wi-Fi to Ethernet switch, a new lease or a restarted router changes that address, and the Hub keeps
advertising `_crescent-hub._tcp` on Bonjour. So the joined Mac looks for it (`chromium/crescent/hub_rediscovery.{h,cc}`, rules in `hub_rediscovery_policy.h`): when a pull does not reach the Hub, when the network changes and when the person presses
Sync now. Only with a local network (Wi-Fi or Ethernet with a private IPv4 address, never offline or on a VPN alone); at once, then after 30 s, 2 min and every 5 min while the Hub stays silent, never closer than 5 s to the last look; it stops when a pull
reaches the Hub. A Bonjour service is a candidate only when its TXT record names this vault (`vh`) and this Hub (`h`), the way the phone's `BonjourRoutes.swift` does. Both are public, so a candidate is only an address to try.

- **Which network.** The browse is in `local.` only (no wide-area search domain), and it is **one `DNSServiceBrowse` for each eligible interface index** (`SyncBonjourBrowser`; index 0, "any", and dns_sd's special values are never browsed), so no question is sent out of a VPN, tunnel, bridge or AirDrop link. The interfaces are this Mac's own Wi-Fi and Ethernet (`EligibleInterface`: never `utun`/VPN/Tailscale, bridges, AirDrop's, whatever type the system claims). A service counts only if it was seen *and resolved* on one of them. A network change ends the look under way and every probe it started (`LookGate`), then looks again after 3 s.
- **The probe leaves by the interface that found the candidate.** The candidate carries the interface index it was resolved on (`DesktopHubRoute::interface_index`, never saved). The transport (`desktop_transport.cc`) binds the socket to it before connecting (macOS `IP_BOUND_IF`; a refusal means no connection, never a fallback to routing; other systems have no look that names an interface and do nothing), for the locate question, hello and the first signed call. With overlapping LAN and VPN ranges an `ip:port` is therefore asked where it was found, not where a VPN's route would take it. The route that is kept is the plain address: later pulls take the system's way, as a pairing code's route always did, and the pinned key still decides who answers.
- **The proof comes first and says nothing about this Mac** (SPEC 10.7, `GET /v2/locate?nonce=N`). The candidate gets one anonymous question, a fresh nonce; the Hub answers with its pinned key's signature over that nonce, the endpoints it listens on right now and its clock. `DesktopReplica::AdoptRoute` saves the address only if the signature verifies, the nonce and key are right, the time is within five minutes **and the exact `ip:port` asked is one of the signed endpoints**. A relay or another Hub that forwards to the real Hub gets a genuine answer back, but the Hub did not list the relay's address (`NOT_THIS_ADDRESS`). Only after that does the normal signed call (device id, cursor) go, and the route is saved. A Hub of this vault without the route (an older build) is not adopted by itself (`HUB_TOO_OLD`, logged, the search goes on); a typed address and Verify route still go through `ReplaceRoute`'s signed call alone. The address is not the identity (the same RFC 1918 `ip:port` can be two hosts on two networks); the signed key is, and the endpoint list only stops a relay.
- **What the Hub signs.** Not what it started with and not what a pairing code offers: `LocateHosts` (`sync_network.cc`) takes the RFC 1918 addresses of its Wi-Fi and Ethernet interfaces *at the moment of the question*, within what the listener is bound to. A tailnet's or other VPN's address, a link-local one, a bridge's or a stale startup host is never signed (`dev_hub` does the same for its test Hub). The anonymous route has a request budget (`locate_budget.h`: per source address and for the whole Hub, `429 RATE_LIMITED` over it), so a flood of questions cannot starve ordinary sync.
- **Withdrawing is atomic with saving.** The worker's last step runs *inside* the gate's lock (`LookGate::Guard(look)(commit)`), the same lock a network change or a successful pull takes to cancel: a withdrawal either comes first (nothing is saved) or after the save finished (the route was good when it was saved), never between the check and the write. The UI thread waits for that one small write.
- **Sync now keeps its reason.** Pressed within 5 s of the last look, it waits out the gap and then still counts as the person's request, so Local Network being denied (which stops only automatic retries) does not swallow it.
- **Who uses it.** Desktop joined Macs. Crescent Mobile for iOS keeps its own Bonjour `reach` pass and is unchanged.
- **Refusals that are no answer.** A failed read of this Mac's interfaces is not "no private address": nothing is remembered, and the next failed pull, timer or Sync now reads again. The system refusing the browse (Local Network denied: `kDNSServiceErr_NoAuth`, `PolicyDenied`, `NotPermitted`) is a state of its own: no search repeats by itself, Settings says once to allow Local Network for Crescent in System Settings › Privacy & Security › Local Network, and only Sync now tries again.
- **After an adoption** the Hub counts as answering (no extra look 5 s later while the pull runs; a failing pull plans one), and the adopted LAN route goes ahead of a VPN route that had been preferred.

Another person's Hub, another account's, a service that copies the TXT record and the public key, and a relay in front of the real Hub are all refused. The account service is not involved: it sees private addresses only inside the short-lived enrollment invitation, and nothing republishes them. A typed address (Settings > Account > Hub address) goes through the same save (`VerifyRoute`), and waits
for the action under way instead of being dropped; Settings keeps the discovery line and Verify route on screen while the join is busy. Run `tools/chromium-hub-rediscovery-qa.mjs` for the whole story against test Hubs (a foreign Hub, a liar and a relay included).

### What only two real Macs can prove

- Reaching the Hub over a real LAN and a tailnet, with macOS Local Network permission, and a route change in the middle of a session.
- The long-poll across sleep, wake and a Wi-Fi change.
- The sealed store with the real Keychain across restarts on the signed build.
- How long a real first pull and first apply of a large library take, and whether the window stays responsive.
- The Hub Mac quit for hours while the joined Mac is edited, then both merged.
- Three devices at once, with a real iPhone.

### New cases for `docs/qa/two-mac-hub-setup.md` (section J)

| Id | Do | Expect |
| --- | --- | --- |
| J1 | Fresh MBP joins the mini's Hub in Welcome | The mini's Spaces, folders, pins and Favorites are in the MBP's sidebar within 30 s of "Your Hub is here." (the case that failed on 2026-12-05) |
| J2, J3 | Pin a page on the mini; pin one on the MBP | Each is on the other Mac within 30 s, once, in the same Space |
| J4 | Make, nest, rename and reorder folders on each Mac | The same tree on both |
| J5 | Add and reorder Favorites on each | The same row on both |
| J6 | Snooze on the mini; wake on the MBP | Asleep on the MBP; awake on the mini |
| J7 | Delete a pin on the MBP | Gone on the mini; listed where a deleted pin goes there |
| J8 | Delete Space on the mini | Gone on the MBP, its pages in the Archive of the MBP's main Space (the Profile's first Space), a notice in Settings that names it; it does not come back |
| J9 | Rename the same pin on both within 5 s | One name on both within a minute |
| J10 | Quit the mini; on the MBP add a Space and 3 pins and delete a pin; restart the MBP; open the mini | Both agree, nothing doubled |
| J11 | MBP's Wi-Fi off: add a pin to folder F. Mini: delete F. Wi-Fi on | F and the pin are on both |
| J12 | MBP has its own Spaces, then connects | The choice is shown; **Add** leaves every Space of both Macs on both, and on the phone |
| J13 | The same, **Keep this Profile on this Mac only** | A new Profile holds the Hub's library; the old Profile is unchanged and absent from the mini and the phone |
| J14 | Private window on the MBP: open and pin pages | Nothing of it on the mini. A site signed in on the mini is signed out on the MBP |
| J15 | Kill the MBP during the first apply of about 500 pins; reopen | It finishes; the counts match; nothing doubled |
| J16 | Remove the MBP in the mini's Settings | The MBP says the Hub removed it, keeps everything, sends nothing more |
| J17 | Sign in as another account on the MBP, then back | Sync rests, then resumes; edits made meanwhile merge |
| J18 | **Stop syncing this Mac**, edit both, connect again | Both agree |
| J19 | Delete the Profile "Work" on the mini | The MBP keeps its Work with the notice; it no longer syncs |
| J20 | Sleep the MBP ten minutes, change the mini, wake | The MBP catches up within 15 s |
| J21 | LAN to tailnet and back while editing | No change lost, no second pairing |
| J22 | iPhone, mini and MBP: one pin made on each | Three pins on all three, once each |
| J23 | (Phase C) Open three pages on the mini | "On Mac mini" in the MBP's Today, three rows; opening one makes it the MBP's; closing it on the mini removes the row |

## 9. Risks

1. **The planners were proven with one browser and phones.** Two full desktops send op mixes a phone never does. A3 comes before any UI, and no real-browser work starts until its seeds pass.
2. **The Hub Mac must run the same build** for Space deletions and `hub.mac`. The joined Mac refuses to link without the record.
3. **A record ahead of the browser's prefs** would turn a crash into deletions on every device. The write order and the mass-removal hold both guard it.
4. **First apply on the UI thread.** Batches of 150; measured on a real library in J15.
5. **A Profile with no window gets nothing** until a window opens (finding 6). A Profile made by **Add** says "Opens with your Hub's library" until then.
6. **PR #260 edits the same Settings, Welcome and account files.** The engine is in new files; A8 is the only commit that must be rebased over it.
7. **Not everything agrees after A and B**: a Space's colour, a Profile's emoji and colour, and split layouts stay per Mac. (A Profile's name did too until 2026-12-07; it is synced both ways now, section 17.)
8. **The date.** The release target has passed; A is about a week of work for one agent and B about another, before two-Mac testing.

## 10. Open questions for the owner

| # | Question | Recommendation |
| --- | --- | --- |
| 1 | A joining Mac that already has Spaces and pins: merge them into the Hub, or keep them apart? | Offer both in step 11, with **Add this Mac's Spaces to my Hub** selected. Never decide silently. |
| 2 | May Delete Space on one Mac remove the Space on the other? Today a Space another device deletes is kept. | Yes, with the pages in the Archive and the mass-removal hold. Without it Delete Space does not work on two Macs. **Owner, 2026-12-06:** yes, and keep the hold for a Space someone deletes on purpose when it holds more than 25 items; the pages of a deleted Space are always moved to the Archive of the Profile's main Space (the first Space in registry order that is not the one deleted), so nothing is left with all its pages gone. This is the same for a local Delete Space, a Space removed by sync, and after the held mass removal is answered. |
| 3 | Today tabs: each Mac's tabs shown on the other as rows, one shared list, or later? | Rows per Mac. Ship phases A and B first and C straight after; a shared list contradicts SPEC and makes auto-archive close tabs in use. |
| 4 | Deleting a Profile on a joined Mac: this Mac only, or everywhere? | This Mac only. Deleting everywhere stays on the Hub Mac, which owns the purge. |
| 5 | A Profile made on one Mac after joining: appear on the other by itself? | No. A row with **Add** in Settings; automatic only at the first join. **Owner, 2026-12-19:** yes, on every joined Mac, and on Crescent Cloud every Profile of the Mac that made the library goes into it by itself (section 19). |
| 6 | A Space's colour and a Profile's name and emoji do not sync in this release. Acceptable? | Yes for now; both are small follow-ups once A and B are stable. **Owner, 2026-12-07:** a Profile's NAME must be eventually consistent between the Hub Mac and a joined Mac, a rename on either reaching the other, under the rule of answer 8 (section 17). Its emoji and colour still stay per Mac. |
| 7 | A split view arrives on the other Mac as separate pins. Acceptable? | Yes for the first release. |
| 8 | A Mac that was offline wins over a newer edit on the other Mac when both changed the same thing, because the Hub's order decides and no clock does. Acceptable? | Yes; it is the protocol's rule for phones already. |
| 9 | The mass-removal hold at more than 25 nodes and a quarter of a Profile. | Start there and adjust after the two-Mac run. |
| 10 | Should a Mac's open tabs be shared with the person's other Macs by default (Phase C)? | On by default with one switch per Mac in Settings › Account. |
| 11 | If the Hub Mac is lost for good, may a joined Mac become the Hub? | Not in this release. The joined Mac keeps its whole sidebar, and the Recovery Kit path is unchanged. |
| 12 | DEC-SYNC-V1 says one desktop plus phones. | Record a new decision that amends it when A9 lands, in `plan.json` and `plan.html` together. |

## 11. Phase A as built (2026-12-06)

Everything below is in `desktop/release-pending-hub`. Evidence is one-computer only: the core's own tests, the Chromium smokes, the standalone onboarding page and, where it could run, the real browser against a headless Hub. **No real two-Mac run has been made** (`docs/qa/two-mac-hub-setup.md`, section J).

### 11.1 What syncs, and how

| What | Hub to joined Mac | Joined Mac to Hub |
| --- | --- | --- |
| Spaces: made, renamed, icon, order | yes (`ApplyToBrowser`, the Hub Mac's own executor) | yes (`PlanPublish`, the Hub Mac's own publisher) |
| Folders: made, nested, renamed, moved within a Space, order | yes | yes |
| Pins: made, moved, address, name, order | yes | yes |
| Favorites | yes | yes |
| Snooze and wake | yes | yes |
| A pin or folder removed | yes (the page goes where a local delete puts it) | yes (`node.trash`, never `node.purge`) |
| Space deletion | **no** (a Space the Hub's Trash holds is kept and sent back, as before: Phase B1) | no |
| A Profile's name (2026-12-07, section 17) | yes | yes |
| Today tabs, Archive, splits, a Space's colour, a Profile's emoji and colour | no | no |
| Theme files (`colors.toml`, `crescent.toml`, `light.mode`), only where **Sync my themes** is on (#281, SPEC 6.11) | yes | yes (`collection.put` and `collection.delete` of theme keys only) |
| Cookies, site storage, passwords, history, downloads, extensions, appearance choices, Mac settings | never | never |

Both directions run the same planners as the Hub Mac and a phone do. A round on the joined Mac is: **pull** the Hub's journal (`DesktopReplica::SyncPull`, nothing is pushed); **apply** what the Hub has into the linked Profiles (at most 150 actions; `ids.json`, then the Profiles' prefs, then the record are written, in that order); **send** what is the browser's, only right after a pull that reached the Hub in that round (`PublishNow` through `DesktopReplica::CallText`, the facade the Hub Mac's publisher already uses), and only when the browser's state has held still for two looks (`PublishGate`) or the record says something is owed. Nothing is queued while the Hub is off. A round starts every 10 s (Hub to Mac), when the browser has changed (every 5 s look), when a Profile became readable, on **Sync now**, and after a failure with a back-off of 10 s doubling to 5 minutes. (The long poll, network-change and wake-from-sleep wake sources are B6.)

### 11.2 Linking

A joined Mac's Profile is linked to a Hub Profile by taking that Profile's id as its `crescent.profile_id`; a name never links anything. The link is a row in the replica's sealed store (`{local folder, Hub Profile id}`, `DesktopReplica::LinkProfile`) and is written after the Profile's own id, ids and record, in that order, so a crash repeats the link and never half-makes it.

- The Hub Mac writes the `settings` record `hub.mac` = `{v:1, profile:<id of the Profile signed in to the account>, name:<computer name>}` (`PhoneSync::PublishHubMac`, about once a minute and whenever it differs). A joined Mac whose first pull is complete and that finds no such record does not link and says "Update Crescent Browser on your Hub Mac to sync this Mac."
- **Starter Profile** (`IsStarterProfile`: at most one Space, no folders but Welcome's own, no pins, no Favorites, no import library, readable): linked at once with no question. Its starter Space is bound (`NodeIds::Keep`) to the Hub Profile's first Space, so it has that Space's id, the Hub's name and icon, and the Hub gets no extra Space.
- **A Profile with its own library**: one choice in Welcome step 11 (and Settings > Account), **Add this Mac's Spaces to my Hub** (selected; a union) or **Keep them on this Mac only**. Nothing is linked until it is made; **Continue** sends the selected answer. *Merge* seeds the record with `LinkBaseline`: what only this Mac has is created on the Hub, what only the Hub has is made here, what both have under one id takes the Hub's version, a Hub node in the Trash is not seeded (so linking restores it) and the Hub Profile's name is never written. The first send after a merge carries the actor `sync` / `mac-link`. *Keep* makes a new Profile named after the Hub's Profile, opens it in the window, and links it once it can be read; the Profile that was here is listed in `kept-apart.json` and never read, sent or changed. (*Keep* is written but has not been run in a real browser.)
- Other Hub Profiles are **not** brought in yet (B2). A Profile with no window waits ("Opens with your Hub's library") until a window of it opens.
- The Hub's name for a linked Profile stood on the joined Mac in Phase A: `MatchProfileText` gave the planners the Hub's name, emoji and theme, so a rename on this Mac sent nothing (decision 6) and the guard would refuse it anyway. **Since 2026-12-07 the name is the one thing that changed (section 17):** a link still seeds the Profile with the Hub's text and sends nothing of this Mac's; the first apply round that can read the Profile makes the Hub's name this Mac's, and only a later rename is sent. The emoji and theme are still the Hub's.

### 11.3 Safety and how each rule is tested

| Rule | Where | Test |
| --- | --- | --- |
| Only linked Profiles are read, listed or given an id | `CollectPublishSnapshot(..., only_folders)`, `FolderMayBeRead` | `mac_sync_smoke` (the filter); the real-browser run |
| A command is queued only if every op is a create, move, setMeta, setContent or trash inside a linked Profile; never `node.purge`, a collection op or a Profile; the same rule again before it is sent; commands queued before the first link stay under the old QA rule | `DesktopReplica::GeneralRefusal`, `PushRefusal` | `desktop_replica_test` (17 refusals, the send-time check, the old QA outbox, a legacy binding as one link, unlink with unsent commands); mutation-checked |
| A pull never pushes | `HubClient::Sync(push=false)` | `desktop_replica_test`; mutation-checked |
| Nothing is sent after a pull that did not reach the Hub; nothing against a record or ids that cannot be read; not while Hub actions are still to be made | `MaySend`, `ReadTask`, `OnRead` | `mac_sync_smoke`; the oracle's offline spells |
| Writes go ids, prefs, record | `WriteOrderOk`, `ApplyStep` | `mac_sync_smoke` |
| 150 actions at a time; the rest is planned again | `RunApplyActions(limit)` | `mac_sync_smoke` |
| The joining Mac's pre-join data is not removed; the Hub's version wins for what both have; the Hub Profile's name is untouched | `LinkBaseline` | `link_test`, the oracle's "own library" runs |
| A release sends no Trash | `ReleaseProfile` | `link_test` |
| What sync makes in the browser is tagged `sync` (`hub`, or `mac-link` for the first merge) | `ScopedChangeOrigin` | `mac_sync_smoke` (it nests and restores); nothing reads it yet |
| Private (Incognito, Guest) windows are never read or written | `ProfileMayBePublished`, `Places()` (unchanged) | the existing `phone_sync_collect_smoke`; not re-run in a real browser |

### 11.4 Tests of Phase A

- `native/core/sync/test/two_desktop_test.cc` (`npm run test:sync`, `sync_two_desktop_smoke`): the oracle of section 8, A3. A Hub Mac and a joined Mac, each with a model browser, and a phone, in three starting states (starter Profile, own library with shared ids, the same library on both); random edits on all three, failed calls, offline spells, apply actions that fail, restarts of the replica and record round trips; then settling and: the Hub's live tree equals both browsers (every node, parent, text, order of every list), the joined Mac's guard refused nothing, the Hub Mac's other Profile never reached the joined Mac, and a Mac that only applied sends nothing back. 100 seeds × 3 starting states pass (159,177 checks) in a release build; the default run in `npm run test:sync` is 3 seeds × 3 starts plus 2 with snoozes. It found two guard faults before any UI existed (a queued place under a node another device had trashed; a text write to a node already in the Trash), both fixed.
- `native/core/sync/test/link_test.cc`: `LinkBaseline`, `ReleaseProfile`, `MatchProfileText` and the actor override against one browser and a real Hub (112 checks).
- `native/core/sync/test/desktop_replica_test.cc`: links, the guard, `hub.mac`, the pull (402 checks).
- `chromium/crescent/mac_sync_smoke.cc`: the pure rules (80 checks). Run in Chromium's build with the other sync smokes by `tools/chromium-sync-core-smoke.py` (28 suites, 1,067,296 checks, the oracle 5,594 of them).
- `tools/chromium-standalone-onboarding-qa.mjs`: Welcome step 11 (progress line, the choice, both answers, nothing shown to a Mac with nothing to ask).
- `tools/chromium-mac-sync-qa.mjs`: the real browser as a joined Mac against `crescent_dev_hub` on this computer's private address, in three starts (starter Profile with one Space, with none, and a Profile with its own library answered *merge* through Welcome's message). Each: pairs, links, brings the library in with the Hub's ids, sends the browser's own pin, folder and rename, takes the Hub's pin, rename and deletion, and reopens with nothing doubled or sent again. Passes on the signed dev build; pictures of the sidebar in `/tmp/crescent-shots/mac-sync-a/` (not in the repository).
- Mutation checks: each new group was broken on purpose and seen to fail, then restored. Core 15 of 15 (replica guard, link, oracle), Chromium rules 15 of 15, real-browser loop 3 of 4; the survivor (the record not updated after an apply) is covered by the oracle only.

### 11.5 Left out of Phase A, and deviations from the design

- **Phase B and C** (Space deletion both ways, Profile unlink / release and the **Add** rows, other Hub Profiles at first join, the mass-removal hold, Macs named in the Hub Mac's device list with their platform, the export before the first merge, long poll and wake sources, a Space moved to another Profile, Today tabs) are not built. The seams are in: `ReleaseProfile`, `UnlinkProfile` and the pending-links file exist and are tested but nothing calls them.
- **The export before a merge (B5) is not made.** A merge changes the names and addresses of nodes both Macs have under one id to the Hub's. Nothing else of this Mac's is removed. Until B5 the person has no file to go back to.
- The Mac's own name is sent as the device name at pairing (`ComputerName()`); the Hub Mac's device list shows it as it shows any name. Its platform is not kept (B4).
- **Stop syncing this Mac** is not in Settings (the Welcome page's "Just this Mac", called "Use without multi-device sync" before 2026-12-18, is the only pause, and it is offered to a Mac that has not joined).
- The tests for the link are `link_test.cc`, not `publisher_test.cc` (that file takes two minutes already).
- A command the guard refuses is refused whole (a Profile's rename would stop the later commands of one send); the planners are given the Hub's Profile text so that it never happens, and the oracle asserts it does not. (Since 2026-12-07 the guard allows `node.setMeta` of a Profile this Mac has linked, and nothing else of a Profile; section 17.)
- The guard lets a text write reach a node that is already in the Trash (nothing shows; the publisher writes only nodes of its own record).
- Real-browser coverage: one browser as the joined Mac against a headless Hub, not two browsers. The Hub Mac's side in a real browser is the existing code and was not changed in its planning; its new part (`hub.mac`) is checked only by `mac_sync_smoke` (the record's shape) and the core (how it is read).

## 12. Phase B as built (2026-12-06)

Everything below is in `desktop/release-pending-hub`, on top of Phase A. Evidence is **one computer only** (the core's tests, the Chromium smokes, the real browser as a joined Mac against a headless Hub on the Mac mini); no real two-Mac run has been made of Phase B, and the cases are in section J of `docs/qa/two-mac-hub-setup.md`.

### 12.1 What each rule does

| Rule | What it does | Where |
| --- | --- | --- |
| **Spaces follow the Trash** (B1) | A Space the Hub has in the Trash goes from a Mac too, through the browser's own Delete Space, so the pages it held are in the Archive of the Profile's main Space and nothing is purged. It is kept (and the Hub gets it back, as a Space a phone deleted always was) when this Mac renamed or moved it since it was last told, when it holds anything the Hub was never told of, when it is the Profile's last Space, or when its Profile is in the Trash. Both desktops turn it on (`ApplyOptions::spaces_follow_trash`); a Mac that deletes a Space sends `node.trash` for it, which the guard already allowed. A notice in Settings says which Spaces went and whose Archive holds their pages; the held mass-removal question says the same. | `apply.{h,cc}`, `phone_sync_apply.cc` (`RemoveSpace` → `RemoveSpaceNow`), `phone_sync.cc`, `mac_sync.cc` |
| **A Profile deleted on a joined Mac affects this Mac only** (B2) | The record forgets the Profile and its link goes, in that order (`ReleaseTask`: what waits in the outbox is sent first, then `ReleaseProfile`, then `UnlinkProfile`); nothing is trashed on the Hub, the Hub Mac and phones are unchanged, and **Add** offers it again. | `mac_sync.cc` (`ReleaseGone`), `publisher.cc` (`ReleaseProfile`, Phase A) |
| **A Profile the Hub deleted** (B2) | A linked Hub Profile that is in the Trash or purged (`ProfilesGoneFromHub`) is let go of before any plan is made against it: the Mac keeps its copy with everything in it, gives it an id of its own (so it can never be taken for the Hub's again), stops syncing it and says so in a notice that stays until dismissed. | `mac_sync.cc`, `publisher.cc` (`ProfilesGoneFromHub`) |
| **Add rows, and the Hub's other Profiles at the first join** (B2) | Every live Hub Profile with no Profile linked here, and none being made for it, is a row in Settings > Account (**Add**). **Add** makes a new local Profile of that name (the window takes it, as **Keep** does), linked once a window of it can be read. At the first link, each other Hub Profile (at most 8) is made once the same way without a window ("Opens with your Hub's library"). A Profile waiting for a window never holds back what is already linked. | `mac_sync.cc` (`AddHubProfile`, `MakeProfileFor`, the pending list), `publisher.cc` (`LiveHubProfiles`), `settings_view.cc` |
| **Mass-removal hold** (B3) | More than 25 nodes **and** more than a quarter of a Profile (`IsMassRemoval`) is held, on both Macs and in both directions: **what the Hub brings in** (the browser keeps the pages; the Profile is left alone) and **what this Mac would send** (the Profile is left out of the send, which is what a browser that lost its pages looks like). Everything else in the round goes on. Settings shows the question with two answers: *Remove them here / Keep them* (they stay and go back to the Hub) for what came in, and *Remove them everywhere / Bring them back here* (the record lets go of what the browser lost, so nothing is trashed, and the next apply round brings the pages back from the Hub) for what would go out. "Remove" agrees to the pages the question counted, by their ids: a mass removal that has grown since is held and asked about again. The answer is used by the next round and forgotten; an unanswered question is asked again after a restart. | `apply.{h,cc}` (`hold_mass_removals`), `publisher.{h,cc}` (`CountDropped`, `ForgetDropped`), `mass_removal_policy.h`, `mac_sync.cc`, `phone_sync.cc`, `settings_view.cc` |
| **Export before a merge** (B5) | A Profile with a library of its own is saved to `Crescent Data before joining your Hub <date time>.json` in its own folder (the same text **Export Crescent Data** writes, built with no dialog) before anything is linked. Nothing is linked until the file is on disk; if it cannot be written, Settings says so and the Profile stays unlinked. A notice says where the file is and how to bring it back (Import from Browser, source Crescent). | `settings_view.cc` (`BuildExportData`, `BuildCrescentExportText`), `crescent_export_writer.h`, `mac_sync.cc` |
| **Stop syncing this Mac** | A row in Settings > Account for a joined Mac: the pause "Use without multi-device sync" makes (`CloudAccount::StopSyncingThisMac`). Nothing is removed from this Mac or the Hub; the pairing and the Profile links stay; **Connect to your Hub** starts it again. | `cloud_account.{h,cc}`, `settings_view.cc` |
| **Devices named with their platform** (B4) | The Hub Mac keeps what each approved device called itself in `devices.json` (the Hub's own member list holds no names) and its list says "MacBook Pro · Mac" or "iPhone 15 · iPhone or iPad". A device approved before this build stays "Phone 3fa9c1…". The joined Mac says in words that the Hub Mac removed it (`DEVICE_REVOKED`), and that nothing on this Mac was removed. | `phone_sync.cc`, `phone_sync_model.{h,cc}`, `settings_view.cc` |
| **Wake sources** (B6) | A long poll (`HubClient::Watch`, at most 3 s per request, held on the replica's sequence so a send waits at most that long behind it) replaces waiting out the 10 s interval: it ends the moment the Hub's journal has something and starts again at once. A network change and the Mac waking from sleep forget the back-off and ask for a pull. A Hub that answers a poll in no time is not asked again for 2 s, so this cannot spin. | `hub_client.{h,cc}`, `desktop_replica.{h,cc}`, `sync_replica_service.{h,cc}`, `mac_sync.cc`, `mac_sync_policy.h` |

### 12.2 Reviewer notes from Phase A

- **(a) the id before the link.** `DoLinkStep` still gives the Profile the Hub Profile's id before the link is committed, but the Profile's own id is kept (`Round::link_old_id`) and goes back if the commit fails (`RollBackLinkId`, also when the ids file cannot be written), and a Profile that is kept apart is given an id of its own if it holds the Hub's. Two local Profiles can no longer share a Hub Profile id.
- **(b) the 5 s look on the UI thread.** The look is measured (`lookMicros` in the QA trace) and the next one is held back by 100 times its cost (`LookGapMs`), so it never takes more than 1% of the thread; a cheap look adds nothing to the 5 s timer (a gap of exactly 5 s skipped every other tick; found by the real-browser test). Measured on the Mac mini, headed, with a Profile of 458 nodes: a look took at most 11.7 ms (about 25 microseconds a node, so about 100 ms at 4,000 nodes, which the rule then spaces 10 s apart), and the next look was held to 5 s as the rule says.
- **(c) `OnSent` cleared `send_owed_` after a failed send.** It did, and an apply round's "put it back in the Hub's Trash" then waited for the person's next change. `send_owed_` now survives a failed send and is cleared only by one that went through.
- **A bug the real-browser test found in Phase A's gate (both Macs).** `PublishGate` took "the snapshot that was sent" to be what the Hub holds. A Space made on another device, applied here, and then deleted here before anything was sent put the browser back to exactly the snapshot that was sent, so the deletion was never sent. An apply round that changes the browser now invalidates it (`PublishGate::Invalidate`), on the Hub Mac and the joined Mac.

### 12.3 The crash window in `phone_sync.cc` (`OnApplyRead`)

Confirmed by reading the code: the record was written right after `ApplyToBrowser`, while Chromium writes preferences every ten seconds or so, so a crash in between left a record naming pages the Profile's files lack, which the next send reads as the person deleting them. The order is now ids, the Profiles' preferences (`CommitPendingWrite` of every loaded Profile), then the record, and nothing else touches the record or starts another apply round until it is written (`record_commit_pending_`). **Not reproduced with a real crash**, and the pins' own tab state (the session service's) has the same exposure if it is not in the Profile's preferences; that was not checked.

### 12.4 Tests of Phase B

The numbers are in `docs/implementation-status.md` (the Phase B entry). In short: the oracle (`two_desktop_test.cc`, Delete Space on both Macs in the random runs, a Profile deleted on each side, a mass removal on each side answered both ways), `apply_test.cc` (Space deletion, the last Space, mass removal), the replica test (`Watch` against a real listener), `mac_sync_smoke` and `phone_sync_smoke` (the pure rules, the words, the labels), `tools/chromium-mac-sync-qa.mjs` (the real browser), and the mutation checks.

### 12.5 Left out of Phase B

- **Add to Hub** for a Profile made on this Mac, and a Profile made on a joined Mac appearing on the Hub by itself (design 3.2, third row): not built. Only Hub Profiles are offered here.
- **B7**, a Space moved to another Profile on the other Mac, and **Phase C** (Today tabs): not built.
- **Stop syncing this Mac**, the network-change and wake-from-sleep wake sources, and the Hub Mac's device names with a real paired Mac are written and compiled but cannot be exercised on one computer (the QA enrollment has no account, and nothing here pairs a second Mac or sleeps): they are cases J16, J18, J20, J21 for two real Macs.
- A held question is not remembered across a restart (it is asked again) and the answers are not either.
- The long poll is a slice of at most 3 s on the replica's sequence, not an interruptible 30 s poll with its own connection: a send queued behind it waits up to 3 s. Measured: a change on the Hub reached the browser in about 250 ms.
- A Profile the Hub deleted is also written to `kept-apart.json` (found by looking at Settings after the Hub deleted the linked Profile: it was offered the merge choice against the Hub Profile that was gone), so it is never asked again; a Hub Profile that is not on the Hub is never offered as a merge target (`PROFILE_MISSING`, said in words).
- The Hub Mac's own loop (`phone_sync.cc`) was changed the same way (options, the hold, the commit order, device names) and compiles and passes the smokes, but was not driven by a phone or a second Mac in a real browser in this pass.

## 13. What the first real two-Mac run of Phase B found, and what was changed (2026-12-06)

A MacBook Pro (the Hub Mac) and a Mac mini (a joined Mac) ran the same signed build of `265976bf`. **What passed on the two real Macs:** a Space deleted on either Mac goes from the other in 7 to 14 s, its pages land in the Archive and both notices appear (J8, both ways); the mass-removal question appeared in all three places (the Hub Mac's send, the joined Mac's send, the joined Mac's apply), and these answers worked: *Remove them everywhere* (both Macs), *Keep them*, *Remove them here*, and *Bring them back here* on the joined Mac; the **Add** row appeared (J25, the row only); **Stop syncing this Mac** paused sync (nothing moved either way for 80 s). **What did not,** and the fix for each (every fix is tested on one computer, none has been seen on two real Macs yet; the cases to run again are J18, J25, J26 and J27):

| # | What happened | Cause | Fix and test |
| --- | --- | --- | --- |
| 1 | After **Stop syncing this Mac**, Settings > Account showed the Hub Mac's *Phone sync* card with "This directory belongs to a Hub client. Reopen it in client mode." The words *Syncing is stopped on this Mac* and **Connect to your Hub** never showed. | The stop sets `setup_client_ = false`, so `HasAccountReplica()` is false and `SettingsView::PhoneSyncCard` never reached `JoinHubCard`, where the stopped branch lives. (The Hub Mac's own loop was not started on that directory: `DesktopSyncJoin::BlocksHosting` refuses it, and that refusal is the text on screen.) The QA enrollment always showed `JoinHubCard`, so no test took this path. | The choice of card is a pure rule, `ShowsJoinedMacCard` (`mac_sync_policy.h`): a joining Mac, the QA enrollment, **or** a stopped Mac that has this account's pairing on disk. `mac_sync_smoke` (`RealMacRun`). |
| 2 | **Settings > General > Welcome to Crescent Browser…** on a stopped Mac restarted syncing with no Connect press, and Welcome said *Your Hub is here… Your library is on this Mac*. | `OnboardingSetup` cleared the pause for any action that was not `skipJoin` or `signOut`, and the page's own status check (`lookup`, every few seconds) is one. | A stopped Mac answers the page's checks with the state `stopped` and does nothing; only the person's own choices resume (`ActionResumesStoppedJoin`: the page's new **Connect to your Hub** button, which sends `resumeJoin`, and the choices that start, retry or undo a Hub). Welcome shows *Syncing is stopped on this Mac* with Connect and a way on, and no route or progress. `mac_sync_smoke`; `tools/chromium-standalone-onboarding-qa.mjs` (looking does not resume, the stopped step, Connect resumes). |
| 3 | On the Hub Mac, **Bring them back here** cleared the question and the Space never came back. | The answer asks for a send (`send_owed_`), which runs as `SendOp`, and `OnSendOp` did none of what `OnPublished` does with a mass removal: it never asked for the apply round that brings the pages back from the Hub (the record had let go of them), never used the answer up, never refreshed the held lines. (The joined Mac has one send path.) | One function for what a send leaves behind, `mass_removal::AfterSend`, called by both paths (`PhoneSync::NoteMassRemoval`). `mac_sync_smoke`. **The wiring itself (both paths call it) is not covered by a test that runs the Hub Mac's loop:** no harness here drives a Hub Mac in a real browser. |
| 4 | **Add** on the joined Mac made a Profile whose only Space was a local "Home", the Hub's Space never arrived, and within a minute Settings said *Sync stopped: COMMAND_REFUSED:UNSAFE_OP* for **every** Profile. | (a) `LinkBaseline` seeded a Profile's place among the Profiles with positions spread over the Profiles linked *in that call*, so a second linked Profile tied with the first; the browser lists its Profiles in its own order, so the planner moved a Profile node, which the replica's guard (rightly) refuses. (b) A refused command stopped the whole send, so one Profile's refusal stopped them all, for ever. (c) The Space that did not arrive: not reproduced on the old build; see "Add, as pressed" below. | (a) A joined Mac never writes a Profile: `PublishSnapshot::keep_profile_places` (set by the browser's send and by the oracle) makes the planner emit no op for a Profile node and keep its entry as the record has it, and `LinkBaseline` seeds a Profile at the Hub's own place. `link_test` (`ALinkedMacNeverWritesAProfile`; broken on purpose, 4 checks fail). (b) `PublishNowIsolated`: when a send is refused it is made again Profile by Profile; a refused Profile is named, rests five minutes (`kRefusedRetryMs`) and is tried again, and the others go through. I chose this over stopping everything (what happened) and over ignoring the refusal (the person would not know): the Profile is named in Settings, the rest of this Mac keeps syncing, and a Profile whose refusal is cured by a later change is tried again within five minutes, never left out for ever. `link_test` (`ARefusedProfileDoesNotStopTheOthers`). |
| 5a | The Hub Mac's notice said "deleted on another device". | The text was fixed. | The Hub answers `placedBy` (the device that last placed a node, never part of the replicated state); the Hub Mac's notice names it from `devices.json` (`WhoRemoved`). A joined Mac still says "your Hub Mac" (it has no names). `link_test` (`PlacedByNamesTheDevice`), `phone_sync_smoke`. |
| 5b | On the Hub Mac the held text said "…than it last told your Hub". | One sentence for both Macs. | The Hub Mac's says "…than your Hub has. Nothing has been changed on your Hub, so your phones and other Macs still have them." `mac_sync_smoke`. |
| 5c | The Hub Mac's notice rendered an empty label above Dismiss. | A label, then a row of buttons (`Row(card, u"")` makes an empty label). | The same single row as the joined Mac's (`Action`). Not covered by a test (a layout change; looked at only in the code). |

**Add, as pressed.** `tools/chromium-mac-sync-qa.mjs` now presses Add the way Settings does (`add-profile-window`: the window takes the new Profile, which can then be read and linked), against a Hub Profile that has a Space of the same name, a page and a rename after creation, and checks that the Hub's Space arrives with no starter Space beside it, no error appears, no send is refused, and a page made in the new Profile reaches the Hub. Before this the QA made the Profile with no window and so never linked it. See the result in `docs/implementation-status.md`.

**Not changed, and why.** The Hub Mac's new Profile showed no Space title in the sidebar, and its footer button for the Profile read "Created later — Profile". The footer button is the *Profile's* switcher (`SpaceIconButton` for a Profile: its name, " — Profile"), so, by reading the code, that label is the Profile's name and its kind, not a stale Space label (if the person saw it on a Space, it was not reproduced). A Profile with an empty Space registry has no Space title row (`SpaceTitleRow::Update` shows it only for a Space in the registry) until something gives it its first Space. Neither is the sync's doing, and neither was reproduced here (no GUI session was driven on the Hub Mac).

## 14. What the second real two-Mac run found, and what was changed (2026-12-06)

The same two Macs ran the signed build of `892afb48`. **Verified on the real Macs:** Stop syncing this Mac (the stopped words and **Connect** show), Welcome on a stopped Mac says *Syncing is stopped* and leaves it stopped, its **Connect** resumes, the Hub's **Bring them back here** returns all 32 pins within 5 s, the Hub's held wording, the one-row notice, and the mini's recovery from `UNSAFE_OP` (it said *Up to date* with no refused Profile). **Still broken: a Profile made with Add Profile on the Hub Mac and added on the mini never synced, in either direction, and Settings said "Up to date".** The same happened to "Created later" on the older build. Two smaller things: a first press of **Stop syncing this Mac** that did not stick, and the Settings of an added Profile.

### 14.1 What was found by reading the real Macs' files (read only)

- **The Hub Mac's Profile had no Space.** `Crescent Sync/published.json` on the Hub Mac holds, for "Added Fresh", the Profile node, **`home-<profile id>`** (a Space named Home, which the collector *makes up* for a Profile whose registry has no Space: `phone_sync_collect.cc`, `MadeUpHomeId`) and the pin under it. A Profile made with Add Profile has an empty `crescent.workspace_registry`; the sidebar makes the first Space only when something needs it, and `CanUseSpaces` is false until then, which is why the new Profile had no Space title row and "Create Space…" opened a separate dialog window.
- **The mini was linked, and its starter Space was matched.** `Crescent Sync Client/ids.json` maps the mini's starter Space to `home-<profile id>`, and its `published.json` has the Profile and that Space. `pending-links.json` is empty (the link was made). Nothing was refused. Nothing arrived either.

### 14.2 Causes

| # | Cause, in two lines | Fix | Test (fails without it) |
| --- | --- | --- | --- |
| 1 | **The planner could not tell a made-up Home from a real Space that has its id.** `apply.cc` took every id that starts with `home-` for "the Home the browser has nothing to put in". The mini's real starter Space is bound to the Hub Profile's first Space, which on the Hub is `home-<profile>`, so everything the Hub had under it was skipped with `NO_PARENT` for ever (and so was every Favorite and every new Space of that Profile). | The host says which Spaces it made up (`PublishSnapshot::made_up_spaces`, set by the collector); `apply.cc` believes the snapshot, not the id's spelling. A `home-…` Hub Space that no node of the browser stands behind is still never made. | `apply_test` `ARealSpaceHasTheMadeUpHomesId` (10 checks fail with the old rule); `two_desktop_test` `AddedProfile` ×3 (20 checks fail with the old rule); `mac_sync_smoke` (`FactsOf` no longer counts a bound Space as made up). |
| 2 | **A Profile made with Add Profile has no Space, so the Hub Mac cannot take anything into it.** Its browser has only the made-up Home, so a page the mini pinned under it is skipped (`NO_PARENT`) on the Hub Mac, and the Hub Mac cannot make a Space either. | The first window of a regular Profile gives it its first Space, named **Home** like every Profile's first Space (`GiveProfileItsFirstSpace`, `FirstSpaceGuard` in `space_menu.cc`; it also gives one to every Profile that already has a window at start). That also fixes the missing Space title row and the Create Space dialog window (both read the registry). | `two_desktop_test` `AddedProfile` (the Hub Mac that has its first Space: both directions, one Space on each Mac and on the Hub); the real browser: `new-profile-window` makes a Profile as Add Profile does and its registry holds exactly `["Home"]` (`chromium-mac-sync-qa.mjs`). |
| 3 | **Nothing said so.** A Profile that sends and receives but is skipped for what it cannot place looked "Up to date". | Settings names it: *"1 page or folder from your Hub could not be placed in Added Fresh on this Mac. The rest of it syncs."* after two apply rounds in a row, and the line replaces "Up to date" with *Not everything fits here yet*. The Hub Mac's Phone sync card says the same for what phones and other Macs made (`unplaced_policy.h`). | `mac_sync_smoke` `AddedProfileRun` (what counts, the two-round rule, the words); the real browser: a Hub page under a folder this Mac cannot make is said and the line goes with it (`unplaced` events). |

### 14.3 The pair that was already broken

The update recovers it by itself, on both Macs, with nothing for the person to do, once both Macs run this build and a window of "Added Fresh" is open on the Hub Mac: the Hub Mac gives the Profile its first real Space (a new id); the Hub then has that Space, the page moved into it, and `home-<profile>` in the Trash; the mini makes the Hub's Space, takes the page into it, and removes its own Space that carried the made-up Home's id (it is empty, or its pages go to the Archive, as any Space another Mac deleted). Tested as the third `AddedProfile` scenario (the Hub Mac's Profile had no Space, the mini added it, then the Hub Mac made its first Space): both Macs and the Hub end with one Space and the Hub's page in it, nothing refused. **One thing is not recovered:** a page the mini pinned in its copy *before* the update (under the made-up Home) goes with that Home to the Hub's Trash, to the Hub Mac's nothing (it never had it) and to the mini's **Archive** (the person can open it from there); nothing is purged. The two real Macs have none: the mini's copies never received anything and the person pinned nothing in them. If the person did pin something, it is in the mini's Archive for that Profile.

### 14.4 The Stop press that did not stick, and Settings in an added Profile

- **Stop.** *Not reproduced.* Reading the code found three ways for a press to be lost, all fixed: (a) `MacSync::StopSyncing(profile)` stopped the account of the Profile *whose window the button was in*, and a press from a window of a Profile that is not the signed-in account's did nothing yet looked as if it had worked; it now stops the signed-in account's own Profile (`SignedInProfile()`) wherever the button is, and says so (a notice that stays) when nothing could be stopped; (b) a round under way at the press went on and set the phase back; it is ended at once; (c) a check of the account service already on its way at the press (`OnSetupAnswerChecked`) set `setup_client_` and called `DriveReplica`, which un-pauses the replica loop (the card said *Working…*, then *Up to date*); it now answers `stopped` when the person has stopped and the action is not one of the choices that resume (`ActionResumesStoppedJoin`). The hidden Getting Started window (`chrome://crescent-welcome/guide`) sends only `getGuide`; it cannot resume. The QA enrollment has a Stop and a Connect of its own (`stop`, `connect` edits) and the real-browser run checks that nothing is pulled, applied or sent for 25 s while stopped and that Connect brings the Hub's page.
- **Settings in an added Profile.** A Profile that this Mac keeps in step with its Hub is not the signed-in account's, so its Settings showed the sign-in prompt and the Hub Mac's Phone sync card ("This directory belongs to a Hub client"). Now: **Account** says *This Profile's Spaces, folders and pins are kept in step with your Hub through the account signed in on this Mac* with the account's name, and **Phone sync** shows the joined Mac's card (what is synced, the Add rows, Stop) for any Profile of a Mac that has joined; its buttons act on the account's Profile. `mac_sync_smoke` (`ShowsJoinedMacCard` with `profile_linked_here`). **Layout not looked at on a real Mac.**

### 14.5 How it was tested, and what was not

Core, on this computer: the 12 CMake tests pass (`apply_test` 1,310,587 checks with the new `ARealSpaceHasTheMadeUpHomesId`; `two_desktop_test` 6,399 with `AddedProfile` ×3, which also covers the real pair's recovery; `link_test` 155). With the old rule put back on purpose, `apply_test` fails 10 checks and `AddedProfile` 20 (and passes again when restored). On the Mac mini (unsigned build of the head commit, `REBUILD_PORTABLE=1`): the 28 Chromium smoke suites (1,500,409 checks; `mac_sync_smoke` 164), and the real browser as a joined Mac against a headless Hub: `chromium-mac-sync-qa.mjs` in the three variants (starter, `--empty-registry`, `--own-library`) all `MAC_SYNC_QA_PASS`, now including: a new Profile made as Add Profile makes it has exactly one Space, Home; a Hub Profile with the made-up Home and a page, **Add** with a window: the page arrives in the one Space, a page made in the copy reaches the Hub under the Hub's first Space, no extra Space on either side; then the Hub's real first Space replaces the made-up Home and the Profile ends with that one Space and the page in it; a page under a folder this Mac cannot make is reported as unplaced and the report goes when the folder does; Stop with a change arriving right behind it: nothing pulled, applied or sent for 25 s, the phase stays Off, and Connect brings the Hub's page. Also `STANDALONE_ONBOARDING_PASS`, `HOST_RELAUNCH_PASS`, and the direct onboarding QA (no failures).

**Not run, or not reproduced:**
- The real two-Mac failure was **not reproduced on the old build** (the QA could not make a Hub Profile with a made-up Home before); the cause is shown by the real Macs' files (14.1), by the old rule failing the new tests, and by the new tests passing.
- **The first Stop press that did not stick was not reproduced**; three possible causes were fixed (14.4), none of them shown to be the one. The QA enrollment's Stop is not the real account's Stop (the pause preference, `OnSetupAnswerChecked`), which no harness here drives.
- The first-window guard was not broken on purpose and seen to fail in the real browser (the core's rule was).
- The Hub Mac's own loop (`phone_sync.cc`) with the new "unplaced" line and with its Profile getting its first Space was not driven by a real second Mac. The Settings layout of the added Profile's Account and Phone sync cards and of the unplaced line was not looked at.
- Not built: adopting the Hub's made-up Home id for the Hub Mac's first real Space (it would avoid the Space moving on the Hub, but the registry only accepts UUID ids and the id binding belongs to the Hub Mac's `ids.json`; the move through the Trash is what the tests cover, and its one cost is 14.3's page made in the copy meanwhile).

## 15. What the third real two-Mac run found, and what was changed (2026-12-06, signed `006fc509`)

| # | Found on the real Macs | Cause | Change | Test |
| --- | --- | --- | --- | --- |
| J13 | In Welcome step 11, *Keep them on this Mac only* + **Continue to appearance** did nothing: no new Profile, and Settings still showed the choice. The same choice in Settings worked. | Welcome runs in the first-run **Profile picker**, which has no tab strip and so no `BrowserWindowInterface`. `WelcomeHandler::MacSyncChoice` passed a null window, `MacSync::KeepApart` needed one and sent the Profile back to "ask" every round. | `KeepApart` no longer needs a window. The new Profile takes the window that asked, else the most recent normal window (`MostRecentNormalWindow`), else opens a window of its own (`mac_sync_policy.h: WindowForKeptLibrary`). | `mac_sync_smoke` (the rule); the real browser, `chromium-mac-sync-qa.mjs --own-library-keep` (a QA edit `{"op":"choose","choice":"keep"}` calls `Choose(kKeep, nullptr)`, exactly Welcome's call from the picker) |
| J16 | The removed Mac said *Sync error: DEVICE_REVOKED* and *The Hub removed this Mac.*; the Hub Mac said *The device was removed.* on a card titled *Phone sync*. | `JoinHubCard` printed the join's raw error and its own short line; the intended words lived in `MacSyncStatusRows`, which a revoked pairing never reaches. The Hub Mac's `Revoke` text did not know which device. | One text (`kRemovedByHubText`) in both places, never the code; `RemovedDeviceText` names the device (*“Sam’s Mac Mini” was removed. It no longer syncs; nothing on it was deleted.*); the Hub Mac's card is titled *Phones and Macs* while a Mac is listed (`SyncCardTitle`). A revoked pairing always shows the joined Mac's card (`SyncCardFacts::replica_revoked`). | `mac_sync_smoke`, `phone_sync_smoke` |
| rejoin | A removed Mac could never rejoin: Welcome offered *Check again* / *Use without multi-device sync* and promised *add this Mac again from the Mac that hosts your Hub*, which the Hub Mac cannot do. | The replica stays in phase `revoked` for ever (`cloud_account.cc`: `DriveReplica` answers `conflict`). | **Join your Hub again** (Settings card and Welcome), asked once. `OnboardingSetup("rejoin")` → `DesktopSyncJoin::RetireRevokedAccountReplica`: the revoked pairing is closed, its client folder is **renamed** `Crescent Retired Client <date time>` in the user data folder (never deleted; the name is not a client folder's, `replica_slots.h: RetiredClientFolder`, so `BlocksHosting` and the new join ignore it), the slot is cleared, `MacSync::PairingRetired` forgets the links, and the join starts from a lookup like any new Mac's (a new device on the Hub, a Profile with its own library gets the step 11 choice). The set-aside copy keeps nothing the new pairing reads except `first-join.json`, which is copied back so that the Hub's other Profiles are not made a second time. When a pull learns the Hub removed this Mac, `MacSync::OnRead` also refreshes the join's own view, so that Settings shows the words and the button at once. No Profile is touched. Added Profiles stay as they are; they are not linked again until **Add**. | `cloud_account_smoke` (the set-aside name is no client folder's), `mac_sync_smoke` (`rejoin` lifts a stop; the words), `welcome-hub-checks.mjs` (`checkHubRejoin`: ask, cancel, do, failure), and the real browser, `chromium-mac-sync-qa.mjs --rejoin` (the headless Hub's `revoke`, then the QA enrollment's `rejoin`: folder set aside whole, second pairing approved as a new device, choice asked again, merge links, nothing made twice) |
| added Profile | Welcome opened from an **added** Profile showed *Sign in or create an account…* on both Macs; on the Hub Mac that Profile's Settings > Account offered *Sign in with email*. | Welcome and Account looked at the window's own Profile's account only. | `MacSync::AccountLineFor` (`mac_sync_policy.h: AccountLineOf`): a signed-out regular Profile on a Mac where another Profile is signed in and the Mac hosts the Hub (every Profile) or has joined one (the linked Profiles) uses that account. Welcome's `WelcomeHandler::SyncAccount()` goes by it (step 11 reads as for the signed-in Profile); Account shows the account's name and the sync line; a joined Mac's Profile that is no longer linked (J19) shows the account line *without* the sync promise. | `mac_sync_smoke` (the rule) |
| small | *What happens to its 1 Spaces?* | A fixed plural. | `SpacesQuestion` | `profile_delete_smoke` |

Not done or not known: the rejoin was not driven by a real removal (the Hub Mac's Remove, then the join) on two real Macs, nor against the account service; the `chrome` build and the real-browser checks are in `docs/implementation-status.md`. After a rejoin, Profiles that had been linked to Hub Profiles are not linked again by themselves (the Hub's other Profiles show as **Add** rows, which make a second Profile of that name; a person who wants the old Profile linked again uses the step 11 choice for the account's own Profile only).

## 16. Leaving the Hub: owner decision of 2026-12-06

**The rule.** The Hub is the single source of truth for an account. Every Crescent signed in to an account that has a Hub is on that Hub. A joined Mac cannot leave the Hub while it is signed in; the only way out is signing out of the account. Moving a working Hub to another computer is issue #274 and is not built here. An account that has **no** Hub yet may still be used without multi-device sync (**Use without multi-device sync** on the Hub choices and on the starting-Hub loader stay).

This **supersedes** the earlier text that offered **Stop syncing this Mac** (sections 2, 12.1, 13, 14.4 and the QA cases J18, J18a, J29) and the connecting step's **Use without multi-device sync** (commit `42d30331`, 2026-12-05) and its **Connect to your Hub** button. Those sections stay as the record of what was built and found; what they describe is no longer in the browser.

| # | Decision | What the browser does now | Where |
| --- | --- | --- | --- |
| 1 | **Joined Mac.** No **Stop syncing this Mac**. **Sign out of this account** is the only way out. | Settings > Account has no Stop row, and there is no stopped state, no stopped Welcome step and no **Connect to your Hub** button. Signing out closes this account's pairing and keeps it on disk (`CloudAccount::Forget` → `DesktopSyncJoin::ReleaseAccount`); everything on the Mac stays, local only; the sync loop needs a signed-in account and an open pairing, so it does not run (and `MacSync::PairingRetired` forgets the in-memory links). Signing in again to the same account opens the same pairing with the links it kept: no pairing again, no duplicates. | `cloud_account.cc`, `desktop_sync_join.cc`, `settings_view.cc` |
| 1b | **A Mac an earlier build left stopped** (`crescent.sync_join_paused`, set by **Stop syncing this Mac** or by the connecting step's skip). | It does **not** stay stopped. On the next start, when the stored session is read, the mark is cleared and the Mac connects like any signed-in Mac. Why resume rather than treat it as signed out: the pairing and the links were never removed, so resuming loses nothing, and signing the person out of an account they were signed in to would be a larger change than the one asked for. A Mac that had joined resumes its pairing and links. A Mac that had not finished joining is on the connecting step again; if it had also finished Welcome without the Hub, Welcome's "completed" mark is cleared as well, so that Welcome is offered again on the start after (the connection itself resumes at once). | `mac_sync_policy.h: TreatLegacyStop`, `CloudAccount::ResumeFromLegacyStop` |
| 2 | **The Hub Mac removes a Mac.** | The removed Mac, the first time it learns (its pairing says `DEVICE_REVOKED`; the join's view changes to `revoked`), is **signed out** of the account and told: *"Your Hub Mac signed this Mac out. Everything on this Mac stays here. Sign in again to rejoin your Hub."* (Settings sign-in card and Welcome's sign-in step, from Local State `crescent.removed_by_hub`, which names the account). Its pages stay, local only. There is no "signed in, account without a Hub" state for it. Signing in again to that account sets the old connection aside and joins as a new Mac with no question (the old **Join your Hub again** button and its confirmation are gone). | `mac_sync_policy.h: StepForRemovedMac`, `CloudAccount::CheckRemovedByHub`, `DriveReplica` |
| 3 | **Rejoin links Profiles by ID, never by name.** | When the old client folder is set aside, the links it held (local Profile folder → Hub Profile id, plus the Profiles made for the Hub that were not linked yet; nothing secret) are written to `relink-profiles.json` in the account's next client folder. Right after the new pairing's first pull, before any question, each pair whose local Profile folder still exists **and** whose Hub Profile id is still a live Profile of the Hub is put on the pending list, which `MacSync` links first, seeded like a first link (`LinkBaseline`: the Hub's version wins, nothing is removed on either side; a Profile with its own library is exported to a file first). The file is then deleted. Profiles that are not relinked go through the usual questions, so no Profile is made twice. A Hub Profile that a local Profile waits to be linked to is also left out of "the Hub's other Profiles are made for this Mac" and of the signed-in Profile's question. The Profiles kept on this Mac only (`kept-apart.json`) are copied across too, so they are not asked about again. | `mac_sync_policy.h: RelinkablePairs`, `desktop_sync_join.cc: SetAsideRevoked`, `mac_sync.cc: OnRead / RelinkTask / DoLinkStep` |
| 4 | **Welcome on a Mac joining an account that already has a Hub.** | The connecting step has no **Use without multi-device sync**. The Mac reaches the Hub to finish Welcome; the other way forward is **Sign out of this account** (with a line saying what it keeps). **Check again** stays. A Mac that earlier took the skip is brought back (1b). | `welcome.html`, `welcome.js` |
| 5 | **The Hub Mac does not sign out while it hosts.** | Settings > Account shows, instead of **Sign Out**, *"This Mac is your Hub, so it stays signed in: your other Macs and phones sync through it. Moving the Hub to another computer isn’t available yet."* `CloudAccount::SignOut` and Welcome's `signOut` refuse in the same words. Moving the Hub is not built. | `mac_sync_policy.h: MaySignOut`, `cloud_account.cc`, `settings_view.cc` |
| 6 | **The Hub Mac has no Turn Off.** | Settings > Account > Phone sync, on a Mac that hosts an account's Hub, has no **Turn Off** in the running card (it says *Phone sync is on* as a line), in the Recovery Kit card, or in the error card (which keeps **Try Again**). The rule is `mac_sync_policy.h: OffersTurnOff(hosts_hub_here, hub_owner_here)`: no button when the signed-in account's Hub is here (`CloudAccount::HostsHubHere`, read for the account that holds this Mac's sync, so an added Profile's Settings agrees) **or** Local State names an account as the owner of the Hub here (`crescent.hub_owner`; a session that ended does not make the Hub a loose one). `PhoneSync::TurnOff` itself returns without doing anything in the same cases, so no other caller can stop it. `ParkUnfinishedHost` (the undo button, now "I changed my mind — just use this Mac (no sync)") and `RetireHub` (retiring an old Hub) still stop the Hub through `StopHost`. **A Mac with no account's Hub on it keeps Turn On and Turn Off**: phone sync turned on by hand with nobody signed in is a local feature for the person's own phones on the same network; no other device of an account depends on it, and the rule is about the account's source of truth. If that Mac later signs in and claims the Hub, `crescent.hub_owner` is set and the button goes. | `mac_sync_policy.h`, `settings_view.cc: OffersPhoneSyncTurnOff`, `phone_sync.cc: TurnOff` |
| 6b | **A Hub an earlier build turned off.** | Turn Off used to delete the file `enabled` and leave the vault (`hub.sqlite`), and the Hub then started only when the file was there, so a Hub that was turned off stayed off for ever. Now `StartIfEnabled` also starts it when `crescent.hub_owner` names an account and `hub.sqlite` is on disk (`mac_sync_policy.h: StartsHubAtLaunch`); the start writes `enabled` again, as a Turn On does. A vault with no account's Hub on this Mac, or an owner record with no vault, starts nothing. | `phone_sync.cc: StartIfEnabled` |
| 7 | **Apple, Google and Microsoft sign-in in Settings.** | A signed-out Profile's Settings > Account has **Continue with Apple**, **Continue with Google**, **Continue with Microsoft** (only those the account service offers, in that order, from the same list Welcome uses; the list is asked for again when the card is built) above **Sign in with email**. They call `CloudAccount::SocialAuth`, the same native sign-in as Welcome, with the account of the Settings window's own Profile and that window's page, so the sign-in page opens in Little Crescent **in that Profile** (`SocialAuth` refuses a page of another Profile, and `OpenQuickWindowForSignIn` makes the window in the account's Profile; nothing uses the Profile that was active last). While it runs the card shows *Finish signing in with Google in the window that opens.*, then *Finish signing in with Google in Little Crescent.* (or the other browser's name), and **Cancel sign-in**; it ends with Welcome's words (*Sign-in cancelled.*, *The sign-in window expired. Start sign-in again.* and the rest, `cloud_account_policy.h: SocialResultText`). The notice *Your Hub Mac signed this Mac out…* and a sign-in error stay above the options. Closing Settings ends a sign-in it started. A Profile that syncs through another Profile's account (an added Profile) still shows the account line and no sign-in. | `cloud_account_policy.h`, `settings_view.cc: SignedOutOptions` |

**Kept as it is:** per-Profile **Keep them on this Mac only** (which Profiles sync, not whether the Mac does); the QA enrollment's own Stop (`--crescent-mac-sync-qa-edits` `stop` / `connect`), which has no account.

**Refusal pages (decided 2026-12-06 with the owner's rule):** Welcome's refusal pages offer **Just this Mac** only where the account is known to have no Hub (`otherAccount`, `leftover`: it is this Mac that cannot host one); every other refusal (`conflict` of a Hub this Mac cannot match, `unavailable`, `changed`) offers **Check again** and **Sign out of this account**. *(Changed 2026-12-18: page 1 only signs in, so the account-has-no-Hub refusals are answered on page 2, "How will you use Crescent?", where **Just this Mac** was renamed from "Use without multi-device sync"; the page also shows the reason, and **Check again** where waiting can change it, and **Sign out of this account**.)* There is no way to give up or move a working, finished Hub (`PhoneSync::RetireHub` only retires an *old* Hub before joining another; issue #274), so the Hub Mac's sign-out line promises no action.

**Tests.** `mac_sync_smoke` (`LeavingTheHub`, which now also checks `OffersTurnOff` and `StartsHubAtLaunch`; `RelinkByID`; and `Eligible`: a signed-in Mac has no stop); `cloud_account_smoke` (`NativeSocialSignIn`: the providers, their order and the sign-in words); `tests/leaving_the_hub.test.mjs` (Settings has no Turn Off on the Hub Mac, the three provider buttons use the same native sign-in and words as Welcome); `tools/chromium-mac-sync-qa.mjs --rejoin` (after a removal and a rejoin: the old Profile is linked again by ID with no question, no Profile is made twice, counted by Hub Profile id and by name, and no extra Hub Profile appears); `tools/welcome-hub-checks.mjs` and `tools/chromium-standalone-onboarding-qa.mjs` (no skip, no Connect, Sign out as the way forward, no rejoin button). The C++ smokes and the real-browser checks are built and run on the other Mac; see `docs/qa/two-mac-hub-setup.md`, J33, J35 to J42.

## 17. A Profile's name is synced both ways (owner decision of 2026-12-07)

**The rule.** A Profile's NAME is eventually consistent between the Hub Mac and a joined Mac, under the rule every other synced name already has (section 5.2, owner answer 8): a rename on either Mac reaches the other; the Hub's name is taken when this Mac has not renamed it since it last told the Hub; both renamed: this Mac's own stands and is sent, and the rename the Hub got last is then the one both Macs end with. The Hub's order decides, never a device clock. **A Profile's emoji and colour still stay per Mac** (the Hub's emoji and colour are never written by a joined Mac), and a Profile's place among the Profiles and its Trash are still never a joined Mac's to change.

**What this replaces.** Phase A made a joined Mac send no name at all (`MatchProfileText` forced the Hub's text into the snapshot), and the Hub Mac never took a name that came from elsewhere (`apply.cc` skipped it as `NOT_REPRESENTED`). PR #285 (`c737f670`) made the joined Mac follow the Hub unconditionally each round, which undid a rename made on the joined Mac. That function (`MacSync::FollowHubProfileNames`, `ProfileNameFollowsHub`) is gone.

**How it is built** (all of it in the pure core, so the oracle can test it; the browser sets two options and renames a Profile):

| Part | What it does | Where |
| --- | --- | --- |
| Apply a name | `ApplyOptions::profile_names` (both desktops turn it on). The Hub's name for a Profile differs from what the record says the browser last told it, and the browser's own group has not changed since: one `kSetMeta` of type `"profile"` (`name` only) and the record's meta is set to the Hub's whole group, to be read in the browser's own form like any group a browser took (`adopt`). Both changed: skipped as `BROWSER_CHANGED`, the browser's name stands, the publisher sends it over the Hub's. Only the emoji or theme differ: the record follows the Hub, nothing in the browser changes (so a later rename is sent over the Hub's emoji, not undoing it). A blank name or one with a control character is skipped (`NO_NAME`, `BAD_TEXT`). Only a Profile the snapshot covers (a window open) is renamed. | `native/core/sync/apply.{h,cc}`; `phone_sync_apply.cc: RenameProfile` (`SetProfileDisplayName`, the browser's own Profile rename) |
| Send a name | The Hub Mac's publisher always sent its Profile's name. A joined Mac's does for a Profile whose record entry is `name_synced`: `keep_profile_places` still keeps its place and the plan writes no Profile node, but its name group is settled like any name, and only a changed name goes (as `node.setMeta`, merged over the record's text, so the Hub's emoji and theme are kept). Its snapshot carries the record's emoji and theme for that Profile, so they are never a change. | `publisher.{h,cc}` (`PlanPublish`, `MatchProfileText(..., record)`) |
| The guard | The replica's guard allowed no Profile op at all. It now allows `node.setMeta` of a Profile this Mac has linked, and still refuses a Profile's move, trash, create and anything about an unlinked Profile (`UNSAFE_OP`). | `desktop_replica.cc` |
| **First link and older links** | A link seeds the Profile's record entry with the Hub's text and does **not** mark it (`name_synced` false): this Mac's own name for the Profile is not the Hub's, and under the new rule that difference would read as a rename and push a stale name over the Hub's. A Profile not marked is read as before (the Hub's text, nothing sent). The first apply round that covers it (`ApplyOptions::adopt_profile_names`, set by a joined Mac only) makes the Hub's name this Mac's whatever this Mac has, sets the record's group to the Hub's and marks the entry. Only then is a later change of the name a rename to send. A Profile an earlier build linked has the same unmarked record entry, so it is brought under the rule the same way, once. The mark is in the record (`published.json`, field `ns` on the Profile's entry), so it is written with the same record write that follows the Profile's prefs, and a crash repeats the adoption and loses nothing. A Hub Mac needs no adoption: its own name is what it has always sent. | `publisher.{h,cc}: Published::Entry::name_synced`, `LinkBaseline`; `apply.cc` |
| Phones | A phone can already rename a Profile (`TabStore.renameProfile` sends `node.setMeta` of the Profile with the name). The Hub Mac used to leave that as the Hub had it; now it takes it like a Mac's rename, and so does a joined Mac. Nothing else changes for a phone, and nothing a phone sends is read differently. | |
| A Profile kept on this Mac only | Not linked, never in the record, never renamed or sent. | `kept-apart.json` |

**Tests (one computer).** `apply_test` (`ProfileNames`; and three random runs with Profile renames on both sides and a phone), `link_test` (`AProfileNameIsSyncedBothWays`, `AnOlderLinkNeverPushesItsStaleName`, `AProfileWithNoWindowKeepsItsName`), `publisher_test` (`AJoinedMacsProfileName`), `desktop_replica_test` (the guard), `two_desktop_test` (the random oracle: both Macs and the phone rename the Profile; at rest the Hub, the Hub Mac and the joined Mac have the same name, and a Mac that only applied sends nothing back), `mac_sync_smoke` (`ProfileNames`: what the browser asks of the core). **Not run:** the Chromium browser (`RenameProfile`, the `mac_sync.cc` and `phone_sync.cc` option lines were written by reading, not compiled), and nothing on two real Macs: `docs/qa/two-mac-hub-setup.md` J43 lists the new expectations as not yet run.

**Known limits.** If both Macs change a Profile's name and the Hub Mac also changes its emoji before it hears of the rename, the Hub Mac's group stands whole (the rule every group has), so the other Mac's name is sent over by the Hub Mac's. A Profile must be open to be renamed; one with no window takes the name when a window of it opens (the coverage change asks for a round). A name the browser cannot use (blank, control characters) is skipped and the Profile stays as it was.

## 18. The first pull ends a joining Mac's setup (owner decision of 2026-12-09)

A Mac that joins a Hub in Welcome no longer opens the browser as an almost empty window with one default Profile and the Hub's other Profiles as dots. The last screen of the first-run window is the one-time pull of the Hub's Profiles (`docs/plans/onboarding-first-pull.md`, "Revisions after Astra's design review"; rules in `chromium/crescent/first_pull_policy.h`, tested in `mac_sync_smoke`). Everything else in sections 3 to 17 stands: linking by id, the starter rule, no leaving the Hub while signed in.

- **What is pulled.** Before any Profile is made, the relationship, the snapshot (the replica's journal cursor) and the expected remote Profile ids are saved in Local State (`crescent.first_pull`): the Hub's own Profile first, then the other live Hub Profiles, at most 8. A Hub with no other Profile expects its own alone and makes none.
- **What "done" means.** Every expected Hub Profile is linked, can be read, has had every 150-action batch of its plan applied (ids, prefs and record written) through a cursor at or past the saved snapshot, and the first-join marker is written. The marker is written only after each made Profile's mapping (Hub Profile id to local folder) is saved; a Profile whose creation failed has none, so the marker waits and the next round or the next start makes it again, once (never the Hub's own, never one that is made, in flight, or already holds the id). Items refused, unplaceable or held for the person are listed on the screen and are never waited on.
- **Windows.** One regular browser window per target Profile is made and never shown. While the pull is pending, session restore, a Dock click and the menu commands show none. On success the Hub-hosting Profile's window is shown, the others stay hidden and are marked handed off (a restart restores them hidden, as after a Space switch), and the original startup URLs (the command line's http and https addresses) are delivered once.
- **Blocked states have a way forward on the screen:** the one choice for a Profile with its own library (and Keep making a separate Profile), an old Hub Mac (how to update it, Check again), an offline Hub (Try again, on the existing back-off), a revoked sign-in (Sign in again). Nothing is dropped: closing the window quits, and the next start opens on the pull screen again.
- **Owner decision (2026-12-09): "Open the browser now".** After 2 minutes without progress the screen offers **Open the browser now** next to Try again and the diagnostics (codes and counts only). It ends setup as it always did and the pull goes on in the background, with no data lost. This is the only way past the pull besides finishing; there is still no "without sync" (section 16).
- **Not covered.** Welcome reopened from Settings never shows this screen. A join made later from Settings (Connect to your Hub) has no screen: its first-join Profiles are made from the same record and wait for a window as before.

Tests on one computer: `tools/check-policy-smokes.sh` (the pure rules, compiled with `-Wshadow -Werror`), `tests/first_pull_screen.test.mjs` (the screen's words and buttons, and the places in the page and the glue). Not run: the Chromium build and two real Macs (`docs/qa/two-mac-hub-setup.md`, J45 to J49).

## 19. The whole library on every Mac, with its looks (owner decision of 2026-12-19)

**What was found.** An Arc with one Profile per Space was imported on a Mac that started a Crescent Cloud library: four Spaces in four Profiles. The second Mac showed one Space. Only the Profile the account is signed in on was linked on the first Mac; the others had a **Sync this Profile** button in their own Settings, and a Profile added to the library after the first join was only an **Add** row on the second. A Hub Mac publishes all of its Profiles, but read only the ones that had a window; a joined Mac had the same **Add** row.

**The rules** (`mac_sync_policy.h`, "The whole library on every Mac"; driven by `MacSync::KeepLibraryWhole`, one step between two rounds, never while Welcome, the first pull or a move of the Hub is under way):

- **On Crescent Cloud every Profile that may sync goes into the library by itself** (`CloudAccount::AddHostedProfile`). A Mac that joined a library that was already there keeps the Profiles it had at that time to itself: their folders are written down once, per library (`crescent.library_profiles`), and they keep **Sync this Profile**. A Profile made or imported there later goes in. A Profile kept apart, signed in to another account, managed by an organization, or still being imported never does.
- **On every joined Mac a Profile of the library that has no Profile there is made by itself**, with at most 8 beside the first; what is over that stays an **Add** row. One the person deleted on that Mac stays away (written down when it is let go of) until they press **Add**. Its folder is claimed first, with a marker that names the Profile of the library, so one left behind by a crash is found again instead of being made twice.
- **A Profile is read and filled through a window.** One that never had a window gets one that is never shown, as in the first pull. One that has saved tabs on disk is left until it is opened: a window made in its place would stand where its tabs belong. The Hub's Mac does the same (`PhoneSync::PrepareLibraryWindow`): it always published every Profile, but could read only the ones that had a window, so an imported Profile nobody had opened stayed on that Mac.
- **A Profile linked while the library's had no Space gets the Spaces that come later.** Its own first Space is a stand-in that is not sent (`StarterSpaceIsStandIn`); when the library's Profile gets its first Space the stand-in becomes that one (`MacSync::BindStandIns`), as it does at a link. Before, such a Profile stayed empty for good, and linking by itself within seconds would have made that common.
- **A last Space deleted on another Mac goes without moving a window** when none of that Profile's windows is on screen (`DeleteLastSpace`): the Profile the person is looking at stays in front.
- A step that fails rests 15 seconds, then twice as long each time, at most 10 minutes.

**Looks** (SPEC 6.13, `look_sync.h`, `look_sync_browser.cc`): a Profile's theme, its Spaces' looks and colours, and where its tabs are travel as records in the vault, sealed as everything in it. A Mac that joins takes them, so Welcome goes from the Hub step to Privacy: Appearance is not shown. After that a look changed on one Mac changes on the others; where the tabs are is taken once and is each Mac's own afterwards. A theme of the person's own that is not on the other Mac is kept by its id and drawn with its built-in rules, as one whose folder was removed is (its files travel with **Sync my themes**, 6.11).

**Known limits.** A Mac joined to a Hub on another Mac does not add its own extra Profiles to that Hub (only Crescent Cloud takes new Profiles from a joined Mac). A Profile's emoji stays per Mac.
