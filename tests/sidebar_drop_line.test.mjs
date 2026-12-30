// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the sidebar's one insertion line (owner report 2026-12-18): a dragged row, a selection of rows or a split view shows one line at the
// closest place under the pointer and nothing moves until the drop. The rules are in `sidebar_row_drop.h` (unit-tested in `sidebar_policy_smoke`); these
// guard the wiring in `folder_views.cc` and in patch 0006, which a Chromium rebase could quietly lose. The build's patch checks apply the patch itself.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replace(/\r\n/g, '\n');
const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
const folders = read('chromium/crescent/folder_views.cc');
const smoke = read('chromium/crescent/sidebar_policy_smoke.cc');

/** The added lines of one file's part of patch 0006. */
function added(path) {
  const start = patch.indexOf(`diff --git a/${path} b/${path}`);
  assert.ok(start >= 0, `${path} is not in patch 0006`);
  const end = patch.indexOf('\ndiff --git ', start + 10);
  return patch.slice(start, end < 0 ? undefined : end).split('\n').filter(line => line.startsWith('+') && !line.startsWith('+++')).map(line => line.slice(1)).join('\n');
}

test('both drag paths ask one resolver, and a row of Today takes the drop before the first row whose middle is below the pointer', () => {
  assert.match(folders, /^RowDragTarget ResolveRowDragTarget\(/m);
  assert.match(folders, /return ResolveRowDragTarget\(window_\.get\(\), region_\.view\(\), panel_\.view\(\), subject,/, 'a pin or folder dragged out of a folder');
  assert.match(folders, /ResolveRowDragTarget\(browser, sidebar, panel, subject, dragging, point_in_screen\)/, 'tabs dragged in the strip');
  assert.match(folders, /const TodayDrop drop = TodayDropAt\(rects, point\.y\(\), join_of\);/);
  assert.match(folders, /found\.line = InsertionLineFor\(rects, slot\);/);
  assert.match(folders, /ShowRowDragTarget\(region, target_, browser\);/, 'the ghost\'s drag shows the same mark');
  assert.match(folders, /ShowRowDragTarget\(region, target, browser\);/, 'and a tab drag');
});

test('the dragged views are no rows to drop beside, in Today or among the pins', () => {
  assert.match(folders, /AppendTodayRows\(today, rows, dragging\);/);
  assert.match(folders, /OutlineRows rows = CollectOutlineRows\(container, dragging\);/);
  assert.match(folders, /AppendTodayRows\(today, rows, dragging\);\n\s+SortTodayRows\(rows\);/, 'rows are found in the order of their views, which a moved tab\'s is not: they are put top to bottom first');
  assert.match(folders, /for \(const size_t i : RowOrderByTop\(rects\)\) sorted\.push_back\(rows\[i\]\);/);
  assert.match(folders, /if \(!child->GetVisible\(\) \|\| IsSpaceViewHidden\(child\) \|\| dragging\(\*child\)\) continue;/);
});

test('a drag by the line is for tabs of one window\'s shown Space and Favorites, none in a group, and a split view stays in its section', () => {
  const by_line = folders.slice(folders.indexOf('bool DropsByLine('), folders.indexOf('SidebarDropTarget UpdateTabsDrop('));
  assert.match(by_line, /tab->GetGroup\(\) \|\| !IsTabInActiveSpace\(browser, tab\)/);
  // A Favorite left out of it could only go to the top of Today or onto a row (until 2026-12-30).
  assert.doesNotMatch(by_line, /IsFavorite/);
  assert.match(folders, /if \(favorites\) subject\.sources\.clear\(\);/, 'no gap among the rows is a Favorite\'s own');
  assert.match(folders, /if \(IsFavorite\(row->GetContents\(\)\)\) LeaveFavorites\(browser, row, active\);/, 'it leaves the grid with the drop, not before');
  assert.match(folders, /if \(row->IsSplit\(\) && row->IsPinned\(\) == plan->today\) return;/);
  assert.match(folders, /if \(split && !from_today\) found\.refusal = u"Split views stay with the pinned tabs";/);
  assert.match(folders, /if \(split && from_today\) target\.refusal = u"Split views stay in Today";/);
});

test('the drop puts the rows at the line together, in the order they had', () => {
  assert.match(folders, /std::ranges::sort\(tabs, \{\}, \[model\]\(tabs::TabInterface\* tab\) \{ return model->GetIndexOfTab\(tab\); \}\);/);
  assert.match(folders, /for \(const size_t i : PlacementOrder\(rows\.size\(\), plan->place\.first\)\) \{/);
  assert.match(folders, /PlaceRowInSpace\(browser, active, row, std::string\(\), TabFolder\(row->GetContents\(\)\), plan->place\);/, 'the same placing as a pin dragged out of a folder');
  assert.match(folders, /tabs::TabInterface\* beside = before \? nullptr : \(previous \? previous : after\);/, 'Today: each before the same row, or one after another at the end');
  assert.match(folders, /MoveRowBeside\(model, row, before, beside, \/\*pinned=\*\/false\)/);
});

test('patch 0006 moves nothing while a drag by the line goes: no gathering, no reordering, no folders leaving the pins', () => {
  const container = added('chrome/browser/ui/views/tabs/common/dragged_tabs_container.cc');
  assert.match(container, /if \(!GetDragHandler\(\)\.CrescentDropsByLine\(\)\) \{\s*GetDragHandler\(\)\.HandleDraggedTabsIntoNode\(\*collection_node_\);/);
  assert.match(container, /if \(drag_handler\.CrescentDropsByLine\(\)\) \{\s*return;\s*\}\s*const std::vector<const views::View\*> dragging = GetDraggingViews\(\);\s*OnCrescentDragPoint\(/, 'before the Favorites toggle and the reordering');
  assert.match(container, /&DraggedTabsContainer::OnDraggedScrolled/, 'the line follows a scrolled list');
  assert.match(container, /GetDragHandler\(\)\.CrescentUpdateDropLine\(last_drag_point_in_screen_\)/);
  const layout = added('chrome/browser/ui/views/tabs/common/pinned_tab_container_view_vertical_layout.cc');
  assert.match(layout, /PinnedTabContainerView\(\)\.CrescentKeepsPlaces\(\)/, 'a pin dragged along keeps its place, empty');
  assert.match(layout, /layouts\.child_layouts\.emplace_back\(child, should_show_child, bounds\);/);
  const handler = added('chrome/browser/ui/views/tabs/common/tab_drag_handler.cc');
  assert.match(handler, /&& !CrescentDropsByLine\(\)\) \{\s*crescent_pin_drag_ = crescent::BeginPinRowDrag/);
});

test('patch 0006 shows the line from the strip\'s drag target and applies it once the controller is done', () => {
  const region = added('chrome/browser/ui/views/frame/base_tab_strip_region_view.cc');
  assert.match(region, /by_line = drag_handler_->CrescentDropsByLine\(\);/);
  assert.match(region, /crescent_drop = drag_handler_->CrescentUpdateDropLine\(point_in_screen\);/);
  assert.match(region, /crescent_drop = crescent::UpdateSidebarDrop\(/, 'a drag Chromium moves keeps the old zones');
  assert.match(region, /if \(by_line\) \{[\s\S]{0,300}CrescentSetPendingSection\(\s*over_favorites \? std::optional<bool>\(true\) : std::nullopt, over_favorites,\s*over_favorites \? GetPinnedTabsContainer\(\)->CrescentFavoritesDropSlot\(\) : -1\);/);
  const handler = added('chrome/browser/ui/views/tabs/common/tab_drag_handler.cc');
  assert.match(handler, /crescent::UpdateTabsDrop\(\s*&tab_strip_region_view_\.get\(\), point_in_screen, CrescentDraggedTabs\(\),/);
  assert.match(handler, /crescent_pending_plan_ = drop\.plan;/);
  assert.match(handler, /std::exchange\(crescent_pending_plan_, nullptr\)/);
  assert.match(handler, /\|\| plan\) &&\s*!zone\.Contains\(display::Screen::Get\(\)->GetCursorScreenPoint\(\)\)/, 'a release outside the sidebar drops nothing');
  assert.match(handler, /base::BindOnce\(&crescent::ApplyTabsDrop, dropped, std::move\(plan\)\)/, 'after the controller\'s own end of the drag');
  assert.match(added('chrome/browser/ui/views/tabs/common/tab_drag_handler.h'), /std::shared_ptr<const crescent::TabsDropPlan> crescent_pending_plan_;/);
});

test('the line\'s rules are unit-tested', () => {
  assert.match(smoke, /InsertionSlotAt\(today, 100 \+ 14\), 1u/);
  assert.match(smoke, /InsertionLineFor\(today, 40\)/);
  assert.match(smoke, /PlacementOrder\(3, \/\*first=\*\/true\) == std::vector<size_t>\{2, 1, 0\}/);
  assert.match(smoke, /CHECK\(ids\(now\) == "acbd"\)/);
  // The report: a pin dragged from a folder into Today landed before the row whose view came first, 3 rows below its line.
  assert.match(smoke, /view_order\[InsertionSlotAt\(in_view_order, between_t3_and_split\)\] == "t0"/);
  assert.match(smoke, /sorted_names\[InsertionSlotAt\(top_down_rects, between_t3_and_split\)\] == "t7\|t9"/);
});
