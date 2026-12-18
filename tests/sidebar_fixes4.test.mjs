// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the fourth round of sidebar fixes (docs/sidebar-rows-design.md §20): no "Top level" line under a snoozed row, the insertion line of an
// empty Today, and tab hover cards (never another row's, anchored right of a pin's row, none while a drag goes on). The rules are in
// `sidebar_row_drop.h` and `sidebar_hover_cards.h` (checked in `sidebar_policy_smoke`); these guard the wiring that a refactor could quietly undo.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replace(/\r\n/g, '\n');
const folders = read('chromium/crescent/folder_views.cc');
const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
const smoke = read('chromium/crescent/sidebar_policy_smoke.cc');
const gate = read('chromium/crescent/sidebar_hover_cards.h');

/** The text of one function or class: from its first line to the line that closes it at the same indent. */
function body(source, start) {
  const from = source.indexOf(start);
  assert.ok(from >= 0, `${start} is missing`);
  const indent = /^ */.exec(source.slice(source.lastIndexOf('\n', from) + 1))[0];
  const end = source.indexOf(`\n${indent}}`, from);
  return source.slice(from, end < 0 ? undefined : end);
}

/** The added lines of the patch's section for one file. */
function added(file) {
  const from = patch.indexOf(`diff --git a/${file} b/`);
  assert.ok(from >= 0, `${file} is not in the patch`);
  const next = patch.indexOf('\ndiff --git ', from + 1);
  return patch.slice(from, next < 0 ? undefined : next).split('\n').filter(line => line.startsWith('+')).map(line => line.slice(1)).join('\n');
}

test('a snoozed row has no "Top level" line; a pin that wakes into a folder still names it', () => {
  const update = body(folders, '  bool UpdateSnoozed(BrowserWindowInterface* browser) {');
  assert.doesNotMatch(update, /Top level/, 'the text is gone');
  assert.match(update, /folder\.empty\(\) \? std::u16string\(\) : SidebarFolderPath\(folders, folder\)/, 'the folder\'s name is the line');
  assert.match(update, /if \(home\.empty\(\)\) continue;/, 'a top-level row is one line high: nothing is added for it');
  assert.ok(update.indexOf('if (home.empty()) continue;') < update.indexOf('views::Label>(home)'), 'the label is only made for a folder');
});

test('an empty Today shows the insertion line under its divider in every drag path', () => {
  const rule = read('chromium/crescent/sidebar_row_drop.h');
  assert.match(rule, /inline gfx::Rect EmptyTodayLine\(const gfx::Rect& today\)/);
  // ResolveRowDragTarget (the line drag, the ghost drag): a line for a Today with no row that stays, whatever is dragged.
  const resolve = body(folders, 'RowDragTarget ResolveRowDragTarget(');
  assert.match(resolve, /const bool no_rows = rows\.empty\(\);/);
  assert.match(resolve, /else if \(no_rows\) found\.line = EmptyTodayLine\(today_bounds\);/);
  assert.match(resolve, /const gfx::Rect today_bounds = area;/, 'taken before the area is clipped: an empty Today may be no taller than the line');
  assert.ok(resolve.indexOf('const gfx::Rect today_bounds = area;') < resolve.indexOf('area.Intersect(shown)'));
  // Chromium's live drag (the section line) uses the same rule.
  const section = body(folders, 'void ShowSectionDrop(');
  assert.match(section, /EmptyTodayLine\(today->GetBoundsInScreen\(\)\)/);
  assert.match(smoke, /EmptyTodayLine\(gfx::Rect\(10, 100, 200, 0\)\)/, 'the smoke checks the box');
});

test('a tab hover card is put away when the pointer leaves its row, so no other row\'s card shows', () => {
  const view = added('chrome/browser/ui/views/tabs/common/tab_view.cc');
  const exited = view.slice(view.indexOf('the strip puts a card away only when the pointer leaves the whole strip'));
  assert.match(exited, /orientation_ == TabStripOrientation::kVertical/);
  assert.match(exited, /hover_card->target_tab\(\) == this/, 'only the card this row asked for');
  assert.match(exited, /UpdateHoverCard\(nullptr, HoverCardUpdateType::kHover\)/, 'kHover: the controller\'s exit buffer lets the next row show at once');
});

test('a pinned row\'s card is anchored to the right of the row; only a Favorite\'s tile keeps the one below', () => {
  const view = added('chrome/browser/ui/views/tabs/common/tab_view.cc');
  assert.match(view, /if \(pinned_ && !collapsed_ && IsCrescentFavorite\(\)\) \{/);
  assert.match(patch, /^-  if \(pinned_ && !collapsed_\) \{$/m, 'the stock test is the line that is replaced');
});

test('no card while any drag goes on: tab drags, the line drag, Chromium\'s live drag and the row drag', () => {
  assert.match(gate, /bool Allows\(bool from_pointer\) const/);
  assert.match(gate, /if \(drags_ > 0\) return false;/);
  // The one place a TabView asks for a card refuses while the gate says so, and never refuses to put one away.
  const view = added('chrome/browser/ui/views/tabs/common/tab_view.cc');
  assert.match(view, /if \(target && hover_card_update_type != HoverCardUpdateType::kTabDataChanged &&\n\s+!crescent::SidebarHoverCards\(\)\.Allows\(hover_card_update_type == HoverCardUpdateType::kHover\)\) \{\n\s+target = nullptr;/);
  // A real move after a drag (not the synthesized enters of rows sliding under the pointer) lets cards open again.
  assert.equal([...view.matchAll(/SidebarHoverCards\(\)\.PointerMoved\(event\.IsSynthesized\(\)\);/g)].length, 2, 'on a move and on an enter');
  // Chromium's tab drags (the line drag and the live drag both start here) hold the gate from the first move to the end.
  const handler = added('chrome/browser/ui/views/tabs/common/tab_drag_handler.cc');
  assert.match(handler, /crescent_hover_hold_ = crescent::HoldHoverCardsForDrag\(this\);/);
  assert.equal([...handler.matchAll(/crescent_hover_hold_\.reset\(\);/g)].length, 3, 'when the controller is destroyed, handed out or the state reset');
  assert.match(added('chrome/browser/ui/views/tabs/common/tab_drag_handler.h'), /std::unique_ptr<crescent::HoverCardDragScope> crescent_hover_hold_;/);
  // The ghost drag of a folder pin, a folder or a snoozed row.
  const drag = body(folders, 'class SidebarRowDrag : public ui::EventObserver {');
  assert.match(drag, /hover_hold_ = HoldHoverCardsForDrag\(region\);/);
  assert.match(drag, /std::unique_ptr<HoverCardDragScope> hover_hold_;/);
  // Starting a drag puts away the card that shows or waits to open.
  const hold = body(folders, 'std::unique_ptr<HoverCardDragScope> HoldHoverCardsForDrag(views::View* in_window) {');
  assert.match(hold, /controller->UpdateHoverCard\(nullptr, HoverCardUpdateType::kEvent\)/);
});

test('the smoke covers the hover-card rules and the new header is built into it', () => {
  assert.match(smoke, /SIDEBAR_HOVER_CARDS_PASS/);
  const build = read('chromium/crescent/BUILD.gn');
  assert.equal([...build.matchAll(/"sidebar_hover_cards\.h"/g)].length, 2, 'public for the browser, and a source of the smoke');
});
