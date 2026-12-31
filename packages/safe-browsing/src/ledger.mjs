// Copyright 2026 Crescent Authors. MIT License.
// The proxy's global memory, kept in one Durable Object:
// - hashes.search answers, shared by every location until Web Risk's expiry for them;
// - today's count of billed hashes.search calls (UTC day), against a daily budget. Past it,
//   lookups are refused until the next day and Chromium treats pages as safe meanwhile. The
//   counts are kept for five weeks, to see what the proxy costs (usage.mjs).
// So nobody may spend the day for everybody (`limits`):
// - one client gets a twentieth of the budget a day, and a hundredth once half of it is gone:
//   what is left then goes to people with their first lookups. The count is stored, because the
//   object's memory is gone after ten idle seconds, and with it the limit. It is stored under
//   `clientKey(day, client)`, which says nothing about the client (client-key.mjs), and goes with the
//   first sweep of the next day;
// - all clients together get a quarter of the budget in one hour: a flood takes protection
//   away for the rest of that hour, not of the day, and there is time to act on it.
// `storage` is the Durable Object storage API (get, put, delete, list); its input gates keep each
// call's reads and writes together. They don't hold while anything else is waited for, so nothing
// else is between the first read and the last write.

const DAY_MS = 24 * 60 * 60 * 1000;
const SWEEP_MS = 60 * 60 * 1000;
const KEEP_COUNTS_DAYS = 35;

// (The floors keep a small budget, such as the dev proxy's, usable by one person.)
export const limits = (budget) => ({
  client: Math.max(20, Math.ceil(budget / 20)),
  clientLate: Math.max(5, Math.ceil(budget / 100)),
  hour: Math.max(25, Math.ceil(budget / 4)),
});

export class LedgerCore {
  constructor({ storage, budget, clientKey, now = Date.now }) {
    if (!Number.isSafeInteger(budget) || budget < 0) throw new Error('bad daily budget');
    if (typeof clientKey !== 'function') throw new TypeError('no client key');
    this.storage = storage;
    this.clientKey = clientKey;
    this.budget = budget;
    this.limits = limits(budget);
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

  // Takes `count` calls from today's budget for `client`, all or none.
  async reserve(count, client) {
    if (!Number.isSafeInteger(count) || count < 1) throw new TypeError('bad count');
    if (typeof client !== 'string' || !client) throw new TypeError('bad client');
    const at = this.now();
    const day = this.#day(at);
    const hour = new Date(at).toISOString().slice(0, 13);
    const mine = `c:${day}:${this.clientKey(day, client)}`;
    const used = (await this.storage.get(`b:${day}`)) ?? 0;
    const spent = await this.storage.get('hour');
    const thisHour = spent?.hour === hour ? spent.used : 0;
    const own = (await this.storage.get(mine)) ?? 0;
    const share = used * 2 < this.budget ? this.limits.client : this.limits.clientLate;
    if (used + count > this.budget || thisHour + count > this.limits.hour || own + count > share) return false;
    await this.storage.put(mine, own + count);
    await this.storage.put(`b:${day}`, used + count);
    await this.storage.put('hour', { hour, used: thisHour + count });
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

  // Drops expired answers, old counts and what clients used on the days before. Returns when to sweep next.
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
    const today = this.#day(at);
    for (const key of (await this.storage.list({ prefix: 'c:' })).keys()) {
      if (key.slice(2, 12) !== today) stale.push(key);
    }
    for (let i = 0; i < stale.length; i += 128) await this.storage.delete(stale.slice(i, i + 128));
    return at + SWEEP_MS;
  }
}
