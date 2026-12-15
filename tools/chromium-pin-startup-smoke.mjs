// Exercise real pinned-tab preference -> startup -> shutdown round trips.
// Headless Chromium, synthetic Profiles, mock keychain; no user's browser data.
import {spawn} from 'node:child_process';
import {mkdtemp, cp, lstat, readFile, realpath, writeFile, unlink} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {resolve} from 'node:path';
import {findTestBrowser} from './chromium-test-process.mjs';

const reportPath = process.argv[4] || 'build/chromium-pin-startup-result.json';
await writeFile(reportPath,JSON.stringify({pass:false,state:'starting'})+'\n');

// Pinned tabs are protected preferences. Clone an actual, cleanly closed QA
// Profile so the browser validates its genuine preference hashes on startup.
const fixture = JSON.parse(await readFile('build/crescent-stash-qa-fixture.json','utf8'));
if (!process.argv[2]) throw new Error('Provide a closed synthetic QA Profile');
const source = await realpath(process.argv[2]);
const fixtureRoot = await realpath(fixture.directory);
if (!source.startsWith(fixtureRoot+'/profile-') || source.slice(fixtureRoot.length+1).includes('/'))
  throw new Error('Only this fixture’s synthetic QA Profiles may be copied');
if (await lstat(resolve(source,'SingletonLock')).then(() => true,e => {
  if (e.code === 'ENOENT') return false; throw e;
})) throw new Error('Close the synthetic QA browser before copying its Profile');
const browser = await findTestBrowser(process.argv[3]);
const directory = await mkdtemp(resolve(tmpdir(), 'crescent-pin-startup-'));
await cp(source,directory,{recursive:true});
const preferences = resolve(directory, 'Default/Preferences');
async function readPinPreferences() {
  const ordinary = JSON.parse(await readFile(preferences,'utf8'));
  const secure = await readFile(resolve(directory,'Default/Secure Preferences'),'utf8')
    .then(JSON.parse,e => {if(e.code === 'ENOENT')return {};throw e;});
  return {pins:secure.pinned_tabs ?? ordinary.pinned_tabs,
    startup:secure.session?.restore_on_startup ?? ordinary.session?.restore_on_startup};
}
const initial = await readPinPreferences();
if (initial.startup !== undefined && initial.startup !== 5)
  throw new Error('Select New Tab startup through QA browser settings first');
const expected = initial.pins?.find(p => p['crescent.pin_emoji.v1']) ??
  initial.pins?.find(p => p['crescent.pin_name.v1']) ??
  initial.pins?.find(p => p['crescent.space_id.v1']);
if (!expected) throw new Error('Create a customized or Space-assigned QA pin through native UI first');
const folderMembershipSeeded = initial.pins?.some(p => typeof p['crescent.folder_id.v1'] === 'string' && p['crescent.folder_id.v1'].length > 0);
if (process.argv.includes('--require-folder') && !folderMembershipSeeded)
  throw new Error('Folder round-trip requires a genuinely folder-assigned QA pin');
const checks = [];
const pause = ms => new Promise(r => setTimeout(r, ms));

async function roundTrip() {
  await unlink(resolve(directory, 'DevToolsActivePort')).catch(e => { if (e.code !== 'ENOENT') throw e; });
  const child = spawn(browser, [
    '--headless=new', `--user-data-dir=${directory}`, '--profile-directory=Default', '--no-first-run',
    '--no-default-browser-check', '--disable-background-networking',
    '--use-mock-keychain', '--remote-debugging-port=0',
    '--remote-debugging-address=127.0.0.1',
  ], {detached:true, stdio:['ignore','pipe','pipe']});
  let output = '';
  for (const stream of [child.stdout, child.stderr])
    stream.on('data', d => { output = (output + d).slice(-4000); });
  let exited = false;
  const completion = new Promise(resolve => {
    child.once('error', error => { exited = true; resolve({error:String(error)}); });
    child.once('exit', (code, signal) => { exited = true; resolve({code,signal}); });
  });
  let socket;
  try {
    const deadline = Date.now() + 25000;
    let port, endpoint;
    while (Date.now() < deadline && !exited) {
      try {
        [port,endpoint] = (await readFile(resolve(directory,'DevToolsActivePort'),'utf8')).trim().split('\n');
        if (/^\d+$/.test(port) && /^\/devtools\/browser\/[\w-]+$/.test(endpoint)) break;
      } catch {}
      await pause(100);
    }
    if (!port || exited) throw new Error('Headless startup failed: ' + output);
    let tabs = [];
    while (Date.now() < deadline && !exited) {
      tabs = await (await fetch(`http://127.0.0.1:${port}/json/list`, {signal:AbortSignal.timeout(5000)})).json();
      if (tabs.some(t => t.type === 'page' && t.url === expected.url)) break;
      await pause(100);
    }
    if (!tabs.some(t => t.type === 'page' && t.url === expected.url))
      throw new Error('The seeded pinned page was not opened: '+JSON.stringify(tabs.map(t => t.url)));
    // Settings is an unpinned sentinel left open before every shutdown. It
    // must not reopen: otherwise this would be a session-restore test.
    if (tabs.some(t => t.type === 'page' && t.url.startsWith('chrome://settings/')))
      throw new Error('Unpinned settings tab restored; select New Tab startup');
    socket = new WebSocket(`ws://127.0.0.1:${port}${endpoint}`);
    await new Promise((resolve,reject) => {
      const timer = setTimeout(() => reject(new Error('Debugger connection timeout')),5000);
      socket.addEventListener('open', () => {clearTimeout(timer);resolve();}, {once:true});
      socket.addEventListener('error', () => {clearTimeout(timer);reject(new Error('Debugger connection failed'));}, {once:true});
    });
    const target = await new Promise((resolve,reject) => {
      const timer = setTimeout(() => reject(new Error('Sentinel creation timeout')),5000);
      socket.addEventListener('message',function onMessage(event) {
        const message = JSON.parse(event.data);
        if (message.id !== 1) return;
        socket.removeEventListener('message',onMessage);clearTimeout(timer);
        message.error ? reject(new Error(JSON.stringify(message.error))) : resolve(message.result.targetId);
      });
      socket.send(JSON.stringify({id:1,method:'Target.createTarget',params:{url:'chrome://settings/onStartup'}}));
    });
    const sentinelDeadline = Date.now()+5000;
    let sentinelCommitted = false;
    while (Date.now()<sentinelDeadline) {
      const observed = await (await fetch(`http://127.0.0.1:${port}/json/list`,{signal:AbortSignal.timeout(3000)})).json();
      if (observed.some(t => t.id===target && t.url.startsWith('chrome://settings/'))) {sentinelCommitted=true;break;}
      await pause(100);
    }
    if (!sentinelCommitted) throw new Error('Unpinned sentinel did not commit');
    socket.send(JSON.stringify({id:2,method:'Browser.close'}));
    let exitTimer;
    const result = await Promise.race([completion,new Promise(resolve => {
      exitTimer = setTimeout(() => resolve({timeout:true}),10000);
    })]);
    clearTimeout(exitTimer);
    if (result.code !== 0) throw new Error('Browser did not quit cleanly: '+JSON.stringify(result));
    const {pins} = await readPinPreferences();
    const metadataKeys = ['crescent.pin_name.v1','crescent.pin_emoji.v1','crescent.space_id.v1','crescent.folder_id.v1'];
    for (const seeded of initial.pins) {
      if (!pins?.some(p => p.url === seeded.url && metadataKeys.every(key =>
        !Object.hasOwn(seeded,key) || p[key] === seeded[key])))
        throw new Error('Pinned metadata lost during startup/shutdown: '+JSON.stringify(pins));
    }
    checks.push({pass:true,cleanExit:true,unpinnedSentinelNotRestored:true,
      pin:expected,verifiedPinCount:initial.pins.length,
      folderMembershipVerified:folderMembershipSeeded,
      spaceMembershipVerified:initial.pins.some(p => Object.hasOwn(p,'crescent.space_id.v1'))});
  } finally {
    socket?.close();
    if (!exited && child.pid) { try {process.kill(-child.pid,'SIGKILL');} catch {} await completion; }
    child.stdout.destroy(); child.stderr.destroy();
  }
}

try {
  await roundTrip();
  await roundTrip();
  const report = {pass:true,headless:true,mockKeychain:true,checks};
  await writeFile(reportPath,JSON.stringify(report,null,2)+'\n');
  console.log('PIN_METADATA_STARTUP_ROUNDTRIP_PASS');
} catch (error) {
  const report = {pass:false,headless:true,error:String(error),checks};
  await writeFile(reportPath,JSON.stringify(report,null,2)+'\n');
  console.error(report.error);process.exitCode=1;
}
