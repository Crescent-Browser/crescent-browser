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

test('a pass is asked for by the first window of a Profile, a window a restore makes and a window that closes', () => {
  const fill = body('void FillNewWindowPins(BrowserWindowInterface* window) {');
  assert.match(fill, /WatchClosingWindows\(\);/);
  assert.match(fill, /!init \|\| init->is_session_restore\(\)/);
  assert.match(fill, /if \(PutBackAsked\(\)\.insert\(window->GetProfile\(\)->GetPath\(\)\)\.second \|\| restored\) SchedulePutBack\(window->GetProfile\(\)\);/);
  assert.match(pins, /void OnBrowserClosed\(BrowserWindowInterface\* window\) override \{[^}]*SchedulePutBack\(profile\);/s);
  assert.match(pins, /browsers_\.Observe\(GlobalBrowserCollection::GetInstance\(\)\);/);
  assert.match(pins, /void WatchClosingWindows\(\) \{ static base::NoDestructor<PutBackOnClose> watch; \}/);
});

test('a Profile is neither sent nor applied to while the pass may still rename a restored pin', () => {
  const read = name => readFileSync(join(root, name), 'utf8').replace(/\r\n/g, '\n');
  assert.match(pins, /return !profile->IsOffTheRecord\(\) && PutBackPending\(\)\.contains\(profile->GetPath\(\)\) && PutBackMayRename\(CarriedPins\(profile\), RestoredPins\(\)\[profile->GetPath\(\)\]\);/);
  assert.match(body('void NotePinRestored('), /if \(other\) \{\n\s*SchedulePutBack\(profile\);/);
  assert.match(body('void TakeSavedIdentity('), /restored\.erase\(held\);\n\s*restored\.insert\(saved\);/);
  const collector = read('phone_sync_collector.cc');
  assert.match(collector, /return crescent::ProfileIsRestoring\(profile\) \|\| RestoredPinsAwaitPutBack\(profile\);/);
  assert.match(collector, /!NotSettled\(profile\) && !quitting/);
  assert.match(collector, /profile->IsRegularProfile\(\) && NotSettled\(profile\)/);
  assert.match(collector, /ProfileMayBePublished\(profile->IsRegularProfile\(\), NotSettled\(profile\),/);
  assert.match(read('phone_sync_apply.cc'), /crescent::RestoredPinsAwaitPutBack\(profile\)/);
  // The send before a delete knows which Profile it is for, and waits while that one is left out.
  assert.match(read('profile_delete_view.cc'), /SendBeforeDeletion\(path_, /);
  assert.match(collector, /bool ProfilePinsUnread\([^}]*return profile && NotSettled\(profile\);/);
  assert.match(read('phone_sync.cc'), /SyncStateBeforeDelete\(view, turned_on \|\| view_\.kind != View::Kind::kOff, waits, ProfilePinsUnread\(deleted\)\);/);
});

test('a pin session restore brought back is told from one made since, and takes the saved identity it stands for', () => {
  assert.match(pins, /if \(RestoredPins\(\)\[path\]\.contains\(TabArchiveIdentity\(contents\)\)\) own\.restored\[TabArchiveIdentity\(contents\)\] = \{TabFolder\(contents\), IsFavorite\(contents\)\};/);
  assert.match(pins, /for \(const auto& \[restored, saved\] : stands\) \{\n\s*if \(removed\.contains\(restored\) && !pinned\.contains\(restored\)\) SnapshotRemove\(profile\.get\(\), saved\);\n\s*else TakeSavedIdentity\(profile\.get\(\), windows, restored, saved\);/);
  assert.match(pins, /data\[kArchiveTabIdentityKey\] = saved;\n\s*RestoreStash\(contents, data\);\n\s*SetPinned\(contents, true\);/);
  const patch = readFileSync(join(root, '..', 'patches', '0004-pinned-stash-lifecycle.patch'), 'utf8').replace(/\r\n/g, '\n');
  assert.match(patch, /\+    if \(tab\.pinned\) \{\n\+      crescent::NotePinRestored\(web_contents,/);
  // An ordinary tab of the session is noted too: a saved pin of the same page is not it.
  assert.match(patch, /\+    \} else \{\n\+      crescent::NoteTabRestored\(web_contents\);/);
});

test('one pass of a Profile waits at a time', () => {
  assert.match(body('void SchedulePutBack(Profile* profile) {'), /if \(!PutBackPending\(\)\.insert\(profile->GetPath\(\)\)\.second\) return;/);
  assert.match(body('void PutBackKeptPins(base::WeakPtr<Profile> profile, const base::FilePath& path) {'), /^[^\n]*\n\s*PutBackPending\(\)\.erase\(path\);/);
});

test('the pins are put back after the windows are restored, never one removed, each window getting what it lacks', () => {
  const put = body('void PutBackKeptPins(base::WeakPtr<Profile> profile, const base::FilePath& path) {');
  assert.match(put, /if \(ProfileIsRestoring\(profile\.get\(\)\) \|\| TabDragController::IsActive\(\)\) \{\n\s*SchedulePutBack\(profile\.get\(\)\);\n\s*return;/);
  assert.match(put, /elsewhere\.insert\(own\.identities\.begin\(\), own\.identities\.end\(\)\);/);
  assert.match(put, /PinsToPutBack\(order, carried, held, elsewhere, removed, spaces, folders, &PutBackPins\(\)\[path\], &stands\)/);
  assert.match(put, /const std::set<std::string> removed = PinsRemovedHere\(profile\.get\(\)\);/);
  // An ordinary tab with a kept pin's identity, not unpinned here, goes on as a page of its own.
  assert.match(put, /if \(kept && !removed\.contains\(identity\)\) RenewIdentity\(tab->GetContents\(\)\);\n\s*else held\[window\]\.identities\.insert\(identity\);/);
  assert.match(put, /if \(!back\[i\]\.empty\(\)\) AddPinsBack\(windows\[i\], order, back\[i\]\);/);
});
