// Copyright 2026 Crescent Authors. MIT License.
// Step 1c: a Chrome Web Store install of uBlock Origin Lite, on the real (not headless) browser with its windows kept
// invisible and never brought to the front (drive.m). Network: only the hosts in ALLOWED, plus loopback test hosts. No account.
//
//   node step1_webstore.mjs [--allow host,host]
import {config, createProfile, startServer, resolverRules, launch, openTab, extensionsPage, extensionsInfo, extensionPage,
  dnrState, buildDriver, driver, removeProfile, auditNetlog, save, log, sleep, run} from './harness.mjs';
import {readFile, readdir} from 'node:fs/promises';
import {join} from 'node:path';

const ID = 'ddkjiahejlhfcafbddmgiahcphecmpfh';
const STORE_PAGE = `https://chromewebstore.google.com/detail/ublock-origin-lite/${ID}?hl=en-US`;
// lh3.googleusercontent.com serves the extension's icon: without it the store's install call answers "icon_error" and nothing shows.
const ALLOWED = ['chromewebstore.google.com', 'www.gstatic.com', 'clients2.google.com', 'clients2.googleusercontent.com', 'lh3.googleusercontent.com'];
const extra = process.argv.includes('--allow') ? process.argv[process.argv.indexOf('--allow') + 1].split(',') : [];
const allow = [...ALLOWED, ...extra];

const dylib = await buildDriver();
const AD_URLS = ['http://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js', 'http://cdn.taboola.com/libtrc/test/loader.js',
  'http://static.criteo.net/js/ld/ld.js'];
const server = await startServer(host => host === 'page.test'
  ? {type: 'text/html', body: `<!doctype html><title>ads</title>${AD_URLS.map(u => `<script src="${u}"></script>`).join('')}<script src="http://cdn.example.test/ok.js"></script>`}
  : null);
const testHosts = ['*.test', ...AD_URLS.map(u => new URL(u).hostname)];
const profile = await createProfile('webstore');
const d = await driver(dylib, 'webstore', {quiet: true});
const flags = ['--window-size=1280,900', '--lang=en-US', '--disable-backgrounding-occluded-windows', '--disable-renderer-backgrounding',
  '--enable-logging=stderr', '--log-level=0'];
const report = {allowedHosts: allow, extensionId: ID, page: STORE_PAGE};
const bin = join(config().work, 'bin');

async function blocking(browser) {
  const tab = await openTab(browser, 'about:blank');
  const mark = server.hits.length;
  await tab.navigate('http://page.test/ads.html');
  await sleep(1500);
  const seen = server.hits.slice(mark).map(h => h.host);
  await tab.close();
  return {controlReached: seen.includes('cdn.example.test'), adsReached: AD_URLS.filter(u => seen.includes(new URL(u).hostname)).length, ads: AD_URLS.length};
}

const relevant = /Add "|Add extension|has been added|added to|Package is|cannot|can only|It can:|Read and change|Switch to|Download|error|Error|failed|Learn more|"OK"|Remove|extension/;
async function prompts() {
  const tree = await d.send('tree');
  return tree.split(/^WINDOW /m).filter(Boolean).map(w => {
    const [head, ...rows] = w.split('\n');
    const text = rows.filter(r => /AXStaticText|AXButton|AXHeading|AXLink|AXCheckBox/.test(r)).map(r => r.trim());
    return {head: head.replace(/^\d+ /, ''), rows: [...new Set(/BrowserNativeWidgetWindow/.test(head) ? [] : text)]};
  }).filter(w => w.rows.some(r => relevant.test(r)));
}

const WRAP = `(() => { window.__calls = [];
  const wrap = () => { const api = window.chrome && chrome.webstorePrivate; if (!api || api.__wrapped) return !!api; api.__wrapped = true;
    for (const name of Object.keys(api)) { const original = api[name]; if (typeof original !== 'function') continue;
      api[name] = function (...args) { const call = {name, args: args.filter(a => typeof a !== 'function').map(a => a && typeof a === 'object' ? Object.keys(a) : a)};
        window.__calls.push(call); const i = args.findIndex(a => typeof a === 'function');
        if (i >= 0) { const cb = args[i]; args[i] = (...r) => { call.result = r.map(x => typeof x === 'object' ? Object.keys(x || {}) : x); call.lastError = chrome.runtime?.lastError?.message; return cb(...r); }; }
        const out = original.apply(this, args);
        if (out && out.then) out.then(v => { call.result = typeof v === 'object' ? JSON.stringify(v).slice(0, 200) : v; }, e => { call.error = e.message; });
        return out; }; }
    return true; };
  if (!wrap()) { const t = setInterval(() => { if (wrap()) clearInterval(t); }, 20); setTimeout(() => clearInterval(t), 15000); } })()`;

// Visible buttons and banners on the store page, and its words.
const PAGE_STATE = `(() => {
  const buttons = [...document.querySelectorAll('button')].filter(b => b.getBoundingClientRect().width > 0)
    .map(b => ({text: b.innerText.trim(), disabled: b.disabled || b.getAttribute('aria-disabled') === 'true'})).filter(b => b.text);
  return {url: location.href.split('?')[0], title: document.title, buttons: buttons.slice(0, 20), text: document.body.innerText.replace(/\\n+/g, '\\n').slice(0, 2500),
    webstorePrivate: typeof chrome !== 'undefined' && !!chrome.webstorePrivate};
})()`;

let browser;
try {
  browser = await launch(profile, {headless: false, resolver: resolverRules({port: server.port, testHosts, allow}), env: d.env, extraArgs: flags,
    featuresOff: ['MacWebContentsOcclusion'], netlogName: 'store'});
  report.userAgent = (await browser.cdp.send('Browser.getVersion')).userAgent;
  report.frontmost = (await run(join(bin, 'front'), [String(browser.pid)])).stdout.trim();
  report.windows = (await run(join(bin, 'mywin'), [String(browser.pid)])).stdout.trim().replace(/\s+/g, ' ');
  const tab = await openTab(browser, 'about:blank', {network: true});
  // Record the store's calls into the browser (the private install API) and their answers, without changing them.
  await tab.send('Page.addScriptToEvaluateOnNewDocument', {source: WRAP});
  report.navigate = await tab.navigate(STORE_PAGE, {timeout: 45000});
  await sleep(6000);
  report.store = await tab.eval(PAGE_STATE);
  const button = await tab.eval(`(() => { const b = [...document.querySelectorAll('button')].find(b => /^Add to (Chrome|Chromium)$/.test(b.innerText.trim()));
    if (!b) return null; b.scrollIntoView({block: 'center'}); const r = b.getBoundingClientRect(); return {x: r.x + r.width / 2, y: r.y + r.height / 2, text: b.innerText.trim(), disabled: b.disabled}; })()`);
  report.button = button;
  if (button && !button.disabled) {
    await sleep(500);
    for (const type of ['mouseMoved', 'mousePressed', 'mouseReleased'])
      await tab.send('Input.dispatchMouseEvent', {type, x: button.x, y: button.y, button: type === 'mouseMoved' ? 'none' : 'left', clickCount: type === 'mouseMoved' ? 0 : 1});
    await sleep(6000);
    report.prompt = await prompts();
    report.storeAfterClick = await tab.eval(PAGE_STATE);
    report.calls = await tab.eval('window.__calls');
    if (report.prompt.some(w => w.rows.some(r => r.includes('"Add extension"')))) {
      report.pressed = await d.send('press', 'Add extension');
      await sleep(15000);
      report.afterInstall = await prompts();
      report.storeAfterInstall = await tab.eval(PAGE_STATE);
      report.calls = await tab.eval('window.__calls');
    }
  }
  const page = await extensionsPage(browser);
  report.extensions = await extensionsInfo(page);
  await page.close();
  if (report.extensions.some(e => e.id === ID)) {
    const probe = await extensionPage(browser, ID, 'dashboard.html');
    await sleep(5000);
    report.dnr = await dnrState(probe);
    await probe.close();
    report.blocking = await blocking(browser);
    const dir = join(profile.udd, 'Default', 'Extensions', ID);
    report.installedFiles = {versions: await readdir(dir)};
    const meta = await readdir(join(dir, report.installedFiles.versions[0], '_metadata')).catch(() => []);
    report.installedFiles.metadata = meta;
  }
  report.log = browser.output().split('\n').filter(l => /webstore|extension|crx|install/i.test(l)).map(l => l.replace(/^\[\d+:\d+:\d+\/[\d.]+:/, '[')).slice(-25);
  await browser.stop();
  report.netlog = await auditNetlog(browser.netlog);
  // Restart with every outside host closed: the install stays and blocks.
  if (report.extensions.some(e => e.id === ID)) {
    browser = await launch(profile, {headless: false, resolver: resolverRules({port: server.port, testHosts}), env: d.env, extraArgs: flags,
      featuresOff: ['MacWebContentsOcclusion'], netlogName: 'restart'});
    await sleep(4000);
    const again = await extensionsPage(browser);
    report.afterRestart = {extensions: await extensionsInfo(again), blocking: await blocking(browser)};
    await again.close();
    await browser.stop();
    report.afterRestart.netlogOutside = (await auditNetlog(browser.netlog)).outsideAddresses;
  }
} catch (error) {
  report.error = String(error.stack || error);
  if (browser) { await browser.stop(); report.netlog ||= await auditNetlog(browser.netlog).catch(e => String(e)); }
}
await removeProfile(profile);
await server.close();
await save('step1-webstore.json', report);
await log(`webstore: ${report.error ? 'ERROR ' + report.error.split('\n')[0] : 'done'}`);
