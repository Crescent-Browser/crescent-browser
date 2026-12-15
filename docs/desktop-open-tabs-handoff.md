# Desktop handoff: publishing each device's open tabs (2026-12-02, updated 2026-12-09)

Status: **a work plan for the agent that builds Crescent Browser on the desktop.** The contract is `packages/protocol/SPEC.md` 6.10 (reader version 4), the
design is [`docs/device-open-tabs.md`](device-open-tabs.md), and the shared vectors are `packages/protocol/vectors/open-tabs.json`.

**2026-12-09: task 1 is done** in one branch, `feat/open-tabs-core`: the protocol (the former #217), the port of reader version 4 to the C++ core (the former #220) and
this plan (the former #219), brought onto the main of that day. **2026-12-09, branch `feat/open-tabs-publish`: tasks 2, 3, 5, 6 and 7 are built** (this computer publishes
its open Today tabs; the pin another computer unpins becomes an open tab here; the sharing switch and the name; the Hub's snapshot cadence), and the core half of task 4
(`OpenTabsAcrossDevices` in `test/e2e_test.cc`; `crescent_fake_phone` can name a tab, `@tab:TITLE`; the `dev_hub` commands were not added). Task 8 (the sidebar view) is another branch.
Found while building task 7: `DesktopHub::Call` already had a `compact` action (the purge's, `{"profile","through"}`); it now also takes no `profile`, which is what the browser's cadence sends. Statements below that say "found" were checked on the branch of
2026-12-02; the files `model.{h,cc}`, `publisher.{h,cc}` and the vector runner now do what task 1 says.

**Owner decisions of 2026-12-09** (they replace what the sections below proposed; each place they change is marked "decided"):
1. **No reader-version gate and no rollout switch for old phones.** The owner: "dont worry about the older iphone app. no one uses it yet in prod". Sharing open
   tabs is on. A Settings switch may still let a person turn sharing off (on by default). Section 3 is therefore not needed.
2. **The desktop shows other computers' tabs**: a collapsed "On your other computers" section under Today in each Space's sidebar, with grey, read-only rows
   grouped by computer; clicking a row opens that page here. Section 4 and task 8 are in scope.
3. **When a phone (or another computer) unpins a pin that came from this computer, this computer's pin also turns into an open tab, only where its page is open**: a
   computer that has the page loaded keeps it, with the pin leaving Pinned and the page staying open in Today (section 8, question 5). A computer that has only
   unopened placeholders of the pin (never loaded, or unloaded) just loses the pin: they close and nothing opens (owner decision 2026-12-10, "Only where it's open").
4. **The device label's default word is the kind, and app text says "computer"**, never "Mac" or "device". A computer's label defaults to "Computer". The
   `platform` field stays (`macos`, `windows`, `linux`).

Three kinds of statement are kept apart below:
- **Found:** what the repository has now, with the file and function. Checked on the `protocol/device-open-tabs` branch.
- **Proposed:** what this plan asks the builder to do.
- **Not verified / owner decides:** said as such.

Cookies and site storage never sync. Nothing here deploys anything, and no test may use real browsing data. Every address in a test is `example.*`.

## 0. What the owner asked for, in desktop terms

- The desktop **publishes the list** of its own open Today tabs in each Space. Phones show them as grey, read-only rows under their own heading for other devices;
  the desktop shows the same kind of list as "On your other computers" (decided, section 4).
- (Rule 1) When the person closes a Today tab on the desktop, the desktop removes its own row (`tab.close`). It never closes anything on another device.
- (Rule 2) A tab opened from a pin, or from a Today row that came from the Hub, only unloads when it is closed. The pin stays.
- (Rule 3) Other devices' tabs are shown only as a list. The desktop never moves, renames or closes another device's row (the reducer refuses it anyway:
  `NOT_OWNER`).
- Private-window tabs are never published.

## 1. What is there today (found)

| Piece | Where | What it does now |
| --- | --- | --- |
| Reducer | `native/core/sync/model.{h,cc}` | **Done by task 1:** `kReaderVersion = 4`, `Node::held`. (Before task 1: `kReaderVersion = 3`, no `held`.) `ApplyContext` already carries `device` (the envelope's sender). `RequiredReaderVersion` and `RequiredStateReaderVersion` return 4 for open tabs and device labels. `CheckOpShape`, `ValidateAuthoredOps`, `ValidateSerializedState`. |
| Sealing | `envelope.cc` (`SealCommand` raises `minReaderVersion` to `RequiredReaderVersion`), `replica.cc` (`context.min_reader_version = RequiredReaderVersion(...)`), `core.cc` (opens entries with `kReaderVersion`; refuses a snapshot above it with `UPDATE_REQUIRED`) | Picks up a new reader version through those two functions. |
| Publisher | `native/core/sync/publisher.{h,cc}` (in `desktop_sources.txt`, so the iOS package does not build it) | `PublishNode::type` is `profile`, `space`, `folder` or `pin` only (`Clean` returns `BAD_TYPE` otherwise). A node the browser no longer has is moved to the Trash with `node.trash`. A record entry whose type changes is skipped with `TYPE_CHANGED`. Commands carry `actor {type: user\|import, name: "browser"}` and **no `at`**. `PublishNow` reads `status` (for the position suffix), then `tree`, plans, sends each command with `command`, then sends `sync`. |
| Reading the Hub's tree | `HubParents`, `HubNodes` in `publisher.cc` | `HubNode` is `{type, parent, pos, meta, content, held_device, held_at}` (task 1). |
| Apply side | `native/core/sync/apply.{h,cc}`, `PlanApply`, `RecordAfterApply`, `RecordTextAfterApply` | Walks `today:<space>` and `archive:<space>` only to report what it finds as `NOT_REPRESENTED`. It never makes a Today tab in the browser. |
| Browser host | `chromium/crescent/phone_sync.{h,cc}`, `PhoneSync::PublishTick` | Every 5 s (`publish_check_`): `CollectPublishSnapshot` → `PublishGate::Observe` → `PublishNow` on the Hub's task runner. The record is `<user data>/Crescent Sync/published.json`. |
| Send timing | `chromium/crescent/phone_sync_gate.h`, `PublishGate` | Sends only after the structure, titles left out, has stayed the same for `kStableLooks = 2` looks. Something new then waits `kGapMs = 15000` after the last send. `kPasses = 3`, `kBackoffLooks = 6`. |
| Collector | `chromium/crescent/phone_sync_collector.cc` `CollectPublishSnapshot` / `ReadProfile`; pure parts in `phone_sync_collect.{h,cc}` (`CollectedProfile`, `AppendProfile`, `NodeIds`, `SnapshotKey`) | Reads only `TYPE_NORMAL` windows of regular Profiles (`profile->IsRegularProfile()`), skips a Profile being restored (`SessionRestore::IsRestoring`), and reads **pins only** (`IndexOfFirstNonPinnedTab`). A Profile with no window is not `covered`. |
| Tab facts | `chromium/patches/0004-pinned-stash-lifecycle.patch` | `TabArchiveIdentity(contents)` is the page's stable identity, and a pin's Hub id is made from it (`NodeIds::HubId(profile, raw)` → `<profile id>_<identity>`, or the phone's id when `ids.json` binds one). `TabSpace` / `SetTabSpace`, `kViewedKey = "crescent.viewed.v1"` (when the person last had the tab in front). `SpaceForTab(window, tab)` is in `chromium/crescent/workspace_commands.h`. `IsSpaceFiller(tab)` (`command_bar.h`) is the untouched Start Page that shows no row. `IsQuickWindow(browser)` (`quick_window.h`). |
| Conformance runner | `native/core/sync/test/vectors_test.cc` (canonical JSON, positions, envelope, HPKE, membership, reducer, rebase, and since task 1 `open-tabs.json` in full) and `test/vectors_more.cc` `RunMoreVectors` (hub, hub-move, pairing, transport, recovery, theme records) | Each file is loaded by name, so a new file runs only when a runner names it. CMake target `crescent_sync_vectors` (`native/core/sync/CMakeLists.txt`). GN target `sync_vectors_smoke` (`chromium/crescent/BUILD.gn`). Nothing in the C++ runner reads `manifest.json`. |
| iOS | `ios/Packages/CrescentCore/Package.swift` compiles the files in `native/core/sync/sources.txt` straight from this repository. `VectorTests.swift` checks every hash in `manifest.json` and runs named files. | **The reducer port (task 1) is shared with the iPhone app.** |
| Hub (in the browser) | `native/core/sync/hub.{h,cc}` (`Hub`, `PersistentHub`), `hub_server.{h,cc}` (`HubServer`), `desktop.{h,cc}` (`DesktopHub`), wrapped by `chromium/crescent/sync_hub_service.{h,cc}` | Never opens a command, so it needs no change for reader version 4. `Hub::Compact` is called only by `DesktopHub::Call`'s `compact` action, which first saves the history a purge needs (Profile origins, saved pages' files, and what closed open tabs named) and then discards the journal; there is no other way to compact. `HubServer::Checkpoint` runs only from `SubmitMembership` (before a `member.add` that needs `SNAPSHOT_REQUIRED`) and from the `"checkpoint"` action. Nothing in `chromium/crescent` calls `checkpoint` or `compact` on a schedule. |
| Hub (Node) | `packages/hub/hub.mjs` `SqliteHub` | Imports `cjson`, `crypto`, `envelope` (`checkEnvelope`, `verifyEnvelope`, `checkSnapshot`, `verifySnapshot`), `membership` and `refhub` constants from `packages/protocol/src`. It does **not** import the reducer (`model.mjs`) and never opens a command, so it needs no change. |
| Command layer | `native/core/command/policy.cc` `KnownVerb`, `KnownCollection` | Knows neither `node.setCapture`, `tab.close`, `tab.forget` nor the `devices` collection. The browser's phone sync does **not** go through this layer today (`PublishNow` → `DesktopHub::Call("command")` → `DeviceCore::Command`). Nothing to change for this feature unless a path is routed through the layer. |

## 2. Tasks, in order (one pull request each)

Decided 2026-12-09: there is no rollout switch and no reader-version check (section 3). Sharing open tabs is on; tasks 2 to 7 need no "off" path for old phones.
A Settings switch that turns sharing off for a person (on by default) is still wanted (task 6). Wherever a task below says "behind the switch" or "with it off",
read "with sharing turned off by the person".

### Task 1. Port reader version 4 to the C++ core, and pass `open-tabs.json` (DONE, 2026-12-09)

Done on `feat/open-tabs-core`: `model.{h,cc}`, `HubNodes`, the vector runner in `vectors_test.cc` and the READMEs. What follows is the original list, kept for
the record. iOS compiles the same `sources.txt`, so this one change serves both.

Shared with iOS, because the iPhone app compiles these files. Agree with the iOS builder that **one** pull request does this, and that the other only
picks it up.

- `model.h`: set `kReaderVersion = 4`. Add `std::optional<Json> held` to `Node` and a write stamp for it if the conflict log needs one (follow
  `model.mjs`). Add the limits from `open-tabs.json` `limits`: `heldPerSpace` 200, `heldPerDevice` 500, `heldBytesPerDevice` 262144, `deviceName` 64.
- `model.cc`: port SPEC 6.10 from `packages/protocol/src/model.mjs` (`applyCommand`, `heldFits`, `validDeviceRecord`, `requiredReaderVersion`,
  `requiredStateReaderVersion`, `validateSerializedState`, `serializeState`, `nodeBytes`, `measure`):
  - `hold` in `node.create` and `node.move`. The holder is `ApplyContext::device` and `at` is the command's `at`. `held` in an op is `INVALID_OP`.
  - `tab.close` removes the node with **no tombstone**. `tab.forget` drops every held tab of one device.
  - `NOT_OWNER` for another device's `node.move`, `setContent`, `setCapture`, `trash` or `close` of a held tab, whatever the command's `minReaderVersion`.
  - `OPEN_TABS_FULL` is checked before `STATE_FULL`.
  - The `devices` collection: only a device's own key may be put (`NOT_OWNER`), any member may delete, and the value is `{name, platform?}` with no `scope`.
  - The older-command rules: `hold` → `INVALID_OP`, `tab.close` and `tab.forget` → `UNKNOWN_OP`, a `devices` op → `INVALID_OP`, when
    `min_reader_version < 4`.
  - `RequiredReaderVersion` returns 4 for `hold`, `tab.close`, `tab.forget` or `devices`. `RequiredStateReaderVersion` returns 4 for a node with `held`
    or a `devices` record.
  - `SerializeState`, `LoadState`, `Measure` and `ValidateSerializedState` handle `held`. A node's size counts `held` (SPEC 6.8).
- Look at `envelope.cc` (snapshot sealing: `p.min_reader_version` comes from `replica_->reader_floor()` in `core.cc`) and `client.cc` / `kit.cc`
  (snapshot reader checks). They should need no edit beyond the two functions above, but the `snapshots` vectors are the test.
- `publisher.cc` `HubNodes`: parse `held.device` (and `held.at`) into `HubNode`. Tasks 3 and 8 need it.
- Vector runner: add `OpenTabsVectors(crypto)` that runs every section of `open-tabs.json`:
  - `scenarios`, in the format of `reducer.json`. Reuse `RunScenario`, `ConflictJson` and `StateHash` from `vectors_test.cc`. Each command carries
    `device`, `baseSeq` and `minReaderVersion`.
  - `rebase`: one object `{name, device, steps}`, not the `scenarios` array of `rebase.json`.
  - `olderReader`: open each entry with `OpenCommand(crypto, key, envelope, readerVersion)` for reader 3 and reader 4, then compare `cursor`, `blocked`
    and `stateHash`.
  - `snapshots`: `raised` says `minReaderVersion` 4. Opening `understated` is `BAD_SNAPSHOT`.
  - `states`: `ValidateSerializedState` accepts `valid` and throws `BAD_SNAPSHOT` for `invalid`.

  Put it either in `test/vectors_more.cc` (called from `RunMoreVectors`, so no build file changes) or in a new `test/vectors_open_tabs.cc`. A new file
  must be added to **both** `add_executable(crescent_sync_vectors ...)` in `native/core/sync/CMakeLists.txt` and `sources` of `sync_vectors_smoke` in
  `chromium/crescent/BUILD.gn`. `ctest` then runs it as part of `crescent_sync_vectors`. There is no separate test name.
- Update `native/core/sync/README.md` ("Snapshots (reader version 3)" → add reader version 4) and drop the "read by the Node reference only so far" note
  from `packages/protocol/README.md`.
- Done when every file in `packages/protocol/vectors` passes, `open-tabs.json` included, and the reducer and rebase tests still pass.

### Task 2. The publisher publishes this device's open Today tabs (core only, off by default)

In `native/core/sync/publisher.{h,cc}`:
- `PublishNode` takes `type = "tab"` with `parent = "today:<space node id>"`, `url`, `title` and `icon`. Clean it like a pin: `IsWebUrl` (http and https
  only), `WithoutCredentials`, `CutUtf8` the title.
- Add a flag to `PublishSnapshot`, for example `bool open_tabs = false`, that tells the plan the snapshot speaks for this device's open tabs (the browser sets it
  unless the person turned sharing off). While it is false, the plan must be **byte for byte** what it is today. Add a test that compares the plans.
- A new open tab: `node.create {type: "tab", parent: "today:S", pos, content, hold: true}`. Navigating: `node.setContent` with the new `{url, title}`.
  Reordering: `node.move` within `today:S`, with `pos` from this device's own rows only (`posBetween` its own neighbours, SPEC 5 and design §5). Moving to
  another Space: `node.move` to `today:S2`.
- **Closed** (in the record as a held tab, gone from the snapshot): `tab.close {id}`, never `node.trash`. A record entry for an open tab is forgotten as
  soon as the close is confirmed. No tombstone, and no `gone_at` entry is kept.
- Limits: at most 200 per Space, 500 in all, and 256 KiB of node size. When the browser has more, publish the most recently used first. The snapshot must
  therefore carry a recency for each tab (from `kViewedKey`), or arrive already sorted and cut by the collector. Never send an op that would hit
  `OPEN_TABS_FULL`.
- Give commands an `at` (milliseconds). `PublishNow` has no clock, so add a `now_ms` argument. The browser passes wall-clock time, and tests pass a fixed
  value. `held.at` comes from it, and phones use it for "last updated" and for the 90-day rule. Today `DeviceCore::Command` copies `at` from its input
  (`core.cc`, `if (const Json* at = input.Get("at"))`).
- Batching: still at most 256 ops (`kMaxPublishOps`) and under 128 KiB per command (the existing `budget`). A large first publish is cut into several
  commands. That already happens.
- The device label: `collection.put {collection: "devices", key: <own device id>, value: {name, platform}}`, sent once, and again when the name changes.
  The platform is `macos`, `windows` or `linux` (`^[a-z0-9]{1,32}$`). The device id comes from the `status` answer's `device`, which `PublishNow` already
  reads. The default name is the device's **kind**, never the host name (design §6). Decided 2026-12-09: the word is "Computer" (app text says "computer", never
  "Mac" or "device"), and `platform` stays `macos`, `windows` or `linux`.
- Tests in `native/core/sync/test/publisher_test.cc`, with the Hub as the oracle as that file already does:
  - create, navigate (one `setContent`), reorder, Space move, close (`tab.close`, the Hub's tree no longer has it);
  - non-http(s) and credentialed addresses are skipped or stripped;
  - the limits, with the most recent kept;
  - a command per run, never a command per navigation (feed ten snapshots that differ only in URL to one plan; there is one op per tab);
  - `open_tabs = false` gives today's plan;
  - `at` is set.

### Task 3. Pin and unpin keep the node id, and the apply side ignores open tabs (core only)

- **Today tab → pin (Cmd+D).** The snapshot has a `pin` with the id the record has as a held `tab`. Send one `node.move` to the Space, folder or `fav:`
  with no `hold` (SPEC 6.2, 6.10). The reducer drops `held`. Today `PlanPublish` skips a type change as `TYPE_CHANGED`. Allow `tab` ↔ `pin` by a move,
  keep `TYPE_CHANGED` for every other change, and set the record's type to what the Hub now has.
- **Pin → Today tab (Cmd+D again).** Only with `open_tabs` on, and only for a pin **this computer may write**: one `node.move` to `today:S` with `hold: true`,
  same id, instead of the `node.trash` sent today. With it off, keep today's `node.trash`.
- **The publisher checks the holder before it emits any op.** Whenever the Hub's node (`HubNode::held_device`) is held by **another device**, the plan emits no
  `node.move`, `node.setContent`, `node.setCapture`, `node.trash` or `tab.close` for it: every one is `NOT_OWNER` (SPEC 6.10), and a retry would be again. This holds for
  every path of the planner (a title change, a reorder, a close, a restore of a place, the Space of a pin that was moved), not only for the unpin below.
  The same holds for **every other path of `native/core/sync/publisher.cc`**, and the purge follows it as well (decided after the second review, 2026-12-09, reversing the first round's decision that the purge
  "does not wait for" a phone's tab): `PlanPublish` computes the set of nodes the Hub says are held and no lambda that emits `node.move`, `node.setMeta`, `node.setContent` or `node.trash` writes for one,
  and the record entry of such a node is left as it was. `PurgeNow` does not purge a Space under which an **active member** other than this computer holds a tab: it waits with reason `IN_USE`
  (`PurgeWait::devices` names the holding device, `nodes` the tabs) until the holder moves or closes the tab, because `node.purge` of the Space would tombstone the tab's id and the holder's next
  write of it would be refused (`TOMBSTONED`), losing the row, its id and any capture. A holder that was revoked, or is no longer an active member, blocks nothing; its tabs go with the Space and
  their files stay on the Hub (no file of an open tab is deleted: see the files item below). A stale pin of this computer's own that a phone unpinned into the Space is the phone's tab and not a reason to wait: membership decides. The wait is the first thing the purge does for a Profile (before any rescue move), so nothing is half done while it lasts.
- Must not duplicate: after either move, the Hub has exactly one node with that id and no second row. This is vector `open-tabs-pin-and-unpin`. Check it
  in `publisher_test.cc` against the Hub's tree.
- **Same identity (not verified).** The browser must give the pin and the open tab the same Hub id. Both come from `TabArchiveIdentity` through
  `NodeIds::HubId`, but I did not check whether pinning a tab on another site (`KeptPin::ReturnsOn` false, "a new pin") keeps or replaces
  `TabArchiveIdentity`. If it replaces it, that case is a `tab.close` plus a new pin, which is also correct. Test both.
- `apply.cc` `PlanApply`:
  - Skip every `tab` under `today:` without a skip entry for the desktop's own rows (`held.device` = this device): they are the browser's own tabs coming
    back.
  - Another device's held rows: never an action. Keep them `NOT_REPRESENTED` or give them their own reason, for example `OTHER_DEVICE`.
  - A pin the desktop published that a v4 phone (or another computer) unpins arrives as a tab under `today:` held by that device. **Decided 2026-12-09:** this
    computer's pin also turns into an open tab **where its page is open** (**amended 2026-12-10, "Only where it's open"**: a computer that has only placeholders of the pin, never loaded or
    unloaded, just loses the pin: the placeholders close, nothing opens, and a placeholder that is its window's only tab leaves the window with the Space's empty page): it leaves Pinned and the page stays open in Today (not closed, not unloaded). **The desktop never moves the other
    device's node** (a `node.move` of it is `NOT_OWNER`, and so is every other op on it). It unpins **locally** (the apply plan unpins the pin here), forgets the
    record entry of the old id without sending anything for it (not a `node.trash`, not a `tab.close`), and publishes its own open tab under a **new id owned by this
    computer** (`node.create` with `hold: true`; the id is made as every other open tab's id is, never the old pin's). Two devices then each have their own row for the
    page, which is what 6.10 means by open tabs being per device; the desktop's own list does not show the other device's row as a second copy of its own tab. Today such a
    move is `NOT_REPRESENTED` and the desktop keeps the pin, so this is new apply work: a test in `apply_test.cc` (the Hub moves the pin to a held row of another device,
    the plan unpins it here and names no op on the old id), and a live check.
  - **Test (publish side, `publisher_test.cc`):** a phone unpins a pin of this computer (`node.move` with `hold`); then **two** desktop publish passes, in which the computer's
    own snapshot also changes (the page's title, another page's name, so that a command is sent). Assert that no command carries an op on the phone's node (so no
    `NOT_OWNER` is produced), and that the Hub has exactly one node with that id, still the phone's. With the local unpin in place (task 2 and this task), extend it: after
    the second pass the Hub has this computer's own open tab under the new id (exactly one, held by this computer) and the old id still belongs to the phone. The first half
    already exists as `APhoneUnpinsAPinOfThisComputer`, and passes today; it must stay green.
- Tests in `test/apply_test.cc`: another device's held tab never becomes an action, the desktop's own held rows give no action, and the seeded random run
  (`CRESCENT_APPLY_SEEDS`) still passes with held tabs in the Hub.

### Task 4. The end-to-end scenario and the live-test tools (core and tools)

- (Dropped 2026-12-09: the reader-version check `AllMembersRead`. The owner decided there is no gate; section 3.)
- `test/e2e_test.cc`: add a scenario next to `Revocation()`, for example `OpenTabsAcrossDevices()`:
  - the desktop publishes two open tabs and the phone sees them held by the desktop;
  - the phone's forged `node.trash` or `tab.close` of one is `NOT_OWNER` and changes nothing;
  - the phone's own held tab comes back to it without a second tab;
  - the desktop pins one of its open tabs and the phone sees one pin, not a pin and a row;
  - revoking the phone, followed by `tab.forget`, removes its rows.
- `tools/dev_hub.cc`: add terminal commands for the live check, for example `tab <url> [title]` (publish an open tab in the first Space), `close <id
  prefix>` and `label <name>`. This is a test tool only, and its README section must say so.

### Task 5. The browser collects its open Today tabs

In `chromium/crescent/phone_sync_collect.{h,cc}` (pure, smoke-tested) and `phone_sync_collector.cc` (reads the windows):
- Add `CollectedTab {identity, url, title, space, viewed_ms}` and `std::vector<CollectedTab> tabs` to `CollectedProfile`. `AppendProfile` makes `tab`
  nodes with id `node_id(identity)` (the same function pins use, so Cmd+D keeps the id) and parent `"today:" + <the Space's Hub id>`, or
  `today:<MadeUpHomeId(profile)>` for a Profile with no Space yet.
- **Which tabs count as "open Today tabs" of Space S:**
  - The unpinned tabs (index ≥ `IndexOfFirstNonPinnedTab()`) of every `TYPE_NORMAL` window of a regular Profile (the filter already in
    `CollectPublishSnapshot`), with `SpaceForTab(window, tab) == S`.
  - Not: a pinned tab, even one that has navigated away (it is a pin; rule 2), the Space filler (`IsSpaceFiller`), a tab of a Little Arc window
    (`IsQuickWindow`), a non-http(s) page (`chrome://`, `about:`, `file:`, `data:`, `blob:`, extension pages; the publisher refuses them again), or a
    tab whose last committed address is empty.
  - A tab in a split in Today is published **as itself**. Never use a split node under Today (SPEC 6.10: `BAD_PARENT_TYPE`).
  - A discarded or stashed Today tab is still open (it has a row), so it is published.
  - Off-the-record and Guest Profiles are excluded by `IsRegularProfile()`. Add a smoke case that an incognito window's tabs never appear.
  - **Not verified:** whether Peek previews (`chromium/crescent/peek.cc`) live in a `TYPE_NORMAL` window's tab strip. Check, and exclude them if they do.
- Order: the order the sidebar shows within each Space. With several windows of one Profile, take the most recently used window first (the order
  `ForEachCurrentBrowserWindowInterfaceOrderedByActivation` gives).
- Title: use `RealTitle` as pins do. A tab that has not loaded gives an empty title, which must not overwrite a known one (as `KnownTitle` does for pins).
- `SnapshotKey(snapshot, with_pin_titles=false)`: leave tab titles out of the structure **and** decide about URLs. If a URL change counts as structure, a
  person browsing steadily delays every send until they pause for two looks (about 10 s). That is acceptable, and fewer commands. If it does not, URL
  changes go out every `kGapMs`. Recommended: count URLs as structure, so redirects and quick navigations collapse into the last committed address.
  Both stay within design §5 (at most one send every 5 s). Note that the desktop gate is slower than §5, which is allowed.
- **Profiles with no window.** Today a Profile with no window is not `covered`, so its rows stay. Keep that while the app runs and at quit, so session
  restore brings the same tabs back with the same ids and sends nothing. The first publish after restore (once `SessionRestore::IsRestoring` is false)
  closes rows whose tabs did not come back. Treat a Profile whose last window the person closed while the app keeps running as covered with no tabs, so
  its rows are closed. That is a judgement call: say so in the pull request.
- Archive: a Today tab that is closed into the Archive (`CloseTabsIntoArchive`) is a **close** for the list (`tab.close`). Never move a held tab to
  `archive:`.
- Smoke: `phone_sync_collect_smoke.cc` covers what counts, the order, the ids (a tab and the pin it becomes have one id) and the Space mapping through
  `NodeIds`.

### Task 6. The sharing switch, the label, revocation and stopping (browser)

In `chromium/crescent/phone_sync.{h,cc}` and the phone-sync section of `chromium/crescent/settings_view.cc`:
- The switch (decided 2026-12-09: **on by default**, so a person may turn sharing off): "Share open tabs with your other computers and phones" or the like (app
  text says "computer", never "Mac" or "device"). Keep it as phone sync keeps its own on/off (the `enabled` file in `<user data>/Crescent Sync`, `kEnabledFile`),
  or as a Local State pref. Pick one and say which. No reader-version check.
- `PublishTick`: set `snapshot.open_tabs` when sharing is on.
- The label: a Settings row "This computer's name" (default "Computer", task 2), sent through the publisher.
- Revoke (`PhoneSync::Revoke` → `DesktopHub` `revoke`): follow a successful revoke with one command `tab.forget {device}` plus `collection.delete devices/<device>`.
- Turning sharing off: one command `tab.forget {own device}` plus `collection.delete devices/<own device>`, then stop. The other devices' rows of this computer
  disappear.
- The QA trace (`phone_sync_qa.h`): if you add events, list their fields in `IsQaTraceField`. Never add URLs, titles or the device name.
- Smoke: `phone_sync_smoke.cc` or a new pure header next to `phone_sync_gate.h` for the decision (sharing on or off → open_tabs).

### Task 7. Snapshot and compaction cadence in the in-browser Hub

Design §5 asks every Hub host to take a snapshot after every **500** new journal entries, or daily when anything changed, so a week of tab churn does not
pile up. I found no caller that does this in the browser (section 1). Add it to `PhoneSync`: after a publish or an apply round, if the Hub's head has
moved 500 past the last snapshot, or a day has passed with changes, call `checkpoint` and then `compact` on the Hub's task runner.

- **Do not add a second `compact` action.** `DesktopHub::Call` (`desktop.cc`) **already has** `compact` (arguments `profile` and `through`, as on `main`). It is the one path that
  first takes a snapshot of the state, then **saves what only the journal tells** (each node in the Trash's last live Profile and the origin of each held tab, `desktop.history` "base"),
  and only then discards the journal (`Hub::Compact`). A compaction that goes around it (calling `PersistentHub`'s `compact` directly, or a new action) would drop that history. The
  periodic compaction calls `compact` with `through` = the Hub's head at the last snapshot; its answer is `{compactedThrough, pending}`; it deletes no file of its own.
- **Files: nothing is ever deleted that a device may still use** (round 4, replacing the round-3 mark-and-sweep, which is gone: `SweepFiles`, the 7-day grace, `BlobStore::UploadedAt` /
  `SetUploadedAt` and the upload-time stamps are removed). A sweep of unreferenced files deletes files that phones still use outside the tree: the iOS Archive keeps a remote capture after its tab is
  closed and Restore reuses it (`TabStore.swift`), a phone's queued command can name an upload older than any grace period (`SnapshotUploader.swift`), restored mtimes erase a grace period, and a
  rejected `compact` swept anyway. Losing a saved page is worse than keeping some bytes on the Hub. So:
  - **The Profile purge deletes files exactly as `main` (`97da5de0`) did**: the files the purged nodes have named (the journal's history, `desktop.history` "base" / "files", `purge` takes
    `{profile, head, commands, nodes, files}`), once none of those nodes is left to name them; a file a node that stays still names is kept. A purge waits for a file that cannot be deleted
    (`FILES`), as before. Held rows are the only change: the files of another device's open tab, or any held row, are never in that set.
  - **A held tab closed by its holder (`tab.close` / `tab.forget`) leaves its file on the Hub, for 30 days.** A purge and a compaction never delete it; the desktop Hub's own sweep does (SPEC 8.8, issue #345): 30 days after no node of the tree names the file, and the file was last put that long ago, it is deleted (a pin that shares it keeps it). A device whose late command still names it puts it back; each phone's Archive keeps its own copy. *(This replaces the earlier "stays on the Hub until a later lease-based cleanup": no lease is kept.)* The history is read off the tree before and after each command as the reducer
    made it, so what such a tab had named goes with it and a later node under the same id starts from nothing (the reducer refuses a create of an id the same command removed, `REMOVED_IN_COMMAND`, SPEC 6.10;
    **the open-tab planner must never close a tab and make a node under its id in one command**: close in one command, create in a later one).
  - **A file an open tab has ever named is never deleted by a purge** (round 5): the desktop keeps a durable set of those hashes (`desktop.history` "held", `heldFiles` in the "history" answer; hashes only; it only grows;
    maintained from the tree after each command and from the snapshot it reads from), the publisher leaves them out of a purge's file set, and the desktop leaves them out of its notes and skips them when it deletes.
    The set grows with the distinct captures of open tabs and is not pruned (the sweep does not read it: it deletes by what the tree names and when, not by whether a tab ever held a file). The set is built from what the reducer reports as each command of the journal applies (a capture set on an open tab that is closed in the same command counts), and from the snapshot it reads from. A Hub that is moved
    to another computer does NOT take it (round 8: carrying it brought a second-move loss, a mixed-version gap and a 1 MiB status limit): `StageFromReplica` writes `desktop.history` `keepFiles: true` with the staged stores instead, and a Hub with that flag deletes no file in a purge, ever (it survives compactions and later moves; the history says `keepFiles`; the publisher plans no files for it and the desktop enforces it too). **After a Hub move, a Profile's purge deletes no saved page's file, but the Hub's own sweep reclaims them 30 days after nothing names them** (a `keepFiles` Hub sweeps like any other). The purge still removes the nodes and waits as ever. The purge of a pin whose only other reference is an Archive entry is `main`'s behaviour (an entry that is a node of the tree names the file and keeps it; one kept on a phone alone cannot be seen).
  - `compact` deletes no file.
- Tests: `PurgingSavedPages` (restored from `main`), `AHeldTabsFileSurvivesItsCloseAndAPurge`, `AClosedTabsIdIsNotUsedAgainInTheCommand`, `AHeldTabMadeAgainInALaterCommandStartsFresh`, `AFileOfAHeldTabIsNeverDeletedByAPurge`, `ANotedFileThatAnOpenTabNamesLaterStays`, `ACommandWithRefusedOpsIsReadAsTheReducerMadeIt`, `AWriteToAClosedTabsIdRecordsNothing`, `ADevicesListIsOfTheHeadItReports` (`publisher_test.cc`).
- This task does not depend on the switch and can land any time.

### Task 8. Show the other computers' tabs on the desktop (decided 2026-12-09: in scope)

See section 4, which now records the decision. Where it goes in the plan: after task 3 (the apply side must already ignore held rows) and after task 5.

**Built 2026-12-09 on `feat/open-tabs-view` (not merged, not built in Chromium):** the read function `OtherDevicesTabs` (`native/core/sync/publisher.{h,cc}`, `HubNodesOfAnswer` with a second
output in `apply.{h,cc}`), the policy `chromium/crescent/other_computers_policy.h` with `other_computers_smoke`, the section `other_computers.{h,cc}` and its hook in patch 0006. What the
builder decided beyond the plan: two devices with one label are numbered; the section shows the window's own Space only; an unreadable member list hides everything. **Review fixes
(2026-12-09):** a Mac that joined another Mac's Hub shows the section too (the replica's `status` now lists the verified chain's members), a row opens only its canonical address, a revocation
or a rename shows with no tab change, the 14- and 90-day rules advance on an idle computer, and headings are unique. See `docs/implementation-status.md`.

## 3. Rollout: no switch for old phones, no reader-version check (decided 2026-12-09)

The problem (design §8 and §9 question 1): a phone on reader version 3 stops at the first version-4 command (`UPDATE_REQUIRED`) and shows "update needed" until it
is updated. Its own outbox keeps queueing, so it loses nothing, but it stops syncing.

**Decided by the owner, 2026-12-09:** "dont worry about the older iphone app. no one uses it yet in prod". So:
- **No reader-version gate.** The desktop does not check what the other devices read, and the `reader.<deviceId>` settings record that the earlier proposal
  asked the protocol to add is **not needed** (it is not in SPEC 6.10 and is not built). `AllMembersRead` of the old task 4 is dropped.
- **No rollout switch.** Sharing open tabs is on from the first build that has it. A Settings switch may still let a person turn it off (on by default; task 6).
- A phone that has not been updated stops at the first version-4 command and shows "update needed", which is acceptable because none is in use outside
  testing. The wire rules are unchanged: `minReaderVersion` 4 on commands that use open tabs, and sealing still raises it.

What the earlier proposal weighed, kept short for the record: a signed reader header (rejected: a transport change on every Hub), a `settings` record per
device (not needed now), and an off-by-default switch (replaced by on-by-default).

## 4. The desktop's view of other computers' tabs (decided 2026-12-09; task 8)

**Decided:** in each Space's sidebar, under Today, a **collapsed "On your other computers" section**. It holds grey, read-only rows grouped by computer, and
clicking a row opens that page here. Everything else below is the earlier proposal, kept where the owner did not change it; items the owner has not decided
are marked.

- The section is closed by default and remembers its state per window, like a folder. Inside, one group per computer with its label ("Computer" by default, or
  what the person named it; a phone shows "iPhone" or its platform's word; else "Another computer"), in that device's `pos` order. Phones' rows are listed
  too, under their labels. Rows are grey and read-only, with the page's favicon and title.
- Clicking a row opens the page as a **new desktop Today tab** (a new id, published as this computer's own).
- Proposed, not decided: the row's menu offers Copy Link and Pin (a new pin with a new id). There is no close, move or rename (the reducer would answer
  `NOT_OWNER` anyway). Rows of a device that is not an active member are hidden. A device silent for 14 days shows "last updated <date>", and one silent for 90 days
  is hidden (design §6).
- The data is already in the Hub's `tree`; the apply side exposes it through a small read function (for example `OtherDevicesTabs(tree, self)`) beside `HubNodes`.
- Not decided: whether the section shows in every Space or only the current one (the owner's words are "in each Space's sidebar", so every Space); whether the
  command bar (Cmd+T) also lists these tabs.
- App text: "computer", never "Mac" or "device" (so the heading is "On your other computers", not "devices").

## 5. Tests (every one runnable)

| What | Command |
| --- | --- |
| Node reference (unchanged, must stay green) | `npm run test:protocol` |
| Whole C++ core, including the vectors, publisher, apply, core and e2e tests (needs OpenSSL 3: `brew install openssl@3`) | `npm run test:sync` |
| Only the vectors, after a build | `ctest --test-dir build/sync -R crescent_sync_vectors --output-on-failure` |
| Publisher / apply / e2e only | `ctest --test-dir build/sync -R 'crescent_sync_(publisher\|apply\|e2e)' --output-on-failure` |
| More random apply seeds | `CRESCENT_APPLY_SEEDS=200 ctest --test-dir build/sync -R crescent_sync_apply --output-on-failure` |
| The same suites with Chromium's compiler and BoringSSL, plus `phone_sync_smoke` and `phone_sync_collect_smoke` (needs the pinned Chromium checkout, already built) | `python3 tools/chromium-sync-core-smoke.py` (or `--no-build`) |
| CI's core job, locally | `cmake -S . -B build/ci -DCRESCENT_CORE_ONLY=ON -DCMAKE_BUILD_TYPE=Release && cmake --build build/ci && ctest --test-dir build/ci --output-on-failure` |
| iOS vectors (the iOS builder runs these; listed so task 1 is not merged while they fail) | see `ios/Packages/CrescentCore/Tests/CrescentCoreTests/VectorTests.swift` and the iOS builder's notes |

**Live check against the Hub with two clients** (after task 4; synthetic pages only, in a temporary directory). Note: `fake_phone` and `dev_hub` read reader version 4
since task 1, so they can publish held tabs now.
```
cmake -S native/core/sync -B build/sync -G Ninja && cmake --build build/sync --target crescent_dev_hub crescent_fake_phone
build/sync/crescent_dev_hub --state "$(mktemp -d)" --auto-approve --no-bonjour --host 127.0.0.1
#   in its prompt: pair            (prints a crescent-pair:// code and the port)
build/sync/crescent_fake_phone --url 'CODE1' --host 127.0.0.1 --port PORT --name 'QA phone A' --script phone-a.json
#   in the Hub prompt: pair again, then
build/sync/crescent_fake_phone --url 'CODE2' --host 127.0.0.1 --port PORT --name 'QA phone B' --script phone-b.json
```
- `phone-a.json` publishes held tabs with raw ops (`fake_phone.cc` resolves `@today:NAME`, `@new:LABEL`, `@end`), for example
  `{"ops":[{"op":"node.create","id":"@new:t1","type":"tab","parent":"@today:Home","pos":"@end","content":{"url":"https://example.com/a","title":"A"},"hold":true}],"wait":2,"expect":["example.com/a"]}`.
- `phone-b.json` tries to `tab.close` phone A's tab. Phone B's own tree must still show it (`expect`). The Hub's `tree` shows the `NOT_OWNER` conflict.
- The dev Hub's new `tab` / `close` commands (task 4) publish desktop rows, and the phones `expect` them.
- Then `revoke <prefix of phone A>` followed by the forget command: phone B's tree loses phone A's rows.
- **Not verified:** that `fake_phone`'s `@today:` reference is accepted as a `parent` in a create (the code has the case; I did not run it).

**By hand in the browser** (a QA build, phone sync on, a synthetic Profile, a fake phone or a TestFlight iPhone on the same network,
`--crescent-phone-sync-qa=<file>` for the trace; see `docs/chromium-build.md` for building):
1. Sharing turned off in Settings: open and close tabs. The trace shows no new ops, and the phone shows no rows of this computer.
2. Sharing on (the default), every phone on reader 4: open three `example.com` pages in Space A and one in Space B. Within about 20 s the phone shows three grey rows in
   A and one in B, labelled with the desktop's name.
3. Navigate one tab five times quickly. One row, the last page, and one command (trace `ops`).
4. Close a tab. Its row disappears from the phone. Nothing closes on the phone.
5. Cmd+D a Today tab. On the phone the row becomes a pin with no duplicate row. Cmd+D again: it is a row again, with the same id (the fake phone's
   tree shows the id).
6. Open a private window and browse. Nothing appears. Open `chrome://settings` and a `file:` page. Nothing appears.
7. Quit and relaunch with session restore. No rows flicker away and back (no `tab.close` then `create` in the trace).
8. (Dropped 2026-12-09: with an old reader-3 phone the desktop publishes anyway; the phone shows "update needed". Not a product case.)

## 6. Definition of done

- Every vector file passes in C++ (`crescent_sync_vectors`, CMake and GN), `open-tabs.json` included. `npm run test:protocol` and `npm run test:sync`
  are green, and the CI core job passes.
- The publisher, apply, collect and e2e tests listed above exist and pass, including "sharing off = today's plan, byte for byte".
- With sharing turned off, the browser sends exactly what it sends today (no version-4 op), as the trace from step 1 of the manual checks shows.
- With sharing on and every phone on reader 4, manual steps 2 to 7 behave as written, with a short note per step in the pull request. The note
  contains no personal browsing content.
- The Hub takes a checkpoint and compacts on the cadence of task 7.
- `docs/device-open-tabs.md` §7(b) and `native/core/sync/README.md` say what is now done. `docs/implementation-status.md` gets a dated line that says
  what was tested and what was not.

## 7. Deliberately not done here

- (Moved into scope 2026-12-09: showing other computers' tabs on the desktop, section 4 and task 8.)
- Any remote control: closing, moving, renaming or unloading another device's tab.
- Publishing archived pages, split nodes under Today, back/forward history, scroll, form data, cookies or site storage.
- (Moved into scope 2026-12-09: what the desktop does when a phone unpins a desktop pin. Decided: the pin becomes an open tab here, task 3.)
- The 90-day `tab.forget` of a silent device by the desktop (design §6 allows any member to send it; later).
- Changing the Hub's protocol, transport or the Node `packages/hub`. Neither needs it.
- Anything on iOS beyond agreeing who lands task 1.
- Deploying anything, and Crescent Cloud.

## 8. Questions, and what the owner decided (2026-12-09)

1. The switch and its default, and when to turn it on (section 3). **Decided:** no gate and no rollout switch; a Settings switch to turn sharing off may exist,
   on by default.
2. Protocol author: add the `reader.<deviceId>` settings record to SPEC 6.10? **Decided: no.** Without a gate there is nothing for it to answer.
3. The desktop's view of phone tabs (section 4). **Decided:** yes, a collapsed "On your other computers" section under Today in each Space's sidebar.
4. The desktop label's default word. **Decided:** the kind, in the app's words: "Computer" (never "Mac" or "device"). The `platform` field stays.
5. When a phone unpins a pin that came from the desktop. **Decided:** this computer's pin also turns into an open tab: it leaves Pinned and the page stays open in Today. **Amended 2026-12-10 ("Only where it's open"):** only on a computer that has the page loaded; a computer with only placeholders of the pin just loses it.
6. The limits (200 per Space, 500 per device, the 90-day hide) are design §9 question 3. **Still open.** The desktop respects whatever is decided.

## 9. Prompt to give the desktop builder (for task 2 onward)

```
You are building Crescent Browser on the desktop (private repo Crescent-Browser/crescent-browser). Read AGENTS.md first and obey it:
cookies and site storage never sync, no deployment, no secrets, no personal browsing content in tests or docs (use example.* pages).

Goal: the desktop publishes the list of its own open Today tabs per Space, so phones and other computers show them as grey read-only rows
(on the desktop: a collapsed "On your other computers" section under Today). Task 1 (the protocol and the C++ core port) is already on main
once feat/open-tabs-core has merged. Read packages/protocol/SPEC.md section 6.10, docs/device-open-tabs.md and
docs/desktop-open-tabs-handoff.md (this plan, with the owner's decisions of 2026-12-09 at its top) before coding.

Do one task of the plan per pull request, in order, starting with task 2. No rollout switch and no reader-version check (decided); sharing is on by
default, and a Settings switch lets a person turn it off. App text says "computer", never "Mac" or "device"; the default label is "Computer".

Test: npm run test:protocol; npm run test:sync (needs brew install openssl@3); if the Chromium checkout is built,
python3 tools/chromium-sync-core-smoke.py. All must pass; report the check counts.
Git: a new branch, never main, never force-push, no skip-ci markers. Open a normal pull request with a plain-sentence title that
says what was done, what was tested, and what was not. Do not merge it.
```
