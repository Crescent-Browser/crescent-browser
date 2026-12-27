// Copyright 2026 Crescent Authors. MIT License.
// vectors/archive-requests.json: archive requests (SPEC 6.14). No signature and no randomness, so the file is the same every time it is generated.
import { applyCommand, loadState, newState, serializeState } from '../../src/model.mjs';
import { encode } from '../../src/cjson.mjs';
import { hex } from '../../src/b64.mjs';
import { sha256 } from '../../src/crypto.mjs';
import {
  ARCHIVE_LIMITS, archiveAnswer, archiveAskCommand, archiveCan, archiveCanKey, archiveDeleteCommand, archiveHolderStep, archiveInDate, archiveIsDead, archiveMayAsk, archiveNeverCommand, archiveOpsAllowed, archivePutCommand, archiveRequest, archiveRequestKey,
  archiveUrlHash, readArchiveRecords,
} from '../../src/archive-requests.mjs';

const STUDY = 'AAAAAAAAAAAAAAAAAStudy';
const KITCHEN = 'AAAAAAAAAAAAAAAKitchen';
const ATTIC = 'AAAAAAAAAAAAAAAAAAttic';
const TAB = 'profile-one_tab-one';
const URL = 'https://example.com/recipes?q=soup';
const NOW = 1798243200000;
const MINUTE = 60 * 1000;
const HOUR = 60 * MINUTE;
const DAY = 24 * HOUR;

export function archiveRequests() {
  const request = archiveRequest({ tab: TAB, holder: STUDY, url: URL, askedBy: KITCHEN, at: NOW });
  const key = archiveRequestKey(request);
  const done = archiveAnswer(request, 'done', NOW + 5000);
  const make = (changes) => { const value = { ...request, ...changes }; return { key: archiveRequestKey(value), value }; };
  const other = '0'.repeat(32);

  const urls = [URL, 'https://example.com/', 'https://example.com/café/日本語?q=ñ', 'https://example.com/' + 'a'.repeat(8172)].map((url) => ({ url, hash: archiveUrlHash(url) }));
  const keys = [
    ['the request of these vectors', request],
    ['another tab', make({ tab: 'profile-one_tab-two' }).value],
    ['asked again later', make({ at: NOW + 1 }).value],
    ['asked by another computer', make({ asked_by: ATTIC }).value],
    ['another address', make({ url_hash: archiveUrlHash('https://example.com/') }).value],
  ].map(([name, value]) => ({ name, value, key: archiveRequestKey(value) }));

  const reads = [
    ['an open request', { [key]: request }],
    ['done', { [key]: done }],
    ['refused', { [key]: archiveAnswer(request, 'refused:unsaved', NOW) }],
    ['a refusal with a word this version does not know', { [key]: archiveAnswer(request, 'refused:asleep', NOW) }],
    ['a later format', { [key]: { v: 2, anything: [1] } }],
    ['a request under another key', { [`closetab.${other}`]: request }],
    ['a changed address under its key', { [key]: { ...request, url_hash: archiveUrlHash('https://example.com/') } }],
    ['a changed holder under its key', { [key]: { ...request, holder: ATTIC } }],
    ['a changed tab under its key', { [key]: { ...request, tab: 'profile-one_tab-two' } }],
    ['a changed time under its key', { [key]: { ...request, at: NOW + 1 } }],
    ['a computer that asks itself', { [make({ asked_by: STUDY }).key]: make({ asked_by: STUDY }).value }],
    ['a member too many', { [key]: { ...request, url: URL } }],
    ['a member missing', { [key]: { v: 1, tab: TAB, holder: STUDY, asked_by: KITCHEN, at: NOW } }],
    ['an answer without its time', { [key]: { ...request, answer: 'done' } }],
    ['an answer that is no answer', { [key]: archiveAnswer(request, 'yes', NOW) }],
    ['a hash in upper case', { [make({ url_hash: request.url_hash.toUpperCase() }).key]: make({ url_hash: request.url_hash.toUpperCase() }).value }],
    ['a time of 0', { [make({ at: 0 }).key]: make({ at: 0 }).value }],
    ['a time that is text', { [make({ at: String(NOW) }).key]: make({ at: String(NOW) }).value }],
    ['a tab id with a line break', { [make({ tab: 'a\nb' }).key]: make({ tab: 'a\nb' }).value }],
    ['no object', { [key]: 'closetab' }],
    ['a computer that can', { [archiveCanKey(STUDY)]: archiveCan(NOW) }],
    ['a computer that can do something later', { [archiveCanKey(STUDY)]: { v: 2, at: NOW } }],
    ['a computer that says more', { [archiveCanKey(STUDY)]: { v: 1, at: NOW, name: 'Study' } }],
    ['other keys are left out', { 'hub.mac': { v: 1 }, 'closetab.': 1, 'closetab.can.': 1, [`closetab.${'A'.repeat(32)}`]: request, [`${key}0`]: request, [`closetabs.${other}`]: request, [key]: request }],
  ].map(([name, records]) => ({ name, records, expect: readArchiveRecords(records) }));

  const dates = [
    ['just asked', NOW], ['a second under 7 days', NOW - 7 * DAY + 1000], ['7 days', NOW - 7 * DAY], ['8 days', NOW - 8 * DAY], ['an hour ahead', NOW + HOUR], ['more than an hour ahead', NOW + HOUR + 1],
  ].map(([name, at]) => ({ name, at, now: NOW, inDate: archiveInDate(at, NOW) }));
  const can = [
    ['said now', NOW], ['said 13 days ago', NOW - 13 * DAY], ['said 14 days ago', NOW - 14 * DAY], ['said more than an hour ahead', NOW + HOUR + 1], ['never said', null],
  ].map(([name, at]) => ({ name, at, now: NOW, mayAsk: archiveMayAsk(at, NOW) }));

  // One rule changed at a time, from a request that is carried out.
  const tab = { ready: true, count: 1, pinned: false, split: false, today: true, url: URL, archivable: true, lose: '', usedLately: false, usedAt: NOW - HOUR };
  const good = { key, value: request, self: STUDY, members: [KITCHEN, ATTIC, STUDY], now: NOW + 60000, handled: false, fresh: true, tab };
  const at = (time) => make({ at: time });
  const steps = [
    ['a tab as it was asked for', {}, 'archive'],
    ['another computer is named', { self: ATTIC }, 'ignore'],
    ['the one who asked has it as its own', { self: KITCHEN }, 'ignore'],
    ['asked by a computer that was removed', { members: [ATTIC, STUDY] }, 'ignore'],
    ['handled before', { handled: true }, 'ignore'],
    ['answered already', { value: done }, 'ignore'],
    ['a damaged request', { value: { ...request, tab: 'profile-one_tab-two' } }, 'ignore'],
    ['a request of a later format', { value: { v: 2 } }, 'ignore'],
    ['older than 7 days', { ...at(NOW + 60000 - 7 * DAY), tab: { ...tab, usedAt: 0 } }, 'ignore'],
    ['from more than an hour ahead', at(NOW + 60001 + HOUR), 'ignore'],
    ['from more than ten minutes ahead: when it was used since is not known', at(NOW + 60001 + 10 * MINUTE), 'refused:used'],
    ['from ten minutes ahead', at(NOW + 60000 + 10 * MINUTE), 'archive'],
    ['not read right after a pull', { fresh: false }, 'wait'],
    ['a Profile with no window', { tab: { ...tab, ready: false, count: 0 } }, 'wait'],
    ['a Profile whose tabs are still coming back', { tab: { ...tab, ready: false } }, 'wait'],
    ['closed already', { tab: { ...tab, count: 0 } }, 'refused:gone'],
    ['two tabs with the id', { tab: { ...tab, count: 2 } }, 'refused:twice'],
    ['pinned since', { tab: { ...tab, pinned: true, today: false } }, 'refused:pinned'],
    ['in a split view', { tab: { ...tab, split: true } }, 'refused:split'],
    ['not a tab of Today', { tab: { ...tab, today: false } }, 'refused:kept'],
    ['on another page now', { tab: { ...tab, url: 'https://example.com/' } }, 'refused:moved'],
    ['the same page at another place in it', { tab: { ...tab, url: `${URL}#top` } }, 'refused:moved'],
    ['with typed text', { tab: { ...tab, lose: 'unsaved' } }, 'refused:unsaved'],
    ['with sound', { tab: { ...tab, lose: 'busy' } }, 'refused:busy'],
    ['kept loaded by the person', { tab: { ...tab, lose: 'loaded' } }, 'refused:loaded'],
    ['used a moment ago', { tab: { ...tab, usedLately: true } }, 'refused:used'],
    ['used after it was asked for', { tab: { ...tab, usedAt: NOW + 1 } }, 'refused:used'],
    ['used just before it was asked for, by clocks that may differ', { tab: { ...tab, usedAt: NOW - 10 * MINUTE + 1 } }, 'refused:used'],
    ['used ten minutes before it was asked for', { tab: { ...tab, usedAt: NOW - 10 * MINUTE } }, 'archive'],
    ['asked for on Monday, used on Tuesday, looked at on Wednesday', { ...at(NOW - 2 * DAY), tab: { ...tab, usedAt: NOW - DAY } }, 'refused:used'],
    ["archived for one computer, taken back out, and then another's older request arrives", { ...at(NOW - DAY), tab: { ...tab, usedAt: NOW - HOUR } }, 'refused:used'],
    ['a page the Archive cannot take', { tab: { ...tab, archivable: false } }, 'refused:kept'],
  ].map(([name, changes, expect]) => {
    const input = { ...good, ...changes };
    if (archiveHolderStep(input) !== expect) throw new Error(`archive request vector "${name}": ${archiveHolderStep(input)}`);
    return { name, input, expect };
  });

  const put = (k, value, extra = {}) => ({ op: 'collection.put', collection: 'settings', key: k, value, scope: 'all', ...extra });
  const del = (k) => ({ op: 'collection.delete', collection: 'settings', key: k });
  const ops = [
    ['a request of its own', KITCHEN, [put(key, request)], true],
    ['an answer to a request that names it', STUDY, [put(key, done)], true],
    ['the deletion of a request', KITCHEN, [del(key)], true],
    ['that it can', STUDY, [put(archiveCanKey(STUDY), archiveCan(NOW))], true],
    ['that it cannot any more', STUDY, [del(archiveCanKey(STUDY))], true],
    ['an answer and that it can', STUDY, [put(key, done), put(archiveCanKey(STUDY), archiveCan(NOW))], true],
    ['no ops', KITCHEN, [], false],
    ['a request in the name of another', ATTIC, [put(key, request)], false],
    ['an answer for another', KITCHEN, [put(key, done)], false],
    ['that another computer can', KITCHEN, [put(archiveCanKey(STUDY), archiveCan(NOW))], false],
    ['the deletion of what another can (one that is gone)', KITCHEN, [del(archiveCanKey(STUDY))], true],
    ['a request under another key', KITCHEN, [put(`closetab.${other}`, request)], false],
    ['a later format', KITCHEN, [put(key, { v: 2 })], false],
    ['no scope', KITCHEN, [{ op: 'collection.put', collection: 'settings', key, value: request }], false],
    ['the phones scope', KITCHEN, [put(key, request, { scope: 'phones' })], false],
    ['another collection', KITCHEN, [put(key, request, { collection: 'history' })], false],
    ['a node op beside it', KITCHEN, [put(key, request), { op: 'node.trash', id: TAB }], false],
    ['another setting', KITCHEN, [put('hub.mac', { v: 1 })], false],
    ['the deletion of another setting', KITCHEN, [del('hub.mac')], false],
    ['65 ops', KITCHEN, Array.from({ length: 65 }, () => del(key)), false],
  ].map(([name, self, list, allowed]) => {
    if (archiveOpsAllowed(list, self) !== allowed) throw new Error(`archive request vector "${name}"`);
    return { name, self, ops: list, allowed };
  });

  const dead = [
    ['both computers gone, 30 days ago', ...Object.values(at(NOW - 31 * DAY)), [ATTIC], 0, true],
    ['both computers gone, 29 days ago', ...Object.values(at(NOW - 29 * DAY)), [ATTIC], 0, false],
    ['one of them is still there', ...Object.values(at(NOW - 31 * DAY)), [ATTIC, KITCHEN], 0, false],
    ['what a removed computer could', archiveCanKey(STUDY), archiveCan(NOW - 31 * DAY), [ATTIC], 0, true],
    ['what a computer that is there can', archiveCanKey(STUDY), archiveCan(NOW - 31 * DAY), [ATTIC, STUDY], 0, false],
    ['what a removed computer could, damaged, seen 31 days ago', archiveCanKey(STUDY), 7, [ATTIC], NOW - 31 * DAY, true],
    ['a damaged request seen 31 days ago', `closetab.${other}`, request, [ATTIC, STUDY, KITCHEN], NOW - 31 * DAY, true],
    ['a damaged request seen now', `closetab.${other}`, request, [ATTIC], NOW, false],
    ['a later format', key, { v: 2 }, [ATTIC], NOW - 31 * DAY, false],
    ['another setting', 'hub.mac', 7, [ATTIC], NOW - 31 * DAY, false],
  ].map(([name, k, value, members, firstSeen, expect]) => {
    if (archiveIsDead(k, value, { members, firstSeen, now: NOW }) !== expect) throw new Error(`archive request vector "${name}"`);
    return { name, key: k, value, members, firstSeen, now: NOW, dead: expect };
  });

  // A reader of version 2 keeps the records, passes them on in a snapshot, and never needs another version for them.
  const bodies = [
    [STUDY, archivePutCommand(archiveCanKey(STUDY), archiveCan(NOW - DAY))],
    [KITCHEN, archivePutCommand(key, request)],
    [STUDY, archivePutCommand(key, done)],
    [KITCHEN, archivePutCommand(keys[1].key, keys[1].value)],
    [KITCHEN, archiveDeleteCommand([key])],
  ];
  const commands = bodies.map(([device, body], i) => ({ device, minReaderVersion: 2, command: { v: 2, id: `a${i}`, cause: `a${i}`, ...body } }));
  const apply = (state, from, to) => commands.slice(from, to).forEach((c, i) => {
    applyCommand(state, c.command, { seq: from + i + 1, device: c.device, baseSeq: from + i, minReaderVersion: 2 });
    if (state.conflicts.length) throw new Error('archive request vector: an op was refused');
  });
  const hashes = [];
  for (let n = 1; n <= commands.length; n++) {
    const state = newState();
    apply(state, 0, n);
    hashes.push(hex(sha256(Buffer.from(encode(serializeState(state))))));
  }
  for (let cut = 0; cut <= commands.length; cut++) {
    const head = newState();
    apply(head, 0, cut);
    const loaded = loadState(serializeState(head), cut);
    apply(loaded, cut, commands.length);
    if (hex(sha256(Buffer.from(encode(serializeState(loaded))))) !== hashes.at(-1)) throw new Error('archive request vector: snapshot and tail differ from a replay');
  }

  const asks = keys.slice(0, 2).map(({ name, value, key: k }) => ({ name, value, key: k, command: archiveAskCommand(k, value), never: archiveNeverCommand(k) }));

  return {
    description: 'Archive request vectors (SPEC 6.14). `urls`: an address and its hash. `keys`: a request and its key. `reads`: records of the settings collection and what a reader makes of them. `asks`: the command that makes a request, its id included, and the one that keeps it from being made. `dates` and `can`: which times count. `steps`: what the computer `self` does with one request (ignore, wait, archive, or its answer), given what it has of the tab. `ops`: what the joined desktop `self` may send. `dead`: whether any computer may delete a record nobody is left to clean up. `passedOn`: commands of reader version 2, applied in order at seq 1, 2, ..., and the state hash after each.',
    limits: ARCHIVE_LIMITS,
    urls, keys, asks, reads, dates, can, steps, ops, dead,
    passedOn: { commands, hashes },
  };
}
