# Windows and Linux: what is shared, what is macOS, what has not been tried

Crescent's browser layer is Chromium's own cross-platform `chrome/` code plus Crescent's overlay and patches. This page
says how much of that overlay depends on macOS, from `python3 tools/portability_audit.py` (a map of markers, run
2026-11-23), and what has and has not been checked. **No Windows or Linux build of the browser has been made or run.**

## The map

216 files in `chromium/crescent` (C++, Objective-C++, mojom and the Start Page's web files):

| Class | Files | What a port does |
|---|---|---|
| carry no macOS marker | 159 | Written against Chromium's views, prefs and tab-strip APIs; expected to compile, not verified |
| Objective-C++ (`.mm`) | 7 | `floating_sidebar_mac`, `keychain_startup_mac`, `now_playing_mac`, `settings_platform_mac`, `source_safe_storage_mac`, `tab_switcher_mac`, `sidebar_shortcut_smoke`: each needs a Windows and a Linux counterpart (or a no-op with the feature declared unavailable) |
| macOS frameworks or Chromium's macOS helpers | 23 | `#if BUILDFLAG(IS_MAC)` already guards most; the rest need guarding |
| the Command key | 27 | Shortcuts use ⌘ (Arc's keys). On Windows and Linux Ctrl takes its place; the catalog (`settings_shortcut_catalog.h`, `keyboard_parity.cc`) has to map it, and wording that says "⌘" has to follow |
| macOS paths and tools | 19 | Arc's and other browsers' data folders (`import_sources.h`), the keychain files, quarantine, `~/Library` |
| POSIX-only calls | 4 | `flock`, `<unistd.h>`: replaced with Chromium's `base` equivalents |
| already guarded for Windows/Linux | 5 | |

The edits to upstream Chromium files are nine patches. `0007-macos-shell-integration.patch` (364 added lines, 39 of
them macOS-looking) is the macOS shell and is replaced per platform; the others touch shared code (tabs, views, search,
downloads, the engine) and have `IS_MAC` in only a handful of lines (0004: 1, 0006: 2, 0008: 4).

## What is platform independent

- The sidebar's model and rules (`native/core`, the `*_policy.h` headers), tested by smokes that need no windowing system.
  CI builds and runs the core model tests on Ubuntu, macOS and Windows for every push to `main` (the full matrix; pull
  requests run Ubuntu only).
- The Hub (`packages/hub`, Node 22): protocol, service and client; Node runs on all three. Only macOS over loopback has run it.
- The release tools are macOS tools by nature (codesign, notarization, DMG); a Windows installer and a Linux package would
  be new tools with the same plan, policy and update-manifest ideas.

## What is macOS only by nature, and what to do about it

- **Import on Windows** (written 2026-12-23, not yet built or run): on by default. Each source's folder under
  `%LOCALAPPDATA%` or `%APPDATA%` is in `import_sources.h` (Arc's inside its package folder; Comet's and Dia's are not
  known, so they are only chosen by hand). Passwords are not imported and nothing encrypted is decrypted: a PC reads the
  plain files only, and says what it left. A file the running browser holds (Chromium's current session file, or Arc's
  sidebar file) is reported, and the rest still comes: quit that browser to bring everything. Of `Local State` and the
  settings files only the Profile names and extension records go on to the parser, never a key or token. A file is read
  only if it really lies in the chosen folder. Page icons are left out while the browser is writing them or has a
  write-ahead log beside them. Linux has no source folders yet.
- **The Keychain namespace** (`keychain_namespace`) protects Crescent's own safe-storage key on macOS; Windows and Linux have
  their own Chromium mechanisms and need their own design.
- **Now Playing, the floating sidebar's window level, the ⌃Tab switcher's event tap, the Dock click** are macOS
  mechanisms; each needs its platform's equivalent or is unavailable there.
- **Default browser registration, quarantine of downloads**: platform services.

## What a first port would take, in order

1. Build `chrome` for Linux (the same patches, a Linux args file), fix what the compiler finds; the 159 unmarked files are the
   ones to expect least from, the 7 Objective-C++ files and `IS_MAC` blocks need stubs.
2. Map ⌘ to Ctrl in the shortcut catalog and the wording; check the vertical tab strip's window caption logic and the
   page bars' drag points and window buttons (`crescent/page_bar_window.cc`, `page_bar_mac.mm`).
3. Run the same smokes (`sidebar_policy_smoke`, `settings_actions_smoke`, `theme_smoke`) and the CDP checks on Linux, then Windows.
4. Replace the macOS-only mechanisms or declare them unavailable, one by one, with the Settings page saying so.

## Not verified

Everything about the browser on Windows and Linux, including extension support in the vertical tab strip, the split view,
window dragging by the page bars, downloads and the Library. Android and iOS are separate projects (Chromium's Android
and iOS front ends are different code) and are not started; the Hub's protocol is the shared part.
