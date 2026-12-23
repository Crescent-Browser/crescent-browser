// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the sidebar's one tab-list scroller (owner request 2026-12-14, like Arc). Chromium's vertical tab strip gives the pinned rows
// and the Today rows a scroll view each; patch 0006 now puts the strip in one scroll view of the sidebar's and sends everything that scrolled
// the two (the active tab brought into view, the drag's auto-scroll, a drag's scroll synchronisation) to it. These guard that wiring, which a
// Chromium rebase could quietly lose; the build's patch checks apply the patch itself.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replace(/\r\n/g, '\n');
const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
const header = read('chromium/crescent/sidebar_list_scroll.h');
const handoff = read('chromium/crescent/profile_handoff.cc');

/** The added lines of one file's part of the patch. */
function added(path) {
  const start = patch.indexOf(`diff --git a/${path} b/${path}`);
  assert.ok(start >= 0, `${path} is not in patch 0006`);
  const end = patch.indexOf('\ndiff --git ', start + 10);
  return patch.slice(start, end < 0 ? undefined : end).split('\n').filter(line => line.startsWith('+') && !line.startsWith('+++')).map(line => line.slice(1)).join('\n');
}

test('the region view puts the strip in one list scroller that takes its flex rule and margins', () => {
  const region = added('chrome/browser/ui/views/frame/vertical_tab_strip_region_view.cc');
  assert.match(region, /list->SetID\(crescent::kSidebarListScrollViewId\)/);
  assert.match(read('chromium/crescent/subtle_scroll.cc'), /SidebarListScroll::SidebarListScroll\(\) : views::ScrollView\(views::ScrollView::ScrollWithLayers::kEnabled\)/);
  assert.match(region, /SetUseContentsPreferredSize\(true\)/);
  assert.match(region, /MinimumFlexSizeRule::kScaleToZero/, 'the list shrinks to the room the sidebar has; a scroll view has no minimum size of its own');
  assert.match(region, /VerticalTabStripScrollBar>\(state_controller_\)/, 'the bar the strip\'s two had');
  assert.match(region, /SetContents\(std::make_unique<crescent::SidebarListBox>\(\)\)/, 'a box that asks the strip for its height with no bound (a box layout would pass the viewport\'s)');
  assert.match(region, /list_parent->AddChildView\(std::move\(view\)\)/);
  assert.match(region, /kVerticalTabStripCollapsedVerticalPadding/, 'the margins the strip had');
  // The strip no longer carries the flex rule and margins itself (the box around it would apply the margins twice).
  assert.doesNotMatch(region, /view->SetProperty\(\s*views::kMarginsKey/);
});

test('the active tab is brought into view in the list, and a drag scrolls it', () => {
  assert.match(added('chrome/browser/ui/views/tabs/common/tab_strip_view.cc'), /scroll_view = crescent::ScrollViewOfSidebarList\(scroll_view\);/);
  for (const [file, owner] of [['pinned_tab_container_view.cc', 'PinnedTabContainerView'], ['unpinned_tab_container_view.cc', 'UnpinnedTabContainerView'], ['tab_group_view.cc', 'TabGroupView']]) {
    assert.match(added(`chrome/browser/ui/views/tabs/common/${file}`), new RegExp(`crescent::SidebarListScrollOf\\(\\s*const_cast<${owner}\\*>\\(this\\)\\)`), `${file}'s GetScrollViewForContainer`);
  }
  const drag = added('chrome/browser/ui/views/tabs/common/tab_drag_handler.cc');
  assert.match(drag, /crescent::SidebarListScrollOf\(tab_strip_view\)/, 'a drag holds its scroll in step');
  assert.match(drag, /if \(!scroll_view\) \{\s*continue;/);
});

test('the helpers find the list by its id, and the Space swipe pictures take only what the list shows', () => {
  assert.match(header, /kSidebarListScrollViewId = 2212/);
  assert.match(header, /if \(up->GetID\(\) == kSidebarListScrollViewId\)/);
  assert.match(handoff, /bounds\.Intersect\(views::View::ConvertRectToTarget\(list, sidebar, list->GetLocalBounds\(\)\)\)/);
  assert.match(handoff, /area\.Intersect\(views::View::ConvertRectToTarget\(list, contents, list->GetLocalBounds\(\)\)\)/);
  assert.match(handoff, /SidebarListScrollOf\(strip\)[\s\S]{0,200}FoldSignature\(signature, static_cast<uint64_t>\(shown\.y\(\) \+ 1\)\)/, 'a scrolled list is a different picture');
});

test('no callback that points at the strip is left on the list scroller, and the list does the strip\'s other scroll jobs', () => {
  const strip = added('chrome/browser/ui/views/tabs/common/tab_strip_view.cc');
  assert.match(strip, /views::ScrollView\* const registered = scroll_view;/);
  assert.match(strip, /registered->RegisterPostLayoutCallback\(base::BindRepeating\(/, 'the next pass is asked of the strip\'s own scroll view');
  assert.doesNotMatch(strip, /\+\s+scroll_view->RegisterPostLayoutCallback\(base::BindRepeating/);
  const region = added('chrome/browser/ui/views/frame/vertical_tab_strip_region_view.cc');
  assert.match(region, /list_scrolled_subscription_ = list->AddContentsScrolledCallback\(hide_hover_card\)/, 'the hover card goes when the list scrolls');
  assert.match(region, /list->AddPreTargetHandler\(list_scroll_watch_\.get\(\)\)/, 'and by a wheel or trackpad scroll, which runs no callback of the scroll view');
  assert.match(region, /list->contents\(\)->ScrollRectToVisible\(/, 'a focused row scrolls into view');
  assert.match(region, /list \? list->GetBoundsInScreen\(\) : tab_strip_view\(\)->GetBoundsInScreen\(\)/, 'the drop area starts at the list\'s viewport');
  assert.match(added('chrome/browser/ui/views/frame/vertical_tab_strip_region_view.h'), /list_scrolled_subscription_/);
});

test('a card drag is not rebuilt away by a sync: outside callers ask the page, which waits for the press', () => {
  const views = read('chromium/crescent/library_views.cc');
  assert.match(views, /void RefreshLibrarySpaces\(BrowserWindowInterface\* browser\) \{[\s\S]{0,200}page->RequestRefresh\(\)/);
  assert.match(views, /if\(DirtyBuildsRows\(kind\)\) \{RebuildLibrarySpaces\(window_\.get\(\)\);return;\}/, 'the queued rebuild is the internal one');
  assert.match(views, /if\(pressed_\) \{rebuild_owed_=true;return;\}/);
});

test('the strip\'s two scroll views leave scroll and wheel events to the list (they took every one: the wheel did not scroll the sidebar)', () => {
  const region = added('chrome/browser/ui/views/frame/vertical_tab_strip_region_view.cc');
  assert.match(region, /strip_scroll_synchronizers_\.push_back\(\s*scroll_view->EnableScrollSynchronization\(\)\)/);
  assert.match(region, /tab_strip_view\(\)->pinned_tabs_scroll_view\(\),\s*tab_strip_view\(\)->unpinned_tabs_scroll_view\(\)/);
  assert.match(region, /strip_scroll_synchronizers_\.clear\(\);\n\s+for \(views::ScrollView\* scroll_view/, 'held again for a strip that is added again');
  assert.match(added('chrome/browser/ui/views/frame/vertical_tab_strip_region_view.h'), /strip_scroll_synchronizers_/);
});

test('the animation path asks again with the strip\'s own scroll view, and the folder code uses the list\'s viewport', () => {
  const strip = added('chrome/browser/ui/views/tabs/common/tab_strip_view.cc');
  assert.match(strip, /base::Unretained\(this\), registered\)\);/);
  assert.doesNotMatch(strip, /base::Unretained\(this\), scroll_view\)\);/);
  const folders = read('chromium/crescent/folder_views.cc');
  assert.equal((folders.match(/if \(auto\* list = SidebarListScrollOf\(scroll\)\) rect\.Intersect\(list->GetBoundsInScreen\(\)\)/g) ?? []).length, 2, 'both drop-zone builders');
  assert.match(folders, /if \(auto\* list = SidebarListScrollOf\(scroll\)\) return list;/, 'a row drag scrolls the list');
  assert.match(folders, /if \(scroll\) if \(auto\* list = SidebarListScrollOf\(scroll\)\) scroll = list;/, 'the folder panel watches the list');
  assert.match(folders, /void AddedToWidget\(\) override \{[\s\S]{0,120}WatchScroll\(\);/);
});

test('the scroll watch is taken off the list before it is destroyed, a scroll cancels a pending hover card, and Today takes drops only where it shows', () => {
  const region = added('chrome/browser/ui/views/frame/vertical_tab_strip_region_view.cc');
  assert.match(region, /list->RemovePreTargetHandler\(list_scroll_watch_\.get\(\)\)/);
  assert.match(region, /if \(controller\) \{\s*controller->UpdateHoverCard\(nullptr,/);
  assert.doesNotMatch(region, /IsHoverCardVisible/);
  const folders = read('chromium/crescent/folder_views.cc');
  assert.match(folders, /views::ScrollView\* const list = ScrollAncestor\(today\);[\s\S]{0,1500}area\.Intersect\(shown\)/);
});

test('a tear-off is one session per drag, read only by its source and the window the drag made, and checked against what the Profile keeps now', () => {
  const pins = read('chromium/crescent/window_pins.cc');
  assert.match(pins, /void OnTabWillBeRemoved\(tabs::TabHandle\) override \{[\s\S]{0,200}!TabDragController::IsActive\(\)\) return;/, 'nothing is captured outside a tab drag');
  assert.match(pins, /current->source == window_->GetSessionID\(\)\) return;/, 'taken once for the drag');
  assert.match(pins, /CaptureDetach\(session->capture, session->capture\.order, removed\)/);
  assert.match(pins, /TearOffFor\(window, \/\*claim=\*\/true\)/, 'the destination fill claims it');
  assert.match(pins, /TearOffFor\(window, \/\*claim=\*\/false\)/, 'the sync reads it only for its two windows');
  assert.doesNotMatch(pins, /RecentTearOff|TearOffRecord|kTearOffKept/, 'no Profile-wide, time-windowed record');
  assert.match(pins, /PinsKeptNow\(in_snapshot, pinned_anywhere, dropped\)/, 'an unpin since the detach stays');
  assert.match(pins, /ReleaseTearOffIfDone\(session\)/);
  const folders = read('chromium/crescent/folder_views.cc');
  assert.match(folders, /TodayDropBottom\(area\.bottom\(\), footer_top, hidden_below\)/);
  assert.match(folders, /row\.rect\.Intersect\(shown\);\s*if \(!row\.rect\.IsEmpty\(\)\) visible\.push_back/);
});

test('pins that left for another window leave the folders where they were (a torn-off split came back above the folders)', () => {
  const folders = read('chromium/crescent/folder_views.cc');
  assert.match(folders, /drag\.dragged\.assign\(leaving\.begin\(\), leaving\.end\(\)\);/);
  assert.match(folders, /PinRowFoldersAfterDrag\(all_here, moved_away, first_order, called_off\)/);
  assert.match(folders, /case PinRowFolders::kPutBack: SetPinRowFolders\(drag, false\); break;/);
  assert.match(read('chromium/crescent/pin_row_drag.h'), /std::vector<std::string> dragged;/);
  assert.match(read('chromium/crescent/sidebar_row_drop.h'), /if \(!all_here\) return PinRowFolders::kPutBack;/);
});

test('the header kept on top follows a layout that moves the list back, and its backdrop is painted again where it lands (a taller window left it in the middle of the rows)', () => {
  const region = added('chrome/browser/ui/views/frame/vertical_tab_strip_region_view.cc');
  assert.match(region, /std::make_unique<crescent::SidebarListScroll>\(\)/, 'the list tells of its layouts');
  const scroll = read('chromium/crescent/subtle_scroll.cc');
  assert.match(scroll, /LayoutSuperclass<views::ScrollView>\(this\);\s*laid_out_\.Notify\(\);/, 'after the scroll view has moved the offset back');
  const pinned = added('chrome/browser/ui/views/tabs/common/pinned_tab_container_view.cc');
  assert.match(pinned, /laid_out->AddLaidOutCallback\(base::BindRepeating\(\s*&PinnedTabContainerView::CrescentUpdateStickyHeader,/);
  assert.doesNotMatch(pinned, /RegisterPostLayoutCallback/, 'the scroll view has one, which TabStripView::EnableOverflowVisuals clears on the list');
  assert.match(pinned, /painted_wash_origin_ != crescent::SidebarWashOriginIn\(this\)/);
  assert.match(pinned, /backdrop->Moved\(\);/);
});
