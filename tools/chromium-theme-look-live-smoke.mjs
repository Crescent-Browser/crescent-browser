// `crescent theme look`, in an isolated packaged macOS development browser: a theme drawn and checked without being used.
// node tools/chromium-theme-look-live-smoke.mjs <packaged binary> [report]
//
// The checks that need no browser are in the core's crescent_control and crescent_cli tests, and in the theme_smoke, user_themes_smoke and control_smoke
// executables. This run is what those cannot reach: the drawing itself (text included) by the real browser, which shows no window here, and that nothing else of
// the browser notices. Each name below is a check; docs/implementation-status.md ("Theme look") lists them.
//   goodTheme           Tide, a theme of the person's own that nobody uses: exit 0, a light and a dark picture of 960 by 600 in a private folder, each 0600. Neither is
//                       blank, the two differ, the theme's own frame colour is in both, and the sidebar's words are drawn (a font worked without a window).
//   badTheme            Dim, whose dark quiet words cannot be read: both pictures all the same, exit 1, and the failed check with its numbers and its mode.
//   oneMode             A theme on Lumen's rules gives a light picture only, and Eclipse, which comes with Crescent, a dark one only.
//   refusals            No such theme and a theme that does not load are exit 1 with a reason, and leave no folder; an odd name, a folder that is not there and a
//                       picture that is there already are exit 2, and what was there stays.
//   nothingChanged      After all of that: the theme in use, the Spaces, config-status.json, the rendered theme templates and the config folder are what they were, the
//                       theme-changed and themed-written hooks did not run, and no window opened.
//   brokenThemeInUse    The theme in use gets a mistake: the look says so, while the browser keeps the last good version. Mended, it is drawn again.
//   manyCalls           Six looks at once, again and again: each is drawn or answered `busy`, and `crescent status` still answers quickly in between.
//   quitMeanwhile       The browser quits while a theme is drawn: the tool ends with an exit code of its own and writes no half picture, and the next start has
//                       the same theme.
// Not reachable here: how the pictures look to a person, safe mode (the control channel is off there), Follow Omarchy, Linux.
//
// Rules of the run: the browser is always --headless=new, so no window is ever shown. HOME, the browser's data folder and the config folder are made new in a
// temporary folder for every run and removed at the end; no real Profile or default folder is read or written. The browser reaches this computer only
// (ONLY_LOCAL_HOSTS). Only browsers this run started are ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {access, chmod, mkdir, mkdtemp, readFile, readdir, realpath, rm, stat, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
import {inflateSync} from 'node:zlib';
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
const report = resolve(process.argv[3] || 'build/chromium-theme-look-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-theme-look-live-'));
const home = resolve(scratch, 'home');
const shots = resolve(scratch, 'shots');
const NAMES = ['goodTheme', 'badTheme', 'oneMode', 'refusals', 'nothingChanged', 'brokenThemeInUse', 'manyCalls', 'quitMeanwhile'];
const WAIT = 40000;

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
const textOrNull = path => readFile(path, 'utf8').catch(() => null);
const exists = path => access(path).then(() => true, () => false);

const childEnvironment = () => {
  const env = {...process.env, HOME: home};
  for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
  return env;
};

const THEMES = {
  // In use, so that "nothing changed" has a theme of the person's own to look at.
  harbor: 'name = "Harbor"\nbase = "afterglow"\n\n[tokens]\nframe = "#102030"\n',
  tide: 'name = "Tide"\nbase = "afterglow"\n\n[tokens.dark]\nframe = "#123456"\n[tokens.light]\nframe = "#abcdef"\n',
  dim: 'name = "Dim"\nbase = "afterglow"\n\n[tokens.dark]\ntext_dim = "#333333"\n',
  day: 'name = "Day"\nbase = "lumen"\n',
  broken: 'name = "Broken"\nrules = "lumen"\n[shades.a\n',
};
async function makeProfile(name) {
  const path = resolve(scratch, name);
  const config = resolve(scratch, name + '-config');
  await mkdir(resolve(path, 'Default'), {recursive: true});
  for (const id of Object.keys(THEMES)) {
    await mkdir(resolve(config, 'themes', id), {recursive: true});
    await writeFile(resolve(config, 'themes', id, 'crescent.toml'), THEMES[id]);
  }
  await mkdir(resolve(config, 'hooks'), {recursive: true});
  await mkdir(home, {recursive: true});
  await mkdir(shots, {recursive: true});
  await chmod(config, 0o700);
  await writeFile(resolve(config, 'settings.toml'), '[scripts]\ncontrol = true\n');
  const profile = {name, path, config, dataFolder: resolve(path, 'Default'), hookLog: resolve(scratch, name + '-hook.log'), harbor: resolve(config, 'themes/harbor/crescent.toml')};
  for (const hook of ['theme-changed', 'themed-written']) {
    await writeFile(resolve(config, 'hooks', hook), `#!/bin/sh\necho '${hook}' >> '${profile.hookLog}'\n`);
    await chmod(resolve(config, 'hooks', hook), 0o755);
  }
  await writeFile(resolve(profile.dataFolder, 'Preferences'), JSON.stringify({
    session: {restore_on_startup: 1},
    crescent: {
      theme: {id: 'harbor'},
      workspace_registry: {version: 1, spaces: [{name: 'Home', id: '00000000-0000-4000-8000-000000000001', color: '#3366cc', look: {theme: 'meridian'}}]},
    },
  }));
  return profile;
}

const started = new Set();
async function start(profile) {
  const child = launchTestBrowser(binary, profile.path, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + profile.config],
    ['about:blank'], childEnvironment());
  const browser = {child, profile};
  started.add(browser);
  return browser;
}
async function quit(browser) {
  await browser.child.stop();
  started.delete(browser);
}

// The tool asks the browser of this run's data folder.
async function crescent(profile, ...args) {
  try {
    const result = await exec(cli, [...args, '--json'], {env: {...childEnvironment(), CRESCENT_USER_DATA_DIR: profile.path, CRESCENT_CONFIG_DIR: profile.config}});
    return {code: 0, json: JSON.parse(result.stdout)};
  } catch (error) {
    let json = null;
    try { json = JSON.parse(error.stdout); } catch {}
    return {code: typeof error.code === 'number' ? error.code : -1, json, text: String(error.stderr || error.stdout || error.message).slice(-400)};
  }
}
// Without --out the tool makes its folders in the system's own folder for this user, which no variable moves. Those of this run are removed at its end.
const systemTemp = (await exec('getconf', ['DARWIN_USER_TEMP_DIR'])).stdout.trim();
const madeFolders = new Set();
async function look(profile, ...args) {
  const asked = await crescent(profile, 'theme', 'look', ...args);
  const folder = asked.json?.data?.pictures?.[0] && dirname(asked.json.data.pictures[0].path);
  if (folder && !args.includes('--out') && /\/crescent-theme-look-[A-Za-z0-9]{6}$/.test(folder)) madeFolders.add(folder);
  return asked;
}
const newFolder = async name => {
  const path = resolve(shots, name);
  await mkdir(path);
  return path;
};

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
// How many pixels of a rectangle are brighter or darker than its commonest one by more than a little: words on a plain or slowly changing surface.
function inkIn(picture, left, top, width, height) {
  const light = colour => [1, 3, 5].reduce((sum, at) => sum + parseInt(colour.slice(at, at + 2), 16), 0) / 3;
  const all = [];
  for (let y = top; y < top + height; y++) for (let x = left; x < left + width; x++) all.push(light(picture.pixel(x, y)));
  const middle = [...all].sort((a, b) => a - b)[all.length >> 1];
  return all.filter(one => Math.abs(one - middle) > 40).length;
}
async function picture(path) {
  assert.equal((await stat(path)).mode & 0o777, 0o600, path + ' is not private');
  const bytes = await readFile(path);
  assert.ok(bytes.length < 2 * 1024 * 1024, 'the picture is too large');
  const read = decodePng(bytes);
  assert.deepEqual([read.width, read.height], [960, 600]);
  return {...read, bytes};
}

// What a look must leave alone.
async function snapshotOf(profile) {
  const preferences = JSON.parse(await text(resolve(profile.dataFolder, 'Preferences')));
  const files = {};
  for (const entry of await readdir(profile.config, {recursive: true, withFileTypes: true})) {
    if (!entry.isFile()) continue;
    const path = resolve(entry.parentPath, entry.name);
    files[path.slice(profile.config.length)] = [(await stat(path)).mtimeMs, await text(path)];
  }
  return {theme: preferences.crescent.theme, spaces: preferences.crescent.workspace_registry?.spaces, files, status: await text(resolve(profile.path, 'config-status.json')),
    hooks: await textOrNull(profile.hookLog)};
}
const temporaries = async () => (await readdir(systemTemp)).filter(name => /^crescent-theme-look-[A-Za-z0-9]{6}$/.test(name));

const results = {};
const failures = {};
const notRun = {};
class NotRun extends Error {}
async function check(name, body) {
  try {
    results[name] = (await body()) ?? true;
  } catch (error) {
    if (error instanceof NotRun) notRun[name] = error.message;
    else failures[name] = error.stack || error.message;
  }
}

let profile;
try {
  profile = await makeProfile('main');
  let browser = await start(profile);
  try {
    await waitFor(async () => (await crescent(profile, 'status')).code === 0, 'The browser does not answer');
    // The theme templates are written once at startup, and Preferences soon after.
    await waitFor(() => exists(resolve(profile.config, 'themed/out/colors.css')), 'The theme templates were not rendered');
    await sleep(12000);
    const before = await snapshotOf(profile);
    assert.equal(before.theme.id, 'harbor');
    before.tabs = (await crescent(profile, 'tabs', 'list')).json.data.tabs.length;

    await check('goodTheme', async () => {
      const asked = await look(profile, 'tide');
      assert.equal(asked.code, 0, 'theme look: ' + JSON.stringify(asked));
      const data = asked.json.data;
      assert.equal(data.passed, true);
      assert.ok(data.checks.length >= 30 && data.checks.every(one => one.passed), JSON.stringify(data.checks));
      assert.deepEqual(data.pictures.map(one => one.mode), ['light', 'dark']);
      assert.equal((await stat(dirname(data.pictures[0].path))).mode & 0o777, 0o700, 'the folder is not private');
      const [light, dark] = await Promise.all(data.pictures.map(one => picture(one.path)));
      assert.ok(!light.bytes.equals(dark.bytes), 'the two pictures are the same');
      // The margin right of the page is the frame.
      assert.equal(light.pixel(957, 300), '#abcdef', 'the light frame');
      assert.equal(dark.pixel(957, 300), '#123456', 'the dark frame');
      const ink = {};
      for (const [mode, one] of [['light', light], ['dark', dark]]) {
        // "A tab", "The selected tab", the page bar's address, "What was typed" and "A pop-up".
        ink[mode] = [inkIn(one, 44, 122, 100, 28), inkIn(one, 44, 194, 120, 28), inkIn(one, 260, 14, 90, 30), inkIn(one, 364, 196, 120, 32), inkIn(one, 380, 466, 70, 20)];
        assert.ok(ink[mode].every(count => count > 30), mode + ': words are missing: ' + ink[mode]);
      }
      return {bytes: [light.bytes.length, dark.bytes.length], checks: data.checks.length, ink};
    });

    await check('badTheme', async () => {
      const out = await newFolder('dim');
      const asked = await look(profile, 'dim', '--out', out);
      assert.equal(asked.code, 1, 'a failed check is exit 1: ' + JSON.stringify(asked));
      assert.equal(asked.json.success, true);
      assert.equal(asked.json.data.passed, false);
      const failed = asked.json.data.checks.filter(one => !one.passed);
      assert.deepEqual(failed.map(one => [one.name, one.mode, one.needed]), [['dim text on sidebar', 'dark', '3.0']]);
      assert.ok(Number(failed[0].ratio) < 3, 'the ratio: ' + failed[0].ratio);
      assert.deepEqual((await readdir(out)).sort(), ['dim-dark.png', 'dim-light.png']);
      await Promise.all(['dim-light.png', 'dim-dark.png'].map(name => picture(resolve(out, name))));
      return {ratio: failed[0].ratio};
    });

    await check('oneMode', async () => {
      const out = await newFolder('one');
      assert.equal((await look(profile, 'day', '--out', out)).code, 0);
      const eclipse = await look(profile, 'eclipse', '--out', out);
      assert.equal(eclipse.code, 0, JSON.stringify(eclipse));
      assert.deepEqual((await readdir(out)).sort(), ['day-light.png', 'eclipse-dark.png']);
      return true;
    });

    await check('refusals', async () => {
      const made = (await temporaries()).length;
      const none = await look(profile, 'nothing-here');
      assert.deepEqual([none.code, none.json.code], [1, 'not_found'], JSON.stringify(none));
      const broken = await look(profile, 'broken');
      assert.deepEqual([broken.code, broken.json.code], [1, 'malformed_value'], JSON.stringify(broken));
      assert.match(broken.json.error, /line 3/);
      for (const odd of ['../harbor', 'Harbor', 'har bor', 'häfen', '.']) assert.equal((await look(profile, odd)).code, 2, 'an odd name: ' + odd);
      assert.equal((await look(profile, 'tide', '--out', resolve(shots, 'nowhere'))).code, 2, 'a folder that is not there');
      const taken = await newFolder('taken');
      await writeFile(resolve(taken, 'tide-dark.png'), 'mine');
      assert.equal((await look(profile, 'tide', '--out', taken)).code, 2, 'a picture that is there');
      assert.deepEqual(await readdir(taken), ['tide-dark.png']);
      assert.equal(await text(resolve(taken, 'tide-dark.png')), 'mine');
      assert.equal((await temporaries()).length, made, 'a refused look left a folder');
      return true;
    });

    await check('nothingChanged', async () => {
      await sleep(12000);  // longer than Preferences and the theme templates' collection take
      const after = await snapshotOf(profile);
      assert.deepEqual(after.theme, before.theme, 'the theme in use');
      assert.deepEqual(after.spaces, before.spaces, 'the Spaces');
      assert.deepEqual(after.files, before.files, 'the config folder');
      assert.equal(after.status, before.status, 'config-status.json');
      assert.equal(after.hooks, before.hooks, 'a hook ran');
      const tabs = await crescent(profile, 'tabs', 'list');
      assert.equal(tabs.code, 0, JSON.stringify(tabs));
      assert.equal(new Set(tabs.json.data.tabs.map(tab => tab.window)).size, 1, 'a window opened');
      assert.equal(tabs.json.data.tabs.length, before.tabs, 'a tab opened');
      return {files: Object.keys(after.files).length};
    });

    await check('brokenThemeInUse', async () => {
      await writeFile(profile.harbor, THEMES.harbor + '[shades.a\n');
      const broken = await look(profile, 'harbor');
      assert.deepEqual([broken.code, broken.json.code], [1, 'malformed_value'], JSON.stringify(broken));
      const css = resolve(profile.config, 'themed/out/colors.css');
      await sleep(4000);
      assert.ok((await text(css)).includes('#102030'), 'the theme in use lost its colours');
      await writeFile(profile.harbor, THEMES.harbor);
      const mended = await look(profile, 'harbor');
      assert.ok(mended.json?.success, 'a theme that was just mended: ' + JSON.stringify(mended));
      const dark = await picture(mended.json.data.pictures.find(one => one.mode === 'dark').path);
      assert.equal(dark.pixel(957, 300), '#102030');
      return true;
    });

    await check('manyCalls', async () => {
      const seen = {drawn: 0, busy: 0};
      const slowest = [];
      for (let round = 0; round < 4; round++) {
        const looks = Array.from({length: 6}, () => look(profile, 'tide'));
        const began = Date.now();
        assert.equal((await crescent(profile, 'status')).code, 0, 'the browser does not answer while themes are drawn');
        slowest.push(Date.now() - began);
        for (const one of await Promise.all(looks)) {
          if (one.code === 0) seen.drawn++;
          else if (one.code === 1 && one.json?.code === 'busy') seen.busy++;
          else assert.fail('neither drawn nor busy: ' + JSON.stringify(one));
        }
      }
      assert.ok(seen.drawn >= 4 && Math.max(...slowest) < 3000, JSON.stringify({seen, slowest}));
      return {...seen, slowestStatusMs: Math.max(...slowest)};
    });

    await check('quitMeanwhile', async () => {
      const out = await newFolder('quit');
      const asked = look(profile, 'tide', '--out', out);
      await sleep(30);
      await quit(browser);
      const ended = await asked;
      assert.ok([0, 1, 3].includes(ended.code), 'the tool: ' + JSON.stringify(ended));
      const files = await readdir(out);
      assert.equal(files.length, ended.code === 0 ? 2 : 0, 'half a look: ' + files);
      browser = await start(profile);
      await waitFor(async () => (await crescent(profile, 'status')).code === 0, 'The browser does not start again');
      assert.equal(JSON.parse(await text(resolve(profile.dataFolder, 'Preferences'))).crescent.theme.id, 'harbor');
      return {exit: ended.code};
    });
  } finally {
    await quit(browser);
  }
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  for (const browser of [...started]) await quit(browser).catch(() => {});
  for (const folder of madeFolders) await rm(folder, {recursive: true, force: true}).catch(() => {});
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

const missing = NAMES.filter(name => !(name in results) && !(name in failures) && !(name in notRun));
for (const name of missing) failures[name] = 'did not run (an earlier step failed)';
const complete = NAMES.every(name => name in results);
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0 && complete) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('THEME_LOOK_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  const failed = Object.keys(failures).length > 0;
  await writeFile(report, JSON.stringify({pass: false, failures, notRun, ...results}, null, 2));
  console.error((failed ? 'THEME_LOOK_LIVE_FAIL ' : 'THEME_LOOK_LIVE_INCOMPLETE ') + JSON.stringify({failures, notRun}));
  process.exitCode = failed ? 1 : 2;
}
