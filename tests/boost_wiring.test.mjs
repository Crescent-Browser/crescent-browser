// Copyright 2026 Crescent Authors. MIT License.
// Source guards for Boosts (per-site looks): the wiring a refactor could quietly undo. The rules themselves are checked natively by boost_smoke (BOOST_PASS); the
// zap picker's script is checked here for syntax, since the smoke cannot run JavaScript.
import assert from 'node:assert/strict';
import {readFileSync, readdirSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';
import vm from 'node:vm';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const crescent = name => read(`chromium/crescent/${name}`);

test('the Library rail has no Easels button, and Boosts is a page that opens', () => {
  const views = crescent('library_views.cc');
  assert.ok(!/Easels/.test(views), 'Easels is gone from the rail');
  assert.ok(!/kEasels/.test(crescent('workspace_commands.h')), 'LibraryPage has no kEasels');
  assert.match(crescent('workspace_commands.h'), /enum class LibraryPage \{[^}]*\bkBoosts\b/);
  assert.ok(!/Editor planned for later/.test(views), 'Boosts is no longer a disabled placeholder');
  assert.match(views, /\{LibraryPage::kBoosts,u"Boosts"/);
  assert.match(views, /else if\(page==LibraryPage::kBoosts\) body=CreateBoostsPanel\(browser\);/);
  // The Arc import still says Easels stay behind.
  assert.match(crescent('import_review.cc'), /Easels/);
});

test('every Boost source file is built into the browser, and the smoke is a target', () => {
  const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
  for (const file of ['boost_engine.cc', 'boost_views.cc', 'boost_editor.cc'])
    assert.ok(patch.includes(`"//crescent/${file}"`), `${file} is in browser_view's sources`);
  assert.match(crescent('BUILD.gn'), /executable\("boost_smoke"\)/);
  const manifest = JSON.parse(crescent('PROVENANCE.json')).files;
  for (const file of ['boost_policy.h', 'boost_store.h', 'boost_engine.h', 'boost_engine.cc', 'boost_views.h', 'boost_views.cc', 'boost_editor.h', 'boost_editor.cc', 'boost_smoke.cc'])
    assert.ok(manifest[file], `${file} has a provenance entry`);
});

test('the preference is registered with the Profile prefs, and only Boost files and the registry read it', () => {
  assert.match(crescent('workspace_prefs.h'), /boost::RegisterBoostPrefs\(registry\)/);
  assert.match(crescent('boost_store.h'), /RegisterListPref\(kBoostsPref\)/);
  // Not synced and not exported: no other file names the preference or the store.
  for (const file of readdirSync(resolve(root, 'chromium/crescent'))) {
    if (!/\.(h|cc|mm)$/.test(file) || file.startsWith('boost_') || file === 'workspace_prefs.h') continue;
    const text = crescent(file);
    assert.ok(!/kBoostsPref|crescent\.boosts|boost_store\.h/.test(text), `${file} must not touch the Boosts preference`);
  }
  assert.ok(!/SYNCABLE_PREF/.test(crescent('boost_store.h')), 'the preference has no sync flag');
});

test('pages get the helper: windows, Quick Windows and Peeks, never Incognito', () => {
  assert.match(crescent('settings_services.cc'), /EnsureSharedQuotes\(browser\);\n\s*EnsureBoosts\(browser\);/);
  assert.match(crescent('quick_window.cc'), /AttachBoosts\(page\);/);
  const peek = crescent('peek.cc');
  assert.equal((peek.match(/AttachBoosts\(/g) ?? []).length, 2, 'a Peek and a page it adopts');
  const engine = crescent('boost_engine.cc');
  assert.match(engine, /profile->IsOffTheRecord\(\)\) return;/);
  assert.match(engine, /SchemeIsHTTPOrHTTPS\(\)/);
  assert.match(engine, /ExecuteJavaScriptInIsolatedWorld\(/);
  assert.match(engine, /boost::ActiveFor\(all, host\)/, 'a page only gets the Boosts of its exact host');
});

test('the editor opens in a Peek with a panel, and its controls are all there', () => {
  assert.match(crescent('peek.h'), /bool OpenPeekWithPanel\(/);
  const editor = crescent('boost_editor.cc');
  for (const word of ['Reset', 'Tint', 'Invert', 'Off', 'Zap', 'Undo', 'Code…', 'Rename…', 'Delete…', 'Fonts', 'Colour'])
    assert.ok(editor.includes(`u"${word}"`), `the editor has "${word}"`);
  assert.match(editor, /kTilesPerRow = 6/);
  assert.match(editor, /base::Milliseconds\(250\)/, 'the zap picker is asked every 250 ms');
  assert.match(editor, /boost_\.font = boost_\.font == key \? std::string\(\) : key;/, 'choosing the chosen font again clears it');
});

test('the Boosts page has the pieces the owner asked for', () => {
  const page = crescent('boost_views.cc');
  assert.match(page, /u"Search Boosts…"/);
  assert.match(page, /u"New Boost"/);
  assert.match(page, /views::ToggleButton/);
  assert.match(page, /u"Rename…"/);
  assert.match(page, /u"Delete…"/);
  assert.match(page, /No Boosts match your search\./);
  assert.match(page, /No Boosts yet\./);
  assert.match(page, /GetFaviconImageForPageURL/);
  assert.match(page, /SetName\(std::u16string\(b\.enabled \? u"Turn off " : u"Turn on "\) \+ name\)/, 'the switch has an accessible name');
});

test('the zap picker script is valid JavaScript', () => {
  const policy = crescent('boost_policy.h');
  const start = policy.indexOf('inline std::string ZapStartScript');
  const end = policy.indexOf('inline std::string ZapPollScript');
  const pieces = [...policy.slice(start, end).matchAll(/R"JS\(([\s\S]*?)\)JS"/g)].map(match => match[1]);
  assert.equal(pieces.length, 2, 'the picker is a raw string, a number, a raw string');
  const script = `${pieces[0]}512${pieces[1]}("example.com")`;
  assert.doesNotThrow(() => new vm.Script(script, {filename: 'zap-start.js'}));
  assert.match(script, /location\.hostname!==host/);
  assert.match(script, /'Escape'/);
});
