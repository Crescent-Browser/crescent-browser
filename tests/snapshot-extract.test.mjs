// Copyright 2026 Crescent Authors. MIT License.
// The snapshot extractor parses, and defines only what the apps call. Its behaviour on real pages is checked in the desktop build by
// tools/snapshot-extract-check.mjs (npm run test:snapshot-extract), which needs a browser build.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const source = fs.readFileSync(new URL('../native/core/snapshot/extract.js', import.meta.url), 'utf8');

test('extract.js parses as a classic script', () => {
  assert.doesNotThrow(() => new vm.Script(source, { filename: 'extract.js' }));
});

test('extract.js defines __crescentSnapshot and nothing else', () => {
  const context = vm.createContext({ document: {}, window: {}, location: {}, Node: {}, MutationObserver: class {}, getComputedStyle() {} });
  const before = new Set(Object.getOwnPropertyNames(context));
  const result = vm.runInContext(source, context);
  assert.equal(result, 'ready');
  const added = Object.getOwnPropertyNames(context).filter((n) => !before.has(n));
  assert.deepEqual(added, ['__crescentSnapshot']);
  const api = context.__crescentSnapshot;
  assert.equal(api.version, 1);
  assert.deepEqual(Object.keys(api).sort(), ['hideFixed', 'poll', 'precheck', 'run', 'start', 'version']);
  assert.ok(Object.isFrozen(api));
});
