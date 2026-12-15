// Copyright 2026 Crescent Authors. MIT License.
// The reference reducer of protocol v2: a replicated tree of Profiles, Spaces, folders, pins, splits and
// Today tabs, plus keyed collections (settings, extensions...). The C++ core in native/core/sync must
// produce the same state, byte for byte, for every vector. See SPEC.md section 6.
//
// Rules in one paragraph: commands are applied strictly in Hub `seq` order, each op on its own; an op
// that cannot apply (missing node or parent, cycle, wrong parent type, tombstoned id) is a no-op and is
// noted in the conflict log; a split is normalized once at the end of every command.
import { encode, setOwn } from './cjson.mjs';
import { sha256, } from './crypto.mjs';
import { POS_PATTERN } from './pos.mjs';

// Lengths are UTF-8 bytes (not UTF-16 units or characters), so every language counts the same.
export const LIMITS = { name: 256, icon: 64, theme: 64, url: 8192, title: 2048, blobBytes: 12 * 1024 * 1024, valueBytes: 4096, valueDepth: 60, splitPanes: 4, splitDepth: 2, ratioTotal: 10000, conflicts: 200, stateBudget: 16 * 1024 * 1024, stateSlack: 512 * 1024,
  // A device's open tabs (SPEC 6.10): at most this many in one Space, in all, and in node bytes (6.8), per device.
  heldPerSpace: 200, heldPerDevice: 500, heldBytesPerDevice: 256 * 1024, deviceName: 64 };
// `devices` (a device's own label, SPEC 6.10) counts only in a command that says it needs reader version 4.
export const COLLECTIONS = ['settings', 'extensions', 'shortcuts', 'routes', 'boosts', 'history', 'devices'];
export const ACTORS = ['user', 'import', 'sync', 'script', 'agent'];
export const NODE_TYPES = ['profile', 'space', 'folder', 'pin', 'split', 'tab'];
export const OP_TYPES = ['node.create', 'node.move', 'node.setMeta', 'node.setContent', 'split.setLayout', 'node.trash', 'node.purge', 'collection.put', 'collection.delete', 'node.setCapture', 'tab.close', 'tab.forget'];
// The reader version this reducer implements: 3 adds captures (SPEC 6.9), 4 adds each device's open tabs (6.10). A command that uses them carries that
// minReaderVersion; inside a command marked lower, they are what an older reader makes of them (an unknown op, an invalid op), so every replica applies the same thing.
export const READER_VERSION = 4;

const ID = /^[A-Za-z0-9_-]{1,128}$/;
// `root` and `trash` are the names of containers, so a node may not take them as its id (they stay legal as parent references).
const RESERVED_IDS = ['root', 'trash'];
const KEY = /^[A-Za-z0-9_.:-]{1,64}$/;
const ALLOWED_PARENTS = {
  profile: ['root', 'trash'],
  space: ['profile', 'trash'],
  folder: ['space', 'folder', 'archive', 'trash'],
  pin: ['space', 'folder', 'split', 'fav', 'archive', 'trash'],
  tab: ['today', 'split', 'archive', 'trash'],
  split: ['space', 'folder', 'today', 'archive', 'trash'],
};
const META_TYPES = ['profile', 'space', 'folder'];
const CONTENT_TYPES = ['pin', 'tab'];

// Growth of the state budget is checked on every op that can grow a node (create, move, trash, set*, put). Split normalization (which runs after the
// ops of a command) can grow a layout by at most about 1 KiB per split, and a command has at most 256 ops, so it can take the state past the budget by
// less than `stateSlack` (512 KiB); an op that touches a split is refused once the state is at or over the budget, so that overshoot cannot repeat. A serialized
// state is valid up to the budget plus the slack, which is why a state the reducer produced always loads again.
export function newState() {
  return { nodes: new Map(), collections: new Map(), tombstones: new Set(), conflicts: [], lastSeq: 0, bytes: 0 };
}
export function cloneState(s) {
  const nodes = new Map();
  for (const [id, n] of s.nodes) nodes.set(id, structuredClone(n));
  const collections = new Map();
  for (const [name, m] of s.collections) collections.set(name, new Map([...m].map(([k, v]) => [k, structuredClone(v)])));
  return { nodes, collections, tombstones: new Set(s.tombstones), conflicts: s.conflicts.map((c) => ({ ...c })), lastSeq: s.lastSeq, bytes: s.bytes };
}

// ---- the state budget (SPEC 6.8) ----------------------------------------------------------------------
// An upper bound on the serialized state, kept per node and per collection record and summed in `state.bytes`, so every replica refuses the
// same op (STATE_FULL) and a snapshot always fits. Pure integer arithmetic over canonical JSON lengths.
const cjsonLength = (v) => Buffer.byteLength(encode(v));
export function nodeBytes(n) {
  return n.id.length + n.type.length + n.parent.length + n.pos.length + 64 +
    (n.meta ? cjsonLength(n.meta) : 0) + (n.content ? cjsonLength(n.content) : 0) + (n.layout ? cjsonLength(n.layout) : 0) +
    (n.capture ? cjsonLength(n.capture) : 0) + (n.held ? cjsonLength(n.held) : 0);
}
export const recordBytes = (key, value, scope) => key.length + cjsonLength(value) + (scope ? scope.length : 0) + 32;
const tombstoneBytes = (id) => id.length + 4;
// Re-measures a node after any change and keeps state.bytes right.
function resize(state, node) {
  const b = nodeBytes(node);
  state.bytes += b - (node._b ?? 0);
  node._b = b;
}
export function measure(state) {
  state.bytes = 0;
  for (const n of state.nodes.values()) { n._b = nodeBytes(n); state.bytes += n._b; }
  for (const m of state.collections.values()) for (const [k, r] of m) { r._b = recordBytes(k, r.value, r.scope); state.bytes += r._b; }
  for (const t of state.tombstones) state.bytes += tombstoneBytes(t);
  return state;
}
const depthOf = (v) => (Array.isArray(v) ? 1 + Math.max(0, ...v.map(depthOf)) : v !== null && typeof v === 'object' ? 1 + Math.max(0, ...Object.values(v).map(depthOf)) : 0);

// ---- field validation -------------------------------------------------------------------------
const isStr = (v, max, min = 0) => { if (typeof v !== 'string') return false; const n = Buffer.byteLength(v, 'utf8'); return n >= min && n <= max; };
const isObj = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
function onlyKeys(obj, allowed) { return Object.keys(obj).every((k) => allowed.includes(k)); }
function validMeta(m) {
  return isObj(m) && onlyKeys(m, ['name', 'icon', 'theme']) && isStr(m.name, LIMITS.name, 1) &&
    (m.icon === undefined || isStr(m.icon, LIMITS.icon)) && (m.theme === undefined || isStr(m.theme, LIMITS.theme));
}
// A pin's snooze (SPEC 6.1): when it wakes, in milliseconds since the Unix epoch, after 1970 and before 2100.
const SNOOZE_BEFORE = 4102444800000;
const isSnooze = (v) => Number.isSafeInteger(v) && v > 0 && v < SNOOZE_BEFORE;
function validContent(c) {
  return isObj(c) && onlyKeys(c, ['url', 'title', 'icon', 'snooze']) && isStr(c.url, LIMITS.url) && isStr(c.title, LIMITS.title) &&
    (c.icon === undefined || isStr(c.icon, LIMITS.icon)) && (c.snooze === undefined || isSnooze(c.snooze));
}
// A snapshot's reference (SPEC 6.9): the sealed file's SHA-256 and length, its own key (32 bytes, canonical base64), when and how it was taken.
const KEY32 = /^[A-Za-z0-9+/]{42}[AEIMQUYcgkosw048]=$/;
export function validCapture(c) {
  return isObj(c) && onlyKeys(c, ['hash', 'bytes', 'key', 'capturedAt', 'mode']) && typeof c.hash === 'string' && /^[0-9a-f]{64}$/.test(c.hash) &&
    Number.isSafeInteger(c.bytes) && c.bytes >= 1 && c.bytes <= LIMITS.blobBytes && typeof c.key === 'string' && KEY32.test(c.key) &&
    isSnooze(c.capturedAt) && (c.mode === 'page' || c.mode === 'reader');
}
// A device's open tab (SPEC 6.10): which device has it, set by the reducer from the envelope's `device`, and when it last changed it (display only).
const validHeld = (h) => isObj(h) && onlyKeys(h, ['device', 'at']) && validId(h.device) && (h.at === undefined || (Number.isSafeInteger(h.at) && h.at >= 0));
// A device's own label (SPEC 6.10): the name the person sees on the other devices, and the kind of device.
export const validDeviceRecord = (v) => isObj(v) && onlyKeys(v, ['name', 'platform']) && isStr(v.name, LIMITS.deviceName, 1) &&
  (v.platform === undefined || (typeof v.platform === 'string' && /^[a-z0-9]{1,32}$/.test(v.platform)));
// The reader version a serialized state needs: 4 when a node is a device's open tab or a device has a label (6.10), 3 when a node carries a capture (6.9).
// A snapshot of it says so, and one that understates it is refused when it is opened, so an older reader never installs what it would drop (and hash differently).
export function requiredStateReaderVersion(state) {
  if (!isObj(state) || !Array.isArray(state.nodes)) return 2;
  // The key itself is what a version-3 reader chokes on (an unknown collection), so an empty `devices` counts as much as a full one.
  if (state.nodes.some((n) => isObj(n) && n.held !== undefined) || (isObj(state.collections) && Object.hasOwn(state.collections, 'devices'))) return 4;
  return state.nodes.some((n) => isObj(n) && n.capture !== undefined) ? 3 : 2;
}
// The reader version a command needs: 4 when it uses open tabs or device labels, 3 when it uses captures.
export function requiredReaderVersion(command) {
  const ops = (isObj(command) && Array.isArray(command.ops) ? command.ops : []).filter(isObj);
  if (ops.some((op) => op.hold !== undefined || op.op === 'tab.close' || op.op === 'tab.forget' || ((op.op === 'collection.put' || op.op === 'collection.delete') && op.collection === 'devices'))) return 4;
  return ops.some((op) => op.op === 'node.setCapture' || (op.op === 'node.create' && op.capture !== undefined)) ? 3 : 2;
}
// A layout is a tree: a branch has an orientation, children (a member id or another branch) and one ratio per child; the root also names the
// focused member. At most 4 leaves in all, and branches nest at most LIMITS.splitDepth deep below the root.
function leafCount(branch) { return branch.children.reduce((n, c) => n + (typeof c === 'string' ? 1 : leafCount(c)), 0); }
function validBranch(b, depth, root) {
  if (!isObj(b) || !onlyKeys(b, root ? ['orientation', 'children', 'ratios', 'focus'] : ['orientation', 'children', 'ratios'])) return false;
  if (b.orientation !== 'horizontal' && b.orientation !== 'vertical') return false;
  if (!Array.isArray(b.children) || b.children.length > LIMITS.splitPanes || !Array.isArray(b.ratios) || b.ratios.length > LIMITS.splitPanes) return false;
  if (!b.ratios.every((r) => Number.isSafeInteger(r) && r >= 0 && r <= 1e6)) return false;
  for (const c of b.children) {
    if (typeof c === 'string') { if (!validNodeId(c)) return false; }
    else if (depth >= LIMITS.splitDepth || !validBranch(c, depth + 1, false)) return false;
  }
  return root ? (b.focus === null || validNodeId(b.focus)) : true;
}
function validLayout(l) { return validBranch(l, 0, true) && leafCount(l) <= LIMITS.splitPanes; }
const validId = (v) => typeof v === 'string' && ID.test(v);
const validNodeId = (v) => validId(v) && !RESERVED_IDS.includes(v);
const validPos = (v) => typeof v === 'string' && v.length <= 64 && POS_PATTERN.test(v);
const validParentRef = (v) => typeof v === 'string' && v.length <= 140 && (v === 'root' || v === 'trash' || ID.test(v) || /^(today|fav|archive):[A-Za-z0-9_-]{1,128}$/.test(v));

export function validateCommand(c) {
  return isObj(c) && onlyKeys(c, ['v', 'id', 'actor', 'cause', 'at', 'ops']) && c.v === 2 && validId(c.id) &&
    isObj(c.actor) && onlyKeys(c.actor, ['type', 'name']) && ACTORS.includes(c.actor.type) && (c.actor.name === undefined || isStr(c.actor.name, 64)) &&
    validId(c.cause) && (c.at === undefined || (Number.isSafeInteger(c.at) && c.at >= 0)) &&
    Array.isArray(c.ops) && c.ops.length >= 1 && c.ops.length <= 256;
}

// ---- tree helpers -----------------------------------------------------------------------------
function parentKind(state, ref) {
  if (ref === 'root') return { kind: 'root' };
  if (ref === 'trash') return { kind: 'trash' };
  const m = /^(today|fav|archive):(.+)$/.exec(ref);
  if (m) {
    const owner = state.nodes.get(m[2]);
    const want = m[1] === 'fav' ? 'profile' : 'space';
    return owner && owner.type === want ? { kind: m[1], owner: owner.id } : null;
  }
  const node = state.nodes.get(ref);
  return node ? { kind: node.type, owner: node.id } : null;
}
// Does moving `id` under `ref` make a cycle? Walks the chain of owners.
function createsCycle(state, id, ref) {
  let at = ref;
  const seen = new Set();  // the state has no cycle, so this only stops a walk through a state that somehow has one
  for (;;) {
    const info = parentKind(state, at);
    if (!info || !info.owner) return false;
    if (info.owner === id || seen.has(info.owner)) return true;
    seen.add(info.owner);
    const node = state.nodes.get(info.owner);
    if (!node) return false;
    at = node.parent;
  }
}
// What a split may hold, from where it sits: pins under a Space or folder, tabs under Today; in the Archive or Trash whatever it already
// holds (null = either). This is what lets a split dissolve into its parent and leave the survivor somewhere legal (6.5).
function splitHolds(state, split) {
  const kind = parentKind(state, split.parent)?.kind;
  if (kind === 'space' || kind === 'folder') return 'pin';
  if (kind === 'today') return 'tab';
  const first = members(state, split.id)[0];
  return first ? first.type : null;
}
function splitAccepts(state, splitId, memberType) {
  const split = state.nodes.get(splitId);
  const holds = splitHolds(state, split);
  return holds === null || holds === memberType;
}
// Where a page lives decides what it is: Today holds tabs; Spaces, folders and Favorites hold pins; a split holds what its own place says
// (splitHolds); the Archive and Trash keep whatever the page is. Pinning and unpinning a page is therefore a move that keeps its identity.
function pageTypeFor(state, info, parentRef, current) {
  if (info.kind === 'space' || info.kind === 'folder' || info.kind === 'fav') return 'pin';
  if (info.kind === 'today') return 'tab';
  if (info.kind === 'split') return splitHolds(state, state.nodes.get(parentRef)) ?? current;
  return current;
}
// The member type a split's own destination calls for (null = leave members as they are).
const membersTypeFor = (kind) => (kind === 'space' || kind === 'folder' ? 'pin' : kind === 'today' ? 'tab' : null);
function members(state, splitId) {
  return [...state.nodes.values()].filter((n) => n.parent === splitId).sort(byPos);
}
function byPos(a, b) { return a.pos < b.pos ? -1 : a.pos > b.pos ? 1 : a.id < b.id ? -1 : a.id > b.id ? 1 : 0; }
export function children(state, ref) { return [...state.nodes.values()].filter((n) => n.parent === ref).sort(byPos); }

// ---- a device's open tabs (SPEC 6.10) ------------------------------------------------------------
// Would `device`'s open tabs stay within their limits if `next` took the place of the node `id`? Counts every node: a port may keep counters instead.
function heldFits(state, device, id, next) {
  let count = 1, inSpace = 1, bytes = nodeBytes(next);
  for (const n of state.nodes.values()) {
    if (n.held?.device !== device || n.id === id) continue;
    count++;
    bytes += n._b ?? nodeBytes(n);
    if (n.parent === next.parent) inSpace++;
  }
  return count <= LIMITS.heldPerDevice && inSpace <= LIMITS.heldPerSpace && bytes <= LIMITS.heldBytesPerDevice;
}
// Removes a node that is a device's open tab. No tombstone: only its own device ever writes it, in deviceSeq order, so no late op can bring it back.
function dropHeld(state, node) {
  state.bytes -= node._b ?? 0;
  state.nodes.delete(node.id);
}

// ---- the reducer ------------------------------------------------------------------------------
export function applyCommand(state, command, ctx) {
  const { seq, device = '', baseSeq = 0, track = true, minReaderVersion = 2 } = ctx;
  const v3 = minReaderVersion >= 3;  // captures count only in a command that says it needs reader version 3
  const v4 = minReaderVersion >= 4;  // open tabs and device labels count only in a command that says it needs reader version 4
  const note = (index, code, extra = {}) => {
    if (!track) return;
    state.conflicts.push({ seq, command: command?.id ?? '', op: index, code, ...extra });
    if (state.conflicts.length > LIMITS.conflicts) state.conflicts.shift();
  };
  if (seq > state.lastSeq) state.lastSeq = seq;
  if (!validateCommand(command)) { note(-1, 'INVALID_COMMAND'); return state; }
  const dirty = new Set();
  // The `held` group a device's open tab gets from an op of its own device: the device from the envelope, never from the op; `at` from the command, for display.
  // A command without `at` keeps the time the tab had.
  const heldNow = (prev) => (command.at !== undefined ? { device, at: command.at } : prev?.at !== undefined ? { device, at: prev.at } : { device });
  const notOwner = (node) => node.held !== undefined && node.held.device !== device;
  const stamp = (node, group, index) => {
    const w = (node._w ??= {});
    const earlier = w[group];
    if (track && earlier && earlier[1] !== device && baseSeq < earlier[0]) note(index, 'CONCURRENT_OVERWRITE', { id: node.id, field: group });
    w[group] = [seq, device];
  };
  // The ids this command has removed with no tombstone (tab.close, tab.forget; 6.10): a node made under one of them later in the same command is refused, so that what a reader of the
  // journal learns by comparing the tree before and after the command (a node there only after was made, one there only before was removed) is never ambiguous. (A purge tombstones its ids.)
  const removed = new Set();
  command.ops.forEach((op, index) => {
    const bad = (code, extra) => note(index, code, extra);
    if (!isObj(op) || typeof op.op !== 'string') return bad('INVALID_OP');
    switch (op.op) {
      case 'node.create': {
        if (!onlyKeys(op, ['op', 'id', 'type', 'parent', 'pos', 'meta', 'content', 'layout', ...(v3 ? ['capture'] : []), ...(v4 ? ['hold'] : [])]) ||
            !validNodeId(op.id) || !NODE_TYPES.includes(op.type) || !validParentRef(op.parent) || !validPos(op.pos)) return bad('INVALID_OP');
        if (op.capture !== undefined && (!CONTENT_TYPES.includes(op.type) || !validCapture(op.capture))) return bad('INVALID_OP');
        // `hold: true` makes the tab this device's open tab (6.10); only a tab, only from a device
        if (op.hold !== undefined && (op.hold !== true || op.type !== 'tab' || !validId(device))) return bad('INVALID_OP');
        const wantsMeta = META_TYPES.includes(op.type), wantsContent = CONTENT_TYPES.includes(op.type), wantsLayout = op.type === 'split';
        if ((wantsMeta ? !validMeta(op.meta) : op.meta !== undefined) || (wantsContent ? !validContent(op.content) : op.content !== undefined) ||
            (wantsLayout ? !validLayout(op.layout) : op.layout !== undefined)) return bad('INVALID_OP');
        if (state.tombstones.has(op.id)) return bad('TOMBSTONED', { id: op.id });
        if (state.nodes.has(op.id)) return bad('ALREADY_EXISTS', { id: op.id });
        if (removed.has(op.id)) return bad('REMOVED_IN_COMMAND', { id: op.id });  // an open tab this command closed or forgot: its id is not made again in it (6.10)
        const info = parentKind(state, op.parent);
        if (!info) return bad('PARENT_MISSING', { id: op.id });
        if (!ALLOWED_PARENTS[op.type].includes(info.kind)) return bad('BAD_PARENT_TYPE', { id: op.id });
        // an open tab lives directly under Today (a split under Today included is no place for it); this decides before any split's room does
        if (op.hold && info.kind !== 'today') return bad('BAD_PARENT_TYPE', { id: op.id });
        if (info.kind === 'split' && !splitAccepts(state, op.parent, op.type)) return bad('BAD_PARENT_TYPE', { id: op.id });
        if (info.kind === 'split' && members(state, op.parent).length >= LIMITS.splitPanes) return bad('SPLIT_FULL', { id: op.id });
        const node = { id: op.id, type: op.type, parent: op.parent, pos: op.pos };
        if (wantsMeta) node.meta = structuredClone(op.meta);
        if (wantsContent) node.content = structuredClone(op.content);
        if (wantsLayout) node.layout = structuredClone(op.layout);
        if (op.capture !== undefined) node.capture = structuredClone(op.capture);
        if (op.hold) node.held = heldNow();
        node._w = { p: [seq, device] };
        if (node.held && !heldFits(state, device, null, node)) return bad('OPEN_TABS_FULL', { id: op.id });
        if (state.bytes + nodeBytes(node) > LIMITS.stateBudget) return bad('STATE_FULL', { id: op.id });
        state.nodes.set(op.id, node);
        resize(state, node);
        if (info.kind === 'split') dirty.add(op.parent);
        if (wantsLayout) dirty.add(op.id);
        break;
      }
      case 'node.move': {
        if (!onlyKeys(op, v4 ? ['op', 'id', 'parent', 'pos', 'hold'] : ['op', 'id', 'parent', 'pos']) || !validNodeId(op.id) || !validParentRef(op.parent) || !validPos(op.pos) ||
            (op.hold !== undefined && (op.hold !== true || !validId(device)))) return bad('INVALID_OP');
        const node = state.nodes.get(op.id);
        if (!node) return bad(state.tombstones.has(op.id) ? 'TOMBSTONED' : 'NODE_MISSING', { id: op.id });
        if (notOwner(node)) return bad('NOT_OWNER', { id: op.id });  // another device's open tab is shown, never moved (6.10)
        const info = parentKind(state, op.parent);
        if (!info) return bad('PARENT_MISSING', { id: op.id });
        const isPage = node.type === 'pin' || node.type === 'tab';
        if (op.hold && !isPage) return bad('WRONG_TYPE', { id: op.id });
        const newType = isPage ? pageTypeFor(state, info, op.parent, node.type) : node.type;
        if (!ALLOWED_PARENTS[newType].includes(info.kind)) return bad('BAD_PARENT_TYPE', { id: op.id });
        // An open tab stays one only directly under Today; `hold` makes a page one only there. Its own device may not put it into a split under Today
        // (a split's tabs are shared, 6.10); anywhere else (a Space, a folder, Favorites, the Archive, the Trash) it stops being one.
        if (op.hold && info.kind !== 'today') return bad('BAD_PARENT_TYPE', { id: op.id });
        if (node.held && info.kind === 'split' && parentKind(state, state.nodes.get(op.parent).parent)?.kind === 'today') return bad('BAD_PARENT_TYPE', { id: op.id });
        if (op.parent === op.id || createsCycle(state, op.id, op.parent)) return bad('CYCLE', { id: op.id });
        if (info.kind === 'split' && op.parent !== node.parent && members(state, op.parent).length >= LIMITS.splitPanes) return bad('SPLIT_FULL', { id: op.id });
        const old = state.nodes.get(node.parent);
        if (old && old.type === 'split') dirty.add(old.id);
        if (info.kind === 'split') dirty.add(op.parent);
        const held = info.kind === 'today' && (op.hold || node.held) ? heldNow(node.held) : undefined;
        const next = { ...node, parent: op.parent, pos: op.pos, type: newType, held };
        if (held === undefined) delete next.held;
        if (held && !heldFits(state, device, node.id, next)) return bad('OPEN_TABS_FULL', { id: op.id });
        { const delta = nodeBytes(next) - (node._b ?? 0); const touchesSplit = info.kind === 'split' || node.type === 'split'; if (touchesSplit ? state.bytes + Math.max(delta, 0) > LIMITS.stateBudget : delta > 0 && state.bytes + delta > LIMITS.stateBudget) return bad('STATE_FULL', { id: op.id }); }
        stamp(node, 'p', index);
        node.parent = op.parent;
        node.pos = op.pos;
        node.type = newType;
        if (held) node.held = held; else delete node.held;
        if (node.type === 'split') {
          const want = membersTypeFor(info.kind);
          if (want) for (const m of members(state, node.id)) { m.type = want; resize(state, m); }
          dirty.add(node.id); // a split rescued from the Trash is normalized again
        }
        resize(state, node);
        break;
      }
      case 'node.trash': {
        if (!onlyKeys(op, ['op', 'id', 'pos']) || !validNodeId(op.id) || (op.pos !== undefined && !validPos(op.pos))) return bad('INVALID_OP');
        const node = state.nodes.get(op.id);
        if (!node) return bad(state.tombstones.has(op.id) ? 'TOMBSTONED' : 'NODE_MISSING', { id: op.id });
        if (notOwner(node)) return bad('NOT_OWNER', { id: op.id });
        const old = state.nodes.get(node.parent);
        if (old && old.type === 'split') dirty.add(old.id);
        { const next = { ...node, parent: 'trash', pos: op.pos ?? 'i' }; delete next.held; const delta = nodeBytes(next) - (node._b ?? 0); if (delta > 0 && state.bytes + delta > LIMITS.stateBudget) return bad('STATE_FULL', { id: op.id }); }
        stamp(node, 'p', index);
        node.parent = 'trash';
        node.pos = op.pos ?? 'i';
        delete node.held;  // its own device trashed it: it is a page in the Trash like any other
        resize(state, node);
        break;
      }
      case 'node.purge': {
        if (!onlyKeys(op, ['op', 'id']) || !validNodeId(op.id)) return bad('INVALID_OP');
        const node = state.nodes.get(op.id);
        if (!node) return bad(state.tombstones.has(op.id) ? 'TOMBSTONED' : 'NODE_MISSING', { id: op.id });
        if (node.parent !== 'trash') return bad('NOT_IN_TRASH', { id: op.id });
        const doomed = new Set([op.id]);
        for (let grew = true; grew;) {
          grew = false;
          for (const n of state.nodes.values()) {
            if (doomed.has(n.id)) continue;
            const info = parentKind(state, n.parent);
            if (info?.owner && doomed.has(info.owner)) { doomed.add(n.id); grew = true; }
          }
        }
        for (const id of doomed) {
          state.bytes -= state.nodes.get(id)._b ?? 0;
          state.nodes.delete(id);
          if (!state.tombstones.has(id)) { state.tombstones.add(id); state.bytes += tombstoneBytes(id); }
          dirty.delete(id);
        }
        break;
      }
      case 'node.setMeta': {
        if (!onlyKeys(op, ['op', 'id', 'meta']) || !validNodeId(op.id) || !validMeta(op.meta)) return bad('INVALID_OP');
        const node = state.nodes.get(op.id);
        if (!node) return bad(state.tombstones.has(op.id) ? 'TOMBSTONED' : 'NODE_MISSING', { id: op.id });
        if (!META_TYPES.includes(node.type)) return bad('WRONG_TYPE', { id: op.id });
        { const delta = nodeBytes({ ...node, meta: op.meta }) - (node._b ?? 0); if (delta > 0 && state.bytes + delta > LIMITS.stateBudget) return bad('STATE_FULL', { id: op.id }); }
        stamp(node, 'm', index);
        node.meta = structuredClone(op.meta);
        resize(state, node);
        break;
      }
      case 'node.setContent': {
        if (!onlyKeys(op, ['op', 'id', 'content']) || !validNodeId(op.id) || !validContent(op.content)) return bad('INVALID_OP');
        const node = state.nodes.get(op.id);
        if (!node) return bad(state.tombstones.has(op.id) ? 'TOMBSTONED' : 'NODE_MISSING', { id: op.id });
        if (!CONTENT_TYPES.includes(node.type)) return bad('WRONG_TYPE', { id: op.id });
        if (notOwner(node)) return bad('NOT_OWNER', { id: op.id });
        const next = { ...node, content: op.content, ...(node.held ? { held: heldNow(node.held) } : {}) };
        if (node.held && !heldFits(state, device, node.id, next)) return bad('OPEN_TABS_FULL', { id: op.id });
        { const delta = nodeBytes(next) - (node._b ?? 0); if (delta > 0 && state.bytes + delta > LIMITS.stateBudget) return bad('STATE_FULL', { id: op.id }); }
        stamp(node, 'c', index);
        node.content = structuredClone(op.content);
        if (node.held) node.held = next.held;
        resize(state, node);
        break;
      }
      case 'split.setLayout': {
        if (!onlyKeys(op, ['op', 'id', 'layout']) || !validNodeId(op.id) || !validLayout(op.layout)) return bad('INVALID_OP');
        const node = state.nodes.get(op.id);
        if (!node) return bad(state.tombstones.has(op.id) ? 'TOMBSTONED' : 'NODE_MISSING', { id: op.id });
        if (node.type !== 'split') return bad('WRONG_TYPE', { id: op.id });
        { const delta = nodeBytes({ ...node, layout: op.layout }) - (node._b ?? 0); if (state.bytes + Math.max(delta, 0) > LIMITS.stateBudget) return bad('STATE_FULL', { id: op.id }); }
        stamp(node, 'l', index);
        node.layout = structuredClone(op.layout);
        resize(state, node);
        dirty.add(node.id);
        break;
      }
      case 'collection.put': {
        if (!onlyKeys(op, ['op', 'collection', 'key', 'value', 'scope']) || !COLLECTIONS.includes(op.collection) || typeof op.key !== 'string' || !KEY.test(op.key) ||
            op.value === undefined || (op.scope !== undefined && op.scope !== 'all' && op.scope !== 'phones')) return bad('INVALID_OP');
        // A device's label (6.10): from reader version 4, the shape is fixed, no scope, and only the device itself writes its own
        if (op.collection === 'devices' && (!v4 || !validDeviceRecord(op.value) || op.scope !== undefined)) return bad('INVALID_OP');
        if (op.collection === 'devices' && op.key !== device) return bad('NOT_OWNER', { collection: op.collection, key: op.key });
        let size;
        try { size = Buffer.byteLength(encode(op.value)); } catch { return bad('INVALID_OP'); }
        // A value sits four levels below the root of the serialized state, so its own depth is limited more tightly than a command allows.
        if (size > LIMITS.valueBytes || depthOf(op.value) > LIMITS.valueDepth) return bad('INVALID_OP');
        let map = state.collections.get(op.collection);
        const earlier = map?.get(op.key);
        const added = recordBytes(op.key, op.value, op.scope);
        if (added - (earlier?._b ?? 0) > 0 && state.bytes + added - (earlier?._b ?? 0) > LIMITS.stateBudget) return bad('STATE_FULL', { collection: op.collection, key: op.key });
        if (!map) state.collections.set(op.collection, (map = new Map()));
        if (track && earlier && earlier.device !== device && baseSeq < earlier.seq) note(index, 'CONCURRENT_OVERWRITE', { collection: op.collection, key: op.key });
        const record = { value: structuredClone(op.value), seq, device, _b: added };
        if (op.scope !== undefined) record.scope = op.scope;
        state.bytes += added - (earlier?._b ?? 0);
        map.set(op.key, record);
        break;
      }
      case 'collection.delete': {
        if (!onlyKeys(op, ['op', 'collection', 'key']) || !COLLECTIONS.includes(op.collection) || typeof op.key !== 'string' || !KEY.test(op.key) ||
            (op.collection === 'devices' && !v4)) return bad('INVALID_OP');
        { const m = state.collections.get(op.collection); const r = m?.get(op.key); if (r) { state.bytes -= r._b ?? 0; m.delete(op.key); } }
        break;
      }
      case 'node.setCapture': {
        if (!v3) return bad('UNKNOWN_OP');  // what a version-2 reader makes of it
        if (!onlyKeys(op, ['op', 'id', 'capture']) || !validNodeId(op.id) || op.capture === undefined || (op.capture !== null && !validCapture(op.capture))) return bad('INVALID_OP');
        const node = state.nodes.get(op.id);
        if (!node) return bad(state.tombstones.has(op.id) ? 'TOMBSTONED' : 'NODE_MISSING', { id: op.id });
        if (!CONTENT_TYPES.includes(node.type)) return bad('WRONG_TYPE', { id: op.id });
        if (notOwner(node)) return bad('NOT_OWNER', { id: op.id });
        const next = { ...node, ...(node.held ? { held: heldNow(node.held) } : {}) };
        if (op.capture === null) delete next.capture; else next.capture = op.capture;
        if (node.held && !heldFits(state, device, node.id, next)) return bad('OPEN_TABS_FULL', { id: op.id });
        { const delta = nodeBytes(next) - (node._b ?? 0); if (delta > 0 && state.bytes + delta > LIMITS.stateBudget) return bad('STATE_FULL', { id: op.id }); }
        stamp(node, 'x', index);
        if (op.capture === null) delete node.capture; else node.capture = structuredClone(op.capture);
        if (node.held) node.held = next.held;
        resize(state, node);
        break;
      }
      case 'tab.close': {
        // Its own device closed one of its open tabs (6.10): it leaves the lists the other devices show. Never a tab of another device.
        if (!v4) return bad('UNKNOWN_OP');
        if (!onlyKeys(op, ['op', 'id']) || !validNodeId(op.id)) return bad('INVALID_OP');
        const node = state.nodes.get(op.id);
        if (!node) return bad(state.tombstones.has(op.id) ? 'TOMBSTONED' : 'NODE_MISSING', { id: op.id });
        if (!node.held) return bad('WRONG_TYPE', { id: op.id });
        if (notOwner(node)) return bad('NOT_OWNER', { id: op.id });
        dropHeld(state, node);
        removed.add(op.id);
        break;
      }
      case 'tab.forget': {
        // Every open tab of `device` leaves the lists (6.10): a device that stops sharing them, or one that was revoked or has long been silent.
        if (!v4) return bad('UNKNOWN_OP');
        if (!onlyKeys(op, ['op', 'device']) || !validId(op.device)) return bad('INVALID_OP');
        for (const n of [...state.nodes.values()]) if (n.held?.device === op.device) { dropHeld(state, n); removed.add(n.id); }
        break;
      }
      default: return bad('UNKNOWN_OP');
    }
  });
  for (const id of [...dirty].sort()) normalizeSplit(state, id);
  return state;
}

// ---- split normalization (SPEC 6.5) -----------------------------------------------------------
export function normalizeRatios(ratios, count) {
  if (count === 0) return [];
  let weights = ratios.slice(0, count);
  if (weights.length !== count || weights.some((r) => !(r > 0))) weights = new Array(count).fill(1);
  const sum = weights.reduce((a, b) => a + b, 0);
  const scaled = weights.map((r) => Math.floor((r * LIMITS.ratioTotal) / sum));
  const rem = weights.map((r, i) => ({ i, frac: (r * LIMITS.ratioTotal) % sum }));
  let left = LIMITS.ratioTotal - scaled.reduce((a, b) => a + b, 0);
  rem.sort((a, b) => b.frac - a.frac || a.i - b.i);
  for (const { i } of rem) { if (left <= 0) break; scaled[i]++; left--; }
  return scaled;
}
// Reconciles one branch of a layout with the members that exist. `seen` is shared across the tree so each member appears once (first occurrence
// in depth-first order). Returns { node, changed } where node is null when nothing is left. A branch whose children changed restarts its weights.
function normalizeBranch(branch, isMember, seen) {
  let changed = false;
  const kids = [];
  for (const c of branch.children) {
    if (typeof c === 'string') {
      if (isMember(c) && !seen.has(c)) { seen.add(c); kids.push(c); } else changed = true;
    } else {
      const r = normalizeBranch(c, isMember, seen);
      if (r.changed) changed = true;
      if (r.node === null) continue;
      if (typeof r.node === 'string') { kids.push(r.node); changed = true; } else kids.push(r.node); // a branch with one child collapses into it
    }
  }
  if (kids.length === 0) return { node: null, changed: true };
  const valid = branch.ratios.length === branch.children.length && branch.ratios.every((r) => r > 0);
  const ratios = normalizeRatios(changed || !valid ? [] : branch.ratios, kids.length);
  const orientation = branch.orientation === 'vertical' ? 'vertical' : 'horizontal';
  if (kids.length === 1 && branch.root !== true) return { node: kids[0], changed: true };
  return { node: { orientation, children: kids, ratios }, changed };
}
const leavesOf = (n) => (typeof n === 'string' ? [n] : n.children.flatMap(leavesOf));
function normalizeSplit(state, id) {
  const split = state.nodes.get(id);
  if (!split || split.type !== 'split') return;
  const mem = members(state, id);
  const ids = mem.map((m) => m.id);
  const idSet = new Set(ids);
  const seen = new Set();
  const root = normalizeBranch({ ...split.layout, root: true }, (c) => idSet.has(c), seen);
  let tree = root.node ?? { orientation: split.layout.orientation === 'vertical' ? 'vertical' : 'horizontal', children: [], ratios: [] };
  let changed = root.changed;
  const missing = ids.filter((m) => !seen.has(m));
  if (missing.length) { tree = { ...tree, children: [...tree.children, ...missing] }; changed = true; }
  // a root that holds one branch is that branch
  // (its own weights were reconciled with its own children already, so the promoted branch keeps them)
  while (tree.children.length === 1 && typeof tree.children[0] !== 'string') { tree = tree.children[0]; changed = false; }
  const valid = tree.ratios.length === tree.children.length && tree.ratios.every((r) => r > 0) && tree.ratios.reduce((a, b) => a + b, 0) === LIMITS.ratioTotal;
  const ratios = changed || !valid ? normalizeRatios([], tree.children.length) : tree.ratios;
  const order = leavesOf(tree);
  split.layout = {
    orientation: tree.orientation === 'vertical' ? 'vertical' : 'horizontal',
    children: tree.children,
    ratios,
    focus: order.includes(split.layout.focus) ? split.layout.focus : (order[0] ?? null),
  };
  resize(state, split);
  if (split.parent === 'trash') return;
  if (order.length < 2) {
    if (order.length === 1) {
      const only = state.nodes.get(order[0]);
      only.parent = split.parent;
      only.pos = split.pos;
      resize(state, only);
    }
    split.parent = 'trash';
    split.pos = 'i';
    resize(state, split);
  }
}

// ---- serialization ----------------------------------------------------------------------------
export function serializeState(state) {
  const nodes = [...state.nodes.values()].sort((a, b) => (a.id < b.id ? -1 : 1)).map((n) => {
    const o = { id: n.id, type: n.type, parent: n.parent, pos: n.pos };
    if (n.meta) o.meta = n.meta;
    if (n.content) o.content = n.content;
    if (n.layout) o.layout = n.layout;
    if (n.capture) o.capture = n.capture;
    if (n.held) o.held = n.held;
    return o;
  });
  const collections = {};
  for (const name of [...state.collections.keys()].sort()) {
    const m = state.collections.get(name);
    if (!m.size) continue;
    collections[name] = {};
    for (const k of [...m.keys()].sort()) {
      const r = m.get(k);
      setOwn(collections[name], k, r.scope ? { value: r.value, scope: r.scope } : { value: r.value });
    }
  }
  return { v: 2, nodes, collections, tombstones: [...state.tombstones].sort() };
}
export const stateHash = (state) => sha256(Buffer.from(encode(serializeState(state)))).toString('hex');

// A signature says who wrote a snapshot, not that it serialized valid state: check the shape before it replaces anything (code BAD_SNAPSHOT).
export function validateSerializedState(plain) {
  const bad = (m) => { const e = new Error(`state: ${m}`); e.code = 'BAD_SNAPSHOT'; throw e; };
  if (!isObj(plain) || plain.v !== 2 || !Array.isArray(plain.nodes) || !isObj(plain.collections) || !Array.isArray(plain.tombstones)) bad('shape');
  const ids = new Set();
  for (const n of plain.nodes) {
    if (!isObj(n) || !validNodeId(n.id) || !NODE_TYPES.includes(n.type) || !validParentRef(n.parent) || !validPos(n.pos) || ids.has(n.id)) bad('node');
    ids.add(n.id);
    if (META_TYPES.includes(n.type) ? !validMeta(n.meta) : n.meta !== undefined) bad('node meta');
    if (CONTENT_TYPES.includes(n.type) ? !validContent(n.content) : n.content !== undefined) bad('node content');
    if (n.type === 'split' ? !validLayout(n.layout) : n.layout !== undefined) bad('node layout');
    if (n.capture !== undefined && (!CONTENT_TYPES.includes(n.type) || !validCapture(n.capture))) bad('node capture');
    if (n.held !== undefined && (n.type !== 'tab' || !/^today:/.test(n.parent) || !validHeld(n.held))) bad('node held');
  }
  for (const [name, entries] of Object.entries(plain.collections)) {
    if (!COLLECTIONS.includes(name) || !isObj(entries)) bad('collection');
    for (const [k, r] of Object.entries(entries)) if (!KEY.test(k) || !isObj(r) || r.value === undefined || (r.scope !== undefined && r.scope !== 'all' && r.scope !== 'phones')) bad('collection entry');
    if (name === 'devices') for (const r of Object.values(entries)) if (!validDeviceRecord(r.value) || r.scope !== undefined) bad('device label');
  }
  for (const t of plain.tombstones) if (!validNodeId(t) || ids.has(t)) bad('tombstone');
  // relationships a valid command stream could produce: every parent exists and may hold its child, no cycles, splits hold what their place says
  const byId = new Map(plain.nodes.map((n) => [n.id, n]));
  const kindOf = (ref) => {
    if (ref === 'root' || ref === 'trash') return { kind: ref };
    const v = /^(today|fav|archive):(.+)$/.exec(ref);
    if (v) { const o = byId.get(v[2]); return o && o.type === (v[1] === 'fav' ? 'profile' : 'space') ? { kind: v[1], owner: o.id } : null; }
    const p = byId.get(ref);
    return p ? { kind: p.type, owner: p.id } : null;
  };
  const acyclic = new Set();
  for (const n of plain.nodes) {
    const info = kindOf(n.parent);
    if (!info || !ALLOWED_PARENTS[n.type].includes(info.kind)) bad('parent');
    // no cycle, however deep the tree: walk up until a node already known to reach the root, or a node seen on this walk
    const walk = new Set();
    for (let at = n.id; !acyclic.has(at);) {
      if (walk.has(at)) bad('cycle');
      walk.add(at);
      const up = kindOf(byId.get(at).parent);
      if (!up?.owner) break;
      at = up.owner;
    }
    for (const id of walk) acyclic.add(id);
    if (info.kind === 'split') {
      const holds = byId.get(info.owner);
      const hk = kindOf(holds.parent)?.kind;
      if (((hk === 'space' || hk === 'folder') && n.type !== 'pin') || (hk === 'today' && n.type !== 'tab')) bad('split member');
    }
  }
  // the same limits the reducer applies to what it accepts
  let size = 0;
  for (const m of Object.values(plain.collections)) for (const [k, r] of Object.entries(m)) {
    let bytes;
    try { bytes = Buffer.byteLength(encode(r.value)); } catch { bad('collection value'); }
    if (bytes > LIMITS.valueBytes || depthOf(r.value) > LIMITS.valueDepth) bad('collection value');
    size += recordBytes(k, r.value, r.scope);
  }
  for (const n of plain.nodes) size += nodeBytes(n);
  // each device's open tabs within their limits (6.10)
  const held = new Map();
  for (const n of plain.nodes) {
    if (n.held === undefined) continue;
    const d = held.get(n.held.device) ?? { count: 0, bytes: 0, spaces: new Map() };
    d.count++; d.bytes += nodeBytes(n); d.spaces.set(n.parent, (d.spaces.get(n.parent) ?? 0) + 1);
    held.set(n.held.device, d);
  }
  for (const d of held.values()) if (d.count > LIMITS.heldPerDevice || d.bytes > LIMITS.heldBytesPerDevice || [...d.spaces.values()].some((c) => c > LIMITS.heldPerSpace)) bad('open tabs over their limits');
  for (const t of plain.tombstones) size += tombstoneBytes(t);
  if (size > LIMITS.stateBudget + LIMITS.stateSlack) bad('over the state budget');
  return plain;
}
export function loadState(plain, upTo = 0) {
  validateSerializedState(plain);
  const state = newState();
  state.lastSeq = upTo;
  for (const n of plain.nodes) state.nodes.set(n.id, structuredClone(n));
  for (const [name, entries] of Object.entries(plain.collections ?? {})) {
    state.collections.set(name, new Map(Object.entries(entries).map(([k, r]) => [k, { value: structuredClone(r.value), seq: 0, device: '', ...(r.scope ? { scope: r.scope } : {}) }])));
  }
  for (const t of plain.tombstones ?? []) state.tombstones.add(t);
  return measure(state);
}

// ---- a replica: confirmed state, pending local commands, rebase -------------------------------
// Journal entries come as the Hub stores them: { seq, kind:'op', envelope } or { seq, kind:'member', record }. A caller that has already
// opened a command may pass { seq, device, baseSeq, command } instead (the vectors do). Membership entries use a seq and carry no command.
export class Replica {
  // `open(envelope)` returns the command. It throws an error with a `code`: UPDATE_REQUIRED, BAD_CIPHERTEXT or BAD_SIGNATURE stop the replica
  // at that entry; INVALID_COMMAND (authenticated, but the plaintext is not a valid command) consumes the seq and applies nothing, like any
  // invalid command (6.4). `onMember(record, seq)` installs a membership record and throws (with a `code`) when it must not be accepted.
  // `allowOpened`: accept entries that carry an already-opened `command` instead of an `envelope` (the rebase vectors do). A device joining or
  // syncing from a Hub must NOT: an opened entry skips every signature, key and reader check. `localIds`: command ids made on this device that
  // survived a restart (the caller persists them with its outbox).
  constructor(deviceId, snapshot = null, { open = null, onMember = null, allowOpened = false, localIds = [] } = {}) {
    this.device = deviceId;
    this.confirmed = snapshot ? loadState(snapshot.state, snapshot.upTo) : newState();
    this.cursor = snapshot ? snapshot.upTo : 0;
    this.pending = []; // { command, baseSeq }
    this.localIds = new Set(localIds); // command ids made on this device (also restored from confirmed entries): a retry of one is not made twice
    this.allowOpened = allowOpened;
    this.readerFloor = snapshot?.minReaderVersion ?? 2; // the highest minReaderVersion of anything folded into the confirmed state
    this.open = open; this.onMember = onMember;
    this.blocked = null; // { seq, code } when an entry could not be applied: the replica stops there and acknowledges nothing past it
  }
  // A local command: queued now, shown immediately. A command id already made here (pending or confirmed) is not made again (6.6a).
  local(command) {
    if (!this.localIds.has(command.id)) { this.localIds.add(command.id); this.pending.push({ command, baseSeq: this.cursor }); }
    return this.view();
  }
  // Hub order. A pending command leaves the queue when an entry of THIS device carries its command id.
  remote(entries) {
    this.blocked = null; // a resubmitted entry is validated again: the block clears only if it now succeeds
    const confirm = (device, id) => {
      if (device !== this.device) return;
      this.localIds.add(id);
      const i = this.pending.findIndex((p) => p.command.id === id);
      if (i >= 0) this.pending.splice(i, 1);
    };
    for (const e of entries) {
      if (!isObj(e) || !Number.isSafeInteger(e.seq)) { this.blocked = { seq: this.cursor + 1, code: 'BAD_ENTRY' }; break; } // no sequence number to read: stop, cursor unchanged
      if (e.seq <= this.cursor) continue;
      if (this.blocked) break;
      if (e.seq !== this.cursor + 1) throw new Error(`gap: ${this.cursor} -> ${e.seq}`);
      // the entry must have the shape of a journal entry before any field of it is read; otherwise stop here, cursor below it
      if (!(e.command ? this.allowOpened : (e.kind === 'op' && isObj(e.envelope)) || (e.kind === 'member' && isObj(e.record)))) { this.blocked = { seq: e.seq, code: 'BAD_ENTRY' }; break; }
      if (e.kind === 'member') {
        if (!this.onMember && !this.allowOpened) throw new Error('a membership entry needs an onMember handler: a journal stream must not skip installing records');
        try { if (this.onMember) this.onMember(e.record, e.seq); }
        catch (err) { if (err && err.code) { this.blocked = { seq: e.seq, code: err.code }; break; } throw err; }
        this.cursor = e.seq; // only after the record was installed: a failure leaves it to be retried
        continue;
      }
      let { command, device, baseSeq } = e;
      let minReader = e.minReaderVersion ?? 2;
      if (command && !this.allowOpened) throw new Error('an opened command in a journal entry is not accepted: it skips authentication');
      if (!command) {
        device = e.envelope.device; baseSeq = e.envelope.baseSeq; minReader = e.envelope.minReaderVersion;
        try { command = this.open(e.envelope); } catch (err) {
          if (err && err.code === 'INVALID_COMMAND') {
            applyCommand(this.confirmed, { id: e.envelope.commandId }, { seq: e.seq, device, baseSeq }); // notes INVALID_COMMAND, uses the seq
            this.cursor = e.seq;
            this.readerFloor = Math.max(this.readerFloor, minReader); // consumed entries count toward the floor, blocked ones do not
            confirm(device, e.envelope.commandId);
            continue;
          }
          if (err && ['UPDATE_REQUIRED', 'BAD_CIPHERTEXT', 'BAD_SIGNATURE', 'BAD_ENVELOPE', 'TOO_LARGE', 'VERSION_UNSUPPORTED'].includes(err.code)) { this.blocked = { seq: e.seq, code: err.code }; break; }
          throw err;
        }
      }
      applyCommand(this.confirmed, command, { seq: e.seq, device, baseSeq, minReaderVersion: minReader });
      this.cursor = e.seq;
      this.readerFloor = Math.max(this.readerFloor, minReader);
      confirm(device, command.id);
    }
    return this.view();
  }
  view() {
    const s = cloneState(this.confirmed);
    for (const p of this.pending) applyCommand(s, p.command, { seq: this.cursor + 1, device: this.device, baseSeq: p.baseSeq, track: false, minReaderVersion: requiredReaderVersion(p.command) });
    return s;
  }
}
