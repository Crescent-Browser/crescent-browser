// Copyright 2026 Crescent Authors. MIT License.
// A tiny client for a test browser's loopback debugging port: run JavaScript in the Welcome page, or take a screenshot of it.
//
//   node tools/two-mac-qa/cdp.mjs <port> eval '<expression>'
//   node tools/two-mac-qa/cdp.mjs <port> shot <out.png>
//   node tools/two-mac-qa/cdp.mjs <port> state        # the step, its title, its message and the Hub buttons (see state.js)
//   node tools/two-mac-qa/cdp.mjs <port> targets      # every page the browser has: type and address (find which one is the Welcome window)
//
// Welcome (chrome://crescent-welcome/) is the browser's own setup WINDOW (the ProfilePicker's first-run window). It shows up here as an ordinary
// "page" target whose address is exactly chrome://crescent-welcome/, and that is the one this script talks to. This script NEVER opens Welcome:
// it has no way to create a target, and it refuses an `eval` that would navigate or open the Welcome address. Opened as a tab of a browser window,
// Welcome is moved out by the app (and the person would see setup next to a half-made browser). To bring Welcome back on a test Profile, quit it,
// set Local State crescent.first_run_pending=true and browser.first_run_finished=false, and relaunch (see docs/qa/two-mac-hub-setup.md).
//
// The port is the one given to the browser as --remote-debugging-port (launch.sh). Only 127.0.0.1 is ever contacted. Settings is native
// and is not a page: this cannot see or drive it (use an accessibility tool). Exit status 2 means there was no page to talk to.
import {readFileSync, writeFileSync} from 'node:fs';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';

const [, , portArg, command, argument] = process.argv;
const port = Number(portArg);
if (!Number.isInteger(port) || port < 1024 || port > 65535 || !['eval', 'shot', 'state', 'targets'].includes(command) || (['eval', 'shot'].includes(command) && !argument)) {
  console.error("usage: cdp.mjs <port> eval '<expression>' | shot <out.png> | state | targets");
  process.exit(64);
}
// Never open Welcome from here: not by createTarget (this script has none) and not by sending a page there.
if (command === 'eval' && /crescent-welcome/.test(argument) && /(location|window\.open|\.href\s*=|assign\(|replace\(|navigate|createTarget)/i.test(argument)) {
  console.error('refused: this script never opens chrome://crescent-welcome/ (it is a window, not a tab). See the note at the top of cdp.mjs.');
  process.exit(65);
}
const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
if (command === 'targets') {
  for (const t of list) console.log(t.type + ' ' + t.url.slice(0, 100));
  process.exit(0);
}
// Welcome's own window, and only it, for state and eval. A picture (shot) may also take the browser's first page.
const isWelcomeWindow = t => t.type === 'page' && /^chrome:\/\/crescent-welcome\/?($|[?#])/.test(t.url);
const welcome = list.find(isWelcomeWindow);
const target = welcome || (command === 'shot' ? list.find(t => t.type === 'page') : undefined);
if (!target) {
  console.log('NO_WELCOME_WINDOW ' + JSON.stringify(list.filter(t => t.type === 'page').map(t => t.url)));
  process.exit(2);
}
const socket = new WebSocket(target.webSocketDebuggerUrl);
await new Promise(resolve => { socket.onopen = resolve; });
let last = 0;
const waiting = new Map();
socket.onmessage = message => {
  const data = JSON.parse(message.data);
  waiting.get(data.id)?.(data);
};
const call = (method, params = {}) => new Promise(resolve => {
  const id = ++last;
  waiting.set(id, resolve);
  socket.send(JSON.stringify({id, method, params}));
});
const evaluate = async expression => {
  const reply = await call('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true, userGesture: true});
  return reply.result?.exceptionDetails ? reply.result.exceptionDetails.exception?.description : reply.result?.result?.value;
};
if (command === 'eval') {
  console.log(JSON.stringify(await evaluate(argument)));
} else if (command === 'state') {
  console.log(JSON.stringify(await evaluate(readFileSync(join(dirname(fileURLToPath(import.meta.url)), 'state.js'), 'utf8'))));
} else {
  const reply = await call('Page.captureScreenshot', {format: 'png'});
  writeFileSync(argument, Buffer.from(reply.result.data, 'base64'));
  console.log(`saved ${argument} from ${target.url}`);
}
socket.close();
process.exit(0);
