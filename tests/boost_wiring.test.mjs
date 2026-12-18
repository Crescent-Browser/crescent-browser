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
  assert.match(engine, /profile->IsOffTheRecord\(\)\) return \{\};/);
  assert.match(engine, /SchemeIsHTTPOrHTTPS\(\)/);
  assert.match(engine, /GetContentsMimeType\(\)/, 'a PDF or other plugin document is not styled');
  assert.match(engine, /IsViewSourceMode\(\)/, 'view-source pages get no Boost');
  assert.match(engine, /Apply\(MainFrameIsLoaded\(\)\);/, 'scripts run for a page that has loaded when the helper attaches');
  assert.match(engine, /Apply\(MainFrameIsLoaded\(\) && !navigation->IsServedFromBackForwardCache\(\)\);/, 'scripts run for a prerendered page when it is activated, but not again for a page back from the back-forward cache');
  assert.match(engine, /ExecuteJavaScriptInIsolatedWorld\(/);
  assert.match(engine, /EligibleHost\(web_contents\(\), &frame\)/, 'one function decides which pages Boosts may act on');
  assert.match(engine, /frame->GetDocumentToken\(\) == document/, 'a script made for one document never runs in another');
});

test('the isolated world id is one ExecuteJavaScriptInIsolatedWorld accepts (it CHECKs id <= ISOLATED_WORLD_ID_MAX)', () => {
  // content/public/common/isolated_world_ids.h: GLOBAL = 0, CONTENT_END = 1, MAX = CONTENT_END + 10.
  const CONTENT_END = 1, MAX = CONTENT_END + 10;
  const header = read('chromium/patches/0008-browser-services-and-features.patch');
  assert.match(header, /\+  ISOLATED_WORLD_ID_CRESCENT_BOOSTS,/, 'the patch adds a named world to Chromium\'s list');
  // Chromium's enum as it is upstream (chrome/common/chrome_isolated_world_ids.h at the pinned revision), with ours added where the patch puts it.
  const names = ['TRANSLATE', 'INDIGO', 'CHROME_INTERNAL', 'AUTOFILL_CUSTOM_FORM_CONTROLS', 'ACTOR', 'CRESCENT_BOOSTS', 'APPLESCRIPT', 'EXTENSIONS'];
  const id = name => CONTENT_END + 1 + names.indexOf(name);
  assert.ok(id('CRESCENT_BOOSTS') > 0 && id('CRESCENT_BOOSTS') <= MAX, `the id (${id('CRESCENT_BOOSTS')}) is inside 1..${MAX}`);
  assert.ok(id('CRESCENT_BOOSTS') < id('EXTENSIONS'), 'below the extensions\' worlds');
  assert.equal(new Set(names.map(id)).size, names.length, 'no two worlds share an id');
  // The patch puts it before the macOS-only and extension entries, after Actor.
  assert.match(header, /ISOLATED_WORLD_ID_ACTOR,\n \n\+  \/\/ Crescent: Boosts' stylesheets and scripts \(crescent\/boost_engine\.h\)\.\n\+  ISOLATED_WORLD_ID_CRESCENT_BOOSTS,/);
  // The Android Java copy of the list (LINT.IfChange) is kept in step: the new id is after Actor and the two after it move up by one.
  assert.match(header, /\+    int ISOLATED_WORLD_ID_CRESCENT_BOOSTS = IsolatedWorldIds\.ISOLATED_WORLD_ID_CONTENT_END \+ 6;/);
  assert.match(header, /\+    int ISOLATED_WORLD_UNUSED_MAC = IsolatedWorldIds\.ISOLATED_WORLD_ID_CONTENT_END \+ 7;/);
  assert.match(header, /\+    int ISOLATED_WORLD_ID_UNUSED_EXTENSIONS = IsolatedWorldIds\.ISOLATED_WORLD_ID_CONTENT_END \+ 8;/);
  const engineHeader = crescent('boost_engine.h');
  assert.match(engineHeader, /kBoostWorldId = ISOLATED_WORLD_ID_CRESCENT_BOOSTS;/);
  assert.match(engineHeader, /static_assert\(kBoostWorldId <= content::ISOLATED_WORLD_ID_MAX/, 'the compiler checks the range');
  assert.ok(!/1 << 27/.test(engineHeader + crescent('boost_engine.cc')));
  // No other call in Crescent passes a literal world id.
  for (const file of readdirSync(resolve(root, 'chromium/crescent'))) {
    if (!file.endsWith('.cc')) continue;
    for (const call of crescent(file).matchAll(/ExecuteJavaScriptInIsolatedWorld\([^;]*?,\s*([^;)]*)\);/gs))
      assert.ok(/ISOLATED_WORLD_ID_|kBoostWorldId/.test(call[1]), `${file} passes a named world id`);
  }
});

test('the editor opens in a Peek with a panel, and its controls are all there', () => {
  assert.match(crescent('peek.h'), /bool OpenPeekWithPanel\(/);
  const editor = crescent('boost_editor.cc');
  for (const word of ['Reset', 'Tint', 'Invert', 'Off', 'Zap', 'Undo', 'Code…', 'Rename…', 'Delete…', 'Fonts', 'Colour'])
    assert.ok(editor.includes(`u"${word}"`), `the editor has "${word}"`);
  assert.match(editor, /kTilesPerRow = 6/);
  // Groups where only the current choice is lit (colour mode, fonts) go through Mark, which also settles a stale hover highlight; nothing sets the lit state directly.
  assert.match(editor, /Mark\(tint_, boost_\.color_mode == boost::ColorMode::kTint\);\n\s*Mark\(invert_, boost_\.color_mode == boost::ColorMode::kInvert\);\n\s*Mark\(off_, boost_\.color_mode == boost::ColorMode::kOff\);/);
  assert.equal((editor.match(/SetSelected\(/g) ?? []).length, 1, 'only Mark sets the lit state');
  assert.match(editor, /base::Milliseconds\(250\)/, 'the zap picker is asked every 250 ms');
  assert.match(editor, /b\.font = b\.font == key \? std::string\(\) : key;/, 'choosing the chosen font again clears it');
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
  assert.equal(pieces.length, 3, 'the picker is raw strings with the two limits between them');
  const script = `${pieces[0]}512${pieces[1]}64${pieces[2]}("example.com")`;
  assert.doesNotThrow(() => new vm.Script(script, {filename: 'zap-start.js'}));
  assert.match(script, /location\.hostname!==host/);
  assert.match(script, /'Escape'/);
  assert.ok(script.includes('e.isTrusted!==true'), 'the picker takes only events the person made');
});

test('the sidebar Create menu has no Easel item, and New Boost makes a Boost for the active page', () => {
  const folders = crescent('folder_views.cc');
  assert.ok(!/New Easel|kEasel/.test(folders), 'no Easel item');
  assert.match(folders, /case kBoost: return !crescent::HostForNewBoost\(window_\.get\(\)\)\.empty\(\)/);
  assert.match(folders, /command == kBoost\) \{ crescent::NewBoostForActivePage\(window\.get\(\)\)/);
});

test('the Boosts page follows the active tab and its committed URL', () => {
  const views = crescent('boost_views.cc');
  assert.match(views, /public TabStripModelObserver/);
  assert.match(views, /GetTabStripModel\(\)->AddObserver\(this\)/);
  assert.match(views, /OnTabChangedAt\([^)]*\) override \{ UpdateNewButton\(\)/);
});
