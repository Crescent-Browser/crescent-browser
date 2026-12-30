# Sidebar rows: one fast row layer for the sidebar and the Spaces page

Status: **the speed work stopped on 2026-12-18 (section 14): PRs 1, 2a, 2b-1, 2b-2a, 2b-2b slice 1 and PR 3 slice a landed; the rest of PR 2b-2b and PR 3 (slices b, c, d) are parked.** Design of 2026-12-16 below. Based on PR #5's head (cd675a1c, the Spaces page cards with sidebar-like rows). Nothing here is built yet. The measurement tooling is `tools/sidebar-latency-harness.mjs` and the bench driver `chromium/crescent/sidebar_bench.{h,cc}` (built into every build, run only with its switch; PR 1 of the sequence below).

Owner report (2026-12-16): pins, folders and Today tabs are "a bit slow to respond to clicks". Asked: rebuild the left panel with a better structure if needed, share that layer with the Library's Spaces page, and fix latency now so it does not grow as features are added.

## 1. Measurements

### Method
- **Build:** PR #5's head plus one measurement-only commit (not for merge). It adds:
  - `TRACE_EVENT0("views", "Crescent.*")` scopes on the hot paths: `RefreshSpaces`, `FilterSpaceNode`, the folder panel's `Rebuild`, `BlockKey`, `AppendFolder`, `UpdateSnoozed` and `UpdateImportedPages`, `RefreshSpaceSwitcher`, the Library page's rebuild, `LoadPageIcon` and the pin row's click.
  - A QA switch, `--crescent-sidebar-bench`. The bench driver's source is `chromium/crescent/sidebar_bench.cc`.
- **Seed:** the switch seeds a fresh synthetic Profile the way an import does. It creates Spaces and folders in prefs, then pins and Today tabs through `AddUnloadedSpaceTabs`, so the tabs are unloaded until opened.
  - Every third folder is nested inside the one before it.
  - `collapsed=50` shuts half of the shown Space's folders.
  - No real browser data is involved.
- **Driver:** the build drives its own sidebar.
  - Input is synthetic `ui::MouseEvent`s sent to the browser `Widget` (`Widget::OnMouseEvent`, the path native events take), at the centre of a row found by class and accessible name.
  - Space switches call `SwitchSpace`. Background changes are pref writes (`RenameSidebarFolder`, as a phone or Hub apply does) and two pages whose titles change every second.
- **What each sample records:**
  - **handled:** time inside the synchronous dispatch.
  - **first frame:** the first frame presented after the input (`RequestSuccessfulPresentationTimeForNextFrame`).
  - **idle:** when the main thread went idle (six posted hops in a row each run within 1.5 ms).
  - **frame after idle:** the frame presented after the follow-up work.
- **Trace:** `tools/sidebar-latency-harness.mjs` records a Chromium trace over CDP. Categories: `views, ui, toplevel, cc, viz, benchmark, latencyInfo, input, browser, disabled-by-default-devtools.timeline`. It sums the main thread's scopes inside each sample's window.
- **Machine:** the Mac mini (Apple M6, 12 cores, 16 GB), window 1280×900. Another agent's Chromium builds were running the whole time (load average 9–12), so absolute numbers are higher than on an idle Mac. The ratios between scales, and which scopes dominate, are what to read.
- **Presentation floor:** a hover at small scale takes 0.4 ms to handle and its first frame comes at **35 ms**. That is this setup's input-to-present pipeline. Anything above about 35 ms in "first frame" is main-thread work.
- **Scales:**
  - *small:* 1 Space, 12 pins, 3 folders, 6 Today tabs (19 tabs).
  - *large:* 4 Spaces, 500 pins, 80 folders, 100 Today tabs, 8 Favorites (601 tabs in one window).
  - *Today-heavy:* the same 600 tabs as 100 pins and 500 Today tabs, with every folder shut. In *large* the open folders push the Today list below the window, so this mix was used to click Today tabs at 600 tabs.
  - Each scale ran on a seeded Profile, then on the same Profile after quitting and restoring the session.

### Results (medians; p90 in brackets; ms)

| Interaction | small: first frame | 600 tabs: handled | 600 tabs: first frame | 600 tabs: main thread busy until |
|---|---|---|---|---|
| Hover a pin row | 35 (41) | 5 | 73 (90) | 46 |
| Click a loaded pin (in a folder) | 55 (83) | 76 | 213 (394) | 177 |
| Click an unloaded pin | 54 (139) | 104 | 371 (583) | 361 |
| Open or shut a folder | 38 (43) | 29 | 136 (175) | 107 |
| Click a loaded Today tab | 58 (64) | 48 | 88 (118) *(Today-heavy)* | 63 |
| Switch Space | — (one Space) | 167 | 538 (826) | 525 |
| Switch Space *(Today-heavy)* | — | 120 | 170 (204) | 145 |
| Background rename, another Space's folder | — | 10 | 119 (137) | 84 |
| Background rename, a folder far off-screen | 39 (52) | 8 | 102 (142) | 74 |
| A background pin's title changes once a second | 18.6 ms of main thread per second | | | **116 ms per second** (one 40–50 ms stall per change) |
| Library → Spaces page opens | 868 | 519 | 1305 | 1017 |
| Background rename while the Spaces page shows | 53 (60) | 10 | 283 (471) | 236 |

The restored Profile gave the same picture: loaded pin 217, unloaded pin 383, folder 183, Space switch 600, hover 73.

A later *large* run used the driver with `Reveal()`, which scrolls a row into view before hovering it, so no sample was skipped. The mini was a little less loaded. First frame, then main thread busy until:

| Interaction | First frame | Main thread busy until |
|---|---|---|
| Loaded pin | 146 | 120 |
| Unloaded pin | 217 | 210 |
| Folder | 104 | 80 |
| Hover | 70 | 42 |
| **Loaded Today tab** | **118** | **92** |
| Space switch | 405 | 415 |
| Rename in another Space | 81 | 52 |
| Spaces page rename | 173 | 142 |

The ranking of the costs below did not change.

**Startup.** Inserting 600 unloaded tabs took 4.5 s in batches of 150. Each batch was slower than the last: 0.40, 0.96, 1.32 and 1.77 s. Per tab, that is 2.7 ms with no tabs open and 11.8 ms with 450 open, because the work per insert grows with the tab count. Restoring the 600-tab session:
- `RefreshSpaces` ran **653 times**, about once per restored tab.
- The folder panel was rebuilt 43 times.
- The main thread was busy for 2.6 s.
- The bench's first task was due 3 s after the panel was made, and ran at 5.6–6.2 s.

### Where the time goes (600 tabs, per interaction, from the trace)

1. **Whole-window layouts of a vertical tab strip that holds every tab of every Space.** Chromium's vertical strip has a `TabView` for each of the 600 tabs. The tabs of other Spaces are hidden children (`kSpaceHidden`), but they are still children of the pinned and unpinned containers, and the containers' layouts walk them. One layout of `VerticalTabStripRegionView` costs **22–46 ms** at 600 tabs and about 1.5 ms at small scale. Each click causes two to four of them:
   - `Browser::OnActiveTabChanged` makes the BrowserView lay out synchronously. It takes 25–61 ms of a pin click, of which 21–49 ms is that layout, almost all of it in `VerticalTabStripRegionView`.
   - `RefreshSpaceSwitcher` → `space_icon_views.cc` `Queue` → `Rebuild` calls `PreferredSizeChanged()`. That forces `Widget::LayoutRootViewIfNecessary` from a posted task (23–36 ms) on every `RefreshSpaces`, even when the Space bar did not change.
   - The next frame lays out again (`ScheduledActionSendBeginMainFrame`, about 30 ms).
   - A **hover** costs 5 ms to handle and then a 32 ms layout. Showing the row's trailing "−"/"×" button on hover invalidates layout up to the BrowserView.
2. **Folder blocks rebuilt from scratch for state changes.**
   - `CrescentFolderPanel::Rebuild` rebuilds a top-level folder's whole block whenever its `BlockKey` changes. The key includes each pin's active and selected flags, title, URL, loaded state and opened time. So clicking a pin rebuilds its folder: `RemoveAllChildViews`, then new `LabelButton`s, `BoxLayout`s, ink drops and an icon lookup per row. That costs **35–53 ms** per click or folder toggle, 112 ms for an unloaded pin (2.7 rebuilds as its load state changes), and **350 ms on a Space switch** (16 blocks built new).
   - `BrowserView::OnTabChangedAt` calls `RefreshFoldersPanel` for every change of **any** tab except progress while loading, Today tabs included. A title that ticks in the background costs a 19 ms rebuild plus a 32 ms layout each time.
   - `UpdateSnoozed` and `UpdateImportedPages` rebuild their sections on every pass even when nothing in them changed (3–6 ms).
3. **`RefreshSpaces` on every tab-strip notification.** It runs synchronously from `RootTabCollectionNode::OnTabStripModelChanged`, and the pin row, folder toggle and other callers call it again: **2.6–4 times per click**.
   - Each call walks all 600 tab nodes in `FilterSpaceNode`. For each tab it does `IsTabInActiveSpace`, which resolves the Space id against the registry list twice, plus `TabFolder`, `TabArchiveIdentity` and a snooze parse. It also looks views up by id across the whole window (`PresentedFolderIDs`, `PresentedImportedIDs`, `RefreshFoldersPanel`, the Spaces button).
   - That is 7–8 ms per call at 600 tabs. When visibility flips for hundreds of views on a Space switch, it is **30–45 ms per call** (3 calls, about 100 ms).
4. **The Spaces page rebuilds itself whole.** `RefreshLibrarySpaces` → `RequestRefresh` → `RebuildLibrarySpaces` builds every card and row again. That is 254 ms of main thread for one background rename at 600 tabs, and 1.3 s to open the page.
5. **Smaller costs, for completeness:**
   - Tab title updates themselves (`ScheduleUIUpdate`, 17–25 ms at 600 tabs).
   - Starting an unloaded pin's navigation inside the click (`LoadURLWithParamsForResult`, 7–31 ms, before the activation is drawn).
   - Icon lookups (0.2–1.4 ms per interaction).

   These are **not** significant: the session's selected-Space write (under 0.1 ms per call), theme recomputation on a Space switch (`ApplyCrescentTheme`, 0.1 ms), and `BlockKey` itself (under 2 ms).

The trace also shows `net_error_auto_reloader` retrying the seeded pins' unreachable URLs (`http://127.0.0.1:9/…`). That is an artefact of the fixture and is left out above.

## 2. The current structure

- **Pinned rows.**
  - Loose pins and Favorites are Chromium `TabView`s in `PinnedTabContainerView`. Its patched vertical layout (`pinned_tab_container_view_vertical_layout.cc`) places them between `CrescentFolderPanel`'s blocks (`PlaceBlocks`).
  - The panel (`folder_views.cc`) is a sibling in that container. It holds the Space title row and the import progress row. It inserts one `SidebarFolderSection` per top-level folder, a Snoozed block and an imported-pages block.
  - Folders far from view are swapped for placeholders of the same height (`sidebar_visible_band.h`). That keeps the number of *folder* views down, but not the number of tab views, and a block that is built is rebuilt whole.
- **Today rows** are Chromium `TabView`s in `UnpinnedTabContainerView`, again one for every tab of every Space.
- **One scroller** (`sidebar_list_scroll.h`) scrolls the Favorites, the pins and Today together.
- **Update paths:**
  - Tab-strip changes run `RefreshSpaces` synchronously. Pref changes (`kSidebarFoldersPref`, the registry, the imported library, previews) schedule `Rebuild`.
  - `BrowserView::OnTabChangedAt` schedules `Rebuild`.
  - `CheckSnooze` runs every 20 s and on due timers.
  - `RefreshAll` refreshes every window's Spaces, Library page and Space bar.
- **The Spaces page** (`library_views.cc`, PR #5) builds its own `SpaceRowButton`s from `SpaceOutline()` (`folder_views.cc`). `SpaceOutline()` is already a view-free outline of a Space: the same order as the sidebar, folders, splits, pending imported pins. The page rebuilds every card when anything asks.

The dominant costs are structural: view count grows with *all* tabs, state changes rebuild structure, and refreshes are not coalesced. Patching individual hot spots will not keep latency flat as features are added. The target fixes those three things.

## 3. Target structure

### 3.1 One outline model per window and Space
`SidebarOutline` (a new `crescent/sidebar_outline_model.h`, pure, no browser types) holds a Space's rows as a tree. Each row has:
- `kind`: folder, pin, split, pending imported pin, Today tab, Favorite, or a section header (Snoozed, imported pages, the pin drop row).
- a **stable key**: a folder id, a pin's identity (`TabArchiveIdentity`), a pending row's node id, or a Today tab's handle.
- its parent and its depth.
- **state flags:** active, selected, loaded, asleep, due, open elsewhere, kept, row-button kind.
- its title and an icon key.

`SpaceOutline()`'s ordering code (`AppendOutlineList`, `PlaceFolders`, the sort rules, `sidebar_outline.h`) becomes the model's builder, so the sidebar and the Spaces page cannot disagree about order.

**Inputs.** A `SidebarOutlineSource` per window feeds the models:
- It observes the `TabStripModel` (insert, remove, move, pinned state, `OnTabChangedAt` with its `TabChangeType`), the prefs (`kSidebarFoldersPref`, `kWorkspaceRegistryPref`, `kImportedLibraryPref`, `kFolderPreviews`) and the snooze timer.
- It keeps a **per-tab index**: handle → resolved Space id, folder id, identity, pinned/Favorite/asleep. The index is updated on the events that change those facts, including the `SetTabSpace` and `SetTabFolder` setters, which call it. It is not recomputed by scanning every tab and resolving the registry each time.
- It sorts each change into a **dirty kind**:
  - `kRowState(key)`: title, favicon, loading, audio, active, selected, due or snooze label. Becomes an *update* of one row. Never a rebuild, and never a walk of the strip.
  - `kStructure(space)`: membership, order, folder records, open or shut, pending rows. Becomes a rebuild of that Space's tree and a **diff** against the old flat list.
  - `kSpaceShown`: the window shows another Space. Swaps which model the list shows; the other Spaces' models stay as they are.

**Diff.** `DiffOutline(old_rows, new_rows)` (pure) returns inserts, removes, moves and updates by key, with the indices the list needs. It runs on the flat list after expansion is applied (below).

**Expansion is separate from the tree.** The sidebar flattens with the folder records' open/shut state (`IsSidebarFolderCollapsed`). A Spaces page card flattens with its own `open_` set (PR #5: cards start shut and open in place). `FlattenOutline(tree, expansion)` is pure.

**Coalescing.** `SidebarUpdateScheduler` (one per window) gathers dirty kinds and flushes them in one posted task, so N notifications in a task cause one flush. A flush applies:
- row-state updates directly to the realized row views,
- structural diffs to the list.

`RefreshSpaces` becomes:
- a synchronous part that keeps the window's Space bookkeeping (`state->active`, `last_active`, fillers). It reads the per-tab index, does no view lookup by id, and walks no views;
- a scheduled structural mark.

The selected-Space session write and `ApplyCrescentTheme` run only when the shown Space changed. `RefreshFoldersPanel` becomes "mark structure dirty".

### 3.2 A virtualized, recycled row list
`SidebarRowList` (a `views::View` in the sidebar's one scroller):
- **Geometry from the model, not from layout managers.**
  - Row heights are fixed per kind: page row and folder header `SidebarRowHeight()`, Snoozed's second line, section gaps, the Favorites grid's rows from its column count.
  - The list keeps prefix sums of heights, so `y(index)` and `index_at(y)` are O(log n). Its preferred height is the sum, so the scroller and the Space swipe pictures still work.
  - Changing the open state of a folder updates the sums and shifts the realized rows.
- **Only visible rows have views.**
  - Rows in the viewport plus one screen of overscan are realized from a pool of `SidebarRowView`s. Rows that leave the band go back to the pool and are rebound to another key when needed.
  - Rows that are **held** are never recycled: keyboard focus, a drag source, a menu or popup anchored on the row, an open rename field. This is the same rule as `sidebar_visible_band.h`, which this replaces.
- **`SidebarRowView` is one view per row, painted, not composed.**
  - It paints its background for hover, pressed, active, selected and split shapes, the folder or site icon, the title (one `gfx::RenderText` per row, reused), the trailing chip (snooze time, "n due") and the indent.
  - The trailing "−"/"×" button is **always laid out** and only painted when hovered or focused, and hit-tested by the row. No `SetVisible`, so a hover never invalidates layout.
  - No `BoxLayout`, no `LabelButton` and no ink drop per row: the list's `Layout()` sets the bounds of the realized rows only.
  - Icons come from an LRU by page URL, as PR #5's page-icon cache does. Rebinding a row does not start a favicon query when the icon is cached.
- **State changes repaint one row.** A row-state update finds the realized view by key (a map), rebinds its fields and calls `SchedulePaint()`. If the row is not realized, it only updates the model.

### 3.3 Clicks answer on press
- **On press:** the row sets *pressed* and repaints, inside the event. On release it sets *pending active* (the active background) on itself and clears it from the old active row, so the frame after the click already shows the new highlight. Activation follows in the same task.
- **Activation** (`ActivateTabAt`) stays synchronous. What changes is the work it causes: no rebuilds, one coalesced flush, and a strip whose layout cost does not depend on the tab count.
- **An unloaded pin's navigation** (`LoadStashed`) starts after the activation is drawn, posted after the next presentation. Today its 7–31 ms run before the highlight. If Chromium's own activation already loads a tab that needs a reload, keep whichever order draws the highlight in the first frame. The harness tells.
- **Folder toggle** flips the expansion in the model at once: the list animates nothing and shifts rows, about 1 ms. The pref write follows in a posted task, and pref observers (`QueueImportedPins`, `mac_sync`, the other windows of the Profile) are not on the click's path.
- **Hover** only repaints the row: background, and the trailing button painted.

### 3.4 The Spaces page uses the same layer
- Each `SpaceCard` hosts a `SidebarRowList` in **card style**: the card's theme tokens, no Favorites, no Today, a card-local expansion.
- **A Space of a Profile that has a window** uses that window's live `SidebarOutline`: the same object as the sidebar. Titles, active state and moves show without a page rebuild.
- **A Profile with no window open** gets a read-only model built from what PR #5 reads today (`PendingRowsOfSpace`, the window-pins snapshot). Its rows are not activatable, which is the same as now.
- **Drag and drop keeps PR #5's operations as the only mutation API:** `PlaceSpaceRow`/`PlaceRowInSpace` within a Space, `MovePinToSpaceAt` and `MoveFolderToSpaceAt` across Spaces, `MoveRowToOtherProfile` across Profiles. The list's drag controller only computes `(space, list, before, first)` from model rows and row geometry, as `sidebar_row_drop.h` does now from views.
- `RequestRefresh` no longer rebuilds the page for row changes. The page rebuilds only when the *set or order of cards* changes (a Space added, removed or moved, a Profile loaded or unloaded). `LooksMayHaveChanged` stays as it is.

### 3.5 What must keep working (checklist for every PR)
- **Drag and drop:**
  - `SidebarRowDrag`, the ghost and the drop line stay.
  - Drop zones are computed from model rows plus `y(index)` instead of walking views (`AppendFolderDropZones`, `AppendRowDropZones`).
  - The rules stay pure and unchanged: `sidebar_row_drop.h`, `sidebar_drop_resolver.h`, `pin_row_drag.h` (folders stay put under the pointer), joining to a split (`row_join.cc`, the middle half of a row), dropping on Space icons, auto-scroll near the edges (`sidebar_list_scroll.h` helpers).
  - A drag holds its source row and the rows under the pointer, so they are not recycled.
  - Today rows (PR 3) keep Chromium's tab drag behaviours: reorder, drop into folders or pins, tear-off to a new window, and drop onto another window's sidebar. The "Today" step below lists them.
- **Keyboard:**
  - The realized rows are focusable.
  - Up and Down move by model index, scrolling and realizing the target first. Left and Right shut and open folders. Return activates. Shift and Cmd extend and toggle selection (`ExtendSelectionInSidebar`, `SelectPinRow`).
  - Focus survives every diff: by key, falling back to the nearest visible ancestor as `Rebuild` does now.
- **Accessibility:**
  - The list exposes **every** row, realized or not, as an `views::AXVirtualView` child: role `kTab` (pins and Today) or `kTreeItem`/`kGroup` (folders), name ("Open pin: …", "Expand folder: …"), description ("Unloaded pinned tab"…), expanded or collapsed, selected, `posinset` and `setsize`, and hierarchical level.
  - A realized row's view and its virtual node are the same node to assistive tech. `DoDefault` on an unrealized row activates through the model.
  - Names stay the strings the QA tools and VoiceOver users rely on today.
- **Hover cards and previews:**
  - Pins in folders keep their tooltip.
  - Today rows keep Chromium's hover card. In PR 3, `TabHoverCardController` is driven with the row as anchor and `TabRendererData::FromTabInModel` as data. Today it is driven from `TabView`.
  - Folder previews (`FolderPreviewContents`, `folder_preview_policy.h`) read the model instead of observing the strip themselves, and anchor on the folder row.
- **Today:** Clear Today, archive on close, Today's empty state, the line between pins and Today (`pinned_divider_policy.h`), splits in Today (each page's close button only while shown, `split_row.h`).
- **Favorites:** the grid at the top of every Space, its column count (`kFavoriteColumnsPref`), the hint (`FavoritesHint`), Favorites never listed in folders.
- **Split rows:** one row, hover over all of it, press shows the last shown page (`split_row.h`), stashed and closed panes, the row's painting in `FolderSplitRow`.
- **Snoozed and sleeping pins:** the Snoozed section (header, count, All Snoozed button, folder path line, countdown chip, the 20 s tick). The tick becomes a `kRowState` update of the chips, not a rebuild. Due dots, "n due" pills, waking on open.
- **Imported pins:** pending rows at the end of their folder, the import progress row, creating a collapsed folder's pins on first open (`QueueImportedPins`), kept tabs (`UpdateKeptTabs`).
- **Other:** dim unloaded tabs (`kDimUnloadedPref`), row metrics from Settings (`ApplySidebarMetrics`, per-Profile metrics while another Profile's window is in front), grayscale text on the translucent layer, `MarkSidebarTabRow`, the "open elsewhere" state (`window_pins.cc`), Live Folders, context menus (folder menu on right-click, pin menu, `ShowFolderPinContext`), rename in place, the Space title row.
- **RTL:** rows paint mirrored (`GetMirroredRect`, indent from the leading edge). Hit-testing and drop lines use mirrored coordinates. Left and Right are swapped for folders, and arrow keys on Space cards stay mirrored (`SpaceCardKeyTarget`).
- **Tabs on top** (horizontal strip) is not touched. The row layer is the vertical sidebar only.

## 4. Migration: three PRs, each faster than the last, none losing a feature

### PR 1: stop the storms (no new layer)
Small, low-risk changes to today's code, plus the tooling:
1. **Tooling:**
   - Move `tools/sidebar-bench/sidebar_bench.{h,cc}` to `chromium/crescent/` and add it to the views target's sources (next to `folder_views.cc` in patch 0006).
   - Call `MaybeStartSidebarBench(browser)` at the end of `CrescentFolderPanel`'s constructor.
   - Keep the `Crescent.*` trace scopes listed in "Method" (they cost nothing when tracing is off).
   - The bench only runs with its switch, like `--crescent-import-source-root`.
2. **`RefreshSpaces`:**
   - Coalesce through one posted flush per window. Callers that need the Space bookkeeping now get it synchronously from the per-tab index.
   - Skip `FilterSpaceNode` unless the structure or the shown Space changed. Selection-only notifications, which are most clicks, skip it.
   - Resolve the registry once per pass (a map), not twice per tab. Keep the panel, the imported block and the Spaces button as tracked pointers instead of `GetViewByID`.
   - Pause it during session restore (`SessionRestore::IsRestoring`) and refresh once after, as `PauseSpaceRefresh` already does for imports.
   - Remove the extra calls in the pin row's click and the folder toggle.
3. **Space bar:** `space_icon_views.cc` only calls `PreferredSizeChanged()` when its preferred size changed. Never force `LayoutRootViewIfNecessary` from `Queue`.
4. **Folder panel:**
   - `BlockKey` keeps only structure: folder names, open or shut, sort, placements, membership, splits, pending rows.
   - Active, selected, title, URL, loaded, open elsewhere, due and opened time update the existing `FolderPinButton` (`UpdateState()`: background, label, description, row button, snooze chip) through a key → row map.
   - `BrowserView::OnTabChangedAt` sends row-state updates, not `RefreshFoldersPanel`.
   - `UpdateSnoozed` and `UpdateImportedPages` rebuild only when their inputs' signature changes.
   - `Titles()` walks become a map.
5. **Hover:** the row button is always laid out and only painted when shown, so a hover never invalidates layout.
6. **Spaces page:** `RequestRefresh` compares each card's `SpaceOutline()` with what it shows and rebuilds only the cards that changed. Background changes no longer rebuild every card.
7. **The vertical containers' layouts:** profile one layout at 600 tabs with the harness and Instruments, then make the hidden children cost nothing per pass: skip `IsSpaceViewHidden` children before any size query, and don't invalidate the strip's cached sizes for changes inside the folder blocks. This step is bounded: whatever is left goes away in PR 3.

### PR 2: the outline model and the row list for pins and folders

Split in two, each landing on its own: **2a** (done first) is the pure model, the row list and the Spaces page cards on them (items 1, the model half of 2, and 5 below; results in section 9). **2b** is the sidebar's own pins and folders on the same list (items 3 and 4, and the per-window source and scheduler fed by the tab strip).
1. Add `sidebar_outline_model.h` (tree, `FlattenOutline`, `DiffOutline`), `sidebar_row_list_policy.h` (prefix sums, band, held rows, scroll anchoring) and `sidebar_refresh_policy.h` (dirty kinds and merging), all pure with smokes.
2. Add `SidebarOutlineSource` and `SidebarUpdateScheduler` per window, and make `SpaceOutline()` read the model.
3. `SidebarRowList` replaces the panel's blocks and the loose pinned `TabView`s of the shown Space. Those `TabView`s stay in Chromium's tree, hidden like other Spaces' tabs, until PR 3. Favorites stay Chromium's grid in this PR. The Snoozed and imported sections become row kinds.
4. Drop zones, focus restore, selection and accessibility (`AXVirtualView`) move to the model, and `sidebar_visible_band.h` is retired.
5. The Spaces page cards use `SidebarRowList` (card style) bound to the windows' models.

**2b is split again.** **2b-1** (done: section 10) is the Spaces page's side: per-card input stamps (a card whose folders, registry, window and tabs are as they were is not built again) and virtual accessibility children for the list. **2b-2** is the sidebar's own pins and folders on `SidebarRowList` (replacing `FolderPinButton` rows inside folders, the drag zones that walk views, and the keyboard and selection code), and is where the sidebar targets of PR 2 are met; see section 10 for what the trace says it has to remove. **2b-2 is split once more:** **2b-2a** (section 11) removes what made building and showing folder rows cost a millisecond a view (the tab strip's animating layout recalculated every tab view's place for each view that changed), with no new row layer; **2b-2b** is the painted, recycled rows in the sidebar's folders themselves, landed in slices: **slice 1** (section 12) takes what a trace of the window layout pointed at; the row views, drop zones, keyboard and selection are not moved yet.

### PR 3: Today and Favorites in the row layer; no views for unseen tabs
1. Today rows and the Favorites grid become row kinds of `SidebarRowList`.
2. In vertical mode the sidebar stops showing Chromium's `TabStripView`. Either it is not built for the vertical orientation, or it is built with no tab node views. The person must not be able to tell. Pick whichever keeps patch 0006 smaller after a spike, and do not mix them.
3. Re-home what `TabView` gave Today:
   - the context menu (`TabMenuModel` with the strip's delegate),
   - throbber, alert indicators and audio button,
   - the hover card (3.5),
   - the close button and middle-click close,
   - reorder and drop into pins or folders through `SidebarRowDrag`,
   - tear-off to a new window: detach the `WebContents` and open it at the drop point, as `TabDragController` does, or hand the drag to `TabDragController` at the moment the pointer leaves the window,
   - dropping onto another window's sidebar (`MoveTabsTo`),
   - accessibility `posinset`/`setsize` across pins and Today.
4. After this PR the sidebar's view count is O(visible rows), whatever the number of tabs or Spaces.

## 5. Acceptance targets
Measured with `tools/sidebar-latency-harness.mjs --scale large` on the mini, medians over 10 samples, with nothing else building there.
- "Main thread" means the harness's *main thread busy until*.
- "Frame" means *first frame*, which includes the presentation floor (35 ms here). Re-measure the floor with `--scale small` hover each time.

| | today (600 tabs) | after PR 1 | after PR 2 | after PR 3 |
|---|---|---|---|---|
| Hover: frame − floor | 38 | ≤ 10 | ≤ 5 | ≤ 5 |
| Press → pressed highlight (main thread) | — | — | ≤ 16 | ≤ 8 |
| Loaded pin click: main thread | 177 | ≤ 80 | ≤ 50 | ≤ 25 |
| Unloaded pin click: frame with highlight | 371 | ≤ 150 | ≤ 90 | ≤ 60 |
| Folder open or shut: main thread | 107 | ≤ 50 | ≤ 10 | ≤ 10 |
| Loaded Today click: main thread (Today-heavy) | 63 | ≤ 40 | ≤ 35 | ≤ 20 |
| Space switch: main thread | 525 | ≤ 250 | ≤ 120 | ≤ 60 |
| Background title change | 116 ms/s | no rebuild, ≤ 5 ms each | ≤ 2 ms each | ≤ 1 ms each |
| Background rename in another Space | 84 | ≤ 10, no visible rebuild | ≤ 3 | ≤ 3 |
| Spaces page: background rename | 236 | ≤ 30 | ≤ 5 | ≤ 5 |
| Spaces page: open | 1017 | ≤ 500 | ≤ 250 | ≤ 150 |
| `RefreshSpaces` calls per click | 2.6–4 | ≤ 1 (flushed) | ≤ 1 | ≤ 1 |
| One sidebar layout pass | 22–46 | ≤ 15 | ≤ 10 | ≤ 3, flat in tab count |
| Session restore of 600 tabs: `RefreshSpaces` | 653 | 1–2 | 1–2 | 1–2 |

These also hold as invariants, and are checked from the trace by the harness:
- No `Crescent.FolderPanel.Rebuild` (later, no structural flush) for a title, favicon, loading, active or selected change.
- No `View::Layout*` of `BrowserView` for a hover.

## 6. Test plan
- **Pure smokes**, in the style of `sidebar_policy_smoke.cc`, built and run by the mini's queue like the others:
  - `sidebar_outline_model_smoke.cc`:
    - building from records and pin facts: interleaving by `before_pin`/`slot`, sort rules, folders first, splits as one row, pending and kept rows, Favorites and asleep pins left out, a stale folder id shown at the top level;
    - `FlattenOutline` with record expansion and with a card's set;
    - `DiffOutline` gives the minimal ops for insert, remove, move, re-parent, open/shut (a range of removes) and state-only changes (updates only, no move);
    - keys stay stable across a rename.
  - `sidebar_row_list_policy_smoke.cc`: prefix sums with mixed heights, `index_at(y)` at boundaries, the realized band with overscan, held rows kept, scroll anchoring when rows are inserted above the viewport, RTL mirroring of x.
  - `sidebar_refresh_policy_smoke.cc`: which `TabChangeType`/pref/strip change maps to which dirty kind, and merging (structure absorbs state for the same Space; a Space switch absorbs both).
- **Latency harness:**
  - `node tools/sidebar-latency-harness.mjs --app <CrescentQA.app> --host macmini --scale small|large [--restore]`. It makes a fresh `--user-data-dir` under `~/crescent-qa`, never touches a real Profile, deletes it afterwards and quits the app.
  - It prints the table above per scenario, the costliest scopes per scenario, the idle period's cost per second and the slowest scopes. It keeps `*-bench.json`, `*-trace.json` and `*-summary.json`. `--analyze bench.json trace.json` re-reads saved runs.
  - Each PR's description carries its before/after tables for `small`, `large` and the Today-heavy mix (`--scale spaces=4,pins=100,folders=16,today=500,favorites=8,collapsed=100`), run back to back on the same machine.
- **Feature checks per PR:** the existing QA scripts that drive the sidebar:
  - `chromium-folder-preview-qa.mjs`, `chromium-library-qa.mjs`, `chromium-library-multiprofile-qa.mjs`, `chromium-pin-startup-smoke.mjs`, `chromium-unloaded-restore-smoke.mjs`, `chromium-split-close-smoke.mjs`, `chromium-split-reopen-qa.mjs`, `chromium-clear-today-smoke.mjs`, `chromium-stash-qa.mjs`, `chromium-space-window-smoke.py`;
  - plus a hand pass of the checklist in 3.5 with VoiceOver on, in a right-to-left language, and with tabs on top.

## 7. Notes for the implementer
- The bench's row finder matches accessible names ("Open pin: p0012s0 Bench pin", "Expand folder: f03s0 Bench folder", Today tabs by title). Keep those names, or update `chromium/crescent/sidebar_bench.cc` in the same PR.
- `chromium/crescent/sidebar_bench.cc` is the driver as last built and run (78ea90e on the mini), including `Reveal()`. Without `Reveal()`, the Today rows and some loaded pins in *large* were below the window and those samples were skipped.
- Build only through the mini's queue (`m-build3.sh`). Package a test app inside the same job with `SMOKES='…/pack-live.sh …'`, and launch it with `--disable-features=MacAppCodeSignClone`. The harness does that.

## 8. PR 1 results (2026-12-16, build 7bd4b665 against 4b459024)

Same harness, same mini, run back to back (the mini was building other things, load 6–12, so only the pairs compare). Medians of 10 samples, ms. "Before" is PR #12's head with the bench built in and nothing else; "after" is this PR. *Large* is 600 tabs in one window, *Today-heavy* the 100 pins and 500 Today tabs mix.

| | before | after | PR 1 target |
|---|---|---|---|
| Hover: frame − floor (large; floor is the small-scale hover, 31–34) | 40 | 4 | ≤ 10 |
| Loaded pin click: main thread | 187 | 76 | ≤ 80 |
| Unloaded pin click: frame with highlight | 417 | 104 | ≤ 150 |
| Folder open or shut: main thread | 109 | 69 | ≤ 50 — **missed**: the folder's one block is built again (30–40 ms) and the window laid out once |
| Loaded Today click: main thread (Today-heavy) | 98 | 58 | ≤ 40 — **missed**: one window layout (20–30 ms) is all that is left |
| Space switch: main thread | 586 | 379 | ≤ 250 — **missed**: 14 blocks are built new (190–230 ms), and 60 ms flipping the tab views |
| Background title change | 64–106 ms/s | 5–17 ms/s | no rebuild, ≤ 5 ms each — met on the pin; the Today ticker's own tab still lays the window out (PR 3) |
| Background rename in another Space | 88 | 28 (Today-heavy 34 → 9) | ≤ 10 — **missed** at large |
| Spaces page: background rename | 191 | 77 (Today-heavy 64 → 31) | ≤ 30 — **missed** at large |
| Spaces page: open | single samples of 22–225 (before) and 52–892 (after) ms on identical builds | not changed by this PR | ≤ 500 — **not measurable** with one sample per run |
| `RefreshSpaces` walks per click | 3–4 | 0–1 | ≤ 1 |
| Session restore of 600 tabs: walks over the tabs | 552 (45 folder panel passes) | 2 (5 passes) | 1–2 |
| One sidebar layout pass | 20–40 | 20–28 | ≤ 15 — **not done** (item 7 below) |

What was left, and why:
- **One layout pass of the sidebar still costs 20–28 ms at 600 tabs.** The flex layout of the content area takes 15 ms to propose its layout (the scroller's preferred size, which asks every container for its children) before any child is laid out. A click used to cause two to four of these and now causes one (Chromium's own forced layout in `BrowserView::UpdateUIForContents`); a hover and a refresh no longer cause one. Making the pass itself cheap is PR 3's job: `TabStripView` goes, so there is nothing to ask.
- **A Space switch builds the new Space's blocks from scratch.** That is the "rebuilt whole" the row list in PR 2 removes.
- **A Today tab's title change** still invalidates the window's layout through Chromium's `TabView` (PR 3).


## 9. PR 2a results (2026-12-16, build cbc3a19c against 42a3f53a)

PR 2 is split. **2a** (this section) is the outline model, the row-list geometry, and the Spaces page cards on a painted, recycled row list. **2b** puts the sidebar's own pins and folders on the same list, with the per-window source fed by the tab strip, and is where the sidebar targets of PR 2 (loaded-pin click, Space switch, folder toggle) are met. 2a does not touch the sidebar's folder panel, so those numbers are unchanged by it.

Same harness, same mini, run back to back (the mini had other builds running, load 4–8). *Large* = 600 tabs in one window, three runs each of "before" (42a3f53a) and "after", medians of the three runs' medians, ms. The Spaces page opens once per run, so its row is the median of three single samples.

| | before | after | PR 2 target |
|---|---|---|---|
| Spaces page: open, handled | 173 | 111 | ≤ 250 — met |
| Spaces page: open, first frame | 441 | 364 | |
| Spaces page: background rename, main thread busy until | 55 | 27 | ≤ 5 — **missed** |
| Spaces page: background rename, first frame | 89 | 56 | |
| Rename in another Space (sidebar) | 16 | 15 | ≤ 3 — not 2a |
| Hover: first frame | 35 | 34 | floor |
| Loaded pin click, Space switch, folder toggle, Today click | 57 / 407 / 65 / 58 | 61 / 383 / 62 / 59 | not 2a (unchanged within noise) |

Where the rename's time goes now (trace, *large*): `Crescent.Library.CardRows` 15 ms (building each of four Spaces' rows again from the tab strip: 3.4 ms a card), `SidebarRowList.SetRows` 1.3 ms for all four (one row updated), the sidebar's own folder-panel rebuild 6 ms. Before: `ReplaceCard` 27 ms (145 buttons built again) plus the same walks. What is left is the walk of the strip for each card; 2b's per-window source (a per-tab index fed by the tab strip, so an unchanged Space is not built again) removes it.

Review fixes (after the first review of this PR): Tab goes through the built rows top to bottom whatever their place among the children (`InsertAfterInFocusList` while the list realizes; pointers only); a pin's "−"/"×" is recomputed when the pointer or keyboard arrives and when a tab is replaced, removed, moved, pinned or unpinned, and is a stop of the keyboard and a node of the accessibility tree only while it is drawn (as in the sidebar: with full keyboard access Tab goes row, then the button of the row that has the keyboard, then the next row); the keyboard stays with the row when its button goes away; a press on the button holds its row; the tab feed treats as structure only changes that touch the pinned tabs (the count of pinned tabs differs, or a pinned tab moved or was replaced); the row holding the keyboard, its button, and a pressed row are never given back to the pool; a row that a drop moved is not the anchor that keeps the scroll in place.

Known gaps, for 2b: the accessibility tree's *children order* of the list follows the order the row views were made in, not the rows' order (reordering children would lay the window out again at each scroll step); rows that are not built have no accessibility node (2b's virtual children expose every row); after a refresh the keyboard comes back to a row, not to its button.

Not measured: the Spaces page's scroll (rows are built as it scrolls; no harness scenario scrolls it), VoiceOver, right-to-left, a drag on the page (hand pass needed, see the PR).

## 10. PR 2b-1 results (2026-12-16, build 8419fffe against b1d7d742)

Same harness and mini as section 9; *large*, three runs each, medians of the runs' medians, ms.

| | before | after | PR 2 target |
|---|---|---|---|
| Spaces page: background rename, main thread busy until | 31 | 17 | ≤ 5 — **missed** |
| Spaces page: open, handled | 112 | 78 | ≤ 250 — met |
| Spaces page: open, first frame | 362 | 362 | |
| Sidebar: loaded pin / Space switch / folder toggle / far-folder rename | 62 / 310 / 67 / 56 | 63 / 380 / 67 / 56 | 2b-2; this PR does not touch them (the Space switch ran slower in all three "after" runs, 369–420 against 263–391 ms, with the mini loaded; nothing in this PR runs on a Space switch) |

What changed: a refresh of the page builds only the cards whose inputs differ (`SpacesPage::InputsStamp`: that Space's folder records, the registry, the window the card acts through, and an epoch of the tabs, bumped by tab-strip changes that touch the pinned tabs and by every refresh asked for from outside). A rename in one Space builds one card (`Crescent.Library.CardRows` 15 ms → 3.7 ms in the trace). What is left of the rename is the sidebar's own folder-panel rebuild (3 ms), the one card's walk (3.7 ms) and layout.

Accessibility: each list exposes one virtual child per row that shows (`SidebarRowAX`), in the rows' order, with a child for a pin's "−"/"×"; the row views are out of the tree except while one has the keyboard. Names, expanded state, set position, level and bounds are as the rows have them; "default action" clicks the row (or presses the button), "focus" and "scroll to make visible" scroll it into view. This closes the two gaps of section 9 for the Spaces page. Details that matter on macOS (Chromium 157's `AXVirtualView`): a virtual node hears only the actions it has said it takes (`AddAction`: default action, focus, scroll to make visible), or they go to the list and become a click at its centre; a view with virtual children hides all its real children, so the row that has the keyboard (or its button) is made known as the *active descendant* of its view, pointing at its virtual node; nodes are kept by key and only added, removed or moved as rows come, go or move (a folder toggled by VoiceOver does not replace the node it is on); a press of a button's node is of the button it announced (`PressPinRowButton` does nothing when the page's has become another). Not verified with VoiceOver.

A narrow card (below 212 pt, `SpaceCardChipCompact`) shows its Profile chip as the emoji (or first letter) alone, so the Space's name keeps its room; the full name stays the chip's tooltip and accessible name.

What the trace says about 2b-2 (sidebar): `FolderPinButton`'s constructor body is not where building a folder goes (0.07 ms a row, 26 ms of the 3.2 s of `AppendFolder` in a run of ten Space switches); the base `LabelButton`, the section's layout managers and the window's layout passes are. A painted row built only when it shows removes the first; the window layout (20–30 ms of `VerticalTabStripRegionView` per interaction at 600 tabs) is PR 3's. So 2b-2 is expected to meet the folder-toggle, Space-switch and far-rename targets, and not the loaded-pin click's (the layout is most of its 50 ms).

## 11. PR 2b-2a results (build 9a239190 against 0cc27788)

2b-2 is split once more. **2b-2a** (this section) is what the trace of 2b-1 said to look for: why a folder's rows cost about a millisecond each, and a Space switch about 400 ms. It adds no row layer. **2b-2b** (not done) is the painted, recycled rows in the sidebar's own folders, with the drag zones, keyboard and selection moved onto them; the numbers below are what is left for it.

Same harness and mini, *large*; the two builds were run alternately, seven runs of main and six of this build, on a mini with a load of 8 to 12 (other jobs share it); medians of the runs' medians, ms, the runs' values in brackets. "Main thread" is *main thread busy until*.

| | before | after | PR 2 target |
|---|---|---|---|
| Space switch: main thread | 408 (285–488) | **75** (67–84) | ≤ 120 — met |
| Loaded pin click: main thread | 64 (58–81) | **43** (38–48) | ≤ 50 — met |
| Unloaded pin click: frame with highlight | 104 | **86** | ≤ 90 — met, narrowly |
| Folder open or shut: main thread | 71 (59–77) | **29** (25–33) | ≤ 10 — **missed**: the rebuild is 10 ms and a window layout of 12 ms is left |
| Loaded Today click: main thread | 54 (49–66) | **41** (38–49) | ≤ 35 — **missed**: one window layout (15–20 ms) is all that is left (PR 3) |
| Background rename, a folder far off-screen | 53 (27–61) | **26** (17–33) | |
| Background rename, another Space's folder | 18 (12–27) | 22 (19–26) | ≤ 3 — **missed**, unchanged within the noise |
| Spaces page: background rename | 25 (19–34) | 25 (16–33) | ≤ 5 — **missed**, unchanged |
| Spaces page: open | 276 (108–407) | 412 (117–900) | **not measurable**: one sample a run. The first two runs of the freshly packed app were 897 and 900 (the trace shows 12–30 ms text shaping runs: cold font caches), the next four 465, 358, 117 and 265. This change does not touch the page's own code (the sidebar's rebuilds that run while it opens are batched); no improvement is claimed, and whether the cold runs were noise is not settled, so it is on the list to look at in the live test |
| Hover: first frame | 34 | 36 | floor |

**What the trace and a `sample` of the running app showed** (`LabelButton::OnThemeChanged` was 1.4 ms for every row and folder title put in, and it had nothing to do with the button): every `InvalidateLayout` that reaches Chromium's `TabCollectionAnimatingLayoutManager` makes it recalculate its target layout *at once*, and that is a pass over all the container's children: at 600 tabs, 0.7 to 1.4 ms (`PinnedTabContainerViewVerticalLayout::CalculateProposedLayout`, and in it `TabViewVerticalLayout::IsChildVisible` for each of the 600 tab views, hidden or not). A row put in invalidates twice (its image, its border), a tab view shown or hidden twice (`SetVisible` and the explicit `InvalidateLayout`): a Space switch did that 130 times in the rebuild and 90 times in the pass over the tab views.

What changed:
- `TabCollectionAnimatingLayoutManager::ScopedRecalculationBatch` (patch 0006, a few lines in the manager): while one is open, an invalidation that reaches a top-level manager only remembers it, and the last batch to close recalculates each remembered manager once. `crescent::TabLayoutBatch` (`workspace_commands.h`) wraps it for the sidebar; the folder panel's `Rebuild` and `RefreshRows`, and the Space switch's pass over the tab views (`FilterSpaceNode`), are one batch each. The batches are synchronous; a layout pass that runs inside one (`LayoutImpl`) first recalculates the manager that waits, so it never applies a stale target; the recalculation reads the row gap, so the folder panel's batch is declared after its window's metrics and closes before them.
- The pinned container's layout no longer asks a row of another Space for its preferred size before it finds it hidden (450 of 600 tab views at each layout).
- Hiding a tab view no longer invalidates it again (hiding already invalidates its parents); showing one still does.
- A folder is built apart from the window and put in whole (every view added to a tree that is in a window tells each view above it); a Space switch removes the old Space's folders first and puts each new one where it belongs, so the order pass has nothing to move.

Where a Space switch goes now (trace, one sample): the pass over the tab views 5 ms (was 58–73), the rebuild 16 ms (was 129; the 14 folders 1 ms each), two window layouts 12 + 15 ms, `ActivateTab` 22 ms of which 12 ms is Chromium's own forced layout. What is left in a click or a folder toggle is the window layout, which is PR 3's (nothing to ask a tab view for).

Not measured or not changed: the Spaces page open (one sample a run), press-highlight and deferred heavy work (2b-2b), VoiceOver, drag and drop and right-to-left (nothing in this slice touches them; the rows and drop zones are the same views), the Today-heavy mix (it did not start in the earlier runs either).

## 12. PR 2b-2b, slice 1 (build 175d1426 against 279bd92f)

The slice's reason, from a trace of the layout pass at 600 tabs: a click or a folder toggle spent 12 to 20 ms in one window layout, and almost all of it was the vertical strip's flex layout asking `TabStripViewLayout` for its size **12 to 40 times** in that pass (0.4 to 0.6 ms each, the pinned area's proposal inside it 0.3 to 0.4). Chromium's `LayoutManagerBase` keeps the proposal for the host's own size and the unbounded preferred size and calculates every other query again (`GetPreferredSize(host, bounds)` with a bounded width is not cached), so each probe was a pass over the 600 tab views.

What changed:
- `crescent/proposal_memo.h` (pure; `PROPOSAL_MEMO_PASS` in `sidebar_policy_smoke`): the proposals of a layout for the sizes asked (eight kept; a calculation that invalidates its own layout keeps nothing). `TabStripViewLayout` (vertical) and `PinnedTabContainerViewVerticalLayout` use it and drop it in `OnLayoutChanged` (where the layout manager drops its own caches, and which its hooks for a child added, removed, shown or hidden call), and again in those hooks themselves: a proposal lists the hidden children too (other Spaces' pins), and a pin closed while hidden must not come back out of the memo as a freed view. The key holds the row gap, which a proposal reads and which is the window's own (patch 0006; the two layouts' headers are patched for the member and the hooks).
- A pin row is drawn as the page in front when the left button goes down on it (`MarkPress`), inside the press and not after the click's work: a release that opens the page makes the mark its own (`UpdateState`); a drag, a capture lost or a release elsewhere takes it back. Not done with a modifier, in a split view's row, or for a row that is in front already.

Same harness and mini, *large*, the two builds alternately (before: 279bd92f, six runs; after: three runs), medians of the runs' medians, ms, the runs in brackets; main thread is *main thread busy until*:

| | before | after | target |
|---|---|---|---|
| Loaded pin click | 49 (40–65) | **33** (32–52) | ≤ 50 — met |
| Loaded Today click | 44 (38–51) | **34** (32–38) | ≤ 35 — met, narrowly |
| Space switch | 72 (45–82) | **61** (59–68) | no regression — met (≤ 120) |
| Folder open or shut | 28 (18–39) | 25 (22–30) | ≤ 10 — **missed** (a build with the layout trace scopes measured 17 against 34 on a quieter mini; the runs above are the final build) |
| Unloaded pin click: frame with highlight | 81 | 86 (runs of 58, 49 and 97 main) | no regression — within the noise |
| Rename: far folder / another Space's / Spaces page | 22 / 19 / 28 | 21 / 22 / 27 | unchanged |
| Spaces page open | 208 (176–251) | 346 (120–1561) | not measurable: one sample a run, and the first run of a freshly packed app is cold (1561) |

In a trace of a loaded Today tab's click after the change, the window layout is 1 ms of a 22 ms click; the rest is Chromium's own (`SetWebContents`, the toolbar). The press mark is not in the harness (its click is a press and a release in one task): it was checked in the code only.

What is left of the folder toggle (the rebuild of the folder's block, 6 to 24 ms with the mini's noise, then a layout of 8 to 12 ms where the folder's rows change the container's height) is what the painted rows are for; the layout part is bounded by the tab views that PR 3 removes.

## 13. PR 3: the spike for item 2, and slice a (build 7e20b301 against 3fe4a50d)

### The spike: which way to take Chromium's tab views out of the vertical sidebar

**What the numbers say first.** After 2b-2a and 2b-2b slice 1 the 600 tab views no longer cost what they did. The same harness on main (3fe4a50d), *main thread busy until* in ms, a window of 19 tabs (no extra tab views: the floor) against *large* (601 tabs):

| | 19 tabs | 601 tabs | §5 after PR 3 |
|---|---|---|---|
| Loaded pin click | 17 | 38 (33 on the quieter runs of #29) | ≤ 25 |
| Loaded Today click | 20 | 32 | ≤ 20 |
| Unloaded pin click: frame with highlight | 53 | 85 | ≤ 60 |
| Folder open or shut | 5 | 23 | ≤ 10 |
| Rename in a far folder | 6 | 28 | |
| Spaces page rename | 6 | 21 | ≤ 5 |

So taking the tab views out is worth about **10 to 20 ms per interaction** at 600 tabs (the §5 targets of PR 3 are the 19-tab floors), and, not in these numbers, the cost of *making* the views (inserting a tab, 11.8 ms at 450 open in the first measurement), the memory of ~600 `TabView`s (each with its icon, title, alert, close and hover children) and the view count a screen reader walks. Nothing in the interactions is left that is not Chromium's own: in a trace of a loaded pin's click the window layout is 4 ms of 18.

**Option A: not building `TabStripView` for the vertical orientation.** `TabStripView` is the host of the pinned and unpinned scroll views, the line and its "Clear", the collapse state, the dragged-tabs container and `TabDragHandler`; `RootTabCollectionNode` (the `TABSTRIP` node) creates it, and the node tree under it is what `FilterSpaceNode` walks, what `RefreshSpaces`' bookkeeping and the AX tree read. 20 non-test files in `chrome/browser/ui/views` name `TabView`; the common tab code is shared with the horizontal strip ("Tabs on top"), so A needs a second host built beside the shared code and the root node kept or replaced. The vertical region (`vertical_tab_strip_region_view.cc`, 1,470 lines, patched in 0006) would build its own content.

**Option B: built, with no tab node views.** The node tree, `TabStripView`, the containers, the scroll views and the drag handler stay; `TabCollectionNode` creates no `TabView` for a `TAB` node (and no `SplitTabView`/`TabGroupView`) in vertical orientation, and the row layer draws what the containers' children drew. The change is where the views are made (`CreateViewForNode`, `AddNewChild`, `RemoveChild`, `EnsureFocusOrder`) and the places that expect `node->view()` of a tab to exist: of the 376 uses of `view()` in `tabs/common`, the containers' (`PINNED`, `UNPINNED`, `TABSTRIP`) are unchanged and the tab's are the ones to guard.

**Pick: B.** It keeps the node tree, which the Space filter, the drag model and the AX posinset/setsize already use; it keeps `TabStripView` and the animating layouts that 0006 already patches (the vertical strip's layout, the pinned and unpinned containers' layouts, the folder panel inside the pinned container), so the patch grows by the guards and shrinks by the `IsSpaceViewHidden` checks and the hidden-children handling; and it is reversible slice by slice (a tab kind without a view can be switched back to a `TabView` while a feature is still on it). A would have to rebuild the region and the drag host, and keep two code paths for the shared tab code. B depends on the row layer drawing the sidebar's rows first (the folder panel's `FolderPinButton` rows, then Today and Favorites), so the order of the slices is: the row list for pins and folders (2b-2b, still to do), Today and Favorites as row kinds, then the views for tab nodes go.

### Slice a: bulk insertion of tabs

A tab put into the strip invalidates its layouts and each of them calculated its target again, a pass over every tab view there is (§ 11, 12): so putting in N tabs one by one cost N passes, each longer than the last. `AddUnloadedSpaceTabs` (a Space's pins, an import batch, a phone-sync apply) and the import materializer's batches now hold one `TabLayoutBatch` for the loop.

Seeding the *large* profile (601 tabs through `AddUnloadedSpaceTabs`, four Spaces), the harness's `seed_total_ms`, two runs of each build alternately: before 7,037 and 5,184 ms (per Space 536 / 1,557 / 1,862 / 3,041), after 2,110 and 2,894 ms (276 / 462 / 463 / 885). A session restore of the same profile was tried the same way (`RestoreTabsToBrowser`, patch 0004) and **did not change** (main thread busy in the 20 s startup trace 1.8 s before and 2.0 s after): it is not in this slice.

## 14. Where the speed work stopped (2026-12-18)

**Decision (owner, 2026-12-18):** the speed work ends with what has landed. The full row layer for the sidebar's own pins and folders (slice b), Today and Favorites as row kinds (slice c) and no `TabView` for a tab node in vertical mode (slice d) are **parked**, not cancelled.

### What landed
| PR | What | Measured on the mini, large (601 tabs), medians |
|---|---|---|
| #17 (PR 1) | refreshes coalesced, rows updated in place, fewer layouts | loaded pin click 187 → 76 ms, hover 40 → 4 ms over the floor (section 8) |
| #19 (2a) | outline model and recycled row list; the Spaces page cards on them | Spaces page open 173 → 111 ms handled (section 9) |
| #20 (2b-1) | per-card input stamps, virtual AX children | Spaces page rename 31 → 17 ms (section 10) |
| #27 (2b-2a) | the folder rebuild and the Space switch's pass over the tab views recalculate the strip's layout once | Space switch 408 → 75 ms, loaded pin click 64 → 43 ms (section 11) |
| #29 (2b-2b slice 1) | the strip's and pinned area's layouts keep their proposals; a pressed pin shows as in front | loaded Today click 44 → 34 ms, loaded pin click 49 → 33 ms (section 12) |
| #31 (PR 3 slice a) | bulk tab insertion calculates the strip's layout once | seeding 601 tabs 6.1 → 2.5 s (section 13) |

### Where it is against the floor
The same harness on main after #31 (main thread busy until, ms; medians of three runs; the "19 tabs" column is a window with nothing but its own tab views, which is the most that taking the tab views out can buy):

| | 19 tabs | 601 tabs | §5 target after PR 2 | §5 target after PR 3 |
|---|---|---|---|---|
| Loaded pin click | 17 | 38 | ≤ 50 — met | ≤ 25 |
| Loaded Today click | 20 | 32 | ≤ 35 — met | ≤ 20 |
| Unloaded pin click (frame with highlight) | 53 | 85 | ≤ 90 — met | ≤ 60 |
| Folder open or shut | 5 | 23 | ≤ 10 — **missed** | ≤ 10 |
| Space switch | | 52–61 | ≤ 120 — met | ≤ 60 |
| Rename: far folder / Spaces page | 6 / 6 | 28 / 21 | ≤ 3 / ≤ 5 — **missed** | |

So what is left is **10 to 20 ms an interaction at 600 tabs**, and for the folder toggle (23 ms, of which the panel's rebuild is 7 ms and one window layout 7 ms) the 10 ms target.

### Why slices b, c and d are parked
- **Size and coupling.** Slice b replaces about 3,000 of `folder_views.cc`'s 5,400 lines: `FolderPinButton` (455), `FolderPreviewTitle` and its preview popup (~400), the folder panel (~1,040), the view-walking drop zones (`AppendFolderDropZones`, `AppendRowDropZones`) and `SidebarRowDrag` (~635), the Snoozed and imported sections. They are coupled through 47 `AsViewClass`/`IsViewClass` lookups and the pinned container's patched layout, where folder blocks are interleaved with the loose pins' `TabView`s (`PlaceFolderBlocks`), so the loose pins must become rows in the same step. Slice d (option B of section 13) then guards a tab node's missing view across `tabs/common` (20 non-test files name `TabView`, 376 `view()` uses) and re-homes the context menu, alerts, hover card, close and middle-click, reorder and drops, tear-off, drop onto another window's sidebar and AX position and set size. None of it can be checked without hands on drags, tear-off, VoiceOver and right-to-left.
- **What is left to gain is small.** 10 to 20 ms an interaction, against targets that the largest costs have already been taken off (400 ms Space switch, 190 ms pin click). Slice d also buys startup, memory and the screen reader's view count, which are not measured here.
- **The cheap steps toward them were measured and not landed.** A trace of a folder toggle (panel rebuild 6.8 ms): the 600-tab walk for the Space's pins 1.9 ms, the folder's rows built (about five rows, 0.4 ms each with their children) 1.9 ms, the rows' state update 0.5 ms, the Snoozed section 0.3 ms, the rest (the folders' index and block keys, removing the old block) about 2 ms. A cache of the panel's inputs would save at most the walk (and needs an epoch bumped by every setter of a tab's Space, folder, favorite, sleep and stash state, in patch 0004's stash code: a missed one shows a stale sidebar); painted `FolderPinButton` rows would save about 1 ms a toggle and change how the text, icon, focus ring and ink are drawn on every pin row. Together 2 to 3 ms of a 17 to 23 ms interaction, under the harness's run to run noise (±5 ms) and not worth those two risks.

### If the work is picked up again
Order: (b) the pins and folders on the row list, with the drop zones, keyboard order, selection, context menus, previews, the press mark and virtual AX children as on the Spaces page; (c) Today and Favorites as row kinds; (d) no tab views. The harness (`tools/sidebar-latency-harness.mjs`, the bench in `chromium/crescent/sidebar_bench.cc`), the 19-tab and 601-tab floors above and the trace method of sections 11 to 13 (a `sample` of the running app, then scopes where it points) are the way to see what a slice buys. The checklist of section 3.5 is the list of what must keep working.

## 15. Drags show one insertion line and move nothing (2026-12-18)

Owner report: a tab row dragged from the pinned section or Today could not be dropped between rows of a long Today list: the only line showed at the end, and the rows shuffled under the pointer as Chromium's tab drag moved the tabs live.

**Rule.** While any sidebar row is dragged, the sidebar shows one line (or the outline round a folder, a Space icon, or the row a page joins) at the closest place under the pointer, and nothing moves. The drop puts the rows where the line was. The dragged rows are drawn under the pointer (or the ghost); their places stay empty.

**Two drag paths, one resolver.**
- A pin in a folder, or a folder, is dragged by `SidebarRowDrag` (a ghost and the line; as before).
- Loose pins, Today's tabs, split views and a selection of them are dragged by Chromium's `TabDragController`. `crescent::DropsByLine` says a drag is drawn by the line: every tab is in one window's shown Space, none a Favorite or in a tab group. Then patch 0006 does not move the model as the pointer goes (`DraggedTabsContainer::HandleTabDragInContainer`, `HandleTabDragEnteredContainer`), keeps the places of rows dragged along with the held one (`CrescentKeepsPlaces`, the pinned vertical layout), and asks `crescent::UpdateTabsDrop` for the line on each move and after each scroll of the list (`OnDraggedScrolled`).
- Both call `ResolveRowDragTarget` (`folder_views.cc`), which reads row bounds only: the Space icons, the Favorites, the rows of Today (`InsertionSlotAt` and `InsertionLineFor` in `sidebar_row_drop.h`) and the pinned outline (`ResolveRowDrop`, with depth). The dragged views are left out (`dragging`). No relayout per move.
- A tab drag keeps its place in `SidebarDropTarget::plan` (`TabsDropPlan`), which `TabDragHandler::EndDrag` hands to `crescent::ApplyTabsDrop` once the controller is done: the rows are pinned or unpinned as the place is and put there together in the order they had (`PlacementOrder`). Space icons, a row's middle and a full split view keep the old pending drop (`ApplyCrescentDrop`).

**Not by the line (Chromium's own live drag, as before).** A Favorite's tile and anything over the Favorites area, tabs in a tab group, tabs dragged in from another window or Space, a tear-off.

## 16. Joining a split view at a place: left, between, right (design, 2026-12-18; amended after review)

Owner request: a tab dropped on the middle half of another row still makes a split view, and dropped on a split view's row it adds one more page. Where the pointer is across the row picks where the new page goes: left of every page, between two pages, or right of every page. The preview shows the row as the drop will leave it, the new page at that place, before release. It must stay as smooth as the line drags of §15.

### What there is now
- Vertical bands (`RowBandAt`, `sidebar_row_drop.h`): a joinable row's middle half joins; its top and bottom quarters place the drop (line). Unchanged.
- `JoinRow` (`row_join.cc`) always adds the page as the row's last page: it moves the page beside `pages.back()`, rebuilds the split with `AddToNewSplit`, and keeps the old page widths with `InsertPane(widths, n)`.
- The preview (`SidebarDropIndicator::Style::kJoin`, `folder_views.cc`) paints an opaque row over the target row: the row's name on the left and the dragged page's name on a right half. `kFull` says "Split is full" for a split of `kMaxSplitPanes` (4). Under 110 px it draws a two-box picture and "Split".
- Joins are reached from three drags: the tab drag drawn by the line (`UpdateTabsDrop` → `ResolveRowDragTarget` → `JoinDragTarget`; applied by patch 0006's pending drop `crescent_pending_join_` → `ApplyCrescentDrop` → `JoinRow`), the row drag of a folder's pin (`RowDragTarget::Kind::kJoin` → `JoinRow`), and Chromium's own live drag for tabs the line does not draw (`UpdateSidebarDrop` → `AppendRowDropZones`/`NameRowDropZone`; in practice reached only where `CanUseFolders` is false). The Library's Spaces page has no join (`RowDropKind::kJoin` does nothing there).
- Names are read on every move today: `JoinDragTarget` calls `RowName` twice per move over a row's middle, and `UpdateSidebarDrop` calls `NameRowDropZone` per move.

Checked in Chromium: `AddToNewSplit` sorts the indices it is given and gathers the tabs at the first one, so a split's pages are always in tab-strip order and need not be contiguous before the call; `MoveWebContentsAt`'s `to_position` is the index the tab ends at; `ConstrainMoveIndex` keeps a move in the dragged tab's section, which `JoinRow` sets to the row's first.

### Rule (pure, `sidebar_row_drop.h`)
- A row of n pages (a single page is n = 1) has n + 1 places: 0 = before its first page, k = between page k − 1 and page k, n = after its last page.
- The preview draws the row as n + 1 equal segments, and the place is the segment under the pointer: `JoinSlotAt(row, n, x, rtl, previous) = clamp(floor((x − row.x) · (n + 1) / row.width), 0, n)`, counted from the right in a right-to-left window. `row` is the whole row, not clipped to what shows of the list (a half-scrolled row keeps its segments). The real panes under the preview are not read: what the user sees is what decides, and the preview's layout depends on n and the row only, never on the place.
- Hysteresis: with `previous` (the place shown for the same row on the last move), a pointer within `min(6 px, segment / 6)` of the boundary between the two keeps `previous`.
- The same rule at every width and for a row the sidebar stacks (collapsed or narrow sidebar: `SplitTabView::CalculateVerticalLayout`): the preview covers the row, and its picture shows the places across, so x decides there too.
- A split of 4 has no place: it stays `kFull`, as now.
- `JoinMoveIndex(from, anchor, last)`: the index `MoveWebContentsAt` takes to put the dragged page (at `from`) just before the page at `anchor`, or, with no anchor, just after the last page at `last`: before: `from < anchor ? anchor − 1 : anchor`; after: `from < last ? last : last + 1`.

### Carrying the place to the drop: an anchor page, not a number
- `RowDragTarget` and `SidebarDropTarget` gain `join_before`: a weak pointer to (or the handle of) the row page the new page goes before; empty for the end. A number would name another gap if a page before it closed between the preview and the drop (`ApplyCrescentDrop` runs in a posted task).
- Patch 0006: the pending drop keeps `crescent_pending_join_before_` beside `crescent_pending_join_`, and every place that resets `crescent_pending_join_` resets it too (the `std::exchange` in `EndDrag`, the clear when the pointer leaves the zone, `CrescentSetPendingDrop`). `ApplyCrescentDrop` passes it on.
- `JoinRow(dragged, target, before)`: as today, except the page moves with `JoinMoveIndex` to sit before `before` (or after the last page when `before` is empty or has left the row since), and the widths take `InsertPane(widths, index of before in the row, or n)`. The row's original first page is passed first to `AddToNewSplit`, so "the row's first page leads" stays true at place 0 (it sorts anyway). A debug check after `AddToNewSplit` says the dropped page is where it was meant to be. The dropped page comes to the front, as now. Its section and folder are the row's, as now.
- `UpdateSidebarDrop` (Chromium's live drag) calls the same `JoinSlotAt` with its zone's rect and n from the model.

### Shared state: on the indicator
The three paths share one thing: the `SidebarDropIndicator` (`ShownDropIndicator()`). It keeps `{row handle, dragged handle, place}` and the row's preview data, hands the previous place to `JoinSlotAt`, and repaints only when the row or the place changes. It forgets them when it is hidden, moves to another row, or at `EndSidebarDrop`.

### Preview (`SidebarDropIndicator`)
- `kJoin` draws the row as the drop leaves it: n + 1 equal segments with thin dividers. Each existing page: its favicon, and its name where the segment has room (favicon only under ~56 px). The dropped page's segment, at the place: the accent-tinted fill and outline that mean "join", its favicon and name. Laid out in page order and placed with `GetMirroredRect`, so a right-to-left window mirrors it.
- Narrow rows (under 110 px) and stacked rows: the picture becomes n + 1 small boxes with the chosen one filled (and "Split" where it fits), so the place shows at any width.
- Painted from the unclipped row's layout, clipped to what shows of the list.
- Favicons and names: taken from the views that already show them when the pointer enters the row (the `FolderPinButton`'s image, the `TabView`'s icon; for the dropped page, its dragged view), never by starting a favicon lookup during a drag (an unloaded pin's icon is loaded by its row, asynchronously). Kept in the indicator's per-row cache with the names, which also serves `JoinDragTarget` and `NameRowDropZone` (both read names per move today: this removes that).
- `kFull` is unchanged.
- The indicator is already layer-backed and ignored by layout: a repaint never touches the sidebar's layout or paint.

### Performance budget
Per pointer move, over §15: one division and a compare (n comes from the cached row). Names and favicons: once per row entered (less than today). Paint: one layer repaint per place change. `TRACE_EVENT0("views", "Crescent.JoinSlot")` around the place computation; target p99 < 0.05 ms, and indicator repaints = place changes (+ row changes).

### Tests
- `sidebar_policy_smoke`: `JoinSlotAt` (n = 1, 2, 3; every segment; clamping outside the row; right-to-left; hysteresis keeps and releases; a narrow row's cap); `JoinMoveIndex` (from before and after the row; every anchor and the end; rows of 1 to 3).
- A model-level check if the repo has a harness that builds a `TabStripModel` (a headless browser smoke): `JoinRow` at every place, `ListTabs()` order, the saved widths' order matching `InsertPane`, pinned and Today and in-folder rows, the dropped page at its place. Otherwise the live test covers it.
- Source guards (`tests/`): `JoinRow` takes the anchor; the pending drop carries and resets it; the indicator draws the place.
- Live (parent, mini, bench profile): a Today tab onto a single row's left and right; onto a 2-page split at all 3 places; a 3-page split at all 4; a folder's pin onto a split in a folder; a split of 4 ("Split is full"); an unloaded pin dropped (its favicon shows); a half-scrolled target row; a narrow sidebar; the same spot from the line drag and the folder-pin drag giving the same place; each time the preview just before release matches the row after the drop.

### As built
Where the code differs from the text above (the code is right):
- The preview's segment edges are the places' boundaries to the pixel: `JoinSegmentEdge(width, count, i)` is the first pixel of segment `i` (rounded up), the same pixel `JoinSlotAt` gives place `i`, so the divider drawn and the place chosen never disagree by one pixel.
- Narrow (under 110 px) and stacked rows (a row at least one and a half rows tall) draw the n + 1 boxes at the middle of each segment, so the box is where the pointer is. The word "Split" is not drawn there (it would cover the boxes); a full split of four keeps its glyph and "Full".
- The segments are mirrored from the whole row's edges (`row.right() - to`), not with `View::GetMirroredRect`, because the indicator's bounds are only what shows of the row (a half-scrolled row), and the row's layout is its own.
- `SidebarDropZone` gains `row` (the whole row on screen; `rect` stays what shows) and keeps `row_name` for "Split is full"; `page_name` and `RowName`/`NameRowDropZone` are gone, replaced by the indicator's cache (`JoinPreview`: handles, names, icons).
- A page's icon is the web contents' own favicon when it has loaded, else the image its pin row shows (found once, on entering the row), else a globe: no favicon lookup is started.
- `JoinRow(dragged, target, before = nullptr)`: the default keeps the old callers' "last page". Chromium's live drag and the pending drop carry the anchor as the page's handle (`join_before`), the line drag and the folder-pin drag as a weak pointer; a handle that no longer names a page, or a page that left the row, is "last".
- A model-level `JoinRow` check was not possible: the repo's smokes (`*_smoke.cc`) are standalone executables over pure code and none builds a `TabStripModel`. The `JoinMoveIndex` test does the move on a list for every anchor and start index instead, and the live test covers the rest.

### Not in this change
- The Library's Spaces page still has no join (it never had); a later change can add it with the same rule.
- Dragging a page out of a split view, or reordering pages inside one, is not a join (`CanDragJoinRows` refuses split pages) and stays as it is.

## 17. A Space's Today on its card of the Spaces page (2026-12-18)

Owner request: each card looks like Arc's: under the pinned rows the line with "↓ Clear" at its right end, then the Space's Today tabs as rows.

- **One list, one scroll.** The card's `SidebarRowList` holds the pinned rows (`SpaceOutline`), then a divider row and a row for each of the Space's unpinned tabs in the window's strip (`SpaceTodayOutline`, a split view as one row, the Space's hidden Start Page not at all). The footer stays. The divider is 24 px tall (`kDividerHeight`), so the list's geometry is no longer uniform (`BuildRowGeometry`).
- **Which window.** The card's target window (the one its pins are read from: the Profile's most recently active normal window). A card whose Profile has no window shows no Today and no divider: its tabs are in windows. Today tabs of the Profile's other windows are not listed.
- **Divider and Clear.** The line is drawn by the row itself; "↓ Clear" shows at its end while the pointer or the keyboard is on the line and Today has rows, and the line stops short of it. Clear is the sidebar's: the Space the window shows runs `kClearTodayCommand`; any other Space is cleared by `ClearSpaceToday` with the same `ClearTodayTabs` routine and the same close (`CLOSE_USER_GESTURE | CLOSE_CREATE_HISTORICAL_TAB`, so the tabs are in the Archive and Reopen Closed Tab brings them back), without the blank tab the window keeps for the Space it shows.
- **Row.** Icon and title; "x" while the pointer is on it closes the page into the Archive (`CloseTodayRow`; a split view as one); a click shows the Space and the tab, as a pin's does.
- **Drags** (the page's `DragRow`/`LiftRow`/`FollowRow`/`ReleaseRow`, one line and nothing moves until the drop): `ResolveRowTarget` picks the section (`CardZoneAt`: the divider's upper half is the end of the pinned rows, its lower half the top of Today), then the pinned rows by `ResolveRowDrop` and Today by `InsertionSlotAt`/`InsertionLineFor` over the rows that stay, sorted by bounds (`RowOrderByTop`). The moves (`CardMoveFor`):
  - within Today, a pin to Today, Today to another Space's Today: `MoveTabToTodayAt` (a pin leaves its folder and the pins; another Space is `SetTabSpace` as Move to Space does; the tab lands beside its new neighbours as the sidebar's Today drop puts it);
  - Today to the pinned rows of any Space of the Profile: `PinTodayTabAt` (pin, then `PlaceRowInSpace`);
  - the pinned rows within and across Spaces: unchanged (`PlaceSpaceRow`, `MovePinToSpaceAt`, `MoveFolderToSpaceAt`);
  - another Profile, any of the four combinations: `MoveRowToOtherProfile`, which now also takes a Today tab (made again in the other Profile's window from its address and title, as a Space's move carries Today pages: web pages only) and a place in the other Profile's Today (`TodayPlace`); the same safeguards: the other Profile's session is written, every page must have arrived, and only then is the old tab closed, without an Archive record.
  - Refused with a reason on the dragged copy: a folder to Today, a tab in a tab group, a split view to another Space or between Today and the pins, a snapshot to another Profile, a Profile with no window.
- **Refresh.** `SpacesTabFeed` tells the page when unpinned tabs of a strip came, went, moved or were replaced, or a tab was pinned or unpinned (`TodayChanged`). Each tab strip has its own epoch in the card's inputs stamp, so only the cards of that window are rebuilt; a title or icon change is a `kRowState` change and only repaints rows (`RefreshFacts`); a page loading changes nothing.
- Not done: Today tabs of the Profile's other windows; multi-selection on the page; a drop of a Today tab on a folder row of another Profile's card carries only a web page.

## 18. The sidebar's Snoozed section: Wake All, drags out, no drops in

Owner request (2026-12-18), the left sidebar's Snoozed section and the join preview of the drags in §15–§16. The Library's Snoozed tab and the Spaces page are other changes.

- **Header, one row, a line like Today's.** The section's header used to be the fold button "▾ Snoozed N" and a clickable alarm clock at its right. The alarm is gone: All Snoozed is reached from the Library's Snoozed tab, the command bar ("View All Snoozed") and the Space menu ("All Snoozed"). The header is now `SnoozedHeaderBar` (`folder_views.cc`): the fold button and its label at the start, the line (the tab strip's own `views::Separator`, the colour of Today's line) after it, and "Wake All" at the right end. Chosen over a label row plus a separate divider row because the label takes the place the line's start has on Today's and the section stays one row (28 px) instead of two; the line, its end cut short of the text button and its reveal rule are Today's.
- **Wake All shows as "↓ Clear" does** (`WakeAllShown`, `pinned_divider_policy.h`): while the pointer is anywhere on the row (the row is notified of its children's enter and exit, so moving from the label onto the button keeps it) or the keyboard is on the row (the fold button or the button has the focus; a hidden button takes no focus, so Tab from the header shows it and reaches it). The row has to be 150 px wide for the label, the line and the button, else the button is not shown. The line is a layout flex: it stops short of the button when it shows, and runs to the end when it does not. Showing or hiding costs one relayout of the header on a pointer entering or leaving the row, never one per move.
- **Wake All wakes every pin asleep in the shown Space** by `WakeTab`, the call the row's own wake button and the All Snoozed page use (one `PauseSpaceRefresh`, one `RefreshSpaces`): each pin leaves the section and is in its folder (or the top level) where it was pinned, as any wake leaves it.
- **A snoozed row is dragged out like any pinned row.** `FolderPinButton` starts the same `SidebarRowDrag` (ghost, one line or outline, nothing moves) for a snoozed row as for a pin of a folder, so it can go among the pins and into folders, into Today, onto another Space's icon, onto a Favorite, or join a row (§16). Dropping wakes it first (`ApplyRowDrop`: `SnoozeUntil != 0` then `WakeTab`, the same change a wake makes), then places it where the line showed; a release anywhere else changes nothing and the pin stays asleep. A sleeping page joins as a dragged page (`PageFacts(dragged)` does not call it "closing"), though not as a page of the row it joins, which a sleeping pin never is: the section's rows are no drop targets (`AppendRowDropZones`).
- **Nothing is dropped into the Snoozed section.** A drag of any row or tab over the section (`ResolveRowDragTarget`, ahead of the pinned outline, using the section's shown bounds) is no target: no line, no outline, the refusal "Can't snooze by dragging" (`kSnoozedDropRefusal`) on the dragged row's copy, and a release does nothing. A tab drag has no copy to say it on (Chromium draws the tabs themselves), so there it shows no mark and nothing happens. A tab is snoozed by its menu and a time, never by where it was put.
- **The join preview and the dragged row's own preview are never shown together** (§16). While a join (`kJoin`) or full (`kFull`) preview shows, the copy of the dragged row is not: for a folder pin's, or a snoozed row's, drag the ghost's layer opacity goes to 0 (`SidebarRowGhost::SetPreviewHidden`, set on every `Show()`); for a tab drag (the strip's own views drawn under the pointer, `UpdateTabsDrop`, and Chromium's live drag, `UpdateSidebarDrop`) the dragged views' layer opacity goes to 0 and is put back as it was (`SetDraggedPreviewHidden`). No view is hidden or moved, so no layout runs. The dragged views are found once per drag, the first time it joins (`CollectDraggedViews` skips rows, so the walk is the strip's containers only), and are put back when the pointer leaves the join zone, at the drop and when the drag is cancelled (`EndSidebarDrop`). The switch is the preview's own switch, the vertical band of §16 (`RowBandAt`: the row's middle half), so it flaps exactly as little as the preview does: the preview does not change any row's bounds, so the pointer's band does not depend on whether the copy is shown.
- **Tests.** `sidebar_policy_smoke` (`WakeAllShown`, the refusal text); `tests/sidebar_snoozed.test.mjs` (source guards: the alarm is gone, Wake All uses `WakeTab`, the row drag starts for snoozed rows and a drop wakes it, the section is no drop, the preview and the dragged copy exclude each other and the drag's end restores them).

## 19. A Space's Snoozed section on its Spaces page card (2026-12-18)

Owner request: each card also shows the Space's Snoozed section, as the left sidebar's Snoozed section is (the sidebar's own header is being changed in parallel to a label with its fold, a line like Today's with "Wake All" at its right end, and no alarm button; the card is built to that design). Rules in `spaces_snoozed_policy.h`, tested in `sidebar_policy_smoke` (`SPACES_SNOOZED_PASS`) and `sidebar_outline_smoke`.

- **Where.** In the card's one list, after the pinned rows and before Today's divider: the sidebar puts its Snoozed block in the pinned container after the folders and loose pins (the patched `PinnedTabContainerViewVerticalLayout`), and Today (the unpinned container) after that. `CardRows` is `SpaceOutline`, then `SpaceSnoozedOutline`, then `SpaceTodayOutline`. Only when the Space has sleeping pins and the card has a window (the Space's rows come from that window's strip, and `CanUseFolders` is true, as the sidebar's `usable`); otherwise no header either.
- **Rows.** A header (`kSnoozeHeader`, the divider's 24 px): "▾ Snoozed  N" at the start (▸ folded), the line, and "Wake All" at the end. Then one `kSnoozed` row for each sleeping pin (not a Favorite, in the Space), soonest first (`SortSnoozed`): the pin's icon and title, and at the end the alarm clock with the time left ("15h", `SnoozeChipText`), which the slashed alarm clock (wake) takes the place of while the pointer or the keyboard is on the row. The folder-path line of the sidebar's rows is not on the card.
- **Fold.** The header is a folder in the outline model (`FlattenOutline`: its rows have `list` = the header's id) and in the page's set of open folders, per card and not saved, like the folders on the page. The section starts open as the sidebar's does, so for it the key being in the set means folded (`SnoozedSectionOpen`). A click on the line, Return or Space, Right and Left fold it.
- **Wake All.** The header's end button (`SidebarRowButton`, a text mode beside the icon modes), drawn and reachable under "↓ Clear"'s rules: while the pointer or the keyboard is on the line (the line stops short of it). It is a node of its row in the accessibility tree like a pin's "x". It calls `WakeSpaceSnoozed(window, space)` for the card's window: every sleeping pin of the Space wakes through `WakeTab`, the function the sidebar's row wake button calls, whichever Space the window shows (no Space switch, as `ClearSpaceToday`). The row's own wake button is `WakeTab` too.
- **Drag out.** A snoozed row is draggable like a pin. `ResolveRowTarget` treats it as a pin dragged from its folder: the pinned rows by `ResolveRowDrop`, a folder, Today of this or another card (`MoveTabToTodayAt`), another Space (`MovePinToSpaceAt`), another Profile (`MoveRowToOtherProfile`), with the same line or outline. On the drop it wakes first (`WakeTab`, the same state change as the button, so a pin that is unpinned or copied does not carry a snooze), takes its folder (a sleeping pin keeps it), then makes the move. Nothing but the folder's own place is special.
- **No drop into the section.** `CardZoneAt(snoozed, divider, y)` has the section (header top to last row bottom, or the header alone folded) as its own zone, checked before the divider's halves. Over it `ResolveRowTarget` returns a target with no line and the refusal "Can't snooze by dragging" (`BoardDropRefusal`, `to_snoozed`), which the dragged copy shows; the release does nothing (the same path as every refusal).
- **Refresh.** Snoozing, waking, a pin coming due or moving to another Space is found by `SpacesPage::CheckSnoozed`: for each card with a window it compares the snoozed pins now (`SpaceSnoozedOutline`: identity and wake time in order, `SnoozedSignature`) with the rows the list shows; a card that differs gets its own epoch bumped, which is in its `InputsStamp` (`|z<n>`), and the page refreshes: only that card's rows are built again and diffed (`RefreshCards`); the others keep their stamp. `CheckSnoozed` runs on a 20 s tick (as the sidebar's `CheckSnooze`), when the browser says a pin changed (`RefreshSpacesSnoozed`, from `NotifyPinChanged`'s burst-coalesced look, 250 ms), and right after the page woke something itself. The time left is read again by the same call (`SidebarRowList::RefreshSnoozed`, a repaint of the rows whose text changed), never a rebuild.
- **Not done.** The sidebar's folder-path line under each row; a count of what is due; moving a snoozed row onto a split view (joins are not on the page).

## 20. Fourth round of sidebar fixes: snoozed rows, an empty Today's line, tab hover cards (2026-12-18)

Owner report, left sidebar. Rules in `sidebar_row_drop.h` (`EmptyTodayLine`) and `sidebar_hover_cards.h` (`HoverCardGate`), tested in `sidebar_policy_smoke`; wiring guarded by `tests/sidebar_fixes4.test.mjs`.

- **No "Top level" under snoozed rows.** Each row of the Snoozed section had a second line saying where the pin wakes to. A pin that wakes at the top level now has no second line (one row high, like any row); a pin that wakes into a folder still shows the folder's name there (`UpdateSnoozed`).
- **An empty Today shows the line.** A drag into a Today with no row that stays (nothing in it, or only the dragged tabs) now shows the same insertion line as any other place, just under Today's divider where the first row would be: `EmptyTodayLine(today)`, the box `InsertionLineFor` gives above a first row, inset 8 px at both ends. It is drawn by every drag path: `ResolveRowDragTarget`'s Today target (the line drag of §15 via `UpdateTabsDrop`, and the ghost drag of folder pins, folders and snoozed rows), and Chromium's live drag (`ShowSectionDrop`, which had its own copy of the arithmetic). Today's own bounds are taken before they are clipped to the list: an empty Today may be no taller than the line. A Today whose rows are only scrolled out of view shows no line. The Spaces page's empty Today already draws its line under its divider (`TodayInsertionLine`, §17); the two are different boxes (a 3 px bar there, an 8 px hit box here) for the same place.
- **A tab's hover card belongs to the row under the pointer.** (Since 2026-12-30 the pointer opens Crescent's own card on these rows, folder pins too: `row_card.h`. The drag gate below holds it as well.)
  - *Cause.* In the vertical strip `TabView::OnMouseExited` does nothing for the card: Chromium hides it only when the pointer leaves the whole `TabStripView` (`TabStripView::OnMouseExited`) or enters another `TabView`. The sidebar is not all tabs: folder rows, folder pins (`FolderPinButton`), folder titles and the Snoozed section sit between the tab views and are not tabs, so moving from a tab's row onto one of them left the controller's target on the tab: a shown card stayed, and a card still waiting for its delay opened later, over a row the pointer was not on. Reproduced on the mini (baseline build, real pointer): resting on Today's first row until its card showed, then moving onto a pin in a folder: three seconds later the card of the Today row was still showing beside the pin's highlighted row. (The loose pin's tab view is not under the folder rows: folder blocks are laid out among the pins, folder pins' tab views are hidden, so the hit-test fall-through hypothesis does not apply.)
  - *Fix.* A vertical `TabView` that is the controller's target puts the card away when the pointer leaves it (`UpdateHoverCard(nullptr, kHover)`, which also cancels a card waiting to open). The controller's last-exit buffer (300 ms) still opens the next tab row's card at once, so rows next to each other keep sliding one card.
  - *Anchor.* Chromium anchors a pinned, non-collapsed tab's card below it (`TOP_LEFT`) because its vertical strip shows pins as a grid. Crescent shows pins as rows, so only a Favorite's tile (`IsCrescentFavorite`) keeps the card below it (a card beside a tile would cover the tiles next to it); every other pin's card opens to the right of the row, as a Today row's does (`GetAnchorPosition`).
  - *Folder pins* (`FolderPinButton`) are not tabs and have never had a card: they keep their tooltip. With the cause fixed they can no longer show another row's card.
  - *No card during a drag.* `HoverCardGate` (process-wide, one pointer) counts drags. While one goes on, `TabView::UpdateHoverCard` turns a request for a card into a request to put it away; starting a drag puts away the card that shows or waits (`HoldHoverCardsForDrag`). After it ends, a card from a hover waits for a real pointer move (a synthesized enter, which views send for rows sliding under a still pointer, does not count); a card asked for by keyboard focus is held only during the drag. The drag paths: every drag of Chromium's `TabDragHandler` (tab drags, the line drag and the live drag; held from `StartedDragging` to the controller's end, hand-out or reset), and `SidebarRowDrag` (the ghost of folder pins, folders and snoozed rows; held for the object's life). The Library pages' drags (the Spaces page and the All Snoozed list) are drawn from `SidebarRowList` rows, not tab views, and show no tab hover cards.

## 21. Drags like Arc's: the row stays, the Favorites open a slot, the grid is four columns (2026-12-21)

Owner request, after comparing Crescent with Arc. Applied in the left sidebar and on the Library's Spaces page cards, which stay consistent.

**1. The source row stays where it is.** While a row is dragged its place is not emptied: the row is shown dimmed there, a copy follows the pointer, and where it can be dropped the one insertion line shows (§15); nothing else moves until the drop. A release elsewhere, Esc or a refused place changes nothing and the row is as it was.
- *Pin drags* (`SidebarRowDrag`: a folder's pin, a folder, a snoozed row) and the *Spaces page* (`SpacesPage::LiftRow`) already did this: the row itself stays at 35% opacity (a layer opacity, no layout) and the ghost follows.
- *Tab drags by the line* (§15: loose pins, Today's tabs, split views, a selection) are drawn by the strip's own views, transformed under the pointer, so their places were empty. `TabDragHandler::StartedDragging` now calls `BeginDragSources` with the dragged views: for each, a `SidebarDragSource` (icon and title, a faint ground, 35% ink) is added to the sidebar, ignored by layout and events, and the place (`view->bounds()` in its parent) is read there, before the drag layout moves the views. `UpdateDragSources` puts each mark at its place on every move and after every scroll (`UpdateTabsDrop` runs on both): a bounds change of a few views; it clips to what shows of the list and hides a mark that a copy (a dragged view as it shows now, transformed under the pointer; the ones drawn nowhere are no copy) covers by more than half (`SourceMarkShown`). `EndSidebarDrop` removes them at the drop, at a cancel and when the drag ends elsewhere.
- *Own place.* A drop back into the gap the dragged rows came from is no change, so it shows no line (`OwnGap`/`IsOwnGap`, `drag_source_policy.h`): in Today by the rows that stay counted over all of them (scrolled or not), among the pinned rows for the top level. The Spaces page returns no target there already.

**2. Over the Favorites grid** (or its empty card) the copy is a favicon-only square tile, the size of a tile of the grid as it will be, and the grid shows where it lands by opening a slot.
- *Slot.* `FavoritesDrag::FollowGap` takes the pointer in the grid and returns the slot of the cell it is over in the grid of `others + brings` tiles (`FavoriteSlotAt`): the cells do not depend on where the gap is, so the gap that opens under the pointer does not move the answer. The container re-lays out only when the slot changes. The pinned vertical layout puts tile `i` at slot `i` below the gap and `i + brings` from it; the dashed placeholder (`CrescentPaintFavoriteSlots`) is drawn in the gap.
- *Tile.* `SidebarFavoriteTile` (a layer-backed view of the sidebar, ignored by layout and events) follows the pointer, centred, at the size of the slot (`CrescentFavoritesDropTile`). A tab drag shows it from `ShowFavoritesDrop` (called from the strip's drag target for a drag by the line and for Chromium's live drag), which also makes the dragged views transparent (as under the join preview, §16); a pin drag's ghost is made transparent and the tile shown instead (`SidebarRowDrag::Show`). Leaving the grid hides the tile and brings the row copy back. A Favorite dragged is its own tile (no new tile, no slot), and folders and split views keep their refusal and row copy.
- *Gone.* The outline round the whole area (`FavoritesOutline`) and `UpdateTabsDrop` showing one for a drag the strip decides on its own: over the grid only the slot and the tile show.
- *Drop.* The slot goes with the drop (`CrescentSetPendingSection` → `ApplyCrescentSection`, `RowDragTarget::favorite_slot` → `ToggleFavorite`): the pin becomes the `slot`th Favorite (`FavoriteSlotIndex`, never inside a split view), several rows keep their order from there. The Spaces page's cards show no Favorites, so nothing changes there.

**3. The grid like Arc's.** At most `columns` tiles to a row (the Settings choice, default 4). Fewer tiles than that are one row whose tiles share the whole width evenly (one: all of it, two: halves, three: thirds); `columns` or more are `columns` equal columns and further rows, a short last row keeping the columns' widths. `FavoriteTileAt` rounds the column edges from the whole width, so the last tile ends exactly at the container's edge and widths differ by at most a pixel. Tiles stay favicon-only and keep their gap (4) and corner style; hover, press, the context menu, the Favorites' height held for a drag and the "drag to add" card are unchanged (they read the tile's own bounds). A collapsed sidebar keeps its one column.

**Not done / limits.** The mark does not stop under the sidebar's kept-on-top header when the list is scrolled under it (the drop line has the same limit). A drag that tears off to another window leaves the marks until its end.

