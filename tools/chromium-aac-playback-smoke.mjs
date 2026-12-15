// Runs the native HTML audio pipeline with Chromium's local media fixtures.
// Usage: node tools/chromium-aac-playback-smoke.mjs BROWSER_EXECUTABLE CHROMIUM_SRC
// Set CRESCENT_AAC_STARTUP_TIMEOUT_MS to override the 180000 ms startup budget.
import {mkdtemp, readFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as delay} from 'node:timers/promises';

import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser, ONLY_LOCAL_HOSTS, removeAfterExit} from './chromium-test-process.mjs';

const [, , executable, chromiumSrc] = process.argv;
if (!executable || !chromiumSrc || process.argv.length !== 4) {
  console.error('Usage: node tools/chromium-aac-playback-smoke.mjs BROWSER_EXECUTABLE CHROMIUM_SRC');
  process.exit(2);
}
const startupTimeoutMs = Number(process.env.CRESCENT_AAC_STARTUP_TIMEOUT_MS ?? 180_000);
if (!Number.isInteger(startupTimeoutMs) || startupTimeoutMs < 1 || startupTimeoutMs > 2_147_483_647) {
  console.error('CRESCENT_AAC_STARTUP_TIMEOUT_MS must be an integer from 1 to 2147483647');
  process.exit(2);
}

const fixtures = [
  {file: 'sfx.mp3', mime: 'audio/mpeg'},
  {file: 'sfx.m4a', mime: 'audio/mp4'},
  {file: 'sfx.adts', mime: 'audio/aac'},
];
for (const fixture of fixtures) {
  const bytes = await readFile(join(chromiumSrc, 'media', 'test', 'data', fixture.file));
  if (!bytes.length) throw new Error(`Empty fixture: ${fixture.file}`);
  fixture.source = `data:${fixture.mime};base64,${bytes.toString('base64')}`;
}

async function playAudio(source) {
  const audio = document.createElement('audio');
  audio.muted = true;
  audio.src = source;
  document.body.append(audio);

  let playResolved = false;
  let timer;
  let error = null;
  try {
    const ended = new Promise((resolve, reject) => {
      audio.addEventListener('ended', resolve, {once: true});
      audio.addEventListener('error', () => reject(new Error('Media element error')), {once: true});
    });
    const playback = Promise.all([
      audio.play().then(() => { playResolved = true; }),
      ended,
    ]);
    const timeout = new Promise((_, reject) => {
      timer = setTimeout(() => reject(new Error('Playback timed out')), 3500);
    });
    await Promise.race([playback, timeout]);
  } catch (failure) {
    error = failure.name === 'Error' ? failure.message : failure.name;
  }
  clearTimeout(timer);
  const {currentTime, duration, ended} = audio;
  const mediaError = audio.error?.code ?? null;
  const pass = playResolved && ended && currentTime >= 0.05 && mediaError === null && error === null;
  audio.pause();
  audio.removeAttribute('src');
  audio.load();
  audio.remove();
  return {pass, playResolved, ended, currentTime, duration: Number.isFinite(duration) ? duration : null, mediaError, error};
}

async function connectTestPage(profile, browser) {
  const activePort = join(profile, 'DevToolsActivePort');
  const exited = new AbortController();
  browser.exited.then(({error, code, signal}) => {
    const detail = signal ? `signal ${signal}` : `exit code ${code ?? 'unknown'}`;
    exited.abort(new Error(`${error} during AAC startup (${detail})`));
  });
  // A cold macOS component build may spend over a minute in the dynamic loader.
  const timeout = AbortSignal.timeout(startupTimeoutMs);
  const signal = AbortSignal.any([timeout, exited.signal]);
  let lastError;
  try {
    while (true) {
      signal.throwIfAborted();
      try {
        const [port] = (await readFile(activePort, {encoding: 'utf8', signal})).split('\n');
        if (!/^\d+$/.test(port) || Number(port) < 1 || Number(port) > 65535) {
          throw new Error('Waiting for a valid DevTools port');
        }
        const base = `http://127.0.0.1:${port}`;
        const get = async path => {
          const requestSignal = AbortSignal.any([signal, AbortSignal.timeout(3000)]);
          const response = await fetch(base + path, {signal: requestSignal, redirect: 'error'});
          if (!response.ok) throw new Error(`Debugger ${path} returned HTTP ${response.status}`);
          return response.json();
        };
        const version = await get('/json/version');
        if (!version.Browser) throw new Error('Waiting for the debugger version');
        const tabs = await get('/json/list');
        const tab = tabs.find(target => target.type === 'page' && target.url === 'about:blank' && target.webSocketDebuggerUrl);
        if (!tab) throw new Error('Waiting for the isolated about:blank test page');
        return {product: version.Browser, client: await connectCDP(tab.webSocketDebuggerUrl, {signal})};
      } catch (error) {
        signal.throwIfAborted();
        lastError = error;
        await delay(100, undefined, {signal});
      }
    }
  } catch (error) {
    if (exited.signal.aborted) throw exited.signal.reason;
    if (timeout.aborted) {
      throw new Error(`AAC test page was not ready within ${startupTimeoutMs} ms`, {cause: lastError});
    }
    throw error;
  }
}

const app = await findTestBrowser(executable);
const profile = await mkdtemp(join(tmpdir(), 'crescent-aac-'));
const browser = launchTestBrowser(app, profile, null, 'Default', ['--headless=new', ONLY_LOCAL_HOSTS]);
let cdp;
try {
  const {product, client} = await connectTestPage(profile, browser);
  cdp = client;

  const results = [];
  for (const {file, mime, source} of fixtures) {
    const result = await cdp.send('Runtime.evaluate', {
      expression: `(${playAudio.toString()})(${JSON.stringify(source)})`,
      awaitPromise: true,
      returnByValue: true,
      userGesture: true,
    });
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text);
    results.push({file, mime, ...result.result.value});
  }
  const pass = results.every(result => result.pass);
  console.log(JSON.stringify({pass, browser: product, results}, null, 2));
  if (!pass) process.exitCode = 1;
} finally {
  cdp?.close();
  await browser.stop();
  const cleanup = await removeAfterExit(profile);
  if (!cleanup.removed) {
    console.error(`Could not remove synthetic profile: ${cleanup.error}`);
    process.exitCode = 1;
  }
}
