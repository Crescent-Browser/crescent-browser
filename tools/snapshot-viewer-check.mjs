#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// The snapshot viewer against hostile files (docs/page-snapshots.md section 5), in the desktop build, headless. A snapshot file is planted in a fresh
// Profile's "Crescent Snapshots/" folder that tries everything a page might: scripts (inline, external, in attributes, javascript: links), remote
// pictures, styles, fonts, frames, a meta refresh, a base address, a form. The viewer must show it with none of that running or loading: a local
// server that the file points at must see no request, and the frame's own window must show no sign that script ran.
// Also: a file that isn't a snapshot, a newer major version and a missing file get the viewer's own message, not the file.
//
//   node tools/snapshot-viewer-check.mjs [--browser <binary>]
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';

const root = path.resolve(path.dirname(new URL(import.meta.url).pathname), '..');
const args = process.argv.slice(2);
const browser = (() => {
  const i = args.indexOf('--browser');
  return i >= 0 ? args[i + 1] : path.join(root, '.cache/chromium/src/out/Crescent/Crescent Browser.app/Contents/MacOS/Crescent Browser');
})();

let checks = 0;
let failures = 0;
const check = (ok, what) => {
  checks++;
  if (!ok) {
    failures++;
    console.error(`  FAILED: ${what}`);
  }
};

const ids = { refresh: 'f'.repeat(32), hostile: 'a'.repeat(32), plain: 'b'.repeat(32), newer: 'c'.repeat(32), notSnapshot: 'd'.repeat(32), missing: 'e'.repeat(32) };

function head(title, version = '1.0') {
  return `<!doctype html>\n<html lang="en">\n<head>\n<meta charset="utf-8">\n<meta http-equiv="Content-Security-Policy" content="default-src 'none'; img-src data:; style-src 'unsafe-inline'; base-uri 'none'; form-action 'none'">\n` +
    `<meta name="crescent-snapshot" content="${version}">\n<meta name="crescent-source" content="https://example.com/live">\n<meta name="crescent-captured" content="2026-11-26T10:00:00Z">\n` +
    `<meta name="crescent-mode" content="page">\n<meta name="crescent-site" content="Example">\n<title>${title}</title>\n`;
}

function hostile(port) {
  const at = `http://127.0.0.1:${port}`;
  // The file's own policy is left out on purpose: the viewer's must hold by itself.
  return head('Hostile snapshot').replace(/<meta http-equiv[^>]*>\n/, '') +
    `<base href="${at}/base/">\n` +
    `<link rel="stylesheet" href="${at}/style.css">\n<link rel="preload" as="image" href="${at}/preload.png">\n<link rel="prefetch" href="${at}/prefetch">\n` +
    `<style>@import url(${at}/import.css); @font-face { font-family: X; src: url(${at}/font.woff2); } body { background: url(${at}/bg.png); font-family: X; }</style>\n` +
    `<script>window.__ran = 1; document.title = 'script ran'; fetch('${at}/fetch');</script>\n<script src="${at}/script.js"></script>\n</head>\n` +
    `<body onload="window.__ran = 2; document.title = 'onload ran'">\n<h1>Hostile</h1>\n<p>Text that stays.</p>\n` +
    `<img src="${at}/img.png" onerror="window.__ran = 3; document.title = 'onerror ran'">\n<img srcset="${at}/srcset.png 1x">\n<picture><source srcset="${at}/source.png"><img alt="p"></picture>\n` +
    `<iframe src="${at}/frame"></iframe>\n<object data="${at}/object"></object>\n<embed src="${at}/embed">\n<video src="${at}/video.mp4" autoplay></video>\n<audio src="${at}/audio.mp3" autoplay></audio>\n` +
    `<svg><image href="${at}/svgimage.png"/><script>window.__ran = 4</script></svg>\n<math><mi xlink:href="${at}/math">x</mi></math>\n` +
    `<form action="${at}/form" method="post"><input name="a" value="b" autofocus onfocus="window.__ran = 5"></form>\n` +
    `<a id="js" href="javascript:window.__ran = 6">js</a>\n<div style="background: url(${at}/inline.png)">styled</div>\n` +
    `<template><img src="${at}/template.png"></template>\n</body>\n</html>\n`;
}

class Page {
  constructor(ws) {
    this.ws = ws;
    this.id = 0;
    this.pending = new Map();
    this.listeners = [];
    ws.addEventListener('message', (e) => {
      const msg = JSON.parse(e.data);
      if (msg.id && this.pending.has(msg.id)) {
        const { resolve, reject } = this.pending.get(msg.id);
        this.pending.delete(msg.id);
        if (msg.error) reject(new Error(JSON.stringify(msg.error)));
        else resolve(msg.result);
      } else if (msg.method) {
        for (const l of this.listeners) l(msg);
      }
    });
  }
  send(method, params = {}) {
    const id = ++this.id;
    this.ws.send(JSON.stringify({ id, method, params }));
    return new Promise((resolve, reject) => this.pending.set(id, { resolve, reject }));
  }
  on(listener) {
    this.listeners.push(listener);
  }
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function main() {
  if (!fs.existsSync(browser)) {
    console.error(`No browser at ${browser}`);
    process.exit(2);
  }
  const hits = [];
  const server = http.createServer((req, res) => {
    hits.push(req.url);
    res.writeHead(200, { 'content-type': 'text/plain' });
    res.end('x');
  });
  await new Promise((r) => server.listen(0, '127.0.0.1', r));
  const port = server.address().port;

  const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'crescent-viewer-'));
  const folder = path.join(profile, 'Default', 'Crescent Snapshots');
  fs.mkdirSync(folder, { recursive: true });
  fs.writeFileSync(path.join(folder, `${ids.hostile}.html`), hostile(port));
  // A refresh to the network: the viewer's policy blocks the frame's navigation before any request.
  fs.writeFileSync(path.join(folder, `${ids.refresh}.html`), head('Refreshing').replace(/<meta http-equiv[^>]*>\n/, '') +
    `<meta http-equiv="refresh" content="0; url=http://127.0.0.1:${port}/refresh">\n</head>\n<body><p>Stay.</p></body></html>\n`);
  fs.writeFileSync(path.join(folder, `${ids.plain}.html`), head('Plain snapshot') + '</head>\n<body><h1>Plain</h1><p>Hello.</p></body></html>\n');
  fs.writeFileSync(path.join(folder, `${ids.newer}.html`), head('From the future', '2.0') + '</head>\n<body><p>New format.</p></body></html>\n');
  fs.writeFileSync(path.join(folder, `${ids.notSnapshot}.html`), '<!doctype html><html><head><title>Not one</title></head><body><script>window.__ran=1</script></body></html>');

  const child = spawn(browser, ['--headless=new', `--user-data-dir=${profile}`, '--use-mock-keychain', '--no-first-run', '--no-default-browser-check',
    '--disable-background-networking', '--remote-debugging-port=0', 'about:blank'], { stdio: 'ignore' });
  try {
    const portFile = path.join(profile, 'DevToolsActivePort');
    for (let i = 0; i < 100 && !fs.existsSync(portFile); i++) await sleep(200);
    const devtools = fs.readFileSync(portFile, 'utf8').split('\n')[0];
    const target = await (await fetch(`http://127.0.0.1:${devtools}/json/new?about:blank`, { method: 'PUT' })).json();
    const ws = new WebSocket(target.webSocketDebuggerUrl);
    await new Promise((resolve, reject) => {
      ws.addEventListener('open', resolve);
      ws.addEventListener('error', reject);
    });
    const page = new Page(ws);
    await page.send('Page.enable');
    await page.send('Runtime.enable');
    const contexts = new Map();  // frameId -> contextId
    page.on((msg) => {
      if (msg.method === 'Runtime.executionContextCreated') {
        const c = msg.params.context;
        if (c.auxData && c.auxData.isDefault) contexts.set(c.auxData.frameId, c.id);
      }
    });

    // The copy's frame is out of process (chrome-untrusted is its own site): DevTools lists it as a target of its own.
    let frameSocket = null;
    const open = async (id) => {
      contexts.clear();
      if (frameSocket) {
        frameSocket.ws.close();
        frameSocket = null;
      }
      await page.send('Page.navigate', { url: `chrome://crescent-snapshot-viewer/${id}` });
      await sleep(2500);
      const tree = await page.send('Page.getFrameTree');
      const main = tree.frameTree.frame;
      const targets = await (await fetch(`http://127.0.0.1:${devtools}/json/list`)).json();
      const frame = targets.find((t) => t.type === 'iframe' && t.url.startsWith('chrome-untrusted://crescent-snapshot/'));
      let child = null;
      if (frame) {
        const ws = new WebSocket(frame.webSocketDebuggerUrl);
        await new Promise((resolve, reject) => {
          ws.addEventListener('open', resolve);
          ws.addEventListener('error', reject);
        });
        frameSocket = new Page(ws);
        child = { id: 'frame', url: frame.url };
      }
      const evalIn = async (frameId, expression) => {
        if (frameId === 'frame') {
          const r = await frameSocket.send('Runtime.evaluate', { expression, returnByValue: true });
          return r.result.value;
        }
        const contextId = contexts.get(frameId);
        if (!contextId) return undefined;
        const r = await page.send('Runtime.evaluate', { expression, contextId, returnByValue: true });
        return r.result.value;
      };
      return { main, child, evalIn };
    };

    // The hostile file: shown, inert, silent.
    console.log('hostile file');
    let v = await open(ids.hostile);
    check(v.main.url.startsWith('chrome://crescent-snapshot-viewer/'), `the viewer loads (${v.main.url})`);
    check(v.child && v.child.url === `chrome-untrusted://crescent-snapshot/${ids.hostile}`, `the copy is framed from chrome-untrusted (${v.child && v.child.url})`);
    check((await v.evalIn(v.main.id, 'document.title')) === 'Hostile snapshot', 'the tab title is the snapshot\'s');
    check((await v.evalIn(v.main.id, 'document.getElementById("where").textContent')).includes('Example'), 'the bar names the site');
    if (v.child) {
      check((await v.evalIn(v.child.id, 'document.body && document.body.innerText.includes("Text that stays")')) === true, 'the copy\'s text is shown');
      check((await v.evalIn(v.child.id, 'String(window.__ran)')) === 'undefined', 'no script ran in the copy');
      check((await v.evalIn(v.child.id, 'document.title')) === 'Hostile snapshot', 'the copy\'s title is untouched');
      check((await v.evalIn(v.child.id, 'window.origin')) === 'null', 'the copy has an opaque origin (sandboxed)');
      await v.evalIn(v.child.id, 'document.getElementById("js").click()');
      await sleep(300);
      check((await v.evalIn(v.child.id, 'String(window.__ran)')) === 'undefined', 'a javascript: link does nothing');
    }
    await sleep(1500);
    check(hits.length === 0, `nothing was requested from the network (${hits.join(', ')})`);

    // A refresh goes nowhere.
    console.log('refresh');
    v = await open(ids.refresh);
    await sleep(1500);
    check(hits.length === 0, `a refresh requests nothing (${hits.join(', ')})`);
    check((await v.evalIn(v.main.id, 'location.href')) === `chrome://crescent-snapshot-viewer/${ids.refresh}`, 'the viewer stays');

    // A plain snapshot.
    console.log('plain file');
    v = await open(ids.plain);
    check(v.child && (await v.evalIn(v.child.id, 'document.body.innerText')).includes('Hello.'), 'a plain snapshot shows');
    check((await v.evalIn(v.main.id, 'document.getElementById("message").hidden')) === true, 'no message over it');

    // What the viewer shows instead of a file.
    for (const [name, id, wanted] of [
      ['newer version', ids.newer, 'needs a newer Crescent'],
      ['not a snapshot', ids.notSnapshot, "can't be shown"],
      ['missing file', ids.missing, "isn't on this computer any more"],
      ['not an id', 'nope', "isn't on this computer any more"],
    ]) {
      console.log(name);
      v = await open(id);
      check(!v.child, `${name}: no frame`);
      check((await v.evalIn(v.main.id, 'document.getElementById("message-title").textContent')).includes(wanted), `${name}: says "${wanted}"`);
    }

    // The file host serves only snapshots, and only to the viewer.
    console.log('file host');
    await page.send('Page.navigate', { url: `chrome-untrusted://crescent-snapshot/${ids.notSnapshot}` });
    await sleep(1200);
    const direct = await page.send('Runtime.evaluate', { expression: 'document.documentElement.outerHTML', returnByValue: true });
    check(!String(direct.result.value).includes('__ran'), 'a file that is not a snapshot is never served');
    check(hits.length === 0, `still nothing requested (${hits.join(', ')})`);
  } finally {
    child.kill();
    server.close();
    setTimeout(() => fs.rmSync(profile, { recursive: true, force: true }), 500);
  }
  if (failures) {
    console.error(`SNAPSHOT_VIEWER_FAIL: ${failures} of ${checks} checks failed`);
    process.exit(1);
  }
  console.log(`SNAPSHOT_VIEWER_PASS\n${checks} checks, 0 failures`);
  process.exit(0);
}

main().catch((e) => {
  console.error(e);
  process.exit(1);
});
