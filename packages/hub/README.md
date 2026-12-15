# packages/hub

The Hub: the one place where a Crescent vault's encrypted journal is kept in order. It holds ciphertext and the signed
membership chain; it never opens a command or a snapshot. The rules it enforces are protocol v2, section 8 of
`packages/protocol/SPEC.md`.

| File | What it is |
| --- | --- |
| `hub.mjs` | `SqliteHub`, the Node 22 adapter that keeps the v2 Hub in one SQLite file across restarts. |
| `sql-hub.mjs` | `SqlHub`, the shared v2 Hub rules and schema for synchronous SQLite adapters. |
| `journal.mjs` | The v1 journal storage boundary. Unchanged; it does not implement protocol v2. |

## SqliteHub

```js
import { SqliteHub } from './packages/hub/hub.mjs';

const hub = new SqliteHub('/var/lib/crescent/hub.db');   // or ':memory:'
hub.createVault(record, now);                           // then appendMember, append, pull, ack, putSnapshot, compact, bootstrap, seed,
                                                        // and the files: putBlob, getBlob, deleteBlob, listBlobs (SPEC 8.8)
hub.close();
```

The thirteen calls are the ones of the reference Hub, `RefHub` in `packages/protocol/src/refhub.mjs`, with the same arguments, the
same `{ ok: true, ... }` / `{ ok: false, error, ... }` answers, the same error codes and the same order of checks. `now` is a time in
milliseconds and is only used for last-seen times and for the 90-day rule of `compact`. Anything that is not a protocol answer
(a closed Hub, a damaged file, an unknown schema version) is thrown, not returned.

How it differs from `RefHub`, by design:

- **Persistence.** Everything is in the file: the membership records and their journal sequence numbers, the journal, receipts,
  per-device counters, acknowledgements, last-seen times, `compactedThrough`, the head counter, the latest snapshot and the wraps
  index. The chain state (who is a member) is not stored; it is rebuilt from the records with `verifyChain` when the file is opened, and
  again whenever the stored chain is not the one held: another length, or another record at its tip (another connection appended records,
  or discarded a copy and seeded another vault with a chain of the same length).
- **One transaction per call.** Each call runs as `BEGIN IMMEDIATE` ... `COMMIT`. A refusal, a thrown error or a crash rolls the whole call
  back, so a call is stored completely or not at all. WAL mode, `synchronous=FULL`, foreign keys on.
- **Schema version.** `hub_meta` holds `schema_version`. A file with another version, or a SQLite file that is not a Hub, is refused when
  opened (`HubDatabaseError`). Version 2 added the `blobs` table (the sealed files of SPEC 8.8, in the same file); a version-1 file gains it when opened, and keeps everything else as it was.
- **Files.** A file is a row of `blobs` (hash, size, bytes), in the same transaction as the call. The room for them is the host's setting, `setBlobQuota(bytes)` (`Infinity`: no limit, the default), kept in `hub_meta`; a file past it is `STORAGE_FULL`. A moved copy's files must fit it too: a move home's `ready` and an upload's `activate` answer `STORAGE_FULL` before anything is signed or installed.
- **Bootstrap limit.** A call that would let an active member's bootstrap body grow past 48 MiB (`MAX_BOOTSTRAP_BYTES`) is `TOO_LARGE` and stores nothing. The bound is SPEC 8.5's, shared with `RefHub` (`bootstrapBound` in `refhub.mjs`): the body as sent, with `head` at 2^53 − 1 and `compactedThrough` at `after`. A test lowers the limit with the `maxBootstrapBytes` option of `SqlHub` and of `RefHub`.
- **A booked upload.** From an upload's `preflight` until its booking ends, `createVault` and `seed` answer `MOVE_IN_PROGRESS`: the source may be frozen for it already, waiting for the refusal that names it.
- **Lookups by index.** A receipt is found by `(device, deviceSeq)` and the `commandId` check by `(device, commandId)`, both unique indexes.
  Nothing on the append path reads the journal.
- **`compact` without a vault** answers `NOT_FOUND`, like every other call and like the C++ Hub. `RefHub` fails on a null chain there.

### What it does not do

It is the Hub's rules and storage, not its transport. Authenticating a request (the signature, the five-minute window, the nonce) and checking that the sender of a write is the device that signed the entry (SPEC 10.1) belong to whatever serves it over HTTP; `native/core/sync/hub_server.cc` is the C++ one.

### Synchronous SQLite adapters

`new SqlHub(db, transaction, options)` uses an adapter with `exec(sql)`, `prepare(sql)` and `close()`. Prepared statements provide
`get(...params)`, `all(...params)`, and `run(...params)`, with `run` returning a numeric `changes` count for the statement's
direct changes. The runtime needs Node-compatible crypto and `Buffer`.

- `transaction(callback)` runs the callback synchronously in an isolated transaction that serializes writers. Return its result after a successful commit. If it throws, roll back and rethrow the original error. The Hub requires foreign keys at open for receipt cleanup during compaction. Keep them enabled for the life of the connection.
- Set `sharedDatabase: true` to allow the Hub and host tables to coexist in a database dedicated to one vault. Reserve all table and index names defined in `sql-hub.mjs`; the Hub owns their rows. Bind and read SQLite BLOB columns as bytes. The Hub accepts `ArrayBuffer` and `Uint8Array` BLOB results.
- By default the Hub stores snapshots as canonical JSON. A host that keeps snapshot bytes separately can provide a synchronous `encodeSnapshot(snapshot)` that returns valid JSON text referencing the durable signed snapshot. Stage immutable bytes before calling the Hub. The callback runs after signature and checkpoint validation, inside the SQL transaction. Publish or collect the staged bytes based on committed metadata, and resolve that metadata back to the signed snapshot before exposing `bootstrap` to clients. Such a host also gives `snapshotSize`, an SQL expression over the snapshot row's `body` for the snapshot's size in bytes, so the bootstrap limit counts it.
- `memberForAuthentication(device)` reads the verified membership chain and returns the device's public key, role and active flag, or `null` for an unknown device. The transport still verifies the request and checks its nonce and timestamp.

This contract covers the SQLite journal and its protocol operations. HTTP request batching and object-store blob lifecycle belong to hosting adapters.

## Tests

From the repository root:

```sh
node --test packages/hub/test/*.test.mjs                 # this package
npm test                                                  # v1 Hub, protocol and this package
```

`test/hub.test.mjs` runs `packages/protocol/vectors/hub.json` (scenarios and flows) against the SQLite Hub in memory, on a file with the Hub
closed and reopened before every call, and with two live objects on one file used in turn. It compares every full answer with `RefHub`
call by call, checks that a refused call, or a failure injected in the middle of a call, leaves every table unchanged, runs 1,500 real signed
envelopes with paging, a snapshot and compaction, and checks that a database of another schema version is refused.

## Where this runs

The desktop browser carries its own Hub in C++ (`native/core/sync`, on Chromium's SQLite) so no second binary has to be signed. This package
is the Hub for machines that are always on, for Docker, and for the Crescent Cloud hosting adapter. Both must pass the same vectors
(SPEC 8.7). This package has no network server yet; the transport (SPEC 10) is a separate piece that calls these methods after authenticating
the caller.
