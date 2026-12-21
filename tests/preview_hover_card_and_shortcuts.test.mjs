// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the wiring of two rules that are pure and unit-tested (`site_preview_smoke`: HoverCardShownFor; `keyboard_policy_smoke`:
// ReservedByChoiceOrDefault), in files that only the Chromium build compiles: the tab hover card is not asked for from the pointer on a Favorite whose site has
// a preview, and a browser first command's key is reserved by the default only for the commands the list names, not while docked DevTools has the focus,
// and only while the command can run. A Chromium rebase could lose either quietly.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replace(/\r\n/g, '\n');
function added(patchFile, path) {
  const patch = read(patchFile);
  const start = patch.indexOf(`diff --git a/${path} b/${path}`);
  assert.ok(start >= 0, `${path} is not in ${patchFile}`);
  const end = patch.indexOf('\ndiff --git ', start + 10);
  return patch.slice(start, end < 0 ? undefined : end).split('\n').filter(line => line.startsWith('+') && !line.startsWith('+++')).map(line => line.slice(1)).join('\n');
}

test('TabView does not ask for a hover card from the pointer on a Favorite with a site preview', () => {
  const view = added('chromium/patches/0006-sidebar-and-window-views.patch', 'chrome/browser/ui/views/tabs/common/tab_view.cc');
  const at = view.indexOf('crescent::HoverCardShownForTab(GetTabInterface(), IsCrescentFavorite())');
  assert.ok(at >= 0, 'UpdateHoverCard no longer asks HoverCardShownForTab');
  const around = view.slice(Math.max(0, at - 220), at + 160);
  assert.match(around, /hover_card_update_type == HoverCardUpdateType::kHover/, 'only the pointer is refused (a card from keyboard focus stays)');
  assert.match(around, /target = nullptr;/, 'the card is put away, not asked for');
  const preview = read('chromium/crescent/site_preview.cc');
  assert.match(preview, /bool HoverCardShownForTab\(const tabs::TabInterface\* tab, bool favorite\) \{[^}]*HoverCardShownFor\(favorite, contents && SitePreviewFor\(contents->GetVisibleURL\(\)\)\.has_value\(\)\)/s,
               'the tile asks the same SitePreviewFor the preview opens on');
});

test('the browser first default is wired into IsReservedCommandOrKey with the DevTools and can-run guards', () => {
  const code = added('chromium/patches/0004-pinned-stash-lifecycle.patch', 'chrome/browser/ui/browser_command_controller.cc');
  assert.match(code, /crescent::DefaultsToBrowserFirst\(command_id\) &&\s*!crescent::DevToolsFrontEndHasFocus\(browser_\)/, 'docked DevTools keeps its keys');
  assert.match(code, /crescent::ReservedByChoiceOrDefault\(\s*crescent::ChosenShortcutPriority\(command_id, event\),\s*crescent::DefaultsToUseBoth\(command_id\), browser_first,\s*browser_first && IsCommandEnabled\(command_id\)\)/,
               'the saved choice first, then use both, then a browser first command that can run');
  assert.ok(!/DefaultsToUseBoth\(command_id\)\) return false;/.test(code), 'the old use-both early return is gone');
});

test('only the commands that were browser first by default are in the list, and the sidebar toggle is not use both', () => {
  const shortcuts = read('chromium/crescent/settings_shortcuts.cc');
  const both = /bool DefaultsToUseBoth\(int command\) \{(.*?)\n\}/s.exec(shortcuts)[1];
  assert.deepEqual([...both.matchAll(/command == (\w+)/g)].map(m => m[1]).sort(), ['IDC_FIND', 'IDC_PRINT']);
  const first = /bool DefaultsToBrowserFirst\(int command\) \{(.*?)\n\}/s.exec(shortcuts)[1];
  assert.deepEqual([...first.matchAll(/command == (\w+)/g)].map(m => m[1]).sort(),
                   ['IDC_DUPLICATE_TAB', 'IDC_NEW_SPLIT_TAB', 'IDC_SHARING_HUB_SCREENSHOT', 'IDC_TOGGLE_VERTICAL_TABS_COLLAPSE', 'IDC_WINDOW_PIN_TAB', 'kToggleSidebarCommand']);
});
