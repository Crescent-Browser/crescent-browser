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
  // The unpinned page is made an ordinary tab before the choice, and only by the person's full restore: the pins-only start never brings it back.
  const made = trim.search(/if \(!pins_only_ && !is_foreign_session_restore_\) \{\n\+\s*crescent::MakeUnpinned\(\*window, present\);/);
  assert.ok(made > told && made < trim.indexOf('crescent::TabsToRestore('));
  assert.doesNotMatch(trim, /if \(!target \|\| !target->GetTabStripModel\(\)\)/);
});

test('a page an unpin leaves open is written down with the removal', () => {
  const pins = read('crescent/window_pins.cc');
  // In the same write as the removed pins, so both are committed together.
  const save = pins.slice(pins.indexOf('void SaveKeptPins(Profile* profile) {'), pins.indexOf('std::vector<base::WeakPtr<Profile>>& KeptSavesDue()'));
  assert.match(save, /removed = SaveLeftOpen\(profile, gone, names\) \|\| removed;/);
  assert.ok(save.indexOf('SaveLeftOpen(') < save.indexOf('CommitPendingWrite()'));
  const open = pins.slice(pins.indexOf('bool SaveLeftOpen('), pins.indexOf('void SaveKeptPins('));
  assert.match(open, /tab->IsPinned\(\) \|\| IsPinClosing\(contents\) \|\| !gone\.contains/);
  assert.match(open, /!removed\.contains\(entry\.first\)/);
  // The two places that give the page left open another identity note it first.
  for (const file of ['crescent/window_pins.cc', 'crescent/phone_sync_apply.cc']) {
    assert.match(read(file), /NotePinLeftOpen\(tab->GetContents\(\), (truth\.identity|\*raw)\);\n\s*RenewIdentity\(tab->GetContents\(\)\);/);
  }
  assert.match(pins, /for \(const auto& \[identity, tab\] : LeftOpenPref\(profile->GetPrefs\(\)\)\) present->Unpinned\(identity, tab\);/);
  assert.match(read('crescent/workspace_prefs.h'), /RegisterListPref\(kUnpinnedTabsPref\)/);
});

test('a tab the pins-only start put back is noted under its id in the session to recover too', () => {
  assert.match(read('patches/0004-pinned-stash-lifecycle.patch'), /crescent::NotePinRestored\(web_contents,\n\+\s*pins_only_ \? tab\.tab_id\.id\(\) : 0\);/);
  const pins = read('crescent/window_pins.cc');
  assert.match(pins, /if \(pins_only_from > 0 && tab\.is_valid\(\)\) RestoredFrom\(\)\[profile->GetPath\(\)\]\[tab\.id\(\)\] = \{pins_only_from, identity, identity\};/);
  // A rename by the put-back pass is followed, and a removal under the new identity is noted under the old one too.
  assert.match(pins, /if \(from\.pin == held\) from\.pin = saved;/);
  assert.match(pins, /AddFormerIdentities\(gone, from->second\);[\s\S]*?prefs->SetList\(kRemovedPinsPref/);
  // The Restore of the same run is told which saved tabs are back already.
  assert.match(pins, /AddPutBack\(\*present, from->second\);/);
  // Both ways a page left open is noted.
  assert.equal(pins.match(/\bNoteOpenTab\((open|LeftOpenDue)/g).length, 2);
  assert.match(pins, /for \(const auto& \[pin, id\] : UnpinNotes\(identity, tab, RestoredFrom\(\)\[profile\]\)\) AddLeftOpen\(list, pin, id\);/);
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
