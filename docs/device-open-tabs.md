# Open tabs on each device (design, 2026-12-01)

Status: **the contract and the shared cores are built; the owner decided the rollout and the desktop view on 2026-12-09 (section 9).** The contract is in
`packages/protocol/SPEC.md` 6.10 (reader version 4), with the reference reducer (`packages/protocol/src/model.mjs`), the JSON schema (`schema/common.json`)
and shared vectors (`vectors/open-tabs.json`). The desktop's C++ core now reads reader version 4 and passes every vector (2026-12-09); the desktop's publishing and
sidebar view and the iOS app are **not** changed yet: section 7 says what each must do and `docs/desktop-open-tabs-handoff.md` is the desktop's work plan.
Nothing here is deployed.

App text uses the words "computer" and "phone", never "Mac" or "device". Where this document says "device", it means the protocol's `device` (a member of the
vault), not what a person reads.

## 1. What the owner asked for

The desktop runs the Hub; the owner also uses phones.

- In the phone's tab switcher each Space shows only the tabs open **on that phone** in that Space.
- Tabs open on the **other** devices in the same Space never appear in the switcher. They appear only in the phone's Space panel, as grey (dimmed) read-only
  rows under **On your other devices**, each labelled with the device that has it. Tapping one opens that page as a **new tab on the phone**.
- Rules:
  1. Closing (swiping away) a tab on the device that opened it removes it from that device's Today and from the list the other devices show for it. It never
     closes anything on another device.
  2. A tab opened from a pin, or from a Today row that came from the Hub: closing it on the phone only unloads it there. The pin (or the row) stays for the
     other devices. Closing a tab never removes a pin.
  3. The other devices' open tabs are shown only as a list. There is no remote control of another device's tabs. (Owner, 2026-12-23, for one act: a person may **ask** that a tab be archived on the computer that has it,
     and that computer decides. SPEC 6.14, `docs/plans/all-profiles-sync.md` step 8.)

## 2. The conflict, and how it is resolved

`SPEC.md` 1 said "Not synced, ever: … per-device tab instances (closing a tab on one device never closes it on another)". DEC-SYNC-V1 (owner, 2026-11-23)
says "Today (open) tabs sync". Both hold once two different things are kept apart:

| | What it is | Synced? |
| --- | --- | --- |
| **The list entry** | "Device D has page U (title T) open in Space S", with its place in D's order and when D last changed it | **Yes**: a `tab` node under `today:S` with `held {device: D, at}`. Only D writes it. |
| **The tab itself** | The live tab on a device: its loaded page, back/forward history, scroll, form data, whether it is loaded or unloaded, and closing it | **Never** |
| **A shared Today row** | A `tab` under `today:S` without `held` (a pin unpinned the old way, an import) | Yes, as before: any device may move or trash it; opening it makes a tab on that device only |

So "Today tabs sync" means each device's **list** of open tabs is synced. Closing a tab on one device never closes or unloads a tab anywhere else. SPEC 1
now says this. Private tabs are never published.

## 3. Decision

**Reuse the existing `tab` node under `today:<space>`, with a new `held` group that the reducer writes from the envelope's `device`.**

| Piece | What it is (SPEC 6.10) |
| --- | --- |
| `node.create {…, type: "tab", parent: "today:S", hold: true}` | Publish an open tab. The reducer stores `held: {device: <envelope device>, at: <command at>}`. |
| `node.move {…, parent: "today:S", hold: true}` | A page becomes the sender's open tab: unpinning on that device (Cmd+D keeps the node id, SPEC 6.2). |
| `node.setContent` / `node.move` / `node.setCapture` / `node.trash` by the holder | Navigate, reorder, move to another Space, take a snapshot, move to the Trash. Each sets `held.at` to the command's `at`. |
| `tab.close {id}` | The holder closed it. The node is removed with **no tombstone**. |
| `tab.forget {device}` | Every open tab of one device leaves the list: a revoked or long-silent device, or a device that stops sharing. |
| `collection devices` | `{name, platform?}` under the device's own id: the label the other devices show. Only that device writes its own label. |
| `NOT_OWNER` | Another device's write to an open tab or a label: a no-op, noted. |
| `OPEN_TABS_FULL` | Past 200 open tabs in one Space, 500 in all, or 256 KiB of node size, per device. |
| `REMOVED_IN_COMMAND` | A `node.create` of an id that the same command removed with `tab.close` or `tab.forget`: a no-op, noted. A later command may use the id. |

Why this one:
- **Smallest change.** No new node type, no new container. A `tab` under Today already exists, already carries `content` and `pos`, and already turns into a
  pin by a `node.move` that keeps its id. The only new data is one group on one kind of node.
- **Cmd+D stays one move, keeping the id.** When the desktop pins its open tab, the same node becomes a pin, so on the phone the grey row turns into the pin.
  It never appears twice (vector `open-tabs-pin-and-unpin`).
- **Ownership can't be forged.** The holder is the envelope's `device`, which the Hub authenticates (SPEC 8.2) and the signature binds. An op that tries to name
  a holder (`held` in a create) is `INVALID_OP`. The reducer refuses another device's writes (`NOT_OWNER`) on every replica alike (vector `open-tabs-owner-only`).
- **Churn does not grow the state.** `tab.close` leaves no tombstone. A tombstone protects against a late replay, and here no late replay can happen: only the
  holder writes the node, its commands reach the Hub in `deviceSeq` order, and an accepted command is never re-sealed under a new counter (SPEC 3.3, 8.2).

### Options rejected

| Option | Why not |
| --- | --- |
| **A per-device list record** (a collection keyed by device and Space, holding the whole list) | Two forms of "a page in Today" (shared row nodes and list entries). Pinning one could not be a `node.move` that keeps the id. Collection values are limited to 4 KiB (SPEC 6.4), so this would need a new size class. Every change rewrites the whole Space list (bigger commands), and concurrent edits to the list are last-writer-wins on the whole list. |
| **A new node type** (`opentab`) or a **per-device container** (`open:<device>:<space>`) | Every reader must learn new placement rules. Pinning across types breaks "where a page lives decides what it is" (SPEC 6.2). A device id inside a parent reference spreads ownership into the tree's addressing. A field on the existing tab does the same job with fewer rules. |
| **The holder as a field the client writes** (in `content`, or `held` in the op) | Forgeable: a device could write rows "for" another device. The reducer takes the holder from the envelope instead. |
| **Close = `node.trash` then `node.purge`** | Every closed tab would leave a tombstone forever: about 40 bytes × every tab ever opened, against the 16 MiB state budget. `tab.close` needs none (see above). |
| **The reducer drops a revoked device's rows when it sees the `member.revoke` record** | Membership entries change no state (SPEC 7.2). Coupling the reducer to the membership chain would touch every port and the snapshot + tail = replay rule. An explicit `tab.forget`, sent by the device that signed the revocation, does the same job. |
| **A presence channel beside the journal** (the Hub keeps each device's latest sealed list, outside the journal) | New Hub calls, storage and transport for every Hub (in-browser C++, Node, Cloud), more for an offline phone to reconcile. Not needed at the expected rate (section 5). Kept as a later option if churn proves high. |
| **The device name from pairing or the membership record** | Membership records are plaintext to the Hub (and later to Crescent Cloud). A name the person sees belongs in the sealed tree, so it lives in the `devices` collection. |
| **Let any device close another's row** | That is remote control of the list (rule 3). Only `tab.forget` crosses devices, and only for cleanup (section 6). An archive request (SPEC 6.14) writes no row: the holder closes its own tab. |

## 4. Rules in short

The normative text is SPEC 6.10. The vectors are named in section 7.
- A held tab lives **directly under `today:S`**. The holder's move to another `today:S2` keeps it held. A move to a Space, folder or Favorites makes it a pin
  with no `held`. A move to the Archive, the Trash or a split under a Space makes it an ordinary page there. A move into a split under Today is refused (a
  split's tabs are shared, so a device publishes its own split's members one by one).
- **Pinning another device's open tab is refused** (`NOT_OWNER`). The phone's way to keep that page is to open it (a new phone tab) and pin its own tab, or
  "Pin" on a grey row, which creates a **new** pin with a new id. Both leave the other device's tab alone.
- **A closed tab's saved page (SPEC 6.9, 6.10, 8.8).** When a tab that has a saved copy of its page closes (`tab.close`, `tab.forget`), the file stays on the Hub: a command that names it may still be queued on a phone. It is not kept for good any more. The desktop Hub
  sweeps its files: **30 days after no node of the tree names a file** (a pin, an Archive entry or a node in the Trash all name it), and the file was last put that long ago, the Hub deletes it. A device that still has the file and whose command arrives late
  puts it back. Each phone's Archive is local to the phone and MUST keep its own copy of what it keeps (SPEC 8.8; the iOS app does not yet, see `docs/implementation-status.md`), so the Hub's copy is never the Archive's only one, and a computer's own Archive is Chromium's tab restore and holds no Hub file. A pin that shares the page with
  the closed tab keeps it as long as the pin names it.
- An older command (marked below 4) cannot use any of this. In it, `hold` is `INVALID_OP`, `tab.close` and `tab.forget` are `UNKNOWN_OP`, and a `devices` op is
  `INVALID_OP`, exactly what a version-3 reader makes of them (vector `open-tabs-in-older-commands`).

## 5. Churn, batching and journal growth

- **No command per navigation.** A device's publisher works on differences: it compares the tabs it has (its own open tabs, per Space, in order) with its own
  held rows in its view of the tree, and sends only the differences.
  - It runs at most once every **5 seconds** while tabs change (trailing edge), and at once when the app goes to the background or quits.
  - Redirect chains and in-page (hash) changes collapse into the last committed address. A title change alone waits for the next run.
  - Loading, scrolling, focus and switching tabs send nothing.
  - One run is one command: at most 256 ops and 128 KiB. A large first publish is cut into several.
- **Order.** `pos` comes from the device's own rows only (`posBetween` its own neighbours). Other devices' rows in the same `today:S` don't matter: the UI groups by
  device. When keys run out (`POS_EXHAUSTED`) the device reindexes **its own** rows only (SPEC 5).
- **Expected rate.** A heavy day of 300 navigations and 100 opens and closes gives roughly 150 commands of about 1 KB after batching.
- **The journal stays bounded** by compaction (SPEC 8.4). Compaction deletes ops up to the latest snapshot that every live device has acknowledged, and a device
  silent for 90 days stops holding it back. Requirement on the Hub host (section 7a): take a snapshot after every **500** new entries, or daily when anything
  changed, so a busy week of tabs never piles up.
- **The state stays bounded** by the per-device limits and by `tab.close` leaving no tombstone. 64 devices × 256 KiB = 16 MiB is the theoretical worst case. A
  real vault (one desktop and two phones) stays under 1 MiB, and `STATE_FULL` (SPEC 6.8) is still the last guard.

## 6. Labels, revoked and silent devices, privacy

- **The label.** Each device writes its own `devices` record: `{name, platform}`, for example `{"name":"Study Mac mini","platform":"macos"}` or
  `{"name":"iPhone","platform":"ios"}`.
  - A computer's default name is **the name its system has for it** (macOS: System Settings > General > About > Name). Owner decision 2026-12-24, which
    replaces "Computer" (2026-12-09): rows from two computers could not be told apart. It is read once, when the browser starts, so a new name is taken at the
    next start. A name typed in Settings goes before it, and "Computer" is left for a system that gives none. A phone's default is its model, or "iPhone",
    "iPad" or "Android phone" (iOS does not tell an app the phone's own name). Either can be a person's name; this label goes
    only to that person's own devices, sealed. (Apart from sync, a signed-in Mac tells the accounts service its name for the list of computers: `docs/privacy.md`.)
  - The label travels only inside sealed commands and snapshots, never in plaintext.
  - Rows whose device has no label show the platform's word ("Computer" for `macos`, `windows` or `linux`), else "Another device" on a phone and "Another computer" on a computer.
  - (The pairing request's `name`, SPEC 9.3, is seen only by the Hub's own approval prompt. It is not stored in the journal and must not be used as the label.)
- **Revoked device.** Every client hides the rows of a device that is not an active member, using the membership chain it already verifies. The device that
  signs `member.revoke` sends `tab.forget {device}` and `collection.delete devices/<device>` in the next command, so the rows also leave the state.
- **Silent device.** A device whose newest `held.at` is older than 14 days shows its rows marked "last updated <date>". After **90 days** (the dormant rule of
  SPEC 8.4) clients hide them, and any member may `tab.forget` them. A device that comes back publishes again, reusing the same ids if it likes.
- **Privacy.**
  - Never published: a private window's tabs; any page that is not `http:` or `https:` (`file:`, `data:`, `blob:`, `about:`, `chrome:`, extension pages); a user
    name or password inside an address (it is left out, as the desktop already does for pins).
  - Addresses and titles are inside the sealed envelope like pins' (SPEC 3.2). The Hub sees only sizes and timing (SPEC 13e).
  - Cookies and site storage never sync.
  - No personal browsing content is in the vectors: every address there is `example.*` or `e/…`.

## 7. What each client must do

### (a) The Hub and `packages/protocol` (this PR)

- Done (2026-12-09 added: the port to the C++ core, which `ios/` compiles too): SPEC 1, 6.1–6.4, 6.7, 6.8, 6.10, 12 and 14. Reader version 4 (`READER_VERSION`), the reducer rules, `requiredReaderVersion` /
  `requiredStateReaderVersion` (sealing raises a command or a snapshot to 4), snapshot-state validation (where `held` may be, the limits, the label's shape),
  the schema (`hold`, `tab.close`, `tab.forget`, `devices`, `$defs/held`, `$defs/device_record`), the vectors `open-tabs.json` and `test/open-tabs.test.mjs`.
- The Hub itself needs **no change**: it never opens commands. A version-4 envelope is stored like any other.
- To do in the Hub hosts (`packages/hub`, the in-browser host): the snapshot cadence of section 5, if not already there.

### (b) The desktop: C++ core (`native/core/sync`) and the browser

Core (`model.*`, `apply.*`, `publisher.*`, `core.cc`):
- **Done 2026-12-09 (`feat/open-tabs-core`):** `kReaderVersion` = 4; `Node::held`; `HubNodes` reads `held.device` and `held.at`; `crescent_sync_vectors` runs every part of
  `open-tabs.json`. **Done 2026-12-09 (`feat/open-tabs-publish`):** the publisher, the apply side (a pin another computer unpins is unpinned here too, `kUnpin`), `tab.forget` on
  revoke and when sharing is turned off, the Hub's snapshot cadence, the browser's collector and Settings (a switch, on by default, and "This computer's name"); built on the Hub
  computer only (a joined computer's replica refuses tab operations). The view of other computers' tabs (task 8) is not built; `docs/desktop-open-tabs-handoff.md` has the tasks.
- (The original list:) `kReaderVersion` = 4. Port the reducer rules of SPEC 6.10, `CheckOpShape` for `hold`, `tab.close`, `tab.forget` and `devices`, the required-version
  functions and snapshot-state validation. **Must pass** every part of `vectors/open-tabs.json`: all `scenarios` (in the format of `reducer.json`), `rebase`,
  `olderReader`, `snapshots`, `states`. All other vector files are unchanged and must still pass.
- `publisher.*`: publish each Profile's open Today tabs per Space as described in section 5. The publisher has a 5-second debounce, works on differences against its own held rows,
  and sends `tab.close` for a closed tab. It writes the device's `devices` label. It skips private windows, non-http(s) pages and credentials. It respects
  the limits (most recently used first). It sends Cmd+D pin/unpin as moves (unpin with `hold: true`). Its splits in Today are published as their members.
- `apply.*`: never turn another device's held tab into a local tab. Show it only in the list. Ignore its own held rows when they come back from the Hub.
  The desktop already has those tabs. **Decided 2026-12-09:** when another device unpins a pin that came from this computer (the Hub moves the same node to that
  device's held row under Today), this computer's pin also turns into an open tab: it leaves Pinned and the page stays open in Today; it is then published as this
  computer's own open tab **under a new id owned by this computer**. **Amended 2026-12-10 ("Only where it's open"):** only a computer that has the pin's page loaded keeps it; a computer that
  has only unopened placeholders of the pin (never loaded, or unloaded) just loses the pin: they close and nothing opens. It never moves the other device's node (any op on it is `NOT_OWNER`): it unpins locally and forgets
  the old id's record entry without sending anything for it.
- After it signs a `member.revoke`: send `tab.forget` and delete the label for the revoked device.

Browser UI (decided 2026-12-09): show other computers' and phones' open tabs read-only in a collapsed **"On your other computers"** section under Today in each Space's
sidebar, grey rows grouped by computer; clicking a row opens that page here as a new local tab. (**Written 2026-12-09, `feat/open-tabs-view`, not built in Chromium:** the read function
`OtherDevicesTabs`, the policy and its smoke, and the section; see `docs/implementation-status.md`.) Add a Settings row for this computer's name (default "Computer"; since 2026-12-24 the system's name)
and a switch that turns sharing off (on by default).

Tests to add (C++): the vector runner for `open-tabs.json`; publisher tests for debounce/batching, no private or non-http tabs, closing → `tab.close`,
pin/unpin of an open tab → one move with the same id (and `hold` on unpin), the limits, revoke → `tab.forget`; an apply test that another device's held tab
never becomes a local tab.

### (c) iOS (`ios/Packages/CrescentCore`, `ios/CrescentMobile/Sync/*`)

- The core is the C++ one: picking up (b) gives reader version 4 and the vectors. `VectorTests.swift` must also run `open-tabs.json`.
- `SyncBridge` / `TreePlanner`: publish the phone's own open tabs per Space as held tabs (create with `hold: true`, `tab.close` when the person swipes one away).
  Batch as in section 5, and flush on going to the background. The phone's unpin becomes a move with `hold: true`.
  - A tab opened **from a pin**, or from a **shared Today row** (no `held`), is not published as a new open tab. Swiping it away only unloads it on the phone
    (rule 2).
  - Never publish private tabs.
- Its own rows coming back (`held.device` = this phone): ignore them. They are the phone's own tabs, already in the switcher; never create a second tab for one.
- Other devices' rows: never in the switcher. Show them in the Space panel under **On your other devices**, grey, read-only, grouped by device with its label,
  in that device's `pos` order, with "last updated" for a silent device.
  - Tapping a row opens a **new** phone tab (new id, published as the phone's own).
  - A row's menu may offer Copy Link and Pin (a new pin with a new id). It offers no close, move or rename.
  - Hide the rows of a device that is not an active member.
- Settings: "This iPhone's name" (default "iPhone"), matching the Arc-style Settings page.
- Tests: the vectors; planner tests (create/close/batch, own echo ignored, grey rows never in the switcher, opening a row makes a new tab, a pinned tab from
  the desktop turns its grey row into the pin without a duplicate, private tabs never published); a UI test of the Space panel section.

### Shared vectors every port must pass

`vectors/open-tabs.json`:
- `scenarios`: `open-tabs-publish-and-close`, `open-tabs-owner-only` (forged device), `open-tabs-refusals`, `open-tabs-count-limits`,
  `open-tabs-byte-limit`, `open-tabs-pin-and-unpin`, `open-tabs-forget`, `open-tabs-in-older-commands` (the older-command case),
  `open-tabs-split-destinations` (a split's own place decides; a `hold` is judged before the split's room), `open-tabs-snapshot-plus-tail`.
- `rebase` (`phone-publishes-and-sees-the-echo`).
- `olderReader` (a version-3 reader stops with `UPDATE_REQUIRED`; a version-4 reader applies).
- `snapshots` (`raised` says 4; `understated` is `BAD_SNAPSHOT`; `emptyDevices` is the same for a state with an empty `devices` collection, which needs 4 as the key alone is what a version-3 reader cannot take).
- `states` (valid and invalid snapshot states).

## 8. Compatibility

| Writer | Reader | What happens |
| --- | --- | --- |
| version 4 (publishes open tabs) | version 3 (an older phone build) | The reader stops at the first version-4 command (`UPDATE_REQUIRED`, SPEC 3). It keeps everything before it, applies nothing from there on, acknowledges nothing past it, shows "update needed", and its own outbox keeps queueing. It never crashes or corrupts. A snapshot with open tabs says 4, so a version-3 reader will not install it (bootstrap or restore: `UPDATE_REQUIRED`). **Decided 2026-12-09: no gate.** The owner: "dont worry about the older iphone app. no one uses it yet in prod". The desktop does not wait for, check or switch on anything for old phones. |
| version 3 | version 4 | Everything applies as before. Its Today rows are shared rows (no `held`). A version-3 device cannot write `hold`, `tab.close` or labels. Its unpin is a shared row. |
| version 4, command marked 3 with `hold` / `tab.close` / `devices` (a bug or a forgery) | version 3 or 4 | Both apply the same thing: `INVALID_OP` / `UNKNOWN_OP` (vector `open-tabs-in-older-commands`). |
| any | the Hub (any version) | No change: the Hub stores envelopes it cannot read. Its limits (`TOO_LARGE`, 128 KiB a command) apply as before. |
| existing vaults | | Nothing to migrate. Existing Today tabs stay shared rows. A version-4 device begins by publishing its own open tabs as new held tabs. |

## 9. Questions for the owner, and what was decided (2026-12-09)

1. **Rollout.** A phone that has not updated stops syncing (shows "update needed") as soon as the desktop publishes its first open tab. **Decided: acceptable; no
   reader-version gate and no rollout switch.** The owner: "dont worry about the older iphone app. no one uses it yet in prod". Sharing open tabs is on; a Settings
   switch may let a person turn it off (on by default).
2. **The desktop's view of phone tabs.** **Decided: yes.** A collapsed **"On your other computers"** section under Today in each Space's sidebar, with grey read-only
   rows grouped by computer; clicking a row opens that page here.
3. **Limits.** Are 200 open tabs per Space, 500 per device and the 90-day hide for a silent device right? Arc users with very large Today lists would see only
   their most recent 200 per Space on the other devices. **Still open.**
4. **When another device unpins a pin that came from this computer.** **Decided:** this computer's pin also turns into an open tab: it leaves Pinned and the page
   stays open in Today. **Amended 2026-12-10 ("Only where it's open"):** only where the page is loaded; a computer with only placeholders of the pin just loses it.
5. **The label's default word.** **Decided:** the kind, in the app's words: "Computer" for a computer (never "Mac" or "device"); the platform field is kept.
