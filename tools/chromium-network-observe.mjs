// Observe what a Crescent build contacts by itself (port plan PR 7, step 1).
// Launches the given browser on a new synthetic Profile with a mock keychain,
// leaves it idle on about:blank for N seconds, then reads its NetLog and prints
// counts per host, path prefix and traffic annotation. No user data is read;
// nothing but counts and Chromium's own annotation ids are printed.
//
//   node tools/chromium-network-observe.mjs <browser binary> [idle seconds] [--json out.json]
import {mkdtemp, readFile, writeFile, rm} from 'node:fs/promises';
import {spawn} from 'node:child_process';
import {tmpdir} from 'node:os';
import {join, resolve} from 'node:path';
import {findTestBrowser} from './chromium-test-process.mjs';

const args = process.argv.slice(2);
const jsonIndex = args.indexOf('--json');
const jsonOut = jsonIndex >= 0 ? args.splice(jsonIndex, 2)[1] : null;
const app = await findTestBrowser(args[0]);
const idleSeconds = Number(args[1] || 60);
if (!(idleSeconds > 0 && idleSeconds <= 1800)) throw new Error('Idle seconds must be 1–1800');

// Chromium's annotation hash (net/traffic_annotation/network_traffic_annotation.h).
function annotationHash(id) {
  let value = id.charCodeAt(0);
  for (let i = 1; i < id.length; ++i) value = (value * 31 + id.charCodeAt(i)) % 138003713;
  return value;
}
const annotationsXml = resolve('.cache/chromium/src/tools/traffic_annotation/summary/annotations.xml');
const annotationIds = new Map();
for (const match of (await readFile(annotationsXml, 'utf8')).matchAll(/<item id="([^"]+)"/g))
  annotationIds.set(annotationHash(match[1]), match[1]);

const root = await mkdtemp(join(tmpdir(), 'crescent-network-observe-'));
const data = join(root, 'profile');
const netlog = join(root, 'netlog.json');
const child = spawn(app, [`--user-data-dir=${data}`, '--use-mock-keychain', '--no-first-run',
  '--no-default-browser-check', '--disable-features=SystemNotifications', `--log-net-log=${netlog}`,
  '--net-log-capture-mode=Default', '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1',
  'about:blank'], {detached: true, stdio: 'ignore'});
let devtools;
for (let i = 0; i < 150 && !devtools; i++) {
  await new Promise(r => setTimeout(r, 200));
  try { devtools = (await readFile(join(data, 'DevToolsActivePort'), 'utf8')).trim().split('\n'); } catch {}
}
if (!devtools) throw new Error('Browser did not start');
await new Promise(r => setTimeout(r, idleSeconds * 1000));
const socket = new WebSocket(`ws://127.0.0.1:${devtools[0]}${devtools[1]}`);
await new Promise(r => { socket.addEventListener('open', r); socket.addEventListener('error', r); });
try { socket.send(JSON.stringify({id: 1, method: 'Browser.close'})); } catch {}
await new Promise(r => setTimeout(r, 5000));
try { process.kill(-child.pid, 'SIGKILL'); } catch {}

const text = await readFile(netlog, 'utf8');
const requests = {};
for (const match of text.matchAll(/"url":"(https?:\/\/[^"]+)"/g)) {
  let url;
  try { url = new URL(match[1]); } catch { continue; }
  const key = url.host + '/' + url.pathname.split('/').filter(Boolean).slice(0, 2).join('/');
  requests[key] = (requests[key] || 0) + 1;
}
const annotations = {};
for (const match of text.matchAll(/"traffic_annotation":(\d+)/g)) {
  const id = annotationIds.get(Number(match[1])) || `unknown:${match[1]}`;
  annotations[id] = (annotations[id] || 0) + 1;
}
// ERR_BLOCKED_BY_CLIENT (-20) is what the Crescent request policy returns.
const blockedRequests = (text.match(/"net_error":-20\b/g) || []).length;
const sorted = object => Object.fromEntries(Object.entries(object).sort((a, b) => b[1] - a[1]));
const result = {idleSeconds, requests: sorted(requests), annotations: sorted(annotations), blockedRequests,
  scope: 'Fresh synthetic Profile, idle on about:blank; NetLog Default capture mode; counts only.'};
await rm(root, {recursive: true, force: true});
if (jsonOut) await writeFile(jsonOut, JSON.stringify(result, null, 2) + '\n');
console.log(JSON.stringify(result, null, 2));
