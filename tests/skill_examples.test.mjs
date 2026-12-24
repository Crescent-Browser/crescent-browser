// Copyright 2026 Crescent Authors. MIT License.
// The scripts and program in the skills and the manual, which the C++ test of the examples (native/core/cli/test) cannot run: the JavaScript compiles and calls only
// what exists, and the shell program prints what the guide says it prints. The example scripts of the `crescent` tool run with a stand-in for it: what they pass on,
// and what they do when a command fails.
import assert from 'node:assert/strict';
import {execFileSync, spawnSync} from 'node:child_process';
import {existsSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {delimiter, join} from 'node:path';
import test from 'node:test';
import vm from 'node:vm';
import {exampleScripts, shellBlocks} from '../tools/cli-examples.mjs';

const root = new URL('..', import.meta.url);
const read = path => readFileSync(new URL(path, root), 'utf8');
const skills = 'chromium/crescent/defaults/agents/skills';
const skillGuides = readdirSync(new URL(skills, root)).flatMap(name => readdirSync(new URL(`${skills}/${name}`, root)).map(file => `${skills}/${name}/${file}`));
const guides = [...skillGuides, ...readdirSync(new URL('docs/manual', root)).map(file => `docs/manual/${file}`)].filter(path => path.endsWith('.md'));
// Also a fence inside a list, which is indented.
const blocks = guides.flatMap(path => [...read(path).matchAll(/^[ \t]*```(\S+)[^\n]*\n([\s\S]*?)^[ \t]*```[ \t]*$/gm)].map(match => ({path, language: match[1], text: match[2]})));
const scripts = blocks.filter(block => block.language === 'js' || block.language === 'javascript');
// Permission to methods, as mod_permissions.h has it.
const unlocks = new Map([...read('native/core/config/mod_permissions.h').matchAll(/\{"([a-z._]+)", "[^"]*", "([^"]+)"/g)].map(match => [match[1], match[2].split(', ')]));
// What the guide's own boost.toml or manifest.json allows.
const allowedBy = (path, language, pattern) => {
  const found = blocks.filter(block => block.path === path && block.language === language).map(block => pattern.exec(block.text)).find(Boolean);
  return new Set(found ? [...found[1].matchAll(/"([a-z._]+)"/g)].flatMap(match => unlocks.get(match[1]) ?? []) : []);
};

test('every script in a guide compiles', () => {
  assert.ok(scripts.length >= 4, 'the guides have scripts');
  for (const {path, text} of scripts) assert.doesNotThrow(() => new vm.Script(text, {filename: path}), path);
});

test('a boost script calls only what the shim gives it and its boost.toml allows', () => {
  const shim = read('chromium/crescent/superboost_shim.cc');
  const given = new Set([...shim.matchAll(/call\('([a-z]+\.[a-zA-Z]+)'/g)].map(match => match[1]));
  given.add('onCommand.addListener').add('onCommand.removeListener');
  const free = /^(theme|storage|onCommand)\./;
  let calls = 0;
  for (const {path, text} of scripts) {
    const allowed = allowedBy(path, 'toml', /^permissions = \[(.*)\]$/m);
    for (const [, call] of text.matchAll(/(?<![.\w])crescent\.((?:theme|storage|spaces|tabs|pins|folders|onCommand)\.[a-zA-Z]+)\(/g)) {
      ++calls;
      assert.ok(given.has(call), `${path}: crescent.${call}`);
      assert.ok(free.test(call) || allowed.has(call), `${path}: crescent.${call} without its permission`);
    }
  }
  assert.ok(calls > 0);
});

test('a mod script calls only what its manifest allows', () => {
  let calls = 0;
  for (const {path, text} of scripts) {
    // The manifest's "crescent" object is the one that holds "v".
    const allowed = allowedBy(path, 'json', /"crescent": \{[\s\S]*?"permissions": \[([^\]]*)\]/);
    for (const [, call] of text.matchAll(/chrome\.crescent\.([a-z]+\.[a-zA-Z]+)/g)) {
      ++calls;
      assert.ok(call === 'theme.get' || call === 'theme.onChanged' || allowed.has(call), `${path}: chrome.crescent.${call} without its permission`);
    }
  }
  assert.ok(calls > 0);
});

test('the program of a page guide prints the data the guide shows', {skip: process.platform === 'win32'}, () => {
  const programs = blocks.filter(block => block.language === 'sh' && /crescent-make-page|manual\/pages\.md/.test(block.path) && block.text.includes('# scripts/'));
  assert.ok(programs.length >= 2, 'the page skill has its two programs');
  for (const {path, text} of programs) {
    const printed = JSON.parse(execFileSync('/bin/sh', ['-c', text], {encoding: 'utf8'}));
    const shown = blocks.filter(block => block.path === path && block.language === 'json').map(block => JSON.parse(block.text));
    assert.ok(shown.some(data => JSON.stringify(data) === JSON.stringify(printed)), path);
  }
});

// ---- The example scripts of the `crescent` tool ----

const examples = exampleScripts(read(`${skills}/crescent/cli-examples.md`));

// Runs one of them with a `crescent` that writes down its arguments and answers as `answers` says: the first [words, {exit, out}] whose words the call begins with.
// A list of answers is for the first such call, the second, and so on; the last goes on.
function runExample(name, args, answers = [], text = examples[name]) {
  const folder = mkdtempSync(join(tmpdir(), 'crescent-examples-'));
  try {
    const log = join(folder, 'calls');
    writeFileSync(join(folder, 'crescent.mjs'), `import {appendFileSync, readFileSync} from 'node:fs';
      const args = process.argv.slice(2);
      appendFileSync(${JSON.stringify(log)}, JSON.stringify(args) + '\\n');
      const begins = (call, words) => words.split(' ').every((word, i) => call[i] === word);
      const [words, all] = ${JSON.stringify(answers)}.find(([words]) => begins(args, words)) ?? ['', {}];
      const calls = readFileSync(${JSON.stringify(log)}, 'utf8').trim().split('\\n').filter(line => begins(JSON.parse(line), words)).length;
      const answer = Array.isArray(all) ? all[Math.min(calls, all.length) - 1] : all;
      process.stdout.write(answer.out ?? 'said by ' + args[0] + '\\n');
      process.exitCode = answer.exit ?? 0;`);
    writeFileSync(join(folder, 'crescent'), `#!/bin/sh\nexec '${process.execPath}' '${join(folder, 'crescent.mjs')}' "$@"\n`, {mode: 0o755});
    writeFileSync(join(folder, name), text);
    const ran = spawnSync('/bin/sh', [join(folder, name), ...args], {encoding: 'utf8', env: {...process.env, PATH: folder + delimiter + process.env.PATH}});
    const calls = existsSync(log) ? readFileSync(log, 'utf8').trim().split('\n').map(line => JSON.parse(line)) : [];
    return {exit: ran.status, out: ran.stdout, err: ran.stderr, calls, verbs: calls.map(call => call[0])};
  } finally {
    rmSync(folder, {recursive: true, force: true});
  }
}
const posix = {skip: process.platform === 'win32'};
// One argument each, however it is written.
const HARD = ['-- "it\'s" $HOME `id` $(id) \\ *', '-dash&more; é "'];
const inSession = {'read-table.sh': ['http://x.test/'], 'send-form.sh': ['http://x.test/', 'Ada', 'ada@x.test'], 'page-picture.sh': ['http://x.test/', 'page.png']};

test('the skill has its four example scripts, and each says how it is used', posix, () => {
  assert.deepEqual(Object.keys(examples).sort(), ['page-picture.sh', 'read-table.sh', 'send-form.sh', 'space-tabs.sh']);
  for (const name of Object.keys(examples)) {
    const {exit, out, err, calls} = runExample(name, []);
    assert.deepEqual([exit, out, calls], [2, '', []], name);
    assert.match(err, new RegExp('^usage: ' + name.replace('.', '\\.') + ' '), name);
  }
});

// What `get url` says: the form's address, then the page after the press.
const addresses = (form, after = 'http://x.test/thanks?for=you#top') => ['get url', [{out: form + '\n'}, {out: after + '\n'}]];
const formAt = addresses('http://x.test/form?a=1');
const sendForm = (answers, args = inSession['send-form.sh']) => runExample('send-form.sh', args, answers);
const presses = run => run.calls.filter(call => call.slice(0, 4).join(' ') === 'find role button click').length;
const LOOK = 'The form may have been sent. Look before you run this again.\n';

test('an example script passes on what it was given, unchanged, and closes its session', posix, () => {
  const sent = sendForm([formAt], ['http://x.test/?a=1&b=2', ...HARD]);
  assert.equal(sent.exit, 0, sent.err);
  assert.equal(sent.out, 'said by get\n', 'only the answer is on the output');
  assert.deepEqual(sent.verbs, ['open', 'get', 'find', 'find', 'find', 'wait', 'get', 'wait', 'get', 'close']);
  assert.deepEqual([0, 2, 3].map(i => sent.calls[i].slice(sent.calls[i].indexOf('--') + 1)), [['http://x.test/?a=1&b=2'], [HARD[0]], [HARD[1]]]);
  assert.ok(sent.calls[0].includes('--isolated'));
  const picture = runExample('page-picture.sh', ['-a b', HARD[0]]);
  assert.deepEqual([picture.calls[0].at(-1), picture.calls[2].at(-1)], ['-a b', HARD[0]]);
  for (const {calls} of [sent, picture, runExample('read-table.sh', ['x'])]) {
    const names = new Set(calls.map(call => call[call.indexOf('--session') + 1]));
    assert.equal(names.size, 1, 'one session: ' + [...names]);
    assert.match([...names][0], /^[a-z-]+-\d+$/);
  }
});

test('an example script names the Profile in every call, the last one too, or in none', posix, () => {
  const given = {...inSession, 'space-tabs.sh': ['Work']};
  for (const [name, args] of Object.entries(given)) {
    for (const answers of [[formAt], [['open', {exit: 1}]]]) {
      const named = runExample(name, ['--profile', 'My "Work"', ...args], answers);
      assert.ok(named.calls.length > 0 && named.calls.every(call => call.filter(word => word === '--profile=My "Work"').length === 1), name + ': ' + JSON.stringify(named.calls));
      assert.ok(named.calls.every(call => !call.includes('--') || call.indexOf('--profile=My "Work"') < call.indexOf('--')), name);
      const plain = runExample(name, args, answers);
      assert.ok(plain.calls.every(call => !call.some(word => word === '' || word.startsWith('--profile'))), name + ': ' + JSON.stringify(plain.calls));
    }
  }
});

test('an example script ends with the exit code of the command that failed, and does no more', posix, () => {
  for (const [name, args] of Object.entries(inSession)) {
    const closed = runExample(name, args, [['open', {exit: 3}]]);
    assert.deepEqual([closed.exit, closed.out, closed.verbs], [3, '', ['open', 'close']], name);
  }
  const missing = sendForm([formAt, ['find label Email', {exit: 1}]]);
  assert.deepEqual([missing.exit, missing.verbs], [1, ['open', 'get', 'find', 'find', 'close']], 'a field that is not there: nothing is sent');
  assert.ok(!missing.err.includes(LOOK));
  assert.equal(runExample('read-table.sh', ['x'], [['wait', {exit: 1}]]).exit, 1);
  assert.equal(runExample('page-picture.sh', ['x', 'y'], [['screenshot', {exit: 2}]]).exit, 2);
});

test('the form is pressed once, whatever the press answers', posix, () => {
  const press = (exit, code) => ['find role button click', {exit, out: JSON.stringify({success: exit === 6, code}) + '\n'}];
  const unsure = sendForm([formAt, press(6)]);
  assert.deepEqual([unsure.exit, presses(unsure), unsure.out], [0, 1, 'said by get\n'], 'not confirmed, and the receipt came');
  const lost = sendForm([formAt, press(6), ['wait', {exit: 1}]]);
  assert.deepEqual([lost.exit, presses(lost), lost.out, lost.err], [6, 1, '', LOOK], 'not confirmed, and no receipt');
  // The press may have landed: the answer was lost, or the tab was taken away.
  for (const code of ['timeout', 'connection_lost', 'tab_gone', 'internal']) {
    const maybe = sendForm([formAt, press(1, code)]);
    assert.deepEqual([maybe.exit, presses(maybe), maybe.verbs.at(-1), maybe.verbs.includes('wait')], [6, 1, 'close', false], code);
    assert.ok(maybe.err.includes(code) && maybe.err.endsWith(LOOK), maybe.err);
  }
  // Nothing was pressed.
  for (const [exit, code] of [[1, 'not_found'], [1, 'disabled'], [1, 'element_covered'], [4, 'grant_required'], [3, 'not_running']]) {
    const refused = sendForm([formAt, press(exit, code)]);
    assert.deepEqual([refused.exit, presses(refused), refused.err.includes(LOOK)], [exit, 1, false], code);
  }
  // A permission that was taken back, or Stop, after the press.
  for (const exit of [1, 4]) {
    for (const verb of ['wait', 'get text']) {
      const after = sendForm([formAt, [verb, {exit}]]);
      assert.deepEqual([after.exit, presses(after), after.out.includes('said by'), after.err], [6, 1, verb === 'get text', LOOK], verb);
    }
  }
});

test('only the receipt is a receipt', posix, () => {
  const at = (form, after) => sendForm([addresses(form, after)]);
  const good = at('http://x.test:81/form?next=/thanks', 'http://x.test:81/thanks');
  assert.equal(good.exit, 0, good.err);
  const waited = good.calls.find(call => call[0] === 'wait');
  assert.equal(waited[waited.indexOf('--url') + 1], 'http://x.test:81/thanks**', 'the site and the path, not a part of the address');
  for (const after of ['http://x.test/form?next=/thanks', 'http://x.test/thanksgiving', 'http://x.test/a/thanks', 'https://x.test/thanks', 'http://y.test/thanks']) {
    const other = at('http://x.test/form?next=/thanks', after);
    assert.deepEqual([other.exit, presses(other), other.out, other.err], [6, 1, '', LOOK], after);
  }
  for (const form of ['http://x.test/thanks', 'http://x.test/thanks?again', 'http://x.test/thanks#form']) {
    const same = at(form);
    assert.deepEqual([same.exit, same.verbs, same.err.includes(LOOK)], [2, ['open', 'get', 'close'], false], form);
  }
});

test('the tabs of a Space are a list or nothing', posix, () => {
  const refusal = '{"success":false,"error":"No.","code":"grant_required"}\n';
  const refused = runExample('space-tabs.sh', ['-My Space'], [['tabs list', {exit: 4, out: refusal}]]);
  assert.deepEqual([refused.exit, refused.out, refused.err], [4, '', refusal]);
  assert.deepEqual(refused.calls, [['tabs', 'list', '--space=-My Space', '--urls', '--json']]);
  if (process.platform !== 'darwin') return;  // plutil is macOS's
  const tabs = [{id: '1', title: 'A "b" é', url: 'https://x.test/?a=1', pinned: false}];
  const given = runExample('space-tabs.sh', ['Work'], [['tabs list', {out: JSON.stringify({success: true, data: {tabs}}) + '\n'}]]);
  assert.equal(given.exit, 0, given.err);
  assert.deepEqual(JSON.parse(given.out), tabs);
});

test('the manual\'s script keeps the key of its session', {skip: process.platform !== 'darwin'}, () => {
  const [block] = shellBlocks(read('docs/manual/cli.md'), 'In a script');
  const text = block.replace('crescent get text h1', 'printf \'%s\\n\' "$CRESCENT_SESSION_KEY"\ncrescent get text h1');
  const started = runExample('manual.sh', [], [['open', {out: '{"success":true,"data":{"tab":"t1","sessionKey":"a-key"}}\n'}]], text);
  assert.deepEqual([started.exit, started.out.split('\n')[0], started.verbs], [0, 'a-key', ['open', 'get', 'close']]);
  const failed = runExample('manual.sh', [], [['open', {out: '{"success":true,"data":{"tab":"t1","sessionKey":"a-key"}}\n'}], ['get', {exit: 4}]], text);
  assert.deepEqual([failed.exit, failed.verbs], [4, ['open', 'get', 'close']], 'the close hides no failure');
  const off = runExample('manual.sh', [], [['open', {exit: 3, out: '{"success":false,"error":"No.","code":"not_running"}\n'}]], text);
  assert.deepEqual([off.exit, off.verbs], [3, ['open']]);
});

test('the look at a SuperBoost puts the very CSS on the page', posix, () => {
  const [text] = shellBlocks(read(`${skills}/crescent-make-boost/SKILL.md`), '4. Check it');
  const css = 'a::before { content: "$HOME `x` \\201C"; }\n/* é \' */\n';
  const folder = mkdtempSync(join(tmpdir(), 'crescent-boost-look-'));
  try {
    writeFileSync(join(folder, 'style.css'), css);
    // The person goes to a window of another Profile after the first question.
    const profiles = active => JSON.stringify({success: true, data: {profiles: ['Default', 'Profile 1', 'Profile 2'].map(dir => ({dir, name: dir, active: dir === active}))}}) + '\n';
    const status = ['status', [{out: profiles('Profile 1')}, {out: profiles('Default')}]];
    const look = (answers = [], after = '') => runExample('look.sh', [], [...answers, status], `cd '${folder}'\n${text}${after}`);
    assert.doesNotMatch(text, /\b(status|path|argv)=/, 'zsh, which people paste it into, keeps these names for itself');
    const ran = look();
    assert.equal(ran.exit, 0, ran.err);
    assert.deepEqual(ran.verbs, ['status', 'open', 'screenshot', 'eval', 'screenshot', 'close']);
    assert.ok(ran.calls[1].includes('--isolated'), 'never in the person\'s own Profile');
    // One session, of a name that is new each time: a name in use would take over another's session, and close it. And one Profile, the same in every command.
    const sessions = run => new Set(run.calls.slice(1).map(call => call.includes('--session') ? call[call.indexOf('--session') + 1] : ''));
    const inOneProfile = run => run.calls.slice(1).every(call => call.filter(word => word.startsWith('--profile')).join(' ') === '--profile=Profile 1');
    const again = look();
    for (const run of [ran, again]) assert.match([...sessions(run)].join(' '), /^boost-look-[0-9a-f]{16}$/);
    assert.notDeepEqual(sessions(ran), sessions(again));
    assert.ok(inOneProfile(ran), JSON.stringify(ran.calls));
    // A step that fails is the last, but for the close of that same session, and its exit code is the block's. The shell it is pasted into goes on.
    for (const [failing, verbs] of [['open', ['open', 'close']], ['screenshot', ['open', 'screenshot', 'close']], ['eval', ['open', 'screenshot', 'eval', 'close']]]) {
      const failed = look([[failing, {exit: 3}]], '\necho "code $?"');
      assert.deepEqual([failed.verbs, sessions(failed).size, failed.exit], [['status', ...verbs], 1, 0], failing + failed.err);
      assert.ok(inOneProfile(failed), JSON.stringify(failed.calls));
      assert.ok(failed.out.endsWith('\ncode 3\n'), failed.out);
    }
    // Without a browser, or a Profile in use, nothing is opened.
    const off = look([['status', {exit: 3, out: '{"success":false,"error":"No.","code":"not_running"}\n'}]]);
    assert.deepEqual([off.exit, off.verbs], [3, ['status']]);
    const none = look([['status', {out: profiles('')}]]);
    assert.deepEqual([none.exit !== 0, none.verbs], [true, ['status']]);
    const empty = mkdtempSync(join(tmpdir(), 'crescent-boost-none-'));
    try {
      assert.deepEqual(runExample('look.sh', [], [], `cd '${empty}'\n${text}`).verbs, [], 'without a style.css nothing is opened');
    } finally {
      rmSync(empty, {recursive: true, force: true});
    }
    // The page's own sheets stay, and the boost's comes after them.
    class CSSStyleSheet { replaceSync(value) { this.text = value; } }
    const document = {adoptedStyleSheets: [{text: 'its own'}]};
    vm.runInNewContext(ran.calls[3][1], {CSSStyleSheet, document});
    assert.deepEqual(Array.from(document.adoptedStyleSheets, sheet => sheet.text), ['its own', css]);
  } finally {
    rmSync(folder, {recursive: true, force: true});
  }
});
