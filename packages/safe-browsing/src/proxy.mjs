// Copyright 2026 Crescent Authors. MIT License.
// Crescent's Safe Browsing proxy. Crescent asks it in Chromium's own v4 protocol
// (threatListUpdates:fetch, fullHashes:find) and it answers from Google Cloud Web Risk, so:
// - Google sees the proxy, never a person's address; the browser carries no Google key.
// - Only Web Risk's three lists are served (malware, social engineering, unwanted software).
//   Every other list Chromium asks for is answered empty, so its store is valid and matches
//   nothing.
// - hashes.search, the billed call, runs only for a prefix no cache can answer. Its answers are
//   shared by everyone for as long as Web Risk allows (positive and negative expiry), first in
//   this location's cache, then in the global ledger, which also holds the daily call budget.
import { Buffer } from 'node:buffer';
import { ProtoError } from './proto.mjs';
import {
  ResponseType,
  ThreatEntryType,
  ThreatType,
  decodeFindFullHashesRequest,
  decodeUpdateRequest,
  encodeFindFullHashesResponse,
  encodeUpdateResponse,
} from './v4.mjs';
import { WebRiskError, WebRiskType } from './webrisk.mjs';

// Chromium's v4 URL lists and the Web Risk list that serves each. The binary-malware list
// (download addresses) has no Web Risk list of its own; the malware list covers the sites.
const LISTS = new Map([
  [ThreatType.MALWARE_THREAT, WebRiskType.MALWARE],
  [ThreatType.MALICIOUS_BINARY, WebRiskType.MALWARE],
  [ThreatType.SOCIAL_ENGINEERING_PUBLIC, WebRiskType.SOCIAL_ENGINEERING],
  [ThreatType.SOCIAL_ENGINEERING, WebRiskType.SOCIAL_ENGINEERING],
  [ThreatType.UNWANTED_SOFTWARE, WebRiskType.UNWANTED_SOFTWARE],
]);

// The state given to a list this proxy keeps empty. Never a Web Risk version token, which is
// a serialized message and never starts with '~'.
export const EMPTY_LIST_STATE = new TextEncoder().encode('~crescent-empty-list');
// SHA-256 of no hashes at all.
const EMPTY_CHECKSUM = new Uint8Array(Buffer.from('e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855', 'hex'));

export const MAX_REQUEST_BYTES = 64 * 1024;
export const MAX_PREFIXES = 64;
// How long Chromium waits before its next list update when Web Risk names no time.
export const DEFAULT_UPDATE_SECONDS = 30 * 60;
const MAX_UPDATE_SECONDS = 24 * 60 * 60;
// A diff Web Risk gives no next time for is shared for this long.
const DEFAULT_DIFF_CACHE_SECONDS = 5 * 60;
// Chromium caches "nothing found" for this long when it asked only about lists served empty.
const EMPTY_NEGATIVE_SECONDS = 60 * 60;

const PROTOBUF = 'application/x-protobuf';
const b64url = (data) => Buffer.from(data).toString('base64url');
const equal = (a, b) => a.length === b.length && a.every((byte, i) => byte === b[i]);
const startsWith = (hash, prefix) => prefix.every((byte, i) => hash[i] === byte);

export const webRiskTypeFor = (threatType, threatEntryType) =>
  threatEntryType === ThreatEntryType.URL ? LISTS.get(threatType) : undefined;

// Cached values as JSON (bytes in base64), for caches that store text.
export function serializeDiff(diff) {
  const sets = (list) => list.map((set) => {
    if (set.rawHashes) return { rawHashes: { prefixSize: set.rawHashes.prefixSize, hashes: b64url(set.rawHashes.hashes) } };
    if (set.rawIndices) return { rawIndices: set.rawIndices };
    const [kind, rice] = set.riceHashes ? ['riceHashes', set.riceHashes] : ['riceIndices', set.riceIndices];
    return { [kind]: { ...rice, encodedData: b64url(rice.encodedData) } };
  });
  return JSON.stringify({
    reset: diff.reset,
    additions: sets(diff.additions),
    removals: sets(diff.removals),
    newVersionToken: b64url(diff.newVersionToken),
    checksum: diff.checksum ? b64url(diff.checksum) : undefined,
    recommendedNextDiff: diff.recommendedNextDiff,
  });
}

export function deserializeDiff(text) {
  const value = JSON.parse(text);
  const bytes = (data) => new Uint8Array(Buffer.from(data, 'base64url'));
  const sets = (list) => list.map((set) => {
    if (set.rawHashes) return { rawHashes: { prefixSize: set.rawHashes.prefixSize, hashes: bytes(set.rawHashes.hashes) } };
    if (set.rawIndices) return { rawIndices: set.rawIndices };
    const [kind, rice] = set.riceHashes ? ['riceHashes', set.riceHashes] : ['riceIndices', set.riceIndices];
    return { [kind]: { ...rice, encodedData: bytes(rice.encodedData) } };
  });
  return {
    reset: value.reset,
    additions: sets(value.additions),
    removals: sets(value.removals),
    newVersionToken: bytes(value.newVersionToken),
    checksum: value.checksum ? bytes(value.checksum) : undefined,
    recommendedNextDiff: value.recommendedNextDiff,
  };
}

export function serializeSearch(result) {
  return JSON.stringify({
    threats: result.threats.map((threat) => ({ types: threat.types, hash: b64url(threat.hash), expires: threat.expires })),
    negativeExpires: result.negativeExpires,
  });
}

export function deserializeSearch(text) {
  const value = JSON.parse(text);
  return {
    threats: value.threats.map((threat) => ({
      types: threat.types,
      hash: new Uint8Array(Buffer.from(threat.hash, 'base64url')),
      expires: threat.expires,
    })),
    negativeExpires: value.negativeExpires,
  };
}

// Until when every part of a hashes.search answer may still be used: Web Risk's negative
// expiry for the prefix, and each found hash's own.
export const searchValidUntil = (result) =>
  Math.min(result.negativeExpires, ...result.threats.map((threat) => threat.expires));

function reply(status, body, headers = {}) {
  return new Response(body, {
    status,
    headers: { 'cache-control': 'no-store', ...(body ? { 'content-type': PROTOBUF } : {}), ...headers },
  });
}

async function requestBytes(request) {
  const url = new URL(request.url);
  if (request.method === 'GET') {
    const encoded = url.searchParams.get('$req');
    if (!encoded || encoded.length > (MAX_REQUEST_BYTES * 4) / 3 + 4) throw new ProtoError('bad request');
    if (!/^[A-Za-z0-9_-]+={0,2}$/.test(encoded)) throw new ProtoError('bad request encoding');
    return new Uint8Array(Buffer.from(encoded, 'base64url'));
  }
  if (request.method === 'POST') {
    const body = new Uint8Array(await request.arrayBuffer());
    if (body.length > MAX_REQUEST_BYTES) throw new ProtoError('request too large');
    return body;
  }
  return null;
}

// Who a limit counts: an IPv4 address, or the /56 an IPv6 address is in, because one home or one
// rented server has at least that many addresses to choose from.
export function clientNetwork(address) {
  if (!address) return 'unknown';
  if (!address.includes(':')) return address;
  const mapped = /^::ffff:(\d+\.\d+\.\d+\.\d+)$/i.exec(address);
  if (mapped) return mapped[1];
  const [left, right] = address.split('::').map((part) => (part ? part.split(':') : []));
  const groups = right ? [...left, ...Array(Math.max(0, 8 - left.length - right.length)).fill('0'), ...right] : left;
  const [a, b, c, d] = groups.map((group) => parseInt(group, 16) || 0);
  return `${[a, b, c, d & 0xff00].map((group) => (group ?? 0).toString(16)).join(':')}::/56`;
}

// diffCache and hashCache: this location's cache, { get(key) -> text | undefined,
// put(key, text, seconds) }. ledger: the global one, { lookup(key) -> text | undefined,
// store(key, text, untilMs), reserve(count, client) -> boolean (false once today's budget, or
// this client's or this hour's part of it, is spent) }.
// limiter: { limit(key) -> boolean }, per client, for requests this location cannot answer.
export function createProxy({ webRisk, diffCache, hashCache, ledger, limiter, now = Date.now }) {
  // Billed lookups still waiting for Web Risk, by cache key. A browser asks about the same
  // prefix in requests that arrive together; the later ones wait for the first answer
  // instead of paying for their own.
  const searching = new Map();

  function search(key, prefix, types) {
    const pending = (async () => {
      const result = await webRisk.searchHashes(prefix, types);
      const until = searchValidUntil(result);
      if (until > now()) {
        const text = serializeSearch(result);
        await ledger.store(key, text, until);
        await hashCache.put(key, text, Math.floor((until - now()) / 1000));
      }
      return result;
    })();
    searching.set(key, pending);
    const done = () => { if (searching.get(key) === pending) searching.delete(key); };
    pending.then(done, done);
    return pending;
  }

  async function diffFor(type, state) {
    const token = equal(state, EMPTY_LIST_STATE) ? new Uint8Array(0) : state;
    const key = `diff/${type}/${b64url(token)}`;
    const cached = await diffCache.get(key);
    if (cached) return deserializeDiff(cached);
    let diff;
    try {
      diff = await webRisk.computeDiff(type, token);
    } catch (error) {
      // A token Web Risk does not know (damaged, or from another list): start the list again.
      if (!(error instanceof WebRiskError) || error.status !== 400 || !token.length) throw error;
      return diffFor(type, new Uint8Array(0));
    }
    const seconds = diff.recommendedNextDiff
      ? Math.floor((diff.recommendedNextDiff - now()) / 1000)
      : DEFAULT_DIFF_CACHE_SECONDS;
    if (seconds > 0) await diffCache.put(key, serializeDiff(diff), seconds);
    return diff;
  }

  async function update(bytes) {
    const requests = decodeUpdateRequest(bytes);
    const lists = [];
    let waitSeconds;
    let failed = 0;
    let served = 0;
    for (const list of requests) {
      const identity = { threatType: list.threatType, threatEntryType: list.threatEntryType, platformType: list.platformType };
      const type = webRiskTypeFor(list.threatType, list.threatEntryType);
      if (!type) {
        const current = equal(list.state, EMPTY_LIST_STATE);
        lists.push({
          ...identity,
          responseType: current ? ResponseType.PARTIAL_UPDATE : ResponseType.FULL_UPDATE,
          additions: [],
          removals: [],
          newClientState: EMPTY_LIST_STATE,
          checksum: EMPTY_CHECKSUM,
        });
        continue;
      }
      served++;
      let diff;
      try {
        diff = await diffFor(type, list.state);
      } catch (error) {
        if (!(error instanceof WebRiskError)) throw error;
        failed++;
        continue;
      }
      lists.push({
        ...identity,
        responseType: diff.reset ? ResponseType.FULL_UPDATE : ResponseType.PARTIAL_UPDATE,
        additions: diff.additions,
        removals: diff.removals,
        newClientState: diff.newVersionToken,
        checksum: diff.checksum,
      });
      const seconds = diff.recommendedNextDiff
        ? Math.ceil((diff.recommendedNextDiff - now()) / 1000)
        : DEFAULT_UPDATE_SECONDS;
      waitSeconds = Math.max(waitSeconds ?? 0, seconds);
    }
    // Nothing Web Risk serves could be updated: Chromium backs off and keeps what it has.
    if (served && failed === served) return reply(503, null, { 'retry-after': '300' });
    const minimumWaitSeconds = Math.min(MAX_UPDATE_SECONDS, Math.max(0, waitSeconds ?? DEFAULT_UPDATE_SECONDS));
    return reply(200, encodeUpdateResponse({ lists, minimumWaitSeconds }));
  }

  async function findFullHashes(bytes, client) {
    const request = decodeFindFullHashesRequest(bytes);
    const prefixes = [];
    for (const prefix of request.prefixes) {
      if (prefix.length < 4 || prefix.length > 32) throw new ProtoError('bad hash prefix');
      if (!prefixes.some((known) => equal(known, prefix))) prefixes.push(prefix);
    }
    if (!prefixes.length || prefixes.length > MAX_PREFIXES) throw new ProtoError('bad prefix count');
    const asked = request.threatTypes
      .filter((threatType) => request.threatEntryTypes.includes(ThreatEntryType.URL) || !request.threatEntryTypes.length)
      .filter((threatType) => LISTS.has(threatType));
    const types = [...new Set(asked.map((threatType) => LISTS.get(threatType)))].sort();
    if (!types.length) {
      return reply(200, encodeFindFullHashesResponse({ matches: [], negativeCacheSeconds: EMPTY_NEGATIVE_SECONDS }));
    }

    const at = now();
    const results = new Map();
    const elsewhere = [];
    for (const prefix of prefixes) {
      const key = `hash/${types.join('+')}/${b64url(prefix)}`;
      const text = await hashCache.get(key);
      const result = text ? deserializeSearch(text) : undefined;
      if (result && searchValidUntil(result) > at) results.set(key, { prefix, result });
      else elsewhere.push({ key, prefix });
    }

    // The client's limit comes before the ledger, which is one object for everyone: otherwise a
    // flood of made-up prefixes would keep it busy without ever costing a call.
    // Joining a lookup already on its way costs neither the client's limit nor the budget.
    if (elsewhere.some(({ key }) => !searching.has(key)) && !(await limiter.limit(client))) {
      return reply(429, null, { 'retry-after': '60' });
    }
    const missing = [];
    for (const { key, prefix } of elsewhere) {
      const text = await ledger.lookup(key);
      const result = text ? deserializeSearch(text) : undefined;
      if (result && searchValidUntil(result) > at) {
        await hashCache.put(key, text, Math.floor((searchValidUntil(result) - at) / 1000));
        results.set(key, { prefix, result });
      } else {
        missing.push({ key, prefix });
      }
    }

    if (missing.length) {
      const joined = new Map();
      for (const { key } of missing) if (searching.has(key)) joined.set(key, searching.get(key));
      const fresh = missing.length - joined.size;
      if (fresh && !(await ledger.reserve(fresh, client))) return reply(503, null, { 'retry-after': '3600' });
      const answers = await Promise.all(missing.map(({ key, prefix }) =>
        joined.get(key) ?? searching.get(key) ?? search(key, prefix, types)));
      missing.forEach(({ key, prefix }, index) => results.set(key, { prefix, result: answers[index] }));
    }

    const matches = [];
    const seen = new Set();
    let negativeCacheSeconds = Infinity;
    const later = now();
    for (const { prefix, result } of results.values()) {
      negativeCacheSeconds = Math.min(negativeCacheSeconds, (result.negativeExpires - later) / 1000);
      for (const threat of result.threats) {
        if (!startsWith(threat.hash, prefix)) continue;
        const cacheSeconds = (threat.expires - later) / 1000;
        if (cacheSeconds < 1) continue;
        for (const threatType of asked) {
          if (!threat.types.includes(LISTS.get(threatType))) continue;
          for (const platformType of request.platformTypes) {
            const id = `${threatType}/${platformType}/${b64url(threat.hash)}`;
            if (seen.has(id)) continue;
            seen.add(id);
            matches.push({ threatType, platformType, threatEntryType: ThreatEntryType.URL, hash: threat.hash, cacheSeconds });
          }
        }
      }
    }
    return reply(200, encodeFindFullHashesResponse({ matches, negativeCacheSeconds: Math.max(0, negativeCacheSeconds) }));
  }

  return async function handle(request) {
    const { pathname } = new URL(request.url);
    const method = pathname === '/v4/threatListUpdates:fetch' ? update
      : pathname === '/v4/fullHashes:find' ? findFullHashes
        : null;
    if (!method) return reply(404, null);
    try {
      const bytes = await requestBytes(request);
      if (!bytes) return reply(405, null, { allow: 'GET, POST' });
      // Only for the per-client limits; never stored or logged.
      const client = clientNetwork(request.headers.get('cf-connecting-ip'));
      return await method(bytes, client);
    } catch (error) {
      if (error instanceof ProtoError) return reply(400, null);
      if (error instanceof WebRiskError) {
        // Chromium backs off and treats the page as safe; the person browses on.
        return reply(503, null, { 'retry-after': error.status === 429 ? '600' : '60' });
      }
      throw error;
    }
  };
}
