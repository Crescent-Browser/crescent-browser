// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the sidebar Library button (owner request 2026-12-09, compared with Arc; glyph changed to an
// archive box with a lid on 2026-12-12), and its recent downloads list opens inside the sidebar (a panel over the lowest rows whose top
// fades into them), while tabs on top's button and the hidden sidebar's corner keep the bubble. The geometry is
// checked natively by sidebar_policy_smoke (SIDEBAR_DOWNLOADS_LIST_PASS); these guard the wiring a refactor could
// quietly undo.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
// A Windows checkout has CRLF line ends; the guards below match LF.
const read = name => readFileSync(resolve(root, 'chromium/crescent', name), 'utf8').replace(/\r\n/g, '\n');
const views = read('library_views.cc');
const policy = read('download_indicator_policy.h');
const smoke = read('sidebar_policy_smoke.cc');

/** The body of `class Name ... };` in library_views.cc. */
function classBody(name) {
  const start = views.indexOf(`class ${name} `);
  assert.ok(start >= 0, `${name} is missing`);
  const end = views.indexOf('\n};\n', start);
  assert.ok(end > start, `${name} has no end`);
  return views.slice(start, end);
}

test('the Library glyph is an archive box with a lid (owner request 2026-12-12, like Arc), and Archived Tabs keeps its archive box', () => {
  const path = views.match(/constexpr gfx::PathElement kLibraryPath\[\] = \{([\s\S]*?)\};/);
  assert.ok(path, 'kLibraryPath is missing');
  assert.match(path[1], /gfx::CANVAS_DIMENSIONS, 20\b/, 'the footer "+" canvas');
  assert.match(path[1], /gfx::STROKE/, 'the box is stroked');
  assert.equal((path[1].match(/gfx::ROUND_RECT/g) ?? []).length, 1, 'one lid');
  assert.ok((path[1].match(/gfx::MOVE_TO/g) ?? []).length >= 2, 'the box and its handle slot');
  assert.ok(!/gfx::CIRCLE/.test(path[1]), 'not the old tray with a star and sparks');
  assert.match(views, /u"Archived Tabs",&kArchiveBoxIcon/);
  assert.match(views, /library_ \? kLibraryIcon : vector_icons::kDownloadIcon/);
});

test('only the sidebar button lists inside the sidebar; the others keep the bubble', () => {
  const button = classBody('LibraryButton');
  const show = button.match(/void ShowDownloads\(\) \{([\s\S]*?)\n  \}\n/);
  assert.ok(show, 'ShowDownloads is missing');
  assert.match(show[1], /if \(ShowInSidebar\(\)\) return;[\s\S]*BubbleDialogDelegate/, 'the panel first, else the bubble');
  const inSidebar = button.match(/bool ShowInSidebar\(\) \{([\s\S]*?)\n  \}\n/);
  assert.ok(inSidebar, 'ShowInSidebar is missing');
  assert.match(inSidebar[1], /if \(place_ != Place::kSidebar \|\| !parent\(\)\) return false;/);
  assert.match(inSidebar[1], /SidebarListFits\(/, 'a collapsed or narrow sidebar keeps the bubble');
  assert.match(inSidebar[1], /crescent_sidebar\(\)/);
  assert.match(inSidebar[1], /MakeList\(\/\*in_sidebar=\*\/true\)/, 'the list knows it is a part of the sidebar');
  assert.match(inSidebar[1], /BindRepeating\(&LibraryButton::ScheduleClose, weak_\.GetWeakPtr\(\)\)/);
  // The list is still the one DownloadsView, with every callback the bubble had.
  const make = button.match(/std::unique_ptr<DownloadsView> MakeList\(bool in_sidebar\) \{([\s\S]*?)\n  \}\n/);
  assert.ok(make, 'MakeList is missing');
  for (const callback of ['CancelClose', 'ScheduleClose', 'Pin', 'Close']) {
    assert.match(make[1], new RegExp(`&LibraryButton::${callback}\\b`), `the list keeps ${callback}`);
  }
  // Every list state reads the panel too.
  assert.match(button, /bool ListOpen\(\) const \{ return \(widget_ && !widget_->IsClosed\(\)\) \|\| OpenPanel\(\); \}/);
  assert.match(button, /if \(auto\* panel = OpenPanel\(\)\) return panel->IsMouseHovered\(\);/);
  // The keyboard comes back to the button when the list it was in closes.
  assert.match(button, /panel->Contains\(focus->GetFocusedView\(\)\) && IsDrawn\(\)\) RequestFocus\(\);/);
  assert.match(button, /SetIsExpanded\(\)/);
  assert.match(button, /SetIsCollapsed\(\)/);
});

test('the panel lies over the rows in the sidebar backdrop, fades at its top and closes as asked', () => {
  const panel = classBody('SidebarDownloadsPanel');
  assert.match(panel, /SetProperty\(views::kViewIgnoredByLayoutKey, true\)/);
  assert.match(panel, /SetPaintToLayer\(\)/, 'above the tab list, which has its own layer');
  assert.match(panel, /SetFillsBoundsOpaquely\(false\)/);
  assert.match(panel, /PaintSidebarBackdrop\(/, 'the sidebar\'s own backdrop');
  // Over the empty part of the sidebar a left press would drag the window and never reach the list.
  assert.match(panel, /SetID\(kDownloadsPanelViewId\)/);
  assert.match(readFileSync(resolve(root, 'chromium/patches/0006-sidebar-and-window-views.patch'), 'utf8'),
    /\+    if \(\(child->GetID\(\) == crescent::kCreateSpacePanelViewId \|\| child->GetID\(\) == crescent::kDownloadsPanelViewId\) &&/);
  assert.match(panel, /Translate\(gfx::Vector2d\(-x\(\), -y\(\)\)\)/, 'lined up with the sidebar\'s');
  assert.match(panel, /SkBlendMode::kDstIn/, 'the top fades from clear');
  assert.match(panel, /MakeLinearGradient/);
  assert.match(panel, /ax::mojom::Role::kDialog/);
  // Closing: Escape, a press elsewhere, another window, another Space, a sidebar that can't have it.
  assert.match(panel, /ui::VKEY_ESCAPE/);
  assert.match(panel, /ui::EventType::kMousePressed/);
  assert.match(panel, /screen_location = event\.AsLocatedEvent\(\)->root_location\(\)/);
  const macCoordinates = panel.match(/#if BUILDFLAG\(IS_MAC\)([\s\S]*?)#endif/);
  assert.ok(macCoordinates, 'macOS reports window-relative coordinates');
  assert.match(macCoordinates[1], /ConvertPointToScreen\(GetWidget\(\)->GetRootView\(\),\s*&screen_location\);/);
  assert.match(panel, /in_panel = screen_location;\s*views::View::ConvertPointFromScreen\(this, &in_panel\);/);
  assert.match(panel, /on_button = screen_location;\s*views::View::ConvertPointFromScreen\(button_, &on_button\);/);
  assert.match(panel, /button_->HitTestPoint\(on_button\)\) return;/, 'the button\'s own press is the button\'s');
  assert.match(panel, /SetNotifyEnterExitOnChild\(true\)/, 'leaving a title or row also leaves the panel');
  assert.match(panel, /OnMouseExited\(const ui::MouseEvent&\) override \{\s*if \(!dismissed_\) schedule_close_\.Run\(\);/);
  assert.match(panel, /OnWidgetActivationChanged\(views::Widget\*, bool active\) override \{\s*if \(!active\) LeaveSoon\(\);/);
  assert.match(panel, /ActiveSpace\(window_\.get\(\)\) != space_\) LeaveSoon\(\);/);
  assert.match(panel, /strip->IsCollapsed\(\)/);
  assert.match(panel, /SidebarListBounds\(/);
  // Never removed inside the layout or click that closed it.
  assert.match(panel, /void Dismiss\(\) \{[\s\S]*?SetVisible\(false\);\s*RemoveSoon\(\);/);
  assert.match(panel, /PostTask\([\s\S]*?RemoveChildViewT\(panel\.get\(\)\)/);
  // The list knows it is part of the window (floating windows hold back only what they cover).
  assert.match(views, /bool OwnWindow\(\) const \{ return compact_ && !in_window_; \}/);
  assert.match(views, /ProtectFromFloatingWindow\(OwnWindow\(\),/);
});

test('the hover list is a searched and filtered list by day, and its pictures wait for their rows', () => {
  const list = classBody('DownloadsView');
  // One list: the hover list has the Library page's search field and filter panel, not its own.
  assert.match(list, /compact \? u"Search" : u"Search Downloads…"/);
  assert.match(list, /if \(!media_\) keyboard_ = std::make_unique<LibraryKeyboardWatch>\(this\);/);
  assert.match(list, /DownloadGroupName\(StartedToday\(item\)\)/, 'Today and Earlier');
  assert.match(list, /RecentDownloadRows\(under_way\)/);
  assert.match(list, /GetVisibleBounds\(\)\.IsEmpty\(\)\) continue;[\s\S]*?entry->LoadPicture\(item\)/, 'a file is read once its row is in view');
  // Searching keeps the list open (Pin) and as tall as it was.
  assert.match(list, /HandleMouseEvent\([\s\S]*?pin_\.Run\(\)/);
  assert.match(classBody('SidebarDownloadsPanel'), /list_->Narrowed\(\) \? height\(\) : 0/);
  // The bin takes a finished download off the list by the menu's own command, behind the guard against a press meant for another row.
  const entry = classBody('DownloadEntry');
  assert.match(entry, /PlanDownloadMenu\(listed\.reading\.facts, listed\.plan\)\.remove/, 'never on one that runs or is held');
  assert.match(entry, /void Remove\(const ui::Event& event\) \{\s*if \(guard_\.Ignores\(event\)\) return;[\s\S]*?kRemoveHistory/);
});

test('the button is a download arrow in a ring while downloads run, and until a finished one was looked at', () => {
  const button = classBody('LibraryButton');
  assert.match(button, /bool ForDownloads\(\) const \{ return Ring\(\)\.shown\(\) \|\| Waiting\(\); \}/);
  assert.match(button, /PaintDownloadRing\(/);
  assert.match(button, /kDownloadListOpens/);
  assert.match(button, /kDownloadListCloses/);
  // The list that closes, in the sidebar or in a bubble, was looked at.
  assert.match(button, /panel->Dismiss\(\);\s*GetViewAccessibility\(\)\.SetIsCollapsed\(\);\s*Seen\(\);/);
  assert.match(button, /button->left_list_ = base::TimeTicks::Now\(\);\s*button->Seen\(\);/);
  assert.match(smoke, /\n {2}DownloadRingRules\(\);\n/, 'the smoke runs the check');
});

test('the list geometry is a pure, smoke-tested policy', () => {
  assert.match(policy, /inline constexpr int kSidebarListFade = (2[4-9]|3[0-2]);/, 'a fade of 24 to 32 points');
  assert.match(policy, /inline constexpr int kSidebarListMaxPercent = 70;/);
  assert.match(policy, /inline gfx::Rect SidebarListBounds\(const gfx::Size& sidebar, int footer_top, int wanted\)/);
  assert.match(policy, /inline bool SidebarListFits\(int sidebar_width, bool collapsed\)/);
  assert.match(smoke, /\n  SidebarDownloadsList\(\);\n/, 'the smoke runs the check');
  assert.match(smoke, /SIDEBAR_DOWNLOADS_LIST_PASS/);
});
