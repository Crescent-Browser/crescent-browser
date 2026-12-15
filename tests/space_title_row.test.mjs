// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the Space title row and the folder preview's hover delay (owner request 2026-12-15, like Arc). The rules are in
// space_title_row_policy.h and hover_intent_policy.h and are checked natively by sidebar_policy_smoke (SPACE_TITLE_ROW_PASS,
// HOVER_INTENT_PASS); the browser cannot be built on every machine that runs these tests.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, 'chromium/crescent', name), 'utf8').replace(/\r\n/g, '\n');
const menu = read('space_menu.cc');
const row = (() => {
  const start = menu.indexOf('class SpaceTitleOptions');
  const end = menu.indexOf('BEGIN_METADATA(SpaceTitleRow)', start);
  assert.ok(start > 0 && end > start, 'the title row is where the test expects it');
  return menu.slice(start, end);
})();
const folders = read('folder_views.cc');

test('the whole title row is the hover target, with a rounded highlight', () => {
  assert.match(row, /SetNotifyEnterExitOnChild\(true\)/, 'the pointer on the button is still on the row');
  assert.match(row, /void OnPaintBackground\(gfx::Canvas\* canvas\) override/);
  assert.match(row, /DrawRoundRect\(row, kSpaceTitleRowRadius, flags\)/);
  assert.match(row, /SplitRowHoverAlpha\(contrast\)/, 'the same tint as the other rows');
});

test('"⋯" is drawn only while the pointer, the keyboard or the open menu is on the row', () => {
  assert.match(row, /SpaceTitleRowActive\(hovered_, row_focused_ \|\| button_focused_, menu_open_\)/);
  // The glyph is gated on the row being active in every button state (not a colour of one state): macOS paints a
  // button's label in the disabled colour while the window is inactive.
  assert.match(row, /options_->SetGlyphShown\(Active\(\)\)/);
  assert.doesNotMatch(row, /void OnPaint\(gfx::Canvas\* canvas\) override/);  // LabelButton::OnPaint is final
  // The glyph is the button's child label, painted after OnPaint: the children are gated as well.
  assert.match(row, /void PaintChildren\(const views::PaintInfo& info\) override \{\n\s*if \(glyph_shown_\) views::LabelButton::PaintChildren\(info\);/);
  assert.doesNotMatch(row, /SetTextColor\(views::Button::STATE_NORMAL/);
  assert.match(row, /void OnFocus\(\) override[\s\S]*row_focused_ = true/);
  assert.match(row, /void OnBlur\(\) override[\s\S]*row_focused_ = false/);
  assert.match(row, /focus_changed_\.Run\(true\)[\s\S]*focus_changed_\.Run\(false\)/, 'the button reports the keyboard');
  assert.match(row, /SetFocusBehavior\(views::View::FocusBehavior::ALWAYS\)/);
});

test('the button and a right-click anywhere on the row open the one Space menu; the name stays named', () => {
  assert.equal((row.match(/ShowSpaceMenu\(/g) ?? []).length, 1, 'one call, the shared menu');
  assert.match(row, /options_->set_context_menu_controller\(this\)/);
  assert.match(row, /set_context_menu_controller\(this\);/);
  assert.match(row, /SetName\(u"Space options: " \+ name\)/);
  assert.match(row, /SetName\(u"Space: " \+ name\)/);
  assert.match(row, /ShowRenameSpace\(window\.get\(\), id\)/, 'double-click still renames');
});

test('Shift+F10 opens the menu and no VKEY_APPS branch is added (RootView takes the context-menu key)', () => {
  assert.match(row, /VKEY_F10 && event\.IsShiftDown\(\)/);
  assert.doesNotMatch(row, /VKEY_APPS/);
});

test('the menu is closed behind a weak pointer, and a menu that never starts or is replaced still closes the row', () => {
  assert.match(row, /base::BindRepeating\(&SpaceTitleRow::MenuClosed, alive, menu\)/);
  assert.match(row, /if \(menu != menu_generation_\) return;/, 'only the latest menu clears the highlight');
  // SpaceMenu: one idempotent release (count + opener's callback) from the close callback, from a refused start and from the destructor.
  assert.match(menu, /~SpaceMenu\(\) override \{ Release\(\); \}/);
  assert.match(menu, /if \(alive && !alive->runner_->IsRunning\(\)\) alive->Closed\(\);/);
  assert.match(menu, /if \(std::exchange\(held_, false\)\) SidebarMenuClosed\(\);/);
  assert.match(menu, /current\.reset\(\);\n\s*current = std::make_unique<SpaceMenu>/, 'the replaced menu closes before the new one starts');
});

test('the pointer is reconciled on every move, drag, release and lost capture, over the row and over its button', () => {
  for (const handler of ['OnMouseMoved', 'OnMouseDragged', 'OnMouseReleased', 'OnMouseCaptureLost'])
    assert.equal((row.match(new RegExp(handler + '\\([^)]*\\) override', 'g')) ?? []).length, 2, handler + ' on the row and on the button');
  assert.match(row, /PointerAt\(this, nullptr\)/);
  assert.match(row, /SetHovered\(GetLocalBounds\(\)\.Contains\(point\)\)/);
});

test('a folder preview opens after a full second of rest, never under a menu or a drag, and a press drops it', () => {
  const hover = read('hover_intent_policy.h');
  assert.match(hover, /timing\.rest = base::Seconds\(1\)/);
  assert.match(hover, /timing\.warm = base::Seconds\(1\)/);
  assert.match(folders, /HoverShowDelay\(OpenFolderPopups\(\) > 0, LastFolderPopupClosed\(\), base::TimeTicks::Now\(\),\s*FolderPreviewHoverTiming\(\)\)/);
  assert.match(folders, /FolderPreviewMayOpen\(/);
  assert.match(folders, /options_\.open\(\) \|\| SidebarMenuOpen\(\) \|\| internal::IsTrackingEvents\(\) \|\|\s*views::MenuController::GetActiveInstance\(\) != nullptr/);
  // Every Crescent sidebar menu counts itself: the folder's and the Space's, opened exactly once and closed exactly once.
  assert.match(folders, /SidebarMenuOpened\(\);\n\s*on_open\.Run\(\)/);
  assert.match(folders, /SidebarMenuClosed\(\);\n\s*std::exchange\(on_closed_/);
  assert.match(menu, /held_ = true;\n\s*SidebarMenuOpened\(\);/);
  assert.match(folders, /drag_\.active\(\) \|\| \(row_drag_active_ && row_drag_active_\.Run\(\)\)/);
  const pressed = folders.slice(folders.indexOf('class FolderPreviewTitle'));
  assert.match(pressed, /bool OnMousePressed\(const ui::MouseEvent& event\) override \{\n\s*\/\/[^\n]*\n\s*hover_\.Stop\(\);/);
  assert.match(pressed, /void OnMouseExited\([^)]*\) override \{[^}]*hover_\.Stop\(\)/, 'leaving cancels');
  assert.match(pressed, /void OnMouseDragged|bool OnMouseDragged[\s\S]*hover_\.Stop\(\)/, 'a drag cancels');
});

test('the ⋯ label itself is hidden while idle (a layered label is not reached by PaintChildren)', () => {
  const src = readFileSync(new URL('../chromium/crescent/space_menu.cc', import.meta.url), 'utf8');
  assert.match(src, /void SetGlyphShown\(bool shown\) \{[\s\S]{0,400}label\(\)->SetVisible\(shown\);/);
  assert.match(src, /options_->SetGlyphShown\(false\);/);
});
