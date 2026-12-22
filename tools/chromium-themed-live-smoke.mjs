// Theme templates, in an isolated packaged macOS development browser: what a real Profile, a real theme file, a real hook and the real tool do with them.
// node tools/chromium-themed-live-smoke.mjs <packaged binary> [report]
//
// The checks that need no browser are in the core's crescent_config_themed test and in the themed_smoke executable (Chromium's real base, a real file system and a
// real config service). This run is what those cannot reach: the look comes from a real Profile's saved theme, a theme file edited on disk changes it, the
// config service's watcher and the two-second collection run in the browser, the `themed-written` hook is a real program, and `crescent theme render` asks the
// browser. Each name below is a check; the numbers are the live checks of docs/implementation-status.md ("Theme templates, the browser half").
//   rendersAtStartup            1. The browser starts with a theme of the person's own (Harbor, on Afterglow), one template of the person's and a target in
//                                  local/themed.toml. Within the wait, themed/out/ has the person's template and the two Crescent ships (colors.css, colors.json),
//                                  each with Harbor's name and the colours the window paints with; the target is the same bytes as its output; outputs are 0600;
//                                  config-status.json has a `themed` section that says each one was written.
//   themeEditRewrites           2. A colour of themes/harbor/crescent.toml is edited while the browser runs: the output and the target change to it, within the
//                                  collection time and a little more. No page, window or Settings click is involved: the saved look is what is followed.
//   hookSeesFilesInPlace        3. A hooks/themed-written program, run by the browser, was given the full path of each file written, outputs first and then the
//                                  target, and each of them held the new bytes at the moment the program read it.
//   handEditIsLeftAlone         4. The target is edited by hand and the theme edited again: the output follows, the target keeps the hand edit, and the status
//                                  says `left` with TARGET_CHANGED. The hook is told of the output only.
//   renderAsksTheBrowser        5. `crescent theme render --check` and `theme render`, through the control channel: a check writes nothing, a render writes
//                                  nothing more when nothing changed (modification time kept), the reply says the left target is not an error (exit 0), and a
//                                  template that is not there is exit 1.
//   refusalsAreReported         6. A target in a folder that is not there, one inside the config folder and one that is a link are refused with their reasons,
//                                  and nothing is made or written there; a target is made again once the person puts the folder in place.
//   followSpace                 7. With follow = "space" the look of the Space in front is followed (the Space has a look of its own); with "profile" it is not.
// Not reachable here: the Settings line, a Space switch by a click (check 7 reads the Space the window shows), a template that another app reads, and Windows.
//
// Rules of the run: the browser is always --headless=new, so no window is ever shown. HOME, the browser's data folder and the config folder are made new in a
// temporary folder for every run and removed at the end; no real Profile or default folder is read or written. The browser reaches this computer only
// (ONLY_LOCAL_HOSTS). Only browsers this run started are ended. Every path a target names is inside the temporary HOME.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {access, chmod, mkdir, mkdtemp, readFile, readdir, realpath, rm, stat, symlink, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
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
await access(resolve(contents, 'Resources/defaults/themed/colors.css.tpl'));
const cli = resolve(contents, 'MacOS/crescent');
const report = resolve(process.argv[3] || 'build/chromium-themed-live-result.json');
// The real path: the browser reports the folders it opened, and /var and /private/var are one folder.
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-themed-live-'));
const home = resolve(scratch, 'home');
const NAMES = ['rendersAtStartup', 'themeEditRewrites', 'hookSeesFilesInPlace', 'handEditIsLeftAlone', 'renderAsksTheBrowser', 'refusalsAreReported', 'followSpace'];
const WAIT = 40000;  // the collection is 2 seconds; the rest is a slow computer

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

// A Profile of this run: Harbor (a theme of the person's own, on Afterglow) is its theme, with a Space whose look is Afterglow's plain look. The config folder is
// 0700 and holds the template of the person's, the hook, and the target.
async function makeProfile(name) {
  const path = resolve(scratch, name);
  const config = resolve(scratch, name + '-config');
  await mkdir(resolve(path, 'Default'), {recursive: true});
  await mkdir(resolve(config, 'themes/harbor'), {recursive: true});
  await mkdir(resolve(config, 'themed'), {recursive: true});
  await mkdir(resolve(config, 'local'), {recursive: true});
  await mkdir(resolve(config, 'hooks'), {recursive: true});
  await mkdir(resolve(home, 'Notes'), {recursive: true});
  await chmod(config, 0o700);
  await writeFile(resolve(config, 'settings.toml'), '[scripts]\ncontrol = true\n');
  const profile = {name, path, config, dataFolder: resolve(path, 'Default'), out: resolve(config, 'themed/out'), target: resolve(home, 'Notes/crescent.txt'),
    hookLog: resolve(scratch, name + '-hook.log'), harbor: resolve(config, 'themes/harbor/crescent.toml'), targets: resolve(config, 'local/themed.toml')};
  await setHarbor(profile, '#102030');
  await writeFile(resolve(config, 'themed/live.txt.tpl'), 'name={{ name }} mode={{ mode }} frame={{ crescent_frame }}\n');
  await writeFile(profile.targets, '[target.notes]\ntemplate = "live.txt"\npath = "~/Notes/crescent.txt"\n');
  // The hook records, for each path it is given, what that file holds when the program reads it, and the number of arguments.
  const hook = resolve(config, 'hooks/themed-written');
  await writeFile(hook, `#!/bin/sh\nn=$#\nfor f in "$@"; do printf '%s|%s|%s\\n' "$n" "$f" "$(head -n 1 "$f" 2>/dev/null)" >> '${profile.hookLog}'; done\n`);
  await chmod(hook, 0o755);
  await writeFile(resolve(profile.dataFolder, 'Preferences'), JSON.stringify({
    session: {restore_on_startup: 1},
    crescent: {
      theme: {id: 'harbor'},
      workspace_registry: {version: 1, spaces: [{name: 'Home', id: '00000000-0000-4000-8000-000000000001', color: '#3366cc', look: {theme: 'afterglow'}}]},
    },
  }));
  return profile;
}
const setHarbor = (profile, frame) => writeFile(profile.harbor, `name = "Harbor"\nbase = "afterglow"\n\n[tokens]\nframe = "${frame}"\n`);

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
const status = async profile => JSON.parse(await text(resolve(profile.path, 'config-status.json'))).themed;
const hookLines = async profile => ((await textOrNull(profile.hookLog)) ?? '').split('\n').filter(Boolean).map(line => {
  const [count, file, first] = line.split('|');
  return {count: Number(count), file, first};
});
const modeOf = async path => (await stat(path)).mode & 0o777;
const frameOf = line => /frame=(#[0-9a-f]{6})/.exec(line ?? '')?.[1];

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

try {
  const profile = await makeProfile('main');
  const browser = await start(profile);
  try {
    await check('rendersAtStartup', async () => {
      const made = await waitFor(async () => {
        const [live, css, json, target] = await Promise.all(['live.txt', 'colors.css', 'colors.json'].map(n => textOrNull(resolve(profile.out, n))).concat(textOrNull(profile.target)));
        return live && css && json && target ? {live, css, json, target} : false;
      }, 'The outputs and the target were not written');
      assert.match(made.live, /^name=Harbor mode=(dark|light) frame=#102030\n$/, 'live.txt: ' + made.live);
      assert.ok(made.css.includes('--crescent-frame: #102030;'), 'colors.css has no frame: ' + made.css.slice(0, 200));
      assert.equal(JSON.parse(made.json).name, 'Harbor', 'colors.json is not valid JSON with the name');
      assert.equal(made.target, made.live, 'the target is the output');
      for (const name of ['live.txt', 'colors.css', 'colors.json']) assert.equal(await modeOf(resolve(profile.out, name)), 0o600, name + ' is not private');
      assert.deepEqual((await readdir(profile.out)).sort(), ['colors.css', 'colors.json', 'live.txt'], 'something else is in themed/out');
      const shown = await waitFor(async () => {
        const themed = await status(profile).catch(() => null);
        return themed?.templates?.length >= 3 && themed;
      }, 'config-status.json has no themed section');
      assert.deepEqual(shown.templates.map(t => t.output).sort(), ['colors.css', 'colors.json', 'live.txt']);
      // The section is what the last pass found: a pass that finds every file as it should be says `unchanged`, so a later no-op pass is no failure.
      assert.ok(shown.templates.every(t => t.ok && ['written', 'unchanged'].includes(t.state)), 'not all written: ' + JSON.stringify(shown.templates));
      assert.ok(shown.templates.find(t => t.output === 'colors.css').source === 'shipped' && shown.templates.find(t => t.output === 'live.txt').source === 'user');
      assert.ok(['written', 'unchanged'].includes(shown.targets[0].state), 'the target: ' + JSON.stringify(shown.targets[0]));
      assert.equal(shown.follow, 'profile');
      // Nothing else in the config folder was written by it.
      const names = (await readdir(profile.config)).sort();
      assert.ok(!names.includes('out'), 'a stray out/: ' + names);
      return {outputs: 3, target: 'written'};
    });

    await check('themeEditRewrites', async () => {
      const before = await text(resolve(profile.out, 'live.txt'));
      const edited = Date.now();
      await setHarbor(profile, '#445566');
      await waitFor(async () => frameOf(await textOrNull(resolve(profile.out, 'live.txt'))) === '#445566', 'The output did not follow the edited theme');
      await waitFor(async () => frameOf(await textOrNull(profile.target)) === '#445566', 'The target did not follow the edited theme');
      assert.notEqual(before, await text(resolve(profile.out, 'live.txt')));
      assert.ok((await text(resolve(profile.out, 'colors.css'))).includes('--crescent-frame: #445566;'), 'colors.css did not follow');
      return {secondsToFollow: (Date.now() - edited) / 1000};
    });

    await check('hookSeesFilesInPlace', async () => {
      const lines = await waitFor(async () => {
        const all = await hookLines(profile);
        return all.some(l => l.file === profile.target && frameOf(l.first) === '#445566') && all;
      }, 'The hook did not see the target with the new bytes');
      // The last run: outputs first (sorted by name), then the target, and every file held the new look when the program read it.
      const files = lines.slice(-4).map(l => l.file);
      assert.deepEqual(files, [resolve(profile.out, 'colors.css'), resolve(profile.out, 'colors.json'), resolve(profile.out, 'live.txt'), profile.target], 'the order or the paths: ' + files);
      assert.ok(lines.slice(-4).every(l => l.count === 4), 'the argument count: ' + JSON.stringify(lines.slice(-4)));
      assert.equal(frameOf(lines.at(-1).first), '#445566', 'the target held the old bytes when the hook read it');
      assert.equal(frameOf(lines.at(-2).first), '#445566', 'the output held the old bytes when the hook read it');
      return {args: 4};
    });

    await check('handEditIsLeftAlone', async () => {
      await writeFile(profile.target, 'my own edit\n');
      const hooksBefore = (await hookLines(profile)).length;
      await setHarbor(profile, '#778899');
      await waitFor(async () => frameOf(await textOrNull(resolve(profile.out, 'live.txt'))) === '#778899', 'The output did not follow');
      assert.equal(await text(profile.target), 'my own edit\n', 'the hand-edited target was written over');
      const shown = await waitFor(async () => {
        const themed = await status(profile);
        return themed.targets[0].state === 'left' && themed;
      }, 'The status does not say the target was left alone');
      assert.equal(shown.targets[0].reason, 'TARGET_CHANGED');
      const lines = (await hookLines(profile)).slice(hooksBefore);
      assert.ok(lines.length > 0 && lines.every(l => l.file !== profile.target), 'the hook was told of the target: ' + JSON.stringify(lines));
      return {left: true};
    });

    await check('renderAsksTheBrowser', async () => {
      const live = resolve(profile.out, 'live.txt');
      const mtime = (await stat(live)).mtimeMs;
      await sleep(1100);
      const checked = await crescent(profile, 'theme', 'render', '--check');
      assert.equal(checked.code, 0, 'theme render --check: ' + JSON.stringify(checked));
      assert.equal(checked.json.data.checked, true);
      assert.equal(checked.json.data.filesWritten, 0);
      const rendered = await crescent(profile, 'theme', 'render');
      assert.equal(rendered.code, 0, 'a left target is no failure: ' + JSON.stringify(rendered));
      assert.equal(rendered.json.data.filesWritten, 0, 'nothing changed, so nothing is written');
      assert.equal(rendered.json.data.targets[0].state, 'left');
      assert.equal((await stat(live)).mtimeMs, mtime, 'the output was written though nothing changed');
      const one = await crescent(profile, 'theme', 'render', 'live.txt');
      assert.equal(one.code, 0);
      assert.deepEqual(one.json.data.templates.map(t => t.output), ['live.txt']);
      const missing = await crescent(profile, 'theme', 'render', 'nothing.css');
      assert.equal(missing.code, 1, 'a template that is not there is exit 1: ' + JSON.stringify(missing));
      return {exit: [checked.code, rendered.code, one.code, missing.code]};
    });

    await check('refusalsAreReported', async () => {
      const inConfig = resolve(profile.config, 'settings.toml');
      const settings = await text(inConfig);
      await mkdir(resolve(scratch, 'elsewhere'), {recursive: true});
      await writeFile(resolve(scratch, 'elsewhere/real.txt'), 'real\n');
      await symlink(resolve(scratch, 'elsewhere/real.txt'), resolve(home, 'Notes/link.txt'));
      await writeFile(profile.targets, [
        '[target.notes]\ntemplate = "live.txt"\npath = "~/Notes/crescent.txt"\n',
        '[target.nofolder]\ntemplate = "live.txt"\npath = "~/Missing/crescent.txt"\n',
        '[target.inconfig]\ntemplate = "live.txt"\npath = "' + inConfig + '"\n',
        '[target.link]\ntemplate = "live.txt"\npath = "~/Notes/link.txt"\n'].join('\n'));
      const shown = await waitFor(async () => {
        const themed = await status(profile);
        return themed.targets.length === 4 && themed;
      }, 'The status does not list the four targets');
      const by = name => shown.targets.find(t => t.name === name);
      assert.equal(by('nofolder').reason, 'NO_PARENT');
      assert.equal(by('inconfig').reason, 'REFUSED_PATH');
      assert.equal(by('link').reason, 'TARGET_LINK');
      assert.equal(await text(inConfig), settings, 'a file of the config folder was written');
      assert.equal(await text(resolve(scratch, 'elsewhere/real.txt')), 'real\n', 'a link was written through');
      assert.ok(!(await exists(resolve(home, 'Missing'))), 'a folder was made');
      const asked = await crescent(profile, 'theme', 'render');
      assert.equal(asked.code, 1, 'refusals are exit 1: ' + JSON.stringify(asked));
      // The person makes the folder: the target is written at the next run.
      await mkdir(resolve(home, 'Missing'));
      const again = await crescent(profile, 'theme', 'render');
      assert.equal(again.json.data.targets.find(t => t.name === 'nofolder').state, 'written');
      assert.equal(frameOf(await text(resolve(home, 'Missing/crescent.txt'))), '#778899');
      return {refused: 3};
    });

    await check('followSpace', async () => {
      // Afterglow's plain look has no frame token: its frame is what the rules give, and Harbor's is #778899.
      await writeFile(profile.targets, '[themed]\nfollow = "space"\n\n[target.notes]\ntemplate = "live.txt"\npath = "~/Notes/crescent.txt"\n');
      await waitFor(async () => (await status(profile)).follow === 'space', 'The status does not say the Space is followed');
      const space = await waitFor(async () => {
        const line = await textOrNull(resolve(profile.out, 'live.txt'));
        return line && !line.includes('frame=#778899') && line;
      }, 'With follow = space the output still has the Profile\'s theme (the Space is read from the front visible normal window: a headless run that shows none cannot run this check)');
      assert.match(space, /^name=Afterglow /, 'the Space\'s look is Afterglow: ' + space);
      await writeFile(profile.targets, '[themed]\nfollow = "profile"\n');
      const profileLook = await waitFor(async () => (await textOrNull(resolve(profile.out, 'live.txt')))?.includes('name=Harbor') && await text(resolve(profile.out, 'live.txt')),
        'With follow = profile the output did not go back to the Profile\'s theme');
      assert.equal(frameOf(profileLook), '#778899');
      return {space: 'Afterglow', profile: 'Harbor'};
    });
  } finally {
    await quit(browser);
  }
} catch (error) {
  failures.harness = error.stack || error.message;
} finally {
  for (const browser of [...started]) await quit(browser).catch(() => {});
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}

const missing = NAMES.filter(name => !(name in results) && !(name in failures) && !(name in notRun));
for (const name of missing) failures[name] = 'did not run (an earlier step failed)';
const complete = NAMES.every(name => name in results);
await mkdir(dirname(report), {recursive: true});
if (Object.keys(failures).length === 0 && complete) {
  await writeFile(report, JSON.stringify({pass: true, ...results}, null, 2));
  console.log('THEMED_LIVE_PASS ' + JSON.stringify(Object.fromEntries(NAMES.map(name => [name, true]))));
} else {
  const failed = Object.keys(failures).length > 0;
  await writeFile(report, JSON.stringify({pass: false, failures, notRun, ...results}, null, 2));
  console.error((failed ? 'THEMED_LIVE_FAIL ' : 'THEMED_LIVE_INCOMPLETE ') + JSON.stringify({failures, notRun}));
  process.exitCode = failed ? 1 : 2;
}
