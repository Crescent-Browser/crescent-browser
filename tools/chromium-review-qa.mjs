// Synthetic fixture for native Cua lifecycle regression checks. Never attaches
// to a personal Profile. The loopback bridge only controls its loaded extension.
import {createServer} from 'node:http';
import {randomUUID} from 'node:crypto';
import {mkdir, mkdtemp, readFile, writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {resolve} from 'node:path';

const receipt = 'build/crescent-review-qa-fixture.json';
if (process.argv[2] === 'call') {
  const fixture = JSON.parse(await readFile(receipt, 'utf8'));
  const response = await fetch(fixture.origin + '/control/' + fixture.token, {
    method: 'POST', body: JSON.stringify({method: process.argv[3], args: JSON.parse(process.argv[4] || '[]')}),
    signal: AbortSignal.timeout(15000),
  });
  const result = await response.json();
  console.log(JSON.stringify(result, null, 2));
  if (!result.ok) process.exitCode = 1;
} else {
  const directory = await mkdtemp(resolve(tmpdir(), 'crescent-review-qa-'));
  const extension = resolve(directory, 'extension');
  const profile = resolve(directory, 'profile');
  await mkdir(extension);
  await mkdir(resolve(profile, 'Default'), {recursive: true});
  const home = randomUUID(), work = randomUUID(), folder = randomUUID();
  await writeFile(resolve(profile, 'Default/Preferences'), JSON.stringify({
    crescent: {
      workspace_registry: {version: 1, spaces: [{id: home, name: 'Home'}, {id: work, name: 'Work'}]},
      sidebar_folders: {version: 1, folders: [{id: folder, name: 'QA folder', space_id: home, parent_id: ''}]},
    },
  }));
  const token = randomUUID();
  const queue = [], pending = new Map();
  const server = createServer(async (request, response) => {
    const path = new URL(request.url, 'http://localhost').pathname;
    if (path === '/poll/' + token) {
      response.writeHead(200, {'content-type': 'application/json', 'cache-control': 'no-store'});
      response.end(JSON.stringify(queue.splice(0)));
      return;
    }
    if (request.method === 'POST' && (path === '/control/' + token || path === '/result/' + token)) {
      let body = '';
      for await (const chunk of request) {
        body += chunk;
        if (body.length > 65536) { response.writeHead(413).end(); return; }
      }
      try {
        const value = JSON.parse(body);
        if (path === '/result/' + token) {
          pending.get(value.id)?.(value);
          response.writeHead(204).end();
        } else {
          const id = randomUUID();
          const timer = setTimeout(() => {
            pending.delete(id);
            response.writeHead(504).end(JSON.stringify({ok: false, error: 'Fixture command timed out'}));
          }, 12000);
          pending.set(id, result => {
            clearTimeout(timer); pending.delete(id);
            response.writeHead(200, {'content-type': 'application/json'}).end(JSON.stringify(result));
          });
          queue.push({...value, id});
        }
      } catch { response.writeHead(400).end(); }
      return;
    }
    if (path === '/favicon.ico') { response.writeHead(204).end(); return; }
    const title = path.slice(1).replaceAll('-', ' ') || 'Crescent review QA';
    response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'});
    response.end(`<!doctype html><meta charset="utf-8"><title>${title.replaceAll('<', '&lt;')}</title>
      <style>body{font:22px system-ui;margin:60px;background:#eee9fc;color:#282339}</style>
      <h1>${title.replaceAll('<', '&lt;')}</h1><p>Synthetic Crescent lifecycle regression fixture.</p>`);
  });
  await new Promise(r => server.listen(0, '127.0.0.1', r));
  const origin = 'http://127.0.0.1:' + server.address().port;
  await writeFile(resolve(extension, 'manifest.json'), JSON.stringify({
    manifest_version: 3, name: 'Crescent lifecycle QA fixture', version: '0.0.1',
    permissions: ['tabs', 'tabGroups'], host_permissions: [origin + '/*'],
    background: {service_worker: 'worker.js'},
    content_scripts: [{matches: [origin + '/*'], js: ['heartbeat.js']}],
  }));
  await writeFile(resolve(extension, 'heartbeat.js'), `
setInterval(() => chrome.runtime.sendMessage({qaHeartbeat:true}).catch(() => {}), 1000);
`);
  await writeFile(resolve(extension, 'worker.js'), `
const origin = ${JSON.stringify(origin)}, token = ${JSON.stringify(token)};
const allowed = new Set(['tabs.query','tabs.get','tabs.create','tabs.update','tabs.move',
  'tabs.remove','tabs.discard','tabs.group','tabs.ungroup','tabs.createSplit','tabs.unsplit',
  'tabGroups.update','tabGroups.query','windows.create','windows.remove']);
let busy = false;
async function poll() {
  if (busy) return;
  busy = true;
  try {
    // The synthetic page heartbeat wakes this worker between native actions;
    // keep extension activity running while commands are being processed.
    await chrome.runtime.getPlatformInfo();
    const commands = await (await fetch(origin + '/poll/' + token)).json();
    for (const command of commands) {
      let result;
      try {
        if (!allowed.has(command.method)) throw new Error('Unsupported fixture operation');
        const [api, method] = command.method.split('.');
        result = {id: command.id, ok: true, value: await chrome[api][method](...command.args)};
      } catch (error) { result = {id: command.id, ok: false, error: String(error)}; }
      await fetch(origin + '/result/' + token, {method: 'POST', body: JSON.stringify(result)});
    }
  } catch {} finally { busy = false; }
}
chrome.runtime.onMessage.addListener(() => { poll(); });
setInterval(poll, 200); poll();
`);
  await mkdir('build', {recursive: true});
  const fixture = {directory, extension, profile, origin, token, home, work, folder};
  await writeFile(receipt, JSON.stringify(fixture, null, 2) + '\n');
  console.log(JSON.stringify({...fixture, token: '[local fixture token]'}, null, 2));
  for (const signal of ['SIGINT', 'SIGTERM']) process.on(signal, () => {
    server.closeAllConnections(); server.close(() => process.exit(0));
  });
}
