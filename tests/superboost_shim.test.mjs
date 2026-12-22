// Copyright 2026 Crescent Authors. MIT License.
// The JavaScript of SuperBoost scripts (v0.2 step 6, PR 10) against stand-ins for chrome.*: the shim that goes before a boost's script (superboost_shim.cc) and the
// worker that hears it (superboost/extension/service_worker.js). The browser side of a call is in crescent_config_superboost_script and the live check.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';
import vm from 'node:vm';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const shimSource = read('chromium/crescent/superboost_shim.cc').split('R"js(')[1].split(')js"')[0];
const worker = read('chromium/crescent/superboost/extension/service_worker.js');

function world(vars, reply) {
  const sent = [];
  const context = vm.createContext({console, chrome: {runtime: {sendMessage: async message => { sent.push(structuredClone(message)); return reply(message); }}}});
  const run = () => vm.runInContext(shimSource.replace('__VARS__', JSON.stringify(JSON.stringify(vars))), context);
  run();
  return {context, sent, run, evaluate: code => vm.runInContext(code, context)};
}

test('the shim gives the variables, sends calls without naming a boost, and passes commands to listeners', async () => {
  const page = world({density: 'compact', n: 3}, message => ({ok: true, value: message.method}));
  assert.deepEqual(JSON.parse(page.evaluate('JSON.stringify(crescent.vars)')), {density: 'compact', n: 3});
  assert.equal(await page.evaluate("crescent.storage.set('a', 1)"), 'storage.set');
  assert.equal(await page.evaluate('crescent.theme.get()'), 'theme.get');
  assert.equal(await page.evaluate("crescent.tabs.open({url: 'https://example.com/'})"), 'tabs.open');
  assert.deepEqual(page.sent.map(message => Object.keys(message).sort()), [['args', 'method'], ['args', 'method'], ['args', 'method']]);
  assert.deepEqual(page.sent[0], {method: 'storage.set', args: ['a', 1]});
  const heard = JSON.parse(page.evaluate(`
    const heard = [];
    crescent.onCommand.addListener(() => { throw new Error('one listener that fails'); });
    crescent.onCommand.addListener(name => heard.push(name));
    globalThis.__crescentCommand('snooze');
    JSON.stringify(heard)`));
  assert.deepEqual(heard, ['snooze']);
  assert.equal(page.evaluate("Object.keys(globalThis).includes('__crescentCommand')"), false);
});

test('a refusal is an error for the script, and a second shim changes nothing', async () => {
  const page = world({x: 'y'}, () => ({ok: false, error: 'PERMISSION(tabs.open): no'}));
  await assert.rejects(page.evaluate('crescent.tabs.open({})'), /PERMISSION\(tabs\.open\)/);
  page.run();
  assert.equal(page.evaluate('crescent.vars.x'), 'y');
});

function start({allowed = () => true} = {}) {
  let listener;
  const data = new Map();
  const calls = [];
  const chrome = {
    runtime: {id: 'self', onUserScriptMessage: {addListener: added => { listener = added; }}},
    storage: {local: {
      get: async key => data.has(key) ? {[key]: structuredClone(data.get(key))} : {},
      set: async entries => { for (const [key, value] of Object.entries(entries)) data.set(key, structuredClone(value)); },
    }},
    crescentBoosts: {call: async (boost, document, method, args) => {
      calls.push([boost, document, method, structuredClone(args)]);
      if (!allowed(boost, document, method)) throw new Error('NOT_AVAILABLE: that boost does not run there');
      return `${method} of ${boost}`;
    }},
  };
  vm.runInContext(worker, vm.createContext({chrome, TextEncoder}));
  const ask = (message, sender) => new Promise(done => assert.equal(listener(message, {id: 'self', documentId: 'D', userScriptWorldId: 'mine/v1', ...sender}, reply => done(structuredClone(reply))), true));
  return {ask, calls, data};
}

test('the worker names the boost by the world, and the browser decides each call', async () => {
  const {ask, calls} = start();
  const reply = await ask({method: 'spaces.list', args: [], boost: 'other', boostId: 'other'});
  assert.deepEqual(reply, {ok: true, value: 'spaces.list of mine/v1'});
  assert.deepEqual(calls, [['mine/v1', 'D', 'spaces.list', []]]);
  for (const sender of [{userScriptWorldId: undefined}, {userScriptWorldId: 'mine'}, {documentId: undefined}, {id: 'another'}]) {
    const refused = await ask({method: 'spaces.list', args: []}, sender);
    assert.equal(refused.ok, false);
  }
  assert.equal(calls.length, 1, 'nothing was asked of the browser for those');
  assert.equal((await ask({method: 'history.search', args: []})).ok, false, 'not a method a boost has');
  assert.equal((await ask({method: 'spaces.list'})).ok, false);
});

test('a boost keeps its own data, up to 1 MiB, and only while it runs in the document that asks', async () => {
  const {ask, data} = start({allowed: boost => boost !== 'stopped/v1'});
  assert.deepEqual(await ask({method: 'storage.set', args: ['k', {a: 1}]}), {ok: true, value: undefined});
  await ask({method: 'storage.set', args: ['__proto__', 'p']});
  assert.deepEqual((await ask({method: 'storage.get', args: ['k']})).value, {a: 1});
  assert.equal((await ask({method: 'storage.get', args: ['__proto__']})).value, 'p');
  assert.equal((await ask({method: 'storage.get', args: ['k']}, {userScriptWorldId: 'theirs/v1'})).value, undefined, 'another boost has another store');
  assert.equal((await ask({method: 'storage.get', args: ['k']}, {userScriptWorldId: 'stopped/v1'})).ok, false);
  assert.deepEqual((await ask({method: 'storage.get', args: ['k']}, {userScriptWorldId: 'mine/v2'})).value, {a: 1}, 'another version of the boost has the same store');
  await ask({method: 'storage.remove', args: ['k']});
  assert.equal((await ask({method: 'storage.get', args: ['k']})).value, undefined);
  const big = await ask({method: 'storage.set', args: ['big', 'x'.repeat(1024 * 1024)]});
  assert.match(big.error, /QUOTA/);
  assert.ok(!('big' in data.get('boost:mine')));
  // Writes that arrive together each keep the others.
  await Promise.all([1, 2, 3].map(n => ask({method: 'storage.set', args: [`n${n}`, n]})));
  assert.deepEqual([1, 2, 3].map(n => data.get('boost:mine')[`n${n}`]), [1, 2, 3]);
});

test('the script runs only where the frame itself is an HTML document, inside a function', () => {
  const source = read('chromium/crescent/superboost_shim.cc');
  const body = source.slice(source.indexOf('std::string SuperBoostGuardedCode'));
  const literals = body.slice(body.indexOf('return ') + 7, body.indexOf(';\n}')).match(/"(?:[^"\\]|\\.)*"|\bcode\b/g);
  assert.equal(literals.filter(part => part === 'code').length, 1);
  const guarded = code => literals.map(part => part === 'code' ? code : JSON.parse(part)).join('');
  const run = contentType => {
    const context = vm.createContext({document: {contentType}});
    vm.runInContext(guarded("var kept = 1; globalThis.ran = true; if (kept) return; // a trailing comment"), context);
    return [context.ran === true, context.kept];
  };
  for (const type of ['text/html', 'application/xhtml+xml']) assert.deepEqual(run(type), [true, undefined]);
  for (const type of ['text/plain', 'application/json', 'image/svg+xml', 'application/pdf']) assert.deepEqual(run(type), [false, undefined]);
});
