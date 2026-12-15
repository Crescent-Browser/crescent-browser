// Copyright 2026 Crescent Authors. MIT License.
// Transport v2: HTTP/1.1 + JSON over any route (same network, tailnet, later Cloud). The route is never
// trusted; every request is signed by a device key, every response by the Hub's key.
import { encodeBytes } from './cjson.mjs';
import { b64, hex, unb64 } from './b64.mjs';
import { sha256, sign, verify } from './crypto.mjs';

export const SERVICE_TYPE = '_crescent-hub._tcp';
export const PROTOCOL = { min: 2, max: 2 };
export const CLOCK_SKEW_MS = 5 * 60 * 1000;

// Error codes: HTTP status and whether the client may retry the same bytes.
export const ERRORS = {
  BAD_REQUEST: { status: 400, retry: false },
  BAD_ENVELOPE: { status: 400, retry: false },
  BAD_MEMBERSHIP: { status: 400, retry: false },
  BAD_SNAPSHOT: { status: 400, retry: false },
  BAD_HOSTING_TRANSFER: { status: 400, retry: false },
  BAD_SIGNATURE: { status: 401, retry: false },
  UNAUTHORIZED: { status: 401, retry: false },
  DEVICE_REVOKED: { status: 403, retry: false },
  RECOVERY_REQUIRED: { status: 403, retry: false },
  ENTITLEMENT_INACTIVE: { status: 403, retry: false },
  DEVICE_LIMIT: { status: 403, retry: false },
  NOT_FOUND: { status: 404, retry: false },
  COMMAND_REUSED: { status: 409, retry: false },
  MOVE_IN_PROGRESS: { status: 409, retry: false },  // another Hub move is under way (SPEC 8.9)
  MOVE_CANCELLED: { status: 409, retry: false },
  NOT_READY: { status: 409, retry: false },         // the Hub cannot start a move yet (the answer carries `reason`)
  MOVING: { status: 409, retry: false },            // no sweep of unused files while a move is under way (SPEC 8.8)
  CHANGED: { status: 409, retry: false },           // a sweep report's head or since is not the vault's (8.8)
  NOT_DUE: { status: 409, retry: false },           // the last sweep of unused files was less than 6 hours ago (8.8)
  NOT_SYNCED: { status: 409, retry: false },        // the reporter has not acknowledged the head it reports (8.8)
  DEVICE_SEQ_GAP: { status: 409, retry: false },
  EPOCH_STALE: { status: 409, retry: false },
  SNAPSHOT_REQUIRED: { status: 409, retry: false },
  BLOB_MISMATCH: { status: 400, retry: false },  // a file's bytes are not the SHA-256 it was put under (SPEC 8.8)
  STALE_CURSOR: { status: 410, retry: false },
  HUB_MOVED: { status: 410, retry: false },         // this Hub handed the vault to another one (SPEC 8.9)
  TOO_LARGE: { status: 413, retry: false },
  STORAGE_FULL: { status: 507, retry: false },  // the Hub has no room for another file (8.8): the device keeps it and says so
  VERSION_UNSUPPORTED: { status: 426, retry: false },
  RATE_LIMITED: { status: 429, retry: true },
  UNAVAILABLE: { status: 503, retry: true },
};

// Picks the highest protocol version both sides speak, or fails with VERSION_UNSUPPORTED details.
export function negotiate(client, hub) {
  const version = Math.min(client.max, hub.max);
  if (version < Math.max(client.min, hub.min)) {
    return { ok: false, error: 'VERSION_UNSUPPORTED', client, hub, hint: client.max < hub.min ? 'update-app' : 'update-hub' };
  }
  return { ok: true, version };
}

// The string a device signs for one request. `path` includes the query string.
export function requestSigningBytes({ method, path, body = Buffer.alloc(0), timestamp, nonce, device }) {
  return Buffer.from(['crescent/v2/request', method.toUpperCase(), path, hex(sha256(body)), String(timestamp), nonce, device].join('\n'), 'utf8');
}
export function signRequest(key, parts) {
  return b64(sign(key.privateKey, key.publicKey, requestSigningBytes(parts)));
}
export const verifyRequest = (publicKey, parts, signature) => verify(publicKey, requestSigningBytes(parts), unb64(signature, { exact: 64 }));
export const requestHeaders = (parts, signature) => ({
  'Crescent-Protocol': '2', 'Crescent-Device': parts.device, 'Crescent-Timestamp': String(parts.timestamp), 'Crescent-Nonce': parts.nonce, 'Crescent-Signature': signature,
});

// The Hub signs what it answers, bound to the request it answers.
export function responseSigningBytes({ requestSignature, status, body = Buffer.alloc(0) }) {
  return Buffer.from(['crescent/v2/response', requestSignature, String(status), hex(sha256(body))].join('\n'), 'utf8');
}
export const signResponse = (hubKey, parts) => b64(sign(hubKey.privateKey, hubKey.publicKey, responseSigningBytes(parts)));
export const verifyResponse = (hubPublicKey, parts, signature) => verify(hubPublicKey, responseSigningBytes(parts), unb64(signature, { exact: 64 }));

// GET /v2/locate?nonce=N (SPEC 10.7): an anonymous question (nothing of the asker, only a fresh nonce) the Hub answers with the endpoints it listens on, signed by its key. A device that found an address
// by Bonjour accepts it only when that very address is among them: a relay or another Hub that merely forwards to the real Hub cannot make the Hub name it.
export const LOCATE_CONTEXT = 'crescent/v2/locate:';
export const LOCATE_NONCE = /^[A-Za-z0-9_-]{22,64}$/;
export const locateAnswer = ({ hubDevice, hubPublicKey, nonce, time, endpoints }) => ({
  v: 2, hub: { device: hubDevice, publicKey: b64(hubPublicKey) }, nonce, time, endpoints: [...new Set(endpoints)].sort(),
});
export const signLocate = (hubKey, body, nonce) => signResponse(hubKey, { requestSignature: LOCATE_CONTEXT + nonce, status: 200, body });
// '' when the answer proves `endpoint` ("ipv4:port") is one the Hub listens on; else NOT_THIS_HUB (not signed by the pinned key, another nonce, another key inside, not fresh, malformed)
// or NOT_THIS_ADDRESS (a good answer of the Hub that does not list `endpoint`).
export function checkLocateAnswer({ hubPublicKey, nonce, status, signature, body, now, endpoint }) {
  let ok = false;
  try { ok = status === 200 && !!signature && verifyResponse(hubPublicKey, { requestSignature: LOCATE_CONTEXT + nonce, status, body }, signature); } catch { ok = false; }
  if (!ok) return 'NOT_THIS_HUB';
  let answer;
  try { answer = JSON.parse(body.toString('utf8')); } catch { return 'NOT_THIS_HUB'; }
  if (answer?.hub?.publicKey !== b64(hubPublicKey) || answer.nonce !== nonce || !Array.isArray(answer.endpoints)) return 'NOT_THIS_HUB';
  if (!Number.isSafeInteger(answer.time) || Math.abs(answer.time - now) > CLOCK_SKEW_MS) return 'NOT_THIS_HUB';
  return answer.endpoints.includes(endpoint) ? '' : 'NOT_THIS_ADDRESS';
}

// Bonjour: _crescent-hub._tcp, instance name "Crescent <host>", TXT keys below (all values short ASCII).
// `vh` lets a paired phone recognise its own Hub without the service revealing the vault id.
export const bonjourHint = (vault) => hex(sha256(Buffer.from('crescent/v2/bonjour\0' + vault)).subarray(0, 8));
export const bonjourTxt = ({ vault, hubDevice }) => ({ v: '2', min: String(PROTOCOL.min), max: String(PROTOCOL.max), vh: bonjourHint(vault), h: hubDevice });
