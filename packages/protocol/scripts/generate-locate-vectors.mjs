#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Writes packages/protocol/vectors/locate.json (SPEC 10.7) and updates the manifest. It leaves every other vector file as it is (generate-vectors.mjs rewrites all of them, and ECDSA signatures are
// random per signing): run it only when the contract changes.
//   node packages/protocol/scripts/generate-locate-vectors.mjs
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { locateVectors } from './vectors/locate.mjs';
import { PROTOCOL_VERSION } from '../src/envelope.mjs';

const dir = join(dirname(fileURLToPath(import.meta.url)), '..', 'vectors');
const text = JSON.stringify({ protocol: PROTOCOL_VERSION, ...locateVectors() }, null, 1) + '\n';
const manifest = JSON.parse(readFileSync(join(dir, 'manifest.json'), 'utf8'));
writeFileSync(join(dir, 'locate.json'), text);
manifest.files['locate.json'] = createHash('sha256').update(text).digest('hex');
writeFileSync(join(dir, 'manifest.json'), JSON.stringify(manifest, null, 1) + '\n');
console.log('wrote locate.json and manifest.json');
