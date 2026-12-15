// Copyright 2026 Crescent Authors. MIT License.
// Offline. What a web page can reach of Chromium's built-in AI in this build, which components that registers, and what
// candidate switches take away. The component updater is pointed at a loopback server that records each update check and
// answers nothing, so nothing is downloaded and nothing leaves the computer. Runs the real browser with its windows kept
// invisible (drive.m), so the graphics check behind the AI features sees the real hardware.
//
//   node components_ai_probe.mjs
import {readFile} from 'node:fs/promises';
import {join} from 'node:path';
import {createProfile, startServer, resolverRules, launch, openTab, buildDriver, driver, removeProfile, auditNetlog, save, log, sleep} from './harness.mjs';

// The switches the report proposes, as command-line features, to see what each removes. Nothing here changes the build.
const OFF = {
  features: ['SubresourceFilter', 'OptimizationHints', 'OmniboxOnDeviceHeadProviderIncognito', 'OmniboxOnDeviceHeadProviderNonIncognito',
    'PermissionOnDeviceGeolocationPredictions', 'PermissionOnDeviceNotificationPredictions', 'ScreenAIOCREnabled', 'OnDeviceWebSpeech'],
  blink: ['AIPromptAPI', 'AIPromptAPIMultimodalInput', 'AISummarizationAPI', 'AIWriterAPI', 'AIRewriterAPI', 'AIProofreadingAPI',
    'AIEmbeddingsAPI', 'TranslationAPI', 'LanguageDetectionAPI', 'InstallOnDeviceSpeechRecognition', 'OnDeviceWebSpeechAvailable'],
};

const APIS = {LanguageModel: {}, Summarizer: {}, Writer: {}, Rewriter: {}, Proofreader: {},
  Translator: {sourceLanguage: 'en', targetLanguage: 'es'}, LanguageDetector: {}};
// A one-page PDF that is only a picture (a grey square), like a scanned page: no text to select.
function scannedPdf() {
  const image = Buffer.alloc(200 * 200, 128);
  const parts = ['<< /Type /Catalog /Pages 2 0 R >>', '<< /Type /Pages /Kids [3 0 R] /Count 1 >>',
    '<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Resources << /XObject << /Im 4 0 R >> >> /Contents 5 0 R >>',
    null, null];
  const content = Buffer.from('q 360 0 0 360 20 20 cm /Im Do Q');
  const chunks = [Buffer.from('%PDF-1.4\n')], offsets = [];
  let length = chunks[0].length;
  const push = b => { chunks.push(b); length += b.length; };
  parts.forEach((body, i) => {
    offsets.push(length);
    if (i === 3) push(Buffer.concat([Buffer.from(`4 0 obj\n<< /Type /XObject /Subtype /Image /Width 200 /Height 200 /ColorSpace /DeviceGray /BitsPerComponent 8 /Length ${image.length} >>\nstream\n`), image, Buffer.from('\nendstream\nendobj\n')]));
    else if (i === 4) push(Buffer.concat([Buffer.from(`5 0 obj\n<< /Length ${content.length} >>\nstream\n`), content, Buffer.from('\nendstream\nendobj\n')]));
    else push(Buffer.from(`${i + 1} 0 obj\n${body}\nendobj\n`));
  });
  const xref = length;
  push(Buffer.from(`xref\n0 6\n0000000000 65535 f \n${offsets.map(o => `${String(o).padStart(10, '0')} 00000 n \n`).join('')}trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n${xref}\n%%EOF\n`));
  return Buffer.concat(chunks);
}

const requests = [];
const server = await startServer((host, url, req) => {
  if (host === 'update.test') {
    const chunks = [];
    req.on('data', c => chunks.push(c));
    req.on('end', () => {
      try {
        const body = JSON.parse(Buffer.concat(chunks).toString('utf8')).request;
        requests.push({at: Date.now(), apps: body.apps.map(a => ({appid: a.appid, installsource: a.installsource ?? null}))});
      } catch {}
    });
    return {status: 503, body: 'recorded, not answered'};
  }
  if (url.pathname === '/ai.html') return {type: 'text/html', body: '<!doctype html><title>ai probe</title><p>probe</p>'};
  if (url.pathname === '/scan.pdf') return {type: 'application/pdf', body: scannedPdf()};
  return null;
});
const resolver = resolverRules({port: server.port, testHosts: ['*.test']});
const dylib = await buildDriver();
const READ = `(() => { const rows = []; const walk = root => { for (const e of root.querySelectorAll('*')) { if (e.shadowRoot) walk(e.shadowRoot);
  if (e.classList?.contains('component')) rows.push(e.innerText.replace(/\\s+/g, ' ').trim().replace(/ - Version.*$/, '')); } }; walk(document); return rows; })()`;

async function variant(name, {extraArgs = [], featuresOff = []} = {}) {
  const profile = await createProfile(`ai-${name}`);
  const d = await driver(dylib, `ai-${name}`, {quiet: true});
  const browser = await launch(profile, {headless: false, resolver, background: false, componentUpdates: true, env: d.env,
    featuresOff: [...featuresOff, 'MacWebContentsOcclusion'],
    extraArgs: [`--component-updater=url-source=http://update.test/service/update2/json,initial-delay=3`, '--disable-backgrounding-occluded-windows',
      '--disable-renderer-backgrounding', ...extraArgs]});
  const result = {name, switches: [...extraArgs, featuresOff.length ? `--disable-features+=${featuresOff.join(',')}` : ''].filter(Boolean)};
  const components = async () => {
    const tab = await openTab(browser, 'chrome://components/');
    await sleep(2000);
    const rows = await tab.eval(READ);
    await tab.close();
    return rows.sort();
  };
  try {
    await sleep(8000);
    result.componentsAtStart = await components();
    const tab = await openTab(browser, `http://127.0.0.1:${server.port}/ai.html`);
    result.secureContext = await tab.eval('isSecureContext');
    result.apis = {};
    for (const [api, options] of Object.entries(APIS)) {
      const o = JSON.stringify(options);
      const entry = result.apis[api] = {exposed: await tab.eval(`${JSON.stringify(api)} in self`)};
      if (!entry.exposed) continue;
      entry.availability = await tab.eval(`self.${api}.availability(${o}).catch(e => e.name + ': ' + e.message)`, {timeout: 40000});
      // As a click would: ask for the model, and give up after 15 s.
      entry.create = await tab.eval(`Promise.race([self.${api}.create(${o}).then(() => 'resolved', e => e.name + ': ' + e.message),
        new Promise(r => setTimeout(() => r('still waiting after 15 s'), 15000))])`, {userGesture: true, timeout: 40000});
    }
    // On-device speech recognition, as a page would ask for it.
    const speech = `({langs: ['en-US'], processLocally: true})`;
    result.speech = await tab.eval(`(async () => { const S = self.SpeechRecognition || self.webkitSpeechRecognition; const out = {exposed: !!S, available: S && 'available' in S, install: S && 'install' in S};
      if (out.available) out.availability = await S.available${speech}.catch(e => e.name + ': ' + e.message); return out; })()`, {timeout: 40000});
    if (result.speech.install) result.speech.installAnswer = await tab.eval(`Promise.race([(self.SpeechRecognition || self.webkitSpeechRecognition).install${speech}.then(v => 'resolved ' + v, e => e.name + ': ' + e.message),
      new Promise(r => setTimeout(() => r('still waiting after 15 s'), 15000))])`, {userGesture: true, timeout: 40000});
    await sleep(8000);
    result.componentsAfterPage = await components();
    result.registeredByPage = result.componentsAfterPage.filter(c => !result.componentsAtStart.includes(c));
    // Opening a scanned PDF (no click, no setting).
    const viewer = await openTab(browser, `http://127.0.0.1:${server.port}/scan.pdf`);
    await sleep(20000);
    result.componentsAfterPdf = await components();
    result.registeredByPdf = result.componentsAfterPdf.filter(c => !result.componentsAfterPage.includes(c));
    await viewer.close();
    const state = JSON.parse(await readFile(join(profile.udd, 'Local State'), 'utf8').catch(() => '{}'));
    result.onDeviceState = state.optimization_guide?.on_device ?? null;
  } catch (error) {
    result.error = String(error.stack || error);
  }
  await browser.stop();
  result.netlogOutside = (await auditNetlog(browser.netlog)).resolvedOutside;
  await removeProfile(profile);
  return result;
}

const report = {off: OFF, variants: []};
for (const [name, options] of [['as-built', {}], ['proposed-switches', {featuresOff: OFF.features, extraArgs: [`--disable-blink-features=${OFF.blink.join(',')}`]}]]) {
  requests.length = 0;
  const r = await variant(name, options);
  r.updateChecks = requests.map(q => ({apps: q.apps.map(a => a.appid), onDemand: q.apps.filter(a => a.installsource === 'ondemand').map(a => a.appid)}));
  report.variants.push(r);
  await log(`ai probe ${name}: ${r.error ? 'ERROR ' + r.error.split('\n')[0] : 'done'}`);
  await save('components-ai-probe.json', report);
}
await server.close();
