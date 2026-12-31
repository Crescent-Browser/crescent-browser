// Copyright 2026 Crescent Authors. MIT License.
// The name a client's count is stored under in the ledger: a hash keyed with the Worker's secret,
// another one each day. Without the secret it can't be turned back into an address (there are few
// enough IPv4 addresses to try them all against a plain hash), and two days can't be put together.
import { createHmac } from 'node:crypto';

export function clientKey(secret) {
  if (typeof secret !== 'string' || !secret) throw new Error('no secret for the client counts');
  return (day, client) => createHmac('sha256', secret).update(`safe-browsing-client:${day}:${client}`).digest('base64url').slice(0, 22);
}
