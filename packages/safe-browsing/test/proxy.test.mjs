// Copyright 2026 Crescent Authors. MIT License.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { test } from 'node:test';
import { locationCache } from '../src/cache.mjs';
import { clientKey } from '../src/client-key.mjs';
import { LedgerCore, limits } from '../src/ledger.mjs';
import { Writer, all, decode, first, varints } from '../src/proto.mjs';
import { clientNetwork, createProxy, EMPTY_LIST_STATE } from '../src/proxy.mjs';
import { ResponseType, ThreatType } from '../src/v4.mjs';
import { answerUsage } from '../src/usage.mjs';
import { WebRiskError, createWebRisk, parseDiff } from '../src/webrisk.mjs';

const ORIGIN = 'https://safebrowsing.test';
const OSX = 4;
const ANY = 6;
const CHROME = 8;
const URL_ENTRY = 1;
const CSD_ALLOWLIST = 8;
const EXTENSION_ENTRY = 4;
const text = (value) => new TextEncoder().encode(value);
const sha256 = (value) => new Uint8Array(createHash('sha256').update(value).digest());
const b64 = (bytes) => Buffer.from(bytes).toString('base64');

const KEYED = clientKey('a secret of the test');

function memoryCache() {
  const entries = new Map();
  return {
    entries,
    async get(key) { return entries.get(key); },
    async put(key, value, seconds) { if (seconds > 0) entries.set(key, value); },
  };
}

function memoryStorage() {
  const map = new Map();
  return {
    map,
    async get(key) { return map.get(key); },
    async put(key, value) { map.set(key, value); },
    async delete(keys) { for (const key of [].concat(keys)) map.delete(key); },
    async list({ prefix }) { return new Map([...map].filter(([key]) => key.startsWith(prefix))); },
  };
}

function setup({ budget = 100, limit = true, diff, search } = {}) {
  const clock = { now: Date.parse('2026-12-18T00:00:00Z') };
  const calls = { diff: [], search: [] };
  const webRisk = {
    async computeDiff(type, token) {
      calls.diff.push({ type, token: b64(token) });
      return diff(type, token, clock.now);
    },
    async searchHashes(prefix, types) {
      calls.search.push({ prefix: b64(prefix), types });
      return search(prefix, types, clock.now);
    },
  };
  const ledger = new LedgerCore({ storage: memoryStorage(), budget, clientKey: KEYED, now: () => clock.now });
  const handle = createProxy({
    webRisk,
    diffCache: memoryCache(),
    hashCache: memoryCache(),
    ledger,
    limiter: { limit: async () => limit },
    now: () => clock.now,
  });
  return { clock, calls, ledger, handle };
}

const get = (handle, method, body, address) =>
  handle(new Request(`${ORIGIN}/v4/${method}?$req=${Buffer.from(body).toString('base64url')}=&$ct=application/x-protobuf`,
    { headers: address ? { 'cf-connecting-ip': address } : {} }));

function updateRequest(lists) {
  const request = new Writer();
  for (const list of lists) {
    request.message(3, new Writer()
      .varint(1, list.threatType)
      .varint(2, list.platformType ?? OSX)
      .bytes(3, list.state)
      .message(4, new Writer().varint(4, 1).varint(4, 2))
      .varint(5, list.threatEntryType ?? URL_ENTRY));
  }
  return request.finish();
}

function hashRequest({ threatTypes, platformTypes = [OSX], entryTypes = [URL_ENTRY], prefixes }) {
  const info = new Writer();
  for (const type of threatTypes) info.varint(1, type);
  for (const platform of platformTypes) info.varint(2, platform);
  for (const prefix of prefixes) info.message(3, new Writer().bytes(1, prefix));
  for (const type of entryTypes) info.varint(4, type);
  return new Writer().message(1, new Writer().bytes(1, text('crescent'))).bytes(2, text('state')).message(3, info).finish();
}

const seconds = (bytes) => (bytes ? first(decode(bytes), 1) ?? 0 : undefined);

function readUpdate(bytes) {
  const response = decode(bytes);
  return {
    minimumWait: seconds(first(response, 2)),
    lists: all(response, 1).map((raw) => {
      const list = decode(raw);
      const sets = (field) => all(list, field).map((setBytes) => {
        const set = decode(setBytes);
        const raw = first(set, 2);
        const indices = first(set, 3);
        return {
          compression: first(set, 1),
          rawHashes: raw && { prefixSize: first(decode(raw), 1), hashes: b64(first(decode(raw), 2)) },
          rawIndices: indices && varints(decode(indices), 1),
        };
      });
      return {
        threatType: first(list, 1),
        threatEntryType: first(list, 2),
        platformType: first(list, 3),
        responseType: first(list, 4),
        additions: sets(5),
        removals: sets(6),
        state: new TextDecoder().decode(first(list, 7)),
        checksum: first(list, 8) && b64(first(decode(first(list, 8)), 1)),
      };
    }),
  };
}

function readHashes(bytes) {
  const response = decode(bytes);
  return {
    negative: seconds(first(response, 3)),
    minimumWait: seconds(first(response, 2)),
    matches: all(response, 1).map((raw) => {
      const match = decode(raw);
      return {
        threatType: first(match, 1),
        platformType: first(match, 2),
        hash: b64(first(decode(first(match, 3)), 1)),
        cache: seconds(first(match, 5)),
        threatEntryType: first(match, 6),
      };
    }),
  };
}

const BAD = sha256('evil.example/');
const PREFIX = BAD.subarray(0, 4);

function malwareSearch(prefix, types, now) {
  return {
    threats: b64(prefix) === b64(PREFIX) && types.includes('MALWARE')
      ? [{ types: ['MALWARE'], hash: BAD, expires: now + 300_000 }]
      : [],
    negativeExpires: now + 3_600_000,
  };
}

test('list updates come from Web Risk, and lists it has not are kept empty', async () => {
  const hashes = new Uint8Array([...PREFIX, 1, 2, 3, 4]);
  const { calls, handle } = setup({
    diff: (type, token, now) => ({
      reset: token.length === 0,
      additions: [{ rawHashes: { prefixSize: 4, hashes } }],
      removals: token.length ? [{ rawIndices: [3, 7] }] : [],
      newVersionToken: text(`${type}-v2`),
      checksum: sha256(type),
      recommendedNextDiff: now + 1_200_000,
    }),
  });
  const request = updateRequest([
    { threatType: ThreatType.MALWARE_THREAT },
    { threatType: ThreatType.SOCIAL_ENGINEERING_PUBLIC, state: text('SOCIAL_ENGINEERING-v1') },
    { threatType: ThreatType.MALICIOUS_BINARY },
    { threatType: CSD_ALLOWLIST },
    { threatType: ThreatType.MALWARE_THREAT, platformType: CHROME, threatEntryType: EXTENSION_ENTRY },
  ]);
  const response = await get(handle, 'threatListUpdates:fetch', request);
  assert.equal(response.status, 200);
  assert.equal(response.headers.get('content-type'), 'application/x-protobuf');
  const update = readUpdate(new Uint8Array(await response.arrayBuffer()));
  assert.equal(update.minimumWait, 1200);
  assert.equal(update.lists.length, 5);
  const [malware, soceng, malbin, csd, extension] = update.lists;
  assert.deepEqual(
    [malware.threatType, malware.threatEntryType, malware.platformType, malware.responseType],
    [ThreatType.MALWARE_THREAT, URL_ENTRY, OSX, ResponseType.FULL_UPDATE]);
  assert.deepEqual(malware.additions, [{ compression: 1, rawHashes: { prefixSize: 4, hashes: b64(hashes) }, rawIndices: undefined }]);
  assert.equal(malware.state, 'MALWARE-v2');
  assert.equal(malware.checksum, b64(sha256('MALWARE')));
  assert.equal(soceng.responseType, ResponseType.PARTIAL_UPDATE);
  assert.deepEqual(soceng.removals, [{ compression: 1, rawHashes: undefined, rawIndices: [3, 7] }]);
  assert.equal(malbin.state, 'MALWARE-v2');
  for (const empty of [csd, extension]) {
    assert.equal(empty.responseType, ResponseType.FULL_UPDATE);
    assert.deepEqual([empty.additions, empty.removals], [[], []]);
    assert.equal(empty.state, new TextDecoder().decode(EMPTY_LIST_STATE));
    assert.equal(empty.checksum, b64(sha256('')));
  }
  assert.equal(extension.platformType, CHROME);
  // The binary-malware list shares the malware list's diff: one call per list and version.
  assert.deepEqual(calls.diff, [
    { type: 'MALWARE', token: '' },
    { type: 'SOCIAL_ENGINEERING', token: b64(text('SOCIAL_ENGINEERING-v1')) },
  ]);

  // Another browser at the same versions is answered from the cache.
  await get(handle, 'threatListUpdates:fetch', request);
  assert.equal(calls.diff.length, 2);

  // An empty list stays empty without being sent again.
  const again = readUpdate(new Uint8Array(await (await get(handle, 'threatListUpdates:fetch',
    updateRequest([{ threatType: CSD_ALLOWLIST, state: EMPTY_LIST_STATE }]))).arrayBuffer()));
  assert.equal(again.lists[0].responseType, ResponseType.PARTIAL_UPDATE);
  assert.equal(again.minimumWait, 30 * 60);
});

test('a version Web Risk does not know starts the list again', async () => {
  const { calls, handle } = setup({
    diff: (type, token) => {
      if (token.length) throw new WebRiskError(400, 'bad token');
      return { reset: true, additions: [], removals: [], newVersionToken: text('fresh'), checksum: sha256(''), recommendedNextDiff: undefined };
    },
  });
  const update = readUpdate(new Uint8Array(await (await get(handle, 'threatListUpdates:fetch',
    updateRequest([{ threatType: ThreatType.UNWANTED_SOFTWARE, state: text('stale') }]))).arrayBuffer()));
  assert.equal(update.lists[0].responseType, ResponseType.FULL_UPDATE);
  assert.equal(update.lists[0].state, 'fresh');
  assert.deepEqual(calls.diff.map((call) => call.token), [b64(text('stale')), '']);
});

test('when Web Risk cannot be reached, list updates back off and lookups fail open', async () => {
  const down = () => { throw new WebRiskError(503, 'down'); };
  const { handle } = setup({ diff: down, search: down });
  const update = await get(handle, 'threatListUpdates:fetch', updateRequest([{ threatType: ThreatType.MALWARE_THREAT }]));
  assert.equal(update.status, 503);
  const lookup = await get(handle, 'fullHashes:find', hashRequest({ threatTypes: [ThreatType.MALWARE_THREAT], prefixes: [PREFIX] }));
  assert.equal(lookup.status, 503);
  const quota = setup({ search: () => { throw new WebRiskError(429, 'quota'); } });
  const limited = await get(quota.handle, 'fullHashes:find', hashRequest({ threatTypes: [ThreatType.MALWARE_THREAT], prefixes: [PREFIX] }));
  assert.equal(limited.status, 503);
  assert.equal(limited.headers.get('retry-after'), '600');
});

test('a matching prefix is confirmed once and shared until Web Risk says it expires', async () => {
  const { clock, calls, ledger, handle } = setup({ search: malwareSearch });
  const request = hashRequest({
    threatTypes: [ThreatType.MALWARE_THREAT, ThreatType.MALICIOUS_BINARY, ThreatType.SOCIAL_ENGINEERING_PUBLIC, CSD_ALLOWLIST],
    platformTypes: [OSX, ANY],
    prefixes: [PREFIX, PREFIX, new Uint8Array([9, 9, 9, 9])],
  });
  const response = await get(handle, 'fullHashes:find', request);
  assert.equal(response.status, 200);
  const found = readHashes(new Uint8Array(await response.arrayBuffer()));
  assert.equal(found.negative, 3600);
  assert.equal(found.minimumWait, undefined);
  assert.deepEqual(found.matches.map((m) => [m.threatType, m.platformType, m.threatEntryType, m.cache]).sort(), [
    [ThreatType.MALWARE_THREAT, OSX, URL_ENTRY, 300],
    [ThreatType.MALWARE_THREAT, ANY, URL_ENTRY, 300],
    [ThreatType.MALICIOUS_BINARY, OSX, URL_ENTRY, 300],
    [ThreatType.MALICIOUS_BINARY, ANY, URL_ENTRY, 300],
  ].sort());
  assert.ok(found.matches.every((match) => match.hash === b64(BAD)));
  // One billed call per distinct prefix, for every list asked about at once.
  assert.deepEqual(calls.search, [
    { prefix: b64(PREFIX), types: ['MALWARE', 'SOCIAL_ENGINEERING'] },
    { prefix: b64(new Uint8Array([9, 9, 9, 9])), types: ['MALWARE', 'SOCIAL_ENGINEERING'] },
  ]);
  assert.equal(await ledger.usedToday(), 2);

  // Anyone asking within the five minutes is answered without a call, with the time left.
  clock.now += 60_000;
  const cached = readHashes(new Uint8Array(await (await get(handle, 'fullHashes:find', request)).arrayBuffer()));
  assert.equal(calls.search.length, 2);
  assert.ok(cached.matches.every((match) => match.cache === 240));
  assert.equal(cached.negative, 3540);

  // After the positive expiry the prefix is asked again.
  clock.now += 300_000;
  await get(handle, 'fullHashes:find', request);
  assert.equal(calls.search.length, 3);
});

test('requests that arrive together share one billed lookup per prefix', async () => {
  let release;
  const gate = new Promise((resolve) => { release = resolve; });
  const { calls, ledger, handle } = setup({
    budget: 1,
    search: async (prefix, types, now) => { await gate; return malwareSearch(prefix, types, now); },
  });
  const request = hashRequest({ threatTypes: [ThreatType.MALWARE_THREAT], prefixes: [PREFIX] });
  const waiting = [get(handle, 'fullHashes:find', request), get(handle, 'fullHashes:find', request)];
  await new Promise((resolve) => setTimeout(resolve, 10));
  release();
  const responses = await Promise.all(waiting);
  // The second request joined the first one's lookup: one call, and the budget of one was enough.
  assert.deepEqual(responses.map((response) => response.status), [200, 200]);
  assert.equal(calls.search.length, 1);
  assert.equal(await ledger.usedToday(), 1);
  for (const response of responses) {
    const found = readHashes(new Uint8Array(await response.arrayBuffer()));
    assert.deepEqual(found.matches.map((match) => match.hash), [b64(BAD)]);
  }

  // A failed lookup fails every request waiting on it, and the next one asks again.
  const down = setup({ search: async () => { await new Promise((resolve) => setTimeout(resolve, 5)); throw new WebRiskError(503, 'down'); } });
  const failed = await Promise.all([get(down.handle, 'fullHashes:find', request), get(down.handle, 'fullHashes:find', request)]);
  assert.deepEqual(failed.map((response) => response.status), [503, 503]);
  assert.equal(down.calls.search.length, 1);
  await get(down.handle, 'fullHashes:find', request);
  assert.equal(down.calls.search.length, 2);
});

test('a prefix with nothing found is cached for its negative time', async () => {
  const { clock, calls, handle } = setup({ search: malwareSearch });
  const request = hashRequest({ threatTypes: [ThreatType.UNWANTED_SOFTWARE], prefixes: [new Uint8Array([1, 2, 3, 4, 5])] });
  const first = readHashes(new Uint8Array(await (await get(handle, 'fullHashes:find', request)).arrayBuffer()));
  assert.deepEqual(first.matches, []);
  assert.equal(first.negative, 3600);
  clock.now += 3_599_000;
  await get(handle, 'fullHashes:find', request);
  assert.equal(calls.search.length, 1);
  clock.now += 1_000;
  await get(handle, 'fullHashes:find', request);
  assert.equal(calls.search.length, 2);
});

test('lookups stop at the daily budget and the per-client limit', async () => {
  const budget = setup({ budget: 2, search: malwareSearch });
  const ask = (handle, prefix) => get(handle, 'fullHashes:find',
    hashRequest({ threatTypes: [ThreatType.MALWARE_THREAT], prefixes: [prefix] }));
  assert.equal((await ask(budget.handle, new Uint8Array([1, 1, 1, 1]))).status, 200);
  assert.equal((await ask(budget.handle, new Uint8Array([2, 2, 2, 2]))).status, 200);
  const over = await ask(budget.handle, new Uint8Array([3, 3, 3, 3]));
  assert.equal(over.status, 503);
  assert.equal(budget.calls.search.length, 2);
  // Cached answers still come back.
  assert.equal((await ask(budget.handle, new Uint8Array([1, 1, 1, 1]))).status, 200);
  // The next UTC day has a new budget.
  budget.clock.now += 24 * 3600 * 1000;
  assert.equal((await ask(budget.handle, new Uint8Array([3, 3, 3, 3]))).status, 200);

  const limited = setup({ limit: false, search: malwareSearch });
  const refused = await ask(limited.handle, PREFIX);
  assert.equal(refused.status, 429);
  assert.equal(limited.calls.search.length, 0);
  assert.equal(await limited.ledger.usedToday(), 0);
});

// A made-up prefix for each number, as somebody who wants the budget gone would send.
const junk = (n) => new Uint8Array([7, n >> 16, n >> 8, n].map((byte) => byte & 0xff));
const lookup = (handle, prefixes, address) => get(handle, 'fullHashes:find',
  hashRequest({ threatTypes: [ThreatType.MALWARE_THREAT], prefixes }), address);

test('one client cannot spend the day for everybody', async () => {
  const { calls, ledger, handle } = setup({ budget: 1000, search: malwareSearch });
  const { client } = limits(1000);
  // Requests full of prefixes, then one at a time, from one address: it gets its own part and no more.
  for (let i = 0; i < 20; i++) await lookup(handle, Array.from({ length: 64 }, (_, k) => junk(i * 64 + k)), '203.0.113.9');
  assert.equal(await ledger.usedToday(), 0);
  let refused = 0;
  for (let i = 0; i < client + 30; i++) refused += (await lookup(handle, [junk(5000 + i)], '203.0.113.9')).status === 503;
  assert.equal(refused, 30);
  assert.equal(calls.search.length, client);
  // Another address in the same /56 is the same client; a person anywhere else is still protected.
  assert.equal((await lookup(handle, [PREFIX], '198.51.100.20')).status, 200);
  assert.equal(await ledger.usedToday(), client + 1);
});

test('a client keeps its count when the ledger forgets, and the ledger never holds its address', async () => {
  let now = Date.parse('2026-12-31T22:00:00Z');
  const storage = memoryStorage();
  // Cloudflare drops the object's memory after ten idle seconds: every call here meets a new one.
  const reserve = (count, client) => new LedgerCore({ storage, budget: 1000, clientKey: KEYED, now: () => now }).reserve(count, client);
  const { client } = limits(1000);
  for (let i = 0; i < client; i++) assert.equal(await reserve(1, '203.0.113.9'), true);
  assert.equal(await reserve(1, '203.0.113.9'), false);
  assert.equal(await reserve(1, '198.51.100.20'), true);
  const counts = () => [...storage.map.keys()].filter((key) => key.startsWith('c:'));
  assert.equal(counts().length, 2);
  assert.ok(!JSON.stringify([...storage.map]).includes('203.0.113'));
  // Another name the next day, and with another secret; the day's counts go once it is over.
  assert.notEqual(KEYED('2026-12-31', 'a'), KEYED('2027-01-01', 'a'));
  assert.notEqual(KEYED('2026-12-31', 'a'), clientKey('another secret')('2026-12-31', 'a'));
  assert.throws(() => clientKey(''));
  const sweep = () => new LedgerCore({ storage, budget: 1000, clientKey: KEYED, now: () => now }).sweep();
  await sweep();
  assert.equal(counts().length, 2);
  now += 3 * 3600 * 1000;
  assert.equal(await reserve(1, '203.0.113.9'), true);
  await sweep();
  assert.deepEqual(counts(), [`c:2027-01-01:${KEYED('2027-01-01', '203.0.113.9')}`]);
});

test('many clients cannot take the whole day in an hour, and what is left goes further', async () => {
  const { clock, ledger, handle } = setup({ budget: 1000, search: malwareSearch });
  const { client, clientLate, hour } = limits(1000);
  let n = 0;
  const flood = async (from, clients, each) => {
    for (let c = 0; c < clients; c++) for (let i = 0; i < each; i++) await lookup(handle, [junk(n++)], `10.${from}.${c >> 8}.${c & 255}`);
  };
  await flood(1, 10, client);
  assert.equal(await ledger.usedToday(), hour);
  assert.equal((await lookup(handle, [PREFIX], '198.51.100.20')).status, 503);
  clock.now += 3600 * 1000;
  assert.equal((await lookup(handle, [PREFIX], '198.51.100.20')).status, 200);
  await flood(2, 10, client);
  assert.equal(await ledger.usedToday(), 2 * hour);
  // Half the day's budget is gone: from here a client gets a few, and one that had more gets none.
  clock.now += 3600 * 1000;
  assert.equal((await lookup(handle, [junk(n++)], '10.1.0.0')).status, 503);
  const before = await ledger.usedToday();
  await flood(3, 1, client);
  assert.equal(await ledger.usedToday(), before + clientLate);
  // The next UTC day starts afresh for everybody.
  clock.now += 24 * 3600 * 1000;
  assert.equal((await lookup(handle, [junk(n++)], '10.1.0.0')).status, 200);
});

test('a client over its limit does not reach the ledger', async () => {
  const { ledger, handle } = setup({ limit: false, search: malwareSearch });
  let asked = 0;
  const own = ledger.lookup.bind(ledger);
  ledger.lookup = (key) => { asked++; return own(key); };
  assert.equal((await lookup(handle, Array.from({ length: 64 }, (_, k) => junk(k)), '203.0.113.9')).status, 429);
  assert.equal(asked, 0);
});

test('an IPv6 client is its /56', () => {
  assert.equal(clientNetwork('203.0.113.9'), '203.0.113.9');
  assert.equal(clientNetwork('::ffff:203.0.113.9'), '203.0.113.9');
  assert.equal(clientNetwork(null), 'unknown');
  const home = clientNetwork('2001:db8:1:22aa::1');
  assert.equal(home, '2001:db8:1:2200::/56');
  for (const same of ['2001:db8:1:22ff:1:2:3:4', '2001:DB8:1:2200::', '2001:0db8:0001:22aa:0:0:0:1']) assert.equal(clientNetwork(same), home);
  for (const other of ['2001:db8:1:23aa::1', '2001:db8:2:22aa::1', '2001:db8::1', '::1']) assert.notEqual(clientNetwork(other), home);
});

test('lists Web Risk does not have cost nothing to look up', async () => {
  const { calls, handle } = setup({ search: malwareSearch });
  const found = readHashes(new Uint8Array(await (await get(handle, 'fullHashes:find',
    hashRequest({ threatTypes: [CSD_ALLOWLIST], prefixes: [PREFIX] }))).arrayBuffer()));
  assert.deepEqual(found.matches, []);
  assert.equal(found.negative, 3600);
  assert.equal(calls.search.length, 0);
});

test('malformed requests are refused', async () => {
  const { calls, handle } = setup({ search: malwareSearch, diff: () => assert.fail('no call') });
  const status = async (request) => (await handle(request)).status;
  assert.equal(await status(new Request(`${ORIGIN}/v4/threatLists:list`)), 404);
  assert.equal(await status(new Request(`${ORIGIN}/v4/fullHashes:find`)), 400);
  assert.equal(await status(new Request(`${ORIGIN}/v4/fullHashes:find?$req=%%%`)), 400);
  assert.equal(await status(new Request(`${ORIGIN}/v4/fullHashes:find`, { method: 'PUT' })), 405);
  assert.equal(await status(new Request(`${ORIGIN}/v4/fullHashes:find?$req=${Buffer.from([0x0a, 0x05, 1]).toString('base64url')}`)), 400);
  for (const prefixes of [[new Uint8Array(3)], [new Uint8Array(33)], [], Array.from({ length: 65 }, (_, i) => new Uint8Array([i, 0, 0, 0]))]) {
    assert.equal((await get(handle, 'fullHashes:find', hashRequest({ threatTypes: [ThreatType.MALWARE_THREAT], prefixes }))).status, 400);
  }
  // A POSTed body works like $req.
  const posted = await handle(new Request(`${ORIGIN}/v4/fullHashes:find`, {
    method: 'POST', body: hashRequest({ threatTypes: [ThreatType.MALWARE_THREAT], prefixes: [PREFIX] }),
  }));
  assert.equal(posted.status, 200);
  assert.equal(calls.search.length, 1);
});

test('the Web Risk client sends the documented parameters and keeps the key out of errors', async () => {
  const urls = [];
  let answer = { status: 200, body: { responseType: 'RESET', newVersionToken: b64(text('v1')), recommendedNextDiff: '2026-12-18T00:30:00Z' } };
  const webRisk = createWebRisk({
    apiKey: 'secret-key',
    fetch: async (url) => {
      urls.push(new URL(url));
      return new Response(JSON.stringify(answer.body), { status: answer.status });
    },
  });
  const diff = await webRisk.computeDiff('MALWARE', new Uint8Array([0xfb, 0xff]));
  assert.equal(urls[0].pathname, '/v1/threatLists:computeDiff');
  assert.equal(urls[0].searchParams.get('threatType'), 'MALWARE');
  assert.equal(urls[0].searchParams.get('versionToken'), '-_8');
  assert.deepEqual(urls[0].searchParams.getAll('constraints.supportedCompressions'), ['RAW']);
  assert.equal(urls[0].searchParams.get('key'), 'secret-key');
  assert.equal(diff.reset, true);
  assert.equal(diff.recommendedNextDiff, Date.parse('2026-12-18T00:30:00Z'));

  answer = { status: 200, body: { threats: [{ threatTypes: ['MALWARE'], hash: b64(BAD), expireTime: '2026-12-18T00:05:00.5Z' }], negativeExpireTime: '2026-12-18T01:00:00Z' } };
  const found = await webRisk.searchHashes(new Uint8Array([0xfb, 0xff, 0xfe, 0x01]), ['MALWARE', 'UNWANTED_SOFTWARE']);
  assert.equal(urls[1].pathname, '/v1/hashes:search');
  assert.equal(urls[1].searchParams.get('hashPrefix'), '-__-AQ');
  assert.deepEqual(urls[1].searchParams.getAll('threatTypes'), ['MALWARE', 'UNWANTED_SOFTWARE']);
  assert.equal(found.threats[0].expires, Date.parse('2026-12-18T00:05:00.5Z'));

  answer = { status: 403, body: { error: { message: 'API key secret-key not valid' } } };
  await assert.rejects(webRisk.searchHashes(PREFIX, ['MALWARE']), (error) => {
    assert.ok(error instanceof WebRiskError);
    assert.equal(error.status, 403);
    assert.ok(!error.message.includes('secret-key'));
    return true;
  });
  assert.throws(() => createWebRisk({ apiKey: '' }));
});

test('diffs are checked before they are passed on', () => {
  assert.throws(() => parseDiff({ responseType: 'SOMETHING' }));
  assert.throws(() => parseDiff({ responseType: 'DIFF', additions: { rawHashes: [{ prefixSize: 4, rawHashes: b64(new Uint8Array(5)) }] } }));
  assert.throws(() => parseDiff({ responseType: 'DIFF', additions: { rawHashes: [{ prefixSize: 33, rawHashes: '' }] } }));
  const diff = parseDiff({ responseType: 'DIFF', removals: { rawIndices: { indices: [1, 2] } }, newVersionToken: b64(text('v')) });
  assert.deepEqual(diff.removals, [{ rawIndices: [1, 2] }]);
  assert.equal(diff.checksum, undefined);
});

test('the ledger reserves all or nothing and sweeps what expired', async () => {
  let now = Date.parse('2026-12-18T23:59:00Z');
  const storage = memoryStorage();
  const ledger = new LedgerCore({ storage, budget: 3, clientKey: KEYED, now: () => now });
  assert.equal(await ledger.reserve(2, 'a'), true);
  assert.equal(await ledger.reserve(2, 'a'), false);
  assert.equal(await ledger.usedToday(), 2);
  assert.equal(await ledger.reserve(1, 'a'), true);
  await ledger.store('a', 'x', now + 30_000);
  await ledger.store('gone', 'x', now - 1);
  assert.equal(await ledger.lookup('a'), 'x');
  assert.equal(await ledger.lookup('gone'), undefined);
  now += 60_000;
  assert.equal(await ledger.lookup('a'), undefined);
  assert.equal(await ledger.reserve(3, 'a'), true);
  assert.deepEqual(await ledger.usage(), { budget: 3, days: { '2026-12-18': 3, '2026-12-19': 3 } });
  now += 30 * 24 * 3600 * 1000;
  await ledger.sweep();
  assert.deepEqual([...storage.map.keys()].sort(), ['b:2026-12-18', 'b:2026-12-19', 'hour']);
  now += 6 * 24 * 3600 * 1000;
  await ledger.sweep();
  assert.deepEqual([...storage.map.keys()], ['hour']);
  await assert.rejects(ledger.reserve(0, 'a'));
  await assert.rejects(ledger.reserve(1));
  assert.throws(() => new LedgerCore({ storage, budget: -1, clientKey: KEYED }));
  assert.throws(() => new LedgerCore({ storage, budget: 3 }));
});

test('the daily counts are only for whoever holds the usage key', async () => {
  const key = 'k'.repeat(40);
  const counts = { budget: 100, days: { '2026-12-19': 6 } };
  const ask = (headers, options = {}) => answerUsage(
    new Request(`${ORIGIN}/usage`, { method: options.method ?? 'GET', headers }),
    { key: 'key' in options ? options.key : key, usage: async () => counts },
  );
  const right = await ask({ authorization: `Bearer ${key}` });
  assert.equal(right.status, 200);
  assert.equal(right.headers.get('cache-control'), 'no-store');
  assert.deepEqual(await right.json(), counts);
  for (const refused of [
    ask({}),
    ask({ authorization: 'Bearer wrong' }),
    ask({ authorization: key }),
    ask({ authorization: `Bearer ${key}` }, { method: 'POST' }),
    ask({}, { key: undefined }),
    ask({ authorization: 'Bearer undefined' }, { key: undefined }),
    ask({ authorization: 'Bearer short' }, { key: 'short' }),
  ]) {
    const response = await refused;
    assert.equal(response.status, 404);
    assert.equal(await response.text(), '');
  }
});

test('proxies on one domain do not share cached answers', async () => {
  // As Cloudflare's: one cache for every Worker on the domain, keyed by address.
  const entries = new Map();
  const shared = {
    async match(request) { return entries.get(request.url)?.clone(); },
    async put(request, response) { entries.set(request.url, response); },
  };
  const production = locationCache(shared, 'safebrowsing.crescentbrowser.com', 'hash');
  const dev = locationCache(shared, 'safebrowsing-dev.crescentbrowser.com', 'hash');
  await production.put('hash/MALWARE/AAAAAA', 'answer', 300.9);
  assert.equal(await production.get('hash/MALWARE/AAAAAA'), 'answer');
  assert.equal([...entries.values()][0].headers.get('cache-control'), 'max-age=300');
  assert.equal(await dev.get('hash/MALWARE/AAAAAA'), undefined);
  assert.equal(await locationCache(shared, 'safebrowsing.crescentbrowser.com', 'diff').get('hash/MALWARE/AAAAAA'), undefined);
  await dev.put('hash/MALWARE/AAAAAA', 'late', 0);
  assert.equal(entries.size, 1);
});
