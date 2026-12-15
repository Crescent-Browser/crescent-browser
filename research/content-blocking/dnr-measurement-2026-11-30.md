# declarativeNetRequest before desktop blocking: measurements (2026-11-30)

Steps 1 and 2 of D7 in `docs/plans/content-blocking-desktop.md`, and the check of Chromium's own subresource filter. Measurement
only: no product code was written, nothing was built, and the extensions used here are test fixtures, uBlock Origin Lite and a
research converter. Statements marked **(source)** come from reading the Chromium 160.0.8171.0 tree with Crescent's patches and
were not observed at run time.

## In short

- `declarativeNetRequest` works on this build. uBlock Origin Lite stopped 16 of 16 real ad and tracker requests.
- A **Web Store install works**. A CRX downloaded from a web page is refused; a CRX dragged onto `chrome://extensions` installs
  with Developer mode on.
- Each extension is guaranteed **30,000** static rules; above that all share **300,000** per Profile, first come, first kept.
  A built-in set of 30,000 was never affected. A built-in set of 150,000 **lost its ads and trackers rulesets** next to a large
  blocker (when the blocker was there first, or took the room while ours was off), with at most a general warning.
- The shared lists need about **14,900** rules when converted with merging (110,300 without). The merged set takes nothing from a
  person's blockers, adds about 8 MiB and loads in 3 ms.
- **Recommended trim: none of the network rules; merge, and hold the built-in total at or below 30,000** (a build check).
- For step 3: Chromium 160 does **not** index a component extension's static rulesets (source).
- Chromium's subresource filter **downloads Google's list (9.74.0) by itself** within about a minute of a first start, over plain
  HTTP.

## What was measured, and on what

| | |
|---|---|
| Browser | The official test build kept in `build/baselines/160.0.8171.0-official`: `com.crescentbrowser.macos.dev`, version 160.0.8171.0 (arm64, official, not a component build), made 2026-11-27 from `main` at `586840d`; run in place, unchanged |
| Computer | Mac18,5, 12 cores, 16 GiB, macOS 27.0.1. **Other work was running on it** (see "Limits of the timing figures") |
| Profiles | A new synthetic Profile per run in a scratch folder, download folder in scratch, `--use-mock-keychain`, no account, no proxy; the language `en-US` and a UTC clock |
| Network | `--host-resolver-rules` failed every name except the loopback test hosts and the hosts listed under "Network" |
| uBlock Origin Lite | `uBOLite_2026.1127.1828.chromium.zip` from the project's releases (github.com/uBlockOrigin/uBOL-home), SHA-256 `bb9a7ef1babbd981259ef59bd12015462edc32161e6caf05b3c35b42a33108ff`, equal to the release's published digest. The Web Store's version that day was 2026.1124.1811 |
| Mode | Headless (`--headless=new`) except the Web Store install, which ran the real window kept invisible and never brought to the front |

## Step 1. Does declarativeNetRequest block, and how can an extension be installed?

### It blocks

A fixture extension with one rule of each kind: **15 of 15 cases behaved as expected**, judged by the loopback server's request
log and Chromium's own error (`ERR_BLOCKED_BY_CLIENT`). Covered: static, dynamic and session rules; `urlFilter` and
`regexFilter`; resource types; `domainType`; `initiatorDomains`; an `allow` rule over a block; two control requests. Without the
extension every one of those requests reached the server.

uBlock Origin Lite, unpacked, with its defaults (6 rulesets: ublock-filters, easylist, easyprivacy, pgl, ublock-badware,
urlhaus-full; 19,089 static rules, 182 dynamic, 767 session):

| 16 real ad and tracker addresses, all resolved to loopback | |
|---|---|
| Refused with `ERR_BLOCKED_BY_CLIENT` | 9 |
| Redirected to uBlock Origin Lite's own stand-in script | 7 |
| Reached the server | **0** (without the extension: 13; the other 3 failed TLS there, because those names are HSTS-preloaded) |
| 4 control requests | all reached the server, with and without |

The same through CDP `Extensions.loadUnpacked` and through `--load-extension` (with the `DisableLoadExtensionCommandLineSwitch`
feature turned off). Element hiding was not tested.

### Installing it

The self-signed CRX was packed from the release with a throwaway key (deleted afterwards). The store-signed CRX is the Web
Store's own file, downloaded once and served from loopback. Quoted text is what the browser showed. Link clicks and the download
page's buttons were synthetic mouse events through DevTools; a "drag" was delivered inside the test browser to its own page by
`drive.m` (not dragged from Finder), which also pressed the prompts' buttons.

| Route | Self-signed CRX | Web Store's signed CRX |
|---|---|---|
| Click a link to it on an `http://` page | Held: "Crescent blocked this download because you turned Safe Browsing off and the file can't be verified". "Download insecure file", then "Download unverified file", then **refused**: "Package is invalid: 'CRX_REQUIRED_PROOF_MISSING'." | Same two holds, then **refused**: "Extensions and apps cannot be added from this website" (OK, Learn more) |
| Same link from a trustworthy origin (`http://127.0.0.1`) | Held once ("Download unverified file"), same refusal | Held once, same refusal |
| Drag onto `chrome://extensions`, Developer mode **off** (the default) | Treated as a download: **refused**, "Package is invalid: 'CRX_REQUIRED_PROOF_MISSING'." | **Refused**: "Extensions and apps cannot be added from this website" |
| Drag onto `chrome://extensions`, Developer mode **on** | **Installs.** 'Add "uBlock Origin Lite"?' / "It can:" / "Read and change all your data on all websites" / Cancel, Add extension; then "uBlock Origin Lite has been added to Crescent". Blocks; still there after a restart | **Installs** the same way, listed as from the store. Blocks; survives a restart |
| Unpacked folder dragged there (Developer mode on) | **Installs** without a prompt; blocks; survives a restart | |
| `<user data>/External Extensions/<id>.json` naming the CRX | Installed **disabled**, no prompt seen; enabled from `chrome://extensions` (the call its switch makes); blocks; survives a restart | not tried |

The first hold's words are wrong for Crescent: the person did not turn Safe Browsing off, the build has no key for it
(`chromium/crescent/safe_browsing_availability.h`). It was seen on these CRX downloads (other held files were not tried) and is
worth fixing separately.

A Developer mode value written into a new Profile's `Preferences` before first launch was not kept (it looks like a protected
preference); setting it from the page, with the call its switch makes, works.

### Chrome Web Store: it works

On the item page (`hl=en-US`), signed in to nothing:

- The page shows "Switch to Chrome to install extensions and themes" with an "Install Chrome" button; "Add to Chrome" is enabled.
- Click: 'Add "uBlock Origin Lite"?' / "It can:" / "Read and change all your data on all websites". "Add extension": "uBlock Origin
  Lite has been added to Crescent" / "Manage your extensions by clicking Extensions in the Window menu."
- Result: enabled, from the store, 2026.1124.1811, signed content metadata present; it blocked 3 of 3 test ads, and still did after
  a restart with every outside host closed. The page's button became "Remove from Chrome".
- **A refusal that shows nothing:** with `lh3.googleusercontent.com` (the item's icon) unreachable, the store's call
  `webstorePrivate.beginInstallWithManifest3` answers `icon_error` ("Image decode failed"), no prompt appears and the page does not
  change. A person behind a filter that blocks that host would see a dead button.

## Step 2. The pool of static rules

### Limits as observed

| Limit | Observed |
|---|---|
| Guaranteed static rules per extension | 30,000 (`GUARANTEED_MINIMUM_STATIC_RULES`) |
| One extension alone | 330,000 enabled (30,000 + the 300,000 pool); rule 330,001 refused: "The set of enabled rulesets exceeds the rule count limit." |
| Enabled static rulesets per extension | 50 of at most 100 declared; the 51st: "The number of enabled static rulesets exceeds the enabled ruleset count limit." |
| Manifest enables 420,000 (200,000 + 200,000 + 20,000) | Rulesets load in manifest order; one that does not fit is skipped whole: 1st and 3rd load (220,000). `chrome://extensions`: "The extension failed to load properly. It might not be able to intercept network requests." |
| One ruleset of 330,001 | Installs with **no rules and no warning** |
| Dynamic rules | 30,000 safe ("Dynamic rule count exceeded." at 30,001); 5,000 unsafe ("Dynamic unsafe rule count exceeded."); 1,000 regex ("Dynamic rule count for regex rules exceeded."). Kept over a restart; they do not use the static pool. Adding 30,000 took about 0.1 s |
| Session rules | 5,000, safe or unsafe ("Session rule count exceeded.") |
| Regular expressions too big for Chromium (over 2 KB compiled) | Silently left out of a static ruleset |

How the pool is shared (observed, and the code agrees): an extension's rules above 30,000 are taken from one pool of 300,000 per
Profile and the amount is **remembered across restarts**. It is released when the person turns the extension off, when the
extension turns rulesets off, or (source) when it is removed. Nobody else gets it back by itself: an extension that went short
takes more only when it asks again or is loaded again.

### A person's blocker next to a built-in ruleset

The built-in is stood in for by an extension added like any other (this build cannot add a component extension): three
rulesets, ads / trackers / cookies, of 14,000 / 13,000 / 3,000 (**30,000**) or 70,000 / 70,000 / 10,000 (**150,000**). "uBOL" is uBlock
Origin Lite; "heavy" is a synthetic blocker of 34 rulesets of 10,000 rules, 8 on at install. Each state was checked through the API
and by whether each ruleset's own marker address was blocked; the two always agreed.

| Scenario | Built-in 30,000 | Built-in 150,000 |
|---|---|---|
| Built-in first, then uBOL with defaults (19,089) | both complete; uBOL takes nothing from the pool | both complete |
| uBOL with all it may enable (50 rulesets, 70,650 rules) | both complete; 259,350 left | both complete; 139,350 left |
| Built-in first, then heavy turned up until refused | heavy reaches **330,000** | heavy stops at **210,000** |
| ... restart | unchanged | unchanged |
| ... heavy off, then on | built-in complete; heavy back to 330,000 | built-in complete; heavy back to 210,000 |
| ... built-in off, heavy takes more, built-in on | built-in **complete** | heavy takes 330,000; built-in returns with **only its cookie ruleset** (10,000): **ads and trackers gone**, with the general warning above, and so after a restart |
| Heavy first (330,000), then the built-in arrives | built-in **complete** | **only the cookie ruleset** loads |
| ... same, split into 15 rulesets of 10,000 | | 3 of 15 load (30,000) |
| ... heavy turned off | complete | stays short **until a restart**, then complete |
| ... heavy on again | complete; heavy 330,000 | complete; now **heavy** is cut to 210,000 and carries the warning |
| Crescent's switches (the built-in disables its rulesets by API), heavy takes the room, switches on again | all three **come back** | ads and trackers **refused** ("The set of enabled rulesets exceeds the rule count limit."); only cookies return |

A built-in that grows with an update while heavy holds the rest (packed installs, 150,000 → 160,000 → 140,000 → 150,000): the update
keeps the old share, so at 160,000 the **cookie ruleset is dropped** (warning); 140,000 keeps the unused share; 150,000 fits again.

Not run: the phone-sized 123,188 rules. By the same arithmetic it takes 93,188 from the pool, leaving a person's blocker at most
236,812.

### Install time, startup and memory

Ten runs per condition, conditions taken in turn. Medians, with the lowest and highest run in brackets.

| Condition | Enabled static rules | Taken from the pool |
|---|---|---|
| none | 0 | 0 |
| synthetic 30,000 | 30,000 | 0 |
| synthetic 150,000 | 150,000 | 120,000 |
| lists, merged | 14,889 | 0 |
| lists, one rule per filter | 110,301 | 80,301 |
| lists, merged, as **dynamic** rules | 0 (14,889 dynamic) | 0 |
| uBOL, defaults | 19,089 (+182 dynamic) | 0 |
| uBOL + synthetic 150,000 | 169,089 | 120,000 |

**Install** (new Profile; from "Load unpacked" until a listed request is stopped; unpacked installs index every ruleset, enabled or
not):

| Condition | ms | Index on disk |
|---|---|---|
| synthetic 30,000 | 80 (68–91) | 4.0 MiB |
| synthetic 150,000 | 375 (361–404) | 20.6 MiB |
| lists, merged | 88 (75–92) | 4.5 MiB |
| lists, one rule per filter | 200 (195–206) | 12.2 MiB |
| lists, dynamic (117 ms of it in `updateDynamicRules`) | 228 (218–249) | |
| uBOL (indexes all 56 rulesets) | 250 (244–279) | 13.4 MiB |
| uBOL + synthetic 150,000 | 581 (567–605) | 34.0 MiB |

**Startup and memory** (a copy of a prepared Profile; launched with a page that asks for listed addresses at once and then every
50 ms; footprint of all the browser's processes 20 s after launch):

| Condition | Page requested after launch, ms | Chromium's time to load the rulesets, ms | Footprint, MiB | Added | Matching per request, µs |
|---|---|---|---|---|---|
| none | 242 (190–499) | – | 163.1 (160.3–163.6) | – | – |
| synthetic 30,000 | 275 (201–371) | 4 (3–4) | 170.2 (167.6–171.1) | +7.1 | 32 (30–39) |
| synthetic 150,000 | 263 (197–468) | 25 (22–33) | 187.4 (186.8–189.1) | +24.3 | 129 (122–178) |
| lists, merged | 237 (200–309) | 3 (3–5) | 171.4 (170.6–172.0) | +8.3 | 16 (15–23) |
| lists, one rule per filter | 241 (214–429) | 13 (12–20) | 178.5 (174.5–179.4) | +15.4 | 11 (9–18) |
| lists, dynamic | 278 (201–1015) | 3 (3–7) | 171.1 (170.3–172.2) | +8.0 | 14 (12–19) |
| uBOL | 334 (239–1053) | 7 (7–10) | 189 in 4 runs, 265–268 in 6 | +26 / +102 | 39 (33–80) |
| uBOL + synthetic 150,000 | 279 (218–1540) | 32 (28–42) | 201–212 in 4 runs, 292–294 in 6 | +49 / +129 | 172 (152–211) |

- **No request got through before the rules were ready** in any of the 70 runs with rules, including a `<script>` in the page the
  browser was started with.
- **Startup: no difference could be measured for the built-in sets.** Compared round by round with "none", their medians differ by
  -8 to +5 ms while single runs differ by up to a few hundred. The median time from the DevTools endpoint to the page request was
  118–131 ms in every condition. uBOL's median round-by-round cost was about 90 ms (noisy).
- Almost all added memory is in the browser process (the ruleset index).
- uBOL was bimodal: in the later 6 rounds its service worker was running at 20 s (about 31 MiB) and the browser process held about
  45 MiB more. A scheduled job of the extension is the likely cause; it was not established.
- Matching cost is Chromium's `EvaluateRequestTime` over 600 varied requests, nearly none listed (uBOL evaluates each twice).
  **The synthetic rules cost far more per request than real lists of the same size** (129 µs at 150,000 synthetic, 11 µs at
  110,301 real): use the synthetic figures for pool, install and memory, not for matching speed.

## How many rules the shared lists need

`estimate_dnr.py` converted the committed sources (`ios/Tools/blocklists/sources`, the lists the phone ships; EasyList and
EasyPrivacy of 2026-11-28, the Cookie List at `a232f8f4`) plus the exceptions file, which is empty. **These are converted real
lists, not synthetic rules.** It is an estimate by a research converter, not the product converter.

| Rules | EasyList | EasyPrivacy | Cookie List | All |
|---|---|---|---|---|
| The phone's WebKit rules (`manifest.json`; includes grouped hiding rules) | 56,969 | 56,806 | 9,413 | 123,188 |
| One rule per network filter | 51,356 | 56,845 | 2,115 | **110,316** |
| Merged (`requestDomains` / `initiatorDomains`, duplicates dropped) | 3,800 | 9,310 | 1,794 | **14,904** |
| of which regular expressions (limit 1,000) | 19 | 7 | 1 | 27 |
| Left out by Chromium as too large | 14 | 1 | 0 | 15 |
| Rules Chromium loaded | | | | **14,889** |

- Merging is what makes the difference: 95,790 host filters become 391 rules. uBlock Origin Lite's own conversions of EasyList
  (3,759) and EasyPrivacy (9,262) are within 2% of these counts.
- **Equivalence check** (`check_merge.mjs`): 4,000 requests made up from the unmerged rules (3,902 blocked, 52 matched nothing,
  46 other outcomes) got the same ruleset-and-action answer from both builds, by `testMatchOutcome`: **0 differences**. It samples
  requests the rules were made for; it does not prove equivalence everywhere.
- Both builds installed with no install warning.
- Not a network rule, so not in these counts: element hiding (24,235 + 6 + 22,933 `##` filters, about 1.35 MB of selectors and
  domains, work for the content script), 169 `$generichide`/`$elemhide` exceptions the script must honour, 36 scriptlets.
- Dropped as having no equivalent: 2,745 popup-only filters (declarativeNetRequest has no popup type; the phone drops them
  too), 8 `$rewrite`, a few others (`counts.json` lists each reason). 29 `$redirect` filters are written as plain blocks, 5
  `$csp` filters became `modifyHeaders` rules (they need host permissions to act, which was not tested).
- A merged rule cannot be switched off one host at a time (`updateStaticRules` works on whole rules); a fix would be an `allow`
  rule, which the exceptions file already produces.

## Recommendation: no trim of network rules, under 30,000 after merging

**Convert with merging, ship three rulesets (one per switch), and fail the build above 30,000 enabled static rules in total** (and
above 1,000 regular expressions). No network rule needs to be cut; element hiding goes to the content script, as D3 and D7 already
say.

| | Merged lists (recommended) | One rule per filter | A 150,000 ceiling (D7's figure; synthetic) |
|---|---|---|---|
| Enabled static rules | 14,889 | 110,301 | 150,000 |
| Taken from a person's blockers | **0** | 80,301 | 120,000 |
| Largest rule count a person's blocker can reach beside it | 330,000 | 249,699 (derived) | 210,000 (observed) |
| Our blocking can be lost to a large blocker | **no** | yes (derived: its 51,000 and 57,000 rule sets would not fit) | **yes, observed** |
| Install / ruleset load at start | 88 ms / 3 ms | 200 ms / 13 ms | 375 ms / 25 ms |
| Added memory | +8 MiB | +15 MiB | +24 MiB |
| Matching per request | 16 µs | 11 µs | not comparable (synthetic) |

- At or under 30,000 an extension holds no share of the pool, so **no patch to exempt our id is needed**, the install order stops
  mattering, a switch turned back on cannot be refused, an update cannot lose a ruleset, and the component-extension accounting
  problem below cannot arise.
- Room to grow: 15,111 rules, about as much again. The check belongs in the converter, so a list refresh that crosses the line fails
  instead of shipping. D7's "under about 150,000" is **not** safe: that is where ads and trackers disappeared.
- The cost of merging is about 5 µs more matching per request than one rule per filter.
- The 15 regular expressions Chromium refuses as too large need rewriting as plain patterns, or accepting and listing.
- For D6: the whole merged set also fits the 30,000 dynamic-rule limit, so a later list channel could replace lists whole.

## For step 3: a component extension does not get its static rulesets indexed (source)

The plan's approach A adds the extension with `ComponentLoader::Add`. In 160, rulesets are indexed at install only by
`UnpackedInstaller` and `SandboxedUnpacker`; `ExtensionRegistrar::AddComponentExtension` passes empty ruleset preferences, with a
`TODO(crbug.com/40508457)` saying component support is not there. As written, static rulesets of a component extension would not
load. From the code, three ways look possible; **none was tried, and one must be proved in a build first**:

1. A patch that indexes the rulesets and passes those preferences (and writes the index somewhere writable: the default is inside
   the extension's own folder, which must not be inside the signed app).
2. The extension enables its rulesets itself with `updateEnabledRulesets` after each version change: rulesets with no index are
   indexed on that path and the checksum is kept. The folder must still be writable, and a version change clears the stored state.
3. Dynamic rules: the whole merged set (14,889) fits the 30,000 safe limit; adding it took about 0.1 s here and it persisted.
   This needs no change to static indexing, but shares the dynamic budget with any later list updates.

Also **(source)**: at start-up the browser sums stored pool shares **without** component extensions
(`GetInstalledExtensionsInfo` leaves them out), so a component extension above 30,000 would be counted wrongly after a restart.
At 30,000 or fewer it holds no share and this cannot matter. So the plan's idea of "a small patch that exempts the id" is not
needed if the set stays under 30,000.

## Chromium's subresource filter downloads Google's list, by itself

Tried on a fresh Profile left idle with default timing, with only the update hosts reachable:

- `chrome://components` starts at "Subresource Filter Rules - Version: 0.0.0.0" and within **70 seconds**, with no action, shows
  "**Version: 9.74.0 Status - Updated**".
- Check: `POST https://update.googleapis.com/service/update2/json`.
- Download: `http://edgedl.me.gvt1.com/edgedl/diffgen-puffin/gcmjkmgdlgnkkcocmoeiminaijmmjnii/a6e9575c5e7f088beab6d591b3d12d74dd41188d08404c11e63229baa5ccccbf`,
  58,540 bytes, **plain HTTP** (the package is signed). The browser also names `dl.google.com`, `www.google.com/dl` and
  `redirector.gvt1.com` as other places to get it.
- On disk, under `Subresource Filter/`: `Unindexed Rules/9.74.0/` with `Filtering Rules` (158,532 bytes), `LICENSE.txt` (24,623; the
  EasyList repository's dual GPL-3.0 / CC BY-SA 3.0 notice), `manifest.json` ("Subresource Filtering Rules", `ruleset_format` 1),
  `_metadata/verified_contents.json`; and `Indexed Rules/38/9.74.0/Ruleset Data` (252,224 bytes). Local State records 9.74.0 as the
  indexed version.
- What is sent (recorded first against a loopback server): macOS version, architecture, 16 GB of memory, the browser version,
  random request and session ids, and per component its id, version and `en-US`. No account; Crescent already turns event pings off.
- **Is it ever applied? (source)** Activation needs a Safe Browsing list match (`SafeBrowsingPageActivationThrottle`), and
  without an API key there is no list. So it appears to be downloaded and never used by ordinary browsing. Not proved at run time.
- It is not alone: in the same idle run `chrome://components` showed 17 of 19 components updated (CRLSet and certificate data,
  but also, for example, "OnDeviceHeadSuggest", "Actor Safety Lists" and Optimization Guide data, which sit close to the "built-in
  Google AI off" rule in `AGENTS.md` and deserve their own review).

## Network: every outside host each run could reach

Loopback test hosts apart. Chromium's IPv6 check (a UDP socket "connected" to `[2001:4860:4860::8888]:443`, no bytes sent) shows
in every NetLog that was read. In the NetLogs of the store and component runs every other outside connection belongs to a listed
host. (The result files name hosts, not the addresses they resolved to.)

| Run | Outside hosts allowed | Requested but kept out |
|---|---|---|
| Blocking proof, installs, pool, timing, merge check, key packing | none (seen in the NetLogs of the blocking and install runs; set the same way in the others) | `accounts.google.com` (also refused by Crescent's request policy) |
| Release download (`curl`) | `api.github.com`, `github.com`, `release-assets.githubusercontent.com` | |
| Store CRX download (`curl`) | `clients2.google.com`, `clients2.googleusercontent.com` | |
| Web Store, 2 visits without the icon host | `chromewebstore.google.com`, `www.gstatic.com`, `clients2.google.com`, `clients2.googleusercontent.com` | see below |
| Web Store, 2 successful installs | the four above and `lh3.googleusercontent.com` | `fonts.googleapis.com`, `fonts.gstatic.com`, `ssl.gstatic.com`, `apis.google.com`, `play.google.com`, `ogads-pa.clients6.google.com`, `www.googletagmanager.com`, `accounts.google.com`; the restart reached nothing |
| Components, local | none | |
| Components, 1 run with downloads closed | `update.googleapis.com` | `edgedl.me.gvt1.com`, `dl.google.com`, `www.google.com`, `redirector.gvt1.com` |
| Components, idle run and on-demand run | `update.googleapis.com`, `edgedl.me.gvt1.com` | `accounts.google.com` |

No Crescent server was reachable in any run.

## Limits of the timing figures, and what was not measured

- **Other work ran on this computer** (16 GiB, 12 cores). The one-minute load was 1.3–3.8 during the install runs and 2.3–7.8
  during the start-up runs; memory pressure stayed "normal" with 2.7–4.3 GiB of swap in use. Conditions were taken in turn so that
  drift falls on all of them, but start-up times spread by a few hundred milliseconds with outliers near 1.5 s: **treat start-up
  differences under about 100 ms as unmeasured.** Memory and Chromium's own ruleset timers were steady. Repeat on an idle computer
  before using any absolute time.
- Headless, warm file cache, 10 runs, memory 20 s after launch (the memory plan settles for 300 s): not comparable with the headed
  figures in `docs/plans/startup.md` and `memory.md`.
- Test extensions were unpacked. A store or CRX install indexes only the enabled rulesets.

Not measured:

- a component extension at run time (needs a build);
- a headed browser's start-up and memory, a cold start after a reboot, Windows, Linux;
- real websites: breakage, and matching on real traffic;
- a real large blocker (a synthetic one was used), and the phone's 123,188 rules as such (derived only);
- element hiding and the content script; whether the five `$csp` rules act;
- a Web Store update of an installed extension; the store CRX through the External Extensions folder;
- whether the subresource filter is ever applied at run time.

## Questions for the owner

1. **The trim.** Accept "no trim of network rules; merged conversion; the build fails above 30,000 enabled static rules in total; no
   patch exempting our id"? Recommended: yes. It replaces D7's "under about 150,000".
2. **The subresource filter.** Stop the build from registering that component, so it no longer downloads Google's list? Recommended:
   yes; it appears never to be applied (source), and D1 says nothing but the chosen lists.
3. **The other component downloads** seen in the same run (the optimization-guide, "Actor Safety Lists" and on-device suggestion
   data in particular): should they be reviewed against "Chromium's built-in Google AI stays off"?
4. **The download warning** that says "because you turned Safe Browsing off": fix its words in a separate change?

## Reproducing

Scripts are in `research/content-blocking/dnr-measurement/`; their results are in `results/` there. Node 22+, Python 3, Xcode's
`clang`. Set `CRESCENT_DNR_APP` to the test browser's executable and `CRESCENT_DNR_WORK` to an empty scratch folder; unpack the
uBlock Origin Lite release into its own folder. The scripts start only that browser, stop only what they start, and stop below
15 GiB of free disk.

```sh
python3 -I estimate_dnr.py ../../../ios/Tools/blocklists/sources "$CRESCENT_DNR_WORK/converted" --own ../../../ios/Tools/blocklists/crescent-exceptions.txt
node step1_dnr.mjs <ubol folder>
node step1_install.mjs <ubol folder> <self-signed.crx> <store.crx>   # packCrx() in harness.mjs packs the first; delete the key
node step1_webstore.mjs                                              # reaches Google's Web Store
node step2_pool.mjs <ubol folder>
node step2_perf.mjs "$CRESCENT_DNR_WORK/converted" <ubol folder> --runs 10
node components.mjs local --seconds 60 --check
node components.mjs real --allow update.googleapis.com,edgedl.me.gvt1.com --seconds 420   # reaches Google's update service
for k in naive merged; do python3 -I make_extension.py "$CRESCENT_DNR_WORK/ext/check-$k" --name lists-$k --feedback \
  $(for n in ads:ads trackers:trackers cookiebanners:cookie-banners; do printf -- '--file %s:%s ' "${n%%:*}" "$CRESCENT_DNR_WORK/converted/${n##*:}.$k.json"; done); done
node check_merge.mjs "$CRESCENT_DNR_WORK/ext/check-naive" "$CRESCENT_DNR_WORK/ext/check-merged" 4000
python3 -I receipts.py "$CRESCENT_DNR_WORK"
```

`drive.m` is the in-process driver (built by the scripts) that answers the test browser's own prompts and drops files on its
own page; it sends no system input and never touches the general clipboard. The converted rule files are CC BY-SA data made
from the lists and are not committed.
