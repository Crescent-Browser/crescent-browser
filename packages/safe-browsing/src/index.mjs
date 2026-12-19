// Copyright 2026 Crescent Authors. MIT License.
// The Worker: wires the proxy (proxy.mjs) to Web Risk, this location's cache, the global ledger
// and the per-client limit. Nothing about a request is logged or stored besides the shared,
// per-prefix answers.
import { DurableObject } from 'cloudflare:workers';
import { LedgerCore } from './ledger.mjs';
import { createProxy } from './proxy.mjs';
import { USAGE_PATH, answerUsage } from './usage.mjs';
import { createWebRisk } from './webrisk.mjs';

const CACHE_ORIGIN = 'https://safe-browsing-cache.invalid/';

export class SafeBrowsingLedger extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    this.core = new LedgerCore({ storage: ctx.storage, budget: Number(env.DAILY_HASH_SEARCH_BUDGET) });
  }

  lookup(key) { return this.core.lookup(key); }

  async store(key, text, until) {
    await this.core.store(key, text, until);
    if (!(await this.ctx.storage.getAlarm())) await this.ctx.storage.setAlarm(Date.now() + 60 * 60 * 1000);
  }

  reserve(count) { return this.core.reserve(count); }

  usage() { return this.core.usage(); }

  async alarm() {
    await this.ctx.storage.setAlarm(await this.core.sweep());
  }
}

function locationCache(prefix) {
  const request = (key) => new Request(`${CACHE_ORIGIN}${prefix}/${key}`);
  return {
    async get(key) {
      const response = await caches.default.match(request(key));
      return response ? response.text() : undefined;
    },
    async put(key, text, seconds) {
      if (!(seconds > 0)) return;
      await caches.default.put(request(key), new Response(text, {
        headers: { 'cache-control': `max-age=${Math.floor(seconds)}`, 'content-type': 'application/json' },
      }));
    },
  };
}

export default {
  async fetch(request, env) {
    const ledger = env.LEDGER.get(env.LEDGER.idFromName('global'));
    if (new URL(request.url).pathname === USAGE_PATH) {
      return answerUsage(request, { key: env.USAGE_KEY, usage: () => ledger.usage() });
    }
    const handle = createProxy({
      webRisk: createWebRisk({ apiKey: env.WEB_RISK_API_KEY }),
      diffCache: locationCache('diff'),
      hashCache: locationCache('hash'),
      ledger: {
        lookup: (key) => ledger.lookup(key),
        store: (key, text, until) => ledger.store(key, text, until),
        reserve: (count) => ledger.reserve(count),
      },
      limiter: { limit: async (key) => (await env.HASH_LOOKUPS.limit({ key })).success },
    });
    return handle(request);
  },
};
