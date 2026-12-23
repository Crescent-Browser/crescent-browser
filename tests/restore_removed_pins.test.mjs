// The wiring of what crash_recovery_smoke runs as functions (crash_recovery.h): a session restore does not bring back a pin removed since the session was written. The restore is
// patched browser code and window_pins.cc browser code, so both are read here.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';

const read = path => readFileSync(new URL(`../chromium/${path}`, import.meta.url), 'utf8').replace(/\r\n/g, '\n');

test('every restored window is told the removed pins, whether or not a live window takes it', () => {
  const patch = read('patches/0004-pinned-stash-lifecycle.patch');
  const from = patch.indexOf('+  BrowserWindowInterface* TrimToWhatIsMissing(');
  assert.ok(from >= 0);
  const trim = patch.slice(from, patch.indexOf('+  }\n', from));
  const told = trim.indexOf('crescent::AddRemovedPins(profile_, &present);');
  assert.ok(told >= 0 && told < trim.indexOf('crescent::TabsToRestore('), 'told before the tabs are chosen');
  assert.doesNotMatch(trim, /if \(!target \|\| !target->GetTabStripModel\(\)\)/);
});

test('the removed pins are those written down and those an unpin still waiting names', () => {
  const pins = read('crescent/window_pins.cc');
  const from = pins.indexOf('std::set<std::string> PinsRemovedHere(Profile* profile) {');
  assert.ok(from >= 0);
  const removed = pins.slice(from, pins.indexOf('\n}', from));
  assert.match(removed, /RemovedProfilePins\(profile\)/);
  assert.match(removed, /Notes\(\)/);
  assert.match(pins, /void AddRemovedPins\(Profile\* profile, PresentPins\* present\) \{\n\s*for \(const std::string& identity : PinsRemovedHere\(profile\)\) present->Removed\(identity\);/);
});
