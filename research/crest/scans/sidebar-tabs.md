# Crest scan: sidebar and tabs

Scope: what Crescent (Chromium views/C++) should port from Crest in the sidebar and tabs area. Crest is MPL-2.0, so every porting sketch below describes how to reimplement the behaviour. None of it copies Crest code.

- Crest root: `crescent-browser/Crest/`. Paths below are relative to it.
- Crescent root: `new-arc/`. Evidence paths are relative to it.
- Crest's tab and session rules live in a .NET core (`CrestCore/src/CrestCore`). Presentation is SwiftUI (`CrestShared/Features/*`) with Mac-specific code in `CrestMac/Features/*`.
- Crescent's sidebar is Chromium's native vertical tab strip, patched in `chromium/patches/0004-pinned-stash-lifecycle.patch` (tabs, stash, commands) and `0006-sidebar-and-window-views.patch` (the views), plus custom views in `chromium/crescent/*` (`folder_views.cc`, `site_preview.cc`, `keyboard_parity.cc`, `command_bar.cc`, `live_folders.cc`, `archive_views.cc`). State lives in prefs (`crescent.sidebar_folders`, `crescent.workspace_registry`).

Legend:
- **Status**: have, partial or missing.
- **Effort**: S is up to about 3 days, M is 1 to 3 weeks, L is longer or architectural.
- **Value**: user value, high, med or low.

---

## A. Sidebar data model and efficiency

### A1. One ordered tab list plus derived, diffable sidebar outline
- **Crest behaviour:** Folders, tabs and split groups interleave freely in Pinned, Saved and Open (Current). Reordering anywhere is stable across devices and windows.
- **How built:**
  - `CrestCore/.../Contracts/Session/TabState.cs` is a flat record with `Placement` (`TabPlacement.cs`: Pinned / Saved / Current), `FolderId`, `SplitGroupId`, `SavedUrl`, `KeepsPageLoaded`, `CustomTitle`, `LastActivatedAt`.
  - Folders are a separate ordered list with `ParentId` and an `OrderAnchorTabId`. An empty folder keeps its place before the tab it anchors to.
  - `Contracts/Session/Sidebar/SidebarOutline.cs` derives what the sidebar shows:
    - `Of()` builds one list per section and per folder.
    - `Fold()` collapses a contiguous run of the same `SplitGroupId` (at least 2) into one split row.
    - `Nest()` places each row inside its folder path and inserts empty folders at their anchor.
    - `Since(previous)` returns only the changed lists and removed folder IDs.
    - `ListsAlike()` is an O(n) check that ignores title, URL and icon changes.
  - `Domain/Tabs/Organization/FolderTree.cs` repairs folder trees (bounded depth, 500 folders, cycle-safe preorder).
  - `TabPlacement` carries per-section policy: `IsDurable`, `HoldsFolders`, `HoldsSplits`, `Capacity` (12 pins, overflowing to Saved), `IsGrid`, `FallbackRank`.
- **Crescent status:** partial.
  - Folders hold only pins and live in a separate pref list. `docs/import-rework-plan.md` notes that "Folders and loose pins are separate lists in Crescent, so Arc's interleaving…" is lost.
  - `chromium/crescent/folder_views.cc` `CrescentFolderPanel::Rebuild()` calls `contents_->RemoveAllChildViews()` and rebuilds every row on each pref or tab notification.
  - Today tabs stay in Chromium's TabStripModel.
- **Better?** Yes, on two counts:
  - Correctness: the interleaved order Arc imports need survives, and empty folders keep their position.
  - Efficiency: only changed lists re-render. Title and favicon changes never rebuild structure.
- **Porting sketch:**
  - Add `crescent/sidebar_outline.h`: a pure C++ function from (ordered tab descriptors, folder records) to a vector of lists. Each list is `{section, folder_id, rows}`, and each row is `{id, kind: tab|folder|split, depth, member_ids}`.
  - Add an `AnchorTabId` field to each folder pref record.
  - Keep the previous outline in `CrescentFolderPanel`. On change, compute a per-list diff and rebuild only the container view for each changed list.
  - Title and favicon changes go straight to the row view through its `WebContentsObserver` and never reach Rebuild.
  - Unit-test it like `workspace_registry_smoke.cc`.
- **Effort / value:** M / high, because it is the foundation for D, B3 and C.

### A2. Off-screen folder virtualization ("visible band")
- **Crest behaviour:** Long sidebars with hundreds of folders scroll smoothly. The changelog says that scrolling or laying out open folders no longer hangs.
- **How built:** `Features/Sidebar/Components/BrowserSidebarTabList/Support/BrowserSidebarVisibleBand.swift` and `BrowserFolderGroup/Components/BrowserFolderOffscreenPlaceholder.swift`.
  - The visible rect is quantized to quarter-screen steps.
  - A folder more than 2 screens away becomes a fixed-height placeholder. It is drawn again once it comes within 1 screen; the gap between the two is the hysteresis.
  - A folder is released only after it has stayed far across one full step.
  - Nothing is released during a drag (`hold(true)`).
  - Each folder has its own observable slot, so a step redraws only the folders whose decision changed.
- **Crescent status:** missing. Every folder row is built eagerly (`folder_views.cc` `AppendFolders`). There is a 2,000-pin import target (`docs/import-rework-plan.md`).
- **Better?** Yes, for the large Arc libraries Crescent imports (1,629 tabs and 111 folders in the real install noted in the import plan).
- **Porting sketch:**
  - In `SidebarFolderScrollView`, observe `ScrollView::GetVisibleRect()` changes.
  - Per top-level folder container, cache its last laid-out height.
  - Swap far folders for an empty `views::View` with that preferred height.
  - Use the same 2-screen / 1-screen thresholds and quarter-screen quantization.
  - Pin everything while `TabDragHandler` or a folder drag is active.
- **Effort / value:** M / med (high for heavy importers).

### A3. Drop targets pre-validated by the model ("lift plan")
- **Crest behaviour:** During a drag, an illegal target shows why it refuses the drop (for example "full split", "pinned full", "can't pin a split") inside the drag preview, instead of failing silently on release.
- **How built:**
  - `Features/Sidebar/Components/BrowserSidebarDrag/Models/BrowserSidebarLiftPlan.swift` asks the core once, when the lift starts, for a `DropTargetList`: every list, Space and current tab the selection may reach.
  - `BrowserSidebarDropRefusals` memoizes a dry-run `refusal(of: DropIntoList / DropOnSpace)` the first time each target is visited.
  - `BrowserSidebarDropVerdict.constraintMessage` supplies the text.
  - The batch menu uses the same dry run: `BrowserTabBatchMenu.swift` offers an item "only when the core would take it".
- **Crescent status:** missing. Folder and pin actions validate only when committed (`folder_registry.h` `IsValid*`).
- **Better?** Yes. It gives honest UI, and the per-target memo keeps a drag at O(targets visited).
- **Porting sketch:** Give each organizing operation in `folder_registry.h` and `workspace_registry.h` a `std::optional<Refusal> Check(...)` twin that runs on a cloned dict without committing. Call it from the drag controller and the context menus. Cache the results per drag session, keyed by target.
- **Effort / value:** S–M / med.

---

## B. Pins, saved tabs, folders and current tabs

### B1. Saved tab with home URL (saved location)
- **Crest behaviour:**
  - A durable (Pinned or Saved) tab remembers `SavedUrl`. When it navigates away it is "away", shown by an indicator.
  - Double-clicking the indicator, or choosing Reset from the menu, returns it home. Replace adopts the current page as home.
  - Closing only puts the page away. An option resets it to home on close.
  - An option returns home with one favicon click.
  - Middle-click unloads a durable tab and closes a current one.
- **How built:** `Domain/Tabs/BrowserTab.cs` provides `ReplaceSavedAddress`, `ReturnToSavedAddress`, `Place()` (which captures `SavedUrl` on becoming durable) and `IsAwayFromSavedAddress` (in `TabState`). `BrowserTabCollection.Lifetime.cs` provides `CloseDurable`.
- **Crescent status:** have.
  - The stash lifecycle is in `chrome/browser/ui/tabs/crescent_stash.*` (patch 0004).
  - `pin_state.h` provides `IsAwayFromSavedURL`.
  - Part 2 added "Reset to Saved URL" and part 5 added the away label (`docs/implementation-status.md`).
- **Gaps worth taking:** the double-click on an indicator, the "one favicon click returns home" option, and middle-click to unload a pin.
- **Effort / value:** S / med.

### B2. Pinned grid layout options
- **Crest behaviour:** The Favorites/pins grid balances rows automatically, or lets you choose 1–6 columns. Options stretch the last row to fill, set the tile scale, and keep each badge (sound or sharing) in the tile's bottom corner so the icon stays clickable.
- **How built:**
  - `Features/Tabs/Components/PinnedTabGrid/Models/BrowserPinnedTabReorderLayout.swift`:
    - columns = min(requested, fitting by minimum tile width)
    - automatic mode uses `PinnedTabGridLayout.columnCount`: rows = ceil(n / cap), cols = ceil(n / rows)
    - a short last row optionally shares the full width
    - a lifted tile keeps its view but occupies no slot, and a gap slot shows the insertion point
  - `BrowserPinnedTabSlotLayout` places the tiles.
- **Crescent status:** partial. The Favorites grid with drag into the grid exists (patch 0006 `pinned_tab_container_view.cc`); balanced-column and fill-row options do not.
- **Better?** The balanced-column formula avoids a lonely last tile, at almost no cost.
- **Porting sketch:** In the Favorites grid layout, compute columns with the formula above, add a pref for columns and fill-row, and render the insertion gap as an empty slot during drag.
- **Effort / value:** S / low–med.

### B3. Folders in both Saved and Current, nested, movable as a block
- **Crest behaviour:**
  - Folders exist in Saved and in Open (Current). They can nest, collapse, take a color or a symbol/emoji icon, and show an optional tab count.
  - Dragging a folder between sections moves its whole subtree.
  - Dropping a tab on the middle of another top-level current tab creates a folder around both.
  - Extension tab groups appear as current folders.
- **How built:**
  - `Domain/Tabs/BrowserTabCollection.Organization.cs`.
  - `Batch/BrowserTabCollection.Batch.cs` `FileSelected`/`FileRoots` move blocks in reverse order while threading the anchors, `FolderSelectedAround` creates a folder around a tab, and `FolderCycle` is the refusal for a cycle.
  - In the drop zones, `.currentTab(id)` claims the middle 50% of a row (`folderNestBand`) and `.folder(id)` nests into a collapsed folder.
- **Crescent status:** partial.
  - Nested folders hold pins only (`folder_registry.h`, `kMaxSidebarFolderDepth` = 32).
  - Rename, collapse and move (parts 17–19) are done through dialogs, not drag. Status Part 16 says "folder drag/drop and multiselection gestures remain unfinished".
  - There is no current-section folder. Chromium tab groups exist but are not presented as Arc-style folders.
- **Better?** Yes for Arc parity: users can organise Today tabs and promote a whole folder to pinned.
- **Porting sketch:**
  - Add `section: pinned|today` to each folder record.
  - Map today folders onto Chromium `TabGroup`s, so membership survives session restore for free.
  - Render both sections with the A1 outline.
  - "Move folder to section" pins or unpins every member tab in one transaction through crescent_stash, so saved URLs are captured.
  - Implement "drop tab on tab" as create-group-of-two.
- **Effort / value:** M–L / high.

### B4. Collapsed folders keep the active and loaded tabs visible
- **Crest behaviour:** As in Arc:
  - Closing a folder keeps visible under its header every tab that is loaded at that moment, plus the selected tab.
  - While the folder stays closed, a tab that is selected or loads joins them, and none leaves when it unloads.
  - Only opening the folder resets the set.
  - Nested closed folders show only the path to the kept tabs.
- **How built:**
  - `Features/Chrome/Models/BrowserCollapsedFolderTabVisibilityState.swift` is a pure state machine with three inputs: `expansionDidChange`, `selectionDidChange` and `residencyDidChange`.
  - `Features/Sidebar/Models/BrowserSidebarInteractionState.swift` keeps one observable box per folder assignment and prunes on Space change.
  - `BrowserSidebarSelection.itemUnits()` also walks the kept rows, so keyboard and range selection see them.
- **Crescent status:** missing. `folder_views.cc` line ~859 does `if (collapsed) continue;`, so the active pin inside a collapsed folder disappears.
- **Better?** Yes. This is core Arc behaviour, and it is cheap.
- **Porting sketch:**
  - Add a per-window `std::map<folder_id, std::set<tab_handle>> kept_`.
  - Update it from `TabStripModelObserver::OnTabStripModelChanged` (active change), from discard-state changes, and from the collapse toggle.
  - In Rebuild, render the kept pins for a collapsed folder, along with any intermediate collapsed ancestors.
  - Reset the set on expand.
- **Effort / value:** S / high.

### B5. Split group as a sidebar row
- **Crest behaviour:**
  - A split shows as one grouped row: a header with stacked member favicons, an optional name, emoji and tint, and a collapse chevron, with each member below as an ordinary tab row that can be focused, renamed, unloaded or closed.
  - Double-clicking the header renames the split. Middle-clicking the header closes the split and all its tabs.
  - Dragging the header moves the group. Dragging a member row moves only that tab out.
- **How built:**
  - `Features/Sidebar/Components/BrowserSidebarSplitGroupRow/*`.
  - Metadata is in `Contracts/Session/SplitGroupState.cs`: title, icon, tint and collapsed, each with its own modified-at time for per-field last-writer-wins merge.
  - Membership is a contiguous run on the tabs.
  - Runs shorter than 2 keep their group ID, so a staggered sync can reassemble the split, but render as plain tabs.
- **Crescent status:** partial. The Chromium native split tab renders as one combined tab slot, with no name, tint or collapse.
- **Porting sketch:**
  - Extend `SplitTabData` with a Crescent metadata side-table keyed by split ID in session extra data.
  - In the vertical tab strip's split tab view, draw a header row and child rows.
- **Effort / value:** M / med.

---

## C. Multi-select and bulk organize

### C1. Mixed selection of tabs, splits and folders with model-checked bulk actions
- **Crest behaviour:**
  - ⌘-click toggles an item and ⇧-click selects a range. A range runs over what the sidebar visibly shows: pins, Saved while expanded, Current, folder insides, and the kept rows of collapsed folders.
  - A selected folder covers its contents, and its children stop drawing as selected.
  - The context menu shows "N tabs selected" and offers: Copy Link URLs, Pin/Unpin N, Move to Current, Move to Folder (with new-folder entries), Move to Space (grouped), Combine in Split View, Separate Selected Splits, Keep Pages Loaded / Stop, Duplicate N, Unload N, Archive, Delete, Select All and Deselect All.
  - The whole selection can also be dragged.
- **How built:**
  - `Features/Sidebar/Services/BrowserSidebarSelection.swift` builds the selection units in outline order, `isCoveredBySelectedFolder` handles folder coverage, and `capture` sends a `SelectionPreview` query to the core.
  - `Components/BrowserTabBatchMenu.swift`.
  - In the core, `Domain/Tabs/Batch/BrowserTabCollection.Batch.cs` applies every action to a detached copy and checks every rule first, so a refusal changes nothing. It also requires whole splits (`IncompleteSplit`).
  - Pinned or saved tabs joining a split become Current copies, so durable shortcuts survive (`JoinSplit` in `BrowserTabCollection.Splits.cs`).
- **Crescent status:** partial.
  - Chromium's vertical strip multi-select gives native close, pin and group actions, and status QA16 fixed "multi-selection close".
  - Folder-panel pin rows (`FolderPinButton` in `folder_views.cc`) are separate buttons with no selection.
  - There is no bulk Move to Folder, Move to Space, Copy URLs, Keep Loaded or Combine in Split.
- **Better?** Yes. The atomic, all-or-nothing batch with a visible-order range is more predictable than Chromium's model-index range.
- **Porting sketch:**
  - Hold a per-window `SidebarSelection` with `{tab handles, folder ids}`, driven by click modifiers in both the tab strip and the folder panel.
  - Compute ranges from the A1 outline's visible order.
  - Build a `ui::SimpleMenuModel` whose items are enabled by the A3 `Check()` functions.
  - Commit through one `ScopedTabStripModelBatch` / pref transaction.
- **Effort / value:** M / high.

---

## D. Drag and drop

### D1. Zone-ranked sidebar drag with nesting, Space and page targets
- **Crest behaviour:**
  - Drag tabs, whole folders or split groups between Pinned, Saved and Open, into folders at any depth, onto a Space segment in the Space switcher (which moves the item to that Space), onto a current tab (which creates a folder), or onto the page (which starts or extends a Split View).
  - Rows slide apart to open a gap.
  - The drop animates the row landing in place, and the row ignores activation for 250 ms afterwards.
  - Edge autoscroll runs at the display's refresh cadence, and the Space strip autoscrolls during a lift.
- **How built:** `Features/Sidebar/Components/BrowserSidebarDrag/*`.
  - `BrowserSidebarReorderZone.swift`: zones are filtered by `accepts(item)` and by whether the lift plan offers them, then ranked by specificity (Space 3 > folder or current tab 2 > section 1 > page 0), then by nesting depth, then by area. There is a 160 pt slop past a section's end, so appending works. A nesting target claims only the middle 50% of a row, so the edges still reorder.
  - `BrowserSidebarReorderAim.swift`: when dragging a folder, horizontal pointer travel / indent width adds allowed nesting depth (outliner-style). Taller blocks probe with their moving edge (at least 1.5 row heights).
  - `BrowserSidebarReorderState.swift`: a stage → begin → land state machine with session tokens and expiry, projected layout (`displacement(for:)`), landing preview and `activationSuppression`.
  - Mac `CrestMac/Features/Sidebar/Components/BrowserSidebarDrag/Support/BrowserDragAutoscrollClock.swift` uses `CADisplayLink` scaled from a 60 Hz baseline, and `BrowserSpacePickerAutoscroll.swift` scrolls the Space strip.
  - `BrowserSidebarLiftFloatingPreview.swift` draws the drag art in a click-through transparent window above the browser. The art morphs between row, pinned tile and page-card shapes depending on the target.
- **Crescent status:** partial.
  - Chromium tab drag in the vertical strip, a Favorites drop band (`kCrescentFavoritesDropBand` = 44 in `vertical_tab_strip_region_view.cc`) and Favorites to Today conversion are present.
  - There is no drag into or out of folders, folder dragging, drop on Space icon, or drop-to-create-folder (status Part 16; `space_icon_views.cc` has no drop handling).
- **Better?** Yes. A ranked-zone resolver is simpler to reason about than per-view `CanDrop` chains, and the 50% nest band solves the "can't drag past a collapsed folder" problem.
- **Porting sketch:**
  - Add `crescent/sidebar_drop_resolver.h`, a pure resolver: zones `{kind, rect, specificity, depth}` plus pointer give a target. It is unit-testable.
  - Folder rows and Space icons register their zones in the screen coordinates of the vertical region view.
  - Hook into `TabDragHandler` / `DraggingTabsSession` (already patched in 0006) so that when the pointer leaves the tab list, the resolver is asked first, before Chromium's tear-off logic.
  - Add `views::DragController` support to `FolderPinButton` and folder headers, and use `ui::OSExchangeData` with a custom format carrying tab handles and folder IDs.
  - Draw the gap with a `views::BoxLayout` spacer of the dragged row height, animated with `gfx::SlideAnimation`.
  - On Mac, use `NSView` autoscroll or a `ui::Compositor` animation observer to step scrolling per frame.
- **Effort / value:** L / high.

### D2. Tab dropped outside every window opens a Blank Window
- **Crest behaviour:**
  - Dropping a tab on another window moves it there.
  - Dropping it outside every window opens a disposable Blank Window, a temporary workspace that borrows the Space's profile.
  - The torn-off window is placed so that the grabbed point on its measured row sits under the release point, clamped to the display.
  - The move is committed only after the window attaches and the assignments validate; cancelling leaves the tab in place.
- **How built:** `CrestMac/App/Services/BrowserMacWindowDropAction.swift`, `BrowserMacTabTearOffPlacement.swift`, `BrowserMacWindowCoordinator.swift`. The architecture is described in `Documentation/ARCHITECTURE.md` under "Windows on macOS".
- **Crescent status:** have (different semantics). Chromium's native tear-off makes a normal window. Status notes "cross-window split drag remain runtime gaps".
- **Better?** Prepare-then-commit is safer, and the placement detail is polish. The Blank Window semantics are optional.
- **Effort / value:** S for placement polish / low.

---

## E. Split View

### E1. 2–4 page splits with pair-local resizing and exact-width drop column
- **Crest behaviour:**
  - 2–4 live cards. A divider drag resizes only the two neighbouring cards and stops at a minimum width.
  - A new card takes 1/(n+1) of the width, and the existing cards shrink proportionally, so a lopsided pair stays lopsided.
  - Dragging a tab over the page opens a real placeholder column at the exact width the card will land with.
  - The fractions are persisted per window and committed once per drag.
- **How built:** `Features/SplitView/Support/BrowserSplitColumnLayout.swift`, a set of pure functions:
  - `widths()`: normalize, floor each card at the minimum, redistribute the overflow proportionally among the cards still above the floor, and absorb rounding residue into the widest card.
  - `fractionsAfterResize()`: change only the pair around the divider.
  - `fractionsInserting()`.
  - `insertionIndex()`: count the midpoints the pointer has passed.
  - `seedFractions()`: discard persisted fractions whose count no longer matches.

  Supporting files:
  - `Models/BrowserSplitWidthTransaction.swift` measures from a drag baseline, never from the previous frame, and commits only changes of at least 0.0005.
  - `Models/BrowserSplitColumnSlot.swift`: the placeholder is a slot, and member identity is stable, so a live page is never remounted.
  - The core caps a split at 4 members (`Domain/Tabs/BrowserTabCollection.Splits.cs`, `MaximumSplitMembers` = 4).
- **Crescent status:** partial.
  - Chromium native 2-pane split (`multi_contents_view.cc` patched for insets and radius).
  - Keyboard pane focus and close come from `keyboard_parity.cc` (`ActiveSplitTabs`, ⌃⇧1–4).
  - Status lists "three/four-pane and nested rendering" as open, and the portable model already allows 4 panes.
- **Better?** Yes. The algorithm is small, deterministic and testable, and it matches the model Crescent already has.
- **Porting sketch:**
  - Generalise `MultiContentsView` from 2 to N `ContentsContainerView`s, with one `MultiContentsResizeArea` per gap.
  - Store `std::vector<double> fractions` on the split data, persisted in session extra data.
  - Implement the four pure functions in `crescent/split_layout.h` with smoke tests.
  - Extend Chromium's split drop target to compute `insertionIndex` across N cards and insert a placeholder `views::View` column during the drag.
- **Effort / value:** L / high.

### E2. Split card ergonomics
- **Crest behaviour:**
  - Move Split Card Left/Right (⇧⌘←/→).
  - ⇧⌘-press and drag a card to carry it, using a page snapshot as the drag image.
  - Focus follows pointer (optional).
  - Open Link in Split View from the link context menu.
  - Split With Next Tab.
  - Remove Tab From Split, and Separate All (⌥⌘U).
  - Closing the focused card keeps the rest of the group.
- **How built:**
  - `CrestMac/Features/SplitView/Services/BrowserSplitCardLiftState.swift` is an explicit idle → staged → carrying → settling state machine with tokens.
  - `Components/BrowserSplitCardPointerMonitor.swift` handles focus follows pointer.
  - `StepSplitMember` and `LeaveSplit` are in the core.
- **Crescent status:** partial.
  - Focus and close pane exist (`keyboard_parity.cc`), and separate split is bindable.
  - Missing: move card left/right, focus follows pointer, Open Link in Split View, and card carry.
- **Porting sketch:**
  - Move left/right means reordering split members in TabStripModel and swapping fractions.
  - Focus follows pointer can be an `ui::EventHandler` on `MultiContentsView` that activates the hovered pane after about 100 ms without a button press.
  - Add a link context menu item in `RenderViewContextMenu`.
- **Effort / value:** S–M / med.

---

## F. Peek

### F1. Peek: link preview card above the page, promote to tab
- **Crest behaviour:**
  - Opening a Peek:
    - Optionally, every cross-site link from a pinned or saved tab opens in Peek (host compared without www, IDN-aware).
    - A configurable modifier (⌥, ⌘ or ⇧-click) opens Peek explicitly.
    - The context menu has an entry.
  - The card grows from the link's rectangle, dims only the page behind it (optional), and has a size share setting from 0.8 to 1.
  - ⌘W closes it and ⌘O promotes it to a tab (or "Open in" another Space).
  - It stays attached to its source tab across tab and Space switches.
  - A page released under memory pressure shows a Restore button.
  - New windows opened from a Peek load inside the Peek.
  - Settings offers "Test Peek".
- **How built:**
  - Decision: `CrestCore/.../Contracts/Links/LinkNavigationDecision.cs` `For(...)`. It is pure: modifiers, placement and saved URL give Navigate, PeekModifier, PeekSavedSite, BackgroundTab or ForegroundTab. It is mirrored in `Documentation/LinkOpeningPolicy.md`.
  - Presentation: `Features/TransientBrowsing/*`.
    - `BrowserTransientCardArrangement` has pointer, sheet and canvas rooms; the pointer room uses a 24 pt margin, 15 pt radius and a shadow.
    - `BrowserTransientPresentationState` handles the scrim (0.34, or 0.08 while staged) and the scale from the source.
  - Lifetime: `BrowserTransientLeaseDisposition` (notPresented, sourceMissing or sourceLocked releases the page) and `BrowserTransientPagePromotion` (adopts the live page into the new tab when possible).
  - Mac: `CrestMac/Features/TransientBrowsing/Models/BrowserPeekModel.swift`.
- **Crescent status:** missing. Status QA16 lists "Little Arc, Peek … remain unimplemented", and settings parity lists Peek as remaining.
- **Better?** It is a core Arc feature. The pure decision function is a good template.
- **Porting sketch:**
  - Decision: add `crescent/link_disposition.h` with the same truth table.
  - Hook: hook `Browser::OpenURLFromTab` / `NavigateParams` for user-activated top-level links in tabs with a stash saved URL (`crescent_stash`), and for configured modifiers.
  - Hosting the page:
    - Create a child `content::WebContents` (same Profile; site_preview.cc already creates one with `WebContents::Create`).
    - Host it in a `views::WebView` inside a `views::Widget` child of the BrowserView, positioned over the contents area with insets and shadow.
    - Add a scrim view over `MultiContentsView`.
  - Promote: insert the same WebContents into TabStripModel (`TabStripModel::InsertWebContentsAt`), so the page is adopted without reload.
  - Scoping: key the Peek per source tab using a `TabInterface` user data, show or hide it on active-tab change, and give it a close/promote toolbar.
- **Effort / value:** M–L / high.

### F2. Drag a link to pull out a live Peek
- **Crest behaviour:**
  - Dragging a web link pulls out a live Peek that follows the gesture, grows with distance, and fades in as the page loads.
  - Releasing keeps it open. A pull back towards the link cancels it.
  - Holding ⌥ drags the link normally.
- **How built:**
  - `Domain/BrowserTransientBrowsing/Peek/BrowserPeekMotionState.swift` `BrowserPeekPullSession`:
    - Velocity is smoothed with an exponential weight over a 35 ms window; samples older than 120 ms reset it.
    - Scale = 0.08 + 0.72·(1 − e^(−distance/180)).
    - On release, the Peek opens if distance ≥ 28 pt and radial velocity ≥ −12 (so a resting hand commits and a pull back cancels).
  - `BrowserLinkPullSample.swift` holds normalized samples.
  - The Chromium hook is `CrestMac/Infrastructure/WebKit/LinkDrag/BrowserLinkDragController.swift` ("renderer URL drag that passed Chromium's drag policy").
- **Crescent status:** missing.
- **Porting sketch:**
  - Intercept `WebContentsViewDelegate::StartDragging`. Chrome's Mac view delegate sees the `DropData` with a URL.
  - If it is a link and ⌥ is not held, cancel the native drag and start a pointer-tracking session in `BrowserView`.
  - Reimplement the motion equations and drive the F1 Peek widget's transform from them.
- **Effort / value:** M (after F1) / med.

---

## G. Quick Window, shared windows and Blank Window

### G1. Quick Window (Little Arc): external link in the right Space, promote to tab
- **Crest behaviour:**
  - Links from other apps open a small window in a Space chosen by URL routing rules, then the most recent Space or a chosen Space.
  - Placement and focus:
    - It opens over the source app's window and returns focus there on close.
    - It remembers its size and cascades.
  - Toolbar and navigation:
    - Back/Forward, Site Controls, pinned extensions with overflow, and the command palette in place (⌘L).
    - A Space picker in the address field moves it to another Space's session.
    - "Open in" promotes it to a tab in a chosen Space, adopting the live page.
  - Other features:
    - The same URL in the same Space is de-duplicated.
    - Optionally, it remembers the chosen Space per site.
    - It auto-archives after 1, 6, 12 or 24 h of inactivity, and archived Quick Windows keep their own reason and filter in Archive.
    - A global shortcut opens a blank Quick Window even from other apps.
    - `window.open` popups such as Google or Apple sign-in open as a Quick Window over the opener, on the opener's engine.
- **How built:**
  - Domain:
    - `Domain/BrowserTransientBrowsing/QuickWindow/BrowserQuickWindowRequest.swift` (equality is assignment + URL unless it is a popup).
    - `Contracts/Session/ArchiveReason.cs` `QuickWindow`.
  - Mac UI:
    - `CrestMac/Features/QuickWindow/Models/BrowserQuickWindowSourceApp.swift` (window-list lookup by owner PID).
    - `BrowserQuickWindowView/Models/BrowserQuickWindowModel.swift`.
  - Lifetime: `Services/BrowserTransientBrowsingPreferences.swift` (`BrowserTransientArchiveTimer` restarts on activity).
  - Help: `HelpCenter/docs/browsing/peek-and-quick-window.md`, `link-routing.md`.
- **Crescent status:** missing ("Little Arc … unimplemented"; routing remains).
- **Porting sketch:**
  - Open: create a `Browser` of `TYPE_POPUP` (or an app-popup-like type) with a Crescent property `quick_window_space`, sized to 0.8 of the screen work area. Route external URLs via `StartupBrowserCreator` / `app_controller_mac.mm` (already patched).
  - Toolbar: add a custom toolbar view with a Space picker.
  - Promote: use `chrome::MoveTabsToExistingWindow`-style detach/attach into the main window, setting the Space key.
  - Archive: an inactivity `base::OneShotTimer` archives into the Archive with a `quick_window` reason.
  - Focus return: record `NSWorkspace.frontmostApplication` before showing and reactivate it on close.
- **Effort / value:** L / high.

### G2. Shared windows over one workspace
- **Crest behaviour:**
  - ⌘N opens another view onto the same Spaces and tabs, and each window keeps its own selected Space and tab.
  - When two windows show the same tab, the focused window holds the live page and the other shows a snapshot, taking over when focused.
  - Closing a window keeps its tabs.
- **How built:** `Documentation/ARCHITECTURE.md` "Windows on macOS". The core owns `ShowSpace` and `ShowTab` per window, and there is one `BrowserTabRuntime` per tab with a shared `BrowserPageHost`.
- **Crescent status:** missing. Chromium windows own disjoint TabStripModels, and Spaces filter one window's strip (`workspace_selection.h`).
- **Better?** It is closer to Arc and avoids "where is my pinned tab" confusion. It is an architectural shift in Chromium.
- **Porting sketch:** A pragmatic middle ground: share only pinned and Favorite definitions across windows (the pref already holds folders). Each window materialises its own unloaded stash tabs from the shared pin records (the `live_folders.cc` and `AddUnloadedSpaceTabs` pattern), and a pin open in another window shows "Open in other window". Full live-page handoff is not worth the cost.
- **Effort / value:** L / med.

### G3. Blank Window (disposable workspace on the same sign-ins)
- **Crest behaviour:** ⌥⌘N opens a window using the current Space's cookies, passwords and extensions. Its tabs, folders, history and archive are temporary and discarded when it closes.
- **Crescent status:** missing.
- **Porting sketch:** A normal Browser with a session-exclusion flag: skip `SessionService` tracking for it via `SessionServiceBase::ShouldTrackBrowser`, and suppress history with `HistoryTabHelper` per tab (or a scoped history-delete on close).
- **Effort / value:** M / low.

---

## H. Hover previews

### H1. Tab hover card with snapshot, and the "aim triangle"
- **Crest behaviour:**
  - Resting on a sidebar tab for 500 ms shows a card with title, domain and the last picture of its page. While a card shows, it moves to another tab after 120 ms.
  - Crossing other tabs while heading into the card waits 350 ms, so the card is not stolen.
  - The card leaves 150 ms after the pointer leaves both the tab and the card. It is dismissed on click, key, scroll or Escape.
  - It ignores rows that slide under a parked pointer.
  - The card grows out of the row edge, from 0.2 scale.
- **How built:**
  - `Features/TabPreview/Models/BrowserTabPreviewState.swift`:
    - The delays are named constants.
    - `isHeadingForCard` is a point-in-triangle test from the exit point to the card's near edge (the "menu aim" algorithm).
    - `parkedPointer` rejects rows that appear under an unmoved pointer.
    - The pointer-presence poll eases from 100 ms to 500 ms after 2 s.
  - `Support/BrowserTabPreviewGrowth.swift` handles the growth animation.
  - `Components/BrowserTabPreviewCard.swift` never loads or wakes a page.
  - Mac: `CrestMac/Features/TabPreview/BrowserMacTabPreviewLayer.swift`.
- **Crescent status:** partial.
  - `site_preview.cc` gives live Glance previews for Gmail, Calendar, GitHub, Notion, Linear and Figma Favorites (`kShowDelay` = 500 ms, `kHideGrace` = 350 ms, 120 ms poll).
  - The folder popup exists (`FolderPreviewContents` in `folder_views.cc`).
  - Generic tabs rely on Chromium's native hover card (`UpdateHoverCard` in the patch).
  - There is no aim-triangle logic.
- **Better?** The aim triangle and the parked-pointer guard fix the classic "card jumps to the tab I crossed" bug, and they apply directly to `site_preview.cc` and the folder popups.
- **Porting sketch:**
  - Add a small `crescent/hover_intent.h`: a state struct with rest, move, aim and leave delays, the triangle test, and the parked-pointer check.
  - Drive it from the `OnMouseEntered`/`OnMouseExited` handlers of folder rows, pins and Favorites.
  - For generic tab cards, keep Chromium's `TabHoverCardController` / `ThumbnailTabHelper` images but anchor the bubble beside the vertical strip.
- **Effort / value:** S / med.

### H2. Snapshot cache policy for previews and the MRU switcher
- **Crest behaviour:** Previews, the recent-tabs switcher and secondary windows show recent page pictures without waking tabs.
- **How built:** `CrestShared/Infrastructure/Pages/BrowserTabPictures.swift`.
  - Size and format: width 320 pt, compressed at 0.7 quality, only the top kept (aspect at most 0.75). Pictures are in memory only.
  - When it captures: after the tab has been shown for 1.5 s, so tabs passed through are skipped, and again after load finishes or navigation. At most once per 10 s per tab, and once per 30 s per address unless reloaded.
  - Limits: capacity of 100 with LRU eviction. Nothing is captured while no feature wants pictures or while a Space is locked, and everything is dropped when the feature is turned off.
- **Crescent status:** partial. Chromium `ThumbnailTabHelper` exists, with a different policy.
- **Porting sketch:** Wrap `ThumbnailTabHelper` capture triggers with these gates (settle delay and minimum interval), and feed H1 and L2 from one per-window cache.
- **Effort / value:** S / med.

### H3. Folder card with search and nested tab cards
- **Crest behaviour:**
  - The folder card's search field narrows rows by title or site, and Return opens the first match.
  - The card stays while the query is non-empty.
  - Its rows are real sidebar rows: they open, unload, close, have menus, and can be dragged out of a collapsed folder.
  - A tab's own card appears beside the folder card.
  - The search takes the keyboard only if the user was not typing within the last 1 s.
- **How built:** `Features/TabPreview/Components/BrowserFolderPreviewCard.swift`. The nested `inner` preview state is in `BrowserTabPreviewState`.
- **Crescent status:** have (core). QA31 searchable folder popup and `folder_preview_policy.h` are in place.
- **Gaps:** opening the first match on Return, the typing-pause guard, the nested tab card, and dragging out of the popup.
- **Effort / value:** S / low–med.

---

## I. Floating and auto-hide sidebar

### I1. Edge-hover floating sidebar with dock/undock morph
- **Crest behaviour:**
  - Three presentations: docked, floating and collapsed.
  - With the sidebar hidden, a 14 pt strip at the leading edge reveals it as a floating card over the page (7 pt inset, 18 pt radius). The strip width is configurable.
  - It reveals only in the focused window, and stays out while a menu, preview card, drag or resize is active.
  - It retreats 0.30 s after the pointer leaves, with a 30 pt exit margin.
  - Full-screen video forces floating mode, and the hover edge keeps working there.
  - Docking animates in two phases: the page moves aside (0.22 s), then the card attaches (0.16 s). Hiding morphs the docked sidebar into a floating card (0.28 s) before it retreats.
  - The sidebar can sit on either side.
- **How built:**
  - `Features/Browser/Models/BrowserSidebarPresentation.swift` (value types per presentation).
  - `Support/BrowserCollapsedSidebarRevealMetrics.swift` (pointer and touch metrics).
  - `Components/BrowserCollapsedSidebarRevealControl.swift` (accessible as a button).
  - `CrestMac/Features/Browser/BrowserRootView/Models/BrowserRootModel.swift`: `hideSidebar` / `dockSidebar` with morph revision counters to cancel stale animations, and `dismissFloatingSidebarIfInteractionAllows`.
  - `DesignSystem/Tokens/CrestMotion.swift` supplies the timings.
- **Crescent status:** missing. Part 7 has ⌘S show/hide only ("Visibility is window-local"), and there is no hover reveal.
- **Better?** It is core Arc UX, and it stops users losing the sidebar.
- **Porting sketch:**
  - Hover detection: in `BrowserView`, add an invisible 14 px edge view (or an `ui::EventHandler` pre-target on the root view checking `event.location().x()`), active only when the vertical tab region is hidden and the window is key.
  - Floating card: on rest, reparent the `VerticalTabStripRegionView` into an overlay `views::Widget` (child, with `kShadow` and rounded corners) over the contents, or re-lay it out with `SetPaintToLayer` and offset it over `MultiContentsView`.
  - Retreat: `base::OneShotTimer`, cancelled while `views::MenuController::GetActiveInstance()` exists or a Crescent popup is open.
  - Animation: `gfx::SlideAnimation` with `gfx::Tween::EASE_OUT`.
  - Immersive fullscreen: reuse `immersive_mode_controller_mac.mm` (already patched).
- **Effort / value:** M / high.

---

## J. Archive, auto-close, suspension and memory

### J1. Auto-archive current tabs (Crescent already has this)
- **Crest:** `Domain/Tabs/BrowserTabCollection.Lifetime.cs` `CleanupCurrentTabs` archives non-durable tabs whose `LastActivatedAt` is older than the lifetime. It keeps the selected tab, tabs other windows show, and tabs whose page runs media (`CleanUpCurrentTabs.cs`). Archive reasons are typed (`ArchiveReason.cs`) with filter groups.
- **Crescent status:** have. The auto-archive policy protects active, pinned, grouped/split, media/capture and unload-sensitive tabs (status). Archive UI and Library are in `archive_views.cc` and `library_views.cc`.
- **Gap:** Crest has per-Space lifetimes plus a distinct Quick Window archive filter. Effort S, value low.

### J2. Per-tab Keep Loaded, explicit Unload, and memory-pressure ordering
- **Crest behaviour:**
  - "Keep Loaded" protects a tab, singly or in bulk, from ordinary unloading.
  - "Unload" releases the page but keeps the tab, singly or in bulk. Middle-click unloads a durable tab.
  - Unloaded tabs can be dimmed (optional).
  - Under memory pressure, off-screen pages are unloaded oldest-hidden first. Excluded are: shown pages, pages running media (playing, capture or PiP), Keep Loaded tabs, pages in agent use, Peek and Quick Window pages, and pages that have not yet shown a document (so a popup's opener survives).
  - On critical pressure, offscreen native content is released too. The number released per level comes from the platform.
- **How built:**
  - `CrestCore/.../Application/Pages/Intents/ReportMemoryPressure.cs` (candidate filter, then ordered by `HiddenSince`, then `ReleaseLimit(level)`).
  - `Application/Pages/Page.cs` (`HiddenSince`, `RunsMedia`).
  - `TabState.KeepsPageLoaded`.
  - `CrestShared/Infrastructure/Pages/BrowserPageHost.swift` `relieveMemoryPressure`.
  - Policy text is in `Documentation/LinkOpeningPolicy.md` "Loading and residency".
- **Crescent status:** partial.
  - Chromium Memory Saver / TabManager discards.
  - Pins discard on close (crescent_stash), with the "— Saved" label in `folder_views.cc`.
  - Missing: a per-tab Keep Loaded flag, an Unload command or menu item for any tab, and bulk unload.
- **Better?** The explicit user controls are what matter. Chromium's discarder is already good, and the "never discard a page with no committed document" rule is worth checking against Chromium's.
- **Porting sketch:**
  - Store a `crescent.keep_loaded` bool in tab session extra data.
  - Make the discard-eligibility check (performance_manager `PageDiscardingHelper` / `CanDiscard` path, or TabLifecycleUnit; verify the name in the 157 checkout) refuse when the flag is set.
  - Add "Unload Tab" to the tab context menu through `TabLifecycleUnitExternal` / `DiscardTab`.
  - Add a pref for dimming discarded rows.
- **Effort / value:** S–M / med.

---

## K. Sidebar widgets and tab status marks

### K1. Now Playing widget deck
- **Crest behaviour:**
  - A card at the bottom of the sidebar for each tab playing media: artwork, title, owner tab name and favicon, and play/pause and next/previous buttons.
  - Clicking the card goes to the tab. Each card can be dismissed.
  - With several cards, a swipeable deck with a side stepper appears, plus VoiceOver adjustable actions.
  - The deck shows across Spaces and Profiles, and is hidden in private windows.
  - A software-update card shares the deck.
- **How built:** `Features/SidebarWidgets/*` (`BrowserSidebarWidgetHost`, `BrowserSidebarWidgetDeck` stacked cards with depth offset and a drag gesture, `BrowserNowPlayingSidebarWidget`) and `Application/SidebarWidgets/*`, `Application/MediaSessions/*` (Media Session metadata, an action performer, and an audio spectrum feed).
- **Crescent status:** missing. There is no media widget in `chromium/crescent`.
- **Better?** Arc has this, and it is highly visible.
- **Porting sketch:**
  - Read `global_media_controls::MediaItemManager` / `MediaNotificationService` (already in Chrome) for items and actions.
  - Render a `views::View` card above the footer in `VerticalTabStripRegionView` (`content_area_view_` already hosts Crescent children).
  - Switch between multiple items with a horizontal-swipe handler like `SpaceRowScrollView`.
- **Effort / value:** M / med–high.

### K2. Tab status marks with actions
- **Crest behaviour:**
  - Status marks: playing (blue, with an animated equalizer driven by the audio spectrum), muted, shared (another page captures this tab: go to the sharing tab, stop sharing), sharing (this page captures another), and agent use.
  - Each mark is a button for one action or a menu for several.
  - On pinned tiles the badge sits in the bottom corner.
- **How built:** `Features/Tabs/Models/BrowserTabStatus.swift` (an ordered `all` list, so a new status is a new instance), `BrowserTabStatusAction.swift`, `Components/TabStatus/BrowserTabEqualizerLayer.swift`.
- **Crescent status:** partial. Chromium alert indicators (mute on click) are present, but there are no "go to sharing tab" actions and no badges on Favorites tiles.
- **Effort / value:** S / low.

---

## L. Keyboard navigation

### L1. Next/previous tab in visible sidebar order
- **Crest behaviour:** ⌥⌘↑/↓ step through the rows as the sidebar shows them. A split is one stop, the insides of collapsed folders are skipped (except kept rows), collapsed Saved is skipped, and the order wraps. A tab not shown steps from where it lives in order.
- **How built:** `Contracts/Session/Sidebar/SidebarOutline.cs` `Stops`, `Step` and `Swipe` (iPhone card-by-card through splits).
- **Crescent status:** partial. `IDC_SELECT_NEXT_TAB` is rebound to ⌥⌘↓ (patch 0004) with Space filtering, but the order is TabStripModel order, not visible order: Favorites grid, then the folder panel, then Today.
- **Porting sketch:** Use the A1 outline's `Stops` in a Crescent override of next/previous tab.
- **Effort / value:** S (after A1) / med.

### L2. Most-recent-tab switcher (hold ⌃Tab)
- **Crest behaviour:**
  - Tapping ⌃Tab jumps to the last tab. ⌃⇧Tab goes to the tab used longest ago.
  - Holding ⌃Tab for more than 100 ms shows up to 5 cards with previews:
    - Tab and the arrow keys move between cards, 1–5 jump to one, and Return or releasing ⌃ commits.
    - Escape cancels, and a click outside closes the switcher.
    - The list refreshes every 250 ms while open, and the highlight survives list changes.
    - A split counts as one item.
  - The switcher can be turned off.
- **How built:**
  - `CrestMac/Features/RecentTabSwitcher/Models/RecentTabSwitcherSession.swift` is a pure state machine. Held modifiers are those of the binding minus Shift, and Shift reverses direction. A key press without the held modifiers means the release was missed, which ends the session.
  - `Services/BrowserMacRecentTabSwitcher.swift`.
  - The MRU comes from the core: `Application/Device/Queries/RecentTabs.cs`, per window, in memory.
- **Crescent status:** missing. Status QA16 lists "the recent-tabs switcher overlay remain unimplemented".
- **Porting sketch:**
  - Keep a per-window, per-Space MRU from `TabStripModelObserver` activation.
  - Bind ⌃Tab to a Crescent command.
  - On the first press, start a session and a 100 ms timer. Show a `views::Widget` overlay with 5 cards, using H2 thumbnails.
  - Watch for the modifier release through a pre-target `ui::EventHandler` on `ET_KEY_RELEASED` of `VKEY_CONTROL`, with an `NSEvent` flagsChanged fallback on Mac.
- **Effort / value:** M / high.

---

## M. Animations and motion

### M1. Named motion tokens with Reduce Motion applied everywhere
- **Crest behaviour:** Every transition has a named duration. Reduce Motion replaces slides with fades.
- **How built:** `DesignSystem/Tokens/CrestMotion.swift`. Examples:

  | Token | Duration |
  | --- | --- |
  | hover | 0.14 s |
  | disclosure | 0.20 s |
  | drag source | 0.20 s |
  | drag preview | 0.18 s |
  | collection change | 0.22 s |
  | Space swipe settle | 0.32 s |
  | sidebar morph | 0.28 s |
  | dock approach / attach | 0.22 / 0.16 s |
  | retreat | 0.30 s |
  | Peek entrance / dismissal | 0.28 / 0.22 s |
  | content reveal | 0.12 s |

  The stop symbol is delayed 200 ms so instant loads never flash. A boundary shake (0.36 s) shows a swipe has nowhere to go.

  `DesignSystem/Animations/CrestCollectionMotion` animates collection changes by identity.
- **Crescent status:** partial. Prism theme tokens exist (`themes.h`, `prism_views.cc`), but there is no central motion token set, and folder rows rebuild without animation.
- **Porting sketch:**
  - Add `crescent/motion.h` with `base::TimeDelta` constants and a `ShouldAnimate()` that respects `gfx::Animation::PrefersReducedMotion()`.
  - Use `views::AnimationBuilder` for row insert, remove and disclosure once A1 gives stable row identity.
- **Effort / value:** S / med.

---

## Where Crescent is already ahead or equal
- **Glance previews:** live, signed-in site previews for Gmail, Calendar, GitHub, Notion, Linear and Figma Favorites with a "+" create action (`site_preview.cc`, `site_preview_policy.h`). Crest only shows snapshots.
- **Live Folders** (`live_folders.cc`). Crest has none.
- **Clear Today and auto-archive policies** (`clear_today.h`, archive policy). These are at parity.
- **Stash and saved URL lifecycle** (patch 0004 `crescent_stash`). This is at parity; see B1 for the small gaps.
- **Searchable folder previews** (QA31). These are at parity; see H3 for polish.

---

## Ranked top-10 port list

| Rank | Port | Why first | Effort / value |
| --- | --- | --- | --- |
| 1 | B4: collapsed folder keeps active and loaded tabs visible | Arc-defining behaviour. Fixes the active pin vanishing (`folder_views.cc` `if (collapsed) continue;`) | S / high |
| 2 | I1: edge-hover floating sidebar with dock/undock morph | Core Arc UX. Crescent only has ⌘S hide | M / high |
| 3 | A1: unified ordered outline with per-list diffing | Unblocks D1, C1, B3 and L1. Removes full-panel rebuilds and keeps imported folder/pin interleaving | M / high |
| 4 | F1: Peek (auto for cross-site links from pins, modifier-click, promote with live-page adoption) | Listed as unimplemented. High daily value | M–L / high |
| 5 | L2: hold-⌃Tab recent-tab switcher with previews, plus the H2 snapshot cache | Listed as unimplemented. Self-contained | M / high |
| 6 | D1: zone-ranked drag into and out of folders, onto Space icons, onto tabs (folder) and onto the page (split), with the A3 refusal messages | Biggest organisation gap (Part 16 "folder drag/drop unfinished") | L / high |
| 7 | C1: mixed multi-select with atomic bulk Move to Folder/Space, Copy URLs, Split, Keep Loaded and Unload | Natural follow-on to A1 and D1 | M / high |
| 8 | G1: Quick Window (Little Arc) with Space picker, promote to tab, inactivity archive and focus return to the source app | Listed as unimplemented. Pairs with link routing | L / high |
| 9 | E1: 3–4 pane splits with pair-local resize and an exact-width drop column, using `BrowserSplitColumnLayout`-style pure math | The model already allows 4 panes, but rendering is 2 | L / high |
| 10 | K1: Now Playing sidebar widget on Chromium's `MediaItemManager` | Visible Arc parity at moderate cost | M / med–high |

Next tier, all S–M:
- H1: hover-intent aim triangle for `site_preview.cc` and folder popups.
- J2: Keep Loaded and Unload commands.
- L1: visible-order next/previous tab.
- A2: folder virtualization for large imports.
- E2: split card move and focus-follows-pointer.
- M1: motion tokens.
- F2: link-pull Peek.
