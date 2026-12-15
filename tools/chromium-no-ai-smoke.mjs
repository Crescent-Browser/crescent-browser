// Verify Crescent's no-built-in-AI product surface, including forced flags.
import assert from 'node:assert/strict';
import {mkdtemp, mkdir, readFile, writeFile} from 'node:fs/promises';
import http from 'node:http';
import {resolve} from 'node:path';
import {tmpdir} from 'node:os';
import {findTestBrowser, launchTestBrowser} from './chromium-test-process.mjs';
import {connectCDP} from './chromium-cdp-client.mjs';

const app = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3] ?? 'build/no-ai-result.json';
const root = await mkdtemp(resolve(tmpdir(), 'crescent-no-ai-'));
await writeFile(resolve(root, '.crescent-no-ai-fixture'), 'Synthetic Crescent no-AI QA\n');
const checks = [], observations = [];
const pause = ms => new Promise(resolve => setTimeout(resolve, ms));
const settingsKeys = ['showAiPage', 'showAiPageAiFeatureSection', 'showGlicSettings',
  'showGeicSettings', 'showOnDeviceAiSettings', 'showAutofillAiControl',
  'showComposeControl', 'showHistorySearchControl', 'showPasswordChangeControl',
  'showAiSuggestionsControl', 'showInlineCueMenuControl', 'showSkillsSettingPage',
  'showIndigoControl', 'showGoogleSearchAiModeWorkspaceControl', 'showDictationControl',
  'enableAiModeSearchSetting', 'showSuggestionsFromGeminiSettings', 'isAtMemoryEnabled'];
const ntpKeys = ['searchboxShowComposeEntrypoint', 'searchboxShowComposebox',
  'ntpRealboxDynamicAiModeButton', 'ntpRealboxDynamicAiModeButtonPreventEarlyPaint', 'dynamicAimFulfillmentEnabled',
  'wallpaperSearchButtonEnabled', 'wallpaperSearchButtonAnimationEnabled'];
const forbiddenComponents = ['admccjkmockfdflocgggjfgdacdodkdf',
  'glbjnfimcajjenihimblfaponejbkoph', 'kabpfonokkamggpgbldambnmkliehlbh'];
// WebMCP is a web platform API (`document.modelContext`) with which a page registers tools for an agent. It is off by default in Chromium 157, and the
// browser-side consumers of those tools (Glic and the actor stack) are the AI surfaces Crescent removes, so the forced run turns it on to prove that a page
// can register and run a tool of its own and that nothing in the browser changes or reads it.
const forcedFlags = ['WebMCP', 'Glic', 'GlicRollout', 'ContextualTasks', 'ContextualTasksSidePanel',
  'ContextualTasksRearchitecture', 'AiSettingsPageForceAvailable', 'NtpComposebox',
  'NtpRealboxNext', 'NtpRealboxDynamicAiModeButton', 'NtpRealboxDynamicAiModeButtonPreventEarlyPaint',
  'DynamicAimFulfillment', 'DynamicAimFulfillmentRealbox', 'AimEnabled', 'WebUIOmniboxAimPopup'];

// The built-in AI that Chromium offers to web pages (components-review-2026-11-30.md, owner answers of 2026-11-30): none, whatever the command line asks for. The forced run
// turns every one of these blink features on; they are hard-disabled in content/child/runtime_features.cc, so a page must still not see them.
const webAiFeatures = ['AIPromptAPI', 'AIPromptAPIForWorkers', 'AIPromptAPIMultimodalInput', 'AISummarizationAPI', 'AISummarizationAPIForWorkers', 'AIWriterAPI', 'AIWriterAPIForWorkers',
  'AIRewriterAPI', 'AIRewriterAPIForWorkers', 'AIProofreadingAPI', 'AIEmbeddingsAPI', 'TranslationAPI', 'TranslationAPIForWorkers', 'LanguageDetectionAPI',
  'LanguageDetectionAPIForWorkers', 'InstallOnDeviceSpeechRecognition', 'OnDeviceWebSpeechAvailable'];
const webAiNames = ['LanguageModel', 'Summarizer', 'Writer', 'Rewriter', 'Proofreader', 'Translator', 'LanguageDetector'];

// A secure context for the WebMCP probe: Chromium treats loopback http as one, a data: or about: page is not.
const pageServer = http.createServer((_, response) => { response.setHeader('content-type', 'text/html'); response.end('<!doctype html><title>WebMCP probe</title><p>probe</p>'); });
await new Promise(done => pageServer.listen(0, '127.0.0.1', done));
const probeUrl = `http://127.0.0.1:${pageServer.address().port}/`;
const targetInfos = async browser => (await browser.send('Target.getTargets')).targetInfos.map(info => `${info.targetId.slice(0, 6)} ${info.type} ${info.url.slice(0, 48)}`).sort();
// Pages only: browser_ui targets (the omnibox popup) come and go on their own.
const targetIds = async browser => (await browser.send('Target.getTargets')).targetInfos.filter(info => info.type === 'page').map(info => info.targetId).sort();

// The pages once earlier probes' tabs have finished closing (two identical reads in a row).
async function settledTargetIds(browser) {
  let last = await targetIds(browser);
  for (let n = 0; n < 50; ++n) {
    await pause(100);
    const now = await targetIds(browser);
    if (JSON.stringify(now) === JSON.stringify(last)) return now;
    last = now;
  }
  return last;
}
const opened = (now, known) => now.filter(id => !known.includes(id));

async function probeWebMcp(forced, browser, port) {
  const before = await settledTargetIds(browser);
  const {targetId} = await browser.send('Target.createTarget', {url: probeUrl});
  let target;
  for (let n = 0; n < 100; ++n) {
    target = (await (await fetch(`http://127.0.0.1:${port}/json/list`, {signal:AbortSignal.timeout(3000)})).json()).find(t => t.id === targetId);
    if (target?.webSocketDebuggerUrl) break;
    await pause(100);
  }
  assert.ok(target, 'Missing WebMCP probe target');
  const page = await connectCDP(target.webSocketDebuggerUrl);
  try {
    for (let n = 0; n < 100; ++n) {
      const state = await page.send('Runtime.evaluate', {expression:'document.readyState + " " + location.href', returnByValue:true});
      if (state.result?.value?.startsWith('complete http')) break;
      await pause(100);
    }
    const probe = await page.send('Runtime.evaluate', {awaitPromise:true, returnByValue:true, expression:`(async () => {
      const result = {secure: isSecureContext, document: typeof document.modelContext, navigator: typeof navigator.modelContext};
      if (!document.modelContext) return result;
      const context = document.modelContext;
      result.methods = Object.getOwnPropertyNames(Object.getPrototypeOf(context)).sort();
      result.initial = (await context.getTools()).map(tool => tool.name);
      context.registerTool({name: 'page_tool', description: 'A tool the page registered itself.', inputSchema: {type: 'object', properties: {}},
        execute: async () => ({content: [{type: 'text', text: 'ran in the page'}]})});
      const tools = await context.getTools();
      result.listed = tools.map(tool => tool.name);
      result.executed = JSON.stringify(await context.executeTool(tools[0], {}));
      return result;
    })()`});
    assert.ok(!probe.exceptionDetails, JSON.stringify(probe.exceptionDetails));
    const value = probe.result.value;
    assert.equal(value.secure, true, 'The probe page must be a secure context: ' + JSON.stringify(value));
    assert.equal(value.navigator, 'undefined', 'WebMCP is on document, not navigator, in this Chromium: ' + JSON.stringify(value));
    if (!forced) {
      assert.equal(value.document, 'undefined', 'document.modelContext must be absent unless WebMCP is forced on: ' + JSON.stringify(value));
    } else {
      assert.equal(value.document, 'object', 'The forced run must really have WebMCP on, or the checks below prove nothing: ' + JSON.stringify(value));
      assert.deepEqual(value.initial, [], 'The browser must not register any tool of its own');
      assert.deepEqual(value.listed, ['page_tool'], 'Only the page\'s own tool is listed');
      assert.match(value.executed, /ran in the page/, 'The page\'s tool must run in the page');
      assert.deepEqual(opened(await targetIds(browser), [...before, targetId]), [], 'Registering and running a page tool must not open a window or tab: ' + JSON.stringify(await targetInfos(browser)));
    }
    observations.push({forced, url:'webmcp-probe', flags:value});
  } finally {page.close();}
  await browser.send('Target.closeTarget', {targetId});
  for (let n = 0; n < 50 && (await targetIds(browser)).includes(targetId); ++n) await pause(100);
  assert.deepEqual(opened(await targetIds(browser), before), [], 'Closing the probe page must leave no page the probe did not start with: ' + JSON.stringify(await targetInfos(browser)));
  checks.push(forced ? 'WEBMCP_FORCED_PAGE_TOOL_CHANGES_NOTHING_PASS' : 'WEBMCP_OFF_BY_DEFAULT_PASS');
}

async function probeWebAi(forced, browser, port) {
  const {targetId} = await browser.send('Target.createTarget', {url: probeUrl});
  let target;
  for (let n = 0; n < 100; ++n) {
    target = (await (await fetch(`http://127.0.0.1:${port}/json/list`, {signal:AbortSignal.timeout(3000)})).json()).find(t => t.id === targetId);
    if (target?.webSocketDebuggerUrl) break;
    await pause(100);
  }
  assert.ok(target, 'Missing web AI probe target');
  const page = await connectCDP(target.webSocketDebuggerUrl);
  try {
    for (let n = 0; n < 100; ++n) {
      const state = await page.send('Runtime.evaluate', {expression:'document.readyState + " " + location.href', returnByValue:true});
      if (state.result?.value?.startsWith('complete http')) break;
      await pause(100);
    }
    const probe = await page.send('Runtime.evaluate', {returnByValue:true, expression:`(() => { const out = {}; for (const name of ${JSON.stringify(webAiNames)}) out[name] = name in self;
      const speech = self.SpeechRecognition || self.webkitSpeechRecognition; out.speechInstall = !!speech && 'install' in speech; out.speechAvailable = !!speech && 'available' in speech; return out; })()`});
    assert.ok(!probe.exceptionDetails, JSON.stringify(probe.exceptionDetails));
    const offered = Object.entries(probe.result.value).filter(([, there]) => there).map(([name]) => name);
    assert.deepEqual(offered, [], 'A page is offered built-in AI: ' + JSON.stringify(probe.result.value));
    observations.push({forced, url:'web-ai-probe', offered:probe.result.value});
  } finally {page.close();}
  await browser.send('Target.closeTarget', {targetId});
  checks.push(forced ? 'WEB_AI_ABSENT_EVEN_WITH_THE_BLINK_FEATURES_FORCED_ON_PASS' : 'WEB_AI_ABSENT_BY_DEFAULT_PASS');
}

async function run(forced) {
  const data = resolve(root, forced ? 'forced' : 'ordinary');
  await mkdir(resolve(data, 'Default'), {recursive:true});
  await writeFile(resolve(data, 'Default/Preferences'), JSON.stringify({
    profile:{name:'QA No AI', using_default_name:false}, crescent:{auto_archive_hours:0}}));
  await writeFile(resolve(data, 'Local State'), JSON.stringify({internal_only_uis_enabled:true}));
  const flags = ['--headless=new'];
  if (forced) flags.push('--enable-features=' + forcedFlags.join(','), '--enable-blink-features=' + webAiFeatures.join(','));
  const runtime = launchTestBrowser(app, data, undefined, 'Default', flags);
  let browser, exited = false;
  runtime.exited.then(() => {exited = true;});
  try {
    let port, path;
    for (let n = 0; n < 250 && !exited; ++n) {
      try {
        [port, path] = (await readFile(resolve(data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
        if (/^\d+$/.test(port) && /^\/devtools\/browser\/[\w-]+$/.test(path)) break;
      } catch {}
      await pause(100);
    }
    assert.ok(port && !exited, 'No-AI test startup failed: ' + runtime.output().slice(-2000));
    for (let n = 0; n < 100 && !exited; ++n) {
      try {browser = await connectCDP(`ws://127.0.0.1:${port}${path}`); break;}
      catch {await pause(100);}
    }
    assert.ok(browser, 'No-AI debugger did not become ready: ' + runtime.output().slice(0,10000));
    for (const [url, keys] of [['chrome://settings/', settingsKeys], ['chrome://new-tab-page/', ntpKeys], ['chrome://omnibox-internals/aim-eligibility', ['isEligible']]]) {
      const {targetId} = await browser.send('Target.createTarget', {url});
      let target;
      for (let n = 0; n < 100; ++n) {
        target = (await (await fetch(`http://127.0.0.1:${port}/json/list`,
            {signal:AbortSignal.timeout(3000)})).json()).find(t => t.id === targetId);
        if (target?.webSocketDebuggerUrl) break;
        await pause(100);
      }
      assert.ok(target, 'Missing no-AI target');
      const page = await connectCDP(target.webSocketDebuggerUrl);
      try {
        const expression = url.includes('aim-eligibility')
          ? `(async()=>{const app=document.querySelector('aim-eligibility-app');const handler=app?.pageHandler_??app?.proxy_?.handler;if(!handler)return null;const {state}=await handler.getEligibilityState();return {isEligible:state.isEligible,isEligibleByDse:state.isEligibleByDse};})()`
          : `(async()=>{const {loadTimeData}=await import('chrome://resources/js/load_time_data.js');return Object.fromEntries(${JSON.stringify(keys)}.map(key=>[key,loadTimeData.getBoolean(key)]));})()`;
        let result;
        for (let n = 0; n < 100; ++n) {
          result = await page.send('Runtime.evaluate', {expression, awaitPromise:true, returnByValue:true});
          if (!result.exceptionDetails && result.result?.value) break;
          await pause(100);
        }
        assert.ok(!result.exceptionDetails, JSON.stringify(result.exceptionDetails));
        assert.ok(result.result?.value, `No diagnostic response from ${url}: ${JSON.stringify(result)}`);
        for (const key of keys) assert.equal(result.result.value[key], false, `${url} ${key}: ${JSON.stringify(result.result.value)}`);
        if (url.includes('aim-eligibility')) assert.equal(result.result.value.isEligibleByDse, true, 'Probe must use an otherwise eligible Google search engine');
        observations.push({forced, url, flags:result.result.value});
      } finally {page.close();}
      await browser.send('Target.closeTarget', {targetId});
    }
    await probeWebMcp(forced, browser, port);
    await probeWebAi(forced, browser, port);
  } finally {browser?.close(); await runtime.stop();}
  const prefs = JSON.parse(await readFile(resolve(data, 'Default/Secure Preferences'), 'utf8'));
  const components = prefs.extensions?.settings ?? {};
  for (const id of forbiddenComponents) assert.ok(!components[id], 'AI component registered: ' + id);
  assert.ok(components.mhjfbmdgcfjbbpaeojofohoefgiehjai, 'PDF component must remain available');
  checks.push(forced ? 'FORCED_FLAGS_KEEP_AI_SURFACES_AND_COMPONENTS_OFF_PASS' : 'DEFAULT_AI_SURFACES_AND_COMPONENTS_OFF_PASS');
}
try {
  await run(false);
  await run(true);
  pageServer.closeAllConnections();
  pageServer.close();
  await writeFile(reportPath, JSON.stringify({pass:true, date:new Date().toISOString(), checks,
    observations, app, root, scope:'Synthetic headless macOS UI/startup coverage, plus the WebMCP page API (document.modelContext): absent by default, and when forced on a page can register and run a tool of its own while the browser registers none and no window or tab changes. This does not claim that compiled Chromium ML libraries or website/extension-provided AI are absent.'}, null, 2) + '\n');
  console.log(checks.join('\n'));
} catch (error) {
  pageServer.closeAllConnections();
  pageServer.close();
  await writeFile(reportPath, JSON.stringify({pass:false, date:new Date().toISOString(), checks,
    error:String(error), observations, app, root}, null, 2) + '\n');
  throw error;
}
