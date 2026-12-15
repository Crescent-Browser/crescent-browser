// Copyright 2026 Crescent Authors. MIT License.
// Vectors for SPEC 6.12 (site icon records). Nothing here is signed or compressed by a library, so the file is the same every time it is generated: the sample PNGs are written byte by byte
// (zlib "stored" blocks, no compression).
import { b64 } from '../../src/b64.mjs';
import { applyCommand, loadState, newState, serializeState } from '../../src/model.mjs';
import { encode } from '../../src/cjson.mjs';
import {
  ICON_LIMITS, canonicalIconUrl, iconDeleteCommand, iconImageKey, iconImageValue, iconOpsAllowed, iconPageKey, iconPageValue, iconPutCommand, pngHeaderProblem, readIconRecords,
} from '../../src/icons.mjs';

const CRC = (() => {
  const table = [];
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    table.push(c >>> 0);
  }
  return table;
})();
const crc32 = (bytes) => {
  let c = 0xffffffff;
  for (const b of bytes) c = CRC[(c ^ b) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
};
const adler32 = (bytes) => {
  let a = 1;
  let b = 0;
  for (const x of bytes) {
    a = (a + x) % 65521;
    b = (b + a) % 65521;
  }
  return ((b << 16) | a) >>> 0;
};
const u32 = (n) => {
  const out = Buffer.alloc(4);
  out.writeUInt32BE(n >>> 0);
  return out;
};
const chunk = (type, data) => Buffer.concat([u32(data.length), Buffer.from(type, 'latin1'), data, u32(crc32(Buffer.concat([Buffer.from(type, 'latin1'), data])))]);

// A PNG of `width` x `height`, 8 bits, colour type 0 (grey) or 6 (RGBA), the pixels from `pixel(x, y)` (a number for grey, an array for RGBA).
export function samplePng(width, height, colorType, pixel) {
  const channels = colorType === 6 ? 4 : 1;
  const raw = Buffer.alloc(height * (1 + width * channels));
  let at = 0;
  for (let y = 0; y < height; y++) {
    raw[at++] = 0;
    for (let x = 0; x < width; x++) {
      const p = pixel(x, y);
      for (const channel of channels === 1 ? [p] : p) raw[at++] = channel & 0xff;
    }
  }
  const blocks = [];
  for (let from = 0; from < raw.length; from += 65535) {
    const part = raw.subarray(from, Math.min(from + 65535, raw.length));
    const header = Buffer.alloc(5);
    header[0] = from + part.length >= raw.length ? 1 : 0;
    header.writeUInt16LE(part.length, 1);
    header.writeUInt16LE(~part.length & 0xffff, 3);
    blocks.push(header, part);
  }
  const zlib = Buffer.concat([Buffer.from([0x78, 0x01]), ...blocks, u32(adler32(raw))]);
  const ihdr = Buffer.concat([u32(width), u32(height), Buffer.from([8, colorType, 0, 0, 0])]);
  return Buffer.concat([Buffer.from('89504e470d0a1a0a', 'hex'), chunk('IHDR', ihdr), chunk('IDAT', zlib), chunk('IEND', Buffer.alloc(0))]);
}

const grey = (seed) => samplePng(32, 32, 0, (x, y) => (x * 7 + y * 3 + seed * 41) % 256);
const noisy = () => {
  let s = 12345;
  return samplePng(32, 32, 6, () => {
    const out = [];
    for (let i = 0; i < 4; i++) {
      s = (s * 1103515245 + 12345) >>> 0;
      out.push(s >>> 16);
    }
    return out;
  });
};

const entry = (name, png) => ({ name, png: b64(png), img: iconImageKey(png), value: iconImageValue(png), valueBytes: iconImageValue(png) ? Buffer.byteLength(encode(iconImageValue(png))) : null, problem: pngHeaderProblem(png) });

const URLS = [
  ['an ordinary page', 'https://example.com/docs/page', 'https://example.com/docs/page'],
  ['the fragment goes', 'https://example.com/docs/page#section-2', 'https://example.com/docs/page'],
  ['an empty fragment goes', 'https://example.com/docs/page#', 'https://example.com/docs/page'],
  ['the query stays', 'https://example.com/search?q=a+b&lang=en#top', 'https://example.com/search?q=a+b&lang=en'],
  ['an empty query stays', 'https://example.com/a?', 'https://example.com/a?'],
  ['no path is /', 'https://example.com', 'https://example.com/'],
  ['no path, a query', 'https://example.com?x=1', 'https://example.com/?x=1'],
  ['no path, a fragment', 'https://example.com#x', 'https://example.com/'],
  ['scheme and host in lower case', 'HTTPS://Example.COM/Path/Case', 'https://example.com/Path/Case'],
  ['a user name and password go', 'https://user:p%40ss@example.com/private', 'https://example.com/private'],
  ['a password with @ in it', 'https://user:p@ss@example.com/x', 'https://example.com/x'],
  ['only a user name', 'http://user@example.com/', 'http://example.com/'],
  ['the default port of https goes', 'https://example.com:443/a', 'https://example.com/a'],
  ['the default port of http goes', 'http://example.com:80/a', 'http://example.com/a'],
  ['a port of the other scheme stays', 'http://example.com:443/a', 'http://example.com:443/a'],
  ['another port stays', 'https://example.com:8443/a', 'https://example.com:8443/a'],
  ['leading zeros of a port go', 'http://example.com:0080/a', 'http://example.com/a'],
  ['an empty port goes', 'https://example.com:/a', 'https://example.com/a'],
  ['an IPv6 host', 'http://[2001:DB8::1]:8080/x', 'http://[2001:db8::1]:8080/x'],
  ['an IPv6 host without a port', 'https://[::1]/x', 'https://[::1]/x'],
  ['a UTF-8 path stays as the bytes are', 'https://example.com/café/日本語?q=ñ#frag', 'https://example.com/café/日本語?q=ñ'],
  ['a UTF-8 host: only ASCII letters change case', 'https://BüCHER.example/Start', 'https://bücher.example/Start'],
  ['an astral character in the query', 'https://example.com/e?emoji=🌙', 'https://example.com/e?emoji=🌙'],
  ['percent escapes are not touched', 'https://example.com/a%2fb%2F?x=%7e', 'https://example.com/a%2fb%2F?x=%7e'],
  ['dot segments are not resolved', 'https://example.com/a/../b/./c', 'https://example.com/a/../b/./c'],
  ['a slash in the fragment', 'https://example.com/a#/route/1?x=2', 'https://example.com/a'],
  ['ftp is not a page', 'ftp://example.com/a', null],
  ['javascript is not a page', 'javascript:alert(1)', null],
  ['a scheme alone', 'https:', null],
  ['one slash only', 'https:/example.com/a', null],
  ['no scheme', 'example.com/a', null],
  ['no host', 'https:///a', null],
  ['no host, a query', 'https://?x=1', null],
  ['only a user name and no host', 'https://user@/a', null],
  ['a space', 'https://example.com/a b', null],
  ['a tab', 'https://example.com/a\tb', null],
  ['a newline', 'https://example.com/a\nb', null],
  ['a backslash', 'https://example.com\\a', null],
  ['a DEL character', 'https://example.com/a\u007fb', null],
  ['a port that is not a number', 'https://example.com:abc/a', null],
  ['a port of zero', 'https://example.com:0/a', null],
  ['a port past 65535', 'https://example.com:65536/a', null],
  ['a port of six digits', 'https://example.com:008080/a', null],
  ['a host with a colon and no brackets', 'https://a:b:80/x', null],
  ['an unclosed IPv6 host', 'https://[::1/x', null],
  ['text after an IPv6 host', 'https://[::1]x/x', null],
  ['empty brackets', 'https://[]/x', null],
  ['the empty string', '', null],
  ['8192 bytes is the most', 'https://example.com/' + 'a'.repeat(8192 - 20), 'https://example.com/' + 'a'.repeat(8192 - 20)],
  ['8193 bytes is too many', 'https://example.com/' + 'a'.repeat(8193 - 20), null],
];

export function iconRecords() {
  const urls = URLS.map(([name, url, canonical]) => {
    if (canonicalIconUrl(url) !== canonical) throw new Error(`icon vector "${name}": ${canonicalIconUrl(url)}`);
    return { name, url, canonical };
  });
  // Pages: the key depends on the Profile and on the canonical address, so two Profiles never share a mapping, and a fragment makes no other page.
  const keyed = [
    ['Profile one', 'profile-one', 'https://example.com/docs/page'],
    ['the same page with a fragment', 'profile-one', 'https://example.com/docs/page#top'],
    ['the same page in another Profile', 'profile-two', 'https://example.com/docs/page'],
    ['another page of the same host', 'profile-one', 'https://example.com/sheets/page'],
    ['a UTF-8 address', 'profile-one', 'https://example.com/café/日本語?q=ñ#frag'],
    ['a UTF-8 address spelled in escapes is another page', 'profile-one', 'https://example.com/caf%C3%A9/%E6%97%A5%E6%9C%AC%E8%AA%9E?q=%C3%B1'],
    ['credentials do not make another page', 'profile-one', 'https://who:secret@example.com/docs/page'],
    ['a Profile id with an underscore and a hyphen', 'Profile_3-b', 'https://example.com/'],
  ].map(([name, profile, url]) => ({ name, profile, url, key: iconPageKey(profile, url) }));
  const badKeys = [
    ['an address that is not a page', 'profile-one', 'ftp://example.com/a'],
    ['a Profile id with a newline in it', 'profile\none', 'https://example.com/'],
    ['an empty Profile id', '', 'https://example.com/'],
    ['the id root', 'root', 'https://example.com/'],
    ['a Profile id of 129 characters', 'p'.repeat(129), 'https://example.com/'],
  ].map(([name, profile, url]) => ({ name, profile, url, key: iconPageKey(profile, url) }));

  const images = [entry('grey one', grey(1)), entry('grey two', grey(2)), entry('grey three', grey(3))];
  const bad = [entry('16 x 16', samplePng(16, 16, 0, (x, y) => x * y)), entry('too large for a value', noisy()), entry('not a PNG', Buffer.from('GIF89a not a png at all, but long enough to have a header....'))];
  const [one, two, three] = images.map((i) => Buffer.from(i.png, 'base64'));
  const pageA = keyed[0].key;
  const pageB = keyed[3].key;
  const pageC = keyed[4].key;
  const put = iconPutCommand([{ page: pageA, png: one }, { page: pageB, png: one }, { page: pageC, png: two }]);
  const second = iconPutCommand([{ page: pageA, png: three }], [iconImageKey(one)]);
  const del = iconDeleteCommand([`iconpage.${pageB}`, `icon.${iconImageKey(two)}`]);

  const good = { ...Object.fromEntries(put.ops.map((o) => [o.key, o.value])) };
  const imageKey = `icon.${images[0].img}`;
  const pageKey = `iconpage.${pageA}`;
  const with_ = (extra, drop = []) => Object.fromEntries(Object.entries({ ...good, ...extra }).filter(([k]) => !drop.includes(k)));
  const wrong = (changes) => ({ ...good[imageKey], ...changes });
  const raw = (v) => ({ ...good, [imageKey]: v });
  const reads = [
    { name: 'a good vault', records: good },
    { name: 'records of other things are left out', records: with_({ 'hub.mac': { v: 1 }, 'theme.harbor': { v: 1 }, 'icon.': 1, 'iconpage.': 1, 'icon.ABCDEF0123456789abcdef0123456789': 1, 'icon.0123': 1, 'iconpage.0123456789abcdef0123456789abcdef0': 1, 'iconx.0123456789abcdef0123456789abcdef': 1 }) },
    { name: 'an image of a wrong hash', records: with_({ [`icon.${'0'.repeat(32)}`]: good[imageKey] }) },
    { name: 'an image that is not canonical base64', records: raw(wrong({ png: good[imageKey].png.replace(/=*$/, '') + '\n' })) },
    { name: 'an image of 16 x 16', records: with_({ [`icon.${bad[0].img}`]: bad[0].value ?? { v: 1, size: 32, png: bad[0].png } }) },
    { name: 'a size other than 32', records: raw(wrong({ size: 16 })) },
    { name: 'an unknown member in an image', records: raw({ ...good[imageKey], url: 'https://example.com/favicon.ico' }) },
    { name: 'a missing member in an image', records: raw({ v: 1, png: good[imageKey].png }) },
    { name: 'an image that is not an object', records: raw('png') },
    { name: 'an image over 4096 bytes of value', records: with_({ [`icon.${bad[1].img}`]: { v: 1, size: 32, png: bad[1].png } }) },
    { name: 'an image that is not a PNG', records: with_({ [`icon.${bad[2].img}`]: { v: 1, size: 32, png: bad[2].png } }) },
    { name: 'a later version of an image is kept as it is', records: raw({ v: 2, frames: ['AAAA'] }) },
    { name: 'a later version of a page is kept as it is', records: with_({ [pageKey]: { v: 2, imgs: [] } }) },
    { name: 'a version that is not an integer', records: raw({ ...good[imageKey], v: '1' }) },
    { name: 'a page that names no image', records: with_({ [pageKey]: { v: 1 } }) },
    { name: 'a page with an image id of upper case', records: with_({ [pageKey]: { v: 1, img: images[0].img.toUpperCase() } }) },
    { name: 'a page with an unknown member', records: with_({ [pageKey]: { v: 1, img: images[0].img, url: 'https://example.com/' } }) },
    { name: 'a page that names an image the vault does not have', records: with_({ [pageKey]: iconPageValue('f'.repeat(32)) }) },
    { name: 'a page that is not an object', records: with_({ [pageKey]: images[0].img }) },
  ].map((r) => ({ ...r, expect: describe(readIconRecords(r.records)) }));

  const putOp = (key, value, extra = {}) => ({ op: 'collection.put', collection: 'settings', key, value, scope: 'all', ...extra });
  const delOp = (key) => ({ op: 'collection.delete', collection: 'settings', key });
  const image = good[imageKey];
  const page = good[pageKey];
  const allowed = [
    { name: 'a command that writes three pages', ops: put.ops },
    { name: 'one page that names an image sent before', ops: [putOp(pageKey, page)] },
    { name: 'one image alone', ops: [putOp(imageKey, image)] },
    { name: 'a second write of a page', ops: second.ops },
  ];
  const refused = [
    ['no ops', []],
    ['hub.mac', [putOp('hub.mac', { v: 1 })]],
    ['a theme', [putOp('theme.harbor', { v: 1, hash: '0'.repeat(64), bytes: 1, parts: 1 })]],
    ['a delete of a page (only the Hub desktop deletes)', del.ops.slice(0, 1)],
    ['a delete of an image (only the Hub desktop deletes)', del.ops.slice(1)],
    ['a delete beside a put', [putOp(pageKey, page), delOp(`iconpage.${pageB}`)]],
    ['a node op beside a put', [putOp(pageKey, page), { op: 'node.trash', id: 'x' }]],
    ['another collection', [putOp(pageKey, page, { collection: 'history' })]],
    ['a key of 31 hex', [putOp(`iconpage.${pageA.slice(1)}`, page)]],
    ['a key of 33 hex', [putOp(`iconpage.${pageA}0`, page)]],
    ['a key of upper case', [putOp(`iconpage.${pageA.toUpperCase()}`, page)]],
    ['a key that only starts like one', [putOp(`iconpages.${pageA}`, page)]],
    ['a page of a later version', [putOp(pageKey, { v: 2, img: images[0].img })]],
    ['a page with an extra member', [putOp(pageKey, { ...page, at: 1 })]],
    ['a page whose image id is not hex', [putOp(pageKey, { v: 1, img: 'not-hex' })]],
    ['an image of a wrong hash', [putOp(`icon.${'0'.repeat(32)}`, image)]],
    ['an image of 16 x 16', [putOp(`icon.${bad[0].img}`, { v: 1, size: 32, png: bad[0].png })]],
    ['an image of a later version', [putOp(imageKey, { v: 2 })]],
    ['an image that is a string', [putOp(imageKey, image.png)]],
    ['an image with an extra member', [putOp(imageKey, { ...image, name: 'x' })]],
    ['an image over 4096 bytes', [putOp(`icon.${bad[1].img}`, { v: 1, size: 32, png: bad[1].png })]],
    ['no scope', [{ op: 'collection.put', collection: 'settings', key: pageKey, value: page }]],
    ['the phones scope', [putOp(pageKey, page, { scope: 'phones' })]],
    ['an extra member on a put', [putOp(pageKey, page, { at: 1 })]],
  ].map(([name, ops]) => ({ name, ops }));
  for (const c of allowed) if (!iconOpsAllowed(c.ops)) throw new Error(`icon vector "${c.name}" should be allowed`);
  for (const c of refused) if (iconOpsAllowed(c.ops)) throw new Error(`icon vector "${c.name}" should be refused`);

  // A snapshot taken after any command and the commands after it give the records a replay of all of them gives.
  const commands = [put, second, del, iconPutCommand([{ page: pageB, png: two }])].map((c, i) => ({ v: 2, id: `c${i}`, cause: `c${i}`, ...c }));
  const replay = (state, from) => commands.slice(from).forEach((c, i) => applyCommand(state, c, { seq: from + i + 1, device: 'd' }));
  const full = newState();
  replay(full, 0);
  for (let cut = 0; cut <= commands.length; cut++) {
    const head = newState();
    commands.slice(0, cut).forEach((c, i) => applyCommand(head, c, { seq: i + 1, device: 'd' }));
    const loaded = loadState(serializeState(head), cut);
    replay(loaded, cut);
    if (encode(serializeState(loaded).collections) !== encode(serializeState(full).collections)) throw new Error(`icon vector: snapshot at ${cut} and its tail differ from a full replay`);
  }
  const settings = serializeState(full).collections.settings;
  const roundTrip = { description: 'The commands, applied in order at seq 1, 2, ... by one device, leave `settings` as `settings`. A snapshot of the state after the first n commands, loaded with upTo n, and the rest applied give the same state hash for every n from 0 to the last.', commands, settings: Object.fromEntries(Object.entries(settings).map(([k, r]) => [k, r.value])) };

  return {
    description: 'Site icon record vectors (SPEC 6.12). `urls`: a saved address and its canonical form (null: no canonical form). `pages`: the page key of a Profile id and an address (null for `badKeys`). `images`: sample 32 x 32 PNGs (base64), their image key and the value of `icon.<img>`; `rejectedImages` cannot travel (`value` null; `problem` the header check). `put`, `second` and `delete` are commands: the Hub desktop sends the delete, a joined desktop the puts. `reads`: records of the `settings` collection and what a reader makes of them: `images` and `pages` by id, with `kind` live, newer or broken (and `png` or `img` of a live one). `ops.allowed` and `ops.refused`: what a joined desktop may send. `roundTrip`: a snapshot and its tail.',
    limits: ICON_LIMITS,
    urls,
    pages: keyed,
    badKeys,
    images,
    rejectedImages: bad,
    put,
    second,
    delete: del,
    reads,
    ops: { allowed, refused },
    roundTrip,
  };
}

// A reading as the vector file holds it: PNG bytes as base64.
function describe(read) {
  const out = { images: {}, pages: {} };
  for (const [id, r] of Object.entries(read.images)) out.images[id] = r.kind === 'live' ? { kind: 'live', png: b64(r.png) } : { kind: r.kind };
  for (const [id, r] of Object.entries(read.pages)) out.pages[id] = r;
  return out;
}
export { describe as describeIconRead };
