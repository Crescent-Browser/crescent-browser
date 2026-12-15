#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Writes packages/protocol/vectors/hub-move.json (SPEC 8.9), brings the error table of transport.json up to src/transport.mjs, and updates the manifest. It leaves every
// other vector file as it is (generate-vectors.mjs rewrites all of them, and ECDSA signatures are random per signing):
//   node packages/protocol/scripts/generate-hub-move-vectors.mjs
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { hubMove } from './vectors/hubmove.mjs';
import { ERRORS } from '../src/transport.mjs';
import { PROTOCOL_VERSION } from '../src/envelope.mjs';

const dir = join(dirname(fileURLToPath(import.meta.url)), '..', 'vectors');
const text = (value) => JSON.stringify({ protocol: PROTOCOL_VERSION, ...value }, null, 1) + '\n';
const sha = (s) => createHash('sha256').update(s).digest('hex');
const manifest = JSON.parse(readFileSync(join(dir, 'manifest.json'), 'utf8'));
const hubMoveText = text(hubMove());
writeFileSync(join(dir, 'hub-move.json'), hubMoveText);
manifest.files['hub-move.json'] = sha(hubMoveText);
const transport = JSON.parse(readFileSync(join(dir, 'transport.json'), 'utf8'));
transport.errors = ERRORS;
const transportText = JSON.stringify(transport, null, 1) + '\n';
writeFileSync(join(dir, 'transport.json'), transportText);
manifest.files['transport.json'] = sha(transportText);
manifest.files = Object.fromEntries(Object.entries(manifest.files).sort(([a], [b]) => (a === 'hub-move.json' ? 1 : b === 'hub-move.json' ? -1 : 0)));
writeFileSync(join(dir, 'manifest.json'), JSON.stringify(manifest, null, 1) + '\n');
console.log('wrote hub-move.json, transport.json (errors) and manifest.json');
