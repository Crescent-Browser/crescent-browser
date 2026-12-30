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
// Top to bottom: the sidebar's column (the Favorites, the title, the list), then the footer with what only the page has.
const column = board.slice(board.indexOf('auto* card_layout=card->SetLayoutManager'), board.indexOf('auto* footer=card->AddChildView'));
const footer = board.slice(board.indexOf('auto* footer=card->AddChildView'), board.indexOf('page->AddCard(card,slot'));
const header = column + footer;

test('a card is the sidebar\'s column: the Favorites, the Space\'s title, the list; the drag handle, the Profile chip, the theme button and the menu are in the footer', () => {
  assert.ok(column.length > 0 && footer.length > 0, 'the card\'s column or its footer is missing');
  const at = name => { const found = column.indexOf(name); assert.ok(found >= 0, name); return found; };
  assert.ok(at('CardFavorites>(tokens') < at('CardTitleRow>(') && at('CardTitleRow>(') < at('SidebarRowList>(tokens'), 'in the sidebar\'s order');
  assert.doesNotMatch(column, /SpaceProfileChip|kBrushFilledIcon|SpaceCardHandle/, 'nothing of the page\'s own among them');
  assert.ok(footer.indexOf('SpaceCardHandle') < footer.indexOf('SpaceProfileChip>'), 'the handle at the footer\'s start, then the chip');
  // The title is drawn with the sizes of the sidebar's own row.
  for (const name of ['kSpaceTitleTop', 'kSpaceTitleGap', 'kSpaceTitleIconDelta', 'kSpaceTitleNameDelta', 'kSpaceTitleHighlightTop']) {
    assert.ok(views.includes(name), `the card's title uses ${name}`);
    assert.ok(read('space_menu.cc').includes(name), `the sidebar's title uses ${name}`);
  }
});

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

// Welcome's "Sidebar appearance": a popover over the left half of the window, with one header row (the placement and the header's fit are theme_popover_policy.h's, checked by
// theme_popover_smoke, which tools/check-policy-smokes.sh builds without Chromium; these read the browser source that cannot be built here).
test('Welcome\'s Sidebar appearance is a popover that the policy header places over the left half, not a sheet over the whole window', () => {
  const editor = read('space_theme_editor.cc');
  const show = editor.slice(editor.indexOf('void ShowProfileThemeEditor('), editor.indexOf('void ShowProfileColourPopover('));
  assert.doesNotMatch(show, /CreateBrowserModalDialogViews|ModalType|DialogDelegate>|SetButtonLabel/, 'no window-modal sheet and no dialog footer');
  assert.match(show, /std::make_unique<ThemePopover>\(anchor\)/);
  assert.match(show, /views::Widget::GetWidgetForNativeWindow\(parent\)/, 'the window it was opened from, whatever the tab');
  assert.match(show, /if \(!anchor \|\| !profile \|\| !ThemePrefsWritable\(profile->GetPrefs\(\)\)\) \{\s*if \(on_closed\) std::move\(on_closed\)\.Run\(\);\s*return;/, 'Welcome is told at once when there is nothing to open');
  assert.match(show, /theme_popover::BodyMax\(work_area\.height\(\)\)/);
  assert.match(show, /editor->FitHeader\(frame\.width\(\)\)/);
  assert.match(show, /if \(closing\) closing->Flush\(\);\s*if \(closed\) std::move\(closed\)\.Run\(\)/, 'closing by any way saves the look, then Welcome reads it again');
  // Only Welcome's call changed: the caller is as it was.
  assert.match(read('onboarding_ui.cc'), /ShowProfileThemeEditor\(profile\(\), web_ui\(\)->GetWebContents\(\)->GetTopLevelNativeWindow\(\),\s*base::BindOnce\(&WelcomeHandler::GetState/);
  const popover = editor.slice(editor.indexOf('class ThemePopover'), editor.indexOf('// The editor in a bubble.'));
  assert.match(popover, /theme_popover::LeftHalfPlacement\(ToBox\(window\), ToBox\(work_area\), bounds\.width\(\), bounds\.height\(\)\)/);
  assert.match(popover, /anchor_widget\(\)->GetWindowBoundsInScreen\(\)/, 'the window it is over, so it follows the window');
  assert.match(popover, /display::Screen::Get\(\)->GetDisplayMatching\(window\)\.work_area\(\)/, 'inside the screen less the menu bar and the Dock');
  assert.match(popover, /SetButtons\(static_cast<int>\(ui::mojom::DialogButton::kNone\)\)/);
  assert.match(popover, /SetShowCloseButton\(false\)/, 'Done is the close button');
  assert.match(popover, /set_close_on_deactivate\(true\)/);
  assert.doesNotMatch(popover, /set_close_on_deactivate\(false\)/);
});

test('Sidebar appearance has one header row: title, the light / dark / system switch, Shuffle, Undo, Done; the rest scrolls under it', () => {
  const editor = read('space_theme_editor.cc');
  const header = editor.slice(editor.indexOf('  void BuildHeader() {'), editor.indexOf('  // A row came or went'));
  // In the order Tab and VoiceOver go.
  const order = [/kPopoverTitle/, /BuildModes\(\)/, /SpaceThemeEditorView::Shuffle/, /SpaceThemeEditorView::Undo/, /SpaceThemeEditorView::Done/];
  let at = 0;
  for (const part of order) {
    const found = header.slice(at).search(part);
    assert.ok(found >= 0, `${part} follows the previous part in the header`);
    at += found + 1;
  }
  assert.match(header, /GetViewAccessibility\(\)\.SetName\(u"Shuffle"\)/);
  assert.match(header, /GetViewAccessibility\(\)\.SetName\(u"Undo"\)/);
  assert.match(header, /shuffle_->SetTooltipText\(u"Suggest a new look"\)/);
  assert.match(header, /SetShortcutTooltip\(undo_/, 'Undo keeps its shortcut tooltip');
  assert.match(header, /SetPreferredSize\(gfx::Size\(theme_popover::kDoneButtonWidth, theme_popover::kDoneButtonHeight\)\)/);
  assert.match(editor, /widget->CloseWithReason\(views::Widget::ClosedReason::kAcceptButtonClicked\)/, 'Done closes the popover as a dialog\'s button would');
  // No row of its own for Shuffle and Undo, none for the switch, no Done footer: the popover's editor has none of them as rows.
  assert.match(editor, /if \(popover_\) \{\s*BuildHeader\(\);/);
  assert.match(editor, /std::make_unique<HintedScroll>\(SkColor\(tokens_\.panel\), SkColor\(tokens_\.panel_text\), popover_body\)/);
  assert.match(editor, /scroll_->ClipHeightTo\(rows_shown, rows_shown\)/, 'a fixed height, so the popover keeps its place as rows come and go');
  assert.match(editor, /if \(!popover_\) modes_ = field_box_->AddChildView\(BuildModes\(\)\)/, 'the switch is in the colour field\'s box only outside the popover');
  // The bubbles beside the sidebar keep their layout: Shuffle and Undo row first, the switch in the field's box.
  assert.match(editor, /OpenEditor[\s\S]*std::make_unique<SpaceThemeEditorView>\(window->GetProfile\(\), window, space\)/);
  // Too narrow for one row: the switch goes to the − / + row, never to a row of its own.
  assert.match(editor, /theme_popover::HeaderFits\(window_width, header_->GetPreferredSize\(\{\}\)\.width\(\)\)/);
  assert.match(editor, /steps_->AddChildViewAt\(header_->RemoveChildViewT\(modes_\.get\(\)\), 0\)/);
  // The Undo button keeps its enabled state and the title and Done follow the look's colours.
  assert.match(editor, /undo_->SetEnabled\(history_\.CanUndo\(\)\)/);
  assert.match(editor, /if \(popover_\) \{\s*StyleLabel\(title_, text\);\s*done_->SetEnabledTextColors\(text\)/);
});

// The scroll hint of that popover (scroll_hint_policy.h has the rules and theme_popover_smoke checks them without Chromium; these read the view that cannot be built here).
test('the popover shows a chevron and a fade while there is more below, and nothing otherwise, on the policy\'s rule', () => {
  const editor = read('space_theme_editor.cc');
  const hinted = editor.slice(editor.indexOf('class HintedScroll'), editor.indexOf('BEGIN_METADATA(HintedScroll)'));
  assert.ok(hinted.length > 1000, 'the view is there');
  // The rows go in the hinted scroll under the header, as the body.
  assert.match(editor, /scroll->SetBody\(std::move\(body\)\)/);
  // The rule is the policy's: how much there is, how much shows and how far down it is scrolled.
  assert.match(hinted, /scroll_hint::HintVisible\(static_cast<float>\(rows->height\(\)\), static_cast<float>\(scroll_->GetVisibleRect\(\)\.height\(\)\), scroll_->CurrentOffset\(\)\.y\(\)\)/);
  assert.match(hinted, /hint_visible_ = more;\s*fade_->SetVisible\(more\);\s*chevron_->SetVisible\(more\);/, 'both come and go with it');
  // It is worked out again when the rows are laid out again, when the view is, and when something scrolls them.
  assert.match(hinted, /void OnViewBoundsChanged\(views::View\*\) override \{ Update\(\); \}/);
  assert.match(hinted, /void Layout\(PassKey\) override \{[\s\S]*?Update\(\);\s*\}/);
  assert.match(hinted, /scrolled_ = scroll_->AddContentsScrolledCallback\(base::BindRepeating\(&HintedScroll::Scrolled/);
  assert.match(hinted, /offset_ = offset;\s*Update\(\);/);
  // The fade takes no events (the rows under it stay in reach), and VoiceOver skips it; the chevron is a button called "Show more" that takes no Tab stop of its own.
  const fade = editor.slice(editor.indexOf('class ScrollFade'), editor.indexOf('BEGIN_METADATA(ScrollFade)'));
  assert.match(fade, /SetCanProcessEventsWithinSubtree\(false\)/);
  assert.match(fade, /GetViewAccessibility\(\)\.SetIsIgnored\(true\)/);
  assert.match(fade, /SkColorSetA\(panel_, 0\)[\s\S]*SkColorSetA\(panel_, 0xFF\)/, 'the popover\'s own background, from nothing to opaque');
  const chevron = editor.slice(editor.indexOf('class ScrollChevron'), editor.indexOf('BEGIN_METADATA(ScrollChevron)'));
  assert.match(chevron, /GetViewAccessibility\(\)\.SetRole\(ax::mojom::Role::kButton\)/);
  assert.match(chevron, /GetViewAccessibility\(\)\.SetName\(u"Show more"\)/);
  assert.match(chevron, /SetFocusBehavior\(FocusBehavior::ACCESSIBLE_ONLY\)/);
  // Measures come from the policy.
  assert.match(hinted, /std::min\(height\(\), scroll_hint::kFadeHeight\)/);
  assert.match(hinted, /scroll_hint::kChevronInset/);
  // No schedule or distance of its own in the view.
  assert.ok(!/\b(3000|4000|600|260)\b/.test(hinted), 'the times are the policy\'s');
});

test('the chevron bounces up to three times on the policy\'s schedule, stops for good when the person scrolls, and never moves with Reduce Motion', () => {
  const editor = read('space_theme_editor.cc');
  const hinted = editor.slice(editor.indexOf('class HintedScroll'), editor.indexOf('BEGIN_METADATA(HintedScroll)'));
  // The first bounce is due from the moment the popover is in a window; each next one from the end of the one before.
  assert.match(hinted, /void AddedToWidget\(\) override \{ ScheduleNudge\(\); \}/);
  assert.match(hinted, /scroll_hint::NudgeDelayMs\(nudges_, engaged_, gfx::Animation::PrefersReducedMotion\(\)\)/);
  assert.match(hinted, /if \(delay < 0\) return;\s*nudge_\.Start\(FROM_HERE, base::Milliseconds\(delay\)/);
  assert.match(hinted, /if \(animation != &bounce_\) return;\s*PlaceChevron\(0\);\s*ScheduleNudge\(\);/);
  // A bounce that is due goes only while the hint shows and the person has not scrolled; otherwise none follows.
  assert.match(hinted, /if \(!scroll_hint::NudgeGoes\(hint_visible_, engaged_\) \|\| gfx::Animation::PrefersReducedMotion\(\)\) \{\s*nudges_ = scroll_hint::kNudges;[^\n]*\s*return;/);
  assert.match(hinted, /\+\+nudges_;[\s\S]*?bounce_\.SetSlideDuration\(base::Milliseconds\(scroll_hint::kNudgeMs\)\)/);
  // The move is the policy's half wave, on the chevron's own layer.
  assert.match(hinted, /PlaceChevron\(scroll_hint::NudgeOffset\(static_cast<float>\(bounce_\.GetCurrentValue\(\)\)\)\)/);
  assert.match(hinted, /chevron_->layer\(\)->SetTransform\(move\)/);
  // Scrolling by the person, or a click on the chevron, ends it for good: the timer stops, a bounce in progress stops, and nothing is scheduled again.
  assert.match(hinted, /if \(scroll_hint::ScrolledByUser\(offset_, offset, by_hint_\)\) Engage\(\);/);
  assert.match(hinted, /void Engage\(\) \{\s*engaged_ = true;\s*nudge_\.Stop\(\);\s*StopBounce\(\);\s*\}/);
  assert.match(hinted, /void ScrollDown\(\) \{[\s\S]*?Engage\(\);/);
  assert.ok(!/^\s+engaged_ = false/m.test(hinted), 'it is never switched back on');
  // The chevron's own glide is not the person scrolling.
  assert.match(hinted, /void Glide\(float offset\) \{\s*by_hint_ = true;\s*scroll_->ScrollToOffset\(gfx::PointF\(0, offset\)\);\s*by_hint_ = false;\s*\}/);
  // Hiding the hint stops a bounce in progress.
  assert.match(hinted, /if \(!more\) StopBounce\(\);/);
});

test('a click on the chevron scrolls about a page, with a glide unless Reduce Motion is on', () => {
  const editor = read('space_theme_editor.cc');
  const hinted = editor.slice(editor.indexOf('class HintedScroll'), editor.indexOf('BEGIN_METADATA(HintedScroll)'));
  assert.match(hinted, /ScrollChevron>\(base::BindRepeating\(&HintedScroll::ScrollDown, base::Unretained\(this\)\), ink\)/);
  assert.match(hinted, /glide_to_ = scroll_hint::PageDownTarget\(glide_from_, static_cast<float>\(scroll_->GetVisibleRect\(\)\.height\(\)\), static_cast<float>\(rows->height\(\)\)\)/);
  assert.match(hinted, /const int ms = scroll_hint::ScrollDurationMs\(gfx::Animation::PrefersReducedMotion\(\)\);/);
  // No time, or nowhere to go: at once, with no animation.
  assert.match(hinted, /if \(ms == 0 \|\| glide_to_ == glide_from_\) \{\s*Glide\(glide_to_\);\s*return;\s*\}/);
  assert.match(hinted, /glide_\.SetSlideDuration\(base::Milliseconds\(ms\)\);\s*glide_\.Show\(\);/);
  assert.match(hinted, /Glide\(gfx::Tween::FloatValueBetween\(glide_\.GetCurrentValue\(\), glide_from_, glide_to_\)\)/);
  // The wheel over the chevron scrolls the rows.
  assert.match(hinted, /bool OnMouseWheel\(const ui::MouseWheelEvent& event\) override \{ return scroll_->OnMouseWheel\(event\); \}/);
});

test('scroll_hint_policy.h is built into the popover smoke, the browser and the provenance list, and the smoke runs its checks', () => {
  const build = read('BUILD.gn');
  assert.match(build, /"theme_popover_policy\.h", "scroll_hint_policy\.h", "split_row_policy\.h"/, 'public to the browser sources that include it');
  assert.match(build, /sources = \[ "theme_popover_smoke\.cc", "theme_popover_policy\.h", "scroll_hint_policy\.h" \]/);
  assert.match(read('PROVENANCE.json'), /"scroll_hint_policy\.h"/);
  assert.match(read('space_theme_editor.cc'), /#include "crescent\/scroll_hint_policy\.h"/);
  const script = readFileSync(resolve(root, 'tools/check-policy-smokes.sh'), 'utf8');
  assert.match(script, /run_block theme-popover-smoke "\$crescent\/theme_popover_smoke\.cc" "theme_popover_policy\.h scroll_hint_policy\.h"/);
  // Every check the smoke's main makes is one the script runs.
  const smoke = read('theme_popover_smoke.cc');
  const calls = [...smoke.slice(smoke.indexOf('int main()')).matchAll(/^  (\w+)\(\);$/gm)].map(m => m[1]);
  for (const name of ['HintShows', 'HintPage', 'HintNudge', 'HintMeasures']) assert.ok(calls.includes(name), `${name} is called`);
  for (const name of calls) assert.ok(script.includes(name), `${name} is run by check-policy-smokes.sh`);
  // The policy stays free of browser types, so that it builds anywhere.
  assert.ok(!/#include "(base|crescent|ui|chrome)\//.test(read('scroll_hint_policy.h')));
});

test('the popover policy header is built into its smoke, the browser and the provenance list, and the smoke runs without Chromium', () => {
  const build = read('BUILD.gn');
  assert.match(build, /"theme_popover_policy\.h", "scroll_hint_policy\.h", "split_row_policy\.h"/, 'public to the browser sources that include it');
  assert.match(build, /executable\("theme_popover_smoke"\)[\s\S]*?sources = \[ "theme_popover_smoke\.cc", "theme_popover_policy\.h", "scroll_hint_policy\.h" \]/);
  assert.match(build, /":hub_chip_smoke",\s*":theme_popover_smoke",/);
  assert.match(read('PROVENANCE.json'), /"theme_popover_policy\.h"/);
  assert.match(read('PROVENANCE.json'), /"theme_popover_smoke\.cc"/);
  const script = readFileSync(resolve(root, 'tools/check-policy-smokes.sh'), 'utf8');
  assert.match(script, /run_block theme-popover-smoke "\$crescent\/theme_popover_smoke\.cc" "theme_popover_policy\.h scroll_hint_policy\.h"/);
  assert.match(readFileSync(resolve(root, 'tools/chromium-sync-core-smoke.py'), 'utf8'), /'theme_popover_smoke'/);
  assert.match(read('theme_popover_smoke.cc'), /\/\/ BEGIN theme-popover-smoke[\s\S]*\/\/ END theme-popover-smoke/);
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

test('the list is the Space\'s outline as the sidebar draws it, with each folder open or shut as in the sidebar', () => {
  assert.match(board, /CardRows\(profile,target,id\)/);
  assert.match(views.slice(views.indexOf('std::vector<SpaceOutlineRow> CardRows(')), /SpaceOutline\(profile,target,space\)/, 'the card\'s rows start with the Space\'s outline');
  assert.match(views, /if\(row\.kind==SpaceOutlineRow::Kind::kFolder && !row\.collapsed\) ids\.insert\(row\.id\);/, 'a folder is as the sidebar has it');
  assert.match(views, /card->SetRows\(std::move\(outline\),page->folded\(\)\)/);
  assert.match(views, /std::set<std::string> folded;/, 'only the folded Snoozed sections are the page\'s own');
  assert.match(views, /SpacesBoard\(browser,kept\?&\*kept:nullptr\)/, 'and carried over a rebuild');
  const activate = views.slice(views.indexOf('void ActivateCardRow('), views.indexOf('SpaceCard* BuildSpaceCard('));
  const folderCase = activate.slice(activate.indexOf('case SpaceOutlineRow::Kind::kFolder:'), activate.indexOf('case SpaceOutlineRow::Kind::kPin:'));
  assert.ok(folderCase.length > 0, 'the folder case of a click is missing');
  assert.match(folderCase, /ToggleSpaceFolder\(/, 'a click opens or shuts the folder itself');
  assert.doesNotMatch(folderCase.slice(0, folderCase.indexOf('kFavorite')), /ExpandSidebarFolderPath/);
  const outline = read('folder_views.cc');
  assert.match(outline, /if \(window && CanUseFolders\(window\.get\(\)\)\) ToggleSpaceFolder\(window->GetProfile\(\), ActiveSpace\(window\.get\(\)\), key\);/, 'by the function the sidebar\'s own row uses');
  assert.match(outline, /source\.kept = panel->KeptInView\(source\.children, source\.pins\)/, 'a shut folder keeps the same tabs in view');
  assert.match(outline, /OrderOutlineList\(identities, placements, \/\*unplaced_first=\*\/list\.empty\(\)\)/, 'the outline uses the sidebar\'s ordering');
  assert.match(outline, /SortedOutlineFor\(\*own, outline, row_tabs, list_folders, source\.children, source\.pins, saved\)/, 'and its sort rules');
  // A folder's contents are listed with the folder's id copied: a reference into the growing list dangled and put every row after the first at the top level.
  assert.match(outline, /void AppendOutlineList\(const OutlineSource& source, const std::string list, size_t depth/);
  assert.doesNotMatch(outline, /AppendOutlineList\(source, out\.back\(\)/);
  assert.match(read('workspace_commands.h'), /std::vector<SpaceOutlineRow> SpaceOutline\(Profile\* profile, BrowserWindowInterface\* window, const std::string& space_id\);/);
});

test('a pin row has the sidebar\'s own button; a row is styled by the sidebar\'s metrics', () => {
  assert.match(rowList, /PressPinRowButton\(row\(\)\.tab\.get\(\), event, button_\)/);
  assert.match(rowList, /PinRowButtonDrawn\(button_, row\(\)\.active, hot, \/\*collapsed=\*\/false\)/);
  assert.match(rowList, /gfx::Size\(0, list_->RowHeight\(\)\)/);
  assert.match(rowList, /BuildRowGeometry\(heights, row_gap_\)/, 'the list is as tall as the rows are, by the sidebar\'s metrics (the divider has its own height)');
  assert.match(rowList, /return row\.list\.empty\(\) \? metrics_\.pinned_height : row_height_;/, 'a loose pin is as tall as the sidebar\'s');
  assert.match(rowList, /profile_ \? ReadSidebarMetrics\(profile_->GetPrefs\(\)\) : metrics_/, 'by the sizes of the card\'s own Profile');
  for (const name of ['kSidebarListInset', 'kFolderRowRadius']) for (const text of [rowList, read('folder_views.cc')]) assert.ok(text.includes(name), `${name} is one number for both`);
  assert.match(rowList, /row_height_ = metrics_\.row_height;/);
  assert.match(rowList, /SplitRowHoverAlpha\(tokens\.increase_contrast\)/);
});

test('a drag uses the sidebar\'s drop rules and the page\'s press pattern', () => {
  assert.match(views, /ResolveRowDrop\(rows,at_row,area\)/);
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
  const mover = menu.slice(menu.indexOf('std::u16string MoveFolderToSpaceAt('), menu.indexOf('static std::u16string StartRowMove('));
  assert.match(mover, /CopyFolderSubtree\(stored, folder, to_space, list, NewFolderId\)/);
  assert.match(mover, /PendingAsPins\(profile, contents->pending_pins\)/, 'imported pins not made yet are made first');
  assert.match(mover, /now\.added_ms = before_fields\.added_ms;\n\s*ApplyPinFields\(page, now\);/, 'a pin keeps when it joined its folder');
  assert.match(mover, /MayRemoveSourceSpace\(not_moved\)/, 'the old folders go only when every pin moved');
  assert.ok(mover.indexOf('MayRemoveSourceSpace') < mover.indexOf('DeleteSidebarFolder(folders, registry, folder)'));
  const across = menu.slice(menu.indexOf('static std::u16string StartRowMove('), menu.indexOf('void MoveSpaceToProfile('));
  // The order: made there and in its place, that Profile's files written and the file read back, and only then gone from here.
  const inOrder = (text, ...parts) => { let at = -1; for (const part of parts) { const next = text.indexOf(part, at + 1); assert.ok(next > at, `"${part}" is there, after the one before`); at = next; } };
  const step = (name) => { const from = menu.lastIndexOf(`void ${name}(std::shared_ptr<RowMoveToProfile> move`); assert.ok(from > 0, name); return menu.slice(from, menu.indexOf('\n}\n', from)); };
  inOrder(across, 'AddUnloadedSpaceTabs(to, specs, to_space);', 'PlaceRowCopies(move.get()', 'move->as_made.push_back(HeldPageOf(to, tab));', 'FlushPinSync();', 'CommitAndLook(target_prefs, PreferencesFile(move->target), {kKeptPinsPref, kSidebarFoldersPref},',
    'KeptPinAsItIs(is->second) == pin.second', 'FolderAsItIs(is->second) == folder.second', 'one_done(move, held.value_or(false));', 'FlushSession(target, base::BindOnce(one_done, move));');
  // What somebody typed does not go with a page: asked before anything is made or held, with Cancel as the default.
  inOrder(across, 'HoldersAsTheyWere(*agreed, move->held)', 'MayHaveTypedText(tab.get())', 'AskAboutTypedText(', 'OverrideDefaultButton(ui::mojom::DialogButton::kCancel)', 'MovesInProgress().Begin(key)', 'AddUnloadedSpaceTabs(to, specs, to_space);');
  inOrder(across, 'if (!move->writes_held) {', 'TakeBackRowMove(move,', 'return;', 'LetGoOfRow(move);');
  // Nothing in this browser takes a page away because of a move at a start, or behind a closed window; and a take-back only what is in the window and as it was made.
  for (const gone of ['moving_in.h', 'kMovingIn', 'CalledOff', 'MovesLeftOver']) assert.ok(!menu.includes(gone) && !read('window_pins.cc').includes(gone) && !read('../patches/0004-pinned-stash-lifecycle.patch').includes(gone), gone);
  inOrder(step('TakeBackRowMove'), 'if (!target || !move->to) {', 'EndTakeBack(move, true);', 'move->taken_pages = UntouchedCopies(move->as_made, HeldPagesIn(target, pages));', 'PinCopies(target, move->taken_pages)', 'CloseTabs(copies, removals::Why::kMoveTakenBack)');
  assert.match(menu.slice(menu.indexOf('std::string RowMoveQa(std::string_view what) {')), /^std::string RowMoveQa\(std::string_view what\) \{\n#if !defined\(OFFICIAL_BUILD\)/, 'the test switch is not in a release');
  assert.match(across, /RefuseMoveForCrashAnswer\(WaitsForCrashAnswer\(target\), HasNormalWindow\(target\)\)/);
  assert.match(across, /IsProfileBeingDeleted\(target->GetPath\(\)\)/);
  assert.match(across, /SpaceMovesNow\(/);
  assert.match(across, /SnapshotsInRow\(source, false, folder, weak\.get\(\)\)/, 'a saved page does not go');
  assert.match(across, /PageMayAskBeforeLeaving\(weak\.get\(\)\)/, 'a page that may ask before it closes is refused up front');
  assert.match(read('residency.cc'), /facts\.beforeunload = PageMayAskBeforeLeaving\(contents\)/, 'by the residency rule, not by every unload handler');
  assert.match(across, /move->notes = std::move\(notes\)/, 'a take-back says why over the window the person is in');
  // What leaves is collected again in the very task that closes it, compared with what was copied, and asked once more about leaving; and what was made there has to be as it was made.
  const after = step('LetGoOfRow');
  inOrder(after, 'UntouchedCopies(move->as_made, HeldPagesIn(target, pages)) != pages', 'ReadRowNow(', 'HoldersAsTheyWere(then, HeldPagesOf(now.held))', 'RowChangedSinceCopy(move->copied, now.content)', 'PageMayAskBeforeLeaving', 'move->closing = now.closing;', 'KeepSpaceTabInFront',
    'std::make_unique<ScopedMovedAway>(source->GetPrefs(), move->now_called, target_id)', 'CloseTabs(move->closing, removals::Why::kPersonDeleted);', 'WriteOldProfile(move, kMoveWrites);');
  assert.match(after, /TakeBackRowMove\(move, note\)/);
  assert.doesNotMatch(across, /CLOSE_CREATE_HISTORICAL_TAB|CloseTabsIntoArchive/, 'a moved page is not archived as if closed');
  assert.match(across, /A folder with a split view can't move to another Profile yet/);
  const pin = folders.slice(folders.indexOf('std::u16string MovePinToSpaceAt('));
  assert.match(pin, /SetTabSpace\(tab->GetContents\(\), to_space\)/, 'a pin is moved as Move to Space moves it');
  assert.match(pin, /KeepAnotherTabInFront\(window, tab, with\)/, 'the window keeps a tab of the Space it shows');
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
  assert.match(menu, /MoveIntoNewProfile\(window, space, made->GetPath\(\), agreed, \/\*retried=\*\/false\)/);
  assert.match(menu, /The new Profile was made; choose it in Set Profile to try again/);
});

test('the Favorites of a card: the sidebar\'s grid, tile, slot and empty card; always a place to drop on', () => {
  const grid = read('card_favorites.cc');
  const tile = read('favorite_tile.cc');
  const patch = readFileSync(resolve(root, 'chromium/patches/0006-sidebar-and-window-views.patch'), 'utf8');
  for (const name of ['FavoriteTileAt(', 'FavoriteLayoutSlot(', 'FavoriteGridHeight(', 'StartFavoritesLineDrag(', 'kEmptyFavoritesRowHeight']) assert.ok(grid.includes(name), `the grid is laid out by ${name}`);
  assert.match(grid, /FavoritesHintCard>\(base::RepeatingClosure\(\)\)/, 'the hint has no "x" here');
  assert.doesNotMatch(grid + views, /kFavoritesHintDismissedPref|IsFavoritesHintDismissed/, 'a tip closed in the sidebar is still a place to drop on here');
  assert.match(read('folder_views.cc'), /class FavoritesHint : public FavoritesHintCard/, 'the sidebar\'s own is the same card');
  assert.match(grid, /PaintFavoriteSlot\(canvas,/);
  assert.match(patch, /crescent::PaintFavoriteSlot\(canvas, bounds, ink\);/, 'one slot for both');
  assert.match(patch, /crescent::PaintAttentionDot\(canvas, dot,/, 'and one dot');
  assert.match(tile, /tokens\.tab_hover/);
  assert.match(views, /ShowSidebarTabMenu\(tab\.get\(\),point,type,page\.get\(\),id\);/, 'the menu of the tile in the sidebar, over this window, with the Space whose card it is on');
  assert.match(views, /if\(tab\) ShowSidebarTabMenu\(tab\.get\(\),point,type,page\.get\(\)\);/, 'and of a row');
});

test('a drop on the Favorites, and a Favorite dropped anywhere, within the Profile and to another', () => {
  const done = views.slice(views.indexOf('void SpacesPage::FinishRow('), views.indexOf('std::string SpaceCardSignature('));
  // Where several land is row_block.h's (checked by sidebar_outline_smoke); here, that every path asks it.
  assert.match(done, /MoveTabsToFavoritesAt\(move\.from_window\.get\(\),together\(\),move\.slot\)/, 'several at once, not one after another');
  assert.match(views, /const auto at=PlaceForBlock\(in_list,block,place->before,place->first\);\n    if\(!at\) return out;/, 'a place among the pins is worked out without the dragged rows');
  assert.match(read('keyboard_parity.cc'), /order = WithBlockAt\(std::move\(order\), tabs,/);
  assert.doesNotMatch(done, /WakeTab\(/, 'a move that is refused leaves the reminder of a snoozed pin');
  assert.match(views, /if\(lifted && WindowShowsSpace\(slot\.window\.get\(\),slot\.entry\.space\) && lifted->IsSelected\(\)/, 'a selection is dragged only from the card of the Space its window shows');
  assert.match(views, /if\(!WindowShowsSpace\(w\.get\(\),space\) \|\| !tab/, 'and made only there');
  assert.match(done, /into\.favorites=move\.to_favorites;into\.slot=move\.slot;/);
  const folders = read('folder_views.cc');
  const into = folders.slice(folders.indexOf('std::u16string MoveTabsToFavoritesAt('), folders.indexOf('std::u16string MoveTabToTodayAt('));
  assert.match(into, /WakeForMove\(tab\);\n    MakeFavorite\(window, tab\);/);
  assert.match(into, /PlaceFavorites\(window, tabs, slot\)/);
  assert.match(folders, /if \(cross \|\| favorite\)/, 'a Favorite in front that goes to a Today leaves the window a tab of the Space it shows');
  assert.match(folders, /if \(favorite\) ToggleFavorite\(window, tab\);/, 'to a Space\'s pins it leaves the grid first');
  // A drop that is refused changes nothing, and opens no slot; what is dragged together is never brought to the front.
  const place = folders.slice(folders.lastIndexOf('std::u16string PlaceSpaceRow('), folders.indexOf('void KeepSpaceTabInFront('));
  assert.ok(place.indexOf('if (!list.empty() && !IsFolderInSpace(folders, spaces, list, space_id)) return') > 0 && place.indexOf('if (!list.empty() && !IsFolderInSpace(') < place.indexOf('WakeForMove(tab);'), 'the place is looked for before a snoozed pin is woken');
  assert.match(folders, /if \(tab && SnoozeUntil\(tab->GetContents\(\)\) != 0\) WakeTab\(tab\);/, 'a due pin loses its reminder too, as by the sidebar\'s own drag');
  assert.match(views, /facts\.to_favorites=true;\n  if\(grid->FollowDrag\(point,DropRefusal\(facts,std::string\(\),\/\*ruled=\*\/false\)\.empty\(\)\?int\(dragged_rows\.size\(\)\):0,/);
  assert.match(views, /SelectTabRange\(w\.get\(\),tabs,tab,add\);/, 'a range is one selection, set once');
  const menu = read('space_menu.cc');
  assert.match(menu, /UntouchedCopies\(move->as_made, HeldPagesIn\(target, pages\)\) != pages/, 'another Profile: all of it is there as it was made before anything leaves');
  assert.match(menu, /const bool pinned = tab->IsPinned\(\), favorite = pinned && IsFavorite\(contents\);/, 'and a Favorite is one there too');
  assert.match(menu, /PlaceFavorites\(to, favorites, move->slot\)/);
  assert.match(menu, /\(move_to && IsFavorite\(page->GetContents\(\)\)\)/, 'Move To in the menus keeps its rule');
});

test('a click on a card\'s row or tile stays on the Spaces page; its name is what enters the Space alone', () => {
  const click = views.slice(views.indexOf('void ShowPinOfCard('), views.indexOf('class PageWhenBack'));
  assert.doesNotMatch(click, /CloseLibrary/, 'the page is not closed');
  assert.match(click, /StayOnSpacesPage\(s,w\)/);
  for (const name of ['void NewTabOfCard(', 'void ShowFolderOfCard(', 'void ShowPageOfClosedProfile(']) {
    const from = views.indexOf(name);
    assert.ok(from > 0, name);
    assert.doesNotMatch(views.slice(from, views.indexOf('\n}\n', from)), /CloseLibrary/, name);
  }
  // Another Profile's window takes over with the same page, in the same state.
  const stay = views.slice(views.indexOf('void StayOnSpacesPage('), views.indexOf('void StayOnSpacesPageOfClosedProfile('));
  assert.match(stay, /state=page->State\(\)/);
  assert.match(stay, /ShowPageWith\(w\.get\(\),LibraryPage::kSpaces,state\)/);
  assert.match(stay, /page->RestoreNow\(\*state\)/, 'scrolled again once the window has its size');
  assert.match(board, /const base::RepeatingClosure show_space=[\s\S]{0,900}CloseLibrary\(s\.get\(\)\)/, 'the name');
});

test('a page dropped on the middle of a row of a card joins it, by the sidebar\'s rule, mark and move; never across Profiles', () => {
  const target = views.slice(views.indexOf('SpacesPage::BoardTarget SpacesPage::ResolveRowTarget('), views.indexOf('void SpacesPage::ShowRowTarget()'));
  assert.match(target, /RowJoinFor\(\{dragged\.tab\.get\(\)\},page\.get\(\),cards_\[i\]\.entry\.space\)/);
  assert.match(target, /DropFacts\(i\)\.reach!=BoardReach::kOtherProfile/);
  assert.match(target, /TodayDropAt\(at\.sorted,at_row\.y\(\),/);
  assert.match(read('folder_views.cc'), /TodayDropAt\(rects, point\.y\(\), join_of\)/, 'one rule for both');
  assert.match(views, /ShowCardJoin\(strip_,/, 'the sidebar\'s own drawing');
  assert.match(views, /note=JoinTabToRowAt\(/);
});

test('the Space menu begins with New Tab', () => {
  const menu = read('space_menu.cc');
  assert.match(menu, /menu_\.AddItem\(kNewTab, u"New Tab"\);\n\s*menu_\.AddSeparator\(ui::NORMAL_SEPARATOR\);\n\s*menu_\.AddItem\(kIcon, /);
  assert.match(menu, /command == kNewTab && window && NewTabOnSpacesPage\(window\.get\(\), profile, id\)/);
});

test('no line between the window buttons and the Favorites: Chromium\'s separator there stays hidden', () => {
  const patch = readFileSync(resolve(root, 'chromium/patches/0006-sidebar-and-window-views.patch'), 'utf8');
  // The tab list finds its place by the view, so it is hidden, not removed. (Its pixels: tools/spaces-page-parity.py, "no line".)
  assert.match(patch, /top_button_separator_ = top_button_separator;\n(?:\+[^\n]*\n)*\+  top_button_separator->SetVisible\(false\);/);
  assert.doesNotMatch(patch, /^\+.*top_button_separator_?->SetVisible\((?!false\))/m, 'nothing shows it again');
});
