# Crescent

Implementation has started. This workspace contains a portable C++ tab/Space/Profile
model, native Chromium importer adapters, a compiled Crescent development browser,
an experimental CEF shell, and a SQLite operation journal for the personal Hub.

**This is not a daily-use browser or release candidate.** The CEF experiment compiles,
but its runtime probes currently fail. Stock CEF also fails the required combination
of split panes and full Chrome extension APIs. The production direction is Chromium's
full `chrome/` browser layer. Its browser target now compiles and passes selected
MV3/native split and Profile-isolation probes. The first native UI has left-side
tabs and Cmd+D pin/unpin. Complete Arc stash, Spaces, folders and import integration
remain unfinished. The native Chromium sidebar parser passes synthetic tests.
See `research/reviews/opus-plan-review.md` and `docs/implementation-status.md`.

## Tests

Requirements: Node 22.13+ (node:sqlite is experimental in Node 22), CMake 3.21+,
Ninja and a C++20 compiler.

```
npm test
npm run test:core
```

These require no npm dependencies and do not read installed browser data.

## Full Chromium build

Xcode 27.2 and its Metal toolchain are installed. Build preparation and the pinned
release are documented in [docs/chromium-build.md](docs/chromium-build.md).

```
python3 tools/stage-chromium.py
python3 tools/apply-chromium-patches.py
python3 tools/build-chromium.py --target import_smoke
.cache/chromium/src/out/Crescent/import_smoke fixtures/arc-sidebar.json
python3 tools/build-chromium.py
```

The full `chrome` target and native parser smoke tests pass. `npm run test:runtime`
and `npm run test:profiles` use fresh test data, a mock keychain and loopback
fixtures. Both pass on the branded local browser and upstream reference control.
Build output is in `build/chromium-build.log`; the helper keeps compilation local,
limits parallel jobs and stops below 15 GiB free disk space. Applied UI patches
are documented in `chromium/patches/README.md`.

`python3 tools/package-macos-dev.py` assembles a self-contained, ad-hoc signed
development app at `build/dev/Crescent Browser.app`. It refuses to overwrite an
existing app; use `--output /another/new/Crescent\ Browser.app` for another package.
This is not a notarized release. Do not use source-browser profiles with it.

The current QA package is [build/qa/Crescent Browser.app](build/qa/Crescent%20Browser.app),
built with `--qa --output 'build/qa/Crescent Browser.app'`. The native window has
left-side tabs and Crescent menu/title labels; Cmd+D toggles native pinning.
Single-pin close/discard/reopen and saved URLs across quit/session restore pass
native Cua QA. See [the QA receipt](research/chromium/stash-native-qa-result.json).
Broader stash UI, Spaces/folders and complete import are still required.

## Native experiment (macOS arm64)

```
python3 tools/bootstrap-cef.py
npm run build:native
open build/native/native/bootstrap/Debug/Crescent.app
```

Run the binary from the workspace to keep development state under `.data/`, or pass
`--crescent-data-dir=/absolute/task-owned/path`. No existing browser Profile is used.
The app is ad-hoc signed for development, not notarized or approved for distribution.

The CEF shell implements a sidebar, URL/search entry, lazy tab views, pin/unpin,
separate Profile contexts, two-pane views and a selected-file Arc import dialog.
Those UI paths are **not yet verified end to end**. Its extension control probe is:

```
npm run test:cef-runtime
```

This starts a temporary loopback-only fixture server, launches a fresh test Profile,
and checks extension content-script/storage behavior. Current result: **fails**.
Do not describe Chrome extension support or direct extension import as implemented.

## Import boundary

The current importer accepts a user-selected `StorableSidebar.json` copy. It stages
and validates supported Profile/Space, nested folder, Today and split records, then
merges them into Crescent state. It does not yet import Favorites, themes, history,
shortcuts, credentials, cached pages or installed extensions. Unknown variants are
reported; malformed graphs are rejected. The fixture adapter is preliminary and
needs more source-version coverage. A completed one-click Arc import is still required.

## Hub boundary

`packages/hub/journal.mjs` is an offline storage component, not a running service.
It persists opaque envelopes and idempotent receipts with SQLite transactions.
Transport authentication, signature verification, device pairing, client encryption,
mobile clients, Cloudflare hosting and browser integration are not implemented.
Never expose this module as an unauthenticated network API.

No deployment, publishing, domain purchase or source-browser modification has occurred.
Crescent's own code is under the [MIT License](LICENSE). Chromium and other third-party code keep their own licenses; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Every file in `chromium/crescent/` is listed in [`chromium/crescent/PROVENANCE.json`](chromium/crescent/PROVENANCE.json) with its provenance (original code under the MIT header, derived from a Chromium file with that file's notice, derived from Apache-2.0 code, or a bundled third-party work). `node tools/check-provenance.mjs` checks every header against the manifest and `--fix` rewrites only the leading license comment; `npm test` runs it. The patches in `chromium/patches/` modify Chromium files, and each of those files keeps the license it carries upstream: mostly the Chromium BSD license ([`chromium/LICENSE.chromium`](chromium/LICENSE.chromium)), with a few Blink files under Google, Apple or Igalia BSD-style notices and one under LGPL-2.0-or-later ([`chromium/LICENSE.LGPL-2.0`](chromium/LICENSE.LGPL-2.0)). [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) lists them patch by patch.
