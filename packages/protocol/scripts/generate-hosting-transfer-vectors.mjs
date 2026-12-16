#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Writes packages/protocol/vectors/hosting-transfer.json (SPEC 10) and its manifest entry. It leaves every other vector file as it is
// (generate-vectors.mjs rewrites all of them, and ECDSA signatures are random per signing):
//   node packages/protocol/scripts/generate-hosting-transfer-vectors.mjs
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { hostingTransfer } from './vectors/hostingtransfer.mjs';
import { PROTOCOL_VERSION } from '../src/envelope.mjs';

const dir = join(dirname(fileURLToPath(import.meta.url)), '..', 'vectors');
const text = JSON.stringify({ protocol: PROTOCOL_VERSION, ...hostingTransfer() }, null, 1) + '\n';
const manifest = JSON.parse(readFileSync(join(dir, 'manifest.json'), 'utf8'));
manifest.files['hosting-transfer.json'] = createHash('sha256').update(text).digest('hex');
writeFileSync(join(dir, 'hosting-transfer.json'), text);
writeFileSync(join(dir, 'manifest.json'), JSON.stringify(manifest, null, 1) + '\n');
console.log('wrote hosting-transfer.json and manifest.json');
