# Crescent Browser

[![Crescent Browser: the everyday fast browser you can customize to your needs, on Mac and iPhone](docs/assets/readme-hero.png)](https://crescentbrowser.com)

Crescent Browser is an open-source Chromium browser with a vertical sidebar, Spaces
for every part of your day, separate Profiles and split view. It is built to be an
everyday browser you can customize to your needs, and to keep your library in sync
through a Hub you run yourself or through Crescent Cloud.

Website: <https://crescentbrowser.com> · Downloads: [Releases](https://github.com/Crescent-Browser/crescent-browser/releases/latest)

## Download

The current release is **v0.1.6**, for macOS and for Windows. Compare the file's SHA-256
with the checksums on the release page. Crescent checks for updates itself and installs
them when you restart (on Windows from the release after v0.1.6 on).

- **macOS 15.4 or later on Apple silicon:** the installer is signed with a Developer ID
  and notarized by Apple. Open the DMG and drag **Crescent Browser** into Applications.
- **Windows 10 and 11 (x64):** run the `.exe`. It installs for your account only. It is not
  signed yet, so Windows shows "Windows protected your PC": choose More info, then Run
  anyway. It can't be made the default browser yet.

A Linux version is not available yet. Each release's notes list what changed.

## What it does today

- **Sidebar, Spaces and Profiles:** pinned tabs, Favorites, folders and a Today list,
  grouped into Spaces with their own colours and themes, and separate Profiles for
  work and personal browsing.
- **Peek, split view and Little Crescent:** open a link in a card over your page,
  put two pages side by side, or open a small window for a quick page.
- **Import from your current browser** (Settings → Profiles → Import from Browser…, or
  during the first-run Welcome). What comes across depends on the browser:
  - **Arc:** Spaces with their icons and looks, folders, pinned pages, Favorites and the
    pages that were open. Easels are skipped.
  - **Chrome, Brave, Edge, Vivaldi, Opera, Dia, Comet and other Chromium browsers:**
    bookmarks, tabs from the last session, and your extensions, which Crescent lists for
    you to review (it fetches the current Chrome Web Store package and shows its
    permissions before installing). Tabs that Dia keeps only in its own tab store can't be
    imported.
  - **Zen:** workspaces, pinned tabs and open tabs. **Firefox:** open tabs. Their bookmarks
    and history stay behind.
  - **A Crescent export file**, to move a Profile to another Mac or restore it.
  - Safari and other browsers that aren't based on Chromium or Firefox can't be imported yet.

  The importer reads the source browser's files read-only and parses them in a sandboxed
  process. Cookies, history and payment data are never read, and saved passwords (from
  Chromium-family browsers) come across only if you choose to bring them.
- **Sync across your Macs:** through a Hub on your own Mac (free) or through Crescent
  Cloud (hosted; see [plans](https://crescentbrowser.com/pricing.html)). Your library is
  end-to-end encrypted. Cookies and site storage never sync.
- **Make it yours:** [themes, your own settings files and keyboard
  shortcuts](docs/manual/README.md), Boosts that change how a site looks in one Profile,
  the Archive and Snoozed tabs.
- **Crescent Mobile:** an iPhone companion app for reading, sharing and pinning to your
  Profile. It is built from [`ios/`](ios/README.md) and distributed through TestFlight.

What Crescent sends over the network on its own is listed in
[docs/privacy.md](docs/privacy.md).

## Repository layout

| Path | What is in it |
|---|---|
| `chromium/crescent/`, `chromium/patches/` | Crescent's code for Chromium's `chrome/` layer, and the patches to Chromium files |
| `native/core/` | The portable C++ core: the tab, Space and Profile model, sync, config, updates and the Arc importer |
| `packages/` | The Hub, the sync protocol, Crescent Cloud's plans and hosting, and the Safe Browsing proxy |
| `ios/` | Crescent Mobile for iOS |
| `tools/`, `release/` | Build, packaging, signing and release scripts |
| `docs/` | The user manual, design notes, the privacy contract and release procedures |

## Tests

Requirements: Node 22.13+, CMake 3.21+, Ninja and a C++20 compiler.

```
npm test
npm run test:core
npm run test:sync
```

These need no npm dependencies and do not read installed browser data.

## Building the browser

Crescent builds a pinned Chromium release (the version is in
`tools/chromium-target.json`) with its own patches, on macOS with full Xcode. A build needs 25 GiB of free disk to start. The
steps, the pinned sources and the disk guard are in
[docs/chromium-build.md](docs/chromium-build.md).

```
python3 tools/stage-chromium.py
python3 tools/apply-chromium-patches.py
python3 tools/build-chromium.py
```

`python3 tools/package-macos-dev.py` assembles a self-contained, ad-hoc signed
development app at `build/dev/Crescent Dev.app`. It is not a release, and it refuses to
overwrite an existing app (use `--output` for another path). Do not point it at the
profile of a browser you use every day. How official releases are built, signed,
notarized and published is described in [docs/releases.md](docs/releases.md) and
[docs/signing.md](docs/signing.md).

## Security

Report vulnerabilities privately; see [SECURITY.md](SECURITY.md).

## License

Crescent's own code is under the [MIT License](LICENSE). Chromium and other third-party code keep their own licenses; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Every file in `chromium/crescent/` is listed in [`chromium/crescent/PROVENANCE.json`](chromium/crescent/PROVENANCE.json) with its provenance (original code under the MIT header, derived from a Chromium file with that file's notice, derived from Apache-2.0 code, or a bundled third-party work). `node tools/check-provenance.mjs` checks every header against the manifest and `--fix` rewrites only the leading license comment; `npm test` runs it. The patches in `chromium/patches/` modify Chromium files, and each of those files keeps the license it carries upstream: mostly the Chromium BSD license ([`chromium/LICENSE.chromium`](chromium/LICENSE.chromium)), with a few Blink files under Google, Apple or Igalia BSD-style notices and one under LGPL-2.0-or-later ([`chromium/LICENSE.LGPL-2.0`](chromium/LICENSE.LGPL-2.0)). [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) lists them patch by patch.
