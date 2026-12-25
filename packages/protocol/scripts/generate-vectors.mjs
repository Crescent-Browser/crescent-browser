#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Writes packages/protocol/vectors/*.json from the reference implementation in ../src.
//   node packages/protocol/scripts/generate-vectors.mjs
// Everything is deterministic (keys, nonces and wrap ephemerals come from labels) except ECDSA signatures, which
// are random per signing: regenerating changes the signature bytes (and what depends on them), so regenerate only
// when the contract changes, and say so in the PR (every contract change is a PR that updates the vectors).
import { mkdirSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { canonical, positions } from './vectors/basics.mjs';
import { reducer, rebase } from './vectors/reducer.mjs';
import { envelopes, hpke } from './vectors/envelope.mjs';
import { membership } from './vectors/membership.mjs';
import { hub } from './vectors/hub.mjs';
import { pairing } from './vectors/pairing.mjs';
import { hubMove } from './vectors/hubmove.mjs';
import { themeRecords } from './vectors/themes.mjs';
import { openTabs } from './vectors/opentabs.mjs';
import { iconRecords } from './vectors/icons.mjs';
import { devRecords } from './vectors/devrecords.mjs';
import { entryVectors } from './vectors/entries.mjs';
import { locateVectors } from './vectors/locate.mjs';
import { PROTOCOL_VERSION } from '../src/envelope.mjs';

const dir = join(dirname(fileURLToPath(import.meta.url)), '..', 'vectors');
mkdirSync(dir, { recursive: true });
const files = {};
const put = (name, value) => { files[name] = JSON.stringify({ protocol: PROTOCOL_VERSION, ...value }, null, 1) + '\n'; };
const p = pairing();
put('canonical-json.json', canonical());
put('positions.json', positions());
put('reducer.json', reducer());
put('rebase.json', rebase());
put('envelope.json', envelopes());
put('hpke.json', hpke());
put('membership.json', membership());
put('hub.json', hub());
put('hub-move.json', hubMove());
put('pairing.json', p.pairing);
put('transport.json', p.transport);
put('recovery.json', p.recovery);
put('theme-records.json', themeRecords());
put('open-tabs.json', openTabs());
put('icon-records.json', iconRecords());
put('dev-records.json', devRecords());
put('entry-records.json', entryVectors());
put('locate.json', locateVectors());
const manifest = { protocol: PROTOCOL_VERSION, note: 'sha256 of each vector file; implementations pin this to know which vectors they ran.', files: {} };
for (const [name, text] of Object.entries(files)) {
  writeFileSync(join(dir, name), text);
  manifest.files[name] = createHash('sha256').update(text).digest('hex');
}
writeFileSync(join(dir, 'manifest.json'), JSON.stringify(manifest, null, 1) + '\n');
console.log(`wrote ${Object.keys(files).length} vector files to ${dir}`);
