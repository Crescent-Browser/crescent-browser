// Copyright 2026 Crescent Authors. MIT License.
// The examples of the `crescent` command-line tool, run as they are written in the skill (cli-examples.md, cli.md) and in the manual (docs/manual/cli.md), on a
// packaged macOS development browser and local pages.
//   node tools/chromium-cli-examples-live-smoke.mjs <packaged binary> [report]              headless: no window, no click
//   node tools/chromium-cli-examples-live-smoke.mjs <packaged binary> [report] --assisted   one window: a person answers one question
//
// The scripts are read from the app, since that is what a person or an agent has; from the source, with a note, when the app is older than them. The addresses of the examples are replaced by those of local pages, and the ref
// `@e12` by one that the page has. The headless run proves:
//   noBrowser           with nothing running, a script ends with 3 and prints nothing.
//   readTable           read-table.sh prints the rows of the table as JSON.
//   sendForm            send-form.sh sends the form once, with a name full of quotes and dollars as it was given, and prints the heading of the receipt.
//   sendFormFails       with a field or the button missing, or a form at the receipt's own address, it sends nothing; with another page after the press it ends with
//                       6 and says that the form may have been sent, also when the form's address or the other page only looks like the receipt.
//   sessionsAreClosed   more failed runs than there may be sessions leave none open.
//   pagePicture         page-picture.sh writes all of the page into a file that only the person can read, and ends with 2 when the file is there.
//   namedProfile        a script works in the Profile it is given by name, with a space in the name, and does nothing when there is none of that name.
//   tabsLeftOpen        `close --tabs` leaves a page that asks before it is left, says so in `tabsLeft`, and ends with 0.
//   spaceTabsRefused    space-tabs.sh prints no list and ends with 4 when nobody allows it. (This waits for a minute.)
//   manualLists         the manual's commands about tabs, Spaces, pins and folders that ask nobody.
//   modesAndFiles       the skill's lists of commands and modes, a mode that is turned on and off by the tool, and a mode's file that `config reload` reads before it
//                       answers. A file with a mistake makes it end with 1.
//   skillThrowaway      the throwaway session of the skill.
//   manualPage          the manual's commands that open a throwaway session, read a page, act on the sample form, take its picture and end the sessions.
// The assisted run adds spaceTabs: the list of space-tabs.sh, after a person allowed it.
//
// By hand: with two Profiles, a script with `--profile` goes on when a window of the other one comes to the front. Headless Chromium opens no second Profile.
// Not run, since each needs a person: `tabs list --urls` of the manual (the assisted run asks for the same), the commands that change tabs the person has open
// (`pin`, `tabs move`, `mute`), `tab adopt`, and reading a page of the person's own Profile. The manual's commands for that are therefore run in a throwaway session
// that has the name the manual gives, `notes`; tests/skill_examples.test.mjs runs the script of "In a script".
//
// Rules of the run: HOME, the data folder and the config folder are made new in a temporary folder and removed at the end. The keychain is a mock. The browser
// reaches this computer only. Only the browser this run started is ended.
import assert from 'node:assert/strict';
import {execFile} from 'node:child_process';
import {access, mkdir, mkdtemp, readdir, readFile, realpath, rm, stat, symlink, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {basename, dirname, join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {promisify} from 'node:util';
import {exampleScripts, shellBlocks} from './cli-examples.mjs';
import {launchTestBrowser, ONLY_LOCAL_HOSTS, removeAfterExit} from './chromium-test-process.mjs';

const exec = promisify(execFile);
const sleep = ms => new Promise(r => setTimeout(r, ms));
assert.equal(process.platform, 'darwin');
const words = process.argv.slice(2).filter(a => a !== '--assisted');
const assisted = process.argv.includes('--assisted');
assert.ok(words[0], 'A packaged development browser binary is required');
const binary = resolve(words[0]);
const contents = resolve(dirname(binary), '..');
assert.equal((await exec('plutil', ['-extract', 'CFBundleIdentifier', 'raw', '-o', '-', resolve(contents, 'Info.plist')])).stdout.trim(), 'com.crescentbrowser.macos.dev');
const report = resolve(words[1] || 'build/chromium-cli-examples-live-result.json');
const shipped = join(contents, 'Resources/defaults/agents/skills/crescent');
const inApp = await access(join(shipped, 'cli-examples.md')).then(() => true, () => false);
if (!inApp) console.log('note: this app has no cli-examples.md, so the scripts are those of the source');
const skill = inApp ? shipped : fileURLToPath(new URL('../chromium/crescent/defaults/agents/skills/crescent', import.meta.url));
const scripts = exampleScripts(await readFile(join(skill, 'cli-examples.md'), 'utf8'));
const skillPage = await readFile(join(skill, 'cli.md'), 'utf8');
const manual = await readFile(new URL('../docs/manual/cli.md', import.meta.url), 'utf8');

const scratch = await mkdtemp(resolve(await realpath(tmpdir()), 'crescent-examples-live-'));
const home = join(scratch, 'home');
const data = join(scratch, 'data');
const config = join(scratch, 'config');
const bin = join(scratch, 'bin');
const work = join(scratch, 'work');  // where the examples run
for (const folder of [home, join(data, 'Default'), config, bin, work]) await mkdir(folder, {recursive: true});
await writeFile(join(config, 'settings.toml'), '[scripts]\ncontrol = true\n');
await symlink(join(contents, 'MacOS/crescent'), join(bin, 'crescent'));  // as the manual says
for (const [name, text] of Object.entries(scripts)) await writeFile(join(bin, name), text);

// ---- The pages ----

const posts = [];  // the bodies that were sent
const html = (title, body) => `<!doctype html><meta charset=utf-8><title>${title}</title>${body}`;
const form = (action, fields) => html('form', `<form method=post action="${action}">${fields}<button>Send</button></form>`);
const NAME = '<label>Name <input name=name></label>';
const EMAIL = '<label for=e>Email</label><input id=e name=email type=email>';
const pages = {
  '/prices': html('prices', '<table><tr><th>Item<th>Price</tr><tr><td> Tea <td>3 "€"</tr><tr><td>Cake<td>4</tr></table><table><tr><td>another</tr></table>'),
  '/form': form('/send', NAME + EMAIL),
  '/form-without-email': form('/send', NAME),
  '/form-to-nowhere': form('/lost', NAME + EMAIL),
  '/form-without-button': html('form', `<form method=post action="/send">${NAME}${EMAIL}</form>`),
  '/form-to-lookalike': form('/lookalike', NAME + EMAIL),
  '/thanks': html('thanks', '<h1>Thank you</h1>' + form('/send', NAME + EMAIL)),
  '/thanksgiving': html('thanksgiving', '<h1>Turkey</h1>'),
  '/lost': html('lost', '<h1>Lost</h1>'),
  '/tall': html('tall', '<style>body{margin:0}</style><div style="height:3000px">tall</div>'),
  '/list': html('list', '<ul><li>one<li>two</ul>'),
  '/plain': html('plain', '<h1>plain</h1>'),
  '/asks': html('asks', '<h1>asks</h1><script>addEventListener("beforeunload", event => event.preventDefault());</script>'),
  '/example': html('Example Domain', '<h1>Example Domain</h1><p>An example.</p>'),
};
const server = createServer((request, response) => {
  const {pathname} = new URL(request.url, 'http://x');
  if (request.method === 'POST') {
    let body = '';
    request.on('data', chunk => { body += chunk; });
    request.on('end', () => {
      posts.push(Object.fromEntries(new URLSearchParams(body)));
      response.writeHead(303, {location: {'/send': '/thanks?for=you', '/lookalike': '/thanksgiving?next=/thanks'}[pathname] ?? '/lost'});
      response.end();
    });
    return;
  }
  response.writeHead(pages[pathname] ? 200 : 404, {'content-type': 'text/html'});
  response.end(pages[pathname] ?? html('nothing', ''));
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const origin = 'http://127.0.0.1:' + server.address().port;

// ---- The tool ----

const env = {...process.env, HOME: home, PATH: bin + ':/usr/bin:/bin'};
for (const name of Object.keys(env)) if (name.startsWith('CRESCENT_')) delete env[name];
env.CRESCENT_USER_DATA_DIR = data;
env.CRESCENT_CONFIG_DIR = config;

async function run(file, args) {
  try {
    return {exit: 0, ...await exec(file, args, {env, cwd: work, timeout: 180000})};
  } catch (error) {
    return {exit: error.code, stdout: error.stdout, stderr: error.stderr};
  }
}
const script = (name, ...args) => run('/bin/sh', [join(bin, name), ...args]);
// Lines of the manual or the skill: the first that fails ends them.
const lines = async text => {
  const ran = await run('/bin/sh', ['-e', '-c', text]);
  assert.equal(ran.exit, 0, text + '\n' + JSON.stringify(ran));
  return ran.stdout;
};
const json = async (...args) => {
  const ran = await run(join(bin, 'crescent'), [...args, '--json']);
  const reply = JSON.parse(ran.stdout);
  assert.equal(reply.success, true, args.join(' ') + ': ' + ran.stdout);
  return reply.data;
};
const replaced = (text, from, to) => {
  assert.ok(text.includes(from), 'the example has ' + from);
  return text.replaceAll(from, to);
};
// The height a PNG file says it has.
const heightOf = async path => {
  const bytes = await readFile(path);
  assert.equal(bytes.subarray(1, 4).toString(), 'PNG', path);
  return bytes.readUInt32BE(20);
};
const only = blocks => {
  assert.equal(blocks.length, 1, 'one block of commands');
  return blocks[0];
};

const results = {};
const check = async (name, body) => {
  try {
    await body();
    results[name] = 'passed';
  } catch (error) {
    results[name] = 'FAILED: ' + error.message.slice(0, 600);
  }
  console.log(name + ': ' + results[name]);
};

let child;
try {
  await check('noBrowser', async () => {
    for (const ran of [await script('read-table.sh', origin + '/prices'), await script('space-tabs.sh', 'active')]) assert.deepEqual([ran.exit, ran.stdout], [3, ''], JSON.stringify(ran));
  });

  child = launchTestBrowser(binary, data, null, 'Default', [...(assisted ? [] : ['--headless=new']), ONLY_LOCAL_HOSTS, '--crescent-config-dir=' + config], ['about:blank'], env);
  const end = Date.now() + 40000;
  while ((await run(join(bin, 'crescent'), ['status'])).exit !== 0) {
    assert.ok(Date.now() < end, 'The browser does not answer the tool');
    await sleep(200);
  }

  if (!assisted) {
    await check('readTable', async () => {
      const ran = await script('read-table.sh', origin + '/prices');
      assert.equal(ran.exit, 0, JSON.stringify(ran));
      assert.deepEqual(JSON.parse(ran.stdout), [['Item', 'Price'], ['Tea', '3 "€"'], ['Cake', '4']]);
    });

    await check('sendForm', async () => {
      const name = '-- "it\'s" $HOME `id` é', email = "ada+o'b@example.test";
      const ran = await script('send-form.sh', origin + '/form', name, email);
      assert.deepEqual([ran.exit, ran.stdout], [0, 'Thank you\n'], JSON.stringify(ran));
      assert.deepEqual(posts, [{name, email}], 'sent once, as it was given');
    });

    await check('sendFormFails', async () => {
      const LOOK = 'The form may have been sent. Look before you run this again.\n';
      for (const [path, exit] of [['/form-without-email', 1], ['/form-without-button', 1], ['/thanks', 2], ['/thanks?again', 2]]) {
        posts.length = 0;
        const ran = await script('send-form.sh', origin + path, 'Ada', 'ada@example.test');
        assert.deepEqual([ran.exit, ran.stdout, posts.length, ran.stderr.includes(LOOK)], [exit, '', 0, false], path + JSON.stringify(ran));
      }
      for (const path of ['/form-to-nowhere', '/form-to-nowhere?next=/thanks', '/form-to-lookalike']) {
        posts.length = 0;
        const ran = await script('send-form.sh', origin + path, 'Ada', 'ada@example.test');
        assert.deepEqual([ran.exit, ran.stdout, posts.length], [6, '', 1], path + JSON.stringify(ran));
        assert.ok(ran.stderr.endsWith(LOOK), ran.stderr);
      }
    });

    await check('sessionsAreClosed', async () => {
      // A Profile has at most four sessions.
      for (let i = 0; i < 5; ++i) {
        const ran = await script('send-form.sh', origin + '/form-without-email', 'Ada', 'ada@example.test');
        assert.equal(ran.exit, 1, JSON.stringify(ran));
        assert.ok(!ran.stderr.includes('limit_reached'), ran.stderr);
      }
      assert.equal((await script('read-table.sh', origin + '/prices')).exit, 0);
    });

    await check('pagePicture', async () => {
      const file = join(work, 'a page.png');
      const ran = await script('page-picture.sh', origin + '/tall', file);
      assert.deepEqual([ran.exit, ran.stdout], [0, file + '\n'], JSON.stringify(ran));
      const height = await heightOf(file);
      assert.ok(height >= 2990 && [1, 2, 3].some(scale => Math.abs(height - 3000 * scale) <= 2 * scale), 'all of the page: ' + height);
      assert.equal((await stat(file)).mode & 0o777, 0o600);
      const before = await readFile(file);
      assert.equal((await script('page-picture.sh', origin + '/plain', file)).exit, 2);
      assert.ok(before.equals(await readFile(file)), 'the file is as it was');
    });

    await check('manualLists', async () => {
      await lines(only(shellBlocks(manual, 'The first command')));
      const [lists, , make, , named] = shellBlocks(manual, 'Tabs, Spaces, pins and folders');
      await lines(replaced(make, 'https://example.com/', origin + '/plain'));
      await lines(lists);
      assert.ok((await json('spaces', 'list')).spaces.some(space => space.name === 'Reading'));
      const {pins} = await json('pins', 'list');
      assert.deepEqual([pins.length, pins[0].folderPath], [1, 'Reviews'], JSON.stringify(pins));
      await lines(named);  // commands run sidebar.toggle
      await lines(only(shellBlocks(manual, 'The log')));
    });

    await check('modesAndFiles', async () => {
      const tool = (...args) => run(join(bin, 'crescent'), args);
      const reload = shellBlocks(manual, 'Tabs, Spaces, pins and folders').at(-1);
      assert.ok(reload.includes('config reload'), reload);
      const file = join(config, 'modes/focus.toml');
      await mkdir(dirname(file), {recursive: true});
      await writeFile(file, 'title = "Quiet hours"\n');
      await lines(reload);
      assert.deepEqual((await json('mode', 'list')).modes, [{id: 'focus', title: 'Quiet hours', on: false}], 'read before it answered');
      assert.equal((await tool('mode', 'set', 'focus')).exit, 0);
      assert.equal((await json('mode', 'list')).active, 'focus');
      assert.equal((await tool('mode', 'set', 'none')).exit, 1, 'no such mode');
      assert.equal((await json('mode', 'list')).active, 'focus', 'and the one that is on stays on');
      assert.equal((await tool('mode', 'off')).exit, 0);
      assert.equal((await json('mode', 'list')).active, undefined);
      await writeFile(file, 'title = \n');
      const ran = await tool('config', 'reload');
      assert.equal(ran.exit, 1, JSON.stringify(ran));
      assert.ok(ran.stdout.includes('focus.toml'), ran.stdout);
      await rm(file);
      await lines(only(shellBlocks(skillPage, 'Commands, modes and files')));
      const {commands} = await json('commands', 'list');
      assert.deepEqual([commands.find(c => c.id === 'tab.new')?.forScripts, commands.find(c => c.id === 'app.quit')?.forScripts], [true, false]);
    });

    await check('skillThrowaway', async () => {
      const ran = await lines(replaced(only(shellBlocks(skillPage, 'A throwaway session')), 'http://localhost:3000', origin + '/list'));
      assert.ok(ran.includes('\n2\n'), ran);
      await access(join(work, 'page.png'));
      await rm(join(work, 'page.png'));
    });

    await check('manualPage', async () => {
      const form = ['--session', 'form'];
      const started = await lines(replaced(only(shellBlocks(manual, 'Throwaway sessions')), 'https://example.com/', origin + '/example'));
      assert.ok(started.endsWith('"Example Domain"\n'), started);
      const [, read, wait] = shellBlocks(manual, 'Open a page and read it');
      await lines(`crescent open --isolated ${origin}/example --session notes`);
      const said = await lines(read);
      assert.ok(said.startsWith('Example Domain\nExample Domain\n'), said);
      await lines(wait);

      const [sample, fill, look, click] = shellBlocks(manual, 'Act on a page');
      assert.equal(await lines(sample), '"ready"\n');
      await lines(fill);
      const text = async () => (await json('get', 'text', 'body', ...form)).text;
      assert.equal((await text()).split('Thank you, Ada Lovelace.').length, 2, 'pressed once');
      const {result} = await json('eval', `['#name', '#email', '#country'].map(id => document.querySelector(id).value).concat(document.querySelector('#agree').checked)`, ...form);
      assert.deepEqual(result, ['Ada Lovelace', 'ada@example.com', 'Portugal', true]);
      const ref = /"Send".*\[ref=(e\d+)/.exec(await lines(look))?.[1];
      assert.ok(ref, 'the button has a ref');
      await lines(replaced(click, '@e12', '@' + ref));
      assert.equal((await text()).split('Thank you, Ada Lovelace.').length, 3, 'pressed again');

      const pictures = (await lines(only(shellBlocks(manual, 'Pictures')))).trim().split('\n');
      assert.equal(pictures.length, 2, JSON.stringify(pictures));
      for (const path of pictures) assert.ok(await heightOf(path) > 0);
      assert.equal(pictures[1], join(work, 'page.png'));
      const made = dirname(pictures[0]);  // the folder the tool made for it
      assert.match(basename(made), /^crescent-screenshot-/);
      await rm(made, {recursive: true, force: true});
      await lines(only(shellBlocks(manual, 'When you are done')));
      for (const name of ['form', 'notes']) assert.equal((await run(join(bin, 'crescent'), ['get', 'title', '--session', name])).exit, 1, name + ' has ended');
    });

    await check('tabsLeftOpen', async () => {
      await json('open', origin + '/asks', '--session', 'asks');
      const ran = await run(join(bin, 'crescent'), ['close', '--tabs', '--session', 'asks', '--json']);
      assert.equal(ran.exit, 0, ran.stdout);
      assert.deepEqual(JSON.parse(ran.stdout).data.tabsLeft?.map(tab => tab.reason), ['would_ask'], ran.stdout);
    });

    await check('namedProfile', async () => {
      const [active] = (await json('status')).profiles.filter(profile => profile.active);
      const ran = await script('read-table.sh', '--profile', active.name, origin + '/prices');
      assert.equal(ran.exit, 0, JSON.stringify(ran));
      const none = await script('read-table.sh', '--profile', 'No such Profile', origin + '/prices');
      assert.deepEqual([none.exit, none.stdout], [1, ''], JSON.stringify(none));
      assert.ok(none.stderr.includes('not_found'), none.stderr);
    });

    await check('spaceTabsRefused', async () => {
      const ran = await script('space-tabs.sh', 'active');
      assert.deepEqual([ran.exit, ran.stdout], [4, ''], JSON.stringify(ran));
      assert.ok(ran.stderr.includes('"grant_required"'), ran.stderr);
    });
  } else {
    await check('spaceTabs', async () => {
      await json('tabs', 'open', origin + '/plain');
      console.log('\n>>> In the test window, Crescent asks whether a script may read the addresses and titles of your tabs. Choose ALLOW ONCE. <<<\n');
      const ran = await script('space-tabs.sh', 'active');
      assert.equal(ran.exit, 0, JSON.stringify(ran));
      assert.ok(JSON.parse(ran.stdout).some(tab => tab.url === origin + '/plain' && tab.title === 'plain'), ran.stdout);
    });
  }
} catch (error) {
  results.run = 'FAILED: ' + error.message.slice(0, 600);
  console.log('run: ' + results.run);
} finally {
  await writeFile(report, JSON.stringify({assisted, scriptsFromApp: inApp, results}, null, 2) + '\n').catch(() => {});
  await child?.stop();
  server.close();
  const removed = await removeAfterExit(data);
  if (!removed.removed) console.log('The data folder is left: ' + removed.error);
  await rm(scratch, {recursive: true, force: true}).catch(() => {});
}
const failed = Object.values(results).filter(r => r !== 'passed').length;
console.log(failed ? failed + ' check(s) failed' : 'all checks passed');
process.exit(failed ? 1 : 0);
