// Serves the scenario's pages on loopback: each /p/<slug> has the scenario's
// title and its own favicon colour.
import {createServer} from 'node:http';
import {deflateSync} from 'node:zlib';
import {PORT, scenario} from './scenario.mjs';

const titles = new Map([['hist-a', 'History A'], ['hist-b', 'History B'], ['hist-c', 'History C']]);
const visit = n => {
  if (Array.isArray(n)) return n.forEach(visit);
  if (n?.url?.includes('/p/') && n.title) titles.set(n.url.split('/p/')[1].split(/[?#]/)[0], n.title);
  if (n?.children) visit(n.children);
};
for (const p of scenario().profiles) {
  visit(Object.values(p.bookmarks).flat());
  for (const w of p.windows) visit(w.tabs);
  visit(p.closedTabs);
}

function crc32(buf) {
  let c, crc = ~0;
  for (const b of buf) { c = (crc ^ b) & 0xff; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; crc = (crc >>> 8) ^ c; }
  return ~crc >>> 0;
}
function png(r, g, b) {
  const chunk = (type, data) => {
    const len = Buffer.alloc(4); len.writeUInt32BE(data.length);
    const td = Buffer.concat([Buffer.from(type), data]);
    const crc = Buffer.alloc(4); crc.writeUInt32BE(crc32(td));
    return Buffer.concat([len, td, crc]);
  };
  const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(16, 0); ihdr.writeUInt32BE(16, 4); ihdr[8] = 8; ihdr[9] = 2;
  const rows = Buffer.alloc(16 * (1 + 16 * 3));
  for (let y = 0; y < 16; y++) for (let x = 0; x < 16; x++) rows.set([r, g, b], y * 49 + 1 + x * 3);
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', deflateSync(rows)), chunk('IEND', Buffer.alloc(0))]);
}
const colour = slug => { let h = 0; for (const c of slug) h = (h * 31 + c.charCodeAt(0)) >>> 0; return [h & 255, (h >> 8) & 255, (h >> 16) & 255]; };
const escape = s => s.replace(/[&<>"]/g, c => ({'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;'})[c]);

createServer((req, res) => {
  const url = new URL(req.url, 'http://x');
  if (url.pathname.startsWith('/icon/')) {
    res.writeHead(200, {'content-type': 'image/png', 'cache-control': 'max-age=3600'});
    return res.end(png(...colour(url.pathname.slice(6))));
  }
  if (url.pathname === '/favicon.ico') { res.writeHead(204); return res.end(); }
  const slug = url.pathname.startsWith('/p/') ? url.pathname.slice(3) : 'root';
  const title = titles.get(slug) ?? `Page ${slug}`;
  res.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'});
  res.end(`<!doctype html><meta charset="utf-8"><title>${escape(title)}</title><link rel="icon" href="/icon/${encodeURIComponent(slug)}">` +
          `<body style="font:18px system-ui;margin:48px"><small>SYNTHETIC CRESCENT IMPORT QA</small><h1>${escape(title)}</h1><p>${escape(slug)}</p>`);
}).listen(PORT, '127.0.0.1', () => console.log(`pages on ${PORT}`));
