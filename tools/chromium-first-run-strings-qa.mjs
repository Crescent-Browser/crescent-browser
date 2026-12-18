#!/usr/bin/env node
// First-run branding check: launch a fresh synthetic profile WITHOUT
// --no-first-run, read every first-run WebUI page (chrome://crescent-welcome
// since the Prism onboarding replaced chrome://intro) through the loopback debugger, and fail if any visible text
// still says "Chromium". Usage: node tools/chromium-first-run-strings-qa.mjs [browser-binary] [--headless]
// --headless runs the browser without a window (--headless=new --force-first-run), for a machine where nothing may open on the screen; the first-run page is read the same way.
// Welcome's first page (2026-12-18) only signs in, so these are its strings; the later pages are read by tools/chromium-standalone-onboarding-qa.mjs.
import {spawn} from 'node:child_process';
import {mkdtemp, readFile, rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser} from './chromium-test-process.mjs';

const app = await findTestBrowser(process.argv[2]);
const dir = await mkdtemp(join(tmpdir(), 'crescent-fre-'));
const headless = process.argv.includes('--headless');
const child = spawn(app, [`--user-data-dir=${dir}`, '--use-mock-keychain', '--remote-debugging-port=0',
  '--remote-debugging-address=127.0.0.1', '--disable-features=SystemNotifications',
  ...(headless ? ['--headless=new', '--force-first-run', '--no-default-browser-check', '--disable-background-networking'] : [])], {stdio: 'ignore', detached: true});
const sleep = ms => new Promise(r => setTimeout(r, ms));
const result = {pass: false, pages: []};
try {
  let port;
  for (let i = 0; i < 100 && !port; i++) {
    try { port = (await readFile(join(dir, 'DevToolsActivePort'), 'utf8')).split('\n')[0]; } catch { await sleep(200); }
  }
  if (!port) throw new Error('Debugger did not start');
  // The first-run WebUI can take several seconds to appear; poll for it.
  const isFirstRun = t => t.type === 'page' && /^chrome:\/\/(crescent-welcome|intro|profile-picker|signin|welcome)/.test(t.url);
  let targets = [];
  for (let i = 0; i < 40 && !targets.some(isFirstRun); i++) {
    await sleep(500);
    targets = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  }
  await sleep(1500);  // let the page finish rendering its strings
  targets = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  result.targets = targets.filter(t => t.type === 'page').map(t => t.url);
  const pages = targets.filter(isFirstRun);
  for (const target of pages) {
    const cdp = await connectCDP(target.webSocketDebuggerUrl);
    const {result: value} = await cdp.send('Runtime.evaluate', {returnByValue: true, expression: `(() => {
      const out = [];
      const walk = n => { if (!n) return; if (n.shadowRoot) walk(n.shadowRoot);
        for (const c of n.childNodes || []) { if (c.nodeType === 3 && c.textContent.trim()) out.push(c.textContent.trim()); else walk(c); }
        for (const a of ['aria-label','title','alt','placeholder']) if (n.getAttribute && n.getAttribute(a)) out.push(n.getAttribute(a)); };
      walk(document.documentElement); return {title: document.title, text: out}; })()`});
    cdp.close?.();
    result.pages.push({url: target.url, title: value.value.title, chromiumMentions: value.value.text.filter(t => /Chromium/.test(t)),
      crescentMentions: value.value.text.filter(t => /Crescent/.test(t))});
  }
  // Chromium's first-run trial picks the welcome step or the sign-in step at
  // random per profile; the sign-in host is not always a debuggable page.
  result.skipped = result.pages.length === 0;
  result.pass = !result.skipped && result.pages.every(p => p.chromiumMentions.length === 0 && !/Chromium/.test(p.title));
} catch (error) {
  result.error = error.message;
} finally {
  try { process.kill(-child.pid, 'SIGTERM'); } catch {}
  await sleep(1500);
  await rm(dir, {recursive: true, force: true}).catch(() => {});
}
console.log(JSON.stringify(result, null, 2));
process.exit(result.pass ? 0 : result.skipped ? 2 : 1);
