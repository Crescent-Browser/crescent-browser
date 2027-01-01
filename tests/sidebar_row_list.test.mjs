// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the sidebar's row layer as the Spaces page uses it (docs/sidebar-rows-design.md, step 2a): rows are painted views built only for what shows, a refresh
// compares the Space's rows with the card's list instead of building the card again, and the model's rules are in the portable smoke. The rules themselves are checked
// natively by sidebar_outline_smoke (SIDEBAR_OUTLINE_PASS); these guard the wiring a refactor could quietly undo.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const crescent = name => read(`chromium/crescent/${name}`);
const list = crescent('sidebar_row_list.cc');
const views = crescent('library_views.cc');

test('the row layer is compiled into the browser view and its rules into a portable smoke', () => {
  assert.match(read('chromium/patches/0006-sidebar-and-window-views.patch'), /"\/\/crescent\/sidebar_row_list\.cc"/, 'the views target builds the row list');
  const build = crescent('BUILD.gn');
  assert.match(build, /portable_cpp\("sidebar_outline_smoke"\) \{/);
  for (const header of ['sidebar_outline_model.h', 'sidebar_refresh_policy.h', 'sidebar_row_list_policy.h', 'sidebar_outline_smoke.cc']) {
    assert.ok(build.includes(`"${header}"`), `${header} is a source of the smoke`);
  }
  const provenance = JSON.parse(crescent('PROVENANCE.json')).files;
  for (const name of ['sidebar_outline_model.h', 'sidebar_outline_smoke.cc', 'sidebar_row_list.cc', 'sidebar_row_list.h', 'sidebar_row_list_policy.h']) {
    assert.equal(provenance[name]?.provenance, 'crescent', `${name} has provenance`);
  }
  // The pure headers use the standard library only, which is what lets the smoke be portable.
  for (const name of ['sidebar_outline_model.h', 'sidebar_row_list_policy.h', 'sidebar_refresh_policy.h']) {
    const includes = [...crescent(name).matchAll(/#include "([^"]+)"/g)].map(match => match[1]);
    assert.deepEqual(includes, [], `${name} includes only <standard> headers`);
  }
});

test('a row is one painted view: no layout manager, no label, no image, no ink drop per row; its "-" or "x" is the one child', () => {
  const row = list.slice(list.indexOf('SidebarRowView::SidebarRowView('), list.indexOf('// ---- The list ----'));
  assert.ok(row.length > 1000, 'the row class is missing');
  assert.doesNotMatch(row, /SetLayoutManager|LabelButton|views::Label|ImageButton|ImageView|InkDrop/, 'a row builds nothing inside itself');
  assert.equal((row.match(/AddChildView\(/g) ?? []).length, 1, 'the "-" or "x" is the only child of a row');
  assert.match(row, /void SidebarRowView::OnPaint\(gfx::Canvas\* canvas\)/);
  // The "-" and "x" are always where they are, and only drawn: no SetVisible, no layout, when the pointer arrives.
  assert.doesNotMatch(row, /SetVisible|InvalidateLayout|PreferredSizeChanged/, 'a hover repaints, it lays nothing out');
  const button = list.slice(list.indexOf('class SidebarRowButton'), list.indexOf('END_METADATA'));
  assert.doesNotMatch(button, /SetVisible|SetImage|InvalidateLayout|PreferredSizeChanged/, 'its look changes by painting, never by an image or a size');
  assert.match(button, /!row_->ButtonDrawn\(\)/);
  // A press paints inside the event.
  assert.match(row, /pressed_ = true;[\s\S]{0,400}SchedulePaint\(\);\n  return true;/, 'the row is painted pressed inside the press');
  // The names assistive technology and the QA tools use.
  for (const name of ['Open pin: ', 'Open imported page: ', 'Collapse folder: ', 'Expand folder: ']) assert.ok(row.includes(`u"${name}"`), `${name} is the accessible name`);
});

test('the list builds only the rows near what shows, keeps the held ones, and gives the rest back to a pool', () => {
  assert.match(list, /RowsInBand\(geometry_, top, height, \/\*overscan=\*\/height\)/, 'a screen above and below');
  assert.match(list, /RowsToRealize\(band, HeldPositions\(\), shown_\.size\(\)\)/, 'held rows stay built');
  assert.match(list, /hold_key_/, 'a lifted row stays built');
  assert.match(list, /free_pins_/);
  assert.match(list, /AddContentsScrolledCallback\(/, 'rows are built as the list scrolls');
  // A row that is given back stays a child, with no size: a child that comes and goes (or is shown and hidden) lays the whole window out again at every step of a scroll.
  assert.doesNotMatch(list, /(?<!\.)RemoveChildViewT?\(|ReorderChildView|DeleteSoon/, 'rows are neither removed nor reordered while the list scrolls');
  assert.match(list, /void SidebarRowView::Park\(\) \{[\s\S]{0,700}SetBoundsRect\(gfx::Rect\(\)\);/, 'a row given back has no size');
  assert.match(list, /FocusNeighbour\(index_, -1\)/, 'Up and Down move by row');
  // Tab goes through the built rows top to bottom whatever their place among the children; a pressed row and the row with the keyboard (or its button) are never given back.
  assert.match(list, /view->InsertAfterInFocusList\(previous\)/);
  assert.match(list, /if \(view->Pressed\(\) \|\| view->Renaming\(\)\) add\(index, false\);/);
  assert.match(list, /FocusedRow\(\)/);
  // A pin's button follows its page, and is a stop of the keyboard only while it is drawn.
  assert.match(list, /void SidebarRowView::OnMouseEntered\(const ui::MouseEvent&\) \{\n  hot_ = true;\n  RefreshButtonKind\(\);/);
  assert.match(list, /on \? views::PlatformStyle::kDefaultFocusBehavior : FocusBehavior::NEVER/);
  assert.match(list, /moved\.insert\(op\.key\)/, 'a dropped row is not what the view stays with');
  // The geometry is the policy's, not a layout manager's.
  const layout = list.slice(list.indexOf('void SidebarRowList::Layout('), list.indexOf('std::vector<SidebarRowList::ShownRow>'));
  assert.doesNotMatch(layout, /SetLayoutManager|BoxLayout/);
  assert.doesNotMatch(list, /SetLayoutManager|BoxLayout/, 'no layout manager anywhere in the list');
});

// Without both, the list is as tall as what shows of it: a Space with more rows than fit cannot be scrolled, by the wheel or by a drag at its edge.
test('a card\'s list is as tall as its rows for its scroll view', () => {
  assert.match(views, /items->SetUseContentsPreferredSize\(true\);/);
  assert.match(list, /return gfx::Size\(1, std::max\(1, height\)\);/, 'an empty size (a width of 0) is not used');
});

// The pointer leaves a view that was given back too (a drop took its row away under the pointer): its row's number may be past the end by then, and asking for it stops the browser.
test('a row\'s view that was given back is not asked for its row', () => {
  const drawn = list.slice(list.indexOf('bool SidebarRowView::ButtonDrawn() const {'));
  const none = drawn.indexOf('if (button_ == PinRowButton::kNone) return false;');
  assert.ok(none > 0 && none < drawn.indexOf('row()'), 'no button is asked about before the row');
  assert.match(list.slice(list.indexOf('void SidebarRowView::Park() {')), /^[\s\S]{0,320}button_ = PinRowButton::kNone;\s+end_ = EndButton::kNone;/);
});

test('a refresh compares the Space\'s rows with the card\'s list; the card is made again only when its header changed', () => {
  assert.match(list, /DiffOutline\(entries_, entries\)/);
  assert.match(list, /if \(initialized_ && diff\.empty\(\) && !open_changed\) return diff;/, 'nothing differs: nothing is built, moved or painted');
  const signature = views.slice(views.indexOf('std::string SpaceCardSignature('), views.indexOf('// A click on a folder\'s row of a card'));
  assert.doesNotMatch(signature, /outline|SpaceOutlineRow|\.title/, 'the card\'s signature is its header, not its rows');
  const refresh = views.slice(views.indexOf('bool SpacesPage::RefreshCards()'), views.indexOf('void SpacesPage::ReplaceCard('));
  assert.match(refresh, /ReplaceCard\(index,/, 'a changed header makes the card again');
  assert.match(refresh, /cards_\[index\]\.card->SetRows\(std::move\(outline\),folded_\)/, 'the others take their rows through the list');
  assert.match(refresh, /CardRows\(now\[index\]\.profile,now\[index\]\.target,now\[index\]\.slot\.space\)/, 'the rows are the pinned ones and the Space\'s Today');
  assert.match(views, /ReadOutlineFacts\(row\)/);
  assert.match(refresh, /if\(!favorites_moved && inputs_\[cards_\[index\]\.key\]==stamp\) \{[\s\S]{0,200}list->RefreshFacts\(\);[\s\S]{0,140}if\(!list->TakeKeptStale\(\)\) continue;/, 'a card whose inputs are as they were is not built again, but says what its rows say now');
  assert.match(views, /void PrefsChanged\(\) \{ Dirty\(DirtyKind::kStructure\); \}/, 'a preference does not count as a change of the tabs');
  assert.match(views, /void Queue\(\) \{ \+\+tabs_epoch_;Dirty\(DirtyKind::kStructure\); \}/, 'a refresh asked for from outside does');
  assert.match(views, /SpacesTabFeed>\(base::BindRepeating\(&SpacesPage::TabsChanged/);
  assert.match(views, /void TodayChanged\(TabStripModel\* strip\) \{\n  \+\+today_epochs_\[strip\];\n  Dirty\(DirtyKind::kStructure\);/, 'Today tabs that came, went or moved are a change of their window\'s strip only');
  // The accessibility tree: every shown row is a virtual child in the rows' order; row views are in it only while they have the keyboard.
  assert.match(list, /class SidebarRowAX : public views::AXVirtualView/);
  assert.match(list, /ax\.AddVirtualChildViewAt\(std::move\(made\), at\)/, 'nodes are put in at their place');
  assert.match(list, /ax\.RemoveVirtualChildView\(gone\)/, 'and only those that are not wanted any more are taken out');
  // Only while a row is renamed are there none: they would hide the field from assistive technology.
  assert.match(list, /if \(RowRenaming\(\)\) \{\n    if \(ax_by_key_\.empty\(\)\) return;\n    ax_by_key_\.clear\(\);[^\n]*\n    ax\.RemoveAllVirtualChildViews\(\);\n    return;\n  \}/);
  assert.equal(list.match(/RemoveAllVirtualChildViews/g).length, 1, 'the node that assistive technology is on is not replaced by a rebuild');
  for (const action of ['kDoDefault', 'kFocus', 'kScrollToMakeVisible', 'kShowContextMenu']) assert.match(list, new RegExp(`AddAction\\(ax::mojom::Action::${action}\\)`), `a node says it takes ${action} (or its actions never reach it)`);
  assert.match(list, /SetActiveDescendant\(\*target\)/, 'the row or button that has the keyboard is named to assistive technology');
  assert.match(list, /PressPinRowButton\(rows_\[found->second\]\.tab\.get\(\), event, announced\)/, 'a press by assistive technology is of the button it was told of');
  assert.match(list, /GetViewAccessibility\(\)\.SetIsIgnored\(true\);\n  if \(!folder_\)/, 'a row view is not in the tree');
});

test('changes that only change what a row says repaint rows; changes of structure build the Space\'s rows again', () => {
  assert.match(views, /DirtyBuildsRows\(kind\)\) \{RebuildLibrarySpaces\(window_\.get\(\)\);return;\}/);
  assert.match(views, /list->RefreshFacts\(&spoke\);\s+if\(!only\) list->RefreshFacts\(\);/, 'a title or the page in front repaints the row; what spoke is read as such also when all are');
  const feed = views.slice(views.indexOf('class SpacesTabFeed'), views.indexOf('// The lifted card is about 3% larger'));
  assert.match(feed, /if\(!tab \|\| \(type==TabChangeType::kLoadingOnly && \(!tab->IsPinned\(\) \|\| TabFolder\(tab->GetContents\(\)\)\.empty\(\)\) && !TabWantsAttention\(tab\)\)\) return;/, 'a page loading changes no row, but for what a shut folder keeps in view and the red dot; a pin\'s and a Today tab\'s title repaint theirs');
  assert.match(feed, /void OnTabStripModelDestroyed\(TabStripModel\* model\) override \{\n   observed_\.erase\(model\);\n   if\(gone_\) gone_\.Run\(model\);\n  \}/, 'a closed window is let go of');
  assert.doesNotMatch(feed, /ScopedMultiSourceObservation|ScopedObservation/, 'Chromium forbids a scoped observation of a tab strip');
  assert.doesNotMatch(feed, /Queue\(\)|RebuildLibrarySpaces/, 'the feed never builds the page');
  assert.match(feed, /OnTabPinnedStateChanged\(tabs::TabHandle\)/, 'a pin or unpin changes which rows there are');
  assert.match(feed, /IndexOfFirstNonPinnedTab\(\)/, 'a change that touches the pinned tabs changes the pinned rows there are');
  assert.match(feed, /seen->second!=pinned/);
  assert.match(feed, /OnTabPinnedStateChanged\(tabs::TabHandle\) override \{\n   for\(auto& \[strip,count\]:observed_\) \{\n    count=strip->IndexOfFirstNonPinnedTab\(\);/, 'a pin or unpin that moves nothing still refreshes the counts the feed compares with');
  // The drop operations of PR #5 stay the only way to change anything.
  for (const name of ['PlaceSpaceRow', 'MovePinToSpaceAt', 'MoveFolderToSpaceAt', 'MoveRowToOtherProfile']) assert.match(views, new RegExp(`${name}\\(`));
  assert.doesNotMatch(list, /PlaceSpaceRow|MovePinToSpaceAt|SetDict\(|ActivateTabAt/, 'the list changes nothing itself');
});

test('the drop zones come from the list\'s geometry; the tab order and the focus survive a refresh', () => {
  assert.match(views, /row_list->ShownRows\(\)/, 'a drop is worked out from the shown rows and their places, not from views');
  assert.match(views, /list->HoldRow\(button->key\(\)\)/);
  assert.match(views, /list->ReleaseHold\(\)/);
  assert.match(list, /SetFocusBehavior\(views::PlatformStyle::kDefaultFocusBehavior\)/, 'rows are focusable as the buttons they replace were');
  assert.match(list, /focus_hint_ = row->index\(\);\n  ScrollRectToVisible\(row->bounds\(\)\);/, 'a row that gets the keyboard scrolls into view and has its neighbours built');
  assert.match(views, /state\.focus="row:"\+slot\.key\+"\/"\+row/, 'the focused row is kept by its key');
  assert.match(views, /list->FocusRow\(state\.focus\.substr\(prefix\.size\(\)\)\)/);
});
