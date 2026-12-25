// Copyright 2026 Crescent Authors. MIT License.
// Source guards for "Sync my customizations" in the browser: what no smoke without Chromium's build can see. Who may name the actions and write the switch is
// entry_sync_callers_test.py, what a pass does is entry_host_test.cc and entry_sync_smoke.cc, and the whole of it is tools/chromium-entry-sync-live-smoke.mjs.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const code = text => text.replace(/^\s*\/\/.*$/gm, '').replace(/\s\/\/ .*$/gm, '');
const settings = code(read('chromium/crescent/settings_view.cc'));
const browser = code(read('chromium/crescent/theme_sync_browser.cc'));
const glue = code(read('chromium/crescent/config_sync_glue.cc'));
const service = code(read('chromium/crescent/config_service.cc'));
const host = code(read('chromium/crescent/entry_sync_host.cc'));
const entries = code(read('chromium/crescent/config_entries.cc'));
const phone = code(read('chromium/crescent/phone_sync.cc'));
const hub = code(read('chromium/crescent/sync_hub_service.cc'));
const replica = code(read('chromium/crescent/sync_replica_service.cc'));
const body = (text, from, end = '\n  }\n') => {
  const at = text.indexOf(from);
  assert.ok(at >= 0, from);
  return text.slice(at, text.indexOf(end, at));
};
const inOrder = (text, ...parts) => {
  let at = -1;
  for (const part of parts) {
    const next = text.indexOf(part, at + 1);
    assert.ok(next > at, 'missing or out of order: ' + part);
    at = next;
  }
};
const card = body(settings, 'void EntrySyncCard() {');

test('the card is not in a private or Guest window, and comes first of all to that question', () => {
  assert.match(card, /^void EntrySyncCard\(\) \{\n\s*if \(browser_->GetProfile\(\)->IsOffTheRecord\(\) \|\| browser_->GetProfile\(\)->IsGuestSession\(\)\) return;/);
  assert.equal(settings.match(/\bEntrySyncCard\(\);/g).length, 2, 'the Account page of macOS and the one of the others');
  assert.equal(settings.match(/ThemeSyncCard\(\);\n(?:#if !BUILDFLAG\(IS_WIN\)\n)?\s*EntrySyncCard\(\);/g).length, 2, 'under theme sync, whose subscription draws the page anew for both');
  assert.match(body(browser, 'void Changed() {'), /subscribers_\.Notify\(\);/);
  assert.match(browser, /entry_changes_ = entries_->Subscribe\(base::BindRepeating\(&ThemeSync::Changed,/);
});

test('the switch is a row of Settings that writes Local State, and is never disabled while it is on', () => {
  inOrder(card, 'Bool(card, kEntrySyncSwitchName, local, kSyncCustomizationsPref)', 'EntrySyncUnavailableReason()', 'if (!local->GetBoolean(kSyncCustomizationsPref)) toggle->SetEnabled(false);');
  assert.equal(card.match(/SetEnabled/g).length, 1);
  assert.match(settings, /if \(std::string_view\(name\) == kProgramsAllowedPref \|\| std::string_view\(name\) == kSyncCustomizationsPref\) prefs = g_browser_process->local_state\(\);/);
});

test('each button answers for the entries that are drawn above it', () => {
  // EntriesAsked, the text and both buttons have the same list, so what the person read is what is answered.
  for (const [question, here, theirs, hereId, theirsId] of [['kDiffers', 'Use this computer’s', 'Use the others’', 'UseHere', 'UseOthers'], ['kGone', 'Remove on all computers', 'Put them back', 'Remove', 'PutBack']]) {
    const part = body(card, `EntriesAsked(state, Question::${question}, kind); !asked.empty()`, '\n        }\n');
    inOrder(part, 'EntryQuestionText(asked)');
    const button = (label, use_here, id) => assert.ok(part.includes(`u"${label}", EntrySyncAnswer(asked, /*use_here=*/${use_here})), at + kEntrySync${id}ViewId, asked);`), label);
    button(here, true, hereId);
    button(theirs, false, theirsId);
    assert.equal(part.match(/EntrySyncButton\(Action\(/g).length, 2);
    assert.equal(part.match(/Action\(/g).length, 2);
  }
  assert.equal(settings.match(/EntrySyncAnswer\(/g).length, 6, 'and nothing else answers but the two buttons of a command');
  // Each kind asks for itself, with buttons of its own.
  inOrder(card, 'int at = 0;', '{sync::EntryKind::kSetting, sync::EntryKind::kRule, sync::EntryKind::kMenu, sync::EntryKind::kPanel, sync::EntryKind::kWidget, sync::EntryKind::kMode}) {', 'Question::kDiffers, kind)', 'Question::kGone, kind)', 'at += kEntrySyncFileViewIds;');
  assert.match(card, /const bool paused = state\.on && \(state\.paused \|\| link_state\.move_unconfirmed\);\n\s*if \(!paused\) \{/, 'no question while the link is');
  assert.doesNotMatch(card, /\.left\b|\.value\b/, 'the files and values are named by the core\'s texts');
});

test('each command that waits is shown whole, with its own two buttons, and its words are looked at again at the click', () => {
  const now = body(settings, 'std::vector<ShownCommand> CommandsNow('), commands = body(settings, 'void CommandRows(');
  inOrder(now, 'service->merged(config::kLocalCommandsFileName)', 'const size_t from = commands_from_ < asked.size() ? commands_from_ : 0;', 'i < std::min(asked.size(), from + static_cast<size_t>(kEntrySyncCommandsShown))',
    'const config::CommandWord word = WordInTheWay(entry);', 'sync::CardOfEntryCommand(entry, word, keys && config::NamesCommand(*keys, entry.id),', 'commands ? config::LocalCommandHere(local, commands->entries, entry.id) : config::LocalCommand::kNone, CommandSiteNormalizer())');
  inOrder(body(settings, 'void SyncedCommands('), 'sync::EntryCommandsAsked(state)', 'if (commands_from_ >= asked.size()) commands_from_ = 0;', 'commands_shown_ = CommandsNow(asked);', 'commands_from_row_ = card->children().size();', 'CommandRows(card, asked.size());',
    'command_rows_ = card->children().size() - commands_from_row_;');
  inOrder(commands, 'for (const auto& [entry, shown] : commands_shown_) {', 'for (const std::string& line : shown.lines) Note(card, base::UTF8ToUTF16(line));', 'if (!shown.take.empty()) {', '&SettingsView::TakeSyncedCommand, weak_.GetWeakPtr(), entry)', 'EntrySyncAnswer({entry}, /*use_here=*/true)');
  assert.doesNotMatch(commands, /\.value\b|record_value/, 'what it does is told by the core\'s lines');
  const take = body(settings, 'void TakeSyncedCommand(');
  inOrder(take, 'if (WordInTheWay(entry).taken == config::CommandWord::Taken::kNo) {', 'EntrySyncAnswer({entry}, /*use_here=*/false).Run();', '} else {', 'QueueSelect(kPageAccount);');
  const word = body(settings, 'config::CommandWord WordInTheWay(');
  inOrder(word, 'if (!commands || !menus) return config::CommandWord{config::CommandWord::Taken::kNotKnown,', 'config::TakenWord(*command, SearchWordsNow(), commands->entries, menu_words, as_the_bar)');
  // As the command bar compares, and with the command of each menu entry.
  assert.match(word, /as_the_bar = \[\]\(std::string_view word\) \{ return base::UTF16ToUTF8\(CommandBarFold\(base::UTF8ToUTF16\(word\)\)\); \};/);
  assert.match(word, /menu_words\.push_back\(\{alias, node\.command\}\);/);
  assert.match(code(read('chromium/crescent/shared_files_dialog.cc')), /SearchWordsNow\(\) \{ return FactsNow\(\)\.search_keywords; \}/);
  inOrder(card, 'if (!paused) {', 'SyncedCommands(card, state);', 'EntryLines(state)');
  assert.equal(settings.match(/\bSyncedCommands\(/g).length, 3, 'in that card only, and in its update');
  assert.match(card, /A command from another computer waits until you add it here\./);
});

test('the card is drawn again when the words of the search engines are known', () => {
  inOrder(body(settings, 'void SyncedCommands('), 'if (!asked.empty()) {', 'FollowSearchWords();', 'FollowCommandFiles();', 'CommandsNow(asked)');
  const wait = body(settings, 'void FollowSearchWords(');
  inOrder(wait, 'manager->GetLoadedProfiles()', 'if (!engines->loaded()) search_words_loaded_.push_back(engines->RegisterOnLoadedCallback(base::BindOnce(&SettingsView::CommandsMayDiffer, weak_.GetWeakPtr())));',
    'search_engines_watched_.push_back(std::make_unique<SearchEnginesWatch>(engines, base::BindOnce(&SettingsView::CommandsMayDiffer, weak_.GetWeakPtr())));');
  // Those of every open Profile that change, and none that has gone.
  const watch = settings.slice(settings.indexOf('class SearchEnginesWatch : public TemplateURLServiceObserver'), settings.indexOf('class SettingsView : public views::View'));
  assert.match(watch, /void OnTemplateURLServiceChanged\(\) override \{\s*if \(changed_\) std::move\(changed_\)\.Run\(\);/);
  assert.match(watch, /void OnTemplateURLServiceShuttingDown\(\) override \{ observation_\.Reset\(\); \}/);
  assert.match(body(settings, 'void CommandsMayDiffer('), /if \(section_ == kPageAccount && !commands_shown_\.empty\(\)\) \{\s*base::SingleThreadTaskRunner::GetCurrentDefault\(\)->PostTask\(FROM_HERE, base::BindOnce\(&SettingsView::UpdateCommands, weak_\.GetWeakPtr\(\)\)\);/);
  // A Profile that is opened later, and one that is deleted.
  assert.match(body(settings, 'void OnProfileAdded(Profile* profile) override {'), /CommandsMayDiffer\(\);/);
  assert.match(body(settings, 'void OnProfileWasRemoved(const base::FilePath& path, const std::u16string&) override {'), /CommandsMayDiffer\(\);/);
  inOrder(settings, 'commands_shown_.clear();', 'FollowNothing();', 'body_->RemoveAllChildViews();');
  inOrder(body(settings, 'void FollowNothing('), 'search_words_loaded_.clear();', 'search_engines_watched_.clear();', 'command_files_ = base::CallbackListSubscription();');
});

test('and when a file of the config folder changes: what local/commands.jsonc does with the id is on the card', () => {
  assert.match(body(settings, 'void FollowCommandFiles('), /command_files_ = service->Subscribe\(base::BindRepeating\(&SettingsView::CommandsMayDiffer, weak_\.GetWeakPtr\(\)\)\);/);
});

test('only the rows of the commands are made again, and only when they would say something else', () => {
  const update = body(settings, 'void UpdateCommands(');
  inOrder(update, 'FollowNothing();', 'if (CommandsNow(sync::EntryCommandsAsked(state)) == commands_shown_) {', 'FollowSearchWords();', 'FollowCommandFiles();', 'return;', '= FocusedCommand();',
    'for (size_t i = 0; i < command_rows_; ++i) card->RemoveChildViewT(card->children()[first].get());', 'SyncedCommands(card, state);', 'card->ReorderChildView(card->children()[first], card->children().size() - 1);', 'commands_from_row_ = first;',
    'FocusEntrySync(ControlOfCommand(focused));');
  assert.doesNotMatch(update, /QueueSelect|RemoveAllChildViews|\bSelect\(/, 'the page is not built again: a field keeps the focus and what was typed');
});

test('every command that waits can be reached, a few at a time', () => {
  const commands = body(settings, 'void CommandRows(');
  inOrder(commands, 'if (asked <= static_cast<size_t>(kEntrySyncCommandsShown)) return;', 'const size_t end = commands_from_ + commands_shown_.size();', 'const bool last = end == asked;', 'last ? u"Show the first ones" : u"Show the next ones"', '&SettingsView::ShowMoreCommands, weak_.GetWeakPtr(), last ? size_t{0} : end)', 'more->SetID(kEntrySyncMoreCommandsViewId);');
  inOrder(body(settings, 'void ShowMoreCommands('), 'commands_from_ = from;', 'QueueSelect(kPageAccount);');
  inOrder(settings, 'body_->GetViewByID(kEntrySyncMoreCommandsViewId); more && more->HasFocus()) entry_sync_focused = kEntrySyncMoreCommandsViewId;', 'if (moved) commands_from_ = 0;', 'body_->RemoveAllChildViews();');
});

test('a button of a command keeps the focus only while its own question is there', () => {
  const header = read('chromium/crescent/workspace_commands.h');
  const number = name => Number(header.match(new RegExp(`inline constexpr int ${name} = (\\d+);`))[1]);
  assert.equal(number('kEntrySyncCommandViewId'), number('kEntrySyncLastViewId') + 1);
  assert.equal(number('kEntrySyncMoreCommandsViewId'), number('kEntrySyncCommandViewId') + 2 * number('kEntrySyncCommandsShown'), 'behind the buttons of the last command');
  inOrder(settings, 'command_focused = moved ? std::pair<int64_t, int>() : FocusedCommand();', 'commands_shown_.clear();', 'body_->RemoveAllChildViews();', 'entry_sync_focused = ControlOfCommand(command_focused);');
  assert.match(body(settings, 'std::pair<int64_t, int> FocusedCommand('), /control->HasFocus\(\)\) return \{commands_shown_\[i \/ 2\]\.entry\.question_id, /);
  assert.match(body(settings, 'int ControlOfCommand('), /place == commands_shown_\.end\(\) \? kEntrySyncSwitchViewId :/);
});

test('the focus stays on the control that has it, or goes to the switch, and an answer says what it is for', () => {
  const ids = ['Switch', 'UseOthers', 'UseHere', 'Remove', 'PutBack'].map(name => `kEntrySync${name}ViewId`);
  const numbers = ids.map(id => read('chromium/crescent/workspace_commands.h').match(new RegExp(`inline constexpr int ${id} = (\\d+);`))[1]);
  assert.deepEqual(numbers.map(Number), [2248, 2249, 2250, 2251, 2252], 'the switch, then the four of a kind');
  assert.match(read('chromium/crescent/workspace_commands.h'), /kEntrySyncFileViewIds = 4;\ninline constexpr int kEntrySyncLastViewId = 2272;/, 'six kinds');
  assert.match(body(settings, 'void EntrySyncButton('), /button->SetID\(id\);\n\s*button->GetViewAccessibility\(\)\.SetDescription\(base::UTF8ToUTF16\(sync::EntryAnswerDescription\(asked\)\)\);/);
  inOrder(card, 'Bool(card, kEntrySyncSwitchName', 'toggle->SetID(kEntrySyncSwitchViewId);');
  inOrder(settings, 'for (int id = kEntrySyncSwitchViewId; id <= kEntrySyncLastViewId; ++id) {', 'moved ? nullptr : body_->GetViewByID(id);', 'if (control && control->HasFocus()) entry_sync_focused = id;', 'body_->RemoveAllChildViews();', 'FocusEntrySync(entry_sync_focused);');
  inOrder(body(settings, 'void FocusEntrySync('), 'views::View* control = body_->GetViewByID(id);', 'if (!control) control = body_->GetViewByID(kEntrySyncSwitchViewId);', 'if (control) control->RequestFocus();');
});

test('the card says that a removal is asked about first', () => {
  assert.match(card, /When you take one out, Crescent asks before it removes it from your other computers\./);
  assert.doesNotMatch(card, /taken out on all of them/);
});

test('the place: the switch, the folder of this run, the Hub, a move, a fresh pull and the link', () => {
  const on = body(glue, 'bool CustomizationsOn() {', '\n}\n');
  assert.match(on, /GetBoolean\(kSyncCustomizationsPref\) && config && !config->persons_folder_elsewhere\(\)/);
  const stands = body(glue, 'ThemeSyncHost::Place WhereThisComputerStands() {', '\n}\n');
  inOrder(stands, 'place.link_on = CustomizationsOn();', 'if (!MayWriteThemes()) return place;', 'here.link_on = place.link_on;');
  assert.match(body(glue, 'bool MayWriteThemes() {', '\n}\n'), /config->may_save_themes\(\)/, 'false in safe mode and for a run that may not change the files');
  const place = body(browser, 'sync::EntryPlace EntryPlaceNow() const {');
  for (const part of ['place.on = here.link_on;', 'place.available = here.available;', 'place.held = here.held || !host_ || host_->HoldsForFreshPull(here) || host_->MoveBlocks();',
    'place.owner = ReadConfigLink(g_browser_process->local_state());', 'place.party = PartyNow();']) assert.ok(place.includes(part), part);
  assert.doesNotMatch(host + place, /IsOffTheRecord|WebContents|Browser\*/, 'it knows no window, so nothing of a private one can reach it');
});

test('it looks again when anything of the place changes', () => {
  for (const from of ['void Look() {', 'void Moved(', 'void PartyMayHaveChanged() {', 'void Move(const sync::ConfigParty& named']) assert.match(body(browser, from), /LookAtEntries\(\);/, from);
  inOrder(body(browser, 'void Move(const sync::ConfigParty& named'), 'host_->MoveToParty(', 'LookAtEntries();');
  assert.match(browser, /prefs_\.Add\(kSyncCustomizationsPref, base::BindRepeating\(&ThemeSync::SwitchOrLinkChanged,/);
  assert.match(browser, /config_changes_ = config->Subscribe\(base::BindRepeating\(&ThemeSync::Look,/);
  inOrder(body(browser, 'void Stop() {'), 'entry_changes_ = {};', 'entries_.reset();', 'host_.reset();');
});

test('a move that holds the Hub or pauses the pairing gives the pass up before it queues its freeze', () => {
  assert.match(browser, /hub_changes_ = phone_sync::PhoneSync::Get\(\)->Subscribe\(base::BindRepeating\(&EntrySyncHost::PlaceMayHaveChanged,/);
  assert.match(browser, /#if BUILDFLAG\(IS_MAC\)\n\s*pairing_changes_ = mac_sync::MacSync::Get\(\)->Subscribe\(base::BindRepeating\(&EntrySyncHost::PlaceMayHaveChanged,/);
  inOrder(body(browser, 'void Stop() {'), 'hub_changes_ = {};', 'pairing_changes_ = {};', 'entries_.reset();');
  assert.match(body(host, 'void EntrySyncHost::PlaceMayHaveChanged() {', '\n}\n'), /if \(host_\.busy\(\) && host_\.BegunElsewhere\(options_\.place\.Run\(\)\)\) Look\(\);/);
  // Both say it inside the call, and the place says it by then.
  const mac = code(read('chromium/crescent/mac_sync.cc'));
  inOrder(body(mac, 'void MacSync::PauseForMove(bool pause) {', '\n}\n'), 'move_paused_ = pause;', 'Notify();');
  assert.match(body(mac, 'bool MacSync::RecordsCurrent() const {', '\n}\n'), /if \(move_paused_ \|\|/);
  inOrder(body(phone, 'void PhoneSync::SetMoveHold(bool hold) {', '\n}\n'), 'move_hold_ = hold;', 'Notify();');
  const stands = body(glue, 'ThemeSyncHost::Place WhereThisComputerStands() {', '\n}\n');
  inOrder(stands, 'place.held = !mac_sync::MacSync::Get()->RecordsCurrent();', 'hub->move_hold()');
  inOrder(code(read('chromium/crescent/hub_move.cc')), 'sync->PauseForMove(true);', 'if (sync->RoundUnderWay()) return;', 'Freeze();');
});

test('one token for each pass: every task of it has it, and it is set when the ground goes, at a time-out and at the end', () => {
  inOrder(body(host, 'void EntrySyncHost::Look() {', '\n}\n'), 'options_.place.Run()', 'if (host_.busy())', 'host_.Look(place, Now());', 'if (host_.cancelled()) Cancel();', 'return;',
    'cancel_ = base::MakeRefCounted<ConfigEntriesCancel>(std::in_place, false);', 'Go(host_.Look(place, Now()));');
  assert.equal(host.match(/MakeRefCounted<ConfigEntriesCancel>/g).length, 1, 'made with the pass, and never anew inside it');
  assert.match(body(host, 'void EntrySyncHost::Cancel() {', '\n}\n'), /if \(cancel_\) cancel_->data\.store\(true\);/);
  assert.match(host, /EntrySyncHost::~EntrySyncHost\(\) \{ Cancel\(\); \}/);
  inOrder(body(host, 'void EntrySyncHost::GiveUp() {', '\n}\n'), 'Cancel();', 'host_.GiveUp();');
  const out = body(host, 'void EntrySyncHost::CarryOut(', '\n}\n');
  for (const call of [/still_wanted = \[cancel = cancel_\] \{ return !cancel->data\.load\(\); \};/, /options_\.call\.Run\(std::move\(still_wanted\), /, /config->ReadEntries\([^\n]*, cancel_, /, /config->WriteEntries\([^\n]*, cancel_, /, /config->NoteEntrySend\([^\n]*, cancel_, /]) assert.match(out, call);
  assert.doesNotMatch(body(out, 'config->ChangeEntryNotes(', ';\n'), /cancel_/, 'what became of a command is noted all the same');
  inOrder(out, 'if (!task.file.empty()) still_wanted = ConfigEntryStillSends(config->config_folder(), task.file, task.folder, task.marker, task.change.step, cancel_, commands_, task.modes);', 'options_.call.Run(');
});

test('the token is looked at right before the exchange, and by the vault right before a command is made', () => {
  inOrder(body(entries, 'ConfigEntriesRead ReadConfigEntries(', '\n}\n'), 'sync::SettleEntryFile(', '[cancel] { return !GivenUp(cancel); }');
  const write = body(entries, 'ConfigEntriesWritten WriteConfigEntries(', '\n}\n');
  inOrder(write, 'if (GivenUp(cancel))', 'sync::WriteEntryFile(', '!GivenUp(cancel) && (!ReadWithCommands(file) || sync::EntryCommandFiles(crypto.table(), config_folder.value()) == commands.files)');
  inOrder(body(entries, 'ConfigEntryNotes NoteConfigEntrySend(', '\n}\n'), 'sync::EntrySendHolds(', '!GivenUp(cancel)', 'if (holds) sync::ChangeEntryNote(change, notes);');
  inOrder(body(entries, 'std::function<bool()> ConfigEntryStillSends(', '\n}\n'), 'if (GivenUp(cancel.get())) return false;', 'OpenMarked(',
    'if (ReadWithCommands(file) && sync::EntryCommandFiles(crypto.table(), config_folder.value()) != commands.files) return false;', 'return sync::EntryLastLook(');
  inOrder(body(service, 'sync::EntryCommands CommandsFor(', '\n  }\n'), 'commands.files = sync::EntryCommandFiles(', 'ReloadAfterChange(config::kCommandsFileName)', 'commands.entries = resolved->entries;');
  const ask = body(glue, 'void Ask(std::function<bool()> still_wanted', '\n}\n');
  inOrder(ask, 'given_up() ? std::string(kNotWanted) : replica->CallTextWhile(what, with, still_wanted)', 'given_up() ? std::string(kNotWanted) : replica->LinkProfile(local, remote)', 'action, args, still_wanted)',
    'CallHubWhile("status", "{}", still_wanted, base::BindOnce(&DeliverHubFlush, args, still_wanted,', 'CallHubWhile(action, args, std::move(still_wanted),');
  assert.doesNotMatch(ask, /CallHub\(|CallText\(/);
  assert.match(body(glue, 'void DeliverHubFlush(', '\n}\n'), /CallHubWhile\("sync", args, std::move\(still_wanted\), /);
  assert.match(body(glue, 'void AskTheVaultWhile(', '\n}\n'), /Ask\(std::move\(still_wanted\), action, args, /);
  inOrder(body(phone, 'void PhoneSync::CallHubWhile(', '\n}\n'), 'if (still_wanted && !still_wanted()) return std::string("{\\"error\\":\\"NOT_WANTED\\"', 'holder->service->CallWhile(action, args, still_wanted)');
  assert.match(body(hub, 'std::string SyncHubService::CallWhile(', '\n}\n'), /return CallWithLink\(GetLink\(\), action, args_json, still_wanted\);/);
  assert.match(body(hub, 'std::string SyncHubService::CallWithLink(', '\n}\n'), /return CallResolved\(link, action, args_json, still_wanted\);/);
  inOrder(body(hub, 'std::string SyncHubService::CallResolved(', '\n}\n'), 'hub->CallTextWhile(action, args, still_wanted)', 'link, action, args_json, still_wanted, raw');
  assert.match(body(replica, 'std::string SyncReplicaService::CallTextWhile(', '\n}\n'), /state_->replica->CallTextWhile\(action, args_json, still_wanted\)/);
});

test('a write is made and recorded on the config folder\'s sequence, and so is the look before a send', () => {
  const look = body(service, 'ConfigEntriesRead ReadEntries(std::string file', '\n  }\n\n');
  inOrder(look, 'EntriesProblem(', 'cancel->data.load()', 'ReadConfigEntries(options_.config_folder, file, notes_file, known, &saves_, cancel.get(), CommandsFor(file))');
  const write = body(service, 'ConfigEntriesWritten WriteEntries(std::string file', '\n  }\n\n');
  inOrder(write, 'EntriesProblem(', 'WriteConfigEntries(options_.config_folder, file, notes_file, read, steps, cancel.get(), CommandsFor(file))', 'NoteWrite(', 'config::HistorySource::kSync');
  inOrder(body(service, 'ConfigEntryNotes NoteEntrySend(std::string file', '\n  }\n\n'), 'EntriesProblem(', 'commands = CommandsFor(file);', 'NoteConfigEntrySend(options_.config_folder, file, notes_file, checkpoint, read_from, change, cancel.get(), commands, modes_from)', 'noted.commands = std::move(commands);');
  assert.match(body(service, 'void ConfigService::NoteEntrySend(', '\n}\n'), /worker_\.AsyncCall\(&Worker::NoteEntrySend\)/);
  assert.match(body(service, 'void ConfigService::WriteEntries(', '\n}\n'), /worker_\.AsyncCall\(&Worker::WriteEntries\)/);
  assert.match(service, /persons_folder_elsewhere[^\n]*\n?[^\n]*return/, 'refused there too, whoever asks');
});

test('nothing of the values, the account or a path is in config-status.json', () => {
  const report = body(browser, 'void ReportEntries(ConfigService* config) {');
  assert.doesNotMatch(report, /\.value|record_value|account|\.left|\.saves/);
  assert.match(report, /report->entries\.push_back\(\{sync::EntryStatusId\(entry\), entry\.synced, entry\.reason, sync::EntryReasonText\(entry\.reason, sync::EntryStatusId\(entry\)\)\}\)/);
  assert.doesNotMatch(report, /\.name\b/, 'a title is a value');
});

const entryFile = code(read('chromium/crescent/menu_file_entries.cc'));
const bar = code(read('chromium/crescent/command_bar.cc'));

test('menus.toml is read with the commands as they are on the disk, and an entry that cannot be written is left out before the notes', () => {
  inOrder(body(service, 'sync::EntryCommands CommandsFor(const std::string& file) {'), 'if (local_differs || FileChanged(config::kCommandsFileName) || FileChanged(config::kLocalCommandsFileName)) ReloadAfterChange(config::kCommandsFileName);', 'const bool known = !LocalCommandsUnknown();',
    'resolved && known) commands.entries = resolved->entries;', 'commands.ids = CommandEntryKeyIds(/*with_entries=*/known);', 'commands.known = known;');
  inOrder(body(entries, 'ConfigEntriesWritten WriteConfigEntries(', '\n}\n'), 'sync::WritableEntrySteps(', 'sync::EntryBasesMove(steps, planned)', 'sync::NoteEntryPlan(steps, &planned);', 'written.result.held = std::move(held);', 'sync::WriteEntryFile(',
    'written.result.held.merge(held);');
});

test('commands.jsonc is written with the local commands as they are on the disk, for the one limit of both files', () => {
  inOrder(body(service, 'sync::EntryCommands CommandsFor(const std::string& file) {'), 'if (file == config::kCommandsFileName) {',
    'if (LocalFileDiffers(config::kLocalCommandsFileName) || FileChanged(config::kLocalCommandsFileName)) ReloadAfterChange(config::kCommandsFileName);',
    'commands.local = entries_[config::kLocalCommandsFileName].merged;', 'if (!ReadWithCommands(file)) return commands;');
  assert.match(entries, /return sync::MakeCommandsAdapter\(CommandSiteNormalizer\(\), HomePaths\(\), std::move\(commands\.local\)\);/);
});

test('where a menu entry came from is known at every load, and again after every look at the notes', () => {
  assert.match(service, /arrived = ArrivedNow\(output\.merged, overlay->output\.merged\);/);
  for (const from of ['ConfigEntriesRead ReadEntries(std::string file', 'ConfigEntriesWritten WriteEntries(std::string file']) inOrder(body(service, from, '\n  }\n\n'), 'KeepCheckpoint(notes_file, ', 'ReadAfterEntries(file, ', 'LookAtArrivals();');
  assert.match(service, /options\.entry_notes_file = user_data_dir\.AppendASCII\(kEntryNotesFileName\);/);
  const known = body(entries, 'std::set<std::string> ArrivedConfigMenuNodes(', '\n}\n');
  assert.match(known, /known \? &notes : nullptr/, 'notes that cannot be read, or are not the last ones: every node counts');
});

test('a row that came from another computer is asked about when it is listed and when it is run', () => {
  inOrder(body(bar, 'size_t CommandBar::AppendMenuRows(', '\n}\n'), 'row.menu_node = listed.node->id;', 'if (!MenuFileEntries::Get().MayRun(row.menu_node)) {', 'row.runnable = false;');
  const run = body(bar, 'void CommandBar::RunRow(int index) {', '\n}\n');
  inOrder(run, 'if (!row.menu_node.empty() && !MenuFileEntries::Get().MayRun(row.menu_node)) {', 'return;', 'RunModPanelRow(', 'RunUserCommand(row);', 'RunAction(');
  assert.equal(bar.match(/menus_resolved\(\)/g), null, 'the bar reads the menus in use only');
  inOrder(body(entryFile, 'void MenuFileEntries::Apply() {', '\n}\n'), 'MenusInUse(*resolved, service_->arrived_menu_nodes(), Commands())', 'subscribers_.Notify();');
  assert.match(entryFile, /file != config::kMenusFileName && file != config::kCommandsFileName/, 'and again when a command changes');
});

test('a mode that came, changed or went is read as an edit of its file is, and the history has each file', () => {
  inOrder(body(service, 'void ReadAfterEntries(const std::string& file, bool written) {'), 'if (file != sync::kEntryModesFile) {', 'if (FileChanged(file)) ReloadAfterChange(file);', '} else if (written || ', 'Reload(/*only_changed=*/true);');
  const write = body(service, 'ConfigEntriesWritten WriteEntries(std::string file', '\n  }\n\n');
  inOrder(write, 'result.removed ? std::nullopt : std::optional<std::string>(result.text), config::HistorySource::kSync', 'for (const auto& [name, result] : written.files) note(name, result);', 'ReadAfterEntries(file, written.result.outcome == sync::EntryWrite::kWritten);');
  // Which mode is on stays on each computer: nothing of entry sync turns one on or off.
  assert.doesNotMatch(host + entries, /SetActiveMode|SwitchMode|active_mode/);
});

test('one mode whose write was cut short holds no other', () => {
  const write = body(entries, 'ConfigEntriesWritten WriteConfigEntries(', '\n}\n');
  assert.match(write, /written\.result\.settled = !on_disk\.intents\.contains\(file\);/);
  assert.doesNotMatch(write, /AnyUnsettled/);
  const read = body(entries, 'ConfigEntriesRead ReadConfigEntries(', '\n}\n');
  inOrder(read, 'if (opened == fs::OpenResult::kMissing) {', 'AnyUnsettled(read.notes, file)', 'std::string not_marked;', 'SettleModeFiles(', '&read.set_aside, &not_marked)');
});

test('the modes/ of the read goes with every look before a send', () => {
  assert.match(host, /NoteEntrySend\(task\.file, options_\.notes_file, task\.checkpoint, task\.folder, task\.modes, /);
  assert.match(entries, /EntrySendHolds\([^\n]*modes_from\)/);
  assert.match(entries, /EntryLastLook\([^\n]*modes_from\)/);
});

test('everything that was read or written of a file goes to the pass', () => {
  const read = body(host, 'void EntrySyncHost::OnRead(', '\n}\n');
  const fields = [...read.matchAll(/look\.(\w+) = read_\.(\w+);/g)];
  for (const [, to, from] of fields) assert.equal(to, from);
  assert.deepEqual(fields.map(([, to]) => to).sort(), ['file', 'folder_changed', 'left', 'modes', 'notes', 'notes_lost', 'problem', 'saves', 'set_aside', 'settled', 'tell']);
  const written = body(host, 'void EntrySyncHost::OnWritten(', '\n}\n');
  assert.deepEqual([...written.matchAll(/done\.(\w+) = std::move\(written\.\1\);/g)].map(([, field]) => field).sort(), ['files', 'notes', 'problem', 'result', 'set_aside']);
});
