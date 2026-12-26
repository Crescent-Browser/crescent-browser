# Moving the Hub from one computer to another (issue #274)

> **Status (2026-12-07): phase 1 is built** in `crescent-browser` PR "Move the Hub to another computer (#274, phase 1)" with the account service change in `crescent-cloud` PR 6. This file is the design as it was written and as the
> owner answered it (section 12), followed by **"As built: what differs from this design"** at the end, which is the part to read first when the code and the text disagree. Phases 2 to 5 are not built.
> Where the design says "the implementer must check", the end of this file says what was checked and how.

Design of 2026-12-07, written against `crescent-browser` `e9047abd` (main) and `crescent-cloud` `bfcad59` (main). Read-only research: no file of either repository was changed, nothing was built or run, no network service was contacted.

Each statement is marked **F** (found in the code or SPEC), **P** (proposed here) or **U** (assumed, not verified: the implementer must check it before relying on it). A and B are the two computers: **A hosts the Hub before the move, B after it.** C is any third device (another computer or a phone).

## 0. The design in one page

| Question | Answer |
| --- | --- |
| Who starts it | **P** The computer that will host (B): Settings › Account › **Make this computer the Hub…**. The Hub computer (A) only says where to go. |
| What moves | **P** The Hub role only. Both computers keep their own device key and stay members of the same vault. The vault id, the vault keys, the membership chain, the Recovery Kit and the account's `relationship` id do not change. No device is added, removed or re-paired, and no key epoch starts. |
| How B gets the journal | **P** A stops taking writes, makes a checkpoint at its journal head, and B seeds a Hub from it with the existing `seed` (SPEC 8.6). B reads the checkpoint with the existing signed `GET /v2/bootstrap`; no new unauthenticated call. |
| Who decides there is one Hub | **P** The account service row, by three conditional writes: A `offer`s, B `accept`s (the single commit point), A may `cancel`. A serves writes only while it is the row's owner **and** not frozen; B serves only after its `accept` succeeded. |
| Why other devices believe B | **P** A new signed record, `hub.move`, made by A's Hub key (the key every client already pinned). A client that meets a Hub with another key asks for the records, checks the chain of them from the key it pinned, checks B in the membership chain, and re-pins. The account service signs nothing and cannot make a Hub. |
| Old Hub unreachable | **P** Take over only with the Recovery Kit (the Kit's key signs the `hub.move`). No takeover after N days. |
| Old phone and Mac builds | **P** They keep their pairing and say the Hub is not answering until they are updated; nothing is lost and nothing has to be paired again. |
| First PR | **P** Two reachable computers (section 9, Phase 1). Third devices, phones, takeover and remote discovery follow in Phases 2 to 5. |

## 1. How it works today

### 1.1 The account reservation

- **F** `crescent-cloud/apps/accounts/migrations/0003_personal_hub.sql`: table `personalHub`, one row per `userId` (primary key), `ownerHash` (unique), `relationship` (a UUID, unique), `ready`, `initialized`, `hosting` (`personal` or `cloud`).
- **F** `apps/accounts/src/personal-hub.ts` `personalHub()`: `POST /api/hub-setup` with a Bearer session and the header `Crescent-Installation` (a UUID; the service stores only its SHA-256, `installationHash`). Actions `lookup`, `claim` (insert, the primary key arbitrates a race), `ready`, `initialized` (owner only, `409 not_owner`), `release` (owner only, only while `ready = 0 AND initialized = 0`, `409 reservation_changed`). Every answer is `{role: none|host|client, hosting, relationship, ready, initialized, canRelease}`.
- **F** `apps/accounts/src/index.ts` `link()` and `personal-hub.ts` `responderAllowed`: only the installation whose hash is `ownerHash` may list and answer `/api/link` requests. So the account's owner row also decides which computer may hand out pairing codes to new phones and computers.
- **F** The browser's installation id is Local State `crescent.hub_installation` (`chromium/crescent/workspace_prefs.h`, made in `cloud_account.cc` near line 1219). `CloudAccount::SendSetup` sends the action; `OnSetupResponse` and `OnSetupAnswerChecked` judge the answer; `role == "host"` writes Local State `crescent.hub_owner` (the account id).
- **F** A saved client pairing is judged against the answer by `ReplicaIsStale` (`cloud_account_policy.h`): it is deleted (`DesktopSyncJoin::ForgetAccountReplica`) when the service says `none` or names a **different** `relationship`. **Consequence for this design: the `relationship` must stay the same across a move, or every joined computer would throw its pairing away.**

### 1.2 Starting the Hub

- **F** `PhoneSync` (`chromium/crescent/phone_sync.{h,cc}`) owns the Hub of the whole browser. Its folder is `<user data>/Crescent Sync` (`PhoneSync::Directory`): `device.sqlite`, `hub.sqlite`, `enabled`, `port`, `published.json`, `ids.json`, `profiles.json`, `deleted-profiles.json`, `devices.json`.
- **F** `SyncHubService::Start` (`sync_hub_service.{h,cc}`) opens the two stores, reads or makes the device key (sealed by OSCrypt), calls `DesktopHub::Open(scalar)` (`native/core/sync/desktop.{h,cc}`) and listens (`SyncHttpHost`), advertising `_crescent-hub._tcp` (`SyncBonjour`, TXT `vh`, `h`).
- **F** `DesktopHub` is one `DeviceCore` (the computer's own member device), one `PersistentHub` (journal, chain, snapshot, receipts, acks) and one `HubServer` (transport). **The Hub key is that computer's own device key** (`core.cc:800`, the pairing code's `hub` field is `key_.public_key`; `hub_server.h:49`). A `DeviceCore` whose `hubKey` is empty is the Hub's own (`core.h:114`).
- **F** `DesktopHub::Open` refuses stores that disagree: `HUB_MISMATCH` when the Hub's head is below the device's cursor or the Hub does not know a member; `recoveryKitSaved` is true when no Kit is waiting and the chain has a recovery member (`desktop.cc:469`).
- **F** The Hub starts at launch when the `enabled` mark exists, or when `crescent.hub_owner` is set and `hub.sqlite` exists (`mac_sync_policy.h` `StartsHubAtLaunch`). It does not ask the account service before it listens.

### 1.3 A computer joining

- **F** `CloudAccount::DriveReplica` → `DesktopSyncJoin::UseAccountRelationship(relationship, account id)` opens the account's slot: Local State `crescent.account_replicas` `{<slot key>: {relationship, folder, joined, reached}}` and the folder `<user data>/Crescent Sync Client <slot key>/` (`replica_slots.h`). `RequestDesktopLink` posts `/api/link` with platform `macos`; the Hub computer answers with a pairing code (`PhoneSync::MintLinkCode`), and approves that pairing without a prompt.
- **F** `DesktopReplica` (`native/core/sync/desktop_replica.{h,cc}`) keeps, sealed in `replica.sqlite` space `desktop.client`: `version` (1 or 2), `scalar` (its device key), `device`, `vault`, `hubKey`, `host`, `port`, the optional verified VPN route, `enrolled`, `links`. `LoadIdentity` refuses the store when `core.hub_public_key() != hubKey` or the key is the Hub's own.
- **F** A computer is either a Hub or a joining computer: `DesktopSyncJoin::BlocksHosting` (any client folder blocks hosting), `MustRetireOldHubToJoin` (a Hub folder blocks joining until it is retired to `Crescent Retired Hub <stamp>` by `PhoneSync::RetireHub`).
- **F** `MacSync` (`mac_sync.{h,cc}`) is the joined computer's loop: pull, `PlanApply`, `PlanPublish` through the replica's `CallText`; its record files `published.json` and `ids.json` are in the client folder. The Hub computer runs the same planners in `PhoneSync` with its own `published.json` and `ids.json` in `Crescent Sync`.
- **F** The Hub writes two `settings` records into the vault: `hub.mac` `{v:1, profile, name}` (`PhoneSync::PublishHubMac`) and `hub.vpn` (`PublishVpnRoute`); the joined computer reads them with `DesktopReplica::HubMacRecord` and `HubVpnRecord`.

### 1.4 Routes

- **F** A joined computer knows one IPv4 route from its pairing code (`DesktopHubRoute`, `ReplaceRoute`), and an optional second one it verified from `hub.vpn` (`VerifyVpnRoute`). `SendWithFallback` tries both. `hub_routes.{h,cc}` holds the Hub's own VPN route (`crescent.hub_vpn`).
- **F** The desktop only **advertises** Bonjour (`sync_bonjour.{h,cc}`); nothing on the desktop browses for a Hub. A joined computer therefore cannot find a Hub at a new address by itself.
- **F** A phone remembers the addresses of its pairing code, and browses Bonjour for TXT `vh` = the vault hint **and** `h` = the Hub device id it paired with (`ios/CrescentMobile/Sync/BonjourRoutes.swift` `matches`, called from `SyncEngine.swift` with `client.hubDeviceID`).

### 1.5 What a client verifies

- **F** SPEC 9.3 and 10.2: a client pins the Hub's public key at pairing (`core.meta` `hubKey`, `core.cc:131,170`) and refuses any answer that key did not sign (`hub_client.cc:46-49`; Swift: `ios/Packages/CrescentCore/Sources/CrescentCore/HubClient.swift`).
- **F** SPEC 8.5: independent of the Hub key, a client checks the membership chain from a record it already trusts, the snapshot's author and signature, and every journal entry's signature, epoch and `deviceSeq`.
- **F** SPEC 4.4: any active `member` may sign `member.add` (while fewer than 24 are active) and `member.revoke`. **The Hub key has no special power in the chain.** Being the Hub gives ordering and availability only.

### 1.6 Recovery Kit

- **F** SPEC 11 and `kit.{h,cc}`: the Kit is the private key of the one `recovery` member plus the vault id. `RestoreFromBackup`, then `seed` (8.6), then a `member.add` signed by the Kit key. Rule 4.4(3): the Kit key may sign only that.
- **F** The Hub computer sets `ready` at the account service once the Kit is saved; `release` is impossible from then on.

### 1.7 Phones

- **F** A phone links through `/api/link` (`ios/CrescentMobile/Account/AccountLink.swift`), pairs with the code, pins the Hub key in the shared C++ core, and syncs through the Swift `HubClient`. It queues while the Hub is unreachable (SPEC 7.3a) and re-bootstraps on `STALE_CURSOR` (7.4).
- **F** A phone signed in to an account is on that account's Hub and leaves only by signing out (`SyncEngine.swift` `hubAccount`).

### 1.8 Owner rules in the code

- **F** `mac_sync_policy.h` `MaySignOut(hosts_hub)` blocks the Hub computer's sign-out; `kHubMacSignOutBlockedText` says "Moving the Hub to another computer isn't available yet." `OffersTurnOff` removes Turn Off on an account's Hub.

## 2. What is new, and what is reused

| Need | Reused | New |
| --- | --- | --- |
| B gets the whole journal state | `GET /v2/bootstrap` (chain + snapshot), `Hub::Seed`, `GET /v2/blobs`, `GET /v2/blob/<hash>` | A's freeze; B's staged stores |
| One Hub at any moment | `personalHub` row | actions `offer`, `accept`, `cancel` and three columns |
| Clients trust B | pinned Hub key, membership chain, `LearnMembership` | record `hub.move`, call `GET /v2/handover` |
| A becomes a client, B a Hub | `DeviceCore` stores, `DesktopHub::Open`, `DesktopReplica::Open`, slots, `RetireHub` naming | two store conversions in the core |
| Unreachable A | Recovery Kit key, `member.revoke`, "retire the old Hub and join" | Kit-signed `hub.move`, account action `takeover` |

**Considered and rejected: moving A's Hub key to B**, so that old clients notice nothing. A copy of the key would stay on A (or in its backups), and an old A could then never be told from the real Hub. With separate keys, every client that followed the move refuses the old A for good. It would also break "a device key never leaves its device" (SPEC 4.1).

## 3. Protocol addition (SPEC 8.9, new)

### 3.1 The `hub.move` record

```
{ "v":2, "type":"hub.move", "vault",
  "index",            // 1 for the vault's first move, then +1
  "prev",             // hex SHA-256 of the previous hub.move's CJSON (with its signature); 64 zeros for index 1
  "from",             // device id of the Hub being left
  "to", "toPublicKey",// the new Hub: device id and its key (base64, 65 bytes); to = deviceId(toPublicKey)
  "membershipIndex",  // length of the membership chain when the record was made
  "membershipHead",   // hex SHA-256 of that chain's last record (CJSON with signature)
  "upTo",             // the journal head the new Hub starts from
  "epoch",            // the key epoch at that point
  "moveId",           // UUID v4, the id of the move at the account service
  "signer", "signature" }
```

Exactly these fields (`schema/hub-move.json`). Signature: ECDSA P-256 / SHA-256, raw `r‖s`, over `"crescent/v2/hub-move" 0x00 ‖ CJSON(record without signature)`.

`signer` is one of:
- `from` itself (a planned move), or
- the vault's active `recovery` member (a takeover, section 7). SPEC 4.4 rule 3 gains one clause: the recovery key may also sign `hub.move`.

The records are **not** in the membership chain and take no journal number. Reason: an unknown record type in the chain is `BAD_MEMBERSHIP` for every reader that does not know it, which would block old phones for good even after they are updated past the point; a side list is additive. Each record is bound to the chain by `membershipIndex` and `membershipHead`.

### 3.2 What a client checks (`DeviceCore::AcceptHubMoves`)

Input: the list of records and the Hub's whole membership chain, both from `GET /v2/handover` (3.3).

1. `LearnMembership(chain)`: it must extend the chain this device already verified (F: `core.h`, existing). A failure stops here.
2. Find the first record whose `from` is the device id of the key this device has pinned and whose `index` is above the index it last accepted (0 for none). Earlier records are ignored.
3. From there the records must be consecutive (`index` +1, `prev` = hash of the one before), same `vault`, each `from` = the `to` of the one before.
4. For each: `signer` is `from` and the signature verifies under that device's key from the verified chain, and that device was an active `member` at `membershipIndex`; **or** `signer` is the active `recovery` member and its signature verifies. `membershipIndex` ≤ the chain's length and `membershipHead` matches the record there. `to` is in the chain with `toPublicKey`, role `member`, and is **active at the chain's end** (a Hub revoked later is refused: `HUB_REVOKED`).
5. In one store transaction: `hubKey` = the last record's `toPublicKey`, `hubMoveIndex`, `hubMoveHash`. If the last accepted record's `upTo` is below this device's cursor, set the durable flag `rebaseAfterMove` (only a takeover can cause it; section 7.3).

Errors: `BAD_HUB_MOVE` (shape, signature, chain of records), `HUB_REVOKED`, `NOT_THIS_HUB` (no record starts at the pinned key). Nothing is changed on an error.

Limits of this check, stated plainly:
- **P** A record that was signed for a move that was then cancelled (4.4, step A-abort) stays valid by signature. Only B holds it, and only a client that reaches B's address while B wrongly serves could follow it. B never serves without the account's `accept`. This needs a compromised member computer, which can already read and write the whole vault.
- **P** The Hub keeps the last 64 records. A device pinned to a Hub that was left more than 64 moves ago must pair again.

### 3.3 Calls

| call | who | notes |
| --- | --- | --- |
| `GET /v2/handover` | any active member, signed request (10.1) | `{v:2, moves:[hub.move…], membership:[whole chain]}`; body limit as `bootstrap`. The client cannot check the response signature with its old pin: it first runs 3.2 on the body, then checks `Crescent-Hub-Signature` under the new key, and only then keeps the result. |
| `POST /v2/hub/move/begin` | active `member` device | body `{v:2, moveId, installation:<hex SHA-256 of the caller's installation id>, name, routes:[{k:"ip",host,port}…]}`. The Hub records a *prepared* move for the calling device. `MOVE_IN_PROGRESS` (409) when another move is prepared or frozen; the same `moveId` again is answered the same. Answer `{ok, moveId, head, hubName, cannotFollow:[{device,name,platform}…]}`. |
| `POST /v2/hub/move/freeze` | the device of the prepared move | body `{v:2, moveId}`. Answer `{ok, state:"freezing"}` at once. |
| `GET /v2/hub/move/status?id=<moveId>` | the device of the move | `{state:"prepared"\|"freezing"\|"offered"\|"aborted", error?, move?, head?, host?}`. `move` (the signed record), `head` and `host` (`{devices:{…labels}, deletedProfiles:[…]}`, section 4.6) are present in `offered`. |
| `POST /v2/hub/move/abort` | the device of the move | Allowed in `prepared` only. Later the Hub decides alone (4.4). |

A Hub that does not know these calls answers 404 `NOT_FOUND` (F: the existing table has no such path). B then says "Update Crescent Browser on <A>".

**Frozen Hub.** From `freezing` until the move ends either way, every call that changes the Hub answers `UNAVAILABLE` (503): `POST /v2/ops`, `/v2/ops/batch`, `PUT /v2/snapshot`, `POST /v2/members`, `PUT`/`DELETE /v2/blob/*`, `POST /v2/pair/request`. Reads go on (`ops`, `bootstrap`, `snapshot`, `blob`, `blobs`, `ack`, `hello`). **F** `UNAVAILABLE` is one of the two codes every existing client already retries with the same envelope bytes (SPEC 10.5), so old builds queue and lose nothing.

**Moved.** After the move the old Hub answers every signed call except the move's own with a new error `HUB_MOVED` (410, not retried), body `{error, moves:[…], membership:[…], routes:[{k:"ip",host,port}…]}`, signed by the old Hub key as any refusal is (10.1). This is the *moved responder* (Phase 2). An old client build does not know the code: it reports a failure and keeps its outbox.

**New optional request header** `Crescent-Follows: 1` on signed requests, from a client build that implements 3.2. It is outside the request signature and decides nothing; the Hub keeps the last value per device (`hub.meta`) only to fill `cannotFollow`.

**Bonjour.** No change on the air. A client that implements 3.2 matches on `vh` alone and treats `h` as a hint (iOS `BonjourRoutes.matches`).

### 3.4 Seeding

Unchanged (8.6): the chain as of the snapshot and the snapshot, checked whole before anything is stored; `head = compactedThrough = snapshot.upTo`; counters from `snapshot.deviceSeqs`. SPEC 9.6 holds: B reads the checkpoint from A through authenticated calls and seeds through its own implementation interface.

What the seed rules give, with no new rule:
- A command A accepted before the freeze whose answer the sender never got: the sender resends the same bytes to B, B sees `deviceSeq ≤ last` with no receipt and answers `{seq:0, duplicate:true}` (8.2 step 5). **Not lost, not doubled.**
- A command queued during the freeze: `deviceSeq = last + 1` at B. **Accepted once.**
- A device whose cursor is below `upTo` (a phone away for days): `STALE_CURSOR`, it bootstraps from the snapshot (7.4). Its queued commands still carry the next counters.

### 3.5 Vectors and reference code

- `packages/protocol/src/hubmove.mjs` (make, verify, accept), `schema/hub-move.json`, `vectors/hub-move.json`: a positive chain of three moves (A→B, B→A, A→B), a takeover signed by the recovery key, and refusals: wrong signer, signer not the pinned Hub, gap in `index`, wrong `prev`, `to` revoked later, `to` with role `recovery`, `membershipHead` mismatch, a record of another vault.
- `vectors/hub.json`: one scenario `hub-moves` (freeze answers `UNAVAILABLE`; seed at head; the late duplicate gets `{seq:0,duplicate:true}`; the queued command gets the next seq; a stale cursor bootstraps; state hashes equal on all devices), and `transport.json` gains `HUB_MOVED` (410, no retry) and `MOVE_IN_PROGRESS` (409, no retry).
- `packages/hub` (TypeScript): **P** Phase 1 adds only `GET /v2/handover` (an empty list) and 404 for `/v2/hub/move/*`. It cannot be moved from or to until Crescent Cloud needs it (9.6 already defers the remote seed).

## 4. The move, step by step

### 4.1 Preconditions (checked on B before the button works, and again by A in `begin`)

| Check | Where | If not |
| --- | --- | --- |
| B is signed in, is this account's joined computer, first pull done (`CloudAccount::ReplicaJoined`), `MacSync` phase is steady, no mass-removal question open, replica not `blocked` | B | button disabled with the reason |
| Only one Profile of B's browser is signed in; no other account's pairing or Hub is on B (`OtherPairingHere`, `HubIsAnotherAccounts`) | B | "Another account uses sync on this computer." |
| **Every live Profile of the Hub is linked on B, and B has no Profile with content that is kept on this computer only** (4.7) | B | B first adds the missing Hub Profiles (the existing **Add** path); a local-only Profile blocks with words (owner decision D4) |
| A answers on a route and knows `/v2/hub/move/begin` | B→A | "<A> isn't answering." / "Update Crescent Browser on <A>." |
| A is the account's host with `ready = 1`, its Recovery Kit is confirmed, no membership work is waiting (`DeviceCore::PendingMembership` empty), its own core is level with its journal and not blocked | A | `NOT_READY` with a reason code |
| Both reach the account service | A, B | "Moving your Hub needs the internet on both computers." |

### 4.2 States that survive a restart

Both sides keep one small record. **P** Local State `crescent.hub_move`:

```
{ "role": "from"|"to", "moveId", "relationship", "account", "state", "seq",   // seq: the account service's moveSeq of this offer
  "peer": {"device","name","routes":[…]}, "deadline": <unix s>, "stagedFolder"?: "<name>", "record"?: <hub.move, B only> }
```

A also keeps the move inside `hub.sqlite` (space `hub.move`: `{moveId, to, state, record}`), written in the same transaction that starts the freeze, so the Hub can never restart unfrozen by accident. The Local State copy is for the browser glue; **the store is the truth for "frozen"**.

| Side | States |
| --- | --- |
| A (`from`) | `prepared` → `frozen` → `offered` → `moved` (then the record is cleared) · or → `cancelling` → cleared |
| B (`to`) | `preparing` → `copying` → `waiting` → `staging` → `staged` → `accepted` → `swapped` (then cleared) · or → `abandoned` → cleared |

### 4.3 The steps

| # | Who | Step | Durable effect |
| --- | --- | --- | --- |
| 1 | B | Person confirms. B picks `moveId`, reserves a listening port (binds it once, writes it to the staged folder's `port` file), computes its routes (`SyncHubService::Routes` logic), state `preparing`. | B `crescent.hub_move` |
| 2 | B→A | `move/begin`. A checks 4.1, stores `prepared` (expires after 30 min without a `freeze`). A's Settings shows "Moving your Hub to <B>…". | A store + Local State |
| 3 | B | State `copying`. `MacSync` makes one full round (pull, apply, send) and then **pauses** (no more sends). B copies every Hub file into `Crescent Sync.staged-<moveId>/blobs` with `ListFiles`/`GetFile` (F: `hub_client.h`), checking each hash. A still serves normally: this can take minutes and costs no freeze. | staged folder |
| 4 | B→A | `move/freeze`. State `waiting`; B polls `move/status` every second. | — |
| 5 | A | **Freeze** (one `hub.sqlite` transaction sets `frozen`): the Hub answers `UNAVAILABLE` to writes (3.3). `PhoneSync` stops its publish and apply rounds, its hourly purge and compaction, ends any pairing code (`CancelPairing`, `EndLinkCode`), and refuses its own membership actions with `MOVING`. | A store |
| 6 | A | `DesktopHub::Call("sync")` (its own core to the head, outbox empty), then `"checkpoint"` (a snapshot at `upTo = head`; the Hub's own snapshot is the one write still allowed). Then it makes and signs the `hub.move` (`index` = last + 1, `upTo` = head, `to` = B) and stores it with the move. | A store |
| 7 | A→account | `offer {relationship, to: B's installation hash, move: moveId, seq: moveSeq + 1}`. On 200: state `offered`, `deadline = now + 5 min`. On a refusal (409): unfreeze, state `aborted` with the reason. On no answer: step A-abort below. | account row; A state |
| 8 | B | Sees `offered` with the record. Verifies it (3.2 rules, `to` is itself). One more `SyncPull` until its cursor = `upTo` (the head cannot move: A is frozen). `GET /v2/bootstrap`: the chain and the snapshot; requires `snapshot.upTo == record.upTo` and chain length = `membershipIndex`. Lists the files again and fetches any it lacks. | — |
| 9 | B | State `staging`. `DesktopHub::StageFromReplica` (6.1) writes `device.sqlite` and `hub.sqlite` into the staged folder, plus `published.json`, `ids.json`, `profiles.json`, `devices.json`, `deleted-profiles.json` (4.6). **It refuses unless the state hash of the opened snapshot equals B's own confirmed state hash** (`NOT_LEVEL`): B's replica is provably the Hub's truth. State `staged`. | staged folder complete |
| 10 | B→account | `accept {relationship, move: moveId}`. **This write is the commit point.** On 200 (`role: host`): state `accepted`. | account row; B state |
| 11 | B | **Swap** (file runner, each step safe to repeat): close the replica (`DesktopSyncJoin::CloseActive`); rename the client folder to `Crescent Retired Client <stamp>` and drop the slot (F: the naming and the slot drop exist, `RetireRevokedAccountReplica`); rename the staged folder to `Crescent Sync`; write `enabled`; set `crescent.hub_owner`; clear `crescent.hub_vpn`. State `swapped`. | B is a Hub on disk |
| 12 | B | `PhoneSync::TurnOn()` opens the Hub (`DesktopHub::Open` on the promoted stores), listens on the reserved port, advertises Bonjour. `PublishHubMac()` writes `hub.mac` with B's name; `hub.vpn` is retracted (it named A's address). `CloudAccount::StartLinking()`. Record cleared; Settings shows the result. | B serves |
| 13 | A | While `offered` it asks the account `lookup` every 5 s. `role: client` with the same `relationship` and `moveId`: state `moved`. | A state |
| 14 | A | **Demote** (file runner, each step safe to repeat): stop the Hub (`SyncHubService::Stop`); `DesktopReplica::StageFromHub` (6.2) writes `Crescent Sync Client <slot key>/replica.sqlite` with A's own key, `hubKey` = B's, B's first route, `enrolled`, one link per Profile in `profiles.json`, `hubMoveIndex`; copy `published.json` and `ids.json` beside it; write the client folder's `enabled`; write the slot `{relationship, folder, joined: relationship}`; rename `Crescent Sync` to `Crescent Retired Hub <stamp>`; clear `crescent.hub_owner` and `crescent.hub_vpn`. | A is a joined computer on disk |
| 15 | A | `DesktopSyncJoin::UseAccountRelationship` opens the pairing; `VerifyRoute` tries B's routes until `hello` shows B's key; `MacSync` starts. Phase 2: the moved responder starts on A's old port. Record cleared; Settings shows "Your Hub moved to <B>." | A syncs through B |

The freeze lasts steps 5 to 12: a checkpoint, one account write each way, one bootstrap download (at most 48 MiB on a local network) and a store conversion. **U** Expected under 15 seconds for an ordinary vault; measure it in the two-Mac run.

### 4.4 Every failure point

"Unfreeze" means: one `hub.sqlite` transaction clears the move, `PhoneSync` resumes its rounds. The `hub.move` record made for it is discarded. Its `index` is used again by the next move (clients need consecutive indexes); the new record differs by `moveId` and `upTo`. The discarded one is the limit described in 3.2. A writes the `seq` it is about to offer into its move record **before** it sends the `offer`, so a restart always knows which `seq` to cancel.

| When | What happens | Result |
| --- | --- | --- |
| B quits or crashes in `preparing`/`copying` | A's `prepared` expires after 30 min (B's next launch sends no `move/abort`, see `HubMove::Resume`). B deletes the staged folder. | Nothing changed. |
| A quits in `prepared` | On launch A clears it. B's poll fails; B says "<A> stopped answering. Your Hub did not move." and resumes `MacSync`. | Nothing changed. |
| Network lost between A and B before step 7 finished | B cannot see `offered`. A goes on to `offered` by itself; with no `accept` by the deadline it runs **A-abort**. | Hub stays on A. |
| **A-abort** (A is `offered` past its deadline, or the `offer` got no answer) | State `cancelling`. A sends `cancel {relationship, move, seq}` and **stays frozen until the account service answers**. 200: unfreeze. `409 not_owner`: `lookup`; if it says `client`, B accepted in time: go to step 13. | Exactly one outcome; A never unfreezes on a guess. |
| A crashes while `frozen` (before the offer was confirmed) | On launch the store says `frozen`. With no `seq` recorded, no offer was ever sent: unfreeze. With a `seq` recorded: A-abort (the `cancel` kills an offer that may still be in flight, and a `409 not_owner` means B already accepted). | Hub stays on A, or the move completes. |
| A crashes while `offered` | On launch: still frozen (the store says so; the Hub listens but refuses writes). `lookup`: `host` with the move pending: keep waiting until the deadline, then A-abort. `client`: step 13. | Either outcome, never both. |
| A has no internet while `offered` or `cancelling` | A stays frozen and says "Finishing the move needs the internet." It cannot know whether B accepted. | No Hub accepts writes until A is online. Devices queue. |
| B crashes in `waiting`/`staging` | On launch: staged folder incomplete: delete it; `lookup` says `client` with the move pending for this installation: B may start again from step 8 if A is still `offered`, else it abandons. | Hub stays on A (A-abort) or the move completes. |
| B crashes in `staged` (before or during `accept`) | On launch `lookup`: `host`: the accept arrived: go to step 11. `client`, move pending: send `accept` again. `client`, nothing pending: A cancelled: delete the staged folder, reopen the replica, resume `MacSync`. | Never serves from a seed A did not hand over. |
| `accept` is refused `409 move_cancelled` | As the last case. | Hub stays on A. |
| B crashes in `accepted` (during the swap) | On launch the swap is repeated from its first step; each rename is skipped when already done. | B becomes the Hub. |
| B's `DesktopHub::Open` fails after the swap | B is the account's Hub and cannot serve: Settings shows the Hub error card (existing) with **Try again**. The staged stores were verified in step 9, so this is a disk or keychain fault. A is already a client or becoming one. | No writes are accepted anywhere until B opens; nothing is lost (devices queue). Listed as a risk. |
| A crashes during the demote | On launch state `moved`: repeat the demote from its first step. | A becomes a client. |
| A cannot reach B after the demote | "Your Hub isn't answering." (existing). A's changes are sent when it does. | Normal offline behaviour. |
| A third device writes during the freeze | `UNAVAILABLE`, retried later, lands on B (after it follows, section 5) with its next counter. | Not lost. |
| Its write was accepted just before the freeze and the answer was lost | It is inside the checkpoint; the resend gets `{seq:0, duplicate:true}` from B. | Not lost, not doubled. |
| A phone offline for days comes back | Section 5.3. | Follows, bootstraps if its cursor is stale. |
| Two computers B and C both press the button | A's `begin` answers the second `MOVE_IN_PROGRESS`: "Another computer is becoming your Hub." | One move. |
| A delayed duplicate of an `offer`, `accept` or `cancel` arrives late | Refused by the `moveSeq` rule (section 5.1). | No second Hub. |
| Switching back | The same flow with the roles exchanged; `hub.move` index 2. A's Hub folder is new (the retired one is not reused). | Works any number of times. |

### 4.5 Why two Hubs can never accept writes at once

1. A accepts a write only while its store is not frozen. It is frozen before the checkpoint and stays frozen until the account service has confirmed a `cancel`.
2. B listens only after its own `accept` returned 200, or a `lookup` after a crash says `host`.
3. `accept` succeeds only while the row has `pendingHash` = B and the same `moveId`; `cancel` clears exactly that. They are single SQL statements on one row, so one of them wins.
4. So "A unfrozen" implies "cancel won" implies "accept can no longer win" implies "B never listens", and "B listens" implies "accept won" implies "cancel fails" implies "A stays frozen and demotes".

### 4.6 Hub-side files that move with the role

| File | From A to B | From B's client folder to B's Hub folder |
| --- | --- | --- |
| `devices.json` (what each device called itself; F: `phone_sync_model.h`) | in `move/status` `host.devices`; B adds an entry for A (`platform: macos`, A's name) and drops its own | — |
| `deleted-profiles.json` (ids of Profiles the person deleted; F: `profile_delete_policy.h`) | in `host.deletedProfiles` | — |
| `published.json`, `ids.json` | — | copied: B's `MacSync` record becomes its `PhoneSync` record |
| `profiles.json` `{profiles:{id: folder}}` | — | built from the replica's `LinkedProfiles()` |
| journal acks and last-seen | not moved; B starts them empty | — |
| pairing sessions, link codes | not moved | — |

**U** `published.json` and `ids.json` have the same format on both sides. The design doc says `MacSync` "reuses the collector, `ApplyToBrowser`, `NodeIds`" and calls the same `PublishNow`, and both name the files identically (`phone_sync.cc:77-80`, `mac_sync.cc:63-64`), but I did not compare the readers field by field. **The implementer must prove it with the core test in 9.1 ("a promoted Hub's first publish sends nothing; a demoted Hub's first round sends nothing") before any UI work.** If they differ, convert in `hub_move.cc`; do not start from an empty record (an empty record plus `LinkBaseline` is safe from loss but can bring back things deleted during the move).

**U** Whether a Hub seeded with empty `last_seen` treats devices as dormant for compaction (8.4, 90 days). Seed should stamp every active member as seen now; check `Hub::Seed`.

### 4.7 Profiles: the one real hazard

- **F** The Hub computer's publisher treats a Profile that its record knows and whose folder is gone as **deleted by the person**, and deletes it on the Hub (`profile_delete_policy.h:456`, `phone_sync_collect.h:170`). A joined computer never sends a Profile's Trash (`desktop_replica.h` `GeneralRefusal`).
- **F** A joined computer may lack a Hub Profile ("Research · on your Hub, not on this Mac", **Add**), and may keep a Profile on this computer only.
- **P** Therefore, before `begin`: B adds every live Hub Profile it lacks (the existing **Add** path, no question asked: the confirmation says so) and waits for the apply. B's staged `published.json` and `profiles.json` then cover exactly the Profiles the Hub has.
- **P** A Profile kept on B only: a Hub computer hosts every Profile (F: `settings_view.cc` line near 3137 says so). Phase 1 blocks the move with "Add ‘Side project’ to your Hub, or delete it, before this computer can be your Hub." (D4 offers the alternative.)
- **P** On A after the demote every Profile is linked (they were all the Hub's), so A has no unlinked Profile and nothing to ask.

## 5. Account service change and discovery

### 5.1 `crescent-cloud`

Migration `apps/accounts/migrations/0006_hub_move.sql`:

```sql
-- Moving a finished personal Hub to another installation of the same account (browser issue #274).
ALTER TABLE personalHub ADD COLUMN pendingHash TEXT;                    -- the installation offered the Hub, or NULL
ALTER TABLE personalHub ADD COLUMN moveId TEXT;                         -- the last move offered or accepted, or NULL
ALTER TABLE personalHub ADD COLUMN moveSeq INTEGER NOT NULL DEFAULT 0;  -- grows with every offer and cancel
```

`personal-hub.ts`: the action list gains `offer`, `accept`, `cancel` (and in Phase 4 `takeover`). `personalHub()` gets the parsed body instead of two fields. Validation: `to` matches `^[a-f0-9]{64}$` and is not the caller's own hash; `move` is a UUID; `seq` is an integer ≥ 1; otherwise `400 invalid_request`.

**`offer`** (the host gives the Hub to `to`):
```sql
UPDATE personalHub SET pendingHash = ?to, moveId = ?move, moveSeq = ?seq
WHERE userId = ?user AND ownerHash = ?hash AND relationship = ?rel AND hosting = 'personal' AND ready = 1
  AND ( (moveSeq = ?seq - 1 AND pendingHash IS NULL)
     OR (moveSeq = ?seq AND moveId = ?move AND pendingHash = ?to) )         -- the same offer again
  AND NOT EXISTS (SELECT 1 FROM personalHub WHERE ownerHash = ?to)
```
No row changed → read the row and answer `409` with the first that applies: `not_owner`, `not_ready`, `target_hosts` (the target hosts another account's Hub), `move_conflict` (body carries `moveSeq`).

**`accept`** (the target takes it; the commit):
```sql
UPDATE personalHub SET ownerHash = ?hash, pendingHash = NULL
WHERE userId = ?user AND relationship = ?rel AND hosting = 'personal' AND pendingHash = ?hash AND moveId = ?move
```
No row changed → if the row has `ownerHash = ?hash AND moveId = ?move`, answer 200 (the same accept again); else `409 move_cancelled`. A unique-constraint failure on `ownerHash` → `409 target_hosts`.

**`cancel`** (the host takes the offer back, including one that may still be in flight):
```sql
UPDATE personalHub SET pendingHash = NULL, moveId = NULL, moveSeq = MAX(moveSeq, ?seq)
WHERE userId = ?user AND ownerHash = ?hash AND relationship = ?rel AND moveSeq <= ?seq
```
No row changed → `409 not_owner` if the caller no longer owns the row (the accept won), else 200 (already cancelled).

Why `moveSeq`: an `offer(seq n)` that arrives after its own `cancel(seq n)` finds `moveSeq = n` with `moveId` NULL and is refused, and one that arrives after a later offer finds `moveSeq > n - 1`. A late `accept` finds `pendingHash` NULL or another `moveId`. No ordering of delayed requests gives the row to a computer whose seed is stale.

The answer of every action gains, and old clients ignore (F: `OnSetupAnswerChecked` reads only named fields): `moveSeq` (number), `move`: `null`, or `{id, to: "this"|"other"}`. `canRelease` is unchanged. `claim`, `ready`, `initialized`, `release`, `/api/link` and `responderAllowed` are untouched: after `accept` the new owner is the only installation that may answer link requests, with no further change.

Backward compatibility: an old service answers `400 invalid_request` to `offer`; A reports `ACCOUNT_REFUSED` and unfreezes; B says "Moving the Hub isn't available yet." An old browser never sends the new actions and sees the same answers as today; after a move it sees `role: client` with the unchanged `relationship`, so `ReplicaIsStale` stays false.

What the service can and cannot do: it can refuse a move, and (as today, by deleting or changing the row) stop sync. It cannot make clients follow any computer: they follow only a `hub.move` signed by the Hub key they pinned or by the Recovery Kit. It sees installation hashes and UUIDs, never a key, a route or vault data.

Tests, `apps/accounts/test/personal-hub.test.ts` (same in-memory D1 shim; it needs `0006` loaded):
1. offer by the host, accept by the target: roles swap, `relationship` unchanged, the old host's `ready` is `409 not_owner`, the new host may answer `/api/link` (`canRespond`), the old one may not.
2. offer by a client, by a host with `ready = 0`, with a wrong `relationship`, to itself, to an installation that hosts account `b`: each refused with its code.
3. two offers at once to two targets with the same `seq`: exactly one 200; only that target can accept.
4. accept twice: both 200. accept by a third installation: `409 move_cancelled`.
5. cancel then accept: `409 move_cancelled`; the host is still the host. accept then cancel: `409 not_owner`.
6. cancel(seq n) before offer(seq n) arrives: the offer is `409 move_conflict`. offer(n), cancel(n), the same offer(n) again: refused. offer(n + 1) works.
7. offer(n) to B, offer(n + 1) to C without a cancel: refused (`pendingHash` not NULL) with `move_conflict`.
8. move there and back: `moveSeq` grows, the final owner is the first host.
9. `lookup` shows `move.to` as `this` to the target and `other` to everyone else; account deletion still cascades.

Deploying is the owner's step (AGENTS.md: implementation does not authorize deployment). Phase 1 can be tested against `accounts-dev` or a local worker (`--crescent-accounts-origin`).

### 5.2 How a joined computer follows (Phase 2)

**P** In the core, so desktop and phone share it: `HubClient::Signed` fails with a wrong response signature → `HubClient::FollowMove()`: `GET /v2/hello`; if `hub.publicKey` differs from the pin, `GET /v2/handover`, `DeviceCore::AcceptHubMoves`, verify the handover answer's signature under the new key, retry the original call once. `DesktopReplica` then rewrites `hubKey` in its sealed state in the same transaction (its `LoadIdentity` compares the two).

Where the new Hub's address comes from, in order:
1. **The old Hub.** A's moved responder answers `HUB_MOVED` with B's current routes (A is B's client and knows them). `DesktopReplica` tries each with `ReplaceRoute` (F: it already checks `hello` against the pinned key, `NOT_THIS_HUB`), after `AcceptHubMoves` on the body. Works on the local network and on the VPN route, as long as A is on.
2. **Bonjour**, phones only today (the desktop does not browse; adding a desktop browser is optional later).
3. **The account** (Phase 5), for "A is off and C is not on B's network": a *Hub notice* the Hub writes to the account service: `AES-256-GCM(HKDF-SHA256(vaultKey[epoch], salt = UTF-8(vault), info = "crescent/v2/hub-notice"), nonce, CJSON({v:2, moves, routes}))`, stored as an opaque blob of at most 8 KiB with its `epoch`, returned in `lookup` to the account's installations and to phones. The service cannot read the routes (today's pairing code through `/api/link` shows them in clear base64; this is better) and cannot forge a move. Not in Phase 1 to 3.

Until Phase 2, a third computer C shows "Your Hub isn't answering" after a move and keeps everything; B's confirmation lists it (`cannotFollow`).

### 5.3 Phones

What the phone must do (Phase 3, `ios/`):
1. Core: nothing phone-specific; `crescent_sync.h` gains `crescent_core_accept_hub_moves(core, moves_json, membership_json)` and `crescent_core_hub_move_index`. `CRESCENT_SYNC_ABI` is bumped.
2. `ios/Packages/CrescentCore/Sources/CrescentCore/HubClient.swift`: the same `followMove` as 5.2 (on a response the pinned key did not sign, and on `HUB_MOVED`); send `Crescent-Follows: 1`.
3. `BonjourRoutes.matches`: match `vh` only; prefer a service whose `h` is the pinned Hub, then try the others (at most `limit`). `SyncEngine` already refreshes `hubDeviceID` from the client.
4. `SyncEngine`: after a follow, replace the saved addresses with the ones that answered; show once "Your Hub is now <name>." (the name from `hub.mac`).
5. Nothing is paired again: the device key, the vault keys and the membership are untouched.

What an old phone build does: its Bonjour match needs `h` = A, so it never tries B; A's old addresses answer nothing (Phase 1) or `HUB_MOVED`, an unknown error (Phase 2). It shows "can't reach your computer", keeps its outbox (SPEC 7.3a) and its tabs, and follows after an App Store update with nothing lost. **So Phase 3 should ship to TestFlight/App Store before the owner moves a Hub that has phones**, and until a phone has sent `Crescent-Follows`, B's confirmation names it.

A phone that was offline for days: first pass finds B by Bonjour (same network) or A's `HUB_MOVED`; follows; `pull(after = cursor)`; `STALE_CURSOR` if it is behind `upTo`, then bootstrap from the snapshot; then its outbox with the next counters. If the membership changed while it was away, `LearnMembership` in step 1 of 3.2 brings the chain first.

**U** How the iOS app's own model is reconciled after a re-bootstrap (`SyncBridge.swift`, `TreePlanner.swift`) was not read; today's `STALE_CURSOR` path already does it, and a planned move adds no new case.

## 6. Core and browser changes

### 6.1 `native/core/sync` (new `hub_move.{h,cc}` plus small additions)

| Function | Does | Refuses |
| --- | --- | --- |
| `MakeHubMove(crypto, signer_key, fields)` / `VerifyHubMoves(crypto, chain, pinned_key, last_index, records)` | 3.1, 3.2 | `BAD_HUB_MOVE`, `HUB_REVOKED`, `NOT_THIS_HUB` |
| `DeviceCore::AcceptHubMoves(records, membership)`, `hub_move_index()` | 3.2 step 5; `core.meta` gains `hubMoveIndex`, `hubMoveHash`, `rebaseAfterMove` | as above |
| `Hub`: space `hub.move` (the move in progress), `hub.moves` (records, last 64), `frozen()`; `HubServer`: the calls of 3.3, the freeze, `Crescent-Follows` | 3.3 | `MOVE_IN_PROGRESS`, `NOT_READY`, `UNAVAILABLE` |
| `DesktopHub::Call`: `"moveStatus"`, `"moveFreeze"` (sync, checkpoint, sign: step 6), `"moveOffered"`, `"moveAbort"`, `"moveDone"`; a `"move"` event through `TextEvents` | the Hub side for the browser glue | `MOVING` for `pairingCode`, `approve`, `revoke`, `recoveryKit`, `command`, `purge`, `compact` while frozen |
| `static Json DesktopHub::StageFromReplica(crypto, replica_store, device_store, hub_store, bootstrap_answer, move_record, now)` | Checks the record and the snapshot; writes `desktop.history` `keepFiles: true` in `device_store` in the staging transaction (a Hub made by a move deletes no file in a purge, for good: nothing carries over which files earlier open tabs named); requires replica cursor = `upTo` and equal state hashes; copies `core.meta/state/keys/chain/pending/ids/snapshot` to `device_store` with `hubKey` cleared and `hubMoveIndex` set; `Hub::Seed` into `hub_store`; stores the records in `hub.moves`. Returns the device scalar for the host to seal. Both target stores must be empty. | `NOT_LEVEL`, `BAD_SNAPSHOT`, `BAD_HUB_MOVE`, `STORES_NOT_EMPTY` |
| `static Json DesktopReplica::StageFromHub(crypto, device_store, replica_store, scalar, move_record, route, links)` | Requires an empty outbox and no pending membership; copies the `core.*` spaces with `hubKey` = `toPublicKey`; writes the relationship state (version 2, `enrolled`, `links`). | `UNSENT_CHANGES`, `PENDING_MEMBERSHIP`, `STORES_NOT_EMPTY` |
| `HubClient::FollowMove()` (Phase 2) | 5.2 | — |

**U** The exact list of `core.*` spaces is taken from `DesktopReplica::Open`'s emptiness check (`desktop_replica.cc:123`); `core.pairings` is not copied. Confirm against `core.cc`'s `Load`/`Save` that nothing else is keyed to the role (I saw only `hubKey` and `phonePairing` in `core.meta`).

**U** `DesktopHub::Open` on promoted stores: by reading `desktop.cc:424-470` it passes (`head == cursor`, every member known, a recovery member exists so `recoveryKitSaved` is true and no new Kit is made). Covered by the first core test in 9.1.

### 6.2 `chromium/crescent`

| File | Change |
| --- | --- |
| new `hub_move_policy.h` | Pure rules: the two state machines of 4.2 (`NextFromStep`, `NextToStep` from state + facts), the preconditions and their words, every UI string of section 8, the swap and demote step lists. Checked by `hub_move_smoke.cc`. |
| new `hub_move.{h,cc}` | `HubMove::Get()`: `View view()`, `Subscribe`, `Start()` (B), `Cancel()` (B, before the freeze), `Resume()` (both, at launch from `crescent.hub_move`). Drives `DesktopSyncJoin::PostToReplica` (B's calls to A), `PhoneSync` (A's Hub), `CloudAccount` (the three actions), the file steps. |
| `cloud_account.{h,cc}`, `cloud_account_policy.h` | `HubMoveCall(action, fields, done)` on the setup loader slot; parse `moveSeq`, `move`; while `crescent.hub_move` exists, `OnSetupAnswerChecked` hands the answer to `HubMove` first and does **not** run its own `host`/`client`/`oldHub` branches (they would call `TurnOn` on a computer that still has a client folder, or offer "retire the old Hub" on A). |
| `phone_sync.{h,cc}` | `FreezeForMove`, `UnfreezeAfterMove` (rounds, purge timer, pairing); `StopForDemote(done)`; start-up: a frozen Hub listens but runs no rounds; `View` gains `moving`. |
| `sync_hub_service.{h,cc}` | pass the reserved port; nothing else (the core does the freeze). |
| `desktop_sync_join.{h,cc}`, `sync_replica_service.{h,cc}` | `MoveCall` (begin, freeze, status, abort, bootstrap, files) on the replica's sequence; `RetireForPromotion(done)` (close, set the folder aside, drop the slot); opening a slot made by a demote. |
| `mac_sync.{h,cc}`, `mac_sync_policy.h` | `PauseForMove`/`Resume`; `kHubMacSignOutBlockedText` new words (8.4); "Hub Mac" → "Hub" in shared words where touched. |
| `settings_view.cc` | section 8. |
| `workspace_prefs.h` | `crescent.hub_move` (Local State dictionary). |
| `onboarding/welcome.js` | the sign-out line's words (it must equal the constant; `tests/leaving_the_hub.test.mjs` compares). |

Sealing: the Hub's stores and the replica's store are sealed differently (`sync_sqlite_store`, `sync_sealed_store`). The core functions take `crescent_store` tables, so each side opens source and target through its own wrapper; **no key or scalar is ever written unsealed, logged, or put in Local State** (`crescent.hub_move` holds ids, names, routes and the public record only).

## 7. The old Hub cannot be reached

### 7.1 Recommendation

**Take over only with the Recovery Kit. No takeover after N days.**

- "Not answering" cannot be told from "running on another network with a phone writing to it". A takeover while A lives makes two journals; a planned move cannot.
- The Kit is already the vault's authority when the Hub is gone (SPEC 11, DEC-SYNC-V1), and signing with it proves the person, not just the account session, wants this.
- A timer would let anyone who holds the account session and one joined computer take the Hub by keeping A off the network.
- B needs no backup bundle: it holds the vault. The Kit only authorizes.

### 7.2 Flow (Phase 4)

1. B: Settings › Account shows "Your Hub isn't answering." (existing) and **Make this computer the Hub…**. Because A does not answer, the sheet asks for the Recovery Kit (code or file; F: `recovery_kit_file.h`, `kit.h`).
2. B checks the Kit against its own verified chain (vault id; the key is the active `recovery` member). The Kit stays in memory for this step only.
3. B makes its own snapshot at its cursor (`DeviceCore::Snapshot`; B is a member), seeds the staged Hub from it and its chain, and signs `hub.move` with **the Kit key** (`from` = A, `to` = B, `upTo` = B's cursor).
4. Account: `takeover {relationship, move, seq: moveSeq + 1}`:
   `UPDATE personalHub SET ownerHash = ?hash, pendingHash = NULL, moveId = ?move, moveSeq = ?seq WHERE userId = ?user AND relationship = ?rel AND hosting = 'personal' AND ready = 1 AND moveSeq = ?seq - 1 AND pendingHash IS NULL`. Two computers at once: one wins. The service cannot check the Kit and need not: without the Kit-signed record no client follows.
5. B swaps and starts (steps 11, 12), then signs `member.revoke` for A's device (new epoch, wraps for everyone left, SPEC 4.5). A's key can no longer write to the Hub, and every device that learns the chain refuses entries A signs.
6. What A accepted after B's last pull is not in B's journal. Devices that hold it get it back by the rule in 7.3.

### 7.3 If the old Hub comes back

| Layer | Rule |
| --- | --- |
| A asks | **P** A Hub asks `lookup` when it starts and every minute (it already polls). `role: client` for its own `relationship` while no move of its own is `offered`: it is **superseded**: it freezes at once (the same store flag), stops listening, and never unfreezes. |
| A rejoins | A's device was revoked, so it joins as a new device by the path that exists: `PhoneSync::RetireHub`, then the account link (F: `retireOldHub`, `RetireRevokedAccountReplica`'s relink by Profile id). Its Profiles have content, so the link is the union (`LinkBaseline`): what only A has goes up, nothing is removed. Words: "Your Hub is now <B>. This computer joined it again; everything here was kept." |
| Clients refuse A | Any client that followed pins B; A's answers fail the signature check. |
| The gap | A without internet on a network with a phone that has not heard: they keep syncing with each other. When the phone follows, its cursor is above the record's `upTo`: `rebaseAfterMove`. It bootstraps from B and sends its own state as a union (desktop: `LinkBaseline` again; never the three-way record, which would read the missing nodes as deletions). **U** iOS needs the same union step; not designed here in detail. |

A superseded Hub that has no internet cannot know. A lease ("a Hub that has not confirmed its role for 7 days stops") would close that at the price of making the account service a condition of local sync; see D5.

## 8. UI (Settings › Account, native Views, `SettingsView`)

Rows use the existing helpers (`Card()`, `Row`, `Label`, `Note`, `Action(card, text, button, callback)`). Shared words say "computer". One new row per state; no new page.

### 8.1 On a joined computer (in `JoinHubCard`, under "Syncing with <A> · Up to date")

| State | Row text | Button |
| --- | --- | --- |
| Ready | "Your Hub is <A>. It keeps your computers and phones in sync." | **Make this computer the Hub…** |
| Not possible | The same, and a muted second line with the first reason: "<A> isn't answering." · "Update Crescent Browser on <A>." · "Add ‘<Profile>’ to your Hub, or delete it, first." · "Another account uses sync on this computer." · "Moving your Hub needs the internet." | disabled |

Confirmation (the existing native confirm dialog):

> **Make this computer your Hub?**
> Your Hub moves from <A> to this computer. Your other devices follow by themselves, and nothing is removed.
> Keep both computers open until it finishes. After that, this computer needs to be on for your devices to sync.
> *(only when needed)* <Profile> from your Hub will be added to this computer.
> *(only when needed)* <Device> needs the latest Crescent first. It stops syncing until it is updated.
>
> **Move Hub** · Cancel

Progress (the row's button becomes a spinner; **Cancel** stays until the freeze starts):

| State | Text |
| --- | --- |
| `preparing` | "Getting ready…" |
| `copying` | "Copying saved pages · 12 of 40" (omitted when there are none) |
| `waiting` … `swapped` | "Moving your Hub…" (no Cancel) |

Result: the page rebuilds as the Hub's (`PhoneSyncCard`), with no notice of its own: its "This computer is your Hub." row says it (owner, 2026-12-08).

Failures (a muted line under the row; the button is back):

| Cause | Text |
| --- | --- |
| A stopped answering before the freeze, or cancelled | "<A> stopped answering. Your Hub did not move." |
| `MOVE_IN_PROGRESS` | "Another computer is becoming your Hub. Try again in a few minutes." |
| the account service refused or is old | "Moving your Hub isn't available right now. Try again later." |
| `target_hosts` | "This computer already hosts another account's Hub." |
| `NOT_LEVEL` | "This computer wasn't up to date with <A>. Your Hub did not move. Try again." |
| no internet after the freeze | "Finishing the move needs the internet. It continues by itself." |

### 8.2 On the Hub computer (in `PhoneSyncCard`)

| State | Text |
| --- | --- |
| Normal | Row: "This computer is your Hub." Note: "To move your Hub, open Crescent Browser on the other computer and choose Settings › Account › Make this computer the Hub." |
| `prepared` … `offered` | "Moving your Hub to <B>…" (the pairing, device and Recovery Kit buttons are disabled) |
| `cancelling` without internet | "Finishing the move needs the internet. It continues by itself." |
| After | The page rebuilds as a joined computer's, with the notice **"Your Hub moved to <B>. This computer now syncs through it."** |
| Cancelled | Notice: "Your Hub did not move. It is still this computer." |

### 8.3 Welcome

No new step. A computer signing in to an account that has a Hub still joins it; it can become the Hub afterwards from Settings. (Offering the move inside Welcome is a later option.)

### 8.4 Sign-out on the Hub computer

`kHubMacSignOutBlockedText` (and the same line in `welcome.js`):

> "This computer is your Hub, so it stays signed in: your other devices sync through it. To sign out, first make another computer your Hub in its Settings › Account."

That is how a Hub computer is retired: move the Hub, then **Sign out of this account** works (it is a joined computer then; `MaySignOut(false)`). With no second computer the answer stays "it stays signed in".

### 8.5 Phones

No control. One notice after a follow: "Your Hub is now <B>." Settings shows the new name from `hub.mac`.

## 9. Implementation plan

### Phase 1: move between two reachable computers (first PR pair; tested live on two Macs)

`crescent-cloud` PR (S): 5.1 with its nine tests. Deployed to `accounts-dev` by the owner.

`crescent-browser` PR, in this commit order (each builds and passes its tests):

| # | Commit | Files | Tests | Size |
| --- | --- | --- | --- | --- |
| 1 | SPEC 8.9, schema, reference code, vectors | `packages/protocol/SPEC.md`, `schema/hub-move.json`, `src/hubmove.mjs`, `src/refhub.mjs`, `vectors/hub-move.json`, `vectors/hub.json`, `vectors/transport.json`, `vectors/manifest.json`, `packages/hub/hub.mjs` (handover, 404) | `npm run test:protocol`, `packages/hub/test` | M |
| 2 | Core: record, `AcceptHubMoves`, Hub freeze and calls | `native/core/sync/hub_move.{h,cc}`, `core.{h,cc}`, `hub.{h,cc}`, `hub_server.{h,cc}`, `desktop.{h,cc}`, `sources.txt`, `desktop_sources.txt` | vectors in `test/`; new `test/hub_move_test.cc` part 1 | L |
| 3 | Core: `StageFromReplica`, `StageFromHub` | `desktop.{h,cc}`, `desktop_replica.{h,cc}` | `test/hub_move_test.cc` part 2 (below) | L |
| 4 | Pure rules | `chromium/crescent/hub_move_policy.h`, `hub_move_smoke.cc`, `BUILD.gn` | the smoke | M |
| 5 | Account calls | `cloud_account.{h,cc}`, `cloud_account_policy.h`, `cloud_account_smoke.cc` | parse of `moveSeq`/`move`; the hand-over to `HubMove` | S |
| 6 | `HubMove`, both roles, restart | `hub_move.{h,cc}`, `phone_sync.{h,cc}`, `desktop_sync_join.{h,cc}`, `sync_replica_service.{h,cc}`, `sync_hub_service.{h,cc}`, `mac_sync.{h,cc}`, `workspace_prefs.h` | `sync_hub_service_smoke.cc` (a frozen Hub restarts frozen; writes get 503, reads work), `mac_sync_smoke.cc` (pause) | L |
| 7 | Settings and words | `settings_view.cc`, `mac_sync_policy.h`, `onboarding/welcome.js`, `tests/leaving_the_hub.test.mjs` | `tools/chromium-settings-qa.mjs` rows | M |
| 8 | One-machine real-browser run, docs | new `tools/chromium-hub-move-qa.mjs` (two instances, two user data folders, loopback, a local accounts worker), `docs/qa/two-mac-hub-setup.md` section K, `tools/two-mac-qa/README.md`, `docs/design/hub-switch.md` (this document), `docs/implementation-status.md`, `plan.json` + `plan.html` (`DEC-HUB-MOVE`; both must agree) | the script | M |

`test/hub_move_test.cc` (the Hub as oracle, like `two_desktop_test.cc`):
1. **Round trip.** Hub A with a model browser, replica B, a fake phone P. Move A→B. Then: `DesktopHub::Open` on B's staged stores is `opened` with `recoveryKitSaved` true; `DesktopReplica::Open` on A's is `ready`; state hashes of A, B, P equal; **B's first `PlanPublish` and A's first `MacSync` round make zero commands**; P follows by `AcceptHubMoves` and syncs.
2. **No loss, no double.** P sends e1 (accepted, answer dropped), freeze, P sends e2 (`UNAVAILABLE`), move, P resends both to B: e1 `{seq:0,duplicate:true}`, e2 a new seq; the node of each exists once.
3. **Stale phone.** P's cursor far below `upTo`: `STALE_CURSOR`, bootstrap, queued commands accepted, hash equal.
4. **Crash at every step.** For each numbered step of 4.3 on each side: stop there, reopen from the stores, run the recovery of 4.4 against a fake account row, and assert that at no point both Hubs accept an append, and that the end state is one of the two legal ones.
5. **Not level.** B one entry behind: `StageFromReplica` is `NOT_LEVEL` and writes nothing.
6. **There and back, three times**, with random edits between (`CRESCENT_APPLY_SEEDS`): hashes equal, record indexes 1 to 6, P pinned to the right key each time.
7. **Refusals:** frozen Hub refuses `approve`, `revoke`, `recoveryKit`, a second `begin`; `StageFromHub` with a waiting Kit or outbox.
8. **Profiles:** a Hub Profile B lacks: the precondition fails; after it is added the first publish deletes nothing.

`hub_move_smoke.cc`: every state and fact combination of both machines; `A-abort` never unfreezes without a confirmed cancel; the swap and demote lists are idempotent; the words of section 8.

### Phase 2: third computers follow (M)

`HubClient::FollowMove`, the moved responder on A (`sync_http_host`, a small handler in the core), `DesktopReplica` route replacement, `Crescent-Follows`, `cannotFollow` in the confirmation. Tests: `hub_move_test.cc` with a second replica C that finds B through A's `HUB_MOVED`; C refuses a forged record; two-Mac script K9 needs a third machine or a second Profile folder on one Mac.

### Phase 3: phones follow (M, `ios/`)

5.3. Tests: `HubClientTests.swift` (follow, refuse a stranger, refuse a record not from the pin), `BonjourRoutes` matching, `native/core/sync/tools/fake_phone.cc` script; one real iPhone run (K10, K11).

### Phase 4: Recovery Kit takeover and the superseded Hub (L)

Section 7; account action `takeover` with tests (two at once, wrong `seq`, a pending offer blocks it); core: Kit-signed record, `rebaseAfterMove`; browser: the Kit sheet, superseded state, the rejoin words.

### Phase 5: remote discovery and other platforms (M)

The Hub notice (5.2 item 3); checks on Windows and Linux (the flow has no macOS-only step, but `DesktopSyncJoin` is `#if BUILDFLAG(IS_MAC)` today: F, `desktop_sync_join.h`), which is the issue's "Mac → Windows → Linux → Mac" done-when.

### Two-Mac live test (section K for `docs/qa/two-mac-hub-setup.md`)

Setup: signed build on both Macs, test Profiles, one development account on `accounts-dev` with migration `0006`, mini = Hub (kit saved), MBP = joined and "Up to date", at least 2 Spaces, 20 pins, a folder, 2 Favorites, one snoozed pin, one saved page (a file on the Hub). Launch test browsers with `env -i` (they are killed with the session otherwise). Record for each case: both Settings pages, `prefs.py` output, the account row (`lookup` through `chrome.send('accountSetup',[id,'lookup'])` in the Welcome window or the row in dev D1), and the tree hash of each side.

| Id | Do | Expect |
| --- | --- | --- |
| K1 | MBP: Settings › Account | The row "Your Hub is Mac mini…" with **Make this computer the Hub…**; mini shows "This computer is your Hub." and the note |
| K2 | MBP: press it, **Move Hub** | Progress texts in order; within about 30 s MBP shows "This computer is your Hub."; mini shows "Your Hub moved to MacBook Pro…" and "Syncing with MacBook Pro · Up to date" |
| K3 | Look at the disks | MBP: `Crescent Sync/` with `hub.sqlite`, `enabled`; one `Crescent Retired Client …`; no `Crescent Sync Client*`; `crescent.hub_owner` set; `crescent.hub_move` gone. Mini: `Crescent Sync Client <key>/`, one `Crescent Retired Hub …`, no `Crescent Sync/`, `crescent.hub_owner` empty. Account row: same `relationship`, owner = MBP's installation hash |
| K4 | Count Spaces, folders, pins, Favorites on both; open the saved page on both | The same as before the move on both; nothing twice; the saved page opens on both (its file moved) |
| K5 | Pin a page on each Mac | Each appears on the other within 30 s, once |
| K6 | Mini: Sign out of this account | Allowed now. MBP: sign-out is blocked with the new words |
| K7 | Sign the mini in again | It rejoins MBP's Hub with no question; Profiles link by id; nothing twice |
| K8 | Move back (mini: **Make this computer the Hub…**) | As K2 with the roles exchanged; K3 mirrored (a second retired folder on each); K4 holds |
| K9 | During a move, in the "Copying" or "Getting ready" state, press **Cancel** | "Your Hub did not move."; mini still the Hub; both sync |
| K10 | Start a move and quit the **MBP** right after "Moving your Hub…" appears; wait 6 minutes; reopen it | Either the move finished (MBP is the Hub) or it did not (mini is, MBP says so). Never both, never neither after both are online; K4 holds |
| K11 | Start a move and quit the **mini** right after "Moving your Hub…"; reopen it after 1 minute | The same either-or; while it was off the MBP showed "Moving your Hub…" or its result, never a second Hub (check the mini's port answers 503 to a write or is closed) |
| K12 | Start a move and turn the mini's Wi-Fi off during "Moving your Hub…"; on after 2 minutes | As K10. If the MBP accepted, the mini demotes by itself when online |
| K13 | Mini (Hub): make 5 pins, and within 2 s start the move on the MBP | All 5 on both afterwards, once each (the freeze checkpoint has them) |
| K14 | During "Copying saved pages" (make it long with 30 saved pages) pin on both | Both pins on both afterwards |
| K15 | Kill the MBP (SIGKILL) during the swap (a QA switch `--crescent-hub-move-qa-stop-at=<step>` stops it at a named step); reopen | The swap completes; K3 and K4 hold. Repeat for the mini's demote |
| K16 | A Hub Profile the MBP lacks; then the move | The confirmation names it; it is added; after the move it still exists on both |
| K17 | A Profile kept on the MBP only | The button is disabled with the words; nothing moves |
| K18 | Account service unreachable on the mini (block the host in `/etc/hosts` on a test machine, or a local worker that is stopped) after the offer | Mini shows "Finishing the move needs the internet."; it accepts no write; restoring it ends in one of the two outcomes |
| K19 | (with a phone on an old build) move, then use the phone | It says the computer cannot be reached and keeps its pins; move back: it syncs again with nothing lost |
| K20 | (Phase 3) iPhone on the new build, same Wi-Fi; move; pin on the phone | The phone shows "Your Hub is now MacBook Pro."; the pin is on both Macs; no pairing screen appeared |
| K21 | (Phase 3) iPhone in flight mode, 3 pins queued; move there and back; flight mode off | 3 pins everywhere, once each |

What only this run can prove: the freeze time on a real network; OSCrypt sealing of the promoted and demoted stores on the signed build across a restart; Bonjour re-registration on the reserved port; macOS Local Network permission for the new listener on the MBP (the mini had it, the MBP may be asked for the first time: **U**).

## 10. Owner decisions

| # | Question | Recommendation |
| --- | --- | --- |
| D1 | Is a Recovery Kit confirmation required to move a **working** Hub? (issue #274) | **No.** In this protocol any member can already add and remove devices; the Hub role adds ordering and availability, not access. The move needs the signed-in account on B, a reachable A that signs the record with the key every device pinned, and a confirmation on B. Asking for the Kit would make an everyday move as hard as a disaster. |
| D2 | Can a client take over after the old Hub is unreachable N days, or only by Kit? (issue #274) | **Only by Kit** (7.1). |
| D3 | Must the old Hub's person also click to allow a planned move? | **No**: a headless or remote Hub could never be moved. A shows a notice during and after. (Option: a "Hub moved" notice that stays until read: included.) |
| D4 | B has a Profile kept on this computer only. | **Block the move with words** in Phase 1 (simple, nothing surprising). Alternative for later: let a Hub computer keep local-only Profiles (needs a collector exclusion on the Hub side, not built today). |
| D5 | Should a Hub stop taking writes when it has not confirmed its role with the account service for 7 days? | **No** for now: it would make local sync depend on the internet. Revisit with Crescent Cloud. The gap it would close is in 7.3. |
| D6 | Retired folders (`Crescent Retired Hub …`, `Crescent Retired Client …`) pile up, one per move, and hold sealed keys. | Keep the newest of each kind and delete older ones 30 days after a **planned** move that finished; never delete one from a takeover or an undo. Until decided: never delete (today's rule). |
| D7 | Release order with phones. | Ship the iOS follow (Phase 3) before telling people the Hub can move; until a device has shown it can follow, the confirmation names it. |
| D8 | Deploying migration `0006` and the new actions to production accounts. | The owner's step; `accounts-dev` first with the Phase 1 two-Mac run. |
| D9 | AGENTS.md says "no multiple-Hub or secondary-Hub feature". | A move never makes a second Hub, so it does not conflict; record it as `DEC-HUB-MOVE` in `plan.json`/`plan.html` so the scope review stays truthful. |

## 11. Risks and what I could not verify

1. **Record formats (U, 4.6).** If `PhoneSync`'s and `MacSync`'s `published.json`/`ids.json` differ, a promoted Hub's first publish could delete or re-create nodes. Core test 1 must pass before UI work.
2. **Profile coverage (4.7).** A Hub Profile missing on B would be deleted from the Hub by B's first publish. The precondition and core test 8 guard it; treat a failure here as blocking.
3. **`CloudAccount` during a move.** Its existing branches (`TurnOn` on `host`, `oldHub` on `client` with a Hub folder, `ReplicaIsStale`) run on every answer, once a minute. They must stand aside while `crescent.hub_move` exists (6.2). I read `OnSetupAnswerChecked` and `DriveReplica` but not all of `cloud_account.cc` (1,689 lines); other callers of `lookup` may need the same guard.
4. **B is the Hub but cannot open it** (4.4). Rare, and nothing is lost, but nothing syncs until it is fixed. The only way out then is the Kit takeover from another computer (Phase 4), or fixing B.
5. **A stays frozen without internet** (4.4). By design; say it in the release notes.
6. **The cancelled-move record** (3.2). Accepted limit; needs a compromised member computer.
7. **Freeze length on a 24 MiB snapshot over a VPN route** is not measured.
8. **iOS reconciliation after a takeover** (7.3) is not designed in detail.
9. **`DesktopSyncJoin` is macOS-only today**; Windows and Linux joined computers are outside this document.
10. I did not read `hub_server.cc`, `core.cc` in full, `sync_replica_service.cc`, `mac_sync.cc` in full, or the Swift `HubClient`; statements about them marked F come from their headers and the lines cited.

## 12. Owner answers (2026-12-07)

- **D1:** no Recovery Kit to move a working Hub (as recommended).
- **D2 (changed from the recommendation):** no Recovery Kit for a takeover either. A computer signed in to the same account can already join the Hub with no prompt (`PhoneSync::AutoApprove` on the account's link code), so the Kit adds no protection that the account sign-in does not already give. In Phase 4, a **joined computer** of the same account (it holds the vault, a member key and a verified chain) may take the Hub over when the old Hub does not answer, after a confirmation that says changes the old Hub took in that this computer has not seen come back when it is online again. The takeover `hub.move` is signed by the new Hub's own member key (`signer = to`, field `takeover: true`); clients accept a takeover record from any active `member` of the verified chain, and the account row (`takeover` action) decides the single Hub. The old Hub steps down by itself when its `lookup` says `client`, and rejoins with the union merge (7.3), so nothing it took in is lost. The Recovery Kit stays only for the case where no computer holds the vault any more (today's restore). No N-day wait.
  *Since 2026-12-19 (owner) the Hub asks its person before a newly signed-in device joins (a window that opens by itself, Allow / Don't Allow). A joined computer, which is what may take the Hub over, was allowed that way, so the decision stands.*
- **D4 (changed):** a Profile the person kept "on this Mac only" (`kept-apart.json`) on the computer that becomes the Hub is **added to the Hub as part of the move** (the Hub computer syncs every Profile it has). The confirmation names it: "‘<Profile>’ is kept on this computer only. It will sync to your other devices once this computer is your Hub." The move links it with `LinkBaseline` (a union) before `begin`, exactly like the Welcome "Add this Mac's Spaces to my Hub" choice, and clears it from `kept-apart.json`.
- **D8:** the owner approved deploying the `crescent-cloud` change to **accounts-dev only** for the two-Mac test. Production stays the owner's step.
- D3, D5, D6, D7, D9: as recommended.


## 13. As built: what differs from this design (phase 1, 2026-12-07)

The core (SPEC 8.9, `native/core/sync`), the account calls and the rules (`hub_move_policy.h`) follow sections 3 to 5 and 8 as written. What follows is every place where the code is not what the text above says, and why.

### 13.1 Deviations

| # | Design | Built | Why |
| --- | --- | --- | --- |
| 1 | 4.3: the confirmation, then `begin`. | `begin` is sent **before** the confirmation (the button asks the Hub whether it can be moved, and only then is the confirmation shown). Cancelling the confirmation sends `move/abort`. Nothing freezes before **Move Hub**. | The confirmation has to name the devices that cannot follow (`cannotFollow` is the answer of `begin`), and a refusal ("Update Crescent Browser on <Mac>", "isn't ready") is better told before the person is asked to confirm. A Hub's prepared move expires by itself after 30 minutes, at its own restart, or when the device that asked it calls `abort`. |
| 2 | 4.3 step 3 and 8.1: "Copying saved pages · 12 of 40"; B copies every Hub file into the staged folder. | **No file is copied.** The state `copying` is the time B adds the Hub Profiles it lacks and makes one full round; the sentence "Copying saved pages" is never shown. `DesktopReplica::CopyHubFiles` exists and is ready. | The browser's Hub hosts no saved-page files today: `DesktopHub::Config::blobs` is never set (`sync_hub_service.cc`), so every file call of that Hub answers `UNAVAILABLE`, and the pages' files are not on the Hub to be copied. When the Hub starts hosting them, the copy is added to the staging task. |
| 3 | 4.4: after a restart B looks the account up and decides (`NextTo`). | In `staged`, B **sends `accept` again** and lets the answer decide: 200 `host` (it won), 409 `move_cancelled` (A took the offer back), 409 `target_hosts`. In `waiting`/`staging` it asks A for the move's status; in `preparing`/`copying` it abandons. | `accept` is idempotent (5.1), so it gives every answer a lookup would, with one request and no second place to decide. `NextTo` stays in `hub_move_policy.h` and `hub_move_smoke` checks it, but the browser's `TickTo` does not go through it. |
| 4 | 4.2: A stores its move in `hub.sqlite` and a Local State copy "for the browser glue". | The same, and the Local State record is rebuilt from the Hub's store at the Hub's start when it is missing (`HubMove::OnHubStarted`, `AdoptHubMove`): a freeze whose event never reached Local State is still found. A move that was only `prepared` when the Hub stopped is let go. | The store is the truth for "frozen"; Local State must never say less. |
| 5 | 4.4: "A crashes while `frozen` … unfreeze with no `seq`". | The same, and a Hub that is frozen with **no offer** for 60 s (the account service cannot be reached to take the number) is let go again by itself. | Without it a Hub whose account service is unreachable at the freeze would stay frozen until the person noticed, with nothing offered that could ever end it. Safe because no offer was ever sent. |
| 6 | 5.1: a stale `cancel` "changes nothing". | A's `cancel` that answers 200 while the row still names **our** move (`move.id` is ours) is not taken as confirmed: it is sent again with the row's `moveSeq`. | The browser reads `moveSeq` and `move` from the answer, as the account service documents; a cancel too old for the offer must not unfreeze the Hub. |
| 7 | 4.6: `host.devices` (labels) and `host.deletedProfiles` (ids) in `move/status`. | `host` is `{"devices": <text of A's devices.json>, "deleted": <text of A's deleted-profiles.json>}`, each at most 32 KiB and omitted above that; B validates them and writes them as its own files (its own device id is taken out of the labels, A's is added). | The files already have a format with its own parser (`ParseDeviceLabels`, `ParseDeletedList`); a list of ids alone cannot make a valid entry (a folder name is part of it). |
| 8 | 4.7 and owner answer D4: a Profile kept on this computer only is linked with `LinkBaseline` before `begin` and removed from `kept-apart.json`. | The confirmation names it (the words of D4), and nothing is linked beforehand: **the new Hub's first publish adds it as a Hub Profile of its own** (its record does not know it, so the publisher creates and removes nothing: a union). `kept-apart.json` goes with the retired client folder. | A kept-apart Profile has no Hub Profile to link to: `KeepApart` made a *new* Profile for the Hub's library and linked **that** one to the Hub's Profile, so a second Profile cannot take the same Hub Profile's id; and a joined computer may not create a Profile node on the Hub (`UNSAFE_OP`). The result the owner asked for (it is on the Hub, nothing lost, nothing removed, it syncs to the other devices) holds; the way is the Hub's own publisher. Owner to confirm. |
| 9 | 6.2: `PhoneSync::StopForDemote`. | `StopForMove` stops the Hub the way Turn Off does (it deletes the `enabled` mark) and keeps the folder. A Hub that restarts in `moved` starts, is held, and is stopped by the demote's first step. | The folder is the demote's input and is set aside only after the new pairing is whole. |
| 10 | 6.2: the demote stages a client folder. | The staging folder is built as `Crescent Move Staging <id>.partial` and renamed to `Crescent Move Staging <id>` only when its replica store and markers are whole (`account`, `join-role`, `enabled`, `first-join.json`); `records.done` is written last after the records are copied. | `NextDemoteStep` takes an existing staging folder for a whole one; a crash inside `StageReplicaFromHub` must not leave one that is half made. |
| 11 | 4.3 step 12: `hub.vpn` is retracted when B opens. | B clears `crescent.hub_vpn` in the swap and calls `RetractVpnRoute` once the Hub has started (`AfterHubStart`). | The vault's `hub.vpn` setting named A's address. |
| 12 | 4.3 step 1: "binds the port once". | `ReservePort` binds port 0 and releases it, and the number goes into the staged folder's `port` file (the Hub's start tries it first and falls back to any free port). | Nothing can hold a socket across a restart. If another program takes the port in between, the Hub starts on another port and the old Hub (now joined) has a stale address; it then shows "Your Hub isn't answering." and the Hub address can be changed by hand (**Change…**). Phase 2's moved responder removes this. |
| 13 | 8.1: Settings shows one muted failure line. | The failure line has **Dismiss**, and a notice (done, moved, did not move) stays until dismissed on both cards. | The same pattern as the other notices of the page. |
| 14 | 6.2: `mac_sync.{h,cc}` `PauseForMove`. | The pause is `RoundFacts::paused` in `mac_sync_policy.h` (so `mac_sync_smoke` checks it) and `MacSync::PauseForMove`; it also stops the long poll. It is not saved: a restart resumes the move and pauses again. | |
| 15 | 3.3: begin's answer carries `hubName`. | It does not; B names the Hub from the `hub.mac` record it already reads (`MacSync`'s `hub_name`). | The Hub's name is already known to every joined computer. |
| 16 | 4.4 table: "Network lost between A and B before step 7". | A goes on by itself to `offered` once the account service has the offer; B gives up waiting after 180 failed status calls (3 minutes) without accepting, which changes nothing for A (it takes its own offer back at the deadline). | B has not accepted, so giving up is always safe. |
| 17 | 6.2: `hub_move.{h,cc}` for all platforms. | `hub_move.cc` is in the macOS sources only (`0010-desktop-hub-client.patch`), as `DesktopSyncJoin` is; every call to it is under `#if BUILDFLAG(IS_MAC)` (`tests/hub_move_settings.test.mjs` checks it). | Built for macOS and Windows since 2026-12-27; Linux is left for phase 5. |
| 18 | 9 commit 8: `--crescent-hub-move-qa-stop-at=<step>`. | Not built. K15 cuts the browser when `prefs.py` shows the state. | A switch that stops at a step is one more way into a Hub's state; the state is in Local State and can be polled. |
| 19 | 9 commit 8: a one-machine run with two instances and "a local accounts worker". | `tools/chromium-hub-move-qa.mjs` uses a **fixture** accounts service in the script (the real rules of `offer`/`accept`/`cancel` and the `/api/link` relay), not `wrangler dev`; and the browsers take `--crescent-hub-move-qa=<file>` (a Mac build that is not released, with `--use-mock-keychain`): a line `check`, `confirm` or `cancel` in the file does what the Settings buttons do (native views no script can press), and every state is appended to `<file>.trace`. | Settings cannot be driven by CDP; the real service is exercised by `crescent-cloud`'s own tests and by the two-Mac run against accounts-dev. |

### 13.2 The design's **U** assumptions, checked in code

| Assumption | Result |
| --- | --- |
| 4.6 `published.json` and `ids.json` have the same format on both sides. | **True.** `PhoneSync` and `MacSync` read the record with the same `sync::Published::Parse` and the ids with the same `phone_sync::NodeIds::Parse` (`phone_sync.cc` `OnApplyRead`/`LoadNodeIds`, `mac_sync.cc` `ReadTask`), under the same file names. `hub_move_test` part 1 shows it with the planners: a promoted Hub's first publish and a demoted Hub's first round make zero commands. The files are copied as they are. |
| 4.6 Whether a Hub seeded with empty `last_seen` treats devices as dormant. | **No problem.** `Hub::Seed` stamps every active member as seen now (`hub.cc`, `last_seen_[member] = now`). |
| 6.1 The list of `core.*` spaces. | `StageFromReplica` copies `core.state`, `core.chain`, `core.keys`, `core.ids`, `core.pending` and the `core.meta` row (with `hubKey` empty, `hubMoveIndex`/`hubMoveHash` set, `phonePairing` null); `core.pairings` and `core.snapshot` are not copied (the Hub's own snapshot comes from `Hub::Seed`). `StageFromHub` copies the same four plus the meta row. The first test of `hub_move_test` opens both results. |
| 6.1 `DesktopHub::Open` on promoted stores passes. | **Yes**, with `recoveryKitSaved` true and no new Kit (`hub_move_test` part 1). |
| 8.1 / 12 D2: a signed-in computer can join with no prompt. | Unchanged and not used by phase 1. |
| 11.3 `CloudAccount` has other callers of `lookup` that may need the guard. | `SendSetup`, `OnSetupResponse`, `OnSetupAnswerChecked` and `SignOut` stand aside while `crescent.hub_move` exists (the previous commit); `HubMoveCall` is the only request made meanwhile. The Welcome page's own `accountSetup` calls go through `SendSetup`. Not every one of the 1,700 lines was read: a caller that does not go through `SendSetup` is not known to exist. |

### 13.3 Unverified and left out (phase 1)

- No run on two real Macs. The one-computer run (`tools/chromium-hub-move-qa.mjs`) says in its own header what it covers. Section K of `docs/qa/two-mac-hub-setup.md` is the live test.
- The freeze time on a real network, OSCrypt sealing across a restart on the signed build, Bonjour on the reserved port and the Local Network permission for the new listener are only proved there.
- Phases 2 to 5 (other computers and phones following, a joined computer taking over, remote discovery, Windows and Linux). With a phone or a third computer paired, a move strands it until phase 2 or 3: the confirmation names it.
- `HubMove` has no unit test of its own (it needs a browser); its rules are `hub_move_policy.h` (`hub_move_smoke`), its core is `hub_move_test`, and `tests/hub_move_settings.test.mjs` reads the wiring.

## 14. What the first run on two real Macs changed (2026-12-08)

Four rounds on two signed Macs (accounts-dev with crescent-cloud#6): the Hub moved MBP → mini, back, and to the mini again; a cancel; and the old Hub SIGKILLed while frozen. The move itself (freeze, checkpoint, offer, accept, swap, demote) worked every time: 12 s each way with about 5 s frozen, one owner at the account service at every moment, nothing lost or doubled. What it found, all fixed in this PR:

| # | Found | Fix |
| --- | --- | --- |
| F1 | The old Hub's Account page kept its Hub view after the demote until reopened | The page also redraws on the pairing's and the Mac sync's changes, whichever card it was built as |
| F2 | Away from home showed the old Hub's address on both computers until the window closed | The route is asked again when the computer's role changes |
| F3 | The new Hub did not list the old Hub (the vault's founder: `DesktopHub::Members` says "founder") and pruned its name | `ParseStatus` lists the founder as a member |
| F4 | The confirmation named only kept-apart Profiles | It names every Profile not linked to a Hub Profile |
| F5 | A Profile deleted on the old Hub that the new Hub computer still had comes back on the other devices | Kept as it is (owner, 2026-12-08: not important; follows D4, a Hub computer syncs every Profile it has); the confirmation names it, and it can be deleted again |
| F6 | After a relaunch the button stayed off beside "Up to date" (the pairing's reach stayed "silent" from a pull made while the Hub was starting) | An up-to-date Mac sync counts as the Hub answering; `begin` still asks the Hub |
| F7 | Hub Profiles added before the move had no window, so they were never read and linked, and the move gave up after 3 minutes ("wasn't up to date") | Each added or waiting Profile opens a window while the move gets ready; a give-up for that reason says so |
| F8 | Profiles waiting for a window were called "kept on this computer only" | They are named as added from the Hub |
| F9 | The demoted computer offered to Add a Profile it already had (missing from its Hub's `profiles.json`); Add would have made it twice | The demote links every local Profile whose own id is a live Hub Profile; Add links an existing Profile with that id |
| — | A joined computer's leftover `Crescent Sync/` of record files only was taken for another Hub (blocked the move; the swap would have waited for ever) | Only `hub.sqlite`/`device.sqlite` count; such a folder is set aside whole before the staged Hub takes the name |

The second run (2026-12-08, round hm4, then hm5 for the fixes below) covered K7, K8, K11, K14, K15 and K18:

| # | Found | Fixed |
| --- | --- | --- |
| F10 | The confirmation said "'Profile 5' is kept on this computer only" for a Profile deleted minutes before (`kept-apart.json` keeps a deleted Profile's folder) | Only folders this browser still has are named |
| F11 | After a move, the joined computer named itself as the Hub ("Syncing with <old Hub>", and "Your Hub moves from <this computer>" in its own confirmation) | A browser that had hosted the Hub earlier in the same run remembered writing `hub.mac` and never wrote it again; each Hub start writes it |
| — | The new Hub showed "This computer is now your Hub." above "This computer is your Hub." | The notice is gone (owner) |

Checked on hm5, signed, on both Macs (2026-12-08): with a stale folder planted in `kept-apart.json` the confirmation named no Profile (F10); the new Hub showed only "This computer is your Hub."; and the Hub moved from the MacBook Pro to the Mac mini and back in one MacBook Pro browser run (8 s), after which the Mac mini named the MacBook Pro as its Hub (from `hub.mac`) and still did two minutes later (F11).

Not run on real Macs: K13 with Wi-Fi really off (K18 blocked the old Hub's account service after its offer instead; the test drives the Mac mini over the same network), and every phone case (phases 2–3).
