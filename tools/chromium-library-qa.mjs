// Task-owned Library fixture: synthetic pages, downloads, and two temporary Profiles.
// Native Library interactions use CUA. CDP only seeds state and checks results.
//   node tools/chromium-library-qa.mjs serve [browser-binary]
//   node tools/chromium-library-qa.mjs downloads | files | state | stop
//   node tools/chromium-library-qa.mjs expect '{"pages":3,"visible":["/beta"]}'
//   node tools/chromium-library-qa.mjs restart  # only after stop; preserves fixture
import {createServer} from 'node:http';
import {mkdtemp, mkdir, readFile, readdir, rm, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {resolve} from 'node:path';
import assert from 'node:assert/strict';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, launchTestBrowser} from './chromium-test-process.mjs';

const receipt = resolve('build/crescent-library-qa-fixture.json');
// The session saved in clear text, which `age-session` rewrites; the browser otherwise reads an encrypted copy.
const browserArguments = ['--disable-features=MacAppCodeSignClone,EncryptSessionStorage'];
const awaitImage = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAEAAAABACAYAAACqaXHeAAAAwUlEQVR4nO3YoRXAMAzE0EwX3DmDu1/bHQw+qMBRS0/Qa1/3M9kZTvOXFtD8AmgBzS+AFtD8AmgBzS+AFtD8AmgBzS+AFtD8AmgBzV/7fIcGO8NpfgG0gOYXQAtofgG0gOYXQAtofgG0gOYXQAtofgG0gOYXQD8kNL8AWkDzC6AFNL8AWkDzC6AFNL8AWkDzC6AFNL8AWkDzC6AfEppfAC2g+QXQAppfAC2g+QXQAppfAC2g+QXQAppfAC2g+b8P8AILCoJ3Kz9fewAAAABJRU5ErkJggg==', 'base64');
const pages = {
  '/alpha': 'Archive Alpha',
  '/beta': 'Library Downloads',
  '/gamma': 'Archive Gamma',
};

async function devtools(fixture) {
  const [port] = (await readFile(resolve(fixture.profile, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
  assert.match(port, /^\d+$/);
  return `http://127.0.0.1:${port}`;
}

// Page targets with their visibility (the active tab, or both split panes).
async function state(fixture) {
  const base = await devtools(fixture);
  const list = await (await fetch(`${base}/json/list`)).json();
  const result = [];
  for (const target of list.filter(t => t.type === 'page')) {
    let visibility = 'unknown';
    try {
      const page = await connectCDP(target.webSocketDebuggerUrl);
      const value = await page.send('Runtime.evaluate', {expression: 'document.visibilityState', returnByValue: true});
      visibility = value.result.value;
      page.close();
    } catch {}
    const url = new URL(target.url);
    const local = url.origin === fixture.origin;
    result.push({path: local ? url.pathname : null, scheme: url.protocol, title: local ? target.title : '', visibility});
  }
  return result;
}

const mode = process.argv[2] ?? 'serve';
if (mode === 'serve') {
  const directory = await mkdtemp(resolve(tmpdir(), 'crescent-library-qa-'));
  const profile = resolve(directory, 'profile');
  const downloads = resolve(directory, 'downloads');
  await mkdir(downloads);
  const server = createServer((request, response) => {
    const path = new URL(request.url, 'http://127.0.0.1').pathname;
    if (path === '/download-slow') {
      const total=64*1024*120;
      response.writeHead(200,{'content-type':'application/octet-stream','content-disposition':'attachment; filename="Slow Fixture.bin"','content-length':total});
      let sent=0;
      const timer=setInterval(()=>{if(response.destroyed) {clearInterval(timer);return;} response.write(Buffer.alloc(64*1024,0x43)); sent+=64*1024; if(sent>=total) {clearInterval(timer);response.end();}},500);
      response.on('close',()=>clearInterval(timer));return;
    }
    if (path === '/download-text') {
      response.writeHead(200, {'content-type':'text/plain', 'content-disposition':'attachment; filename="Quarterly Report.txt"'});
      response.end('Crescent Library synthetic file. Safe to delete.\n'); return;
    }
    if (path === '/download-image') {
      response.writeHead(200, {'content-type':'image/png', 'content-disposition':'attachment; filename="Crescent Grid.png"'});
      response.end(awaitImage); return;
    }
    const title = pages[path];
    if (!title) { response.writeHead(204).end(); return; }
    response.writeHead(200, {'content-type': 'text/html;charset=utf-8', 'cache-control': 'no-store'});
    response.end(`<!doctype html><title>${title}</title><style>body{font:22px system-ui;margin:40px}a{display:block;padding:20px}</style><h1>${title}</h1><a href="/download-text">Download text fixture</a><a href="/download-image">Download image fixture</a><p>Only disposable synthetic content.</p>`);
  });
  await new Promise(r => server.listen(0, '127.0.0.1', r));
  const origin = `http://127.0.0.1:${server.address().port}`;
  // Both Profiles are synthetic; keep an empty peer for native isolation checks.
  for (const [key, name] of [['Default', 'Library QA'], ['Profile 1', 'Library QA Peer']]) {
    await mkdir(resolve(profile, key), {recursive: true});
    await writeFile(resolve(profile, key, 'Preferences'), JSON.stringify({
      download: {default_directory:downloads,prompt_for_download:false}, profile: {name, using_default_name: false}, crescent: {profile_emoji:key==='Default'?'💼':'🌎',theme: {id: 'afterglow', options:{afterglow:{scheme:'light'}}}, auto_archive_hours: 0},
    }));
  }
  await writeFile(resolve(profile, 'Local State'), JSON.stringify({profile: {info_cache: {
    Default: {name: 'Library QA', is_using_default_name: false},
    'Profile 1': {name: 'Library QA Peer', is_using_default_name: false},
  }}}));
  const app = await findTestBrowser(process.argv[3]);
  const browser = launchTestBrowser(app, profile, null, 'Default', browserArguments);
  // Report how the browser ended (a crash reports a signal), for teardown checks.
  browser.exited.then(result => console.log(JSON.stringify({browserExited: {code: result.code, signal: result.signal},
    crashMarkers: (browser.output().match(/(Received signal|CHECK failed|FATAL|DCHECK failed)[^\n]*/g) ?? []).slice(0, 5),
    ...(process.env.CRESCENT_QA_STACK ? {tail: browser.output().slice(browser.output().indexOf('FATAL'), browser.output().indexOf('FATAL') + 6000)} : {})})));
  const fixture = {directory, profile, downloads, origin, app};
  let base;
  for (let i = 0; i < 100 && !base; ++i) {
    try { base = await devtools(fixture); } catch { await new Promise(r => setTimeout(r, 200)); }
  }
  assert.ok(base, 'Browser did not expose its loopback debugger');
  const version = await (await fetch(`${base}/json/version`)).json();
  const root = await connectCDP(version.webSocketDebuggerUrl);
  // Two synthetic pages: Alpha (background) and Beta (active).
  for (const path of ['/alpha', '/beta'])
    await root.send('Target.createTarget', {url: origin + path});
  root.close();
  await writeFile(receipt, JSON.stringify(fixture, null, 2) + '\n');
  console.log(JSON.stringify({...fixture, ready: true}));
  const shutdown = async () => {
    await browser.stop();
    server.closeAllConnections();
    server.close();
    await rm(directory, {recursive: true, force: true});
    await rm(receipt, {force: true});
    process.exit(0);
  };
  for (const signal of ['SIGINT', 'SIGTERM']) process.on(signal, shutdown);
} else {
  const fixture = JSON.parse(await readFile(receipt, 'utf8'));
  assert.ok(fixture.directory.startsWith(resolve(tmpdir(), 'crescent-library-qa-')));
  let files = await readdir(fixture.downloads);
  if (mode === 'restart') {
    // A fixture-local singleton symlink means its process may still be running.
    const lock = await readdir(fixture.profile);
    assert.ok(!lock.includes('SingletonLock'), 'Stop the fixture browser before restart');
    await rm(resolve(fixture.profile, 'DevToolsActivePort'), {force:true});
    const browser = launchTestBrowser(fixture.app, fixture.profile, null, 'Default',
        [...browserArguments, '--restore-last-session']);
    console.log('LIBRARY_FIXTURE_RESTARTED');
    const result = await browser.exited;
    console.log(JSON.stringify({browserExited:{code:result.code,signal:result.signal}, crashMarkers:(browser.output().match(/(Received signal|CHECK failed|FATAL|DCHECK failed)[^\n]*/g) ?? []).slice(0,5)}));
  } else if (mode === 'age-session') {
    // Mutate ONLY the stopped, task-created fixture. Real elapsed time is not
    // changed; the production one-minute service must close these aged tabs.
    assert.ok(!(await readdir(fixture.profile)).includes('SingletonLock'), 'Stop browser first');
    // An encrypted session would be read instead of the one rewritten here.
    assert.equal((await readdir(resolve(fixture.profile, 'Default/Sessions_Encrypted')).catch(() => []))
      .filter(f => f.startsWith('Session_')).length, 0, 'The fixture saved an encrypted session: serve it again');
    const sessionDir = resolve(fixture.profile, 'Default/Sessions');
    let changed = 0;
    const aged = BigInt(Date.now() - 48 * 3600000 + 11644473600000) * 1000n;
    for (const file of (await readdir(sessionDir)).filter(f => f.startsWith('Session_'))) {
      const path = resolve(sessionDir,file), bytes = await readFile(path);
      assert.equal(bytes.readUInt32LE(0),0x53534e53);
      assert.equal(bytes.readInt32LE(4),3,'Only unencrypted synthetic SNSS v3 supported');
      for (let offset=8; offset < bytes.length;) {
        assert.ok(offset+2 <= bytes.length);
        const size=bytes.readUInt16LE(offset); offset+=2;
        assert.ok(size>0 && offset+size <= bytes.length);
        if (bytes[offset] === 21) {
          assert.equal(size,17,'LastActiveTimePayload layout changed');
          bytes.writeBigInt64LE(aged,offset+9); ++changed;
        }
        offset+=size;
      }
      await writeFile(path,bytes);
    }
    assert.ok(changed>0);
    const path=resolve(fixture.profile,'Default/Preferences');
    const prefs=JSON.parse(await readFile(path,'utf8'));
    prefs.crescent.auto_archive_hours=12;
    await writeFile(path,JSON.stringify(prefs));
    console.log('SYNTHETIC_SESSION_AGED '+changed);
  } else if (mode === 'tidy-preview') {
    const base = await devtools(fixture);
    const targets = await (await fetch(`${base}/json/list`)).json();
    assert.ok(targets.some(t=>t.type==='page' && t.url.startsWith(fixture.origin)));
    const version=await (await fetch(`${base}/json/version`)).json();
    const root=await connectCDP(version.webSocketDebuggerUrl);
    for(const t of targets.filter(t=>t.type==='page' && t.url==='about:blank'))
      await root.send('Target.closeTarget',{targetId:t.id});
    root.close();
    console.log('SYNTHETIC_BLANK_TABS_CLOSED');
  } else if (mode === 'seed-archive') {
    const base = await devtools(fixture);
    const version = await (await fetch(`${base}/json/version`)).json();
    const root = await connectCDP(version.webSocketDebuggerUrl);
    for (let i=0;i<31;++i) {
      const url=fixture.origin + '/gamma?sequence=' + String(i).padStart(2,'0');
      const {targetId}=await root.send('Target.createTarget',{url,background:true});
      let ready=false;
      for(let n=0;n<40;++n) {
        const target=(await (await fetch(`${base}/json/list`)).json()).find(t=>t.id===targetId);
        if(target?.title==='Archive Gamma') {ready=true;break;}
        await new Promise(r=>setTimeout(r,100));
      }
      assert.ok(ready,'Synthetic page did not finish navigation');
      await root.send('Target.closeTarget',{targetId});
    }
    root.close();
    console.log('SEEDED_31_SYNTHETIC_ARCHIVE_ENTRIES');
  } else if (mode === 'start-slow') {
    fixture.slowBaseline = await readdir(fixture.downloads);
    await writeFile(receipt, JSON.stringify(fixture,null,2));
    const targets=await (await fetch(`${await devtools(fixture)}/json/list`)).json();
    const target=targets.find(t=>t.type==='page' && t.url.startsWith(fixture.origin));assert.ok(target);
    const page=await connectCDP(target.webSocketDebuggerUrl);
    await page.send('Page.navigate',{url:fixture.origin+'/download-slow'});page.close();
    console.log('SLOW_DOWNLOAD_STARTED');
  } else if (mode === 'expect-cancelled') {
    let remaining=[];
    for(let i=0;i<40;++i) {
      remaining=(await readdir(fixture.downloads)).filter(f=>!fixture.slowBaseline?.includes(f) && (f.includes('Slow Fixture') || f.endsWith('.crdownload')));
      if(!remaining.length) break;await new Promise(r=>setTimeout(r,250));
    }
    assert.deepEqual(remaining,[]);
    console.log('CANCELLED_DOWNLOAD_PARTIAL_FILE_CLEANUP_PASS');
  } else if (mode === 'downloads') {
    const targets = await (await fetch(`${await devtools(fixture)}/json/list`)).json();
    const page = await connectCDP(targets.find(t => t.type === 'page' && t.url.startsWith(fixture.origin)).webSocketDebuggerUrl);
    for (const path of ['/download-text', '/download-text', '/download-image']) {
      await page.send('Page.navigate', {url:fixture.origin + path});
      await new Promise(r => setTimeout(r, 700));
    }
    page.close();
    const expected = ['Quarterly Report.txt', 'Quarterly Report (1).txt', 'Crescent Grid.png'];
    for (let i=0;i<40;++i) {
      if (expected.every(f => files.includes(f))) break;
      await new Promise(r=>setTimeout(r,250));
      files = await readdir(fixture.downloads);
    }
    for (const file of expected) assert.ok(files.includes(file), JSON.stringify(files));
    for (const file of expected.slice(0,2))
      assert.equal(await readFile(resolve(fixture.downloads,file),'utf8'), 'Crescent Library synthetic file. Safe to delete.\n');
    assert.deepEqual(await readFile(resolve(fixture.downloads,expected[2])), awaitImage);
    console.log('DOWNLOAD_NAME_CONTENT_AND_COLLISION_PASS');
  } else if (mode === 'files') {
    console.log(JSON.stringify(await readdir(fixture.downloads)));
  } else if (mode === 'state') {
    console.log(JSON.stringify(await state(fixture), null, 1));
  } else if (mode === 'expect') {
    const expected = JSON.parse(process.argv[3] ?? '{}');
    const current = await state(fixture);
    if (expected.pages !== undefined) assert.equal(current.length, expected.pages, JSON.stringify(current));
    for (const path of expected.has ?? [])
      assert.ok(current.some(t => t.path === path), `missing ${path}: ${JSON.stringify(current)}`);
    if (expected.visible) {
      const visible = current.filter(t => t.visibility === 'visible').map(t => t.path ?? t.scheme).sort();
      assert.deepEqual(visible, [...expected.visible].sort(), JSON.stringify(current));
    }
    console.log('LIBRARY_TAB_STATE_PASS ' + JSON.stringify(expected));
  } else {
    assert.equal(mode, 'stop');
    const base = await devtools(fixture);
    const version = await (await fetch(`${base}/json/version`)).json();
    const root = await connectCDP(version.webSocketDebuggerUrl);
    try { await root.send('Browser.close'); } catch {}
    root.close();
  }
}
