// Copyright 2026 Crescent Authors. MIT License.
// Source guards for renaming a tab in its sidebar row (owner request 2026-12-25) and for Shift+Cmd+C copying the page you see. The rules are in
// row_rename_policy.h and link_copy.h and are checked natively by sidebar_policy_smoke (ROW_RENAME_PASS) and link_copy_smoke (COPY_ADDRESS_PASS);
// the browser cannot be built on every machine that runs these tests.
import assert from 'node:assert/strict';
import {readFileSync, readdirSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = path => readFileSync(resolve(root, path), 'utf8').replace(/\r\n/g, '\n');
const crescent = name => read(`chromium/crescent/${name}`);
const rename = crescent('row_rename.cc');
const folders = crescent('folder_views.cc');
const tabs6 = read('chromium/patches/0006-sidebar-and-window-views.patch');
const patch4 = read('chromium/patches/0004-pinned-stash-lifecycle.patch');

test('the policy limits agree with SetPinName', () => {
  assert.match(crescent('row_rename_policy.h'), /kMaxRowName = 256/);
  assert.match(crescent('pin_state.h'), /if \(value\.size\(\) > 256\) return false;/);
});

test('the field saves with Return, drops with Escape, and keeps every key', () => {
assert.match(rename, /const bool save = event\.key_code\(\) == ui::VKEY_RETURN \|\| event\.key_code\(\) == ui::VKEY_TAB;\n\s*if \(!save && event\.key_code\(\) != ui::VKEY_ESCAPE\) return false;\n\s*EndKey::Get\(\)\.Remember\(event\.key_code\(\), sender->GetWidget\(\)\);\n\s*Finish\(save, \/\*focus_page=\*\/true\);/, 'Return and Tab save, Escape does not');
  assert.match(rename, /event\.key_code\(\) == ui::VKEY_TAB \|\|/, 'Tab moves no focus');
const host = rename.slice(rename.indexOf('class RenameHost : public views::View'), rename.indexOf('BEGIN_METADATA(RenameHost)'));
  // An OnKeyPressed that returns true (as here until 2026-12-27) uses up the letter before it is put into the field: nothing could be typed.
  assert.match(host, /void OnKeyEvent\(ui::KeyEvent\* event\) override \{\n#if BUILDFLAG\(IS_MAC\)\n\s*if \(event->is_char\(\)\) field_->InsertChar\(\*event\);\n#endif\n\s*event->SetHandled\(\);/, 'a key the field does not use stops at its parent, a letter goes in');
  assert.doesNotMatch(host, /OnKeyPressed\(const|StopPropagation\(\);/);
  assert.match(rename, /field->GetViewAccessibility\(\)\.SetName\(tab \? u"Tab name" : u"Folder name"\)/);
});

test('the name is saved as the dialog saves it, on the tab held by a weak pointer', () => {
  assert.match(rename, /base::WeakPtr<tabs::TabInterface> tab_;/);
  assert.match(rename, /SetPinName\(tab, result\.name\)/);
  assert.match(rename, /NotifyTabUIChanged\(tab, TabChangeType::kAll\)/);
  assert.match(rename, /RowRenameFor\(typed, initial_, PinName\(tab->GetContents\(\)\)\)/, 'unchanged text changes nothing');
});

test('a row that is made again takes the field back, and a lost row saves the text', () => {
  assert.match(rename, /void RowGone\(RenameRow\* row, bool view_stays\)/);
  assert.match(rename, /draft_ = field->GetText\(\);\n\s*selection_ = field->GetSelectedRange\(\);/);
  assert.match(rename, /orphan_timer_\.Start/);
  assert.match(rename, /for \(RenameRow\* row : Rows\(\)\) \{\n\s*if \(!IsOf\(row\)\) continue;\n\s*if \(IsUsable\(row\)\) \{\n\s*if \(Attach\(row\)\) return;/);
});

test('a press anywhere but on the field saves, whatever takes the focus; the window going to the background does not end the field', () => {
  assert.match(rename, /if \(!field->GetWidget\(\)->IsActive\(\) \|\| field->HasFocus\(\)\) return;/);
  assert.match(rename, /CreateWindowMonitor\([\s\S]*CreateApplicationMonitor\(/);
  const press = rename.slice(rename.indexOf('void PressedHere('), rename.indexOf('void DropPressWatch()'));
  assert.match(press, /GetEventHandlerForPoint\(press\.where\);\n[^\n]*\n\s*if \(host->Contains\(pressed\)\) return;/, 'what the press goes to, not whose bounds it is in');
  assert.match(press, /if \(opening_clicks_ && row_ && row_->RenameView\(\)->Contains\(pressed\)\) return;/, 'a triple click on the row does not close it');
  assert.equal((press.match(/RowsHeldForClick::Begin\([^\n]*\n\s*Finish\(/g) || []).length, 2, 'the rows are held before the name is saved, for a press here and in another window');
  assert.match(rename, /ForEachCurrentBrowserWindowInterfaceOrderedByActivation\([\s\S]{0,120}HoldFolderRows\(browser\)/);
  const blurred = rename.slice(rename.indexOf('void CheckBlurred() {'), rename.indexOf('// Saves `typed` as the tab'));
  assert.match(blurred, /IsViewClass<views::WebView>\(focused\)\) \{[\s\S]*PostDelayedTask\([\s\S]*CheckBlurred[\s\S]*kTakeBackPause\);\n\s*return;[\s\S]*field->RequestFocus\(\);\n\s*return;\n\s*\}\n\s*Finish/, 'a page that takes the focus ends nothing, however often');
});

test('the keyboard goes to the page without bringing its window to the front, and not the rest of the key that ended the rename', () => {
  const give = rename.slice(rename.indexOf('void GiveKeyboardToPage('), rename.indexOf('ui::KeyboardCode& EndKey()'));
  assert.match(give, /if \(view->GetWidget\(\)->IsActive\(\)\) \{[\s\S]*page->Focus\(\);\n\s*\} else \{\n\s*view->GetFocusManager\(\)->SetStoredFocusView\(view->GetActiveContentsWebView\(\)\);/);
  assert.equal((rename.match(/->Focus\(\);/g) || []).length, 1, 'no other way to a page');
  assert.match(rename, /void OnWidgetActivationChanged\(views::Widget\*, bool active\) override \{[\s\S]{0,200}if \(active\) Blurred\(\);/);
  assert.match(tabs6, /\+  if \(crescent::EndedRename\(\n\+\s*event\.windows_key_code,[\s\S]{0,300}\+    return content::KeyboardEventProcessingResult::HANDLED;/);
});

test('a double click zooms the window only when both presses were on its title bar', () => {
  const patch7 = read('chromium/patches/0007-macos-shell-integration.patch');
  assert.match(patch7, /hitTest:event\.locationInWindow\] != nil \|\|\n\+\s*\(goesOn &&\n\+\s*\(g_crescent_press_taken \|\| g_crescent_press_window != self\)\);\n\+\s*g_crescent_press_window = self;/);
  assert.match(patch7, /\+    if \(hitCustomDraggableArea && !crescentTaken\) \{/);
  assert.doesNotMatch(patch7, /\+.*eventNumber/, 'a press and its release need not have one number');
  assert.match(tabs6, /StillToGrow\(\n\+\s*tab_strip_view\(\)->GetUnpinnedTabsContainer\(\)\)\);\n\+\s*if \(rows\.Contains\(point\)\) \{\n\+\s*return false;/);
});

test('the test with real key presses and clicks is kept', () => {
  const events = read('tools/mac-test-real-events.m'), qa = read('tools/chromium-rename-real-keys-qa.mjs');
  assert.match(events, /\[NSApp postEvent:\[NSEvent keyEventWithType:/);
  assert.match(events, /clickCount:\[e\[@"clicks"\] integerValue\]/);
  for (const group of ['type', 'end', 'rows', 'keys', 'folders', 'windows', 'pointer', 'look', 'commands', 'zoom']) assert.ok(qa.includes(`groups.has('${group}')`), group);
});

test('a pin row of a folder renames on the second click, not in a split view, not while dragging', () => {
  assert.match(folders, /class FolderPinButton : public views::LabelButton, public views::ContextMenuController,\n\s*public views::ViewTargeterDelegate, public RenameRow/);
  assert.match(folders, /if \(in_split_row_ \|\| one_icon_ \|\| !tab_ \|\| !window_ \|\| tab_->IsSplit\(\)/);
  assert.match(folders, /const bool second = IsSecondPressOnRow\(this, press\.click_count\);\n\s*rename_press_ = second && PressStartsRename\(press\);/);
  assert.match(rename, /row->RenameTab\(\) : nullptr;\n\s*if \(click_count == 2\) return tab && first->get\(\) == tab;/, 'a row that cannot be renamed, or another pin than the first click hit, starts nothing');
  const release = folders.slice(folders.indexOf('void OnMouseReleased(const ui::MouseEvent& event) override {\n    if (ClosesRow(event))'));
  assert.ok(release.indexOf('drag_.Released()') < release.indexOf('RequestRowRename(this)'), 'a drag returns before the rename');
  assert.match(folders, /if \(!rename_prefix_\) SetText\(label\);/, 'a title change keeps the field clear');
});

test('a Today tab and a pin on its own (TabView) rename the same way', () => {
  assert.match(tabs6, /class TabView::CrescentRenameRow : public crescent::RenameRow/);
  assert.match(tabs6, /tab_view_->IsCrescentFavorite\(\) \|\| tab_view_->split_/);
  assert.match(tabs6, /title_->SetText\(crescent_rename_prefix_ \? \*crescent_rename_prefix_ : title\)/);
  assert.match(tabs6, /crescent::RequestRowRename\(crescent_rename_row_\.get\(\)\)/);
  assert.match(tabs6, /"\/\/crescent\/row_rename\.cc" \]/);
});

test('Rename Tab… in a menu uses the row when it is shown, else the dialog', () => {
  assert.match(patch4, /if \(!crescent::BeginRowRenameInFront\(tab\.get\(\)\)\)\n\+\s*ShowCrescentPinFieldDialog\(tab\.get\(\), CrescentPinField::kName\)/);
});

test('every new file is listed', () => {
  const provenance = JSON.parse(crescent('PROVENANCE.json')).files;
  for (const name of ['row_rename.cc', 'row_rename.h', 'row_rename_policy.h']) assert.ok(provenance[name], name);
  const build = crescent('BUILD.gn');
  assert.match(build, /public = \[ "row_rename\.h", "row_rename_policy\.h"/);
  assert.match(build, /"row_rename_policy\.h", "space_title_row_policy\.h"/);
});

test('Copy URL runs on every page: no fallback key and no committed-equals-visible condition', () => {
  for (const file of ['native/core/config/command_registry_table.h', 'native/core/config/command_registry.cc', 'chromium/crescent/default_keys.cc', 'chromium/crescent/settings_shortcuts.cc'])
    assert.doesNotMatch(read(file), /FALLBACK_KEY|MacFallbackKey/, file);
  const enabled = patch4.slice(patch4.indexOf('+  if (crescent::IsCopyLinkCommand(id)) {'), patch4.indexOf('+  if (id == crescent::kClearTodayCommand) {'));
  assert.ok(enabled.length > 40 && !/GetVisibleURL|GetLastCommittedURL/.test(enabled));
  const keys = crescent('keyboard_parity.cc');
  assert.match(keys, /ShownAddress\(contents->GetVisibleURL\(\), contents->GetLastCommittedURL\(\)\)/);
  assert.match(keys, /This page has no link to copy/);
  for (const file of readdirSync(resolve(root, 'chromium/crescent')).filter(name => /^(page_bar|command_bar)\.cc$/.test(name)))
    assert.doesNotMatch(crescent(file), /GetLastCommittedURL\(\) == url/, file);
});

test('review fixes: a typed name is saved before a command, a window close or a split', () => {
  assert.match(rename, /void CommitRowRename\(\) \{\n\s*if \(Session\* session = CurrentSession\(\)\.get\(\)\) session->Finish\(\/\*save=\*\/true/);
  // Escape is the browser's command to stop a page that loads: it cancelled only when none did (until 2026-12-30), and saved what it should drop.
  assert.match(rename, /case IDC_CLOSE_FIND_OR_STOP:\n\s*return session->Escaped\(\);/);
  assert.match(rename, /bool Escaped\(\) \{[\s\S]{0,260}Finish\(\/\*save=\*\/false/);
  for (const edit of ['IDC_CUT', 'IDC_COPY', 'IDC_PASTE']) assert.match(rename, new RegExp('case ' + edit + ':'), edit + ' runs in the field itself');
  assert.match(patch4, /DCHECK\(IsCommandEnabled\(id\)\)[^\n]*\n[^\n]*\n\+  \/\/ Crescent: a name being typed[\s\S]{0,340}if \(crescent::CommitRowRenameForCommand\(id\)\) return true;\n\+  \/\/ Crescent window commands/, 'before Split Right, Close Tab, Clear Today, Quit');
  assert.match(tabs6, /void BrowserView::Close\(\) \{\n\+  \/\/ Crescent:[^\n]*\n\+  crescent::CommitRowRename\(\);/, 'quitting and commands close through Close()');
  assert.match(patch4, /application_lifetime_desktop\.cc[\s\S]*void CloseAllBrowsers\(\) \{\n\+  \/\/ Crescent: quitting[^\n]*\n\+  \/\/[^\n]*\n\+  crescent::CommitRowRename\(\);/, 'quitting');
  assert.match(tabs6, /OnWindowCloseRequested\(\) \{\n\+  \/\/ Crescent: a name being typed[^\n]*\n\+  crescent::CommitRowRename\(\);/);
});

test('review fixes: the saved name is flushed to the pin sync at once', () => {
  assert.match(rename, /RefreshSpaces\(browser, \/\*follow_active=\*\/false\);[^}]*FlushPinSync\(\);/);
});

test('review fixes: the field leaves its session cleanly and a new row takes it at once', () => {
  assert.equal((rename.match(/set_controller\(nullptr\)/g) || []).length, 3, 'ForgetField, RemoveField, Orphan');
  const orphan = rename.slice(rename.indexOf('void Orphan() {'), rename.indexOf('void NoRow()'));
  assert.match(orphan, /row->RenameView\(\) != going && IsOf\(row\) && IsUsable\(row\) && Attach\(row\)\) return;[\s\S]*orphan_timer_\.Start/);
});

test('review fixes: a dragged press is no rename, also on capture loss', () => {
  assert.match(tabs6, /crescent_rename_press_ && views::View::ExceededDragThreshold\(event\.location\(\) - crescent_rename_press_point_\)\) \{\n\+    crescent_rename_press_ = false;/);
  assert.match(tabs6, /void TabView::OnMouseCaptureLost\(\) \{\n\+  crescent_rename_press_ = false;/);
});

test('review fixes: every copy surface uses the one rule', () => {
  const peek = crescent('peek.cc');
  assert.match(peek, /source != browser->GetTabStripModel\(\)->GetActiveTab\(\)\) return nullptr;/, 'only the active tab\'s own Peek');
  const bar = crescent('command_bar.cc');
  assert.match(bar, /GURL ShownPageURL\(tabs::TabInterface\* tab\)[\s\S]*ShownAddress\(contents->GetVisibleURL\(\), contents->GetLastCommittedURL\(\)\)/);
  assert.match(bar, /const GURL url = ShownPageURL\(targets_\.target\.get\(\)\);/);
  assert.match(bar, /input_\.set_current_url\(ShownPageURL\(/);
  const panel = crescent('page_bar_panel.cc');
  assert.match(panel, /const GURL url = CopyableAddress\(page\);/);
  assert.match(panel, /link->SetEnabled\(!url\.is_empty\(\)\);/);
  assert.match(patch4, /links\.push_back\(crescent::CopyableTabAddress\(tab\)\);/);
  assert.match(crescent('keyboard_parity.cc'), /GURL CopyableTabAddress\(tabs::TabInterface\* tab\)[\s\S]*IsStashed\(contents\)[\s\S]*SavedURL\(contents\)/);
});

test('an empty page (chrome://crescent-start/, with or without ?blank) is never copied', () => {
  // The host decides, so no spelling of the query can get past it; sidebar_policy_smoke checks both addresses against IsNewTabPageURL.
  assert.match(crescent('start_page_urls.h'), /kStartPageHost\[\] = "crescent-start";[\s\S]*kStartPageBlankURL\[\] = "chrome:\/\/crescent-start\/\?blank";/);
  assert.match(crescent('start_page.h'), /bool IsNewTabPageURL\(const GURL& url\) \{[^}]*host == "newtab" \|\| host == "new-tab-page"[^}]*host == kStartPageHost;\n\}/);
  assert.match(crescent('link_copy.h'), /bool HasCopyableAddress\(const GURL& shown\) \{[^}]*!shown\.IsAboutBlank\(\)/);
  const keys = crescent('keyboard_parity.cc');
  assert.match(keys, /if \(IsNewTabPageURL\(shown\) \|\| !HasCopyableAddress\(shown\)\) return GURL\(\);\n\s*return CleanCopyURL\(shown\);/, 'an open page');
  assert.match(keys, /return IsNewTabPageURL\(saved\) \|\| !HasCopyableAddress\(saved\) \? GURL\(\) : CleanCopyURL\(saved\);/, 'a pin that is not loaded');
  assert.match(keys, /const GURL address = CopyableAddress\(contents\);\n\s*if \(address\.is_empty\(\)\) return std::string\(\);/, 'the key, Markdown, the page bar and Copy Split Links');
  // Chromium's own Copy link (More > Cast, save, and share) asks the same rule before it touches the clipboard.
  const copy = /^ void CopyURL\(BrowserWindowInterface\* browser,\n[\s\S]*?(?=^ #if)/m.exec(patch4)[0];
  assert.match(copy, /\+  const GURL address = crescent::CopyableAddress\(web_contents\);\n\+  if \(address\.is_empty\(\)\) \{\n\+    crescent::ShowNoLinkToast\(browser\);\n\+    return;\n\+  \}\n   ui::ScopedClipboardWriter scw/);
  assert.match(copy, /\+  scw\.WriteText\(base::UTF8ToUTF16\(address\.spec\(\)\)\);/);
  assert.doesNotMatch(copy, /^[+ ].*GetVisibleURL/m);
});

test('the field follows the row\'s title colours (a row that turns active after the first click)', () => {
  assert.match(rename, /void RefreshInk\(\) \{[\s\S]*TextColorId\(\)[\s\S]*const SkColor ink = row_->RenameTitle\(\)\.ink;[\s\S]*host->SetInk\(ink_\)/);
  assert.match(rename, /ink_timer_\.Start\(/);
  assert.match(rename, /void Layout\(\) \{\n\s*RefreshInk\(\);/);
});

test('a folder pin on a fill (selected, in front, or just pressed) has the colours of a tab\'s own row there', () => {
  const show = folders.slice(folders.indexOf('  void ShowMark(int mark)'), folders.indexOf('  // The press shows the row as the page in front'));
  assert.match(show, /SetEnabledTextColors\([\s\S]*Ink\(\)[\s\S]*SetTextColor\(STATE_DISABLED,[\s\S]*UpdateImage\(\);[\s\S]*row_icon_stale_ = true;\n\s*UpdateRowButton\(\);/);
  assert.match(show, /Ink\(\) const \{ return shown_mark_ == 0 \? kColorTabForegroundInactiveFrameActive : kColorTabForegroundActiveFrameActive; \}/);
  assert.match(show, /GetDefaultFaviconModel\(kColorTabBackgroundActiveFrameActive\)/, 'the globe is the tab\'s');
  assert.match(folders, /press_marked_ = true;\n\s*ShowMark\(2\);/);
  assert.match(folders, /SetPinRowButtonIcon\(row_button_\.get\(\), kind, colors \? colors->GetColor\(Ink\(\)\)/);
});

test('nothing at startup reads a saved folder without looking at it first', () => {
  const live = crescent('live_folders.cc');
  const startup = live.slice(live.indexOf('void RefreshLiveFolders('));
  assert.equal((startup.match(/SidebarFolderRecord\(value\)/g) || []).length, 2);
  assert.doesNotMatch(startup, /value\.GetDict\(\)/);
});

test('a new folder is named in its row: made first as "New Folder", an empty name is never written', () => {
  assert.match(crescent('row_rename_policy.h'), /kNewFolderName\[\] = u"New Folder"/);
  const finish = rename.slice(rename.indexOf('void Finish(bool save, bool focus_page) {'), rename.indexOf('// views::TextfieldController:'));
  assert.match(finish, /if \(profile_ && save\)\n\s*if \(const std::u16string name = CleanRowName\(typed\); !name\.empty\(\)\) NameSidebarFolder\(profile_\.get\(\), folder_, name\);/);
  assert.match(rename, /field->SetGhost\(kNewFolderName\)/, 'the name it has, in grey, while the field is empty');
  assert.match(folders, /MakeSidebarFolder\(profile, space, kNewFolderName, below\)[^\n]*\n[^\n]*NameFolderOnCard|BeginFolderNaming\(profile, id,/);
  const make = folders.slice(folders.indexOf('void MakeFolderAndName('), folders.indexOf('// A pin\'s row text'));
  assert.ok(make.indexOf('SpacesPageHasCard(profile, space)') < make.indexOf('ShowCreateFolderDialog('), 'the dialog is for a place with no row');
  assert.match(folders, /class FolderPreviewTitle : public views::LabelButton, public views::ContextMenuController, public RenameRow/);
  assert.match(crescent('sidebar_row_list.h'), /class SidebarRowView : public views::View, public views::ContextMenuController, public RenameRow/, 'the rows of the cards are named like the sidebar\'s');
});

test('"New Folder Below" is next to "Pin Current Page Below", for a pinned row, and puts the folder at its level', () => {
  assert.match(patch4, /AddItem\(kPinPageBelowCommand, u"Pin Current Page Below"\);\n\+  \}\n(?:\+[^\n]*\n)*\+\s*crescent::CanMakeFolderBelow\(context_tab_ptr\)\) \{\n\+\s*AddItem\(kNewFolderBelowCommand, u"New Folder Below"\);/);
  assert.match(patch4, /crescent::MakeFolderBelow\(tab\.get\(\)\)/);
  assert.match(folders, /MoveInOrder\(rows, \{\*id, true\}, PlaceBelow\(rows, list, row\)\)/);
});
