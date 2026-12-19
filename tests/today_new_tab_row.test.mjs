// Copyright 2026 Crescent Authors. MIT License.
// Today's first row, "New Tab", and the + menu's last two items. Where the row sits is `pinned_divider_policy.h`'s rule
// (checked in `sidebar_policy_smoke`); these guard the wiring that a refactor could quietly undo.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';

const read = path => readFileSync(new URL(`../${path}`, import.meta.url), 'utf8');
const buttons = read('chromium/crescent/tab_strip_buttons.cc');
const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
const between = (text, from, to) => {
  const start = text.indexOf(from);
  assert.notEqual(start, -1, from);
  const end = text.indexOf(to, start + from.length);
  assert.notEqual(end, -1, to);
  return text.slice(start, end);
};

test('the New Tab row runs the command of Cmd+T and tells its key', () => {
  const row = between(buttons, 'class TodayNewTabButton', 'BEGIN_METADATA(TodayNewTabButton)');
  assert.match(row, /ExecuteCommand\(window\.get\(\), kCommandBarCommand\)/);
  assert.match(row, /SetShortcutTooltip\(this, browser, u"New Tab", kCommandBarCommand\)/);
  assert.match(row, /SetName\(u"New Tab"\)/);
  assert.match(row, /SplitRowHoverShows\(hovered/);
});

test('the strip holds one row, before Today among its children, and its layout places it', () => {
  const region = between(patch, 'b/chrome/browser/ui/views/frame/vertical_tab_strip_region_view.cc\n', '\ndiff --git ');
  assert.match(region, /if \(!tab_strip_view\(\)->GetViewByID\(crescent::kTodayNewTabRowViewId\)\)/);
  assert.match(region, /AddChildViewAt\(\s*\+?\s*crescent::CreateTodayNewTabRow[\s\S]{0,200}unpinned_tabs_scroll_view\(\)\)/);
  const layout = between(patch, 'b/chrome/browser/ui/views/tabs/common/tab_strip_view_layout.cc\n', '\ndiff --git ');
  assert.equal(layout.match(/should_show_separator, new_tab\)/g)?.length, 2, 'the room it takes and its place');
  assert.match(layout, /stack\.new_tab_top/);
});

test('the + menu ends in New Split and New Tab', () => {
  const menu = between(read('chromium/crescent/folder_views.cc'), 'class SidebarCreateButton', 'bool IsCommandIdEnabled');
  const items = [...menu.matchAll(/menu_\.AddItem(?:WithIcon)?\((k\w+), u"([^"]+)"/g)].map(match => match[2]);
  assert.deepEqual(items.slice(-2), ['New Split', 'New Tab']);
});
