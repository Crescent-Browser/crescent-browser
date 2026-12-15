// Copyright 2026 Crescent Authors. MIT License.
import { Buffer } from 'node:buffer';
import { unb64 } from '../../protocol/src/b64.mjs';
import { ID22 } from '../../protocol/src/ids.mjs';
import { CLOCK_SKEW_MS, ERRORS, signResponse, verifyRequest } from '../../protocol/src/transport.mjs';

export const fail = (error) => ({ ok: false, error });
const privateHeaders = { 'Cache-Control': 'no-store' };
export const unsigned = (status, error) => Response.json({ error }, { status, headers: privateHeaders });
// The answer of a move-scoped route (vault.mjs, #moveScoped): unsigned, because the hosting that would sign it may be
// retired. What it carries verifies by itself: a host.transfer receipt or a signed host.refusal.
export function answered(answer) {
  const { ok, ...json } = answer;
  return Response.json(json, { status: ok ? 200 : (ERRORS[answer.error]?.status ?? 400), headers: privateHeaders });
}

export function route(url) {
  const match = /^\/v2\/vaults\/([A-Za-z0-9_-]{22})(\/v2\/[A-Za-z0-9/_-]+)$/.exec(url.pathname);
  return match && { vault: match[1], path: match[2] };
}

export function proofHeaders(request, url, now) {
  const { headers } = request;
  const device = headers.get('Crescent-Device');
  const nonce = headers.get('Crescent-Nonce');
  const signature = headers.get('Crescent-Signature');
  const stamp = headers.get('Crescent-Timestamp') ?? '';
  const timestamp = Number(stamp);
  if (!ID22.test(device ?? '') || headers.get('Crescent-Protocol') !== '2' ||
      !/^\d{1,16}$/.test(stamp) || !Number.isSafeInteger(timestamp) ||
      Math.abs(timestamp - now) > CLOCK_SKEW_MS || signature?.length !== 88) return null;
  try {
    unb64(nonce, { exact: 16 });
  } catch {
    return null;
  }
  // Keep the entire scoped path and query in the proof, including the vault identifier.
  return { method: request.method, path: url.pathname + url.search, timestamp, nonce, device, signature };
}

// A transfer that arrived in the normal signature window can finish over a slow link.
export const MAX_TRANSFER_MS = 15 * 60 * 1000;

// A hosting that replaced a retired one (vault.mjs) refuses every request signed for the retired one. A signer whose clock
// the Hub accepts signs a request before the retirement with a timestamp at most RETIRED_SIGNATURE_MS after it, so the
// new hosting refuses every timestamp up to then. It also starts no sooner than RETIREMENT_WINDOW_MS after the
// retirement, the longest a request nonce is kept: by then no request the retired hosting signed passes the timestamp
// check, and none it accepted is still reading its body.
export const RETIRED_SIGNATURE_MS = CLOCK_SKEW_MS;
export const RETIREMENT_WINDOW_MS = 2 * CLOCK_SKEW_MS + MAX_TRANSFER_MS;
export function acceptsCompletedBody(proof, arrived, completed, transfer) {
  return Math.abs(proof.timestamp - arrived) <= CLOCK_SKEW_MS &&
    (transfer ? completed >= arrived && completed - arrived <= MAX_TRANSFER_MS :
      Math.abs(proof.timestamp - completed) <= CLOCK_SKEW_MS);
}

export function authenticate(store, proof, body, publicKey, now, transfer = false) {
  if (!verifyRequest(publicKey, { ...proof, body }, proof.signature)) return false;
  // Remember a nonce for the whole window even if a signer changes the timestamp.
  const { device, nonce } = proof;
  store.query('DELETE FROM request_nonce WHERE expires < ?', now);
  return Boolean(store.one('INSERT OR IGNORE INTO request_nonce VALUES (?, ?, ?) RETURNING nonce',
    device, nonce, now + 2 * CLOCK_SKEW_MS + (transfer ? MAX_TRANSFER_MS : 0)));
}

export function signed(account, proof, answer, { raw, rawType = 'application/octet-stream', webSocket } = {}) {
  const status = webSocket ? 101 : answer.ok ? 200 : (ERRORS[answer.error]?.status ?? 400);
  let body = raw;
  if (body === undefined) {
    const { ok, ...json } = answer;
    body = Buffer.from(JSON.stringify(json));
  }
  return new Response(webSocket ? null : body, {
    status,
    webSocket,
    headers: {
      ...privateHeaders,
      'Content-Type': raw && !webSocket ? rawType : 'application/json',
      'Crescent-Hub-Signature': signResponse({
        privateKey: unb64(account.private_key, { exact: 32 }),
        publicKey: unb64(account.public_key, { exact: 65 }),
      }, { requestSignature: proof.signature, status, body }),
    },
  });
}

export async function readBody(request, limit, timeout = 0) {
  const size = request.headers.get('Content-Length');
  if (size !== null && (!/^\d+$/.test(size) || Number(size) > limit)) return null;
  if (!request.body) return Buffer.alloc(0);
  // Enforce the limit for chunked bodies too, before allocating the final buffer.
  const reader = request.body.getReader();
  let expired = false;
  const timer = timeout && setTimeout(() => {
    expired = true;
    reader.cancel().catch(() => {});
  }, timeout);
  const parts = [];
  let received = 0;
  try {
    for (;;) {
      const { done, value } = await reader.read();
      if (expired) throw new Error('request body timeout');
      if (done) break;
      received += value.byteLength;
      if (received > limit) {
        await reader.cancel();
        return null;
      }
      parts.push(value);
    }
    return Buffer.concat(parts, received);
  } finally {
    if (timer) clearTimeout(timer);
    reader.releaseLock();
  }
}
