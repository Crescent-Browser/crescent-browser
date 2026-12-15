#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
//
// One list of app icons for the desktop browser, Crescent Mobile for iOS and the future Android app.
//
//   node tools/app-icons.mjs sync [--android-res <res dir>]   macOS only: regenerate every platform file from
//                                                             branding/app-icons/icons.json and masters/<id>.png
//   node tools/app-icons.mjs check                            any system, no image tools: fail when anything is out of step
//
// The master (a 1024 x 1024 opaque PNG) is the only artwork. `sync` derives from it:
//   iOS       the .appiconset (a byte-for-byte copy of the master) and its Preview.imageset (240 px), Contents.json files,
//             ios/CrescentMobile/UI/AppIconCatalog.swift and the ASSETCATALOG_COMPILER_ALTERNATE_APPICON_NAMES line of ios/project.yml
//   desktop   chromium/crescent/app_icons/<id>.png (512 px, the master inside the macOS plate), chromium/crescent/app_icon_catalog.h
//             and the list BUILD.gn embeds, chromium/crescent/app_icons.gni
//   Android   with --android-res (or when android/ holds a project): launcher PNGs, adaptive icons and a values file
// and writes branding/app-icons/derived.lock.json with the sha256 of every master and every derived file. `check` compares the tree with
// the icon list and with that lock. See branding/app-icons/README.md. No dependencies.

import {spawnSync} from 'node:child_process';
import {createHash} from 'node:crypto';
import {copyFileSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {dirname, join, relative, resolve} from 'node:path';
import {fileURLToPath, pathToFileURL} from 'node:url';

const HERE = dirname(fileURLToPath(import.meta.url));
export const DEFAULT_ROOT = resolve(HERE, '..');

export const DIR = 'branding/app-icons';
export const ICONS_JSON = `${DIR}/icons.json`;
export const LOCK = `${DIR}/derived.lock.json`;
const MASTERS = `${DIR}/masters`;
const XCASSETS = 'ios/CrescentMobile/Resources/Assets.xcassets';
const SWIFT_CATALOG = 'ios/CrescentMobile/UI/AppIconCatalog.swift';
const PROJECT_YML = 'ios/project.yml';
const DESKTOP_DIR = 'chromium/crescent/app_icons';
const CPP_CATALOG = 'chromium/crescent/app_icon_catalog.h';
const GN_LIST = 'chromium/crescent/app_icons.gni';
const PROVENANCE = 'chromium/crescent/PROVENANCE.json';
const ANDROID_DIR = 'android';
const ANDROID_DEFAULT_RES = 'android/app/src/main/res';

export const MASTER_PX = 1024;
export const DESKTOP_PX = 512;
export const PREVIEW_PX = 240;
const DENSITIES = [['mdpi', 1], ['hdpi', 1.5], ['xhdpi', 2], ['xxhdpi', 3], ['xxxhdpi', 4]];
const ALTERNATE_LINE = /^(\s*ASSETCATALOG_COMPILER_ALTERNATE_APPICON_NAMES:).*$/m;

const sha256 = bytes => createHash('sha256').update(bytes).digest('hex');
const fileHash = path => sha256(readFileSync(path));
const readText = path => readFileSync(path, 'utf8');
const posix = path => path.split('\\').join('/');

// ---------------------------------------------------------------------------------------------------------------------------------
// The icon list

/** Why icons.json is unusable, as a list of messages (empty when it is fine). */
export function listProblems(list) {
  const problems = [];
  if (!list || typeof list !== 'object' || !Array.isArray(list.icons) || list.icons.length === 0) return ['icons.json needs a non-empty "icons" array'];
  const ids = new Set(), names = new Set(), codes = new Set(), assets = new Set();
  let defaults = 0;
  for (const [index, icon] of list.icons.entries()) {
    const where = `icons[${index}]${icon && icon.id ? ` (${icon.id})` : ''}`;
    if (!icon || typeof icon !== 'object') { problems.push(`${where}: must be an object`); continue; }
    if (!/^[a-z][a-z0-9]*$/.test(icon.id ?? '')) problems.push(`${where}: "id" must be lowercase letters and digits`);
    if (!/^[A-Z][A-Za-z0-9]*$/.test(icon.name ?? '')) problems.push(`${where}: "name" must be one word`);
    if (typeof icon.meaning !== 'string' || !/^[\x20-\x7e]+$/.test(icon.meaning) || /["\\<>&]/.test(icon.meaning) || !icon.meaning.endsWith('.')) {
      problems.push(`${where}: "meaning" must be one sentence of plain ASCII text ending in a full stop, with no quotes, backslashes, < > or &`);
    }
    if (!Number.isInteger(icon.desktopCode) || icon.desktopCode < 1) problems.push(`${where}: "desktopCode" must be an integer of 1 or more`);
    if (!/^#[0-9A-Fa-f]{6}$/.test(icon.androidBackground ?? '')) problems.push(`${where}: "androidBackground" must be #RRGGBB`);
    if (icon.default === true) {
      defaults++;
      if (icon.ios !== null) problems.push(`${where}: the default icon's "ios" must be null (it is the AppIcon asset)`);
    } else if (icon.default !== undefined) {
      problems.push(`${where}: "default" is true or absent`);
    } else if (!/^Icon[A-Z][A-Za-z0-9]*$/.test(icon.ios ?? '')) {
      problems.push(`${where}: "ios" must be Icon<Name>`);
    }
    for (const [set, key, value] of [[ids, 'id', icon.id], [names, 'name', icon.name], [codes, 'desktopCode', icon.desktopCode], [assets, 'ios', icon.ios ?? 'AppIcon']]) {
      if (value === undefined) continue;
      if (set.has(value)) problems.push(`${where}: duplicate ${key} ${JSON.stringify(value)}`);
      set.add(value);
    }
  }
  if (defaults !== 1) problems.push('exactly one icon must be the default');
  const byId = Object.fromEntries(list.icons.filter(icon => icon && icon.id).map(icon => [icon.id, icon]));
  if (byId.prism && !(byId.prism.default === true && byId.prism.desktopCode === 1)) problems.push('prism must be the default icon with desktopCode 1');
  if (byId.mono && byId.mono.desktopCode !== 2) problems.push('mono must have desktopCode 2');
  return problems;
}

export function loadList(root) {
  let list;
  try {
    list = JSON.parse(readText(join(root, ICONS_JSON)));
  } catch (error) {
    throw new Error(`cannot read ${ICONS_JSON}: ${error.message}`);
  }
  const problems = listProblems(list);
  if (problems.length) throw new Error(`${ICONS_JSON}:\n  ${problems.join('\n  ')}`);
  return list.icons;
}

export const assetName = icon => icon.ios ?? 'AppIcon';
const previewName = icon => `${assetName(icon)}Preview`;

// ---------------------------------------------------------------------------------------------------------------------------------
// Generated text

const swiftString = text => `"${text.replaceAll('\\', '\\\\').replaceAll('"', '\\"')}"`;
const cppString = text => `"${text.replaceAll('\\', '\\\\').replaceAll('"', '\\"')}"`;

export function swiftCatalog(icons) {
  const rows = icons.map(icon => `        Icon(name: ${icon.ios ? swiftString(icon.ios) : 'nil'}, label: ${swiftString(icon.name)}, meaning: ${swiftString(icon.meaning)}, preview: ${swiftString(previewName(icon))}),`);
  return `// Generated by tools/app-icons.mjs from branding/app-icons/icons.json. Do not edit: change the list and run \`node tools/app-icons.mjs sync\`.
extension AppIconSheet {
    /// Every app icon in shelf order: the main icon (name nil) first, then the alternates declared in project.yml.
    static let icons: [Icon] = [
${rows.join('\n')}
    ]
}
`;
}

export function cppCatalog(icons) {
  const rows = icons.map(icon => `    {${icon.desktopCode}, ${cppString(icon.id)}, u${cppString(icon.name)}, u${cppString(icon.meaning)}, ${cppString(`${icon.id}.png`)}},`);
  return `// Copyright 2026 Crescent Authors. MIT License.
// Generated by tools/app-icons.mjs from branding/app-icons/icons.json. Do not edit: change the list and run \`node tools/app-icons.mjs sync\`.
#pragma once
#include <array>
#include <string_view>
namespace crescent {
// One app icon. \`code\` is what Local State stores (crescent.app_icon.prism_style) and is never reused; 0 is "Match Colour Mode", which is
// not an icon. \`resource\` is the 512 px PNG's name in the generated app_icon_resources.h.
struct AppIconEntry {
  int code;
  std::string_view id;
  std::u16string_view name;
  std::u16string_view meaning;
  std::string_view resource;
};
// In shelf order, the order the Settings grid shows.
inline constexpr std::array<AppIconEntry, ${icons.length}> kAppIcons = {{
${rows.join('\n')}
}};
}  // namespace crescent
`;
}

/** The PNGs BUILD.gn embeds (relative to chromium/crescent), so adding an icon needs no edit there. */
export function gnList(icons) {
  return `# Copyright 2026 Crescent Authors. MIT License.
# Generated by tools/app-icons.mjs from branding/app-icons/icons.json. Do not edit: change the list and run \`node tools/app-icons.mjs sync\`.
# The desktop app icons BUILD.gn embeds into app_icon_resources.h.
app_icon_files = [
${icons.map(icon => `  "app_icons/${icon.id}.png",`).join('\n')}
]
`;
}

/**
 * chromium/crescent/PROVENANCE.json with the entries for the generated desktop files set to what icons.json produces (and the entries of icons
 * it no longer lists removed); every other entry is kept as it is. Returns the new text.
 */
export function provenanceText(icons, previous) {
  const manifest = JSON.parse(previous);
  const files = Object.fromEntries(Object.entries(manifest.files).filter(([path]) => !/^app_icons\/[a-z0-9]+\.png$/.test(path)));
  files['app_icon_catalog.h'] = {provenance: 'crescent'};
  files['app_icons.gni'] = {provenance: 'crescent'};
  for (const icon of icons) {
    files[`app_icons/${icon.id}.png`] = {
      provenance: 'third-party',
      license: 'MIT License (original Crescent artwork)',
      source: `derived by tools/app-icons.mjs from branding/app-icons/masters/${icon.id}.png`,
    };
  }
  manifest.files = Object.fromEntries(Object.entries(files).sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0)));
  return `${JSON.stringify(manifest, null, 2)}\n`;
}

export function projectLine(icons, previous) {
  const names = icons.filter(icon => icon.ios).map(icon => icon.ios).join(' ');
  return previous.replace(ALTERNATE_LINE, (_, key) => `${key} ${names}`);
}

const appIconContents = file => `{
  "images" : [
    { "filename" : "${file}", "idiom" : "universal", "platform" : "ios", "size" : "1024x1024" }
  ],
  "info" : { "author" : "xcode", "version" : 1 }
}
`;

const previewContents = file => `{
  "images" : [
    {
      "filename" : "${file}",
      "idiom" : "universal"
    }
  ],
  "info" : {
    "author" : "xcode",
    "version" : 1
  }
}
`;

const xmlEscape = text => text.replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;');
// Android string resources need a backslash before an apostrophe.
const androidText = text => xmlEscape(text).replaceAll("'", "\\'");

export function androidValues(icons) {
  const item = (tag, value) => `        <${tag}>${value}</${tag}>`;
  return `<?xml version="1.0" encoding="utf-8"?>
<!-- Generated by tools/app-icons.mjs from branding/app-icons/icons.json. Do not edit. -->
<resources>
${icons.map(icon => `    <color name="ic_launcher_${icon.id}_background">${icon.androidBackground.toUpperCase()}</color>`).join('\n')}
    <string-array name="crescent_app_icon_ids">
${icons.map(icon => item('item', icon.id)).join('\n')}
    </string-array>
    <string-array name="crescent_app_icon_names">
${icons.map(icon => item('item', androidText(icon.name))).join('\n')}
    </string-array>
    <string-array name="crescent_app_icon_meanings">
${icons.map(icon => item('item', androidText(icon.meaning))).join('\n')}
    </string-array>
</resources>
`;
}

export function androidAdaptive(icon) {
  return `<?xml version="1.0" encoding="utf-8"?>
<!-- Generated by tools/app-icons.mjs from branding/app-icons/icons.json. Do not edit. -->
<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">
    <background android:drawable="@color/ic_launcher_${icon.id}_background"/>
    <foreground android:drawable="@mipmap/ic_launcher_${icon.id}_foreground"/>
</adaptive-icon>
`;
}

// ---------------------------------------------------------------------------------------------------------------------------------
// What the tree must contain

/**
 * The derived files for an icon list. `text` maps a path to its exact content; `copies` are byte copies of a master; `images` are
 * rendered from a master by `kind` (preview | desktop) at `px`.
 */
export function plan(icons) {
  const text = new Map(), copies = [], images = [];
  for (const icon of icons) {
    const asset = assetName(icon);
    const master = `${MASTERS}/${icon.id}.png`;
    copies.push({from: master, to: `${XCASSETS}/${asset}.appiconset/${asset}.png`});
    text.set(`${XCASSETS}/${asset}.appiconset/Contents.json`, appIconContents(`${asset}.png`));
    images.push({kind: 'preview', from: master, to: `${XCASSETS}/${previewName(icon)}.imageset/${previewName(icon)}.png`, px: PREVIEW_PX});
    text.set(`${XCASSETS}/${previewName(icon)}.imageset/Contents.json`, previewContents(`${previewName(icon)}.png`));
    images.push({kind: 'desktop', from: master, to: `${DESKTOP_DIR}/${icon.id}.png`, px: DESKTOP_PX});
  }
  text.set(SWIFT_CATALOG, swiftCatalog(icons));
  text.set(CPP_CATALOG, cppCatalog(icons));
  text.set(GN_LIST, gnList(icons));
  return {text, copies, images};
}

/** The Android files for an icon list, relative to a res directory. */
export function androidPlan(icons) {
  const text = new Map([['values/crescent_app_icons.xml', androidValues(icons)]]);
  const images = [];
  for (const icon of icons) {
    const master = `${MASTERS}/${icon.id}.png`;
    text.set(`mipmap-anydpi-v26/ic_launcher_${icon.id}.xml`, androidAdaptive(icon));
    text.set(`mipmap-anydpi-v26/ic_launcher_${icon.id}_round.xml`, androidAdaptive(icon));
    for (const [density, scale] of DENSITIES) {
      images.push({kind: 'launcher-square', from: master, to: `mipmap-${density}/ic_launcher_${icon.id}.png`, px: 48 * scale});
      images.push({kind: 'launcher-round', from: master, to: `mipmap-${density}/ic_launcher_${icon.id}_round.png`, px: 48 * scale});
      images.push({kind: 'foreground', from: master, to: `mipmap-${density}/ic_launcher_${icon.id}_foreground.png`, px: 108 * scale});
    }
  }
  return {text, images};
}

const pngSize = bytes => {
  const signature = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);
  if (bytes.length < 26 || !bytes.subarray(0, 8).equals(signature) || bytes.toString('latin1', 12, 16) !== 'IHDR') return null;
  return {width: bytes.readUInt32BE(16), height: bytes.readUInt32BE(20), colourType: bytes[25]};
};

function listFiles(root, prefix) {
  const base = join(root, prefix);
  if (!existsSync(base)) return [];
  const found = [];
  for (const entry of readdirSync(base, {withFileTypes: true})) {
    const rel = `${prefix}/${entry.name}`;
    if (entry.isDirectory()) found.push(...listFiles(root, rel));
    else if (entry.name !== '.DS_Store') found.push(rel);
  }
  return found.sort();
}

const sortedObject = map => Object.fromEntries([...map.entries()].sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0)));

// ---------------------------------------------------------------------------------------------------------------------------------
// check

/** Every way the tree is out of step with icons.json and the lock, as messages. Empty means in step. Needs no image tools. */
export function check(root = DEFAULT_ROOT) {
  const problems = [];
  let icons;
  try {
    icons = loadList(root);
  } catch (error) {
    return [error.message];
  }
  let lock = null;
  try {
    lock = JSON.parse(readText(join(root, LOCK)));
  } catch {
    problems.push(`${LOCK} is missing or not JSON: run \`node tools/app-icons.mjs sync\``);
  }
  const expected = plan(icons);
  const derivedPaths = new Set([...expected.text.keys(), ...expected.copies.map(c => c.to), ...expected.images.map(i => i.to)]);
  const masterPaths = new Set(icons.map(icon => `${MASTERS}/${icon.id}.png`));

  // Masters: present, opaque, 1024 square, and as locked.
  for (const master of masterPaths) {
    const path = join(root, master);
    if (!existsSync(path)) { problems.push(`${master} is missing`); continue; }
    const size = pngSize(readFileSync(path));
    if (!size || size.width !== MASTER_PX || size.height !== MASTER_PX) problems.push(`${master} must be a ${MASTER_PX} x ${MASTER_PX} PNG`);
    else if (size.colourType === 4 || size.colourType === 6) problems.push(`${master} must be opaque (no alpha channel)`);
    if (lock && lock.masters?.[master] !== fileHash(path)) problems.push(`${master} changed since the last sync (or was never synced): run \`node tools/app-icons.mjs sync\``);
  }
  for (const file of listFiles(root, MASTERS)) {
    if (!masterPaths.has(file)) problems.push(`${file} is not listed in icons.json`);
  }
  if (lock) {
    for (const key of Object.keys(lock.masters ?? {})) if (!masterPaths.has(key)) problems.push(`${LOCK} locks ${key}, which icons.json does not list`);
    for (const key of Object.keys(lock.derived ?? {})) if (!derivedPaths.has(key)) problems.push(`${LOCK} locks ${key}, which icons.json does not produce`);
  }

  // Derived files: present, as locked, and the right size.
  for (const path of derivedPaths) {
    const full = join(root, path);
    if (!existsSync(full)) { problems.push(`${path} is missing: run \`node tools/app-icons.mjs sync\``); continue; }
    if (lock && lock.derived?.[path] !== fileHash(full)) problems.push(`${path} differs from ${LOCK}: run \`node tools/app-icons.mjs sync\``);
  }
  for (const {from, to} of expected.copies) {
    if (existsSync(join(root, from)) && existsSync(join(root, to)) && fileHash(join(root, from)) !== fileHash(join(root, to))) {
      problems.push(`${to} is not a byte-for-byte copy of ${from}`);
    }
  }
  for (const {to, px} of expected.images) {
    if (!existsSync(join(root, to))) continue;
    const size = pngSize(readFileSync(join(root, to)));
    if (!size || size.width !== px || size.height !== px) problems.push(`${to} must be a ${px} x ${px} PNG`);
  }
  for (const [path, content] of expected.text) {
    if (existsSync(join(root, path)) && readText(join(root, path)) !== content) problems.push(`${path} differs from what icons.json generates: run \`node tools/app-icons.mjs sync\``);
  }

  // project.yml
  if (existsSync(join(root, PROJECT_YML))) {
    const current = readText(join(root, PROJECT_YML));
    if (!ALTERNATE_LINE.test(current)) problems.push(`${PROJECT_YML} has no ASSETCATALOG_COMPILER_ALTERNATE_APPICON_NAMES line`);
    else if (projectLine(icons, current) !== current) problems.push(`${PROJECT_YML} lists different alternate icons than icons.json: run \`node tools/app-icons.mjs sync\``);
  } else {
    problems.push(`${PROJECT_YML} is missing`);
  }

  if (existsSync(join(root, PROVENANCE))) {
    const current = readText(join(root, PROVENANCE));
    if (provenanceText(icons, current) !== current) problems.push(`${PROVENANCE} does not list the generated icon files as icons.json produces them: run \`node tools/app-icons.mjs sync\``);
  }

  // Anything that exists but is not listed.
  for (const file of listFiles(root, DESKTOP_DIR)) {
    if (!derivedPaths.has(file)) problems.push(`${file} exists but icons.json does not list it`);
  }
  const catalogDir = join(root, XCASSETS);
  if (existsSync(catalogDir)) {
    const known = new Set(icons.flatMap(icon => [`${assetName(icon)}.appiconset`, `${previewName(icon)}.imageset`]));
    for (const entry of readdirSync(catalogDir)) {
      if ((entry.endsWith('.appiconset') || /Preview\.imageset$/.test(entry)) && !known.has(entry)) problems.push(`${XCASSETS}/${entry} exists but icons.json does not list it`);
    }
    for (const entry of known) {
      for (const file of listFiles(root, `${XCASSETS}/${entry}`)) if (!derivedPaths.has(file)) problems.push(`${file} exists but icons.json does not produce it`);
    }
  }

  // Android, once there is a project.
  if (existsSync(join(root, ANDROID_DIR)) && statSync(join(root, ANDROID_DIR)).isDirectory()) {
    const section = lock?.android;
    if (!section || typeof section.resDir !== 'string') {
      problems.push(`${ANDROID_DIR}/ exists but ${LOCK} has no android section: run \`node tools/app-icons.mjs sync --android-res <res dir>\``);
    } else {
      const wanted = androidPlan(icons);
      const paths = new Set([...wanted.text.keys(), ...wanted.images.map(i => i.to)]);
      for (const path of paths) {
        const full = join(root, section.resDir, path);
        if (!existsSync(full)) { problems.push(`${section.resDir}/${path} is missing: run sync`); continue; }
        if (section.files?.[path] !== fileHash(full)) problems.push(`${section.resDir}/${path} differs from ${LOCK}: run sync`);
      }
      for (const [path, content] of wanted.text) {
        const full = join(root, section.resDir, path);
        if (existsSync(full) && readText(full) !== content) problems.push(`${section.resDir}/${path} differs from what icons.json generates: run sync`);
      }
      for (const key of Object.keys(section.files ?? {})) if (!paths.has(key)) problems.push(`${LOCK} locks ${key}, which icons.json does not produce for Android`);
      for (const file of listFiles(root, section.resDir)) {
        const rel = file.slice(section.resDir.length + 1);
        if (/^mipmap-[a-z0-9-]+\/ic_launcher_[a-z0-9]+(_round|_foreground)?\.(png|xml)$/.test(rel) && !paths.has(rel)) problems.push(`${file} exists but icons.json does not list it`);
      }
    }
  }
  return problems;
}

// ---------------------------------------------------------------------------------------------------------------------------------
// sync

/** Renders images with tools/app-icons-image.swift. macOS only. */
export function macRenderer(root = DEFAULT_ROOT) {
  if (process.platform !== 'darwin') throw new Error('sync renders images with CoreGraphics and needs macOS; `check` runs anywhere');
  const scratch = mkdtempSync(join(tmpdir(), 'app-icons-'));
  const binary = join(scratch, 'app-icons-image');
  const built = spawnSync('swiftc', ['-O', join(root, 'tools/app-icons-image.swift'), '-o', binary], {encoding: 'utf8'});
  if (built.status !== 0) throw new Error(`swiftc failed:\n${built.stderr}`);
  const render = ({kind, from, to, px}) => {
    const command = {preview: ['scale'], desktop: ['desktop'], 'launcher-square': ['launcher'], 'launcher-round': ['launcher'], foreground: ['foreground']}[kind];
    const shape = kind === 'launcher-square' ? ['square'] : kind === 'launcher-round' ? ['round'] : [];
    const ran = spawnSync(binary, [...command, from, to, String(px), ...shape], {encoding: 'utf8'});
    if (ran.status !== 0) throw new Error(`rendering ${to} failed: ${ran.stderr}`);
  };
  render.cleanup = () => rmSync(scratch, {recursive: true, force: true});
  return render;
}

function ensureFile(path, content) {
  mkdirSync(dirname(path), {recursive: true});
  if (typeof content === 'string' && existsSync(path) && readText(path) === content) return;
  writeFileSync(path, content);
}

function removeUnlisted(root, icons) {
  const known = new Set(icons.flatMap(icon => [`${assetName(icon)}.appiconset`, `${previewName(icon)}.imageset`]));
  const catalogDir = join(root, XCASSETS);
  if (existsSync(catalogDir)) {
    for (const entry of readdirSync(catalogDir)) {
      if ((entry.endsWith('.appiconset') || /Preview\.imageset$/.test(entry)) && !known.has(entry)) rmSync(join(catalogDir, entry), {recursive: true, force: true});
    }
  }
  const wanted = new Set(icons.map(icon => `${icon.id}.png`));
  const desktop = join(root, DESKTOP_DIR);
  if (existsSync(desktop)) for (const entry of readdirSync(desktop)) if (!wanted.has(entry)) rmSync(join(desktop, entry), {force: true});
}

/**
 * Regenerates every derived file and the lock. `render` draws one image ({kind, from, to, px}, both paths absolute);
 * the default needs macOS. `androidRes` is an absolute res directory, or null.
 */
export function sync(root = DEFAULT_ROOT, {render, androidRes = null} = {}) {
  const icons = loadList(root);
  for (const icon of icons) {
    const master = join(root, `${MASTERS}/${icon.id}.png`);
    if (!existsSync(master)) throw new Error(`${MASTERS}/${icon.id}.png is missing`);
    const size = pngSize(readFileSync(master));
    if (!size || size.width !== MASTER_PX || size.height !== MASTER_PX) throw new Error(`${MASTERS}/${icon.id}.png must be a ${MASTER_PX} x ${MASTER_PX} PNG`);
    if (size.colourType === 4 || size.colourType === 6) throw new Error(`${MASTERS}/${icon.id}.png must be opaque (no alpha channel)`);
  }
  const draw = render ?? macRenderer(root);
  try {
    removeUnlisted(root, icons);
    const wanted = plan(icons);
    for (const [path, content] of wanted.text) ensureFile(join(root, path), content);
    for (const {from, to} of wanted.copies) { mkdirSync(dirname(join(root, to)), {recursive: true}); copyFileSync(join(root, from), join(root, to)); }
    for (const image of wanted.images) { mkdirSync(dirname(join(root, image.to)), {recursive: true}); draw({...image, from: join(root, image.from), to: join(root, image.to)}); }
    if (existsSync(join(root, PROJECT_YML))) {
      const current = readText(join(root, PROJECT_YML));
      if (!ALTERNATE_LINE.test(current)) throw new Error(`${PROJECT_YML} has no ASSETCATALOG_COMPILER_ALTERNATE_APPICON_NAMES line`);
      ensureFile(join(root, PROJECT_YML), projectLine(icons, current));
    }

    if (existsSync(join(root, PROVENANCE))) ensureFile(join(root, PROVENANCE), provenanceText(icons, readText(join(root, PROVENANCE))));

    const lock = {
      description: 'sha256 of every master and every file derived from it. Written by `node tools/app-icons.mjs sync`; never edit by hand. `check` compares the tree with it.',
      schemaVersion: 1,
      masters: sortedObject(new Map(icons.map(icon => [`${MASTERS}/${icon.id}.png`, fileHash(join(root, `${MASTERS}/${icon.id}.png`))]))),
      derived: sortedObject(new Map([...wanted.text.keys(), ...wanted.copies.map(c => c.to), ...wanted.images.map(i => i.to)].map(path => [path, fileHash(join(root, path))]))),
    };

    let resDir = androidRes ? resolve(androidRes) : null;
    if (!resDir) {
      let previous = null;
      try { previous = JSON.parse(readText(join(root, LOCK))).android?.resDir; } catch { /* no lock yet */ }
      if (previous && existsSync(join(root, previous))) resDir = join(root, previous);
      else if (existsSync(join(root, ANDROID_DEFAULT_RES))) resDir = join(root, ANDROID_DEFAULT_RES);
    }
    if (resDir) {
      const android = androidPlan(icons);
      for (const [path, content] of android.text) ensureFile(join(resDir, path), content);
      for (const image of android.images) { mkdirSync(dirname(join(resDir, image.to)), {recursive: true}); draw({...image, from: join(root, image.from), to: join(resDir, image.to)}); }
      const inside = !relative(root, resDir).startsWith('..');
      lock.android = {
        resDir: inside ? posix(relative(root, resDir)) : null,
        files: sortedObject(new Map([...android.text.keys(), ...android.images.map(i => i.to)].map(path => [path, fileHash(join(resDir, path))]))),
      };
    }
    writeFileSync(join(root, LOCK), `${JSON.stringify(lock, null, 2)}\n`);
    return {icons: icons.length, android: Boolean(resDir)};
  } finally {
    if (!render && draw.cleanup) draw.cleanup();
  }
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Command line

function main(argv) {
  const [command, ...rest] = argv;
  if (command === 'check') {
    const problems = check(DEFAULT_ROOT);
    if (problems.length) {
      console.error(`app-icons: ${problems.length} problem(s):\n  ${problems.join('\n  ')}`);
      return 1;
    }
    console.log('app-icons: ok');
    return 0;
  }
  if (command === 'sync') {
    let androidRes = null;
    for (let i = 0; i < rest.length; i++) {
      if (rest[i] === '--android-res' && rest[i + 1]) androidRes = rest[++i];
      else { console.error(`unknown argument ${rest[i]}`); return 2; }
    }
    try {
      const result = sync(DEFAULT_ROOT, {androidRes});
      console.log(`app-icons: synced ${result.icons} icons${result.android ? ' and the Android resources' : ''}`);
      return 0;
    } catch (error) {
      console.error(`app-icons: ${error.message}`);
      return 1;
    }
  }
  console.error('usage: node tools/app-icons.mjs sync [--android-res <res dir>] | check');
  return 2;
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) process.exitCode = main(process.argv.slice(2));
