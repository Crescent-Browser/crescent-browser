# Benchmark baselines

Results of `tools/benchmark_browser.py`, one file per build, kept so a later build can be compared with the same harness on the
same machine. Each file is the harness's own JSON report (schema in the tool's docstring); it holds no paths, user names or page
titles.

## crescent-157.0.8103.51-official-arm64.json

The last Chromium 157 build (official, non-component, ThinLTO, arm64), the build before the move to Chromium 160.

- **Taken:** 2026-11-27 on the reference Mac (see `machine` in the file), screen unlocked, on AC power, nothing else running.
- **Command:** `python3 tools/benchmark_browser.py --app "<157 app>" --profile-template <empty folder> --runs 5 --tabs 10 --discard 5 --settle 30 --samples 3 --sample-interval 5 --label crescent-157.0.8103.51-official-arm64 --out <file>`
- **5 runs, all valid.** Each run starts from a fresh, empty profile (so it includes first-run setup), launched by running the executable (`--launch exec`).

| Metric (median of 5) | Value |
|---|---|
| Debugging endpoint answers | 280 ms (IQR 12 ms; one run answered in 197 ms) |
| `Startup.BrowserWindowDisplay`, from process creation | 259 ms |
| `Startup.BrowserWindow.FirstPaint`, from process creation | 301 ms |
| `Startup.FirstWebContents.NonEmptyPaint3`, from process creation | 340 ms |
| Footprint, first window | 174.0 MiB |
| Footprint, 10 tabs | 360.6 MiB |
| Footprint, after discarding 5 of the 10 | 283.5 MiB |
| De-duplicated total, 10 tabs | 354.9 MiB |
| RSS, 10 tabs (kept only for continuity) | 1,573 MiB |

## What this is not

- It is **not the plans' full method**: the memory plan asks for 300 s settles with 6 samples, and a comparison needs 30 runs per
  build. These are 30 s settles with 3 samples and 5 runs, to have a first, quick, repeatable reference. A build compared with it
  must use the same flags; the tool says "not judged" or "within noise" below 30 runs, whatever the difference.
- The thermal state could not be verified on this Mac (`pmset` prints no level on Apple silicon); the reports list it as
  `unverified`.
- A comparison with another Chromium milestone is only fair between official builds. A development (component) build is much
  larger and slower and is not comparable with this file.

## crescent-160.0.8171.0-vs-157.0.8103.51-official-arm64.json

The performance gate of the Chromium 160 move (`docs/plans/chromium-rebase.md`, "within 5% of the 157 baselines on the same machine
with the same harness"): the 157 official build against the 160 official build.

- **Taken:** 2026-11-27, same Mac, same day, screen unlocked, on AC power. The 160 build is the local official build of `main` at the
  merge of the benchmark harness (`586840d`), made with the same GN args as the 157 build (`args.gn` in the 157 archive).
- **Command:** `python3 tools/benchmark_browser.py --app <157 app> --compare-app <160 app> --profile-template <empty folder> --runs 30 --tabs 10 --discard 5 --settle 20 --samples 2 --sample-interval 5 --label crescent-157.0.8103.51 --compare-label crescent-160.0.8171.0 --out <file>`
- **60 runs, alternating 157, 160, 157, 160, ...; all valid.** Each run starts from a fresh, empty profile.

| Metric (median of 30) | 157 | 160 | Change | Verdict |
|---|---|---|---|---|
| `Startup.BrowserWindowDisplay`, from process creation | 258 ms | 252.5 ms | -2.1% | within noise |
| `Startup.BrowserWindow.FirstPaint`, from process creation | 301 ms | 292 ms | -3.0% | within noise |
| `Startup.FirstWebContents.NonEmptyPaint3`, from process creation | 342 ms | 336 ms | -1.8% | within noise |
| First page target | 291.6 ms | 283.8 ms | -2.7% | within noise |
| Debugging endpoint answers | 276.2 ms | 179.0 ms | -35.2% | real (see below) |
| Footprint, first window | 178.7 MiB | 165.9 MiB | -7.1% | real |
| Footprint, 10 tabs | 375.1 MiB | 359.9 MiB | -4.1% | within noise |
| Footprint, after discarding 5 of the 10 | 296.9 MiB | 285.2 MiB | -3.9% | within noise |
| De-duplicated total, 10 tabs | 369.1 MiB | 354.3 MiB | -4.0% | within noise |
| RSS, 10 tabs (continuity only) | 1,574.7 MiB | 1,535.2 MiB | -2.5% | within noise |
| App size | 351.5 MiB | 356.4 MiB | +1.4% | not a timed metric |

**The gate passes: no metric is worse on 160 than on 157; every difference is negative.** This is not a claim that 160 is faster. Only
the first-window footprint (about 13 MiB; the cause was not investigated) and the debugging endpoint differ beyond noise.

**Do not read the endpoint figure as a startup speedup.** In 160 the endpoint answers (about 179 ms) before the window is displayed
(about 253 ms); in 157 it answered after it, with a wide spread (IQR 101 ms, fastest 174 ms). The endpoint time moved because of when
the server starts relative to the window, not because the window appears sooner: the histograms, which measure the window, did not
move beyond noise. This is why the startup plan measures with the histograms.

**Limits.** Short method (20 s settles, 2 samples; the memory plan's is 300 s and 6). A fresh empty profile every run, so each run includes
first-run setup. Alternation always starts with the 157 build. The thermal state could not be verified on this Mac. One reference
machine. A later Chromium milestone is compared the same way against the 160 archive.

