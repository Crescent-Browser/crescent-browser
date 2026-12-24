// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the tab menu's Move To (owner request 2026-12-18): a real submenu that opens on hover next to its item, as tall as its rows,
// with "+ New Space…" lit under the pointer like the other rows. The browser cannot be built on every machine that runs these tests.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = (path) => readFileSync(resolve(root, path), 'utf8').replace(/\r\n/g, '\n');
const panel = read('chromium/crescent/move_to_panel.cc');
const header = read('chromium/crescent/workspace_commands.h');
const stash = read('chromium/patches/0004-pinned-stash-lifecycle.patch');

test('the tab menu\'s Move To is a submenu of the menu model, not an item that opens a panel at the pointer', () => {
  assert.match(stash, /crescent_move_to_submenu_ = crescent::MakeMoveToMenu\(selection\);/);
  assert.match(stash, /AddSubMenu\(kMoveToCommand,/);
  assert.match(stash, /std::unique_ptr<ui::SimpleMenuModel> crescent_move_to_submenu_;/);
  assert.doesNotMatch(stash, /AddItem\(kMoveToCommand/);
  // The command was run by ExecuteCommand to open the panel; a submenu is opened by the menu, so nothing runs it.
  assert.doesNotMatch(stash, /if \(command == kMoveToCommand\) \{/);
  assert.doesNotMatch(stash, /crescent::ShowMoveToPanel/);
  assert.match(header, /std::unique_ptr<ui::SimpleMenuModel> MakeMoveToMenu\(const std::vector<tabs::TabInterface\*>& tabs\);/);
});

test('every Space is a submenu of places, each place and each folder with folders in it too', () => {
  assert.match(panel, /class MoveToMenu : public ui::SimpleMenuModel, public ui::SimpleMenuModel::Delegate/);
  assert.match(panel, /AddSubmenu\(this, MoveSpaceLabel\(space\), menu\);/);
  // A Space of another Profile reads "name  —  Profile" and every Space's row keeps its command id (move_to_policy.h: MoveSpaceIdBudget).
  assert.match(panel, /MoveSpaceTitle\(name, profile_name, !own\)/);
  assert.match(panel, /MoveSpaceIdBudget\(kMaxActions, own_count, spaces\.size\(\) - own_count\)/);
  for (const label of ['Pin at Top Level', 'Keep in Today', 'Remind Me', 'No folders in this Space', 'This Folder', 'Find Folder…'])
    assert.ok(panel.includes(`u"${label}`), `${label} is in the menu`);
  // Remind Me opens the same places once for each of the four times.
  assert.match(panel, /for \(size_t i = 0; i < presets\.size\(\) && i < 4; \+\+i\) \{[\s\S]{0,200}AddPlaces\(places, space, static_cast<int>\(i\), folder_ids\);/);
  // Command ids are unique across the whole tree: a Views menu looks an id up in every submenu.
  assert.match(panel, /static constexpr int kFirstCommand = 20000;/);
  assert.match(panel, /static constexpr size_t kMaxActions = 10000;/);
});

test('what a pick does is what the panel did', () => {
  assert.match(panel, /MoveTargetFor\(action\.space, action\.folder, action\.pin, action\.remind\)/);
  assert.match(panel, /MoveTargetFor\(Current\(\)\.id, choice\.kind == Kind::kFolder \? choice\.folder : std::string\(\), choice\.kind != Kind::kToday, snooze_\)/);
  // Within the tabs' own Profile the ordinary move, else the safe move across (all tabs as one).
  assert.match(panel, /if \(profile == browser->GetProfile\(\)->GetPath\(\)\) MoveTabsTo\(live, target\);\s*else MoveTabsAcross\(/);
  assert.match(panel, /case ActionKind::kNewSpace:[\s\S]{0,200}StartNewSpaceFor/);
  assert.match(panel, /case ActionKind::kFindFolder:[\s\S]{0,300}ShowMoveToPanel\(live\)/);
});

test('the panel is as tall as its rows and "+ New Space…" lights under the pointer', () => {
  assert.doesNotMatch(panel, /SetPreferredSize\(gfx::Size\((?:kSpacesWidth|kPaneWidth), kFieldHeight \+ 4 \+ kListHeight/);
  assert.match(panel, /ClipHeightTo\(kRowHeight, kListHeight\)/);
  assert.match(panel, /bubble_->SizeToContents\(\)/);
  assert.match(panel, /u"New Space…", can_create \? u"" : u"already open", 0, can_create, \/\*lit_on_hover=\*\/true/);
  assert.match(panel, /void OnMouseExited\(const ui::MouseEvent&\) override \{\s*if \(lit_on_hover_\) SetHighlighted\(false\);/);
});
