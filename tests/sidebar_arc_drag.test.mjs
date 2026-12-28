// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the three changes that make the sidebar's (and the Spaces page's) drags behave like Arc's: the dragged row stays where it is,
// dimmed, while a copy follows the pointer; over the Favorites grid the copy is a favicon tile and the grid opens a slot for it; and the grid is at
// most four columns whose tiles share the width. The rules are pure and unit-tested (`sidebar_header_smoke`: FAVORITES_TILES_PASS,
// `sidebar_policy_smoke`: DRAG_SOURCE_PASS and SPLIT_ROW_PASS); these guard the wiring in `folder_views.cc`, `library_views.cc` and patch 0006,
// which a Chromium rebase could quietly lose. The build's patch checks apply the patch itself.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replace(/\r\n/g, '\n');
const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
const folders = read('chromium/crescent/folder_views.cc');
const library = read('chromium/crescent/library_views.cc');

function added(path) {
  const start = patch.indexOf(`diff --git a/${path} b/${path}`);
  assert.ok(start >= 0, `${path} is not in patch 0006`);
  const end = patch.indexOf('\ndiff --git ', start + 10);
  return patch.slice(start, end < 0 ? undefined : end).split('\n').filter(line => line.startsWith('+') && !line.startsWith('+++')).map(line => line.slice(1)).join('\n');
}
function body(source, head) {
  const start = source.indexOf(head);
  assert.ok(start >= 0, `${head} is missing`);
  const next = source.indexOf('\n}\n', start);
  return source.slice(start, next < 0 ? undefined : next);
}

test('a row dragged stays in its place, faded, on every drag: the pin drag and the Spaces page keep the row itself, a tab drag a dimmed mark', () => {
  assert.match(folders, /row->layer\(\)->SetOpacity\(0\.35f\);/, 'a folder pin, folder or snoozed row');
  assert.match(library, /view->layer\(\)->SetOpacity\(0\.35f\);/, 'a row of a Spaces page card');
  // A tab drag: the strip draws the tabs' own views under the pointer, so their places are marks.
  const handler = added('chrome/browser/ui/views/tabs/common/tab_drag_handler.cc');
  assert.match(handler, /if \(CrescentDropsByLine\(\)\) \{\s*crescent::BeginDragSources\(&tab_strip_region_view_\.get\(\),\s*GetDraggedViews\(views\)\);/);
  assert.match(folders, /^void BeginDragSources\(views::View\* region, const std::vector<views::View\*>& dragged\) \{/m);
  assert.match(folders, /item->slot = view->bounds\(\);/, 'the place is read as the drag begins, before the views are given the drag layout');
  assert.match(body(folders, 'void EndSidebarDrop() {'), /ReleaseDragSources\(\);/, 'a drop and a cancel take the marks away');
  const update = body(folders, 'SidebarDropTarget UpdateTabsDrop(');
  assert.match(update, /subject\.sources = UpdateDragSources\(region\);/, 'the marks follow the list as it scrolls (each move and each scroll)');
  const marks = body(folders, 'std::vector<gfx::Rect> UpdateDragSources(views::View* region) {');
  assert.doesNotMatch(marks, /InvalidateLayout|Layout\(|SetPaintToLayer/, 'no layout on a move');
  assert.match(marks, /SourceMarkShown\(/, 'not drawn under the copy that follows the pointer');
});

test('dropping a row back onto its own place shows no line, in Today and among the pinned rows', () => {
  const resolve = body(folders, 'RowDragTarget ResolveRowDragTarget(');
  assert.match(resolve, /IsOwnViewSlot\(kept_tops, source_tops, rows_above_view, slot\)\) return RowDragTarget\(\);/, 'counted over all the rows, in view or not');
  assert.match(resolve, /IsOwnGap\(kept, source_tops, gap\)\) return RowDragTarget\(\);/);
  assert.match(read('chromium/crescent/drag_source_policy.h'), /inline std::optional<size_t> OwnGap\(/);
});

test('over the Favorites grid the copy is a favicon tile the size of the grid\'s tiles and no outline is drawn round the grid', () => {
  assert.doesNotMatch(folders, /FavoritesOutline/, 'the outline round the whole region is gone');
  assert.doesNotMatch(patch, /CrescentFavoritesDropBounds/);
  assert.match(folders, /^class SidebarFavoriteTile : public views::View \{/m);
  assert.match(folders, /^void ShowFavoritesDrop\(views::View\* region,/m);
  const show = body(folders, 'void ShowFavoritesDrop(');
  assert.match(show, /SetDraggedPreviewHidden\(region, dragging, true\);/, 'the row under the pointer gives way: transparent, never moved');
  assert.match(show, /ShowFavoriteTile\(region, point_in_screen, slot->size\(\)/, 'the tile is the slot\'s size');
  assert.match(show, /!brings_tile/, 'a Favorite dragged is its own tile; a split view is never one');
  // The pin drag's ghost (folder pins, snoozed rows).
  assert.match(folders, /ShowFavoriteTile\(region, last_, target_\.favorite_tile->size\(\), 1, \[this\] \{ return icon_; \}\);/);
  assert.match(folders, /target\.favorite_tile = pinned->CrescentFavoritesDropTile\(\);/);
  // The strip's drag (by the line and Chromium's live drag) shows it from GetTabDragTarget, never the outline.
  const region = added('chrome/browser/ui/views/frame/base_tab_strip_region_view.cc');
  assert.match(region, /crescent::ShowFavoritesDrop\(\s*this, point_in_screen, drag_handler_->CrescentDraggedTabs\(\),/);
  assert.match(region, /crescent::HideDropMark\(\);/);
  assert.doesNotMatch(region, /ShowSectionDrop\(this, true, true/);
  // A drag by the line never lets the resolver put an outline round the grid.
  assert.match(body(folders, 'SidebarDropTarget UpdateTabsDrop('), /if \(target\.kind == RowDragTarget::Kind::kFavorites\) target = RowDragTarget\(\);/);
  assert.match(body(folders, 'void EndSidebarDrop() {'), /HideFavoriteTile\(\);/);
});

test('the grid opens a slot at the pointer, its tiles making room, and the drop puts the Favorite there', () => {
  const container = added('chrome/browser/ui/views/tabs/common/pinned_tab_container_view.cc');
  assert.match(container, /crescent_favorites_drag_->FollowGap\(\s*GetMirroredXInView\(point\.x\(\)\), point\.y\(\), CrescentFavoriteFullWidth\(\)\);/);
  assert.match(container, /drag->gap >= 0\s*\? drag->gap/, 'the dashed slot is at the gap');
  assert.doesNotMatch(container, /IsDraggingPinnedTabs\(\)\) \{\s*return;/, 'a pin dragged by the line brings a tile of its own too');
  const layout = added('chrome/browser/ui/views/tabs/common/pinned_tab_container_view_vertical_layout.cc');
  assert.match(layout, /const bool stretched = favorites_pass && !collapsed;/, 'a collapsed sidebar keeps its one column');
  assert.match(layout, /crescent::FavoriteLayoutSlot\(tiles_placed\+\+, gap_slot, new_tiles\)/, 'the tiles from the gap on make room');
  assert.match(layout, /grid_tiles, columns, full_width\)/);
  const handler = added('chrome/browser/ui/views/tabs/common/tab_drag_handler.cc');
  assert.match(handler, /crescent::FavoriteSlotIndex\(\s*pins, index, favorite_slot < 0 \? -1 : favorite_slot \+ placed\)/);
  assert.match(handler, /std::exchange\(crescent_pending_favorite_slot_, -1\)/);
  assert.match(folders, /ToggleFavorite\(browser, tab, target\.favorite_slot >= 0 \? std::optional<int>\(target\.favorite_slot\) : std::nullopt\);/);
  assert.match(read('chromium/crescent/keyboard_parity.cc'), /order = WithBlockAt\(std::move\(order\), tabs, slot && \*slot >= 0 \? static_cast<size_t>\(\*slot\) : model->count\(\)\);/);
});

test('the marks follow the rows\' laid-out places, not the places they had when the drag began', () => {
  // The layouts tell where a dragged row's place is now (a grid that grows, a tab that opens above); the marks are moved once that layout is done.
  const pinned = added('chrome/browser/ui/views/tabs/common/pinned_tab_container_view_vertical_layout.cc');
  assert.match(pinned, /crescent::NoteDraggedSlot\(child, gfx::Rect\(x, y, bounds\.width\(\), bounds\.height\(\)\)\);/);
  assert.match(added('chrome/browser/ui/views/tabs/common/unpinned_tab_container_view_vertical_layout.cc'), /crescent::NoteDraggedSlot\(child, gfx::Rect\(x, height, bounds\.width\(\), bounds\.height\(\)\)\);/);
  const note = body(folders, 'void NoteDraggedSlot(');
  assert.match(note, /PostTask\(FROM_HERE, base::BindOnce\(&RefreshDragSources\)\)/, 'never inside the layout that asked');
  assert.match(body(folders, 'std::vector<gfx::Rect> UpdateDragSources(views::View* region) {'), /held\.slots\.find\(item->source\.view\(\)\)/);
  assert.match(body(folders, 'std::vector<gfx::Rect> UpdateDragSources(views::View* region) {'), /parent->GetMirroredRect\(slot\)/, 'right to left');
  // Under the list, so the copy in the list is above a mark where they overlap.
  assert.match(body(folders, 'void BeginDragSources('), /host->ReorderChildView\(mark, static_cast<int>\(\*at\)\);/);
});

test('the tile stays through the list\'s scrolls, goes with a tear-off, and a collapsed sidebar shows a tile and a one-column slot', () => {
  const update = body(folders, 'SidebarDropTarget UpdateTabsDrop(');
  assert.match(update, /pinned->CrescentFavoritesDropTile\(\)\) \{\s*ShowFavoritesDrop\(region, point_in_screen, dragged, dragging\);\s*return out;/, 'a scroll under the pointer over the grid');
  assert.match(added('chrome/browser/ui/views/tabs/common/tab_drag_handler.cc'), /CrescentEndFavoritesDrag\(\);\s*\/\/ The marks, the tile and the hidden copies are this window's[^\n]*\n\s*crescent::EndSidebarDrop\(\);/);
  const container = added('chrome/browser/ui/views/tabs/common/pinned_tab_container_view.cc');
  assert.match(container, /return CrescentFollowCollapsedFavorites\(point_in_screen, dragged\);/);
  assert.match(container, /std::optional<gfx::Rect> PinnedTabContainerView::CrescentCollapsedSlot\(\) const/);
  assert.match(added('chrome/browser/ui/views/tabs/common/pinned_tab_container_view_vertical_layout.cc'), /if \(hole_at >= 0 && collapsed_placed\+\+ == hole_at\) y \+= hole_height \+ kTabPadding;/);
  // A tile that is hidden is taken off its sidebar, not left there.
  assert.match(body(folders, 'void ShowFavoriteTile('), /old->RemoveChildViewT\(tile\);/);
});

test('the rules are unit-tested', () => {
  const header = read('chromium/crescent/sidebar_header_smoke.cc');
  assert.match(header, /FAVORITES_TILES_PASS/);
  assert.match(header, /FavoriteTileAt\(1, 3, 4, full\) == \(FavoriteTile\{78, 0, 75, 44\}\)/, 'three tiles share the width');
  const smoke = read('chromium/crescent/sidebar_policy_smoke.cc');
  assert.match(smoke, /DRAG_SOURCE_PASS/);
  assert.match(smoke, /FavoriteSlotIndex\(grid, 4, 2\), 2/);
  assert.match(smoke, /IsOwnViewSlot\(all, \{0\}, 2, 0\)/, 'a scrolled Today list');
  assert.match(header, /FavoriteLayoutSlot\(j, gap, 1\)/, 'the layout shift agrees with the model');
  assert.match(header, /mixed\.gap, 4/, 'a Favorite dragged along with Today tabs');
});
