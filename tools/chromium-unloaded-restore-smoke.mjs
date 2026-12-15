// Integration regression: a pin comes back from session restore unloaded (no page
// fetched, no renderer), stays so until it is opened, then loads its saved URL.
// Synthetic fixture only:
//   node tools/chromium-stash-qa.mjs      (keep it running)
//   in a QA browser on <fixture>/profile-N with the fixture extension: pin the saved
//   page as the window's FIRST pin, name it, switch to another tab, unload the pin
//   (Cmd+W on it), quit
//   node tools/chromium-unloaded-restore-smoke.mjs <profile> <browser> <report> <pin name>
// Crescent never hands such a pin to the restore loader, so the tabs API reports it
// as `unloaded`, not as `discarded` (a discard is what a loaded tab goes through).
// The first pin is the one that matters: restore puts it into an empty window, where
// a tab is shown, and so loaded, unless the selected tab goes in before it.
import {spawn} from 'node:child_process';
import {cp, lstat, mkdtemp, readFile, realpath, unlink, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {resolve} from 'node:path';
import {findTestBrowser} from './chromium-test-process.mjs';

const reportPath = process.argv[4] || 'build/chromium-unloaded-restore-result.json';
await writeFile(reportPath, JSON.stringify({pass:false, state:'starting'})+'\n');
const fixture = JSON.parse(await readFile('build/crescent-stash-qa-fixture.json','utf8'));
const source = await realpath(process.argv[2]);
const fixtureRoot = await realpath(fixture.directory);
if (!source.startsWith(fixtureRoot+'/profile-') || source.slice(fixtureRoot.length+1).includes('/'))
  throw new Error('Only this fixture’s closed synthetic QA Profiles may be copied');
if (await lstat(resolve(source,'SingletonLock')).then(() => true,e => {
  if (e.code === 'ENOENT') return false; throw e;
})) throw new Error('Close the synthetic QA browser before copying its Profile');
const browser = await findTestBrowser(process.argv[3]);
const directory = await mkdtemp(resolve(tmpdir(),'crescent-unloaded-restore-'));
await cp(source,directory,{recursive:true});
await unlink(resolve(directory,'DevToolsActivePort')).catch(e => {if(e.code!=='ENOENT') throw e;});
const secure = JSON.parse(await readFile(resolve(directory,'Default/Secure Preferences'),'utf8'));
if (!process.argv[5]) throw new Error('Provide the unloaded fixture pin name as the fifth argument');
const expected = secure.pinned_tabs?.find(p => p['crescent.pin_name.v1'] === process.argv[5]);
if (!expected || !expected.url.startsWith(fixture.origin+'/'))
  throw new Error('Create a named, unloaded fixture pin through native UI first');
const started = Date.now();
const child = spawn(browser,[
  '--headless=new', `--user-data-dir=${directory}`, '--restore-last-session',
  '--no-first-run', '--no-default-browser-check', '--disable-background-networking',
  '--use-mock-keychain', `--load-extension=${fixture.extension}`,
  '--remote-debugging-port=0','--remote-debugging-address=127.0.0.1',
],{detached:true,stdio:['ignore','pipe','pipe']});
let exited=false,output='';
for(const stream of [child.stdout,child.stderr])
  stream.on('data',d => {output=(output+d).slice(-3000);});
const completion = new Promise(resolve => {
  child.once('error',error => {exited=true;resolve({error:String(error)});});
  child.once('exit',(code,signal) => {exited=true;resolve({code,signal});});
});
const pause = ms => new Promise(r => setTimeout(r,ms));
const checks=[];
let socket,port;
async function waitFor(predicate,message) {
  const deadline=Date.now()+25000;
  while(Date.now()<deadline && !exited) {
    const value=await predicate();
    if(value) return value;
    await pause(100);
  }
  throw new Error(message+(exited ? ': '+output : ''));
}
async function fixtureLog(name) {
  try { return JSON.parse(await readFile(resolve(fixtureRoot,name),'utf8')); }
  catch(error) {if(error instanceof SyntaxError || error.code==='ENOENT') return null; throw error;}
}
// The observer's latest report since `since`, if the pin in it is as asked: opened (active, loaded) or
// still unloaded (not active, no page).
async function observed(opened,since=started) {
  const report=(await fixtureLog('telemetry.json'))?.at(-1);
  if(!report || Date.parse(report.time)<since) return null;
  const matches=report.tabs.filter(t => t.url===expected.url);
  if(matches.length>1) throw new Error('Ambiguous fixture: multiple tabs have the expected URL');
  const pin=matches[0]?.pinned ? matches[0] : null;
  // Restore only mistreated a window's first tab, so a pin anywhere else proves nothing.
  if(pin && pin.index!==0)
    throw new Error(`The fixture pin must be its window's first tab; reported index: ${pin.index} (none: restart tools/chromium-stash-qa.mjs)`);
  return pin && pin.active===opened && pin.status===(opened ? 'complete' : 'unloaded') ? report : null;
}
// Fetches of the pin's page by this browser (the source Profile's browser is closed).
async function pageFetches() {
  const path=new URL(expected.url).pathname;
  return (await fixtureLog('requests.json') ?? []).filter(r => r.path===path && Date.parse(r.time)>=started);
}
let nextId=1;
async function command(method,params={},sessionId) {
  const id=nextId++;
  return new Promise((resolve,reject) => {
    const timer=setTimeout(() => {socket.removeEventListener('message',receive);reject(new Error(method+' timed out'));},5000);
    function receive(event) {
      const response=JSON.parse(event.data);
      if(response.id!==id) return;
      clearTimeout(timer);socket.removeEventListener('message',receive);
      response.error ? reject(new Error(JSON.stringify(response.error))) : resolve(response.result);
    }
    socket.addEventListener('message',receive);
    socket.send(JSON.stringify({id,method,params,...(sessionId ? {sessionId} : {})}));
  });
}
try {
  const endpoint=await waitFor(async () => {
    try {
      const [p,path]= (await readFile(resolve(directory,'DevToolsActivePort'),'utf8')).trim().split('\n');
      if(/^\d+$/.test(p) && /^\/devtools\/browser\/[\w-]+$/.test(path)) {port=p;return path;}
    } catch {}
    return null;
  },'Debugger did not start');
  await waitFor(() => observed(false),'Restored pin did not come back unloaded and inactive');
  // Long enough for the restore loader to have fetched it, had it been handed over.
  await pause(8000);
  const settled=Date.now();
  const before=await waitFor(() => observed(false,settled),'Restored pin did not stay unloaded');
  const early=await pageFetches();
  if(early.length) throw new Error('Restored pin was fetched before it was opened: '+JSON.stringify(early));
  checks.push({check:'restored pin stays unloaded: no fetch before it is opened',pass:true,observer:before});
  socket=new WebSocket(`ws://127.0.0.1:${port}${endpoint}`);
  await new Promise((resolve,reject) => {
    const timer=setTimeout(() => reject(new Error('Debugger connection timeout')),5000);
    socket.addEventListener('open',() => {clearTimeout(timer);resolve();},{once:true});
    socket.addEventListener('error',() => {clearTimeout(timer);reject(new Error('Debugger connection failed'));},{once:true});
  });
  const targets=await (await fetch(`http://127.0.0.1:${port}/json/list`,{signal:AbortSignal.timeout(5000)})).json();
  const matches=targets.filter(t => t.type==='page' && t.url===expected.url);
  if(matches.length!==1) throw new Error('Restored pin target missing or ambiguous');
  const target=matches[0];
  await command('Target.activateTarget',{targetId:target.id});
  const after=await waitFor(() => observed(true),'Activated pin did not load the saved URL');
  const attached=await command('Target.attachToTarget',{targetId:target.id,flatten:true});
  const document=await waitFor(async () => {
    const value=await command('Runtime.evaluate',{expression:"({url:location.href,ready:document.readyState,marker:document.getElementById('extension')?.textContent})",returnByValue:true},attached.sessionId);
    const result=value.result?.value;
    return result?.url===expected.url && result.ready==='complete' && result.marker==='Fixture extension active' ? result : null;
  },'Saved fixture document did not finish loading with its extension marker');
  // Also shows that the server records fetches, so the empty list above meant something.
  const fetches=await waitFor(async () => {const list=await pageFetches();return list.length ? list : null;},
    'The fixture server recorded no fetch of the opened pin; restart tools/chromium-stash-qa.mjs');
  checks.push({check:'activation fetches and loads the saved fixture document',pass:true,observer:after,document,fetches:fetches.length});
  // Browser.close can close the socket before replying; verify process exit.
  socket.send(JSON.stringify({id:nextId++,method:'Browser.close'}));
  let timer;
  const result=await Promise.race([completion,new Promise(resolve => {timer=setTimeout(() => resolve({timeout:true}),10000);})]);
  clearTimeout(timer);
  if(result.code!==0) throw new Error('Browser did not quit cleanly: '+JSON.stringify(result));
  const report={pass:true,headless:true,mockKeychain:true,checks};
  await writeFile(reportPath,JSON.stringify(report,null,2)+'\n');
  console.log('UNLOADED_PIN_SESSION_RESTORE_PASS');
} catch(error) {
  await writeFile(reportPath,JSON.stringify({pass:false,error:String(error),checks},null,2)+'\n');
  console.error(String(error));process.exitCode=1;
} finally {
  socket?.close();
  if(!exited && child.pid) {try {process.kill(-child.pid,'SIGKILL');} catch {} await completion;}
  child.stdout.destroy();child.stderr.destroy();
}
