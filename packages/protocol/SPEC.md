# Crescent sync protocol v2

Status: **contract draft for review**, 2026-11-24. Owner: desktop agent (`packages/protocol`, `native/core/sync`).
Tracks issue #65 (protocol), #64 (shared core), #66 (Hub journal), #67 (pairing), #68 (connectivity).
The words MUST, SHOULD and MAY are used as in RFC 2119. Every contract change is a PR that updates the
vectors in `vectors/` and says what changed in a comment on #65.

The reference implementation is `src/` (Node, no dependencies). It generates and checks the vectors
(`vectors/*.json`). The C++ core (`native/core/sync`), the Hubs (`packages/hub`, in-browser C++) and the
Swift app (through the core) MUST pass the same vectors byte for byte.

## 1. Model in one page

- One **vault** per person. It has **devices** (a desktop that runs the Hub, phones, and one **recovery**
  member held only as a Recovery Kit). A vault has a **key epoch** `e` and one 32-byte **vault key** per epoch.
- Everything the person changes is a **command**: an atomic batch of ops with an `actor` and a `cause`.
  A device **seals** a command into an **envelope** (encrypted, signed) and sends it to the **Hub**.
- The Hub is a journal of ciphertext. It authenticates the sender, checks counters, assigns the next
  **seq** (a total order per vault) and stores the envelope. It cannot read commands.
- Every device applies commands strictly in `seq` order with the same reducer, so replicas converge.
  Local commands not yet in the journal stay **pending** and are replayed on top of confirmed state.
- Membership changes (add, revoke) are **signed records** in the same journal. A revocation starts a new
  key epoch and carries the new vault key wrapped to everyone who remains.
- No clocks decide anything. Time appears only for display (`at`) and for the dormant-device rule.

Not synced, ever: cookies and site data, passwords, window geometry, scroll position, collapse state, the tab
itself on each device (its loaded page, back and forward history, form data, whether it is loaded; closing a tab on one device never closes or unloads
it on another), and anything private (no private-window tab is ever published). What is synced of open tabs is a **list**: each device publishes which
pages it has open in each Space, only it writes its own entries, and the other devices show them read-only (6.10).

## 2. Encodings

**2.1 Canonical JSON (CJSON).** The only byte encoding that signatures, AEAD data, hashes and vectors cover.
RFC 8785 restricted: numbers are integers in ±(2^53−1) with no fraction or exponent (no floats anywhere: a
ratio is an integer weight); every object key matches `^[A-Za-z0-9_.:-]{1,64}$` (so sorting is byte order);
keys sorted; no insignificant whitespace; strings are valid Unicode with `\" \\ \b \f \n \r \t`, other
code points below U+0020 as `\u00xx` lower case, everything else literal UTF-8. A parser MUST reject
duplicate keys, floats, exponents, leading zeros, `-0`, lone surrogates and a UTF-8 byte-order mark (it is not JSON; a decoder MUST NOT drop it silently). Containers nest at most 65 deep (the top-level value is depth 0, the
deepest container depth 64): `encode` and `parse` refuse beyond that, so nothing a device can seal is something its peers cannot open. `__proto__` is an ordinary
key and an implementation MUST keep it as one (own member, not the language's prototype slot). `canonical-json.json`.

**2.2 Binary.** Standard base64 with padding, and the decoder MUST reject non-canonical forms (re-encoding
must give the input back). Hashes in text are lower-case hex. Public keys are SEC1 uncompressed, 65 bytes.

**2.3 Identifiers.**
`deviceId` = base64url(first 16 bytes of SHA-256(public key)) — 22 characters.
`vaultId` = base64url(first 16 bytes of SHA-256(`"crescent/v2/vault" 0x00 ‖ founder public key ‖ nonce`)) — 22 characters; the `vault.create` record carries the `nonce` (16 random bytes), so the id a Recovery Kit holds
authenticates the founder key (no one can build another chain under the same id).
`commandId`, node ids, `cause`: `^[A-Za-z0-9_-]{1,128}$` (UUID v4 text is typical).
Virtual containers: `root`, `trash`, `today:<spaceId>`, `fav:<profileId>`, `archive:<spaceId>`. `root` and `trash` name containers, so **no node may take them as
its id** (they stay legal as parent references).

## 3. Envelope

```
{ "v":2, "vault", "device", "deviceSeq", "commandId", "keyEpoch", "baseSeq", "minReaderVersion",
  "nonce", "ciphertext", "signature" }
```
Exactly these fields (`schema/envelope.json`). Limits: the canonical envelope is at most 256 KiB; the command
plaintext at most 128 KiB, so the decoded `ciphertext` is at most 128 KiB + 16 (a Hub MUST enforce this on receipt, not only the sealing device: `TOO_LARGE`);
`nonce` 12 bytes; `signature` 64 bytes; `ciphertext` at least 17 bytes.

- `deviceSeq` — the sender's own counter, starting at 1 for a device, +1 per sealed command. The Hub rejects gaps.
- `baseSeq` — the highest `seq` the sender had applied when it made the command (for conflict notes only).
- `minReaderVersion` — the lowest protocol version that can interpret the plaintext (≥ 2). A Hub stores such an envelope like any other (it never opens commands).
  A reader whose version is lower MUST NOT open or apply it and MUST say an update is needed (`UPDATE_REQUIRED`, a client-side status, never a Hub answer): the replica
  **stops at that entry** — nothing at or after it is applied, its cursor stays below it, it acknowledges nothing past it — until the app is updated (`hub.json`, `future-reader-is-opaque-to-the-hub`).
- `keyEpoch` — which vault key sealed it.

**3.1 Keys.** `opKey = HKDF-SHA256(ikm = vaultKey[keyEpoch], salt = UTF-8(vault), info = "crescent/v2/op", 32)`.
`snapshotKey` uses info `"crescent/v2/snapshot"`.

**3.2 Sealing.** AEAD is AES-256-GCM with a fresh random 12-byte nonce; `ciphertext` = encrypted bytes ‖ 16-byte tag.
Associated data = `"crescent/v2/aad" 0x00 ‖ CJSON({v, vault, device, deviceSeq, commandId, keyEpoch, baseSeq, minReaderVersion})`.
Plaintext = `CJSON(command)` (3.4). Signature = ECDSA P-256 / SHA-256, raw `r‖s`, over
`"crescent/v2/envelope" 0x00 ‖ CJSON(envelope without signature)`, made by the device key. So vault, device,
`deviceSeq`, epoch and `commandId` are bound twice, and nothing in the envelope can change without both failing.

**3.3 Retries.** The signature is random per signing. A device MUST store the sealed **envelope** in its outbox and
resend those exact bytes (that is what makes the Hub's receipt and duplicate answer work). If a command was never accepted and the epoch moved on, the device MAY re-seal it
(same `commandId` and `deviceSeq`, new nonce, signature and epoch). One other case: a waiting entry command that is taken back (6.15) is sealed again, under the same `commandId` and `deviceSeq`, as a command with no effect. The **HTTP request** that carries the envelope is a different thing: every attempt, including a retry after
`RATE_LIMITED`, `UNAVAILABLE` or a lost response, is a fresh request with its own timestamp, nonce and request signature (10.1 refuses a repeated nonce) around the same envelope bytes.
A device never re-seals an accepted command under a new `deviceSeq`. See 7.3, 8.2 and 10.5.

**3.4 Command.**
`{"v":2,"id":<commandId>,"actor":{"type":"user|import|sync|script|agent","name?":…},"cause":<id>,"at?":<ms>,"ops":[…]}`
with 1–256 ops (`schema/command.json`). `id` MUST equal the envelope's `commandId`. `actor.type` and `cause`
are the command layer's record of who made the change (#69); `agent` is reserved (a reducer applies it like any
other; policy lives in the command layer). `at` is milliseconds since the epoch and is never used for ordering.

**3.5 Snapshot.** `{v, vault, device, upTo, keyEpoch, membershipIndex, minReaderVersion, deviceSeqs, nonce, ciphertext, signature}`
(`schema/snapshot.json`): the serialized reducer state (6.7) at `seq = upTo`, sealed under `snapshotKey` with AAD
`"crescent/v2/snapshot-aad" 0x00 ‖ CJSON(header)` and signed over `"crescent/v2/snapshot" 0x00 ‖ CJSON(without signature)`.
`deviceSeqs` (device → last `deviceSeq` included, for the devices **active** at `membershipIndex` that have written at least one command — a device with no command is simply absent, never listed as 0 — at most 64 entries) is plaintext so a Hub can continue counters; a revoked device can no longer write, so its counter is not carried; a Hub checks the map against its journal (8.4). Tombstones are in the state.
`minReaderVersion` (≥ 2) is the highest `minReaderVersion` of any command folded into the state (a replica's *reader floor*): a reader below it MUST NOT install the snapshot (`UPDATE_REQUIRED`), because it
starts after `upTo` and would never meet the command that should have stopped it (`hub.json`, `snapshot-carries-the-reader-floor`).
A receiver MUST check the structure before anything else (`BAD_SNAPSHOT`), and after opening the ciphertext the state it holds (a signature says who wrote it, not that the state is valid): version 2, `nodes` each a well-formed node with a unique id, collections of known names with valid keys and values, tombstones that are valid ids not also present; invalid state is `BAD_SNAPSHOT` and nothing is installed. The structure check: exactly these fields, ids, `upTo ≥ 1`, `keyEpoch ≥ 1`, `membershipIndex ≥ 1`, `deviceSeqs` as described,
`nonce` 12 bytes, `signature` 64 bytes, `ciphertext` 17 bytes to 24 MiB. The state budget (6.8) is 16 MiB, so a valid vault's snapshot always fits.

## 4. Keys, membership, epochs

**4.1 Device key.** P-256, held in the Secure Enclave or Keychain (this-device-only) on iOS. It signs envelopes,
membership records, requests and snapshots, and receives wrapped vault keys.

**4.2 Vault key.** 32 random bytes per epoch. Epoch 1 starts at `vault.create`.

**4.3 Wrap.** A vault key reaches a device as HPKE (RFC 9180) base mode, DHKEM(P-256, HKDF-SHA256) /
HKDF-SHA256 / AES-128-GCM: `wrap = enc(65) ‖ ciphertext(32 + 16)`; `info = "crescent/v2/wrap" 0x00 ‖ CJSON({vault, epoch, device})`;
`aad` empty; the wrap is **exactly 113 bytes** (65 + 32 + 16) everywhere it appears. `hpke.json` carries RFC 9180 Appendix A.3.1 (the suite's published test vector) next to Crescent's own wrap; an
implementation MUST reproduce both. (The ephemeral key in Crescent's own vector is fixed only for reproducibility.) The HKDF steps are `LabeledExtract` = HKDF-Extract and `LabeledExpand` = **HKDF-Expand only**.

**4.4 Membership records** (`schema/membership.json`), plaintext and signed, in one hash chain:

| type | extra fields | meaning |
| --- | --- | --- |
| `vault.create` | `device`, `publicKey`, `role:"member"`, `nonce` | index 1, `prev` all zeros, epoch 1, self-signed; `vault` MUST equal the id derived from `publicKey` and `nonce` (2.3) |
| `member.add` | `device`, `publicKey`, `role:"member"\|"recovery"`, `wrap` | adds a device; `wrap` is the current vault key for it |
| `member.revoke` | `device`, `wraps:[{device, wrap}]` | removes a device; `epoch` = previous + 1; `wraps` carry the new vault key to exactly the remaining active devices (recovery member included) |

Common: `v, type, vault, index, prev, epoch, signer, signature`. `prev` = hex SHA-256 of the previous record's
CJSON (with its signature); `index` is previous + 1; the signature is over `"crescent/v2/member" 0x00 ‖ CJSON(record without signature)`
by `signer`, who MUST be an active member.

Rules (`membership.json` has a positive chain and the refusals with their error codes). A public key is a SEC1 uncompressed point (first byte `0x04`) on the curve:
1. `device` = `deviceId(publicKey)`; a device is added once; a revoked device is never re-added (it makes a new key).
2. A second `member`-role device MUST NOT be added until a `recovery` member exists (**Recovery Kit first**) → `RECOVERY_REQUIRED`.
3. At most one active `recovery` member. It may sign only `member.add` of role `member` (restore); it MUST NOT revoke. On the Hub it may read (`pull`, `ack`, `bootstrap`)
   but MUST NOT write the journal or a snapshot (`UNAUTHORIZED`): only `member`-role devices author envelopes and snapshots.
   At most **64 active members** (the recovery member included); a revocation wraps the new key for everyone who remains (1–64 wraps). An ordinary member may add a device only while
   **fewer than 24** are active; the Recovery Kit may continue to 63, so a vault that lost every device can still be restored (`membership.json`, `crowd`), after which the restored device removes the lost ones.
   A revocation MUST leave at least one active `member`-role device, or the new epoch would have no writer (`BAD_MEMBERSHIP`).
4. A revoked device that signs → `DEVICE_REVOKED`; an unknown signer → `UNAUTHORIZED`; a bad signature → `BAD_SIGNATURE`; anything else → `BAD_MEMBERSHIP`.

**4.5 Revocation.** After a `member.revoke`: the epoch is new, the Hub refuses appends of the old epoch
(`EPOCH_STALE`) and everything from the revoked device (`DEVICE_REVOKED`), and the revoked device holds no key
of the new epoch. It keeps what it already read (that cannot be undone); it can neither read nor write after.

## 5. Position keys

A node's place among siblings is `(parent, pos)`; siblings sort by `(pos, id)` comparing bytes. `pos` is
`key` or `key.suffix`; `key` is over `0-9a-z`, non-empty, never ends in `0`; `suffix` is 4–8 random characters
of that alphabet (breaks ties between devices that pick the same key). `.` sorts before every alphabet
character, so keys order first. `midpoint(a, b)` (`b = null` means no upper bound) is in
`src/pos.mjs` and `positions.json` (digit arithmetic: if `b` and `a` share a prefix, keep it; if the first
digits differ by more than one take `(da + db + 1) / 2`; else extend). Readers only compare strings.

**Bounded allocation.** A generated `key` is at most 24 characters (`keyBetween`; a whole `pos` stays far under the reducer's 64). `posBetween(beforePos, afterPos, suffix)` takes the whole
neighbouring positions. When no key fits — repeated inserts into one gap (about 120–140 in a row), or two devices that picked the same key and a third inserts between them — it reports
`POS_EXHAUSTED` (also when the two neighbours have the very same position, which siblings ordered by `(pos, id)` may) and the client **reindexes the parent**: `reindexCommands` computes the evenly spaced keys of `spread(count)` ONCE for
all siblings in their current order (one length, room to append, none ending in `0`) and cuts the `node.move` ops into commands of at most 256, applied in order, so one increasing key sequence results however long the list. The reducer never reindexes by itself. `positions.json` has the
counts, `spread`, `posBetween` and the failing cases.

## 6. Data model and reducer

**6.1 Nodes.** `{id, type, parent, pos, meta?, content?, layout?}`, types `profile space folder pin split tab`.
Groups (replaced whole, never merged field by field): `meta {name (1–256 bytes), icon? (≤ 64), theme? (≤ 64)}` for profile/space/folder;
`content {url (≤ 8192), title (≤ 2048), icon? (≤ 64), snooze?}` for pin/tab (`url` is the saved address for a pin). `snooze` (pins only; a tab's is ignored) is when a snoozed pin wakes, an integer of milliseconds since the Unix epoch, greater than 0 and before 2100 (< 4102444800000): later than now the pin is asleep (shown in its Space's Snoozed list, not among its pins), at or before now it is due (back among the pins, marked Due). A pin wakes by a `node.setContent` without `snooze`; opening a snoozed or due pin, Dismiss and Wake Now do that, so every device sees it wake. Only a pin in a Space snoozes: a Favorite (a pin under `fav:`) has none, and a pin that leaves its Space's pins (moved to `today:`, `archive:` or `fav:`) loses it, so the client that moves it also sends its `content` without `snooze`; a client that finds `snooze` on a Favorite or a tab may remove it. A client that does not show snooze keeps the field as it is when it rewrites a pin's `content` (the rewrite carries the group as the Hub has it). Snooze lives in `content`, which is replaced whole, so a snooze or wake that crosses a rename on another device can undo that rename (and a rename that crosses a wake can put the snooze back); the next change on either side settles it. `capture {hash, bytes, key, capturedAt, mode}` for pin/tab (reader version 3, 6.9): a saved copy of the page (a *snapshot*), whose sealed file is on the Hub under `hash`. `held {device, at?}` for a tab directly under `today:` (reader version 4, 6.10): the device that has it open, written only by the reducer. All lengths are **UTF-8 bytes** (the JSON Schema's
`maxLength`, which counts characters, is only an upper approximation);
`layout` for split (6.5): a **tree** `{orientation, children[], ratios[], focus}` whose children are member ids or nested branches `{orientation, children[], ratios[]}`, at most 4 members in all and branches nested at most two deep below the root
(`nested-split-layouts`). Placement `(parent, pos)` is a group too.

**6.2 Where a node may live.** (A node id is never `root` or `trash`.) profile: `root`·`trash`. space: a profile·`trash`. folder: a space·a folder·`archive:`·`trash`.
pin: a space·a folder·a split·`fav:<profile>`·`archive:`·`trash`. tab: `today:<space>`·a split·`archive:`·`trash`.
split: a space·a folder·`today:`·`archive:`·`trash`. `today:S`/`archive:S` need a space `S`; `fav:P` a profile `P`. A device's open tab (a tab with `held`, 6.10) lives directly under `today:S` only.
A node in `trash` keeps its subtree; trashing is a move and a later move rescues it.
**Where a page lives decides what it is.** Today holds tabs; Spaces, folders and Favorites hold pins; a split holds **pins** under a Space or folder and **tabs** under Today; the Archive and Trash keep whatever
the page already is. So pinning and unpinning (Cmd+D) is a `node.move` that keeps the node id: moving a `tab` under a Space, folder or Favorites makes it a `pin`, moving a `pin` under Today makes it a `tab`, moving a page into
a split makes it what that split holds, and moving a split makes its members what the new place holds. `create` states the type and is refused (`BAD_PARENT_TYPE`) if the parent cannot hold it. A split that dissolves (6.5)
therefore always leaves its survivor somewhere legal (`reducer.json`, `pin-and-unpin-keep-the-page-identity`, `split-legality`).

**6.3 Ops** (`schema/command.json`): `node.create`, `node.move`, `node.setMeta`, `node.setContent`, `split.setLayout`,
`node.trash`, `node.purge`, `collection.put`, `collection.delete`, from reader version 3 `node.setCapture` (6.9), and from reader version 4 `tab.close`, `tab.forget`
and the `hold` flag of `node.create` and `node.move` (6.10).

**6.4 Applying a command.** Commands are applied in `seq` order; **each op stands on its own**: an op that
cannot apply is a no-op and is noted (conflict log), the rest of the command stands. Codes: `INVALID_COMMAND`
(whole command ignored; it still uses its seq), `INVALID_OP`, `UNKNOWN_OP`, `TOMBSTONED`, `ALREADY_EXISTS`,
`PARENT_MISSING`, `BAD_PARENT_TYPE`, `NODE_MISSING`, `CYCLE`, `SPLIT_FULL`, `NOT_IN_TRASH`, `WRONG_TYPE`,
`CONCURRENT_OVERWRITE`, `STATE_FULL` (6.8), and from reader version 4 `NOT_OWNER`, `OPEN_TABS_FULL` and `REMOVED_IN_COMMAND` (6.10). After the last op, every split touched is normalized once (6.5).
- `create`: id not tombstoned and not present; parent exists and may hold the type; at most 4 members in a split.
- `move`: node exists; parent exists and may hold the type (for a split: and what the split holds); the node is not its own ancestor (**cycle → no-op**).
- `purge`: only a node in `trash`; removes its subtree and tombstones every removed id, so a late replay cannot resurrect it.
- `setCapture` and a `create` that carries `capture`: 6.9.
- Scalar groups: the later `seq` wins. If `baseSeq` is lower than the previous writer's `seq` and the writers differ,
  the op is a true concurrent edit: it still wins, and `CONCURRENT_OVERWRITE` is logged. The conflict log is informational:
  it is not in a snapshot and not hashed.
- **Collections** `settings extensions shortcuts routes boosts history` (and from reader version 4 `devices`, 6.10) hold keyed values (key a **string** matching `^[A-Za-z0-9_.:-]{1,64}$`; a number is `INVALID_OP`,
  value ≤ 4096 bytes of CJSON and nested at most 60 deep, since a value sits four levels below the root of the serialized state): last `seq` wins per key; `scope` `all|phones` rides with the value.

**6.5 Split normalization** (once per command, in id order; a split is also normalized when it is moved, so one rescued from the Trash is checked at once). Members are the nodes whose parent is the split, by `(pos, id)`.
The layout tree is reconciled with them, depth first: a leaf that is not a member, or repeats one already seen (first occurrence wins), is dropped; a branch left with no child is dropped; a branch left with one child
is replaced by it; members the tree does not mention are appended to the root in member order; a root that holds a single branch becomes that branch. A branch whose children changed in any of these ways (or whose `ratios`
has the wrong length or a zero) restarts its weights even; every branch's weights are scaled to integers summing to **10000** by largest remainder (ties to the lower index). `focus` not among the leaves becomes the
first leaf in depth-first order; `orientation` is `horizontal` or `vertical`. A split (not in the trash) with fewer than two members **dissolves**: a lone member takes the split's parent and `pos`, and the split moves to `trash`.

**6.6 Rebase.** See 7.2.

**6.6a A phone command that the Share extension queues** (`ios/CrescentMobile/Model/Outbox.swift`: `id`, `kind: pinURL`, `url`, `title`, `spaceID`, `profileID`, `origin`)
is one command: `id` = `cause` = the outbox `id` (the caller hands the core that durable id; the core never invents one for it, so a crash between the core's commit and the Share extension removing its file leaves a retry
with the same journal identity: resubmitting a command id the outbox or the replica already holds is a no-op that returns the existing command); `actor` = `{type:"user", name:"share-extension"}`; one `node.create` of a `pin` whose **node id is that same id**, exactly as the phone writes it
(`AppEnvironment.importOutbox` already pins with `id: command.id`, so later moves and renames from the phone address the same node), under the Space the **phone resolved before queueing** and stored in the command (`spaceID`, `profileID`: the Space the
person chose, else a Space of the same Profile, else the current Space — `AppEnvironment.destination(for:)`; the core does not resolve it), at a `pos` after the Space's last pinned child, with `content {url, title}`. `reducer.json` has the scenario `share-extension-pin`.

**6.8 State budget.** Every node and collection record has a size, an upper bound of its serialized form (a node: the lengths of `id`, `type`, `parent`, `pos`, 64, and the canonical length of its groups, `capture` and `held` included; a record: key, canonical
value and scope lengths, 32; a tombstone: id length, 4); `state.bytes` is their sum, kept incrementally. Every op that can grow a node or record (create, move, trash, set*, layout, put) is checked, and one that would take it past **16 MiB** is a no-op noted `STATE_FULL` — the same on every replica — so a snapshot (24 MiB limit)
always fits and a vault can always be backed up; ops that shrink the state are never refused (an op that touches a split — creating or moving a page into one, moving a split, setting a layout — is refused once the state is at or over the budget even if it adds no bytes of its own, because split normalization, which runs after the ops of a command, can grow a layout by about 1 KiB). That normalization can take the state past 16 MiB by less than the **slack of 512 KiB** (256 ops at most per command), so a serialized state is valid up to the budget plus the slack and a state the reducer produced always loads again. Clients show this as a visible failure before the person loses work.

**6.9 Captures (snapshots; reader version 3).** A pin or tab may carry `capture`, the reference to a saved copy of its page (`docs/page-snapshots.md`): `hash` (64 lower-case hex: SHA-256 of the
sealed file), `bytes` (the sealed file's length, 1 to 12 MiB = 12582912), `key` (the file's own AES-256-GCM key, 32 bytes, base64 as 2.2), `capturedAt` (milliseconds since the Unix epoch, greater than 0 and before 2100)
and `mode` (`page` or `reader`). Its `content` stays the page's own address and title, so a snapshot can always open its live page. The group is replaced whole:
- `node.setCapture {id, capture}` sets it, and `capture: null` removes it (the node becomes the plain pin or tab of its `content`). The node must be a pin or a tab (`WRONG_TYPE`); a malformed capture is `INVALID_OP`; the
  state budget applies (6.8); the later `seq` wins, as for every group (stamp `x`).
- `node.create` of a pin or tab MAY carry `capture`, so a snapshot appears in one op. Any other type with `capture` is `INVALID_OP`.
- A move keeps it, whatever the node becomes (a pin moved to Today is a tab with the same capture), and so do the Trash and the Archive.
- **Versioning.** A command that uses `node.setCapture` or creates a node with `capture` MUST carry `minReaderVersion ≥ 3`, and so the snapshot of any state that contains one does (3.5, 12): sealing a snapshot raises its `minReaderVersion` to what its state needs, and a reader refuses a snapshot whose state holds a capture but which says 2 (`BAD_SNAPSHOT`), so a version-2 reader never installs a capture it would drop. A v2 reader stops at it
  (`UPDATE_REQUIRED`); a v3 reader applies it. No device publishes a capture until the phones that read version 3 are out.
- **The file.** The device that takes a snapshot draws a random 32-byte key and seals the file: `nonce (12 random bytes) ‖ AES-256-GCM(key, nonce, aad = "crescent/v2/blob" 0x00 ‖ vault, file)`, the tag at the end. `hash` is
  SHA-256 of those sealed bytes. The key travels only inside `capture`, which is itself sealed in the journal: the Hub stores bytes it cannot read, and any member that can read the tree can open the file, whatever epoch it
  joined at (a per-epoch key would lock out phones paired after a revocation, 8.5). The file goes up **before** the command that names it (8.8); a reader that finds a capture whose file the Hub does not have treats it
  as not there yet and asks again later.
- **Deleting.** Removing a capture (setCapture null, a purge) does not touch the file, and **no member deletes a file just because nothing names it**: a member that still has a file a capture needs puts it back when the Hub does not (8.8), and apart from "Delete all snapshots" (below) the only deletions are the two a desktop Hub makes. A desktop Hub deletes a file in two ways: when a Profile's purge names it (below), and by its own **sweep**, which deletes a file once **no node of the tree has named it for 30 days** (8.8). "Named" means the `capture.hash` of any node in any container: a Space, a folder, Today, Favorites, the Archive, a split, the Trash (a node in the Trash still names its file until it is purged), an open tab. The TypeScript Hub (`packages/hub`) has no sweep and keeps every file. "Delete all snapshots" is the `settings`
  record `snapshots.deleteBefore` (milliseconds): every device removes the captures taken before it and deletes their files; a capture taken after it, by a device that had not heard of it yet, stays.

**6.10 Open tabs on each device (reader version 4).** A device publishes the tabs it has open in each Space as `tab` nodes directly under `today:<space>` that carry
`held {device, at?}`; the other devices show them as a read-only list labelled with that device (a computer's sidebar says "On your other computers"), never as their own tabs. `docs/device-open-tabs.md` has the
design, what each client does, and the rejected options.
- **What is shared and what is not.** Shared: the entry (id, Space, `pos`, `content {url, title, icon?}`, which device has it, and when it last changed it). Never synced: the tab
  itself on each device (1). A tab under Today **without** `held` is a *shared Today row* as before (a pin unpinned without `hold`, an import): every device may move or trash it,
  and opening it on a device makes a tab of that device only.
- **The holder comes from the envelope.** `node.create` of a `tab` under `today:S` with `hold: true` makes it the open tab of the envelope's `device`, with `at` = the command's `at`;
  `node.move` with `hold: true` of a pin or tab into `today:S` does the same (unpinning on that device). An op cannot carry `held` (`INVALID_OP`): no device can name another as holder.
  `hold` other than `true` is `INVALID_OP`; on anything but a tab it is `INVALID_OP` in a create, on anything but a pin or tab `WRONG_TYPE` in a move; `hold` into anything but `today:S`
  (a split under Today included) is `BAD_PARENT_TYPE`, and this is decided **before** a split's capacity is looked at: a `hold` create or move into a full split is `BAD_PARENT_TYPE`, never `SPLIT_FULL`.
- **Only the holder writes it.** `node.move`, `node.setContent`, `node.setCapture`, `node.trash` and `tab.close` of a held tab from any other device are `NOT_OWNER` (no-op, noted), whatever the
  command's `minReaderVersion` (only a version-4 replica ever holds such a tab). There is no remote control of another device's tabs. Every op of the holder on it sets `at` to the command's `at`
  (a command without `at` keeps the old one).
- **Where it may go.** The holder's move to another `today:S2` keeps it held. A move to a Space, folder or Favorites makes it a **pin** with the same id and no `held` (Cmd+D, 6.2): on the
  other devices the grey row turns into the pin, never both. A move to `archive:`, the Trash or a split under a Space makes it an ordinary page there without `held`. A move into a split
  **that sits under Today** is `BAD_PARENT_TYPE` (a split's tabs are shared; a device publishes the members of its own splits one by one). Where the split sits decides, not what its
  members are: a split in the Archive or the Trash whose members are tabs takes the holder's open tab like any page (it becomes a plain member there and loses `held`), subject to
  the split's room (`SPLIT_FULL`) as for any move.
- **`tab.close {id}`** (the holder closed the tab): the node must be a held tab (`WRONG_TYPE`) of the sender (`NOT_OWNER`); it is removed **with no tombstone** — only its device ever
  writes it, in `deviceSeq` order, so nothing late can bring it back, and closing many tabs does not grow the state.
- **An id a command removed is not made again in it** (`REMOVED_IN_COMMAND`). Within one command, once `tab.close` or `tab.forget` has really removed a node (an op that fails, `NOT_OWNER` or `NODE_MISSING`, removes nothing),
  a later `node.create` of that id is a no-op, whatever it makes (a held tab again, a pin, a plain tab), noted in the conflict log. This holds for an id the command itself made and then closed, too. Without the rule a close leaves no
  tombstone, so the same id could be a different node (another Profile's, another type) before and after one command, and a reader that learns what a command did by comparing the tree before and after it
  (the desktop Hub's history, which a Profile's purge reads; a node there only after was made, one there only before was removed, one in both kept its place) could not tell a removed and a made node from one that stayed. Across commands nothing changes:
  a later command may use the id, and the node it makes is a new one. A purge tombstones its ids (`TOMBSTONED`, as ever) and below version 4 `tab.close` is an unknown op that removes nothing (`ALREADY_EXISTS`), so no older
  reader's rule changes. Vector `open-tabs-id-removed-in-command`.
- **`tab.forget {device}`** removes every held tab of `device`, with no tombstones (nothing to remove is not noted). Any member may send it; a client sends it only for itself (it stops
  sharing its tabs, signs out) or for a device that was revoked or has been silent for 90 days (no `at` newer): the device that signs a `member.revoke` sends it at once for the revoked device.
  A device that is still alive and finds its entries gone publishes them again (the same ids may be used again).
- **A Space that holds another device's open tab is not purged under it.** Only the holder writes its tab, and `node.purge` of the Space tombstones the tab's id (a purge removes a subtree and
  tombstones every id in it, whoever holds it), after which the holder's next write of it is `TOMBSTONED` and the row, its id and its capture are lost. So a host that purges a deleted Profile's
  nodes (the desktop Hub's purge, `PurgeNow`) never purges a Space while a device that is an **active member** still holds a tab under it, and sends no op that names the tab (`NOT_OWNER`):
  it waits (`IN_USE`, naming the holding device and the tab) until the holder has moved the tab out of the Space or closed it. A device that was revoked, or is no longer an active member, holds
  nothing that blocks: its tabs go with the Space (and a stale pin of the host's own that a phone unpinned into the Space is the phone's tab and nothing the host shows: only membership decides). A device that is silent but still a member holds the purge until it is revoked or its tabs are forgotten (`tab.forget`).
  The host reads who is a member (the Hub's own journaled records, not a replica that may be behind) and what is in the tree **at one journal head** (the same head for both reads), or holds the look and makes it again (`CHANGED`): a device that joined between the
  two reads must not have its open tab purged as if no one held it.
- **Files of open tabs are not deleted by a purge or a compaction; the Hub's sweep reclaims them after 30 days.** A tab that closes (`tab.close`, `tab.forget`) leaves its capture's file on the Hub, and so does one that goes with the Space it sits
  in when that is purged: a phone's Archive keeps its own copy of the page after the tab is closed (below), but a command that names the page may still be queued on a phone for a long time, and the Hub cannot tell. A compaction deletes no file. What reclaims these files is
  the desktop Hub's **sweep** (8.8): 30 days after no node of the tree names such a file, it is deleted, and a device that still has the file and whose command arrives late puts it back (8.8). **A client's Archive MUST keep its own copy of every page it
  keeps** (the sealed file, and the capture that opens it, taken when the page enters the Archive): the Hub's file is not what the Archive reads, so the Hub deleting it costs the Archive nothing. This also covers a Hub that was made by a move
  and one whose history had to start from the Hub's snapshot (`desktop.history` `keepFiles`): such a Hub cannot know which files earlier, now closed open tabs named, so a **Profile's purge** on it still deletes no file at all (the deleted Profiles' saved pages stay until the sweep reclaims them); the purge still removes the nodes and waits as ever, with an empty file set. A `keepFiles` Hub sweeps like any other: the sweep counts as named what the tree names now and every hash named in an entry since the last sweep's head, and after a read from the Hub's own snapshot (when the history behind the last sweep's head is gone) it counts every file as named once (8.8); files noted for deleting before a Hub came to keep every file are let go of, untouched, so no purge waits on them. The history's `base`, kept at each compaction, carries the `heldFiles` set and the `keepFiles` flag as they were then, so losing only their own notes loses nothing. A Profile's purge deletes the files of the saved pages (pins) of the nodes it removes, as before, unless a node that stays still names one, **and never a file
  that an open tab has named**: the desktop Hub keeps a durable set of the hashes of every capture a held tab has had (read off the tree after each command, so it survives compaction and every purge; it holds only
  hashes and grows with the distinct captures of open tabs), and no purge's file set, noted or deleted, includes one of them, whoever else names it and whether or not the tab is still open (the sweep, not the purge, reclaims them once nothing names them). The purge of a pin
  whose only other reference is an Archive entry is unchanged from before open tabs: an entry that is a node of the tree (`archive:<space>` of a Space that stays) names the file, so it stays; one the tree does not
  have (kept on a phone alone) cannot be seen, and the file goes with the pin, as it always did (the phone's own copy is the Archive's).
  The history a purge reads is what the reducer reports of each command (an implementation reads it from the reducer itself, never from what the ops say or by replaying them): a node it made has its place and file as the reducer
  left them, one it removed keeps nothing under its id, one put into the Trash was last live in the Profile it was in just before, so ops the reducer refused, split normalization or the order of ops cannot change it.
- **Limits** (`OPEN_TABS_FULL`, checked before `STATE_FULL`): per device at most **200** held tabs in one Space, **500** in all, and **256 KiB** of their node sizes (6.8). An op that would
  take its device past one is a no-op; one that shrinks always applies. A device publishes its most recently used tabs first and stays under the limits itself.
- **Device labels.** The collection `devices` holds `{name (1–64 bytes), platform? (^[a-z0-9]{1,32}$)}` under the device's own id, no `scope`; a `collection.put` under another device's id is
  `NOT_OWNER`, any other shape `INVALID_OP`; any member may `collection.delete` one (cleanup after a revocation). The name is what the person calls the device ("Study Mac mini", "iPhone"; a computer's default is the name its system has for it, else "Computer"); it
  travels only inside sealed commands and snapshots, like every node.
- **Versioning.** A command that uses `hold`, `tab.close`, `tab.forget` or the `devices` collection MUST carry `minReaderVersion ≥ 4`; sealing raises it (as for captures, 6.9), and a snapshot
  of a state with a held tab, or with a `devices` collection (a device label, or the key alone with no label in it), says 4 (`BAD_SNAPSHOT` if it says less): what a version-3 reader
  cannot take is the unknown collection, whether or not it has a record. (Writers never produce an empty collection; the rule is for the snapshot that has one all the same.) Inside a command marked lower they are what a version-3 reader makes of them: `hold` makes the op
  `INVALID_OP`, `tab.close` and `tab.forget` are `UNKNOWN_OP`, a `devices` op is `INVALID_OP`. A version-3 reader stops at the first such command (`UPDATE_REQUIRED`, 3): it keeps what it
  had, shows that an update is needed, and its own outbox keeps queueing. There is no reader-version gate (owner, 2026-12-09): a device publishes open tabs without waiting for older phone builds, none of which is in use outside testing.
- **Privacy.** A device never publishes a private window's tabs, nor a page that is not `http:`/`https:`, nor a user name or password inside an address. Addresses and titles are sealed in
  the journal like pins' (3.2). Vectors: `open-tabs.json`.


**6.11 Theme records.** A desktop may keep a person's own themes the same on their computers. A theme is a folder with at most two text files, `colors.toml` and `crescent.toml`, and an
optional empty file `light.mode`; it travels as records of the `settings` collection, written with `collection.put` and `collection.delete` (no new op, collection or reader version: `minReaderVersion` stays 2, and a client that
does not do themes keeps the records and ignores them). Sync is opt-in per computer. Nothing else of a theme folder travels. Which theme a Profile or Space uses travels as a look record (6.13).
- **Id.** The folder's name: `^[a-z0-9][a-z0-9-]{0,31}$`, and not reserved (`prism`, `afterglow`, `lumen`, `eclipse`, `meridian`, `omarchy`). A record whose id fails either test is ignored.
- **Payload.** The CJSON of `{"colors": <text of colors.toml>, "light": true, "toml": <text of crescent.toml>}`, each member present only if the folder has that file; at least one of `colors` and `toml`. Texts are UTF-8 without NUL.
  At most **24 KiB** (24576 bytes). No file name comes from the data.
- **Records** (all with `scope: "all"`):

  | Key | Value, exactly these members |
  | --- | --- |
  | `theme.<id>` (head of a live theme) | `{"v":1, "hash": <64 lower-case hex: SHA-256 of the payload>, "bytes": <payload length, 1–24576>, "parts": <n, 1–9>}` |
  | `theme.<id>:<i>`, i = 0 … n−1 | a string: the base64 (2.2) of the payload, cut into pieces of at most 4000 characters; the last may be shorter |
  | `theme.<id>` (head of a deleted theme) | `{"v":1, "deleted": true, "hash": <of the version deleted>}` |

- **Writing.** One theme is **one command**: the head, every part, and `collection.delete` of each part row the vault has that the new version does not use (all of them for a deletion). It therefore applies at one `seq`, and the
  later `seq` wins (6.4). The actor is `{"type":"user","name":"theme-sync"}`. A vault holds at most **64** live themes and **1 MiB** of payload; a client does not send a new theme past the first limit, nor a change that
  makes the payload total larger than the second. A change that does not make it larger is sent even when the vault is over (two clients can fill it at once). Nor does a client send a command that could take the synced
  state past its budget (6.8): the reducer would drop its ops one by one and leave half a theme, which reads as ignored.
- **Reading.** Records are untrusted input: any member can write them. A live theme is taken only if its head has exactly the shape above, parts 0 … n−1 are strings of at most 4000 characters that join to `bytes` bytes of canonical
  base64 with that `hash`, the payload is canonical and has no other member, and each file parses as TOML. Otherwise the head is **ignored**: nothing is downloaded or removed for it, except that a client deletes a half-written head of its own when the folder is removed here (part rows the head does not count are ignored
  too). A head with an integer `v` other than 1 is a later format: ignored, and **never overwritten or deleted** by this version.
- **Deletion** is only ever the explicit record. A record that is missing means "never sent" and deletes nothing, so an old backup or a new vault removes no theme.
- **Client rules.** A client remembers, per vault, device and themes folder, and for each theme, the hash its folder and the record last had in common; after it sends, the remembered version is the one sent. It does nothing about a
  theme while a command of its own for it waits for the Hub, while the folder is one it may not touch (linked, unreadable, changed or removed within the last 10 seconds), or when the head is a later format. It sends only a theme
  that can travel and loads. A folder equal to a live record is in step, and that version is remembered. Otherwise:
  - **Nothing remembered.** A live record is downloaded where there is no folder (up to 64 theme folders); beside a different folder it is left alone: two themes of one id with nothing in common. A deletion on record leaves a folder
    holding the deleted version as it is, unsynced; any other folder is sent. Where there is no record, or only an ignored head, the folder is sent. A record that is missing is never a deletion.
  - **Folder changed** since the remembered version: it is sent, also over a newer record or a deletion (an edit beats a deletion, and the last version to reach the Hub wins).
  - **Folder unchanged:** it follows the record. Another live version replaces it; a deletion removes it. An ignored head changes nothing here and is not written over: it may be a newer client's work. A missing record is no deletion: the folder is sent.
  - **Folder removed here:** the theme is deleted in the vault only if the record is still the remembered version; a newer live record is downloaded. A themes folder that is not there deletes nothing, and an unreadable or linked one is not synced at all.
  - **Only ever sent.** A theme this client only sent, whose record it has not seen holding that version (live or deleted), counts as nothing remembered once anything else is there: another computer's theme of the same id does not replace it,
    and it does not go over that theme.
- **A send the vault did not take** (the state was full: the record is as it was, or has the new head without all of its parts). While the folder and the record are as they were, it is not made again, except once each time the
  synced state reads smaller than the largest size the client has seen since the send (this computer's own commands still waiting count towards that size, so their confirmation can also allow the one retry), and then only if it fits. A record written again counts as changed even when it says the same: the client compares the head row's journal `seq` where it
  knows it (a serialized state carries none, so after a restart such a rewrite can go unnoticed). Removing the folder deletes the version the send went over, or the half-written head it left. Once either side changes, the rules
  above apply with the version sent as the remembered one: an edit the vault did not take **gives way to a later edit from elsewhere**, and the client keeps a copy of it, **but not to the deletion of the version it was sent over**,
  after which it is sent again. (The deletion of a still later version removes it, with a copy kept.)
- **What never deletes.** The first pass after sync is turned on deletes nothing: what is remembered from before may not delete until it is in step again. When the themes folder is not the one remembered, nothing remembered counts
  and the client forgets it. When every remembered theme the vault still has (two or more) has gone from a computer at once, none of their deletions is sent until the person confirms them; one the person has not confirmed stays held
  even when others return. Before a client replaces or removes a theme's files it keeps a copy. The reference of these rules is `native/core/sync/theme_sync.h`.
- **A joined desktop** (not the Hub) sends of the collections only this (and the icon puts of 6.12, the look puts of 6.13, its own computer record of 6.14 and the entry rows of 6.15, each in commands of their own): commands made entirely of `collection.put` (with the shapes above, `scope: "all"`) and `collection.delete` on `settings` keys
  `^theme\.[a-z0-9][a-z0-9-]{0,31}(:[0-9])?$` with an id that is not reserved. It checks this when it queues a command and again before it sends it.
- `vectors/theme-records.json` has the payload, hash, records and commands of sample themes, a deletion, what a reader makes of bad records, and the ops a joined desktop may and may not send.

**6.12 Site icon records.** A desktop may share the small icon of each page a person keeps, so that a computer that joined the Hub shows pinned pages and Favorites with their icons before it opens them. Icons are records of the `settings`
collection written with `collection.put` and `collection.delete`, exactly as theme records are (6.11): no new op, collection or reader version, `minReaderVersion` stays 2, and a client that does not do icons (the phones, an older desktop) keeps the records and
ignores them. The pages are the pins in Spaces and folders, the pins of splits under them and the Favorites (`fav:`) of a Profile; never a Today tab, and nothing under `archive:` or `trash`. Cookies and site storage are not involved.
- **Records** (all with `scope: "all"`; the keys match `^[A-Za-z0-9_.:-]{1,64}$`, so a key of either kind is 37 or 41 characters):

  | Key | Value, exactly these members |
  | --- | --- |
  | `icon.<img>` | `{"v":1, "size":32, "png": <canonical base64 (2.2) of a PNG>}` |
  | `iconpage.<page>` | `{"v":1, "img": <img>}` |

  `<img>` is the first 32 lower-case hex digits of SHA-256 of the PNG's bytes, so one picture is stored once however many pages show it. The PNG is exactly **32 x 32** pixels (its IHDR says so; a sender scales to it and encodes it again, and never sends
  a picture it fetched from the network for this purpose). The value is at most **4096 bytes** of canonical JSON (6.4), which leaves at most **3051 bytes** of PNG; a picture that does not fit is not sent.
  `<page>` is the first 32 lower-case hex digits of SHA-256 of the UTF-8 bytes of `"<Profile id>\n<canonical address>"`, where the Profile id is the **node id of the Profile in the vault** (`[A-Za-z0-9_-]{1,128}`, never `root` or `trash`) and the canonical
  address is the saved address of the page as below. A page is keyed per Profile, so two Profiles never share a mapping (Profiles are isolated), and by page and not by site, because one site can show different icons on different pages.
- **The canonical address** is the string `content.url` of the pin (6.1), read as bytes, and nothing is parsed or decoded beyond what is said here (no percent-decoding, no dot segments, no IDNA), so every implementation gets the same bytes. It has none (the page has no
  icon record) if: it is not well-formed UTF-8, is empty or longer than 8192 bytes, or holds a byte `0x00`–`0x20`, `0x7F` or a backslash. Otherwise: (1) the scheme is `http` or `https` in any case and is followed by `//`, else none; it becomes lower case.
  (2) The authority is what follows up to the first `/`, `?` or `#`; a user name and password, everything up to and including its **last** `@`, are dropped. (3) A host in brackets (`[`…`]`) may be followed by `:` and a port; any other host has no `:`, `[` or `]`; an empty host
  (or `[]`) is none. ASCII `A`–`Z` in the host become `a`–`z`; every other byte stays. (4) A port is empty (then it is left out), or 1–5 ASCII digits whose value is 1–65535; it is written in decimal without leading zeros, and left out when it is the scheme's own (80 for `http`, 443 for `https`); anything else is none.
  (5) The fragment, from the first `#`, is dropped. The path is up to the first `?` and stays as it is, `/` if it is empty; the query, from the `?` on, stays as it is (an empty `?` stays). The result is `scheme://host[:port]path[query]`. `vectors/icon-records.json` has the cases, UTF-8 ones included.
- **Reading.** Records are untrusted input: any member can write them. `icon.<img>` is **live** only if the value has exactly the members above, `v` 1, `size` 32, a `png` in canonical base64 that decodes to 33–3051 bytes, the whole value is at most 4096 bytes, SHA-256 of the bytes begins with `<img>`, and the bytes
  are a PNG signature and an IHDR of 32 x 32. `iconpage.<page>` is live only with exactly `v` 1 and an `img` of 32 lower-case hex digits. A record with an integer `v` other than 1 is a later format: ignored, and **never overwritten or deleted** by this version. Any other record of these keys is **broken**: ignored; a sender may replace it (below), and a Hub desktop may delete it. Records
  whose key is not one of the two shapes are not icon records. Before anything is drawn, the client decodes the PNG in a sandboxed decoder that checks the signature, that the IHDR says 32 x 32, and the pixel and output sizes **before** it allocates, with bounded work; pictures come back as pixels and are encoded again for the browser's icon store. A picture that does not decode to exactly 32 x 32 is ignored. A mapping whose image is not live is
  ignored, and it is not an error: the image may only be on its way. A client gives a received picture to a page only where the page has **no icon of its own**, and the icon store itself decides that in the very step that writes it (a lookup made earlier is not trusted: the page may have been visited since, and the same picture is
  offered for the page's address without its fragment too, which may have an icon of its own); it never overwrites one. A picture that does not decode is not tried again in the same session.
- **Who writes.** A desktop that holds an icon for a page it keeps sends it **only for a missing or a broken mapping**: there is no `iconpage.<page>` record, or it is broken, or it is live and names an `icon.<img>` that the vault does not have or that is broken (the sender then writes its own picture
  and points the page at it). It sends the picture of that **exact page in that Profile** that its own icon store already has, and only one stored at **32 pixels or more** across (a smaller one, such as the 16 pixel icon of a computer with a 1x screen, would be enlarged and look blurred on every computer that shows it, so nothing is sent for that page); it never fetches one. A live mapping is not changed because a computer has a newer picture (there is no "fresher artwork" rule), and a record of a later format is not touched. A client does not queue a write of a key that one of its own waiting commands writes, and
  sends the `icon.<img>` of a command only when the vault has no live or waiting row for it; when two computers write a first mapping, the journal's order settles it. The actor is `{"type":"user","name":"icon-sync"}`. Every op of such a command is a put (a Hub desktop's clean-up is the only deletion, below).
- **Commands and budgets.** A command carries whole pages: the image record (unless the vault has it) and then the page record, for each page. It holds at most **256 ops** and its canonical JSON is at most the command limit of section 3 (**128 KiB**) less 4 KiB of room for what the client adds; a writer fills commands in order and starts another when either limit would be passed. The vault holds at most **2048** `iconpage.` records, **1024** `icon.` records and **3 MiB** of PNG bytes in the live
  `icon.` records; a client never sends past these, and not a command that could take the synced state past its budget (6.8) **less 2 MiB of headroom** (14 MiB of the 16 MiB): icons never use the last of the budget, which is for what a person does. (`vectors/icon-records.json` `limits.stateHeadroomBytes`.) It counts the rows as 6.8 does (key, canonical value, scope and 32, so the base64 and the row overhead count), the rows its own waiting commands add included, and a row it replaces for what the replacement adds. An op the reducer refuses with `STATE_FULL` leaves the record as it was; the page is written again when the state has become smaller (the client sees it as a missing mapping or
  an image the vault does not have).
- **A joined desktop** (not the Hub) sends of the collections, besides the themes of 6.11 and the records of 6.13 to 6.15, only this: commands made entirely of `collection.put` ops on `settings` whose key is `^icon\.[0-9a-f]{32}$` or `^iconpage\.[0-9a-f]{32}$`, `scope: "all"`, and a **live** value of the shape above for that kind (exactly the members, the hash of the image, 32 x 32); never a delete. It checks this when it queues a command and again before it sends it. A command that mixes these with theme ops or anything else is refused whole.
- **Clean-up.** Only the **Hub desktop** deletes, in one command per batch (the same limits) by the same actor, at most once a day. It deletes an `iconpage.` record whose page no pin or Favorite of the vault holds any more, and an `icon.` record that no `iconpage.` record names, not counting those it deletes in the same run (so the picture only deleted pages showed goes with them). What is held is worked out from the vault's confirmed state: pins and Favorites whose ancestors are confirmed to lead to a Profile, a folder, a split or a Space that is not under `archive:` or `trash`; a record
  waits **7 days** after it was first seen unreferenced before it is deleted, and is not deleted if it is referenced again or has a waiting command of this computer's; it never deletes a record it reads as a later format, and it deletes nothing while the confirmed state is not whole (a bootstrap, a Hub that is being moved). A broken record is deleted like an unreferenced one. A pin made on another computer may be spelled in the vault another way than this browser writes it (6.12 keys the page by the saved address as the vault has it, and a computer writes a mapping under its own spelling), so the Hub desktop also counts as held the pages its own browser keeps, under each spelling the browser uses. It
  remembers when it first saw each record unreferenced only while its passes are less than 2 days apart: after a longer gap (the Hub was elsewhere and came back, or the browser was not run) it forgets them all and the 7 days start again.
- `vectors/icon-records.json` has canonical addresses, page and image keys, values, commands, what a reader makes of records, the ops a joined desktop may and may not send, and a snapshot and its tail: the state after any prefix of the commands, saved and loaded, and the rest applied, is the state of a full replay.

**6.13 Look records.** How a Profile and its Spaces look is kept the same on a person's desktops, so that a computer that joins a vault looks like the one the library came from. Looks travel as records of the `settings` collection
written with `collection.put`, as theme records do (6.11): no new op, collection or reader version, and a client that does not do looks keeps the records and ignores them.
- **Keys** (all with `scope: "all"`): `look.<node>` for a Profile or a Space, `layout.<node>` for a Profile. `<node>` is the first 32 lower-case hex digits of SHA-256 of the UTF-8 bytes of the node's id in the vault (an id can be longer than a key).
- **Values** are objects of at most 4096 bytes of canonical JSON (6.4) with `"v":1` and only integers, strings, booleans, arrays and objects:

  | Key | Members beside `v` |
  | --- | --- |
  | `look.<Profile>` | `theme` (the theme's id), `options` (what was set for it), `mode` (`"spectrum"` or `"mono"`, for the theme that has it) |
  | `look.<Space>` | `look` (the theme's id and options, for a Space with a look of its own), `color`, `color2` (`#RRGGBB`) |
  | `layout.<Profile>` | `tabs`: `"side"` or `"top"` |

  `{"v":1}` alone says the node has no look of its own (one that was taken off). A record whose `v` is another integer is a later format: ignored, and **never overwritten** by this version. Records are not deleted.
- **Reading.** Records are untrusted input: a client uses a theme id only if it names a theme it has or the options say what it was, colours only of the shape above, and leaves out what it cannot read. A theme that is not on the computer is kept by its id, as a choice of
  a removed theme is.
- **Client rules.** A client remembers, per vault and key, what its own look and the record were when they last agreed. It does nothing about a key while a command of its own for it waits for the Hub, and it sends a look only once the person has stopped changing it.
  - **Nothing remembered.** The record is used. The exception is the Hub desktop, or on a hosted vault the desktop that made it: where it has a look of its own, that one is sent. Where there is no record, a look the person chose is sent; a default never is.
  - **Changed here** since: it is sent, also over a newer record (the last one to reach the Hub wins). **Only the record changed:** it is used.
  - **A layout** is sent only by the desktop named in the exception above, and used by another only where nothing was chosen there, once: where a computer has its tabs is its own afterwards.
- The actor is `{"type":"user","name":"look-sync"}`, a command holds at most **64** ops, all of them such puts, and a vault holds at most **1024** look records. A joined desktop may send exactly that, and its guard checks it when the command is queued and again before it is sent.

**6.14 Computer records.** A desktop that has turned a config sync switch on says so in the vault, so that a computer's Settings can say which of a person's computers has turned a switch on and which needs a newer Crescent. The record is one row of the
`settings` collection written with `collection.put`, as the records of 6.11 and 6.12 are: no new op, collection, scope or reader version, **`minReaderVersion` stays 2 and MUST NOT be raised for it**, and a client that does not know it (the phones, an older desktop)
keeps the row, counts it in the state budget (6.8) and ignores it. It grants nothing: no computer does anything because of another's row.
- **Record** (`scope: "all"`):

  | Key | Value, exactly these members |
  | --- | --- |
  | `dev.<device id>` | `{"v":1, "os":"macos"\|"linux"\|"windows", "name": <1 to 64 bytes of UTF-8>, "cfg": <1 to 999>, "on": [<switch>, …]}` |

  The key is `dev.` and the writer's own device id (2.3): 26 characters, inside the key pattern of 6.4, and nothing after it (`dev.<id>:0` is no record). `name` is well-formed UTF-8 of 1 to 64 **bytes** with no control character (U+0000 to U+001F, U+007F): what a person sees as the computer's name.
  `cfg` is the config sync level the writer speaks (1 in the first build that writes it). `on` lists the sync switches that are on at that computer: distinct strings of `^[a-z]{1,16}$`, sorted by byte value, at most 8 of them; the names are `"themes"` (6.11) and `"customizations"` (6.15).
  **A reader keeps names it does not know.** A usual row is under 200 bytes and the largest possible one is well under the 4096 bytes of 6.4; it is counted in the state budget like any row. The actor is `{"type":"user","name":"config-sync"}`.
- **Reading.** Records are untrusted input: any member can write any key. A row is used only if it has exactly the shape above, its `scope` is `all` (a `phones` scope, or a missing scope, is not this record), **and** its device is an active member of the vault (the members the chain of section 4 gives, as the `status` of a desktop lists them). Anything else is ignored: a row that is not exactly this shape (a missing,
  extra or mistyped member, a value outside a limit, `on` not sorted or with a name twice, a scope other than `all`) is **broken**; a row whose `v` is an integer other than 1 is a **later format**, which a client ignores and **never overwrites**, whichever scope it has. A row of a revoked device, or of a key no member holds, is ignored. A name that contains `@` is not shown: the list says `Computer` instead, so an email address never reaches `config-status.json`.
- **Who writes.** A desktop writes only its own key. It writes when the account link of its config folder is in force (`docs/plans/v0.2/sync-phase-1.md` 4.1) and either a sync switch is on there or the vault already holds its row (live); so a computer that never opted in writes nothing, and one that turned
  every switch off corrects its row to `"on":[]`. It writes at the first pass after the browser starts, when a switch changes and when the link changes; only when the row would differ from the one the vault has (a row it has just written is not written again), and not while a command of its own
  for the key still waits for the Hub (what does wait is flushed, pinned to that vault). It does not write while a Move of the account link is running or was not confirmed, nor while the place is held. Before it writes, the row's added cost has to fit in the state budget the records answer reported, and a replacement that costs no more than the row already held (a JSON null value counted at its real cost) is sent even when that state is already over the budget (6.8). The command names the row it was planned from, and the core refuses the write (`STALE_RECORD`) if that row, or a command already waiting for the key, has changed by the time the command is accepted. The `STALE_RECORD` guard is a local desktop check, not a Hub wire rule. The name it writes is not an email address: a name containing `@` is written as `Computer`. With every switch off it writes only over a live row that differs; a broken row is not written over then. It never writes a row of a later format over one. Nothing deletes a row: a revoked device's row is ignored by the reading rule.
- **A joined desktop** (not the Hub) may send exactly one op of this kind, **alone in its command**: a `collection.put` on `settings` of its **own** key `dev.<its device id>`, `scope: "all"`, no other member of the op, with a live value of the shape above. Never a delete, never another device's key, never a second op, never beside a theme op, an icon op or a node op.
  It checks this when it queues a command and again before it sends it; a command that breaks it is refused whole.
- **Why not the `devices` collection** (6.10): it needs reader version 4 and has a fixed shape, so a computer of version 2 or 3 would stop at the command.
- `vectors/dev-records.json` has the rows and their commands, what a reader makes of rows (live, later format, broken), which rows are used, the ops a joined desktop may and may not send, what a computer writes from its switches and the row the vault holds, and a journal of such commands that a reader of version 2 and a reader of version 4 both
  open and apply to the same state hash.

**6.15 Entry records.** A desktop may keep single entries of a person's config files (one setting, one rule, one menu node, one command) the same on their computers. One entry is one row of the `settings` collection, written with `collection.put`, as the records
of 6.11 to 6.14 are: no new op, collection, scope or reader version, `minReaderVersion` stays 2, and a client that does not know these rows (the phones, an older desktop) keeps them, counts them in the state budget (6.8) and ignores them. Values travel, not the
text of a file: no comment, no order and no spacing. Sync is opt-in per computer; the switch is `"customizations"` in 6.14.
- **Keys** (all with `scope: "all"`): `cfg.<kind>.<id>`. The kind goes up to the next dot, and all the rest is the id.

  | `<kind>` | `<id>` | The entry's value |
  | --- | --- | --- |
  | `set` | one of `appearance.page_frame`, `appearance.favorite_columns`, `appearance.dim_unloaded`, `appearance.tab_size`, `appearance.tab_spacing`, `sidebar.side`, `sidebar.edge_reveal`, `peek.size`, `peek.dim` | the setting: a boolean, an integer or a string |
  | `rule`, `panel`, `widget` | `^[a-z0-9][a-z0-9_-]{0,47}$` | an object: the fields of the entry's table |
  | `menu` | 1 to 4 parts of `[a-z0-9_]+` with a dot between them, at most 48 bytes in all | an object: the node's own fields; a child node is an entry of its own |
  | `mode` | `^[a-z0-9][a-z0-9-]{0,31}$`, not `off` | an object: the whole file of the mode |
  | `cmd` | `user.` and 1 or more parts of `[a-z0-9_]+` with a dot between them, at most 56 bytes in all | an object: the command's fields without `id` |

  Any other key that begins with `cfg.` is **not known**: its row is ignored and never written, and counts for the limit below. So a setting that is not in the table does not sync, whoever sent it.
- **The two shapes** of a row's value, exactly these members:

  | Row | Value |
  | --- | --- |
  | live | `{"v":1, "value": <the entry's value>}` |
  | deleted | `{"v":1, "deleted": true, "hash": <64 lower-case hex: the version that was deleted>}` |

  An entry's value holds no `null`, at any depth. The **version** of an entry is SHA-256 of the CJSON of its value, without the wrapper. A live row does not carry it: the reader computes it.
- **Sizes.** The value of a row, wrapper included, is held to the limits of 6.4 (4096 bytes, nested at most 60 deep). There are no parts: an entry that does not fit is not sent. A row counts as in 6.8 (key, canonical value, scope, 32), so one that somebody wrote with the scope `phones` or with none counts 3 more or 3 less than with `all`.
- **The limit of all rows** is **1 MiB** (1048576) for all `cfg.` rows of a vault together, deleted ones and those with a key that is not known included. It is a rule for who sends. No Hub and no reducer checks it, and a reader takes rows past it as any other. A desktop asks it when it makes a command and again before it sends one:
  *growth* is what the new row counts for, less what the row it replaces counts for in the state (0 when there is none). A row whose growth is not above 0 may always be sent. Any other may be sent only if the synced state with the growth is not past its budget (6.8), where the reducer would drop it, and, if the new row is
  live, only if all `cfg.` rows with the growth are not past 1 MiB. So a deletion may take the total past the limit, or a full vault could never be made smaller. Two writes at once can too, when each was let through before it saw the other. Then only deletions and rows that do not grow are sent, until the total is below it again.
- **Deletion** is only ever the second shape. No client sends a `collection.delete` of a `cfg.` row. A row that is missing means that no row is visible, and deletes nothing.
  `hash` says which version the writer of the deletion deleted. A reader does not compare it with what it holds: a well-shaped deletion deletes the entry of its key, whatever the hash is. So where the entry in the file is still the unchanged base and `hash` is another version, the entry is removed without a
  question, unless the base may have been replaced unseen (see "What is left"). What protects an edit is the base and the questions: an entry that is no longer the base is asked about, and so is a base that may have been replaced unseen.
- **Reading.** Rows are untrusted input: any member can write them. A row with a known key is live or deleted only if its value has exactly one of the two shapes, with a value of its kind, and its `scope` is `all`. Every other one is **unsupported**: a later `v`, a member more or
  less, a value of another type, a widget, a mode or a command that may not travel (below), another scope or none. It is no deletion, it is not taken, and it is **never written over**, also not for an edit made here.
- **A live row is not yet a value to install.** The shapes say that a row is well formed, and nothing more. Whether the value can be used is for the reader of that config file to say, on the computer that would install it. `{"v":1,"value":false}` for `cfg.set.peek.dim` is live, and the reader of the settings
  refuses it, since that setting is one of four words. A value that the reader refuses is treated as an unsupported row is: the row is kept, it is not installed, and it is not written over. Nor is such a value sent. A desktop asks the reader when it makes a command and again before it sends it. That
  is so for settings and commands (`cfg.set.`, `cfg.cmd.`). For a widget and a mode these two checks go by the shapes above and the rule that follows, and for a rule, a panel and a menu node by the shapes alone.
- **What a widget and a mode may hold.** A widget can run a program. So a `widget` entry travels only with a `source` that is a string beginning with `mod:`, or with `hidden: true`, and never with `exec`, whatever else it holds. A mode may hold in `settings` only settings of the table above, each in the table of its
  section (`{"sidebar":{"side":"right"}}` is `sidebar.side`), and in `widget` only widgets that may travel by that rule. A row with any other value is **unsupported**, by its shape and for every reader: it is kept, not installed and not written over. A desktop does not send one, also not without that part. It asks this
  when it makes a command and again before it sends it. Which mode is on never travels.
  A `panel` entry never holds `open_at_start`. A row that has it is unsupported, and a desktop leaves it out of what it compares and sends.
- **What a command may hold.** A `cmd` entry has no member but `title`, `aliases`, `sites`, `notify` and exactly one of `url`, `open` and `steps`. No `open` in it has a `path`. No step has `run` or `mode`, and none names a command whose id begins with `user.` or `crescent.`. A row with any other value is
  unsupported, by its shape and for every reader. Whether a command starts a program is for the reader on each computer to say, and a row that the reader refuses for this is treated as every value that a reader refuses. A desktop does not install a `cmd` entry that arrived before the person has said so for that very version.
- **The command.** One row is one command with exactly one op, `{"op":"collection.put", "collection":"settings", "key", "value", "scope":"all"}`. The actor is `{"type":"user","name":"entry-sync"}`, `cause` is the command's own `id`, and there is no `at`.
- **When it is made.** A desktop, the Hub's own too, makes such a command only right after a pull that reached the Hub's head, when no other command of its own waits, and only over the row it was planned from: the same version under the same journal `seq`, or still
  no row. A deleted row is written only over a live one, and `hash` is that one's version. These are checks of the desktop. The Hub cannot make them, since it reads no command.
- **A command that is taken back.** A command that waits may be out of date when it can go at last. So an entry command is sent only after a pull that reached the head, and right before that the desktop looks at it again, if it has no receipt and the pull did not bring it back.
  It takes the command back if its row was written after the command's `baseSeq` or that cannot be told (see "When the history of a row is missing"), if the row is unsupported, if the reader refuses the row's value or the command's, if the command would now pass a limit above, or if it is not one that this desktop made as described here. Its `deviceSeq` has to be used all the same, or nothing behind it could go. So it is
  sealed again, with the same `commandId`, `deviceSeq` and `baseSeq`, as **a command with no effect**:

  `{"v":2, "id":<commandId>, "actor":{"type":"user","name":"entry-sync"}, "cause":<commandId>, "ops":[{"op":"collection.delete", "collection":"settings", "key":"theme.<x>:9"}]}`

  `<x>` is the first 32 lower-case hex digits of SHA-256 of the UTF-8 bytes of `"crescent/entry-taken-back/" + commandId`. The key is a tenth part of a theme (6.11), and a theme has at most nine, 0 to 8. So
  no writer makes such a row, also when a theme with that very id is there: every reducer does nothing for the op and notes nothing, and the state and its hash stay as they were. If a member wrote that row by hand, that one loose part goes and nothing else. The key without `:9` must not be used: a
  member can give a theme that id, and the command would delete it.
- **Which commands may be taken back.** Only one whose every op is, by its exact name, a `collection.put` or `collection.delete` on a key of `settings` that begins with `cfg.`. A command that holds anything else beside an entry row is not taken back. A joined desktop does not send it either: its guard
  holds it, with everything behind it, and nothing of it is thrown away. The Hub's own computer has no such guard, and no build makes such a command.
- **Going back to an older build.** A desktop that knows 6.11 and not this section lets a command out that was already replaced, since its op has a key of 6.11. An entry command that still waits as it was made is held by such a build on a joined computer, with everything behind it, until a build
  that knows this section runs again. On the Hub's own computer nothing holds it: such a build can send it as it was made, also over a row that was written since. A build that knows this section and not the kind of the row takes the command back when it syncs, on either computer, since it makes no such
  command. The build that knows the kind plans the entry again.
- **Two envelopes with one number.** This is an exception to the rule that a device sends the same bytes again until it has a receipt (3.3, 7.3, 7.3a, 8.2, 8.9, 10.5): the first envelope may have reached the Hub, or be under way, when the second is sent. The Hub takes at most one of the two, and the number is used
  once. The "original receipt" of 7.3 is for the same bytes: the second envelope never gets the receipt of the first, nor the first that of the second. A receipt is there until compaction (8.4), or until the vault moves to another Hub (8.6, 8.9). The table is for a writer that is an active member. A Hub
  looks at the writer before any receipt (8.2): a device that was revoked gets `DEVICE_REVOKED` for either envelope, also for one that has a receipt. It sends nothing more then, and what waits in its outbox stays there and never has an effect. What was accepted before stays in the journal. A device that is added again has a new
  key (4.4) and so another sequence, and sends nothing of the old outbox. What the desktop does with the Hub's answer to the second:

  | What became of the first | Answer to the second | What follows |
  | --- | --- | --- |
  | not accepted, and the epoch is the same | `{seq, duplicate:false}` | The second is stored. If the first arrives later, nothing comes of it: the answer to it is `COMMAND_REUSED` while the Hub has the receipt of the second, and `{seq:0, duplicate:true}` after |
  | not accepted, and the second is sent again, since the answer to it was lost | `{seq, duplicate:true}` while the Hub has its receipt, `{seq:0, duplicate:true}` after | The command is done, as any other that is sent again (10.5) |
  | accepted, and the Hub has its receipt | `COMMAND_REUSED` | The desktop sends nothing that is behind it before it has pulled again. The pull brings the first command, which leaves the outbox by its id (7.2) and has its effect. If the Hub has compacted since, the pull is `STALE_CURSOR` and the desktop bootstraps, as in the next row. Then the rest goes |
  | accepted, and the receipt is gone | `{seq:0, duplicate:true}` | The command is done and is not sent again (10.5), and what is behind it may go at once. The cursor is below the checkpoint, so the next pull is `STALE_CURSOR` and the desktop bootstraps (8.5): every waiting command whose `deviceSeq` is at most `snapshot.deviceSeqs[<this device>]` leaves the outbox, and the others stay. Mostly the bootstrap comes first, and the second is never sent |
  | not accepted, and the epoch moved on | `EPOCH_STALE` | Nothing is stored. The desktop pulls and seals the command with no effect again under the new epoch (3.3, 7.3), before anything behind it is sent. The first is refused too if it arrives now |
- **When the history of a row is missing.** After a bootstrap from a snapshot (8.5) the desktop has the state at `snapshot.upTo` and not what led to it. The same holds when what it keeps beside the state was lost. A row that is there then has the number of that checkpoint as its `seq`: its last write was at
  that number or before. Its earlier versions are not known, so a client whose base is not the row's version asks the person. A row that is missing means only that no row is visible: the key may have been written and deleted outright (which no writer here does, but any member can) before the checkpoint.
  So the first write of a key that the desktop reads after the checkpoint may not be the first there was. Its writer is not known to have seen an earlier version, and a client that still holds one asks the person. The same holds for a write after an outright deletion that the desktop did read.
  And a waiting command that makes a new row is taken back when its `baseSeq` is below the checkpoint and the desktop knows nothing else of the key, and is planned again. The desktop keeps the number of the checkpoint with its notes: an ordinary restart, with them kept, takes no command back. Those notes have a bound. Past it, an
  outright deletion of a row that is not in them counts like a checkpoint for every key without a row.
- **What is left.** A write that reaches the Hub between that pull and the command is replaced by a writer that had not seen it. The journal shows this: the command's `baseSeq` is lower than the `seq` of the row it replaces, and another device wrote that row. A client then takes no earlier version of the
  row as one that the new row's writer had seen, and asks the person where it still holds one.
- **Client rules.** No clock decides anything. Two different edits, an edit against a deletion, and an entry that is gone from its file are questions for the person, and until there is an answer nothing is sent or taken for that entry. The reference of these rules is `native/core/sync/entry_sync.h`.
- **A joined desktop** (not the Hub) sends of `cfg.` rows only the command above, **alone in its command**, and the command with no effect. It checks this when it makes a command and again before it sends it; a command that mixes an entry row with any other op is refused whole.
- `vectors/entry-records.json` has the keys that are known and some that are not, rows with their versions, sizes and commands, what a reader makes of rows, live settings that the reader of the file takes and refuses, the ops and commands that may and may not be sent, whether a row fits, the command with no effect with the state's hash before and after it, and a journal
  that readers of version 2, 3 and 4 apply to the same state hash.

**6.7 Serialization and hash.** `{v:2, nodes:[sorted by id], collections:{name:{key:{value,scope?}}}, tombstones:[sorted]}` (a node carries `capture` and `held` when it has them);
`stateHash` = SHA-256 of its CJSON. A client that bootstraps from a snapshot at `upTo` and replays the tail MUST
reach the same hash as one that replays from the start (`reducer.json`, `snapshot-plus-tail-equals-replay`).

## 7. The replica: outbox, order, rebase

**7.1 Local command.** One local transaction: apply to the view, seal (assign the next `deviceSeq`, `baseSeq` = cursor),
store the sealed envelope in the outbox. UI state and outbox commit together or not at all (ARCH-LOCAL). A command id already made on this device — pending or already confirmed — is not made again (6.6a).

**7.2 Rebase.** `confirmed` = state at the cursor. On new journal entries: apply them to `confirmed` in order
(a pending command leaves the queue when an entry **of this device** carries its command id — another device that reuses the id does not confirm it), then `view = confirmed + pending replayed`.
An entry must have the shape of a journal entry (`kind` `op` with an `envelope` object, or `member` with a `record` object) before any field is read; otherwise the replica stops at it (`BAD_ENTRY`) with the cursor below it, and a journal stream MUST provide the membership handler (a replica that would skip installing records is refused). Every consumed entry, including an authenticated invalid command, counts toward the reader floor; a blocked entry does not.
A membership entry uses a journal number and changes no state; the replica hands the record to the membership layer and advances over it only once that succeeded (a record that fails to install leaves the replica
blocked at it, to be retried), so numbers stay consecutive and nothing unapplied is acknowledged. Before applying anything a device verifies what the Hub sent (8.5): the chain, the snapshot and every op's signature.
An entry that needs a newer reader (3), fails authentication, or is not signed by an ordinary member stops the replica there (`blocked`): the cursor does not pass it. An entry that authenticates but whose plaintext is
not a valid command (`INVALID_COMMAND`: the Hub cannot tell) is consumed like any invalid command (6.4): it uses its seq, applies nothing, is noted, and later commands still apply. A replica also keeps its reader floor (3.5). Pending ops that
no longer apply are no-ops in the view and will be no-ops when ordered (the rule is deterministic). `rebase.json`.

**7.3 Epoch change while queued.** `EPOCH_STALE` means the command was not stored: pull, apply the revocation
record, unwrap the new key, re-seal the queued commands in order (same ids and counters). If the Hub still holds
an earlier delivery, it answers with the original receipt (8.2), never `EPOCH_STALE`.

**7.3a An offline phone.** Commands made while the Hub is unreachable are sealed at once with consecutive `deviceSeq` values and wait in the outbox. When a route is
up the phone first pulls and applies the journal (rebase, 7.2), then sends the outbox in `deviceSeq` order; each answer is a receipt, an error, or a lost
response — after a lost response it resends the same bytes and gets the same receipt. `hub.json` has `offline-phone-queue`. The phone never skips a counter.

**7.4 Cursor.** A device pulls with `after = cursor`, applies entries in order (a gap is an error), acknowledges
what it applied (`ack`). `STALE_CURSOR` means re-bootstrap (8.5). After a bootstrap that returned a snapshot the cursor starts at `snapshot.upTo`.

## 8. The Hub

**8.1 Journal.** One ordered journal per vault. Entries: `{seq, kind:"op", envelope}` and `{seq, kind:"member", record}`.
`seq` comes from a per-vault **head counter that never moves backwards**; compaction never makes it reuse a number.

**8.2 `append(envelope)`** checks, in this order, and answers with the first that fails:
1. structure (`BAD_ENVELOPE`, `TOO_LARGE`, `VERSION_UNSUPPORTED` for `v` ≠ 2);
2. a vault exists (`NOT_FOUND`) and matches `envelope.vault` (`UNAUTHORIZED`);
3. `device` is a member (`UNAUTHORIZED`), active (`DEVICE_REVOKED`) and has the `member` role (the recovery key is `UNAUTHORIZED`);
4. the signature verifies under that device's key (`BAD_SIGNATURE`);
5. **receipt**: if `(device, deviceSeq)` was stored — same canonical bytes → the original `{seq, duplicate:true}`; different bytes → `COMMAND_REUSED`;
   if `deviceSeq ≤` the device's last counter but no record is kept (compacted or seeded) → `{seq:0, duplicate:true}` ("already inside a snapshot");
6. `keyEpoch` = current epoch (`EPOCH_STALE`, answer carries `epoch`);
7. `deviceSeq` = last + 1 (`DEVICE_SEQ_GAP`, answer carries `expected`);
8. the same `commandId` was not used by this device for another `deviceSeq` among the receipts the Hub still holds (`COMMAND_REUSED`). Compaction deletes receipts, so after it
   the guarantee is `deviceSeq` order alone: a delivered command always comes back as a duplicate (step 5), and a client MUST NOT re-seal an accepted command under a new `deviceSeq`.
Then it takes the next seq, stores, answers `{seq, duplicate:false}`.

**8.3 Other calls.** `createVault(record)`, `appendMember(record)` (membership rules 4.4; each record takes a seq);
`pull(device, after, limit 1–1000)` (`STALE_CURSOR` if `after < compactedThrough`, answer carries `compactedThrough`; a page holds at most `limit` entries and at most 1 MiB of canonical JSON, and always at least one: a short page does NOT mean the head was reached, a client continues until its cursor reaches the answer's `head`, and refuses a page that makes no progress before it);
`ack(device, seq ≤ head)` (monotonic); `putSnapshot(snapshot)`; `compact(now)`; `bootstrap(device)`; `seed(chain, snapshot)`.

**8.4 Snapshots and compaction.** `putSnapshot` checks, in this order: structure (`BAD_SNAPSHOT`, 3.5); the vault (`UNAUTHORIZED`); the author is an active `member`-role device (`UNAUTHORIZED`, `DEVICE_REVOKED`);
the signature (`BAD_SIGNATURE`); `upTo ≤ head` (`BAD_REQUEST`); `keyEpoch` = current (`EPOCH_STALE`, answer carries `epoch`); an `upTo` not newer than the stored snapshot is acknowledged and not stored; then
`upTo ≥` the seq of the record that began the current epoch (so every entry after the snapshot is sealed under the current epoch) and `membershipIndex` = the number of membership records at seq ≤ `upTo`
(`BAD_REQUEST`); the author was an active `member`-role device in the chain as of `membershipIndex` (`UNAUTHORIZED`: the backup bundle is cut there); `deviceSeqs` is exactly the counters at `upTo` of the devices active at
`membershipIndex` — the stored snapshot's counters plus the last `deviceSeq` of every op in the journal after it up to `upTo`, without devices revoked by then (`BAD_SNAPSHOT`), so a seeded Hub neither swallows unsent edits as
duplicates nor refuses the next one; and `minReaderVersion` is at least the stored snapshot's and the highest `minReaderVersion` of the ops it newly covers (`BAD_SNAPSHOT`: a checkpoint cannot understate what an older client must not skip).
`compact`: `through = min(snapshot.upTo, min over live devices of acked seq)`; "live" = active `member`-role devices seen within
**90 days** (a dormant device stops holding compaction back; the recovery member is never live). Journal ops up to `through`
and their receipts are deleted; membership entries are kept. Cursors below `compactedThrough` get `STALE_CURSOR`.

**8.5 Bootstrap.** `bootstrap(device)` → `{epoch, head, compactedThrough, after, membership[], wraps[{epoch, wrap}], snapshot|null}`:
the wrapped keys for that device, the latest snapshot, and the chain. `after` is where the tail starts: `snapshot.upTo` when a snapshot is returned (the state already contains everything up to it, even when
`compactedThrough` lags behind because a live device has not acknowledged), else `compactedThrough`; then `pull(after)`. A device holds the keys of the epochs from the one it was added in; it reads older epochs only
through a snapshot. So **`member.add` at an epoch above 1 needs a stored snapshot of that epoch** (`SNAPSHOT_REQUIRED`; the approving device `putSnapshot`s first), and a new device's bootstrap is
snapshot + tail, never the old epochs' entries (`hub.json`, `new-phone-after-rotation`, ending with the new phone's state hash equal to a full replay's).
**The bootstrap limit.** The hosted vault (Crescent Cloud) and the JS Hubs (the SQL Hub in `packages/hub` and the reference Hub) MUST NOT accept a state that an active member could not bootstrap: a call that adds to the chain, stores a snapshot, seeds a Hub or installs a moved copy
is refused with `TOO_LARGE`, and stores nothing, when the *widest bootstrap body* of any active member is over the `bootstrap` body limit (10: 50,331,648 bytes). That body is the answer as the transport sends it, `{epoch, head, compactedThrough, after,
membership, wraps, snapshot}` in JSON with no `v` field (every string in it is ASCII, so its canonical JSON has the same length), with that member's wraps, for the state the call leaves, and with the two numbers that later calls move unchecked at the most
they can reach: `head` written as 9007199254740991 (2^53 − 1; appends move it), and `compactedThrough` written as the value of `after` (compaction moves it, never past the snapshot's `upTo`, and never without a snapshot). Every other field changes only
through a call that is checked again, so it counts as it is. A call is admitted exactly when that length is at most the limit: a widest body of 50,331,648 bytes is accepted, one of 50,331,649 bytes is refused (`refhub.mjs`, `bootstrapBound`).
The native desktop Hub (`native/core/sync`) does not enforce this rule yet. It is tracked as a follow-up; until then a desktop Hub can accept such a write, and the member whose bootstrap answer it takes past the limit cannot receive that answer.
A joining device trusts nothing the Hub says without checking it (`bootstrapClient`): the chain verifies from its first record and contains a record the device already trusts (its own join record from pairing or restore, or the founder's creation record), the *anchor*, which is
REQUIRED (without it a Hub could hand over any self-consistent chain); the keys come from wraps inside those verified records, never from the Hub's `wraps` field, plus keys the device itself persisted (the founder's epoch-1 key, which no record wraps); the snapshot passes its structure check, its `vault` is this vault, its `membershipIndex` lies inside the verified chain, its `keyEpoch` is the chain's epoch at that point, its `minReaderVersion` is within the reader, its author was an ordinary member at the checkpoint with a valid signature, and the state it holds is valid (3.5). Every journal entry MUST carry an `envelope` (an already-opened command would skip all checks and is refused) of this vault, sealed under the epoch current
at that point of the stream, signed by an ordinary member that was active there, and be that member's next `deviceSeq` (counters start from the snapshot's, or 0); a membership entry must be the next record of the chain — one beyond the bootstrap copy (appended meanwhile) is
verified against the chain head and its key installed — before any of it is applied (`client-verifies-what-the-hub-says`, `membership-appended-during-bootstrap`, `founder-rebootstraps-with-its-own-key`). A replica blocked at an entry validates it again when the entry is resubmitted and
continues if it now succeeds.

**8.6 Seeding.** A client MAY start a new Hub from a checkpoint (`seed`): the membership chain **as of the snapshot** (its length is `snapshot.membershipIndex`, its epoch is `snapshot.keyEpoch`; a longer or
shorter chain is `BAD_REQUEST`) and the snapshot, structurally valid (`BAD_SNAPSHOT`), authored by an active `member`-role device of that chain and correctly signed. Everything is checked before anything is stored.
`head = compactedThrough = snapshot.upTo`, device counters continue from `snapshot.deviceSeqs`. A revocation made after the checkpoint is not in it and must be made again. Seeding goes through the Hub implementation's own interface, not a v2 network call (9.6). This is how a vault moves to a new desktop or, later, to Crescent Cloud.

**8.7 Where the v1 Hub runs.** Inside the desktop browser process, in C++ on `native/core/sync` and Chromium's SQLite
(no second binary to sign). The TypeScript Hub (`packages/hub`, SQLite via `node:sqlite`) serves always-on machines,
Docker and the Cloud adapter. Both MUST pass `vectors/hub.json` and the others in this directory. Error codes: `transport.json`.

**8.8 Files (blobs; reader version 3).** Beside the journal, a Hub keeps sealed files by their SHA-256 (6.9). It cannot read them.
- `putBlob(device, hash, bytes)`: the device is an active `member`-role device (`UNAUTHORIZED`, `DEVICE_REVOKED`); `hash` is 64 lower-case hex and the bytes are 1 to 12 MiB (`BAD_REQUEST`, `TOO_LARGE`);
  SHA-256 of the bytes is `hash` (`BLOB_MISMATCH`); a file already kept under `hash`, whose kept bytes are that hash, is acknowledged (`{stored:false}`); then the Hub's own space for files (a setting of the Hub's host, not of the protocol; the file it replaces doesn't count) must hold it
  (`STORAGE_FULL`) → `{stored:true}`. Kept bytes that are not their hash (damaged where they are kept) are replaced.
- `getBlob(device, hash)`: an active `member`-role device → the bytes, or `NOT_FOUND` (also when the kept bytes are not their hash: a damaged file is a missing one, which a member that has it puts back).
- `deleteBlob(device, hash)`: an active `member`-role device → `{deleted:true|false}`.
- `listBlobs(device, after, limit 1–1000)`: an active `member`-role device → `{blobs:[{hash, bytes}], more}`, so a member can work out which files nothing names any more. A page lists, sorted by hash,
  at most `limit` of the files whose hash sorts after `after` (`""` from the start, else 64 lower-case hex; `BAD_REQUEST` otherwise, and for a `limit` outside 1–1000); `more` says files after the last one listed remain.
  A client continues with `after` = the last hash listed until `more` is false, and refuses a page whose hashes are not in order after `after`, or that lists nothing with `more`.
Files are not in snapshots, backups or the Recovery Kit; compaction and seeding leave them alone. A member that finds a capture whose file is gone and still has the file puts it back.
- **The desktop Hub's sweep of unused files.** A desktop Hub deletes a file once **no node of the tree has named it for 30 days** and the file was **last put 30 days ago or more**. No lease is kept: nothing says which devices still need a file, and none has to.
  - *Naming.* A node names a file by `capture.hash`, in any container (Spaces, folders, `today:`, `fav:`, `archive:`, splits, the Trash until a purge removes the node, open tabs). The sweep reads the hashes the tree names from **the Hub's own journal at one head** (the way a Profile's purge reads it: the desktop is brought level with its Hub first, and the head must not have moved), never from a replica that may be behind. A file that is named is never deleted by the sweep, and nothing else the Hub does deletes a file some node names.
    **A file counts as named if any node named it at any entry after the previous sweep's journal head**, even when no node names it any more at this sweep (a phone restores a tab from its Archive and closes it again within the six hours between two sweeps, with no put): the sweep keeps that head, and the hashes named after it, durably (they survive restarts and compactions), until a sweep that has read the journal past them has used them. When the journal had to be read from the Hub's snapshot and so cannot say what was named after the previous sweep, every file counts as named at that one sweep.
  - *The notes.* The Hub keeps, durably and with its other state (the store's `hub.blobs`, one note per stored file and the time of the last sweep; kept across restarts and compactions, and not part of any snapshot or backup, like the files), two **observed** durations per file: how long the file has been **put** (since the last `putBlob` that succeeded, whether or not the file was already there) and how long **no node has named it** (counting from the first sweep that found it unnamed). Neither is a date or a difference of two dates: each sweep adds **the time it saw pass since the previous sweep** to both, where that time is never negative (a clock set back counts nothing), is at most **12 hours** (a clock set forward, or a Hub that was off, counts little: the sweep runs about every 6 hours) and is nothing at the Hub's first sweep. A put since the previous sweep counts only the time after it. A sweep, for each stored file: named (now, or after the previous sweep) → the unnamed time is cleared; unnamed and not unnamed at the previous sweep → it starts counting at this sweep (nothing is deleted at that sweep); unnamed for **30 days or more and put 30 days or more ago**, both observed → the file and its notes are deleted. A file the Hub has no note of (kept before notes existed, whose note was lost, or on a Hub made by a move, which starts with no notes) counts as put at its first sweep, and a note of a file that is not stored is dropped. A file put again after it was deleted is new: it starts its own 30 days; a `putBlob` clears what was found unnamed, and `deleteBlob` removes the notes.
  - *The clock.* The Hub's own clock is read only for the time between two sweeps, so a clock that jumps forward (or backward) cannot make a file old: a month that passes in one jump counts for 12 hours, and 30 days of the Hub running and sweeping are needed. The files are deleted before their notes are, so a crash between the two loses nothing: it leaves a note of a file that is not there, which the next sweep drops, and a crash after a note is set only means the file is deleted at a later sweep.
  - *When.* Once soon after the Hub starts (not at once; the desktop host waits 10 minutes) and then about every 6 hours, only while the Hub serves, and **never while a move of the Hub is under way or frozen** (8.9, any state of the move: `MOVING`). The grace and the period are named constants of the implementation (`kUnusedFileGraceMs`, `kFileSweepEverySeconds`).
  - *Why it is safe.* A device may have queued a command that names a file for longer than any grace period. It put the file **before** the command (6.9), and a member that finds a capture whose file is gone and **still has the file puts it back** (above): the command then names a file that is there again, and the put starts the file's 30 days over. The one thing the Hub cannot know is a file only a phone's Archive holds, so **a client that has an Archive MUST keep its own copy** of the sealed file (and the capture that opens it) for every page its Archive holds, taken when the page enters the Archive and not fetched later on demand, so the Hub's copy is never the Archive's only one and the Hub deleting it costs the Archive nothing.
  - *The hosted vault's sweep.* A hosted vault (Crescent Cloud, `packages/cloud/worker`) cannot read sealed commands, so it cannot tell which files the tree names: a member that can read the tree **reports the stored files the tree does not name**, and the vault keeps the notes, the clock and the decision, by the rule above and with the same constants (`sweep.mjs`). **Any active ordinary member may report, phones included**: the same power as `deleteBlob`, and like a `deleteBlob` the report is that member's word about the tree. A desktop is the expected reporter.
    - `GET /v2/sweep` → `{head, compactedThrough, lastSweepHead, due, nextDueInMs, moving?}` (`transport.json#/$defs/sweepStatus`): the vault's journal head, how far the journal is compacted (entries after it can still be pulled), the head the last sweep was made at (0 before the first, and again after an inbound move), and whether a sweep is due (6 hours or more since the last one on the vault's own clock, or none yet; `nextDueInMs` is 0 when due). **While a move of the vault is under way** in any state (reserved, staged, frozen or offered: 8.9) it answers `due: false` with `moving: true` (an active ordinary member may still read it then). Otherwise it is admitted as the report is (below): a lapsed vault answers `ENTITLEMENT_INACTIVE`, one that has moved out `HUB_MOVED`.
    - `POST /v2/sweep {since, head, unnamed, touchedAll?}` (at most 4 MiB; `transport.json#/$defs/sweepReport`): `since` is the `lastSweepHead` the reporter read; `unnamed` lists stored files (from `GET /v2/blobs`) that **no node names at `head` and that no entry after `since` up to `head` named**, each once, as 64 lower-case hex (a hash listed twice, or malformed: `BAD_REQUEST`). **A stored file the report does not list counts as named**, so a hash the reporter left out, or a file put after it listed the vault's files, is kept; a listed hash the vault does not keep is ignored. With `touchedAll` the vault counts every file as named at that sweep, whatever the list says. The vault also counts every file as named when its `lastSweepHead` is past `head` (a journal that went back: the entries after `since` are not the ones the report accounts for). The journal's compaction changes nothing: what was named after `since` is the reporter's record (below), never read from the vault's journal, so compacting it (every acknowledgement and snapshot may) neither stops the sweep nor starts a file's unnamed time over.
    - *Admission and refusals*, in this order. The report is admitted as `putBlob` is, because a file must not age while no member can put it back: an active `member`-role device (else `UNAUTHORIZED`, `DEVICE_REVOKED`; a retired vault answers `NOT_FOUND`), `MOVING` while a move of the vault is under way in any state, `HUB_MOVED` after a move out, `ENTITLEMENT_INACTIVE` while the vault is lapsed. Then `NOT_DUE` when the last sweep was less than 6 hours ago (several members may report; the first that is due wins); `CHANGED` when `head` is not the vault's head or `since` is not its `lastSweepHead` (the member brings its replica level and reads the status again); **`NOT_SYNCED` when the reporter's own acknowledgement (7.4) is below `head`**: nothing unapplied is acknowledged (7.2), so a reporter that has not acknowledged `head` has not applied every entry its report accounts for.
    - It answers `{stored, named, unnamed, deleted, head, allNamed}` (`sweepResult`) and keeps `head` as the next `lastSweepHead`. A file it deletes leaves the manifest, with its notes, in the transaction that queues its stored object for the vault's reclamation (armed before that transaction whenever the report lists a file without `touchedAll`). `putBlob` restarts a file's notes, also when it replaces a damaged copy, and `deleteBlob` drops them. **An inbound move's activation** swaps the manifest and clears the sweep in one transaction: a vault made by a move starts with no notes and `lastSweepHead` 0, its first sweep counts no time, and no `since` from before the move is accepted. When more stored files are unnamed than a 4 MiB report can list (about 62,000 hashes), the reporter lists **the first that fit in hash order**, so successive reports agree on what they list, and the files it leaves out are kept for a later sweep.
    - *The reporter's duties.* A member that reports MUST: (a) **record the hashes named by each journal entry it applies** (`capture.hash` of every node the entry's command creates or changes, whatever the change), saved in the same local write as its replica cursor and before it acknowledges that entry; if it loses either, it sets `touchedAll` at its next report; (b) **keep the cursor its record is complete from** (the cursor at which it started recording: a device that starts recording on an upgrade, a bootstrap or a restore starts it there) **and set `touchedAll` whenever that cursor is above `since`**: it rebased from a snapshot past `since` (a bootstrap, `STALE_CURSOR`), it is a new, restored or upgraded device, or it lost its local store; (c) **never report a `head` its replica has not applied**: a replica blocked at an entry (one that needs a newer reader, or one it cannot open: 7.2) is not level and reports nothing; (d) **build `unnamed` from the confirmed tree at exactly the `head` it sends** (the journal's state at that cursor, not a view that includes its own unsent commands), and from its record up to that same cursor; if its replica moves on while it builds the report, it builds it again at the new cursor; (e) **send `touchedAll` only when it must**: since a report with it counts every file as named and so starts every unnamed file's 30 days over, a member that has to set it SHOULD first see the sweep stay due (`due: true` at each look) for about 18 hours of its own watching, leaving the slot to a member whose record is complete, and report with `touchedAll` only if none has swept by then. It lists as `unnamed` only stored files that neither the tree at `head` nor its record since `since` names, and may drop what it recorded for entries at or before the vault's `lastSweepHead`.
    - *Naming and reader versions.* Because older members may report, any new way a node comes to name a file (a new field, op or container that carries a `capture.hash`) MUST raise the reader version (7.2): a member that cannot read it is then blocked, not level, and reports nothing, instead of listing a file it cannot see is named.
  - *Scope.* The desktop Hub sweeps as above, and the hosted vault by the same rule from a member's report (above). The TypeScript Hub (`packages/hub`) has no sweep and keeps every file, as before. A Profile's purge keeps the rules of 6.9 and 6.10; the sweep is the only deletion by time.

**8.9 Moving the Hub (reader version 2; vectors `hub-move.json`).** The Hub role moves from one member device to another without a device being added, removed or paired again: the vault id, the keys, the chain and every device key stay. The Hub's key is its own device key (9.3), so another Hub has another key, and a device follows only because the Hub it pinned said so.
- **The record** (`schema/hub-move.json`): `{v:2, type:"hub.move", vault, index, prev, from, to, toPublicKey, membershipIndex, membershipHead, upTo, epoch, moveId, signer, signature}`, exactly these fields. `index` is 1 for the vault's first move, then +1; `prev` = hex SHA-256 of the previous record's CJSON (with its signature), 64 zeros for index 1; `from` is the device id of the Hub being left, `to` and `toPublicKey` (base64, 65 bytes; `to = deviceId(toPublicKey)`) the new Hub; `membershipIndex` / `membershipHead` bind the record to the chain (its length when the record was made, and the hex hash of its last record); `upTo` is the journal head the new Hub starts from, `epoch` the key epoch there; `moveId` is a UUID v4. `signature` is ECDSA P-256 / SHA-256 (raw `r‖s`) over `"crescent/v2/hub-move" 0x00 ‖ CJSON(record without signature)` by `signer`, which in this version MUST be `from`, an active ordinary member at `membershipIndex`. (A takeover by another signer is reserved for a later version: today any other signer is `BAD_HUB_MOVE`.)
- **They are not membership records.** They take no journal number and are not in the chain: a record type the chain does not know is `BAD_MEMBERSHIP` for every reader that does not know it, which would block old devices for good. They are a side list: the Hub keeps the last **64**, a device pinned to a Hub that was left more than 64 moves ago pairs again.
- **What a client checks** (`verifyHubMoves`, after `LearnMembership` has made the Hub's chain extend the one it knows): the first record whose `from` is the device id of the key it pinned and whose `index` is above the last it accepted (0 for none), `NOT_THIS_HUB` when there is none; from there the records are consecutive (`index` +1, `prev` = hash of the record before, `from` = the `to` before it, one `vault`); for each, `signer` = `from`, `membershipHead` is the chain's record at `membershipIndex` (`BAD_HUB_MOVE` when it is beyond the chain), the signer was an active ordinary member at `membershipIndex` and its signature verifies under the key of the chain; `to` is an ordinary member of the chain with `toPublicKey`, and the LAST record's `to` is active at the chain's end (`HUB_REVOKED` otherwise). Only then does it keep `hubKey` = the last `toPublicKey` and the last record's index and hash, in one store transaction. Nothing is changed on an error.
- **Calls.** `GET /v2/handover` (any active member, signed request): `{v:2, moves:[…], membership:[the whole chain]}`, limits of `bootstrap`; the client runs the check above on the body, and only then checks `Crescent-Hub-Signature` under the new key. `POST /v2/hub/move/begin|freeze|abort` and `GET /v2/hub/move/status` are between a member device and the Hub it is taking the role from; a Hub that does not know them answers `NOT_FOUND`. `MOVE_IN_PROGRESS` (409) and `NOT_READY` (409, with a `reason`) are not retried; `HUB_MOVED` (410, not retried) is what a Hub that handed the vault over answers every signed call with, with the records, the chain and the new Hub's routes in the body (signed by the old Hub key, as every refusal is, 10.1).
- **Frozen.** From the freeze until the move ends either way, every call that changes the Hub (`append`, `appendMember`, `putSnapshot`, files, a pairing request) from a device other than the Hub's own answers `UNAVAILABLE` (503), which every client retries with the same envelope bytes (10.5): old builds queue and lose nothing. Reads (`pull`, `ack`, `bootstrap`, `snapshot`, files) go on. The Hub's own device may still send what its outbox holds and store its checkpoint.
- **Seeding is unchanged (8.6).** The new Hub is seeded from the old Hub's checkpoint at its head: a command the old Hub accepted whose answer was lost comes again with `deviceSeq ≤ last` and no receipt and is answered `{seq:0, duplicate:true}` (8.2 step 5): not lost, not doubled; a command queued during the freeze is the device's next `deviceSeq` and is accepted once; a cursor below the checkpoint is `STALE_CURSOR` and the device bootstraps from the snapshot (8.5).
- **Who decides there is one Hub** is not the protocol's business: the account service's single row (browser design `docs/design/hub-switch.md`) decides which computer serves, and it can refuse or stop a move but cannot make a client follow anyone: only a record signed as above does.
- **One move at a time, and none after Crescent Cloud.** A move of the Hub and a move of the vault to or from Crescent Cloud (`src/hosting-transfer.mjs`) never run together, and a vault that has been on Crescent Cloud never moves directly between two computers again. A Hub that knows the vault was there answers `begin`, `freeze` and `abort` with `NOT_READY`, `reason: "hosted"`, before it looks at anything else, drops a move that is only prepared, and answers `status` for a move it does not hold with `{state: "aborted", reason: "hosted"}`. While a hosted move keeps the Hub, `begin` and `freeze` answer `MOVE_IN_PROGRESS`.

## 9. Pairing (desktop shows, phone scans)

**9.1 Code.** `crescent-pair://v2?d=<base64url(CJSON(payload))>`, payload
`{v:2, vault, hub:<b64 Hub public key>, s:<b64 16-byte secret>, exp:<ms>, routes:[{k:"bonjour"}|{k:"ip",host,port}]}`.
The secret is one-time, 128 random bits, valid 10 minutes, 5 attempts. The code is also shown as text for a camera-less phone.

**9.2 Pair key.** `pairKey = HKDF-SHA256(secret, salt = UTF-8(vault), info = "crescent/v2/pair", 32)`.
MACs are HMAC-SHA-256 over `label 0x00 ‖ CJSON(body)`, labels `"crescent/v2/pair-request"` and `"crescent/v2/pair-response"`.

**9.3 Flow.**
1. `POST /v2/pair/request` `{v, vault, device, publicKey, name, platform, nonce, mac}` (`mac` over the rest). The Hub checks the MAC, the
   expiry and the attempt count, shows an approval prompt with the **check number**, and answers `{v, state:"pending", pairingId, mac}`.
2. Check number: six digits, `HMAC-SHA256(secret, "crescent/v2/sas" 0x00 ‖ hubPub ‖ devicePub)`, first four bytes big-endian mod 10^6, shown as `123 456`
   on both screens; the person confirms they match.
3. `GET /v2/pair/status?id=…` (long poll). On approval the Hub appends a `member.add` record signed by the Hub's device key (the `wrap` inside is
   the vault key for the phone) and answers `{v, state:"approved", pairingId, record, membership:[…whole chain…], mac}`; on refusal `state:"denied"`.
4. **Phone's checks** (`verifyApproval`; `pairing.json`): MAC under pairKey; state approved; the chain verifies; its end is `record`;
   `record.device` and `publicKey` are the phone's own; `record.role` is `member` (an approval can never make the phone the recovery member); `record.signer` is the Hub key from the code; unwrap succeeds and yields the vault key.
   The chain is the whole chain (no count limit: a vault that has seen many adds and revocations still pairs; the body is bounded by the transport's limits, 10).
   Then the phone bootstraps (8.5). Pinning: from now on it trusts only that Hub key and its own membership chain, never the route.

**9.4 Recovery Kit before the second device.** Rule 4.4(2) means the desktop creates the Kit (the `recovery` member) before it will approve any phone.
**9.5 Revocation and new epoch** are 4.5; the desktop signs the `member.revoke` and wraps the new key for everyone who remains.
**9.6 Seeding is not a v2 network call.** Starting a Hub from a checkpoint (8.6) is an operation of the Hub implementation (the in-browser Hub restoring from a Recovery Kit, a Hub moving machines): it takes the checkpoint through the
implementation's own interface, not through an unauthenticated endpoint, because an empty Hub has no enrolled device key to authenticate against. A remote seed (moving a vault to Crescent Cloud) is specified with that product after v1.

## 10. Transport

HTTP/1.1, JSON bodies, any route (same network, tailnet, later Cloud). The route is never trusted. Body limits: 1 MiB for requests and responses in general; `PUT /v2/snapshot`, the `GET /v2/snapshot` answer and the `GET /v2/bootstrap` answer
(which carry the snapshot, base64 of a ciphertext of up to 24 MiB, and for bootstrap the whole chain) 48 MiB (`transport.json`, `bodyLimits`); a pairing approval carries the whole chain and is limited like a bootstrap answer.

| call | notes |
| --- | --- |
| `GET /v2/hello` | unauthenticated: `{v, protocol:{min,max}, hub:{device, publicKey, software}, time}` |
| `GET /v2/locate?nonce=N` | unauthenticated, answers nothing of the vault: `{v, hub:{device, publicKey}, nonce, time, endpoints:[ipv4:port…]}` signed by the Hub (10.7) |
| `POST /v2/pair/request`, `GET /v2/pair/status` | pairing (9) |
| `POST /v2/ops` | body = envelope → `{seq, duplicate}`; `POST /v2/ops/batch` `{envelopes:[≤100]}` stops at the first error |
| `GET /v2/ops?after=N&limit=M&wait=S` | `{head, compactedThrough, entries}`; `wait` ≤ 30 s long-polls |
| `POST /v2/ack` | `{seq}` |
| `GET /v2/bootstrap`, `GET`/`PUT /v2/snapshot` | 8.4, 8.5 |
| `POST /v2/members` | a membership record (add, revoke) |
| `PUT`/`GET`/`DELETE /v2/blob/<hash>` | 8.8; the body (request for `PUT`, answer for `GET`) is the sealed file itself, `application/octet-stream`, up to 12 MiB |
| `GET /v2/blobs?after=H&limit=M` | 8.8: `{blobs, more}`; `after` defaults to `""`, `limit` to 1000 |
| `GET`/`POST /v2/sweep` | 8.8, a hosted vault only: the sweep of unused files from a member's report; `GET` answers `{head, compactedThrough, lastSweepHead, due, nextDueInMs, moving?}`, `POST` takes `{since, head, unnamed, touchedAll?}` up to 4 MiB (`bodyLimits.sweepPost`) |

**10.1 Request signature.** Every call except `hello` and `pair/*` carries headers `Crescent-Protocol: 2`, `Crescent-Device`, `Crescent-Timestamp` (ms),
`Crescent-Nonce` (b64 16 bytes), `Crescent-Signature` = ECDSA over
`"crescent/v2/request" \n METHOD \n path+query \n hex(SHA-256(body)) \n timestamp \n nonce \n device`. The Hub refuses a timestamp more than
5 minutes off (`UNAUTHORIZED`) and a repeated `(device, nonce)` inside that window.
A call that writes the journal (`POST /v2/ops`, `POST /v2/ops/batch`, `PUT /v2/snapshot`) must come from the device that signed what it carries (`UNAUTHORIZED` otherwise), and that device must be an active
`member`-role device (`DEVICE_REVOKED`, `UNAUTHORIZED`): the request signature authenticates the sender, the signature inside the entry makes it a command, and they are the same device. A refusal that
the Hub can sign is signed; the 401/426 answers it cannot sign (a bad timestamp, an unknown device) have no signature and no authority: a client reports them (usually a wrong clock) and never acts on their content.
**10.2 Response signature.** `Crescent-Hub-Signature` over `"crescent/v2/response" \n requestSignature \n status \n hex(SHA-256(body))`,
made by the Hub's device key: a phone refuses an unsigned or wrongly signed answer.
**10.3 Version negotiation.** `hello` advertises `protocol {min,max}`; the client picks the highest common version or fails with
`VERSION_UNSUPPORTED` (HTTP 426); the body is `{error, client:{min,max}, hub:{min,max}, hint:"update-app"|"update-hub"}` (`transport.json#/$defs/error`). v2 is `{min:2,max:2}`.
**10.4 Bonjour.** Service `_crescent-hub._tcp`, TXT `v=2 min=2 max=2 vh=<hint> h=<Hub deviceId>`; `vh` = first 8 bytes of
SHA-256(`"crescent/v2/bonjour" 0x00 ‖ vault`) in hex, so a paired phone recognises its Hub without the vault id on the air.
**10.5 Errors.** Body `{"error":CODE, …}`; codes, status and whether to retry are in `transport.json` (`BAD_SNAPSHOT` 400, `SNAPSHOT_REQUIRED` 409 among them). A client retries only `RATE_LIMITED` and
`UNAVAILABLE`, and after a lost response, with the same **envelope** bytes in a **new** signed request (fresh timestamp, nonce, signature; 3.3, with its exception for an entry command that is taken back); it never re-signs a delivered command. A receipt may be
`{seq:0, duplicate:true}` (already inside a snapshot): the command is done and leaves the outbox. A Hub that gives up on a request body that stalls or breaks off answers `UNAVAILABLE` (503),
unsigned (it never verified the request), and the client sends the same request again; no other code is used for it.
**10.6 iOS.** Plain HTTP on the local network needs `NSAllowsLocalNetworking`; content is end-to-end encrypted and every message is signed, so
the route adds no trust. A tailnet address is just another IP.
**10.7 Locate.** A device that finds a Hub's address by Bonjour (or any way but pairing) must not take the address for the Hub: anyone can copy the TXT record and the public key `hello` shows, and a relay on the
network can forward every request to the real Hub and hand back its genuine answers. So before it saves an address, and before it tells that address anything about itself (its device id, its cursor), the device asks anonymously:
`GET /v2/locate?nonce=N`, `N` a fresh random value of its own, base64url, 22 to 64 characters. A Hub that supports it answers `{v:2, hub:{device, publicKey}, nonce:N, time:<Hub ms>, endpoints:[…]}` (canonical JSON, endpoints
sorted, at most 16): `endpoints` are the addresses the Hub is listening on right now, each `ipv4:port` (its current private IPv4 Wi-Fi and Ethernet addresses with its port; not necessarily what a pairing code offers, see below). `Crescent-Hub-Signature` is the Hub key's signature
as in 10.2, with the string `"crescent/v2/locate:" + N` in the place of the request signature, so that it can never be the answer to a signed request, nor the other way round. The device accepts the address only if
the signature verifies under the Hub key it pinned, `nonce` is its own, `hub.publicKey` is the pinned key, `|time − its clock|` is at most the five minutes of 10.1, and the exact `ipv4:port` it asked at is in `endpoints`
(`NOT_THIS_ADDRESS` when the Hub signed and the address is not listed: something forwards to it; `NOT_THIS_HUB` for every other failure). Only then does it save the route and make the first signed call.
A Hub without the route answers `NOT_FOUND`, or the `UNAUTHORIZED` of an unknown path, unsigned: the device does not adopt such an address by itself (a person who types an address and presses Verify route still gets the
signed-call check of 10.1 alone). No protocol version changes: an old Hub and an old device go on speaking v2. `locate.json` holds one signed answer and the verdicts for changed copies of it.

What the Hub signs as `endpoints` is a claim, so it is made from what is true now: the private IPv4 addresses (RFC 1918) of the Hub computer's Wi-Fi and Ethernet interfaces **as they are when the question is asked**,
limited to the addresses its listener is bound to (all of them for the wildcard address, else the one it is bound to), and with the Hub's port. It never contains a tailnet's or another VPN's address (100.64.0.0/10, a
tunnel's private address), a link-local, a virtual switch's or bridge's address, an address the Hub had when it started and no longer has, or one that a pairing code was told to offer (those are routes to try, and may be
a name for the computer or a tunnel's address). A Hub that cannot name any answers `UNAVAILABLE`.
**An address is not an identity.** An RFC 1918 `ip:port` can name different hosts on different networks, and on one computer attached to two networks with overlapping ranges (a home LAN and a VPN or a hotel network both using
192.168.0.0/24) the same `ip:port` can be reachable by two routes that lead to two hosts. So the signed key is the identity, and `endpoints` only does one job: it stops a relay or another Hub that merely forwards to the real Hub
from being taken for it (a relay's address is not among the Hub's own), unless two networks reuse the very same `ip:port`, which only the key and the interface binding below can tell apart. A device that found an address on one network interface sends the question, and the first signed call after it, out of that interface only
(macOS `IP_BOUND_IF`); one that cannot say which interface it came from sends them the ordinary way, and relies on the key.
The Hub answers only so many of these anonymous questions: a budget for each source address (a burst of 6, then one every 2 s) and one for the whole Hub (a burst of 30, then 5 per second); a question over budget is
answered `429 RATE_LIMITED`, unsigned, before anything is looked up, and a device treats that as "no answer now" and asks again at its next look. Questions are cheap to refuse and the budget never touches the signed routes.
**Who asks.** This route is for a desktop that joined the Hub (a joined Mac, from Crescent Browser for macOS; other desktops follow when their joined-computer client does). Crescent Mobile for iOS does not use it yet: it
keeps finding a moved Hub through its own Bonjour browse (`BonjourRoutes.swift`, called from `SyncEngine`'s reach pass) and the signed call alone, and is not changed by this section.

## 11. Recovery Kit

The Kit is the private key of the vault's one `recovery` member plus the vault id. Every epoch's vault key is wrapped to that member too (in `member.add` and in every `member.revoke`'s `wraps`), so
**Kit + a backup bundle** restores the vault with no device at all.
A backup bundle is made only from a checkpoint that already contains the Kit: the active `recovery` member and the vault key of the snapshot's epoch wrapped to it. A snapshot taken before the Kit was made (or before a rotation that
the recovery member was wrapped into) is not yet a backup: `exportBackup` refuses it (`BAD_REQUEST`) and the device takes a fresh snapshot.
Code: `CRKIT2-` + Crockford base32 of `vaultId(16 bytes) ‖ recoveryPrivateScalar(32) ‖ first 2 bytes of SHA-256 of those 48` in groups of four (the scalar is always 32 bytes: a leading zero byte is kept);
the parser ignores case, spaces and dashes and reads `O`,`I`,`L` as `0`,`1`,`1`. File: `{"v":2,"type":"recovery-kit","vault":…,"recoveryKey":<b64>}`.

**Backup bundle.** `{"v":2,"type":"vault-backup","vault","membership":[records 1..snapshot.membershipIndex],"snapshot"}`. Every device that writes a snapshot also keeps this bundle (and a Hub serves one from
`bootstrap`'s chain and snapshot): the snapshot is sealed under the vault key of its epoch, and the chain carries that key wrapped to the recovery member. `restoreFromBackup(kit, bundle)` checks the Kit
against the chain (the vault id, and that the Kit's key is the active `recovery` member), the chain against the snapshot (same length and epoch), the snapshot's author and signature, unwraps the epoch's key and opens the
snapshot (`recovery.json`, `backup`, with the refusals).

The vault id a Kit holds is derived from the founder key (2.3), so the Kit authenticates the chain in a backup bundle: a forged bundle cannot carry the same id. `restoreFromBackup` refuses a snapshot whose `minReaderVersion` is above the
reader (`UPDATE_REQUIRED`), exactly like a bootstrap does.

Restore after losing every device: `restoreFromBackup`, seed a new Hub (8.6) from the bundle, authenticate as the recovery member, `member.add` the new device (signed by the recovery key, wrapped key), bootstrap
(8.5): the new device's state equals the snapshot's (`hub.json`, `restore-from-kit`). **Lose the phone:** same, with the desktop Hub. **Lose the desktop:** a phone seeds a new Hub from its bundle.
Without the Kit and without any device the data is gone — that is the owner's decision (DEC-SYNC-V1). The Kit holder can read and restore; it cannot write the journal or revoke (4.4).

## 12. Versioning

`v` is the protocol version (2). New op types, node types or collections need `minReaderVersion ≥ 3` on the commands that use them. Reader version 3 adds captures (6.9) and the Hub's files (8.8); reader version 4 adds each device's open tabs and device labels (6.10). A v2 reader that meets an op it does not know inside a command with
`minReaderVersion ≤ 2` applies nothing for that op (`UNKNOWN_OP`); a command with `minReaderVersion ≥ 3` it does not open at all (`UPDATE_REQUIRED`, 3): the replica stops at it. The Hub never needs to understand ops.

## 13. For the cryptographer's review

Open points: (a) HPKE base mode gives no sender authentication, so the wrap is authenticated by the signed record that contains it; (b) ECDSA is
randomized, hence the outbox rule 3.3; (c) the pairing channel rests on the QR secret plus signed records (no PAKE); a typed-code fallback with
less entropy would need a PAKE; (d) request nonces are remembered only for the clock-skew window; (e) metadata (vault, device ids, seq numbers, sizes,
timing) is visible to anyone on the route; (f) revocation cannot unread what a device already holds; (g) AES-GCM with random 96-bit nonces under one
key is safe to about 2^32 commands per epoch; epochs rotate on revocation only, so very busy vaults may want a rotation rule later.

## 14. Conformance vectors

`vectors/manifest.json` hashes each file. Files: `canonical-json`, `positions`, `reducer`, `rebase`, `envelope`, `hpke`, `membership`, `hub`,
`hub-move`, `pairing`, `transport`, `recovery`, `theme-records`, `open-tabs`, `icon-records`, `dev-records`, `entry-records`. All keys and secrets inside are test values. ECDSA signatures are random per signing, so regenerating
(`node packages/protocol/scripts/generate-vectors.mjs`) changes them: regenerate only when the contract changes. Run: `npm run test:protocol`.
