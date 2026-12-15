import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { check } from '../src/schemas.mjs';
import { applyCommand, loadState, newState, serializeState } from '../src/model.mjs';
import { encode } from '../src/cjson.mjs';
import { ICON_LIMITS, iconStateCeiling, canonicalIconUrl, iconDeleteCommand, iconImageKey, iconImageValue, iconOpsAllowed, iconPageKey, iconPutCommand, parseIconKey, readIconRecords } from '../src/icons.mjs';
import { describeIconRead, iconRecords as vectorsNow, samplePng } from '../scripts/vectors/icons.mjs';
import { vectors } from './helpers.mjs';

const v = vectors('icon-records.json');
const png = (b) => Buffer.from(b, 'base64');

test('icon vectors: the file is what the generator writes', () => {
  const text = JSON.stringify({ protocol: v.protocol, ...vectorsNow() }, null, 1) + '\n';
  assert.equal(readFileSync(new URL('../vectors/icon-records.json', import.meta.url), 'utf8'), text);
});

test('icon vectors: canonical addresses, UTF-8 included', () => {
  assert.ok(v.urls.some((u) => /[^\x00-\x7f]/.test(u.url)), 'an address with UTF-8 in it');
  assert.ok(v.urls.some((u) => u.canonical === null) && v.urls.some((u) => u.canonical !== null));
  for (const u of v.urls) assert.equal(canonicalIconUrl(u.url), u.canonical, u.name);
  // canonical is a fixed point
  for (const u of v.urls.filter((x) => x.canonical !== null)) assert.equal(canonicalIconUrl(u.canonical), u.canonical, u.name);
  assert.equal(canonicalIconUrl('https://example.com/a\ud800'), null, 'a lone surrogate');
  assert.equal(canonicalIconUrl(undefined), null);
  assert.equal(canonicalIconUrl(7), null);
});

test('icon vectors: page keys depend on the Profile and the canonical address only', () => {
  const key = (name) => v.pages.find((p) => p.name === name).key;
  for (const p of v.pages) {
    assert.equal(iconPageKey(p.profile, p.url), p.key, p.name);
    assert.match(p.key, /^[0-9a-f]{32}$/);
  }
  for (const p of v.badKeys) assert.equal(iconPageKey(p.profile, p.url), null, p.name);
  assert.equal(key('the same page with a fragment'), key('Profile one'));
  assert.equal(key('credentials do not make another page'), key('Profile one'));
  assert.notEqual(key('the same page in another Profile'), key('Profile one'));
  assert.notEqual(key('another page of the same host'), key('Profile one'));
  assert.notEqual(key('a UTF-8 address spelled in escapes is another page'), key('a UTF-8 address'));
  assert.equal(new Set(v.pages.map((p) => p.key)).size, v.pages.length - 2, 'two of the eight share a key with another');
});

test('icon vectors: images, values and commands', () => {
  for (const i of v.images) {
    const bytes = png(i.png);
    assert.equal(iconImageKey(bytes), i.img, i.name);
    assert.deepEqual(iconImageValue(bytes), i.value, i.name);
    assert.ok(i.valueBytes <= ICON_LIMITS.valueBytes, i.name);
    assert.deepEqual(check('icon-records.json#/$defs/image', i.value), [], i.name);
    assert.equal(i.problem, null);
  }
  for (const i of v.rejectedImages) assert.equal(iconImageValue(png(i.png)), null, i.name);
  assert.ok(v.rejectedImages.some((i) => i.problem === 'WRONG_SIZE') && v.rejectedImages.some((i) => i.problem === 'NOT_PNG') && v.rejectedImages.some((i) => i.problem === null), 'each way to fail');
  // the largest PNG that fits, and one byte more
  const fits = Buffer.alloc(ICON_LIMITS.pngBytes);
  samplePng(32, 32, 0, () => 0).copy(fits, 0, 0, 33);
  assert.notEqual(iconImageValue(fits), null);
  assert.ok(Buffer.byteLength(encode(iconImageValue(fits))) <= ICON_LIMITS.valueBytes);
  assert.equal(iconImageValue(Buffer.concat([fits, Buffer.alloc(1)])), null);
  const pageOps = v.put.ops.filter((o) => parseIconKey(o.key).kind === 'page');
  const imageOps = v.put.ops.filter((o) => parseIconKey(o.key).kind === 'image');
  assert.equal(pageOps.length, 3);
  assert.equal(imageOps.length, 2, 'an image two pages share is written once');
  for (const o of pageOps) assert.deepEqual(check('icon-records.json#/$defs/page', o.value), []);
  assert.deepEqual(check('command.json', { v: 2, id: 'c', cause: 'c', ...v.put }), []);
  assert.deepEqual(check('command.json', { v: 2, id: 'c', cause: 'c', ...v.delete }), []);
  assert.equal(v.put.actor.name, 'icon-sync');
  assert.equal(v.second.ops.length, 2, 'a changed page writes its image and its page');
  assert.equal(iconPutCommand([{ page: pageOps[0].key.slice(9), png: png(v.images[0].png) }], [v.images[0].img]).ops.length, 1, 'an image the vault has is not written again');
  assert.throws(() => iconPutCommand([{ page: pageOps[0].key.slice(9), png: png(v.rejectedImages[0].png) }]));
  assert.ok(v.delete.ops.every((o) => o.op === 'collection.delete'));
  assert.deepEqual(iconDeleteCommand(v.delete.ops.map((o) => o.key)), v.delete);
  // a settings key is at most 64 characters (6.4)
  assert.ok(`iconpage.${'0'.repeat(32)}`.length <= 64);
});

test('icon vectors: what a reader makes of records', () => {
  for (const r of v.reads) assert.deepEqual(describeIconRead(readIconRecords(r.records)), r.expect, r.name);
  const read = (name) => v.reads.find((r) => r.name === name).expect;
  assert.equal(read('an image of a wrong hash').images['0'.repeat(32)].kind, 'broken');
  assert.equal(Object.values(read('a good vault').images)[0].kind, 'live');
  assert.equal(Object.keys(read('records of other things are left out').images).length, Object.keys(read('a good vault').images).length);
  assert.equal(Object.keys(read('records of other things are left out').pages).length, Object.keys(read('a good vault').pages).length);
  assert.ok(Object.values(read('a later version of an image is kept as it is').images).some((i) => i.kind === 'newer'));
  assert.ok(Object.values(read('a later version of a page is kept as it is').pages).some((i) => i.kind === 'newer'));
  for (const name of ['an image that is not canonical base64', 'a size other than 32', 'an unknown member in an image', 'a missing member in an image', 'an image that is not an object', 'an image over 4096 bytes of value', 'an image that is not a PNG', 'a version that is not an integer']) {
    assert.ok(Object.values(read(name).images).some((i) => i.kind === 'broken'), name);
  }
  for (const name of ['a page that names no image', 'a page with an image id of upper case', 'a page with an unknown member', 'a page that is not an object']) {
    assert.ok(Object.values(read(name).pages).some((i) => i.kind === 'broken'), name);
  }
});

test('icon vectors: what a joined desktop may send', () => {
  for (const c of v.ops.allowed) assert.equal(iconOpsAllowed(c.ops), true, c.name);
  for (const c of v.ops.refused) assert.equal(iconOpsAllowed(c.ops), false, c.name);
  assert.equal(iconOpsAllowed(undefined), false);
  assert.equal(iconOpsAllowed([null]), false);
});

test('icon records: a snapshot and the tail give the records a full replay gives', () => {
  const rt = v.roundTrip;
  const apply = (state, from) => rt.commands.slice(from).forEach((c, i) => applyCommand(state, c, { seq: from + i + 1, device: 'd' }));
  const full = newState();
  apply(full, 0);
  const settings = (state) => Object.fromEntries(Object.entries(serializeState(state).collections.settings ?? {}).map(([k, r]) => [k, r.value]));
  assert.deepEqual(settings(full), rt.settings);
  assert.ok(Object.keys(rt.settings).length > 0);
  for (let cut = 0; cut <= rt.commands.length; cut++) {
    const head = newState();
    rt.commands.slice(0, cut).forEach((c, i) => applyCommand(head, c, { seq: i + 1, device: 'd' }));
    const loaded = loadState(serializeState(head), cut);
    apply(loaded, cut);
    assert.equal(encode(serializeState(loaded)), encode(serializeState(full)), `cut at ${cut}`);
  }
  // what the vault holds reads back as the icons
  const read = readIconRecords(rt.settings);
  assert.ok(Object.values(read.images).every((i) => i.kind === 'live') && Object.values(read.pages).every((p) => p.kind === 'live'));
  for (const p of Object.values(read.pages)) assert.ok(read.images[p.img], 'every page names an image the vault has');
});

test('icon headroom: icons stop 2 MiB short of the state budget', () => {
  assert.equal(ICON_LIMITS.stateHeadroomBytes, 2 * 1024 * 1024);
  assert.equal(v.limits.stateHeadroomBytes, ICON_LIMITS.stateHeadroomBytes, 'the vectors carry it');
  assert.equal(iconStateCeiling(), 14 * 1024 * 1024, 'of the 16 MiB budget (6.8)');
  assert.equal(iconStateCeiling(16 * 1024 * 1024), 16 * 1024 * 1024 - 2 * 1024 * 1024);
});
