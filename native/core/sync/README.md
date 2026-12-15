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
