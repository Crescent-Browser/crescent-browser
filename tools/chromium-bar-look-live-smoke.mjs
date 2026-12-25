// The command bar's look, in an isolated packaged macOS development browser: each Space's own, a theme file's edge, and the Space theme editor.
// node tools/chromium-bar-look-live-smoke.mjs <packaged binary> [report]
//
// The painting itself is compared pixel by pixel in command_bar_look_smoke. Nothing pictures the browser's own views headless, so this run reads the look of the open bar
// from the Views debugger (the read-only property "Look" of CommandBarContents, crescent/command_bar_look.h), and the pixels from `crescent theme look`, whose drawing has
// the same painter. Each name below is a check; docs/implementation-status.md ("The command bar's look") lists them.
//   eachSpace           The bar opened in two Spaces with looks of their own shows each one's colours, border and line; the Space without a look shows the theme in use.
//   switchWhileOpen     The window shows another Space while the bar is open: the bar stays open and shows the new Space's look.
//   themeFileEdit       The theme in use gets a line in two colours all round, a radius and no outline: the open bar follows without being opened again.
//   drawing             `crescent theme look` of that theme: the line's first colour at the left edge of the bar, its last at the right one, both along the top and foot.
//   faintOutline        An outline too close to the sidebar's colour: config-status.json says why it is not used, and the bar has the rules' own.
//   editor              "Command bar" in the Space theme editor: Spectrum, All round and Accent are kept with the Space's look, and the next bar shows them.
//   saveAsTheme         Save as Theme writes those choices as keys of the new theme's file, the Space uses the new theme, and the next bar looks the same.
// Not reachable here: a private or Guest window's bar, how any of it looks to a person, Increase contrast and Reduce transparency (system settings), Linux.
//
// Rules of the run: the browser is always --headless=new, so no window is ever shown. HOME, the browser's data folder and the config folder are made new in a
// temporary folder for every run and removed at the end; no real Profile or default folder is read or written. The browser reaches this computer only
// (ONLY_LOCAL_HOSTS). Only the browser this run started is ended, also when the run gets SIGINT or SIGTERM.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {access, chmod, mkdir, mkdtemp, readFile, readdir, realpath, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
import {inflateSync} from 'node:zlib';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
assert.ok(process.argv[2], 'A packaged development browser binary is required');
const binary = resolve(process.argv[2]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-',
  resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
await access(resolve(contents, 'Frameworks/libbase.dylib'));
const cli = resolve(contents, 'MacOS/crescent');
const report = resolve(process.argv[3] || 'build/chromium-bar-look-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-bar-look-live-'));
const home = resolve(scratch, 'home');
const NAMES = ['eachSpace', 'switchWhileOpen', 'themeFileEdit', 'drawing', 'faintOutline', 'editor', 'saveAsTheme'];
const WAIT = 40000;

let browser = null;
let ending = null;
const cleanUp = () => ending ??= endAll();
async function endAll() {
  await browser?.stop().catch(() => {});
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}
// The browser is in a process group of its own, so a signal to this run does not reach it. Another signal does not end this run before the browser is ended.
for (const [signal, code] of [['SIGINT', 130], ['SIGTERM', 143]]) process.on(signal, () => cleanUp().finally(() => process.exit(code)));

async function waitFor(check, description, timeout = WAIT) {
  const end = Date.now() + timeout;
  let last;
  do {
    try {
      const result = await check();
      if (result) return result;
    } catch (error) { last = error.message; }
    await sleep(150);
  } while (Date.now() < end);
  throw new Error(description + (last ? ' (' + last + ')' : ''));
}
const text = path => readFile(path, 'utf8');

const childEnvironment = () => {
  const env = {...process.env, HOME: home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  return env;
};

// The theme in use, on rules whose bar has a plain outline and no line. The three Spaces' panels are three colours in light and in dark. "Plain" has no colour of its own:
// with one, the theme's colour tokens would not apply to it.
const HARBOR = 'name = "Harbor"\nbase = "afterglow"\n\n[tokens]\nframe = "#102030"\n';
const EDGED = HARBOR + 'bar_outline_width = 0\nbar_line = "colors"\nbar_line_colors = ["#ff0000", "#0000ff"]\nbar_line_width = 4\nbar_line_edge = "all"\nbar_radius = 4\nbar_selection = "edge"\n';
// Refused in light and in dark, whichever the system has.
const FAINT = HARBOR + '[tokens.dark]\nbar_outline = "#303030"\n[tokens.light]\nbar_outline = "#e8e8e8"\n';
const SPACES = [
  {name: 'Home', id: '00000000-0000-4000-8000-000000000001', color: '#3366cc', look: {theme: 'meridian'}},
  {name: 'Work', id: '00000000-0000-4000-8000-000000000002', color: '#cc6633',
    look: {theme: 'eclipse', bar_border: '#ffcc00', bar_line: 'colors', bar_line_color1: '#ff0000', bar_line_color2: '#0000ff', bar_line_edge: 'all'}},
  {name: 'Plain', id: '00000000-0000-4000-8000-000000000003'},
];
const path = resolve(scratch, 'data');
const config = resolve(scratch, 'config');
const harbor = resolve(config, 'themes/harbor/crescent.toml');
await mkdir(resolve(path, 'Default'), {recursive: true});
await mkdir(dirname(harbor), {recursive: true});
await mkdir(home, {recursive: true});
await chmod(config, 0o700);
await writeFile(harbor, HARBOR);
await writeFile(resolve(config, 'settings.toml'), '[scripts]\ncontrol = true\n');
await writeFile(resolve(path, 'Default/Preferences'), JSON.stringify({
  session: {restore_on_startup: 1},
  crescent: {theme: {id: 'harbor'}, workspace_registry: {version: 1, spaces: SPACES}},
}));
const storedLook = async name => JSON.parse(await text(resolve(path, 'Default/Preferences'))).crescent.workspace_registry.spaces.find(one => one.name === name)?.look;

// The tool asks the browser of this run's data folder.
async function crescent(...args) {
  try {
    const result = await exec(cli, [...args, '--json'], {env: {...childEnvironment(), CRESCENT_USER_DATA_DIR: path, CRESCENT_CONFIG_DIR: config}});
    return {code: 0, json: JSON.parse(result.stdout)};
  } catch (error) {
    let json = null;
    try { json = JSON.parse(error.stdout); } catch {}
    return {code: typeof error.code === 'number' ? error.code : -1, json, text: String(error.stderr || error.stdout || error.message).slice(-400)};
  }
}
async function does(...args) {
  const asked = await crescent(...args);
  assert.equal(asked.code, 0, args.join(' ') + ': ' + JSON.stringify(asked));
  return asked.json;
}

// The browser's own views, over the Views debugger. On macOS it lists the windows that were there when it was asked first, so each look at them is a connection of its own.
async function withViews(action) {
  const port = await waitFor(async () => {
    const value = (await text(resolve(path, 'UIDevToolsActivePort'))).trim();
    return /^\d+$/.test(value) && value;
  }, 'No loopback Views debugger');
  const ui = await connectCDP(`ws://127.0.0.1:${port}/0`);
  try {
    const all = [];
    const walk = (node, above) => {
      const attributes = node.attributes || [];
      const one = {id: node.nodeId, name: attributes[attributes.indexOf('class') + 1] || node.nodeName, above};
      all.push(one);
      for (const child of node.children || []) walk(child, [...above, one]);
    };
    walk((await ui.send('DOM.getDocument')).root, []);
    const property = async (id, name) => {
      const {matchedCSSRules = []} = await ui.send('CSS.getMatchedStylesForNode', {nodeId: id});
      for (const match of matchedCSSRules) {
        const found = match.rule.style.cssProperties.find(one => one.name === name);
        if (found) return found.value;
      }
      return '';
    };
    const isIn = (node, name) => node.above.some(one => one.name === name);
    const press = async id => {
      // A press on a view that has no size yet is none.
      for (let i = 0; i < 30 && !(Number(await property(id, 'Height')) > 0); ++i) await sleep(100);
      for (const type of ['mousePressed', 'mouseReleased'])
        await ui.send('DOM.dispatchMouseEvent', {nodeId: id, event: {type, x: 8, y: 8, button: 'left', wheelDirection: 'none'}});
    };
    return await action({ui, all, property, isIn, press});
  } finally { ui.close(); }
}
// The look of the open bar, or null with none open.
const barLook = () => withViews(async ({all, property}) => {
  const bars = all.filter(node => node.name === 'CommandBarContents');
  assert.ok(bars.length <= 1, 'more than one bar');
  return bars.length ? await property(bars[0].id, 'Look') : null;
});
async function openBar(space) {
  if (space) await does('spaces', 'switch', space);
  await does('commands', 'run', 'tab.new');
  return waitFor(barLook, 'The bar did not open' + (space ? ' in ' + space : ''));
}
async function closeBar() {
  await withViews(async ({ui, all}) => {
    const field = all.find(node => node.name === 'CommandBarField');
    // DomCode::ESCAPE and DomKey::ESCAPE from ui/events/keycodes/dom.
    if (field) await ui.send('DOM.dispatchKeyEvent', {nodeId: field.id, event: {type: 'keyPressed', flags: 0, keyCode: 27, code: 0x070029, key: (1 << 22) | 27, isChar: false}});
  });
  await waitFor(async () => await barLook() === null, 'The bar did not close');
}
// Presses the nth button with a text in a view, once it is there.
const pressButton = (label, inside, nth = 0) => waitFor(() => withViews(async views => {
  const found = [];
  for (const node of views.all)
    if (/Button$/.test(node.name) && views.isIn(node, inside) && await views.property(node.id, 'Text') === label) found.push(node);
  if (found.length <= nth) return false;
  await views.press(found[nth].id);
  return true;
}), `No button ${label} in ${inside}`);

// An 8-bit PNG without interlacing, as [width, height, pixel(x, y) -> "#rrggbb"].
function decodePng(bytes) {
  assert.equal(bytes.subarray(0, 8).toString('hex'), '89504e470d0a1a0a', 'not a PNG');
  const data = [];
  let width = 0, height = 0, channels = 0;
  for (let at = 8; at < bytes.length;) {
    const length = bytes.readUInt32BE(at);
    const type = bytes.toString('latin1', at + 4, at + 8);
    const body = bytes.subarray(at + 8, at + 8 + length);
    if (type === 'IHDR') {
      width = body.readUInt32BE(0);
      height = body.readUInt32BE(4);
      assert.equal(body[8], 8, 'the bit depth');
      channels = {2: 3, 6: 4}[body[9]];
      assert.ok(channels && body[12] === 0, 'the colour type');
    }
    if (type === 'IDAT') data.push(body);
    at += length + 12;
  }
  const raw = inflateSync(Buffer.concat(data));
  const stride = width * channels;
  const out = Buffer.alloc(stride * height);
  for (let y = 0; y < height; y++) {
    const filter = raw[y * (stride + 1)];
    for (let x = 0; x < stride; x++) {
      const a = x >= channels ? out[y * stride + x - channels] : 0;
      const b = y ? out[(y - 1) * stride + x] : 0;
      const c = y && x >= channels ? out[(y - 1) * stride + x - channels] : 0;
      const p = a + b - c;
      const [pa, pb, pc] = [Math.abs(p - a), Math.abs(p - b), Math.abs(p - c)];
      const guess = [0, a, b, (a + b) >> 1, pa <= pb && pa <= pc ? a : pb <= pc ? b : c][filter];
      out[y * stride + x] = (raw[y * (stride + 1) + 1 + x] + guess) & 255;
    }
  }
  return {width, height, pixel: (x, y) => '#' + out.subarray(y * stride + x * channels, y * stride + x * channels + 3).toString('hex')};
}

const results = {};
const failures = {};
async function check(name, body) {
  try {
    results[name] = (await body()) ?? true;
  } catch (error) { failures[name] = error.stack || error.message; }
}

try {
  browser = launchTestBrowser(binary, path, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config, '--enable-ui-devtools=0',
    '--enable-features=ui-debug-tools-enable-synthetic-events'], ['about:blank'], childEnvironment());
  await waitFor(async () => (await crescent('status')).code === 0, 'The browser does not answer');
  await sleep(3000);
  const looks = {};

  await check('eachSpace', async () => {
    for (const {name} of SPACES) {
      looks[name] = await openBar(name);
      await closeBar();
    }
    assert.match(looks.Work, /; outline #ffcc00\/255 1; line colors:#ff0000,#0000ff 1\.5 all; selection edge$/);
    assert.match(looks.Home, /; line none 1\.5 top; selection fill$/);
    assert.match(looks.Plain, /; line none 1\.5 top; selection fill$/);
    assert.equal(new Set(Object.values(looks).map(look => look.split(';')[0])).size, 3, 'the panels: ' + JSON.stringify(looks));
    return looks;
  });

  await check('switchWhileOpen', async () => {
    assert.equal(await openBar('Home'), looks.Home);
    await does('spaces', 'switch', 'Work');
    let after;
    await waitFor(async () => (after = await barLook()) === looks.Work, 'The open bar did not follow the switch').catch(error => { throw new Error(error.message + '; it has ' + after); });
    await sleep(1000);
    assert.equal(await barLook(), looks.Work, 'and it stays open');
    await closeBar();
  });

  await check('themeFileEdit', async () => {
    assert.equal(await openBar('Plain'), looks.Plain);
    await writeFile(harbor, EDGED);
    const edged = await waitFor(async () => {
      const look = await barLook();
      return look !== looks.Plain && look;
    }, 'The open bar did not follow the theme file');
    assert.match(edged, /; radius 4; outline \S+ 0; line colors:#ff0000,#0000ff 4 all; selection edge$/);
    await closeBar();
    return edged;
  });

  await check('drawing', async () => {
    const out = resolve(scratch, 'drawn');
    await mkdir(out);
    await crescent('theme', 'look', 'harbor', '--out', out);  // exit 1 where one of its contrast checks fails, with the pictures all the same
    const pictures = (await readdir(out)).filter(name => name.endsWith('.png'));
    assert.ok(pictures.length > 0, 'nothing was drawn');
    const near = (colour, want) => [1, 3, 5].every(at => Math.abs(parseInt(colour.slice(at, at + 2), 16) - parseInt(want.slice(at, at + 2), 16)) <= 6);
    for (const name of pictures) {
      const {pixel} = decodePng(await readFile(resolve(out, name)));
      // The bar is drawn at 340, 180, 520 wide and 252 high.
      const seen = {left: pixel(341, 306), right: pixel(858, 306), top: pixel(600, 181), foot: pixel(600, 430)};
      assert.ok(near(seen.left, '#ff0000') && near(seen.right, '#0000ff'), name + ': ' + JSON.stringify(seen));
      assert.ok(near(seen.top, '#800080') && near(seen.foot, '#800080'), name + ': ' + JSON.stringify(seen));
    }
    return pictures;
  });

  await check('faintOutline', async () => {
    await writeFile(harbor, FAINT);
    await waitFor(async () => (await text(resolve(path, 'config-status.json'))).includes('bar_outline stands out from the sidebar by only'), 'config-status.json does not give the reason');
    const faint = await openBar('Plain');
    assert.equal(faint, looks.Plain, "the rules' own outline");
    await closeBar();
    await writeFile(harbor, HARBOR);
    await waitFor(async () => !(await text(resolve(path, 'config-status.json'))).includes('bar_outline'), 'The reason stayed after the theme was mended');
    return true;
  });

  await check('editor', async () => {
    await does('spaces', 'switch', 'Home');
    await does('commands', 'run', 'archive.show');
    // The Library's rail, then the brush in the header of the Space's card.
    // The rail is there a moment before it has its place, and a press then is none: it is pressed again until the cards are there.
    let railPressed = 0;
    await waitFor(() => withViews(async ({all, property, press, isIn}) => {
      for (const node of all)
        if (node.name === 'LibraryTextButton' && isIn(node, 'SpaceCard') && await property(node.id, 'TooltipText') === 'Edit Theme') { await press(node.id); return true; }
      if (Date.now() - railPressed < 3000) return false;
      for (const label of all.filter(node => node.name === 'Label' && node.above.at(-1)?.name === 'LibraryNavButton'))
        if (await property(label.id, 'Text') === 'Spaces') { railPressed = Date.now(); await press(label.above.at(-1).id); }
      return false;
    }), 'No card with Edit Theme');
    await pressButton('Command bar', 'SpaceThemeEditorView');
    await pressButton('Spectrum', 'BarGroup');
    await pressButton('All round', 'BarGroup');
    await pressButton('Accent', 'BarGroup');  // the first is the border's
    const look = await waitFor(async () => {
      const stored = await storedLook('Home');
      return stored?.bar_line_edge && stored.bar_border && stored;
    }, 'The Space did not keep the choices');
    assert.deepEqual([look.theme, look.bar_border, look.bar_line, look.bar_line_edge], ['meridian', 'accent', 'spectrum', 'all']);
    return look;
  });

  await check('saveAsTheme', async () => {
    const before = await readdir(resolve(config, 'themes'));
    await pressButton('Save as Theme…', 'SpaceThemeEditorView');
    await sleep(1500);  // a dialog takes no press in its first half second
    await waitFor(() => withViews(async ({all, property, press}) => {
      for (const node of all)
        if (/Button$/.test(node.name) && await property(node.id, 'Text') === 'Save') { await press(node.id); return true; }
      return false;
    }), 'No Save in the dialog');
    const made = await waitFor(async () => (await readdir(resolve(config, 'themes'))).find(name => !before.includes(name)), 'No theme was written');
    const file = await waitFor(() => text(resolve(config, 'themes', made, 'crescent.toml')), 'The theme has no file');
    assert.match(file, /^bar_line = "spectrum"$/m);
    assert.match(file, /^bar_line_edge = "all"$/m);
    assert.match(file, /^bar_outline = "#[0-9a-f]{6}"$/m);
    await waitFor(async () => (await storedLook('Home'))?.theme === made, 'Home does not use the new theme');
    const looked = await openBar('Home');
    assert.match(looked, /; line spectrum 1\.5 all; selection fill$/);
    return {theme: made, look: looked};
  });
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  await cleanUp();
}

for (const name of NAMES) if (!(name in results) && !(name in failures)) failures[name] = 'did not run (an earlier step failed)';
const pass = Object.keys(failures).length === 0;
await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify({pass, ...(pass ? {} : {failures}), ...results}, null, 2));
if (pass) {
  console.log('BAR_LOOK_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  console.error('BAR_LOOK_LIVE_FAIL ' + JSON.stringify({failures}));
  process.exitCode = 1;
}
