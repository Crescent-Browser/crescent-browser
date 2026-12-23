// What phone_sync_collect_smoke runs as a function (kept_pins.h: KeptPinsToPutBack) is wired up in window_pins.cc, which is browser code and is read here.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {join} from 'node:path';
import test from 'node:test';
import {fileURLToPath} from 'node:url';

const root = join(fileURLToPath(new URL('.', import.meta.url)), '..', 'chromium', 'crescent');
const pins = readFileSync(join(root, 'window_pins.cc'), 'utf8').replace(/\r\n/g, '\n');
const body = head => {
  const from = pins.indexOf(head);
  assert.ok(from >= 0, head);
  return pins.slice(from, pins.indexOf('\n}', from));
};

test('the first window of a Profile asks once for its saved pins to be put back', () => {
  assert.match(body('void FillNewWindowPins(BrowserWindowInterface* window) {'), /PutBackAsked\(\)\.insert\(window->GetProfile\(\)->GetPath\(\)\)\.second\) \{\n\s*SchedulePutBack\(window->GetProfile\(\)\);/);
});

test('they are put back after the windows are restored, never one removed, into every window', () => {
  const put = body('void PutBackKeptPins(base::WeakPtr<Profile> profile) {');
  assert.match(put, /if \(ProfileIsRestoring\(profile\.get\(\)\) \|\| TabDragController::IsActive\(\)\) \{\n\s*SchedulePutBack\(profile\.get\(\)\);\n\s*return;/);
  assert.match(put, /KeptPinsToPutBack\(order, carried, held, RemovedProfilePins\(profile\.get\(\)\), spaces, folders\)/);
  assert.match(put, /UnpinReported\(profile\.get\(\), pin\.identity\)/);
  assert.match(put, /for \(BrowserWindowInterface\* window : windows\) AddBatch\(window->GetWeakPtr\(\), plan, 0\);/);
});
