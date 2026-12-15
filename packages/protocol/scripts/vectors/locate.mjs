// Copyright 2026 Crescent Authors. MIT License.
// Vectors for SPEC 10.7 (GET /v2/locate): one answer the Hub signed, and what a device that asks must conclude from it and from changed copies of it. The signature is ECDSA and random per signing, so
// this file is written once (scripts/generate-locate-vectors.mjs) and only checked afterwards.
import { b64, b64url } from '../../src/b64.mjs';
import { encodeBytes } from '../../src/cjson.mjs';
import { LOCATE_CONTEXT, checkLocateAnswer, locateAnswer, signLocate, signResponse } from '../../src/transport.mjs';
import { key } from './fixtures.mjs';

export function locateVectors() {
  const hub = key('desktop');
  const other = key('stranger');
  const nonce = b64url(Buffer.alloc(16, 7));
  const now = 1_800_000_000_000;
  const endpoints = ['192.168.0.10:59730', '10.0.0.4:59730'];
  const body = encodeBytes(locateAnswer({ hubDevice: hub.device, hubPublicKey: hub.publicKey, nonce, time: now, endpoints }));
  const signature = signLocate(hub, body, nonce);
  const make = (name, parts, expect) => {
    const got = checkLocateAnswer({ hubPublicKey: hub.publicKey, nonce, status: 200, signature, body, now, endpoint: '192.168.0.10:59730', ...parts });
    if (got !== expect) throw new Error(`locate vector ${name}: ${got} is not ${expect}`);
    return { name, expect, ...('body' in parts ? { bodyHex: parts.body.toString('hex') } : {}), ...('signature' in parts ? { signature: parts.signature } : {}), ...('nonce' in parts ? { nonce: parts.nonce } : {}),
      ...('now' in parts ? { now: parts.now } : {}), ...('endpoint' in parts ? { endpoint: parts.endpoint } : {}), ...('status' in parts ? { status: parts.status } : {}) };
  };
  const otherBody = encodeBytes(locateAnswer({ hubDevice: other.device, hubPublicKey: other.publicKey, nonce, time: now, endpoints }));
  const relayBody = encodeBytes(locateAnswer({ hubDevice: hub.device, hubPublicKey: hub.publicKey, nonce, time: now, endpoints: ['192.168.0.10:59730'] }));
  const cases = [
    make('the Hub lists this address', {}, ''),
    make('the other address the Hub lists', { endpoint: '10.0.0.4:59730' }, ''),
    make('a relay: genuine answer, another port', { endpoint: '192.168.0.10:59731' }, 'NOT_THIS_ADDRESS'),
    make('a relay: genuine answer, another host', { endpoint: '192.168.0.99:59730' }, 'NOT_THIS_ADDRESS'),
    make('another nonce (a replay)', { nonce: nonce.slice(0, -1) + (nonce.endsWith('A') ? 'B' : 'A') }, 'NOT_THIS_HUB'),
    make('stale: more than five minutes ago', { now: now + 5 * 60 * 1000 + 1 }, 'NOT_THIS_HUB'),
    make('stale: still fresh at the edge', { now: now + 5 * 60 * 1000 }, ''),
    make('from the future', { now: now - 5 * 60 * 1000 - 1 }, 'NOT_THIS_HUB'),
    make('another status', { status: 503 }, 'NOT_THIS_HUB'),
    make('no signature', { signature: '' }, 'NOT_THIS_HUB'),
    make('a body someone changed (another endpoint added)', { body: encodeBytes(locateAnswer({ hubDevice: hub.device, hubPublicKey: hub.publicKey, nonce, time: now, endpoints: [...endpoints, '192.168.0.99:1'] })), endpoint: '192.168.0.99:1' }, 'NOT_THIS_HUB'),
    make('another Hub signed its own answer', { body: otherBody, signature: signLocate(other, otherBody, nonce) }, 'NOT_THIS_HUB'),
    make('the pinned key inside, another key signed', { signature: signLocate(other, body, nonce) }, 'NOT_THIS_HUB'),
    make('a signature that is not one', { signature: 'AAAA' }, 'NOT_THIS_HUB'),
    make('the Hub signed these bytes as the answer to a request, not as a locate answer', { signature: signResponse(hub, { requestSignature: nonce, status: 200, body }) }, 'NOT_THIS_HUB'),
    make('a genuine answer listing only another address', { body: relayBody, signature: signLocate(hub, relayBody, nonce), endpoint: '10.0.0.4:59730' }, 'NOT_THIS_ADDRESS'),
  ];
  return { context: LOCATE_CONTEXT, hubPublicKey: b64(hub.publicKey), hubDevice: hub.device, nonce, now, bodyHex: body.toString('hex'), signature, endpoint: '192.168.0.10:59730', cases };
}
