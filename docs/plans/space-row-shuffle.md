# Any icon in the Space row can be dragged anywhere (design)

Status: design, 2026-12-09. Follows #330 (97da5de0), which lets a Space's icon
move only among its own Profile's Spaces.

## Why

The owner's browser has five Profiles with one Space each. #330 keeps a drag
inside its Profile's group, so in that browser no icon can move. The owner
wants every icon in the sidebar's bottom row to be draggable to any place, and
the others to slide aside as it passes, like shuffling cards. Arc keeps one
list of Spaces in its bar whatever Profile each Space uses.

## What the row is today

Two places build the same order: `SpaceSwitcher::Rebuild`
(`chromium/crescent/space_icon_views.cc`) and `Stops()`
(`chromium/crescent/profile_handoff.cc`, used by Next/Previous Space and the
swipe pager). Both walk `GetAllProfilesAttributesSortedForDisplay()` (Profiles
by name), skip omitted Profiles, and for each Profile add:

- a loaded Profile with a writable registry: one icon per Space, in the order
  of its `crescent/workspace_registry` `spaces` list (synced through the Hub);
- otherwise: one icon for the Profile itself (empty Space id). A click loads
  the Profile and hands the window to it.

Go to Space N (⌃1–9) counts only the window's own Profile's Spaces
(`SpaceIds` in `keyboard_parity.cc`).

## Proposal

### 1. One order for the whole row, kept on this computer

A new local-state pref `crescent.space_row_order`: a list of strings, one per
icon the person has placed:

- `"<profile dir base name>/<space id>"` for a Space;
- `"<profile dir base name>"` for the icon of a Profile that isn't loaded.

The base name (`Default`, `Profile 3`) is stable for the Profile's lifetime and
is not personal data. Space ids are UUIDs already.

(Since 2027-01-02 the computers of one library share it, SPEC 6.13 `order.spaces`; what follows is how it was built.)
The interleaving of Profiles is per computer and is not synced: the Hub syncs
each Profile's own data, and another computer may not have the same Profiles.
The order of Spaces *inside* one Profile stays the synced registry order, as
in #330.

### 2. Building the row (pure function, `space_row_order_policy.h`)

Revised after Astra's design review (2026-12-09).

Input: for each Profile in today's natural order, either its Spaces in
registry order (loaded, writable registry) or "collapsed" (not loaded, or no
usable registry: one icon); and the saved key list. Output: the row, every
visible item exactly once.

1. **Read the saved keys.** Drop malformed and duplicate keys. A key is a
   *slot* owned by its Profile; keys of Profiles that no longer exist are
   ignored.
2. **Expanded Profile.** Its slots are its Space keys that still exist, plus
   its Profile-only key if present (an earlier placeholder drag: its Spaces go
   there, together). The Profile's Spaces fill its slots *in registry order*
   (registry order wins over the saved key order). Spaces left over (new, or
   from sync) go right after the Profile's last slot, in registry order.
   Example: saved `A1, B1, A2`, sync makes A's registry `A0, A1, A2` → row
   `A0, B1, A1, A2`.
3. **Collapsed Profile.** Shows one icon at its *first* slot. Its other slots
   are kept in the saved list untouched (they come back when it loads).
4. **A Profile with no slot** goes at the end, in natural order.
5. With an empty pref the result is exactly today's order.

The same function returns the row as `(profile, space)` pairs, used by the
footer row (`SpaceSwitcher::Rebuild`), `Stops()` (click animation direction,
swipe neighbours, Next/Previous), Go to Space N, and the Library's Spaces page
(section 7). Nothing else orders Spaces for display.

Pruning: on confirmed Profile removal (`ProfileAttributesStorage` observer
`OnProfileWasRemoved`) its keys go; a deleted Space's key goes at the next
save. When "Move to Profile" gives a Space a new id, the key moves with it.

### 3. A drop

The drag holds the row as it showed (ordered `(profile, space)` pairs) and the
new place. In the posted save task:

1. Rebuild the live row. If it differs from the snapshot, do nothing and
   restore the shown layout (same rule as #330).
2. Recheck: a normal, not off-the-record window; Local State writable; the
   dragged Profile's registry writable if it will be written.
3. Compute the new saved list by merging the new visible order with the
   hidden slots of collapsed Profiles (section 2.3), and write Local State.
4. A single-icon move can change the relative order inside **only the
   dragged Profile**. If it did, apply `MoveSpaceTo` with the Profile-relative
   index to the *latest* registry (keeps other edits), so the order inside a
   Profile still syncs. A pure interleave writes only Local State.
5. Dragging a collapsed Profile's icon moves all of that Profile's slots to
   the chosen place, in their current order.
6. `crescent.space_row_order` is registered in Local State and observed by
   every `SpaceSwitcher` (a `PrefChangeRegistrar` on Local State) and the
   Spaces page; one refresh is queued after the writes.

### 4. The drag ("shuffling cards")

Same gesture and cancel rules as #330 (threshold, Escape, release off the
row, window losing focus, sidebar hidden, right-click), with these changes:

- Every icon can be lifted, including a collapsed Profile's icon and a
  Profile with one Space. Not in an off-the-record or guest window (as now).
- `slots` are all the icons in the row.
- BoxLayout bounds stay the slot geometry. The lifted icon has its own layer,
  stacked above the others, scaled to about 1.08 with a soft shadow, and
  follows the pointer directly.
- The icons it passes slide to their new places by animating their layers'
  translation (about 150 ms ease-out); a sibling's animation is retargeted
  only when its destination changes.
- Release or cancel snaps everything and rebuilds (no settle animation:
  `Finish()` destroys the layer and `Rebuild()` deletes the buttons).
- `gfx::Animation::PrefersReducedMotion()` → siblings move at once.
- A short tick (`PlayInteractionFeedback(reorder)`) each time the target
  place changes, as now.
- Check live: RTL mirrored translation and edge-scroll direction, a still
  pointer during autoscroll, release over the clipped part of the floating
  sidebar.

### 5. Go to Space N follows the whole row

Decided after review: ⌃N is the Nth icon in the row, as in Arc, so in a
browser with five one-Space Profiles ⌃2 reaches the second icon. Enablement,
execution and the tooltip use the shared row; it switches through
`SelectSpaceFromIcon` (loads and hands off, as a click). Guest and
off-the-record limits stay. `docs/manual/keybindings.md` changes its
per-Profile wording.

A swipe previews a neighbour when it starts; if the row changes during the
swipe, the commit uses the previewed `(profile, space)` if it still exists,
otherwise it cancels.

### 6. Tests

- Policy smoke tests: empty pref = natural order; cross-Profile placement;
  the `A1, B1, A2` + sync `A0` example; collapsed Profile keeps hidden slots
  and comes back in place on load; placeholder drag moves all slots; new
  Space after its Profile's last slot; new Profile at the end; deleted,
  duplicate and malformed keys; deletion after a remote reorder; each visible
  item exactly once; only the dragged Profile's registry changes; staleness.
- Drag geometry (`space_drag_policy.h`) with the whole row.
- Go to Space N over the shared row.
- Live: five Profiles with one Space each: drag the last icon to the first
  place and back; across a collapsed Profile; Escape; restart keeps the order;
  Next/Previous and ⌃N follow; a second window's row follows.

## Out of scope

Syncing the cross-Profile interleave; dragging an icon out of the row to make
a new window; dragging tabs onto icons.

## 7. The Library's Spaces page shows every Space and the + button

Added 2026-12-09 at the owner's request, same PR.

Today (`SpacesBoard` and `ShowLibraryPage` in
`chromium/crescent/library_views.cc`) the Spaces page has a fixed preferred
width of 920 (rail 112 + gap 8 leaves about 800 for the board), and each card
is 224 wide with 18 between them and 12 at each side. Four Spaces need about
1000, so the fourth card is cut off by the page and the "+" (New Space) after
it can't be seen. The board's horizontal scroll bar is hidden
(`kHiddenButEnabled`), so nothing hints that it scrolls. Arc's Spaces page
widens to show every Space column and the + button beside them.

Revised after Astra's review (2026-12-09). Four cards at today's sizes need
1146 (rail 112 + gap 8 + insets 24 + 4 × 224 + 4 × 18 + the + button 34).

1. **The page is as wide as its cards.** The Spaces panel's preferred width is
   its intrinsic width for the cards actually shown, replacing the fixed 920.
2. **Width is given out in the browser layout, every pass.** In
   `CalculateHorizontalLayout` (browser_view_tabbed_layout_impl.cc, through
   the 0006 patch) the Library on the Spaces page gets
   `min(preferred, window content width − 320)` so the web page keeps 320.
   No rebuild or `PreferredSizeChanged()` during layout; a window resize just
   lays out again. Watch the 400 floor in `GetMinimumSize`, collapsed mode
   promoting preferred width to minimum, and the expand animation clamp to the
   saved tab width: none may override this. The strip bounds and the page
   inset both use the allocated width.
3. **Cards shrink before anything scrolls.** Card width is 224, down to 184
   when the allocated width is short. Only below that do the cards scroll
   sideways, with the outer horizontal scroll bar enabled
   (not `kHiddenButEnabled`).
4. **+ is always reachable.** The New Space button is a fixed-width sibling
   after the flexible cards scroller, on the logical trailing edge; its
   accessible name, keyboard activation and focus ring stay. Scroll position
   and focus survive a refresh (the panel is replaced today).
5. **The sidebar's resize handle is off** while the Spaces page sets the
   width, so a drag there can't save a different sidebar width.
6. **Hidden or floating sidebar:** the Library keeps overlaying the page as
   now, but its width is capped to the window (minus 48) with the same
   shrink/scroll rules, so the + stays reachable. (Temporarily docking it is
   out of scope.)
7. **Card height** follows the viewport: cards stretch to the board's height
   after insets, headers stay visible, each card's item list scrolls
   vertically, the board does not scroll vertically. The fixed 680 goes.
8. **Columns in the row's order** (section 2).

Pure width function (cards, available width → card width, panel width,
scrolls?) in a smoke test.

Live tests: 4 Spaces on a 1440-wide window show all four cards and the +
without scrolling (cards about 217); resize narrower across the threshold
with keyboard focus inside a card: it scrolls and + stays; sidebar on the
right; floating sidebar; close the Library and the sidebar width is the one
from before.

## 8. Move to Profile keeps the Space's place (and what it does not do)

Added 2026-12-10, after several review rounds on crash recovery.

- On a normal, successful move (in the same session) the moved Space keeps its place in the row: the
  adopted copy takes the place among the destination's Spaces that the shown row had it at (the registry
  position), and once the old Profile's loss is committed the saved row keys are written once. The new
  key takes the old key's place, a drag made meanwhile is kept, and the destination's bare placeholder
  goes. The shown row is captured in memory when the move starts; nothing goes in the journal.
- Nothing is written to the row on a failure or a rollback.
- Crash recovery of a move (the journal, the repair at the next start, rollback) is **unchanged from
  main**. If the browser restarts in the middle of a move, repair runs as before and the moved Space
  shows after its new Profile's last slot; the old key is a stale key and is ignored. Making that
  recovery keep the row, and the other crash-recovery gaps the reviews found, is a planned **separate
  follow-up** (pending-move journal and repair), not part of this change.
- While a move's journal entry exists, neither copy of the moving Space can be lifted in the footer.
