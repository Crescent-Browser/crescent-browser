#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
//
// Decides which CI jobs a change needs. .github/workflows/ci.yml pipes
// `git diff --name-only <base> HEAD` into this script and reads the three answers it
// prints as GITHUB_OUTPUT lines:
//
//   core     the Node conformance tests and the CMake core tests (npm test, ctest)
//   tooling  the Python tests of the release, patch and signing tools (nothing here builds Chromium)
//   ios      the macOS Swift/iOS job: ios/**, native/** or packages/protocol/**
//
// A path nothing below knows runs core and tooling: a missed test costs more than a Linux minute.
// Usage: git diff --name-only BASE HEAD | node tools/ci-changed-paths.mjs
// Passing --all (no usable base) answers true to everything. No dependencies.

import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';

// Nothing in CI reads these.
const UNREAD = [/^docs\//, /^research\//, /^design\//, /^assets\//, /\.md$/, /^[^/]+\.html$/];
const SHARED_ADDRESS_INPUT = /^(chromium\/crescent\/address_input_policy\.(cc|h)$|tests\/fixtures\/)/;
const IOS = /^(ios\/|native\/|packages\/protocol\/)/;
// Paths the core tests do not read: the iOS app, the Chromium patches and overlay, the release contract.
const NOT_CORE = [/^ios\//, /^chromium\//, /^release\//];
// Paths the Python tool tests do not read: the iOS app, the wire protocol and the portable core.
const NOT_TOOLING = [/^ios\//, /^packages\/protocol\//, /^native\/core\//];

const matches = (patterns, path) => patterns.some(pattern => pattern.test(path));

/** {core, tooling, ios} (booleans) for a list of changed paths relative to the repository root. */
export function classify(paths) {
  const read = paths.map(path => path.trim().replaceAll('\\', '/')).filter(path => path && !matches(UNREAD, path));
  return {
    core: read.some(path => SHARED_ADDRESS_INPUT.test(path) || !matches(NOT_CORE, path)),
    tooling: read.some(path => !matches(NOT_TOOLING, path)),
    ios: read.some(path => IOS.test(path) || SHARED_ADDRESS_INPUT.test(path)),
  };
}

async function main(argv) {
  if (argv.includes('--all')) return print({core: true, tooling: true, ios: true});
  const chunks = [];
  for await (const chunk of process.stdin) chunks.push(chunk);
  return print(classify(Buffer.concat(chunks).toString('utf8').split('\n')));
}

function print(answers) {
  for (const [name, value] of Object.entries(answers)) console.log(`${name}=${value}`);
  return 0;
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) process.exitCode = await main(process.argv.slice(2));
