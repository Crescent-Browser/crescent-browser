// Copyright 2026 Crescent Authors. MIT License.
// Vectors for SPEC 6.15 (entry records). Nothing here is signed, so the file is the same every time it is generated: the journal's sealed entries are made by the tests themselves from the
// commands below.
import { LIMITS, applyCommand, newState, recordBytes, serializeState, stateHash } from '../../src/model.mjs';
import { ENTRY_LIMITS, SYNCED_SETTINGS, entryDeletionRow, entryFits, entryOpsAllowed, entryPut, entryPutAllowed, entryRow, entryRowBytes, entryTakenBack, entryTakenBackKey, entryVersion,
  isEntryRowKey, isEntryTakenBack, parseEntryKey, readEntryRow } from '../../src/entries.mjs';
import { themePutCommand } from '../../src/themes.mjs';
import { encode } from '../../src/cjson.mjs';
import { cmd, pin, profile, space } from './fixtures.mjs';

const put = (k, value, extra = {}) => ({ op: 'collection.put', collection: 'settings', key: k, value, scope: 'all', ...extra });
const del = (k) => ({ op: 'collection.delete', collection: 'settings', key: k });
const without = (value, k) => Object.fromEntries(Object.entries(value).filter(([n]) => n !== k));
const bytesOf = (value) => Buffer.byteLength(encode(value));
// A table whose row is exactly `bytes` long, filled up with `fill`.
const sized = (bytes, fill = 'x') => {
  const left = bytes - bytesOf(entryRow({ a: '' })), n = Math.floor(left / Buffer.byteLength(fill));
  return { a: fill.repeat(n) + 'x'.repeat(left - n * Buffer.byteLength(fill)) };
};
// The same for a command, which has no member "a".
const commandOf = (bytes) => {
  const titled = (title) => ({ title, url: 'https://example.com/' });
  return titled('x'.repeat(bytes - bytesOf(entryRow(titled('')))));
};
// `n` tables, one in the other.
const nested = (n) => (n === 1 ? {} : { a: nested(n - 1) });
const SIDE = 'cfg.set.sidebar.side', SIZE = 'cfg.set.appearance.tab_size', RULE = 'cfg.rule.figma';
const HASH = entryVersion({ site: 'figma.com', space: 'Design' });

export function entryVectors() {
  const known = [
    ...SYNCED_SETTINGS.map((id) => `cfg.set.${id}`),
    'cfg.rule.figma', 'cfg.rule.a', 'cfg.rule.0', 'cfg.rule.a_b-c-', `cfg.rule.${'r'.repeat(48)}`, 'cfg.rule.off',
    'cfg.menu.tools', 'cfg.menu.tools.format.as_json', 'cfg.menu._x.1.b.c', `cfg.menu.${'m'.repeat(40)}.${'n'.repeat(7)}`,
    'cfg.panel.notes', 'cfg.widget.clock-2', `cfg.widget.${'w'.repeat(48)}`,
    'cfg.mode.focus', 'cfg.mode.deep-work', `cfg.mode.${'m'.repeat(32)}`,
    'cfg.cmd.user.jira', 'cfg.cmd.user.github_search', 'cfg.cmd.user.a.b.c.d.e.f', 'cfg.cmd.user._', 'cfg.cmd.user.0', `cfg.cmd.user.${'c'.repeat(51)}`,
  ].map((key) => ({ key, ...parseEntryKey(key) }));
  const badKeys = [
    '', 'cfg', 'cfg.', 'cfg.set', 'cfg.set.', 'cfg.rule', 'cfg.rule.', 'cfg..a', 'Cfg.rule.a', 'cfg.Rule.a', 'cfg.rules.a', ' cfg.rule.a',
    'cfg.hook.on-start', 'cfg.key.new-tab', 'cfg.constructor.a', // kinds that are not known
    'cfg.set.appearance.mode', 'cfg.set.peek.shift_click', 'cfg.set.sync.customizations', 'cfg.set.tab_size', 'cfg.set.appearance', `${SIZE}.x`, 'cfg.set.appearance.Tab_size', // settings that do not sync
    'cfg.rule.Figma', 'cfg.rule.-a', 'cfg.rule._a', 'cfg.rule.a.b', 'cfg.rule.a b', 'cfg.rule.a ', 'cfg.rule.a\n', 'cfg.rule.a:0', 'cfg.rule.é', `cfg.rule.${'r'.repeat(49)}`,
    'cfg.menu.', 'cfg.menu.a-b', 'cfg.menu..a', 'cfg.menu.a.', 'cfg.menu.a..b', 'cfg.menu.a.b.c.d.e', 'cfg.menu.A', `cfg.menu.${'m'.repeat(41)}.${'n'.repeat(7)}`,
    'cfg.panel.a.b', 'cfg.widget.', 'cfg.mode.off', 'cfg.mode.a_b', 'cfg.mode.-a', `cfg.mode.${'m'.repeat(33)}`,
    'cfg.cmd.user', 'cfg.cmd.user.', 'cfg.cmd.jira', 'cfg.cmd.crescent.calculator', 'cfg.cmd.tab.new', 'cfg.cmd.User.jira', 'cfg.cmd.user.Jira', 'cfg.cmd.user.a-b', 'cfg.cmd.user..a', 'cfg.cmd.user.a.', 'cfg.cmd.user.a b',
    'cfg.cmd.users.a', `cfg.cmd.user.${'c'.repeat(52)}`, 'cfg.cmd.user.a\n', 'cfg.command.user.a', // commands
    'theme.figma', 'look.figma', 'dev.figma', 'snapshots.deleteBefore',
  ];

  const live = (name, key, value) => {
    const row = entryRow(value);
    return { name, key, value, version: entryVersion(value), row, rowBytes: bytesOf(row), bytes: entryRowBytes(key, row), command: entryPut('entry-id', key, row) };
  };
  const deletion = (name, key, deletes) => {
    const row = entryDeletionRow(deletes);
    return { name, key, deletes, row, rowBytes: bytesOf(row), bytes: entryRowBytes(key, row), command: entryPut('entry-id', key, row) };
  };
  const rows = [
    live('a setting that is a string', SIZE, 'compact'),
    live('a setting that is true', 'cfg.set.appearance.dim_unloaded', true),
    live('a setting that is false', 'cfg.set.peek.dim', false),
    live('a setting that is a number, as the file has it', 'cfg.set.appearance.favorite_columns', 5),
    live('a setting below zero', 'cfg.set.appearance.favorite_columns', -1),
    live('an empty text', SIDE, ''),
    live('a rule', RULE, { site: 'figma.com', space: 'Design' }),
    live('the same rule with its fields in another order: the same version', RULE, { space: 'Design', site: 'figma.com' }),
    live('an empty table', 'cfg.rule.empty', {}),
    live('text that is not ASCII', 'cfg.menu.tools.format', { label: 'Größe 🌙 "x"\n', command: 'tab.new' }),
    live('a panel with tables and lists in it', 'cfg.panel.notes', { side: 'left', width: 320, open: [1, 'two', { three: false }, []] }),
    live('a widget', 'cfg.widget.clock', { slot: 'sidebar.top', source: 'mod:alex.clock/face' }),
    live('a mode, the whole file', 'cfg.mode.focus', { title: 'Focus', settings: { sidebar: { side: 'right' } }, widget: { timer: { slot: 'sidebar.top', source: 'mod:alex.pomodoro/timer' }, clock: { hidden: true } } }),
    live('a command that opens an address', 'cfg.cmd.user.jira', { title: 'Open Jira ticket', aliases: ['jira'], url: 'https://jira.example/browse/{query}' }),
    live('a command that runs steps', 'cfg.cmd.user.standup', { title: 'Standup', notify: 'never', steps: [{ open: { url: 'https://linear.app/acme/standup', in: 'split' } }, { wait_ms: 500 }, 'split.create'] }),
    live('a command of exactly 4096 bytes', 'cfg.cmd.user.large', commandOf(ENTRY_LIMITS.rowBytes)),
    live('a row of exactly 4096 bytes', 'cfg.rule.large', sized(ENTRY_LIMITS.rowBytes)),
    live('59 tables one in the other, the most a row can hold', 'cfg.rule.deep', nested(59)),
    deletion('a deletion', RULE, HASH),
    deletion('a deleted setting', SIZE, entryVersion('compact')),
    deletion('a deleted command', 'cfg.cmd.user.jira', HASH),
  ];

  const good = entryRow({ site: 'figma.com' });
  const gone = entryDeletionRow(HASH);
  const read = (name, key, value, scope = 'all') => ({ name, key, value, ...(scope === null ? {} : { scope }), bytes: recordBytes(key, value, scope), expect: readEntryRow(key, value, scope ?? undefined) });
  const reads = [
    read('a live rule', RULE, good),
    read('a live setting', SIZE, entryRow('large')),
    read('a deletion', RULE, gone),
    read('a deletion of a setting', SIZE, gone),
    read('a deletion that names a version nobody has seen: the hash is not compared with anything', RULE, entryDeletionRow('0'.repeat(64))),
    read('a later version', RULE, { v: 2, value: { site: 'figma.com' } }),
    read('a deletion of a later version', RULE, { ...gone, v: 2 }),
    read('version 0', RULE, { ...good, v: 0 }),
    read('a version that is a text', RULE, { ...good, v: '1' }),
    read('no version', RULE, without(good, 'v')),
    read('a member more', RULE, { ...good, at: 1 }),
    read('a value and a deletion', RULE, { ...good, deleted: true, hash: HASH }),
    read('a live row with a hash', RULE, { ...good, hash: HASH }),
    read('the version alone', RULE, { v: 1 }),
    read('deleted: false', RULE, { ...gone, deleted: false }),
    read('deleted: 1', RULE, { ...gone, deleted: 1 }),
    read('a deletion that names no version', RULE, without(gone, 'hash')),
    read('a deletion with a member more', RULE, { ...gone, at: 1 }),
    read('a hash in upper case', RULE, { ...gone, hash: HASH.toUpperCase() }),
    read('a hash that is too short', RULE, { ...gone, hash: HASH.slice(1) }),
    read('a hash that is too long', RULE, { ...gone, hash: `${HASH}0` }),
    read('a hash that is a number', RULE, { ...gone, hash: 7 }),
    read('a row that is a text', RULE, 'figma.com'),
    read('a row that is a list', RULE, [good]),
    read('a row that is null', RULE, null),
    read('a rule whose value is no table', RULE, entryRow('figma.com')),
    read('a rule whose value is a list', RULE, entryRow([])),
    read('a setting whose value is a table', SIZE, entryRow({})),
    read('a setting whose value is a list', SIZE, entryRow(['large'])),
    read('a setting whose value is null', SIZE, entryRow(null)),
    read('a null inside a value', RULE, entryRow({ site: null })),
    read('a null deep inside a value', RULE, entryRow({ a: [{ b: [1, null] }] })),
    read('the phones scope', RULE, good, 'phones'),
    read('no scope', RULE, good, null),
    read('a deletion with the phones scope', RULE, gone, 'phones'),
    read('a kind that is not known', 'cfg.hook.on-start', good),
    read('a setting that does not sync', 'cfg.set.search.suggestions', entryRow(true)),
    read('an id that is not one', 'cfg.rule.Figma', good),
    read('a row of another kind of record', 'theme.figma', good),
    ...[
      ["a widget that is a mod's line", { slot: 'sidebar.top', source: 'mod:alex.clock/face' }],
      ['a widget that is hidden', { hidden: true }],
      ['a hidden widget with another source', { hidden: true, source: 'clock' }],
      ['a widget that runs a program', { slot: 'sidebar.top', exec: ['date'] }],
      ['a hidden widget that runs a program', { hidden: true, exec: ['date'] }],
      ["a mod's line that runs a program", { source: 'mod:alex.clock/face', exec: 'date' }],
      ['a widget with another source', { slot: 'sidebar.top', source: 'clock' }],
      ['a widget whose source has "mod:" further on', { source: ' mod:alex.clock/face' }],
      ['a widget whose source is no text', { source: ['mod:alex.clock/face'] }],
      ['a widget that is not hidden', { hidden: false }],
      ['a widget whose hidden is a text', { hidden: 'true' }],
      ['a widget with nothing in it', {}],
    ].map(([name, value]) => read(name, 'cfg.widget.clock', entryRow(value))),
    ...[
      ['a mode with nothing in it', {}],
      ['a mode with settings that sync, a rule and a hidden widget', { settings: { peek: { dim: 'strong' }, sidebar: {} }, rule: { quiet: { site: 'x.com' } }, widget: { clock: { hidden: true } } }],
      ['a mode with a setting that does not sync', { settings: { sidebar: { side: 'right' }, search: { suggestions: false } } }],
      ['a mode with a setting outside its section', { settings: { 'sidebar.side': 'right' } }],
      ['a mode whose settings are no table', { settings: 'sidebar' }],
      ['a mode with a widget that runs a program', { widget: { timer: { source: 'mod:alex.pomodoro/timer' }, clock: { hidden: true, exec: ['date'] } } }],
      ['a mode with a widget of another source', { widget: { clock: { source: 'clock' } } }],
      ['a mode with a widget that is no table', { widget: { clock: true } }],
      ['a mode whose widgets are no table', { widget: [] }],
    ].map(([name, value]) => read(name, 'cfg.mode.focus', entryRow(value))),
    read('a deletion of a widget', 'cfg.widget.clock', gone),
    ...[
      ['a panel', { mod: 'alex.notes', side: 'left', width: 320 }],
      ['a panel with open_at_start', { mod: 'alex.notes', open_at_start: true }],
      ['a panel with an open_at_start that is false', { mod: 'alex.notes', open_at_start: false }],
      ['a panel with open_at_start further in, which is no field of the panel', { mod: 'alex.notes', later: { open_at_start: true } }],
    ].map(([name, value]) => read(name, 'cfg.panel.notes', entryRow(value))),
    ...[
      ['a command with an address', { title: 'Docs', url: 'https://example.com/?q={query}' }],
      ['a command with every member it may have', { title: 'Docs', aliases: ['d'], sites: ['example.com'], notify: 'always', steps: ['tab.new'] }],
      ['a command that opens an address in a split', { title: 'Docs', open: { url: 'https://example.com/', in: 'split', space: 'Work' } }],
      ['a command that opens an address, written short', { title: 'Docs', open: 'https://example.com/' }],
      ['a command with every step that may travel', { title: 'Docs', steps: ['tab.new', { command: 'tab.close', optional: true }, { open: 'https://example.com/' }, { open: { url: 'https://example.com/' } }, { wait_ms: 200 }] }],
      ['a command with a step that starts a SuperBoost: the reader on each computer refuses it, and not the shape', { title: 'Docs', steps: ['superboost.toggle_site'] }],
      ['a command with a field that no reader takes: for the reader to say', { title: 7, url: ['https://example.com/'] }],
      ['a command whose steps are no list: for the reader to say', { title: 'Docs', steps: 'tab.new' }],
      ['a command with nothing in it', {}],
      ['a command that does nothing', { title: 'Docs' }],
      ['a command with its id', { id: 'user.docs', title: 'Docs', url: 'https://example.com/' }],
      ['a command that does two things', { title: 'Docs', url: 'https://example.com/', steps: ['tab.new'] }],
      ['a command that runs a program', { title: 'Docs', run: ['date'] }],
      ['a command that runs a program beside its address', { title: 'Docs', url: 'https://example.com/', run: ['date'] }],
      ['a command with a provider', { title: 'Docs', provider: { run: ['list'] } }],
      ['a command with secrets', { title: 'Docs', url: 'https://example.com/', secrets: ['TOKEN'] }],
      ['a command with a timeout', { title: 'Docs', url: 'https://example.com/', timeout: 5 }],
      ['a command with a member that is not known', { title: 'Docs', url: 'https://example.com/', icon: 'x' }],
      ['a command that opens a path', { title: 'Docs', open: { path: '~/notes.txt' } }],
      ['a command that opens an address and a path', { title: 'Docs', open: { url: 'https://example.com/', path: '~/notes.txt' } }],
      ['a command with a step that opens a path', { title: 'Docs', steps: ['tab.new', { open: { path: '~/notes.txt' } }] }],
      ['a command with a step that runs a program', { title: 'Docs', steps: [{ run: ['date'], wait: true }] }],
      ['a command with a step that turns a mode on', { title: 'Docs', steps: [{ mode: 'focus' }] }],
      ["a command with a step that names a command of the person's", { title: 'Docs', steps: ['user.other'] }],
      ["the same, written as an object", { title: 'Docs', steps: [{ command: 'user.other', optional: true }] }],
      ['a command with a step that names a command of the file that Crescent ships', { title: 'Docs', steps: ['crescent.calculator'] }],
    ].map(([name, value]) => read(name, 'cfg.cmd.user.docs', entryRow(value))),
    read('a command that is a text', 'cfg.cmd.user.docs', entryRow('https://example.com/')),
    read('a deletion of a command', 'cfg.cmd.user.docs', gone),
    read('a command whose name is one byte too long', `cfg.cmd.user.${'c'.repeat(52)}`, entryRow({ title: 'Docs', url: 'https://example.com/' })),
    read('a rule with a field of that name', RULE, entryRow({ site: 'figma.com', open_at_start: true })),
  ];

  // Well formed is not usable: every one of these rows is live, and the reader of settings.toml says which value it takes. It is not in this package, so `takes` is written down here.
  const setting = (id, value, takes) => ({ key: `cfg.set.${id}`, row: entryRow(value), takes });
  const settingsReader = [
    setting('peek.dim', 'strong', true), setting('peek.dim', 'off', true), setting('peek.dim', false, false), setting('peek.dim', true, false), setting('peek.dim', 2, false), setting('peek.dim', 'dark', false),
    setting('peek.size', 'large', true), setting('peek.size', 'huge', false),
    setting('sidebar.side', 'right', true), setting('sidebar.side', '', false), setting('sidebar.edge_reveal', true, true), setting('sidebar.edge_reveal', 'true', false),
    setting('appearance.dim_unloaded', false, true), setting('appearance.dim_unloaded', 0, false), setting('appearance.favorite_columns', 4, true), setting('appearance.favorite_columns', -1, false),
    setting('appearance.tab_size', 'compact', true), setting('appearance.tab_size', 'Compact', false),
  ];
  for (const c of settingsReader) if (readEntryRow(c.key, c.row, 'all').kind !== 'live') throw new Error(`entry vector "${c.key}" should be live`);

  const allowed = [
    { name: 'a live rule', ops: [put(RULE, good)] },
    { name: 'a live setting', ops: [put(SIDE, entryRow('left'))] },
    { name: 'a deletion', ops: [put(RULE, gone)] },
    { name: 'a row of 4096 bytes', ops: [put(RULE, entryRow(sized(4096)))] },
    { name: 'a row of 4096 bytes with letters of three bytes', ops: [put(RULE, entryRow(sized(4096, '€')))] },
    { name: '59 tables one in the other', ops: [put(RULE, entryRow(nested(59)))] },
    { name: 'a hidden widget', ops: [put('cfg.widget.clock', entryRow({ hidden: true }))] },
    { name: 'a deletion of a widget', ops: [put('cfg.widget.clock', gone)] },
    { name: 'a panel', ops: [put('cfg.panel.notes', entryRow({ mod: 'alex.notes', side: 'left' }))] },
    { name: 'a command', ops: [put('cfg.cmd.user.docs', entryRow({ title: 'Docs', url: 'https://example.com/' }))] },
    { name: 'a command of 4096 bytes', ops: [put('cfg.cmd.user.docs', entryRow(commandOf(4096)))] },
    { name: 'a deletion of a command', ops: [put('cfg.cmd.user.docs', gone)] },
  ];
  const refused = [
    { name: 'no ops', ops: [] },
    { name: 'two rows', ops: [put(RULE, good), put(SIDE, entryRow('left'))] },
    { name: 'the same row twice', ops: [put(RULE, good), put(RULE, good)] },
    { name: 'a collection.delete of a row', ops: [del(RULE)] },
    { name: 'a row and a collection.delete', ops: [put(RULE, good), del(SIDE)] },
    { name: 'a row and a theme op', ops: [put(RULE, good), del('theme.harbor')] },
    { name: 'a row and a node op', ops: [put(RULE, good), { op: 'node.trash', id: 'x' }] },
    { name: 'a node op and a row', ops: [{ op: 'node.trash', id: 'x' }, put(RULE, good)] },
    { name: 'a node op', ops: [{ op: 'node.trash', id: 'x' }] },
    { name: 'an op that is a text', ops: ['collection.put'] },
    { name: 'another collection', ops: [put(RULE, good, { collection: 'routes' })] },
    { name: 'the phones scope', ops: [put(RULE, good, { scope: 'phones' })] },
    { name: 'no scope', ops: [without(put(RULE, good), 'scope')] },
    { name: 'no value', ops: [without(put(RULE, good), 'value')] },
    { name: 'a member more on the op', ops: [put(RULE, good, { at: 1 })] },
    { name: 'a kind that is not known', ops: [put('cfg.hook.on-start', good)] },
    { name: 'a setting that does not sync', ops: [put('cfg.set.appearance.mode', entryRow('dark'))] },
    { name: 'an id that is not one', ops: [put('cfg.rule.Figma', good)] },
    { name: 'the mode "off"', ops: [put('cfg.mode.off', good)] },
    { name: 'a key that is a number', ops: [put(7, good)] },
    { name: 'a theme row', ops: [put('theme.harbor', good)] },
    { name: 'a row of a later version', ops: [put(RULE, { ...good, v: 2 })] },
    { name: 'a row with a member more', ops: [put(RULE, { ...good, at: 1 })] },
    { name: 'the bare value, with no wrapper', ops: [put(RULE, { site: 'figma.com' })] },
    { name: 'a deletion that names no version', ops: [put(RULE, without(gone, 'hash'))] },
    { name: 'a rule that is a text', ops: [put(RULE, entryRow('figma.com'))] },
    { name: 'a setting that is a table', ops: [put(SIDE, entryRow({}))] },
    { name: 'a null inside a value', ops: [put(RULE, entryRow({ site: null }))] },
    { name: 'a row of 4097 bytes', ops: [put(RULE, entryRow(sized(4097)))] },
    { name: 'a row of 4097 bytes in fewer letters', ops: [put(RULE, entryRow(sized(4097, '€')))] },
    { name: 'a widget that runs a program', ops: [put('cfg.widget.clock', entryRow({ slot: 'sidebar.top', exec: ['date'] }))] },
    { name: 'a widget that is neither hidden nor of a mod', ops: [put('cfg.widget.clock', entryRow({ slot: 'sidebar.top' }))] },
    { name: 'a mode with a widget that runs a program', ops: [put('cfg.mode.focus', entryRow({ widget: { clock: { hidden: true, exec: ['date'] } } }))] },
    { name: 'a mode with a setting that does not sync', ops: [put('cfg.mode.focus', entryRow({ settings: { appearance: { mode: 'dark' } } }))] },
    { name: 'a panel with open_at_start', ops: [put('cfg.panel.notes', entryRow({ mod: 'alex.notes', open_at_start: true }))] },
    { name: 'a command that runs a program', ops: [put('cfg.cmd.user.docs', entryRow({ title: 'Docs', run: ['date'] }))] },
    { name: 'a command with a step that runs a program', ops: [put('cfg.cmd.user.docs', entryRow({ title: 'Docs', steps: [{ run: ['date'] }] }))] },
    { name: "a command that runs another of the person's", ops: [put('cfg.cmd.user.docs', entryRow({ title: 'Docs', steps: ['user.other'] }))] },
    { name: 'a command of 4097 bytes', ops: [put('cfg.cmd.user.docs', entryRow(commandOf(4097)))] },
    { name: 'a command of the file that Crescent ships', ops: [put('cfg.cmd.crescent.calculator', entryRow({ title: 'Docs', url: 'https://example.com/' }))] },
    { name: '60 tables one in the other', ops: [put(RULE, entryRow(nested(60)))] },
  ];
  for (const c of allowed) if (!entryOpsAllowed(c.ops)) throw new Error(`entry vector "${c.name}" should be allowed`);
  for (const c of refused) if (entryOpsAllowed(c.ops)) throw new Error(`entry vector "${c.name}" should be refused`);

  // The whole command: nothing beside the op is free.
  const whole = entryPut('c-1', RULE, good);
  const commands = {
    allowed: [{ name: 'a live row', command: whole }, { name: 'a deletion', command: entryPut('c-2', RULE, gone) }],
    refused: [
      { name: 'a time', command: { ...whole, at: 1790000000000 } },
      { name: 'a cause that is not its own id', command: { ...whole, cause: 'c-0' } },
      { name: 'another name of the actor', command: { ...whole, actor: { type: 'user', name: 'theme-sync' } } },
      { name: 'no name of the actor', command: { ...whole, actor: { type: 'user' } } },
      { name: 'another type of actor', command: { ...whole, actor: { type: 'script', name: 'entry-sync' } } },
      { name: 'an op that is refused', command: { ...whole, ops: [del(RULE)] } },
      { name: 'the command of one that was taken back', command: entryTakenBack('c-1') },
    ],
  };
  for (const c of commands.allowed) if (!entryPutAllowed(c.command)) throw new Error(`entry vector "${c.name}" should be allowed`);
  for (const c of commands.refused) if (entryPutAllowed(c.command)) throw new Error(`entry vector "${c.name}" should be refused`);

  const MIB = ENTRY_LIMITS.vaultBytes, BUDGET = LIMITS.stateBudget;
  const n = entryRowBytes(RULE, good), d = entryRowBytes(RULE, gone);
  const fit = (name, entryBytes, stateBytes, bytesNow, row) => {
    const size = { entryBytes, stateBytes, stateBudget: BUDGET };
    return { name, ...size, bytesNow, key: RULE, row, expect: entryFits(size, bytesNow, RULE, row) };
  };
  const fits = [
    fit('a new row in an empty vault', 0, 0, 0, good),
    fit('up to the limit of the entries, to the byte', MIB - n, MIB - n, 0, good),
    fit('one byte past it', MIB - n + 1, MIB - n + 1, 0, good),
    fit('a row that grows counts for what it adds', MIB - 10, MIB - 10, n - 10, good),
    fit('and for no byte more', MIB - 10, MIB - 10, n - 11, good),
    fit('a row that stays as large, far past the limit', MIB + 5000, MIB + 5000, n, good),
    fit('a row that shrinks, far past the limit', MIB + 5000, MIB + 5000, n + 100, good),
    fit('a deletion past the limit, also one that grows the row', MIB + 5000, MIB + 5000, n, gone),
    fit('a deletion of nothing past the limit', MIB + 5000, MIB + 5000, 0, gone),
    fit('up to the budget of the state, to the byte', 1000, BUDGET - n, 0, good),
    fit('one byte past the budget', 1000, BUDGET - n + 1, 0, good),
    fit('a deletion up to the budget', 1000, BUDGET - d, 0, gone),
    fit('a deletion one byte past the budget', 1000, BUDGET - d + 1, 0, gone),
    fit('a row that shrinks past the budget', 1000, BUDGET + 1000, n + 1, good),
  ];

  // A journal of two computers (`desktop` and `phone1` are names of fixture keys: here both are desktops). `phone1` writes the setting over the desktop's, and deletes the rule. The desktop's
  // command `e-6` was made before that (baseSeq 3) for the setting, waited, and is taken back: what is in the journal under its id is the command with no effect. The pin behind it follows.
  const journal = [
    { device: 'desktop', baseSeq: 0, command: cmd('e-1', [profile('prof'), space('home', 'prof', 'Home')]) },
    { device: 'desktop', baseSeq: 1, command: entryPut('e-2', SIZE, entryRow('compact')) },
    { device: 'desktop', baseSeq: 2, command: entryPut('e-3', RULE, entryRow({ site: 'figma.com', space: 'Design' })) },
    { device: 'phone1', baseSeq: 3, command: entryPut('e-4', SIZE, entryRow('large')) },
    { device: 'phone1', baseSeq: 4, command: entryPut('e-5', RULE, gone) },
    { device: 'desktop', baseSeq: 3, command: entryTakenBack('e-6'), takenBack: true },
    { device: 'desktop', baseSeq: 5, command: cmd('e-7', [pin('pin-1', 'home', 'https://example.com/', 'Behind it')]) },
    { device: 'phone1', baseSeq: 7, command: entryPut('e-8', 'cfg.hook.on-start', entryRow({ run: 'x' })), laterBuild: true },
    { device: 'phone1', baseSeq: 8, command: entryPut('e-9', 'cfg.menu.tools', { v: 2, value: { label: 'Tools' } }), laterBuild: true },
    { device: 'desktop', baseSeq: 9, command: entryPut('e-10', 'cfg.rule.docs', entryRow({ site: 'docs.example' })) },
    { device: 'phone1', baseSeq: 10, command: entryPut('e-11', 'cfg.rule.docs', gone), otherHash: true },
    // The same row three times, with every scope there is: it counts for the letters of its scope too.
    { device: 'phone1', baseSeq: 11, command: cmd('e-12', [put('cfg.panel.s1', entryRow({ side: 'left' }))]) },
    { device: 'phone1', baseSeq: 12, command: cmd('e-13', [put('cfg.panel.s2', entryRow({ side: 'left' }), { scope: 'phones' })]), otherScope: true },
    { device: 'phone1', baseSeq: 13, command: cmd('e-14', [without(put('cfg.panel.s3', entryRow({ side: 'left' })), 'scope')]), otherScope: true },
  ];
  const state = newState();
  const hashes = [stateHash(state)];
  journal.forEach((c, i) => {
    applyCommand(state, c.command, { seq: i + 1, device: c.device, baseSeq: c.baseSeq, minReaderVersion: 2 });
    c.stateHash = stateHash(state);
    hashes.push(c.stateHash);
  });
  const settings = serializeState(state).collections.settings;
  const bytes = Object.fromEntries(Object.entries(settings).map(([k, r]) => [k, recordBytes(k, r.value, r.scope)]));
  const entryBytes = Object.entries(bytes).filter(([k]) => isEntryRowKey(k)).reduce((sum, [, n]) => sum + n, 0);
  const reader = {
    description: 'A journal of two computers. The tests seal each command by `device` at `minReaderVersion` 2 and `baseSeq`, and readers of version 2, 3 and 4 reach `stateHash` after each. `takenBack`: the command that took the place of one that was taken back; the hash stays as it was. `laterBuild`: a row only a later build writes; it is kept, counted and ignored. `otherHash`: a deletion whose hash is another version than the one it replaces; it deletes the entry all the same. `otherScope`: a row with the scope `phones`, or with none. `bytes`: what the state counts for each row.',
    commands: journal,
    expect: { cursor: journal.length, stateHash: hashes.at(-1), settings, bytes, entryBytes, kinds: Object.fromEntries(Object.entries(settings).map(([k, r]) => [k, readEntryRow(k, r.value, r.scope).kind])) },
  };

  // The command with no effect: the hash and the size of the state before it and after it.
  const vaults = {
    empty: [],
    noRows: [journal[0].command],
    rows: journal.slice(0, 5).map((c) => c.command),
    themes: [{ v: 2, id: 't-1', cause: 't-1', ...themePutCommand('harbor', { colors: 'accent = "#336699"\n' }) }],
    // The theme whose id is the very one the command for `e-6` is made of, with as many parts as a theme can have (9: 0 to 8).
    sameId: [{ v: 2, id: 't-2', cause: 't-2', ...themePutCommand(entryTakenBackKey('e-6').slice('theme.'.length, -2), { colors: `# ${'x'.repeat(24100)}\n` }) }],
  };
  // The same with a tenth part that somebody wrote by hand. No Crescent does.
  vaults.loosePart = [...vaults.sameId, cmd('t-3', [put(entryTakenBackKey('e-6'), 'AAAA')])];
  const madeOf = (list) => {
    const s = newState();
    list.forEach((command, i) => applyCommand(s, command, { seq: i + 1, device: 'd' }));
    return s;
  };
  const noEffect = (name, id, vault) => {
    const s = madeOf(vaults[vault]);
    const before = { stateHash: stateHash(s), bytes: s.bytes };
    const command = entryTakenBack(id);
    applyCommand(s, command, { seq: vaults[vault].length + 1, device: 'd' });
    return { name, vault, id, key: entryTakenBackKey(id), command, before, after: { stateHash: stateHash(s), bytes: s.bytes }, conflicts: s.conflicts.length };
  };
  const cases = [
    noEffect('a vault with entry rows', 'e-6', 'rows'),
    noEffect('a UUID', '0b54a7b8-3f0e-4c53-9a52-1f4f6f6f2b11', 'rows'),
    noEffect('the longest id', 'Z'.repeat(128), 'rows'),
    noEffect('every kind of letter an id can have', 'Az09_-', 'rows'),
    noEffect('a vault with a theme: it stays', 'e-6', 'themes'),
    noEffect('a vault with a theme of that very id, with a head and nine parts: all of it stays', 'e-6', 'sameId'),
    noEffect('a vault with no settings at all', 'e-6', 'noRows'),
    noEffect('an empty vault', 'e-6', 'empty'),
  ];
  for (const c of cases) if (encode(c.before) !== encode(c.after) || c.conflicts) throw new Error(`entry vector "${c.name}": the command has an effect`);
  // Where somebody wrote that tenth part by hand, it goes, and nothing else: the state is the one without it.
  const loosePart = noEffect('a tenth part that was written by hand', 'e-6', 'loosePart');
  if (loosePart.after.stateHash !== stateHash(madeOf(vaults.sameId)) || loosePart.before.stateHash === loosePart.after.stateHash || loosePart.conflicts) throw new Error('entry vector: more than the loose part goes');
  const back = entryTakenBack('e-6');
  const others = [
    { name: 'the key of another id', command: { ...back, ops: [del(entryTakenBackKey('e-7'))] } },
    { name: 'the key of a theme', command: { ...back, ops: [del('theme.harbor')] } },
    { name: 'the head of the theme with that id', command: { ...back, ops: [del(entryTakenBackKey('e-6').slice(0, -2))] } },
    { name: 'a part that a theme can have', command: { ...back, ops: [del(entryTakenBackKey('e-6').replace(/9$/, '8'))] } },
    { name: 'the row of the entry', command: { ...back, ops: [del(SIZE)] } },
    { name: 'a second op', command: { ...back, ops: [...back.ops, ...back.ops] } },
    { name: 'the name of theme sync', command: { ...back, actor: { type: 'user', name: 'theme-sync' } } },
    { name: 'another cause', command: { ...back, cause: 'e-7' } },
    { name: 'a time', command: { ...back, at: 1790000000000 } },
    { name: 'a scope on the op', command: { ...back, ops: [{ ...back.ops[0], scope: 'all' }] } },
  ];
  for (const c of others) if (isEntryTakenBack(c.command)) throw new Error(`entry vector "${c.name}" is not the command with no effect`);

  return {
    description: 'Entry record vectors (SPEC 6.15). `keys`: keys that are known, with the kind and the id in each; `badKeys`: keys that are not. `rows`: an entry\'s value (or the version it `deletes`), its version, its row, the bytes of the row\'s value, what it counts for (6.8) and its command. `reads`: a row, what the state counts for it (`bytes`, with its own scope) and what a reader makes of it (`kind` live, deleted, unsupported, or unknown for a key that is not known). `settingsReader`: rows that are all live, and whether the reader of settings.toml takes the value; one that it refuses is kept, not installed and not written over. `ops`: what a joined desktop may send of these rows. `commands`: the same for the whole command. `fits`: whether a row may be written over one that counts `bytesNow`. `takenBack`: the command with no effect for the id of one that is taken back, with the state before and after it (`vaults`: the commands that make the state); `loosePart`: a vault where somebody wrote the row it names by hand, which is the only thing that goes; `others`: commands that are not it. `reader`: a journal that readers of version 2, 3 and 4 apply to the same state.',
    limits: { ...ENTRY_LIMITS, valueDepth: LIMITS.valueDepth, stateBudget: LIMITS.stateBudget },
    settings: SYNCED_SETTINGS,
    keys: known,
    badKeys,
    rows,
    reads,
    settingsReader,
    ops: { allowed, refused },
    commands,
    fits,
    takenBack: { vaults, cases, loosePart, others },
    reader,
  };
}
