// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the history of the config files in the browser: what no smoke without Chromium's build can see. What is recorded and undone is config_history_smoke, the texts are the core's
// history_page_test.cc, and the page is tools/chromium-config-history-live-smoke.mjs.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const code = text => text.replace(/^\s*\/\/.*$/gm, '').replace(/\s\/\/ .*$/gm, '');
const service = code(read('chromium/crescent/config_service.cc'));
const history = code(read('chromium/crescent/config_history.cc'));
const settings = code(read('chromium/crescent/settings_view.cc'));
const themes = code(read('chromium/crescent/theme_sync_host.cc'));
const approval = code(read('chromium/crescent/code_trust.cc'));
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

test('a history is kept only where the person\'s files may be changed, and never inside the config folder', () => {
  assert.match(service, /if \(may_change_files\) options\.history_data_folder = user_data_dir;\n  options\.persons_folder = PersonsFolderElsewhere\(\);/);
  assert.match(service, /options\.persons_folder_elsewhere = may_change_files && !options\.persons_folder\.empty\(\) && ConfigHistory::SameFolder\(options\.config_folder, options\.persons_folder\);/, 'and so do the shared files');
  assert.equal(service.match(/options\.history_data_folder =/g).length, 1);
  inOrder(body(service, 'ConfigService::ConfigService(ConfigServiceOptions options)', '\n}\n'),
    'if (!options_.may_save_themes || ConfigHistory::WhyNone(options_.history_data_folder, options_.config_folder, options_.persons_folder)) options_.history_data_folder.clear();',
    'worker_.emplace(', 'if (keeps_history())', '&Worker::KeepHistory');
  assert.match(code(read('chromium/crescent/config_service.h')), /bool keeps_history\(\) const \{ return !options_\.history_data_folder\.empty\(\); \}/);
  assert.equal(service.match(/std::make_unique<ConfigHistory>/g).length, 1, 'made in one place, behind that check');
  // Folders are what they are on the disk, and are looked at again before each use of the store.
  assert.doesNotMatch(history, /IsParent|data_folder [!=]= config_folder/);
  for (const from of ['void ConfigHistory::Record()', 'std::string ConfigHistory::Forget()']) inOrder(body(history, from, '\n}\n'), '= Resolve())', '!TakeLock())', 'if (!HoldsDataFolder())', 'recorder_->');
  assert.match(service, /std::make_unique<ConfigHistory>\(options_\.history_data_folder, options_\.config_folder, options_\.persons_folder,/);
  assert.match(body(history, 'const char* ConfigHistory::Resolve()', '\n}\n'), /WhyNone\(data_folder_, real, persons_folder_\)\) return why;/, 'and so is whose folder it is');
  assert.match(body(history, 'const char* ConfigHistory::Resolve()', '\n}\n'), /real = base::FilePath\(fs::Folder::Open\(real\.value\(\), &opened\)\.PathNow\(\)\);/, 'the folder is named as the open folder says, as in `crescent config`');
});

test('the lock of the data folder comes before the first record, on the file sequence, and is kept', () => {
  const begin = body(history, 'bool ConfigHistory::TakeLock()', '\n}\n');
  inOrder(begin, 'data.TryLock()', 'if (!data.ok() || error != 0) {', 'if (lock_tries_ >= kLockTries)', 'lock_timer_.Start(', 'return false;', 'locked_ = std::move(data);');
  assert.equal(history.match(/locked_ = /g).length, 1, 'never let go before the end');
  assert.doesNotMatch(history, /WaitableEvent|PlatformThread::Sleep|ScopedAllow/, 'nothing waits');
  assert.equal(service.match(/history_->Start\(/g).length, 1);
  assert.doesNotMatch(body(service, 'std::vector<config::MigrationResult> RunMigrations() {', '\n  }\n\n'), /history_|ConfigHistory/, 'the migrations run on the UI thread and record nothing');
});

test('a change is recorded after it was handed on, and the start before anything of the service writes', () => {
  assert.equal(service.match(/\n    RecordChanges\(\);\n  }/g).length, 2, 'the last step of Reload and of ReloadAfterChange');
  inOrder(service, 'worker_.emplace(file_runner_, options_', 'worker_.AsyncCall(&Worker::KeepHistory)');
  inOrder(body(service, 'void Start() {'), 'Publish(std::move(batch)', 'history_->Start(options_.migrated_texts, options_.migrated_folder);');
  inOrder(body(service, 'config::MigrationResult Migrate('), 'if (!ReplaceUserFile(', 'migrated_texts_.try_emplace(file, state.text,');
  assert.match(service, /options\.migrations = RunMigrations\(options, &options\.migrated_texts, &options\.migrated_folder\);/);
});

test('each file that the service puts in place is noted right after, before anything is read again, and nothing is hashed between the last look and the rename', () => {
  for (const [from, last, call, note, next] of [
    ['const std::string unwritable = file +', 'if (changed_meanwhile()) return refuse_changed();\n    hook(5);', 'new_text.MoveTo(user_path)', 'NoteWrite(file, prepared.text);', 'ReloadAfterChange(file);'],
    ['bool ReplaceUserFile(const std::string& file, const Fingerprint& before', 'ReadRegularFile(user_path, config::kMaxUserFileBytes + 1, &now)', 'new_text.MoveTo(user_path)', 'NoteWrite(file, text);', 'return true;'],
    ['ConfigExampleResult CopyExample(', 'ReadExample(file)', 'PlaceNew(staged, user_path)', 'NoteWrite(file, *example);', 'ReloadAfterChange(file);'],
    ['auto write = [&](const char* name', 'const std::string shown', 'CreateNewFile(path, text, 0600)', 'NoteWrite(shown, text);', 'return true;'],
  ]) {
    const part = service.slice(service.indexOf(from));
    inOrder(part, last, call, note, next);
    const at = part.indexOf(last);
    assert.doesNotMatch(part.slice(at, part.indexOf(call, at)), /NoteWrite|history_|Sha256|Record/, from);
  }
  // No other rename or new file: a new one needs a note.
  assert.equal(service.match(/new_text\.MoveTo\(/g).length, 2);
  assert.equal(service.match(/\bPlaceNew\(\w+, user_path\)/g).length, 2);
});

test('theme sync and an approval say what they write before they write it', () => {
  const step = body(themes, 'ThemeWrite WriteStep(', '\n}\n');
  for (const [action, call] of [['kDownload', '= DownloadTheme('], ['kTake', '= TakeTheme('], ['kRemove', '= RemoveTheme(']]) inOrder(step, 'Action::' + action + ':', 'noted = NoteThemeStep(step);', call);
  assert.equal(step.match(/noted = NoteThemeStep\(step\);/g).length, 3);
  assert.match(step, /if \(outcome != ThemeWrite::kDone\) DropThemeNotes\(noted\);\s*return outcome;/);
  inOrder(body(approval, 'config::ApprovalOutcome CodeTrust::Install(', '\n}\n'), 'NoteConfigReplace(destination, files, config::HistorySource::kApproval)', '= config::InstallApprovedItem(',
    'if (install.ok && is_mod) NoteConfigMod(id, config::HistorySource::kApproval);', 'DropConfigNotes(noted);');
});

test('who a write of settings.toml is for goes with the write, to the second try too', () => {
  const settings_file = code(read('chromium/crescent/file_settings.cc'));
  assert.match(body(settings_file, 'void FileSettings::WriteUpgradeKeys(', '\n}\n'), /WriteOnce\(ProfilePrefsGetter\(\), spec->pref, std::move\(value\), \/\*retried=\*\/false, ConfigWriter::kUpdate,/);
  const once = body(settings_file, 'void FileSettings::WriteOnce(', '\n}\n');
  inOrder(once, 'service_->WriteValue(', 'self->WriteOnce(ProfilePrefsGetter(), pref, std::move(value), /*retried=*/true, writer, std::move(done));', 'retried, writer, std::move(done)),\n      writer);');
});

test('the history approves nothing and starts nothing', () => {
  for (const [name, text] of [['config_history.cc', history], ['config_history.h', code(read('chromium/crescent/config_history.h'))]]) {
    assert.doesNotMatch(text, /CodeTrust|SuperBoost\w*\(|Approve\w*\(|SetPosixFilePermissions|chmod|LaunchProcess|PrefService/, name);
  }
  // The files are read again as after any edit, once the undo is done.
  inOrder(body(service, 'ConfigUndoResult CarryOutUndo('), 'history_->CarryOut(*undo)', 'Reload(/*only_changed=*/true);', 'return result;');
});

test('an undo first records what is there, then plans; and what is carried out is the plan that was shown', () => {
  inOrder(body(history, 'ConfigUndo ConfigHistory::Plan(', '\n}\n'), 'Record();', 'if (!state_.recorded)', 'config::PlanUndo(', 'config::ViewUndo(&undo.plan, reader)');
  const carry = body(history, 'ConfigUndoResult ConfigHistory::CarryOut(', '\n}\n');
  inOrder(carry, 'WhyNotNow(undo)', 'config::OpenConfigBackups(root, &why)', 'config::NoteUndo(&*recorder_, undo.plan);', 'config::CarryOutUndo(root, undo.plan, backups, config::UndoBy::kPerson,');
  assert.doesNotMatch(carry, /PlanUndo|ViewUndo/, 'no second plan');
  const planned = body(settings, 'void OnConfigUndoPlanned(');
  inOrder(planned, 'ConfigChangesBox(view.plain, view.running)', 'base::BindOnce(&SettingsView::CarryOutConfigUndo, weak_.GetWeakPtr(), std::move(undo))', '.OverrideDefaultButton(ui::mojom::DialogButton::kCancel)');
  assert.equal(settings.match(/&SettingsView::CarryOutConfigUndo/g).length, 1, 'only that button does it');
  assert.equal(settings.match(/service->CarryOutUndo\(/g).length, 1);
});

test('Forget closes what every window shows of the older history, before anything is removed', () => {
  inOrder(body(service, 'void ConfigService::ForgetHistory(', '\n}\n'), '++history_forgets_;', '&Worker::ForgetHistory', 'history_subscribers_.Notify();');
  inOrder(body(settings, 'void ConfigChangesCard() {'), 'SubscribeToHistory(', 'view->CloseForgottenChanges();', 'view->FillConfigChanges();', 'changes_forgets_ = service->history_forgets();');
  assert.match(body(settings, 'void CloseForgottenChanges() {'), /if \(changes_dialog_ && !changes_dialog_->IsClosed\(\)\) changes_dialog_->Close\(\);/);
  assert.match(body(settings, 'void OpenChangesDialog('), /changes_dialog_ = config_dialog_;/);
  // Until it is done no window has a row or a button of it, and opens nothing.
  inOrder(body(service, 'void ConfigService::ForgetHistory(', '\n}\n'), '++history_forgetting_;', '&ConfigService::OnHistoryForgotten');
  inOrder(body(service, 'void ConfigService::OnHistoryForgotten(', '\n}\n'), '--history_forgetting_;', 'history_subscribers_.Notify();', 'std::move(callback).Run(');
  inOrder(body(settings, 'void AddConfigChangeRows('), 'if (service->history_forgetting()) {', 'return;', 'for (const config::HistoryRow& row : changes_.rows)', '&SettingsView::ConfirmForgetHistory');
  assert.match(body(settings, 'void FillConfigChanges() {'), /if \(changes_stale_ && !service->history_forgetting\(\)\) ReadConfigChanges\(\);/);
  inOrder(body(settings, 'void CloseForgottenChanges() {'), 'changes_ = ConfigHistoryRows();', 'changes_read_ = false;', '++changes_ask_;');
  for (const from of ['bool CanAskAboutChanges() const {', 'void PlanConfigUndo(']) assert.match(body(settings, from), /service->history_forgetting\(\)/, from);
  // What was asked for before it and comes after it opens nothing.
  for (const from of ['void OnConfigChangeRead(', 'void OnConfigUndoPlanned(']) assert.match(body(settings, from), /if \(IsForgotten\(forgets\) \|\| !CanAskAboutChanges\(\)\) return;/);
  assert.equal(settings.match(/service->history_forgets\(\)\)\);/g).length, 2, 'and both are asked with the count of that moment');
  // The question that was answered is not closed from inside its own button.
  inOrder(body(settings, 'void ForgetConfigHistory() {'), 'changes_dialog_.reset();', 'service->ForgetHistory(');
});

test('Settings has the card on macOS and Linux, in an ordinary window, in a run that records', () => {
  assert.match(settings, /#if !BUILDFLAG\(IS_WIN\)\n    ConfigChangesCard\(\);\n#endif/);
  assert.match(body(settings, 'void ConfigChangesCard() {'),
    /if \(!service \|\| !service->keeps_history\(\) \|\| browser_->GetProfile\(\)->IsGuestSession\(\) \|\| browser_->GetProfile\(\)->IsOffTheRecord\(\)\) return;/);
  const forget = body(settings, 'void ConfirmForgetHistory() {');
  inOrder(forget, '&SettingsView::ForgetConfigHistory', '.OverrideDefaultButton(ui::mojom::DialogButton::kCancel)');
  assert.equal(settings.match(/&SettingsView::ForgetConfigHistory/g).length, 1, 'only after the question');
});

test('what the store says in words is made plain before it is shown', () => {
  const card = settings.slice(settings.indexOf('void AddConfigChangeRows('), settings.indexOf('void ConfirmForgetHistory() {'));
  for (const raw of ['state->why', 'state->not_forgotten', 'state->not_pruned', 'changes_.problem', 'change.problem', 'undo->problem', 'result.summary']) {
    assert.ok(card.includes('config::WholeCodeText(' + raw + ')'), raw);
    assert.ok(!new RegExp('UTF8ToUTF16\\((?:"[^"]*" \\+ )?' + raw.replace(/[.>]/g, '\\$&') + '\\)').test(card), raw + ' is shown as it is');
  }
  assert.match(card, /config::PrintableCodeText\(state->not_looked_at\.front\(\)\)/);
});
