# Browser import rework — plan

Status: draft, revised after a Fable 5.2 code-reading review (see
"Review changes" at the end). Branch `feature/import-rework`.

## Why the current importer fails

Reading the committed importer (`chromium/crescent/browser_import*.cc`,
`imported_state.cc`, `imported_pages_view.cc`, `browser_import_view.cc`)
against a structure-only dump of a real, current Arc install (keys, types and
counts only; no titles, URLs or names were read out):

1. **Arc Spaces lose every pinned and unpinned page.** Current Arc writes each
   Space's roots in `newContainerIDs` as pairs of an object and an id:
   `[{"pinned":{}}, "<id>", {"unpinned":{…}}, "<id>"]`. The parser prefers
   `newContainerIDs` but requires the kind to be a string, so every root is
   rejected as `invalid-root`. Only Favorites (`topAppsContainerIDs`) survive.
   The real install has 1,629 tabs, 111 folders, 9 splits, 7 root containers
   and 3 Easels across 3 Spaces; almost none would arrive.
2. **Imported pages are not native.** Pins go into a JSON catalog preference
   (`crescent.imported_library`) shown as a paged "Imported pages" list. They
   are not pinned tabs, folders or Favorites in the sidebar, so the user sees
   an almost empty Profile.
3. **The source must be quit.** Any `SingletonLock` aborts the import, but
   Arc, Chrome and Dia are normally running. Their sidebar and session files
   are written atomically or append-only and can be read safely from a copy.
4. **Space identity is dropped.** Only Space names are kept; Arc's icon
   (`customInfo.iconType`: emoji or SF Symbol) and colour theme
   (`customInfo.windowTheme`) are ignored. Profiles get no emoji or colour.
5. **Feature-gated.** `CrescentBrowserImportPreview` is off by default.
6. **Fragile capture.** 16 MB per file / 64 MB per snapshot, plus decode
   caps; any size or mtime change during capture aborts everything. Not the
   cause for a typical Arc sidebar (a few MB), but heavy libraries and live
   Chromium session files hit it.

The uncommitted QA16–QA19 attempt (Gecko SQLite bookmarks, more fixture
shapes) kept this architecture and was reverted; a local backup branch keeps
it for reference.

## Goals

- Every source Profile becomes a Crescent Profile (new, or merged into a
  chosen existing one) with its **name, emoji and colour**.
- Every Space becomes a Crescent Space with its **name, icon and colour**.
- Every **pinned page** becomes a native pinned tab in the right Space and
  **folder** (nested), in source order; **Favorites** go to the Favorites
  grid; a pinned **split** becomes a folder holding its panes; renamed pins
  keep their names.
- Optional: unpinned ("Today") tabs, bookmarks (into a per-source folder),
  extensions (Web Store reinstall list, existing flow).
- Works while the source browser is running; never writes to source data.
- Fast on large libraries: imported pins are created **unloaded** and load on
  first activation. Budgets (prototyped before the writer milestone):
  2,000 pins materialize in under 5 s, relaunch and sidebar rebuild stay
  under 1 s, memory under 400 MB extra. If unmet, materialize per Space on
  first visit instead of all at once.
- Safe to repeat: re-import updates the same items (stable identities), never
  duplicates; one-click undo removes Profiles the import created.
- On by default (the flag is removed).

Not in this PR: Arc Easels/Boosts, history, cookies (never), saved passwords
(added later on request, owner decision 2026-11-16: see "Safety and privacy"), Dia's
encrypted `tabs.db` beyond what its Chromium session exposes, Gecko containers.

## Architecture

Three stages with plain data between them; each is testable on its own.

1. **Capture** (`browser_import_files.cc`, browser process, blocking pool):
   read the needed files with the existing no-follow descriptor walk into
   memory (64 MB per file, 256 MB per import), file by file; nothing is
   written to disk. Lock files are ignored for reading. A file that changes
   while read is retried; a live Chromium session file is decoded up to its
   last complete command (a truncated tail is normal, not an error). Each
   file is sent to the sandboxed decoder separately (no single giant mojo
   string), and from `Preferences` only `extensions.settings`, the Profile
   name and colour keys are kept. Inputs per source:
   - Arc: `StorableSidebar.json`, `User Data/Local State`, per-Profile
     `Bookmarks`, `Preferences`, `Secure Preferences`, newest `Sessions/Session_*`.
   - Chrome / Dia: `Local State`, per-Profile `Bookmarks`, `Preferences`,
     newest `Sessions/Session_*` (SNSS, existing decoder).
   - Zen / Firefox: `profiles.ini`, per-Profile `zen-sessions.jsonlz4` /
     `sessionstore.jsonlz4` (existing mozLz4 decoder), `places.sqlite` for
     bookmarks only if time permits (else JSON backups in `bookmarkbackups/`).
2. **Normalize** (`browser_import.cc`, pure functions, sandboxed decode as
   today): source files → one `ImportSnapshot` per source Profile:
   `profile {key, name, emoji, color}`, `spaces[] {key, name, icon, color}`,
   `nodes[] {key, parent, space, kind: tab|folder|split, title, url,
   section: favorite|pinned|today|bookmark, order, custom_name}`,
   `bookmarks`, `extensions`, `issues[]`. Node identity is
   `hash(source install, source Profile, source item id)`: no Space, path or
   folder component, so moving items in the source never duplicates them.
   Per-source mappers:
   - **Arc**: walk `sidebar.containers[].items/spaces` pair arrays; accept
     both `containerIDs` (string kinds) and `newContainerIDs` (object kinds,
     `pinned` / `unpinned`); resolve `itemContainer.containerType.spaceItems`
     roots; tabs from `data.tab.savedURL` with `title` (custom name) vs
     `savedTitle`; folders from `data.list`; splits from `data.splitView`
     (children = panes); skip `easel` with an issue. Space → Profile via
     `profile.default` / `profile.custom._0.directoryBasename` (also the
     legacy flat form). Favorites per Profile from `topAppsContainerIDs`.
     Icon: `iconType.emoji_v2`/`emoji` as is; SF Symbol names mapped to an
     emoji table (fallback: default dot). Colour: `windowTheme`
     `primaryColorPalette.midTone` (sRGB floats → `#RRGGBB`), second stop
     from the background gradient when present.
   - **Chrome / Dia**: Profiles from `Local State.profile.info_cache` (name,
     `profile_highlight_color` / avatar fill colour); pinned tabs, tab groups
     and splits from the last session; bookmarks.
   - **Zen**: workspaces → Spaces (name, icon emoji, theme gradient colours);
     essentials → Favorites; pinned → pins; Zen folders/groups → folders.
   - **Firefox**: pinned tabs → pins in one Space; bookmarks.
3. **Write natively** (`browser_import_writer.cc`, new). Two parts:
   - **Import record** (durable, per target Profile pref
     `crescent.import_record`): source token and digest, the normalized
     Spaces/folders/pins (ids, titles, URLs, order, section), created ids, and
     tombstones. It is the source of truth until pins are materialized, so a
     crash, a "restore last session" start or a failed first open never loses
     the import. It never stores the source path.
   - **Materializer**: when a window of that Profile exists (opened through
     the same-window handoff, or already open for a merge), it creates every
     recorded pin that is not yet live as a **restored, unloaded** pinned tab
     (`chrome::AddRestoredTab` with one restored `NavigationEntry`, not
     selected, stash state set — the path session restore already uses for
     unloaded pins), in Favorites → Space → folder order, then marks the
     ids materialized. From then on Chromium's session persistence owns them.
     Pins the user later unpins or closes become tombstones, so re-import
     never resurrects them. Before writing pins it writes:
     - `crescent.workspace_registry`: Spaces with `name`, `icon`, `color`.
     - `crescent.sidebar_folders`: names sanitized with `NormalizeSpaceName`,
       depth clamped to 32, the 2,048-folder cap respected (overflow
       flattened into the parent with an issue), imported collapsed. Each
       folder keeps its place among its list's pins (`before_pin` and `slot`,
       `crescent/sidebar_outline.h`, since 2026-11-17), so Arc's interleaving
       of folders and pins survives.
     - Profile name (`ProfileAttributesStorage`), `crescent.profile_emoji`,
       and theme Afterglow with the Profile colour.
     - Bookmarks into a "Imported from <Browser>" folder with merge-safe
       UUIDs (rewrite of `import_bookmarks.cc`, which today writes into the
       real bar/Other roots).
     - Today tabs (optional) as unloaded unpinned tabs in their Space.
   - **Splits**: a pinned Arc split of two pages stays a split view, at the
     top of its Space or inside a folder (its panes become pins there, joined
     natively once; since 2026-11-17). A split of three or four pages becomes
     a folder named after the split holding its panes in order, and the review
     says so.
   - **Merge** into an existing Profile appends Spaces and pins, skipping ids
     already live or tombstoned. **Undo**: a created Profile is deleted; a
     merge removes only recorded ids the user has not edited since import.
   - **Catalog removal** needs Chromium patch work, listed as its own
     milestone: `crescent_stash.cc` writes the catalog on every pin change,
     the sidebar hides pins whose identity is in the catalog, bookmarks and
     undo/open ownership read the catalog. An existing catalog is migrated
     into an import record (then materialized) on first launch.

## Icons

Space and Profile icons are limited today to 30 fixed emoji
(`space_icon_policy.h`); anything else reads back empty. The allowlist is
widened to any single emoji grapheme (validated, length-capped), for both
Space and Profile icons, so imported emoji survive; SF Symbol names map to
emoji.

## Per-Space colour

Crescent themes are per Profile today. Arc colours are per Space. Add an
optional `color` (and `color2`) to each Space record; Afterglow uses the
active Space's colours for the sidebar gradient when set, falling back to
the Profile preset. Other themes ignore it. The Space switcher and Library
cards tint their dots with it.

## UI

Settings › Profiles › Import (and onboarding's import step):

1. Pick a browser (detected installs listed first; "Choose folder…" for
   others). No need to quit the source.
2. Preview: one row per source Profile with name, emoji, colour, and counts
   (Spaces, pinned, Favorites, folders, Today, bookmarks, extensions), plus
   any issues in plain words. Per row: import as a new Profile (default) or
   into an existing one; checkboxes for Today tabs and bookmarks.
3. Import → progress → "Open <Profile>" hands the window over (same-window
   Profile switch). Undo stays available in Settings.

## Safety and privacy

Read-only on source data; copies live in a private temp folder deleted after
normalize. No cookies or history. Saved passwords only when the person ticks
"Also import saved passwords" (owner decision 2026-11-16): the Login Data files
are parsed in the sandbox with passwords still encrypted, decrypted in the
browser with the source's Safe Storage key, and added to the new Profile's
password store. Untrusted JSON/SNSS/mozLz4
parsing stays in the existing utility-process decoder with size/depth caps.
Diagnostics contain counts and reasons, never titles or URLs.

## Testing

- **Real-shape fixtures**: synthetic Arc/Chrome/Dia/Zen/Firefox sources that
  reproduce observed structures — object and string roots (both lists
  present), `itemContainer` roots, nested folders, splits with a 4-number
  `itemWidthFactors`, Easels, missing `savedTitle`, several Arc Profiles via
  `profile.custom` (one missing on disk), emoji and SF-Symbol icons, colour
  themes; a truncated live Chromium session file; a generated 5,000-item
  sidebar.
- **`browser_import_smoke`**: normalize every fixture; assert per-Profile
  counts, order, nesting, Favorites, splits-as-folders, names/emoji/colours,
  identity stability when items move between Spaces, tombstones, undo of a
  merge. A Python reference checker of the fixture expectations runs in CI
  without a Chromium build.
- **Writer/materializer browser checks**: open the imported Profile through
  `HandOffToProfile` and assert pin count, unloaded state, Space, folder and
  Favorite under default startup, "restore last session", after a crash
  before first open, and after restart; merge into a Profile with an open
  window; catalog migration.
- **Performance**: 2,000-pin materialization, relaunch, sidebar rebuild and
  memory against the budgets above.
- **Live QA (CUA, QA build, disposable Crescent data folder)**: import the
  owner's real Arc while it runs, and real Chrome and Zen/Firefox where
  installed; verify every source Profile and Space, pin counts per Space,
  folders, Favorites, emoji/colours, unloaded pins, re-import without
  duplicates, undo, restart. Evidence records counts only, no personal
  titles, URLs or screenshots of personal pages.

## Milestones (commits in this PR)

1. Capture rework (running sources, per-file transport, truncated sessions)
   and the Arc mapper fix with real-shape fixtures, smoke and CI checks.
2. Unloaded-pin prototype and budgets; icon allowlist widening.
3. Import record, materializer and native writer (Profiles, Spaces with
   icon/colour, folders, Favorites, pins, splits-as-folders, bookmarks
   folder), per-Space colour in Afterglow.
4. Chromium patch series: catalog removal and migration, stash/sidebar
   changes, tombstones.
5. Chrome/Dia and Zen/Firefox mappers on the new snapshot model.
6. Preview/import UI, merge, undo, flag removal.
7. Live QA on the QA build; fixes; docs.

## Open questions

- Arc Easels have no Crescent equivalent: skipped with an issue (proposed).
- Default for Today tabs: off (Arc auto-archives them anyway).

## Progress (2026-11-13)

Done in this PR:
- Arc mapper fix (object-kind roots), Space icons/colours, custom pin
  names, host fallback titles, identity without Space/path, running
  sources, live session tails, larger budgets (milestone 1).
- Widened Space/Profile emoji policy (milestone 2, icons).
- Native writer and materializer: Spaces, folders (splits as folders),
  Profile emoji and Afterglow colour; pins created unloaded in source order
  with folder, name and Favorite; stashed pins stay unloaded through
  session restore and startup; pins persist titles; same-window "Open";
  import on by default (milestone 3, most of 6).
- Chrome/Dia: one Home Space, groups as folders; Zen workspace icon and
  colour (part of milestone 5).

Live QA (owner's running Arc, counts only:
`research/import/rework/qa-real-arc.json`): 1,624 native pins, 120 folders,
3 Spaces with icons; unloaded and titled after relaunch; no crashes.

Also done (2026-11-14): pins are created per Space on first visit and per
folder on first expand (377 pins in 2.9 s at open on the owner's library,
down from 1,624 pins in 88 s); Afterglow follows the shown Space's colours;
folder panel transparent; a re-run with the owner's added Space matches
Arc per Space (`research/import/rework/qa-real-arc.json`).

Not done yet:
- Memory: about 1.4 MB per created pin (each is a renderer-less
  WebContents); 377 pins sit about 544 MB over baseline (target 400 MB).
  Lower needs pins that are not tabs until opened.
- Merge into a chosen existing Profile (a re-import of the same source
  now merges by identity, see below), merge undo, Today tabs option in the
  preview.
- Live QA for Chrome (macOS privacy blocks reading its data folder from
  this session), Dia, Zen and Firefox; fixtures cover them.

## Review changes

A Fable 5.2 review of the first draft, from reading the code, confirmed the
diagnosis and led to these changes: pins are materialized as restored
unloaded tabs from a durable import record (the `pinned_tabs` pref is
navigated at startup and skipped in several startup modes); identity no
longer includes Space or path; tombstones and merge-undo rules; per-file
transport instead of one large snapshot; truncated session tails accepted;
icon allowlist widened; folder limits and non-interleaving stated; splits
become folders; bookmark import gets its own folder; catalog removal listed
as patch work; performance budgets and browser-level startup tests added.

## Code review fixes (2026-11-14)

A high-effort code review of this PR found 13 issues; all are fixed:

- The imported list keeps pages that can never be pins (inert pages, Today
  tabs) even when they sit in a folder that is now native; they move up to
  the nearest listed folder. Empty folders are not listed.
- Only folders that will hold pins (ancestors of saved pages) become native
  folders; Today folders, Today splits and Favorites folders stay in the
  imported list.
- One materializer run per Profile, not per window, so two windows of a
  Profile cannot create the same pins.
- The materializer uses the folder index (no linear scans), skips bookmark
  records and returns at once when no pin is pending.
- Titles and fallback hosts are truncated on UTF-8 boundaries.
- The snapshot sent to the sandboxed parser is capped at 128 MB (mojo's
  message limit is 256 MB; encoded sessions grow by a third), checked on the
  bytes actually sent; the parser timeout grows with size (30 s plus 1 s per
  2 MB).
- The preview says when the source browser was open while it was read.
- Afterglow takes its colours from the Space of the window last activated
  or switched, recorded at that moment; paint no longer walks every window.
  ThemeService is per Profile, so two windows of one Profile share colours.
- A session file's partial last command is accepted and reported
  (`session-truncated-tail`); an empty command anywhere is corruption.
- A re-import of a source that changed since its import (a running browser
  always changes) merges by identity into the Profile imported before:
  new Spaces, folders and pages are added, created and edited items are
  kept, nothing is recreated. Previously this was refused.
- Zen colour channels are read as numbers (fractional values worked
  only when integral before).
- Arc's legacy `containerIDs` is read only when `newContainerIDs` is
  missing or empty, so stale legacy roots are not imported.
- Space icons accept exactly one emoji sequence (keycaps, flags, ZWJ,
  skin tones, tag sequences); `🚀🚀` and `1🚀` are refused.

Tests: `tools/test-arc-import-shapes.py` adds Today folders, an inert page
in a native folder, a stale legacy root, re-import merge and fractional Zen
channels; `workspace_registry_smoke` adds the icon cases.

## Space menu (Arc parity)

Arc assigns a Profile to a Space from the Space's menu. Crescent now has the
same menu, opened from a new Space title row above the pinned tabs (icon and
name, a "⋯" button on hover, right-click; double-click renames) and from a
right-click on any Space icon in the footer switcher (including another
loaded Profile's Spaces):

| Item | What it does |
| --- | --- |
| Change Space Icon… | The existing icon grid. |
| Rename Space… | Renames that Space (not only the first one, as the old command did). |
| Edit Theme Color… | The Space theme editor (below), live on that Space. |
| Set Profile ▸ | Every Profile, the owner checked, then New Profile…. Choosing another Profile moves the Space there: its record (name, icon, colours), its folders, its pinned tabs (unloaded, with names, emoji and folders), its Today tabs (unloaded) and imported pins not created yet. The window then switches to that Profile in place, showing the Space. A Profile keeps at least one Space (a new empty Home replaces its last). Pages keep their addresses, not their logins: each Profile has its own cookies. |
| New Profile… | Names a new Profile and moves the Space into it. |
| New Folder | A folder in that Space. |
| Live Folders ▸ Feed (RSS or Atom)… | A folder that follows a feed: its latest 25 items become unloaded pins, refreshed every 30 minutes while a window of the Profile is open. Items that leave the feed close; pins the user adds stay. No cookies or credentials are sent. |
| Share Space… | Copies the Space's folders and links as a Markdown list. Nothing is uploaded (Crescent has no sharing service). |
| Export "Space" into Folder ▸ | The Profile's other Spaces. The Space becomes a folder (named after it) at the top of the chosen Space, holding its folders and pins; its Today tabs join that Space; the Space is removed. |
| Manage Spaces… | The Library's Spaces page. |
| Delete Space | After confirmation, closes the Space's tabs (they stay in the Archive) and removes it with its folders. Disabled for a Profile's last Space. |

Not in Arc's menu but needed: Arc's other Live Folder sources (GitHub,
Linear) need accounts and are not offered.

Tests: `workspace_registry_smoke` covers the data edits (colour, delete with
folders, last-Space guard, export nesting, adopting a Space into an empty
and an occupied Profile with id remapping).

## Create a Space and the Space theme editor (Arc parity, plus texture)

New Space (the sidebar's `+` menu, the View menu, the Library's ＋) opens
Arc's "Create a Space" panel over the sidebar instead of a dialog: tilted
cards showing the Space's icon, "Create a Space", the icon well (dashed `+`)
and name, the Profile chip with every Profile and New Profile…, an ⓘ about
Profiles, Choose a Theme, then Create Space and Cancel. The new Space exists
and is shown while the panel is open, so its theme previews live; Cancel
returns to the previous Space and removes it. A Space left unfinished by a
crash or quit is marked a draft and removed when a window next opens.
Choosing another or a new Profile moves the Space there on Create.

Choose a Theme (and Edit Theme Color…) opens the theme editor beside it:

- Automatic, light and dark toggles (themes with one look disable them).
- Arc's dotted colour field, with a faint hue band: drag a handle (hue
  across, vivid to pale down); − and + switch between one and two colours.
- Crescent's preset themes as swatches, paged with ‹ ›: Prism, each
  Afterglow, Lumen, Eclipse and Meridian preset. A preset can then be
  customised with everything else here.
- Arc's wave slider (intensity: the horizon glow) and grain dial.
- Crescent's addition, a texture panel: live miniatures of the sidebar in
  Theme, Smooth, Facets, Dots and Ripples.

Every change previews on the Space at once (throttled to about 14 updates a
second) and is saved on the Space's record as its own look: theme, preset,
colours, scheme, intensity, grain and texture. Each Space keeps its look:
switching Space switches the window's theme, and a moved Space takes its
look along. The sliders, dial and colour field work from the keyboard and
expose their values to VoiceOver.

QA (fresh test data folder, by accessibility actions and screenshots):
- The menu shows on the title row and on the footer icons, with items
  disabled where they should be.
- The panel and editor render as described above.
- Dusk + Ripples and Tide + Dots preview live and persist on Create.
- Home keeps Prism after switching back.
- Delete confirms and removes the Space.
- Set Profile ▸ New Profile… creates the Profile and moves the Space with
  its look; the window switches to that Profile in place.

Fixed along the way:
- An accessibility role was missing.
- The icon well's name was empty.
- The panel needed its own layer above the tab list.
- A leaked bubble delegate crashed on the next theme change; the editor now
  owns its bubble widget and delegate.

## Space features: second review and live QA (2026-11-14)

A high-effort review of the Create a Space panel and theme editor found 15
issues. All are fixed; those marked "live" were checked in the QA app.

- Return and Escape act only in the panel's name field. A default button
  and window shortcuts had taken Return from pages and the address field
  (live: a page search with the panel open now searches).
- A panel closed without Create or Cancel removes its unfinished Space;
  start-up cleanup only runs for a Profile's first window (live: closing a
  second window with the panel open leaves no stray Space).
- Switching Space relays out and repaints when the look changes, even
  where ThemeService sees nothing (grain, glow, texture, toolbar, framing)
  (live: Rose with heavy grain vs Prism, both directions).
- "Use Profile theme" returns a Space to the Profile's theme, and an exact
  `#RRGGBB` field is back (live: "zzz" refused, "3366aa" applied, reset).
- Editing another Space's look switches to it first so it previews (live,
  from a footer icon).
- Texture or preset edits keep a Space's imported colours; only chosen
  colours replace them.
- Starting from a theme without grain no longer adds grain (live: Prism +
  Ripples stays at 0%); picking an Afterglow preset from there restores
  Afterglow's grain.
- The panel needs a writable folders pref too (Cancel removes folders).
- Texture tiles follow the system light/dark for Automatic.
- The panel's backdrop lines up with the sidebar (backdrop painting now
  honours its bounds' origin) and is cached; tiles and grain are cached.
- Swatches are rebuilt only when the page changes, so focus stays.
- Create saves a pending look before renaming or moving the Space.
- Previews stay in memory (no pref or ThemeService writes while dragging);
  the look is saved after a short pause or when the editor closes (live:
  the sidebar previews at once, the page colours follow after the pause).
- Repaint/relayout lives in ApplyCrescentTheme; Space lookup is shared; the
  Settings preview uses the same backdrop painter.

Found during live QA and fixed:
- Double-clicking the Space title did not rename (the tab list took the
  second click).
- Live Folders accepted "not a feed" (now a real host is required).
- The `⋯` menu opened left of the button (now below it, as in Arc).
- A moved Space arrived with an extra empty New Tab selected. The first
  moved page is now selected and that tab closes.
- Moved and imported pages restored without a page state, and the renderer
  was killed on load (bad message 332). They now get one, as Chromium does
  for rewritten session entries.
- The Profile picker showed at every start once a second Profile existed.
  Crescent now opens the last window (still a setting).
- Share's Markdown had an extra blank line.

Live checks that passed without changes:
- Escape in the name field cancels and restores the previous Space.
- Deleting the active Space moves the window to another one.
- Export into Folder nests the Space's folders under a folder named after
  it.
- Share copies folders and links.
- A real feed fills a Live Folder named after the feed.
- Set Profile moves a Space to an existing Profile and back, keeping its
  page.

## Open items closed (2026-11-14)

- **Pages after a restart.** Crescent kept Chromium's default start-up
  ("open the New Tab page"), so a restart brought back pins only (from
  Chromium's pinned-tab list) and dropped Today tabs. A Profile not
  reopened at start-up also opened with a fresh New Tab, which is what
  hid a moved Space's page. Crescent now continues where you left off by
  default, as Arc does (still a setting). A window hidden by a Profile
  switch records that in its session and is hidden again after a restore,
  once another window is on screen (it is never the only window hidden).
  Live: two Home windows and a Work window all came back; Home hidden
  behind Work at quit came back hidden, with its Today page there when
  switched to.
- **Live Folders in every window.** Each window of a Profile keeps its own
  unloaded copy of a Live Folder's pins. The folder stores its items
  (`{id, url, title}`), so a window opened later fills in from them about
  20 seconds after it opens, without fetching the feed again; a window
  restored with some of the items is left alone. A refresh only adds items
  new to the feed, so a pin the user closed stays closed; items that leave
  the feed close in every window. A feed that cannot be read is tried
  again after 5, 10 and 20 minutes, then every 30, instead of waiting
  30 minutes. Live: a second window showed a new Live Folder's pins;
  deleting the folder closed them in both windows; a slow feed that timed
  out at first filled in on a later try.
- **Delete Folder.** The folder `⋯` menu has "Delete Folder…": it asks
  (naming the folders inside it and the pins that close), removes the
  folder with every folder inside it, and closes their pins in every
  window. Imported pins of those folders not created yet are retired so
  they do not reappear outside a folder. Deleting a Live Folder stops its
  feed requests. Live: empty folder, Cancel, a nested folder (its subfolder
  went, a sibling stayed), and a Live Folder of 20 pins with one of them
  the active tab (the window moved to another tab).
- **Pins stay unloaded across restarts.** With the whole session now
  restored, Chromium would have loaded pins opened before the restart in
  the background. Every restored pin that is not a window's selected tab
  now comes back unloaded, as in Arc.

## Import re-run on the QA build (2026-11-14)

A fresh import of the owner's running Arc into a new disposable data
folder (the earlier import folder untouched), counts only
(`research/import/rework/qa-real-arc.json`, `rerun2026-11-14b`):
- Preview: 1 Profile, 4 Spaces, 1,751 items, 6 issues (3 Easels, 3 inert
  pages), as before plus the one new item.
- Saved pages per Space 549, 582, 1 and 496, the same as the previous
  run; 4 Space icons, 3 colours; 119 folders (the second Space's one
  folder that holds no saved pages stays in the imported list).
- Relaunch with the new default: the imported Profile's window shows and
  the onboarding window it replaced comes back hidden; 0 of 1,001 created
  pins are loaded, including one opened before the restart; the window
  took 20 to 35 seconds to appear; no crashes.


## Import progress and fill speed (2026-11-14)

What you see while an import runs:
- **Import sheet:** a bar under the status line. It animates while the
  source is read and parsed ("Reading 3 MB of Spaces, folders and pages in
  the isolated parser…"), then steps through each Profile: create, add
  Spaces and folders, save the import record, add bookmarks, save, publish
  ("Profile 1 of 2 · Adding bookmarks…" when several are selected).
- **Onboarding:** the import step's bar is fed by the sheet's step for each
  Profile (with its name as the row's status), animates while the sheet is
  still reading, and is announced with its percentage.
- **Sidebar:** while a Space's imported pins are created, "Adding imported
  pins · 175 of 494" and a thin bar sit under the Space title (runs under
  100 pins finish at once and show nothing).

Live on the owner's Arc (counts only): the reading bar shows for about a
second and a half; writing a Profile takes about 0.2 s, so its steps pass
too fast to see; the sidebar row counts up while a Space fills.

Making the fill fast enough to be worth watching:
- Pins are created in batches of 25 (was 100), a frame apart, so the
  window keeps responding and the row moves; each sidebar refresh costs
  about 20 ms.
- Chromium's contextual searchbox (New Tab page and address bar) rebuilt
  an observer for every tab on each tab added or removed, so adding N tabs
  cost O(N²): 78% of fill time. It now adds or drops only that tab's
  observer.
- The close-tabs command check looked up every pin's Space on each tab
  insertion; pinned tabs are now skipped first (they are never closed by
  it).
- Session restore refreshed the sidebar and rewrote the import record
  after every restored tab; it now does both once per window.

Measured on the same import:

| | Before | After |
|---|---|---|
| First Space, 377 pins | 3 s, window blocked up to 1.3 s at a time | 2.4 s in 0.1–0.2 s steps |
| Second Space, 494 pins (window already holding 377) | about 30 s | 7.7 s |
| Relaunch with 871 pins until the window shows | 24.7 s | 11.5 s |

After a relaunch, 870 of 871 restored pages stay unloaded; the one loaded
page is the window's selected tab.

## Crashes seen during QA (2026-11-12 to 2026-11-14)

The QA builds check every DCHECK, so a failed check quits the app with the
macOS "quit unexpectedly" dialog. Every crash report and Crashpad dump from
these days was read and matched to the code (39 reports, 34 of them crashes, 19 kinds):

| Crash | Cause | Status |
|---|---|---|
| Scrolling the sidebar folder list (2 on 11-14, both open windows) | The list's ScrollView has no layer (it paints onto the sidebar); on macOS ScrollView hands trackpad scrolls to the compositor anyway and fails `scroll_with_layers_enabled_`. Reproduced: one scroll quit the app. | Fixed here: the folder list scrolls itself (clamped; at either end the sidebar scrolls). Live: scrolls both ways, no crash. |
| Tab menu check while macOS validates menus (11-13) | Crescent filters command targets to the shown Space; with the active tab outside it (mid-switch) the list was empty, `WillContextMenuGroup` failed a DCHECK and read past the end. macOS validates menus whenever the menu bar is read (accessibility tools too). | Fixed here: the invoked tab is kept when the filter empties the list. |
| Label text on a see-through layer (3, the last 11-14 00:07) | Subpixel text in the sidebar folder panel. | Fixed in 74cd616 (four minutes later). |
| Accessible name before role: "Space: Home", "Favorites and pinned tabs" (4) | Name set before role. | Fixed in 8270138 and 7dd88af. |
| Focusable view without a name (11-14) | The Create a Space icon well. | Fixed in 8270138. |
| Theme change after closing the Create a Space panel (11-14) | Leaked bubble delegate. | Fixed in 8270138. |
| "Restore pages?" after a crash (11-13) | No anchor while the toolbar was hidden. | Fixed in 7dd88af; live: shown after a crash, no second crash. |
| Download quarantine callback at shutdown (11-13) | Callback dropped unanswered. | Fixed in 7dd88af. |
| Space icon dialog with no modal type (2) | Dialog created without a modal type. | Fixed in 7dd88af. |
| Tab drag pinning a tab mid-drag (2) | Pin change during a drag. | Removed with the drag rework (pins change on drop). |
| Older import and toast checks (11-12) | Ephemeral Profile order, unregistered pref, file checks on the UI thread, session parsing off its sequence, toast colour, contextual tasks button. | Fixed in later commits on this branch; none recur. |

Not crashes: five macOS icon faults from Chromium's "Create shortcut"
(logged by AppKit, the app keeps running) and several diagnostic dumps
written without quitting (for example after a renderer was stopped).

## Sidebar footer Space icons (2026-11-14)

After a large import the footer icons were too big and a row of Spaces
could not scroll. Now, as in Arc:
- Icons are about 12 pt on 28 pt targets, 32 pt apart; a Space without an
  icon shows a small dot (the dot before the first icon in the report was
  the Space "Home" from the default Profile, which has no icon).
- More Spaces than fit scroll sideways with a two-finger swipe or a wheel
  anywhere on the footer (the swipe moves the icons instead of switching
  Space there; elsewhere in the sidebar it still switches Space). The
  scrollbar stays hidden, there are no edge lines, and the shown Space's
  icon is scrolled into view after a switch or rebuild.

Live (seven Spaces in two Profiles, a 240 pt sidebar): the row scrolls both
ways on the footer without switching Space; a sideways swipe over the
folder list still steps to the previous Space; switching to the last Space
brings its icon into view.

## Row spacing, empty Favorites, page icons and hover previews (2026-11-15)

Written and staged against the checkout; not yet built or tried live, because
the build needs 17 GB free and the disk had less. The first build after this
merge must run `sidebar_header_smoke`, `favicon_import_smoke` and
`workspace_registry_smoke` and the QA steps below.

- Rows: sidebar rows (tabs, folder pins, imported pages) are 34 pt tall, as in
  Arc.
- Empty Favorites: a dashed "Drag to add Favorites" card with a star and the
  line "Favorites keep your most used sites and apps close". Its ✕ hides the
  card (pref `crescent.favorites_hint_dismissed`); the drop band then shrinks
  to 8 pt and grows to 32 pt while dragging.
- Icons for pages never opened: the import reads the source browser's
  Favicons database read-only (Arc, Chrome and Dia), inside the sandboxed
  parser, from memory (`sqlite3_deserialize`). Each page gets its own icon,
  else another icon from the same host; bitmaps near 32 px are preferred,
  and the database, icon count, image size and side are capped. Icons are
  stored with `MergeFavicon`, so pages without history rows also get one.
  Unloaded tabs then fetch the stored icon; folder pins and imported-page
  rows look it up, with a globe until then. A re-import into the same
  Profile adds only the icons.
- Hover previews (Arc's "Previews: Glance"): hovering a Favorite of Gmail,
  Outlook mail, Google Calendar, Outlook Calendar, GitHub, Notion, Linear or
  Figma for half a second opens a 360×460 live view below it, signed in as
  the Profile, in a mobile layout. Mail and calendars get a "+" for a new
  email or event. It closes shortly after the pointer leaves both the tile
  and the preview. A preview that closes stays loaded, hidden, for 45 seconds
  from the moment it closed (each on its own timer, whatever else is shown), so
  hovering it again before then shows it at once. When a page is requested the
  hidden previews are cut to the newest one, so at most two are hidden between
  requests, each for at most 45 seconds. The one on screen is never dropped. If
  the timer runs late, a hidden preview past its 45 seconds is not shown again:
  it is dropped and the page loads fresh.
  While the Mac is short of memory (moderate or critical pressure) every hidden
  preview goes when the signal arrives, and a preview that closes goes at once.
  (2026-12-15, `memory/stage1-pressure`, not yet built.) A click
  that goes to a page opens it in the Favorite's own tab, which comes to the
  front (2026-11-28, as in Arc); ⌘-click opens a new tab. Forms and what the
  page does by itself stay in the preview; a form sent to a new window, and a
  new window that would keep a frame's sandbox, are not opened.

QA to run: rows and the empty card; ✕ and the drop band; an import into a
throwaway folder to check icons on unloaded pins, folder pins and the
imported pages list; a preview on a Gmail and a Calendar Favorite in a test
Profile.
