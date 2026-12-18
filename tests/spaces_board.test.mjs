// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the cards of the Library's Spaces page (owner request 2026-12-16): a Profile chip with a dropdown, a theme (brush) button, the Space's icon as a button, the
// pinned section as the sidebar draws it (folders shut until opened in the card), and the drag and drop of pins and folders across Spaces. The rules are in
// spaces_board_policy.h and checked natively by sidebar_policy_smoke (SPACES_BOARD_PASS); these guard the wiring a refactor could quietly undo.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, 'chromium/crescent', name), 'utf8').replace(/\r\n/g, '\n');
const views = read('library_views.cc');
const rowList = read('sidebar_row_list.cc');
const board = views.slice(views.indexOf('SpaceCard* BuildSpaceCard('));
const header = board.slice(board.indexOf('auto* header=card->AddChildView'), board.indexOf('auto items=std::make_unique<views::ScrollView>()'));

test('the header has the Space icon as a button, the name, the Profile chip and the theme button; no pencil, no second row with the Profile', () => {
  assert.ok(header.length > 0, 'the header block is missing');
  assert.doesNotMatch(board, /✎/, 'the separate pencil is gone');
  assert.doesNotMatch(board, /profile_label/, 'the Profile is no second row');
  assert.match(header, /ShowSpaceIconPicker\(w\.get\(\),id\)/, 'the icon button opens the picker');
  assert.match(header, /SetEnabled\(target!=nullptr\)/, 'the icon and theme buttons need a window of the card\'s Profile');
  assert.match(header, /Choose Space Icon: /);
  assert.match(header, /ShowSpaceProfileMenu\(s\.get\(\),path,id,chip\)/, 'the chip opens the Profile list under itself');
  assert.match(header, /u"Profile: "\+profile_name\+u"\. Change Profile"/, 'the chip is named with its Profile and what it does');
  assert.match(header, /kProfileEmojiPref/, 'the emoji the Space bar shows');
  assert.match(header, /kBrushFilledIcon/);
  assert.match(header, /ShowSpaceThemeEditor\(w\.get\(\),id,button,base::OnceClosure\(\),\/\*show_space=\*\/false\)/, 'the editor opens at the button and does not move the window');
  assert.match(header, /Edit Theme \(open a window of this Profile first\)/, 'a disabled theme button says why');
  assert.ok(header.indexOf('SpaceProfileChip') < header.indexOf('kBrushFilledIcon'), 'the chip first, then the brush');
});

test('the Profile list is the Space menu\'s own: one function, the same model and commands', () => {
  const menu = read('space_menu.cc');
  assert.match(read('space_menu.h'), /void ShowSpaceProfileMenu\(/);
  assert.match(menu, /runner_ = std::make_unique<views::MenuRunner>\(&profiles_,/, 'the "Set Profile" submenu\'s model runs as the menu');
  assert.match(menu, /current->RunProfileList\(anchor\)/);
  // A choice is the Space menu's: MoveSpaceToProfile for a Profile, ShowNewProfileForSpace for New Profile….
  assert.match(menu, /MoveSpaceToProfile\(w, id, target\)/);
  assert.match(menu, /case kNewProfile: ShowNewProfileForSpace\(w, id\)/);
});

test('the theme editor opens from a card without moving the window and keeps its anchor when the page is built again', () => {
  const editor = read('space_theme_editor.cc');
  assert.match(read('space_theme_editor.h'), /bool show_space = true\)/);
  assert.match(editor, /if \(show_space && CanUseSpaces\(window\) && ActiveSpace\(window\) != space_id\) SwitchSpace/);
  assert.match(editor, /fixed_anchor/, 'the bubble points at where the button was, not at the view the page may replace');
  assert.match(editor, /set_parent_window\(anchor_widget->GetNativeView\(\)\)/, 'in the window of the anchor, which may not be the editor\'s window');
  assert.match(editor, /anchor->GetWidget\(\)->GetTopLevelWidget\(\)/, 'kept inside the anchor\'s window');
});

test('the cards paint with their Space\'s look and follow its preview', () => {
  assert.match(board, /const auto tokens=SpaceThemeTokens\(profile,id\)/);
  assert.doesNotMatch(board, /CurrentThemeTokens\(profile\)/);
  const apply = read('theme_apply.cc');
  assert.match(apply, /PreviewLooks\(\)\.Begin\(profile->GetPath\(\), space_id, owner, look\);\n  \/\/[^\n]*\n  RefreshAllLibrarySpaces\(\);/, 'a preview refreshes the cards');
  assert.match(apply, /if \(!PreviewLooks\(\)\.End\(profile_path, space_id, owner\)\) return;\n  RefreshAllLibrarySpaces\(\);/, 'its end too');
  assert.match(apply, /RefreshAllLibrarySpaces\(\);\n\}/, 'and a change of the shown tokens');
  assert.match(views, /void RefreshAllLibrarySpaces\(\)/);
  assert.match(views, /if\(tokens!=slot\.card->tokens\(\)\) slot\.card->SetTokens\(tokens\)/, 'only the card whose look changed is painted again, not the whole page');
  assert.match(views, /void SpaceCard::SetTokens\(/);
  const looks = views.slice(views.indexOf('void LooksMayHaveChanged'), views.indexOf('// A control a rebuilt page gives the keyboard back to'));
  assert.doesNotMatch(looks, /Queue\(\)/, 'a preview step does not build the page again');
  assert.match(rowList, /base::LRUCache<std::string, gfx::ImageSkia>/, 'page icons found once are kept across rebuilds, the least recently used going first');
});

test('the list is the Space\'s outline as the sidebar draws it, with folders shut until a click opens them in the card', () => {
  assert.match(board, /CardRows\(profile,target,id\)/);
  assert.match(views.slice(views.indexOf('std::vector<SpaceOutlineRow> CardRows(')), /SpaceOutline\(profile,target,space\)/, 'the card\'s rows start with the Space\'s outline');
  assert.match(views, /card->SetRows\(std::move\(outline\),page->open_folders\(\)\)/, 'every folder starts shut (unless opened on the page this one replaces)');
  assert.match(views, /std::set<std::string> open_folders;/, 'the open folders are kept in the page\'s state');
  assert.match(views, /SpacesBoard\(browser,kept\?&\*kept:nullptr\)/, 'and carried over a rebuild');
  const activate = views.slice(views.indexOf('void ActivateCardRow('), views.indexOf('SpaceCard* BuildSpaceCard('));
  const folderCase = activate.slice(activate.indexOf('case SpaceOutlineRow::Kind::kFolder:'), activate.indexOf('case SpaceOutlineRow::Kind::kPin:'));
  assert.ok(folderCase.length > 0, 'the folder case of a click is missing');
  assert.match(folderCase, /page->ToggleFolder\(card,row\.id\)/, 'a folder row toggles in the card');
  assert.doesNotMatch(folderCase, /ExpandSidebarFolderPath|SwitchSpace|prefs/, 'it does not touch the sidebar\'s own state or the window\'s Space');
  assert.doesNotMatch(views.slice(views.indexOf('void ToggleFolder'), views.indexOf('void LooksMayHaveChanged')), /SetDict\(|SetBoolean|SetString/, 'the open folders are never saved to prefs');
  const outline = read('folder_views.cc');
  assert.match(outline, /OrderOutlineList\(identities, placements, \/\*unplaced_first=\*\/list\.empty\(\)\)/, 'the outline uses the sidebar\'s ordering');
  assert.match(outline, /SortedOutlineFor\(\*own, outline, row_tabs, list_folders, source\.children, source\.pins\)/, 'and its sort rules');
  // A folder's contents are listed with the folder's id copied: a reference into the growing list dangled and put every row after the first at the top level.
  assert.match(outline, /void AppendOutlineList\(const OutlineSource& source, const std::string list, size_t depth/);
  assert.doesNotMatch(outline, /AppendOutlineList\(source, out\.back\(\)/);
  assert.match(read('workspace_commands.h'), /std::vector<SpaceOutlineRow> SpaceOutline\(Profile\* profile, BrowserWindowInterface\* window, const std::string& space_id\);/);
});

test('a pin row has the sidebar\'s own button; a row is styled by the sidebar\'s metrics', () => {
  assert.match(rowList, /PressPinRowButton\(row\(\)\.tab\.get\(\), event, button_\)/);
  assert.match(rowList, /PinRowButtonDrawn\(button_, \/\*activated=\*\/false, hot, \/\*collapsed=\*\/false\)/);
  assert.match(rowList, /gfx::Size\(0, list_->RowHeight\(\)\)/);
  assert.match(rowList, /BuildRowGeometry\(heights, row_gap_\)/, 'the list is as tall as the rows are, by the sidebar\'s metrics (the divider has its own height)');
  assert.match(rowList, /heights\.push_back\(rows_\[index\]\.kind == SpaceOutlineRow::Kind::kDivider \|\| rows_\[index\]\.kind == SpaceOutlineRow::Kind::kSnoozeHeader \? kDividerHeight : row_height_\)/);
  assert.match(rowList, /row_height_ = SidebarRowHeight\(\);/);
  assert.match(rowList, /SplitRowHoverAlpha\(tokens\.increase_contrast\)/);
});

test('a drag uses the sidebar\'s drop rules and the page\'s press pattern', () => {
  assert.match(views, /ResolveRowDrop\(rows,point,area\)/);
  assert.match(views, /RowDropPlace\(rows,drop\)/);
  assert.match(views, /IsWithinFolder\(parents,out\.list,dragged\.id\)/);
  assert.match(views, /if\(draggable\) page->Press\(\); else page->EndPress\(\);/);
  assert.match(views, /FinishRow\(\/\*drop=\*\/false\);\n  pressed_=spent_=false;/, 'a press that ends calls a row drag off');
  assert.match(views, /key_code\(\)!=ui::VKEY_ESCAPE/);
  assert.match(views, /BoardListScrollStep\(box\.y\(\),box\.bottom\(\),point\.y\(\)\)/, 'a card\'s list scrolls near its edges');
  assert.match(views, /SpaceDragScrollStep\(board,point\.x\(\)\)/, 'and the board sideways');
  // The page is not built under the press: the existing guard covers rows too.
  assert.match(views, /if\(pressed_\) \{rebuild_owed_=true;return;\}/);
  // The moves are the operations of the app, not copies of them.
  for (const name of ['PlaceSpaceRow', 'MovePinToSpaceAt', 'MoveFolderToSpaceAt', 'MoveRowToOtherProfile']) assert.match(views, new RegExp(`${name}\\(`));
});

test('the moves: same Space as the sidebar does it, folders under new ids, another Profile made again and removed only once everything arrived, with no Archive record', () => {
  const menu = read('space_menu.cc');
  const folders = read('folder_views.cc');
  assert.match(folders, /bool PlaceRowInSpace\(BrowserWindowInterface\* browser, const std::string& active,/);
  assert.match(folders, /PlaceRowInSpace\(browser, active, tab, folder, from_list, target\.place\);/, 'the sidebar\'s own drop goes through the same function');
  const mover = menu.slice(menu.indexOf('std::u16string MoveFolderToSpaceAt('), menu.indexOf('std::u16string MoveRowToOtherProfile('));
  assert.match(mover, /CopyFolderSubtree\(stored, folder, to_space, list, NewFolderId\)/);
  assert.match(mover, /PendingAsPins\(profile, contents->pending_pins\)/, 'imported pins not made yet are made first');
  assert.match(mover, /now\.added_ms = before_fields\.added_ms;\n\s*ApplyPinFields\(page, now\);/, 'a pin keeps when it joined its folder');
  assert.match(mover, /MayRemoveSourceSpace\(not_moved\)/, 'the old folders go only when every pin moved');
  assert.ok(mover.indexOf('MayRemoveSourceSpace') < mover.indexOf('DeleteSidebarFolder(folders, registry, folder)'));
  const across = menu.slice(menu.indexOf('std::u16string MoveRowToOtherProfile('), menu.indexOf('void MoveSpaceToProfile('));
  assert.match(across, /AddUnloadedSpaceTabs\(to, specs, to_space\)/);
  assert.match(across, /FlushSession\(target, base::BindOnce\(&AfterRowSessionWritten, move\)\)/, 'the other Profile\'s session is written before anything leaves');
  assert.match(across, /RefuseMoveForCrashAnswer\(WaitsForCrashAnswer\(target\), HasNormalWindow\(target\)\)/);
  assert.match(across, /IsProfileBeingDeleted\(target->GetPath\(\)\)/);
  assert.match(across, /SpaceMovesNow\(/);
  assert.match(across, /SnapshotsInRow\(source, is_folder, folder, tab\.get\(\)\)/, 'a saved page does not go');
  assert.match(across, /PageMayAskBeforeLeaving\(weak\.get\(\)\)/, 'a page that may ask before it closes is refused up front');
  assert.match(read('residency.cc'), /facts\.beforeunload = PageMayAskBeforeLeaving\(contents\)/, 'by the residency rule, not by every unload handler');
  assert.match(across, /move->notes = std::move\(notes\)/, 'a take-back says why over the window the person is in');
  const after = menu.slice(menu.indexOf('void AfterRowSessionWritten('), menu.indexOf('std::u16string MoveRowToOtherProfile('));
  assert.ok(after.indexOf('Not every page arrived') < after.indexOf('CloseTabs(move->closing)'), 'nothing leaves before everything arrived');
  assert.ok(after.indexOf('KeepSpaceTabInFront') < after.indexOf('CloseTabs(move->closing)'), 'the window keeps a tab before the pins close');
  assert.match(after, /TakeBackRowCopies\(\*move\)/);
  assert.doesNotMatch(across, /CLOSE_CREATE_HISTORICAL_TAB|CloseTabsIntoArchive/, 'a moved page is not archived as if closed');
  assert.match(across, /A folder with a split view can't move to another Profile yet/);
  const pin = folders.slice(folders.indexOf('std::u16string MovePinToSpaceAt('));
  assert.match(pin, /SetTabSpace\(tab->GetContents\(\), to_space\)/, 'a pin is moved as Move to Space moves it');
  assert.match(pin, /KeepSpaceTabInFront\(browser, \{active\}\)/, 'the window keeps a tab of the Space it shows');
  assert.doesNotMatch(pin, /SwitchSpace/, 'the window is not moved to the other Space');
});

test('the policy header is built into the smoke and has provenance', () => {
  assert.match(read('BUILD.gn'), /"spaces_board_policy\.h"/);
  assert.match(read('PROVENANCE.json'), /"spaces_board_policy\.h"/);
  assert.match(read('sidebar_policy_smoke.cc'), /SPACES_BOARD_PASS/);
  assert.match(read('sidebar_policy_smoke.cc'), /^  SpacesBoardRows\(\);$/m);
});

test('a move never closes the window it leaves, and New Profile… moves the Space or says it did not', () => {
  const folders = read('folder_views.cc');
  // A programmatic close of a window's last pages closes the window (WindowNeedsBlankTab); a person's close keeps it with a blank tab.
  assert.match(folders, /EnsureSpaceSurvivor\(browser, left, also_in_space \? TabCloseKind::kUser : TabCloseKind::kProgrammatic\)/);
  assert.match(read('space_menu.cc'), /KeepSpaceTabInFront\(browser, leaving, \/\*also_in_space=\*\/true\)/);
  const menu = read('space_menu.cc');
  assert.match(menu, /MoveIntoNewProfile\(window, id, profile->GetPath\(\), \/\*retried=\*\/false\)/);
  assert.match(menu, /The new Profile was made, but the Space could not be moved into it/);
});
