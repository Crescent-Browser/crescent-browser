// Copyright 2026 Crescent Authors. MIT License.
// Source guards for a Space's Today on its card of the Library's Spaces page (owner request 2026-12-18): under the pinned rows the line with "↓ Clear" at its end, then the Space's Today tabs
// as rows (title, "x" on hover, a click shows the tab), and drag and drop of those rows within Today, between Today and the pinned rows, and to any other card's Today or pinned rows, across Spaces
// and Profiles. The rules are in spaces_today_policy.h and spaces_board_policy.h and are checked natively by sidebar_policy_smoke (SPACES_TODAY_PASS) and sidebar_outline_smoke; these guard the wiring.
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
const menu = read('space_menu.cc');
const commands = read('workspace_commands.h');
const policy = read('spaces_today_policy.h');

test('a card\'s rows are the pinned rows, then the divider and the Space\'s Today tabs of its window; a card with no window has no Today', () => {
  const rows = views.slice(views.indexOf('std::vector<SpaceOutlineRow> CardRows('), views.indexOf('// What a card\'s list calls when a row is clicked'));
  assert.match(rows, /SpaceOutline\(profile,target,space\)/);
  assert.match(rows, /SpaceTodayOutline\(profile,target,space\)/);
  assert.match(rows, /ReadOutlineFacts\(row\)/);
  assert.match(commands, /std::vector<SpaceOutlineRow> SpaceTodayOutline\(Profile\* profile, BrowserWindowInterface\* window, const std::string& space_id\);/);
  const today = folders.slice(folders.indexOf('std::vector<SpaceOutlineRow> SpaceTodayOutline('), folders.indexOf('void CloseTodayRow('));
  // The window is the card's own target window (the one its pins are read from), and the Space's tabs are the unpinned ones, in the strip's order.
  assert.match(today, /!profile \|\| !window \|\| space_id\.empty\(\) \|\| profile->IsOffTheRecord\(\) \|\| window->GetProfile\(\) != profile\) return out;/, 'no window: no Today, no divider');
  assert.match(today, /tab->IsPinned\(\) \|\| SpaceForTab\(window, tab\) != space_id \|\| IsSpaceFiller\(tab\)/, 'the Space\'s own unpinned tabs; its empty state shows no row');
  assert.match(today, /last_split == split\) continue;/, 'a split view is one row');
  assert.match(today, /row\.id = "h" \+ base::NumberToString\(tab->GetHandle\(\)\.raw_value\(\)\)/, 'a row is named by its tab\'s handle');
  assert.match(today, /out\.front\(\)\.today_count = rows;/, 'the divider knows whether there is anything to clear');
  assert.match(commands, /enum class Kind \{ kFolder, kPin, kPending, kToday, kDivider, kSnoozeHeader, kSnoozed, kNewTab, kFavorite \}/);
  assert.match(read('sidebar_outline_model.h'), /enum class OutlineKind \{ kFolder, kPin, kPending, kToday, kDivider, kSnoozeHeader, kSnoozed, kNewTab \}/);
});

test('the divider is the sidebar\'s: a line, "↓ Clear" at its end while the pointer is on it, only with Today tabs; Clear archives as the sidebar\'s Clear Today does', () => {
  assert.match(rowList, /constexpr char16_t kClearLabel\[\] = u"\\u2193 Clear";/);
  assert.match(rowList, /row\(\)\.today_count > 0 && \(hot_ \|\| HasFocus\(\)\)/, 'shown while the pointer or the keyboard is on the line, and only with something to clear');
  assert.match(rowList, /const int end = clear \? std::max\(0, width\(\) - kTail - label\.width\(\) - kClearPad\) : width\(\);/, 'the line stops short of the button');
  assert.match(rowList, /return ClearShown\(\) && ClearRect\(\)\.Contains\(event\.location\(\)\);/, 'only the button takes the press: the divider is no row to lift');
  assert.match(rowList, /row\(\)\.kind != SpaceOutlineRow::Kind::kPending && row\(\)\.kind != SpaceOutlineRow::Kind::kDivider/, 'the divider is not draggable');
  assert.match(rowList, /copy\.kind == SpaceOutlineRow::Kind::kDivider && copy\.today_count == 0\) return;/, 'nothing in Today: nothing to clear');
  assert.match(rowList, /data\.today_count > 0 \? u"Clear Today" : u"Today"/, 'named as the sidebar\'s button is');
  const clear = folders.slice(folders.indexOf('bool ClearSpaceToday('), folders.indexOf('bool PlaceTodayTab('));
  assert.match(clear, /if \(ActiveSpace\(window\) == space_id\) \{[\s\S]{0,200}chrome::ExecuteCommand\(window, kClearTodayCommand\);/, 'the Space the window shows runs the sidebar\'s own command');
  assert.match(clear, /ClearTodayTabs\(/, 'any other Space is cleared by the same routine the command uses');
  assert.match(clear, /TabCloseTypes::CLOSE_USER_GESTURE \| TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB/, 'into the Archive, as the command closes');
  assert.match(clear, /!tab->IsPinned\(\) && SpaceForTab\(weak\.get\(\), tab\.get\(\)\) == space_id/, 'only the Space\'s unpinned tabs');
  assert.match(views, /case SpaceOutlineRow::Kind::kDivider:\n   ClearTodayOfCard\(w,id\);/);
  assert.match(views, /if\(w\) ClearSpaceToday\(w\.get\(\),id\);/);
});

test('a Today row is a pin row\'s look: icon and title, an "x" while the pointer is on it that closes the page into the Archive, a click shows the tab', () => {
  assert.match(rowList, /case SpaceOutlineRow::Kind::kToday:\n      GetViewAccessibility\(\)\.SetName\(u"Open tab: " \+ data\.title\);\n      \/\/ The "x" at its end closes the page \(into the Archive\)\.\n      if \(data\.tab\) button_ = PinRowButton::kRemove;/);
  assert.match(rowList, /SplitPageCloseName\(\/\*off_the_record=\*\/false\)/, 'named "Archive This Tab", as a page\'s own close button is');
  assert.match(rowList, /list_->hooks\(\)\.close_row\.Run\(copy\)/);
  assert.match(rowList, /event\.AsMouseEvent\(\)->GetClickCount\(\) > 1\) return;/, 'the later click of a double click closes nothing that moved up under the pointer');
  assert.match(rowListHeader, /base::RepeatingCallback<void\(const SpaceOutlineRow&\)> close_row;/);
  assert.match(views, /hooks\.close_row=base::BindRepeating/);
  assert.match(views, /if\(tab\) CloseTodayRow\(tab\.get\(\)\);/);
  const close = folders.slice(folders.indexOf('void CloseTodayRow('), folders.indexOf('bool ClearSpaceToday('));
  assert.match(close, /CloseSplitView\(first, SplitClose::kArchive\)/, 'a split view goes to the Archive as one');
  assert.match(close, /CLOSE_USER_GESTURE \| TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB/);
  assert.match(views, /case SpaceOutlineRow::Kind::kPin:\n  case SpaceOutlineRow::Kind::kToday:\n  case SpaceOutlineRow::Kind::kSnoozed:\n   \/\/ [^\n]*\n   ShowPinOfCard\(s,w,row\.tab,id\);/, 'a click shows the Space and the tab, as a pin\'s does');
  assert.match(rowList, /\(row\.kind != SpaceOutlineRow::Kind::kPin && row\.kind != SpaceOutlineRow::Kind::kToday && row\.kind != SpaceOutlineRow::Kind::kSnoozed\) \|\| !spoke\(row\)\) continue;[\s\S]{0,140}RefreshOutlinePin\(row\);/, 'a Today tab\'s title repaints its row');
});

test('the card scrolls pinned rows and Today together: one list, rows of their own heights', () => {
  assert.match(rowList, /constexpr int kDividerHeight = /);
  assert.doesNotMatch(views.slice(views.indexOf('SpaceCard* BuildSpaceCard(')), /make_unique<SidebarRowList>[\s\S]{0,4000}make_unique<SidebarRowList>/, 'one list for a card');
  assert.match(views, /card_layout->SetFlexForView\(card->AddChildView\(std::move\(items\)\),1\)/, 'the list takes the card\'s height, the footer stays');
});

test('a drag over a card: the pinned rows by the sidebar\'s rule, the divider\'s halves, Today by the sidebar\'s slot and line over the rows that stay, sorted by where they show', () => {
  const target = views.slice(views.indexOf('SpacesPage::BoardTarget SpacesPage::ResolveRowTarget('), views.indexOf('void SpacesPage::ShowRowTarget()'));
  assert.match(target, /CardZoneAt\(snoozed,divider,at_row\.y\(\)\)/);
  assert.match(target, /zone==CardZone::kPinned/);
  assert.match(target, /drop=ResolveRowDrop\(rows,at_row,area\)/, 'the pinned rows: the sidebar\'s own rule');
  assert.match(target, /const TodaySlot at=TodaySlotAt\(today_rects,at_row\.y\(\)\)/, 'Today: the slot among the rows that stay');
  assert.match(target, /TodayInsertionLine\(at\.sorted,at\.slot,new_tab\.value_or\(\*divider\)\)/, 'and its line');
  assert.match(target, /if\(is_dragged\(listed\)\) \{if\(dragged_rows\.size\(\)==1\) own_place=today_rects\.size\(\);continue;\}/, 'the dragged row is not one of the rows it is placed among');
  assert.match(target, /TodaySlotIsOwnPlace\(at\.slot,\*own_place\)/, 'put back where it is: nothing');
  assert.match(target, /out\.today_before=today_tabs\[\*neighbours\.before\]/);
  assert.match(target, /facts\.to_today=out\.today;/);
  assert.match(target, /facts\.grouped=facts\.from_today && each\.tab && each\.tab->GetGroup\(\)\.has_value\(\)/);
  assert.match(target, /if\(facts\.folder && !out\.today && !out\.favorites\)/, 'a folder is refused Today (BoardDropRefusal), not measured for it');
  // The policy header builds on the sidebar's own helpers, which sort rows by where they show.
  assert.match(policy, /RowOrderByTop\(rows\)/);
  assert.match(policy, /InsertionSlotAt\(out\.sorted, y\)/);
  assert.match(policy, /InsertionLineFor\(sorted, slot\)/);
  assert.match(policy, /#include "crescent\/sidebar_row_drop\.h"/);
  assert.match(views, /FinishRow\(bool drop\)/);
  assert.match(views, /move\.to_today=target\.today;move\.today_before=target\.today_before;move\.today_after=target\.today_after;/);
});

test('the moves: within a Profile Today and the pins are the sidebar\'s own operations; across Profiles the page is made again and the old one goes only when it arrived', () => {
  const done = views.slice(views.indexOf('void SpacesPage::FinishRow('), views.indexOf('std::string SpaceCardSignature('));
  assert.match(done, /CardMoveFor\(!tab->IsPinned\(\),move\.to_today,\/\*same_profile=\*\/true,SpaceForTab\(move\.from_window\.get\(\),tab\)==move\.to_space,favorite,move\.to_favorites\)/);
  assert.match(done, /MoveTabToTodayAt\(move\.from_window\.get\(\),tab,move\.to_space,move\.today_before\.get\(\),after\.get\(\)\)/);
  assert.match(done, /PinTodayTabAt\(move\.from_window\.get\(\),tab,move\.to_space,move\.list,move\.before,move\.first\)/);
  assert.match(done, /PlaceSpaceRow\(/);
  assert.match(done, /MovePinToSpaceAt\(/);
  assert.match(done, /MoveRowToOtherProfile\(.*shown,into\)/, 'another Profile: the row move that already existed, told where in Today');
  const toToday = folders.slice(folders.indexOf('std::u16string MoveTabToTodayAt('), folders.indexOf('std::u16string PinTodayTabAt('));
  assert.match(toToday, /if \(was_pinned\) SetTabFolder\(tab->GetContents\(\), ""\);/, 'a pin leaves its folder and the pins, as the sidebar\'s drop on Today does it');
  assert.match(toToday, /if \(cross\) SetTabSpace\(tab->GetContents\(\), to_space\);/, 'another Space: the tab\'s own record, as Move to Space sets it');
  assert.match(toToday, /model->SetTabPinned\(model->GetIndexOfTab\(tab\), false\)/);
  assert.match(toToday, /PlaceTodayTab\(window, tab, before, after\)/);
  assert.match(toToday, /KeepSpaceTabInFront\(browser, \{active\}\)/, 'the window keeps a tab of the Space it shows');
  assert.doesNotMatch(toToday, /SwitchSpace/, 'the window is not moved to the other Space');
  assert.doesNotMatch(toToday, /CloseWebContents|CloseTab/, 'a moved tab is not closed or archived');
  assert.match(folders, /MoveRowBeside\(model, tab, usable\(before\) \? before : nullptr, usable\(after\) \? after : nullptr, \/\*pinned=\*\/false\)/, 'in Today, beside its new neighbours, as the sidebar\'s Today puts it');
  const pin = folders.slice(folders.indexOf('std::u16string PinTodayTabAt('));
  assert.match(pin, /model->SetTabPinned\(model->GetIndexOfTab\(tab\), true\)/);
  assert.match(pin, /PlaceRowInSpace\(window, to_space, tab, std::string\(\), std::string\(\), RowPlace\{list, before, first\}\)/, 'among the pins as a pin dropped there is');
  assert.match(pin, /if \(tab->IsSplit\(\)\) return u"A split view stays in Today\."/);
  const across = menu.slice(menu.indexOf('static std::u16string StartRowMove('), menu.indexOf('void MoveSpaceToProfile('));
  assert.match(across, /auto spec = was_today \? CarriedToday\(page\) : CarriedPin\(page\)/);
  assert.match(across, /spec->pinned = !into_today\.today;/);
  assert.match(across, /AddUnloadedSpaceTabs\(to, specs, to_space\)/, 'made again in the other Profile\'s window');
  assert.match(across, /AddUnloadedSpaceTabs\(to, specs, to_space\);\n  PlaceRowCopies\(move\.get\(\)\);/, 'the pages are in their place before anything is written');
  assert.match(across, /move->writes_left = move->to_today \? 1 : 2;[^\n]*\n  FlushSession\(target, base::BindOnce\(&AfterRowWrite, move\)\);/, 'its session is written before anything leaves');
  assert.match(across, /CommitAndCheckOnDisk\(\{\{target_prefs,[\s\S]{0,160}kKeptPinsPref, kSidebarFoldersPref\}[\s\S]{0,220}AfterRowWrite\(std::move\(move\), missing\.empty\(\)\)/, 'and so is its list of kept pins, looked at on the disk');
  assert.match(across, /A tab in a tab group can't be moved here yet/);
  assert.match(across, /A folder can't go to Today/);
  assert.doesNotMatch(across, /CLOSE_CREATE_HISTORICAL_TAB|CloseTabsIntoArchive/, 'a moved page is not archived as if closed');
  const after = menu.slice(menu.indexOf('void AfterRowSessionWrittenNow('), menu.indexOf('static std::u16string StartRowMove('));
  assert.match(after, /page->IsPinned\(\) != move->to_today && .*\) arrived\[/, 'a Today page must have arrived as a tab of its Today before anything leaves');
  assert.match(after, /PlaceTodayTab\(to, made, move->today_before\.get\(\), after\.get\(\)\)/);
  assert.ok(after.indexOf('Not every page arrived') < after.indexOf('CloseTabs(move->closing, removals::Why::kPersonDeleted)'), 'nothing leaves before everything arrived');
  assert.match(after, /else if \(!move->from_today\) \{\n    ForgetRetainedPin\(source, move->old_identities\.front\(\), removals::Why::kPersonDeleted\);/, 'a Today tab had no pin to forget');
  assert.match(menu, /auto copies = PinCopies\(target, identities\);\n  for \(auto& today : TodayCopies\(target, identities\)\) copies\.push_back\(std::move\(today\)\);\n  CloseTabs\(copies, removals::Why::kMoveTakenBack\);/, 'a take-back closes what it made, a tab or a pin, whichever it is by then');
  const carried = menu.slice(menu.indexOf('std::optional<SpaceTabSpec> CarriedToday('), menu.indexOf('std::u16string MoveFolderToSpaceAt('));
  assert.match(carried, /PageInAMove\(\/\*pinned=\*\/false, url\.SchemeIsHTTPOrHTTPS\(\), IsSavablePinURL\(url\)\) != MovePage::kCarried\) return std::nullopt;/, 'a web page carries, as in a Space\'s move');
});

test('the refresh notices Today tabs without building every card on every title or loading change', () => {
  const feed = views.slice(views.indexOf('class SpacesTabFeed'), views.indexOf('// The lifted card is about 3% larger'));
  assert.match(feed, /today_changed_\.Run\(model\)/, 'a tab that came, went, moved or was replaced is told, with its strip');
  assert.match(feed, /case TabStripModelChange::kInserted:\n    case TabStripModelChange::kRemoved:\n     today=true;/);
  assert.match(feed, /today=today \|\| change\.GetMove\(\)->from_index>=pinned \|\| change\.GetMove\(\)->to_index>=pinned;/, 'a move among the pins leaves Today as it was');
  assert.match(feed, /if\(today_changed_\) today_changed_\.Run\(strip\.get\(\)\);/, 'a tab pinned or unpinned joins Today or leaves it');
  assert.doesNotMatch(feed, /Queue\(\)|RebuildLibrarySpaces/, 'the feed never builds the page');
  // The stamp holds the epoch of the card's own window's strip: another window's Today does not build this card again; a title is in no stamp.
  assert.match(views, /today_epochs_\.find\(target->GetTabStripModel\(\)\)/);
  assert.match(views, /\+"\|t"\+std::to_string\(today!=today_epochs_\.end\(\)\?today->second:0\)/);
  assert.match(views, /std::map<raw_ptr<TabStripModel>,uint64_t> today_epochs_;/);
  assert.match(feed, /spoke_\.Run\(tab\);/);
  assert.match(views, /void TabSpoke\(tabs::TabInterface\* tab\) \{\n  spoke_\.insert\(tab->GetHandle\(\)\.raw_value\(\)\);\n  Dirty\(DirtyKindOf\(OutlineEvent::kTabTitle\)\);/, 'a title repaints the rows of its tab (RefreshFacts), it builds none');
  assert.doesNotMatch(feed, /today_changed_\.Run[\s\S]{0,40}kTabTitle/);
  assert.doesNotMatch(feed, /Today tab has no row/, 'the old comment, which said Today tabs change no row, is gone');
});

test('the policy header is built into the smoke and has provenance', () => {
  assert.match(read('BUILD.gn'), /"spaces_today_policy\.h"/);
  assert.match(read('PROVENANCE.json'), /"spaces_today_policy\.h"/);
  assert.match(read('sidebar_policy_smoke.cc'), /SPACES_TODAY_PASS/);
  assert.match(read('sidebar_policy_smoke.cc'), /^  SpacesTodayCard\(\);$/m);
  assert.match(read('sidebar_outline_smoke.cc'), /^  TodayRows\(\);$/m);
});

test('review 3: a page moved to another Profile is made there under an identity of its own, and the take-back is no deletion', () => {
  const menu = read('space_menu.cc');
  const start = menu.slice(menu.indexOf('static std::u16string StartRowMove('), menu.indexOf('std::u16string MoveRowToOtherProfile('));
  assert.doesNotMatch(start, /already in that Profile/, 'the same identity was refused; a new one cannot clash');
  assert.match(start, /move->old_identities\.push_back\(spec\.identity\);\n    spec\.identity = base::Uuid::GenerateRandomV4\(\)\.AsLowercaseString\(\);/, 'every page made in the target has a new identity');
  assert.ok(start.indexOf('old_identities.push_back') < start.indexOf('AddUnloadedSpaceTabs(to, specs, to_space)'), 'renamed before anything is made');
  const take = menu.slice(menu.indexOf('void TakeBackRowCopies('), menu.indexOf('void AfterRowSessionWrittenNow('));
  assert.match(take, /CloseTabs\(copies, removals::Why::kMoveTakenBack\)/);
  assert.match(take, /ForgetRetainedPin\(target, identity, removals::Why::kMoveTakenBack\)/);
  assert.doesNotMatch(take, /kPersonDeleted/, 'a take-back deletes nothing the person made: it writes no marker');
  const panel = read('move_to_panel.cc');
  assert.match(panel, /made_identities\[\*shown\]/, 'Move To shows the page by the identity it has in the other Profile');
});
