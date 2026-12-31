// Copyright 2026 Crescent Authors. MIT License.
// The Worker: wires the proxy (proxy.mjs) to Web Risk, this location's cache, the global ledger
// and the per-client limits. Nothing about a request is logged or stored besides the shared,
// per-prefix answers and how many lookups a client made today, under a keyed hash (clientKey).
import { DurableObject } from 'cloudflare:workers';
import { locationCache } from './cache.mjs';
import { clientKey } from './client-key.mjs';
import { LedgerCore } from './ledger.mjs';
import { createProxy } from './proxy.mjs';
import { USAGE_PATH, answerUsage } from './usage.mjs';
import { createWebRisk } from './webrisk.mjs';

export class SafeBrowsingLedger extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    this.core = new LedgerCore({ storage: ctx.storage, budget: Number(env.DAILY_HASH_SEARCH_BUDGET), clientKey: clientKey(env.WEB_RISK_API_KEY) });
  }

  lookup(key) { return this.core.lookup(key); }

  async store(key, text, until) {
    await this.core.store(key, text, until);
    await this.#sweepLater();
  }

  async reserve(count, client) {
    const reserved = await this.core.reserve(count, client);
    if (reserved) await this.#sweepLater();
    return reserved;
  }

  async #sweepLater() {
    if (!(await this.ctx.storage.getAlarm())) await this.ctx.storage.setAlarm(Date.now() + 60 * 60 * 1000);
  }

  usage() { return this.core.usage(); }

  async alarm() {
    await this.ctx.storage.setAlarm(await this.core.sweep());
  }
}

export default {
  async fetch(request, env) {
    const ledger = env.LEDGER.get(env.LEDGER.idFromName('global'));
    const { hostname, pathname } = new URL(request.url);
    if (pathname === USAGE_PATH) {
      return answerUsage(request, { key: env.USAGE_KEY, usage: () => ledger.usage() });
    }
    const handle = createProxy({
      webRisk: createWebRisk({ apiKey: env.WEB_RISK_API_KEY }),
      diffCache: locationCache(caches.default, hostname, 'diff'),
      hashCache: locationCache(caches.default, hostname, 'hash'),
      ledger: {
        lookup: (key) => ledger.lookup(key),
        store: (key, text, until) => ledger.store(key, text, until),
        reserve: (count, client) => ledger.reserve(count, client),
      },
      limiter: { limit: async (key) => (await env.HASH_LOOKUPS.limit({ key })).success },
    });
    return handle(request);
  },
};
