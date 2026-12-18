// Copyright 2026 Crescent Authors. MIT License.
// Source guards for a Space's Snoozed section on its card of the Library's Spaces page (owner request 2026-12-18): under the pinned rows and over Today's divider, the header (fold and "Wake All"), the
// Space's sleeping pins as rows with the time left, drag out of them like a pin, no drop into the section, and a refresh that builds only the card whose snoozed pins changed. The rules are in
// spaces_snoozed_policy.h, spaces_today_policy.h and spaces_board_policy.h and are checked natively by sidebar_policy_smoke (SPACES_SNOOZED_PASS) and sidebar_outline_smoke; these guard the wiring.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, 'chromium/crescent', name), 'utf8').replace(/\r\n/g, '\n');
const views = read('library_views.cc');
const rowList = read('sidebar_row_list.cc');
const rowListHeader = read('sidebar_row_list.h');
const folders = read('folder_views.cc');
const commands = read('workspace_commands.h');
const model = read('sidebar_outline_model.h');
const policy = read('spaces_snoozed_policy.h');
const board = read('spaces_board_policy.h');
const pins = read('window_pins.cc');
const docs = readFileSync(resolve(root, 'docs/sidebar-rows-design.md'), 'utf8');

test('a card\'s rows are the pinned rows, the Snoozed section, then Today: where the sidebar has them', () => {
  const rows = views.slice(views.indexOf('std::vector<SpaceOutlineRow> CardRows('), views.indexOf('// What a card\'s list calls when a row is clicked'));
  const at = text => rows.indexOf(text);
  assert.ok(at('SpaceOutline(profile,target,space)') >= 0 && at('SpaceOutline(profile,target,space)') < at('SpaceSnoozedOutline(profile,target,space)'), 'the pinned rows come first');
  assert.ok(at('SpaceSnoozedOutline(profile,target,space)') < at('SpaceTodayOutline(profile,target,space)'), 'Today comes after the Snoozed section');
  assert.match(commands, /std::vector<SpaceOutlineRow> SpaceSnoozedOutline\(Profile\* profile, BrowserWindowInterface\* window, const std::string& space_id\);/);
  const outline = folders.slice(folders.indexOf('std::vector<SpaceOutlineRow> SpaceSnoozedOutline('), folders.indexOf('bool RefreshSnoozedRow('));
  assert.match(outline, /window->GetProfile\(\) != profile \|\| !CanUseFolders\(window\)\) return out;/, 'no window or no usable folders: no section, as the sidebar\'s `usable`');
  assert.match(outline, /!tab->IsPinned\(\) \|\| IsFavorite\(tab->GetContents\(\)\) \|\| !IsTabAsleep\(tab\) \|\| SpaceForTab\(window, tab\) != space_id/, 'the Space\'s own sleeping pins, not Favorites');
  assert.match(outline, /if \(order\.empty\(\)\) return out;/, 'only when the Space has snoozed pins');
  assert.match(outline, /SortSnoozed\(order\);/, 'soonest first, as the sidebar\'s section');
  assert.match(outline, /row\.chip = SnoozeChipText\(item\.until_ms, now\);/, 'the time left the sidebar says');
  assert.match(commands, /enum class Kind \{ kFolder, kPin, kPending, kToday, kDivider, kSnoozeHeader, kSnoozed \}/);
  assert.match(model, /enum class OutlineKind \{ kFolder, kPin, kPending, kToday, kDivider, kSnoozeHeader, kSnoozed \}/);
  // The sidebar's order: the Snoozed block follows the pinned rows in the pinned container, and Today is the unpinned container after it.
  const layout = readFileSync(resolve(root, 'chromium/patches/0006-sidebar-and-window-views.patch'), 'utf8');
  assert.ok(layout.indexOf('crescent::SnoozedPinsBlock(folders)') > layout.indexOf('PlaceFolderBlocks'), 'the sidebar lays the Snoozed block after the pinned rows');
});

test('the section folds as a folder does, per card and not saved; it starts open', () => {
  assert.match(model, /row\.kind == OutlineKind::kFolder \|\| row\.kind == OutlineKind::kSnoozeHeader\) contents_shown\[row\.id\]/, 'the header is a container in the outline model');
  assert.match(rowList, /entry\.list = row\.kind == SpaceOutlineRow::Kind::kSnoozed \? std::string\(kSnoozedSectionId\) : row\.list;/, 'a snoozed row is in its section as a pin is in a folder');
  assert.match(views, /if\(row\.kind==SpaceOutlineRow::Kind::kSnoozeHeader && SnoozedSectionOpen\(open\.contains\(FolderKey\(row\.id\)\)\)\) ids\.insert\(row\.id\);/);
  assert.match(views, /case SpaceOutlineRow::Kind::kFolder:\n  case SpaceOutlineRow::Kind::kSnoozeHeader:\n[^\n]*\n   page->ToggleFolder\(card,row\.id\);/);
  assert.match(policy, /inline bool SnoozedSectionOpen\(bool key_in_set\) \{ return !key_in_set; \}/);
  assert.match(policy, /inline constexpr char kSnoozedSectionId\[\] = "snoozed:section";/);
  assert.match(rowList, /if \(!folder_ && row\(\)\.kind != SpaceOutlineRow::Kind::kSnoozeHeader\) return false;/, 'Right and Left fold it from the keyboard');
  assert.match(rowList, /rows_\[index\]\.kind == SpaceOutlineRow::Kind::kDivider \|\| rows_\[index\]\.kind == SpaceOutlineRow::Kind::kSnoozeHeader \? kDividerHeight : row_height_/, 'the header is the divider\'s height');
});

test('the header: label and fold at the start, a line, "Wake All" at the end under "↓ Clear"\'s rules; no alarm button', () => {
  const paint = rowList.slice(rowList.indexOf('void SidebarRowView::PaintSnoozeHeader('), rowList.indexOf('void SidebarRowView::PaintSnoozeIndicator('));
  assert.match(paint, /SnoozedHeaderText\(static_cast<size_t>\(data\.snoozed_count\), list_->IsOpen\(data\.id\)\)/);
  assert.match(paint, /const int end = ButtonDrawn\(\) \? std::max\(start, ButtonRect\(\)\.x\(\) - kClearPad\) : local\.width\(\) - kLead;/, 'the line stops short of the button while it shows');
  assert.match(rowList, /if \(end_ != EndButton::kNone\) return hot;/, 'shown while the pointer or the keyboard is on the line');
  assert.match(rowList, /ConfigureCustom\(nullptr, 0, std::u16string\(kWakeAllLabel\)/, '"Wake All" is the row\'s end button');
  assert.match(rowList, /if \(end_ == EndButton::kWakeAll\) \{\n      if \(list_->hooks\(\)\.wake_all\) list_->hooks\(\)\.wake_all\.Run\(\);/);
  assert.match(rowList, /event\.AsMouseEvent\(\)->GetClickCount\(\) > 1\) return;\n    if \(end_ == EndButton::kWakeAll\)/, 'the later click of a double click wakes nothing that moved up');
  assert.doesNotMatch(paint, /kAlarmIcon|ImageButton/, 'no alarm button in the header');
  assert.match(policy, /inline constexpr char16_t kWakeAllLabel\[\] = u"Wake All";/);
  // It is a node of its row for assistive technology, and the row is not draggable.
  assert.match(rowList, /row\.kind == SpaceOutlineRow::Kind::kSnoozeHeader \? \(row\.snoozed_count > 0 \? PinRowButton::kRemove : PinRowButton::kNone\)/);
  assert.match(rowList, /rows_\[found->second\]\.kind == SpaceOutlineRow::Kind::kSnoozeHeader\) \{\n    if \(hooks_\.wake_all\) hooks_\.wake_all\.Run\(\);/);
  assert.match(rowList, /row\(\)\.kind != SpaceOutlineRow::Kind::kDivider && row\(\)\.kind != SpaceOutlineRow::Kind::kSnoozeHeader;/, 'the header is no row to lift');
});

test('Wake All wakes every sleeping pin of the Space by the sidebar\'s wake function, in a window that shows another Space too', () => {
  assert.match(views, /hooks\.wake_all=base::BindRepeating\(\[\]\(SpacesPage\* page,Window w,std::string id\)/);
  assert.match(views, /if\(w\) WakeSpaceSnoozed\(w\.get\(\),id\);/);
  const wake = folders.slice(folders.indexOf('size_t WakeSpaceSnoozed('), folders.indexOf('std::vector<SpaceOutlineRow> SpaceTodayOutline('));
  assert.match(wake, /IsTabAsleep\(tab\) && SpaceForTab\(window, tab\) == space_id/, 'the Space named, not the one the window shows');
  assert.match(wake, /WakeTab\(tab\.get\(\)\);/, 'the function a snoozed row\'s wake button calls');
  assert.doesNotMatch(wake, /SwitchSpace|ActiveSpace/, 'no Space switch');
  assert.match(folders, /if \(tab && IsTabAsleep\(tab\.get\(\)\)\) WakeTab\(tab\.get\(\)\);/, 'the sidebar\'s row wake');
});

test('a snoozed row: pin\'s look, the clock and time left at its end, the slashed clock under the pointer, a click opens (and wakes) it', () => {
  const indicator = rowList.slice(rowList.indexOf('void SidebarRowView::PaintSnoozeIndicator('), rowList.indexOf('void SidebarRowView::OnPaint('));
  assert.match(indicator, /gfx::PaintVectorIcon\(canvas, kAlarmClockIcon, kClockSize, ink\);/);
  assert.match(indicator, /DrawStringRectWithFlags\(data\.chip,/);
  assert.match(rowList, /data\.kind == SpaceOutlineRow::Kind::kSnoozed && !button\) \{\n    PaintSnoozeIndicator\(canvas, &text_end\);/, 'the clock and time only while the wake button is not drawn');
  assert.match(rowList, /ConfigureCustom\(&kAlarmClockOffIcon, kWakeIconSize,/, 'the slashed alarm clock wakes');
  assert.match(rowList, /RowButtonName\(const SpaceOutlineRow& row, PinRowButton kind\) \{\n  if \(row\.kind == SpaceOutlineRow::Kind::kSnoozeHeader\) return kWakeAllLabel;\n  if \(row\.kind == SpaceOutlineRow::Kind::kSnoozed\) return AllSnoozedWakeName\(\);/);
  assert.match(rowListHeader, /base::RepeatingCallback<void\(const SpaceOutlineRow&\)> wake_row;\n  base::RepeatingClosure wake_all;/);
  assert.match(views, /hooks\.wake_row=base::BindRepeating/);
  assert.match(views, /case SpaceOutlineRow::Kind::kSnoozed:\n   \/\/ \(opening a snoozed pin wakes it[^\n]*\n   ShowPinOfCard\(s,w,row\.tab,id\);/);
});

test('a snoozed row is dragged out like a pin: it wakes, then goes where the line showed; nothing is dropped into the section', () => {
  const target = views.slice(views.indexOf('SpacesPage::BoardTarget SpacesPage::ResolveRowTarget('), views.indexOf('void SpacesPage::ShowRowTarget()'));
  assert.match(target, /listed\.kind==SpaceOutlineRow::Kind::kSnoozeHeader \|\| listed\.kind==SpaceOutlineRow::Kind::kSnoozed\) \{\n    if\(snoozed\) snoozed->Union\(shown\.screen\); else snoozed=shown\.screen;\n    continue;/, 'its rows are not among the pinned rows a line is drawn between');
  assert.match(target, /if\(zone==CardZone::kSnoozed\) \{[\s\S]{0,300}refused\.to_snoozed=true;[\s\S]{0,200}out\.refusal=BoardDropRefusal\(refused\);\n   return out;/, 'no line, the refusal');
  assert.ok(target.indexOf('zone==CardZone::kSnoozed') < target.indexOf('zone==CardZone::kPinned'), 'the section is looked at before the pinned rows and Today');
  assert.match(board, /if \(facts\.to_snoozed\) return u"Can't snooze by dragging";/);
  assert.match(board, /bool to_snoozed = false;/);
  const lift = views.slice(views.indexOf('bool SpacesPage::LiftRow('), views.indexOf('void SpacesPage::MoveGhost()'));
  assert.match(lift, /kind==SpaceOutlineRow::Kind::kSnoozeHeader\) return false;/, 'the header is not lifted; a snoozed row is');
  const finish = views.slice(views.indexOf('void SpacesPage::FinishRow('), views.indexOf('// What a card\'s header shows that a refresh compares'));
  assert.match(finish, /if\(move\.row\.kind==SpaceOutlineRow::Kind::kSnoozed && move\.from_window\) \{/);
  assert.match(finish, /if\(IsTabAsleep\(tab\)\) WakeTab\(tab\);\n    \/\/ [^\n]*\n    move\.row\.list=TabFolder\(tab->GetContents\(\)\);/, 'wakes, then takes the folder it kept');
  assert.ok(finish.indexOf('WakeTab(tab)') < finish.indexOf('CardMoveFor('), 'it wakes before it moves');
  assert.match(finish, /!target\.valid \|\| !target\.refusal\.empty\(\)/, 'a refusal drops nothing');
});

test('a refresh builds only the card whose snoozed pins changed; the time left counts down without a rebuild', () => {
  assert.match(views, /std::string InputsStamp\(Profile\* profile,BrowserWindowInterface\* target,const std::string& space,const std::string& card_key\) const/);
  assert.match(views, /"\|z"\+std::to_string\(snoozed!=snooze_epochs_\.end\(\)\?snoozed->second:0\)/, 'the card\'s own count is in its stamp');
  assert.match(views, /InputsStamp\(now\[index\]\.profile,now\[index\]\.target,now\[index\]\.slot\.space,cards_\[index\]\.key\)/);
  const check = views.slice(views.indexOf(' void CheckSnoozed() {'), views.indexOf(' void ReplaceCard('));
  assert.match(check, /list->RefreshSnoozed\(\);/, 'the time left: a repaint');
  assert.match(check, /SnoozedSignature\(shown\)==SnoozedSignature\(now\)\) continue;\n   \+\+snooze_epochs_\[slot\.key\];/, 'only a card that differs counts');
  assert.match(check, /if\(changed\) Dirty\(DirtyKind::kStructure\);/);
  assert.match(views, /snooze_tick_\.Start\(FROM_HERE,base::Seconds\(20\),this,&SpacesPage::CheckSnoozed\);/, 'a slow tick, as the sidebar\'s');
  assert.match(views, /void RefreshSpacesSnoozed\(\) \{[\s\S]{0,400}page->CheckSnoozed\(\)/);
  assert.match(commands, /void RefreshSpacesSnoozed\(\);/);
  assert.match(pins, /RefreshSnoozedTabs\(\);\n          \/\/ [^\n]*\n          RefreshSpacesSnoozed\(\);/, 'told when a pin changes, once a burst has settled');
  const refresh = folders.slice(folders.indexOf('bool RefreshSnoozedRow('), folders.indexOf('size_t WakeSpaceSnoozed('));
  assert.match(refresh, /!IsTabAsleep\(row\.tab\.get\(\)\)\) return false;/, 'a pin that came due is a rebuild, not a repaint');
  assert.match(rowList, /bool SidebarRowList::RefreshSnoozed\(\) \{[\s\S]{0,500}if \(row\.kind != SpaceOutlineRow::Kind::kSnoozed \|\| !RefreshSnoozedRow\(row\)\) continue;/, 'only snoozed rows are read');
});

test('the policy header is in the build and the provenance, and the design doc has its section', () => {
  assert.match(readFileSync(resolve(root, 'chromium/crescent/BUILD.gn'), 'utf8'), /"spaces_snoozed_policy\.h"/);
  assert.match(readFileSync(resolve(root, 'chromium/crescent/PROVENANCE.json'), 'utf8'), /"spaces_snoozed_policy\.h"/);
  assert.match(docs, /## 19\. A Space's Snoozed section on its Spaces page card/);
});
