# Plan: measure startup the way people see it, then make the first launch faster

Status: plan, 2026-11-26; updated 2026-11-27. Owner decisions are marked **Decision**.

**Done since this was written:**
- **The shared harness** is merged (#155), and so is **the move to Chromium 160** (#152).
- **A 157 baseline exists:** `research/benchmarks/crescent-157.0.8103.51-official-arm64.json`, from the last 157 official build. It uses a shorter method than this plan asks (5 runs, 30 s settles), so it is a reference, not the gate.
- **What it shows about the endpoint:** over 5 fresh-profile runs the debugging endpoint answered after a median of 280 ms, and `Startup.BrowserWindowDisplay` was reported at a median of 259 ms from process creation. But one run answered the endpoint in 197 ms, before the 247-262 ms the display histogram gave in every run. So the endpoint time is not a safe stand-in for "window displayed": the histograms are the measurement.

**Still to do:** the outside stopwatch, the launch matrix, and every fix below. An official 160 build now exists (built locally on 2026-11-27) and was compared with 157 over 30 runs each (`research/benchmarks/README.md`): the startup histograms were within noise (1.8-3.0% lower), so the 157 figures above still stand for 160, until a fix is measured against it.

## What was seen, and what it does not show

**The measurement.** On 2026-11-26 the first local build with the release settings was run three times by `tools/benchmark_browser.py`. Each run used a fresh copy of an empty profile, on a Mac mini (Mac18,5, 12 cores, 16 GB, macOS 27.0.1, with other work running). From process start until the DevTools endpoint `/json/version` answered:
- run 1: 1,458 ms;
- runs 2 and 3: 234 and 230 ms.

**What the endpoint timing covers.** The socket opens in `PreMainMessageLoopRunImpl` (`chrome_browser_main.cc`, about line 1958). The request itself is answered on the UI thread (`devtools_http_handler.cc`, about lines 481 and 594). The UI loop only runs after `PreMainMessageLoopRunImpl` returns, which is after `browser_creator_->Start` has built the first window (about line 2131).

So the 230 ms probably already includes building the window synchronously. But it is not "window on screen" or "sidebar painted". The plan's budget, "cold start to interactive sidebar < 400 ms on M1", has not been measured.

**The first run's extra ~1.2 s is unattributed.** Candidates:
- the operating system's first-execution checks, such as the malware scan at `dlopen` reported by https://lapcatsoftware.com/articles/2025/5/1.html, whose caching rules sources disagree on;
- dyld;
- a cold page cache;
- window construction;
- theme or font work.

**What a person's first launch adds.** A person who downloads the DMG also pays Gatekeeper's check of a quarantined app. The only measurements found are single runs of one app: 5.35 s on Sequoia 15.7 and 10.29 s on Tahoe 26.0 (https://eclecticlight.co/2025/10/13/is-tahoe-quicker-to-launch-apps-first-time/). Nothing covers macOS 27.

**What the test skipped.** The tool used `--use-mock-keychain` and `--no-first-run`, and deleted saved sessions. That skips the real keychain decision, onboarding and session restore.

## Goals

1. **Measure startup by one outside method for Crescent and Arc:**
   - first window on screen;
   - sidebar painted;
   - sidebar responding to input.
   
   Add Chromium's own metrics, to attribute the time.
2. **Split the budget into rows,** each with its own causes and achievable numbers:
   - **Warm:** same app, launched before since the last reboot.
   - **After reboot.**
   - **First launch after install:** onboarding included.
   - **First launch after an update:** a Sparkle relaunch with session restore.
3. **Remove Crescent's own startup costs,** and reduce what the operating system scans, where we can.

### Decision 1: the budget rows, with numbers

Proposed, all medians on the reference machine:

| Row | To window on screen | To sidebar painted |
|---|---|---|
| Warm | ≤ 400 ms (worst of 30 ≤ 600 ms) | ≤ 500 ms |
| After reboot | ≤ 1.5 s | — |
| First launch after install | Reported (Gatekeeper's share separately) | Not gated until notarized builds exist |
| First launch after update | Reported | Not gated until notarized builds exist |
| Against Arc | At most Arc's median on every row | At most Arc's median on every row |

**The reference machine.**
- **Recommended:** this Mac mini, because it is what exists.
- An M1 run is reported when one is available.
- No conversion factor is applied.
- An Intel row is "reported, no budget" (Intel plan).

## The shared harness PR (with the memory plan)

The memory plan edits the same files, so both plans land **one** harness PR first. It changes `tools/benchmark_browser.py` and `tests/benchmark_browser_test.py`.

1. **Rename and record.**
   - `devtools_ms` becomes `debug_endpoint_ms`.
   - Record the launch method: `open <full path>` (through launchd, how people launch) or exec (for histograms). They differ: an exec'd browser inherits the terminal's privacy grants and its Developer Tools exemption.
2. **Chromium's histograms.**
   - About 10 s after start, read `Browser.getHistograms {query: "Startup."}` over DevTools.
   - Startup metrics on Mac start at `ChromeMain` entry, after the framework's `dlopen`. So the tool adds `Startup.LoadTime.ProcessCreateToApplicationStart` itself to report from process creation, using the histograms' exact sums.
   - Names (all in 157):
     - `Startup.CreateFirstProfile`
     - `Startup.BrowserMessageLoopStartTime` (`.FirstRun` on a first run)
     - `Startup.BrowserWindowDisplay`
     - `Startup.BrowserWindow.FirstPaint` (paint recording, not pixels on screen)
     - `Startup.FirstWebContents.NonEmptyPaint3`
     - `Startup.BrowserMessageLoopStartHardFaultCount`
   - A missing histogram is data, not an error: the first-contents profiler abandons when there is no visible content or when blocking UI shows. Record its finish reason.
   - `Startup.Temperature` labels are reported but treated as uncalibrated on Mac: the thresholds count page-ins.
3. **Conditions are recorded, and gated where they matter:**
   - screen lock and display sleep (paint is invalid while locked);
   - thermal state (`pmset -g therm`), Low Power Mode, power source;
   - Time Machine (`tmutil status`), Spotlight (`mdutil -s`, mds CPU);
   - load average, display refresh rate;
   - whether the terminal running the tool is in Privacy & Security › Developer Tools;
   - the machine model and OS build.
   
   A run with the screen locked, a thermal warning or a backup running is marked invalid.
4. **Statistics.**
   - At least 30 runs for warm.
   - Run Crescent and Arc alternately (ABAB). Never drop the first run silently.
   - Report the median, IQR and minimum, with a bootstrap interval.
   - Call a change real only above max(5%, 3 × MAD).

## Work, as pull requests

### PR 1: attribute the first-run gap first

Before ranking any fix, take one cold/warm pair with `--trace-startup --trace-startup-file=<scratch> --trace-startup-duration=10`, plus the histograms above. Record where the first run's extra time falls:
- before `ChromeMain`: the operating system or dyld;
- in profile creation;
- in window construction;
- in theme work.

This decides the order of the fixes below.

### PR 2: an outside stopwatch for Crescent and Arc (`tools/launch_timer.swift`, compiled locally)

1. **Capture the whole display from before launch,** with ScreenCaptureKit (the Screen Recording permission, granted once by the owner), using the frames' own display timestamps.
   - Polling `CGWindowListCopyWindowInfo` every few milliseconds loads the WindowServer being measured, and "on screen" there means ordered front, not drawn.
   - Error: ±1 frame (about 17 ms at 60 Hz). Runs need a real display attached to the Mac mini.
2. **Window on screen:** the first frame where a window of the expected size and title appears.
   - Identify it by size and title: the first window can be the keychain alert (`keychain_startup_mac.mm`), onboarding, or one of several restored windows.
   - With session restore, the endpoint is the last restored window drawn.
3. **Sidebar painted:** the first frame where the sidebar region holds the expected content. Compare against a reference image with a tolerance, not "stable for two frames"; ScreenCaptureKit only delivers frames when content changes.
4. **Interactive:** a sidebar shortcut with a visible effect, sent through Accessibility after paint. Never read the accessibility tree before paint: that turns on Chromium's accessibility and slows startup.
5. **The outside stopwatch is for comparing browsers** (Crescent against Arc, rows against budgets), where ±17 ms is fine. Regressions of a few milliseconds are judged on Chromium's internal metrics.

### PR 3: the launch matrix (results in `research/startup/`)

| Cell | How | n | Shows |
|---|---|---|---|
| Warm | Same copy, same profile | 30 | Our own startup code |
| New file, same code | `cp -c -R` to a new path in a folder excluded from Spotlight, launched by full path, unregistered from LaunchServices afterwards (`lsregister -u`) | 30 | Costs keyed per file or path |
| Full copy | `ditto --noclone`, same rules | 10 | Plus a cold page cache |
| New signature | Re-sign a copy (Developer ID when available) | 10 different signatures | Assessments keyed by cdhash |
| After a reboot | First launch after each reboot | 10 reboots | The after-reboot row |
| True first run | No `--no-first-run`, empty profile; endpoint "welcome page painted"; histogram `.FirstRun` | 10 | The install row, without Gatekeeper |
| Quarantined | Downloaded, notarized, stapled DMG (when signing exists) | 10 copies, each with a different quarantine event | The install row with Gatekeeper |
| After an update | Sparkle delta applied, relaunch with session restore (when the updater exists) | 10 | The update row |
| Universal vs thin | Same cells, both builds (when the Intel plan's step 0 exists) | 10 each | What universal costs Apple silicon |

**Profiles:**
- **Empty.**
- **Realistic:** the owner's Arc library imported into a throwaway profile, a session with 3 windows and about 200 pins.
- **Plus extensions:** the imported extension set; time the first navigation commit.
- **The real keychain on a Developer ID build.** DevTools refuses the default data directory (`browser_process_impl.cc`, `kDisabledByDefaultUserDataDir`), so these cells use the trace file and the outside stopwatch only. Any modal dialog marks the run "blocked", and the time to the dialog is reported separately.

**Arc** needs a local launch wrapper on this Mac (outside this repository): Arc crashes at launch when macOS's memory counters exceed RAM, so the wrapper frees memory before it starts Arc. Its relief holds 2–8 GiB of memory, may push up to 1 GiB into swap, and evicts both browsers' pages.
- Arc runs count only when the wrapper's check passes without relief (for example, soon after a reboot).
- Crescent is measured both with and without relief.
- Each run logs the headroom, whether relief ran, the bytes held, the swap change, and the time from relief to launch.
- A relieved run is never labelled warm.

**Logs** during the first-launch cells: `log stream --predicate 'process IN {"syspolicyd","amfid","XprotectService"}'`. The details may be redacted; the timing still shows.

### PR 4 and after: fixes, in the order PR 1's attribution supports

1. **Apply the theme before the first window** (gain: one full re-theme and re-layout per launch, and no colour flash; effort S–M).
   - **Today:** `CrescentAutoArchive` posts `ApplyCrescentTheme` after the window exists (`settings_services.cc`, about lines 146–151), and patch 0006 applies it again on activation.
   - **Why that costs a re-theme:** the seed registry is per process (`theme_mixer.cc:34`), so the first colour providers lack Crescent's colours. `ApplyCrescentTheme` then refreshes every window (`theme_apply.cc`, about lines 58–69 and 177–214).
   - **The fix:** register the seed and mixer at profile load, before the first `BrowserView`, and skip the refresh when nothing changed.
   - **Order:** land this after the Chromium rebase, because patch 0006 is the most conflicted patch.
2. **Defer work that isn't needed before first paint** (small gain, effort S).
   - Crescent's own code posts no after-startup tasks; the after-startup dependency in patch 0004 is upstream context.
   - Use `AfterStartupTaskUtils` or BEST_EFFORT priority for:
     - the phone-sync check;
     - account linking;
     - the Mono Dock icon (a 512 px icon drawn on the UI thread, `settings_platform_mac.mm`);
     - auto-archive timers;
     - the code-sign clone task (patch 0007 already touches it).
3. **Reduce what macOS scans** (gain: possibly seconds on first launch after install or update; effort M–H), measured on the quarantined, notarized build:
   - the framework's size (218 MB of code);
   - the number of executables (8 helper apps, crashpad and others);
   - whether `PreReadFile` (`F_RDADVISE`) at `ChromeMain` helps a cold page cache.
   
   A/B each with `Startup.BrowserWindowFirstPaintHardFaultCount`.
4. **Create pins lazily during session restore** (gain only with large libraries; effort M). Only if the realistic profile shows it matters.
5. **A startup order file for the framework** (cold-start gain only; effort H, redone each Chromium update). Chromium has none on Mac: `chrome/app/framework.order` only places `_ChromeMain`.

## Regression detection

- **CI** runs on virtual machines without a stable display, so it gates deterministic stand-ins instead of time:
  - Mach-O count and sizes;
  - the framework's `__text` size;
  - the number of static initializers;
  - the event count in a headless startup trace.
  
  A rise above an agreed allowance fails the job.
- **Timing** is a pre-release gate on the reference Mac (the harness and the matrix's warm and after-reboot cells), recorded in `research/startup/` release by release.

## Order relative to the other plans

1. **The shared harness PR, and 157 baselines.** Done (#155; the 157 app is archived locally and its first baseline is in `research/benchmarks/`).
2. **The Chromium rebase.** Done (#152, pin 160.0.8171.0). Every number re-taken on the new pin: the comparison with 157 is in `research/benchmarks/README.md`.
3. **The theme fix,** after the rebase.
4. **The quarantined, update and universal cells** once signing, the updater and the Intel build exist.

## Risks

- **Exemptions.** Developer Tools and Instruments can skip the first-run checks. Recorded per run.
- **A locked screen invalidates paint.** Gated.
- **The Metal shader cache is shared** with development builds of the same bundle ID. Record it, and clear the cache for first-run cells only with the owner's OK, because it also affects their QA app.
- **Moving the theme earlier** could paint the wrong colours, or override an extension or policy theme.
- **A pre-read or an order file** could cost warm start or memory.

## Owner decisions

1. The budget rows and numbers, and the reference machine.
2. Screen Recording and Accessibility for the launch timer.
3. A real display attached during runs.
4. Clearing the Metal shader cache for first-run cells.

## Depends on

- **Signing and notarization:** the quarantined and new-signature cells.
- **The updater:** the after-update cell.
- **The Intel plan:** the universal cell.
- **The release build settings:** every number comes from an official build.
