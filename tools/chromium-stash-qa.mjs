// Synthetic, loopback-only fixture for the native Cua stash QA pass.
// This server never launches or controls a browser. UI actions belong to Cua.
import {createServer} from 'node:http';
import {renameSync, writeFileSync} from 'node:fs';
import {mkdtemp, mkdir, writeFile} from 'node:fs/promises';
import {resolve} from 'node:path';
import {randomUUID} from 'node:crypto';
import {tmpdir} from 'node:os';

const directory = await mkdtemp(resolve(tmpdir(), 'crescent-stash-qa-'));
const extension = resolve(directory, 'extension');
await mkdir(extension);
const token = randomUUID();
let telemetry = [];
// Every page fetched, so a smoke can tell a tab that was loaded from one that only exists.
const requests = [];
const server = createServer(async (request, response) => {
  const path = new URL(request.url, 'http://localhost').pathname;
  if (path === `/telemetry/${token}` && request.method === 'POST') {
    let body = '';
    request.on('data', data => { body += data; if (body.length > 32768) request.destroy(); });
    request.on('end', () => {
      try {
        const tabs = JSON.parse(body);
        telemetry.push({time: new Date().toISOString(), tabs});
        telemetry = telemetry.slice(-120);
        writeFile(resolve(directory, 'telemetry.json'), JSON.stringify(telemetry, null, 2));
      } catch {}
      response.writeHead(204).end();
    });
    return;
  }
  if (path === '/favicon.ico') { response.writeHead(204).end(); return; }
  requests.push({time: new Date().toISOString(), path});
  // Renamed into place, so a reader never sees half a list (which would look like no fetch).
  writeFileSync(resolve(directory, 'requests.tmp'), JSON.stringify(requests.slice(-200), null, 2));
  renameSync(resolve(directory, 'requests.tmp'), resolve(directory, 'requests.json'));
  const labels = {'/saved': 'Saved starting page', '/away': 'Navigated page', '/companion': 'Companion tab', '/repinned': 'New saved page'};
  const title = labels[path] || 'Crescent stash QA';
  response.writeHead(200, {'content-type':'text/html; charset=utf-8', 'cache-control':'no-store'});
  response.end(`<!doctype html><meta charset="utf-8"><title>${title}</title>
<style>body{font:20px system-ui;background:#eee9fc;color:#282339;margin:60px;max-width:780px}h1{font-size:40px}a{display:block;background:#fff;padding:18px;margin:14px 0;border-radius:12px;color:#49309b}small{color:#675a84}</style>
<small>CRESCENT · SYNTHETIC QA</small><h1>${title}</h1>
<p id="extension">Waiting for fixture extension…</p>
<a href="/away">Navigate away from saved page</a>
<a href="/repinned">Open a new page to pin</a>
<a href="/saved">Return to original starting page</a>
<p>Cmd+D pins/unpins. Cmd+W unloads a single pin. Click its sidebar item to reopen the saved URL.</p>`);
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;
await writeFile(resolve(extension, 'manifest.json'), JSON.stringify({
  manifest_version:3, name:'Crescent stash QA observer',version:'0.0.1',
  permissions:['tabs'],host_permissions:[`${origin}/*`],
  background:{service_worker:'worker.js'},
  content_scripts:[{matches:[`${origin}/*`],js:['content.js']}],
}));
await writeFile(resolve(extension, 'content.js'), `document.getElementById('extension').textContent='Fixture extension active';`);
await writeFile(resolve(extension, 'worker.js'), `
async function report(){
 const tabs=(await chrome.tabs.query({})).map(t=>({id:t.id,windowId:t.windowId,index:t.index,url:t.url,title:t.title,pinned:t.pinned,active:t.active,discarded:t.discarded,status:t.status,splitViewId:t.splitViewId}));
 try{await fetch(${JSON.stringify(origin+'/telemetry/'+token)},{method:'POST',body:JSON.stringify(tabs)});}catch{}
}
chrome.tabs.onUpdated.addListener(report);chrome.tabs.onActivated.addListener(report);
chrome.tabs.onRemoved.addListener(report);setInterval(report,500);report();
`);
const fixture = {directory, extension, profile:resolve(directory,'profile'),origin,urls:[origin+'/saved',origin+'/companion']};
await writeFile('build/crescent-stash-qa-fixture.json',JSON.stringify(fixture,null,2)+'\n');
console.log(JSON.stringify(fixture,null,2));
for (const signal of ['SIGINT','SIGTERM']) process.on(signal, () => {server.closeAllConnections();server.close(()=>process.exit(0));});
