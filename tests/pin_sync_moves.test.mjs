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
  // The whole origin: a script's change stays the script's and sync's stays sync's, whatever is running when the pass does.
  assert.match(between(pins, 'struct PinNote {', '\n};'), /ChangeOrigin origin = CurrentChangeOrigin\(\);/);
  assert.match(pass, /const ScopedChangeOrigin as_made\(note\.origin\.actor, note\.origin\.name\);/);
  // A fill for each window and maker, so that one maker's pin does not make another's beside it theirs.
  assert.match(pass, /PinAdds& add = adds\[\{window, note\.origin\.actor, note\.origin\.name\}\];\n\s*add\.origin = note\.origin;/);
  assert.match(pass, /plan->origin = add\.origin;/);
});

test('a window with a copy moved to another Space in front shows another tab, wherever the pass moves the copy', () => {
  // The two places where the pass writes a copy's fields from a report note a change of Space; the third writes them again for a snooze.
  assert.equal(pass.match(/ApplyPinFields\(/g).length, 3);
  assert.match(pass, /if \(SpaceForTab\(windows\[source_window\], arrived\) != was\) \{\s*moved\[windows\[source_window\]\]\.push_back\(arrived\);/);
  assert.match(pass, /if \(SpaceForTab\(window, tab\) != was\) \{\s*moved\[window\]\.push_back\(tab\);/);
  const repair = pass.indexOf('\n    KeepSpaceTabInFront(window, left);\n');
  assert.ok(repair > pass.indexOf('AddBatch(window->GetWeakPtr(), plan, 0);'), 'once, after every copy is moved');
  // It is the change of whoever moved the tab in front.
  assert.match(pass, /movers\.find\(window->GetTabStripModel\(\)->GetActiveTab\(\)\);\n\s*if \(mover == movers\.end\(\)\) continue;\n\s*const ScopedChangeOrigin origin\(mover->second\.origin\.actor, mover->second\.origin\.name\);/);
  assert.equal(pass.match(/movers\.insert_or_assign\(\w+, PinMove\{note\.origin, truth\}\);/g).length, 2);
  // The control channel leaves this to the pass: it does not walk the strips again.
  assert.doesNotMatch(between(read('control_browser.cc'), 'std::vector<std::string> MoveTabs(', 'control::PinMade AddPin('), /KeepSpaceTabInFront|ForEachCurrentBrowserWindow/);
});

test('a window left with a moved pin in front never counts a sleeping pin as something to show, and waits out a question', () => {
  const views = read('folder_views.cc');
  const repair = between(views, 'void KeepSpaceTabInFront(', '\nstd::u16string MovePinToSpaceAt(');
  assert.match(repair, /if \(!also_in_space && WindowAwaitsAnswer\(browser\)\) return;/);
  assert.ok(repair.indexOf('WindowAwaitsAnswer(browser)') < repair.indexOf('ActivateTabAt('), 'asked before anything is activated');
  assert.match(repair, /if \(IsTabInActiveSpace\(browser, other\) && IsTabAsleep\(other\)\) gone\.push_back\(other\);/);
  assert.match(repair, /EnsureSpaceSurvivor\(browser, gone, /);
  // A question is a close, a leave prompt (a close or a navigation, shown or waiting), or a dialog of a page in front.
  const waits = between(views, 'bool WindowAwaitsAnswer(', '\n}');
  assert.match(waits, /IsAttemptingToCloseBrowser\(\)\) return true;/);
  assert.match(waits, /if \(here\(prompts->active_dialog\(\)\)\) return true;/);
  // A prompt canceled while it waited is still in the queue, and is no question.
  assert.match(waits, /for \(const auto& waiting : \*prompts\)\n\s*if \(waiting->IsValid\(\) && here\(waiting\.get\(\)\)\) return true;/);
  assert.match(waits, /strip->GetForegroundTabs\(\)/);
  assert.match(waits, /for \(tabs::TabInterface\* tab : strip->GetForegroundTabs\(\)\) \{[^}]*if \(\(dialogs && dialogs->IsDialogActive\(\)\) \|\| ShowsTabDialog\(tab\)\) return true;/);
  // A tab-scoped dialog (an account chooser) is one its tab's manager holds, among the window's child widgets.
  const tabDialog = between(views, 'bool ShowsTabDialog(', '\n}');
  assert.match(tabDialog, /tabs::TabDialogManager::From\(tab\)/);
  assert.match(tabDialog, /if \(!owned->IsClosed\(\) && dialogs->IsDialogManaged\(owned\)\) return true;/);
  assert.match(waits, /GetClosedByUserGesture\(\)/);
});

test('the step that puts a snoozed copy away asks again when it runs', () => {
  const settle = between(pins, 'void SettleSnoozedCopyLater(', '\n}');
  assert.match(settle, /if \(front && front->GetTabStripModel\(\)->GetActiveTab\(\) == tab\.get\(\) && WindowAwaitsAnswer\(front\)\) return;\n\s*SettleSnoozedTab\(tab\.get\(\)\);/);
  assert.match(pass, /if \(IsTabAsleep\(tab\)\) SettleSnoozedCopyLater\(tab\);/);
});

test('a copy moved away from the pane beside it leaves the split view, before another tab is shown', () => {
  assert.match(pass, /const auto panes = model->GetSplitData\(\*split\)->ListTabs\(\);\n\s*if \(std::ranges::all_of\(panes, \[&\]\(tabs::TabInterface\* pane\) \{ return SpaceForTab\(window, pane\) == space; \}\)\) continue;/);
  const apart = pass.indexOf('model->RemoveSplit(*split);');
  assert.ok(apart > pass.indexOf('moved[window].push_back(tab);') && apart < pass.indexOf('\n    KeepSpaceTabInFront(window, left);\n'), 'once all are moved, and before the repair');
});

test('a copy that was a split pane takes its snooze once it stands alone', () => {
  const after = between(pass, 'model->RemoveSplit(*split);', 'if (watch) --watch->adding;');
  assert.match(after, /for \(tabs::TabInterface\* pane : panes\) \{/);
  assert.match(after, /if \(move == movers\.end\(\) \|\| !move->second\.pin\.snooze_until_ms\) continue;\n\s*ApplyPinFields\(pane->GetContents\(\), FieldsOf\(move->second\.pin\)\);\n\s*if \(IsTabAsleep\(pane\)\) SettleSnoozedCopyLater\(pane\);/);
});

test('a split view is not taken apart under an open question: the report waits and is passed again', () => {
  assert.match(between(pins, 'bool MoveMustWait(', '\n}'), /return tab && tab->IsSplit\(\) && pin\.space != SpaceForTab\(window, tab\) && WindowAwaitsAnswer\(window\);/);
  // Asked before the copy is written, at both places.
  assert.match(pass, /if \(MoveMustWait\(windows\[source_window\], arrived, truth\)\) \{\n\s*note\.facts = facts;\n\s*note\.held = true;\n\s*Notes\(\)\.push_back\(std::move\(note\)\);\n\s*waiting = true;\n\s*continue;\n\s*\}\n\s*if \(watch\) \+\+watch->adding;\n\s*ApplyPinFields\(source,/);
  assert.match(pass, /if \(MoveMustWait\(window, tab, truth\)\) \{\n\s*held_back = true;\n\s*break;\n\s*\}\n\s*if \(watch\) \+\+watch->adding;\n\s*ApplyPinFields\(tab->GetContents\(\),/);
  assert.match(pass, /if \(!note\.held\) touched\[profile\]\.insert\(facts\.identity\);/);
  assert.match(pass, /if \(held_back\) \{\n\s*note\.facts = facts;\n\s*note\.held = true;\n\s*Notes\(\)\.push_back\(std::move\(note\)\);\n\s*waiting = true;\n\s*\}/);
  assert.match(pass, /if \(waiting\) PostFlush\(base::Seconds\(1\)\);/);
});
