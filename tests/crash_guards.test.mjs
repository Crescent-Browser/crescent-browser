// Copyright 2026 Crescent Authors. MIT License.
// Source guards for two crashes of v0.1.5, in files that only the Chromium build compiles. A Chromium rebase or a later edit could bring either back quietly:
// Chromium's help bubbles must not need a key for Focus Next Pane (Crescent gives it none on macOS), and an answered WebSocket ping must not be answered again.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replace(/\r\n/g, '\n');

test('a help bubble without a key for Focus Next Pane has no keyboard hint, and does not end the browser', () => {
  const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
  const path = 'chrome/browser/ui/views/user_education/browser_help_bubble.cc';
  const start = patch.indexOf(`diff --git a/${path} b/${path}`);
  assert.ok(start >= 0, `${path} is not in the patch`);
  const end = patch.indexOf('\ndiff --git ', start + 10);
  const lines = patch.slice(start, end < 0 ? undefined : end).split('\n');
  const added = lines.filter(line => line.startsWith('+') && !line.startsWith('+++')).map(line => line.slice(1)).join('\n');
  assert.ok(lines.includes('-  CHECK(provider->GetAcceleratorForCommandId(kAccelerator, &accelerator));'), "Chromium's CHECK is taken out");
  assert.match(added, /if \(!provider->GetAcceleratorForCommandId\(kAccelerator, &accelerator\)\) \{\s*return std::u16string\(\);/);
  assert.equal([...added.matchAll(/if \(accelerator_text\.empty\(\)\) \{\s*return std::u16string\(\);/g)].length, 2, 'both hints are left out without a key');
});

test("Chromium's tutorial tips are off", () => {
  const defaults = read('chromium/crescent/feature_defaults.h');
  for (const feature of ['kIPHSideBySideTabSwitchFeature', 'kIPHVerticalTabstripTutorialFeature', 'kIPHGMCSaveVideoFrameFeature'])
    assert.ok(defaults.includes(`overrides.DisableFeature(feature_engagement::${feature});`), feature);
});

test('only the first answer to a WebSocket ping runs its callback', () => {
  const socket = read('chromium/crescent/hosted_watch_socket.mm');
  const handler = /sendPingWithPongReceiveHandler:\^\(NSError\* error\) \{(.*?)\n  \}\];/s.exec(socket)[1].replace(/^\s*\/\/.*$/gm, '');
  assert.match(handler, /^\s*if \(!\*completion\) return;\s*std::move\(\*completion\)\.Run\(error == nil\);\s*$/);
});
