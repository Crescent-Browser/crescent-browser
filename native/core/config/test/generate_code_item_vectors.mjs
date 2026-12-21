// Copyright 2026 Crescent Authors. MIT License.
// Writes code_item_vectors.json: code items, each with the exact canonical JSON of its manifest and its hashes. The manifest is built here a second time, apart
// from code_item.cc, and encoded by the protocol's own canonical JSON (packages/protocol/src/cjson.mjs), so the vectors check the C++ and do not copy it.
//
//   node native/core/config/test/generate_code_item_vectors.mjs
import { createHash } from 'node:crypto';
import { writeFileSync } from 'node:fs';

import { encode } from '../../../../packages/protocol/src/cjson.mjs';

const sha256 = (text) => createHash('sha256').update(text, 'utf8').digest('hex');
const bytewise = (a, b) => Buffer.compare(Buffer.from(a, 'utf8'), Buffer.from(b, 'utf8'));
const sorted = (list = []) => [...new Set(list)].sort(bytewise);

const lower = (text) => text.replace(/[A-Z]/g, (c) => c.toLowerCase());

// A host permission as Chromium reads it: the host in lower case without a trailing dot and no path. A file pattern keeps its path, <all_urls> stays.
function normalizeHost(pattern) {
  const at = pattern.indexOf('://');
  if (pattern === '<all_urls>' || at < 0) return pattern;
  const scheme = lower(pattern.slice(0, at));
  const rest = pattern.slice(at + 3);
  if (scheme === 'file') return `${scheme}://${rest}`;
  let host = lower(rest.split('/')[0]);
  if (host.endsWith('.')) host = host.slice(0, -1);
  return `${scheme}://${host}/*`;
}

// A declaration of content_scripts with every key, its lists sorted. match_origin_as_fallback is only there when it was written: Chromium reads a flag that is
// left out differently from false.
const contentScript = (s) => ({
  matches: sorted(s.matches),
  exclude_matches: sorted(s.exclude_matches),
  include_globs: sorted(s.include_globs),
  exclude_globs: sorted(s.exclude_globs),
  all_frames: s.all_frames ?? false,
  match_about_blank: s.match_about_blank ?? false,
  ...(s.match_origin_as_fallback === undefined ? {} : { match_origin_as_fallback: s.match_origin_as_fallback }),
  world: s.world ?? 'isolated',
  run_at: s.run_at ?? 'idle',
});
const contentScripts = (list = []) => {
  const texts = [...new Set(list.map((s) => encode(contentScript(s))))].sort(bytewise);
  return texts.map((text) => JSON.parse(text));
};

const permissions = {
  mod: (p, normalize = false) => {
    const out = {};
    const hosts = (list) => (normalize ? sorted((list ?? []).map(normalizeHost)) : sorted(list));
    for (const name of ['chrome', 'crescent', 'optional', 'history_hosts']) out[name] = sorted(p[name]);
    out.hosts = hosts(p.hosts);
    if (p.content_scripts?.length) out.content_scripts = contentScripts(p.content_scripts);
    if (p.optional_chrome?.length) out.optional_chrome = sorted(p.optional_chrome);
    if (p.optional_hosts?.length) out.optional_hosts = hosts(p.optional_hosts);
    return out;
  },
  boost: (p) => ({ crescent: sorted(p.crescent) }),
  script: (p) => ({ secrets: sorted(p.secrets) }),
  hook: (p) => ({ secrets: sorted(p.secrets) }),
};

function manifest({ kind, id, files, match = null, permissions: held = {} }, normalize = false) {
  return {
    v: 1,
    kind,
    id,
    files: files
      .map((f) => ({ path: f.path, sha256: f.sha256 ?? sha256(f.text), bytes: f.bytes ?? Buffer.byteLength(f.text, 'utf8'), exec: f.exec ?? false }))
      .sort((a, b) => bytewise(a.path, b.path)),
    match: match && {
      sites: sorted(match.sites), paths: sorted(match.paths), exclude: sorted(match.exclude),
      http: match.http, frames: match.frames, world: match.world, run_at: match.run_at,
    },
    permissions: permissions[kind](held, normalize),
  };
}

const inputs = [
  {
    name: 'the mod of the design',
    kind: 'mod',
    id: 'alex.pomodoro',
    files: [
      { path: 'panel.html', text: '<!doctype html>\n<title>Pomodoro</title>\n' },
      { path: 'manifest.json', text: '{"manifest_version": 3, "name": "Pomodoro"}\n' },
      { path: 'worker.js', text: 'chrome.alarms.create("tick", { periodInMinutes: 1 });\n' },
    ],
    permissions: {
      chrome: ['storage', 'sidePanel', 'alarms'],
      crescent: ['widgets', 'spaces.switch', 'spaces.read'],
      optional: ['history.visited'],
    },
  },
  {
    name: 'a mod with bytewise order, names outside ASCII, a program bit, content scripts and optional Chromium permissions',
    kind: 'mod',
    id: '0-a.b-9',
    files: [
      { path: 'a/b.js', text: 'b' },
      { path: 'a.js', text: '' },
      { path: 'a-b.js', text: 'a-b' },
      { path: 'B.js', text: 'B' },
      { path: 'manifest.json', text: '{}' },
      { path: 'images/café.svg', text: '<svg/>' },
      { path: '日本/😀.js', text: '// 日本 😀\n', exec: true },
    ],
    permissions: {
      chrome: ['crescent', 'crescent'],
      hosts: ['https://*.example.com/*', '<all_urls>', 'https://Example.com./Docs/x'],
      content_scripts: [
        { matches: ['https://b.example.com/*', 'https://a.example.com/reports/*'], exclude_matches: ['https://a.example.com/reports/private/*'], run_at: 'start' },
        { matches: ['https://*.example.com/*'], include_globs: ['*/inbox*'], all_frames: true, match_about_blank: true, world: 'main' },
        { matches: ['https://*.example.com/*'], include_globs: ['*/inbox*'], all_frames: true, match_about_blank: true, world: 'main' },
        { matches: ['https://*.example.com/*'], include_globs: ['*/inbox*'], all_frames: true, match_about_blank: true, match_origin_as_fallback: false, world: 'main' },
      ],
      optional_chrome: ['bookmarks'],
      optional_hosts: ['https://example.org/*', 'https://Example.org./other'],
      history_hosts: ['youtube.com'],
    },
  },
  {
    name: 'a boost that sets every key',
    kind: 'boost',
    id: 'mail.google.com',
    files: [
      { path: 'style.css', text: '.aside { display: none; }\n' },
      { path: 'boost.toml', text: 'v = 1\nsites = ["mail.google.com"]\n' },
      { path: 'script.js', text: 'console.log("hi");\n' },
    ],
    match: {
      sites: ['mail.google.com', '*.example.com'],
      paths: ['/mail/*'],
      exclude: ['/mail/u/*/popout*'],
      http: true,
      frames: 'all',
      world: 'main',
      run_at: 'start',
    },
    permissions: { crescent: ['tabs.open'] },
  },
  {
    name: 'a boost with no boost.toml',
    kind: 'boost',
    id: 'news.ycombinator.com',
    files: [{ path: 'script.js', text: '1;\n' }],
    match: { sites: ['news.ycombinator.com'], paths: [], exclude: [], http: false, frames: 'top', world: 'isolated', run_at: 'idle' },
  },
  {
    name: 'a script with secrets whose names need escaping',
    kind: 'script',
    id: 'ci-status',
    files: [{ path: 'ci-status', text: '#!/bin/sh\necho ok\n', exec: true }],
    permissions: { secrets: ['TOKEN', 'quote " backslash \\ slash /', 'é'] },
  },
  {
    name: 'a hook in an event folder',
    kind: 'hook',
    id: 'download-finished.d.sort.sh',
    files: [{ path: 'download-finished.d/sort.sh', text: '#!/bin/sh\nmv "$1" ~/Sorted/\n', exec: true }],
  },
  {
    name: 'a hook of one file, by digest',
    kind: 'hook',
    id: 'post-update',
    files: [{ path: 'post-update', sha256: 'ab'.repeat(32), bytes: 20971520 }],
  },
];

// The inputs name each content script in full, so a verifier need not know the defaults.
for (const input of inputs) {
  if (input.permissions?.content_scripts) input.permissions.content_scripts = input.permissions.content_scripts.map(contentScript);
}

const vectors = inputs.map((input) => {
  const text = encode(manifest(input));
  // The permissions hash reads host grants in their normal form.
  return { name: input.name, input, manifest: text, hash: sha256(text), permissionsHash: sha256(encode(manifest(input, true).permissions)) };
});

const out = {
  description: 'Code item manifests (native/core/config/code_item.h). Written by generate_code_item_vectors.mjs. `manifest` is the exact canonical JSON of the item `input` describes, `hash` the SHA-256 of its UTF-8 bytes (the content hash), `permissionsHash` that of its permissions object with every host grant in its normal form (the host in lower case, without a trailing dot, with the path "/*"; a file pattern and <all_urls> as written). A file of `input` has `text` (its content) or `sha256` and `bytes`. A verifier that only reads manifests needs `manifest` and `hash`.',
  v: 1,
  vectors,
};
writeFileSync(new URL('./code_item_vectors.json', import.meta.url), `${JSON.stringify(out, null, 1)}\n`);
console.log(`${vectors.length} vectors`);
