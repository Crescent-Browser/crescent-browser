// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the wiring of the Now Playing card, the media card and the notes of a Favorite that plays, and the card beside a tab's row. Their
// rules are pure and checked by `sidebar_policy_smoke` (NOW_PLAYING_PASS, SIDEBAR_CARD_LOOK_PASS, PLAYING_NOTES_PASS, ROW_CARD_PASS); the files that call
// them only the Chromium build compiles, and a rebase could lose a call quietly.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replace(/\r\n/g, '\n');
const crescent = file => read(`chromium/crescent/${file}`);
function added(path) {
  const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
  const start = patch.indexOf(`diff --git a/${path} b/${path}`);
  assert.ok(start >= 0, `${path} is not in patch 0006`);
  const end = patch.indexOf('\ndiff --git ', start + 10);
  return patch.slice(start, end < 0 ? undefined : end).split('\n').filter(line => line.startsWith('+') && !line.startsWith('+++')).map(line => line.slice(1)).join('\n');
}
/** The text from `from` to the first line that is only `}` (a function's end). */
function body(source, from) {
  const at = source.indexOf(from);
  assert.ok(at >= 0, `${from} is there`);
  return source.slice(at, source.indexOf('\n}\n', at));
}
const tabView = added('chrome/browser/ui/views/tabs/common/tab_view.cc');

test('the sidebar has one Now Playing card, for the owner the policy names', () => {
  const region = added('chrome/browser/ui/views/frame/vertical_tab_strip_region_view.cc');
  assert.equal([...region.matchAll(/CreateNowPlayingCard\(/g)].length, 1);
  const source = crescent('now_playing.cc');
  assert.match(source, /owner_ = NowPlayingOwner\(candidates, owner_\);/);
  assert.equal([...source.matchAll(/std::make_unique<NowPlayingCard>\(window_, tracker_, \/\*beside=\*\/false\)/g)].length, 1, 'one card in the dock');
  assert.match(source, /manager_->CreateActiveMediaController\(/, 'the card follows the page the media keys act on');
  assert.match(source, /entry\.keys = entry\.watch && keys_\.On\(entry\.contents\.get\(\)\);/);
  assert.ok(!/kMaxNowPlayingCards|StackNowPlaying/.test(source + crescent('now_playing_policy.h')), 'no stack of cards is left');
});

test('Go to Tab and a click on the title are one way, which loads, stops and wakes nothing', () => {
  const source = crescent('now_playing.cc');
  assert.equal([...source.matchAll(/base::BindRepeating\(&NowPlayingCard::GoToTab, base::Unretained\(this\)\)/g)].length, 2, 'the title and the button');
  const go = source.slice(source.indexOf('  void GoToTab(base::WeakPtr<BrowserWindowInterface> from, int32_t id) {'), source.indexOf('  void TogglePlay(int32_t id) {'));
  assert.match(go, /\.unloaded = IsPinUnloaded\(tab\.get\(\)\) \|\| IsTabAsleep\(tab\.get\(\)\)/);
  assert.match(go, /HandOffToWindow\(from\.get\(\), window\.get\(\)\);/, 'another Profile comes by the hand-over a Space of it takes');
  assert.ok(!/LoadStashed|SetSnoozeUntil|Resume\(|Suspend\(/.test(go));
});

test('Go to Tab brings the row into view too, also that of a pin in a shut folder', () => {
  const card = crescent('now_playing.cc');
  const go = card.slice(card.indexOf('  void GoToTab(base::WeakPtr<BrowserWindowInterface> from, int32_t id) {'), card.indexOf('  void TogglePlay(int32_t id) {'));
  assert.ok(go.indexOf('model->ActivateTabAt(index);') < go.indexOf('RevealTabRow(window.get(), tab.get());'), 'once its page is in front');
  const folders = crescent('folder_views.cc');
  const reveal = folders.slice(folders.indexOf('views::View* ShownRowOf('), folders.indexOf('void RefreshFolderRow('));
  assert.match(reveal, /AsViewClass<FolderPinButton>/);
  assert.match(reveal, /GetActiveTab\(\) != tab\.get\(\)\) return;/);
  assert.match(reveal, /SidebarListScrollOf\(row\)/);
});

test('a private window hears of no other page, and no other window of its pages', () => {
  const source = crescent('now_playing.cc');
  assert.match(source, /static Profile\* KeyOf\(Profile\* profile\) \{ return profile->IsOffTheRecord\(\) \? profile : nullptr; \}/);
  assert.match(source, /if \(KeyOf\(browser->GetProfile\(\)\) != profile_ \|\| !ShowsCardsFor\(browser\)\) return true;/);
});

test('the times beside the bar are painted, not labels: a label lays the sidebar out every second', () => {
  const clock = crescent('now_playing.cc').split('class NowPlayingClock')[1].split('END_METADATA')[0];
  assert.match(clock, /SchedulePaint\(\);/);
  assert.ok(!/PreferredSizeChanged|InvalidateLayout|views::Label/.test(clock));
  assert.match(crescent('now_playing.cc'), /const double told = seek_->DraggedTo\(\)\.value_or\(at\)\.InSecondsF\(\);/, 'and follow the knob while it is dragged');
});

test('a Favorite that plays shows its media where its preview would be, and keeps its icon under the notes', () => {
  const preview = crescent('site_preview.cc');
  assert.match(preview, /if \(!site && !TabShowsMediaCard\(tab\)\) return;/, 'a site with no preview too');
  assert.match(preview, /if \(TabShowsMediaCard\(pending_tab_\.get\(\)\)\) \{\s*ShowMedia\(tile\);/, 'asked when it opens');
  assert.match(preview, /if \(favorite && TabShowsMediaCard\(tab\)\) return false;/, 'and no Chromium hover card with it');
  assert.equal([...preview.matchAll(/SidebarHoverCards\(\)\.dragging\(\)/g)].length, 2, 'neither opens nor stays during a drag');
  assert.match(tabView, /crescent::ShowsPlayingNotes\(IsCrescentFavorite\(\), collapsed_,\s*tab_data_\.alert_state == tabs::TabAlert::kAudioPlaying\)/);
  const layout = added('chrome/browser/ui/views/tabs/common/tab_view_vertical_layout.cc');
  assert.match(layout, /current_alert_state == tabs::TabAlert::kAudioPlaying && TabView\(\)\.CrescentShowsNotes\(\)/);
  const notes = crescent('favorite_tile.cc').split('class PlayingNotes')[1].split('END_METADATA')[0];
  assert.match(notes, /!gfx::Animation::PrefersReducedMotion\(\) && IsDrawn\(\)/, 'nothing moves with reduced motion, or where it is not seen');
  assert.match(notes, /timer_\.Stop\(\);/);
});

test('the pointer on a row of the sidebar asks for Crescent\'s card, never for Chromium\'s as well', () => {
  for (const [call, entered] of [['RowCardHover', 'true'], ['RowCardHover', 'false']])
    assert.ok(tabView.includes(`if (IsCrescentSidebarRow()) crescent::${call}(CrescentCardRow(), GetTabInterface(), ${entered}, event.IsSynthesized());`));
  assert.ok(tabView.includes('if (IsCrescentSidebarRow()) crescent::RowCardMoved('));
  assert.match(tabView, /if \(hover_card_update_type != HoverCardUpdateType::kHover\) \{[\s\S]{0,260}crescent::CloseRowCard\(\);\s*\} else \{\s*target = nullptr;/);
  const folders = crescent('folder_views.cc');
  const pin = folders.slice(folders.indexOf('class FolderPinButton : public'), folders.indexOf('BEGIN_METADATA(FolderPinButton)'));
  assert.equal([...pin.matchAll(/RowCardHover\(CardRow\(\), tab_\.get\(\)/g)].length, 2);
  assert.match(pin, /RowCardMoved\(CardRow\(\), tab_\.get\(\)/);
  assert.ok(!/SetTooltipText\(label\)/.test(pin), 'no system tooltip beside the card');
});

test('the row card goes with a drag, a scroll, a press, a key and a menu', () => {
  assert.match(body(crescent('folder_views.cc'), 'std::unique_ptr<HoverCardDragScope> HoldHoverCardsForDrag(views::View* in_window) {'), /CloseRowCard\(\);/);
  const card = crescent('row_card.cc');
  for (const type of ['kMousePressed', 'kKeyPressed', 'kScroll', 'kMousewheel']) assert.ok(body(card, 'void Watch(views::View* row) {').includes(`ui::EventType::${type}`), type);
  assert.match(card, /\.dragging = SidebarHoverCards\(\)\.dragging\(\),\s*\.menu_open = MenuOpen\(\),\s*\.renaming = IsRenamingTab\(tab\)/);
  assert.match(card, /SetUpSidebarCardBubble\(bubble_\.get\(\)/);
  assert.match(crescent('sidebar_card.cc'), /bubble->SetCanActivate\(false\);/, 'the page keeps the keyboard');
});

test('the three cards share one look, the Space\'s, read again when the theme changes', () => {
  const look = crescent('sidebar_card.cc');
  assert.match(look, /SidebarCardLookOn\(CurrentThemeTokens\(browser_view \? browser_view->GetProfile\(\) : nullptr\), place\)/);
  for (const [file, place] of [['now_playing.cc', 'beside_ ? kFavoritesPlace : kNowPlayingPlace'], ['row_card.cc', 'place_']]) {
    const source = crescent(file);
    const changed = source.split('void OnThemeChanged() override {').find(part => part.includes('SidebarCardLookFor'));
    assert.ok(changed.slice(0, 300).includes(`look_ = SidebarCardLookFor(this, ${place});`), file);
  }
});

test('the downloads list covers all of the Now Playing card, never half of it', () => {
  assert.match(crescent('now_playing.cc'), /SetID\(kNowPlayingDockViewId\);/);
  const list = crescent('library_views.cc');
  assert.match(list, /if \(card_ && card_->GetVisible\(\)\)\s*wanted = SidebarListOverCard\(wanted, footer_top,/);
  assert.match(list, /if \(observed == card_ && starting == card_\) \{[^}]*Place\(\);/, 'also when it comes or goes under an open list');
});

test('a closed Now Playing card is let go of by a visit to the tab', () => {
  assert.match(crescent('now_playing.cc'), /entry\.dismissed = StaysDismissed\(entry\.was_playing, playing, rested, entry\.was_visited, visited, entry\.dismissed\);\s*entry\.was_playing = playing;\s*entry\.was_visited = visited;/);
});

test('Split View on the row card opens a new pane from any row, and a pin is copied, never split', () => {
  const card = crescent('row_card.cc');
  assert.match(card, /facts\.split_view = RowSplitOf\(tab\);/);
  assert.match(card, /case RowCardButton::kSplit:\s*OpenSplitPaneFromRow\(tab\);/);
  const bar = crescent('command_bar.cc');
  const open = body(bar, 'void OpenSplitPaneFromRow(tabs::TabInterface* tab) {');
  assert.ok(open.indexOf('if (!tab->IsPinned()) {') < open.indexOf('back.copies.push_back('), 'only a pin is copied');
  assert.match(open, /!IsInWindow\(browser, copy\) \|\| copy->IsPinned\(\)\) return;/);
  const discard = body(bar, 'void CommandBar::DiscardBlankPane() {');
  assert.match(discard, /for \(const auto& copy : targets_\.copies\)[\s\S]*TabCloseTypes::CLOSE_NONE/, 'Escape takes the copies away with the pane');
});

test('an open tab chosen for a new pane moves in, and a pin gives a copy', () => {
  const bar = crescent('command_bar.cc');
  assert.match(bar, /if \(mode_ == Mode::kSplitPane\) ChooseForPane\(row\.tab\);\s*else SwitchToTab\(row\.tab\);/);
  assert.match(body(bar, 'void CommandBar::ChooseForPane('), /UpdateTabInSplit\(pane->GetHandle\(\), tab->GetHandle\(\), TabStripModel::SplitUpdateType::kReplace\)/);
});

test('"New Tab Below" opens the command bar, and makes no page before one is chosen', () => {
  const patch = read('chromium/patches/0004-pinned-stash-lifecycle.patch');
  const at = patch.indexOf('+      crescent::OpenNewTabBelow(context_tab_ptr)) {');
  assert.ok(at > 0 && at < patch.indexOf('+  if (ShouldActivateWindowForContextMenuCommand(command_id) &&'), 'before the window of the row comes forward');
  assert.match(patch, /^\+      SetLabel\(GetItemCount\(\) - 1, u"New Tab Below"\);$/m);
  const bar = crescent('command_bar.cc');
  assert.ok(!/AddTabAt|Navigate\(/.test(body(bar, 'void OpenBelowWhenActive(')));
  assert.match(body(bar, 'void CommandBar::Navigate('), /if \(below && !target\) \{[\s\S]*SplitPages\(below\.get\(\)\)\.back\(\)\) \+ 1;[\s\S]*ADD_FORCE_INDEX/);
});

test('the build and the smoke know the new files', () => {
  const frame = added('chrome/browser/ui/views/frame/BUILD.gn');
  for (const file of ['sidebar_card.cc', 'row_card.cc']) assert.ok(frame.includes(`"//crescent/${file}"`), file);
  const smoke = crescent('sidebar_policy_smoke.cc');
  for (const pass of ['NOW_PLAYING_PASS', 'SIDEBAR_CARD_LOOK_PASS', 'PLAYING_NOTES_PASS', 'ROW_CARD_PASS']) assert.ok(smoke.includes(pass), pass);
});
