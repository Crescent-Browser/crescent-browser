# Safe Browsing through Crescent's proxy

Crescent builds have no Google key, so Safe Browsing is off: no warning for
phishing or malware pages, and no check of download addresses. Google's free
Safe Browsing API may not be used commercially without an agreement, and its
download checks (the ones that clear a disk image from a new site without a
warning) are not offered to other browsers at all. Google Cloud Web Risk is the
same threat data, licensed for commercial use.

So: a small proxy (`packages/safe-browsing`) answers Chromium's own v4 list
protocol from Web Risk, and Crescent points Safe Browsing there
(`crescent/safe_browsing_availability.h`).

## What a person gets

- **Standard protection** in Settings > Privacy and Security > Security, on by
  default: the warning page for known phishing, malware and unwanted-software
  sites, and a blocked download when the file's address is on the malware list.
- **No Enhanced protection** (it sends full addresses to Google) and no
  "help improve security" reports. The choice is hidden, and the warning page
  doesn't offer it.
- **Downloads as #21 left them**: a disk image or installer is saved and macOS
  checks it when it is opened. Only Google's own download checks could clear a
  warning by file type, so none is shown for the type alone.
- **No Google contact from the browser** for Safe Browsing: no key, no download
  or password-reuse checks, no phishing-classifier requests, no reports. Google
  sees only the proxy, and only 4-byte hash prefixes.

## Steps to go live

The code is merged with the proxy off (`kSafeBrowsingProxyLive = false`), so
builds behave as before until these are done. Owner steps are marked.

1. **(Owner)** In the Google Cloud project that holds the startup credits:
   enable the Web Risk API; check in Billing > Credits that Web Risk is covered
   and note when the credits end; create two API keys restricted to the Web Risk
   API (dev and production); add a budget alert on the project.
2. **(Owner)** Optionally lower the project's `SearchHashes requests per minute`
   quota (default 6,000) as a second ceiling next to the proxy's daily budget.
3. Set the secret and deploy the dev Worker
   (`npx wrangler secret put WEB_RISK_API_KEY --env dev`,
   `npx wrangler deploy --env dev` in `packages/safe-browsing`). Its domain is
   `safebrowsing-dev.crescentbrowser.com`.
4. Run a QA copy with
   `--crescent-safe-browsing-proxy=https://safebrowsing-dev.crescentbrowser.com/v4`
   against Google's test pages, and use it daily for one to two weeks to
   measure billed calls per active person (the ledger's daily count).
5. Deploy production, then set `kSafeBrowsingProxyLive = true` in a pull
   request with the measured numbers.

## Cost

Only `hashes.search` is billed: $50 per 1,000 calls at list price, with volume
pricing through Google's sales team. List updates are free. A call happens when
an address matches a 4-byte prefix in the lists on the computer and no cache
has a current answer. The proxy shares answers across everyone until Web
Risk's expiry (see the package README), so a popular page costs about one call
an hour whoever visits it. What is not shared is the long tail: addresses only
one person visits, whose prefix happens to be on a list.

Rough model, to be replaced by step 4's measurement: a person checks about 300
addresses a day (pages, frames, redirects, downloads), each about 6 hash
expressions; a list of N prefixes matches an expression with chance N / 2³².

| Lists (N prefixes) | Matches per person per day | Billed per person per month, unshared | With sharing and caches (rough) |
| --- | --- | --- | --- |
| 250,000 | 0.1 | $0.16 | about $0.04 |
| 1,000,000 | 0.42 | $0.63 | about $0.15 |

| Active people | At $0.04 | At $0.15 | At $0.63 (ceiling of the model) |
| --- | --- | --- | --- |
| 1,000 | $40 a month | $150 | $630 |
| 10,000 | $400 | $1,500 | $6,300 |
| 100,000 | $4,000 | $15,000 | $63,000 |

The proxy's daily budget (1,000 calls, $50 a day, about $1,500 a month) caps
the bill; past it, lookups that would be billed are refused until the next UTC
day and pages are treated as safe meanwhile. It has to grow with the number of
people.

**Pricing.** No change to Crescent's prices now. Protection stays free for
everyone: a browser that warns about phishing only for paying people would put
the others at risk, and the credits pay for the first period. But at list price
the cost grows with people, not with revenue: at about $0.15 per active person
a month it would be comparable to what an average person brings in if one in
twenty pays for Crescent Cloud. Before the credits end, measure the real number
and either ask Google for a Safe Browsing agreement (free; the startup
program's contact is the way in) or negotiate Web Risk volume pricing.

## Not done

- Google's download checks: not available to Crescent.
- Enhanced protection and real-time lookups: they send full addresses to
  Google, so they stay off.
- The extension blocklist (Chromium's `ChromeExtMalware` list): Web Risk has no
  such list; it stays empty.
