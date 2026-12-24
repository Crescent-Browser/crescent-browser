// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the folder row (owner request 2026-12-15, like Arc): the row is the folder's icon and name, with no preview or options
// button, and the folder's menu is the row's context menu. The browser cannot be built on every machine that runs these tests.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const folders = readFileSync(resolve(root, 'chromium/crescent/folder_views.cc'), 'utf8').replace(/\r\n/g, '\n');

/** The text of the folder-row builder, from its start to the list of what the folder holds. */
const row = (() => {
  const start = folders.indexOf('views::View* AppendFolder(');
  const end = folders.indexOf('void AppendList(', start);
  assert.ok(start > 0 && end > start, 'AppendFolder is where the test expects it');
  return folders.slice(start, end);
})();

test('a folder row has no preview and no options button', () => {
  assert.doesNotMatch(row, /Preview folder|Folder options|u"⌕"|u"⋯"/);
  assert.doesNotMatch(folders, /FolderOptionsButton|PreviewAction/);
  // The row is the title and, when something is due, the pill; a Live Folder that a program fills adds one more thing, a small mark when its program
  // failed (PR 3.8). Nothing else is added to the header.
  const added = row.match(/header->AddChildView\(/g) ?? [];
  assert.equal(added.length, 3, 'the title, the failure mark of a program-filled Live Folder and the due pill');
  assert.match(row, /if \(notice\.mark\) \{\s*auto\* mark = header->AddChildView\(/, 'the mark is only drawn when the folder says its program failed');
});

test('the folder row keeps its accessible name, its expanded or collapsed state and its click', () => {
  assert.match(row, /SetName\(\(collapsed \? u"Expand folder: " : u"Collapse folder: "\) \+ name \+ due_words\)/);
  assert.match(row, /SetIsCollapsed\(\);[\s\S]{0,60}SetIsExpanded\(\);/);
  assert.match(row, /group->GetViewAccessibility\(\)\.SetName\(u"Folder: " \+ name\)/);
});

test('the folder menu is the row\'s context menu: pointer, keyboard and assistive technology', () => {
  assert.match(folders, /class FolderPreviewTitle : public views::LabelButton, public views::ContextMenuController/);
  assert.match(folders, /set_context_menu_controller\(this\);/);
  assert.match(folders, /options_\.Show\(this, point, source, opened_, closed_\);/);
  assert.match(folders, /event\.key_code\(\) == ui::VKEY_F10 && event\.IsShiftDown\(\)/);
  // The menu key is Chromium's to handle (on a Mac the right Command key arrives as VKEY_APPS): no row-level branch for it.
  assert.doesNotMatch(folders, /VKEY_APPS/);
  // One definition of the menu, with every item it had behind the button.
  assert.equal((folders.match(/menu_\.AddItem\(1, u"Move Folder…"\)/g) ?? []).length, 1);
  for (const item of ['Rename Folder…', 'Delete Folder…', 'Keep This Order', 'Apply to Subfolders', 'Folders Above Tabs'])
    assert.equal((folders.match(new RegExp(`u"${item}"`, 'g')) ?? []).length, 1, item);
});

test('the menu does not open during a row drag, lets go of its hold exactly once, and opens from the whole row', () => {
  assert.match(folders, /if \(drag_\.active\(\) \|\| \(row_drag_active_ && row_drag_active_\.Run\(\)\)\) return;/);
  assert.match(folders, /panel && panel->drag_holds_ > 0/);
  // One hold: taken before the menu runs, let go by the close, by a menu that never started, or by the owner's destruction.
  assert.match(folders, /if \(std::exchange\(held_, false\)\) \{\n\s*SidebarMenuClosed\(\);\n\s*std::exchange\(on_closed_, base::RepeatingClosure\(\)\)\.Run\(\);\n\s*\}/);
  assert.match(folders, /if \(alive && !alive->runner_->IsRunning\(\)\) alive->Release\(\);/);
  assert.match(folders, /~FolderOptionsMenu\(\) override \{ Release\(\); \}/);
  // The "n due" pill and the margins around it are the header's, which forwards to the title.
  assert.match(folders, /class SidebarFolderHeader : public views::View, public views::ContextMenuController/);
  assert.match(row, /header->set_menu_request\(/);
});
