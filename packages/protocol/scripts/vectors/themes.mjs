// Copyright 2026 Crescent Authors. MIT License.
// Vectors for SPEC 6.11 (theme records). Nothing here is signed, so the file is the same every time it is generated.
import { b64, hex } from '../../src/b64.mjs';
import { sha256 } from '../../src/crypto.mjs';
import { THEME_LIMITS, RESERVED_THEME_IDS, readThemeRecords, themeDeleteCommand, themeHash, themeOpsAllowed, themePayload, themePutCommand, themeRecords as recordsOf } from '../../src/themes.mjs';

const harbor = {
  colors: 'background = "#0b1d2a"\nforeground = "#d8e4ea"\naccent = "#4fb3bf"\n',
  toml: 'name = "Harbor"\nsummary = "Deep water, 12 \\"knots\\" \\\\ café 🌊"\n# a\ttab\nrules = "palette"\n',
};
const paper = { toml: 'name = "Paper"\nrules = "prism"\n' };
const daylight = { colors: 'background = "#ffffff"\nforeground = "#101010"\n', light: true };
// Large enough for three parts: comment lines are valid in a theme file.
const long = { toml: 'name = "Long"\nrules = "prism"\n' + Array.from({ length: 130 }, (_, i) => `# line ${String(i).padStart(3, '0')} ${'~'.repeat(40)}\n`).join('') };

const roundTrip = (name, id, content) => ({ name, id, content, payload: themePayload(content), hash: themeHash(content), records: recordsOf(id, content), command: themePutCommand(id, content) });

// A head and parts made from any payload text, so a record can be wrong in exactly one way.
function raw(id, payloadText, head = {}) {
  const payload = Buffer.from(payloadText);
  const text = b64(payload);
  const parts = Math.ceil(text.length / THEME_LIMITS.partChars);
  const records = { [`theme.${id}`]: { v: 1, hash: hex(sha256(payload)), bytes: payload.length, parts, ...head } };
  for (let i = 0; i < parts; i++) records[`theme.${id}:${i}`] = text.slice(i * THEME_LIMITS.partChars, (i + 1) * THEME_LIMITS.partChars);
  return records;
}
const without = (records, key) => Object.fromEntries(Object.entries(records).filter(([k]) => k !== key));

export function themeRecords() {
  const themes = [roundTrip('both files', 'harbor', harbor), roundTrip('crescent.toml only', 'paper', paper), roundTrip('colors.toml and light.mode', 'daylight', daylight), roundTrip('several parts', 'long', long)];
  const tooLong = { toml: '# ' + 'x'.repeat(THEME_LIMITS.payloadBytes) + '\n' };
  const good = recordsOf('harbor', harbor);
  const reads = [
    { name: 'a theme beside records of other things', records: { ...good, 'theme.': 1, 'theme.harbor:10': 'AAAA', 'theme.Harbor': good['theme.harbor'], 'hub.mac': { v: 1 } } },
    { name: 'a reserved id is not read', records: raw('prism', themePayload(paper)) },
    { name: 'the id of Follow Omarchy is not read', records: raw('omarchy', themePayload(paper)) },
    { name: 'a bad id is not read', records: raw('-harbor', themePayload(paper)) },
    { name: 'an id of 33 characters is not read', records: raw('a'.repeat(33), themePayload(paper)) },
    { name: 'a wrong hash', records: { ...good, 'theme.harbor': { ...good['theme.harbor'], hash: themeHash(paper) } } },
    { name: 'a wrong length', records: { ...good, 'theme.harbor': { ...good['theme.harbor'], bytes: good['theme.harbor'].bytes + 1 } } },
    { name: 'a missing part', records: without(recordsOf('long', long), 'theme.long:1') },
    { name: 'a part that is not text', records: { ...good, 'theme.harbor:0': 7 } },
    { name: 'a part that is not base64', records: { ...good, 'theme.harbor:0': '!!!!' + good['theme.harbor:0'].slice(4) } },
    { name: 'part rows left over are ignored but listed', records: { ...good, 'theme.harbor:3': 'AAAA' } },
    { name: 'part rows without a head', records: { 'theme.harbor:0': 'AAAA', 'theme.harbor:1': 'AAAA' } },
    { name: 'an unknown member in the head', records: { ...good, 'theme.harbor': { ...good['theme.harbor'], by: 'someone' } } },
    { name: 'a head that is not an object', records: { ...good, 'theme.harbor': 'v1' } },
    { name: 'a head without a version', records: { ...good, 'theme.harbor': without(good['theme.harbor'], 'v') } },
    { name: 'a later version is kept as it is', records: { ...good, 'theme.harbor': { v: 2, images: ['abc'] } } },
    { name: 'an unknown member in the payload', records: raw('harbor', '{"image":"a","toml":"name = \\"x\\"\\n"}') },
    { name: 'light is written only when true', records: raw('harbor', '{"light":false,"toml":""}') },
    { name: 'neither file', records: raw('harbor', '{"light":true}') },
    { name: 'a NUL byte', records: raw('harbor', '{"toml":"a\\u0000b"}') },
    { name: 'a payload that is not canonical', records: raw('harbor', '{"toml": ""}') },
    { name: 'over the payload limit, honestly declared', records: raw('harbor', themePayload(tooLong)) },
    { name: 'more parts than a theme may have', records: { ...good, 'theme.harbor': { ...good['theme.harbor'], parts: THEME_LIMITS.parts + 1 } } },
    { name: 'a tombstone', records: { 'theme.harbor': { v: 1, deleted: true, hash: themeHash(harbor) } } },
    { name: 'a tombstone with an unknown member', records: { 'theme.harbor': { v: 1, deleted: true, hash: themeHash(harbor), at: 1 } } },
    { name: 'deleted must be true', records: { 'theme.harbor': { v: 1, deleted: false, hash: themeHash(harbor) } } },
  ].map((r) => ({ ...r, expect: readThemeRecords(r.records) }));

  const put = (key, value, extra = {}) => ({ op: 'collection.put', collection: 'settings', key, value, scope: 'all', ...extra });
  const del = (key) => ({ op: 'collection.delete', collection: 'settings', key });
  const head = good['theme.harbor'];
  const allowed = [
    { name: 'a theme', ops: themePutCommand('long', long, [3, 4]).ops },
    { name: 'a deletion', ops: themeDeleteCommand('harbor', themeHash(harbor), [0]).ops },
    { name: 'removing a part row past the ninth', ops: [del('theme.harbor:9')] },
    { name: 'two themes in one command', ops: [...themePutCommand('paper', paper).ops, ...themeDeleteCommand('harbor', themeHash(harbor)).ops] },
  ];
  const refused = [
    ['no ops', []],
    ['hub.mac', [put('hub.mac', { v: 1, profile: 'p', name: 'n' })]],
    ['hub.vpn', [put('hub.vpn', { provider: 'x', host: '100.64.0.1' })]],
    ['deleting hub.mac', [del('hub.mac')]],
    ['the snapshot rule', [put('snapshots.deleteBefore', 1)]],
    ['another collection', [put('theme.harbor', head, { collection: 'extensions' })]],
    ['deleting from another collection', [{ ...del('theme.harbor'), collection: 'history' }]],
    ['a reserved id', [put('theme.prism', head)]],
    ['deleting a reserved id', [del('theme.omarchy')]],
    ['a bad id', [put('theme.Harbor', head)]],
    ['a part number of two digits', [del('theme.harbor:10')]],
    ['a key that only starts like a theme', [put('themes.harbor', head)]],
    ['a part past the ninth', [put('theme.harbor:9', 'AAAA')]],
    ['a node op beside a theme op', [put('theme.harbor', head), { op: 'node.trash', id: 'x' }]],
    ['a theme op after a node op', [{ op: 'node.trash', id: 'x' }, put('theme.harbor', head)]],
    ['another key beside a theme key', [put('theme.harbor', head), put('hub.mac', {})]],
    ['a head that is a string', [put('theme.harbor', 'AAAA')]],
    ['a head with an extra member', [put('theme.harbor', { ...head, name: 'x' })]],
    ['a head of a later version', [put('theme.harbor', { v: 2 })]],
    ['a head over the limit', [put('theme.harbor', { ...head, bytes: THEME_LIMITS.payloadBytes + 1 })]],
    ['a part that is not base64', [put('theme.harbor:0', 'no spaces allowed')]],
    ['a part that is too long', [put('theme.harbor:0', 'A'.repeat(THEME_LIMITS.partChars + 4))]],
    ['an empty part', [put('theme.harbor:0', '')]],
    ['a part that is a number', [put('theme.harbor:0', 1)]],
    ['no scope', [{ op: 'collection.put', collection: 'settings', key: 'theme.harbor', value: head }]],
    ['the phones scope', [put('theme.harbor', head, { scope: 'phones' })]],
    ['an extra member on a delete', [{ ...del('theme.harbor:0'), scope: 'all' }]],
    ['an extra member on a put', [put('theme.harbor', head, { at: 1 })]],
  ].map(([name, ops]) => ({ name, ops }));
  for (const c of allowed) if (!themeOpsAllowed(c.ops)) throw new Error(`theme vector "${c.name}" should be allowed`);
  for (const c of refused) if (themeOpsAllowed(c.ops)) throw new Error(`theme vector "${c.name}" should be refused`);

  return {
    description: 'Theme record vectors (SPEC 6.11). `themes`: a theme\'s files (`content`), the canonical payload, its hash, the records, and the command that writes it for the first time. `rewrite` and `tombstone` are commands made when the vault already has part rows (`present`). `reads`: records of the `settings` collection and what a reader makes of them, by theme id (`kind` none, broken, newer, live or deleted; `parts` the part rows there are). A client also refuses a live theme whose files do not parse as TOML; no case here depends on that. `ops.allowed` and `ops.refused`: what a joined desktop may send.',
    limits: THEME_LIMITS,
    reserved: RESERVED_THEME_IDS,
    themes,
    rewrite: { id: 'long', content: paper, present: [0, 1, 2], command: themePutCommand('long', paper, [0, 1, 2]) },
    tombstone: { id: 'long', hash: themeHash(long), present: [0, 1, 2], command: themeDeleteCommand('long', themeHash(long), [0, 1, 2]) },
    reads,
    ops: { allowed, refused },
  };
}
