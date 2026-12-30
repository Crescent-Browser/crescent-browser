// Copyright 2026 Crescent Authors. MIT License.
// Source guards for joining a split view at a place (docs/sidebar-rows-design.md section 16): a page dropped on a row's middle goes left of every page,
// between two, or right of every page, by the segment of the row's n + 1 equal segments under the pointer. The rules are in `sidebar_row_drop.h`
// (unit-tested in `sidebar_policy_smoke`); these guard the wiring in `row_join.cc`, `folder_views.cc` and patch 0006, which a Chromium rebase could
// quietly lose. The build's patch checks apply the patch itself.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replace(/\r\n/g, '\n');
const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
const folders = read('chromium/crescent/folder_views.cc');
const join = read('chromium/crescent/row_join.cc');
const rules = read('chromium/crescent/sidebar_row_drop.h');
const commands = read('chromium/crescent/workspace_commands.h');
const smoke = read('chromium/crescent/sidebar_policy_smoke.cc');

/** The added lines of one file's part of patch 0006. */
function added(path) {
  const start = patch.indexOf(`diff --git a/${path} b/${path}`);
  assert.ok(start >= 0, `${path} is not in patch 0006`);
  const end = patch.indexOf('\ndiff --git ', start + 10);
  return patch.slice(start, end < 0 ? undefined : end).split('\n').filter(line => line.startsWith('+') && !line.startsWith('+++')).map(line => line.slice(1)).join('\n');
}

test('the place is the segment of the whole row under the pointer, mirrored in a right-to-left window, with a hysteresis', () => {
  assert.match(rules, /inline int JoinSlotAt\(const gfx::Rect& row, int pages, int x, bool rtl, std::optional<int> previous = std::nullopt\)/);
  assert.match(rules, /const long long d = rtl \? row\.right\(\) - 1 - x : x - row\.x\(\);/);
  assert.match(rules, /d \* count \/ width/);
  assert.match(rules, /inline constexpr int kJoinSlotHysteresis = 6;/);
  assert.match(rules, /std::min<long long>\(kJoinSlotHysteresis, width \/ count \/ 6\)/);
  assert.match(rules, /inline int JoinMoveIndex\(int from, std::optional<int> anchor, int last\)/);
  assert.match(rules, /return from < \*anchor \? \*anchor - 1 : \*anchor;/);
  assert.match(rules, /return from < last \? last : last \+ 1;/);
  assert.match(smoke, /JoinPlaces\(\);\n/);
  assert.match(smoke, /JOIN_PLACES_PASS/);
});

test('JoinRow takes the anchor page, moves the page by JoinMoveIndex, inserts the width at the place and checks where the page ended', () => {
  assert.match(commands, /bool JoinRow\(tabs::TabInterface\* dragged, tabs::TabInterface\* target, tabs::TabInterface\* before = nullptr, const std::string& space = std::string\(\), bool bring_front = true\);/);
  assert.match(join, /bool JoinRow\(tabs::TabInterface\* dragged, tabs::TabInterface\* target, tabs::TabInterface\* before, const std::string& in_space, bool bring_front\) \{/);
  assert.match(join, /const base::WeakPtr<tabs::TabInterface> anchor = before \? before->GetWeakPtr\(\) : nullptr;/);
  assert.match(join, /std::ranges::find\(pages, anchor\.get\(\)\)/, 'an anchor that left the row puts the page last');
  assert.match(join, /model->MoveWebContentsAt\(from, JoinMoveIndex\(from, anchor_index, last\), \/\*select_after_move=\*\/false\);/);
  assert.match(join, /InsertPane\(widths, static_cast<int>\(at\)\)/);
  assert.match(join, /std::vector<int> indices = \{model->GetIndexOfTab\(first\)\};/, 'the row\'s original first page goes first');
  assert.match(join, /DCHECK\(at < joined\.size\(\) && joined\[at\] == page\.get\(\)\);/);
});

test('the place travels as an anchor page: the target, the pending drop and its resets', () => {
  assert.match(commands, /std::string join_before;/);
  assert.match(folders, /base::WeakPtr<tabs::TabInterface> join_before;/);
  assert.match(folders, /JoinRow\(tab, target\.join\.get\(\), target\.join_before\.get\(\)\);/);
  assert.match(folders, /out\.join_before = base::NumberToString\(target\.join_before->GetHandle\(\)\.raw_value\(\)\);/);
  assert.match(folders, /target\.join_before = base::NumberToString\(before->GetHandle\(\)\.raw_value\(\)\);/, 'Chromium\'s live drag');
  const handler = added('chrome/browser/ui/views/tabs/common/tab_drag_handler.cc');
  assert.match(handler, /std::string join_before = std::exchange\(crescent_pending_join_before_, std::string\(\)\);/);
  assert.match(handler, /join\.clear\(\);\n\s+join_before\.clear\(\);/, 'a drop outside the zone');
  assert.match(handler, /crescent_pending_join_before_ = drop\.join_before;/, 'CrescentSetPendingDrop, which every reset goes through');
  assert.match(handler, /std::move\(space\), std::move\(join\), std::move\(join_before\)\)/);
  assert.match(handler, /crescent::JoinRow\(tabs\.front\(\)\.get\(\), target, before\);/);
  assert.match(added('chrome/browser/ui/views/tabs/common/tab_drag_handler.h'), /std::string crescent_pending_join_before_;/);
});

test('both drag paths and Chromium\'s live drag compute the place the same way, inside a trace scope', () => {
  assert.match(folders, /TRACE_EVENT0\("views", "Crescent\.JoinSlot"\);\n\s+return JoinSlotAt\(row, /);
  assert.match(folders, /target\.join_mark\.place = JoinPlaceAt\(context, row, point\.x\(\)\);/);
  assert.match(folders, /mark\.place = JoinPlaceAt\(context, zones\[\*chosen\]\.row, point_in_screen\.x\(\)\);/);
  assert.match(folders, /return JoinDragTarget\(browser, region, dragged, rows\[\*drop\.join\]\.first, rows\[\*drop\.join\]\.whole, area, join_of\(\*drop\.join\), point\);/, 'Today\'s row, from the unclipped row');
  assert.match(folders, /\.row = whole\}\);/, 'Chromium\'s live drag keeps the whole row on the zone');
  assert.doesNotMatch(folders, /NameRowDropZone/, 'names are cached on the indicator, not read on every move');
});

test('the indicator keeps the row, the place, the names and the icons for the drag, repaints on a change only and forgets them', () => {
  assert.match(folders, /struct JoinPreview \{/);
  assert.match(folders, /void SetJoin\(const JoinMark& mark, const gfx::Rect& row\) \{\n\s+if \(join_\.preview == mark\.preview && join_\.place == mark\.place && row_ == row\) return;/);
  assert.match(folders, /if \(shown\.preview && shown\.preview->row == pages\.front\(\)->GetHandle\(\)\.raw_value\(\) &&/, 'the cache is for the row and the dragged page');
  assert.match(folders, /void Hide\(\) \{\n\s+SetVisible\(false\);\n\s+ClearJoin\(\);/);
  assert.match(folders, /void EndSidebarDrop\(\) \{\n\s+if \(auto\* indicator = static_cast<SidebarDropIndicator\*>\(ShownDropIndicator\(\)\.view\(\)\)\) indicator->Hide\(\);/);
  assert.match(folders, /else \{\n\s+indicator->ClearJoin\(\);/, 'a row left for any other mark');
  // Never a favicon lookup during a drag: the icons are those the views already show.
  const build = folders.slice(folders.indexOf('ui::ImageModel RowImageOf('), folders.indexOf('int JoinPlaceAt('));
  assert.doesNotMatch(build, /GetFaviconImageForPageURL|LoadPageIcon|FetchFavicon|FaviconService/);
  assert.match(build, /driver->GetFavicon\(\)/);
  assert.match(build, /pin->GetImageModel\(views::Button::STATE_NORMAL\)/);
});

test('the preview draws n + 1 equal segments in page order, mirrored, with the dropped page at the place, and boxes in a narrow or stacked row', () => {
  const paint = folders.slice(folders.indexOf('void PaintJoin(gfx::Canvas* canvas) {'), folders.indexOf('SkColor color_ = SK_ColorWHITE;'));
  assert.match(paint, /const int count = static_cast<int>\(preview\.pages\.size\(\)\) \+ 1;/);
  assert.match(paint, /JoinSegmentEdge\(row\.width\(\), count, index\)/);
  assert.match(paint, /rtl \? row\.right\(\) - to : row\.x\(\) \+ from/);
  assert.match(paint, /const JoinPreviewPage& page = i == place \? preview\.dropped : preview\.pages\[/);
  assert.match(paint, /const bool boxes = row\.width\(\) < 110 \|\| row\.height\(\) >= RowHeight\(\) \* 3 \/ 2;/);
  assert.match(paint, /const bool named = cell\.width\(\) >= 56;/);
  assert.match(paint, /const gfx::Rect row = row_\.IsEmpty\(\) \? GetLocalBounds\(\) : row_;/, 'laid out from the whole row');
  assert.match(folders, /Split is full/, 'a split of four stays full');
});
