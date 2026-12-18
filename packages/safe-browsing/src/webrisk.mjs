// Copyright 2026 Crescent Authors. MIT License.
// Google Cloud Web Risk, Update API (https://cloud.google.com/web-risk/docs/update-api):
// threatLists.computeDiff (free) keeps the hash-prefix lists current; hashes.search (billed per
// call) confirms a prefix that matched one. Times come back as epoch milliseconds.
import { Buffer } from 'node:buffer';

export const WEB_RISK_ORIGIN = 'https://webrisk.googleapis.com';
export const WebRiskType = Object.freeze({
  MALWARE: 'MALWARE',
  SOCIAL_ENGINEERING: 'SOCIAL_ENGINEERING',
  UNWANTED_SOFTWARE: 'UNWANTED_SOFTWARE',
});

export class WebRiskError extends Error {
  constructor(status, message) {
    super(message);
    this.status = status;
  }
}

const bytes = (base64) => new Uint8Array(Buffer.from(base64 ?? '', 'base64'));
const webSafe = (data) => Buffer.from(data).toString('base64url');

function time(value) {
  if (value === undefined || value === null || value === '') return undefined;
  const ms = Date.parse(value);
  if (!Number.isFinite(ms)) throw new WebRiskError(502, 'bad timestamp from Web Risk');
  return ms;
}

function rice(value) {
  if (!value) return undefined;
  const firstValue = Number(value.firstValue ?? 0);
  if (!Number.isSafeInteger(firstValue)) throw new WebRiskError(502, 'bad Rice encoding from Web Risk');
  return {
    firstValue,
    riceParameter: value.riceParameter ?? 0,
    entryCount: value.entryCount ?? 0,
    encodedData: bytes(value.encodedData),
  };
}

// A computeDiff answer in plain values: { reset, additions, removals, newVersionToken, checksum,
// recommendedNextDiff }. `additions` and `removals` are lists of v4 entry sets (see v4.mjs).
export function parseDiff(json) {
  if (!json || (json.responseType !== 'DIFF' && json.responseType !== 'RESET')) {
    throw new WebRiskError(502, 'unexpected computeDiff answer');
  }
  const additions = [];
  for (const raw of json.additions?.rawHashes ?? []) {
    const prefixSize = raw.prefixSize ?? 4;
    const hashes = bytes(raw.rawHashes);
    if (prefixSize < 4 || prefixSize > 32 || hashes.length % prefixSize) {
      throw new WebRiskError(502, 'bad raw hashes from Web Risk');
    }
    if (hashes.length) additions.push({ rawHashes: { prefixSize, hashes } });
  }
  const riceHashes = rice(json.additions?.riceHashes);
  if (riceHashes) additions.push({ riceHashes });
  const removals = [];
  const indices = json.removals?.rawIndices?.indices ?? [];
  if (indices.length) removals.push({ rawIndices: indices.map(Number) });
  const riceIndices = rice(json.removals?.riceIndices);
  if (riceIndices) removals.push({ riceIndices });
  return {
    reset: json.responseType === 'RESET',
    additions,
    removals,
    newVersionToken: bytes(json.newVersionToken),
    checksum: json.checksum?.sha256 ? bytes(json.checksum.sha256) : undefined,
    recommendedNextDiff: time(json.recommendedNextDiff),
  };
}

// A hashes.search answer: { threats: [{ types, hash, expires }], negativeExpires }.
export function parseSearch(json) {
  const threats = (json?.threats ?? []).map((threat) => {
    const hash = bytes(threat.hash);
    if (hash.length !== 32 || !Array.isArray(threat.threatTypes) || !threat.threatTypes.length) {
      throw new WebRiskError(502, 'bad threat hash from Web Risk');
    }
    return { types: threat.threatTypes, hash, expires: time(threat.expireTime) ?? 0 };
  });
  return { threats, negativeExpires: time(json?.negativeExpireTime) ?? 0 };
}

export function createWebRisk({ apiKey, fetch: fetcher = globalThis.fetch, origin = WEB_RISK_ORIGIN }) {
  if (typeof apiKey !== 'string' || !apiKey) throw new Error('Web Risk needs an API key');

  async function get(path, params) {
    params.append('key', apiKey);
    let response;
    try {
      response = await fetcher(`${origin}/v1/${path}?${params}`, { headers: { accept: 'application/json' } });
    } catch {
      throw new WebRiskError(503, 'Web Risk unreachable');
    }
    if (!response.ok) {
      // The key never appears in an error: only the status goes on.
      await response.body?.cancel();
      throw new WebRiskError(response.status, `Web Risk answered ${response.status}`);
    }
    return response.json();
  }

  return {
    async computeDiff(type, versionToken) {
      const params = new URLSearchParams({ threatType: type });
      if (versionToken?.length) params.set('versionToken', webSafe(versionToken));
      // No size limits (0); RAW only, so every hash is passed on exactly as sent.
      params.set('constraints.maxDiffEntries', '0');
      params.set('constraints.maxDatabaseEntries', '0');
      params.append('constraints.supportedCompressions', 'RAW');
      return parseDiff(await get('threatLists:computeDiff', params));
    },
    async searchHashes(prefix, types) {
      const params = new URLSearchParams({ hashPrefix: webSafe(prefix) });
      for (const type of types) params.append('threatTypes', type);
      return parseSearch(await get('hashes:search', params));
    },
  };
}
