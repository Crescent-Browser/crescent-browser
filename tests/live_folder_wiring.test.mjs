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
  const close = between(adapter, 'void ClosePins(', '\n  }\n');
  assert.ok(close.indexOf('ForgetPinWhenClosed(') > 0 && close.indexOf('ForgetPinWhenClosed(') < close.indexOf('CloseWebContentsAt('));
  // config-status.json says why a program does not run, on a system that runs none too.
  assert.match(read('live_folder_file_entries.cc'), /LiveProgramEntries\(resolved_, ScriptRunner::Get\(\)\.StartRefusal\(\)/);
});
