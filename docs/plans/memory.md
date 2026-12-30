# Plan: measure memory the way people see it, then stop keeping pages alive that nobody uses

Status: plan, 2026-11-26; measurement updated 2026-11-27; **staged plan agreed 2026-12-15** after a scan of `main` (52ec405d)
and an independent code review (Codex gpt-6.3-astra) that checked each claim below against the Chromium 160 source. Owner
decisions are marked **Decision**. Stages 1a-1d, 2a and 2c are built (2026-12-17); 2b, 2d and 2e are not.

## Where we are

**Done:** the shared harness (`tools/benchmark_browser.py`, #155), the move to Chromium 160 (#152) and its performance gate
(#158, `research/benchmarks/README.md`).

**Official-build baselines** (empty profile, 10 simple pages, sum of footprints):

| State | 157 official | 160 official (2026-11-27) |
|---|---|---|
| First window | 178.7 MiB | 165.9 MiB |
| 10 tabs | 375.1 MiB | 359.9 MiB |
| After discarding 5 of the 10 | 296.9 MiB | 285.2 MiB |

**New reading, 2026-12-15:** the released v0.1.0 (official, non-component, commit a6e110df) against a development QA build
(component, made the same day from a branch near `main`; its exact commit was not recorded). Same harness, fresh profile each
run, `--runs 3 --tabs 10 --discard 5 --settle 20 --samples 2 --sample-interval 5`, alternating.

| State | v0.1.0 official (median of 2 valid runs) | Development build (1 valid run) |
|---|---|---|
| First window | 222.2 MiB | 271.9 MiB |
| 10 tabs | 425.0 MiB | 572.3 MiB |
| After discarding 5 of the 10 | 317.9 MiB | 429.1 MiB |

With 10 tabs, the release build's processes were: browser 84 MiB, the content-blocking extension 43–45 MiB, GPU 42 MiB,
network and storage 21 MiB, page processes about 234 MiB. The development build's page processes were about 356 MiB.

**What it shows, and its limits:**
- **Build type costs about a third more,** mostly in page processes (roughly 10 MiB more each). Besides linking, a macOS
  component build turns PartitionAlloc-Everywhere off (`build_overrides/partition_alloc.gni`), so dev and release builds use
  different allocators. A development build is not a stand-in for the product in any memory number.
- **The first window grew about 56 MiB since 2026-11-27,** and about 48 MiB of that is the content-blocking extension's
  worker process, which was awake. In both builds it was gone in the reading taken about 90 s after the last page load.
- **Limits:** the machine was busy (3 of 6 runs invalid: memory pressure warning or swap growth), the two builds come from
  different source revisions, and settles were 20 s, not this plan's 300 s. Read the direction, not the decimals.

**Stages 1a-1d, 2a and 2c against main, 2026-12-17:** development builds of main (3fe4a50d) and of the same commit with the
four changes, a profile used once before, three runs each, alternating; medians. The Mac was at the memory pressure warning
level in most readings, so read the direction, not the decimals.

| State | main | With the changes |
|---|---|---|
| 10 pins and 6 Today tabs, pages loading | 1,214 MiB | 1,180 MiB |
| The same, left alone | 1,142 MiB | 1,145 MiB |
| The same, after critical memory pressure | 920 MiB (5 of 16 unloaded) | 386 MiB (15 of 16 unloaded) |
| `benchmark_browser.py`: first window | 204 MiB | 208 MiB |
| 10 tabs | 533 MiB | 543 MiB |
| After discarding 5 of the 10 | 440 MiB | 450 MiB |
| Then critical memory pressure | 439 MiB | 428 MiB |

- **The gain is under pressure.** main never unloads a pin. While pages load, the content-blocking worker's process (35 MiB) is gone.
- **The cost is about 5 MiB in the browser process,** probably for the content-blocking extension's larger store, and up to about
  0.3 MiB in each page. The first version cost each page about 0.8 MiB more: every page read all the exceptions.
- **Start-up did not change:** first paint 3.4 s on both.

**Why this was picked up again:** a development build used as a daily browser was listed at 1.70 GB in macOS's "out of
application memory" dialog, while a Chromium build was also running and swap was nearly full. That number cannot be split
from these readings; stage 0 measures it properly.

## What Crescent keeps alive today

All on `main` 52ec405d. Chromium paths are relative to the Chromium source tree.

- **No automatic unloading.** A page unloads only when the person chooses Unload (`chromium/crescent/residency.cc`), when
  a pin is closed (it is stashed), or under critical memory pressure through Chromium's urgent discard.
- **Pins and Favorites never unload automatically, even under critical pressure.** Chromium's eligibility protects every
  pinned tab and the active tab of every window, hidden windows included (`DiscardEligibilityPolicy`,
  `chrome/browser/performance_manager/policies/discard_eligibility_policy.cc`). A session made mostly of pins can shed
  almost nothing when the Mac runs out of memory.
- **Memory Saver is off** (Chromium's default) and Crescent does not turn it on.
- **Inactive Spaces keep their visited pages loaded:** switching Space changes what the sidebar shows, not what is loaded.
- **Switching Profile hides the old Profile's window and keeps its pages loaded** (`chromium/crescent/profile_handoff.h`).
- **Peek keeps one live page per source tab,** with no cap and no idle expiry (`chromium/crescent/peek.cc`).
- **Site previews keep up to 3 hidden pages for 5 minutes,** but expiry only runs on the next hover, so the last preview
  never expires (`Warm()` in `chromium/crescent/site_preview.cc`).
- **Nothing in `chromium/crescent` reacts to memory pressure.**
- **The content-blocking worker is woken by every page load:** the content script asks it for cookie-banner selectors
  (`chromium/crescent/content_blocking/extension/content_script.js`), so the worker's process stays up while browsing.
- **Smaller, deliberate costs:** tab pictures for hover cards and the tab switcher (`kTabHoverCardImages`, off by default on
  macOS, turned on in `chromium/crescent/feature_defaults.h`), eight screen-size Space pictures for swipes
  (`profile_handoff.cc`), and closed-tab recovery entries raised from 25 to 1,000 per Profile (patch 0004).

## The plan

The stages are ordered by what can be done without a decision, not by size: the main saving is stage 2.

### Stage 0: no code

- **0a. The daily browser is a release-type build** with its own data folder: the published release, or a non-component QA
  build of newer code. Development builds stay for testing changes.
- **0b. Read the real session.** The next time the daily browser is open, record per-process footprints from the process
  list (read only; nothing attached): how many page processes, which are pins, the extension processes, GPU.

### Stage 1: small changes, no owner decision

Written on branch `memory/stage1-pressure` (1a–1c), built and tried in a test copy 2026-12-17; as written, 1a keeps each closed preview 45 s on its own timer and cuts to one hidden page only when a page is requested (details in `docs/import-rework-plan.md`). Space pictures go only under critical pressure: a Mac near its limit stays at the moderate level for hours and the signal repeats every 5 s, so a swipe would never have its neighbour's picture. The Space-picture release never waits: it empties the picture map and destroys each window's idle, hidden neighbour view, leaving visible or running ones for a later signal. Two accepted limits: a swipe running during a release may find no preview picture for a direction until the gesture ends (the content still slides), and a picture that finishes after a release refills the map until the next signal. Only the backdrop hook asks to be retried (5 times, 2 s apart, while a blend or fade runs).

One pull request:
- **1a. Site previews** keep 1 hidden page, evicted by a timer 30–60 s after the bubble closes (not on the next hover), and
  all hidden previews are dropped on memory pressure. The preview on screen is never dropped.
- **1b. One memory-pressure responder** in the browser process, not one hook per feature. Chromium 160 deprecates
  `base::MemoryPressureListener` in favour of `base::MemoryConsumer` (`base/memory_coordinator/memory_consumer.h`); use it
  where it is driven by macOS pressure on this revision. On moderate pressure it drops hidden previews and
  hidden windows' backdrop caches. On critical pressure it also drops unused Space pictures, plus whatever stage 2 makes releasable. Tab
  pictures of discarded tabs stay: dropping them blanks hover cards and the tab switcher.
- **1c. Release the spare renderer on memory pressure** (`kKillSpareRenderOnMemoryPressure`, declared in
  `content/browser/renderer_host/spare_render_process_host_manager_impl.h`, off by default).

A second pull request, beside it:
- **1d. Let the content-blocking worker sleep.** Pages get their cookie-banner selectors without waking the worker, and the
  worker does no per-page work. Blocking behaviour, the list of sites with blocking off, and the rule check once per browser
  session stay exactly as they are.
  Branch `memory/blocking-worker-sleep` (pages read a keyed index from `chrome.storage.local`; see
  `docs/plans/content-blocking-desktop.md`, "How a page gets its selectors"): built and tried in a test copy 2026-12-17.

### Stage 2: the tab lifecycle, the main saving

2a and 2c are on branch `memory/unload-idle-tabs`. The shared protections are one check, `crescent::MayUnloadOnItsOwn`
(`chromium/crescent/residency.h`), asked by `DiscardEligibilityPolicy` (patch 0008); the defaults are in
`chromium/crescent/memory_defaults.h`. The savings chip and the hover card's "inactive tab" footer never show, and the
favicon ring is off by default (patches 0004 and 0008).

Every change here keeps these protections, whoever asks: on screen, a visible split pane, playing sound, picture in
picture, capturing, unsaved input, a page that can ask before leaving, and Keep Loaded. Chromium's eligibility lacks the
split-pane and "can ask before leaving" checks, so Crescent adds them through the same hook that adds Keep Loaded
(patch 0008). **A tab that owns a Peek is also protected:** replacing the parent's page closes its Peek, which may hold
unsaved input.

Two ways around these checks were closed on 2026-12-19. Chromium discards a *frozen* page whose memory has grown by
100 MB since it froze, and does so without asking any policy; a page in use now stays there too. And a page counts as
able to ask before leaving when the person has used any part of it: a gesture also counts for the other frames of the
same origin, which Chromium's record of gestures leaves out. `tools/chromium-frozen-unload-qa.mjs` and
`tools/chromium-idle-unload-qa.mjs` check both in a running browser.

- **2a. Critical pressure may unload idle pins and Favorites.** (Not Favorites since 2026-12-30: the owner wants one that was opened loaded all the time, `StaysLoaded` in `residency.h`.) For the urgent reason only, Crescent's eligibility drops the
  pinned-tab protection and keeps every other one (the pinned check in `DiscardEligibilityPolicy`; the urgent path already
  skips protected pages). An urgently unloaded pin reloads its current page when selected; a stashed (closed) pin still
  opens its saved address. Audit the places that assume a pin is either loaded or stashed: split dimming
  (`chromium/crescent/folder_views.cc`) and remote unpin (`chromium/crescent/phone_sync_apply.cc`). Note that macOS's
  warning level is Chromium's moderate pressure: urgent discards wait for critical, one page at a time.
- **2b. Background Today tabs come back unloaded** after a restart or an update relaunch. This needs its own deferred-load
  state: keep the current page, load the selected tab, the visible split panes and Keep Loaded pages. Extend the guard in
  the thumbnail observer (patch 0004) so that hovering or switching through deferred tabs cannot load them by accident.
- **2c. Background Today tabs unload after a while, through Chromium's own Memory Saver:** Crescent sets the Local State
  default of `performance_tuning.high_efficiency_mode.state` to enabled, keeping any value the person or a policy set. No
  second policy and no new timer. Memory Saver offers three modes, not arbitrary delays:

  | Mode | Unloads a tab after this long in the background | Most returns to the tab before it stops trying |
  |---|---|---|
  | Conservative | 6 h | 5 |
  | Medium (Chromium's default) | 4 h | 15 |
  | Aggressive | 2 h | 15 |

  It brings Chromium interface that must be restyled or hidden: the favicon discard ring and its animation, the hover-card
  "inactive tab" footer, the savings chip and its bubble, and the Performance settings page (mode, ring, site exceptions).
- **2d. Idle pins unload on a timer** (no Favorites, see 2a), longer than for Today tabs, with Keep Loaded as the way to opt out.
  Memory Saver's policy has one delay for all tabs, so a separate pin delay means extending that policy.
- **2e. Hidden Profile windows and Peeks get an inactivity rule,** starting with pages that have no unsaved input; on
  critical pressure they are released through 1b. A Peek is never released while its own page has unsaved input.

### Stage 3: measure, then decide

- **3a.** Top-chrome interface preloading and the permanent spare renderer, as a four-way comparison, with first-use latency.
- **3b.** Browser-process cost of each unloaded pin in each extra window (0, 50, 250, 1,000 pins; one to three windows).
- **3c.** The content-blocking worker's start-up rule check, Archive, and Hub and sync working copies, each switched off
  separately in a large profile.
- **3d.** Hygiene: index entries for closed windows, deleted Spaces, removed splits and retired Profiles, and the sync
  collector's full copy of the imported library (`chromium/crescent/phone_sync_collector.cc`). Done when those files are
  touched anyway, or earlier if the soak run shows growth.

## How to measure

- **The number is the sum of footprints** (`ri_phys_footprint`), with the de-duplicated total and the per-process split as
  support. RSS stays only for continuity. **Official builds only.**
- **Method for a comparison:** alternating runs, 30 valid runs per build, 300 s settles and 6 samples 10 s apart, screen
  awake and unlocked, runs invalid when pressure leaves normal or swap grows (the harness enforces this).
- **Workloads to add to the harness:**
  - a realistic Crescent profile built from synthetic data (never a copy of a real one): three Profiles, five Spaces,
    Favorites, 20 visited pins, 20 Today tabs, a four-pane split, content blocking and two common extensions, sync on;
  - pin scaling (3b);
  - **natural lifecycle runs:** the harness today forces discards, which skips Chromium's recent-visibility rule. Stage 2
    needs runs where Memory Saver or real pressure decides, with the refusal reasons, the page a reload lands on, and
    whether Peeks survived;
  - pressure recovery: bytes released and navigation latency after a controlled pressure event;
  - a soak: 8 hours of scripted navigation, pinning, closing, Space and Profile switching and sync, reporting MiB per hour
    per process type.
- **Each stage 2 change reports both memory and the startup plan's latency** numbers, because unloading trades one for the other.

## The budget

**Decision 1: rows that state their method replace "< 400 MB".** The absolute number is set from a valid run on the
reference machine.

| Row | Setup | Rule | Where |
|---|---|---|---|
| **Relative gate** | The synthetic page set, 10 sites, 8 discarded PROACTIVE, 1 window, no extensions | Crescent ≤ control + 50 MiB (provisional) | CI, same job, shorter settle; never headless |
| **Absolute gate** | Same, 300 s settle | Set after the first valid run | The reference Mac before each release (`research/memory/`) |
| **Pins and windows, reported** | 2 windows, 50 unloaded pins, two common extensions | Each unloaded pin adds ≤ 1 MiB | The reference Mac |
| **Realistic, reported** | The realistic profile above, against the control | — | The reference Mac |
| **Soak, gated** | 8 h scripted | Footprint slope per process type ≤ an agreed MiB per hour | The reference Mac, before each milestone release |

**The control** is Chrome for Testing at the pinned Chromium version, moving with the pin; a "no patches" option for the CI
test build is the more faithful control (Decision 7).

## Rejected

- Turning off site isolation, single-process mode, a hard cap on page processes, or sharing a process between more than
  two same-site pages: a crash or hang would take more tabs.
- `EXTERNAL` discards for automatic unloading: they skip every eligibility check.
- Unloading every background pin regardless of use: mail and chat would stop updating, and Keep Loaded would mean nothing.
- Closing hidden Profile windows outright: they make Profile switching fast and take part in session recovery and the
  first sync pull.
- Turning off the back/forward cache, GPU acceleration or preloading wholesale: Chromium already trims these under
  pressure; measure first (3a).
- Removing content blocking or shortening Archive to save memory: both change what people see, with no evidence that
  either dominates.
- Pruning sync command ids without a protocol-safe design: they stop a command from being applied twice.

## Risks

- **Unloading loses state:** forms that are not tracked as edits, media position, some scroll positions, single-page-app
  state; a screen reader user loses their place. Reloads cost energy and data.
- **Live apps stop updating** while unloaded: unread badges in Today and in pins go stale.
- **Releasing the spare renderer** slows the next navigation after pressure.
- **The harness changes what it measures:** DevTools changes process sharing, and the discards page is itself a page.
- **WindowServer's memory for our windows** is outside the browser's process tree.
- **Other apps on a 16 GB Mac** change pressure and swap; such runs are invalid.

## Owner decisions

1. **The budget rows,** and the absolute number after the first valid run.
2. **The reference machine** (the startup plan recommends this Mac mini).
3. **2a on by default.** Decided: yes, never for the page that is open.
4. **2c's Memory Saver mode for Today tabs.** Decided: longer than 2 h. Built with Conservative (6 h), the longest of
   Chromium's three modes; Settings > Performance changes it.
5. **2d, timed unloading of pins and Favorites.** Recommended: decide after the stage 0b reading shows how many pins are live.
6. **The daily build type (0a).** Recommended: a release-type build.
7. **A "no patches" option in the CI test build** for the control.

## Depends on

- The release build settings: memory is measured on official builds only.
- An unlocked, awake screen with a real display during runs.
- One Chromium build at a time on the reference Mac: no measurement while another build runs.
