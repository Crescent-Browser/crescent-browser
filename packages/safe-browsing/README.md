# Crescent Safe Browsing proxy

A Cloudflare Worker that gives Crescent Safe Browsing's threat lists from
[Google Cloud Web Risk](https://cloud.google.com/web-risk/docs/update-api), in
the v4 protocol Chromium already speaks. Crescent points Safe Browsing's list
updates and hash lookups here (`crescent/safe_browsing_availability.h`); the
browser carries no Google key.

| Chromium asks | The proxy does |
| --- | --- |
| `GET /v4/threatListUpdates:fetch?$req=…` | One `threatLists.computeDiff` per list it serves (free), answered as a v4 `FetchThreatListUpdatesResponse`. |
| `GET /v4/fullHashes:find?$req=…` | `hashes.search` (billed) for each prefix no cache answers, answered as a v4 `FindFullHashesResponse`. |

`POST` with the message as the body works too. Anything else is 404.

## Lists

Web Risk has three lists. Chromium's URL lists map onto them:

| Chromium list (v4 threat type) | Web Risk list |
| --- | --- |
| Malware (`MALWARE_THREAT`) | `MALWARE` |
| Binary malware, for download addresses (`MALICIOUS_BINARY`) | `MALWARE` |
| Phishing (`SOCIAL_ENGINEERING_PUBLIC`, `SOCIAL_ENGINEERING`) | `SOCIAL_ENGINEERING` |
| Unwanted software (`UNWANTED_SOFTWARE`) | `UNWANTED_SOFTWARE` |

Every other list Chromium asks for (billing, allowlists, extensions, subresource
filter, suspicious sites) is answered as a full update with no entries, under
the fixed state `~crescent-empty-list`, so its store is valid and matches
nothing. Lists come uncompressed (`RAW`): Web Risk's hashes go to the browser
exactly as sent, with Web Risk's checksum.

## Cost and caching

Only `hashes.search` costs money ($50 per 1,000 calls at list price). It runs
when a page's address matches a 4-byte prefix in the browser's local list and
no cache has a current answer:

1. the browser's own cache (Chromium, by the durations the proxy passes on);
2. this location's cache (Cloudflare Cache API), kept apart for dev and
   production, which share a domain;
3. the global ledger (`SafeBrowsingLedger`, one Durable Object).

An answer is shared by every browser until Web Risk's expiry for it: the found
hashes' `expireTime` (typically minutes) and the prefix's `negativeExpireTime`
(typically an hour). So a prefix costs at most about one call per expiry period,
however many people visit the page. Requests for a prefix whose lookup is
still on its way wait for that answer rather than starting another; a browser
often asks about the same prefix several times at once while a page loads. List diffs are cached per list and version
until Web Risk's `recommendedNextDiff`, which also keeps the project under Web
Risk's 600 `computeDiff` requests a minute.

The ledger also counts billed calls per UTC day against
`DAILY_HASH_SEARCH_BUDGET` (1,000 in production, at most $50 a day; 100 for
dev). Past it, lookups are refused with 503: Chromium backs off and treats the
page as safe meanwhile, so browsing goes on unprotected rather than stopping.
Web Risk's own errors are answered the same way.

So the budget is everyone's protection, and nobody may spend it for the others
(`limits` in `src/ledger.mjs`; production's numbers):

| Limit | Production | Why |
| --- | --- | --- |
| One client, a day | 50 billed lookups | A person needs a few a day |
| One client, once half the day's budget is gone | 10 | What is left goes to people with their first lookups |
| Everyone, an hour | 250 | A flood takes protection away for an hour at most, not until midnight UTC |
| One client, requests a minute (`HASH_LOOKUPS`) | 60 | Checked before the ledger, which is one object for everyone. Approximate: Cloudflare counts per location, and a burst over many connections gets past it |

A client is an IPv4 address, or the /56 an IPv6 address is in. Somebody with a
hundred networks and several hours can still use up a day; raise the budget
then, or block them at Cloudflare. `usage.mjs` shows the count.

## Privacy

- Google sees the proxy's requests, never a person's address, and gets only
  hash prefixes, as with Google's own Safe Browsing.
- The proxy reads the client address only for the limits above, and never logs
  or stores it. How many billed lookups a client made today is stored in the
  ledger under a hash of the address and the day, keyed with the Worker's secret
  (`src/client-key.mjs`), and deleted within about an hour of the day's end
  (UTC). Nothing says what was looked up. It has to be stored: Cloudflare drops
  the ledger's memory after ten idle seconds, and a limit kept there with it.
- The proxy logs nothing (`observability` is off). Besides those counts it
  stores only the shared, per-prefix answers, which name no person, and the
  number of billed calls per day and in the current hour.
- The Web Risk key is a Worker secret and never appears in an answer or error.

## Deploy

Two Workers, each with its own ledger, so their counts and budgets never mix:
production (`safebrowsing.crescentbrowser.com`, what releases use) and dev
(`safebrowsing-dev.crescentbrowser.com`, what every other build uses). Both are
deployed; see [docs/plans/safe-browsing.md](../../docs/plans/safe-browsing.md).
Leave out `--env dev` for production.

```sh
npx wrangler secret put WEB_RISK_API_KEY --env dev   # a key limited to the Web Risk API
npx wrangler secret put USAGE_KEY --env dev          # optional: 32 or more random characters
npx wrangler deploy --env dev
```

## What it costs

`GET /usage` gives the billed calls of each of the last five weeks' days to
whoever sends the Worker's `USAGE_KEY`, and 404 to anyone else:

```sh
SAFE_BROWSING_USAGE_KEY="$(cat <key file>)" node usage.mjs dev          # or production
```

## Tests

`npm test` here (or the repository's `npm test`) runs `test/proxy.test.mjs`
with a made-up Web Risk. `tools/chromium-safe-browsing-proxy-qa.mjs` runs the
proxy on this computer against a Crescent build: the browser must fetch its
lists from it, show the warning for a listed page, block a download from a
listed address (opened as a page, or by a link with the download attribute),
save the one beside it, and send nothing to Google's Safe Browsing hosts.
