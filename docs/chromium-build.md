# Full Chromium browser build

Crescent uses Chromium's `chrome/` layer for its actual tab model, Profile,
permission and extension services. The CEF experiment is not the production base.

## Verified host and source

Xcode 27.2 (27B52), macOS SDK 27.2 and Metal Toolchain 27B47 are installed on this
macOS arm64 host. License/first-launch checks passed. An Objective-C++ program ran,
and `xcrun metal` compiled a synthetic shader. Global `xcode-select` remains on
CommandLineTools; all build commands select full Xcode per process.

`python3 tools/chromium-preflight.py` returns the checks as JSON. `readyToBuild`
requires the Metal compiler as well as the normal Xcode/SDK/first-launch checks.

`tools/chromium-target.json` pins Chromium 157.0.8103.51 to
`653674df293788cf4932c40d914e9e15b41a2d31` and records official depot_tools' revision.
The pin was checked against the official Stable Mac feed, Git tag and cached
`chrome/VERSION`. An initial malformed commit ID was corrected; the helper now
validates exact 40-character commit IDs. All 143 Git dependency HEADs matched the
generated gclient manifest after restoring one interrupted dependency checkout.
Build hooks and GN generation passed.

The ignored checkout is `.cache/chromium/src`. It uses upstream's documented
`checkout_configuration="small"`, skips WPR test archives and downloads Git
repositories without history. Caches are project-local. Redundant initial Git seed
mirrors were removed after verifying all 144 repositories had independent objects
and upstream remotes; this reclaimed about 17 GiB. No unrelated data was removed.

## Reproduce the current adapter test and browser build

```
python3 tools/stage-chromium.py
python3 tools/apply-chromium-patches.py
python3 tools/build-chromium.py --target import_smoke
.cache/chromium/src/out/Crescent/import_smoke fixtures/arc-sidebar.json
python3 tools/build-chromium.py --target extension_import_smoke
.cache/chromium/src/out/Crescent/extension_import_smoke
python3 tools/build-chromium.py
```

`import_smoke` has compiled against Chromium and exited 0 with
`CHROMIUM_IMPORT_PASS`. It covers synthetic sidebar structure, split ratios/focus,
source immutability and malformed input. It does not install extensions or commit
anything to a browser Profile. The parser is shared with the CEF reader adapter.
The staging helper refuses to overwrite direct edits or unknown files.

`extension_import_smoke` also builds and exits 0. It inventories synthetic
Chromium 156 extension metadata per Profile, preserves disabled state and flags
entries requiring review. It reads no installed extension data and installs no
packages; native verified installation and permissions remain separate work.

The full `chrome` target compiled successfully. Selected extension/split and
Profile-isolation probes pass on the locally built browser. Its log is
`build/chromium-build.log`. Generation/build commands are in
`tools/build-chromium.py`, with settings in `tools/chromium-args.gn`.

The current settings are a component development build with symbols omitted,
local execution and six parallel jobs on this 16 GiB host. They are not shipping
or benchmark settings. The helper removes inherited CLT `SDKROOT` and external
include/library overrides only for its child processes. It keeps Chromium's
supported compile deployment target and separately sets `mac_min_system_version`
to 15.4, as described in upstream `build/config/mac/mac_sdk.gni`.

DCHECKs are built in but not fatal (`dcheck_is_configurable = true`): a failed
Chromium DCHECK is logged at ERROR and kept as a crash report, and the page or
browser carries on, because the development build is also the QA app used for
real browsing. Pass `--enable-features=DcheckIsFatal` to make them fatal for a
test run. The expensive DCHECKs are off (`enable_expensive_dchecks = false`).
CHECKs are always fatal. See docs/releases.md for the crashes that led to this.

The settings also carry Crescent's privacy build arguments: feature defaults
come from Chromium's shipping defaults instead of the field-trial testing config
(`disable_fieldtrial_testing_config`), no Google API keys are compiled in, and the
hidden Hangouts services component extension is left out. The wrapper refuses to
build an out dir whose `args.gn` differs from `tools/chromium-args.gn`. To change
settings in place, rerun with `--update-args`: it prints the diff, saves the
previous `args.gn` as `build/chromium-args.previous-<time>.gn`, keeps the out dir
(so only what the new settings affect is rebuilt), needs the full start floor and
cannot be combined with `--incremental-only`.

The build requires 25 GiB free to start a new output directory, or 17 GiB to resume
an existing build, and stops its process group below 15 GiB.
For a small edit on an existing build, `--incremental-only` accepts a 16 GiB
starting floor only after verifying a dry-run plan with at most 100 Ninja actions.
The dry run forces `NINJA_STATUS=[%f/%t]` so inherited formats cannot disguise the
total action count. Unknown output or a larger plan is rejected; the 15 GiB
running stop remains. Thirteen Python tests include a real 101-action regression.
These are operational limits, not guarantees that a complete build will fit. The
host had about 47 GiB available before compilation. Chromium's renderer sandbox
and isolation remain enabled. No copied service keys or owner credentials are used.

After a successful browser build:

```
npm run test:runtime
npm run test:profiles
```

The harness passes on the upstream Chrome for Testing 157.0.8103.50 control and
the locally compiled Crescent browser. It creates only a
new task-owned Profile and local MV3 fixtures to test native two-pane splits,
content scripts in both panes, scripting/storage and tab navigation. Web Store
installation, direct Arc extension import and complete extension parity remain
additional gates. See `research/chromium/native-browser-layer.md`.

## Development app packaging

```
python3 tools/package-macos-dev.py
```

For a separately addressable QA app:

```
python3 tools/package-macos-dev.py --qa --output 'build/qa/Crescent QA.app'
```

On the release Mac, add `--identity "Developer ID Application: Minyu Gao (RKS6P2346W)"
--team-id RKS6P2346W` (its keychain unlocked first) so macOS stops asking for the login
keychain password after every new build; `tools/install-qa-app.py` refuses an ad-hoc
QA build unless `--allow-adhoc` is passed. See docs/signing.md.

`--qa` changes the copied main/helper/framework bundle identifiers from the
development prefix to `com.crescentbrowser.macos.qa`, selects `Crescent QA` as its
default application-data directory, and signs the result again.
Every packaged copy is named so that it never looks like the release in the
Applications or Open dialogs: its `CFBundleName` and `CFBundleDisplayName` are
`Crescent Dev` (or `Crescent QA`, with the suffix after `--qa-suffix`), a raw
development build and a packaged dev copy keep their data in `Crescent Dev`, and
`--output` refuses the file name `Crescent Browser.app`, which belongs to the
release. `tools/install-qa-app.py` installs the QA copy as
`~/Applications/Crescent QA/Crescent QA.app` and moves an older copy there named
`Crescent Browser.app` to the Trash. Tests still use
an explicit fresh synthetic user-data directory. The distinct identifier avoids
Launch Services choosing an old development build. Verify the launched executable
path as well as the identifier. Current native QA used an identical signed copy
in a task-owned folder under `~/Applications`: Downloads launches encountered
macOS access/helper failures. No macOS privacy or sandbox settings were changed.

### Moving to the Crescent Dev data folder

Raw development builds used to keep their data in `~/Library/Application Support/Crescent`, the release's folder. Patch 0002
now sets `Crescent Dev`. Two things to do once on a Mac that built with the old patch:

- **The Chromium tree.** A tree patched with the old 0002 has `<string>Crescent</string>` under `CrProductDirName` in
  `chrome/app/app-Info.plist`, so the new 0002 does not reverse or apply there. Either undo the stack with the patch files it
  was applied with (the old commit's copies), then apply the new stack; or change that one line by hand before using the new
  patches (run from the tree's `src` folder):

  ```
  sed -i '' '/<key>CrProductDirName<\/key>/{n;s|<string>Crescent</string>|<string>Crescent Dev</string>|;}' chrome/app/app-Info.plist
  ```
- **The data.** Data a development build wrote into `~/Library/Application Support/Crescent` stays there. If that folder was
  made by a development build (not by a release), quit every Crescent copy and rename it to `Crescent Dev`. Never rename a
  folder a release has used. Hand-installed development copies named `Crescent Browser.app` need packaging again with
  `--output '.../Crescent Dev.app'` (the `tools/two-mac-qa` scripts now look for `~/Applications/Crescent Dev/Crescent Dev.app`).

`node tools/chromium-stash-qa.mjs` starts synthetic loopback pages and prepares
a read-only tab-observer/content-script extension in the temporary directory. It
prints the URLs, extension path and isolated Profile path; launch those through
Cua, then exercise pin, navigate away, close, reopen, unpin/repin and restart.
The observer's `discarded` field supplements native UI proof that a retained pin
is unloaded. Stop the fixture server when done. The runtime fixture does not
launch the browser or trigger UI commands.

This copies the app into `build/dev/Crescent Dev.app`, places component dylibs
inside `Contents/Frameworks` using existing rpaths, and ad-hoc signs nested code
and the app. Strict codesign verification covers the bundle and every component
library. It refuses existing output paths; `--output` selects another new path
(never one named `Crescent Browser.app`).
Only generated browser code/resources are copied, with no Profile data.

Packaging requires `out/Crescent/crescent-chrome-build.json`, written atomically
only after `ninja chrome` succeeds. The build records the pinned revision, patch
hashes, tracked source diff, staged Crescent adapter, GN settings, and hashes of
the app and component libraries. Packaging verifies these against the current
inputs and outputs before copying, then derives its receipt from that manifest.
Changing a patch or pin without rebuilding, replacing a binary, or lacking a
successful build manifest causes packaging to stop. An older build can obtain a
manifest by rerunning `python3 tools/build-chromium.py`; an up-to-date incremental
build is sufficient. No manifest is inferred from a pre-existing app bundle.

Build and packaging helpers share an exclusive output lock. Any build invocation
that reaches generation invalidates the old manifest, including smoke targets and
`--generate-only`; run the `chrome` target last before packaging. Do not manually
edit or build the checkout concurrently. These local manifests are consistency
checks, not signed supply-chain attestations for upstream dependencies.

Focused regression checks: `python3 -B tests/build_manifest_test.py` and
`npm run test:core` (the latter includes retained-shell recovery/view tests).

This is a self-contained development bundle, not a notarized or production release.
Component settings and upstream icons remain unsuitable for shipping or benchmarks.
Launching the raw component build through Launch Services exposed a privacy denial
for external libraries in Downloads and slow code validation. No privacy grant,
Gatekeeper exception or sandbox-disabling flag was used. Executable-based runtime
probes passed; native launch behavior is recorded separately from API results.

## Building on Windows

The tools run on Windows, but no Windows build of Crescent has been completed with them yet. On a Windows 11 x64 PC
(16 threads, 32 GB) the preflight found the toolchain, the unit tests of the tools passed, and `build-chromium.py` ran
`gn gen` against the pinned Chromium source. A sync, staging, patching and a finished compile through these scripts were
tried only against stand-ins for depot_tools, GN, Ninja and the Chromium source.

### Toolchain

- Visual Studio 2026 (18.x) with the C++ desktop tools and the ATL and MFC components.
- Windows SDK 10.0.28000.0 with "Debugging Tools for Windows".
- Git, and Python 3 from python.org. The `python` and `python3` that a new Windows has on `PATH` only open the Microsoft
  Store.

`tools/chromium-preflight.py` looks for Visual Studio in the folder named by `vs2026_install`, then in
`%ProgramFiles%\Microsoft Visual Studio\18\*`, then through `vswhere.exe`; and for the
SDK in `WINDOWSSDKDIR`, then in the registry, then in its default folder. The checkout and build scripts set
`vs2026_install`, `GYP_MSVS_OVERRIDE_PATH` (the same folder), `WINDOWSSDKDIR`, `DEPOT_TOOLS_WIN_TOOLCHAIN=0` (use the installed toolchain) and the Git settings
`core.longpaths=true`, `core.autocrlf=false`, `core.filemode=false` for their own processes only. When running depot_tools
or GN by hand, set them yourself.

### A short path for `.cache`

Chromium's file paths are long. Keep the cache in a short folder and point `.cache` at it with a directory junction, which
needs no administrator rights (with `.cache` not yet there):

```
New-Item -ItemType Directory D:\crescent-cache
New-Item -ItemType Junction -Path .cache -Target D:\crescent-cache
```

On Windows the tools resolve the junction and work in `D:\crescent-cache`, and measure free space on that drive.

### Disk

The scripts need 75 GiB free to start a source sync (30 GiB to resume one) and 25 GiB to start an output folder (17 GiB
to resume). The 15 GiB floor covers only the source sync loop and the GN and Ninja runs that `build-chromium.py` watches:
those are stopped below it, while the depot_tools bootstrap, the hooks, staging and patching are not watched. These are
the macOS limits; what a Windows checkout and build really take has not been measured, so leave far more.

### Speed

Run the build at normal priority. At below-normal priority Windows starves it: on an 8-core PC one test file took 39 seconds
instead of 1.2 (2026-12-22).

Microsoft Defender scans the files a build opens. Excluding only the cache folder (Settings > Windows Security > Virus &
threat protection > Manage settings > Exclusions) is a choice for the PC's owner; the tools never change it. How much time it
saves has not been measured.

### Commands

In PowerShell, from the repository root. `.cache\depot_tools` must be a depot_tools checkout at `depotToolsRevision` of
`tools/chromium-target.json`; no script creates it (the first two commands after `$py` were not run as written).

```
$py = "$env:LOCALAPPDATA\Programs\Python\Python312\python.exe"   # your Python

git clone -c core.autocrlf=false https://chromium.googlesource.com/chromium/tools/depot_tools.git .cache\depot_tools
git -C .cache\depot_tools checkout (Get-Content tools\chromium-target.json | ConvertFrom-Json).depotToolsRevision

& $py -B tools\chromium-preflight.py          # readyToBuild must be true
& $py -B tools\checkout-chromium.py           # read-only check
& $py -B tools\checkout-chromium.py --fetch   # sync and hooks; log in build\chromium-sync.log
& $py -B tools\stage-chromium.py
& $py -B tools\apply-chromium-patches.py
& $py -B tools\build-chromium.py              # log in build\chromium-build.log
```

The build uses `tools/chromium-args.windows.gn`, which is `tools/chromium-args.gn` without the two macOS keys and with
`target_cpu = "x64"`; `tools/check_args_preset.py` keeps the two in step. `--jobs` defaults to 6 and may go up to the
number of processors; how many this PC's 32 GB allows has not been measured. The result would be
`.cache\chromium\src\out\Crescent\chrome.exe` with its libraries. There is no Windows packaging step.

## Future source updates and integration

`tools/checkout-chromium.py` is read-only by default; `--fetch` runs a pinned sync
with hooks disabled. It refuses modified checkouts and unrelated configurations.
A fresh sync requires 75 GiB free, recognized resume requires 30 GiB, and the
running sync stops below 15 GiB. To update after staging, preserve any direct edits
and use `python3 tools/stage-chromium.py --remove` before syncing, then restage.
Do not run source sync or stage removal during a build.

The native vertical-tab/Cmd+D and macOS branding patches are applied. Cmd+D
pin/unpin and the left-side tabs were observed in a synthetic native UI test.
Single-pin stash close/discard/reopen and saved-URL session persistence now pass
native QA. Broader stash UI, Spaces, folders and three/four-pane layout still
require integration with actual browser services.
Codecs, DRM, signing/notarization, secure updates and per-platform CI remain gates.

### Moving to another Chromium build

The plan is `docs/plans/chromium-rebase.md`. The tools, in the order a move uses them (none of them changes the checkout
until the step that says so):

1. `python3 tools/rebase_chromium_patches.py merge --to <tag> --work build/rebase/<tag>` carries the patch stack onto the
   new tag, file by file, with a 3-way merge. It fetches the tag (depth 1) into the checkout's object store and changes
   nothing else there. It writes `build/rebase/<tag>/merged/<path>` (with `<<<<<<< crescent-patched` markers where both
   sides changed the same lines) and `report.json`: per file the owning patch and the status (clean, conflicted with line
   ranges, deleted upstream, both added, binary on both sides), the upstream headers Crescent's own code includes that
   changed, and the version constants of the cookie, history, login and web-data databases. Resolve the conflicts in
   `merged/`, and plan a manual port for each file deleted upstream.
2. `python3 tools/apply-chromium-patches.py --reverse` undoes the whole stack as one unit (`--reverse --check` only
   verifies that it can be undone); `python3 tools/stage-chromium.py --remove` removes the staged overlay.
3. `python3 tools/bump_chromium_pin.py --version <v> --milestone <n> --channel <Channel> --write` moves
   `tools/chromium-target.json` (and, for Stable and Extended builds, `tools/chromium-tarball.json`). Without `--write` it
   only shows the change; a build of another milestone is refused unless `--milestone` names it. `--latest` takes the
   newest build of the pinned milestone and channel.
4. `python3 tools/checkout-chromium.py --fetch` syncs, then
   `python3 tools/rebase_chromium_patches.py install --work build/rebase/<tag>` writes the resolved files (it refuses unless
   the checkout is at the report's commit and unmodified, and no marker is left), and
   `python3 tools/export-chromium-patches.py` regenerates the area patches. It keeps the Windows patches (`0020`, `0021`);
   if they no longer come off the merged files it says so and writes nothing, and `--fold-windows` then puts their edits
   into the area patches.

Tests: `tests/rebase_chromium_patches_test.py`, `tests/bump_chromium_pin_test.py`, `tests/patch_stream_test.py`.

## Measuring startup and memory

`tools/benchmark_browser.py` is the shared harness of `docs/plans/startup.md` and `docs/plans/memory.md`. It runs a built
app on a temporary copy of a profile folder and writes one JSON report. The folder you name is never changed and must
hold no links (Chromium's `Singleton*` links are left out of the copy):

```
python3 tools/benchmark_browser.py --app '<Crescent Browser.app>' --profile-template <empty folder> --out a.json
python3 tools/benchmark_browser.py --app A.app --compare-app B.app --profile-template <folder> --out ab.json
python3 tools/benchmark_browser.py --compare old.json new.json
```

- Startup: the debugging endpoint, then Chromium's `Startup.` histograms, also reported from process creation.
- Memory: the summed physical footprint of the processes it started (RSS is kept for continuity). The memory plan's
  method is `--tabs 10 --discard 8 --settle 300 --samples 6`; `--reason external` measures the ceiling.
- `--compare-app` runs the two builds alternately, 30 runs each by default. `--launch open` starts the app through
  launchd instead of exec.
- Each run records the conditions. A run with the screen locked, a thermal warning, a backup or memory pressure is
  marked invalid and kept.
- The pages are `tests/fixtures/bench-pages` (`python3 tools/make_bench_pages.py` writes them) on loopback. No other
  host resolves, and Arc is never launched.

The module docstring documents the report's schema. Tests: `tests/benchmark_browser_test.py`.

Primary build instructions:
https://chromium.googlesource.com/chromium/src/+/refs/tags/157.0.8103.51/docs/mac_build_instructions.md
