// Copyright 2026 Crescent Authors. MIT License.
// Source guards for how a moved pin reaches the other windows (crescent/window_pins.cc). The pass and the batched copies need live browser windows, which no
// smoke makes; these check the places a refactor could quietly undo. The browser cannot be built on every machine that runs these tests.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = (name) => readFileSync(resolve(root, 'chromium/crescent', name), 'utf8').replace(/\r\n/g, '\n');
/** The text from `from` to the first `to` after it. */
const between = (text, from, to) => {
  const start = text.indexOf(from);
  const end = text.indexOf(to, start + from.length);
  assert.ok(start >= 0 && end > start, `${from} ... ${to} is where the test expects it`);
  return text.slice(start, end);
};

const pins = read('window_pins.cc');
const batch = between(pins, 'void AddBatch(', '\nvoid ReconcileAfterTearOff(');
const pass = between(pins, 'void FlushNotes() {', '\nvoid PostFlush(base::TimeDelta delay) {');

test('a later batch of copies takes each pin as the Profile keeps it then, not as it was queued', () => {
  assert.match(batch, /const bool later = next > 0;/);
  assert.match(batch, /if \(later\) space = ReadPinAgain\(profile_path, space, spec\);/);
  assert.match(batch, /PinInsertionIndices\(later \? LaterBatchOrder\(window\.get\(\), \*plan\) : plan->order,/);
  assert.match(batch, /for \(const auto& \[begin, end\] : SpaceRuns\(places\)\)/);
  // An order taken before a tab was dragged out is kept.
  assert.equal(pins.match(/plan->keeps_order = true;/g).length, 2);
  assert.match(pins, /plan\.keeps_order \? nullptr : FullestWindow\(/);
});

test('a split view noted when a fill was planned is joined only as it is at the join', () => {
  assert.match(batch, /SplitStillJoined\(noted, now->unique, held\)/);
  assert.match(batch, /if \(!tab->IsSplit\(\)\) held\.emplace\(TabArchiveIdentity\(tab->GetContents\(\)\), SpaceForTab\(window\.get\(\), tab\)\);/);
  assert.match(batch, /if \(plan->from && !plan->from->GetTabStripModel\(\)->closing_all\(\)\) now = CollectPins\(plan->from\.get\(\)\);/);
  assert.match(pins, /plan->from = from->GetWeakPtr\(\);/);
});

test('a queued report keeps who made the change, and each pin it gives a window is its maker\'s', () => {
  assert.match(between(pins, 'struct PinNote {', '\n};'), /std::optional<ChangeOrigin> script = ScriptOriginNow\(\);/);
  assert.match(between(pins, 'ChangeOrigin OriginOfNote(', '\n}'), /if \(note\.script\) return \*note\.script;\n\s*return CurrentScriptActor\(\)\.empty\(\) \? CurrentChangeOrigin\(\) : ChangeOrigin\(\);/);
  assert.match(pass, /const ChangeOrigin asked = OriginOfNote\(note\);\n\s*const ScopedChangeOrigin origin\(asked\.actor, asked\.name\);/);
  // A fill for each window and maker, so that a script's pin does not make the person's beside it the script's.
  assert.match(pass, /PinAdds& add = adds\[\{window, CurrentScriptActor\(\)\}\];\n\s*add\.origin = asked;/);
  assert.match(pass, /plan->origin = add\.origin;/);
});

test('a window with a copy moved to another Space in front shows another tab, wherever the pass moves the copy', () => {
  // Both places where the pass writes a copy's fields note a change of Space.
  assert.equal(pass.match(/ApplyPinFields\(/g).length, 2);
  assert.match(pass, /if \(SpaceForTab\(windows\[source_window\], arrived\) != was\) \{\s*moved\[windows\[source_window\]\]\.push_back\(arrived\);/);
  assert.match(pass, /if \(SpaceForTab\(window, tab\) != was\) \{\s*moved\[window\]\.push_back\(tab\);/);
  const repair = pass.indexOf('\n    KeepSpaceTabInFront(window, left);\n');
  assert.ok(repair > pass.indexOf('AddBatch(window->GetWeakPtr(), plan, 0);'), 'once, after every copy is moved');
  // It is the change of whoever moved the tab in front.
  assert.match(pass, /movers\.find\(window->GetTabStripModel\(\)->GetActiveTab\(\)\);\n\s*if \(mover == movers\.end\(\)\) continue;\n\s*const ScopedChangeOrigin origin\(mover->second\.actor, mover->second\.name\);/);
  assert.equal(pass.match(/movers\.insert_or_assign\(\w+, asked\);/g).length, 2);
  // The control channel leaves this to the pass: it does not walk the strips again.
  assert.doesNotMatch(between(read('control_browser.cc'), 'std::vector<std::string> MoveTabs(', 'control::PinMade AddPin('), /KeepSpaceTabInFront|ForEachCurrentBrowserWindow/);
});

test('a window left with a moved pin in front never counts a sleeping pin as something to show, and waits out a close question', () => {
  const repair = between(read('folder_views.cc'), 'void KeepSpaceTabInFront(', '\nstd::u16string MovePinToSpaceAt(');
  assert.match(repair, /if \(!also_in_space && AwaitsCloseAnswer\(browser\)\) return;/);
  assert.ok(repair.indexOf('AwaitsCloseAnswer(browser)') < repair.indexOf('ActivateTabAt('), 'asked before anything is activated');
  assert.match(repair, /if \(IsTabInActiveSpace\(browser, other\) && IsTabAsleep\(other\)\) gone\.push_back\(other\);/);
  assert.match(repair, /EnsureSpaceSurvivor\(browser, gone, /);
  const waits = between(read('folder_views.cc'), 'bool AwaitsCloseAnswer(', '\n}');
  assert.match(waits, /IsAttemptingToCloseBrowser\(\)\) return true;/);
  assert.match(waits, /GetClosedByUserGesture\(\)/);
});
