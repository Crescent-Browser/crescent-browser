// Copyright 2026 Crescent Authors. MIT License.
// The proxy's global memory, kept in one Durable Object:
// - hashes.search answers, shared by every location until Web Risk's expiry for them;
// - today's count of billed hashes.search calls (UTC day), against a daily budget. Past it,
//   lookups are refused until the next day and Chromium treats pages as safe meanwhile. The
//   counts are kept for five weeks, to see what the proxy costs (usage.mjs).
// `storage` is the Durable Object storage API (get, put, delete, list); its input gates keep each
// call's reads and writes together.

const DAY_MS = 24 * 60 * 60 * 1000;
const SWEEP_MS = 60 * 60 * 1000;
const KEEP_COUNTS_DAYS = 35;

export class LedgerCore {
  constructor({ storage, budget, now = Date.now }) {
    if (!Number.isSafeInteger(budget) || budget < 0) throw new Error('bad daily budget');
    this.storage = storage;
    this.budget = budget;
    this.now = now;
  }

  #day(at = this.now()) {
    return new Date(at).toISOString().slice(0, 10);
  }

  async lookup(key) {
    const entry = await this.storage.get(`h:${key}`);
    if (!entry || entry.until <= this.now()) return undefined;
    return entry.text;
  }

  async store(key, text, until) {
    if (typeof key !== 'string' || typeof text !== 'string' || !Number.isFinite(until)) throw new TypeError('bad entry');
    if (until <= this.now()) return;
    await this.storage.put(`h:${key}`, { text, until });
  }

  // Takes `count` calls from today's budget, all or none.
  async reserve(count) {
    if (!Number.isSafeInteger(count) || count < 1) throw new TypeError('bad count');
    const key = `b:${this.#day()}`;
    const used = (await this.storage.get(key)) ?? 0;
    if (used + count > this.budget) return false;
    await this.storage.put(key, used + count);
    return true;
  }

  async usedToday() {
    return (await this.storage.get(`b:${this.#day()}`)) ?? 0;
  }

  // Billed calls by UTC day, oldest first; days without any are left out.
  async usage() {
    const counts = [...await this.storage.list({ prefix: 'b:' })].map(([key, used]) => [key.slice(2), used]);
    return { budget: this.budget, days: Object.fromEntries(counts.sort(([a], [b]) => (a < b ? -1 : 1))) };
  }

  // Drops expired answers and old counts. Returns when to sweep next.
  async sweep() {
    const at = this.now();
    const stale = [];
    for (const [key, entry] of await this.storage.list({ prefix: 'h:' })) {
      if (entry.until <= at) stale.push(key);
    }
    const oldest = this.#day(at - KEEP_COUNTS_DAYS * DAY_MS);
    for (const key of (await this.storage.list({ prefix: 'b:' })).keys()) {
      if (key.slice(2) < oldest) stale.push(key);
    }
    for (let i = 0; i < stale.length; i += 128) await this.storage.delete(stale.slice(i, i + 128));
    return at + SWEEP_MS;
  }
}
