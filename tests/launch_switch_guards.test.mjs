// Copyright 2026 Crescent Authors. MIT License.
// The launch switches that would open a person's data folder to whoever starts the browser (chromium/patches/0014-launch-switch-guards.patch). The behaviour is checked in a
// build by tools/chromium-launch-guards-smoke.mjs; this holds the source to it, because a move to another Chromium could drop a line without a compile error.
import assert from 'node:assert/strict';
import {readFileSync, readdirSync} from 'node:fs';
import test from 'node:test';

const read = path => readFileSync(new URL(`../${path}`, import.meta.url), 'utf8');
const patch = read('chromium/patches/0014-launch-switch-guards.patch');
const section = file => patch.split(/^diff --git /m).find(part => part.startsWith(`a/${file} `)) ?? assert.fail(`${file} is not in the patch`);
const added = text => text.split('\n').filter(line => line.startsWith('+') && !line.startsWith('+++')).map(line => line.slice(1)).join('\n');
const removed = text => text.split('\n').filter(line => line.startsWith('-') && !line.startsWith('---')).map(line => line.slice(1)).join('\n');

test('remote debugging is refused in the default data folder of every build', () => {
  const guard = section('chrome/browser/devtools/remote_debugging_server.cc');
  assert.match(guard, /g_enable_default_user_data_dir_check_for_chromium_branding_for_testing =\n-\s+false;\n\+\s+true;/);
});

test('no extension is loaded into the default data folder from the command line', () => {
  const guard = added(section('chrome/browser/extensions/extension_service.cc'));
  assert.match(guard, /if \(chrome::IsUsingDefaultDataDirectory\(\)\.value_or\(true\)\) \{[\s\S]*return;/);
  assert.match(guard, /#include "chrome\/common\/chrome_paths_internal\.h"/);
  assert.match(added(section('extensions/common/extension_features.cc')), /#if !BUILDFLAG\(IS_CHROMEOS\)/);
});

test('another data folder always has a key of its own, in the browser and when Crescent asks for the key again', () => {
  const guard = section('chrome/browser/browser_process_impl.cc');
  assert.match(removed(guard), /kKeychainKeyProviderUserDataDirProtection/);
  assert.match(added(guard), /if \(chrome::IsUsingDefaultDataDirectory\(\)\.value_or\(false\)\) \{/);
  assert.ok(!/IsEnabled\(features::kKeychainKeyProviderUserDataDirProtection\)/.test(read('chromium/crescent/keychain_retry.cc')));
});

test('none of it can be switched off by name', () => {
  assert.ok(!/BASE_FEATURE|FeatureList::IsEnabled|HasSwitch/.test(added(patch).split('\n').filter(line => !line.trim().startsWith('//')).join('\n')));
});

test('no other patch edits the same files', () => {
  const files = [...patch.matchAll(/^\+\+\+ b\/(.+)$/gm)].map(match => match[1]);
  assert.equal(files.length, 4);
  for (const name of readdirSync(new URL('../chromium/patches/', import.meta.url)).filter(name => name.endsWith('.patch') && !name.startsWith('0014')))
    for (const file of files) assert.ok(!read(`chromium/patches/${name}`).includes(`+++ b/${file}\n`), `${name} also edits ${file}`);
});
