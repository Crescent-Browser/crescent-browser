// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the two dialogs of shared setup files: what no smoke without Chromium's build can see. What may leave and arrive is the core's bundle_test.cc, the writes its
// bundle_disk_test.cc, what the browser adds to them shared_files_smoke, and the whole tools/chromium-bundle-live-smoke.mjs.
import assert from 'node:assert/strict';
import {readFileSync, readdirSync} from 'node:fs';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const code = text => text.replace(/^\s*\/\/.*$/gm, '').replace(/\s\/\/ .*$/gm, '');
const dialog = code(read('chromium/crescent/shared_files_dialog.cc'));
const facts = code(read('chromium/crescent/shared_files.cc'));
const settings = code(read('chromium/crescent/settings_view.cc'));
const patch = read('chromium/patches/0030-shared-files.patch');
const body = (text, from, end = '\n}\n') => {
  const at = text.indexOf(from);
  assert.ok(at >= 0, from);
  return text.slice(at, text.indexOf(end, at));
};
const method = (text, from) => body(text, from, '\n  }\n');

test('only the two buttons of Settings > Advanced open a shared file', () => {
  const files = readdirSync(resolve(root, 'chromium/crescent')).filter(name => /\.(cc|mm|h)$/.test(name) && !name.startsWith('shared_files') && !name.endsWith('_smoke.cc'));
  const callers = files.filter(name => /\b(ShareSetup|OpenSharedFile|SharedFilesOff)\(|shared_files(_dialog)?\.h"|ReadBundleFile|PlanBundle|crescent-bundle/.test(code(read('chromium/crescent/' + name))));
  assert.deepEqual(callers, ['settings_view.cc']);
  assert.equal(settings.match(/crescent::OpenSharedFile\(/g).length, 1);
  assert.equal(settings.match(/crescent::ShareSetup\(/g).length, 1);
  assert.match(method(settings, '  void AdvancedPage() {'), /ScriptsCard\(\);\s*SharedFilesCard\(\);\s*#endif/);
  for (const name of readdirSync(resolve(root, 'chromium/patches')).filter(one => one.endsWith('.patch') && one !== '0030-shared-files.patch')) {
    assert.doesNotMatch(read('chromium/patches/' + name), /crescent-bundle/, name + ': no file type and no drop');
  }
  assert.doesNotMatch(read('native/core/config/command_registry_table.h'), /bundle|shared file/i, 'no command');
});

test('the patch only adds the dialogs, and not on Windows', () => {
  assert.doesNotMatch(patch, /^-(?!--)/m);
  assert.match(patch, /\+  if \(!is_win\) \{\n\+    sources \+= \[ "\/\/crescent\/shared_files_dialog\.cc" \]/);
  assert.match(patch, /\+    deps \+= \[ "\/\/crescent:shared_files" \]/);
  assert.equal(patch.match(/^\+(?!\+\+)/gm).length, 4);
  assert.match(settings, /#if !BUILDFLAG\(IS_WIN\)\n#include "crescent\/shared_files_dialog\.h"/);
});

test('both are off, with the reason, in safe mode and in a run that does not change the config folder, and not there in a private window', () => {
  const off = body(dialog, 'std::u16string SharedFilesOff() {');
  assert.match(off, /SafeModeNow\(\)\.on \|\| \(service && service->safe_mode_on\(\)\)\) return u"/);
  assert.match(off, /if \(FolderIsNotOurs\(\*service\)\) return u"/);
  assert.match(dialog, /bool FolderIsNotOurs\(const ConfigService& service\) \{ return !service\.may_change_files\(\) \|\| service\.persons_folder_elsewhere\(\); \}/, 'by which folder it is');
  const card = method(settings, '  void SharedFilesCard() {');
  assert.match(card, /IsGuestSession\(\) \|\| browser_->GetProfile\(\)->IsOffTheRecord\(\)\) return;/);
  assert.match(card, /share->SetEnabled\(off\.empty\(\)\);\s*open->SetEnabled\(off\.empty\(\)\);/);
  const may = method(dialog, '  bool MayStart(');
  assert.match(may, /std::u16string why = SharedFilesOff\(\);/, 'asked again at the press');
  assert.match(may, /profile->IsOffTheRecord\(\) \|\| !profile->IsRegularProfile\(\)\) return false;/);
  assert.match(may, /!MayAskForFiles\(profile->GetPrefs\(\)\)/);
  assert.equal(dialog.match(/may_change_files\(\)/g).length, 1, 'nothing goes by the first rule alone');
  assert.match(body(dialog, 'config::BundlePlaces PlacesOf('), /places\.may_write = !FolderIsNotOurs\(service\) && !service\.safe_mode_on\(\)/, 'and before each write');
  assert.match(body(dialog, 'config::BundlePlaces PlacesOf('), /places\.persons_folder = service\.persons_folder\(\)/, 'and the core looks for itself which folder it opened');
});

test('one thing at a time, and no press starts a second one', () => {
  const may = method(dialog, '  bool MayStart(');
  for (const flag of ['adding_', 'reading_']) assert.match(may, new RegExp(`if \\(why\\.empty\\(\\) && ${flag}\\) why = `));
  assert.match(may, /open && !open->IsClosed\(\)\) \{\s*open->Activate\(\);\s*return false;/);
  for (const start of ['  void Share(Place', '  void Open(Place']) assert.match(method(dialog, start), /if \(!MayStart\(place, said\)\) return;[\s\S]*reading_ = true;/);
  assert.match(method(dialog, '  bool Add(ShownRef'), /if \(adding_\) return false;\s*adding_ = true;/);
  assert.match(body(dialog, 'void OpenSharedFileView::Add() {'), /if \(added_\) return;/);
  assert.match(method(dialog, '  void Finish(scoped_refptr<Job>'), /adding_ = false;/);
});

test('nothing waits on the UI thread, and a server that does not answer holds no save and no quit', () => {
  // Every read and write of a shared file or of the config folder is posted.
  for (const call of ['LookForBundle', 'FactsForSharedFiles', 'RemoveBundleLeftovers', 'BundleCannotWrite', 'MakeBundle', 'WriteOfBundle', 'PlanBundle']) {
    for (const match of dialog.matchAll(new RegExp(`config::${call}\\(|\\b${call}\\(`, 'g'))) {
      const before = dialog.slice(0, match.index);
      const posted = before.lastIndexOf('base::BindOnce([](') > before.lastIndexOf(';\n}');
      const inside = ['ReadForSharing', 'ReadForAdding', 'ChooseOnDisk', 'WriteOnDisk'].some(name => {
        const at = dialog.search(new RegExp(`^\\S.*\\b${name}\\(`, 'm'));
        return at >= 0 && match.index > at && match.index < dialog.indexOf('\n}\n', at);
      });
      assert.ok(posted || inside, call + ' runs on the UI thread');
    }
  }
  assert.match(method(dialog, '  void Picked('), /base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN\},\s*base::BindOnce\(&config::ReadBundleFile,/);
  assert.equal(dialog.match(/ReadBundleFile/g).length, 1, 'the file is read once');
  assert.doesNotMatch(dialog, /ScopedAllowBlocking|RunLoop|WaitableEvent|\.Wait\(/);
});

test('whoever closed meanwhile is not called', () => {
  assert.doesNotMatch(dialog, /raw_ptr<(Profile|BrowserWindowInterface|views::Widget)>/);
  // What stays Unretained is a view\'s own child, or the one object that lives as long as the browser.
  for (const match of dialog.matchAll(/base::Bind(?:Once|Repeating)\(&(\w+)::(\w+), base::Unretained\(this\)/g)) {
    assert.ok(match[1] === 'SharedFiles' || ['Toggle', 'Ticked', 'Save', 'Add'].includes(match[2]), match[0]);
  }
  assert.match(dialog, /static base::NoDestructor<SharedFiles> files;/);
  assert.match(dialog, /base::BindOnce\(&ShareSetupView::MadeOne, weak_\.GetWeakPtr\(\), ticks_\)/);
  assert.match(dialog, /base::BindOnce\(&ShareSetupView::Saved, weak_\.GetWeakPtr\(\)\)/);
  assert.match(dialog, /base::BindOnce\(&OpenSharedFileView::Answer, weak_\.GetWeakPtr\(\), shown_, page_said_\)/);
  assert.equal(settings.match(/base::BindRepeating\(&SettingsView::SharedFilesSay, weak_\.GetWeakPtr\(\)\)/g).length, 2);
  assert.match(dialog, /if \(dialog_\) dialog_->ListenerDestroyed\(\);/);
  assert.match(method(dialog, '  bool MayShow('), /return shown\.data\.problem\.empty\(\) && CanShow\(place\);/);
});

test('what is saved is what was made for the ticks that are shown', () => {
  assert.match(dialog, /config::SaveBundleFile\(to\.value\(\), bundle->data\.text\)/, 'the text itself, readable by the person alone, and over nothing that came meanwhile');
  assert.equal(dialog.match(/SaveBundleFile\(/g).length, 1);
  assert.doesNotMatch(dialog, /SaveToUserPath|BLOCK_SHUTDOWN/, 'and no quit waits for it');
  assert.match(body(dialog, 'void ShareSetupView::Ticked() {'), /\+\+ticks_;\s*made_ = nullptr;/);
  assert.match(body(dialog, 'void ShareSetupView::MadeOne('), /if \(of != ticks_\) \{\s*Make\(\);\s*return;\s*\}\s*made_ = std::move\(made\);/);
  assert.match(body(dialog, 'void ShareSetupView::UpdateSave() {', '}\n'), /SetEnabled\(made_ && made_->data\.ok && !saving_\)/);
  assert.doesNotMatch(dialog, /SetChecked\(/, 'nothing is ticked by itself');
});

test('nothing that is shown is cut, joined or marked up', () => {
  const label = body(dialog, 'void AddOneLabel(');
  for (const rule of ['SetMultiLine(true)', 'SetMaxLines(0)', 'SetElideBehavior(gfx::NO_ELIDE)', 'SetAllowCharacterBreak(true)', 'DIRECTIONALITY_FORCE_LTR']) assert.ok(label.includes(rule), rule);
  assert.match(body(dialog, 'void AddText('), /ChunkForDisplay\(text, config::kMaxDisplayChunkBytes\)[\s\S]*if \(chunk\.continues\) AddOneLabel\(parent, "\(this line goes on\)"/);
  const row = body(dialog, 'SharedFileRow::SharedFileRow(');
  assert.ok(row.indexOf('AddText(this, file_->note') > 0 && row.indexOf('AddText(this, file_->note') < row.indexOf('if (file_->text.empty()) return;'), 'the note is there for every file, above its text');
  assert.doesNotMatch(dialog, /StyledLabel|Link\b|JoinString|SetMnemonic/);
  // What cannot be shown whole has no tick box.
  assert.match(dialog, /if \(ticked && room\) \{\s*box_ = /);
  assert.match(dialog, /const bool may = item\.verdict == config::BundleVerdict::kWillBeAdded \|\| item\.verdict == config::BundleVerdict::kGoesToReview;/);
});

test('each write has fresh facts and goes through the core, and code goes to quarantine only', () => {
  assert.match(method(dialog, '  void Next('), /base::BindOnce\(&WriteOnDisk, job->shown, job->writes, job->next, PlacesOf\(\*service\), FactsNow\(\), job->encryptor\)/);
  assert.doesNotMatch(dialog + facts, /WriteFile|CopyFile|base::Move|CopyDirectory|ReplaceFile|DeleteFile|CreateDirectory|Approve\(|ApprovalClick/);
  assert.equal(facts.match(/PutFromSharedFile\(review\.kind, review\.id, folder, file_name, review\.hash,/g).length, 1);
  assert.match(facts, /KeepConfigCopy\(config_folder, file, base::Time::Now\(\)\)\.Ok\(\)/);
  assert.doesNotMatch(dialog + facts, /LaunchProcess|URLLoader|network::|Navigate|OpenExternal/, 'nothing is sent or started');
});

test('nothing that can be known stays at its default, and what is not known is not said to be empty', () => {
  const now = body(dialog, 'SharedFileFacts FactsNow() {');
  assert.match(now, /if \(!engines \|\| !engines->loaded\(\)\) \{\s*if \(engines\) engines->Load\(\);\s*words_known = false;/);
  assert.match(now, /facts\.profile_files\.push_back\(folder\.Append\(chrome::kPreferencesFilename\)\);\s*words_known = false;/);
  assert.match(now, /if \(words_known\) facts\.search_keywords = std::move\(words\);/);
  const fill = body(facts, 'config::BundleFacts FactsForSharedFiles(');
  for (const field of ['os', 'command_context', 'themes_in_use', 'keys_in_use', 'search_keywords', 'saved_keys', 'site_normalizer', 'is_public_suffix', 'shipped_themes', 'homes']) {
    assert.match(fill, new RegExp(`out\\.${field} = `), field);
  }
  // The same context and the same rule for a site as commands.jsonc is read with.
  assert.match(code(read('chromium/crescent/config_service.cc')), /config::CommandContext command_context;\s*command_context\.windows = CurrentOs\(\) == config::Os::kWindows;\s*overlay = ReadOne\(config::kLocalCommandsFileName, [^;]*;\s*config::CombinedCommands combined = config::CombineCommandFiles\(output\.merged, output\.command_origins, overlay->output\.merged, overlay->output\.command_origins,\s*CommandSiteNormalizer\(\), &command_context\);/);
  assert.match(fill, /config::CommandContext context;\s*context\.windows = out\.os == config::Os::kWindows;/);
});

test('the test\'s way past the panels is in no release and needs the Views debugger', () => {
  const path = body(dialog, 'std::optional<base::FilePath> TestPath(');
  assert.match(path, /\{\s*#if !defined\(OFFICIAL_BUILD\)[\s\S]*HasSwitch\("enable-ui-devtools"\)\) \{[\s\S]*crescent-test-share-to[\s\S]*#endif\s*return std::nullopt;/);
  assert.equal(dialog.match(/crescent-test-/g).length, 2, 'named in that place alone');
  assert.equal(dialog.match(/TestPath\(/g).length, 2, 'made once, used once');
});

test('both policies for the system\'s panels are asked before each one, and before the test\'s way in', () => {
  const may = body(dialog, 'bool MayAskForFiles(');
  assert.match(may, /if \(!ChromeSelectFilePolicy::FileSelectDialogsAllowed\(\)\) return false;/, 'the browser\'s');
  assert.match(may, /FindPreference\(prefs::kAllowFileSelectionDialogs\)/, 'the Profile\'s');
  const start = body(dialog, '  static bool Start(', '\n  }\n');
  assert.match(start, /^.*\{\s*if \(!MayAskForFiles\(profile_prefs\)\) return false;\s*if \(std::optional<base::FilePath> path = TestPath\(type\)\) \{/);
  assert.equal(dialog.match(/PathPanel::Start\(/g).length, 2);
  // What a press had begun ends, and the person is told.
  assert.match(body(dialog, 'void ShareSetupView::Save() {'), /if \(PathPanel::Start\(browser_->GetProfile\(\)->GetPrefs\(\),[\s\S]*return;\s*\}\s*saving_ = false;\s*UpdateSave\(\);\s*Say\(kPanelsOff\);/);
  assert.match(method(dialog, '  void Open(Place'), /if \(PathPanel::Start\(profile->GetPrefs\(\),[\s\S]*return;\s*\}\s*reading_ = false;\s*said\.Run\(kPanelsOff\);/);
});

test('what an earlier run left is cleaned up before anything is read, and what stays of it is said in the dialog', () => {
  for (const name of ['ShownRef ReadForSharing(', 'ShownRef ReadForAdding(']) assert.match(body(dialog, name), /shown->data\.notes = config::RemoveBundleLeftovers\(places\);[\s\S]*(LookForBundle|BundleCannotWrite)\(/);
  assert.equal(dialog.match(/for \(const std::string& note : shown_->data\.notes\) AddText\(/g).length, 2);
});

test('the account\'s home folder is asked for in a task of its own that no quit waits for, before the setup is read', () => {
  const share = method(dialog, '  void Share(Place');
  assert.match(share, /base::ThreadPool::PostTaskAndReplyWithResult\(FROM_HERE, \{base::MayBlock\(\), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN\},\s*base::BindOnce\(&AccountHome, geteuid\(\)\),\s*base::BindOnce\(&SharedFiles::HaveHome,/);
  assert.doesNotMatch(share, /file_runner\(\)|ReadForSharing/, 'nothing is read before the answer');
  assert.equal(dialog.match(/AccountHome\b/g).length, 1);
  const have = method(dialog, '  void HaveHome(Place');
  assert.match(have, /\|\| !CanShow\(place\)\) \{\s*reading_ = false;\s*return;\s*\}/, 'a window that closed meanwhile ends it, and the next press works');
  assert.match(have, /facts\.account_home = std::move\(home\);[\s\S]*file_runner\(\)->PostTaskAndReplyWithResult\(FROM_HERE, base::BindOnce\(&ReadForSharing, PlacesOf\(\*service\), std::move\(facts\)\)/);
  assert.match(body(code(read('chromium/crescent/account_home.cc')), 'std::optional<std::string> AccountHome('), /getpwuid_r\(user/);
  assert.match(body(facts, 'config::BundleFacts FactsForSharedFiles('), /if \(facts\.account_home\) \{[^}]*out\.homes = /, 'HOME alone does not say it');
  // What is not known is said, and no dialog opens.
  assert.match(body(dialog, 'ShownRef ReadForSharing('), /problem = shown->data\.here\.problem;\s*if \(shown->data\.problem\.empty\(\) && shown->data\.here\.homes\.empty\(\)\) \{\s*shown->data\.problem = "Nothing can be shared now: /);
  assert.match(body(facts, 'std::vector<std::string> HomeFolders('), /#if BUILDFLAG\(IS_MAC\)\s*AddHome\(base::GetHomeDir\(\)[^\n]*\s*#endif/, 'on Linux that is the folder for temporary files when HOME is not set');
});

test('the history hears of each file that was written, and from whom', () => {
  assert.match(facts, /NoteConfigWrite\(path, bytes, config::HistorySource::kSharedFile\);/);
  assert.match(facts, /hands\.note = &NoteSharedFileWrite;/);
});
