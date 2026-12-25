# Crescent sync core

The shared C++ implementation of [sync protocol v2](../../../packages/protocol/SPEC.md): the code that keeps a desktop's and a phone's Profiles, Spaces,
pins and Today tabs the same. The desktop runs it inside the browser (with the Hub); the iOS app calls it through the C header.

Standard library only: no Chromium, no CEF, no network, no crypto of its own. The host hands in two small tables (`crescent_crypto`, `crescent_store`);
BoringSSL and SQLite in Chromium, CryptoKit and SQLite on iOS, OpenSSL and a map in the tests.

## What is here

| | |
| --- | --- |
| `crescent_sync.h` / `.cc` | The C interface other code builds against (Swift, Objective-C++, Chromium). No exception crosses it. ABI version 1. |
| `core.h` | `DeviceCore`: one device's key, vault chain and keys, state, outbox, pairing (both sides), revocation, Recovery Kit, restore. One store transaction per call. |
| `hub.h` | `Hub` (the journal rules of SPEC 8) and `PersistentHub` (the same, persisted call by call and rebuilt from its store), and `BlobStore`, where the host keeps the Hub's sealed files (SPEC 8.8: snapshots' files, never in a store transaction; `MemoryBlobStore` for tests). |
| `hosting_transfer.h` | The signed records of a move of the whole Hub between a computer and Crescent Cloud: intent, offer, ready, receipt and refusal, and following receipts. The Hub's side of the move is in `hub.h` (`hub_hosting.cc`); see below. |
| `hub_server.h` | Transport v2 as a pure request handler: signed requests, replay window, signed answers, pairing endpoints, the desktop's own actions, `Resume()` after a crash. |
| `hub_client.h` | The device side of transport v2: signed calls, a pinned Hub key, pairing, the sync loop (bounded work: `complete:false` means call again), and the file calls (raw bytes, checked against their hash). |
| `model.h`, `replica.h`, `envelope.h`, `membership.h`, `pairing.h`, `kit.h`, `transport.h`, `pos.h`, `json.h`, `bytes.h`, `crypto.h`, `store.h`, `client.h` | The protocol, layer by layer. |
| `sources.txt` | The library's source files. CMake, the Chromium build and the iOS Swift package all read this one list. |
| `providers/openssl_crypto.{h,cc}` | A `crescent_crypto` table on OpenSSL 3 or BoringSSL (one source, builds against both). Tests and the fake phone use it; Chromium links it against its own BoringSSL. Not in `sources.txt`: the host picks its provider. |
| `test/` | The conformance runner (`vectors_test.cc`), device scenarios (`core_test.cc`), the C interface (`capi_test.cc`), end to end over sockets (`e2e_test.cc`). |
| `tools/` | A small HTTP server and client over POSIX sockets, for tests and tools, `file_blob_store` (the Hub's files in a directory), and `dev_hub.cc`, a headless desktop Hub for joint tests with a phone (below). Not the production transport. |

Only the files in `sources.txt` and their headers belong in a product build. Nothing in `test/` or `tools/` does.

## What the host must do

- **Crypto** (`crescent_crypto`): SHA-256, HMAC-SHA-256, AES-GCM, ECDSA P-256 with raw `r‖s`, ECDH P-256, point validation. P-256 private keys are opaque
  handles, so the device key can live in the Secure Enclave. HKDF and HPKE are built on these in the core.
- **Store** (`crescent_store`): a transactional key-value store with namespaces. The core uses `core.*` (device) and `hub.*` (Hub). `core.keys` holds the
  vault keys and `core.meta` the Recovery Kit code until it is confirmed saved; `core.state` (the replicated tree) and `core.pending` (queued commands) hold the
  key of each saved page's file (SPEC 6.9). Put those namespaces (`kSecretSpaces` in `core.h`) in storage the platform protects. The browser seals all four.
- **Threads**: calls on one `crescent_core` or `crescent_hub` must not overlap. Serialize them.
- **Time**: the core has no clock. Pass `now` where a call takes it (the Hub, pairing).
- **Files** (desktop only): a `BlobStore` for the Hub's sealed files (`DesktopHub::Config::blobs`), with the host's own room for them; without one the file routes answer `UNAVAILABLE`.

## Snapshots (reader version 3) and open tabs (reader version 4)

The reducer reads version 4. Version 3 adds a pin's or tab's `capture` (SPEC 6.9), set by `node.setCapture` or in its `node.create`. Such a command is sealed with `minReaderVersion` 3 by the core itself, so a
version-2 reader stops at it; inside a command marked 2, captures are what a version-2 reader makes of them (`UNKNOWN_OP`, `INVALID_OP`), so every replica applies the same. A snapshot's file
is sealed and opened with `SealFile` / `OpenFile` (`envelope.h`), or `crescent_file_seal` / `crescent_file_open` from the C interface, and travels as `PUT`/`GET /v2/blob/<hash>` (SPEC 8.8). No
device publishes a capture until the phones that read version 3 are out (`docs/page-snapshots.md`).

Version 4 adds each device's open tabs (SPEC 6.10, `docs/device-open-tabs.md`), and the reducer enforces all of it, the same on every replica:

- A tab directly under `today:<space>` may carry `held {device, at?}`: the device that has it open. Only the reducer writes it, from the envelope's `device` (`ApplyContext::device`) and the command's `at`; `node.create`
  and `node.move` take `hold: true` to ask for it, and an op that carries `held` itself is `INVALID_OP`. `Node::held` is part of a node's size (SPEC 6.8) and of `SerializeState` / `LoadState`.
- Only the holder changes it: another device's `node.move`, `node.setContent`, `node.setCapture`, `node.trash` or `tab.close` of a held tab is `NOT_OWNER`, whatever the command's `minReaderVersion`.
  `tab.close` removes the tab with no tombstone; `tab.forget` drops every held tab of one device. A move to a Space, folder or Favorites makes the same node a pin (Cmd+D), so the id never appears twice.
  A command may not make a node under an id it has just removed with `tab.close` or `tab.forget` (`REMOVED_IN_COMMAND`, a no-op, noted): with that, the tree before and after a command says without doubt
  what the command made, removed or left (the history of the purge reads it so, `desktop.cc` `ReadCommand`). A later command may use the id.
- Per device at most `kHeldPerSpace` (200) tabs in one Space, `kHeldPerDevice` (500) in all and `kHeldBytesPerDevice` (256 KiB) of node size; an op past one is `OPEN_TABS_FULL`, checked before `STATE_FULL`.
- The `devices` collection holds each device's label `{name, platform?}`; only a device writes its own key (`NOT_OWNER`), and any member may delete one.
- `RequiredReaderVersion` is 4 for `hold`, `tab.close`, `tab.forget` and any op on `devices`, and `RequiredStateReaderVersion` is 4 for a state with a `held` node or a `devices` collection (a label, or the key alone), so sealing raises both (a snapshot that
  understates it is `BAD_SNAPSHOT`). Inside a command marked below 4 they are what a version-3 reader makes of them: `INVALID_OP` for `hold` and a `devices` op, `UNKNOWN_OP` for `tab.close` and `tab.forget`.
- The publisher plans this computer's open tabs (`PublishSnapshot::open_tabs`; one `node.create` with `hold`, `node.move`, `node.setContent` or `tab.close` for each change, never a `node.trash`; the label under `devices/<device>`; at most 200 per Space, 500 in all, 256 KiB), turning sharing off or revoking a device sends `tab.forget` once (`ForgetDeviceCommand`), and a pin that another computer unpinned is unpinned here too (`ApplyAction::Kind::kUnpin`, `ApplyOptions::device`). With `open_tabs` off every plan is byte for byte what it was before (`OpenTabsSharingOffIsToday`). The owner decided on 2026-12-09 that there is no reader-version gate and no rollout switch for old phones. `docs/desktop-open-tabs-handoff.md` has the plan and what is built.
  `HubNodes` (`publisher.h`) reads `held.device` and `held.at` of each node the Hub reports, for those tasks.
- A deleted Profile's purge and open tabs (`desktop.cc` "history", `publisher.cc` `PlanPurge`): another device's open tab found inside what is purged is never moved, trashed or closed by the purge
  (each would be `NOT_OWNER`): while a device that is an active member holds a tab under a Space of the Profile, the purge **waits** (`IN_USE`, naming the device and the tab) until the holder moves
  or closes it, because purging the Space would tombstone the tab and the holder's next write of it would be refused; a revoked (or no longer active) holder blocks nothing and its tabs go with the
  Space. The purge reads membership (`devices`) and the history at **one journal head**, and holds the look (`CHANGED`) when they differ; `devices` lists the members **the Hub has journaled** at the head it
  reports (not the replica's, which can be behind after a failed write to this computer's own store). The history carries each node's holder (and this desktop's device id), the origin of each held tab and
  the files each node has named. The history is what the reducer itself reports (`ApplyObserver`, model.h: each node an accepted op or the split normalization changed, with its resulting place; never the ops, never a replay): a node
  that left the tree keeps nothing under its id (a tab closed by its own device, `tab.close` or `tab.forget`), a node put into the Trash was last live in the Profile it was in just before, and a capture an open tab named at any point of a command (a tab closed in the same command included) is named for good, so refused ops, split normalization and op order cannot change it, and an id a later command uses again starts from nothing. Files are
  deleted **only as a purge names them**, as before open tabs: the saved pages of the nodes it removes, unless a node that stays names one, and never one an open tab has ever named (`heldFiles`: a durable set of
  hashes in the device store, which only grows, survives compaction and purges and holds nothing but hashes; the publisher leaves them out of the purge's file set, the desktop leaves them out of its notes and checks
  again before it deletes, so a pin that shares a page with a tab that has closed keeps it). The purge of a pin whose only other reference is an Archive entry is as before: an entry that is a node of the tree
  (`archive:<space>` of a Space that stays) names the file and keeps it; one kept on a phone alone cannot be seen.
  A purge and `compact` never delete a file because of time; the one deletion by time is the Hub's own `sweepFiles` (below). A Hub that was made by a move deletes no file in a **purge** at all (`desktop.history` `keepFiles`, written with the staged stores), because it cannot know which files earlier, now closed open tabs named; likewise a desktop Hub whose history has to start from the Hub's snapshot sets `keepFiles` there and then. The purge still removes the nodes and waits as ever, with an empty file set; the sweep reclaims what it left (30 days after nothing names it). The history's `base`, kept at each compaction, carries the `heldFiles` set and the `keepFiles` flag as they were then, so losing only their own notes loses nothing; files noted for deleting before a Hub came to keep every file are let go of, untouched, so no purge waits on them.
  **`sweepFiles`** (SPEC 8.8, issue #345) deletes a stored file once no node of the tree has named it for 30 days and it was last put that long ago. It reads the hashes the tree names from the Hub's own journal at its head, also counts a file as named if any node named it after the previous sweep's journal head (kept in the device store), keeps durable per-file notes in the Hub's store (`hub.blobs`: how long the file has been put and unnamed, as time its own sweeps observed, at most 12 hours between two sweeps, so a clock that jumps shortens nothing), and is `MOVING` while any move of the Hub is under way. `SweepFiles` (desktop.h) is the one function the browser's Hub and the dev Hub both run. The host asks for it once soon after the Hub starts and then about every 6 hours (`publisher.h`: `kFileSweepFirstSeconds`, `kFileSweepEverySeconds`; the schedule is `FileSweepClock` in the Chromium host). The TypeScript Hub has none.
  `purge` takes `{profile, head, commands, nodes, files}` and `compact` `{profile, through}` (answering `{compactedThrough, pending}`), as on `main`. The publisher's plan (`PlanPublish`) emits no op at all on
  a node the Hub says another device holds, and none that trashes or drops this computer's own open tab (`PublishSnapshot::device` tells them apart; a pin made of it again is moved out of Today and
  written like any pin).

`packages/protocol/vectors/open-tabs.json` is run by `crescent_sync_vectors` in full (scenarios, rebase, older reader, snapshots, states), with extra checks of the op rules, sealing and a random run (`test/vectors_test.cc`).

## Moving the whole Hub to Crescent Cloud and back

The records are those of `packages/protocol/src/hosting-transfer.mjs` (vectors `hosting-transfer.json`); the Hub's state machine follows
`packages/hub/sql-hosting.mjs`. `HostingMove` (`hosting_move.h`, below) makes the whole move over the network through what the host gives it; the calls under it, described first, are what it does.

A Hub keeps one authority state in its store (`hub.hosting`), changed in one transaction per step, so a crash leaves it before or after a step:

| `phase` | | writes |
| --- | --- | --- |
| none, `active` | the Hub serves | taken |
| `frozen` | it offered an upload | `MOVE_IN_PROGRESS` |
| `moved` | Crescent Cloud is the Hub | `HUB_MOVED` |
| `receiving` | a move home: files are arriving | `MOVE_IN_PROGRESS` |
| `ready` | the copy is installed and closed | `MOVE_IN_PROGRESS` |

The fence holds against every writer, the Hub's own device included; reads go on. A move id ends once, committed or refused, and repeats answer the
same. The `history` flag is written in the same transaction as a stored receipt and is never cleared: such a vault never moves directly between two
computers again (SPEC 8.9). `DesktopHub::HostedHistoryOf` answers it for any store a computer has of a vault, a replica's included.

### What the host calls

`HostingMove` is one driver for both directions, with no thread, clock or network of its own. The host gives it (`HostingMove::Config`, `HostingMoveHost`): the transport to the sync service (the one of the
hosted replica), the accounts service's `POST /api/hosted-hub/move` and the placement its `lookup` names (`HostingPlacement`), a store that holds nothing but the driver's record, the Hub or the replica and their stores, the Hub key, the published receipts, the clock,
random numbers and the free disk space. Then, one call at a time and off the UI thread:

1. `Status()` at every start of the browser. Anything but `idle` is a move to take up again, with the same stores as before, whether or not anybody is signed in.
2. `Start("upload")`, or `Start("home", choiceVersion)`.
3. `Step()`, again after `nextDelayMs`, until the state is `done`, `cancelled` or `failed`. Then `Clear()`.

**Signed out, or another account.** The host still opens the driver (empty `account` and `installation` when nobody is signed in), gives it the Hub or the replica and calls `Step()`, and makes a new driver
when the account changes. Only `Start` needs an account. Such a driver asks the accounts service nothing and takes the move no further, but asks the sync service what became of it and applies what is proven,
so a Hub is not left frozen, or a copy half received, for a move that was closed meanwhile. Telling the accounts service waits (problem `account`).

Every booking and every cancel of a move name that placement (`relationship` and `sequence`). The driver asks for it once, before it books, keeps it with the move and repeats it; a new move asks again.

An upload also shows that the account founded the vault, which the accounts service needs for a vault it never hosted: the founding record and a claim signed by the key the Hub serves under
(`HostedClaimBytes`), and, for a Hub that took over from another computer, the chain and the moves between computers that lead from the founder's key to that one. A service that cannot tell so ends the move as
`failed` with `notFounder`. A Hub keeps at most 64 of those moves; once the first of them is gone this cannot be shown.

A cancel names all that a booking would, because the booking may have been lost on its way and the accounts service still has to close the move. For a move home that includes the member's proof; a computer that
was removed from the vault can sign none, and a proof that is refused means there is no booking to close. A cancel refused as `move_conflict` waits, and asks for the placement again.

`Cancel()` while `canCancel`, `Retry()` when the person tries again, `KitSaved()` once they saved the Recovery Kit that the `kit` state shows. `hosting_move.h` lists the states and the problem codes. While a
move is not over, its problem is what it waits for, and it goes on by itself once that is gone (space freed, the right account signed in, the browser updated).

When `applied` turns true the vault is at the other place and this computer's stores for it are complete: after an upload open the replica on the store given for `EmptyReplicaStore`; after a move home open
`DesktopHub` on the stores given for `EmptyDeviceStore` and `HomeStores`, with the key given to `KeepHubKey`. Keep the old Hub opened (upload) or the old replica opened (move home) for the driver until the
state is `done`, after a restart too: the two services are still to be told, with its key.

**Upload** (this computer's Hub is the source; `DesktopHub::Call`, with `destination` = the transport key of Crescent Cloud's hosting generation):

1. `hostingUploadIntent {moveId, destination}` → `{intent, membership, checkpoint, files}`. It stores the checkpoint at the head first; nothing is fenced. Send it to the preflight.
2. When the preflight answers ready: `hostingFreeze {intent, destination}` → `{offer}`. `NOT_READY` or `BAD_HOSTING_TRANSFER`: something waits (`reason: "membership"`, an unsent edit) or the journal moved on; start at 1 once it is done.
3. Give Crescent Cloud the offer, the files (read from the host's `BlobStore`) and the checkpoint, and ask it to activate.
4. `hostingComplete {receipt, destination}` with its receipt, or `hostingAbort {refusal, destination}` with its signed refusal. After a lost answer, ask the outcome of the move id and use what it proves: nothing else unfreezes the Hub.
5. `DesktopReplica::StageFromUpload` into new replica stores, then open the replica. Keep the Hub store: a move home follows from the receipt in it.

After a crash, `hostingStatus` says where the Hub is. Frozen: `hostingUploadCopy` returns the offer with everything it commits to, so go on at 3.
Moved: go on at 5. Staging that did not finish is thrown away and done again.

**Move home** (the destination; `PersistentHub::Hosting` on the kept Hub store, or an empty one on a new computer, then `Hub`'s calls):

1. `HostingFollow`, as often as needed, when the vault has moved between other Hubs since this one held it (at most 64 new receipts a call).
2. `HostingReceive`, with the chain and position the replica holds (`DesktopReplica::Hosted("held")`), `hub_move_attempt` set while this computer takes
   over from another one. While this Hub is `receiving` or `ready`, the host starts no such take-over. `HostingStage` the files; Crescent Cloud serves on.
3. Book the move at the accounts service (its prepare). Only then `Hosted("homeIntent", {moveId, previous, files})` → `{intent, membership, checkpoint}`:
   the replica pulls to the head, stores a checkpoint there and signs. While the plan has lapsed, Crescent Cloud takes that checkpoint only from the member of
   a booked move. Pause Crescent Cloud with the intent. A vault that moved on first is refused there: ask again.

   `previous` is where the vault's receipt chain stands: the index and `HostingTransferHash` of the receipt it last moved by, as Crescent Cloud's hosting
   status gives it. A vault made at Crescent Cloud that never moved has none: `{index: 0, hash: <64 zeros>}`. The same goes to `HostingReceive`.
4. `HostingStage` what is new, then `HostingReady` → `ready`: the copy is installed, and nothing can be written to it.
5. Switch at Crescent Cloud, then `HostingOpen` with the receipt.
6. `DesktopHub::StageFromHosted` into a new device store, then `DesktopHub::Open` on it and the Hub store.

After a crash, `HostingStatus` says where the Hub is. `receiving`: stage the files again (those that are there are kept) and go on; until `ready` the Hub
keeps no intent, so the host saves the whole answer of `homeIntent` before it pauses Crescent Cloud, which stores no new checkpoint while paused. `ready`:
the state has the `intent` and the `ready` to switch with. `active`: go on at 6.

`HostingDiscard` drops what was received. An installed copy goes only on Crescent Cloud's signed refusal of the move, or on a verified receipt chain
that goes on from the move's position with another move and ends at another Hub.

**The two kinds of move.** An upload is refused while a move to another computer may have been offered; a preparation gives way at the freeze. The
`begin`, `freeze` and `abort` of `/v2/hub/move/*` answer `NOT_READY` with `reason: "hosted"` once the vault has hosted history, and `begin` and
`freeze` answer `MOVE_IN_PROGRESS` while a hosted move keeps the Hub. `moveStatus` tells the host what its own half needs: `offerMayHaveBeenSent` (only the account service ends such a move),
`hostedHistory` (nothing is signed or offered) and `hosting` (the fence).

**Following a library that moved.** Another computer, or a phone, finds where the vault went only from its published receipts, verified from the Hub key it pinned (`FollowHostingPin`, `hosting_transfer.h`):
each is signed by both ends and by the member who moved it, under a membership chain that extends the one the device knows, up to a journal head no lower than it has read. `DesktopReplica::FollowHosting`
(receipts, membership, realm, and the address of the new computer when it went to one) points a Mac at the new place; `crescent_core_accept_hosting_move` does the same for a phone. Queued edits stay queued
and are sent once. A write refused because the Hub is fenced for a move (`MOVE_IN_PROGRESS`) waits and is tried again; a `HUB_MOVED` answer stops the replica with that reason until the host follows.

The host gets the two inputs, and finds the new computer. The **receipts** come from the accounts service. The **chain** is first the one the device knows: pass an empty array. A device added before the move
that this one never heard of makes that chain too short (`BAD_HOSTING_TRANSFER`); then ask the place the last receipt names for its chain, `GET /v2/handover` (`DesktopReplica::ChainAt` on a Mac), and follow
with that. The chain proves itself, record by record; the answer's signature cannot be checked against the old pin, and is not.

## Reporting the hosted vault's sweep

Crescent Cloud cannot read what names its files, so a member tells it which stored files nothing names (SPEC 8.8; `sweep_report.h`). A hosted `DesktopReplica` keeps the record this needs: the core hands it the
nodes each journal entry creates or changes (`EntryRecord` in `core.h`) and has it saved in the transaction that saves the cursor, and `Hosted("sweep")` does one round and says when to run the next. The record is
complete from the cursor it started at, and starts again whenever the cursor moved over entries it was not told of (a bootstrap, a restore, another journal, a version that kept none): the round then watches the
sweep stay due for 18 hours before it reports `touchedAll`. A host that keeps sealed files sets `Config::files`, and a named file the service lost is put back; the browser keeps none. Phones keep no record and
report nothing.

## Build and test

```
npm run test:sync     # cmake -S native/core/sync -B build/sync -G Ninja, build, ctest
```

or from the repository root with `-DCRESCENT_CORE_ONLY=ON`. Without OpenSSL 3 the library and the header test build and the rest is skipped; on Windows
only the library and the header test are built. `crescent_sync_vectors` runs every file in `packages/protocol/vectors` (the Node reference runs the same files
with `npm run test:protocol`); the other tests drive the core, the Hub and the transport.

## Notes for the Swift package

Compile the files in `sources.txt` (not `test/` or `tools/`), include path = the repository root, C++20. Call the C interface in `crescent_sync.h`; nothing
in the public surface is a raw pointer into the core's memory. Every call that returns JSON fills a `crescent_buffer` you free with `crescent_buffer_free`.

## In the browser build

`chromium/crescent/BUILD.gn` builds this directory with Chromium's toolchain: `//crescent:sync_core` (the files in `sources.txt`), `//crescent:sync_crypto` (the BoringSSL
table) and the tests as `//crescent:sync_core_smokes`. `python3 tools/chromium-sync-core-smoke.py` builds and runs them (it needs the pinned Chromium checkout and
about 100 MB of build output; Chromium itself must already be built). The targets turn exceptions on and Chromium's style plugins off, because the core reports
refusals by throwing `ProtocolError` and catching it at the C interface; nothing of Chromium's is on the stack between the two.

The browser's own parts of the Hub host are Chromium-style code next to them: `sync_sqlite_store` (a `crescent_store` on Chromium's SQLite) and `sync_http_host` (the Hub's
request handler served over Chromium's sockets: strict HTTP/1.1, the body limits of SPEC 10 checked before a body is read, deadlines, a connection cap, held requests).
`test/e2e_test.cc` takes its desktop (`E2eStore`, `E2eServer`) from `test/e2e_host.h`, or from the header named by `CRESCENT_E2E_HOST`: the browser build runs the same scenarios
with the desktop on those two parts (`sync_host_e2e_smoke`).

`desktop.h` (`DesktopHub`) is the desktop's half in one object (not in `sources.txt`, which the iOS package reads: it is in `desktop_sources.txt`): the device core, the Hub's journal and the request
handler on the host's crypto and two stores, with `Open` (found or reopen, finish what a crash interrupted), `Handle` (the listener's handler) and `Call` (the person's actions as JSON).
The browser's `SyncHubService` wraps it with SQLite files, sealed keys and a listener; `test/desktop_test.cc` drives it with a fake phone and no sockets.

`publisher.h` (also in `desktop_sources.txt`) turns what the browser has (profiles, Spaces, folders, pins) against what the Hub was last told into the commands that bring the Hub's tree
up to date (`PlanPublish`); the host collects the snapshot, applies the commands with `DesktopHub::Call("command")` and keeps `Published` between runs. `test/publisher_test.cc` uses the Hub as
the oracle: after every plan the Hub's tree is the snapshot (`HubParents` gives the plan the Hub's own parents, so a phone's moves and trashes are respected).

`apply.h` (also in `desktop_sources.txt`) is the other way: what a phone changed in the Hub's tree, against what the browser last told it, as the changes for the browser to make (`PlanApply`:
make, move, rename, readdress, remove and reorder pins, folders and Spaces). Group by group (a node's place, its name, its address and title) the browser takes the Hub's when the browser has not
changed that group since it last published; when both changed it, the browser's stands and the publisher sends it. A Space or Profile a phone deleted is kept (v1) and the Hub gets it back; a
folder is removed only with everything in it. The host makes the changes and keeps `RecordTextAfterApply`, giving it what the browser has right after making them (read in the same turn, so that nothing the person does comes between), so the publisher then has nothing to send; what the browser cannot hold of a taken group (a theme, an icon it has no picture for, its own spelling of an address) stays as the phone has it (the record keeps the browser's form, `Published::Entry::seen_*`, and the publisher sends only the fields the browser changes). `test/apply_test.cc` (`sync_apply_smoke`)
uses the Hub as the oracle with a model browser: after a phone's random commands, the browser's random changes and random failures, applying and then publishing leaves the Hub's live tree
equal to the browser's, and a round where only the phone changed things sends nothing back (`CRESCENT_APPLY_SEEDS=N` runs N more random seeds).

A pin's content is replaced whole (SPEC 6.1), and its page and its snooze are changed apart: `PlanPublish` sends whichever the browser did not change as the Hub has it, so a rename on
the computer keeps a phone's snooze (`PublishNode::snooze`, `ApplyAction::snooze`). A deleted Profile loses its text in the record at once (`ForgetDeletedProfile`; a deletion called off is taken back with `UnmarkDeletedProfile`) and is purged from the
Hub later (`PurgeNow`: 30 days in the Trash, then once every paired phone has read past that and been in touch since). The purge takes nothing that may be a kept Profile's, compacts
the journal past itself (the desktop's `history`, `purge` and `compact` actions; no protocol change) and leaves the ids as tombstones. What the browser calls and passes in:
`docs/plans/profile-delete-and-snooze-integration.md`.

`theme_sync.h` (also in `desktop_sources.txt`) is opt-in theme sync (SPEC 6.11): the records a theme folder travels as, the plan that brings one computer's theme folders and the vault's records together
(`PlanThemeSync`, with no file I/O: the host reads the folders, writes them and keeps the base), and which `settings` ops a joined computer may send (`ThemeOpsAllowed`, used by `DesktopReplica`'s guard). Both
`DesktopHub` and `DesktopReplica` answer `themeRecords` with the view's theme records alone. It uses the config core (`native/core/config`) to check ids and that a theme's files parse, so this library links it
(`../config/library.cmake` when the sync core is built on its own). `test/theme_sync_test.cc` (`sync_theme_smoke`) holds the plan's rules; `test/two_desktop_test.cc` runs two computers' folders around a real Hub.

`record_sync.h` and `record_host.h` (also in `desktop_sources.txt`) hold everything in `theme_sync` and `theme_host` that does not know what a theme is: the records, the plan, the base, the marker, the memory, the passes, the
quiet time, the retries and the standings, for a kind of record described as plain data (`RecordKind`: collection, prefix, actor, limits, which ids may travel, why a payload cannot). The theme names keep their
signatures as thin calls into it (`ThemeRecordKind()` is the theme kind); a second kind needs only its own `RecordKind` and the code that makes a payload of what it keeps. `test/record_sync_test.cc` (`crescent_sync_record`,
`sync_record_smoke`) runs the plan's table over a made-up kind (`zz.` rows in the `routes` collection with tiny limits), checks the root marker's rules
(absent, another folder, an older generation; an unreadable marker plans nothing and forgets nothing), and holds `test/theme-memory.golden.json`, the bytes `WriteThemeMemory` has always written. (PR 4 compared the theme
names with a copy of the code from before the lift on 20,000 seeded inputs; PR 5 deleted the copy and the comparison.)

`entry_sync.h` (also in `desktop_sources.txt`) is the pure half of entry sync (design: `docs/plans/v0.2/entry-sync.md`): one setting, rule, command or menu node travels as one row, `cfg.<kind>.<id>` in `settings`. It holds the
two shapes of a row and their sizes (`EntryRow`, `EntryDeletionRow`, `EntryFits`), the keys that are known (`ParseEntryKey`; of the settings only the nine of `SyncedSettings`), the one command a joined computer may send
(`EntryOpsAllowed`: exactly one put), what a widget, a mode and a command may hold to travel (`EntryMayTravel`, which the reader of a row, that guard and the planner all ask), a planner of its own (`PlanEntries`) and the notes a computer keeps (`WriteEntryNotes`, `ReadEntryNotes`: a later format and damaged notes are told apart and never taken for empty
ones). The planner decides nothing by the clock: two different edits, an edit against a deletion, and an entry that is gone from its file are questions, and an answer holds for exactly the two versions and the write of the row it was given for.
A kind may ask first (`EntryAsksFirst`, so far commands): what another computer added or changed is then a question of its own (`Question::kArrived`) and is not taken without an answer. What the person left is in the notes (`EntryNote::left`, here and record), and is not asked again while both are the same. That is looked at first, before what the row's history says.
What became of a command is read from the rows (`EntrySent`), since its answer can be lost and a full vault drops it. That the vault is full is only said where the entry does not fit now; with room the command is sent again. Each command is an attempt with a name of its own (`NoteEntrySend` gives it), and an answer or a `waiting` counts
only for that one. The notes have an id and a count; the caller keeps both elsewhere (`EntryCheckpoint`), and `CheckEntryNotes` takes missing or older notes for lost ones: every difference is then asked. What is not filled in of
an `EntryRecord` (`seq`, `waiting`, `unseen` or `seen`) is unknown, and is asked. `test/entry_sync_test.cc` (`crescent_sync_entry`,
`sync_entry_smoke`) runs the table of every here, base and record, the notes, and a seeded simulation: two or three computers, one of an older build, with a Hub that is away, refuses or drops, a state that grows and is full, commands that cross, rows that go back
to an old value with a new number, answers that are late, come twice or never, notes that are lost or old, and a crash at every step. It keeps a list of every text a person saved: each has to be in the file, beside it with notes that name it, set aside, or replaced by the person. Not in it: a
power failure, the flushes, how long copies are kept, and which folder it is. It takes the number of runs, and then one seed; `CRESCENT_TRACE=1` prints what a seed does.
The same simulation then runs over the real `entryRecords` and `entryCommand` (`real <seed>` runs one): the model of the transport runs beside it, is told of each request that arrived, and must agree with everything the replica says.

`entry_rows.h` (also in `desktop_sources.txt`) is the replica's half: two actions of `DesktopHub` and `DesktopReplica`. Only `entry_host.h` asks for them, and a test holds that (`tests/entry_sync_callers_test.py`).
- `entryRecords` (optional `"vault"`) answers every row this build knows, as the Hub's journal has it: `kind`, `version`, `value`, `bytes` (as the state counts the row, with its own scope), `seq` (the journal number of its last write), `waiting` (the name of the attempt of this computer's
  command for it that is not back; `""` for none, `"?"` when the name was not kept), and `unseen`, which is `[]`: every writer had seen what was there. That is said of a new row only when `from` is 0 and the key never had one. When that is not so, or not known, it has `seen` in place of it: the versions that are known to have
  been seen by the writer of the row of now, or by those before them. One write that had not seen its predecessor empties `seen`: what was seen before it proves nothing. `takenBack` lists the keys whose last command was taken back (below). `other` lists the `cfg.` keys this build does not know, and `entryBytes`, `stateBytes` and `stateBudget` are the sizes. `ReadEntryRecords` reads the answer.
- `entryCommand` (`{"vault","attempt","command","over","overSeq"}`, made by `EntryCommandArguments`) pulls, checks, makes one command and syncs. It refuses with `BAD_ARGS`, `WRONG_VAULT`, `UNSAFE_OP` (also for a setting whose value the reader of settings.toml refuses), `NOT_LINKED`, `NOT_CONNECTED`, `QUEUE_BUSY`,
  `STALE_RECORD` (the row is another version, or the same version under another number, or cannot be used here) or `VAULT_FULL`. `CallTextWhile` takes a callback that is asked after the pull, right before the command is made: when the caller does not want it any more, none is, and the answer is `NOT_WANTED`. It is asked once more after the second pull, on the Hub's own computer too (`EntryRows::HoldTo`). A no there is final in this process: when it cannot be saved the answer is `waiting`, nothing is sent, and each later sync tries to take the command back first. Else it answers `"state":"confirmed"` or `"waiting"`. `ReadEntryCommandAnswer` says whether the command was made; after any other error that is not known.
- The guard of a joined computer (`PushRefusal`) lets such a command out of the queue only when its attempt was kept and it is to the letter what `entryCommand` makes. `command` refuses every op on a `cfg.` row, on the Hub's own computer too.
- **A command that waits is looked at again** after each pull that reached the head, right before the queue is sent (`DeviceCore::SettleOutbox`, called by `HubClient::Sync` and `HubServer::Sync`; `RowWatch::Instead` decides). When its row was written since, cannot be
  read any more (for a setting: also when the reader of settings.toml refuses the row's value or the command's) or has no room, when `entryCommand` did not make it, or when it makes a new row and a snapshot has hidden what was there since, it is sealed again under its own `deviceSeq` and id as a command with no effect (`EntryTakenBack`: the deletion of a theme's tenth part, which no theme has). The queue behind it goes on. `HubServer::Sync`, which
  sends before it pulls, sends such a command only after the pull, and a Hub's computer that cannot read its journal to the head holds it. A core without a `RowWatch` does none of this.
- What a stored state does not hold is kept beside it, in the same transaction (`RowWatch` in `core.h`, `core.state` / `rows`): per row the number, the device of the last write and at most 8 versions, for at most 8192 rows, the name and the key of each attempt that waits, the keys taken back (at most 8192, the oldest go first), and the number of the last state that was taken without its history (`from`, always there; 0: every write since the vault began was read here). All `cfg.` rows are kept, also of a kind this build does not know. The row of a command that waits is always kept, on top of the 8192 if need be, and goes when the command does. If the text cannot be read, is of another version than 2, has no `from` or holds more than that, the stories are unknown and all else goes on.
  About 90 bytes for a row, and 67 more for each version. `core.meta` has the mark `rowsKept`. A build without a `RowWatch` writes the meta without it, and then nothing that was kept is believed: the rows get the number of the state they were loaded with, and their story is unknown.

`test/entry_rows_test.cc` (`crescent_sync_entry_rows`, `sync_entry_rows_smoke`) runs both over a real Hub with two joined computers and one that knows no entry rows (`test/entry_net.h`): every request lost before and after it arrived, a stop at each, every write to the
store failed, late and crossing commands, each answer of the Hub to the envelope in a command's place, restarts, an older build in between, a compaction, malformed rows, a full vault, and commands that something else put in the queue.
The keys, the rows, what may be sent and the command with no effect are SPEC 6.15. `crescent_sync_vectors` holds them to `vectors/entry-records.json` (`test/vectors_more.cc`).

`entry_adapter.h` (in `desktop_sources.txt`) is what one kind of entry adds: which entries a file's text holds, which values its reader takes, and how one entry is changed and no other byte. `MakeSettingsAdapter` is the one of
`settings.toml` with the nine settings; those of `rules.toml`, `commands.jsonc`, `menus.toml` and `layout.toml` are in `entry_tables.h`, and that of a mode is in `entry_modes.h` (both below). `entry_files.h` (POSIX, it links `native/core/fs`) reads such a file, writes what a plan takes through `fs::PublishFile`, and settles a write that was cut short. Before the
exchange the notes hold the intent, with the name of the file beside; `SettleEntryFile` acts on that record alone, and only in the very config folder the record names, by path and by device and number (`EntryIntentIsHere`): while that is not there, or another one is, the intent stays. The caller's order is settle, read, plan, note and save, write, all on the config folder's file sequence.
`WriteEntryFile` asks right before the exchange whether the write is still wanted, and so does `SettleEntryFile` before it exchanges. The folder's marker is renewed last (`MarkEntryFolder`): after the file and a flush, right before the notes that drop the intent. `EntryStillAsPlanned` says whether an entry still is in the file what a command for it was planned from.
`EntryWriteResult::settled == false` means that `SettleEntryFile` has to run before the next plan. No file that had the name is removed: the old one, and a save of the person's that is not in place, go to the caller's `set_aside`, which
moves them. A folder that cannot be flushed, or a volume that can neither exchange nor rename without replacing, is not written to. `ReadEntryNotesFile` and
`SaveEntryNotesFile` keep the notes. In the browser `ConfigService::ReadEntries`, `WriteEntries`, `NoteEntrySend` and `ChangeEntryNotes` (`chromium/crescent/config_entries.h`) call it, and read the notes from the disk each time. Only
`chromium/crescent/entry_sync_host.cc` calls those. `test/entry_files_test.cc` (`crescent_sync_entry_files`, `sync_entry_files_smoke`) works on real files in a temporary folder: a stop and a failure at every file call and every save.

`entry_host.h` (POSIX) is the pass itself: `EntryHost` is a state machine that gives one task at a time (ask the vault, read, write, note) and takes the answer, with the place the computer stands in at that
moment. It knows when nothing may go on (the switch, the Hub, a move, the account link), when to look again, what waits after a failure, and every text of the card. `PrepareEntryNotes` binds the notes to the vault, the
computer and the folder before a plan, `EntryMarkerHolds` says right before a base moves that it is still that folder, `EntrySendHolds` says right before each command that the file, its folder and the marker are as at the read, `EntryLastLook` says the same again for the vault, after each pull that comes before the command is made or sent (`EntryRows::HoldTo` is the second of them), and `AskReplicaForEntries` makes an early single binding again once. A press on a command counts for one plan and is saved nowhere, also one that sends the version of this computer. It is used up however that plan ends: a write that fails brings the question back with the reason, bound to both versions, the write of the row and the file (`Refuse`), and so does a write that no answer came to (`GiveUp`). The reason is forgotten when the question is closed. To leave a command is said of the two versions, and not of the write of the row. All presses are dropped when the ground goes, even for a moment (`ForgetPresses`). `CardOfEntryCommand` makes the text and the buttons of one command that waits. A pass that was begun in another place than the one
the computer stands in is given up for good (`cancelled`; `BegunElsewhere` is for a caller with frequent notices), and an answer of the person's is for one question, by its id. The browser's half,
`chromium/crescent/entry_sync_host.h`, only carries the tasks out. `test/entry_host_test.cc` (`crescent_sync_entry_host`, `sync_entry_host_smoke`) runs three computers with real files over a real Hub: the switch, both
questions, undo, stops at every task, another folder and another vault, and a seeded run of edits, answers, undos and restarts that must end with all of them equal and nothing going back and forth.

`entry_tables.h` (in `desktop_sources.txt`) has the adapters of the files whose entries are tables. `MakeRulesAdapter`: one `cfg.rule.<id>` for each `[rule.<id>]`. `MakeMenusAdapter`: one `cfg.menu.<path>` for each node of
`menus.toml`, with its own fields alone; a table inside it is a node of its own. Both use the files' own readers to find what holds an entry back, `program_check.h` for a command that can start a program, `secret_scan.h` for a
text that looks like a secret, and `SetTable` and `RemoveTable` to change one table and no other byte. `MakeLayoutAdapter`: one `cfg.panel.<id>` and one `cfg.widget.<id>` for each table of `layout.toml`. A panel's
`open_at_start` is in no value and no record, and an edit keeps the one of this file. A widget with `exec` never travels. `MakeCommandsAdapter`: one `cfg.cmd.<id>` for each entry of `commands.jsonc`, judged alone with
the rules of shared files (`config/command_alone.h`). One that never travels stays under the planner's rule for what is this computer's own (`OwnFor`): it is never sent, replaced, removed or asked about. It is made with the paths of the home folder. Without them no command leaves, but one can still be added: what holds an entry from being sent (`EntryHeldFromSending`) does not hold the trial of a write. A menus adapter is made with the commands of the moment (`EntryCommands`), so make one for each look. `Takes` refuses a
record for good only for what no `commands.jsonc` could mend. The rest is found by the trial of the new text and holds the change until it is mended.
`test/entry_tables_test.cc` (`crescent_sync_entry_tables`, `sync_entry_tables_smoke`) has each refusal and random files, compared with a second reader of the lines.

`entry_modes.h` (POSIX) is `modes/`: one `cfg.mode.<id>` for each `modes/<id>.toml`, whose value is the whole file. To `EntryHost` all modes are one file with the name `modes`; inside, each has its own read, write, copy and intent
(under its path, `modes/focus.toml`), so one that cannot be read or written holds itself only. A mode travels only when every part of it may (`EntryMayTravel`) and its reader leaves nothing out, so none can hold a program. When a mode goes,
its file goes: `RemoveEntryFile` takes it away under an intent without a new text, and `SettleEntryFile` gives a save that came in between its name back. A `modes/` that is missing after this computer had modes says nothing about them, and all
wait. A send looks once more whether the mode is what it was, in the very folder it was read from (`ModeStillAsPlanned`). `test/entry_modes_test.cc` (`crescent_sync_entry_modes`, `sync_entry_modes_smoke`) has random files, a stop and a failure
at every step of a write and of a removal, folders that change places, and names in capital letters.

**Where a menu entry came from.** `EntryNotes::arrived` keeps, for menu nodes only, the version that sync wrote. `EntryArrived` says whether an entry still has it, and `ArrivedMenuNodes` gives the ids for the two files as they are
in use. An edit by the person ends it. It is written before the file is (with the intent), so there is no moment with the entry and without the mark. With notes that are lost, of a later format or older than the checkpoint, every node counts.

`entry_hosts.h` (POSIX) runs the passes of all the files: one `EntryHost` for each, one after another, as one pass to the browser, with one token and one view. A file that cannot be read or written ends its own pass and no
other. In one file, entries that cannot be written do not hold the others (`WritableEntrySteps`), and a group is written before what is in it. `test/entry_hosts_test.cc` (`crescent_sync_entry_hosts`, `sync_entry_hosts_smoke`)
runs two and three computers with real files over a real Hub. The files are settings, rules, commands, menus, the layout and the modes, in this order: a menu entry is judged with the command that was added right before.

`config_link.h` (also in `desktop_sources.txt`) says whose vault a computer's config folder syncs with: `JudgeConfigLink(owner, party)` (same, same account on a new vault, another account or Hub, unreadable link),
`AdoptedOwner` (the first account in use while theme sync is on, from what the theme memory says), and `PinToVault`. `DesktopHub` and `DesktopReplica` take an optional `"vault"` in the arguments of `command` and
`themeRecords` and answer `WRONG_VAULT` to another vault's, before anything is queued or answered, so a pass planned for one vault never writes to another after the pairing changed. `test/config_link_test.cc`
(`sync_config_link_smoke`) holds the rules (design: `docs/plans/v0.2/sync-phase-1.md`).

`icon_sync.h` (also in `desktop_sources.txt`) is site icon sync (SPEC 6.12): the canonical page address and the page and image keys made from it, the shape of `icon.<img>` and `iconpage.<page>` records and how they
are read (`IconRecordsFrom`), which `settings` puts a joined computer may send (`IconOpsAllowed`, used by `DesktopReplica`'s guard at queue and at send; it never allows a delete), the plan that writes only missing or
broken mappings within the limits (`PlanIconPublish`: at most 256 ops and 124 KiB per command, 2048 pages, 1024 images, 3 MiB of pictures, the state's budget) and the Hub computer's clean-up (`PlanIconCleanup`: 7 days
unreferenced, once a day, never a record of a later format). It decodes nothing: the host scales the picture, and decodes the ones it receives in a sandbox. `DesktopHub` and `DesktopReplica` answer `iconRecords`
(`{"held":true}` adds the pages the confirmed state keeps). `test/icon_sync_test.cc` (`sync_icon_smoke`) holds the plan's rules, `vectors/icon-records.json` the bytes (vectors_more.cc), and
`test/desktop_replica_test.cc` the guard in place.

## A headless desktop Hub for joint tests

Until the desktop browser hosts the Hub, `crescent_dev_hub` serves the same `HubServer` from a terminal, so a phone can pair with it and sync (POSIX, OpenSSL):

```
cmake -S native/core/sync -B build/sync -G Ninja && cmake --build build/sync --target crescent_dev_hub
build/sync/crescent_dev_hub --state ~/crescent-dev-hub            # keeps the vault, the paired devices and the device key there
build/sync/crescent_dev_hub --self-test                           # a fake phone pairs and syncs with a Hub on 127.0.0.1, puts a snapshot's file and pins it; a restart keeps everything
```

`crescent_fake_phone --url CODE [--host H --port N] --script FILE` pairs as a phone and then runs scripted steps, one command each, the way a person on a phone changes things (see the top of
`tools/fake_phone.cc`: ops that name nodes by `@space:NAME`, `@folder:NAME`, `@pin:TITLE`, `@fav`, new ids `@new:LABEL`, places `@end` and `@start`, then a wait and texts to expect in the tree).

It prints the Recovery Kit once (a new state directory), the route it listens on (the first private address of `en0`, or `--host IP`) and a pairing code
(`crescent-pair://v2?d=...`, valid ten minutes, one device), as a QR code too when `qrencode` is installed (`brew install qrencode`). It advertises
`_crescent-hub._tcp` through `dns-sd` (macOS; `--no-bonjour` turns it off). When the phone sends its request it prints the request's check number, which must
equal the one on the phone's screen; type `y` to approve or `n` to deny (or start with `--auto-approve`). Other commands: `pair` (a new code), `pin <url> [title]` (a
pin made on the desktop, in the first Space; a Profile and a Space are made first in an empty vault), `tree` (the replicated tree this desktop holds, indented),
`status` (the vault, the members and the core's status), `revoke <device id prefix>` (one active device, rotates the vault key), `quit`. Every journal entry, pairing
step and change of the desktop's tree is logged with a time. The state is one JSON file (`state.json`, written whole and renamed into place, so a crash never leaves the device's store and the Hub's out of step; if it cannot
be written the tool stops instead of acknowledging) and `device.key`, the device's private scalar: this is a test tool, not the Keychain. The Hub's files (SPEC 8.8) are in `files/`, one per hash;
`--files-limit-mb N` gives them a room of N MiB, so a phone can be shown `STORAGE_FULL`.
