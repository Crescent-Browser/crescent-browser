#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
//
// Checks that every file under chromium/crescent/ carries the license header its
// provenance requires, as recorded in chromium/crescent/PROVENANCE.json:
//
//   {"provenance": "crescent"}                                  original code: MIT header
//   {"provenance": "crescent", "headerless": "<why>"}          original code that cannot carry a comment (a theme template is output text): no header
//   {"provenance": "chromium", "upstream": "<path>", "year": N} derived from a Chromium file: its notice
//   {"provenance": "apache", "source": "<where>"}               derived from Apache-2.0 code
//   {"provenance": "third-party", "license": "..", "source": ".."}  fonts and the like: no header added
//
// Usage: node tools/check-provenance.mjs [--root DIR] [--manifest FILE] [--fix]
//
// Fails (exit 1) when a file is missing from the manifest, a manifest entry has no
// file, an entry is malformed, or a file's leading license comment is not the one its
// entry requires. --fix rewrites only that leading license comment (the license line
// and Chromium's two stock continuation lines), or inserts it when absent; every other
// byte of the file is kept. It never edits the manifest and cannot fix the other
// failures. Exit 2 means the manifest could not be read. No dependencies.

import {readdirSync, readFileSync, statSync, writeFileSync} from 'node:fs';
import {extname, join, resolve} from 'node:path';
import {fileURLToPath, pathToFileURL} from 'node:url';

export const MANIFEST_NAME = 'PROVENANCE.json';
const IGNORED_FILES = new Set(['.DS_Store']);

// How each file type writes a comment. The license sits on the first line after an
// optional `#!` line (and `<!doctype>` for HTML). In Markdown it sits right after the YAML
// front matter when the file opens with one: coding agents read the front matter only when
// it is the first thing in the file.
const SLASH = {open: '// ', close: ''};
const HASH = {open: '# ', close: ''};
const BLOCK = {open: '/* ', close: ' */'};
const HTML = {open: '<!-- ', close: ' -->'};
const MARKDOWN = {open: '<!-- ', close: ' -->'};
const STYLES = new Map([
  ['.h', SLASH], ['.cc', SLASH], ['.mm', SLASH], ['.mojom', SLASH], ['.js', SLASH], ['.mjs', SLASH], ['.ts', SLASH], ['.jsonc', SLASH],
  ['.gn', HASH], ['.gni', HASH], ['.py', HASH], ['.toml', HASH], ['.sh', HASH],
  ['.css', BLOCK], ['.html', HTML], ['.svg', HTML], ['.md', MARKDOWN],
]);
// A note shipped without an extension (defaults/hooks/README), written with `#` comments.
const HASH_NAMES = new Set(['README']);

// The two lines Chromium's own three-line header continues with.
const CONTINUATIONS = [
  /^Use of this source code is governed by a BSD-style license/,
  /^found in the LICENSE file\.?$/,
];

const KINDS = {
  crescent: {required: [], optional: ['note', 'headerless']},
  chromium: {required: ['upstream'], optional: ['year', 'note']},
  apache: {required: ['source'], optional: ['copyright', 'note']},
  'third-party': {required: ['license', 'source'], optional: ['note']},
};

const PRINTABLE = /^[\x20-\x7e]+$/;
const UPSTREAM = /^[A-Za-z0-9_+./-]+$/;

/** The text of the license comment a manifest entry requires; null when the entry takes none. */
export function headerText(entry) {
  switch (entry.provenance) {
    case 'crescent':
      if (entry.headerless) return null;
      return 'Copyright 2026 Crescent Authors. MIT License.';
    case 'chromium':
      return `Derived from ${entry.upstream}. Copyright ${entry.year ? `${entry.year} ` : ''}The Chromium Authors. BSD-style license in Chromium's LICENSE.`;
    case 'apache':
      return `Derived from ${entry.source}. ${entry.copyright ? `${entry.copyright}. ` : ''}Licensed under the Apache License, Version 2.0.`;
    default:
      return null;
  }
}

/** Why a manifest entry is unusable, or null. */
export function entryError(entry) {
  if (!entry || typeof entry !== 'object' || Array.isArray(entry)) return 'entry must be an object';
  const kind = KINDS[entry.provenance];
  if (!kind) return `provenance must be one of ${Object.keys(KINDS).join(', ')}`;
  for (const key of Object.keys(entry)) {
    if (key !== 'provenance' && !kind.required.includes(key) && !kind.optional.includes(key)) return `unknown field "${key}" for provenance "${entry.provenance}"`;
  }
  for (const key of kind.required) {
    if (typeof entry[key] !== 'string' || !entry[key]) return `provenance "${entry.provenance}" needs "${key}"`;
  }
  for (const key of ['source', 'license', 'copyright']) {
    if (key in entry && !(typeof entry[key] === 'string' && PRINTABLE.test(entry[key]))) return `"${key}" must be printable ASCII text`;
  }
  if ('upstream' in entry && !(UPSTREAM.test(entry.upstream) && !entry.upstream.startsWith('/') && !entry.upstream.split('/').includes('..'))) {
    return '"upstream" must be a relative path inside chromium/src';
  }
  if ('year' in entry && !(Number.isInteger(entry.year) && entry.year >= 1990 && entry.year <= 2099)) return '"year" must be a four-digit year';
  if ('note' in entry && typeof entry.note !== 'string') return '"note" must be a string';
  if ('headerless' in entry && !(typeof entry.headerless === 'string' && PRINTABLE.test(entry.headerless))) return '"headerless" must say why, in printable ASCII text';
  return null;
}

/** Reads and shape-checks the manifest. Throws an Error with a readable message. */
export function loadManifest(path) {
  let data;
  try {
    data = JSON.parse(readFileSync(path, 'utf8'));
  } catch (error) {
    throw new Error(`cannot read manifest ${path}: ${error.message}`);
  }
  const object = value => value && typeof value === 'object' && !Array.isArray(value);
  if (!object(data) || data.schemaVersion !== 1) throw new Error('manifest: "schemaVersion" must be 1');
  if (!object(data.files)) throw new Error('manifest: "files" must be an object mapping paths to entries');
  for (const key of Object.keys(data)) {
    if (!['schemaVersion', 'description', 'files', 'patches'].includes(key)) throw new Error(`manifest: unknown top-level member "${key}"`);
  }
  if ('patches' in data) {
    const p = data.patches;
    if (!object(p) || typeof p.dir !== 'string' || !Array.isArray(p.files) || p.files.some(f => typeof f !== 'string')) {
      throw new Error('manifest: "patches" must be {"dir": "<relative to the root>", "files": ["<name>.patch", ...]}');
    }
  }
  return data;
}

function listFiles(root, prefix = '') {
  const found = [];
  for (const dirent of readdirSync(join(root, prefix), {withFileTypes: true})) {
    const rel = prefix ? `${prefix}/${dirent.name}` : dirent.name;
    if (dirent.isDirectory()) found.push(...listFiles(root, rel));
    else if (!IGNORED_FILES.has(dirent.name) && rel !== MANIFEST_NAME) found.push(rel);
  }
  return found.sort();
}

// Files are handled as latin1 so that every byte outside the license comment survives a
// rewrite unchanged; the header texts are ASCII.
const readText = path => readFileSync(path).toString('latin1');
const writeText = (path, text) => writeFileSync(path, Buffer.from(text, 'latin1'));

function commentBody(raw, style) {
  const line = raw.replace(/\r$/, '');
  const open = style.open.trimEnd();
  if (!line.startsWith(open)) return null;
  let body = line.slice(open.length).trim();
  let closed = false;
  const close = style.close.trim();
  if (close && body.endsWith(close)) {
    body = body.slice(0, -close.length).trim();
    closed = true;
  }
  return {body, closed};
}

// The line after a YAML front matter that opens the file (`---` ... `---`), or 0 when there is
// none (or it is never closed).
function afterFrontMatter(lines) {
  if (lines[0]?.replace(/\r$/, '') !== '---') return 0;
  for (let at = 1; at < lines.length; at += 1) {
    if (lines[at].replace(/\r$/, '') === '---') return at + 1;
  }
  return 0;
}

/** Where the license comment starts and how many lines it covers in `lines`. */
function locateHeader(lines, style) {
  let at = 0;
  if (lines[0]?.startsWith('#!')) at = 1;
  if (style === HTML && /^<!doctype\b/i.test(lines[at] ?? '')) at += 1;
  if (style === MARKDOWN) at = afterFrontMatter(lines);
  const first = at < lines.length ? commentBody(lines[at], style) : null;
  if (!first || !/^(Copyright\b|Derived from\b)/.test(first.body)) return {at, count: 0, text: null, closed: false};
  let count = 1;
  if (!style.close) {
    while (at + count < lines.length) {
      const next = commentBody(lines[at + count], style);
      if (!next || !CONTINUATIONS.some(pattern => pattern.test(next.body))) break;
      count += 1;
    }
  }
  return {at, count, text: first.body, closed: first.closed};
}

/**
 * Checks one file against its entry. Returns {code, message} or null when the header is right.
 * With `fix`, rewrites the license comment and returns null once the file is correct.
 */
function checkFile(root, rel, entry, fix) {
  const expected = headerText(entry);
  if (expected === null) return null;
  const style = STYLES.get(extname(rel).toLowerCase()) ?? (HASH_NAMES.has(rel.split('/').pop()) ? HASH : undefined);
  if (!style) return {code: 'unsupported-type', message: `cannot hold a license comment (${extname(rel) || 'no extension'}); give it provenance "third-party" or teach the tool its comment syntax`};
  const path = join(root, rel);
  const original = readText(path);
  const lines = original.split('\n');
  // A license comment above a front matter hides the front matter from coding agents.
  if (style === MARKDOWN && /^(Copyright\b|Derived from\b)/.test(commentBody(lines[0] ?? '', style)?.body ?? '') && afterFrontMatter(lines.slice(1)) > 0) {
    if (!fix) return {code: 'misplaced-header', message: 'the license comment is above the YAML front matter, which must open the file; put the comment right after the closing ---'};
    lines.splice(0, 1);
  }
  const header = locateHeader(lines, style);
  if (header.text === expected && header.count === 1 && lines.join('\n') === original) return null;
  if (!fix) {
    const wanted = `${style.open}${expected}${style.close}`;
    if (header.text === null) return {code: 'missing-header', message: `no license header; provenance "${entry.provenance}" requires: ${wanted}`};
    return {code: 'wrong-header', message: `header says "${header.text}"${header.count > 1 ? ' (plus stock continuation lines)' : ''}; provenance "${entry.provenance}" requires "${expected}"`};
  }
  const cr = (lines[header.at] ?? lines[0] ?? '').endsWith('\r') ? '\r' : '';
  const line = `${style.open}${expected}${header.text !== null && !header.closed ? '' : style.close}${cr}`;
  lines.splice(header.at, header.count, line);
  writeText(path, lines.join('\n'));
  return null;
}

function checkPatches(root, patches, problems) {
  let present;
  try {
    present = readdirSync(resolve(root, patches.dir)).filter(name => name.endsWith('.patch')).sort();
  } catch (error) {
    problems.push({file: patches.dir, code: 'patch-missing', message: `patches directory cannot be read: ${error.code ?? error.message}`});
    return;
  }
  for (const name of present) if (!patches.files.includes(name)) problems.push({file: `${patches.dir}/${name}`, code: 'patch-not-listed', message: 'patch file is not listed in the manifest'});
  for (const name of patches.files) if (!present.includes(name)) problems.push({file: `${patches.dir}/${name}`, code: 'patch-missing', message: 'manifest lists a patch that is not in the directory'});
}

/**
 * Checks (and with `fix`, repairs) the tree. Returns {files, fixed, problems}; each
 * problem is {file, code, message}.
 */
export function checkProvenance({root, manifest, fix = false}) {
  const problems = [];
  const fixed = [];
  const files = listFiles(root);
  const entries = new Map(Object.entries(manifest.files));
  for (const [rel, entry] of entries) {
    if (rel.startsWith('/') || rel.split('/').includes('..') || rel === MANIFEST_NAME) {
      problems.push({file: rel, code: 'invalid-entry', message: 'manifest path must be a relative path of a file under the root'});
    } else if (!files.includes(rel)) {
      problems.push({file: rel, code: 'no-such-file', message: 'manifest entry has no file'});
    }
  }
  for (const rel of files) {
    const entry = entries.get(rel);
    if (entry === undefined) {
      problems.push({file: rel, code: 'not-in-manifest', message: `file is not in ${MANIFEST_NAME}`});
      continue;
    }
    const bad = entryError(entry);
    if (bad) {
      problems.push({file: rel, code: 'invalid-entry', message: bad});
      continue;
    }
    const before = fix ? readText(join(root, rel)) : null;
    const problem = checkFile(root, rel, entry, fix);
    if (problem) problems.push({file: rel, ...problem});
    else if (fix && readText(join(root, rel)) !== before) fixed.push(rel);
  }
  if (manifest.patches) checkPatches(root, manifest.patches, problems);
  return {files: files.length, fixed, problems};
}

function main(argv) {
  const repo = resolve(fileURLToPath(new URL('..', import.meta.url)));
  let root = join(repo, 'chromium', 'crescent');
  let manifestPath = null;
  let fix = false;
  for (let i = 0; i < argv.length; i++) {
    const arg = argv[i];
    if (arg === '--fix') fix = true;
    else if (arg === '--root' && argv[i + 1]) root = resolve(argv[++i]);
    else if (arg === '--manifest' && argv[i + 1]) manifestPath = resolve(argv[++i]);
    else {
      console.error('usage: check-provenance.mjs [--root DIR] [--manifest FILE] [--fix]');
      return 2;
    }
  }
  manifestPath ??= join(root, MANIFEST_NAME);
  let manifest;
  try {
    if (!statSync(root).isDirectory()) throw new Error(`${root} is not a directory`);
    manifest = loadManifest(manifestPath);
  } catch (error) {
    console.error(`check-provenance: ${error.message}`);
    return 2;
  }
  const {files, fixed, problems} = checkProvenance({root, manifest, fix});
  for (const rel of fixed) console.log(`fixed ${rel}`);
  for (const problem of problems) console.error(`${problem.file}: ${problem.code}: ${problem.message}`);
  if (problems.length) {
    console.error(`check-provenance: ${problems.length} problem(s) in ${files} file(s)${fixed.length ? `, ${fixed.length} fixed` : ''}`);
    return 1;
  }
  console.log(`check-provenance: ok, ${files} file(s)${fixed.length ? `, ${fixed.length} fixed` : ''}`);
  return 0;
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) process.exitCode = main(process.argv.slice(2));
