// Copyright 2026 Crescent Authors. MIT License.
// This location's cache (Cloudflare Cache API) as the text cache proxy.mjs uses. Workers on one
// domain share that cache, so every key names the proxy's own host: otherwise dev would reuse
// answers production paid for (and the other way round), and neither count would be right.
const CACHE_ORIGIN = 'https://safe-browsing-cache.invalid';

export function locationCache(cache, host, kind) {
  const request = (key) => new Request(`${CACHE_ORIGIN}/${host}/${kind}/${key}`);
  return {
    async get(key) {
      const response = await cache.match(request(key));
      return response ? response.text() : undefined;
    },
    async put(key, text, seconds) {
      if (!(seconds > 0)) return;
      await cache.put(request(key), new Response(text, {
        headers: { 'cache-control': `max-age=${Math.floor(seconds)}`, 'content-type': 'application/json' },
      }));
    },
  };
}
