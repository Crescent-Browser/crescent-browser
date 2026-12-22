// Copyright 2026 Crescent Authors. MIT License.
// The sidebar.top widget lines are part of the header that stays at the top of the sidebar's list. The header's height is worked out in Chromium code, so
// this reads the patches: without the line below, the rows would scroll while the widgets went with them, between a Favorites grid and a title that stay.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

const read = name => readFileSync(new URL(`../chromium/patches/${name}`, import.meta.url), 'utf8');
// What a patch adds, without the lines around it.
const added = patch => patch.split('\n').filter(line => line.startsWith('+')).map(line => line.slice(1)).join('\n');

test('the widget lines are in the header that sticks', () => {
  const widgets = added(read('0018-mod-widgets.patch'));
  assert.match(widgets, /crescent_widgets_ = AddChildView\(crescent::CreateSidebarWidgets\(/);
  assert.match(widgets, /if \(child == folders_ \|\| child == favorites_hint_ \|\|\s+child == crescent_widgets_\) \{/);
});

test('the header height is the lowest edge of the views that stick', () => {
  const sidebar = added(read('0006-sidebar-and-window-views.patch'));
  assert.match(sidebar, /if \(CrescentIsHeaderView\(child\)\) \{\s+header_height = std::max\(header_height, child->bounds\(\)\.bottom\(\)\);/);
});
