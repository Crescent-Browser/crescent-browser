// Live regression check: a welcome-page message sent without its callback id is ignored, never a browser crash.
// Headless, a throwaway Profile and an empty import source root, so nothing of the person's is read.
// setDefaultBrowser and openCloudCheckout are left out: the first asks the system before it answers, the second opens a payment page, and every message goes through the same check. localNetworkStatus and
// openLocalNetworkSettings are in: without a callback id they do nothing (no probe, no System Settings window).
//   node tools/chromium-onboarding-messages-smoke.mjs [browser binary] [report]
import assert from 'node:assert/strict';
import {mkdir, mkdtemp, readFile, realpath, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {dirname, resolve} from 'node:path';
import {findTestBrowser, launchTestBrowser} from './chromium-test-process.mjs';

const browser = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3] || 'build/chromium-onboarding-messages-result.json';
const pause = ms => new Promise(r => setTimeout(r, ms));
const messages = ['accountSetup', 'hubRoutes', 'emailAuth', 'socialAuth', 'cancelSocialAuth', 'refreshSocialProviders', 'seedFavorites', 'setAdsAndTrackers', 'getState', 'getAppearance', 'getGuide', 'getLiveFacts', 'addSpaces', 'setMode', 'setLayout', 'setTheme', 'editTheme', 'detectSources',
  'previewSources', 'openImport', 'getImportProgress', 'getImportedSources', 'importSheetOpen', 'importRuns', 'setNotifications', 'setThirdPartyCookies', 'getDefaultBrowser',
  'defaultBrowserReturned', 'localNetworkStatus', 'openLocalNetworkSettings', 'finish',
  // The messages of the Crescent Cloud and first-pull steps (cloudEntitlement and pullFacts only read; the pull ones answer only to a callback id). openCloudCheckout is left out as well as
  // setDefaultBrowser: it opens a payment page in the person's browser.
  'macSyncChoice', 'pullFacts', 'cloudEntitlement', 'pullTryAgain', 'pullOpenNow'];
const directory = await realpath(await mkdtemp(resolve(tmpdir(), 'crescent-welcome-messages-')));
await mkdir(resolve(directory, 'sources'));
await mkdir(resolve(directory, 'Default'));
await writeFile(resolve(directory, 'Default/Preferences'), JSON.stringify({
  download: {default_directory: resolve(directory, 'downloads'), prompt_for_download: false}}));
// Welcome is driven from a tab here (the page-level QA way): the app moves such a tab to the setup window, which would end this page's debugger session, so the guard is turned off
// with --crescent-allow-welcome-tab (see chromium-standalone-onboarding-qa.mjs for the guard itself).
const running = launchTestBrowser(browser, directory, null, 'Default', ['--headless=new', '--force-renderer-accessibility', '--crescent-allow-welcome-tab',
  '--disable-features=MacAppCodeSignClone', `--crescent-import-source-root=${resolve(directory, 'sources')}`]);
const report = {pass: false, sent: []};
let socket;
try {
  let endpoint;
  for (let i = 0; i < 300 && !endpoint; i++, await pause(100)) {
    const lines = await readFile(resolve(directory, 'DevToolsActivePort'), 'utf8').catch(() => '');
    const [debugPort, path] = lines.trim().split('\n');
    if (path) endpoint = `ws://127.0.0.1:${debugPort}${path}`;
  }
  assert.ok(endpoint, 'The test browser did not open its debugger: ' + running.output().slice(-2000));
  socket = new WebSocket(endpoint);
  await new Promise((ok, bad) => {socket.onopen = ok; socket.onerror = bad;});
  let next = 0;
  const pending = new Map();
  socket.onmessage = event => {
    const message = JSON.parse(event.data), request = pending.get(message.id);
    if (!request) return;
    pending.delete(message.id); clearTimeout(request.timer);
    message.error ? request.bad(new Error(JSON.stringify(message.error))) : request.ok(message.result);
  };
  socket.onclose = () => {for (const request of pending.values()) request.bad(new Error('the browser went away'));};
  const send = (method, params = {}, sessionId) => new Promise((ok, bad) => {
    const id = ++next, timer = setTimeout(() => {pending.delete(id); bad(new Error(method + ' timed out'));}, 10000);
    pending.set(id, {ok, bad, timer});
    socket.send(JSON.stringify({id, method, params, sessionId}));
  });
  const {targetId} = await send('Target.createTarget', {url: 'chrome://crescent-welcome/'});
  const {sessionId} = await send('Target.attachToTarget', {targetId, flatten: true});
  const evaluate = async expression => (await send('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true}, sessionId)).result.value;
  for (let i = 0; i < 100 && await evaluate('document.readyState').catch(() => '') !== 'complete'; i++) await pause(100);
  for (const message of messages) {
    report.sent.push(message);
    await evaluate(`chrome.send(${JSON.stringify(message)}, [])`);
    await pause(400);
    await send('Browser.getVersion');
  }
  // The page still answers a well-formed message.
  const state = await evaluate(`new Promise(done => {
    const earlier = window.cr.webUIResponse;
    window.cr.webUIResponse = (id, ok, value) => id === 'probe' ? done(ok && !!value) : earlier(id, ok, value);
    chrome.send('getState', ['probe']);
  })`);
  assert.equal(state, true, 'The welcome page no longer answers');
  const invalidEmailAuth = await evaluate(`new Promise(done => {
    const earlier = window.cr.webUIResponse;
    window.cr.webUIResponse = (id, ok, value) => id === 'email-probe'
      ? done(ok && value === 'invalidInput') : earlier(id, ok, value);
    chrome.send('emailAuth', ['email-probe', 'signin', '', '', '']);
  })`);
  assert.equal(invalidEmailAuth, true, 'Malformed sign-in must finish without contacting the account service');
  const probe = (name, args) => evaluate(`new Promise(done => {
    const earlier = window.cr.webUIResponse;
    window.cr.webUIResponse = (id, ok, value) => {
      if (id !== 'social-probe') return earlier(id, ok, value);
      window.cr.webUIResponse = earlier;
      done({ok, value});
    };
    chrome.send(${JSON.stringify(name)}, ['social-probe', ...${JSON.stringify(args)}]);
  })`);
  assert.deepEqual(await probe('socialAuth', ['unsupported-provider']), {ok: true, value: 'invalidInput'});
  assert.deepEqual(await probe('socialAuth', ['google', 'https://example.invalid']), {ok: true, value: 'invalidInput'});
  assert.deepEqual(await probe('socialAuth', [true]), {ok: true, value: 'invalidInput'});
  assert.deepEqual(await probe('cancelSocialAuth', []), {ok: true, value: false});
  // Where the browser can sign in with a provider (macOS and Windows), a real one is never asked for: it opens the provider's page in the person's browser.
  if (!['darwin', 'win32'].includes(process.platform)) {
    assert.deepEqual(await probe('socialAuth', ['apple']), {ok: true, value: 'unavailable'});
  }
  report.pass = true;
} catch (error) {
  report.error = `after ${report.sent.at(-1) || 'start'}: ${error.message}`;
  report.fatal = (running.output().match(/(FATAL|Check failed)[^\n]*/g) || []).slice(0, 1);
} finally {
  socket?.close();
  await running.stop();
  await rm(directory, {recursive: true, force: true, maxRetries: 5});
}
await mkdir(dirname(resolve(reportPath)), {recursive: true});
await writeFile(reportPath, JSON.stringify(report, null, 2) + '\n');
console.log(JSON.stringify(report, null, 2));
process.exitCode = report.pass ? 0 : 1;
