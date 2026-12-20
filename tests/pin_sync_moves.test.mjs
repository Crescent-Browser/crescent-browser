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

test('a queued report keeps who made the change, for a pass that runs later', () => {
  assert.match(between(pins, 'struct PinNote {', '\n};'), /std::optional<ChangeOrigin> script = ScriptOriginNow\(\);/);
  assert.match(pass, /if \(note\.script\) origin\.emplace\(note\.script->actor, note\.script->name\);/);
  assert.match(pass, /if \(const auto it = scripts\.find\(window\); it != scripts\.end\(\)\) plan->script = it->second;/);
});

test('a window with a copy moved to another Space in front shows another tab, wherever the pass moves the copy', () => {
  // Both places where the pass writes a copy's fields note a change of Space.
  assert.equal(pass.match(/ApplyPinFields\(/g).length, 2);
  assert.match(pass, /if \(SpaceForTab\(windows\[source_window\], arrived\) != was\) \{\s*moved\[windows\[source_window\]\]\.push_back\(arrived\);/);
  assert.match(pass, /if \(SpaceForTab\(window, tab\) != was\) \{\s*moved\[window\]\.push_back\(tab\);/);
  const repair = pass.indexOf('\n    KeepSpaceTabInFront(window, left);\n');
  assert.ok(repair > pass.indexOf('AddBatch(window->GetWeakPtr(), plan, 0);'), 'once, after every copy is moved');
  // The control channel leaves this to the pass: it does not walk the strips again.
  assert.doesNotMatch(between(read('control_browser.cc'), 'std::vector<std::string> MoveTabs(', 'control::PinMade AddPin('), /KeepSpaceTabInFront|ForEachCurrentBrowserWindow/);
});
