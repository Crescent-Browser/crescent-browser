// Copyright 2026 Crescent Authors. MIT License.
// Source guards for how the browser is wired to the Live Folder engine (crescent/live_folder_engine.h). live_script_smoke runs the engine with stand-ins for the
// windows and the runner; these check the places in the browser that call it. The browser cannot be built on every machine that runs these tests.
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

const adapter = read('live_folders.cc');
const services = read('settings_services.cc');
const spaces = read('space_menu.cc');
const pins = read('window_pins.cc');
const phone = read('phone_sync_apply.cc');

test('a pin the person unpins is told to the Live Folders, and only there', () => {
  assert.match(pins, /SnapshotRemove\(profile, truth\.identity\);\n(\s*\/\/[^\n]*\n)*\s*NoteLiveItemRemoved\(profile->GetPrefs\(\), truth\.identity\);/);
  assert.equal(pins.match(/NoteLiveItemRemoved\(/g).length, 1);
});

test('every deletion of a folder or a Space dismisses the entries of its script folders', () => {
  const folder = between(spaces, 'const std::vector<std::string> live_ids = LiveScriptIdsOfFolders(', 'return true;');
  assert.match(folder, /DismissLiveScripts\(prefs, live_ids\);/);
  const space = between(spaces, 'void DeleteSpaceOf(Window window', '\nvoid DeleteSpace(Window window');
  const ids = space.indexOf('LiveScriptIdsOfSpace(folders, id)');
  const removed = space.indexOf('RemoveSpace(registry, folders, id)');
  const dismissed = space.indexOf('DismissLiveScripts(prefs, live_ids)');
  const saved = space.indexOf('prefs->SetDict(kSidebarFoldersPref');
  assert.ok(ids > 0 && ids < removed, "the ids are read before the Space's folders go");
  assert.ok(dismissed > removed && dismissed < saved, 'and dismissed before the folders are saved');
});

test('the timer ticks every minute, the switch and the file are followed', () => {
  assert.match(services, /live_timer_\.Start\(FROM_HERE, base::Minutes\(1\), [\s\S]{0,200}?crescent::TickLiveFolders\(browser\.get\(\)\)/);
  assert.match(between(services, 'class ProgramsSwitchWatch', 'void Stop()'), /SetAllowed\([\s\S]*LiveProgramsSwitchChanged\(\);/);
  assert.match(between(services, 'live_file_subscription_ =', 'PostDelayedTask'), /crescent::RefreshLiveFolders\(window\.get\(\)\)/);
});

test("the last window of a Profile closing cancels that Profile's runs, and a private window is never the browser's Profile", () => {
  assert.match(adapter, /windows_\.Observe\(GlobalBrowserCollection::GetInstance\(\)\)/);
  const closed = between(adapter, 'void OnBrowserClosed(', '\n  }\n');
  assert.match(closed, /if \(browser != closed\) return;\n\s*\}\n\s*engine_\.LastWindowClosed\(KeyOf\(closed->GetProfile\(\)\)\);/);
  assert.match(between(adapter, 'bool CanRunLiveFolders(', '\n}'), /TYPE_NORMAL && !window->GetProfile\(\)->IsOffTheRecord\(\)/);
  for (const method of ['ProfileKeys() override', 'FindProfile(const std::string& key) override']) {
    assert.match(between(adapter, method, '\n  }\n'), /CanRunLiveFolders\(browser\)/);
  }
});

test('programs go to the script runner, and a fill closes its own pins as its own', () => {
  assert.match(adapter, /ScriptRunner::Get\(\)\.Run\(std::move\(request\), std::move\(done\)\)/);
  assert.match(adapter, /ScriptRunner::Get\(\)\.Cancel\(run\)/);
  assert.match(adapter, /ScriptRunner::Get\(\)\.StartRefusal\(\)/);
  const close = between(adapter, 'void ClosePin(', '\n  }\n');
  assert.ok(close.indexOf('ForgetPinWhenClosed(') > 0 && close.indexOf('ForgetPinWhenClosed(') < close.indexOf('CloseWebContentsAt('));
  // config-status.json says why a program does not run, on a system that runs none too.
  assert.match(read('live_folder_file_entries.cc'), /LiveProgramEntries\(resolved_, ScriptRunner::Get\(\)\.StartRefusal\(\)/);
});

test('a pin removed or unpinned on another device is told to the Live Folders', () => {
  for (const [from, to] of [['bool RemovePin(', '\n  }\n'], ['bool UnpinPin(', '\n  }\n']]) {
    assert.match(between(phone, from, to), /ForgetRetainedPin\(place\.profile, \*raw\);[\s\S]*?NoteLiveItemRemoved\(prefs, \*raw\);/);
  }
});

test('the engine sees a Favorite as outside every folder, and the pins where they are now', () => {
  assert.match(between(adapter, 'std::vector<LiveTab> Tabs() override', '\n  }\n'), /IsFavorite\(contents\) \? std::string\(\) : TabFolder\(contents\), tab->IsPinned\(\)/);
  const kept = between(adapter, 'std::vector<LiveKeptPin> KeptPins() override', '\n  }\n');
  assert.match(kept, /FlushPinSync\(\);[\s\S]*RetainedProfilePins\(profile_\)/);
  assert.match(kept, /pin\.favorite \? std::string\(\) : pin\.folder/);
});

test('the Space menu offers an entry where its folder would be made', () => {
  assert.match(between(spaces, 'void AddLiveFileEntries(', '\n  }\n'), /if \(!OffersLiveEntry\(entry, profile_name, registry, folders, space_\)\) continue;/);
});

test('Delete Space with Move dismisses the entries whose folders arrive as plain folders, only once every move was made', () => {
  const move = between(spaces, 'void DeleteSpaceMoving(', '\nvoid DeleteSpaceAsked(');
  const kept = move.indexOf('if (!MayRemoveSourceSpace(not_moved))');
  const dismissed = move.indexOf('DismissLiveScripts(prefs, LiveScriptIdsOfSpace(original_folders, id));');
  const saved = move.indexOf('prefs->SetDict(kSidebarFoldersPref, std::move(folders));\n  done.push_back(MoveSpaceStep::kRemoveFolders);');
  assert.ok(kept > 0 && dismissed > kept && saved > dismissed);
});

test('Delete Space with Move gives a feed folder its feed back only once every tab has moved, and never a program folder', () => {
  const move = between(spaces, 'void DeleteSpaceMoving(', '\nvoid DeleteSpaceAsked(');
  const staged = move.indexOf('auto staged = folders.Clone();');
  const half = move.indexOf('if (!MayRemoveSourceSpace(not_moved))');
  const stopped = move.indexOf('return;', half);
  const feeds = move.indexOf('KeepMovedFeeds(original_folders, *renamed, folders);');
  const saved = move.indexOf('prefs->SetDict(kSidebarFoldersPref, std::move(folders));\n  done.push_back(MoveSpaceStep::kRemoveFolders);');
  assert.ok(staged > 0 && staged < half, 'what stands beside the old folders while the tabs move is plain');
  assert.ok(feeds > stopped && saved > feeds, 'the feed comes back after the last way out and before the save');
  assert.equal(move.match(/KeepMovedFeeds\(/g).length, 1);
  const helper = between(read('space_operations.h'), 'inline void KeepMovedFeeds(', '\n}\n');
  assert.match(helper, /if \(!old \|\| !old->Find\(kLiveFeedKey\)\) continue;/);
  assert.match(helper, /\{kLiveFeedKey, kLiveItemsKey, kLiveClosedKey, kLiveUpdatedKey\}/);
});

// The deletions above are the only ones there are: what sync applies goes through the same functions, so it dismisses as the menu does.
test('a folder or a Space that sync deletes goes through the functions that dismiss', () => {
  const folder = between(phone, 'bool RemoveFolder(', '\n  }\n');
  assert.match(folder, /return DeleteFolderNow\(place\.profile, \*raw\);/);
  assert.doesNotMatch(folder, /SetDict\(/);
  const space = between(phone, 'bool RemoveSpace(', '\n  }\n');
  assert.match(space, /return RemoveLastSpaceNow\(\*from, \*raw, std::move\(unchanged\)\);/);
  assert.match(space, /RemoveSpaceNow\(\*window, \*raw, into\);/);
  assert.doesNotMatch(space, /SetDict\(/);
  assert.match(between(spaces, 'void RemoveSpaceNow(', '\n}\n'), /DeleteSpace\(window->GetWeakPtr\(\), space_id, into\);/);
  assert.match(spaces, /void DeleteSpace\(Window window, std::string id, std::string keep_in\) \{ DeleteSpaceOf\(/);
  // A Profile's last Space: the window moves away first, then it is the same deletion.
  assert.match(between(spaces, 'bool RemoveLastSpaceNow(', '\n}\n'), /DeleteLastSpace\(window->GetWeakPtr\(\), space_id, std::move\(unchanged\)\);/);
  assert.match(between(spaces, 'void DeleteLastSpace(Window window, std::string id, base::RepeatingCallback<bool()> unchanged) {', '\n}\n'), /&FinishLastSpaceDeletion/);
  assert.match(between(spaces, 'void FinishLastSpaceDeletion(', '\n}\n'), /DeleteSpaceOf\(from->GetWeakPtr\(\), deletion->id, std::string\(\), \/\*last=\*\/true\);/);
});

test('a stored item the person took stays closed, and one they put back keeps its title', () => {
  const state = read('live_script_state.cc');
  const apply = between(state, 'std::optional<LiveApplied> ApplyLiveItems(', '\n}\n');
  assert.match(apply, /config::LiveClosedAfter\(applied\.closed, applied\.plan\)\) still_closed\.Append\(identity\);/);
  const engine = read('live_folder_engine.cc');
  const retitle = between(engine, 'if (script && !plan.retitled.empty()) {', 'window->RetitleUnopened(');
  assert.match(retitle, /for \(const std::string& identity : applied->closed\) titles\.erase\(identity\);/);
  // Nor is it the program's where sync looks: a closed item is published.
  assert.match(read('phone_sync_collect.cc'), /identity && !identity->empty\(\) && !closed\.contains\(\*identity\)/);
});

test('the switch reaches the engine as a posted task, and its first look waits for the file', () => {
  const posted = between(adapter, 'void LiveProgramsSwitchChanged() {', '\n}\n');
  assert.match(posted, /PostTask\(FROM_HERE, base::BindOnce\(\[\] \{ ChromeLiveFolders::Get\(\)\.engine\(\)\.SwitchChanged\(\); \}\)\)/);
  const engine = read('live_folder_engine.cc');
  const look = between(engine, 'void LiveFolderEngine::SwitchChanged() {', '\n}\n');
  assert.match(look, /if \(!before && !LiveFolderFileEntries::Get\(\)\.loaded\(\)\) return;/);
  // The status counts what the folder shows, not what the person took out.
  assert.match(engine, /status\.items = static_cast<int>\(config::LiveItemsNotClosed\(LiveStoredItemsOf\(\*record\), LiveClosedOf\(\*record\)\)\.size\(\)\);/);
});
