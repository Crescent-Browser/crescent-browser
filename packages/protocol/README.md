# Crescent sync protocol v2

The contract between the desktop Hub, the shared C++ sync core (`native/core/sync`) and the phone apps.

- [`SPEC.md`](SPEC.md): the normative specification.
- `schema/`: JSON Schemas (2020-12) of the envelope, command and ops, membership records, snapshot, pairing and transport bodies.
- `vectors/`: conformance vectors every implementation must pass (canonical JSON, position keys, reducer, rebase, envelope, HPKE wraps,
  membership chain, Hub journal, pairing, transport, Recovery Kit, theme records, each device's open tabs, site icon records, computer records, entry records, hosting transfer). `manifest.json` hashes them.
  `open-tabs.json` (reader version 4, SPEC 6.10) is read by the Node reference and the C++ core; the iOS app runs it when it ports 6.10
  (`docs/device-open-tabs.md`). `icon-records.json` (SPEC 6.12) needs no reader version; it is read by the Node reference and the C++ core.
  `locate.json` (SPEC 10.7) is one signed `GET /v2/locate` answer with the verdicts for changed copies of it; the Node reference and the C++ core read it, and no protocol version changes.
- `src/`: the reference implementation in Node with no dependencies. It generates the vectors and holds the rules in executable form;
  `src/refhub.mjs` is an in-memory Hub that defines what `vectors/hub.json` means.
- `scripts/generate-vectors.mjs`: writes `vectors/*.json`. Keys and secrets in the vectors are test values derived from labels.
  ECDSA signatures are random per signing, so regenerate only when the contract changes.
- Theme records (SPEC 6.11) are `src/themes.mjs`, `scripts/vectors/themes.mjs` and `vectors/theme-records.json`; only the desktops read and write them. That file has no signatures, so it is the same
  every time it is generated, and `test/themes.test.mjs` checks that.
- Computer records (SPEC 6.14) are `src/devrecords.mjs`, `scripts/vectors/devrecords.mjs`, `schema/dev-records.json` and `vectors/dev-records.json` (`scripts/generate-dev-vectors.mjs` writes that file and the manifest alone); `test/devrecords.test.mjs` checks them.
  They never raise `minReaderVersion` (it stays 2) and never add a scope, so a reader of version 2 reaches the same state as one of version 4; the file has no signatures and is the same every time it is generated.
- Entry records (SPEC 6.15: one setting, rule, menu node or command as one row) are `src/entries.mjs`, `scripts/vectors/entries.mjs` and `vectors/entry-records.json` (`scripts/generate-entry-vectors.mjs` writes that file and the manifest alone); `test/entries.test.mjs` and the C++ core check them.
  They need no new reader version and no new scope; the file has no signatures and is the same every time it is generated. It also holds the command with no effect that takes the place of one that is taken back (SPEC 3.3).
- Site icon records (SPEC 6.12) are `src/icons.mjs`, `scripts/vectors/icons.mjs`, `schema/icon-records.json` and `vectors/icon-records.json` (`scripts/generate-icon-vectors.mjs` writes that file and the manifest alone); `test/icons.test.mjs` checks them.
- Hosting transfer records (a move of the Hub to Crescent Cloud and back) are `src/hosting-transfer.mjs`, `scripts/vectors/hostingtransfer.mjs` and `vectors/hosting-transfer.json`
  (`scripts/generate-hosting-transfer-vectors.mjs` writes that file and the manifest alone); `test/hosting-transfer.test.mjs` and the C++ core check them.

```
npm run test:protocol   # node --test packages/protocol/test/*.test.mjs
npm run test:sync       # the C++ core: builds native/core/sync with CMake and runs ctest
```

Today two implementations run these files: the Node reference (`npm run test:protocol`) and the C++ core with its Hub, replica, pairing and Recovery
Kit code (`npm run test:sync`, a runner with OpenSSL as the crypto provider). Required next consumers, not yet running them: the SQLite Hub
(`packages/hub`), the in-browser Hub host, and the iOS test target (through the core). A change to the contract is a PR that updates the vectors and
says what changed in a comment on #65.
