// Copyright 2026 Crescent Authors. MIT License.
// The shared app icon set: tools/app-icons.mjs, branding/app-icons/. Runs on any system: it needs no image tools, because the tests
// that run `sync` use a fake renderer that writes placeholder PNGs of the right size.
import assert from 'node:assert/strict';
import {cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {dirname, join} from 'node:path';
import test from 'node:test';
import {fileURLToPath} from 'node:url';
import {check, listProblems, plan, androidPlan, sync, swiftCatalog, cppCatalog, projectLine, loadList, DEFAULT_ROOT, MASTER_PX} from '../tools/app-icons.mjs';

const REAL = join(dirname(fileURLToPath(import.meta.url)), '..');

/** A PNG header (signature + IHDR) of a given size, then bytes that make the file unique: enough for everything `check` reads. */
function png(size, salt, colourType = 2) {
  const header = Buffer.alloc(33);
  Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]).copy(header, 0);
  header.writeUInt32BE(13, 8);
  header.write('IHDR', 12, 'latin1');
  header.writeUInt32BE(size, 16);
  header.writeUInt32BE(size, 20);
  header[24] = 8;
  header[25] = colourType;
  return Buffer.concat([header, Buffer.from(String(salt))]);
}

const fakeRender = ({from, to, px}) => writeFileSync(to, png(px, readFileSync(from).length + readFileSync(from).subarray(33).toString()));

const LIST = [
  {id: 'prism', name: 'Prism', meaning: 'The original.', ios: null, desktopCode: 1, androidBackground: '#0B0D14', default: true},
  {id: 'mono', name: 'Mono', meaning: 'Quiet and silver.', ios: 'IconMono', desktopCode: 2, androidBackground: '#14161F'},
  {id: 'keycap', name: 'Keycap', meaning: "The home key, in a moon you'd build.", ios: 'IconKeycap', desktopCode: 3, androidBackground: '#EAE4D8'},
];

function fixture() {
  const root = mkdtempSync(join(tmpdir(), 'app-icons-test-'));
  mkdirSync(join(root, 'branding/app-icons/masters'), {recursive: true});
  mkdirSync(join(root, 'ios'), {recursive: true});
  writeFileSync(join(root, 'branding/app-icons/icons.json'), JSON.stringify({icons: LIST}));
  LIST.forEach((icon, i) => writeFileSync(join(root, `branding/app-icons/masters/${icon.id}.png`), png(MASTER_PX, `master ${icon.id} ${i}`)));
  mkdirSync(join(root, 'chromium/crescent'), {recursive: true});
  writeFileSync(join(root, 'chromium/crescent/PROVENANCE.json'), `${JSON.stringify({schemaVersion: 1, files: {'BUILD.gn': {provenance: 'crescent'}, 'app_icons/old.png': {provenance: 'crescent'}}}, null, 2)}\n`);
  writeFileSync(join(root, 'ios/project.yml'), 'settings:\n  base:\n    ASSETCATALOG_COMPILER_ALTERNATE_APPICON_NAMES: IconOld\n    OTHER: 1\n');
  sync(root, {render: fakeRender});
  return root;
}

const edit = (root, path, change) => writeFileSync(join(root, path), change(readFileSync(join(root, path))));

test('the real tree is in step: every master, derived file, generated text and project.yml line', () => {
  assert.deepEqual(check(DEFAULT_ROOT), []);
});

test('the real list has the shelf in the agreed order and stable desktop codes', () => {
  const icons = loadList(REAL);
  assert.deepEqual(icons.map(icon => icon.id), ['prism', 'mono', 'daybreak', 'world', 'orbit', 'aurora', 'glass', 'pixel', 'signature',
    'keycap', 'sticker', 'keyframe', 'screentone', 'overprint', 'tuft']);
  assert.equal(icons.find(icon => icon.id === 'prism').desktopCode, 1);
  assert.equal(icons.find(icon => icon.id === 'mono').desktopCode, 2);
  assert.deepEqual(['keycap', 'sticker', 'keyframe', 'screentone', 'overprint', 'tuft'].map(id => icons.find(icon => icon.id === id).desktopCode), [3, 4, 5, 6, 7, 8]);
  // The iOS names people already chose must not change.
  assert.deepEqual(icons.filter(icon => ['mono', 'daybreak', 'world', 'orbit', 'aurora', 'glass', 'pixel', 'signature'].includes(icon.id)).map(icon => icon.ios),
    ['IconMono', 'IconDaybreak', 'IconWorld', 'IconOrbit', 'IconAurora', 'IconGlass', 'IconPixel', 'IconSignature']);
});

test('a synced fixture passes check', () => {
  const root = fixture();
  try { assert.deepEqual(check(root), []); } finally { rmSync(root, {recursive: true, force: true}); }
});

test('generated text: the shelf, the C++ catalogue and the project.yml line', () => {
  const root = fixture();
  try {
    const swift = readFileSync(join(root, 'ios/CrescentMobile/UI/AppIconCatalog.swift'), 'utf8');
    assert.match(swift, /Icon\(name: nil, label: "Prism", meaning: "The original\.", preview: "AppIconPreview"\)/);
    assert.match(swift, /Icon\(name: "IconKeycap", label: "Keycap"/);
    const header = readFileSync(join(root, 'chromium/crescent/app_icon_catalog.h'), 'utf8');
    assert.match(header, /^\/\/ Copyright 2026 Crescent Authors\. MIT License\./);
    assert.match(header, /\{3, "keycap", u"Keycap", u"The home key, in a moon you'd build\.", "keycap\.png"\}/);
    assert.match(header, /std::array<AppIconEntry, 3>/);
    assert.match(readFileSync(join(root, 'chromium/crescent/app_icons.gni'), 'utf8'), /app_icon_files = \[\n {2}"app_icons\/prism\.png",\n {2}"app_icons\/mono\.png",\n {2}"app_icons\/keycap\.png",\n\]/);
    assert.match(readFileSync(join(root, 'ios/project.yml'), 'utf8'), /ALTERNATE_APPICON_NAMES: IconMono IconKeycap\n {4}OTHER: 1/);
    assert.equal(readFileSync(join(root, 'ios/CrescentMobile/Resources/Assets.xcassets/IconMono.appiconset/IconMono.png')).toString('latin1'),
      readFileSync(join(root, 'branding/app-icons/masters/mono.png')).toString('latin1'), 'the iOS icon is a byte copy of the master');
    assert.ok(existsSync(join(root, 'chromium/crescent/app_icons/prism.png')));
  } finally { rmSync(root, {recursive: true, force: true}); }
});

test('check fails when a master changes without a sync', () => {
  const root = fixture();
  try {
    edit(root, 'branding/app-icons/masters/mono.png', bytes => Buffer.concat([bytes, Buffer.from('x')]));
    assert.match(check(root).join('\n'), /masters\/mono\.png changed since the last sync/);
  } finally { rmSync(root, {recursive: true, force: true}); }
});

test('check fails on a missing master, a missing derived file and an edited derived file', () => {
  for (const [path, change, expected] of [
    ['branding/app-icons/masters/keycap.png', null, /masters\/keycap\.png is missing/],
    ['chromium/crescent/app_icons/mono.png', null, /app_icons\/mono\.png is missing/],
    ['ios/CrescentMobile/Resources/Assets.xcassets/IconMonoPreview.imageset/IconMonoPreview.png', b => Buffer.concat([b, Buffer.from('!')]), /differs from branding\/app-icons\/derived\.lock\.json/],
    ['ios/CrescentMobile/UI/AppIconCatalog.swift', b => Buffer.from(b.toString().replace('Mono', 'Moon')), /differs from what icons\.json generates/],
    ['chromium/crescent/app_icon_catalog.h', b => Buffer.from(b.toString().replace('3, "keycap"', '9, "keycap"')), /differs from what icons\.json generates/],
  ]) {
    const root = fixture();
    try {
      if (change) edit(root, path, change); else rmSync(join(root, path));
      assert.match(check(root).join('\n'), expected, path);
    } finally { rmSync(root, {recursive: true, force: true}); }
  }
});

test('sync keeps the provenance manifest in step: new entries, no stale ones, other entries untouched', () => {
  const root = fixture();
  try {
    const manifest = JSON.parse(readFileSync(join(root, 'chromium/crescent/PROVENANCE.json'), 'utf8')).files;
    assert.deepEqual(Object.keys(manifest), ['BUILD.gn', 'app_icon_catalog.h', 'app_icons.gni', 'app_icons/keycap.png', 'app_icons/mono.png', 'app_icons/prism.png']);
    assert.equal(manifest['app_icons/mono.png'].provenance, 'third-party');
    edit(root, 'chromium/crescent/PROVENANCE.json', b => Buffer.from(b.toString().replace('"app_icons/mono.png"', '"app_icons/moon.png"')));
    assert.match(check(root).join('\n'), /PROVENANCE\.json does not list the generated icon files/);
  } finally { rmSync(root, {recursive: true, force: true}); }
});

test('check fails when project.yml lists other icons than icons.json', () => {
  const root = fixture();
  try {
    edit(root, 'ios/project.yml', b => Buffer.from(b.toString().replace('IconMono IconKeycap', 'IconMono')));
    assert.match(check(root).join('\n'), /project\.yml lists different alternate icons/);
  } finally { rmSync(root, {recursive: true, force: true}); }
});

test('check fails on an icon the list does not name', () => {
  const root = fixture();
  try {
    mkdirSync(join(root, 'ios/CrescentMobile/Resources/Assets.xcassets/IconStray.appiconset'), {recursive: true});
    writeFileSync(join(root, 'chromium/crescent/app_icons/stray.png'), 'x');
    writeFileSync(join(root, 'branding/app-icons/masters/stray.png'), 'x');
    const out = check(root).join('\n');
    assert.match(out, /IconStray\.appiconset exists but icons\.json does not list it/);
    assert.match(out, /app_icons\/stray\.png exists but icons\.json does not list it/);
    assert.match(out, /masters\/stray\.png is not listed in icons\.json/);
  } finally { rmSync(root, {recursive: true, force: true}); }
});

test('adding an icon to the list without a sync fails; syncing fixes it and removes a dropped icon', () => {
  const root = fixture();
  try {
    const next = [...LIST, {id: 'tuft', name: 'Tuft', meaning: 'A rug.', ios: 'IconTuft', desktopCode: 4, androidBackground: '#BE4C2C'}];
    writeFileSync(join(root, 'branding/app-icons/icons.json'), JSON.stringify({icons: next}));
    writeFileSync(join(root, 'branding/app-icons/masters/tuft.png'), png(MASTER_PX, 'tuft'));
    assert.match(check(root).join('\n'), /IconTuft\.appiconset\/IconTuft\.png is missing|masters\/tuft\.png changed since the last sync/);
    sync(root, {render: fakeRender});
    assert.deepEqual(check(root), []);
    writeFileSync(join(root, 'branding/app-icons/icons.json'), JSON.stringify({icons: LIST}));
    rmSync(join(root, 'branding/app-icons/masters/tuft.png'));
    sync(root, {render: fakeRender});
    assert.deepEqual(check(root), []);
    assert.ok(!existsSync(join(root, 'chromium/crescent/app_icons/tuft.png')));
    assert.ok(!existsSync(join(root, 'ios/CrescentMobile/Resources/Assets.xcassets/IconTuft.appiconset')));
  } finally { rmSync(root, {recursive: true, force: true}); }
});

test('a master with an alpha channel or the wrong size is refused', () => {
  const root = fixture();
  try {
    writeFileSync(join(root, 'branding/app-icons/masters/mono.png'), png(MASTER_PX, 'a', 6));
    assert.match(check(root).join('\n'), /mono\.png must be opaque/);
    assert.throws(() => sync(root, {render: fakeRender}), /must be opaque/);
    writeFileSync(join(root, 'branding/app-icons/masters/mono.png'), png(512, 'a'));
    assert.throws(() => sync(root, {render: fakeRender}), /must be a 1024 x 1024 PNG/);
  } finally { rmSync(root, {recursive: true, force: true}); }
});

test('the list is validated: duplicates, bad codes, a wrong default', () => {
  const bad = (change, expected) => {
    const list = {icons: structuredClone(LIST)};
    change(list.icons);
    assert.match(listProblems(list).join('\n'), expected);
  };
  bad(icons => { icons[2].id = 'mono'; }, /duplicate id/);
  bad(icons => { icons[2].desktopCode = 2; }, /duplicate desktopCode/);
  bad(icons => { icons[1].desktopCode = 5; }, /mono must have desktopCode 2/);
  bad(icons => { icons[2].androidBackground = 'red'; }, /androidBackground/);
  bad(icons => { icons[2].ios = 'Keycap'; }, /"ios" must be Icon<Name>/);
  bad(icons => { icons[2].meaning = 'No full stop'; }, /meaning/);
  bad(icons => { icons[0].default = undefined; icons[0].ios = 'IconPrism'; }, /exactly one icon must be the default|prism must be the default/);
  assert.deepEqual(listProblems({icons: LIST}), []);
});

test('Android: an android/ project makes check demand synced resources, and then guards them', () => {
  const root = fixture();
  try {
    mkdirSync(join(root, 'android/app/src/main/res'), {recursive: true});
    assert.match(check(root).join('\n'), /has no android section/);
    sync(root, {render: fakeRender, androidRes: join(root, 'android/app/src/main/res')});
    assert.deepEqual(check(root), []);
    const lock = JSON.parse(readFileSync(join(root, 'branding/app-icons/derived.lock.json'), 'utf8'));
    assert.equal(lock.android.resDir, 'android/app/src/main/res');
    const res = 'android/app/src/main/res';
    for (const path of ['mipmap-xxxhdpi/ic_launcher_mono.png', 'mipmap-xxxhdpi/ic_launcher_mono_round.png', 'mipmap-mdpi/ic_launcher_mono_foreground.png',
      'mipmap-anydpi-v26/ic_launcher_mono.xml', 'values/crescent_app_icons.xml']) assert.ok(existsSync(join(root, res, path)), path);
    // 48 dp launcher and 108 dp adaptive layer at each density.
    assert.equal(readFileSync(join(root, res, 'mipmap-xxhdpi/ic_launcher_mono.png')).readUInt32BE(16), 144);
    assert.equal(readFileSync(join(root, res, 'mipmap-xxhdpi/ic_launcher_mono_foreground.png')).readUInt32BE(16), 324);
    const values = readFileSync(join(root, res, 'values/crescent_app_icons.xml'), 'utf8');
    assert.match(values, /<color name="ic_launcher_keycap_background">#EAE4D8<\/color>/);
    assert.match(values, /The home key, in a moon you\\'d build\./);
    edit(root, `${res}/mipmap-hdpi/ic_launcher_mono.png`, b => Buffer.concat([b, Buffer.from('!')]));
    assert.match(check(root).join('\n'), /ic_launcher_mono\.png differs from/);
  } finally { rmSync(root, {recursive: true, force: true}); }
});

test('plans are pure and complete', () => {
  const icons = loadList(REAL);
  const wanted = plan(icons);
  assert.equal(wanted.copies.length, icons.length);
  assert.equal(wanted.images.filter(image => image.kind === 'desktop').length, icons.length);
  assert.equal(androidPlan(icons).images.length, icons.length * 5 * 3);
  assert.equal(swiftCatalog(icons), swiftCatalog(icons));
  assert.ok(cppCatalog(icons).includes(`std::array<AppIconEntry, ${icons.length}>`));
  assert.equal(projectLine(icons, 'x:\n  ASSETCATALOG_COMPILER_ALTERNATE_APPICON_NAMES: old\n'), `x:\n  ASSETCATALOG_COMPILER_ALTERNATE_APPICON_NAMES: ${icons.filter(i => i.ios).map(i => i.ios).join(' ')}\n`);
});
