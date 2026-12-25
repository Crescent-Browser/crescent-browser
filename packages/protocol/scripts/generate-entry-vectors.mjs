#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Writes packages/protocol/vectors/entry-records.json (SPEC 6.15) and updates the manifest. It leaves every other vector file as it is (generate-vectors.mjs rewrites all of them, and
// ECDSA signatures are random per signing):
//   node packages/protocol/scripts/generate-entry-vectors.mjs
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { entryVectors } from './vectors/entries.mjs';
import { PROTOCOL_VERSION } from '../src/envelope.mjs';

const dir = join(dirname(fileURLToPath(import.meta.url)), '..', 'vectors');
const text = JSON.stringify({ protocol: PROTOCOL_VERSION, ...entryVectors() }, null, 1) + '\n';
const manifest = JSON.parse(readFileSync(join(dir, 'manifest.json'), 'utf8'));
writeFileSync(join(dir, 'entry-records.json'), text);
manifest.files['entry-records.json'] = createHash('sha256').update(text).digest('hex');
writeFileSync(join(dir, 'manifest.json'), JSON.stringify(manifest, null, 1) + '\n');
console.log('wrote entry-records.json and manifest.json');
