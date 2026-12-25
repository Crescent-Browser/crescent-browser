// The person's own programs in the sidebar's widgets ([widget.<id>] of layout.toml with `exec`), in an isolated packaged macOS development browser.
// node tools/chromium-script-widgets-live-smoke.mjs <packaged binary> [report]
//
// When a program is due and what its line says are tested in the core (crescent_config_script_widgets), and what the browser does with it in script_widgets_smoke. This run is
// what those cannot reach: the sidebar's own views, read over the Views debugger, and a click on one.
//
//   nothingWhileOff          with Run my programs off no program runs and there is no line; config-status.json says why.
//   theLineAppears           with it on, the first line of what the program prints is a line of the sidebar, in the order of layout.toml, and each program ran once.
//   aClickOpensItsPage       a click on the line opens the page of `on_click` in a tab.
//   theNextRunChangesIt      the program says something else at its next run, and so does the line.
//   aFailureMarksIt          the program ends with 3: the text stays, and the tooltip says why it is not up to date.
//   anEntryThatGoes          with its table gone from layout.toml the line goes and the program runs no more.
//   aRunIsEnded              the table goes while its program runs: the program is told to end, and nothing it started is left.
//   nothingIsKept            nothing that a program printed is in a file of the data folder's status or of the config folder.
//   aQuitEndsIt              the browser quits while a program runs: nothing of the program is left.
//
// Rules of the run: the browser is always --headless=new, so no window is ever shown. HOME, the browser's data folder and the config folder are made new in a temporary
// folder for the run and removed at the end; no real Profile or default folder is read or written. The browser reaches this computer only (ONLY_LOCAL_HOSTS). The only programs
// are three scripts of this run, which read and write that folder alone. The browsers this run started are ended, and so are its scripts, each of which is in a process group
// of its own, also when the run fails or is stopped (SIGINT, SIGTERM, and once more while it cleans up). The interval is the shortest there is, 30 seconds, so the run takes
// about three minutes.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {chmod, mkdir, mkdtemp, readFile, readdir, realpath, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {promisify} from 'node:util';
import {connectCDP} from './chromium-cdp-client.mjs';
import {launchTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
assert.ok(process.argv[2], 'A packaged development browser binary is required');
const binary = resolve(process.argv[2]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
const report = resolve(process.argv[3] || 'build/chromium-script-widgets-live-result.json');
const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-script-widgets-'));
const home = resolve(scratch, 'home'), data = resolve(scratch, 'data'), config = resolve(scratch, 'config'), say = resolve(scratch, 'say');
for (const path of [home, resolve(data, 'Default'), resolve(config, 'scripts'), say]) await mkdir(path, {recursive: true});

const server = createServer((request, response) => response.writeHead(200, {'content-type': 'text/html'}).end('<!doctype html><title>widget</title>'));
await new Promise(r => server.listen(0, '127.0.0.1', r));
const page = `http://127.0.0.1:${server.address().port}/from-the-widget`;

// Each program notes that it ran, prints what say/<name> holds, and ends with the code in say/<name>.code.
for (const name of ['prs', 'disk']) {
  const path = resolve(config, 'scripts', name);
  await writeFile(path, `#!/bin/sh\necho ran >> "${say}/${name}.runs"\ncat "${say}/${name}"\nexit "$(cat "${say}/${name}.code")"\n`);
  await chmod(path, 0o755);
}
// This one runs on, with a process of its own beside it. It says when it is told to end. Both have the scripts folder in their arguments, which is how what is left is found.
const scripts = resolve(config, 'scripts') + '/';
await writeFile(scripts + 'slow', `#!/bin/sh\ntrap 'echo told >> "${say}/slow.told"; exit 0' TERM\n/bin/sh -c ': ${scripts}; sleep 299; :' &\necho ran >> "${say}/slow.runs"\nwait\n`);
await chmod(scripts + 'slow', 0o755);
const SLOW = '[widget.slow]\nslot = "sidebar.top"\nexec = ["scripts/slow"]\ninterval = "1h"\norder = 3\n';
// The process groups of this run's scripts that have not ended.
const programGroups = async () => [...new Set((await exec('ps', ['-axww', '-o', 'pgid=,args='])).stdout.split('\n').filter(line => line.includes(scripts)).map(line => parseInt(line)))];
async function endPrograms() {
  for (const end = Date.now() + 3000; Date.now() < end; await sleep(100)) {
    const groups = await programGroups();
    if (!groups.length) return;
    for (const group of groups) try { process.kill(-group, 'SIGKILL'); } catch {}
  }
}
const says = async (name, text, code = 0) => {
  await writeFile(resolve(say, name + '.code'), String(code));  // first, so that a run in between never gives the text of a failure as a good one
  await writeFile(resolve(say, name), text);
};
const runs = async name => (await readFile(resolve(say, name + '.runs'), 'utf8').catch(() => '')).split('\n').filter(Boolean).length;
await says('prs', 'zebra 3 open\nthe second line\n');
await says('disk', JSON.stringify({text: 'zebra 40 GB', tooltip: 'free on this disk', class: 'ok'}));
const DISK = '[widget.disk]\nslot = "sidebar.top"\nexec = ["scripts/disk"]\ninterval = "1h"\norder = 1\n';
const PRS = `[widget.prs]\nslot = "sidebar.top"\ntitle = "Pull requests"\nexec = ["scripts/prs"]\ninterval = "30s"\non_click = "${page}"\norder = 2\n`;
await writeFile(resolve(config, 'layout.toml'), PRS + DISK);

async function waitFor(check, description, timeout = 30000) {
  const end = Date.now() + timeout;
  let last = '';
  do {
    try {
      const result = await check();
      if (result) return result;
    } catch (error) { last = error.message; }
    await sleep(200);
  } while (Date.now() < end);
  throw new Error(description + (last ? ' (' + last + ')' : ''));
}
const statusText = () => readFile(resolve(data, 'config-status.json'), 'utf8');
const program = async id => (JSON.parse(await statusText()).programs || []).find(entry => entry.kind === 'widget' && entry.id === id);

const environment = {...process.env, HOME: home};
for (const name of Object.keys(environment)) if (name.startsWith('CRESCENT_')) delete environment[name];
const running = new Set(), open = new Set();
let ending = null;  // the clean-up, once it has begun
function start() {
  if (ending) throw new Error('the run was stopped');
  const browser = launchTestBrowser(binary, data, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config, '--enable-ui-devtools=0',
    '--enable-features=ui-debug-tools-enable-synthetic-events'], ['about:blank'], environment);
  running.add(browser);
  return browser;
}
async function stop(browser) {
  if (running.delete(browser)) await browser.stop().catch(() => {});
  for (const file of ['DevToolsActivePort', 'UIDevToolsActivePort']) await rm(resolve(data, file), {force: true});
}
const connect = async endpoint => {
  const cdp = await connectCDP(endpoint);
  open.add(cdp);
  return cdp;
};
const close = cdp => { open.delete(cdp); try { cdp.close(); } catch {} };
const cleanUp = () => ending ??= (async () => {
  for (const cdp of [...open]) close(cdp);
  for (const browser of [...running]) await stop(browser);
  await endPrograms().catch(() => {});  // after the browser, which could start another
  server.closeAllConnections();
  server.close();
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
})();
// The browser and the scripts are in process groups of their own, so a signal to this run does not reach them. A second signal waits for the same clean-up.
for (const [signal, code] of [['SIGINT', 130], ['SIGTERM', 143]]) process.on(signal, () => cleanUp().finally(() => process.exit(code)));

const pages = async () => {
  const [port, path] = await waitFor(async () => {
    const found = (await readFile(resolve(data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
    return found.length === 2 && /^\d+$/.test(found[0]) && found;
  }, 'No loopback debugger');
  const cdp = await connect(`ws://127.0.0.1:${port}${path}`);
  try { return (await cdp.send('Target.getTargets')).targetInfos.filter(target => target.type === 'page').map(target => target.url); } finally { close(cdp); }
};
// The lines of the sidebar's widgets, top to bottom: {id, text, tooltip}. Each time a new connection, one at a time, so that what is read is what is there now.
async function withViews(action) {
  const port = await waitFor(async () => {
    const text = (await readFile(resolve(data, 'UIDevToolsActivePort'), 'utf8')).trim();
    return /^\d+$/.test(text) && text;
  }, 'No loopback Views debugger');
  const ui = await connect(`ws://127.0.0.1:${port}/0`);
  try { return await action(ui); } finally { close(ui); }
}
const property = async (ui, id, name) => {
  const {matchedCSSRules = []} = await ui.send('CSS.getMatchedStylesForNode', {nodeId: id});
  for (const match of matchedCSSRules) {
    const found = match.rule.style.cssProperties.find(one => one.name === name);
    if (found) return found.value;
  }
  return '';
};
const nameOf = node => (node.attributes || [])[(node.attributes || []).indexOf('class') + 1] || node.nodeName;
const lines = () => withViews(async ui => {
  const found = [];
  const walk = async node => {
    if (nameOf(node) !== 'WidgetRowView') {
      for (const child of node.children || []) await walk(child);
      return;
    }
    const label = (node.children || []).find(child => nameOf(child) === 'Label');
    found.push({id: node.nodeId, text: label ? await property(ui, label.nodeId, 'Text') : '', tooltip: await property(ui, node.nodeId, 'Tooltip')});
  };
  await walk((await ui.send('DOM.getDocument')).root);
  return found;
});
const texts = async () => (await lines()).map(line => line.text);
const textsAre = (expected, description, timeout) => waitFor(async () => {
  const seen = await texts();
  if (JSON.stringify(seen) === JSON.stringify(expected)) return seen;
  throw new Error('the lines are ' + JSON.stringify(seen));
}, description, timeout);

const results = {}, failures = {};
async function check(name, body) {
  try { results[name] = (await body()) ?? true; } catch (error) { failures[name] = error.message; }
}

try {
  const off = start();
  await check('nothingWhileOff', async () => {
    const entry = await waitFor(() => program('prs'), 'config-status.json does not list the widget\'s program');
    assert.match(entry.skipped || '', /Turn on Run my programs/);
    await sleep(12000);
    assert.equal(await runs('prs') + await runs('disk'), 0, 'a program ran');
    assert.deepEqual(await texts(), [], 'there is a line');
    return entry.skipped;
  });
  await stop(off);
  // The switch is a preference of this computer, turned on between two starts: a press in Settings is the person's alone.
  const statePath = resolve(data, 'Local State');
  const state = JSON.parse(await readFile(statePath, 'utf8'));
  state.crescent = {...state.crescent, programs: {...state.crescent?.programs, allowed: true}};
  await writeFile(statePath, JSON.stringify(state));

  const on = start();
  await check('theLineAppears', async () => {
    const seen = await textsAre(['zebra 40 GB', 'zebra 3 open'], 'the lines did not appear');
    assert.equal(await runs('disk'), 1, 'the program with the long interval ran more than once');
    assert.equal((await lines())[1].tooltip, 'Pull requests: zebra 3 open');
    return seen;
  });
  await check('aClickOpensItsPage', async () => {
    assert.ok(!(await pages()).includes(page), 'the page was open before the click');
    // A row has its text a moment before it has its place, and a press on a row of no size is none.
    await waitFor(() => withViews(async ui => {
      const find = node => nameOf(node) === 'WidgetRowView' ? [node] : (node.children || []).flatMap(find);
      const rows = find((await ui.send('DOM.getDocument')).root);
      return rows.length === 2 && Number(await property(ui, rows[1].nodeId, 'Height')) > 0;
    }), 'the line has no place in the sidebar');
    await withViews(async ui => {
      const find = node => nameOf(node) === 'WidgetRowView' ? [node] : (node.children || []).flatMap(find);
      const rows = find((await ui.send('DOM.getDocument')).root);
      assert.equal(rows.length, 2, 'there are not two lines');
      for (const type of ['mousePressed', 'mouseReleased']) {
        await ui.send('DOM.dispatchMouseEvent', {nodeId: rows[1].nodeId, event: {type, x: 8, y: 8, button: 'left', wheelDirection: 'none'}});
      }
    });
    await waitFor(async () => (await pages()).includes(page), 'the click did not open the page');
  });
  await check('theNextRunChangesIt', async () => {
    const before = await runs('prs');
    await says('prs', 'zebra 4 open\n');
    await textsAre(['zebra 40 GB', 'zebra 4 open'], 'the next run did not change the line', 60000);
    assert.ok(await runs('prs') > before, 'it did not run again');
    assert.equal(await runs('disk'), 1, 'the other program ran too');
  });
  await check('aFailureMarksIt', async () => {
    await says('prs', 'zebra half a text\n', 3);
    const tooltip = await waitFor(async () => {
      const line = (await lines())[1];
      return line?.tooltip.includes('not up to date') && line;
    }, 'the line is not marked', 60000);
    assert.equal(tooltip.text, 'zebra 4 open', 'the last text did not stay');
    assert.match(tooltip.tooltip, /scripts\/prs exited with 3 at .*\. Last updated .*\./);
    await waitFor(async () => (await program('prs')).lastRun?.exit === 3, 'config-status.json does not have the exit code');  // written after the line is drawn
    return tooltip.tooltip;
  });
  await check('anEntryThatGoes', async () => {
    await writeFile(resolve(config, 'layout.toml'), DISK);
    await textsAre(['zebra 40 GB'], 'the line of a widget that is gone stayed');
    const before = await runs('prs');
    await sleep(65000);  // longer than the wait after one failure
    assert.equal(await runs('prs'), before, 'its program still runs');
  });
  await check('aRunIsEnded', async () => {
    await writeFile(resolve(config, 'layout.toml'), DISK + SLOW);
    await waitFor(async () => await runs('slow') === 1, 'the slow program does not run');
    const since = Date.now();
    assert.equal((await programGroups()).length, 1, 'it is not in one group of its own');
    await writeFile(resolve(config, 'layout.toml'), DISK);
    await waitFor(() => readFile(resolve(say, 'slow.told'), 'utf8'), 'it was not told to end', 8000);
    assert.ok(Date.now() - since < 9000, 'it may have ended because its 10 seconds were over');
    await waitFor(async () => !(await programGroups()).length, 'something of it is left', 15000);
  });
  await check('nothingIsKept', async () => {
    assert.ok(!(await statusText()).includes('zebra'), 'config-status.json has a text of a program');
    for (const name of await readdir(config, {recursive: true})) {
      const text = await readFile(resolve(config, name), 'utf8').catch(() => '');
      assert.ok(!text.includes('zebra'), name + ' has a text of a program');
    }
  });
  await check('aQuitEndsIt', async () => {
    await writeFile(resolve(config, 'layout.toml'), DISK + SLOW);
    await waitFor(async () => await runs('slow') === 2, 'the slow program does not run again');
    assert.equal((await programGroups()).length, 1, 'it does not run');
    await stop(on);
    await waitFor(async () => !(await programGroups()).length, 'the program outlives the browser', 5000);
  });
} catch (error) {
  failures.harness = (error.stack || error.message) + [...running].map(browser => '\nbrowser output: ' + browser.output().slice(-600)).join('');
} finally {
  await cleanUp();
}

const names = ['nothingWhileOff', 'theLineAppears', 'aClickOpensItsPage', 'theNextRunChangesIt', 'aFailureMarksIt', 'anEntryThatGoes', 'aRunIsEnded', 'nothingIsKept', 'aQuitEndsIt'];
const pass = names.every(name => name in results) && Object.keys(failures).length === 0;
await mkdir(dirname(report), {recursive: true});
await writeFile(report, JSON.stringify({pass, failures, ...results}, null, 2));
if (pass) console.log('SCRIPT_WIDGETS_LIVE_PASS');
else {
  console.error('SCRIPT_WIDGETS_LIVE_FAIL ' + JSON.stringify(failures));
  process.exitCode = 1;
}
