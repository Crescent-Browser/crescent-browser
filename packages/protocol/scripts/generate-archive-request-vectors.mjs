#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Writes packages/protocol/vectors/archive-requests.json (SPEC 6.14) and updates the manifest. It leaves every other vector file as it is (generate-vectors.mjs rewrites all of them, and
// ECDSA signatures are random per signing):
//   node packages/protocol/scripts/generate-archive-request-vectors.mjs
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { archiveRequests } from './vectors/archiverequests.mjs';
import { PROTOCOL_VERSION } from '../src/envelope.mjs';

const dir = join(dirname(fileURLToPath(import.meta.url)), '..', 'vectors');
const text = JSON.stringify({ protocol: PROTOCOL_VERSION, ...archiveRequests() }, null, 1) + '\n';
const manifest = JSON.parse(readFileSync(join(dir, 'manifest.json'), 'utf8'));
writeFileSync(join(dir, 'archive-requests.json'), text);
manifest.files['archive-requests.json'] = createHash('sha256').update(text).digest('hex');
writeFileSync(join(dir, 'manifest.json'), JSON.stringify(manifest, null, 1) + '\n');
console.log('wrote archive-requests.json and manifest.json');
