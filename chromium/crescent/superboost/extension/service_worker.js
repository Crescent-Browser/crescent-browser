// Copyright 2026 Crescent Authors. MIT License.
// What a boost's script asks Crescent for arrives here, from the world of that boost (the shim, superboost_shim.cc). The boost is named by the world the message came
// from, which the browser says (sender.userScriptWorldId, 0019-superboost-js.patch), and never by anything in the message. A world's id is the boost's id, "/" and a
// value for the version that was approved; the browser answers only for the present one. Every request is checked by the browser
// for that boost and that document before anything is done (crescentBoosts.call, crescent/superboost_api.h). No page and no other extension can reach this worker:
// only user scripts of this extension are listened to.
'use strict';

const kStorageBytes = 1024 * 1024;  // what one boost may keep
const kApiMethod = /^(theme|spaces|tabs|pins|folders)\.[A-Za-z]+$/;
const writes = new Map();  // boost id -> the end of its queue of storage changes

const bytesOf = value => new TextEncoder().encode(JSON.stringify(value)).length;

async function storage(boost, method, args) {
  const [key, value] = args;
  if (typeof key !== 'string') throw new Error('BAD_ARGUMENTS: a key is a text');
  const slot = `boost:${boost}`;
  const run = async () => {
    const entries = new Map(Object.entries((await chrome.storage.local.get(slot))[slot] ?? {}));
    if (method === 'storage.get') return entries.get(key);
    if (method === 'storage.set') entries.set(key, value ?? null);
    else entries.delete(key);
    const kept = Object.fromEntries(entries);
    if (method === 'storage.set' && bytesOf(kept) > kStorageBytes) throw new Error('QUOTA: a boost keeps at most 1 MiB');
    await chrome.storage.local.set({[slot]: kept});
    return undefined;
  };
  // One change of a boost's data at a time: two tabs writing at once would each write over the other.
  const next = (writes.get(boost) ?? Promise.resolve()).then(run, run);
  writes.set(boost, next.catch(() => {}));
  return next;
}

async function answer(message, sender) {
  const world = sender.userScriptWorldId;
  const document = sender.documentId;
  if (sender.id !== chrome.runtime.id || typeof world !== 'string' || !world.includes('/') || typeof document !== 'string') throw new Error('NOT_AVAILABLE: not a boost');
  const method = message?.method;
  const args = message?.args;
  if (typeof method !== 'string' || !Array.isArray(args)) throw new Error('BAD_ARGUMENTS: not a call');
  if (method === 'storage.get' || method === 'storage.set' || method === 'storage.remove') {
    // A boost's own data is no method of chrome.crescent. theme.get needs no permission and is answered only for a boost that runs in that document, so it is asked
    // first: a world that says it is another boost gets nothing of that boost's.
    await chrome.crescentBoosts.call(world, document, 'theme.get', []);
    // What a boost keeps is the boost's, whatever its version.
    return storage(world.slice(0, world.indexOf('/')), method, args);
  }
  if (!kApiMethod.test(method)) throw new Error(`NOT_AVAILABLE: ${method} is not a method`);
  return chrome.crescentBoosts.call(world, document, method, args);
}

chrome.runtime.onUserScriptMessage.addListener((message, sender, sendResponse) => {
  answer(message, sender).then(
      value => sendResponse({ok: true, value}),
      error => sendResponse({ok: false, error: String(error?.message ?? error)}));
  return true;  // the answer comes later
});
