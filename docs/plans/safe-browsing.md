# Safe Browsing through Crescent's proxy

Crescent builds have no Google key, so on their own they have no Safe Browsing:
no warning for phishing or malware pages, and no check of download addresses. Google's free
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
- **Crescent's name on the warning page, and Google's list credited.** Web
  Risk's terms (Google Cloud service terms, Web Risk: attribution and advisory
  notice) allow a warning only with attribution and a conspicuous notice that
  the protection can't be guaranteed. The warning page says "This warning is
  based on Google's list of unsafe sites, which can't be guaranteed to be
  complete or error-free", and its details carry Google's advisory wording.
  The same terms ask for lists no older than their expiry (30 minutes if none
  is given); Chromium asks the proxy for updates on that schedule.
- **No Google contact from the browser** for Safe Browsing: no key, no download
  or password-reuse checks, no phishing-classifier requests, no reports. Google
  sees only the proxy, and only 4-byte hash prefixes.

## Steps to go live

Both proxies are deployed (2026-12-19). Which one a build uses follows from the
build (`DefaultSafeBrowsingProxy`): releases, which are official builds, use
production; every other build uses dev. Each proxy has its own count and daily
budget, so development never shows up in production's numbers. Owner steps are
marked.

1. **(Owner)** In the Google Cloud project that holds the startup credits:
   enable the Web Risk API; check in Billing > Credits that Web Risk is covered
   and note when the credits end; create one API key restricted to the Web Risk
   API, used by both the dev and the production Worker (owner decision,
   2026-12-18); add a budget alert on the project. Done: Web Risk enabled and
   the key made, 2026-12-18.
2. **(Owner)** Optionally lower the project's `SearchHashes requests per minute`
   quota (default 6,000) as a second ceiling next to the proxy's daily budget.
3. Set the secret and deploy the dev Worker
   (`npx wrangler secret put WEB_RISK_API_KEY --env dev`,
   `npx wrangler deploy --env dev` in `packages/safe-browsing`). Its domain is
   `safebrowsing-dev.crescentbrowser.com`. Done, 2026-12-19.
4. Deploy production the same way, without `--env dev`. Done, 2026-12-19.
5. Use a development build daily for one to two weeks (from 2026-12-19) to
   measure billed calls per active person: `node usage.mjs dev` in
   `packages/safe-browsing` reads the ledger's daily counts. Automated runs keep
   Safe Browsing off (`tools/chromium-test-process.mjs`), so they don't count.
6. Releases use production from the first one built with this (owner decision,
   2026-12-19: without waiting for step 5). Until step 5 gives a number, its
   budget of 1,000 billed calls a day is the limit on the cost; put the number
   in the table below and set the budget from it.

## Cost

Only `hashes.search` is billed: $50 per 1,000 calls at list price, with volume
pricing through Google's sales team. List updates are free. A call happens when
an address matches a 4-byte prefix in the lists on the computer and no cache
has a current answer. The proxy shares answers across everyone until Web
Risk's expiry (see the package README), so a popular page costs about one call
an hour whoever visits it. What is not shared is the long tail: addresses only
one person visits, whose prefix happens to be on a list.

Rough model, to be replaced by step 5's measurement: a person checks about 300
addresses a day (pages, frames, redirects, downloads), each about 6 hash
expressions; a list of N prefixes matches an expression with chance N / 2³².

**The real lists are larger than first assumed** (read through the proxy from
Web Risk, 2026-12-18): malware 283,563 prefixes, phishing 3,920,555, unwanted
software 24,450, so N is about 4.2 million in all. That is about four times the
earlier model's upper row.

| Lists (N prefixes) | Matches per person per day | Billed per person per month, unshared | With the browser's and the proxy's caches (rough) |
| --- | --- | --- | --- |
| 4,230,000 (measured) | 1.8 | $2.66 | about $0.45 to $0.90 |

The cached range assumes the browser's own cache removes about two thirds of
the repeats and the proxy's shared answers about half of the rest; only step 5
can say.

| Active people | At $0.45 | At $0.90 | At $2.66 (ceiling of the model) |
| --- | --- | --- | --- |
| 1,000 | $450 a month | $900 | $2,660 |
| 10,000 | $4,500 | $9,000 | $26,600 |
| 100,000 | $45,000 | $90,000 | $266,000 |

The proxy's daily budget (1,000 calls, $50 a day, about $1,500 a month) caps
the bill; past it, lookups that would be billed are refused until the next UTC
day and pages are treated as safe meanwhile. It has to grow with the number of
people. One client gets a twentieth of it a day and all of them a quarter of it
an hour, so that nobody can switch the protection off for everyone (the table
in the package README).

**Pricing.** No change to Crescent's prices now. Protection stays free for
everyone: a browser that warns about phishing only for paying people would put
the others at risk, and the credits pay for the first period. But at list price
the cost grows with people, not with revenue: at $0.45 to $0.90 per active
person a month it is a large share of a $1.99 plan, and it is paid for people
who pay nothing. So list price does not scale: before more than a few thousand
people use it, measure the real number (step 5) and either ask Google for a
Safe Browsing agreement (free; the startup program's contact is the way in) or
negotiate Web Risk volume pricing. The credits cover the test period.

**Hosting.** A browser's first list download is about 17 MB (the phishing list
is most of it); later updates are small. Cloudflare doesn't charge for the
bytes, but building that answer took 35 to 50 ms on the reference Mac with the
lists cached (16.9 MB), above the Workers Free plan's 10 ms of CPU time per
request, so the Worker needs the Workers Paid plan.

## Not done

- Google's download checks: not available to Crescent.
- Enhanced protection and real-time lookups: they send full addresses to
  Google, so they stay off.
- The extension blocklist (Chromium's `ChromeExtMalware` list): Web Risk has no
  such list; it stays empty.
