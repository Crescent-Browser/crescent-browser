// Copyright 2026 Crescent Authors. MIT License.
// Step 1b: what installing uBlock Origin Lite does on this build, by every route that needs no network: a downloaded CRX
// (self-signed, and the Chrome Web Store's own signed file served from loopback), a CRX and a folder dragged onto
// chrome://extensions, and a CRX in the Profile's External Extensions folder. Prompts and refusals are read from the test
// browser's own windows (drive.m) and its log.
//
//   node step1_install.mjs <unpacked uBOL folder> <packed self-signed CRX> [<store-signed CRX>] [--only a,b]
import {readFile, readdir, cp, mkdir, rm, writeFile} from 'node:fs/promises';
import {join, resolve} from 'node:path';
import {config, createProfile, startServer, resolverRules, launch, openTab, extensionsPage, extensionsInfo, setExtensionEnabled,
  extensionPage, dnrState, addExternalCrx, enableDeveloperMode, crxId, sha256, buildDriver, driver, removeProfile, auditNetlog, save, log, sleep, waitFor} from './harness.mjs';

const args = process.argv.slice(2);
const only = args.includes('--only') ? args.splice(args.indexOf('--only'), 2)[1].split(',') : null;
const [unpacked, selfCrx, storeCrx] = args.map(a => resolve(a));
const dylib = await buildDriver();

const crxFiles = {'self.crx': selfCrx, ...(storeCrx ? {'store.crx': storeCrx} : {})};
const bytes = Object.fromEntries(await Promise.all(Object.entries(crxFiles).map(async ([k, v]) => [k, await readFile(v)])));
const AD_URLS = ['http://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js', 'http://cdn.taboola.com/libtrc/test/loader.js',
  'http://static.criteo.net/js/ld/ld.js'];
const server = await startServer((host, url) => {
  const name = url.pathname.slice(1);
  if ((host === 'files.test' || host === '127.0.0.1') && bytes[name])
    return {type: 'application/x-chrome-extension', body: bytes[name], headers: {'content-disposition': `attachment; filename="${name}"`}};
  if (host === 'files.test' || (host === '127.0.0.1' && url.pathname === '/')) return {type: 'text/html', body: `<!doctype html><title>files</title>${Object.keys(bytes).map(k => `<a id="${k.replace('.', '-')}" href="/${k}">${k}</a>`).join(' ')}`};
  if (host === 'page.test') return {type: 'text/html', body: `<!doctype html><title>ads</title>${AD_URLS.map(u => `<script src="${u}"></script>`).join('')}<script src="http://cdn.example.test/ok.js"></script>`};
  return null;
});
const resolver = resolverRules({port: server.port, testHosts: ['*.test', ...AD_URLS.map(u => new URL(u).hostname)]});
const report = {files: Object.fromEntries(await Promise.all(Object.entries(crxFiles).map(async ([k, v]) => [k, {id: await crxId(v), sha256: await sha256(v)}])))};

// Does the installed extension block now? The server sees the control script always, the ad scripts only if unblocked.
async function blocking(browser) {
  const tab = await openTab(browser, 'about:blank', {network: true});
  const mark = server.hits.length;
  await tab.navigate('http://page.test/ads.html');
  await sleep(1500);
  const seen = server.hits.slice(mark).map(h => h.host);
  const out = {controlReached: seen.includes('cdn.example.test'), adsReached: AD_URLS.filter(u => seen.includes(new URL(u).hostname)).length, ads: AD_URLS.length};
  await tab.close();
  return out;
}

// The text of every dialog and bubble this browser has up, from its accessibility tree (rows of static text and buttons).
async function dialogs(d) {
  const tree = await d.send('tree');
  const windows = tree.split(/^WINDOW /m).filter(Boolean);
  // Only the windows that show an extension prompt, an install result or an error, and in the browser window only those rows.
  const relevant = /Add "|Add extension|has been added|added to|Package is|cannot be added|can only be added|Learn more|It can:|Read and change|Block content|"OK"/;
  return windows.map(w => {
    const [head, ...rows] = w.split('\n');
    const text = rows.filter(r => /AXStaticText|AXButton|AXHeading|AXLink|AXCheckBox|AXList|AXGroup/.test(r)).map(r => r.trim());
    return {head: head.replace(/^\d+ /, ''), rows: [...new Set(/BrowserNativeWidgetWindow/.test(head) ? text.filter(r => relevant.test(r)) : text.filter(r => !/^AXGroup ""$/.test(r)))]};
  }).filter(w => w.rows.some(r => relevant.test(r)));
}

function extensionLog(browser) {
  return browser.output().split('\n').filter(l => /extension|crx|CRX|install/i.test(l) && !/^\s*$/.test(l)).map(l => l.replace(/^\[\d+:\d+:\d+\/[\d.]+:/, '[')).slice(-30);
}

async function downloadsList(browser) {
  const tab = await openTab(browser, 'chrome://downloads/');
  await sleep(1500);
  const items = await tab.eval(`(() => { const m = document.querySelector('downloads-manager'); const out = [];
    for (const item of (m?.shadowRoot?.querySelectorAll('downloads-item') || [])) { out.push(item.shadowRoot.textContent.replace(/\\s+/g, ' ').trim().slice(0, 600)); }
    return out; })()`);
  await tab.close();
  return items;
}

async function installedList(browser) {
  const page = await extensionsPage(browser);
  const info = await extensionsInfo(page);
  await page.close();
  return info;
}

async function scenario(name, fn, {extraArgs = [], prefs = {}, externalProviders = false} = {}) {
  if (only && !only.includes(name)) return;
  const profile = await createProfile(`install-${name}`, {prefs});
  const d = await driver(dylib, name);
  const result = {name};
  let browser;
  const start = async () => {
    browser = await launch(profile, {resolver, env: d.env, externalProviders, extraArgs: ['--enable-logging=stderr', '--log-level=0', ...extraArgs]});
    await sleep(1500);
    return browser;
  };
  try {
    await start();
    await fn({browser: () => browser, restart: async () => { await browser.stop(); await start(); }, d, profile, result});
    result.log = extensionLog(browser);
  } catch (error) {
    result.error = String(error.stack || error);
  } finally {
    if (browser) { await browser.stop(); result.netlog = (await auditNetlog(browser.netlog)).outsideAddresses; }
    await removeProfile(profile);
  }
  report[name] = result;
  await log(`install ${name}: ${result.error ? 'ERROR ' + result.error.split('\n')[0] : 'done'}`);
  await save('step1-install.json', report);
}

// 1. A link to a CRX, clicked: the download path a person takes from a website, from an insecure origin (http://files.test)
// and from a trustworthy one (http://127.0.0.1). Each warning on chrome://downloads is answered with its own keep button.
const MENU_KEEP = ['#save-dangerous', '#save-insecure', '#save', '#open-anyway', '#keep'];

// Visible buttons of chrome://downloads, through every shadow root, with their ids and words.
async function visibleButtons(tab) {
  return tab.eval(`(() => { const out = [];
    const walk = root => { for (const el of root.querySelectorAll('*')) { if (el.shadowRoot) walk(el.shadowRoot);
      if (/^(CR-BUTTON|BUTTON|CR-ICON-BUTTON)$/.test(el.tagName) || el.classList?.contains('dropdown-item')) { const r = el.getBoundingClientRect();
        if (r.width > 0 && r.height > 0) out.push({id: el.id, text: (el.textContent || el.title || '').trim() || el.title, x: r.x + r.width / 2, y: r.y + r.height / 2}); } } };
    walk(document); return out; })()`);
}

async function clickAt(tab, point) {
  for (const type of ['mousePressed', 'mouseReleased']) await tab.send('Input.dispatchMouseEvent', {type, x: point.x, y: point.y, button: 'left', clickCount: 1});
}

// What a person does to keep a held download: the item's More actions menu, then its keep entry, then any dialog that asks again.
async function keepDownload(browser, tab, d, result) {
  for (let i = 0; i < 3; i++) {
    let buttons = await visibleButtons(tab);
    const more = buttons.find(b => b.id === 'more-actions');
    if (!more) { result.steps.push({visible: buttons.map(b => b.text)}); return; }
    await clickAt(tab, more);
    await sleep(800);
    buttons = await visibleButtons(tab);
    const keep = buttons.find(b => MENU_KEEP.includes(`#${b.id}`) || /^(Keep|Download insecure file|Download unverified file|Download dangerous file|Keep anyway|Open anyway)$/.test(b.text));
    result.steps.push({menu: buttons.filter(b => b.id !== 'more-actions').map(b => `${b.id}: ${b.text}`), pressed: keep?.text ?? null});
    if (!keep) return;
    await clickAt(tab, keep);
    await sleep(3000);
    // A confirmation dialog on the page itself ("Download anyway?"), if any.
    const confirm = (await visibleButtons(tab)).find(b => /^(Download anyway|Keep anyway|Download insecure file|Download unverified file)$/.test(b.text) && b.id !== keep.id);
    if (confirm) { result.steps.push({confirm: confirm.text}); await clickAt(tab, confirm); await sleep(3000); }
    const shown = await dialogs(d);
    const heads = shown.flatMap(w => w.rows).filter(r => /AXHeading|Add extension|Package|cannot|invalid/.test(r));
    if (heads.length) result.steps.push({dialogs: [...new Set(heads)]});
    if (heads.some(r => r.includes('"Add extension"'))) {
      result.steps.push({pressed: await d.send('press', 'Add extension')});
      await sleep(4000);
      return;
    }
    if (heads.length) return;
  }
}

for (const file of Object.keys(crxFiles)) {
  for (const origin of ['insecure', 'trustworthy']) {
    await scenario(`download-${file.replace('.crx', '')}-${origin}`, async ({browser, d, result}) => {
      const base = origin === 'insecure' ? 'http://files.test' : `http://127.0.0.1:${server.port}`;
      result.url = `${origin === 'insecure' ? base : 'http://127.0.0.1:<port>'}/${file}`;
      const tab = await openTab(browser(), `${base}/`);
      const box = await tab.eval(`(() => { const r = document.getElementById('${file.replace('.', '-')}').getBoundingClientRect(); return {x: r.x + r.width / 2, y: r.y + r.height / 2}; })()`);
      for (const type of ['mousePressed', 'mouseReleased']) await tab.send('Input.dispatchMouseEvent', {type, ...box, button: 'left', clickCount: 1});
      await sleep(5000);
      result.prompts = await dialogs(d);
      result.downloadsBefore = await downloadsList(browser());
      const page = await openTab(browser(), 'chrome://downloads/');
      await sleep(1500);
      result.steps = [];
      await keepDownload(browser(), page, d, result);
      await sleep(3000);
      result.after = await dialogs(d);
      result.downloadsAfter = await downloadsList(browser());
      await page.close();
      result.extensions = await installedList(browser());
      result.blocking = await blocking(browser());
    });
  }
}

// 2. A CRX dragged onto chrome://extensions with Developer mode on.
for (const file of Object.keys(crxFiles)) {
  await scenario(`drag-${file.replace('.crx', '')}`, async ({browser, restart, d, profile, result}) => {
    const path = join(profile.root, file);
    await cp(crxFiles[file], path);
    const page = await extensionsPage(browser());
    result.developerMode = await enableDeveloperMode(page);
    await sleep(1000);
    result.drop = await d.send('dropfile', path);
    await sleep(6000);
    result.prompts = await dialogs(d);
    if (result.prompts.some(w => w.rows.some(r => r.includes('"Add extension"')))) {
      result.pressed = await d.send('press', 'Add extension');
      await sleep(5000);
      result.after = await dialogs(d);
    }
    result.extensions = await extensionsInfo(page);
    await page.close();
    result.blocking = await blocking(browser());
    await restart();
    result.afterRestart = {extensions: await installedList(browser()), blocking: await blocking(browser())};
  });
}

// 3. The same drag with Developer mode off (the default).
for (const file of Object.keys(crxFiles)) {
  await scenario(`drag-${file.replace('.crx', '')}-devmode-off`, async ({browser, d, profile, result}) => {
    const path = join(profile.root, file);
    await cp(crxFiles[file], path);
    const page = await extensionsPage(browser());
    result.developerMode = await page.eval(`chrome.developerPrivate.getProfileConfiguration().then(c => c.inDeveloperMode)`);
    await sleep(1000);
    result.drop = await d.send('dropfile', path);
    await sleep(5000);
    result.prompts = await dialogs(d);
    result.downloads = await downloadsList(browser());
    result.extensions = await extensionsInfo(page);
  });
}

// 4. A folder dragged onto chrome://extensions ("Load unpacked" by drag).
await scenario('drag-unpacked', async ({browser, restart, d, result}) => {
  const page = await extensionsPage(browser());
  result.developerMode = await enableDeveloperMode(page);
  await sleep(1000);
  result.drop = await d.send('dropfile', unpacked);
  await sleep(6000);
  result.extensions = await extensionsInfo(page);
  result.prompts = await dialogs(d);
  await page.close();
  await sleep(3000);
  result.blocking = await blocking(browser());
  await restart();
  await sleep(3000);
  result.afterRestart = {extensions: await installedList(browser()), blocking: await blocking(browser())};
});

// 5. The Profile's External Extensions folder: installed at start, disabled until the person turns it on.
await scenario('external', async ({browser, restart, d, profile, result}) => {
  const path = join(profile.root, 'self.crx');
  await cp(selfCrx, path);
  const version = JSON.parse(await readFile(join(unpacked, 'manifest.json'), 'utf8')).version;
  const id = await addExternalCrx(profile, path, version);
  await restart();
  await sleep(8000);
  result.beforeEnable = {extensions: await installedList(browser()), prompts: await dialogs(d), blocking: await blocking(browser())};
  const page = await extensionsPage(browser());
  result.enable = await setExtensionEnabled(page, id, true);
  await sleep(3000);
  result.prompts = await dialogs(d);
  if (result.prompts.some(w => w.rows.some(r => /"(Enable extension|Add extension|Re-enable)"/.test(r)))) {
    const label = result.prompts.flatMap(w => w.rows).map(r => r.match(/AXButton "(Enable extension|Add extension|Re-enable)"/)?.[1]).find(Boolean);
    result.pressed = await d.send('press', label);
    await sleep(3000);
  }
  result.extensions = await extensionsInfo(page);
  const probe = await extensionPage(browser(), id, 'dashboard.html');
  await sleep(5000);
  result.dnr = await dnrState(probe);
  await probe.close();
  await page.close();
  result.blocking = await blocking(browser());
  await restart();
  await sleep(3000);
  result.afterRestart = {extensions: await installedList(browser()), blocking: await blocking(browser())};
}, {externalProviders: true});

await server.close();
await log('step1 install finished');
