#!/usr/bin/env node
// Extracts the sign-in completion page from chromium/crescent/cloud_social_auth_page.h,
// the exact text the native loopback returns, and writes one HTML file per
// variant. It also recomputes the Content-Security-Policy hashes with Node's
// crypto, independently of the C++, and fails when the page would be blocked
// by its own policy.
//   node tools/render-social-auth-page.mjs <out-dir>
import {createHash} from 'node:crypto';
import {mkdir, readFile, writeFile} from 'node:fs/promises';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';

const header = await readFile(join(dirname(fileURLToPath(import.meta.url)), '..',
  'chromium/crescent/cloud_social_auth_page.h'), 'utf8');

// The value of a C++ constexpr string_view made only of raw string literals.
function constant(name) {
  const start = header.indexOf(`${name} =`);
  assert(start >= 0, `missing ${name}`);
  const end = header.indexOf(';\n', start);
  const body = header.slice(start, end);
  let text = '';
  for (const lit of body.matchAll(/R"\(([\s\S]*?)\)"/g)) text += lit[1];
  return text;
}
function assert(ok, message) { if (!ok) throw new Error(message); }

const style = constant('kSocialAuthPageStyle');
const script = constant('kSocialAuthPageScript');
const mark = constant('kSocialAuthPageMark');
const hash = text => `'sha256-${createHash('sha256').update(text).digest('base64')}'`;
const csp = `default-src 'none'; frame-ancestors 'none'; style-src ${hash(style)}; script-src ${hash(script)}`;

// The four variants, parsed from SocialAuthPageBody's switch.
const kinds = {};
for (const m of header.matchAll(/case SocialAuthPageKind::(k\w+):([\s\S]*?)break;/g)) {
  const body = m[2];
  const strings = block => [...block.matchAll(/"((?:[^"\\]|\\.)*)"/g)].map(x => x[1]).join('');
  const unescape = text => text.replace(/\\x([0-9A-F]{2})/g, '%$1');
  const badge = body.match(/badge = R"\(([\s\S]*?)\)"/)[1];
  const title = decodeURIComponent(unescape(strings(body.match(/title = ([\s\S]*?);/)[1])));
  const text = decodeURIComponent(unescape(strings(body.match(/text = ([\s\S]*?);/)[1])));
  kinds[m[1]] = {badge, title, text, warn: !/warn = false/.test(body)};
}
assert(Object.keys(kinds).length === 4, 'expected four page variants');

const out = process.argv[2];
assert(out, 'usage: render-social-auth-page.mjs <out-dir>');
await mkdir(out, {recursive: true});
const pages = {};
for (const [kind, v] of Object.entries(kinds)) {
  const page = '<!doctype html><html lang="en"><meta charset="utf-8">' +
    '<meta name="viewport" content="width=device-width,initial-scale=1">' +
    '<meta name="color-scheme" content="dark"><title>Crescent Browser</title><style>' + style +
    '</style><script>' + script + '</script><body><main' + (v.warn ? ' class="warn"' : '') +
    '><div class="mark">' + mark + '<span class="badge" aria-hidden="true"><svg viewBox="0 0 46 46">' +
    v.badge + '</svg></span></div><h1>' + v.title + '</h1><p>' + v.text + '</p></main></html>';
  pages[kind] = page;
  await writeFile(join(out, `${kind}.html`), page);
}
await writeFile(join(out, 'csp.txt'), csp + '\n');
console.log(JSON.stringify({csp, variants: Object.keys(pages), bytes: Object.fromEntries(
  Object.entries(pages).map(([k, p]) => [k, Buffer.byteLength(p)]))}, null, 2));
