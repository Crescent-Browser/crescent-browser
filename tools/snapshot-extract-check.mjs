#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Runs the snapshot extractor (native/core/snapshot/extract.js) on the test pages in tests/snapshot-pages, in the desktop build, headless, in an isolated
// world as the browser will, and checks what it returns: refusals, blocks, pictures, screenshots, notes, strict JSON for the writer, and that the writer
// (crescent_snapshot_cli, from the CMake build) accepts it.
//
//   node tools/snapshot-extract-check.mjs [--browser <binary>] [--cli <crescent_snapshot_cli>] [--keep <dir>] [--only <page>]
//   node tools/snapshot-extract-check.mjs --url <address> [--mode page|reader] [--keep <dir>]   (any page: prints what was read, checks nothing)
//
// The pages are served from 127.0.0.1 (the writer takes http and https pages only), with /img/<w>x<h>.png drawn on request.
import { spawn } from 'node:child_process';
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';

const root = path.resolve(path.dirname(new URL(import.meta.url).pathname), '..');
const args = process.argv.slice(2);
const arg = (name, fallback) => {
  const i = args.indexOf(name);
  return i >= 0 ? args[i + 1] : fallback;
};
const browser = arg('--browser', path.join(root, '.cache/chromium/src/out/Crescent/Crescent Browser.app/Contents/MacOS/Crescent Browser'));
const cli = arg('--cli', path.join(root, 'build/snapcore/native/core/snapshot/crescent_snapshot_cli'));
const keep = arg('--keep', '');
const only = arg('--only', '');
const single = arg('--url', '');
const singleMode = arg('--mode', 'page');
const pages = path.join(root, 'tests/snapshot-pages');
const extractor = fs.readFileSync(path.join(root, 'native/core/snapshot/extract.js'), 'utf8');

let checks = 0;
let failures = 0;
const check = (ok, what) => {
  checks++;
  if (!ok) {
    failures++;
    console.error(`  FAILED: ${what}`);
  }
  return ok;
};

// ---- A PNG of any size ----
function png(w, h) {
  const crc = (buf) => {
    let c = ~0;
    for (const b of buf) {
      c ^= b;
      for (let k = 0; k < 8; k++) c = (c >>> 1) ^ (0xedb88320 & -(c & 1));
    }
    return ~c >>> 0;
  };
  const chunk = (type, data) => {
    const len = Buffer.alloc(4);
    len.writeUInt32BE(data.length);
    const body = Buffer.concat([Buffer.from(type), data]);
    const sum = Buffer.alloc(4);
    sum.writeUInt32BE(crc(body));
    return Buffer.concat([len, body, sum]);
  };
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(w, 0);
  ihdr.writeUInt32BE(h, 4);
  ihdr[8] = 8;
  ihdr[9] = 2;
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const o = y * (w * 3 + 1) + 1 + x * 3;
      raw[o] = (x * 255) / w;
      raw[o + 1] = (y * 255) / h;
      raw[o + 2] = 160;
    }
  }
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}

function serve() {
  const server = http.createServer((req, res) => {
    const url = new URL(req.url, 'http://x');
    if (url.pathname === '/hang.png') return;  // a picture that never arrives
    const m = /^\/img\/(\d+)x(\d+)(?:-[^/]*)?\.png$/.exec(url.pathname);
    if (m) {
      res.writeHead(200, { 'content-type': 'image/png' });
      return res.end(png(Math.min(+m[1], 8000), Math.min(+m[2], 8000)));  // up to 8000 a side: the picture-page limit is 50 megapixels
    }
    const file = path.join(pages, path.basename(url.pathname));
    if (url.pathname.endsWith('.html') && fs.existsSync(file)) {
      res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
      return res.end(fs.readFileSync(file));
    }
    res.writeHead(404);
    res.end();
  });
  return new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve(server)));
}

// ---- DevTools ----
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
  once(method, timeout = 20000) {
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(new Error('timeout waiting for ' + method)), timeout);
      const l = (msg) => {
        if (msg.method === method) {
          this.listeners = this.listeners.filter((x) => x !== l);
          clearTimeout(timer);
          resolve(msg.params);
        }
      };
      this.listeners.push(l);
    });
  }
}

async function launch() {
  const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'crescent-extract-'));
  const child = spawn(browser, ['--headless=new', `--user-data-dir=${profile}`, '--use-mock-keychain', '--no-first-run', '--no-default-browser-check',
    '--disable-background-networking', '--remote-debugging-port=0', 'about:blank'], { stdio: 'ignore' });
  const portFile = path.join(profile, 'DevToolsActivePort');
  for (let i = 0; i < 100 && !fs.existsSync(portFile); i++) await new Promise((r) => setTimeout(r, 200));
  const port = fs.readFileSync(portFile, 'utf8').split('\n')[0];
  const target = await (await fetch(`http://127.0.0.1:${port}/json/new?about:blank`, { method: 'PUT' })).json();
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((resolve, reject) => {
    ws.addEventListener('open', resolve);
    ws.addEventListener('error', reject);
  });
  return { child, profile, page: new Page(ws) };
}

async function extract(page, url, mode) {
  const load = page.once('Page.loadEventFired', 30000).catch(() => null);  // a page still loading is read anyway: the extractor waits for it
  const nav = await page.send('Page.navigate', { url });
  await load;
  const world = await page.send('Page.createIsolatedWorld', { frameId: nav.frameId, worldName: 'crescent-snapshot' });
  const ready = await page.send('Runtime.evaluate', { expression: extractor, contextId: world.executionContextId, returnByValue: true });
  check(ready.result.value === 'ready', `${url}: the extractor loads (${JSON.stringify(ready.exceptionDetails || ready.result)})`);
  const pre = await page.send('Runtime.evaluate', { expression: '__crescentSnapshot.precheck()', contextId: world.executionContextId, returnByValue: true });
  // start() and poll(), as the desktop calls it (its isolated-world call can't wait for a promise)
  const started = await page.send('Runtime.evaluate', {
    expression: `__crescentSnapshot.start({mode: ${JSON.stringify(mode)}})`, contextId: world.executionContextId, returnByValue: true,
  });
  if (started.exceptionDetails) throw new Error(JSON.stringify(started.exceptionDetails));
  let run = null;
  for (let i = 0; i < 300; i++) {
    run = await page.send('Runtime.evaluate', { expression: '__crescentSnapshot.poll()', contextId: world.executionContextId, returnByValue: true });
    if (run.result.value !== null) break;
    await new Promise((r) => setTimeout(r, 100));
  }
  check(run.result.value !== null, `${url}: finished within 30 s`);
  // the page's own world never sees the extractor
  const leak = await page.send('Runtime.evaluate', { expression: 'typeof globalThis.__crescentSnapshot', returnByValue: true });
  check(leak.result.value === 'undefined', `${url}: the page can't see the extractor`);
  // what hideFixed hides, as the desktop calls it before its screenshots, and that it puts it back
  const hidden = await page.send('Runtime.evaluate', {
    expression: `(() => { __crescentSnapshot.hideFixed(true); const v = (id) => { const el = document.getElementById(id); return el ? getComputedStyle(el).visibility : ''; };
      const out = { cornerVisible: v('corner'), barVisible: v('bar'), chartVisible: v('chart'), railVisible: v('rail') }; __crescentSnapshot.hideFixed(false);
      out.barAfter = v('bar'); out.chartAfter = v('chart'); out.railAfter = v('rail'); return JSON.stringify(out); })()`,
    contextId: world.executionContextId, returnByValue: true });
  const state = JSON.parse(hidden.result.value);
  if (state.barAfter) check(state.barAfter === 'visible', `${url}: hideFixed(false) shows the page's layers again`);
  if (state.railAfter) check(state.railAfter === 'visible' && state.chartAfter === 'visible', `${url}: and the rail and its chart`);
  return { pre: JSON.parse(pre.result.value), raw: run.result.value, page: state };
}

// ---- What the writer's strict parser needs ----
function strict(value, where = '$') {
  const problems = [];
  const walk = (v, at, depth) => {
    if (depth > 255) problems.push(`${at}: nested too deep`);
    if (typeof v === 'number' && !Number.isSafeInteger(v)) problems.push(`${at}: ${v} is not an integer`);
    if (typeof v === 'string' && v.isWellFormed && !v.isWellFormed()) problems.push(`${at}: lone surrogate`);
    if (Array.isArray(v)) v.forEach((x, i) => walk(x, `${at}[${i}]`, depth + 1));
    else if (v && typeof v === 'object') {
      for (const [k, x] of Object.entries(v)) {
        if (!/^[A-Za-z0-9_.:-]{1,64}$/.test(k)) problems.push(`${at}: key ${JSON.stringify(k)}`);
        walk(x, `${at}.${k}`, depth + 1);
      }
    }
  };
  walk(value, where, 0);
  return problems;
}

// All text of the blocks, and the nodes of a kind.
const textOf = (blocks) => {
  let out = '';
  const walk = (n) => {
    if (typeof n === 'string') out += n;
    else if (n && n.c) n.c.forEach(walk);
  };
  blocks.forEach(walk);
  return out.replace(/\s+/g, ' ');
};
const nodesOf = (blocks, t) => {
  const out = [];
  const walk = (n) => {
    if (n && typeof n === 'object') {
      if (n.t === t) out.push(n);
      if (n.c) n.c.forEach(walk);
    }
  };
  blocks.forEach(walk);
  return out;
};

// ---- The pages and what each must give ----
const CASES = [
  ['article.html', 'page', (r) => {
    const text = textOf(r.blocks);
    check(r.title === 'The quiet return of RSS', `title from the h1: ${r.title}`);
    check(r.site === 'Example Daily' && r.byline === 'Sam Lee' && r.published === '2026-11-20T08:00:00Z', 'site, byline, date');
    check(r.lang === 'en', 'lang');
    check(text.includes('Feeds never went away') && text.includes('Comments') && text.includes('Related'), 'Full Page keeps the whole page');
    check(!text.includes('Tech') && !text.includes('About'), 'but not its menus');
    check(!text.includes('We use cookies') && !text.includes('Accept'), 'the cookie banner and buttons are left out');
    check(nodesOf(r.blocks, 'img').length === 1 && r.assets.filter((a) => a.type === 'image').length === 1, 'one picture (the icon is too small)');
    const img = r.assets.find((a) => a.type === 'image');
    check(img && /\/img\/800x450\.png$/.test(img.url) && img.natural[0] === 800 && img.kind === 'graphic', 'the picture: address, size, PNG as graphic');
    check(nodesOf(r.blocks, 'a').some((a) => a.href.endsWith('#why')) && nodesOf(r.blocks, 'h2').some((h) => h.id === 'why'), 'in-page link and its target');
    check(nodesOf(r.blocks, 'figcaption').length === 1 && nodesOf(r.blocks, 'blockquote').length === 1, 'figure caption and quote');
    check(r.readerAvailable === true, 'Reader available');
  }],
  ['article.html', 'reader', (r) => {
    const text = textOf(r.blocks);
    check(r.mode === 'reader', 'mode');
    check(text.includes('Feeds never went away') && text.includes('best interface'), 'the article');
    check(!text.includes('Home') && !text.includes('Another story') && !text.includes('First!') && !text.includes('Tweet'), 'no nav, sidebar, comments or share buttons');
    check(!nodesOf(r.blocks, 'h1').length, 'the leading title is the header\'s');
    check(nodesOf(r.blocks, 'img').length === 1, 'the article\'s picture');
  }],
  ['docs.html', 'page', (r) => {
    const pre = nodesOf(r.blocks, 'pre')[0];
    check(pre && pre.syntax === 'shell' && pre.c[0].includes('\ntool --version'), 'code block with its language and newlines');
    const table = nodesOf(r.blocks, 'table')[0];
    check(table && table.c[0].t === 'caption' && table.c[1].t === 'thead' && table.c[2].t === 'tbody', 'table caption, head, body');
    check(nodesOf(r.blocks, 'th')[0].scope === 'col' && nodesOf(r.blocks, 'td').some((td) => td.colspan === 2), 'scope and colspan');
    check(nodesOf(r.blocks, 'dt').length === 1 && nodesOf(r.blocks, 'abbr')[0].title === 'by default', 'definition list and abbr');
    check(nodesOf(r.blocks, 'details').length === 1 && textOf(r.blocks).includes('Hidden by default'), 'details content kept');
    check(nodesOf(r.blocks, 'ol')[0].start === 3 && nodesOf(r.blocks, 'kbd').length === 1, 'ol start and kbd');
  }],
  ['math.html', 'page', (r) => {
    const maths = nodesOf(r.blocks, 'math');
    check(maths.length === 3, `three formulas (${maths.length})`);
    check(maths.some((m) => m.display === 'block'), 'block formula');
    check(nodesOf(r.blocks, 'annotation').some((a) => a.c && a.c[0] === 'x^2'), 'KaTeX TeX source kept');
    check(!textOf(r.blocks).includes('x²'), 'KaTeX drawing left out');
  }],
  ['video.html', 'page', (r) => {
    const shots = nodesOf(r.blocks, 'shot');
    check(shots.length === 2 && shots.every((s) => s.kind === 'video'), `two video screenshots (${JSON.stringify(shots)})`);
    check(shots[1].href === 'https://www.youtube.com/embed/xyz' && shots[1].alt === 'Second clip', 'embed link and label');
    const assets = r.assets.filter((a) => a.type === 'shot');
    check(assets.length === 2 && assets[0].rect[2] === 640 && assets[0].rect[3] === 360 && assets[0].kind === 'photo', 'screenshot areas');
  }],
  ['editor.html', 'page', (r) => {
    const pre = nodesOf(r.blocks, 'pre');
    check(pre.length === 1 && pre[0].c[0].split('\n').length === 3 && pre[0].c[0].includes('<caption>Course</caption>') && !/^1/.test(pre[0].c[0]),
          `a code editor is one code block, without its line numbers (${JSON.stringify(pre)})`);
    const text = textOf(r.blocks);
    check(!text.includes('HTML') && !text.includes('Reset'), 'tab strips and toolbars are left out');
    check(text.includes('After the editor'), 'the prose around it stays');
  }],
  // refused by the quick check: precheck says so at once, with the same code
  ['mostly-video.html', 'page', (r, pre) => check(r.refused && r.refused.code === 'video' && pre.ok === false && pre.code === 'video', 'mostly video: refused, at precheck too')],
  ['game.html', 'page', (r, pre) => check(r.refused && r.refused.code === 'game' && pre.ok === false && pre.code === 'game', 'game: refused, at precheck too')],
  ['app.html', 'page', (r, pre) => check(r.refused && r.refused.code === 'app' && pre.ok === false && pre.code === 'app', 'app: refused, at precheck too')],
  // refused only after the page is looked at twice: precheck lets them through
  ['feed.html', 'page', (r, pre) => check(r.refused && r.refused.code === 'feed' && pre.ok === true, 'feed: refused (not at precheck)')],
  ['frontpage.html', 'page', (r) => check(r.refused && r.refused.code === 'feed', 'a front page of numbered cards under a long intro is a feed')],
  ['frontpage-ids.html', 'page', (r) => check(r.refused && r.refused.code === 'feed', 'and still one when its headlines have ids nothing links to')],
  ['people.html', 'page', (r) => check(!r.refused && textOf(r.blocks).includes('Person Number 40'), `a list of people with mail addresses is not a feed (${JSON.stringify(r.refused)})`)],
  ['forum-names.html', 'page', (r) => check(!r.refused, `replies that link their authors' long names are not a feed (${JSON.stringify(r.refused)})`)],
  ['forum-short.html', 'page', (r) => check(!r.refused, `short replies that link their authors are not a feed (${JSON.stringify(r.refused)})`)],
  ['maintainers.html', 'page', (r) => check(!r.refused, `a list of maintainers' profile links is not a feed (${JSON.stringify(r.refused)})`)],
  ['grow-prose.html', 'page', (r) => check(!r.refused && textOf(r.blocks).includes('An essay written in divs'), `a page that grows has its prose in divs counted (${JSON.stringify(r.refused)})`)],
  ['shadow-doc.html', 'page', (r, pre) => check(!r.refused && pre.ok === true && textOf(r.blocks).includes('word word'), `a document drawn in a shadow root is a page, not an app (${JSON.stringify(r.refused || pre)})`)],
  ['sr-host.html', 'page', (r, pre) => check(!r.refused && pre.ok === true, `an app inside a screen-reader-only host doesn't refuse the page (${JSON.stringify(r.refused || pre)})`)],
  ['commentary-div.html', 'reader', (r) => check(!r.refused && textOf(r.blocks).includes('Second paragraph of the commentary'), `Reader keeps a "commentary" block (${JSON.stringify(r.refused)})`)],
  ['fixed-rail.html', 'page', (r, pre, page) => {
    check(r.assets.some((a) => a.type === 'shot' && a.rect[2] === 200 && a.rect[3] === 150), 'the chart in the fixed rail is shot');
    check(page.railVisible === 'hidden' && page.chartVisible === 'visible', `hideFixed hides the rail but not its chart (${JSON.stringify(page)})`);
  }],
  ['emoji-cut.html', 'page', (r) => check(!r.refused && r.title.length <= 1000 && r.title.isWellFormed() && r.lang.isWellFormed(), `a cut never splits a pair (title ${r.title && r.title.length})`)],
  ['emoji-cap.html', 'page', (r) => check(!r.refused && r.notes && r.notes.includes('shortened'), `the text cap never splits a pair either (${JSON.stringify(r.notes)})`)],
  ['sticky-figure.html', 'page', (r) => check(r.assets.some((a) => a.type === 'image' && /400x300/.test(a.url)), 'a sticky figure in an article is the article\'s')],
  ['user-stories.html', 'page', (r) => check(r.refused && r.refused.code === 'feed', `cards classed user-story are still a feed (${JSON.stringify(r.refused)})`)],
  ['forum-heading.html', 'page', (r) => check(!r.refused, `names in headings that link to a member's page are not headlines (${JSON.stringify(r.refused)})`)],
  ['interleaved.html', 'page', (r) => check(!r.refused, `prose between the cards is not theirs (${JSON.stringify(r.refused)})`)],
  ['slotted-logo.html', 'page', (r) => check(!r.assets.some((a) => a.type === 'shot'), `a logo slotted into a fixed header is furniture (${JSON.stringify(r.assets)})`)],
  ['relative-clip.html', 'page', (r) => check(!textOf(r.blocks).includes('Hidden relative host text') && !r.assets.some((a) => a.type === 'shot'), 'a 1px clipping box hides what it holds')],
  ['shadow-hidden-text.html', 'page', (r) => check(r.refused && r.refused.code === 'game', `hidden shadow text doesn't make a game a page (${JSON.stringify(r.refused)})`)],
  ['forum.html', 'page', (r) => check(!r.refused && textOf(r.blocks).includes('Alexandra Smithson 12'), `a thread of replies that link to their authors is not a feed (${JSON.stringify(r.refused)})`)],
  ['shadow-hidden.html', 'page', (r, pre) => check(!r.refused && pre.ok === true, `an app shell and canvas hidden through their shadow host, and a related column, don't refuse the page (${JSON.stringify(r.refused || pre)})`)],
  ['title-colon.html', 'reader', (r) => {
    check(r.title === 'How enzymes work: the 2024 guide', `a colon is the title's own, not a site's separator: ${r.title}`);
    check(nodesOf(r.blocks, 'h1').length === 1, 'and the heading stays');
  }],
  ['commentary.html', 'reader', (r) => check(!r.refused && textOf(r.blocks).includes('Commentary paragraph two'), `an article named "commentary" is not a comment thread (${JSON.stringify(r.refused)})`)],
  ['math-big.html', 'page', (r) => {
    const text = textOf(r.blocks);
    check(text.length <= 250000 + 100 && r.notes && r.notes.includes('shortened'), `a formula's text counts against the cap (${text.length}, ${JSON.stringify(r.notes)})`);
  }],
  ['many.html', 'page', (r) => check(!r.refused && r.notes && r.notes.includes('shortened') && textOf(r.blocks).includes('Row 0 of the list'), `a page of 100,000 elements is read up to the limits (${JSON.stringify(r.refused || r.notes)})`)],
  ['feed.html', 'reader', (r) => check(r.refused && (r.refused.code === 'feed' || r.refused.code === 'no-article'), 'feed: no Reader')],
  ['changing.html', 'page', (r, pre) => check(r.refused && r.refused.code === 'changing' && pre.ok === true, 'changing: refused (not at precheck)')],
  ['hydrate.html', 'page', (r) => check(!r.refused && textOf(r.blocks).includes('Item 12 ready'), 'a page that changes once as it loads is saved as it ends up')],
  ['nested.html', 'page', (r) => {
    check(!r.refused && textOf(r.blocks).includes('deep cell'), 'deeply nested tables are read');
    check(nodesOf(r.blocks, 'table').length <= 1 + 10, 'the outer layout tables are not data tables because of a header deep inside');
  }],
  ['hidden.html', 'page', (r, pre) => {
    check(!r.refused && pre.ok === true, `hidden canvas, app shell and feed don't refuse the page (${JSON.stringify(r.refused || pre)})`);
    check(!textOf(r.blocks).includes('Skip to the main content'), 'text parked off the page is left out');
  }],
  ['comments.html', 'reader', (r) => {
    const text = textOf(r.blocks);
    check(text.includes('Post paragraph 8'), 'Reader keeps the post');
    check(!text.includes('Comment 3:') && !text.includes('Inline comment'), 'and not its comments');
  }],
  ['paywall-absolute.html', 'page', (r) => {
    check(r.notes && r.notes.includes('preview'), 'an absolute wall: preview note');
    check(!textOf(r.blocks).includes('Subscribe to continue'), 'and the wall is left out');
  }],
  ['title-word.html', 'reader', (r) => {
    check(r.title === 'Notes from the field', `a word of the title is not the title: ${r.title}`);
    check(nodesOf(r.blocks, 'h1').length === 1, 'and the heading stays');
  }],
  ['pictures.html', 'page', (r, pre, page) => {
    const images = r.assets.filter((a) => a.type === 'image');
    const hero = images.find((a) => /800x450/.test(a.url));
    check(hero && hero.rect[2] === 800 && hero.rect[3] === 450, `one asset for a picture used twice, at its larger place (${JSON.stringify(hero)})`);
    const shifted = images.find((a) => /400x300/.test(a.url));
    // 400 wide at x = 8 - 80 (the body's margin): the 72 pixels off the page's left are not captured
    check(shifted && shifted.rect[0] === 0 && shifted.rect[2] === 328, `a picture off the left edge is cut to what is on the page (${JSON.stringify(shifted)})`);
    check(!r.assets.some((a) => /missing/.test(a.url || '')) && textOf(r.blocks).includes('A broken picture'), 'a broken picture is its text');
    check(page.cornerVisible === 'visible' && page.barVisible === 'hidden', `hideFixed hides the header bar (and its logo), not the fixed video being shot (${JSON.stringify(page)})`);
    check(!images.some((a) => /120x60/.test(a.url)), 'a logo in a fixed header is not a picture of the page');
    check(!images.some((a) => /300x200/.test(a.url)), 'a picture entirely off the page is not read');
    check(r.assets.filter((a) => a.type === 'shot').length === 1, `a logo in a fixed bar that never loads is not shot either (${JSON.stringify(r.assets.filter((a) => a.type === 'shot'))})`);
  }],
  ['paywall.html', 'page', (r) => {
    check(r.notes && r.notes.includes('preview'), 'preview note');
    check(!textOf(r.blocks).includes('Subscribe'), 'the wall is left out');
  }],
  ['shadow.html', 'page', (r) => {
    const text = textOf(r.blocks);
    check(text.includes('Paragraph inside an open shadow root') && text.includes('Slotted title text'), 'shadow root and slot');
  }],
  ['layout-table.html', 'page', (r) => {
    check(!nodesOf(r.blocks, 'table').length && textOf(r.blocks).includes('A story about feeds'), 'a layout table is read as blocks');
  }],
  ['lazy.html', 'page', (r) => {
    const images = r.assets.filter((a) => a.type === 'image');
    check(images.length === 1 && /400x300/.test(images[0].url), 'the lazy picture is loaded and listed');
    check(!r.assets.some((a) => a.type === 'shot'), 'the broken one is not shot');
  }],
  // a picture opened as a page: the picture itself; over 50 megapixels, refused
  ['img/800x450.png', 'page', (r, pre) => {
    const images = r.assets.filter((a) => a.type === 'image');
    check(!r.refused && pre.ok === true && images.length === 1 && images[0].natural[0] === 800 && images[0].natural[1] === 450, `a picture page is its picture (${JSON.stringify(r.refused || r.assets)})`);
    check(r.title === '800x450.png' && nodesOf(r.blocks, 'figure').length === 1 && nodesOf(r.blocks, 'img').length === 1, `as a figure, titled by its name (${r.title})`);
  }],
  ['img/640x360-100%done.png', 'page', (r) => check(!r.refused && r.title === '640x360-100%done.png', `a name with a "%" that is not an escape is kept as written (${JSON.stringify(r.refused || r.title)})`)],
  ['img/7100x7100.png', 'page', (r) => check(r.refused && r.refused.code === 'image-large', `a picture over 50 megapixels is refused (${JSON.stringify(r.refused)})`)],
  ['hostile.html', 'page', (r) => {
    const text = textOf(r.blocks);
    check(text.includes('</p><script>alert(1)</script>'), 'markup in text stays text (the writer escapes it)');
    check(text.includes('deep text'), 'deep content kept as text');
    check(text.includes('lone � surrogate'), 'lone surrogates replaced');
    check(!nodesOf(r.blocks, 'a').some((a) => /^(javascript|data):/i.test(a.href)), 'script and data links dropped');
    check(nodesOf(r.blocks, 'pre').some((p) => p.c && p.c[0] === 'echo hi' && p.syntax === undefined), 'a language name that is not one is dropped');
    check(r.assets.every((a) => a.rect.every(Number.isSafeInteger) && a.rect[1] < 1e7), `a part moved past the page's end is not captured (${JSON.stringify(r.assets.map((a) => a.rect))})`);
  }],
];

async function main() {
  if (!fs.existsSync(browser)) {
    console.error(`No browser at ${browser}: build it (tools/build-chromium.py --target chrome) or pass --browser.`);
    process.exit(2);
  }
  const server = await serve();
  const base = `http://127.0.0.1:${server.address().port}/`;
  const { child, profile, page } = await launch();
  try {
    await page.send('Page.enable');
    await page.send('Runtime.enable');
    await page.send('Emulation.setDeviceMetricsOverride', { width: 1200, height: 800, deviceScaleFactor: 1, mobile: false });
    if (single) {
      const started = Date.now();
      const { pre, raw } = await extract(page, single, singleMode);
      const result = JSON.parse(raw);
      const problems = strict(result);
      const summary = result.refused ? { refused: result.refused } : {
        timing: result.timing, title: result.title, site: result.site, byline: result.byline, published: result.published, notes: result.notes,
        text: textOf(result.blocks).length, images: result.assets.filter((a) => a.type === 'image').length,
        shots: result.assets.filter((a) => a.type === 'shot').map((a) => a.kind), readerAvailable: result.readerAvailable,
        start: textOf(result.blocks).trim().slice(0, 300),
      };
      console.log(JSON.stringify({ precheck: pre, ms: Date.now() - started, jsonBytes: raw.length, strictProblems: problems.slice(0, 5), ...summary }, null, 1));
      if (keep && !result.refused) {
        fs.mkdirSync(keep, { recursive: true });
        fs.writeFileSync(path.join(keep, 'page.json'), raw);
        if (fs.existsSync(cli)) console.log(execFileSync(cli, [path.join(keep, 'page.json'), path.join(keep, 'page.html')], { encoding: 'utf8' }).trim());
      }
      return;
    }
    for (const [file, mode, expect] of CASES) {
      if (only && file !== only) continue;
      const before = failures;
      console.log(`${file} (${mode})`);
      const { pre, raw, page: state } = await extract(page, base + file, mode);
      const result = JSON.parse(raw);
      const problems = strict(result);
      check(problems.length === 0, `strict JSON: ${problems.slice(0, 5).join('; ')}`);
      if (result.refused) {
        check(typeof result.refused.message === 'string' && result.refused.message.length > 0, 'a refusal has its message');
      } else if (fs.existsSync(cli)) {
        const dir = keep || fs.mkdtempSync(path.join(os.tmpdir(), 'crescent-extract-out-'));
        fs.mkdirSync(dir, { recursive: true });
        const name = file.replace(/[^A-Za-z0-9._-]/g, '_');
        const json = path.join(dir, `${name}.${mode}.json`);
        fs.writeFileSync(json, raw);
        let out = '';
        try {
          out = execFileSync(cli, [json, path.join(dir, `${name}.${mode}.html`)], { encoding: 'utf8' });
        } catch (e) {
          out = e.stdout || String(e);
        }
        check(/"ok":true/.test(out), `the writer accepts it: ${out.trim()}`);
      }
      if (!result.refused) check(pre.ok === true, `precheck agrees: ${JSON.stringify(pre)}`);
      expect(result, pre, state);
      console.log(failures === before ? '  ok' : '  FAILED');
    }
  } finally {
    child.kill();
    server.close();
    setTimeout(() => fs.rmSync(profile, { recursive: true, force: true }), 500);
  }
  if (!fs.existsSync(cli)) check(false, `no ${cli}: the writer must take every result (build crescent_snapshot_cli with CMake, or pass --cli)`);
  if (failures) {
    console.error(`SNAPSHOT_EXTRACT_FAIL: ${failures} of ${checks} checks failed`);
    process.exit(1);
  }
  console.log(`SNAPSHOT_EXTRACT_PASS\n${checks} checks, 0 failures`);
  process.exit(0);
}

main().catch((e) => {
  console.error(e);
  process.exit(1);
});
