#!/usr/bin/env node
// Crescent onboarding QA (chrome://crescent-welcome), headless and CDP-driven.
//
// Launches the built browser with a fresh synthetic Profile and a synthetic
// source root (fake Arc, Chrome and Brave data folders built from fixtures/import,
// passed with --crescent-import-source-root so the real home is never
// consulted), and a fixture accounts service on 127.0.0.1
// (tools/welcome-fake-accounts.mjs, passed with --crescent-accounts-origin) with one
// synthetic account that has no library yet.
// This suite exercises the directly opened welcome and guide pages. The
// standalone launch gate and first browser window are checked by
// chromium-standalone-onboarding-qa.mjs.
//
// The way through Welcome (2026-12-18): page 1 only signs in (no way on without an
// account); page 2 is "How will you use Crescent?" ("Just this Mac" is one click, "On
// several devices" opens the slider and the plan cards that fit it, side by side); then
// Import (found browsers can be chosen; there is no checklist page between), Appearance,
// Favorites and Privacy, whose first switch is "Make Crescent your default browser" (on until
// turned off) and whose button is Finish: it plays "You’re all set." and then the window closes
// (a tab, here, goes on to Getting Started).
//
// Accessibility is forced on (--force-renderer-accessibility) so Blink's
// WebUI accessibility DCHECKs (e.g. names on generic containers) fire here as
// they would for VoiceOver users of a DCHECK build.
//
// Safety: macOS system notifications are disabled for the run
// (--disable-features=SystemNotifications), the default-browser switch is turned off before
// Finish (Finish would otherwise ask macOS to change the default browser, with its own
// confirmation), and no real browser data is consulted.
//
// Usage: node tools/chromium-onboarding-qa.mjs [browser-binary] [--out <dir>]
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {mkdtemp, mkdir, readFile, realpath, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join, resolve, dirname} from 'node:path';
import {fileURLToPath} from 'node:url';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser} from './chromium-test-process.mjs';
import {FAKE_ACCOUNT, startFakeAccounts} from './welcome-fake-accounts.mjs';
import * as pageTwoChecks from './welcome-page-two-checks.mjs';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const argv = process.argv.slice(2);
const outIndex = argv.indexOf('--out');
const out = resolve(outIndex >= 0 ? argv[outIndex + 1] : join(root, 'research/design/prism-apply'));
const binaryArg = argv.find((a, i) => !a.startsWith('--') && argv[i - 1] !== '--out');
const app = await findTestBrowser(binaryArg);
const sleep = ms => new Promise(r => setTimeout(r, ms));
const checks = [];
const check = (name, pass, detail) => { checks.push({name, pass: !!pass, ...(detail === undefined ? {} : {detail})}); return !!pass; };

// --- synthetic home with Arc and Chrome data (fixtures only) ---
// realpath: the importer rejects linked folders, and macOS /var is a link.
const scratch = await realpath(await mkdtemp(join(tmpdir(), 'crescent-onboarding-')));
const home = join(scratch, 'home');
const userData = join(scratch, 'user-data');
async function syntheticSource(browser, folder, fixture = browser.toLowerCase()) {
  const snapshot = JSON.parse(await readFile(join(root, `fixtures/import/${fixture}-snapshot.json`), 'utf8'));
  // A source built from another's fixture gets its own Profile names, so each
  // preview is checked on its own.
  if (fixture !== browser.toLowerCase()) for (const p of snapshot.profiles) p.name = `${browser} ${p.name}`;
  const source = join(home, 'Library/Application Support', folder);
  await mkdir(source, {recursive: true});
  await writeFile(join(source, 'Local State'), JSON.stringify({profile: {info_cache: Object.fromEntries(
    snapshot.profiles.map(p => [p.key, {name: p.name}]))}}));
  if (browser === 'Arc') await writeFile(join(source, 'StorableSidebar.json'), JSON.stringify(snapshot.arc));
  for (const profile of snapshot.profiles) {
    const dir = join(source, profile.key);
    await mkdir(dir, {recursive: true});
    await writeFile(join(dir, 'Preferences'), '{}');
    if (profile.bookmarks) await writeFile(join(dir, 'Bookmarks'), JSON.stringify(profile.bookmarks));
  }
  return snapshot.profiles.map(p => p.name);
}
const arcProfiles = await syntheticSource('Arc', 'Arc');
const chromeProfiles = await syntheticSource('Chrome', 'Google/Chrome');
// A browser outside the five main ones: listed only because it is found.
const braveProfiles = await syntheticSource('Brave', 'BraveSoftware/Brave-Browser', 'chrome');
await mkdir(userData, {recursive: true});

// The account service of this run: one synthetic account, no library yet. Nothing here listens beyond 127.0.0.1, and it is closed at the end.
const accounts = await startFakeAccounts({providers: ['apple', 'google', 'microsoft']});

let browserLog = '';
// reducedMotion: the "all set" moment is 1 s with no confetti (the default here); without it, 1.5 s with confetti.
function launch({importFeature = true, dataDir = userData, reducedMotion = true} = {}) {
  const child = spawn(app, [
    '--headless=new', '--no-first-run', '--disable-gpu', '--use-mock-keychain', ...(reducedMotion ? ['--force-prefers-reduced-motion'] : []),
    '--force-renderer-accessibility', `--crescent-accounts-origin=${accounts.origin}`,
    // Page-level test: Welcome is driven from a tab. The app moves such a tab to the setup window; this switch turns that guard off (see chromium-standalone-onboarding-qa.mjs for the guard).
    '--crescent-allow-welcome-tab',
    // The import sheet is on by default, so "import off" turns it off explicitly.
    importFeature ? '--disable-features=SystemNotifications' : '--disable-features=SystemNotifications,CrescentBrowserImportPreview',
    ...(importFeature ? ['--enable-features=CrescentBrowserImportPreview'] : []),
    '--no-default-browser-check', '--disable-background-networking', '--window-size=1280,820',
    `--user-data-dir=${dataDir}`, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1',
    // Import detection and previews read only this synthetic folder.
    `--crescent-import-source-root=${join(home, 'Library/Application Support')}`,
  ], {detached: true, stdio: ['ignore', 'ignore', 'pipe']});
  child.stderr.on('data', d => { browserLog = (browserLog + d).slice(-20000); });
  return child;
}
async function debuggerPort(dataDir = userData) {
  for (let i = 0; i < 150; i++) {
    try {
      const [port] = (await readFile(join(dataDir, 'DevToolsActivePort'), 'utf8')).split('\n');
      if (/^\d+$/.test(port)) return port;
    } catch {}
    await sleep(200);
  }
  throw new Error('Debugger did not start');
}
const listTargets = async port => (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).filter(t => t.type === 'page');
async function openWelcome(port) {
  const version = await (await fetch(`http://127.0.0.1:${port}/json/version`)).json();
  const browser = await connectCDP(version.webSocketDebuggerUrl);
  await browser.send('Target.createTarget', {url: 'chrome://crescent-welcome/'});
  browser.close();
}
async function quit(port, child) {
  try {
    const version = await (await fetch(`http://127.0.0.1:${port}/json/version`)).json();
    const browser = await connectCDP(version.webSocketDebuggerUrl);
    browser.send('Browser.close').catch(() => {});
    await sleep(300);
    browser.close();
  } catch {}
  for (let i = 0; i < 50 && child.exitCode === null && child.signalCode === null; i++) await sleep(200);
  if (child.exitCode === null && child.signalCode === null) { try { process.kill(-child.pid, 'SIGTERM'); } catch {} await sleep(1000); }
}

const shots = join(out, 'onboarding');
await mkdir(shots, {recursive: true});
const result = {app: app.replace(root + '/', ''), checks, screenshots: []};
let child = launch();
try {
  const port = await debuggerPort();
  await openWelcome(port);
  let pages = [];
  for (let i = 0; i < 60 && !pages.some(t => t.url.startsWith('chrome://crescent-welcome')); i++) {
    await sleep(250);
    pages = await listTargets(port);
  }
  result.firstRunTargets = pages.map(t => t.url);
  check('Welcome URL loads', pages.some(t => t.url.startsWith('chrome://crescent-welcome')), result.firstRunTargets);
  check('Welcome URL does not redirect to intro or sign-in', !pages.some(t => /^chrome:\/\/(intro|signin|profile-picker)/.test(t.url)));
  const target = pages.find(t => t.url.startsWith('chrome://crescent-welcome'));
  if (!target) throw new Error('Onboarding did not open');
  const cdp = await connectCDP(target.webSocketDebuggerUrl);
  await cdp.send('Page.enable');
  await cdp.send('Runtime.enable');
  await cdp.send('Emulation.setDeviceMetricsOverride', {width: 1280, height: 820, deviceScaleFactor: 1, mobile: false});
  await cdp.send('Emulation.setFocusEmulationEnabled', {enabled: true});
  const evaluate = async (expression, awaitPromise = true) => {
    const {result: value, exceptionDetails} = await cdp.send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise});
    if (exceptionDetails) throw new Error(`${expression}: ${JSON.stringify(exceptionDetails.exception?.description || exceptionDetails)}`);
    return value.value;
  };
  const waitFor = async (expression, timeout = 15000) => {
    for (let t = 0; t < timeout; t += 100) { if (await evaluate(expression)) return true; await sleep(100); }
    return false;
  };
  const key = async (keyName, code) => {
    const base = {key: keyName, code, windowsVirtualKeyCode: {Enter: 13, Escape: 27}[keyName], nativeVirtualKeyCode: {Enter: 13, Escape: 27}[keyName]};
    await cdp.send('Input.dispatchKeyEvent', {type: 'rawKeyDown', ...base});
    if (keyName === 'Enter') await cdp.send('Input.dispatchKeyEvent', {type: 'char', text: '\r', ...base});
    await cdp.send('Input.dispatchKeyEvent', {type: 'keyUp', ...base});
  };
  const step = () => evaluate('window.crescentWelcome.step');
  const server = () => evaluate('window.crescentWelcome.server');
  const click = selector => evaluate(`(() => { const e = document.querySelector(${JSON.stringify(selector)}); if (!e) throw new Error('missing ${selector}'); e.click(); return true; })()`);
  const visibleText = () => evaluate(`document.querySelector('.step:not([hidden])').innerText`);
  const shoot = async name => {
    await sleep(350);
    const {data} = await cdp.send('Page.captureScreenshot', {format: 'png'});
    const file = join(shots, `${name}.png`);
    await writeFile(file, Buffer.from(data, 'base64'));
    result.screenshots.push(file.replace(root + '/', ''));
  };
  check('page ready', await waitFor(`document.body.dataset.ready === 'true'`));
  const initial = await server();
  check('initial state: Spectrum, sidebar, import available', initial.mode === 'spectrum' && initial.layout === 'sidebar' && initial.importAvailable, initial);
  check('page has no Chromium branding', !/Chromium/.test(await evaluate('document.body.innerText + document.title')));
  check('title and favicon', await evaluate(`document.title === 'Welcome to Crescent Browser' && !!document.querySelector('link[rel=icon]')`));
  // connect-src is 'none' by design, so load the favicon as an image.
  const favicon = await evaluate(`new Promise(r => { const i = new Image(); i.onload = () => r(i.naturalWidth); i.onerror = () => r(0); i.src = 'favicon-32.png'; })`);
  check('Prism favicon served as a 64 px PNG (32 @2x)', favicon === 64, favicon);
  check('network fetches blocked by CSP', await evaluate(`fetch('https://example.com').then(() => false, () => true)`));
  check('bundled Geist font is loaded', await evaluate(`document.fonts.ready.then(() => document.fonts.check('16px Geist'))`));
  check('step 1 shown and labelled', (await step()) === 1 && await evaluate(`document.getElementById('steps').getAttribute('aria-valuetext') === 'Account' && document.activeElement.id === 'title-1'`));
  // Page 1 only signs in: there is no way on without an account (no "Use without multi-device sync", no notice about Arc or Dia, no import card).
  const pageOne = await evaluate(`(() => {
    const first = document.querySelector('.step[data-step="1"]');
    return {
      gone: ['setup-continue', 'setup-continue-hint', 'source-notice', 'source-notice-title', 'setup-other'].filter(id => document.getElementById(id)),
      wayOn: [...first.querySelectorAll('button, a')].map(b => b.textContent.trim()).filter(t => /without|just this mac|skip|start fresh/i.test(t)),
      anyAction: first.querySelectorAll('[data-action="browse-local"], [data-action="skip-import"], #sources').length,
      words: /Arc or Dia|Coming from Arc|multi-device sync/.test(document.body.innerText + first.textContent),
    };
  })()`);
  check('page 1 has no local-only exit, no Arc/Dia notice and no import card', pageOne.gone.length === 0 && pageOne.wayOn.length === 0 && pageOne.anyAction === 0 && !pageOne.words, pageOne);
  if (process.platform === 'darwin') {
    await evaluate(`cr.webUIListenerCallback('social-providers-changed', ['apple', 'google', 'microsoft'])`);
    check('initial screen offers three social sign-in options and nothing that skips the account', await waitFor(`
      !document.getElementById('setup-social').hidden && !document.getElementById('setup-continue') &&
      [...document.querySelectorAll('[data-social-provider]')].map(button => button.dataset.socialProvider).join(',') === 'apple,google,microsoft'`));
    await evaluate("document.getElementById('setup-open-email').click()");
  }
  check('account screen offers direct email sign-in and nothing that skips the account', await waitFor(`
    !document.getElementById('setup-email').hidden && !document.getElementById('setup-continue') &&
    document.getElementById('setup-email').method === 'dialog' &&
    document.getElementById('setup-email-address').type === 'email' &&
    document.getElementById('setup-password').type === 'password' &&
    document.getElementById('setup-signin').textContent === 'Sign in'`));
  // Detected browsers are not announced on this page (the old "Coming from Arc" notice): Import is its own step, after the sync choice.
  await sleep(600);
  check('page 1 never mentions the detected Arc, even after the sources were looked at', await evaluate(`!document.getElementById('source-notice') && !/Arc/.test(document.querySelector('.step[data-step="1"]').innerText)`));
  await shoot('step-1-welcome-spectrum');

  // 1b. Signing in is the only way on. The email form goes to the fixture accounts service; its answer ("no library yet") leads to page 2.
  const pointer = (x, y) => cdp.send('Input.dispatchMouseEvent', {type: 'mouseMoved', x, y});
  await evaluate(`(() => {
    document.getElementById('setup-email-address').value = ${JSON.stringify(FAKE_ACCOUNT.email)};
    document.getElementById('setup-password').value = ${JSON.stringify(FAKE_ACCOUNT.password)};
    document.getElementById('setup-email').requestSubmit();
  })()`);
  check('signing in with the email form leads to page 2, "How will you use Crescent?"', await waitFor(`window.crescentWelcome.step === 9 && document.getElementById('title-9').textContent === 'How will you use Crescent?'`));
  check('the account service was asked who this is and what library it has, and nothing was claimed', accounts.signIns === 1 && accounts.hubActions.includes('lookup') &&
        accounts.hubActions.every(a => a === 'lookup'), {signIns: accounts.signIns, hubActions: accounts.hubActions});
  check('focus is on page 2’s heading', await evaluate(`document.activeElement.id === 'title-9'`));
  check('page 2 is ready: both ways enabled for an account with no library', await waitFor(`!document.getElementById('use-local').disabled && !document.getElementById('use-devices').disabled`));
  await shoot('step-9-how-will-you-use-crescent');

  // 1c. Page 2, in a real renderer: the two ways, the slider, the plan cards and the picture (tools/welcome-page-two-checks.mjs).
  const adapter = {
    assert, pause: sleep,
    page: expression => evaluate(expression),
    click: selector => click(selector),
    until: async (read, label) => { for (let i = 0; i < 150; i++) { if (await read()) return true; await sleep(100); } throw new Error(label); },
    key: async name => {
      const codes = {Home: 36, End: 35, ArrowLeft: 37, ArrowRight: 39};
      const base = {key: name, code: name, windowsVirtualKeyCode: codes[name], nativeVirtualKeyCode: codes[name]};
      await cdp.send('Input.dispatchKeyEvent', {type: 'rawKeyDown', ...base});
      await cdp.send('Input.dispatchKeyEvent', {type: 'keyUp', ...base});
    },
    mouse: (x, y) => pointer(x, y),
    shot: name => shoot(name),
  };
  for (const [name, run] of pageTwoChecks.PAGE_TWO_CHECKS) {
    let failure;
    try { await run(adapter); } catch (error) { failure = error; }
    check(`page 2 · ${name}`, !failure, failure && String(failure.message || failure).slice(0, 600));
  }
  check('four page 2 check groups ran', pageTwoChecks.PAGE_TWO_CHECKS.length === 4);
  // Leave the slider as a person would who then changes their mind: "Just this Mac" is one click.
  await evaluate(`document.getElementById('use-devices').getAttribute('aria-expanded') === 'true' && document.getElementById('use-devices').click()`);
  await shoot('step-9-several-devices');

  // 2. "Just this Mac" is one click: this Mac is recorded as local-only and Import is on the screen, with no page between (the default browser is Privacy's first switch now; notifications are
  // left at Chromium's own default and not asked about in Welcome).
  await click('#use-local');
  check('Just this Mac reaches Import in one click', await waitFor(`window.crescentWelcome.step === 2`));
  check('no default-browser, notifications or Local Network row is left in Welcome', await evaluate(`!document.querySelector('#checklist, [data-step="16"], [data-row="defaultBrowser"], [data-row="notifications"], [data-row="localNetwork"], [data-check="toggleNotifications"]')`));
  check('sources rendered (the five main ones plus detected Brave)', await waitFor(`document.querySelectorAll('#sources [data-source]').length === 6`));
  check('Import follows the sync choice and is titled “Bring your browser with you.”', await evaluate(`document.getElementById('title-2').textContent === 'Bring your browser with you.'`));
  const sources = await evaluate(`[...document.querySelectorAll('#sources [data-source]')].map(b => ({id: b.dataset.source, checked: b.getAttribute('aria-checked') === 'true', found: b.dataset.found === 'true',
    disabled: b.disabled, badge: b.querySelector('.badge-missing')?.textContent ?? '', label: b.getAttribute('aria-label')}))`);
  result.sources = sources;
  // The browsers found on this Mac can be chosen and come first; the others are greyed out as “Not on this Mac”.
  check('found on this computer only for detected Arc, Chrome and Brave, and listed first', sources.filter(s => s.found).map(s => s.id).join() === 'arc,chrome,brave' &&
        sources.slice(0, 3).every(s => s.found && !s.disabled && !s.badge && /, found on this Mac$/.test(s.label)), sources);
  check('the browsers that are not here are disabled and say “Not on this Mac”', sources.slice(3).length === 3 &&
        sources.slice(3).every(s => !s.found && s.disabled && s.badge === 'Not on this Mac' && !s.checked && /, not on this Mac$/.test(s.label)), sources);
  check('detected sources preselected', sources.filter(s => s.checked).map(s => s.id).join() === 'arc,chrome,brave');
  check('Import says how many browsers it found', await evaluate(`document.getElementById('sources-status').textContent`) === 'Found 3 browsers on this Mac. Review import brings them over; Start fresh skips this.');
  check('a browser that is not on this Mac cannot be focused or toggled', await evaluate(`(() => {
    const tile = document.querySelector('#sources [data-source="zen"]');
    tile.focus(); tile.click();
    return document.activeElement !== tile && tile.getAttribute('aria-checked') === 'false' && window.crescentWelcome.selected.join() === 'arc,chrome,brave';
  })()`));
  await click('#sources [data-source="arc"]');
  await click('#sources [data-source="arc"]');
  check('selection keeps list order after re-selecting', (await evaluate('window.crescentWelcome.selected')).join() === 'arc,chrome,brave');
  await shoot('step-2-import-sources-spectrum');

  // 3. Review per Profile through the native reader and sandboxed parser.
  await key('Enter', 'Enter');
  check('Enter advances to step 3', await waitFor(`window.crescentWelcome.step === 3`));
  check('previews parsed', await waitFor(`!document.getElementById('start-import').disabled`, 30000));
  const previews = await evaluate('window.crescentWelcome.previews');
  result.previews = previews.map(p => ({id: p.id, error: p.error, profiles: (p.profiles || []).map(x => ({name: x.name, items: x.items, spaces: x.spaces, extensions: x.extensions}))}));
  const previewNames = id => (previews.find(p => p.id === id)?.profiles || []).map(x => x.name).sort().join('|');
  check('review lists the synthetic Arc, Chrome and Brave Profiles, each from its own preview',
        previewNames('arc') === [...arcProfiles].sort().join('|') &&
        previewNames('chrome') === [...chromeProfiles].sort().join('|') &&
        previewNames('brave') === [...braveProfiles].sort().join('|'), result.previews);
  const reviewText = await evaluate(`document.getElementById('review').innerText`);
  check('review shows what each source brings and leaves behind',
        /pinned split view of two pages stays a split view/.test(reviewText) && /Bookmarks/i.test(reviewText), reviewText.slice(0, 1500));
  check('review button counts Profiles', /^Import \d+ Profiles?$/.test(await evaluate(`document.getElementById('start-import').textContent`)));
  // Confirmed once, here: every previewed Profile has its own box, ticked; unticking one is counted at once.
  const totalProfiles = previews.reduce((sum, p) => sum + (p.profiles || []).length, 0);
  check('each Profile has its own ticked box on the page', await evaluate(
    `[...document.querySelectorAll('#review input[data-token]')].filter(b => b.checked).length`) === totalProfiles);
  // One Profile stays unticked through the import: it must not come.
  const leftOutToken = await evaluate(`document.querySelector('#review input[data-token]').dataset.token`);
  await click('#review input[data-token]');
  check('unticking a Profile is counted', await waitFor(
    `document.getElementById('start-import').textContent === 'Import ${totalProfiles - 1} Profile${totalProfiles - 1 === 1 ? '' : 's'}'`));
  check('saved passwords are offered on the page, unticked', await evaluate(
    `(() => { const b = [...document.querySelectorAll('#review input[data-passwords]')]; return b.length > 0 && b.every(x => !x.checked); })()`));
  await shoot('step-3-import-review-spectrum');

  // Esc goes back, Enter returns.
  await key('Escape', 'Escape');
  check('Esc goes back to step 2', await waitFor(`window.crescentWelcome.step === 2`));
  await key('Enter', 'Enter');
  await waitFor(`window.crescentWelcome.step === 3`);
  await waitFor(`!document.getElementById('start-import').disabled`, 30000);
  check('the unticked Profile stays unticked after going Back and returning', await evaluate(
    `!document.querySelector('#review input[data-token="${leftOutToken}"]').checked`));

  // 4. Hand-off to the native import sheet and progress polling.
  await click('#start-import');
  check('import starts and shows progress (step 4)', await waitFor(`window.crescentWelcome.step === 4`));
  check('progress reflects the importer journal (pending until confirmed in the sheet)',
        await waitFor(`/Pending|In the import sheet|of \\d+ Profiles/.test(document.getElementById('progress').innerText)`));
  check('native import sheet opened (not unavailable)', !/not available/.test(await evaluate(`document.getElementById('progress-lede').textContent`)));
  await shoot('step-4-import-progress-spectrum');
  // No second confirmation: each source's sheet starts with the page's choices, closes when saved, the next opens,
  // and the page moves on by itself once every chosen Profile is imported.
  // Arc's Spaces bring their own looks, and Arc its Favorites: Appearance (5) and Favorites (6) are not shown.
  check('the chosen Profiles import with no second confirmation and the page moves on, past Appearance and Favorites', await waitFor(`window.crescentWelcome.step === 7`, 180000),
        await evaluate(`document.getElementById('progress').innerText`));
  const leftOutState = await evaluate(`window.crescentWelcome.importProgress(['${leftOutToken}']).then(p => p[0]?.state ?? 'none')`);
  check('the unticked Profile was not imported (the importer journal has no Profile for it)', leftOutState !== 'imported', leftOutState);
  // Done came from this run's own sheets: each opened under its own run id, saved by the sheet and then closed.
  const runs = await evaluate(`window.crescentWelcome.importRuns`);
  check('each source imported in this run has its own sheet run, saved and closed',
        runs.length > 0 && new Set(runs.map(r => r.run)).size === runs.length &&
        runs.every(r => r.saved && r.closed && r.importedFrom === r.source), runs);
  const recorded = await evaluate(`window.crescentWelcome.importRunsFor(${JSON.stringify([...runs.map(r => r.run), 'qa-never-opened'])})`);
  check('the browser recorded the same outcomes, and nothing for a run id no sheet was opened under',
        runs.every(r => recorded.some(x => x.run === r.run && x.known && x.saved && x.closed && x.source === r.source)) &&
        recorded.some(x => x.run === 'qa-never-opened' && !x.known && !x.saved && !x.closed), recorded);
  // A run id already used is refused, so its outcome is never overwritten, and no sheet opens for it.
  const direct = (message, args) => evaluate(`new Promise(done => {
    const earlier = window.cr.webUIResponse;
    window.cr.webUIResponse = (id, ok, value) => {
      if (id !== 'qa-direct') return earlier(id, ok, value);
      window.cr.webUIResponse = earlier;
      done(value);
    };
    chrome.send(${JSON.stringify(message)}, ['qa-direct', ...${JSON.stringify(args)}]);
  })`);
  if (runs.length) {
    const reused = await direct('openImport', [runs[0].source, runs[0].run, [], false]);
    check('a run id used before is refused and opens no sheet',
          reused === 'run-taken' && await direct('importSheetOpen', []) === false, reused);
  }

  check('importing from Arc applies Afterglow with no question (written to crescent.theme.id)',
        await waitFor(`window.crescentWelcome.theme === 'afterglow' && window.crescentWelcome.server?.theme === 'afterglow'`));
  await evaluate(`document.querySelector('.step[data-step="7"] [data-action="back"]').click()`);
  check('Back from Privacy skips Favorites and Appearance too', await waitFor(`![5, 6, 7].includes(window.crescentWelcome.step)`), await step());

  // 5. Look: themes (Arc import preselects Afterglow), Arc-style customizing,
  // Prism's Mono and the layout, all written to Profile prefs. Not on the way after an Arc import: opened here for its own checks.
  await evaluate(`window.crescentWelcome.show(5)`);
  check('step 5 shown', await waitFor(`window.crescentWelcome.step === 5`));
  check('five themes offered', await evaluate(
    `[...document.querySelectorAll('#themes [data-theme]')].map(b => b.dataset.theme).join() === 'pixel,aurora,prism,afterglow,meridian'`));
  check('importing from Arc preselects Afterglow (written to crescent.theme.id)',
        await waitFor(`window.crescentWelcome.theme === 'afterglow' && window.crescentWelcome.server?.theme === 'afterglow'`));
  check('Native color editor offered', await evaluate("!document.getElementById('edit-theme').disabled"));
  await click('#themes [data-theme="pixel"]');
  check('Pixel colorway saved', await waitFor("window.crescentWelcome.server.themeOptions.eclipse.preset === 'pixel'"));
  await click('#themes [data-theme="aurora"]');
  check('Aurora colorway saved', await waitFor("window.crescentWelcome.server.themeOptions.afterglow.preset === 'aurora'"));
  await click('#themes [data-theme="prism"]');
  check('Prism chosen shows Spectrum/Mono', await waitFor(
    `window.crescentWelcome.server?.theme === 'prism' && !document.getElementById('modes').hidden`));
  await shoot('step-5-look-spectrum');
  await click('#modes [data-mode="mono"]');
  check('Mono applied to page', await waitFor(`document.documentElement.dataset.mode === 'mono'`));
  check('Mono written to crescent.appearance.mode', (await server()).mode === 'mono');
  await click('[data-layout="top"]');
  check('Tabs on top writes vertical_tabs.enabled=false', await waitFor(`window.crescentWelcome.server.layout === 'top'`));
  await click('[data-layout="sidebar"]');
  check('Sidebar restores vertical tabs', await waitFor(`window.crescentWelcome.server.layout === 'sidebar'`));
  await shoot('step-5-look-mono');
  // A mouse click leaves focus on the chosen option; Enter must still continue.
  await evaluate(`document.querySelector('[data-layout="sidebar"]').focus()`);
  await key('Enter', 'Enter');
  // The Arc import above ran (the page's choices start the sheet by itself): Arc brings its Favorites, so the
  // Favorites step is skipped and Enter goes from appearance straight to privacy, with no Favorites staged.
  // (The Favorites grid itself is checked by tools/chromium-standalone-onboarding-qa.mjs, which imports nothing.)
  check('Enter on a focused option continues, past Favorites after an Arc import (step 5 to 7)',
        await waitFor(`window.crescentWelcome.step === 7`));
  check('no Favorites staged when Arc brought its own', (await evaluate('window.crescentWelcome.favoritesSaved.length')) === 0);

  // Cookies and notifications use their native prefs. Avoid external dialogs.
  await evaluate(`document.getElementById('title-7').focus()`);
  const privacy = await visibleText();
  check('privacy offers cookies and omits diagnostics', /third-party cookies/.test(privacy) && !/diagnostic report/i.test(privacy), privacy);
  await click('#cookies');
  check('third-party cookie blocking on', await waitFor(`window.crescentWelcome.server.thirdPartyCookiesBlocked === true`));
  check('privacy no longer carries notifications', await evaluate(`!document.getElementById('notifications')`));
  // "Make Crescent your default browser" is Privacy's first switch, on until turned off, where this build can offer it. It is turned off here: Finish would ask macOS to change the default browser.
  const defaultRow = await evaluate(`(() => {
    const row = document.getElementById('default-rule');
    return {shown: !!row && !row.closest('[hidden]') && !!row.getClientRects().length, first: document.querySelector('.step[data-step="7"] .rules').firstElementChild === row,
      on: document.getElementById('default-browser').getAttribute('aria-checked') === 'true', label: document.getElementById('default-label').firstChild.textContent};
  })()`);
  check('Privacy’s default-browser row is first and says “Make Crescent your default browser”', defaultRow.first && defaultRow.label === 'Make Crescent your default browser', defaultRow);
  if (defaultRow.shown) {
    check('the default-browser switch is on to begin with', defaultRow.on, defaultRow);
    if (!(await evaluate(`document.getElementById('default-browser').disabled`))) {
      await click('#default-browser');
      check('the default-browser switch can be turned off (so this run never asks macOS)', await evaluate(`document.getElementById('default-browser').getAttribute('aria-checked') === 'false'`));
    }
  }
  await shoot('step-7-privacy');

  // Privacy is the last real step: its button is Finish. There is no "Settle in on this Mac" page, no Get started and no Dock tip after it.
  check('Privacy ends setup: its button is Finish and no page follows it', await evaluate(`(() => {
    const primary = document.querySelector('.step[data-step="7"] [data-primary]');
    return primary.dataset.action === 'finish' && primary.textContent.replace(/\\s+/g, ' ').trim().startsWith('Finish') &&
      !document.querySelector('.step[data-step="8"]') && !document.getElementById('summary-next') && !document.getElementById('dock-help') &&
      !/Settle in on this Mac|Get started/.test(document.body.textContent) && document.getElementById('all-set').hidden;
  })()`));
  check('Mac settings no longer carry open at login', await evaluate(`!document.getElementById('open-at-login')`));
  // Finish (Enter on the page) plays "You’re all set." over the window; with reduced motion (this launch) it has no confetti and stays about a second. Then the window is asked to
  // close (a tab here: it goes on to Getting Started instead).
  await key('Enter', 'Enter');
  let allSet = null;
  for (let i = 0; i < 40 && !allSet; i++) {
    allSet = await evaluate(`(() => {
      const o = document.getElementById('all-set');
      return o && !o.hidden ? {title: document.getElementById('all-set-title').textContent, motion: o.dataset.motion, confetti: document.getElementById('all-set-confetti').children.length,
        inert: document.getElementById('frame').inert, focus: document.activeElement.id, mark: (document.getElementById('all-set-mark').getAttribute('src') || '').slice(0, 15), visible: !!o.getClientRects().length} : null;
    })()`).catch(() => null);
    if (!allSet) await sleep(25);
  }
  check('Finish shows “You’re all set.” over the window, with reduced motion and no confetti', !!allSet && allSet.title === 'You’re all set.' && allSet.motion === 'reduced' &&
        allSet.confetti === 0 && allSet.visible && allSet.inert && allSet.focus === 'all-set-title' && allSet.mark === 'data:image/png;', allSet);
  await shoot('step-7-all-set');
  let finished = false;
  for (let i = 0; i < 40 && !finished; i++) {
    await sleep(250);
    finished = (await listTargets(port)).some(t => t.id === target.id && /^chrome:\/\/crescent-welcome\/guide/.test(t.url));
  }
  check('after the moment the window is done: this tab goes on to the guide (a Welcome window would close)', finished);

  check('guide includes the tour, Spaces, pins, shortcuts and sync', await waitFor(`
    ['film', 'spaces', 'pin', 'keys', 'sync'].every(id => document.getElementById(id))`));
  check('the bundled tour is playable', await waitFor(
    `document.querySelector('video').readyState >= HTMLMediaElement.HAVE_METADATA &&
      document.querySelector('video').duration >= 15`));
  check('the guide shows live shortcut bindings', await waitFor(`
    document.querySelector('#keys [data-key="commandBar"]').textContent.includes('T') &&
    document.querySelector('#keys [data-key="pin"]').textContent.includes('D')`));
  await click('#switch-space');
  check('the sample switches to Design', await evaluate(`document.getElementById('sample-space').textContent === 'Design'`));
  await click('#sample-pin');
  check('the sample can pin a tab', await evaluate(`document.getElementById('pin-state').textContent === 'Pinned in Design'`));
  await click('#sample-pin');
  check('the sample can unpin a tab', await evaluate(`document.getElementById('pin-state').textContent === 'Today'`));
  await shoot('welcome-guide');
  cdp.close();
  await quit(port, child);

  // Persisted prefs after a graceful quit.
  const prefs = JSON.parse(await readFile(join(userData, 'Default/Preferences'), 'utf8'));
  const localState = JSON.parse(await readFile(join(userData, 'Local State'), 'utf8'));
  const get = (object, path) => path.split('.').reduce((o, k) => o?.[k], object);
  result.prefs = {
    'crescent.appearance.mode': get(prefs, 'crescent.appearance.mode'),
    'crescent.theme.id': get(prefs, 'crescent.theme.id'),
    'crescent.theme.options.afterglow': get(prefs, 'crescent.theme.options.afterglow'),
    'crescent.onboarding.completed': get(prefs, 'crescent.onboarding.completed'),
    'profile.cookie_controls_mode': get(prefs, 'profile.cookie_controls_mode'),
    'vertical_tabs.enabled': get(prefs, 'vertical_tabs.enabled'),
    notificationsDefault: get(prefs, 'profile.default_content_setting_values.notifications'),
    'browser.first_run_finished (Local State)': get(localState, 'browser.first_run_finished'),
  };
  check('pref crescent.appearance.mode = mono', result.prefs['crescent.appearance.mode'] === 'mono');
  check('pref crescent.theme.id = prism (last choice)', [undefined, 'prism'].includes(result.prefs['crescent.theme.id']), result.prefs['crescent.theme.id']);
  check('Pixel palette persisted', prefs.crescent?.theme?.options?.eclipse?.preset === 'pixel');
  check('pref crescent.onboarding.completed = true', result.prefs['crescent.onboarding.completed'] === true);
  check('pref profile.cookie_controls_mode = 1 (block third-party)', result.prefs['profile.cookie_controls_mode'] === 1);
  check('pref vertical_tabs.enabled restored (true or default)', result.prefs['vertical_tabs.enabled'] !== false);
  // Ask is Chromium's registered default, so the stored value is cleared
  // (absent) or 1; never Block (2) or Allow.
  check('notification default persisted as ask', result.prefs.notificationsDefault === undefined || result.prefs.notificationsDefault === 1,
        result.prefs.notificationsDefault);


  // Second launch: no onboarding again.
  await rm(join(userData, 'DevToolsActivePort'), {force: true});
  child = launch();
  const port2 = await debuggerPort();
  await sleep(2500);
  const second = await listTargets(port2);
  result.secondRunTargets = second.map(t => t.url);
  check('second launch does not reopen onboarding', !second.some(t => t.url === 'chrome://crescent-welcome/'), result.secondRunTargets);

  // Native Prism surfaces, crash smoke only. Headless has no native views and
  // CDP key events need not reach macOS accelerators, so a pass here does NOT
  // prove the command bar or toast ran; verify those in a foreground QA build.
  const pageTarget = (await listTargets(port2))[0];
  if (pageTarget) {
    const page = await connectCDP(pageTarget.webSocketDebuggerUrl);
    await page.send('Page.navigate', {url: 'about:blank'});
    await sleep(500);
    const press = async (k, code, vk, modifiers) => {
      await page.send('Input.dispatchKeyEvent', {type: 'rawKeyDown', key: k, code, windowsVirtualKeyCode: vk, modifiers});
      await page.send('Input.dispatchKeyEvent', {type: 'keyUp', key: k, code, windowsVirtualKeyCode: vk, modifiers});
      await sleep(700);
    };
    await press('t', 'KeyT', 84, 4);          // Cmd+T: command bar
    await press('Escape', 'Escape', 27, 0);
    await press('c', 'KeyC', 67, 4 | 8);      // Shift+Cmd+C: Copied Current URL toast
    await press(',', 'Comma', 188, 4);        // Cmd+,: Crescent Settings
    page.close();
    const alive = await fetch(`http://127.0.0.1:${port2}/json/version`).then(r => r.ok, () => false);
    check('browser survives page key events for Cmd+T, Shift+Cmd+C and Cmd+, (headless; not proof the native views ran)', alive && child.exitCode === null);
    // Settings > Appearance > Customize opens the Look step directly.
    const look = await connectCDP(pageTarget.webSocketDebuggerUrl);
    await look.send('Page.navigate', {url: 'chrome://crescent-welcome/#look'});
    let lookStep = 0;
    for (let i = 0; i < 40 && lookStep !== 5; i++) {
      await sleep(200);
      lookStep = (await look.send('Runtime.evaluate', {expression: 'window.crescentWelcome?.step', returnByValue: true})).result.value;
    }
    check('chrome://crescent-welcome/#look opens the Look step', lookStep === 5, lookStep);
    const lookEval = async expression => (await look.send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true})).result.value;
    // The look-only window (Settings › Appearance › Customize) has Done, no Back, and no celebration: it is not setup finishing.
    check('the look-only page has Done and no Back', await lookEval(`(() => {
      const step = document.querySelector('.step[data-step="5"]');
      return step.querySelector('[data-primary]').textContent.trim() === 'Done' && step.querySelector('[data-action="back"]').hidden;
    })()`));
    const kept = await lookEval('window.crescentWelcome?.theme');
    check('a completed Profile keeps its theme (no import preselection)', kept === 'prism', kept);
    await lookEval(`document.querySelector('.step[data-step="5"] [data-primary]').click()`);
    await sleep(150);
    check('Done plays no “all set” moment', await lookEval(`document.getElementById('all-set') ? document.getElementById('all-set').hidden : true`).catch(() => true));
    look.close();
  }
  await quit(port2, child);

  // Default build path: import preview feature off. Step 2 explains that
  // import is unavailable (no fake source list) and Enter skips to step 5.
  const plainData = join(scratch, 'user-data-no-import');
  await mkdir(plainData, {recursive: true});
  // (Motion is left on in this launch: the all-set moment has its confetti.)
  child = launch({importFeature: false, dataDir: plainData, reducedMotion: false});
  const port3 = await debuggerPort(plainData);
  await openWelcome(port3);
  let plain = [];
  for (let i = 0; i < 60 && !plain.some(t => t.url.startsWith('chrome://crescent-welcome')); i++) { await sleep(250); plain = await listTargets(port3); }
  const plainTarget = plain.find(t => t.url.startsWith('chrome://crescent-welcome'));
  if (check('import-off build serves the setup page', plainTarget)) {
    const p3 = await connectCDP(plainTarget.webSocketDebuggerUrl);
    const ev = async e => (await p3.send('Runtime.evaluate', {expression: e, returnByValue: true, awaitPromise: true})).result.value;
    for (let i = 0; i < 60 && !(await ev(`document.body.dataset.ready === 'true'`)); i++) await sleep(100);
    await ev(`window.crescentWelcome.show(2)`);
    await sleep(300);
    check('import off: step 2 shows the unavailable note and no sources', await ev(
      `!document.getElementById('import-unavailable').hidden && document.querySelectorAll('#sources [data-source]').length === 0 && document.getElementById('skip-import').hidden`));
    await ev(`document.querySelector('.step[data-step="2"] [data-primary]').click()`);
    await sleep(300);
    check('import off: Continue goes straight to step 5', (await ev('window.crescentWelcome.step')) === 5);
    // Finish with motion allowed: “You’re all set.” with its confetti and the mark, about a second and a half, then the page is done.
    await ev(`window.crescentWelcome.show(7)`);
    await sleep(300);
    // A QA run never asks macOS to change the default browser: Privacy's first switch goes off before every Finish.
    if (!(await ev(`(() => { const b = document.getElementById('default-browser'); if (b && !b.disabled && b.getAttribute('aria-checked') === 'true') b.click(); return !b || b.disabled || b.getAttribute('aria-checked') !== 'true'; })()`))) throw new Error('The default-browser switch could not be turned off before Finish');
    await ev(`document.querySelector('.step[data-step="7"] [data-primary]').click()`);
    let moment = null;
    for (let i = 0; i < 40 && !moment; i++) {
      moment = await ev(`(() => { const o = document.getElementById('all-set'); return o && !o.hidden ? {motion: o.dataset.motion, confetti: document.getElementById('all-set-confetti').children.length,
        title: document.getElementById('all-set-title').textContent, mark: (document.getElementById('all-set-mark').getAttribute('src') || '').slice(0, 15)} : null; })()`).catch(() => null);
      if (!moment) await sleep(25);
    }
    check('Finish with motion allowed shows “You’re all set.” with confetti and the mark', !!moment && moment.motion === 'full' && moment.confetti >= 20 &&
          moment.title === 'You’re all set.' && moment.mark === 'data:image/png;', moment);
    p3.close();
  }
  await quit(port3, child);
} catch (error) {
  result.error = error.stack || String(error);
  result.browserLogTail = browserLog.split('\n').filter(l => /FATAL|Check failed|crash|ERROR/i.test(l)).slice(-15);
  try { process.kill(-child.pid, 'SIGTERM'); } catch {}
} finally {
  await sleep(500);
  await accounts.close();
  if (!process.env.CRESCENT_QA_KEEP) await rm(scratch, {recursive: true, force: true}).catch(() => {});
  else console.error('kept', scratch);
}
result.pass = !result.error && checks.every(c => c.pass);
result.passed = checks.filter(c => c.pass).length;
result.total = checks.length;
await writeFile(join(out, 'onboarding-qa.json'), JSON.stringify(result, null, 2) + '\n');
console.log(JSON.stringify({pass: result.pass, passed: result.passed, total: result.total, error: result.error,
  failed: checks.filter(c => !c.pass)}, null, 2));
process.exit(result.pass ? 0 : 1);
