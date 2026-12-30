// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the sidebar's Snoozed section (docs/sidebar-rows-design.md §18): its header is a line like Today's with "Wake All", a snoozed row is dragged out
// and a drop wakes it, nothing is dropped into the section, and the join preview and the dragged row's own preview are never shown together. The rules are in
// `pinned_divider_policy.h` (checked in `sidebar_policy_smoke`); these guard the wiring in `folder_views.cc` that a refactor could quietly undo.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replace(/\r\n/g, '\n');
const folders = read('chromium/crescent/folder_views.cc');
const policy = read('chromium/crescent/pinned_divider_policy.h');
const smoke = read('chromium/crescent/sidebar_policy_smoke.cc');
const join = read('chromium/crescent/row_join.cc');

/** The text of one function or class: from its first line to the line that closes it at the same indent. */
function body(source, start) {
  const from = source.indexOf(start);
  assert.ok(from >= 0, `${start} is missing`);
  const indent = /^ */.exec(source.slice(source.lastIndexOf('\n', from) + 1))[0];
  const end = source.indexOf(`\n${indent}}`, from);
  return source.slice(from, end < 0 ? undefined : end);
}

test('the Snoozed header has no alarm-clock button, and is a line with "Wake All" at its right end', () => {
  const update = body(folders, '  bool UpdateSnoozed(BrowserWindowInterface* browser) {');
  assert.doesNotMatch(update, /kAlarmIcon|ShowAllSnoozed|"All Snoozed"|ImageButton/, 'the alarm button is gone from the header');
  assert.match(update, /std::make_unique<SnoozedHeaderBar>\(/);
  assert.match(update, /ToggleSnoozedSection/, 'the label still folds the section');
  assert.match(update, /▸ Snoozed {2}.*▾ Snoozed {2}|▾ Snoozed {2}/, 'with its ▾/▸ and count');
  assert.match(update, /base::BindRepeating\(&WakeAllSnoozed, browser->GetWeakPtr\(\)\)/);
  const bar = body(folders, 'class SnoozedHeaderBar : public views::View');
  assert.match(bar, /views::Separator/, 'the line is a separator, like Today\'s');
  assert.match(bar, /SetColorId\(kColorTabDividerFrameActive\)/, 'in the colour of the line between the pinned tabs and Today');
  assert.match(bar, /u"Wake All"/);
  assert.match(bar, /SetNotifyEnterExitOnChild\(true\)/, 'the pointer moving onto the button is still on the row');
  assert.match(bar, /WakeAllShown\(hovered_, keyboard, count_, width\(\)\)/, 'the reveal rule is the policy\'s');
  assert.match(bar, /fold_->HasFocus\(\) \|\| wake_all_->HasFocus\(\)/, 'the keyboard on the header or the button shows it');
  assert.match(bar, /wake_all_->SetVisible\(false\)/, 'hidden until the pointer or the keyboard comes');
  assert.match(policy, /constexpr bool WakeAllShown\(bool hovered, bool keyboard_on_row, int snoozed_count, int row_width\)/);
  assert.match(smoke, /CHECK\(WakeAllShown\(true, false, 2, 240\)\);/);
});

test('Wake All wakes each pin asleep in the shown Space by the call a row\'s own wake uses', () => {
  const wake = body(folders, 'void WakeAllSnoozed(base::WeakPtr<BrowserWindowInterface> window) {');
  assert.match(wake, /IsTabInActiveSpace\(window\.get\(\), tab\) && IsTabAsleep\(tab\)/);
  assert.match(wake, /WakeTab\(weak\.get\(\)\)/);
  assert.match(wake, /PauseSpaceRefresh\(true\);[\s\S]*PauseSpaceRefresh\(false\);\n\s+RefreshSpaces\(window\.get\(\), false\);/, 'one refresh');
  assert.match(folders, /if \(tab && IsTabAsleep\(tab\.get\(\)\)\) WakeTab\(tab\.get\(\)\);/, 'the row\'s own wake button calls the same function');
});

test('a snoozed row is dragged out like a pinned row, and the drop wakes it before it is placed', () => {
  assert.doesNotMatch(folders, /if \(!in_snoozed_ && tab_ && drag_\.Dragged\(/, 'snoozed rows are no longer excluded from the row drag');
  assert.match(folders, /if \(tab_ && drag_\.Dragged\(this, tab_\.get\(\), std::string\(\), event\)\) \{/);
  const drop = body(folders, 'void ApplyRowDrop(base::WeakPtr<BrowserWindowInterface> window');
  assert.match(drop, /if \(contents && SnoozeUntil\(contents\) != 0\) WakeTab\(tab\);/);
  assert.ok(drop.indexOf('WakeTab(tab)') < drop.indexOf('switch (target.kind)'), 'woken before any of the places');
  // A sleeping page is a dragged page that can join; it is still no page of a row to join.
  assert.match(join, /\.closing = IsPinClosing\(contents\) \|\| \(!dragged && IsTabAsleep\(tab\)\)/);
  assert.match(join, /PageFacts\(browser, tab, space, \/\*dragged=\*\/true\)/);
  // The section's rows are no drop targets.
  assert.match(folders, /if \(pin->in_snoozed\(\)\) continue;/);
});

test('nothing is dropped into the Snoozed section: no line, no outline, a refusal, no drop', () => {
  const resolver = body(folders, 'RowDragTarget ResolveRowDragTarget(BrowserWindowInterface* browser');
  const at = resolver.indexOf('SnoozedPinsBlock(panel)');
  assert.ok(at > 0, 'the resolver looks at the section');
  assert.match(resolver.slice(at - 200, at + 400), /ShownInScreen\(snoozed\)\.Contains\(point\)\) \{\n\s+target\.refusal = std::u16string\(kSnoozedDropRefusal\);\n\s+return target;/);
  assert.ok(at < resolver.indexOf('CollectOutlineRows(container, dragging)'), 'before the pinned outline, which would show its end line there');
  assert.match(policy, /kSnoozedDropRefusal = u"Can't snooze by dragging"/);
  // A release with a refusal or no target changes nothing.
  assert.match(folders, /if \(target\.kind == RowDragTarget::Kind::kNone \|\| !target\.refusal\.empty\(\)\) return;/);
});

test('the join preview and the dragged row\'s own preview exclude each other, on every drag path, and the drag\'s end puts them back', () => {
  // The folder pin's (and a snoozed row's) ghost.
  assert.match(folders, /ghost->SetPreviewHidden\(\(target_\.kind == RowDragTarget::Kind::kJoin && target_\.outline\.has_value\(\)\) \|\| to_favorites\);/);
  assert.match(folders, /void SetPreviewHidden\(bool hidden\) \{ layer\(\)->SetOpacity\(hidden \? 0\.f : kShownOpacity\); \}/, 'by layer opacity: no relayout');
  // The strip's dragged views, by the line and in Chromium's live drag.
  assert.match(folders, /const bool joins = target\.kind == RowDragTarget::Kind::kJoin && target\.outline\.has_value\(\);\n\s*SetDraggedPreviewHidden\(region, dragging, joins \|\| favorites\);\n\s*if \(favorites && !joins\) ShowFavoriteRow\(/, 'a Favorite\'s copy is a row of its own, not shown over a join either');
  assert.match(folders, /SetDraggedPreviewHidden\(region, dragging, chosen\.has_value\(\) && \(zones\[\*chosen\]\.kind == SidebarDropKind::kJoin \|\| zones\[\*chosen\]\.kind == SidebarDropKind::kFull\)\);/);
  const hide = body(folders, 'void SetDraggedPreviewHidden(views::View* region');
  assert.match(hide, /layer->SetOpacity\(0\.f\)/);
  assert.doesNotMatch(hide, /SetVisible|SetBounds|InvalidateLayout|SetPaintToLayer/, 'no layout, no new layers');
  assert.match(hide, /!previews\.collected/, 'the dragged views are found once per drag');
  const end = body(folders, 'void EndSidebarDrop() {');
  assert.match(end, /ReleaseDraggedPreviews\(\);/, 'a drop, a cancel and a drag that ends elsewhere put them back');
  assert.match(body(folders, 'void ReleaseDraggedPreviews() {'), /SetDraggedPreviewHidden\(nullptr, .*\/\*hidden=\*\/false\);/);
});
