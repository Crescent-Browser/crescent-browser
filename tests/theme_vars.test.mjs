// Copyright 2026 Crescent Authors. MIT License.
// Theme variables on Crescent's own pages (v0.2 step 6): theme_vars.js sets each variable the browser sends on :root, takes away one that stops coming, ignores
// anything that is not a --crescent-* name with a text value, and never takes another event from the page's own callback, whichever script loads first. And the
// wiring: the empty page links theme.css and theme_vars.js, takes its two colours from the page variables, and the browser serves, embeds and compiles each.
import assert from 'node:assert/strict';
import {readdirSync, readFileSync} from 'node:fs';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import test from 'node:test';
import vm from 'node:vm';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const crescent = resolve(root, 'chromium/crescent');
const read = name => readFileSync(resolve(crescent, name), 'utf8');
const script = read('theme_vars/theme_vars.js');

// A page: its :root, the messages it sent and the events it saw, with `cr` left as the page's own script would find it.
function page({send = true, before} = {}) {
  const style = new Map();
  const attributes = new Map();
  const events = [];
  const sent = [];
  const sandbox = {
    document: {
      documentElement: {
        style: {setProperty: (name, value) => style.set(name, value), removeProperty: name => style.delete(name)},
        setAttribute: (name, value) => attributes.set(name, value),
      },
      dispatchEvent: event => events.push(event),
    },
    CustomEvent: class { constructor(type, init) { this.type = type; this.detail = init.detail; } },
    Object, Set, Map, Array, RegExp, console,
  };
  sandbox.window = sandbox;
  if (send) sandbox.chrome = {send: (message, args) => sent.push([message, args])};
  const own = [];
  if (before) {
    sandbox.cr = {};
    sandbox.cr.webUIListenerCallback = (event, ...args) => own.push([event, ...args]);
  }
  vm.runInNewContext(script, sandbox);
  return {sandbox, style, attributes, events, sent, own};
}

const info = variables => ({version: 1, scheme: 'dark', variables});

test('it asks for the variables once, and sets what comes', () => {
  const p = page();
  assert.equal(JSON.stringify(p.sent), '[["crescentThemeReady",[]]]');
  p.sandbox.cr.webUIListenerCallback('crescent-theme-changed', info({'--crescent-accent': '#5b8fd6', '--crescent-panel-radius': '12px', '--crescent-theme': '"prism"'}));
  assert.equal(p.style.get('--crescent-accent'), '#5b8fd6');
  assert.equal(p.style.get('--crescent-panel-radius'), '12px');
  assert.equal(p.style.get('--crescent-theme'), '"prism"');
  assert.equal(p.attributes.get('data-crescent-scheme'), 'dark');
  assert.equal(p.sandbox.document.documentElement.style.colorScheme, 'dark', 'the page draws its controls in the scheme of its variables');
  assert.equal(p.events.length, 1);
  assert.equal(p.events[0].type, 'crescent-theme-changed');
  assert.equal(p.events[0].detail.variables['--crescent-accent'], '#5b8fd6');
});

test('a change replaces the values, and a variable that stops coming goes', () => {
  const p = page();
  const callback = p.sandbox.cr.webUIListenerCallback;
  callback('crescent-theme-changed', info({'--crescent-accent': '#111111', '--crescent-text': '#222222'}));
  callback('crescent-theme-changed', {version: 1, scheme: 'light', variables: {'--crescent-accent': '#333333'}});
  assert.equal(p.style.get('--crescent-accent'), '#333333');
  assert.ok(!p.style.has('--crescent-text'), 'a variable no longer sent is taken off :root');
  assert.equal(p.attributes.get('data-crescent-scheme'), 'light');
  assert.equal(p.sandbox.document.documentElement.style.colorScheme, 'light', 'and again when the look changes to light');
  callback('crescent-theme-changed', {version: 1, scheme: 'sepia', variables: {'--crescent-accent': '#444444'}});
  assert.equal(p.sandbox.document.documentElement.style.colorScheme, 'light', 'a scheme that is not dark or light changes nothing');
});

test('only --crescent-* names with text values are set', () => {
  const p = page();
  p.sandbox.cr.webUIListenerCallback('crescent-theme-changed', info({
    '--crescent-accent': '#abcdef', 'color': 'red', '--other': 'x', '--crescent-': 'x', '--crescent-A': 'x', '--crescent-a--b': 'x', '--crescent-n': 5,
    '--crescent-o': null, '--crescent-p': {}, '--crescent-q': ['x'], '--crescent-1': 'x', 'background': 'url(x)',
  }));
  assert.deepEqual([...p.style.keys()], ['--crescent-accent']);
  for (const bad of [null, undefined, 5, 'x', {}, {variables: null}, {variables: 'x'}, {variables: 5}]) {
    assert.doesNotThrow(() => p.sandbox.cr.webUIListenerCallback('crescent-theme-changed', bad));
  }
});

test('other events go to the page\'s own callback, set before or after', () => {
  const before = page({before: true});
  before.sandbox.cr.webUIListenerCallback('start-page-changed', {look: 1});
  before.sandbox.cr.webUIListenerCallback('crescent-theme-changed', info({'--crescent-accent': '#010203'}));
  assert.deepEqual(before.own.map(call => call[0]), ['start-page-changed', 'crescent-theme-changed']);
  assert.equal(before.style.get('--crescent-accent'), '#010203');

  const after = page();
  const own = [];
  after.sandbox.cr.webUIListenerCallback = (event, ...args) => own.push([event, ...args]);
  after.sandbox.cr.webUIListenerCallback('start-page-changed', {look: 2});
  after.sandbox.cr.webUIListenerCallback('crescent-theme-changed', info({'--crescent-accent': '#040506'}));
  assert.deepEqual(own[0], ['start-page-changed', {look: 2}]);
  assert.equal(own.length, 2);
  assert.equal(after.style.get('--crescent-accent'), '#040506');
});

test('a page with no message bridge does not fail', () => {
  assert.doesNotThrow(() => page({send: false}));
});

test('the empty page links the variables and draws its two colours from the page ones', () => {
  const html = read('start_page/start.html');
  const css = read('start_page/start.css');
  const js = read('start_page/start.js');
  assert.match(html, /<link rel="stylesheet" href="theme\.css">/);
  assert.ok(html.indexOf('theme.css') < html.indexOf('start.css'), 'theme.css comes first');
  assert.match(html, /<script src="theme_vars\.js"><\/script>/);
  assert.match(css, /--top:var\(--crescent-page-top,#0b0c12\)/);
  assert.match(css, /--bottom:var\(--crescent-page-bottom,#06070b\)/);
  assert.match(css, /prefers-color-scheme:light\)\{:root\{--top:var\(--crescent-page-top,#f4f3ef\);--bottom:var\(--crescent-page-bottom,#e9e8e3\)/);
  assert.match(css, /linear-gradient\(180deg,var\(--top\),var\(--bottom\)\)/);
  // Its own message no longer carries the colours onto :root: the variables do.
  assert.ok(!/setProperty\(`--\$\{name\}`/.test(js) && !/setProperty\('--top'/.test(js), 'start.js sets no colour of its own');
  // One scheme for the colours and for the page's controls: theme_vars.js sets both from the variables' message, and the legacy message of start.js sets neither.
  assert.ok(!/colorScheme|startPageReady|start-page-changed/.test(js), 'start.js sets no scheme and listens to no legacy message');
  assert.match(script, /root\.style\.colorScheme = info\.scheme;/);
  assert.match(script, /setAttribute\('data-crescent-scheme', info\.scheme\)/);
});

test('the browser serves theme.css, embeds theme_vars.js and compiles the handler', () => {
  const ui = read('start_page_ui.cc');
  assert.match(ui, /IsThemeVarsCssPath\(path\)/);
  assert.match(ui, /ThemeVarsFallbackCss\(\)/);
  assert.match(ui, /AddThemeVariablesHandler\(web_ui\)/);
  const build = read('BUILD.gn');
  assert.match(build, /action\("start_page_resources"\) \{[^}]*"theme_vars\/theme_vars\.js"/);
  assert.match(build, /"theme_vars_handler\.h"/);
  assert.match(build, /source_set\("theme_vars_policy"\) \{[^}]*"theme_vars_policy\.h"[^}]*":config_core"[^}]*":themes"/, 'the policy header has a target with the themes and the core');
  assert.match(build, /source_set\("sidebar_commands"\) \{[^}]*public_deps = \[[^\]]*":theme_vars_policy"/, 'browser_view reaches the policy header through sidebar_commands');
  assert.doesNotMatch(build.match(/source_set\("page_bar_public"\) \{[^}]*public = \[([^\]]*)\]/)[1], /theme_vars_policy\.h/, 'the policy header is not exported from a target that cannot reach its includes');
  assert.match(build, /executable\("theme_css_smoke"\)/);
  const patch = readFileSync(resolve(root, 'chromium/patches/0006-sidebar-and-window-views.patch'), 'utf8');
  assert.match(patch, /"\/\/crescent\/theme_vars_handler\.cc"/);
  const handler = read('theme_vars_handler.cc');
  assert.match(handler, /"crescent\/theme_vars_policy\.h"/);
  assert.match(read('theme_vars_handler.h'), /kThemeVarsReadyMessage\[\] = "crescentThemeReady"/);
  assert.match(read('theme_vars_handler.h'), /kThemeVarsChangedEvent\[\] = "crescent-theme-changed"/);
  // The page's script asks and listens for the same two names the handler uses.
  assert.ok(script.includes("'crescentThemeReady'") && script.includes("'crescent-theme-changed'"));
  const build_py = readFileSync(resolve(root, 'tools/build-chromium.py'), 'utf8');
  assert.match(build_py, /'theme_css_smoke'/);
});

// What a request for a file may get. A trusted page (chrome://version) can link another host's stylesheet, and the filter sees only the path: no look of a
// person is served at one. theme.css is the same text for everyone, made from nothing; the live values come only through the page's own handler.
test('theme.css is made from no Profile and no Space', () => {
  const ui = read('start_page_ui.cc');
  const branch = ui.slice(ui.indexOf('if (IsThemeVarsCssPath(path)) {'), ui.indexOf('if (const int size = MarkSize(path))'));
  assert.match(branch, /ThemeVarsFallbackCss\(\)/);
  assert.doesNotMatch(branch, /profile|Profile|Tokens|Space/, 'the branch passes nothing of the Profile');
  // Every file and picture the data source serves is the same for every Profile: the filter takes no Profile, and the favicon is the one fixed mark.
  const handle = ui.slice(ui.indexOf('void HandleRequest('), ui.indexOf('// --- What the page shows')).replace(/\/\/[^\n]*/g, '');
  assert.match(handle, /void HandleRequest\(const std::string& path, content::WebUIDataSource::GotDataCallback callback\)/);
  assert.doesNotMatch(handle, /rofile|ReadAppearanceMode|[Pp]refs|CurrentThemeTokens|SpaceThemeTokens/, 'a path serves nothing of a Profile');
  assert.match(handle, /BuildPrismMarkBitmap\(AppearanceMode::kSpectrum, size, SK_ColorTRANSPARENT\)/, 'the favicon is the one fixed mark');
  assert.match(ui, /base::BindRepeating\(&HandleRequest\)\)/, 'the handler is bound to nothing of a Profile');
  const header = read('theme_vars_handler.h');
  assert.match(header, /std::string ThemeVarsFallbackCss\(\);/);
  assert.doesNotMatch(header, /ThemeVarsCssFor/, 'no function serves a Profile\'s look as a file');
  const policy = read('theme_vars_policy.h');
  assert.match(policy, /inline std::string ThemeFallbackCss\(\) \{/);
  const fallback = policy.slice(policy.indexOf('inline std::string ThemeFallbackCss()'), policy.indexOf('// Whether a page that sent'));
  assert.doesNotMatch(fallback, /Profile|Space|prefs|Current|ShownLook/, 'the fallback reads nothing of a person');
  // Its page colours are the ones start.css has always had before the first message.
  const css = read('start_page/start.css');
  for (const [name, hex] of [['kFallbackDarkTop', '0b0c12'], ['kFallbackDarkBottom', '06070b'], ['kFallbackLightTop', 'f4f3ef'], ['kFallbackLightBottom', 'e9e8e3']]) {
    const pair = hex.match(/../g).map(h => '0x' + h.toUpperCase()).join(', ');
    assert.ok(policy.includes(`${name} = PrismRGB(${pair})`), name);
    assert.ok(css.includes(hex), name + ' is a colour of start.css');
  }
});

// A look changes for a page of another Space than the one in front, and the computer's appearance is the computer's.
test('a page hears of every look change of its own Space, and Auto follows the computer', () => {
  const apply = read('theme_apply.cc');
  const begin = apply.slice(apply.indexOf('void PreviewSpaceLook('), apply.indexOf('void EndSpaceLookPreview('));
  assert.match(begin, /Begin\(profile->GetPath\(\), space_id, owner, look\);[^]*?Notify\(profile->GetPath\(\), space_id\);[^]*?if \(!ThemePrefsRegistered/, 'the preview of a Space is told before anything can return');
  const end = apply.slice(apply.indexOf('void EndSpaceLookPreview('), apply.indexOf('// The theme as painted'));
  assert.match(end, /End\(profile_path, space_id, owner\)\) return;[^]*?Notify\(profile_path, space_id\);[^]*?if \(!apply\) return;/, 'the end of a preview is told with or without applying');
  const refresh = apply.slice(apply.indexOf('void RefreshIfTokensChanged('), apply.indexOf('if (shown == tokens) return;'));
  assert.match(refresh, /Notify\(profile->GetPath\(\), std::string\(\)\)/, 'told before the windows\' own tokens are compared');
  const top = apply.slice(apply.indexOf('void ApplyCrescentTheme('), apply.indexOf('bool ThemeShownForHooks('));
  assert.match(top, /ApplyShownLook\(profile\);\n(  \/\/[^\n]*\n)*  ShownLookCallbacks\(\)\.Notify\(profile->GetPath\(\), std::string\(\)\);\n\}/, 'every apply (a save) tells every Space, the last thing it does');
  // The handler skips a change of another Space and resends when its own is the one.
  const handler = read('theme_vars_handler.cc');
  assert.match(handler, /ThemeChangeAffects\(space, SpaceOfContents\(/);
  assert.match(handler, /SubscribeShownLookChanged\(base::BindRepeating\(&ThemeVariablesHandler::LookChanged/);
  assert.match(handler, /RegisterOsSettingsChangedCallback\(/);
  // Auto is resolved from the computer's own setting, never from what the shared theme service last showed.
  const code = apply.replace(/\/\/[^\n]*/g, '');
  assert.doesNotMatch(code, /BrowserUsesDarkColors/, 'no look is resolved from the theme service\'s scheme');
  assert.match(code, /OsSettingsProvider::Get\(\)\.PreferredColorScheme\(\) == ui::NativeTheme::PreferredColorScheme::kDark/);
  assert.equal((code.match(/ResolveThemeForDisplay\([^;]*SystemUsesDarkColors\(\)\)/g) || []).length, 6, 'every resolution takes the computer\'s appearance');
});

// A page with no tab of its own takes the Space of the window it says it belongs to.
test('a page that is no tab names its window', () => {
  const header = read('theme_vars_handler.h');
  assert.match(header, /ThemeTokens ThemeTokensForContents\(content::WebContents\* contents, BrowserWindowInterface\* owner = nullptr\);/);
  assert.match(header, /void AddThemeVariablesHandler\(content::WebUI\* web_ui, BrowserWindowInterface\* owner = nullptr\);/);
  assert.doesNotMatch(header, /#include "crescent\/themes\.h"/, 'the header names ThemeTokens by a forward declaration');
  assert.match(header, /struct ThemeTokens;/);
  const handler = read('theme_vars_handler.cc');
  assert.match(handler, /tab \? tab->GetBrowserWindowInterface\(\) : owner/);
  assert.match(handler, /tab \? SpaceForTab\(browser, tab\) : ActiveSpace\(browser\)/);
});

// The names are the lock's; the page's check is a shape, and every name the lock has fits it, the three of the command bar's line, which end in a digit, among them.
test('every name of the lock fits the page\'s name check', () => {
  const lock = readFileSync(resolve(root, 'native/core/config/theme_css_names.lock'), 'utf8')
    .split('\n').filter(line => line.startsWith('--crescent-')).map(line => line.split(' ')[0]);
  assert.equal(lock.length, 43);
  assert.deepEqual(lock.slice(-4), ['--crescent-bar-outline', '--crescent-bar-line-1', '--crescent-bar-line-2', '--crescent-bar-line-3'], 'names are only ever added at the end');
  const shape = script.match(/const NAME = (\/.*\/);/)[1];
  const name = new RegExp(shape.slice(1, -1));
  for (const each of lock) assert.match(each, name, each);
  for (const bad of ['--crescent-', '--crescent-A', '--crescent-1', '--crescent-a--b', '--crescent-a-', 'crescent-a', '--crescent-a;b', '--crescent-a b', '--other-a']) {
    assert.doesNotMatch(bad, name, bad);
  }
});

// The live smoke calls the tool as the tool is called: the data folder from the environment (the tool has no option for it) and --json after the verb.
test('the live smoke calls the crescent tool the way the tool is called', () => {
  const smoke = readFileSync(resolve(root, 'tools/chromium-theme-css-smoke.mjs'), 'utf8');
  assert.match(smoke, /exec\(cli, \[\.\.\.args, '--json'\], \{env: \{\.\.\.process\.env, CRESCENT_USER_DATA_DIR: path\}\}\)/);
  assert.ok(!smoke.includes("'--user-data-dir'"), 'the tool has no --user-data-dir option');
  assert.match(smoke, /exited ' \+ error\.code \+ ': ' \+ String\(error\.stderr/, 'a failed call says what the tool printed');
});

// The live smoke's targets: no two tabs share an address, a page is ready only with the browser's own variables on it, and the second run has two windows.
test('the live smoke finds each tab by an address of its own and waits for the browser\'s values', () => {
  const smoke = readFileSync(resolve(root, 'tools/chromium-theme-css-smoke.mjs'), 'utf8');
  assert.match(smoke, /const nextPlain = \(\) => plain \+ '\?n=' \+ \+\+tabNumber;/, 'each tab gets the next number');
  assert.match(smoke, /\], \[plain \+ '\?n=0'\]\);/, 'the first tab is n=0, not the address of any tab the run opens');
  assert.match(smoke, /crescent\('tabs', 'open', address,/, 'a tab is opened at its own address');
  assert.match(smoke, /find\(t => t\.url === address\)/, 'and found by it');
  assert.ok(!smoke.includes('t.url === plain'), 'no tab is found by the shared address');
  assert.ok(!smoke.includes('seen'), 'no list of tabs already seen');
  // Ready: every name set on :root by the browser (inline style, which the fixed stylesheet never sets) and the scheme only the browser's variables set.
  assert.match(smoke, /style\.getPropertyValue\(n\) !== ''/);
  assert.match(smoke, /state\.live === lock\.length && \['light', 'dark'\]\.includes\(state\.scheme\)/);
  assert.ok(!smoke.includes("'The page has no variables'"), 'a value of the stylesheet is not readiness');
  // The second run: Work's page in a second window, made through the tool, and the pages are checked to be in two windows.
  assert.match(smoke, /startPageIn\('Work', \{window: 'new'\}\)/);
  assert.match(smoke, /\['--window', window\]/);
  assert.match(smoke, /homeWindow !== workWindow/);
});

// The page's own gradient is what moves when no ink reads on both ends; the theme is never changed.
test('the page colours move a failing end of the gradient, not the theme', () => {
  const policy = read('theme_vars_policy.h');
  const colours = policy.slice(policy.indexOf('inline ThemePageColours ThemePageColoursFor('));
  assert.match(colours, /ThemeGradientForInk\(colours\.text, &colours\.top, &colours\.bottom\);/);
  assert.ok(colours.indexOf('ThemeGradientForInk(') < colours.indexOf('colours.dim = ThemePageInk('), 'the quieter text is judged on the moved gradient');
  const move = policy.slice(policy.indexOf('inline void ThemeGradientForInk('), policy.indexOf('// The colours a full page paints with'));
  assert.match(move, /Luminance\(ink\) > 0\.18 \? PrismRGB\(0x00, 0x00, 0x00\) : PrismRGB\(0xFF, 0xFF, 0xFF\)/, 'a light ink moves the end toward black');
  assert.match(move, /step < 64 && themecolor::Contrast\(ink, \*end\) < 4\.5; \+\+step\) \*end = themecolor::Mix\(\*end, far_side, 0\.05\)/, 'in small steps, until it reads');
  assert.ok(!/tokens\./.test(move), 'it reads no theme and writes none');
  const smoke = read('theme_css_smoke.cc');
  assert.match(smoke, /tokens_over\(0xFFFFFF, 0x000000,/, 'the white to black pair is checked');
  assert.match(smoke, /tokens_over\(0x6E6E6E, 0xB0B0B0,/, 'and a mid-grey pair');
});

// What a DevTools session and a hidden Space allow: a page is read through a session that is attached again when the navigation into the start page ended it, and
// only while its Space is shown.
test('the live smoke attaches again after the navigation and reads no page of a hidden Space', () => {
  const smoke = readFileSync(resolve(root, 'tools/chromium-theme-css-smoke.mjs'), 'utf8');
  assert.match(smoke, /includes\('Session with given id not found'\)\) throw error;\n\s+sessions\.delete\(id\);/, 'a lost session is dropped and attached again, once');
  assert.match(smoke, /onPage\(id, 'Runtime\.evaluate'/, 'evaluate goes through it');
  assert.match(smoke, /onPage\(target, 'Page\.navigate'/, 'and so does the navigation');
  assert.ok(!/send\('Runtime\.evaluate'|send\('Page\.navigate'/.test(smoke), 'nothing is sent on a cached session by hand');
  const runA = smoke.slice(smoke.indexOf("await run('afterglow'"), smoke.indexOf("await run('user-theme'"));
  assert.ok(!/read\(home\)/.test(runA.slice(runA.indexOf("startPageIn('Work')"))), 'Home\'s page is not read once Work is shown');
  assert.ok(!/\.mark\b/.test(runA), 'no "no reload" mark across a Space switch');
  assert.match(runA, /state\?\.visible && state\.live === lock\.length/, 'the switch is judged on the page that is shown');
  assert.match(runA, /--crescent-page-top'\], first\.values\['--crescent-page-top'\]/, 'by its page top');
  assert.match(runA, /state\?\.values\['--crescent-accent'\] === first\.values\['--crescent-accent'\]/, 'and its accent');
  const runB = smoke.slice(smoke.indexOf("await run('user-theme'"));
  assert.ok(!/crescent\('spaces', 'switch'/.test(runB), 'run B switches no Space, so neither page is one of a hidden Space');
});

// GN include paths of the headers the theme variables moved: one target owns each, and every target that owns a file that includes one reaches it through
// its deps (public_deps all the way: a header's own includes are the includer's too).
test('every file that includes a moved header has a path to the target that owns it', () => {
  const gn = read('BUILD.gn');
  const targets = new Map();
  for (const match of gn.matchAll(/^(\w+)\("([^"]+)"\) \{\n([^]*?)^\}/gm)) {
    const body = match[3];
    const list = key => [...body.matchAll(new RegExp(`(?:^|\\n)\\s*${key}\\s*\\+?=\\s*\\[([^\\]]*)\\]`, 'g'))].flatMap(m => [...m[1].matchAll(/"([^"]+)"/g)].map(s => s[1]));
    targets.set(match[2], {kind: match[1], files: [...list('sources'), ...list('public')], public_deps: list('public_deps').filter(d => d.startsWith(':')).map(d => d.slice(1)),
      deps: list('deps').filter(d => d.startsWith(':')).map(d => d.slice(1))});
  }
  const owners = new Map();
  for (const [name, target] of targets) for (const file of target.files) owners.set(file, [...(owners.get(file) || []), name]);
  const reaches = (from, to, seen = new Set()) => {
    if (from === to) return true;
    if (seen.has(from) || !targets.has(from)) return false;
    seen.add(from);
    return targets.get(from).public_deps.some(next => reaches(next, to, seen));
  };
  const hasPath = (from, to) => from === to || targets.get(from).deps.concat(targets.get(from).public_deps).some(next => reaches(next, to));
  const moved = {'url_display.h': 'url_display', 'start_page.h': 'start_page_core', 'start_page_urls.h': 'start_page_core', 'start_page_policy.h': 'start_page_policy', 'theme_vars_policy.h': 'theme_vars_policy'};
  for (const [header, owner] of Object.entries(moved)) {
    assert.deepEqual(owners.get(header), [owner], `${header} has one owner`);
    // A header that includes it, and the target that owns that header, must reach the owner.
    for (const file of readdirSync(crescent).filter(name => /\.(h|cc|mm)$/.test(name))) {
      if (file === header || !read(file).includes(`#include "crescent/${header}"`)) continue;
      for (const target of owners.get(file) || []) {
        assert.ok(hasPath(target, owner), `${target} owns ${file}, which includes ${header}, and has no path to ${owner}`);
      }
    }
  }
  // The policy header is not in a target that a page-bar or sidebar smoke gets for nothing but url_display.h.
  assert.ok(!targets.get('page_bar_public').files.includes('theme_vars_policy.h'));
  assert.ok(!reaches('url_display', 'themes') && !reaches('start_page_core', 'themes'), 'the small targets do not bring the themes with them');
});

// A tab given another Space changes no window's Space: the page hears of it from the one place every reassignment ends in, and from the registry of Spaces.
test('a tab given another Space, and a change of the registry, reach the pages', () => {
  const pins = read('window_pins.cc');
  const start = pins.indexOf('void NotifyPinChanged(');
  const notify = pins.slice(start, pins.indexOf('QueuePinReport(Notes(), PinNote', start));
  assert.match(notify, /if \(kind == PinChangeKind::kEdit\) NotifyTabSpacesMayHaveChanged\(profile->GetOriginalProfile\(\)->GetPath\(\)\);/);
  assert.ok(notify.indexOf('NotifyTabSpacesMayHaveChanged') < notify.indexOf('if (identity.empty()) return;'), 'told before a tab without an identity can return');
  const stash = readFileSync(resolve(root, 'chromium/patches/0004-pinned-stash-lifecycle.patch'), 'utf8');
  const set = stash.slice(stash.indexOf('+void SetTabSpace('), stash.indexOf('+bool CanReplaceSavedURL'));
  assert.match(set, /NotifyPinChanged\(contents, PinChangeKind::kEdit\)/, 'SetTabSpace still ends in the call the pages hear');
  assert.match(read('theme_apply.cc'), /void NotifyTabSpacesMayHaveChanged\(const base::FilePath& profile_path\) \{\n  ShownLookCallbacks\(\)\.Notify\(profile_path, std::string\(\)\);/);
  const handler = read('theme_vars_handler.cc');
  assert.match(handler, /registry_\.Add\(kWorkspaceRegistryPref, base::BindRepeating\(&ThemeVariablesHandler::Update/);
  assert.match(handler, /ThemeVariablesNeedSending\(sent_, now\)/);
});
