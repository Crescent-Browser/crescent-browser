// Copyright 2026 Crescent Authors. MIT License.
// Chromium asks Windows whether the person's account has a password by signing in with an empty one, at the start of every new data folder. Windows counts that as a wrong password: ten starts in ten
// minutes lock the person out of their own computer (2026-12-31, by test runs). Crescent makes that attempt only when a person asks for something behind the device's lock. This holds the patch to it.
import assert from 'node:assert/strict';
import {readFileSync, readdirSync} from 'node:fs';
import test from 'node:test';

const patches = new URL('../chromium/patches/', import.meta.url);
const read = path => readFileSync(new URL(`../${path}`, import.meta.url), 'utf8');
const FILE = 'chrome/browser/password_manager/password_manager_util_win.cc';
const section = read('chromium/patches/0020-windows.patch').split(/^diff --git /m).find(part => part.startsWith(`a/${FILE} `));

test('no sign-in with an empty password unless a person asked', () => {
  assert.ok(section, `${FILE} is not in the patch`);
  const added = section.split('\n').filter(line => line.startsWith('+')).map(line => line.slice(1)).join('\n');
  assert.match(added, /if \(need_recheck && !may_sign_in\) \{\s+return false;/);
  // The one caller that may: the prompt before a saved password is shown. The question at the start may not.
  assert.equal(added.match(/\/\*may_sign_in=\*\/true/g)?.length, 1);
  assert.match(section, /AuthenticateUser[\s\S]*\/\*may_sign_in=\*\/true/);
  assert.match(section, /CanAuthenticateWithScreenLock[\s\S]*\/\*may_sign_in=\*\/false/);
});

test('nothing of Crescent signs in to Windows', () => {
  for (const name of readdirSync(patches).filter(name => name.endsWith('.patch')))
    for (const line of readFileSync(new URL(name, patches), 'utf8').split('\n')) assert.ok(!/^\+(?!.*\/\/).*\b(LogonUser|LsaLogonUser|SspiPromptForCredentials)\w*\(/.test(line), `${name}: ${line}`);
  const overlay = new URL('../chromium/crescent/', import.meta.url);
  for (const name of readdirSync(overlay, {recursive: true}).filter(name => /\.(cc|h)$/.test(name)))
    assert.ok(!/\b(LogonUser|LsaLogonUser)\w*\(/.test(readFileSync(new URL(name.replaceAll('\\', '/'), overlay), 'utf8')), name);
});
