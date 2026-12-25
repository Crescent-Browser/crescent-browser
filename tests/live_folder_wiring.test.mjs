// Copyright 2026 Crescent Authors. MIT License.
// Source guards for how the browser is wired to the Live Folder engine (crescent/live_folder_engine.h). live_script_smoke runs the engine with stand-ins for the
// windows and the runner; these check the places in the browser that call it. The browser cannot be built on every machine that runs these tests.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = (name) => readFileSync(resolve(root, 'chromium/crescent', name), 'utf8').replace(/\r\n/g, '\n');
/** The text from `from` to the first `to` after it. */
const between = (text, from, to) => {
  const start = text.indexOf(from);
  const end = text.indexOf(to, start + from.length);
  assert.ok(start >= 0 && end > start, `${from} ... ${to} is where the test expects it`);
  return text.slice(start, end);
};

const adapter = read('live_folders.cc');
const services = read('settings_services.cc');
const spaces = read('space_menu.cc');
const pins = read('window_pins.cc');
const phone = read('phone_sync_apply.cc');

test('a pin the person unpins is told to the Live Folders, and only there', () => {
  assert.match(pins, /SnapshotRemove\(profile, truth\.identity, note\.why\.value_or\(removals::Why::kPersonDeleted\)\);[^\n]*\n(\s*\/\/[^\n]*\n)*\s*NoteLiveItemRemoved\(profile->GetPrefs\(\), truth\.identity\);/);
  assert.equal(pins.match(/NoteLiveItemRemoved\(/g).length, 1);
});

test('every deletion of a folder or a Space dismisses the entries of its script folders', () => {
  const folder = between(spaces, 'const std::vector<std::string> live_ids = LiveScriptIdsOfFolders(', 'return true;');
  assert.match(folder, /DismissLiveScripts\(prefs, live_ids\);/);
  const space = between(spaces, 'void DeleteSpaceOf(Window window', '\nvoid DeleteSpace(Window window');
  const ids = space.indexOf('LiveScriptIdsOfSpace(folders, id)');
  const removed = space.indexOf('RemoveSpace(registry, folders, id)');
  const dismissed = space.indexOf('DismissLiveScripts(prefs, live_ids)');
  const saved = space.indexOf('SetSidebarFolders(prefs, std::move(folders), why);');
  assert.ok(ids > 0 && ids < removed, "the ids are read before the Space's folders go");
  assert.ok(dismissed > removed && dismissed < saved, 'and dismissed before the folders are saved');
});

test('the timer ticks every minute, the switch and the file are followed', () => {
  assert.match(services, /live_timer_\.Start\(FROM_HERE, base::Minutes\(1\), [\s\S]{0,200}?crescent::TickLiveFolders\(browser\.get\(\)\)/);
  assert.match(between(services, 'class ProgramsSwitchWatch', 'void Stop()'), /SetAllowed\([\s\S]*LiveProgramsSwitchChanged\(\);/);
  assert.match(between(services, 'live_file_subscription_ =', 'PostDelayedTask'), /crescent::RefreshLiveFolders\(window\.get\(\)\)/);
});

test("the last window of a Profile closing cancels that Profile's runs, and a private window is never the browser's Profile", () => {
  assert.match(adapter, /windows_\.Observe\(GlobalBrowserCollection::GetInstance\(\)\)/);
  const closed = between(adapter, 'void OnBrowserClosed(', '\n  }\n');
  assert.match(closed, /if \(browser != closed\) return;\n\s*\}\n\s*engine_\.LastWindowClosed\(KeyOf\(closed->GetProfile\(\)\)\);/);
  assert.match(between(adapter, 'bool CanRunLiveFolders(', '\n}'), /TYPE_NORMAL && !window->GetProfile\(\)->IsOffTheRecord\(\)/);
  for (const method of ['ProfileKeys() override', 'FindProfile(const std::string& key) override']) {
    assert.match(between(adapter, method, '\n  }\n'), /CanRunLiveFolders\(browser\)/);
  }
});

test('programs go to the script runner, and a fill closes its own pins as its own', () => {
  assert.match(adapter, /ScriptRunner::Get\(\)\.Run\(std::move\(request\), std::move\(done\)\)/);
  assert.match(adapter, /ScriptRunner::Get\(\)\.Cancel\(run\)/);
  assert.match(adapter, /ScriptRunner::Get\(\)\.StartRefusal\(\)/);
  const close = between(adapter, 'void ClosePin(', '\n  }\n');
  assert.ok(close.indexOf('ForgetPinWhenClosed(') > 0 && close.indexOf('ForgetPinWhenClosed(') < close.indexOf('CloseWebContentsAt('));
  // config-status.json says why a program does not run, on a system that runs none too.
  assert.match(read('live_folder_file_entries.cc'), /LiveProgramEntries\(resolved_, ScriptRunner::Get\(\)\.StartRefusal\(\)/);
});

test('a pin removed or unpinned on another device is told to the Live Folders', () => {
  for (const [from, to] of [['bool RemovePin(', '\n  }\n'], ['bool UnpinPin(', '\n  }\n']]) {
    assert.match(between(phone, from, to), /ForgetRetainedPin\(place\.profile, \*raw, why_\);[\s\S]*?NoteLiveItemRemoved\(prefs, \*raw\);/);
  }
});

test('the engine sees a Favorite as outside every folder, and the pins where they are now', () => {
  assert.match(between(adapter, 'std::vector<LiveTab> Tabs() override', '\n  }\n'), /IsFavorite\(contents\) \? std::string\(\) : TabFolder\(contents\), tab->IsPinned\(\), IsStashed\(contents\)/);
  const kept = between(adapter, 'std::vector<LiveKeptPin> KeptPins() override', '\n  }\n');
  assert.match(kept, /FlushPinSync\(\);[\s\S]*RetainedProfilePins\(profile_\)/);
  assert.match(kept, /pin\.favorite \? std::string\(\) : pin\.folder/);
});

test('the Space menu offers an entry where its folder would be made', () => {
  assert.match(between(spaces, 'void AddLiveFileEntries(', '\n  }\n'), /if \(!OffersLiveEntry\(entry, profile_name, registry, folders, space_\)\) continue;/);
});

test('Delete Space with Move dismisses the entries whose folders arrive as plain folders, only once every move was made', () => {
  const move = between(spaces, 'void DeleteSpaceMoving(', '\nvoid DeleteSpaceAsked(');
  const kept = move.indexOf('if (!MayRemoveSourceSpace(not_moved))');
  const dismissed = move.indexOf('DismissLiveScripts(prefs, LiveScriptIdsOfSpace(original_folders, id));');
  const saved = move.indexOf('SetSidebarFolders(prefs, std::move(folders), removals::Why::kPersonDeleted);');
  assert.ok(kept > 0 && dismissed > kept && saved > dismissed);
});

test('Delete Space with Move gives a feed folder its feed back only once every tab has moved, and never a program folder', () => {
  const move = between(spaces, 'void DeleteSpaceMoving(', '\nvoid DeleteSpaceAsked(');
  const staged = move.indexOf('auto staged = FoldersWithOriginalsOf(folders, original_folders, id);');
  const half = move.indexOf('if (!MayRemoveSourceSpace(not_moved))');
  const stopped = move.indexOf('return;', half);
  const feeds = move.indexOf('KeepMovedFeeds(original_folders, *renamed, folders);');
  const saved = move.indexOf('SetSidebarFolders(prefs, std::move(folders), removals::Why::kPersonDeleted);');
  assert.ok(staged > 0 && staged < half, 'what stands beside the old folders while the tabs move is plain');
  assert.ok(feeds > stopped && saved > feeds, 'the feed comes back after the last way out and before the save');
  assert.equal(move.match(/KeepMovedFeeds\(/g).length, 1);
  const helper = between(read('space_operations.h'), 'inline void KeepMovedFeeds(', '\n}\n');
  assert.match(helper, /if \(!old \|\| !old->Find\(kLiveFeedKey\)\) continue;/);
  assert.match(helper, /\{kLiveFeedKey, kLiveItemsKey, kLiveClosedKey, kLiveUpdatedKey\}/);
});

// The deletions above are the only ones there are: what sync applies goes through the same functions, so it dismisses as the menu does.
test('a folder or a Space that sync deletes goes through the functions that dismiss', () => {
  const folder = between(phone, 'bool RemoveFolder(', '\n  }\n');
  assert.match(folder, /return DeleteFolderNow\(place\.profile, \*raw, why_, must_be_empty\);/);
  assert.doesNotMatch(folder, /SetDict\(/);
  const space = between(phone, 'bool RemoveSpace(', '\n  }\n');
  assert.match(space, /return RemoveLastSpaceNow\(\*from, \*raw, why_, must_be_empty, std::move\(unchanged\)\);/);
  assert.match(space, /RemoveSpaceNow\(\*window, \*raw, why_, must_be_empty, into\);/);
  assert.doesNotMatch(space, /SetDict\(/);
  assert.match(between(spaces, 'void RemoveSpaceNow(', '\n}\n'), /DeleteSpace\(window->GetWeakPtr\(\), space_id, into, why, only_if_empty\);/);
  assert.match(spaces, /void DeleteSpace\(Window window, std::string id, std::string keep_in, removals::Why why, bool only_if_empty\) \{ DeleteSpaceOf\(/);
  // A Profile's last Space: the window moves away first, then it is the same deletion.
  assert.match(between(spaces, 'bool RemoveLastSpaceNow(', '\n}\n'), /DeleteLastSpace\(window->GetWeakPtr\(\), space_id, why, only_if_empty, std::move\(unchanged\)\);/);
  assert.match(between(spaces, 'void DeleteLastSpace(Window window, std::string id, removals::Why why, bool only_if_empty, base::RepeatingCallback<bool()> unchanged) {', '\n}\n'), /&FinishLastSpaceDeletion/);
  assert.match(between(spaces, 'void FinishLastSpaceDeletion(', '\n}\n'), /DeleteLastSpaceFrom\(from, deletion->id, notice, deletion->why, deletion->only_if_empty\);/);
  // A Profile none of whose windows is on screen: sync's deletion goes where the Space is, through the same function.
  assert.match(between(spaces, 'void DeleteLastSpace(Window window, std::string id, removals::Why why, bool only_if_empty, base::RepeatingCallback<bool()> unchanged) {', '\n}\n'), /if \(unchanged\.Run\(\)\) DeleteLastSpaceFrom\(window\.get\(\), id, \/\*notice=\*\/nullptr, why, only_if_empty\);/);
  assert.match(between(spaces, 'void DeleteLastSpaceFrom(', '\n}\n'), /DeleteSpaceOf\(from->GetWeakPtr\(\), id, std::string\(\), \/\*last=\*\/true, why, only_if_empty\);/);
});

test('a stored item the person took stays closed, and one they put back keeps its title', () => {
  const state = read('live_script_state.cc');
  const apply = between(state, 'std::optional<LiveApplied> ApplyLiveItems(', '\n}\n');
  assert.match(apply, /config::LiveClosedAfter\(applied\.closed, applied\.plan\)\) still_closed\.Append\(identity\);/);
  const engine = read('live_folder_engine.cc');
  const retitle = between(engine, 'if (script && !plan.retitled.empty()) {', 'window->RetitleUnopened(');
  assert.match(retitle, /for \(const std::string& identity : applied->closed\) titles\.erase\(identity\);/);
  // Nor is it the program's where sync looks: a closed item is published.
  assert.match(read('phone_sync_collect.cc'), /identity && !identity->empty\(\) && !closed\.contains\(\*identity\)/);
});

test('the switch reaches the engine as a posted task, and its first look waits for the file', () => {
  const posted = between(adapter, 'void LiveProgramsSwitchChanged() {', '\n}\n');
  assert.match(posted, /PostTask\(FROM_HERE, base::BindOnce\(\[\] \{ ChromeLiveFolders::Get\(\)\.engine\(\)\.SwitchChanged\(\); \}\)\)/);
  const engine = read('live_folder_engine.cc');
  const look = between(engine, 'void LiveFolderEngine::SwitchChanged() {', '\n}\n');
  assert.match(look, /if \(!before && !LiveFolderFileEntries::Get\(\)\.loaded\(\)\) return;/);
  // The status counts what the folder shows, not what the person took out.
  assert.match(engine, /status\.items = static_cast<int>\(config::LiveItemsNotClosed\(LiveStoredItemsOf\(\*record\), LiveClosedOf\(\*record\)\)\.size\(\)\);/);
});

// ---- Live rows: how a script folder's items are drawn and handled (crescent/live_row_policy.h). The rules run in live_script_smoke and sidebar_policy_smoke. ----

const views = read('folder_views.cc');
const closing = read('split_close.cc');
const keys = read('keyboard_parity.cc');
const windowPins = read('window_pins.cc');
const patch = (name) => readFileSync(resolve(root, 'chromium/patches', name), 'utf8').replace(/\r\n/g, '\n');

test("a live row has its own menu, and Cmd+D keeps it as a pin before anything else the key does", () => {
  const menu = between(views, 'void ShowContextMenuForViewImpl(views::View*, const gfx::Point& point,\n      ui::mojom::MenuSourceType source) override {\n    if (!window_ || !tab_', '\n  }\n');
  assert.match(menu, /if \(!IsLiveRow\(tab_\.get\(\)\)\) \{\s*ShowFolderPinContext\(tab_\.get\(\), point, source\);\s*return;\s*\}/);
  assert.match(menu, /std::make_unique<LiveRowMenu>/);
  const pinTab = between(patch('0004-pinned-stash-lifecycle.patch'), 'Cmd+D on a live row of a Live Folder is Keep as Pin', 'chrome::PinTab(bwi);');
  assert.match(pinTab, /if \(crescent::KeepActiveLiveRowAsPin\(bwi\)\) \{\n\+\s*return;/);
  assert.ok(pinTab.includes('crescent::ToggleFavorite(bwi, tab);'), 'the live row is asked about first');
  // With a selection, the row is kept and the command goes on when a selected tab is left to pin.
  const active = between(adapter, 'bool KeepActiveLiveRowAsPin(', '\n}\n');
  assert.match(active, /KeepLiveRowAsPin\(tab\);[\s\S]*if \(each->IsSelected\(\)\) pinned\.push_back\(each->IsPinned\(\)\);[\s\S]*const bool goes_on = PinCommandGoesOn\(pinned\);[\s\S]*return !goes_on;/);
});

test('the menu bar says Keep as Pin for a live row, and takes its own name back for any other tab', () => {
  const item = between(patch('0007-macos-shell-integration.patch'), 'Crescent: on a live row of a Live Folder Pin Tab is Keep as Pin', 'break;');
  assert.match(item, /if \(crescent::IsLiveRow\(model->GetActiveTab\(\)\)\) \{\n\+\s*result->new_toggle_state = false;\n\+\s*result->new_title\.emplace\(u"Keep as Pin"\);\n\+\s*\} else \{\n\+\s*result->new_title\.emplace\(l10n_util::GetStringUTF16\(IDS_PIN_TAB_MAC\)\);/);
});

test('no menu puts a live row into a split view', () => {
  assert.match(patch('0006-sidebar-and-window-views.patch'), /\+bool CanAddTabToActiveSplit\(tabs::TabInterface\* tab\) \{\n\+[^\n]*\|\| IsLiveRow\(tab\)\) return false;/);
  // The tab menu's other two: a new split with the current tab, and Swap with split view.
  assert.match(patch('0004-pinned-stash-lifecycle.patch'), /\(crescent_active_split_size > 2 \|\| crescent::IsLiveRow\(tab_interface_\.get\(\)\)\)\) \{\n\+[^\n]*\n\+\s*\} else if \(!context_tab_ptr->IsSplit\(\)\) \{/);
});

test("a live row's ✕ is Remove, and neither it nor the fill's close leaves an Archive entry", () => {
  const remove = between(closing, 'void RemovePinNow(', 'bool RemovePinFromRow(');
  const live = remove.indexOf('RemoveLiveRow(row.get());\n    return;');
  assert.ok(live >= 0 && live < remove.indexOf('ArchiveAtSavedURL('), 'a live row is removed before anything is archived');
  const close = between(adapter, 'void ClosePin(size_t index) override {', '\n  }\n');
  assert.match(close, /model->CloseWebContentsAt\(at, TabCloseTypes::CLOSE_NONE\);/);
  // Room is made where the engine asks for it, once it knows it removes: not before the engine is asked.
  assert.doesNotMatch(between(adapter, 'bool RemoveLiveRow(', '\n}\n'), /CLOSE_CREATE_HISTORICAL_TAB|ArchiveAtSavedURL|CloseTab\(|ShowBlankAfterTabClose|EnsureSpaceSurvivor/);
  assert.match(between(adapter, 'void MakeRoomFor(', '\n  }\n'), /ShowBlankAfterTabClose\(window_\.get\(\)\);\s*else EnsureSpaceSurvivor\(window_\.get\(\), leaving\);/);
});

// No other computer has a program's rows, so none could have removed them first: they do not keep a folder that another computer deleted.
test('a folder that another computer deleted goes though its program filled it', () => {
  const holds = between(spaces, 'bool FolderHoldsSharedContentImpl(', '\n}\n');
  assert.match(holds, /const std::vector<std::string> rows = LiveRowsOfFolder\(folders, folder_id\);/);
  assert.match(holds, /any_of\(contents->tabs, [^\n]*shared\(TabArchiveIdentity\(tab\.get\(\)\)\)/);
  assert.match(holds, /CollectTablessPins\([^\n]*shared\(spec\.identity\)/);
});

test('Keep as Pin gives the page a new identity, and the old one goes from every window', () => {
  const make = between(adapter, 'std::string MakeOwnPin(size_t index) override {', '\n  }\n');
  const renewed = make.indexOf('RenewIdentity(contents);');
  const placed = make.indexOf('PlaceAtEndOfOwnPins(tab);');
  const told = make.indexOf('NotifyPinChanged(contents, PinChangeKind::kPinnedHere);');
  assert.ok(renewed >= 0 && placed > renewed && told > placed, 'renewed, moved, then reported');
  assert.match(between(adapter, 'void DropPin(const std::string& identity) override {', '\n  }\n'), /ForgetRetainedPin\(profile_, identity, removals::Why::kPersonDeleted\);[^\n]*\s*NotifyPinGone\(profile_, identity\);/);
  const gone = between(windowPins, 'void NotifyPinGone(', '\n}\n');
  assert.match(gone, /notes\.push_back\(\{profile->GetWeakPtr\(\), nullptr, std::move\(facts\), PinChangeKind::kGone\}\);\s*PostFlush\(/);
  // Every report waits by the queue rule live_script_smoke runs, so none takes the place of a waiting "gone".
  assert.match(between(windowPins, 'void NotifyPinChanged(content::WebContents* contents, PinChangeKind kind) {', '\n}\n'), /PinNote note\{[^]*QueuePinReport\(Notes\(\), std::move\(note\)/);
  // The engine lets the other windows' copies go itself, as the pass lets a copy go.
  assert.match(between(adapter, 'void LetGoOfCopy(size_t index, bool keep_page) override {', '\n  }\n'), /LetGoOfPinCopy\(contents, keep_page\);/);
  assert.match(between(windowPins, 'void LetGoOfPinCopy(', '\n}\n'), /LetCopyGo\(window, tab, TabArchiveIdentity\(contents\), keep_page, \/\*gone=\*\/true\);/);
  assert.equal(between(windowPins, 'void FlushNotes() {', 'The pins to add, a batch').match(/LetCopyGo\(/g).length, 2);
  const go = between(windowPins, 'bool LetCopyGo(', '\n}\n');
  assert.match(go, /\+\+watch->adding;[\s\S]*RenewIdentity\(tab->GetContents\(\)\);\s*model->SetTabPinned\(index, false\);\s*\} else \{\s*model->CloseWebContentsAt\(index, TabCloseTypes::CLOSE_NONE\);/);
});

test('the other commands of a pin do nothing on a live row', () => {
  const refuses = (text, from, to, command) => assert.match(between(text, from, to), new RegExp(`LiveRowRefuses\\(tab, PinCommand::${command}\\)`), `${from} refuses ${command}`);
  refuses(views, 'PinFolderChoices(tabs::TabInterface* tab) {', 'return choices;', 'kMove');
  refuses(views, 'bool CanSnoozeTab(', '\n}', 'kSnooze');
  refuses(views, 'bool CanMoveTabsTo(', '\n}', 'kMove');
  refuses(views, 'bool ToggleFolderSelection(', 'std::vector<bool> selected;', 'kSelect');
  refuses(views, 'bool ExtendSelectionInSidebar(', 'if (add) {', 'kSelect');
  assert.match(keys, /!tab->IsSplit\(\) && !LiveRowRefuses\(tab, PinCommand::kFavorite\);/);
  // A double click renames a pin in its row; a live row's name is its program's.
  assert.match(between(views, 'tabs::TabInterface* RenameTab() override {', 'gfx::Rect RenameArea()'), /if \(LiveRowRefuses\(tab_\.get\(\), PinCommand::kEdit\)\) return nullptr;/);
  assert.match(between(read('row_rename.cc'), 'void Apply(', 'SetPinName('), /if \(LiveRowRefuses\(tab, PinCommand::kEdit\)\) return;/);
  const windows = patch('0006-sidebar-and-window-views.patch');
  assert.match(windows, /if \(!CanMoveTabToSpace\(tab\) \|\| IsLiveRow\(tab\)\) return result;/);
  assert.match(windows, /\.live = IsLiveRow\(tab\)\};/);
  assert.match(patch('0004-pinned-stash-lifecycle.patch'), /crescent::IsPinMenuCommand\(command\)\) \{\n[^\n]*==\s*TabStripModel::kNoTab \|\|\n\+\s*crescent::IsLiveRow\(tab_interface_\.get\(\)\)\)/);
});

test('live rows are listed after the own pins everywhere they are listed, and take no part in the order by hand', () => {
  for (const [from, to] of [['void AppendList(views::View* group', 'base::WeakPtr<BrowserWindowInterface> window_;'], ['void AppendOutlineList(', 'std::u16string SpaceOutlinePinTitle']]) {
    const list = between(views, from, to);
    assert.match(list, /TakeLiveRows\(rows, LiveRowsOfFolder\(/);
    assert.match(list, /for \(const auto& (row|pages) : live_rows\) append_(row|pin)\((row|pages)\);/);
  }
  assert.match(between(views, 'std::string BlockKey(', 'return key;'), /for \(const std::string& live : LiveRowsOf\(\*folder\)\) key \+= ":l" \+ live;/);
  assert.match(between(views, 'std::vector<SourceItem> OutlineOrder(', 'return order;'), /if \(IsLiveRow\(tab\)\) continue;/);
  assert.match(between(views, 'bool PlaceRowInSpace(', 'auto draft ='), /DropWithLiveRows\(IsLiveRow\(tab\), from_list, place\.list, false\) == LiveRowDrop::kRefused\) return false;/);
  const drag = between(views, 'RowDragTarget ResolveRowDragTarget(', '\nvoid ShowRowDragTarget(');
  assert.match(drag, /if \(live_drop == LiveRowDrop::kRefused\) return RowDragTarget\(\);/);
  // No page joins a live row, and a live row joins none: every join asks row_join.cc.
  const join = read('row_join.cc');
  assert.match(between(join, 'std::vector<JoinPage> DraggedFacts(', 'return pages;\n}'), /LiveRowRefuses\(tab, PinCommand::kJoinSplit\)\) return \{\};/);
  assert.match(between(join, 'RowJoin RowJoinFor(', '\n}'), /LiveRowRefuses\(target, PinCommand::kJoinSplit\)\) return RowJoin::kNo;/);
});
