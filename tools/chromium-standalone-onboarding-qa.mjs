// Copyright 2026 Crescent Authors. MIT License.
// Exercise the actual first-run host and the startup continuation with only a
// temporary Profile. Use --headed to check macOS's normal launch and resume.
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {mkdtemp, mkdir, readFile, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {pathToFileURL} from 'node:url';
import {join, resolve} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';
import * as welcomeChecks from './welcome-route-checks.mjs';
import * as hubChecks from './welcome-hub-checks.mjs';

const app = await findTestBrowser(process.argv[2]);
const headed = process.argv.includes('--headed');
const output = process.argv.indexOf('--out');
const dir = await mkdtemp(join(tmpdir(), 'crescent-standalone-'));
const welcome = 'chrome://crescent-welcome/';
const guide = welcome + 'guide';
const destination = pathToFileURL(join(dir, 'launch.html')).href;
let child, browser, port, log = '';
async function until(read, label) {
  for (let n = 0; n < 150; ++n) {
    try {
      const value = await read();
      if (value) return value;
    } catch (error) {
      // A normal navigation can replace the execution context between two
      // polls. Retry the observation; never repeat a click or an assertion.
      if (!/Inspected target navigated or closed|Cannot find (default execution context|context with specified id)|Execution context was destroyed/.test(error.message)) throw error;
    }
    if (child?.exitCode != null || child?.signalCode) break;
    await pause(100);
  }
  const targets = browser ? (await pages().catch(() => [])).map(t => [t.type, t.url]) : [];
  throw Error(label + ': ' + JSON.stringify(targets) + '\n' + log.slice(-1200));
}
async function launch(...urls) {
  const active = join(dir, 'DevToolsActivePort');
  await rm(active, {force: true});
  child = spawn(app, [`--user-data-dir=${dir}`, '--remote-debugging-port=0',
    '--remote-debugging-address=127.0.0.1', '--disable-background-networking',
    '--use-mock-keychain', '--no-default-browser-check', ONLY_LOCAL_HOSTS,
    '--disable-features=SystemNotifications,MacAppCodeSignClone',
    `--crescent-import-source-root=${join(dir, 'empty-sources')}`,
    ...(headed ? [] : ['--headless=new', '--force-first-run']), ...urls],
    {stdio: ['ignore', 'ignore', 'pipe']});
  child.stderr.on('data', chunk => { log = (log + chunk).slice(-6000); });
  const info = await until(async () => (await readFile(active, 'utf8').catch(() => '')).trim() || null, 'Missing debugger');
  const [number, endpoint] = info.split('\n');
  port = number;
  browser = await connectCDP(`ws://127.0.0.1:${port}${endpoint}`);
}
async function pages() {
  return (await browser.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page' || t.url === welcome);
}
async function setup() {
  const target = await until(async () => (await pages()).find(t => t.url === welcome), 'Missing standalone welcome');
  const {evaluate, sessionId} = await attach(target.targetId);
  await until(() => evaluate("document.body?.dataset.ready === 'true'"), 'Welcome did not initialize');
  assert.equal(await evaluate('window.crescentWelcome.server.standalone'), true);
  assert.deepEqual((await pages()).map(t => t.url), [welcome], 'A browsing tab opened during setup');
  return {evaluate, sessionId, target};
}
async function attach(targetId) {
  const {sessionId} = await browser.send('Target.attachToTarget', {targetId, flatten: true});
  const evaluate = async (expression, userGesture = false) => {
    const r = await browser.send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true, userGesture}, sessionId);
    assert.ok(!r.exceptionDetails, r.exceptionDetails?.exception?.description);
    return r.result.value;
  };
  return {evaluate, sessionId};
}
async function closeApp() {
  if (!child) return;
  if (browser) {
    browser.send('Browser.close').catch(() => {});
    for (let i = 0; i < 60 && child.exitCode === null && !child.signalCode; i++) await pause(100);
    browser.close();
    browser = null;
  }
  if (child.exitCode === null && !child.signalCode) {
    const exited = new Promise(resolveExit => child.once('exit', resolveExit));
    child.kill('SIGTERM');
    await exited;
  }
  child = null;
}
async function shot(name, sessionId) {
  if (output === -1) return;
  const out = resolve(process.argv[output + 1]);
  await mkdir(out, {recursive: true});
  const {data} = await browser.send('Page.captureScreenshot', {format: 'png'}, sessionId);
  await writeFile(join(out, name + '.png'), Buffer.from(data, 'base64'));
}
// A picture of the whole page of a step whose buttons sit below the usual window: taller for one picture, then the window as it was.
async function tallShot(name, sessionId, width = 930, height = 540) {
  await browser.send('Emulation.setDeviceMetricsOverride', {width, height: 900, deviceScaleFactor: 1, mobile: false}, sessionId);
  await pause(300);
  await shot(name, sessionId);
  await browser.send('Emulation.setDeviceMetricsOverride', {width, height, deviceScaleFactor: 1, mobile: false}, sessionId);
}
const readPreferences = async () => JSON.parse(await readFile(join(dir, 'Default', 'Preferences'), 'utf8'));
async function assertWelcomeLibrary(previousFolderId) {
  const prefs = await readPreferences();
  const welcomeState = prefs.crescent?.onboarding?.library;
  assert.equal(welcomeState?.guide_seeded, true);
  assert.equal(welcomeState?.pending_pins, undefined, 'The one-time pin queue should be consumed');
  const secure = await readFile(join(dir, 'Default', 'Secure Preferences'), 'utf8').then(JSON.parse, error => {
    if (error.code === 'ENOENT') return {};
    throw error;
  });
  const folders = prefs.crescent?.sidebar_folders?.folders?.filter(folder => folder.local_welcome);
  assert.equal(folders?.length, 1, 'Expected one native welcome folder');
  const folder = folders[0];
  assert.equal(folder.name, 'Welcome to Crescent Browser');
  if (previousFolderId) assert.equal(folder.id, previousFolderId, 'Setup replay replaced the welcome folder');
  const pins = secure.pinned_tabs ?? prefs.pinned_tabs ?? [];
  const guidePins = pins.filter(pin => pin['crescent.folder_id.v1'] === folder.id);
  assert.deepEqual(guidePins.map(pin => pin.url), [guide, guide + '#film', guide + '#keys', guide + '#sync']);
  assert.equal(pins.filter(pin => pin.url === 'https://github.com/' && pin['crescent.favorite.v1']).length, 1);
  // Only the sites left on the Favorites step, in the order it showed them.
  const offered = ['https://calendar.google.com/', 'https://mail.google.com/', 'https://app.slack.com/', 'https://notion.so/',
                   'https://github.com/', 'https://figma.com/', 'https://open.spotify.com/', 'https://youtube.com/'];
  assert.deepEqual(pins.filter(pin => pin['crescent.favorite.v1'] && offered.includes(pin.url)).map(pin => pin.url),
                   ['https://github.com/', 'https://mail.google.com/']);
  return folder.id;
}
try {
  await writeFile(join(dir, 'launch.html'), '<title>Startup destination</title>');
  await launch();
  const interrupted = await setup();
  // Drive account responses with a synthetic account so QA never signs in or
  // touches an actual Hub. The startup gate and JavaScript bridge stay native.
  const account = interrupted.evaluate;
  await account(`(() => {
    const send = chrome.send.bind(chrome);
    const email = 'onboarding@example.invalid';
    const password = 'synthetic-onboarding-password';
    const name = 'Synthetic Account';
    const field = id => document.getElementById(id);
    window.qaAccount = {
      state: 'guest', calls: [], paired: false, stallLookup: false, macSync: null, macSyncChoices: [],
      emailResult: 'invalid', afterSignIn: 'choose', validPayload: true, stallEmail: false,
      socialResult: 'failed', stallSocial: false,
      // The Hub's answer to a claim or a check says whether this Mac may undo its unfinished setup (qaAccount.canRelease / canReleaseStart are the
      // Hub's truth), and this Mac only knows what such an answer told it (learnedRelease / learnedStart). A Hub without that feature
      // (serverCanRelease = false) never says so, whatever the setup state.
      serverCanRelease: true, learnedRelease: false, learnedStart: false,
      // Opt-in model of the client replica this Mac saved when it paired (the native kAccountReplicaPref and the Crescent Sync Client folder):
      // pairing saves it, the Hub's answer 'choose' (no Hub registered any more) removes it, and claiming a Hub is refused while it exists or while
      // several Profiles are signed in (profiles != 1). Real removal is native (DesktopSyncJoin::ForgetAccountReplica); this fake only keeps the
      // page honest about the answers it gets in each case. keepReplica: the Hub could not be asked, so nothing is judged.
      modelReplica: false, savedReplica: false, keepReplica: false, profiles: 1, claimConflict: '', forgotten: 0,
      fill({mismatch = false} = {}) {
        field('setup-email-address').value = email;
        if (!field('setup-name').disabled) field('setup-name').value = name;
        if (!field('setup-password').disabled) field('setup-password').value = password;
        if (!field('setup-confirm-password').disabled) {
          field('setup-confirm-password').value = mismatch ? password + '!' : password;
        }
      },
    };
    chrome.send = (name, args) => {
      if (name === 'emailAuth') {
        const [, mode, address, secret, displayName] = args;
        qaAccount.calls.push([name, mode]);
        qaAccount.validPayload &&= address === email &&
          secret === (mode === 'reset' ? '' : password) &&
          displayName === (mode === 'signup' ? 'Synthetic Account' : '');
        const result = qaAccount.emailResult;
        const reply = () => {
          if (result === 'signedIn') qaAccount.state = qaAccount.afterSignIn;
          cr.webUIResponse(args[0], true, result);
        };
        if (qaAccount.stallEmail) qaAccount.finishEmail = reply;
        else reply();
        return;
      }
      qaAccount.calls.push([name, ...args.slice(1)]);
      if (name === 'socialAuth') {
        const reply = (result = qaAccount.socialResult) => {
          if (result === 'signedIn') qaAccount.state = qaAccount.afterSignIn;
          qaAccount.finishSocial = null;
          cr.webUIResponse(args[0], true, result);
        };
        if (qaAccount.stallSocial) qaAccount.finishSocial = reply;
        else reply();
        return;
      }
      if (name === 'cancelSocialAuth') {
        const active = !!qaAccount.finishSocial;
        qaAccount.finishSocial?.('cancelled');
        cr.webUIResponse(args[0], true, active);
        return;
      }
      if (name === 'refreshSocialProviders') {
        cr.webUIListenerCallback('social-providers-changed', ['google']);
        cr.webUIResponse(args[0], true, true);
        return;
      }
      if (name === 'macSyncChoice') {
        qaAccount.macSyncChoices.push(args[1]);
        if (qaAccount.macSync?.state === 'choose') qaAccount.macSync = {...qaAccount.macSync, state: args[1] === 'merge' ? 'linking' : 'needsWindow'};
        cr.webUIResponse(args[0], true, qaAccount.macSync || {state: 'off'});
        return;
      }
      if (name !== 'accountSetup') return send(name, args);
      const action = args[1];
      let refused = '';
      if (qaAccount.modelReplica && ['lookup', 'retry'].includes(action) && qaAccount.state === 'choose' && qaAccount.profiles === 1 &&
          qaAccount.savedReplica && !qaAccount.keepReplica) {
        qaAccount.savedReplica = false;
        qaAccount.forgotten++;
      }
      if (action === 'claim' && qaAccount.modelReplica) {
        refused = qaAccount.profiles !== 1 ? 'profiles' : qaAccount.savedReplica ? 'relationship' : qaAccount.claimConflict;
      }
      if (refused) qaAccount.state = 'conflict';
      else if (action === 'claim' || action === 'resumeHost') qaAccount.state = qaAccount.startResult || 'recoveryKit';
      if (qaAccount.modelReplica && ['connecting', 'hubOffline', 'connected'].includes(qaAccount.state)) qaAccount.savedReplica = true;
      // 2026-12-06: an account that has a Hub has no "Use without multi-device sync" and no stop. The only other way forward is signing out (native: CloudAccount::SignOut), which answers "loading"
      // and then the sign-in step ("guest").
      if (action === 'signOut') qaAccount.state = 'guest';
      if (action === 'retryStart') qaAccount.state = qaAccount.retryResult || 'recoveryKit';
      if (action === 'release' || action === 'releaseStart') qaAccount.state = qaAccount.releaseResult || 'choose';
      if (action === 'local') qaAccount.state = 'local';
      if (action === 'copyKit') qaAccount.state = 'kitCopied';
      if (action === 'saveKit') qaAccount.state = qaAccount.fileResult;
      if (action === 'confirmKit') qaAccount.state = 'host';
      if (action === 'verifyRoute') qaAccount.state = 'connected';
      if (action === 'retryEnrollment') qaAccount.state = 'connecting';
      const reply = (state = qaAccount.state) => {
        // What this Mac learns only from an answer of the Hub (a claim, a check, a start again), never from the page.
        const withHub = ['claim', 'resumeHost', 'retryStart', 'lookup', 'retry', 'release', 'releaseStart'].includes(action);
        const holds = ['resumeHost','starting','hostError','recoveryKit','kitCopied','kitFileError','kitFileSaved','releasePending','releaseFailed'].includes(state);
        if (withHub) {
          qaAccount.learnedRelease = qaAccount.serverCanRelease && !!qaAccount.canRelease && holds;
          qaAccount.learnedStart = qaAccount.serverCanRelease && !!qaAccount.canReleaseStart && holds;
        }
        cr.webUIResponse(args[0], true, {
        state,
        ...(state === 'conflict' ? {conflict: refused || (qaAccount.profiles !== 1 ? 'profiles' : qaAccount.savedReplica ? 'relationship' : 'other')} : {}),
        canRelease: qaAccount.learnedRelease && ['resumeHost','hostError','recoveryKit','kitCopied','kitFileError','kitFileSaved','releasePending','releaseFailed'].includes(state),
        canReleaseStart: qaAccount.learnedStart && ['starting', 'hostError', 'releaseFailed', 'releasePending'].includes(state),
        recoveryKitAvailable: ['recoveryKit', 'kitCopied', 'kitFileError', 'kitFileSaved'].includes(state),
        recoveryKitSaved: state === 'host',
        hubFinished: !!qaAccount.hubFinished && ['starting', 'hostError', 'host', 'initialized'].includes(state),
        routeAvailable: qaAccount.paired || state === 'connected',
        paired: qaAccount.paired,
        // Native joined: this Mac finished its first full pull from the Hub (kept on disk), whether or not the Hub answers now. Tests set it.
        joined: !!qaAccount.joined,
        ...(qaAccount.macSync ? {macSync: qaAccount.macSync} : {}),
        routeVerified: state === 'connected',
        routeKind: state === 'connected' ? 'tailscale' : '',
        endpoint: state === 'connected' ? '100.70.80.90:5167' : '',
        });
      };
      if (action === 'lookup' && qaAccount.holdLookup) {
        qaAccount.holdLookup = false;
        qaAccount.finishLookup = reply;
      } else if (action === 'lookup' && qaAccount.stallLookup) {
        qaAccount.stallLookup = false;
        setTimeout(reply, 200);
      } else {
        reply(forced);
      }
    };
    window.crescentWelcome.show(1);
  })()`);
  // The checklist (step 16) stands between a Hub choice and what follows it. Waiting for any other step presses its Continue (a second time when
  // the first only warned that a needed row is off), so the walk below goes on; assertChecklist checks the checklist itself where it matters.
  const pressChecklistContinue = `(() => { const go = document.getElementById('check-continue'); go.click();
    if (window.crescentWelcome.step === 16 && !document.getElementById('check-warning').hidden) go.click(); })()`;
  const accountStep = n => until(async () => {
    if (n !== 16 && await account('window.crescentWelcome.step === 16')) await account(pressChecklistContinue);
    return account('window.crescentWelcome.step === ' + n);
  }, 'Missing account route step ' + n);
  const accountClick = selector => account(`document.querySelector(${JSON.stringify(selector)}).click()`);
  const checklistRows = {
    host: ['defaultBrowser', 'login', 'notifications'], other: ['defaultBrowser', 'login', 'notifications'],
    cloud: ['defaultBrowser', 'cloudHub', 'login', 'notifications'], local: ['defaultBrowser', 'notifications'],
  };
  const assertChecklist = async kind => {
    await accountStep(16);
    assert.equal(await account('window.crescentWelcome.checklist.kind'), kind, 'The wrong checklist for this Hub choice');
    // Local network access appears only in a browser that answers it (and only for the Hub choices that need it).
    const rows = await account("[...document.querySelectorAll('#checklist [data-row]')].map(row => row.dataset.row).filter(row => row !== 'localNetwork')");
    assert.deepEqual(rows, checklistRows[kind], 'The checklist rows for ' + kind);
    assert.ok(await account("document.querySelector('#checklist .check-hero [data-check]') !== null || document.querySelector('[data-row=defaultBrowser] .pill')"),
      'The default browser comes first, as the hero row');
    assert.ok(await account("!document.getElementById('showcase').hidden"), 'The checklist shows its pictures on the right');
  };
  const accountMessage = value => until(
    () => account(`document.getElementById('setup-email-status').textContent.includes(${JSON.stringify(value)})`),
    'Expected account feedback was missing');
  const submitAccount = result => account(`qaAccount.emailResult = ${JSON.stringify(result)};
    qaAccount.fill(); document.getElementById('setup-email').requestSubmit()`);
  const socialAvailable = await account('!!crescentWelcome.server.socialAuthAvailable');
  assert.equal(socialAvailable, process.platform === 'darwin');
  const socialReady = () => until(() => account("!document.getElementById('setup-social').hidden && !document.getElementById('setup-open-email').disabled"),
    'Sign-in options were not ready');
  const socialMessage = value => until(
    () => account(`document.getElementById('setup-social-status').textContent.includes(${JSON.stringify(value)})`),
    'Expected provider feedback was missing');
  const emailReady = async () => {
    if (socialAvailable && await account("document.getElementById('setup-email').hidden")) {
      await socialReady();
      await accountClick('#setup-open-email');
    }
    await until(() => account("!document.getElementById('setup-signin').closest('[hidden]') && !document.getElementById('setup-signin').matches(':disabled')"),
      'Direct account form was not ready');
  };


  // First page, right side: the animated logo first, then a three-slide highlights
  // carousel. The sync mode switch belongs to the Hub step (checked there).
  const sid = interrupted.sessionId;
  const motion = value => browser.send('Emulation.setEmulatedMedia',
    {features: value ? [{name: 'prefers-reduced-motion', value}] : []}, sid);
  const introSlide = "document.querySelector('#intro-tour [aria-pressed=true]').dataset.intro";
  const visible = id => `!!document.getElementById('${id}').getClientRects().length`;
  // The slide must stay put for the whole wait. Sampling matters: three rotations of a
  // three-slide carousel land on the same slide again.
  const holds = async (expected, label) => {
    for (let n = 0; n < 14; n++) {
      assert.equal(await account(introSlide), expected, label);
      await pause(100);
    }
  };
  await motion('no-preference');
  await browser.send('Input.dispatchMouseEvent', {type: 'mouseMoved', x: 4, y: 35}, sid);
  assert.equal(await account('crescentWelcome.step'), 1);
  assert.ok(await account(`document.getElementById('sync-tour').hidden && !${visible('sync-tour')} &&
    !document.querySelector('#sync-tour .tour-choices').getClientRects().length &&
    ![...document.querySelectorAll('.right button')].some(b => b.getClientRects().length && /This Mac only|Personal Hub|Cloud/.test(b.textContent))`),
    'Step 1 still shows the sync mode switch');
  assert.ok(await account(`(() => {
    const b = document.getElementById('logo-button');
    const left = document.querySelector('.left');
    return b.tagName === 'BUTTON' && b.type === 'button' && ${visible('logo-button')} &&
      b.getAttribute('aria-label') === 'See what Crescent Browser does' &&
      !!(left.compareDocumentPosition(b) & Node.DOCUMENT_POSITION_FOLLOWING) &&
      document.getElementById('intro-tour').hidden && !document.getElementById('mark').hidden &&
      document.getElementById('logo-hint').textContent.includes('Click');
  })()`), 'Step 1 has no logo button');
  assert.equal(await account('crescentWelcome.introIntervalMs'), 6000);
  await shot('intro-logo', sid);
  const focusBefore = await account('document.activeElement.id');
  await account("document.getElementById('logo-button').click()");
  await until(() => account("document.getElementById('intro').dataset.state === 'tour'"), 'The logo did not start the carousel');
  assert.equal(await account('document.activeElement.id'), focusBefore, 'The carousel stole focus');
  assert.deepEqual(await account("[...document.querySelectorAll('#intro-tour [data-intro]')].map(b => b.textContent)"),
    ['Spaces', 'Pins', 'Sync']);
  assert.ok(await account(`${visible('intro-tour')} && !${visible('logo-button')} && document.getElementById('mark').hidden &&
    ${introSlide} === 'spaces' && document.querySelector('[data-intro-slide=spaces]').hasAttribute('data-active') &&
    [...document.querySelectorAll('[data-intro-slide]:not([data-active])')].every(slide => slide.inert)`));
  assert.match(await account("document.querySelector('[data-intro-slide=spaces] h3').textContent"), /A Space for each part of your life/);
  assert.ok(await account("!document.body.textContent.includes('hold the Spaces button')"));
  await pause(700);
  await shot('intro-spaces', sid);
  // The carousel rotates by itself (the interval is shortened for QA) and the sign-in fields stay usable.
  await account('crescentWelcome.introIntervalMs = 400');
  await until(() => account(`${introSlide} === 'pins'`), 'The carousel did not advance by itself');
  assert.ok(await account("getComputedStyle(document.querySelector('[data-intro-slide=sync]')).transform !== 'none'"), 'Slides should slide when motion is allowed');
  await pause(700);
  await shot('intro-pins', sid);
  // Pointer over the panel pauses it, and so does a focused segment.
  const segment = await account(`(() => { const r = document.querySelector('[data-intro=spaces]').getBoundingClientRect(); return {x: r.x + r.width / 2, y: r.y + r.height / 2}; })()`);
  await browser.send('Input.dispatchMouseEvent', {type: 'mouseMoved', ...segment}, sid);
  const held = await account(introSlide);
  await holds(held, 'Pointer over the panel did not pause the carousel');
  await browser.send('Input.dispatchMouseEvent', {type: 'mouseMoved', x: 4, y: 35}, sid);
  await until(async () => (await account(introSlide)) !== held, 'The carousel did not resume after the pointer left');
  await account("document.querySelector('[data-intro=spaces]').focus()");
  const focused = await account(introSlide);
  await holds(focused, 'A focused segment did not pause the carousel');
  await account('document.activeElement.blur()');
  await until(async () => (await account(introSlide)) !== focused, 'The carousel did not resume after focus left');
  // Reduce Motion: no rotation and no sliding, only a cross-fade.
  await motion('reduce');
  await holds(await account(introSlide), 'Reduce Motion should disable carousel rotation');
  assert.ok(await account(`[...document.querySelectorAll('[data-intro-slide]')].every(slide => getComputedStyle(slide).transform === 'none')`), 'Reduce Motion should not slide');
  assert.equal(await account("getComputedStyle(document.querySelector('.intro-packet')).animationName"), 'none');
  await motion('no-preference');
  // Choosing a segment shows its slide and ends the rotation for good.
  for (const id of ['pins', 'sync', 'spaces']) {
    await accountClick(`#intro-tour [data-intro="${id}"]`);
    assert.equal(await account(introSlide), id);
    assert.ok(await account(`document.querySelector('[data-intro-slide=${id}]').hasAttribute('data-active') &&
      !document.querySelector('[data-intro-slide=${id}]').inert`));
  }
  await accountClick('#intro-tour [data-intro="sync"]');
  await account('document.activeElement.blur()');
  await browser.send('Input.dispatchMouseEvent', {type: 'mouseMoved', x: 4, y: 35}, sid);
  await holds('sync', 'The carousel kept rotating after a manual pick');
  await shot('intro-sync', sid);
  assert.match(await account("document.querySelector('[data-intro-slide=sync] p').textContent"), /Macs and your phone.*never leave each device/);
  await account('crescentWelcome.introIntervalMs = 6000');
  assert.ok(await account("document.getElementById('sync-tour').hidden"), 'The sync preview leaked onto step 1');
  await motion();

  // Import (step 2) and the optional VPN route (steps 10 and 11): page-level checks shared with the local page harness (tools/welcome-route-checks.mjs).
  // The native answers of the route are faked there (ROUTE_FAKE); the browser marks, the importer's own descriptions and every resource are the real ones.
  {
    const checkStats = {};
    const adapter = {
      assert, pause,
      page: expression => account(expression),
      click: selector => accountClick(selector),
      mouse: (x, y) => browser.send('Input.dispatchMouseEvent', {type: 'mouseMoved', x, y}, sid),
      motion: value => motion(value),
      until: (read, label) => until(read, label),
      shot: name => shot(name, sid),
      async show(step, role) {
        await account('crescentWelcome.show(2)');
        await accountStep(2);
        if (step === 2) return;
        await account(`qaAccount.state = ${JSON.stringify(step === 10 ? 'recoveryKit' : role === 'connecting' ? 'connecting' : 'connected')};
          crescentWelcome.show(${step})`);
        await accountStep(step);
      },
    };
    for (const [name, check] of Object.entries(welcomeChecks).filter(([key]) => key.startsWith('check'))) {
      await check(adapter);
      checkStats[name] = true;
    }
    assert.equal(Object.keys(checkStats).length, 11, 'Expected the eleven Welcome import and route check groups');
    // The Hub choices (an old Hub on this Mac, every refusal's own words, a reused Hub, a Hub Mac that finds its reservation gone): the page against a faked native side.
    const hubStats = {};
    for (const [name, check] of Object.entries(hubChecks).filter(([key]) => key.startsWith('check'))) {
      await check({...adapter, show: undefined});
      hubStats[name] = true;
    }
    assert.equal(Object.keys(hubStats).length, 5, 'Expected the five Welcome Hub-choice check groups');
    await account('qaHub.active = false');
    assert.ok(await account("qaRoute.calls.every(([action]) => ['describe', 'check', 'off', 'on'].includes(action))"));
    // The later flows meet a Hub that offers no VPN route.
    await account("qaRoute.vpn = {saved: false, provider: '', needsTyped: false, pill: 'setUp', detail: 'none'}; qaRoute.role = 'client'; qaRoute.hold = false; qaRoute.busyOnce = 0");
    await account("qaAccount.state = 'guest'; crescentWelcome.show(1)");
    await accountStep(1);
  }

  if (socialAvailable) {
    await account("cr.webUIListenerCallback('social-providers-changed', [])");
    await emailReady();
    await account(`document.getElementById('setup-email-address').value = 'draft@example.invalid';
      window.dispatchEvent(new Event('online'))`);
    assert.ok(await account(`!document.getElementById('setup-email').hidden &&
      document.getElementById('setup-email-address').value === 'draft@example.invalid' &&
      qaAccount.calls.at(-1).join() === 'refreshSocialProviders'`));
    await accountClick('#setup-close-email');
    await socialReady();
    assert.deepEqual(await account(`[...document.querySelectorAll('[data-social-provider]:not([hidden])')]
      .map(button => button.dataset.socialProvider)`), ['google']);
    await account("cr.webUIListenerCallback('social-providers-changed', ['apple', 'google', 'microsoft'])");
    await socialReady();
    assert.deepEqual(await account(`[...document.querySelectorAll('#setup-social button[data-social-provider]')]
      .filter(button => !button.closest('[hidden]')).map(button => [button.dataset.socialProvider, button.textContent])`),
      [['apple', 'Continue with Apple'], ['google', 'Continue with Google'], ['microsoft', 'Continue with Microsoft']]);
    assert.ok(await account(`Promise.all([...document.querySelectorAll('[data-social-provider] img')]
      .map(image => image.decode())).then(() => true)`), 'Provider logos did not decode from local WebUI resources');
    assert.ok(await account("document.getElementById('setup-email').hidden && !document.getElementById('setup-continue').hidden"));
    await account(`qaAccount.stallSocial = true; document.querySelector('[data-social-provider="apple"]').click();
      document.querySelector('[data-social-provider="google"]').click();
      document.getElementById('setup-email').requestSubmit(); document.getElementById('setup-continue').click()`);
    await socialMessage('Finish signing in with Apple');
    assert.ok(await account(`qaAccount.calls.at(-1).join() === 'socialAuth,apple' && crescentWelcome.step === 1 &&
      [...document.querySelectorAll('[data-social-provider]')].every(button => button.disabled) &&
      document.activeElement.id === 'setup-cancel-social'`));
    await accountClick('#setup-cancel-social');
    await socialMessage('Sign-in cancelled');
    assert.equal(await account('document.activeElement.dataset.socialProvider'), 'apple');
    assert.ok(await account("qaAccount.calls.at(-1).join() === 'cancelSocialAuth' && document.getElementById('setup-cancel-social').hidden"));
    await account(`qaAccount.stallSocial = false; qaAccount.socialResult = 'unavailable'`);
    await accountClick('[data-social-provider="google"]');
    await socialMessage('option is unavailable');
    await account("qaAccount.socialResult = 'busy'");
    await accountClick('[data-social-provider="microsoft"]');
    await socialMessage('Another account request is in progress');
    await account("qaAccount.socialResult = 'offline'");
    await accountClick('[data-social-provider="microsoft"]');
    await socialMessage('Check your connection');
    await account("qaAccount.socialResult = 'failed'");
    await accountClick('[data-social-provider="google"]');
    await socialMessage('couldn’t complete sign-in');
    assert.deepEqual(await account("qaAccount.calls.filter(([name]) => name === 'socialAuth').map(([, provider]) => provider)"),
      ['apple', 'google', 'microsoft', 'microsoft', 'google']);
    await emailReady();
    assert.equal(await account('document.activeElement.id'), 'setup-email-address');
    await accountClick('#setup-close-email');
    await socialReady();
    assert.equal(await account('document.activeElement.id'), 'setup-open-email');
  } else {
    assert.ok(await account("document.getElementById('setup-social').hidden"));
  }
  await emailReady();
  await account(`qaAccount.fill(); document.getElementById('setup-email').submit();
    document.getElementById('setup-email').reset()`);
  assert.deepEqual((await pages()).map(t => t.url), [welcome], 'An unhandled form submit navigated');
  assert.ok(await account("qaAccount.calls.every(([name]) => name !== 'emailAuth')"));

  await submitAccount('invalid');
  await accountMessage('didn’t match');
  assert.ok(await account("document.getElementById('setup-password').value === ''"));
  await submitAccount('unverified');
  await accountMessage('verification link');

  await accountClick('[data-email-mode="signup"]');
  await account(`qaAccount.fill(); document.getElementById('setup-password').value = 'short';
    document.getElementById('setup-email').requestSubmit()`);
  await accountMessage('10–128 characters');
  assert.equal(await account("document.getElementById('setup-password').value"), 'short');
  await account(`qaAccount.fill({mismatch: true}); document.getElementById('setup-email').requestSubmit()`);
  await accountMessage('passwords don’t match');
  assert.ok(await account("qaAccount.calls.every(([name, mode]) => name !== 'emailAuth' || mode !== 'signup')"));
  await submitAccount('verifyEmail');
  await accountMessage('Check your inbox for a verification link');
  assert.ok(await account("document.getElementById('setup-name-field').hidden"));
  await accountClick('[data-email-mode="reset"]');
  assert.ok(await account("document.getElementById('setup-passwords').hidden"));
  await submitAccount('resetSent');
  await accountMessage('you’ll receive a reset link');

  await account("qaAccount.stallEmail = true");
  await submitAccount('signedIn');
  await account(`document.getElementById('setup-email').requestSubmit();
    document.getElementById('setup-continue').click();
    window.crescentWelcome.show(1)`);
  assert.ok(await account("qaAccount.calls.at(-1).join() === 'emailAuth,signin' && qaAccount.calls.filter(([name, mode]) => name === 'emailAuth' && mode === 'signin').length === 3 && window.crescentWelcome.step === 1"));
  assert.ok(await account("qaAccount.validPayload && document.getElementById('setup-password').value === ''"));
  await account("qaAccount.stallEmail = false; qaAccount.finishEmail()");
  await accountStep(9);
  // The signed-in "Continue to Hub setup" page is gone: the Hub decision is the
  // first screen after sign-in, and Back/Esc there have nowhere to loop to.
  assert.ok(await account(`!document.getElementById('account-forward') && !document.getElementById('hub-back') &&
    !document.body.textContent.includes('Continue to Hub setup')`));
  await account('qaAccount.beforeBack = qaAccount.calls.length; qaAccount.holdLookup = true; window.crescentWelcome.show(9)');
  await account("document.dispatchEvent(new KeyboardEvent('keydown', {key:'Escape', bubbles:true}))");
  await account('qaAccount.finishLookup()');
  await pause(300);
  assert.equal(await account('crescentWelcome.step'), 9, 'Back or Esc left the first Hub decision');
  assert.ok(await account("qaAccount.calls.slice(qaAccount.beforeBack).every(([name, action]) => name !== 'accountSetup' || action === 'lookup')"));
  // A slow Hub check after sign-in shows only the check, then goes straight to the decision.
  await account("qaAccount.state = 'guest'; window.crescentWelcome.show(1)");
  await emailReady();
  await account('qaAccount.finishLookup = null; qaAccount.holdLookup = true');
  await submitAccount('signedIn');
  await until(() => account("!!qaAccount.finishLookup && crescentWelcome.step === 1"), 'Deferred Hub lookup did not start after sign-in');
  assert.ok(await account(`document.getElementById('setup-message').textContent === 'Checking for your Hub…' &&
    document.getElementById('setup-email').hidden && document.getElementById('account-intro').hidden`));
  await account(`document.dispatchEvent(new KeyboardEvent('keydown', {key:'Escape', bubbles:true}))`);
  assert.equal(await account('crescentWelcome.step'), 1);
  await account('qaAccount.finishLookup()');
  await accountStep(9);
  // A Mac that starts already signed in skips the account page as well.
  await account("qaAccount.state = 'choose'; window.crescentWelcome.show(1)");
  await accountStep(9);
  assert.ok(await account("document.getElementById('setup-email').hidden && document.getElementById('setup-social').hidden"));
  // An offline check on an authenticated start keeps its retry on the account screen.
  await account("qaAccount.state = 'unavailable'; window.crescentWelcome.show(1)");
  await until(() => account("!document.getElementById('setup-retry').hidden"), 'Offline Hub check lost its retry');
  assert.equal(await account('crescentWelcome.step'), 1);
  await account("qaAccount.state = 'choose'");
  await accountClick('#setup-retry');
  await accountStep(9);
  // Crescent Cloud is a real option (selectable, labelled Paid) and the two own-Mac options say they are Free.
  assert.ok(await account("!document.querySelector('.hub-cloud').matches(':disabled') && document.getElementById('setup-cloud-tag').textContent === 'Paid' && document.getElementById('setup-host-tag').textContent === 'Free'"));
  assert.equal(await account("document.getElementById('hub-local').textContent"), 'Use without multi-device sync');
  assert.ok(await account("document.getElementById('intro').hidden && !document.getElementById('sync-tour').hidden"), 'Step 9 lost its sync mode switch');
  const tourChoice = id => `#sync-tour button[data-slide="${id}"]`;
  const currentTourSlide = "document.querySelector('#sync-tour [aria-pressed=true]').dataset.slide";
  const emulatedMotion = value => browser.send('Emulation.setEmulatedMedia',
    {features: value ? [{name: 'prefers-reduced-motion', value}] : []}, interrupted.sessionId);
  const pointAt = async selector => {
    const point = await account(`(() => {
      const r = document.querySelector(${JSON.stringify(selector)}).getBoundingClientRect();
      return {x: r.x + r.width / 2, y: r.y + r.height / 2};
    })()`);
    await browser.send('Input.dispatchMouseEvent', {type: 'mouseMoved', ...point}, interrupted.sessionId);
  };
  const assertPacketsMoving = label => until(() => account(`(async () => {
    const packet = document.querySelector('.tour-packet');
    const [animation] = packet.getAnimations();
    if (animation?.playState !== 'running') return false;
    const before = animation.currentTime;
    await new Promise(resolve => setTimeout(resolve, 100));
    return animation.currentTime > before && packet.getAnimations().includes(animation);
  })()`), label);
  await emulatedMotion('no-preference');
  assert.deepEqual(await account("[...document.querySelectorAll('#sync-tour button')].map(button => button.textContent)"),
    ['This Mac only', 'Personal Hub', 'Cloud']);
  assert.ok(await account("!document.getElementById('sync-tour').hidden && !document.getElementById('tour-laptop').hidden"));
  await shot('hub-choices', interrupted.sessionId);
  await account("qaAccount.tourStart = qaAccount.calls.length");
  for (const [id, nodes] of [['personal', 4], ['cloud', 5]]) {
    await accountClick(tourChoice(id));
    assert.deepEqual(await account(`[
      ${currentTourSlide},
      document.querySelectorAll('#tour-devices rect').length,
      document.querySelectorAll('#tour-edges line').length,
      document.querySelectorAll('#tour-edges use').length]`), [id, nodes, nodes - 1, nodes - 1]);
    await assertPacketsMoving(`Selected ${id} packets should move automatically`);
    await shot('hub-preview-' + id, interrupted.sessionId);
  }
  assert.equal(await account("document.getElementById('tour-title').textContent"), 'Crescent Cloud');
  const routeCopy = "document.getElementById('tour-copy').textContent";
  const bothRoutes = /same Wi-Fi or through a personal VPN such as Tailscale/;
  for (const [id, expected] of [['setup-host', 'This Mac · Hub'], ['setup-other', 'Other Mac · Hub'], ['hub-cloud-preview', 'Cloud Hub']]) {
    await pointAt('#' + id);
    await until(() => account(`[...document.querySelectorAll('#tour-devices text')].some(el => el.textContent===${JSON.stringify(expected)})`),
      'Hover did not preview '+id);
    if (id !== 'hub-cloud-preview') assert.match(await account(routeCopy), bothRoutes);
    await assertPacketsMoving(`Packets should keep moving while pointing at ${id}`);
    assert.equal(await account('crescentWelcome.step'), 9);
  }
  await browser.send('Input.dispatchMouseEvent', {type:'mouseMoved', x:4,y:35}, interrupted.sessionId);
  const focusedHost = "document.getElementById('tour-title').textContent";
  await account("document.getElementById('setup-other').focus()");
  assert.equal(await account(focusedHost), 'Your other Mac hosts the Hub');
  assert.match(await account(routeCopy), bothRoutes);
  await assertPacketsMoving('Packets should keep moving while the other-Mac choice has focus');
  await pause(5200);
  assert.equal(await account(focusedHost), 'Your other Mac hosts the Hub');
  await assertPacketsMoving('Packets should still be moving after a rotation interval');
  await pointAt('#setup-host');
  assert.equal(await account(focusedHost), 'This Mac hosts your Hub');
  await account(`document.querySelector('${tourChoice('personal')}').focus()`);
  assert.equal(await account(focusedHost), 'This Mac hosts your Hub');
  for (const type of ['keyDown', 'keyUp']) {
    await browser.send('Input.dispatchKeyEvent', {
      type, key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13,
      ...(type === 'keyDown' ? {text: '\r', unmodifiedText: '\r'} : {}),
    }, interrupted.sessionId);
  }
  assert.equal(await account(focusedHost), 'Personal Hub');
  await assertPacketsMoving('Packets should keep moving while the selected preview button has focus');
  await pointAt(tourChoice('personal'));
  await until(() => account(`${currentTourSlide} === 'cloud'`),
    'Sync preview did not rotate after activating and pointing at a preview button');
  await browser.send('Input.dispatchMouseEvent', {type: 'mouseMoved', x: 4, y: 35}, interrupted.sessionId);
  await account("document.getElementById('hub-local').focus()");
  assert.ok(await account("!document.getElementById('tour-laptop').hidden && document.querySelector('#tour-network').hasAttribute('hidden')"));
  assert.ok(await account("qaAccount.calls.slice(qaAccount.tourStart).every(([name, action]) => name !== 'accountSetup' || action === 'lookup')"));
  // Rotation resumes when engagement ends. Reduce Motion freezes the preview
  // and removes the moving packets while leaving the connections visible.
  await account("document.activeElement.blur()");
  await until(() => account(`${currentTourSlide} === 'personal' && !document.querySelector('#tour-network').hasAttribute('hidden')`),
    'Sync preview did not advance automatically');
  await emulatedMotion('reduce');
  assert.equal(await account("getComputedStyle(document.querySelector('.tour-packet')).animationName"), 'none');
  await pause(5200);
  assert.equal(await account(currentTourSlide), 'personal', 'Reduce Motion should disable carousel rotation');
  await emulatedMotion();
  // The loader shows no buttons for a normal start; after the patience a hung start gets two exits.
  const loaderExits = `(() => ['hub-start-retry', 'hub-start-local'].map(id => {
    const b = document.getElementById(id);
    return !!b.getClientRects().length && !b.disabled;
  }))()`;
  const loaderQuiet = `![...document.querySelectorAll('.step:not([hidden]) button')].some(b => b.getClientRects().length)`;
  const loaderCalls = `qaAccount.calls.slice(qaAccount.beforeLoader).filter(([n, a]) => n === 'accountSetup' && a !== 'lookup').map(([, a]) => a)`;
  await account(`qaAccount.canReleaseStart = true; qaAccount.startResult = 'starting'; qaAccount.retryResult = 'starting';
    qaAccount.stallLookup = true; crescentWelcome.hubStartPatience = 5000; window.crescentWelcome.show(9);
    document.getElementById('setup-host').click()`);
  await accountStep(13);
  assert.ok(await account(`document.activeElement.id === 'title-13' &&
    !document.querySelector('.hub-cloud').getClientRects().length &&
    !document.querySelector('.right').getClientRects().length && ${loaderQuiet} &&
    document.getElementById('hub-start-note').hidden`), 'The loader showed actions before the delay');
  await shot('local-hub-starting', interrupted.sessionId);
  await browser.send('Emulation.setEmulatedMedia', {features: [{name: 'prefers-reduced-motion', value: 'reduce'}]}, interrupted.sessionId);
  assert.equal(await account("getComputedStyle(document.querySelector('.hub-loader'), '::after').animationName"), 'none');
  await browser.send('Emulation.setEmulatedMedia', {features: []}, interrupted.sessionId);
  await until(() => account(loaderExits).then(v => v.every(Boolean)), 'The loader offered no exits after the delay');
  assert.equal(await account("document.getElementById('hub-start-retry').textContent"), 'Try again');
  assert.equal(await account("document.getElementById('hub-start-local').textContent"), 'Use without multi-device sync');
  assert.equal(await account('crescentWelcome.step'), 13, 'The hung start left the loader');
  assert.match(await account("document.getElementById('hub-start-note').textContent"), /taking longer than usual/);
  await shot('hub-start-stuck', interrupted.sessionId);
  // Try again restarts the same reservation (never a claim), and the loader waits quietly again.
  await account(`qaAccount.beforeLoader = qaAccount.calls.length; document.getElementById('hub-start-retry').click()`);
  await until(() => account(`${loaderCalls}.length === 1`), 'Try again sent nothing');
  assert.deepEqual(await account(loaderCalls), ['retryStart']);
  await until(() => account(`document.getElementById('hub-start-actions').hidden`), 'Try again left the actions up');
  assert.equal(await account('crescentWelcome.step'), 13);
  await until(() => account(loaderExits).then(v => v.every(Boolean)), 'The loader did not offer exits again after Try again');
  // A Hub that cannot be given back keeps both actions and says so; nothing goes local.
  await account(`qaAccount.releaseResult = 'releaseFailed'; qaAccount.beforeLoader = qaAccount.calls.length;
    document.getElementById('hub-start-local').click()`);
  await until(() => account(`${loaderCalls}.includes('releaseStart')`), 'Local-only did not release first');
  await pause(300);
  assert.deepEqual(await account(loaderCalls), ['releaseStart']);
  assert.equal(await account('crescentWelcome.step'), 13, 'A failed release left the loader');
  assert.deepEqual(await account(loaderExits), [true, true], 'A failed release lost an action');
  assert.match(await account("document.getElementById('hub-start-note').textContent"), /couldn’t undo this Hub setup/);
  await shot('hub-start-release-failed', interrupted.sessionId);
  // A start that reports an error shows both actions at once, without waiting.
  await account("qaAccount.retryResult = 'hostError'; document.getElementById('hub-start-retry').click()");
  await until(() => account("document.getElementById('title-13').textContent === 'Your Personal Hub didn’t start.'"), 'A failed start was not reported on the loader');
  assert.equal(await account('crescentWelcome.step'), 13);
  assert.deepEqual(await account(loaderExits), [true, true]);
  assert.ok(await account("document.getElementById('hub-loader').hidden"));
  await shot('hub-start-error', interrupted.sessionId);
  // Giving the Hub back, then going local-only.
  await account(`delete qaAccount.releaseResult; qaAccount.beforeLoader = qaAccount.calls.length;
    document.getElementById('hub-start-local').click()`);
  await accountStep(2);
  assert.deepEqual(await account(loaderCalls), ['releaseStart', 'local']);
  // Try again from an error (no delay needed) lands on the Recovery Kit.
  await account(`qaAccount.state = 'hostError'; qaAccount.canReleaseStart = true; delete qaAccount.startResult;
    qaAccount.retryResult = 'starting'; qaAccount.stallLookup = false; window.crescentWelcome.show(9)`);
  await accountStep(9);
  assert.equal(await account("document.getElementById('setup-host').dataset.accountAction"), 'resumeHost');
  await account("qaAccount.startResult = 'starting'");
  await accountClick('#setup-host');
  await accountStep(13);
  await account("qaAccount.retryResult = 'hostError'; qaAccount.state = 'hostError'");
  await until(() => account("document.getElementById('title-13').textContent === 'Your Personal Hub didn’t start.'"), 'The error did not stay on the loader');
  await account("qaAccount.retryResult = 'recoveryKit'; qaAccount.beforeLoader = qaAccount.calls.length; document.getElementById('hub-start-retry').click()");
  await accountStep(10);
  assert.deepEqual(await account(loaderCalls), ['retryStart']);
  assert.equal(await account("document.getElementById('title-13').textContent"), 'Starting your Personal Hub…');
  await account("qaAccount.state = 'recoveryKit'; delete qaAccount.startResult; delete qaAccount.retryResult");
  // The Recovery Kit step never offers Use without multi-device sync (only Undo Hub setup, when allowed).
  const kitNoLocalOnly = `(() => {
    const step = document.querySelector('.step[data-step="10"]');
    return [!step.hidden, step.textContent.includes('without multi-device sync'),
      !!step.querySelector('[data-action="browse-local"], [data-action="hub-start-local"], #hub-local, #hub-start-local')].join();
  })()`;
  const kitClean = 'true,false,false';
  await accountStep(10);
  assert.equal(await account(kitNoLocalOnly), kitClean, 'The Recovery Kit step offered Use without multi-device sync');
  assert.ok(await account("document.getElementById('kit-continue').disabled"));
  assert.deepEqual(await account(`(() => {
    const b = document.getElementById('kit-save');
    return [b.getAttribute('aria-label'), b.title, b.textContent.trim(), !!b.querySelector('svg')];
  })()`), ['Download Recovery Kit', 'Download Recovery Kit', '', true]);
  await account("qaAccount.beforeKitBack = qaAccount.calls.length; qaAccount.holdLookup = true; window.crescentWelcome.show(10)");
  await accountClick('#kit-back');
  await accountStep(9);
  await account('qaAccount.finishLookup()');
  await until(() => account("document.getElementById('setup-host-label').textContent === 'Continue to Recovery Kit'"),
    'Returning to the host screen should offer the pending Recovery Kit');
  await accountClick('#setup-host');
  await accountStep(10);
  assert.ok(await account("document.getElementById('kit-continue').disabled"));
  for (const result of ['recoveryKit', 'kitFileError', 'kitFileSaved']) {
    await account(`qaAccount.fileResult = ${JSON.stringify(result)}`);
    await accountClick('#kit-save');
    assert.equal(await account("document.getElementById('kit-continue').disabled"), result !== 'kitFileSaved');
  }
  assert.match(await account("document.getElementById('kit-status').textContent"), /file saved/);
  await account("document.dispatchEvent(new KeyboardEvent('keydown', {key:'Escape', bubbles:true}))");
  await accountStep(9);
  await accountClick('#setup-host');
  await accountStep(10);
  assert.ok(await account("!document.getElementById('kit-continue').disabled"));
  assert.ok(await account("qaAccount.calls.slice(qaAccount.beforeKitBack).every(([name, action]) => name !== 'accountSetup' || ['lookup','saveKit'].includes(action))"));
  await shot('recovery-download', interrupted.sessionId);
  assert.equal(await account(kitNoLocalOnly), kitClean, 'The Recovery Kit step offered Use without multi-device sync');
  await accountClick('#kit-copy');
  await until(() => account("!document.getElementById('kit-continue').disabled"), 'Kit did not become confirmable');
  await accountClick('#kit-continue');
  await assertChecklist('host');
  await accountStep(2);
  assert.ok(await account("qaAccount.calls.some(([name, action]) => name === 'accountSetup' && action === 'confirmKit')"));

  // An explicit undo, unlike Escape, may release an unconfirmed reservation.
  await account("qaAccount.canRelease = true; qaAccount.state = 'recoveryKit'; window.crescentWelcome.show(10)");
  await until(() => account("!document.getElementById('kit-undo').hidden"), 'Pending host could not undo');
  // Undo sits beside Back, so Back can still return to the Hub choices.
  assert.ok(await account("!document.getElementById('kit-back').hidden && !document.getElementById('kit-undo').hidden"));
  await accountClick('#kit-undo');
  await accountStep(9);
  assert.ok(await account("document.getElementById('hub-undo').hidden && !document.getElementById('setup-host').disabled"));

  // Both exits stay on the Hub decision while this Mac holds an unfinished Hub that may be undone.
  const exits = `(() => ['hub-local', 'hub-undo'].map(id => !document.getElementById(id).hidden))()`;
  const exitsAt = async (state, canRelease, step = 9) => {
    await account(`qaAccount.checks = qaAccount.calls.length; qaAccount.state = '${state}'; qaAccount.canRelease = ${canRelease}; window.crescentWelcome.show(${step})`);
    await accountStep(step);
    await until(() => account("qaAccount.calls.slice(qaAccount.checks).some(([n]) => n === 'accountSetup')"), 'No Hub check for ' + state);
    await pause(150);
  };
  // The real order of events: nothing says "undo" before the Hub has been asked. The claim reserves the Hub, and only the answers
  // that follow it (the claim's, then each check while it starts) tell this Mac that the setup may still be undone.
  await account(`qaAccount.state = 'choose'; qaAccount.canRelease = true; qaAccount.canReleaseStart = false; qaAccount.serverCanRelease = true;
    qaAccount.learnedRelease = qaAccount.learnedStart = false; qaAccount.startResult = 'starting'; qaAccount.stallLookup = false; window.crescentWelcome.show(9)`);
  await accountStep(9);
  await until(() => account("document.getElementById('setup-host').dataset.accountAction === 'claim' && !document.getElementById('setup-host').disabled"), 'The Hub choices did not load');
  assert.ok(await account("document.getElementById('hub-undo').hidden && document.getElementById('kit-undo').hidden"), 'Undo Hub setup showed before any Hub setup existed');
  await account('qaAccount.beforeClaim = qaAccount.calls.length');
  await accountClick('#setup-host');
  await accountStep(13);
  assert.ok(await account("qaAccount.calls.slice(qaAccount.beforeClaim).some(([n, a]) => n === 'accountSetup' && a === 'claim')"));
  await account("qaAccount.state = 'recoveryKit'");  // the Hub finished starting; the next check says so
  await accountStep(10);
  await until(() => account("!document.getElementById('kit-undo').hidden"), 'The Recovery Kit step lost Undo Hub setup after a claim');
  assert.ok(await account("!document.getElementById('kit-back').hidden"));
  await shot('recovery-kit-undo-after-claim', interrupted.sessionId);
  await accountClick('#kit-back');
  await accountStep(9);
  await until(() => account("document.getElementById('title-9').textContent === 'This Mac hosts your Hub.'"), 'Back from the kit did not return to the host view');
  assert.deepEqual(await account(exits), [true, true], 'Hub choices lost Undo Hub setup or Use without multi-device sync after a claim');
  await shot('hub-choices-undo-after-claim', interrupted.sessionId);
  // A Hub that cannot say so (no undo feature, or setup already finished there) leaves this Mac with nothing to offer or to guess.
  await account(`qaAccount.serverCanRelease = false; qaAccount.beforeOld = qaAccount.calls.length; window.crescentWelcome.show(9)`);
  await until(() => account("qaAccount.calls.slice(qaAccount.beforeOld).some(([n]) => n === 'accountSetup')"), 'No Hub check for a Hub without undo');
  await pause(150);
  assert.deepEqual(await account(exits), [false, false], 'Undo Hub setup showed although the Hub never said it could be undone');
  await account('window.crescentWelcome.show(10)');
  await accountStep(10);
  await pause(300);
  assert.ok(await account("document.getElementById('kit-undo').hidden"), 'The Recovery Kit step offered Undo Hub setup without the Hub saying so');
  await account(`qaAccount.serverCanRelease = true; qaAccount.canRelease = false; qaAccount.state = 'choose'; delete qaAccount.startResult;
    qaAccount.learnedRelease = qaAccount.learnedStart = false; window.crescentWelcome.show(9)`);
  await accountStep(9);

  for (const state of ['resumeHost', 'hostError']) {
    await exitsAt(state, true);
    assert.deepEqual(await account(exits), [true, true], state + ' lost Use without multi-device sync or Undo Hub setup');
    assert.equal(await account("document.getElementById('hub-local').dataset.releaseFirst"), 'true');
    if (state === 'hostError') await shot('hub-unfinished-host', interrupted.sessionId);
    assert.match(await account("document.getElementById('hub-local-hint').textContent"), /undoes your unfinished Hub setup/);
    await exitsAt(state, false);
    assert.deepEqual(await account(exits), [false, false], state + ' offered an exit the Hub cannot honour');
  }
  await exitsAt('choose', true);
  assert.deepEqual(await account(exits), [true, false]);
  assert.equal(await account("document.getElementById('hub-local').dataset.releaseFirst"), 'false');
  await exitsAt('clientOnly', true);
  assert.deepEqual(await account(exits), [true, false]);
  // A fresh Hub choice goes local without any release.
  await exitsAt('choose', false);
  await account("qaAccount.beforeLocal = qaAccount.calls.length");
  await accountClick('#hub-local');
  await assertChecklist('local');
  await accountStep(2);
  assert.deepEqual(await account("qaAccount.calls.slice(qaAccount.beforeLocal).filter(([n]) => n === 'accountSetup').map(([, a]) => a)"), ['local']);
  await exitsAt('hostError', true);

  // Reopening Welcome on a Mac that hosts a FINISHED Hub (its Recovery Kit was saved here; the account service says setup is done): the Hub starts by
  // itself (the native rule is checked by cloud_account_smoke), so Welcome shows the loader, never the Hub choices or the kit again, and goes on to Import.
  const stepsSeen = "window.__steps";
  const accountCallsSince = "qaAccount.calls.slice(qaAccount.beforeFinished).filter(([n]) => n === 'accountSetup').map(([, a]) => a)";
  await account(`qaAccount.serverCanRelease = true; qaAccount.canRelease = false; qaAccount.canReleaseStart = false;
    qaAccount.learnedRelease = qaAccount.learnedStart = false; qaAccount.hubFinished = true; qaAccount.state = 'starting';
    qaAccount.stallLookup = false; delete qaAccount.startResult; delete qaAccount.retryResult; qaAccount.beforeFinished = qaAccount.calls.length;
    window.__steps = [];
    window.__stepWatch?.disconnect();
    window.__stepWatch = new MutationObserver(() => window.__steps.push(Number(document.body.dataset.step)));
    window.__stepWatch.observe(document.body, {attributes: true, attributeFilter: ['data-step']});
    window.crescentWelcome.show(1)`);
  await accountStep(13);
  assert.equal(await account("document.getElementById('title-13').textContent"), 'Starting your Personal Hub…');
  await account("qaAccount.state = 'host'");  // the Hub is up, with its kit already saved
  await accountStep(2);
  assert.ok(await account("!document.querySelector('.step[data-step=\"2\"]').hidden"));
  assert.ok(!(await account(stepsSeen)).some(step => step === 9 || step === 10), 'A finished Hub sent Welcome to the Hub choices or the Recovery Kit: ' + await account(`JSON.stringify(${stepsSeen})`));
  assert.ok((await account(accountCallsSince)).every(action => action === 'lookup'), 'A finished Hub needed a click: ' + await account(`JSON.stringify(${accountCallsSince})`));
  await shot('finished-host-reopened', interrupted.sessionId);
  // The automatic start fails: the loader's page, with Try again only. Use without multi-device sync cannot release a finished Hub, so it is not offered.
  await account(`qaAccount.state = 'hostError'; qaAccount.retryResult = 'starting'; qaAccount.beforeFinished = qaAccount.calls.length;
    window.__steps.length = 0; window.crescentWelcome.show(1)`);
  await accountStep(13);
  await until(() => account("document.getElementById('title-13').textContent === 'Your Personal Hub didn’t start.'"), 'A finished Hub that did not start was not reported on the loader');
  assert.deepEqual(await account(loaderExits), [true, false], 'A finished Hub offered the wrong exits');
  assert.equal(await account("document.getElementById('hub-start-retry').textContent"), 'Try again');
  assert.ok(await account("document.getElementById('hub-start-local').hidden"));
  assert.ok(!(await account(stepsSeen)).includes(9), 'A finished Hub that did not start went to the Hub choices');
  await shot('finished-host-start-failed', interrupted.sessionId);
  await account("qaAccount.beforeLoader = qaAccount.calls.length; document.getElementById('hub-start-retry').click()");
  await until(() => account(`${loaderCalls}.includes('retryStart')`), 'Try again sent nothing');
  await account("qaAccount.state = 'host'");
  await accountStep(2);
  assert.deepEqual(await account(loaderCalls), ['retryStart']);
  // A host whose Hub never finished (its kit was never confirmed) is different: an explicit start, and Undo.
  await account(`qaAccount.hubFinished = false; qaAccount.canRelease = true; qaAccount.learnedRelease = false; qaAccount.state = 'resumeHost';
    qaAccount.beforeFinished = qaAccount.calls.length; window.__steps.length = 0; window.crescentWelcome.show(1)`);
  await accountStep(9);
  await until(() => account("document.getElementById('setup-host-label').textContent === 'Start my Personal Hub' && !document.getElementById('hub-undo').hidden"),
    'An unfinished host lost its explicit start or Undo Hub setup');
  assert.equal(await account("document.getElementById('setup-host').dataset.accountAction"), 'resumeHost');
  await pause(300);
  assert.ok((await account(accountCallsSince)).every(action => action === 'lookup'), 'An unfinished host was started without a click');
  assert.ok(!(await account(stepsSeen)).includes(13), 'An unfinished host went to the loader by itself');
  await shot('unfinished-host-reopened', interrupted.sessionId);
  await account("window.__stepWatch.disconnect(); qaAccount.hubFinished = false; delete qaAccount.retryResult; qaAccount.canRelease = false");

  // Back from the Recovery Kit returns to "This Mac hosts your Hub" with both exits.
  await account("qaAccount.state = 'recoveryKit'; qaAccount.canRelease = true; window.crescentWelcome.show(10)");
  await accountStep(10);
  await until(() => account("!document.getElementById('kit-undo').hidden"), 'Kit lost Undo Hub setup');
  await accountClick('#kit-back');
  await accountStep(9);
  await until(() => account("document.getElementById('title-9').textContent === 'This Mac hosts your Hub.'"), 'Back from the kit did not return to the host view');
  assert.deepEqual(await account(exits), [true, true]);
  await shot('hub-return-to-kit', interrupted.sessionId);
  await accountClick('#setup-host');
  await accountStep(10);
  await until(() => account("!document.getElementById('kit-undo').hidden"), 'Kit lost Undo Hub setup');
  await shot('recovery-kit-undo', interrupted.sessionId);
  assert.ok(await account(kitNoLocalOnly) === kitClean && !(await account("document.getElementById('kit-undo').hidden")),
    'The Recovery Kit step with Undo Hub setup offered Use without multi-device sync');
  // The release is refused for a Recovery Kit that is already saved: no Undo, no local-only.
  await account("qaAccount.canRelease = false; qaAccount.state = 'kitFileSaved'");
  await until(() => account("document.getElementById('kit-undo').hidden && !document.getElementById('kit-back').hidden"), 'Undo stayed after the release was refused');
  // A failed release keeps the user here and never claims local-only.
  await account("qaAccount.canRelease = true; qaAccount.state = 'hostError'; qaAccount.releaseResult = 'releaseFailed'; window.crescentWelcome.show(9)");
  await accountStep(9);
  await until(() => account("!document.getElementById('hub-local').hidden"), 'hostError lost local-only');
  await account("qaAccount.beforeLocal = qaAccount.calls.length");
  await accountClick('#hub-local');
  await until(() => account("qaAccount.calls.slice(qaAccount.beforeLocal).some(([n, a]) => n === 'accountSetup' && a === 'release')"), 'Local-only did not release first');
  await pause(300);
  assert.equal(await account('crescentWelcome.step'), 9);
  assert.ok(await account("qaAccount.calls.slice(qaAccount.beforeLocal).every(([n, a]) => n !== 'accountSetup' || a !== 'local')"));
  assert.deepEqual(await account(exits), [true, true], 'A failed release must leave both exits in place');
  // A successful release continues straight to local-only.
  await account("delete qaAccount.releaseResult; qaAccount.state = 'hostError'; qaAccount.beforeLocal = qaAccount.calls.length");
  await accountClick('#hub-local');
  await accountStep(2);
  assert.deepEqual(await account("qaAccount.calls.slice(qaAccount.beforeLocal).filter(([n]) => n === 'accountSetup').map(([, a]) => a).filter(a => a !== 'lookup')"), ['release', 'local']);
  await account("qaAccount.canRelease = false; qaAccount.state = 'choose'; window.crescentWelcome.show(9)");
  await accountStep(9);
  await account("qaAccount.state='waitingForKit';window.crescentWelcome.show(9)");
  await accountStep(11);
  assert.match(await account("document.getElementById('client-message').textContent"), /Undo Hub setup/);
  await account("qaAccount.state='connecting'");
  await accountClick('#client-retry');
  await until(() => account("document.getElementById('title-11').textContent === 'Connecting to your Hub.'"), 'Connection status was stale');
  assert.doesNotMatch(await account("document.getElementById('client-message').textContent"), /Recovery Kit/);
  // The other Mac undid its setup while this one was connecting: back to waiting for a Hub on the other Mac, and Back reaches the choices.
  await account("qaAccount.state='choose'");
  await accountClick('#client-retry');
  await accountStep(12);
  await accountClick('#other-hub-back');
  await accountStep(9);
  // Also reconcile a release when the user explicitly chose to wait.
  await accountClick('#setup-other');
  await assertChecklist('other');
  await accountStep(12);
  await account("qaAccount.state='waiting'");
  await accountClick('#other-hub-check');
  await until(() => account("document.querySelector('#other-hub-status').textContent.includes('registered')"), 'Remote claim was missing');
  await account("qaAccount.state='choose'");
  await accountStep(9); // automatic lookup notices release
  await account("qaAccount.canRelease = false");
  // Connecting to a Hub on another Mac (2026-12-06): there is no "Use without multi-device sync" here; the other way forward is Sign out of this account.
  const localButton = `(() => {
    const b = document.getElementById('client-signout');
    return [!b.hidden && !!b.getClientRects().length, b.textContent, !document.getElementById('client-signout-hint').hidden].join();
  })()`;
  const connectingAt = async state => {
    await account(`qaAccount.checks = qaAccount.calls.length; qaAccount.state = '${state}'; window.crescentWelcome.show(11)`);
    await accountStep(11);
    await until(() => account("qaAccount.calls.slice(qaAccount.checks).some(([n]) => n === 'accountSetup')"), 'No Hub check for ' + state);
    await pause(150);
  };
  for (const state of ['waitingForKit', 'waiting', 'connecting', 'hubOffline', 'invitationEnded']) {
    await connectingAt(state);
    assert.equal(await account(localButton), 'true,Sign out of this account,true', state + ' lost Sign out of this account');
  }
  // A Mac whose Hub is not here yet is not walked through its own settings: no forward button, and Enter does nothing either.
  const continueState = `(() => {
    const b = document.getElementById('client-continue'), note = document.getElementById('client-per-mac-note');
    return [!b.hidden && !!b.getClientRects().length, !note.hidden && !!note.getClientRects().length].join();
  })()`;
  for (const state of ['waitingForKit', 'waiting', 'connecting', 'hubOffline', 'invitationEnded', 'unavailable']) {
    await connectingAt(state);
    assert.equal(await account(continueState), 'false,false', state + ' offered to continue before the Hub is here');
    if (state === 'connecting') await shot('client-connecting-no-forward', interrupted.sessionId);
    await account("document.dispatchEvent(new KeyboardEvent('keydown', {key:'Enter', bubbles:true}))");
    await account("document.getElementById('client-continue').click()");
    await pause(150);
    assert.equal(await account('crescentWelcome.step'), 11, state + ' let a click or Enter move on before the Hub is here');
  }
  for (const state of ['connected', 'initialized', 'managed']) {
    await connectingAt(state);
    assert.ok((await account(localButton)).startsWith('false'), state + ' offered to skip a connection that is already made');
    // The note says why the next steps still come: they are per Mac, not synced. It is only for a Mac that joined a Hub.
    assert.equal(await account(continueState), state === 'connected' ? 'true,true' : 'true,false', state + ' continue button or note');
    if (state === 'connected') await shot('client-connected-finish', interrupted.sessionId);
  }
  assert.match(await account("document.getElementById('client-per-mac-note').textContent"), /Appearance, privacy and Mac settings are saved on each Mac, not synced/);
  // F3. A Mac that has JOINED its Hub (the native `joined`: its first full pull finished, kept on disk) may go on whether or not the Hub answers now. The page's view of step 11 is
  // one string: title | message | Continue | Check again | Use without multi-device sync | per-Mac note | network note (the last five are whether each is on screen).
  const joinedView = `(() => {
    const q = id => document.getElementById(id), on = id => !q(id).hidden && !!q(id).getClientRects().length;
    return [q('title-11').textContent, q('client-message').textContent, on('client-continue'), on('client-retry'), on('client-signout'), on('client-per-mac-note'), on('client-network')].join('|');
  })()`;
  const HERE = 'Your Hub is here.|Connected to your existing Hub.|true|false|false|true|false';
  const SILENT = 'Your Hub isn’t answering.|This Mac has already joined your Hub, so you can go on. It syncs again by itself when your other Mac is awake with Crescent Browser open.|true|true|false|true|true';
  const CHECKING = 'Checking your Hub.|Crescent Browser is checking that your Hub answers.|true|true|false|true|true';
  const asks = async state => {
    await account(`qaAccount.state = '${state}'; qaAccount.asked = qaAccount.calls.length; document.getElementById('client-retry').click()`);
    await until(() => account("qaAccount.calls.length > qaAccount.asked"), 'No answer for ' + state);
    await pause(120);
  };
  const viewIs = async (expected, why) => {
    await until(async () => (await account(joinedView)) === expected, why);
    assert.equal(await account(joinedView), expected, why);
  };
  await account("qaAccount.joined = true");
  await connectingAt('connected');
  await viewIs(HERE, 'A joined Mac whose Hub answers did not show Your Hub is here');
  // The once-a-minute routine pull ('connecting' for one answer) changes nothing: no title, no button comes or goes.
  await asks('connecting');
  assert.equal(await account(joinedView), HERE, 'A routine re-check flipped the page of a joined Mac whose Hub answers');
  // The Hub stops answering: the way forward stays, it says so, and Use without multi-device sync (for a Mac that never joined) is not offered.
  await asks('hubOffline');
  await viewIs(SILENT, 'A joined Mac whose Hub is off did not say so');
  await tallShot('f3-joined-hub-not-answering', interrupted.sessionId);
  await asks('connecting');
  assert.equal(await account(joinedView), SILENT, 'The routine re-check blinked "Connecting…" onto a joined Mac whose Hub is off');
  await asks('hubOffline');
  assert.equal(await account(joinedView), SILENT);
  await asks('waiting');
  assert.equal(await account(joinedView), SILENT, 'A Hub that is registered but not answering is the same thing to a joined Mac');
  // Back to answering.
  await asks('connected');
  await viewIs(HERE, 'The Hub answering again did not restore Your Hub is here');
  // Mac to Mac sync (docs/design/mac-to-mac-sync.md, step 11): the line under "Your Hub is here.", and the one choice for a Mac that has Spaces and pins of its own.
  const macSyncView = `(() => {
    const q = id => document.getElementById(id), on = id => !q(id).hidden && !!q(id).getClientRects().length;
    const checked = document.querySelector('input[name="mac-sync-choice"]:checked');
    return [on('mac-sync-progress') ? q('mac-sync-progress').textContent : '', on('mac-sync-choice'), checked ? checked.value : '', q('mac-sync-merge-text').textContent, on('client-continue')].join('|');
  })()`;
  const macSyncIs = async (expected, why) => {
    await until(async () => (await account(macSyncView)) === expected, why + ' (' + await account(macSyncView) + ')');
  };
  // A starter Profile: no question, a progress line, then "Your library is on this Mac." Continue (to appearance) is never held back; only the last Get started waits for the first pull (J1, J45).
  await account("qaAccount.macSync = {state: 'syncing', hubName: 'Mac mini', have: 128, total: 412}");
  await asks('connected');
  await macSyncIs('Bringing in your Spaces and pins from Mac mini. 128 of 412.|false|merge|' + (await account("document.getElementById('mac-sync-merge-text').textContent")) + '|true', 'A starter Profile showed a choice or no progress');
  await tallShot('mac-sync-bringing-in', interrupted.sessionId);
  await account("qaAccount.macSync = {state: 'upToDate', hubName: 'Mac mini'}");
  await asks('connected');
  await macSyncIs('Your library is on this Mac.|false|merge|' + (await account("document.getElementById('mac-sync-merge-text').textContent")) + '|true', 'The finished line was missing');
  await account("qaAccount.macSync = {state: 'updateHub', hubName: ''}");
  await asks('connected');
  await macSyncIs('Update Crescent Browser on your Hub Mac to sync this Mac.|false|merge|' + (await account("document.getElementById('mac-sync-merge-text').textContent")) + '|true', 'An older Hub Mac was not named');
  // A Profile with its own Spaces and pins: the one choice, merge selected, words with the real counts.
  await account("qaAccount.macSync = {state: 'choose', hubName: 'Mac mini', ownSpaces: 3, ownPins: 41}; qaAccount.macSyncChoices = []");
  await asks('connected');
  const MERGE_TEXT = 'Your 3 Spaces and 41 pins join the ones on your Hub and appear on your other devices. Nothing is removed.';
  await macSyncIs('|true|merge|' + MERGE_TEXT + '|true', 'A Profile with its own library did not get the choice with merge selected');
  assert.match(await account("document.querySelector('#mac-sync-choice legend').textContent"), /This Mac already has Spaces and pins/);
  assert.match(await account("[...document.querySelectorAll('#mac-sync-choice b')].map(b => b.textContent).join('|')"), /Add this Mac's Spaces to my Hub\|Keep them on this Mac only/);
  assert.match(await account("document.querySelector('#mac-sync-choice [value=keep]').closest('label').textContent"), /Your Hub's library opens in a new Profile\. This one stays as it is and does not sync\./);
  await tallShot('mac-sync-choice-merge', interrupted.sessionId);
  // One of each: 1 Space and 1 pin read as singular.
  await account("qaAccount.macSync = {state: 'choose', hubName: 'Mac mini', ownSpaces: 1, ownPins: 1}");
  await asks('connected');
  await macSyncIs('|true|merge|Your 1 Space and 1 pin join the ones on your Hub and appear on your other devices. Nothing is removed.|true', 'The choice did not read 1 Space and 1 pin');
  await account("qaAccount.macSync = {state: 'choose', hubName: 'Mac mini', ownSpaces: 3, ownPins: 41}");
  await asks('connected');
  // Choosing "keep" and going on sends that answer once; the default (merge) is sent with Continue too, never decided before it.
  await account("document.querySelector('#mac-sync-choice [value=keep]').click()");
  await tallShot('mac-sync-choice-keep', interrupted.sessionId);
  await account("document.getElementById('client-continue').click()");
  await accountStep(5);
  assert.deepEqual(await account('qaAccount.macSyncChoices'), ['keep'], 'Continue did not send the choice that was made');
  await accountClick('.step:not([hidden]) [data-action=back]');
  await accountStep(11);
  await account("qaAccount.macSync = {state: 'choose', hubName: 'Mac mini', ownSpaces: 3, ownPins: 41}; qaAccount.macSyncChoices = []");
  await asks('connected');
  await account("document.querySelector('#mac-sync-choice [value=merge]').click(); document.getElementById('client-continue').click()");
  await accountStep(5);
  assert.deepEqual(await account('qaAccount.macSyncChoices'), ['merge']);
  await accountClick('.step:not([hidden]) [data-action=back]');
  await accountStep(11);
  // The choice is not shown to a Mac that has not joined, and not when sync has nothing to ask.
  await account("qaAccount.macSync = {state: 'off'}; qaAccount.macSyncChoices = []");
  await asks('connected');
  await until(() => account("document.getElementById('mac-sync-choice').hidden && document.getElementById('mac-sync-progress').hidden"), 'An idle sync showed something');
  assert.ok(await account("document.getElementById('mac-sync-choice').hidden && document.getElementById('mac-sync-progress').hidden"));
  await account("document.getElementById('client-continue').click()");
  await accountStep(5);
  assert.deepEqual(await account('qaAccount.macSyncChoices'), [], 'A Mac with nothing to choose sent a choice');
  await accountClick('.step:not([hidden]) [data-action=back]');
  await accountStep(11);
  await account("qaAccount.macSync = null");
  await asks('connected');
  await asks('hubOffline');
  await viewIs(SILENT, 'A joined Mac whose Hub went off again did not say so');
  // Welcome reopened (the page starts again) while the Hub is off: before any answer it says it is checking, with the same buttons, and then that the Hub is not answering.
  await account("qaAccount.state = 'choose'; window.crescentWelcome.show(9)");
  await accountStep(9);
  await account("qaAccount.state = 'connecting'; window.crescentWelcome.show(11)");
  await accountStep(11);
  await viewIs(CHECKING, 'A reopened Welcome page showed no checking state before the first answer');
  await asks('hubOffline');
  await viewIs(SILENT, 'A reopened Welcome did not say the Hub is off');
  // Going on from "isn't answering": the Hub's library is this Mac's, so Continue to appearance works, and Back returns here.
  await account("document.getElementById('client-continue').click()");
  await accountStep(5);
  await accountClick('.step:not([hidden]) [data-action=back]');
  await accountStep(11);
  await viewIs(SILENT, 'Back from appearance lost the joined Mac’s view');
  // Welcome opened afresh on a Mac that has joined, with the Hub off (nothing was seen on this page yet): straight to the same view.
  await account("qaAccount.state = 'choose'; window.crescentWelcome.show(9)");
  await accountStep(9);
  await account("qaAccount.state = 'hubOffline'; window.crescentWelcome.show(1)");
  await accountStep(11);
  await viewIs(SILENT, 'Welcome reopened on a joined Mac with the Hub off did not show the not-answering page');
  // A Mac that is paired but has NOT finished its first pull (native joined = false): unchanged. No way forward, a connection to wait for, Use without multi-device sync.
  await account("qaAccount.joined = false; qaAccount.paired = true");
  await account("qaAccount.state = 'choose'; window.crescentWelcome.show(9)");
  await accountStep(9);
  await account("qaAccount.state = 'hubOffline'; window.crescentWelcome.show(11)");
  await accountStep(11);
  await viewIs('Waiting for your Hub.|This Mac is paired and waiting for a successful sync with your Hub.|false|true|true|false|true', 'A paired Mac that never finished its first pull changed its page');
  await tallShot('f3-paired-never-pulled-hub-off', interrupted.sessionId);
  await asks('connecting');
  await until(async () => (await account("document.getElementById('title-11').textContent")) === 'Connecting to your Hub.', 'A first connection did not say it is connecting');
  assert.equal((await account(joinedView)).split('|').slice(2).join('|'), 'false|true|true|false|true', 'The first connection offered the way forward');
  await account("qaAccount.paired = false");
  await connectingAt('connecting');
  assert.match(await account("document.getElementById('client-signout-hint').textContent"), /Signing out keeps your Spaces, pins and Today tabs on this Mac, on their own\. Sign in again to connect to your Hub\./);
  assert.ok(await account("document.getElementById('client-continue').hidden && !document.getElementById('client-retry').hidden"));
  await shot('connecting-sign-out-only', interrupted.sessionId);
  // The choice added on 2026-12-05 is gone: no "Use without multi-device sync", no Connect button, no stopped step, and nothing the page can send pauses the join.
  assert.equal(await account("[document.getElementById('client-local'), document.getElementById('client-connect')].filter(Boolean).length"), 0, 'The connecting step still has Use without multi-device sync or Connect to your Hub');
  assert.ok(!(await account("document.body.textContent")).includes('Syncing is stopped on this Mac'), 'The page still has the stopped step');
  // Sign out of this account is the way forward: one request, signOut and nothing else, and the page goes back to the sign-in step. Everything on the Mac stays (native).
  await account("qaAccount.beforeSignOut = qaAccount.calls.length");
  await accountClick('#client-signout');
  await until(() => account("qaAccount.calls.slice(qaAccount.beforeSignOut).some(([n, a]) => n === 'accountSetup' && a === 'signOut')"), 'Sign out of this account sent nothing');
  await accountStep(1);
  assert.deepEqual(await account("qaAccount.calls.slice(qaAccount.beforeSignOut).filter(([n, a]) => n === 'accountSetup' && a !== 'lookup').map(([, a]) => a)"), ['signOut'], 'Signing out sent more than signOut');
  await account("qaAccount.state = 'choose'; window.crescentWelcome.show(9)");
  await accountStep(9);
  // Waiting for a Hub on the other Mac: the right side shows only that Mac hosting the Hub, never the sync switch (step 9 keeps it).
  const waitOtherStatus = value => until(() => account(
    `document.getElementById('other-hub-status').textContent.includes(${JSON.stringify(value)})`), 'Expected other-Mac Hub status was missing: ' + value);
  const fixedTour = `(() => {
    const tour = document.getElementById('sync-tour');
    const choices = tour.querySelector('.tour-choices');
    return [!tour.hidden, choices.hidden, !choices.getClientRects().length, document.getElementById('tour-title').textContent,
      document.getElementById('tour-laptop').hidden, !document.getElementById('tour-network').hasAttribute('hidden'),
      document.getElementById('tour-label-desktop').textContent, document.getElementById('tour-label-notebook').textContent].join('|');
  })()`;
  const otherMacOnly = 'true|true|true|Your other Mac hosts the Hub|true|true|Other Mac · Hub|This Mac';
  await account("qaAccount.state = 'choose'; qaAccount.paired = false; window.crescentWelcome.show(9)");
  await accountStep(9);
  assert.ok(await account("!document.querySelector('#sync-tour .tour-choices').hidden"), 'Hub choices lost their sync switch');
  await accountClick('#setup-other');
  await accountStep(12);
  assert.equal(await account(fixedTour), otherMacOnly, 'Set up your other Mac showed the sync switch or the wrong preview');
  // Hovering or focusing a button on the page does not change the preview, and it does not rotate.
  await account("document.getElementById('other-hub-check').focus()");
  await pointAt('#other-hub-check');
  await pause(5600);
  assert.equal(await account(fixedTour), otherMacOnly, 'The preview changed or rotated on Set up your other Mac');
  await shot('step-12-other-mac-only', interrupted.sessionId);
  await account("qaAccount.state = 'connecting'; window.crescentWelcome.show(11)");
  await accountStep(11);
  assert.equal(await account(fixedTour), otherMacOnly, 'Waiting for your Hub showed the sync switch or the wrong preview');
  await pointAt('#client-signout');
  await account("document.getElementById('client-signout').focus()");
  assert.equal(await account(fixedTour), otherMacOnly, 'Pointing at Sign out of this account changed the Hub preview');
  await shot('step-11-other-mac-only', interrupted.sessionId);
  await browser.send('Input.dispatchMouseEvent', {type: 'mouseMoved', x: 4, y: 35}, interrupted.sessionId);
  // F7. The choice to retire this Mac's earlier Hub and connect (another Mac hosts now) shows that Mac on the right, like steps 11 and 12: no sync switch, and it never rotates
  // to "This Mac only" or the Cloud slide. The same for a retire that failed.
  for (const state of ['oldHub', 'retireFailed']) {
    await account(`qaAccount.state = '${state}'; window.crescentWelcome.show(9)`);
    await accountStep(9);
    await until(() => account("!document.getElementById('old-hub').hidden"), 'The retire choice did not show for ' + state);
    assert.equal(await account(fixedTour), otherMacOnly, state + ' showed the sync switch or the wrong preview');
    await pointAt('#hub-local');
    await account("document.getElementById('hub-local').focus()");
    await pause(5600);  // longer than the rotation
    assert.equal(await account(fixedTour), otherMacOnly, state + ' rotated or followed the pointer');
    if (state === 'oldHub') await shot('f7-retire-choice-other-mac-right-panel', interrupted.sessionId);
    await browser.send('Input.dispatchMouseEvent', {type: 'mouseMoved', x: 4, y: 35}, interrupted.sessionId);
  }
  // F8. Welcome opened again on the Hub Mac whose Hub is finished (native 'initialized' is only a host's): host words and the host picture, not the joining Mac's page.
  const hostView = `(() => {
    const q = id => document.getElementById(id), on = id => !q(id).hidden && !!q(id).getClientRects().length;
    return [q('eyebrow-11').textContent, q('title-11').textContent, q('client-message').textContent, document.getElementById('tour-title').textContent, q('tour-label-desktop').textContent,
      q('tour-label-notebook').textContent, !document.querySelector('#sync-tour .tour-choices').getClientRects().length, on('client-continue'), on('client-retry'), on('client-signout'), on('client-network'),
      on('client-per-mac-note')].join('|');
  })()`;
  await account("qaAccount.state = 'choose'; window.crescentWelcome.show(9)");
  await accountStep(9);
  await account("qaAccount.state = 'initialized'; window.crescentWelcome.show(1)");
  await accountStep(11);
  await until(async () => (await account("document.getElementById('eyebrow-11').textContent")) === 'Sync · this Mac', 'The Hub Mac still showed the joining Mac’s eyebrow');
  assert.equal(await account(hostView),
    'Sync · this Mac|Your Hub is on this Mac.|This Mac hosts your Personal Hub. Your other Macs and phones sync with it, so keep Crescent Browser open here. Phone sync and your VPN address are in Settings › Account.|This Mac hosts your Hub|This Mac · Hub|Laptop|true|true|false|false|false|false',
    'The Hub Mac reopening Welcome did not get host words, the host picture and one action');
  await pause(5600);
  assert.match(await account("document.getElementById('tour-title').textContent"), /This Mac hosts your Hub/, 'The host picture rotated');
  await tallShot('f8-host-reopens-welcome', interrupted.sessionId);
  // Its one action goes on to appearance as the Hub Mac does, and Back returns here with the same page.
  await account("document.getElementById('client-continue').click()");
  await accountStep(5);
  assert.equal(await account('window.crescentWelcome.syncRoute'), 'host', 'The Hub Mac went on as a joining Mac');
  await accountClick('.step:not([hidden]) [data-action=back]');
  await accountStep(11);
  assert.equal((await account(hostView)).split('|').slice(0, 2).join('|'), 'Sync · this Mac|Your Hub is on this Mac.');
  // A joining Mac keeps its own page after that: eyebrow, picture and buttons come back.
  await account("qaAccount.state = 'choose'; window.crescentWelcome.show(9)");
  await accountStep(9);
  await account("qaAccount.state = 'connecting'; window.crescentWelcome.show(11)");
  await accountStep(11);
  await until(async () => (await account("document.getElementById('eyebrow-11').textContent")) === 'Sync · another Mac', 'A joining Mac kept the Hub Mac’s eyebrow');
  assert.equal(await account(fixedTour), otherMacOnly, 'A joining Mac kept the host picture');
  await account("qaAccount.state = 'choose'; window.crescentWelcome.show(9)");
  await accountStep(9);
  assert.ok(await account("!document.querySelector('#sync-tour .tour-choices').hidden"), 'Leaving the other-Mac steps kept the sync switch hidden');
  assert.ok(await account("document.querySelector('#sync-tour .tour-choices button[data-slide=single]').getClientRects().length > 0"));

  // This Mac paired with the Hub of another Mac and waits for its first sync. That Mac then undoes its setup: this one notices on its own,
  // forgets the old connection and returns to waiting for a Hub on the other Mac, and can then become the Hub itself.
  await account(`qaAccount.modelReplica = true; qaAccount.savedReplica = false; qaAccount.forgotten = 0; qaAccount.profiles = 1;
    qaAccount.paired = true; qaAccount.state = 'hubOffline'; window.crescentWelcome.show(11)`);
  await accountStep(11);
  await until(() => account("document.getElementById('client-message').textContent.includes('paired and waiting')"), 'Paired Mac did not show the waiting status');
  assert.ok(await account("qaAccount.savedReplica"), 'The paired Mac saved no connection');
  await shot('client-waiting-for-hub', interrupted.sessionId);
  await account("qaAccount.lookupsBefore = qaAccount.calls.filter(([n, a]) => n === 'accountSetup' && a === 'lookup').length; qaAccount.state = 'choose'; qaAccount.paired = false");
  await accountStep(12);  // the page's own check (every five seconds), with no click
  assert.ok(await account("qaAccount.calls.filter(([n, a]) => n === 'accountSetup' && a === 'lookup').length > qaAccount.lookupsBefore"));
  await waitOtherStatus('Waiting for you to set up a Hub');
  assert.equal(await account("[qaAccount.savedReplica, qaAccount.forgotten].join()"), 'false,1', 'The old connection was not forgotten');
  assert.equal(await account(fixedTour), otherMacOnly);
  assert.equal(await account('document.activeElement.id'), 'title-12');
  assert.ok(await account("document.getElementById('hub-route-options').closest('[hidden]') || document.getElementById('hub-route-options').hidden"));
  await shot('client-back-to-waiting-for-other-mac', interrupted.sessionId);
  // The account can now choose this Mac as its Hub.
  await accountClick('#other-hub-back');
  await accountStep(9);
  assert.ok(await account("!document.getElementById('setup-host').disabled"), 'Use this Mac as my Hub stayed disabled');
  await shot('hub-choices-after-hub-gone', interrupted.sessionId);
  await account("qaAccount.beforeClaim = qaAccount.calls.length");
  await accountClick('#setup-host');
  await accountStep(10);
  assert.equal(await account("qaAccount.calls.slice(qaAccount.beforeClaim).filter(([n, a]) => n === 'accountSetup' && a !== 'lookup').map(([, a]) => a).join()"), 'claim');
  assert.ok(await account("!document.getElementById('kit-copy').disabled"), 'The claim did not reach the Recovery Kit');
  // The other Mac's Hub finished (not undoable) while this one is connected: this Mac stays paired and nothing is forgotten.
  await account(`qaAccount.state = 'hubOffline'; qaAccount.savedReplica = true; qaAccount.forgotten = 0; qaAccount.paired = true;
    qaAccount.lookupsBefore = qaAccount.calls.filter(([n, a]) => n === 'accountSetup' && a === 'lookup').length; window.crescentWelcome.show(11)`);
  await accountStep(11);
  await until(() => account("qaAccount.calls.filter(([n, a]) => n === 'accountSetup' && a === 'lookup').length >= qaAccount.lookupsBefore + 2"), 'The page stopped checking for the Hub');
  assert.equal(await account("[crescentWelcome.step, qaAccount.savedReplica, qaAccount.forgotten].join()"), '11,true,0', 'A live connection was dropped');
  // The service cannot be asked: nothing is judged and nothing is forgotten, even if the last answer was 'no Hub'.
  await account(`qaAccount.keepReplica = true; qaAccount.state = 'unavailable'`);
  await until(() => account("document.getElementById('client-message').textContent.includes('couldn’t check')"), 'An unreachable service was not reported');
  assert.equal(await account("[crescentWelcome.step, qaAccount.savedReplica, qaAccount.forgotten].join()"), '11,true,0');
  // A Mac that was closed while the other one undid its setup finds out when it opens: it lands on the Hub choices, not on a conflict.
  await account(`qaAccount.keepReplica = false; qaAccount.paired = false; qaAccount.state = 'choose'; qaAccount.savedReplica = true; qaAccount.forgotten = 0;
    window.crescentWelcome.show(1)`);
  await accountStep(9);
  assert.equal(await account("[qaAccount.savedReplica, qaAccount.forgotten].join()"), 'false,1', 'The stale connection survived a new launch');
  await accountClick('#setup-host');
  await accountStep(10);
  // A claim that is refused says why. Several signed-in Profiles is not the same as a saved connection to another Hub.
  const refusedClaim = async (setup, expected, label) => {
    await account(`qaAccount.state = 'choose'; qaAccount.profiles = 1; qaAccount.savedReplica = false; qaAccount.keepReplica = true; qaAccount.claimConflict = '';
      ${setup}; window.crescentWelcome.show(9)`);
    await accountStep(9);
    await accountClick('#setup-host');
    await accountStep(1);
    await until(() => account(`document.getElementById('setup-message').textContent === ${JSON.stringify(expected)}`), label);
    assert.ok(await account("!document.getElementById('setup-retry').hidden && !document.getElementById('setup-continue').hidden"), label + ' lost its two buttons');
  };
  await refusedClaim("qaAccount.profiles = 2", 'More than one Profile in this browser is signed in to Crescent Cloud. Sign out of the others, then check again.', 'The several-Profiles message');
  await refusedClaim("qaAccount.savedReplica = true", hubChecks.CONFLICT_WORDS.relationship, 'The saved-connection message');
  await shot('claim-refused-saved-connection', interrupted.sessionId);
  await refusedClaim("qaAccount.claimConflict = 'other'", hubChecks.CONFLICT_WORDS.other, 'The generic message');
  // Check again with the Hub gone clears the saved connection, and the next claim is accepted.
  await account("qaAccount.state = 'choose'; qaAccount.profiles = 1; qaAccount.savedReplica = true; qaAccount.claimConflict = ''; qaAccount.keepReplica = false; qaAccount.forgotten = 0");
  await accountClick('#setup-retry');
  await accountStep(9);
  assert.equal(await account("[qaAccount.savedReplica, qaAccount.forgotten].join()"), 'false,1');
  await accountClick('#setup-host');
  await accountStep(10);
  await account("qaAccount.modelReplica = false; qaAccount.keepReplica = false; qaAccount.savedReplica = false; qaAccount.profiles = 1; qaAccount.claimConflict = ''; qaAccount.state = 'choose'; window.crescentWelcome.show(9)");
  await accountStep(9);

  // Switching accounts in another window must not carry over the first
  // account's claimed Hub or its Recovery Kit confirmation.
  await account("qaAccount.state = 'guest'; window.crescentWelcome.show(1)");
  await emailReady();
  await submitAccount('signedIn');
  await accountStep(9);
  assert.equal(await account("document.getElementById('hub-local').hidden"), false);
  assert.equal(await account("document.getElementById('setup-host').dataset.accountAction"), 'claim');
  await accountClick('#setup-host');
  await accountStep(10);
  assert.equal(await account("document.getElementById('kit-continue').disabled"), true);
  await account("qaAccount.state = 'unavailable'; window.crescentWelcome.show(10)");
  await until(() => account("!document.getElementById('kit-retry').hidden"), 'Missing Recovery Kit retry');
  await accountStep(10);
  await account("qaAccount.state = 'recoveryKit'");
  await accountClick('#kit-retry');
  await until(() => account("!document.getElementById('kit-copy').disabled"), 'Recovery Kit did not recover after retry');

  // The other-Mac choice waits for a remote Hub without reserving a host here.
  await account("qaAccount.state = 'guest'; window.crescentWelcome.show(1)");
  await emailReady();
  await submitAccount('signedIn');
  await accountStep(9);
  await browser.send('Emulation.setDeviceMetricsOverride', {width: 930, height: 540, deviceScaleFactor: 1, mobile: false}, interrupted.sessionId);
  await browser.send('Emulation.setEmulatedMedia', {features: [{name: 'prefers-reduced-motion', value: 'reduce'}]}, interrupted.sessionId);
  const assertHubLayout = async () => assert.deepEqual(await account(`(() => {
    const panel = document.querySelector('.left');
    const footer = document.querySelector('.step:not([hidden]) .foot');
    return [panel.scrollHeight <= panel.clientHeight, footer.getBoundingClientRect().bottom <= innerHeight,
      getComputedStyle(document.querySelector('.steps i')).transitionDuration];
  })()`), [true, true, '0s'], 'Hub setup must fit at 930 × 540 and respect reduced motion');
  await assertHubLayout();
  assert.deepEqual(await account(`['setup-host', 'setup-other'].map(id => {
    const button = document.getElementById(id);
    return [button.disabled, button.hidden, document.getElementById(button.getAttribute('aria-labelledby')).textContent];
  })`), [[false, false, 'Use this Mac as my Hub'], [false, false, 'Use another Mac as my Hub']]);
  await account(`qaAccount.otherHubStart = qaAccount.calls.length; qaAccount.holdLookup = true;
    document.getElementById('setup-other').click(); document.getElementById('setup-other').click()`);
  await accountStep(12);
  await assertHubLayout();
  const otherHubStatus = value => until(() => account(
    `document.getElementById('other-hub-status').textContent.includes(${JSON.stringify(value)})`),
    'Expected other-Mac Hub status was missing');
  await otherHubStatus('Checking for your Hub');
  assert.deepEqual(await account(`[
    document.activeElement.id, document.getElementById('other-hub-status').getAttribute('role'),
    document.getElementById('other-hub-check').getAttribute('aria-disabled'),
  ]`), ['title-12', 'status', 'true']);
  await accountClick('#other-hub-check');
  assert.deepEqual(await account('qaAccount.calls.slice(qaAccount.otherHubStart)'), [['accountSetup', 'lookup']]);
  await account('qaAccount.finishLookup()');
  await otherHubStatus('Waiting for you to set up a Hub');
  const actionGap = await account(`document.getElementById('other-hub-check').getBoundingClientRect().top -
    document.getElementById('other-hub-status').closest('.notice').getBoundingClientRect().bottom`);
  assert.ok(actionGap >= 12 && actionGap <= 32, 'Check now should sit directly below the Hub status');
  await shot('waiting-for-hub', interrupted.sessionId);
  await browser.send('Emulation.setDeviceMetricsOverride', {width: 390, height: 360, deviceScaleFactor: 1, mobile: false}, interrupted.sessionId);
  assert.ok(await account(`(() => {
    const panel = document.querySelector('.left');
    panel.scrollTop = 0;
    const titleVisible = document.getElementById('title-12').getBoundingClientRect().top >= panel.getBoundingClientRect().top;
    panel.scrollTop = panel.scrollHeight;
    return titleVisible && document.getElementById('other-hub-check').getBoundingClientRect().bottom <= innerHeight;
  })()`), 'A short window must scroll from the heading to the actions');
  await browser.send('Emulation.setDeviceMetricsOverride', {width: 930, height: 540, deviceScaleFactor: 1, mobile: false}, interrupted.sessionId);

  // A successful result from an abandoned visit must not move the user
  // off the choices screen or redirect a later visit to the wait screen.
  await account(`qaAccount.holdLookup = true; document.getElementById('other-hub-check').click();
    document.getElementById('other-hub-back').click()`);
  await accountStep(9);
  assert.equal(await account('document.activeElement.id'), 'title-9');
  await account(`qaAccount.state = 'connected'; qaAccount.finishLookup()`);
  await until(() => account(`document.getElementById('setup-host').disabled && !document.getElementById('setup-other').hidden`),
    'A remotely registered Hub must disable local claiming on return to choices');
  await accountStep(9);
  await account(`qaAccount.state = 'choose'; document.getElementById('setup-other').click()`);
  await otherHubStatus('Waiting for you to set up a Hub');
  await account(`qaAccount.holdLookup = true; document.getElementById('other-hub-check').click();
    document.getElementById('other-hub-back').click()`);
  await account(`document.getElementById('setup-other').click(); qaAccount.finishLookup('connected')`);
  await otherHubStatus('Waiting for you to set up a Hub');
  await accountStep(12);

  await account("qaAccount.state = 'unavailable'; document.getElementById('other-hub-check').click()");
  await otherHubStatus('couldn’t check for your Hub');
  await account("qaAccount.state = 'waiting'");
  await otherHubStatus('Your Hub is registered'); // Automatic check after the failed lookup.
  await account("qaAccount.state = 'hubOffline'; document.getElementById('other-hub-check').click()");
  await otherHubStatus('couldn’t reach your Hub');
  assert.ok(await account(`qaAccount.calls.slice(qaAccount.otherHubStart).every(
    ([name, action]) => name === 'accountSetup' && action === 'lookup')`));

  await account("qaAccount.paired = true; document.getElementById('other-hub-check').click()");
  await until(() => account("!document.getElementById('hub-route-options').closest('[hidden]')"), 'Paired Mac could not edit its private route');
  await accountClick('#other-hub-check');
  assert.deepEqual(await account('qaAccount.calls.at(-1)'), ['accountSetup', 'retry']);
  await account(`qaAccount.paired = false; qaAccount.state = 'invitationEnded'`);
  await otherHubStatus('invitation expired');
  await accountClick('#other-hub-renew');
  await otherHubStatus('Crescent Browser is connecting this Mac');
  assert.deepEqual(await account('qaAccount.calls.at(-1)'), ['accountSetup', 'retryEnrollment']);
  await account("qaAccount.state = 'connected'");
  await accountStep(11);
  assert.equal(await account("document.getElementById('client-message').textContent"), 'Connected to your existing Hub.');
  assert.equal(await account("document.getElementById('hub-route-options').closest('.step').dataset.step"), '11');
  assert.ok(await account(`qaAccount.calls.slice(qaAccount.otherHubStart).every(
    ([name, action]) => name === 'accountSetup' && ['lookup', 'retry', 'retryEnrollment'].includes(action))`));
  await until(() => account("!document.getElementById('client-continue').hidden"), 'A connected Mac was not offered to continue');
  await accountClick('#client-continue');
  await accountStep(5);
  await browser.send('Emulation.clearDeviceMetricsOverride', {}, interrupted.sessionId);
  await browser.send('Emulation.setEmulatedMedia', {features: []}, interrupted.sessionId);

  // A separate signed-in Mac follows the existing Hub route even if that Hub
  // is unreachable. Only its local setup can advance.
  await account(`qaAccount.state = 'guest'; qaAccount.afterSignIn = 'hubOffline'; window.crescentWelcome.show(1)`);
  if (socialAvailable) {
    await socialReady();
    await account("qaAccount.socialResult = 'signedIn'");
    await accountClick('[data-social-provider="google"]');
  } else {
    await emailReady();
    await submitAccount('signedIn');
  }
  await accountStep(11);
  assert.match(await account("document.getElementById('client-message').textContent"), /couldn’t reach your Hub to connect/);
  await account(`qaAccount.paired = true; document.getElementById('client-retry').click()`);
  await until(() => account("document.getElementById('client-message').textContent.includes('paired and waiting')"), 'Paired Mac did not show an offline status');
  assert.ok(await account("document.getElementById('client-continue').hidden"), 'A paired Mac whose Hub is offline was offered to continue');
  await account("qaAccount.state = 'connected'; document.getElementById('client-retry').click()");
  await until(() => account("!document.getElementById('client-continue').hidden"), 'Reaching the Hub did not offer to continue');
  await accountClick('#client-continue');
  await accountStep(5);
  await accountClick('.step:not([hidden]) [data-primary]');
  await accountStep(7);
  assert.ok(await account("qaAccount.calls.every(([name]) => name !== 'seedFavorites')"));
  await accountClick('.step:not([hidden]) [data-action=back]');
  await accountStep(5);
  await accountClick('.step:not([hidden]) [data-action=back]');
  await accountStep(11);
  await until(() => account("!document.getElementById('hub-route-options').hidden"), 'Private route input is missing');
  await account(`document.getElementById('hub-endpoint').value = '100.70.80.90:5167';
    document.getElementById('hub-route').requestSubmit()`);
  await until(() => account("document.getElementById('client-message').textContent === 'Connected to your existing Hub.'"), 'Joined Mac did not show connected state');
  assert.match(await account("document.getElementById('verified-route').textContent"), /Verified tailnet address/);
  assert.ok(await account("qaAccount.calls.some(([name, action, endpoint]) => name === 'accountSetup' && action === 'verifyRoute' && endpoint === '100.70.80.90:5167')"));
  await until(() => account("!document.getElementById('client-continue').hidden"), 'A verified route did not offer to continue');
  await accountClick('#client-continue');
  await accountStep(5);
  await accountClick('.step:not([hidden]) [data-primary]');
  await accountStep(7);
  await accountClick('.step:not([hidden]) [data-primary]');
  await accountStep(8);
  // Platforms without personal Hub setup return local after a successful login.
  await account("qaAccount.state = 'guest'; qaAccount.afterSignIn = 'local'; window.crescentWelcome.show(1)");
  await emailReady();
  await submitAccount('signedIn');
  await accountStep(2);
  await closeApp();
  const local = JSON.parse(await readFile(join(dir, 'Local State'), 'utf8'));
  assert.ok(local.crescent?.first_run_pending && !local.browser?.first_run_finished);
  await launch(destination);
  const {evaluate, sessionId, target} = await setup();
  const click = selector => evaluate(`document.querySelector(${JSON.stringify(selector)}).click()`);
  const step = n => until(() => evaluate('window.crescentWelcome.step === ' + n), 'Missing step ' + n);
  const next = () => click('.step:not([hidden]) [data-primary]');
  await step(1);
  assert.equal(await evaluate("document.querySelector('#title-1').textContent"), 'Welcome to Crescent Browser.');
  assert.deepEqual(await evaluate(`(() => {
    const rect = document.querySelector('#frame').getBoundingClientRect();
    return [rect.left, rect.top, innerWidth - rect.right, innerHeight - rect.bottom];
  })()`), [0, 0, 0, 0], 'Setup must fill the native content area on all four sides');
  if (headed && process.platform === 'darwin') {
    assert.ok(await evaluate('innerHeight === outerHeight && innerWidth === outerWidth'),
      'The Mac setup page must extend behind the native window controls');
  }
  await click('#setup-continue');
  await step(16);
  await click('#check-continue');
  if (await evaluate("window.crescentWelcome.step === 16 && !document.getElementById('check-warning').hidden")) await click('#check-continue');
  await step(2);
  await click('[data-action="skip-import"]');
  await step(5);
  await click('[data-theme="pixel"]');
  await until(() => evaluate("window.crescentWelcome.server.themeOptions.eclipse?.preset === 'pixel'"), 'Pixel selection did not persist');
  assert.ok(await evaluate("document.querySelector('#look-icon').decode().then(()=>true)"));
  // Appearance page: literal labels, a palette icon button for the Space color
  // editor, and a preview drawn from the real tokens that follows every choice.
  const labelOf = selector => evaluate(`document.querySelector(${JSON.stringify(selector)}).textContent.replace(/\\s+/g, ' ').trim()`);
  assert.match(await labelOf('[data-theme="pixel"]'), /^Pixel \(Popular\)/);
  assert.match(await labelOf('[data-layout="sidebar"]'), /^Sidebar \(Recommended\)/);
  assert.deepEqual(await evaluate(`(() => {
    const button = document.querySelector('#edit-theme');
    return [button.tagName, button.getAttribute('aria-label'), button.textContent.trim(), !!button.querySelector('svg'), button.disabled];
  })()`), ['BUTTON', 'Open Space color editor', '', true, false],
  'The Space color editor must be an unlabeled-by-text palette icon button with an accessible name');
  const look = () => evaluate(`(() => {
    const w = document.querySelector('#look-window');
    const q = s => getComputedStyle(w.querySelector(s)).display !== 'none';
    return {theme: w.dataset.theme, layout: w.dataset.layout, toolbar: w.dataset.toolbar, fill: w.dataset.fill,
      sidebar: q('.lw-sidebar'), tabstrip: q('.lw-tabstrip'), toolbarRow: q('.lw-toolbar'), head: q('.lw-sbhead'),
      top: getComputedStyle(w).getPropertyValue('--lk-top').trim(), accent: getComputedStyle(w).getPropertyValue('--lk-accent').trim(), caption: document.querySelector('#look-caption').textContent};
  })()`);
  const pixelLook = await look();
  assert.deepEqual([pixelLook.theme, pixelLook.layout, pixelLook.toolbar, pixelLook.sidebar, pixelLook.tabstrip],
    ['eclipse', 'sidebar', 'standard', true, false], 'Pixel preview should draw Eclipse in a sidebar window');
  assert.match(pixelLook.caption, /^Pixel · Sidebar$/);
  // Keep every control, and the preview, inside the page at this window size.
  assert.deepEqual(await evaluate(`(() => {
    const left = document.querySelector('.left').getBoundingClientRect();
    const right = document.querySelector('.right').getBoundingClientRect();
    const stage = document.querySelector('#look-stage').getBoundingClientRect();
    const clipped = [...document.querySelectorAll('.step:not([hidden]) :is(button, .look-head, .foot)')].filter(e => {
      const b = e.getBoundingClientRect();
      return b.width && (b.right > left.right + 1 || b.bottom > innerHeight + 1 || b.top < 0);
    }).map(e => e.id || e.className);
    return {clipped, preview: right.width === 0 || (stage.left >= right.left - 1 && stage.right <= right.right + 1 && stage.bottom <= right.bottom + 1)};
  })()`), {clipped: [], preview: true}, 'Appearance controls or preview are clipped');
  await shot('pixel-before-first-window', sessionId);
  await click('[data-theme="aurora"]');
  await until(() => evaluate("window.crescentWelcome.server.themeOptions.afterglow?.preset === 'aurora'"), 'Aurora selection did not persist');
  await until(async () => (await look()).theme === 'afterglow', 'Aurora preview did not switch to the Afterglow look');
  assert.equal((await look()).toolbar, 'hidden', 'Afterglow has no toolbar: its navigation lives in the sidebar');
  assert.ok((await look()).head && !(await look()).toolbarRow, 'Afterglow preview should draw navigation in the sidebar');
  await shot('aurora-before-first-window', sessionId);
  // Spectrum and Mono change the Prism preview; each theme family draws its own look.
  const colours = {};
  await click('[data-theme="prism"]');
  await until(async () => (await look()).theme === 'prism', 'Prism preview did not switch');
  for (const mode of ['spectrum', 'mono']) {
    await click(`#modes [data-mode="${mode}"]`);
    await until(() => evaluate(`window.crescentWelcome.server.mode === ${JSON.stringify(mode)}`), mode + ' did not persist');
    colours[mode] = (await look());
    assert.equal(colours[mode].fill, 'gradient');
    assert.match(colours[mode].caption, new RegExp('^Prism · ' + (mode === 'mono' ? 'Mono' : 'Spectrum')));
  }
  assert.notEqual(colours.spectrum.accent, colours.mono.accent, 'Spectrum and Mono should paint different accents in the preview');
  await click('[data-theme="meridian"]');
  await until(async () => (await look()).theme === 'meridian', 'Meridian preview did not switch');
  assert.equal((await look()).toolbar, 'title');
  // The tab layout changes the preview at once and survives a round trip.
  await click('[data-layout="top"]');
  await until(async () => { const l = await look(); return l.layout === 'top' && l.tabstrip && l.toolbarRow && !l.sidebar; }, 'Tabs-on-top preview did not draw a tab strip');
  await until(() => evaluate("window.crescentWelcome.server.layout === 'top'"), 'Tabs on top did not persist');
  await shot('meridian-top-tabs-preview', sessionId);
  await click('[data-layout="sidebar"]');
  await until(async () => { const l = await look(); return l.layout === 'sidebar' && l.sidebar && !l.tabstrip; }, 'Sidebar preview did not return');
  await until(() => evaluate("window.crescentWelcome.server.layout === 'sidebar'"), 'Sidebar layout did not persist');
  // Setup continues with the Aurora look, as before.
  await click('[data-theme="aurora"]');
  await until(() => evaluate("window.crescentWelcome.server.themeOptions.afterglow?.preset === 'aurora'"), 'Aurora selection did not persist');
  // A first-run guest may have fetched state before the local session finished loading.
  await evaluate('window.crescentWelcome.server.favoritesAvailable = false');
  assert.deepEqual((await pages()).map(t => t.url), [welcome]);
  await next();
  await step(6);
  await until(() => evaluate('document.querySelectorAll("#favorites [data-favorite]").length === 8'), 'Favorites grid did not hydrate');
  // The step is the Favorites grid: remove all but GitHub and Gmail, then move GitHub first.
  for (const id of ['calendar', 'slack', 'notion', 'figma', 'spotify', 'youtube']) await click(`[data-favorite="${id}"] .favorite-remove`);
  await evaluate(`(() => {
    const tile = document.querySelector('#favorites [data-favorite="github"]');
    tile.focus();
    tile.dispatchEvent(new KeyboardEvent('keydown', {key: 'ArrowLeft', altKey: true, bubbles: true}));
  })()`);
  assert.equal(await evaluate('window.crescentWelcome.favorites.join()'), 'github,gmail');
  await shot('favorites', sessionId);
  await next();
  await step(7);
  await next();
  await step(8);
  await next();
  const launchTab = await until(async () => (await pages()).find(t => t.url === destination && t.targetId !== target.targetId), 'Requested page did not open');
  await until(async () => !(await pages()).some(t => t.targetId === target.targetId), 'Setup did not close');
  const guideTab = await until(async () => (await pages()).find(t => t.url === guide), 'Welcome guide did not open');
  const guideWindow = await browser.send('Browser.getWindowForTarget', {targetId: guideTab.targetId});
  const launchWindow = await browser.send('Browser.getWindowForTarget', {targetId: launchTab.targetId});
  assert.equal(guideWindow.windowId, launchWindow.windowId, 'Guide should open as a normal browsing tab');
  const fieldGuide = await attach(guideTab.targetId);
  await until(() => fieldGuide.evaluate("document.querySelector('#hub-status')?.textContent.length > 0"), 'Guide did not receive its Hub state');
  assert.equal(await fieldGuide.evaluate("document.querySelectorAll('main section').length"), 5);
  await shot('field-guide', fieldGuide.sessionId);
  await fieldGuide.evaluate(`document.querySelector('a[href="#film"]').click()`);
  assert.equal(await fieldGuide.evaluate("location.hash"), '#film');
  const video = await fieldGuide.evaluate(`(async () => {
    const player = document.querySelector('video');
    await player.play();
    await new Promise(resolve => setTimeout(resolve, 800));
    player.pause();
    return {currentTime: player.currentTime, duration: player.duration, width: player.videoWidth};
  })()`, true);
  assert.equal(video.duration, 16);
  assert.equal(video.width, 768);
  assert.ok(video.currentTime > 0, 'The bundled tour did not play');
  await shot('field-guide-tour', fieldGuide.sessionId);

  const guideEval = fieldGuide.evaluate;
  const guideClick = selector => guideEval(`document.querySelector(${JSON.stringify(selector)}).click()`);
  await guideEval("setTimeout(() => document.querySelector('#practice-room a').click(), 0); true");
  await until(() => guideEval("window.crescentGuide?.chapter === 'tabs'"), 'Could not open the practice room');
  await guideClick('#lesson .steps-nav .btn-primary');
  await until(() => guideEval("!!document.querySelector('#lesson .keys .kbd')"), 'Practice did not show the browser’s pin shortcut');
  await guideClick('[data-key=do-pin]');
  await guideClick('#lesson .steps-nav .btn-primary');
  await guideClick('[data-key=do-folder]');
  assert.match(await guideEval("document.querySelector('[aria-label=\"Pinned tabs\"]').innerText"), /Weekends/);

  await guideClick('[data-chapter=find]');
  assert.match(await guideEval(`(() => {
    const input = document.querySelector('[data-key=bar]');
    input.value = 'pasta';
    input.dispatchEvent(new Event('input', {bubbles: true}));
    return document.querySelector('.bar-row').innerText;
  })()`), /Pasta recipe/);
  await guideEval("setTimeout(() => document.querySelector('.gs-foot a').click(), 0); true");
  await until(() => guideEval("location.pathname === '/guide' && location.hash === '#practice-room'"), 'Could not return to the guide');
  await guideEval("location.hash = '#split'");
  await until(() => guideEval("location.pathname === '/practice' && window.crescentGuide?.chapter === 'split'"), 'Practice chapter deep link failed');
  await guideClick('[data-key=do-split]');
  assert.equal(await guideEval("document.querySelectorAll('.panes .pane').length"), 2);
  await until(() => guideEval("document.querySelector('#lesson .keys')?.innerText.includes('Shift-click')"), 'Peek shortcut did not load');
  assert.ok(await guideEval(`document.querySelector('[data-key=peek-link]').dispatchEvent(
    new MouseEvent('click', {bubbles: true, shiftKey: true}));
    !!document.querySelector('.peek[role=dialog]')`));
  await shot('practice-room', fieldGuide.sessionId);
  await closeApp();
  const prefs = await readPreferences();
  assert.equal(prefs.crescent?.onboarding?.completed, true);
  assert.equal(prefs.crescent?.theme?.options?.afterglow?.preset, 'aurora');
  const folderId = await assertWelcomeLibrary();
  await launch(destination);
  await until(async () => (await pages()).some(t => t.url === destination), 'Missing browser on relaunch');
  assert.ok(!(await pages()).some(t => t.url === welcome));
  // Welcome never appears as a tab of a browser window. Opening it as one (as an earlier QA run did, by createTarget) must end with that tab gone and the
  // setup window in its place; the page of that window is the one that finishes setup.
  const replayUrl = welcome + '?step=8';
  const {targetId: replayId} = await browser.send('Target.createTarget', {url: replayUrl});
  await until(async () => !(await pages()).some(t => t.targetId === replayId), 'The Welcome tab was left in the browser window');
  const replayWindow = await until(async () => (await pages()).find(t => t.targetId !== replayId && t.url === welcome), 'The setup window did not open in place of the tab');
  assert.equal((await pages()).filter(t => t.url === welcome).length, 1, 'More than one Welcome page after the guard moved the tab (Getting Started pages are tabs of their own): ' + JSON.stringify((await browser.send('Target.getTargets')).targetInfos.map(t => [t.type, t.url.slice(0, 60), t.targetId.slice(0, 6)])));
  assert.ok((await pages()).some(t => t.url === destination), 'The browser window lost its own page when the Welcome tab was moved out');
  const replay = await attach(replayWindow.targetId);
  await until(() => replay.evaluate("document.body?.dataset.ready === 'true'"), 'Could not reopen setup');
  assert.equal(await replay.evaluate('window.crescentWelcome.server.standalone'), true, 'The reopened setup is not the standalone window page');
  await replay.evaluate('window.crescentWelcome.show(8)');
  await replay.evaluate("document.querySelector('.step:not([hidden]) [data-primary]').click()");
  await until(async () => !(await pages()).some(t => t.targetId === replayWindow.targetId && t.url === welcome), 'Reopened setup did not finish');
  await closeApp();
  await assertWelcomeLibrary(folderId);
  console.log('STANDALONE_ONBOARDING_PASS: platform sign-in options, direct email, Recovery Kit, other-Mac Hub setup, offline and connected Hub routes, appearance, Favorites, deferred URL, guide video, practice room, native pins, replay without duplicate seeding');
} finally {
  await closeApp();
  await rm(dir, {recursive: true, force: true});
}
