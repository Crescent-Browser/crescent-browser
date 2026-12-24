// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the crash note: what no smoke without Chromium's build can see. The text and what may be in it are the core's test (crash_note_test.cc), the times of
// the crash files crash_note_smoke, the count of early stops safe_mode_smoke, and the whole tools/chromium-crash-note-live-smoke.mjs.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const code = text => text.replace(/^\s*\/\/.*$/gm, '').replace(/\s\/\/ .*$/gm, '');
const note = code(read('chromium/crescent/crash_note.cc'));
const files = code(read('chromium/crescent/crash_note_files.cc'));
const safeMode = code(read('chromium/crescent/safe_mode.cc'));
const settings = code(read('chromium/crescent/settings_view.cc'));
const patch = read('chromium/patches/0027-crash-note.patch');
const added = file => (patch.split('diff --git ').find(part => part.startsWith('a/' + file + ' ')) ?? '').split('\n').filter(line => /^\+(?!\+\+)/.test(line)).map(line => line.slice(1)).join('\n');
const body = (text, from, end = '\n}\n') => {
  const at = text.indexOf(from);
  assert.ok(at >= 0, from);
  return text.slice(at, text.indexOf(end, at));
};

test('the bubble gets one button more, and nothing of it is changed or taken away', () => {
  assert.doesNotMatch(patch, /^-(?!--)/m, 'the patch only adds');
  const bubble = added('chrome/browser/ui/views/session_crashed_bubble_view.cc');
  assert.match(bubble, /dialog_builder\.AddExtraButton\(\s*base::IgnoreArgs<const ui::Event&>\(base::BindRepeating\(\s*&crescent::OpenCrashNote, browser->GetWeakPtr\(\)\)\),/);
  assert.doesNotMatch(bubble, /Close|raw_ptr|Unretained/, 'the button closes nothing and holds no window');
  assert.match(added('chrome/browser/ui/views/BUILD.gn'), /"\/\/crescent:crash_note_public"/);
  assert.match(added('chrome/browser/ui/views/frame/BUILD.gn'), /"\/\/crescent\/crash_note\.cc"/);
});

test('no crash file is opened, no report folder is listed, nothing is sent and no program is started', () => {
  for (const [name, text] of [['crash_note.cc', note], ['crash_note_files.cc', files]]) {
    assert.doesNotMatch(text, /CrashUploadList|GetReports|RequestSingle|DumpWithout|CrashReportDatabase|ReadFileToBytes|base::File\(|MemoryMappedFile|CopyFile|base::Move|DeleteFile/, name);
    assert.doesNotMatch(text, /LaunchProcess|LaunchApplication|OpenExternal|OPEN_FILE|URLLoader|network::|GURL|Navigate|chrome::Show/, name);
  }
  assert.doesNotMatch(files + note, /ReadFile|crescent-version/, 'no file is read: the versions are what the build knows');
  assert.equal(note.match(/DiagnosticReports/g).length, 1, 'the folder of the system\'s reports is named once');
  assert.match(note, /facts\.system_reports = home\.Append\("Library"\)\.Append\("Logs"\)\.Append\("DiagnosticReports"\)\.AsUTF8Unsafe\(\);/);
  assert.equal(note.match(/CrashFileTimes\(/g).length, 1);
  assert.match(note, /facts\.crash_files_incomplete = !disk\.crash_times_complete;/);
  // The folder is the crash reporter's own answer, for the list and for the button.
  assert.deepEqual(note.match(/crash_reporter::\w+/g), ['crash_reporter::GetCrashpadDatabasePath']);
  assert.doesNotMatch(note, /DIR_CRASH_DUMPS|PathService/);
  assert.match(added('chrome/browser/ui/views/frame/BUILD.gn'), /"\/\/components\/crash\/core\/app"/);
  assert.equal(note.match(/\bCrashFolder\(\)/g).length, 3, 'made once, used twice');
  assert.match(note, /OpenItem\(browser_->GetProfile\(\), crash_folder_, platform_util::OPEN_FOLDER,/);
});

test('the message of a config problem and the names of what a person made are not given to the note', () => {
  const config = body(note, 'void AddConfigFacts(');
  assert.deepEqual(config.match(/\w+\.(name|id|message|warnings)\b/g), ['status.name'], 'the name of a file, which the core shows only when Crescent knows it');
  const profiles = body(note, 'void AddProfileFacts(');
  assert.doesNotMatch(profiles, /\.name|GetProfileUserName|GetPath/, 'only numbers');
  assert.match(profiles, /facts\.mods = config::CrashNoteModsOn\(on\);/, 'an id is not given on');
  // A Profile that has not answered stays in the list, empty, so that the total is not known (crash_note_test.cc).
  assert.match(profiles, /if \(!mods\) continue;\s*on\.emplace_back\(\);\s*if \(!mods->engine\(\) \|\| !mods->engine\(\)->has_scan\(\) \|\| !mods->engine\(\)->scan_problem\(\)\.empty\(\)\) continue;\s*on\.back\(\)\.emplace\(\);/);
});

test('the disk is read off the UI thread, and a disk that does not answer does not keep the note from opening', () => {
  assert.match(body(note, 'void OpenCrashNoteOver('), /\|\| ShowOpenNote\(\)\) return;\s*NoteOpener::Get\(\)\.Press\(/);
  const press = body(note, '  void Press(NoteWindow window) {', '\n  }\n');
  assert.match(press, /const bool scan = presses_\.Press\(std::move\(window\)\);/);
  assert.match(press, /if \(!wait_\.IsRunning\(\)\) wait_\.Start\(FROM_HERE, kDiskWait, base::BindOnce\(&NoteOpener::Open, base::Unretained\(this\), DiskFacts\(\)\)\);/);
  assert.match(press, /if \(!scan\) return;\s*base::ThreadPool::PostTaskAndReplyWithResult\(FROM_HERE, \{base::MayBlock\(\)[^;]*base::BindOnce\(&ReadDisk, CrashFolder\(\), UserDataFolder\(\)\), base::BindOnce\(&NoteOpener::DiskRead,/, 'one scan at a time');
  assert.equal(note.match(/&ReadDisk\b/g).length, 1);
  assert.match(note, /presses_\.ScanEnded\(\);\s*Open\(std::move\(disk\)\);/);
  // A window that is closing takes no note, and none opens once the browser quits: the presses that wait are dropped (crash_note_presses.h).
  assert.match(note, /presses_\.Take\(&CanShowNote\);\s*if \(window\) ShowNote\(/);
  const can = body(note, 'bool CanShowNote(');
  assert.match(can, /\{\s*if \(browser_shutdown::HasShutdownStarted\(\) \|\| browser_shutdown::IsTryingToQuit\(\)\) return false;/);
  assert.match(can, /return browser && !browser->IsDeleteScheduled\(\) && !browser->capabilities\(\)->IsAttemptingToCloseBrowser\(\) && !browser->GetTabStripModel\(\)->closing_all\(\) && parent && !parent->IsClosed\(\);/);
  assert.doesNotMatch(body(note, 'config::CrashNoteFacts ReadBrowser('), /PathService|DirectoryExists|FileEnumerator|ReadFile/, 'no disk on this thread');
  assert.equal(note.match(/CreationTime\(\)/g).length, 1);
  assert.match(body(note, 'DiskFacts ReadDisk('), /facts\.started = base::Process::Current\(\)\.CreationTime\(\);/);
});

test('the note is written with a private file, and only where the person chose', () => {
  assert.match(note, /SaveToUserPath\(path, text\) \?/, 'the default mode, which is private');
  assert.match(read('chromium/crescent/user_file_save.h'), /UserFileMode policy = UserFileMode::kPrivate/);
  assert.doesNotMatch(note, /WriteFile|ImportantFileWriter|CreateDirectory/);
  assert.match(note, /if \(dialog_\) dialog_->ListenerDestroyed\(\);/);
  // On Linux the panel that calls the saver uses itself afterwards.
  assert.match(note, /std::move\(done_\)\.Run\(result\);\s*base::SequencedTaskRunner::GetCurrentDefault\(\)->DeleteSoon\(FROM_HERE, this\);/);
  assert.doesNotMatch(note, /delete this/);
});

test('the version and the build are the release\'s own, as the updater reads them', () => {
  assert.doesNotMatch(note, /CFBundle/, 'CFBundleVersion is Chromium\'s');
  assert.match(note, /const updater::RunningApp app = updater::DescribeRunningApp\(\);\s*if \(app\.version != version_info::GetVersionNumber\(\)\) facts\.version = app\.version;\s*if \(app\.update_build > 0\) facts\.build = base::NumberToString\(app\.update_build\);/);
  assert.match(read('chromium/crescent/updater/updater_install_mac.mm'), /objectForInfoDictionaryKey:@"CrescentUpdateBuild"\]/);
});

test('how the last run stopped is what the whole app recorded, and a Profile\'s mark says only that a session waits', () => {
  const stopped = body(note, 'std::optional<bool> StoppedUnexpectedly(');
  assert.match(stopped, /if \(!service->WasLastShutdownClean\(\)\) return true;/);
  assert.match(stopped, /if \(!SafeModeNow\(\)\.last_run_on_record\) return std::nullopt;\s*return false;/, 'Chromium says "clean" also when it has no record');
  // Chromium's count is read once, at the start: later its samples move to another place on a thread of their own.
  assert.doesNotMatch(note, /FindHistogram|SnapshotSamples/);
  assert.match(note, /static_assert\(static_cast<int>\(metrics::BeaconFileState::kReadable\) == kLastRunRecordRead\);/);
  assert.match(read('chromium/crescent/safe_mode.h'), /kLastRunRecordHistogram\[\] = "Variations\.ExtendedSafeMode\.BeaconFileStateAtStartup";/);
  assert.match(body(safeMode, 'bool LastRunIsOnRecord('), /FindHistogram\(kLastRunRecordHistogram\);\s*return found && found->SnapshotSamples\(\)->GetCount\(kLastRunRecordRead\) > 0;/);
  assert.match(body(safeMode, 'void BeginSafeMode('), /session\.last_run_on_record = LastRunIsOnRecord\(\);/);
  assert.equal(safeMode.match(/\bLastRunIsOnRecord\(\)/g).length, 2, 'made once, used once');
  assert.doesNotMatch(stopped, /[Pp]rofile|ExitType/);
  assert.match(body(note, 'bool SessionToRestore('), /service->waiting_for_user_to_ack_crash\(\)/);
  assert.equal(note.match(/ExitTypeService::/g).length, 1);
});

test('the changes before the stop are read from the history, on the thread that may wait', () => {
  assert.match(body(note, 'DiskFacts ReadDisk('), /facts\.changes = ChangesBeforeThisStart\(user_data, facts\.started\);/);
  assert.equal(note.match(/ChangesBeforeThisStart\(/g).length, 2, 'made once, used once');
  assert.match(body(note, 'void AddDiskFacts('), /facts\.changes = disk\.changes;\s*if \(!disk\.crash_times\) return;/, 'also when nothing is known of the crash files');
  assert.doesNotMatch(note, /HistoryRecorder|ConfigHistory\b/, 'it is only read');
});

test('the row in Settings is there in every window and in safe mode', () => {
  const advanced = body(settings, '  void AdvancedPage() {', '\n  }\n');
  assert.match(advanced, /ConfigFolderCard\(\);\s*#if !BUILDFLAG\(IS_WIN\)\s*ConfigChangesCard\(\);\s*#endif\s*CrashNoteCard\(\);\s*ProgramsCard\(\);/);
  const card = body(settings, '  void CrashNoteCard() {', '\n  }\n');
  assert.doesNotMatch(card, /\bif\b|\breturn\b/, 'no window goes without it');
  assert.match(card, /u"Crash note…"/);
  assert.match(settings, /OpenCrashNoteOver\(browser_, GetWidget\(\)->GetWeakPtr\(\)\);/);
});

test('the skill has no command that sends, and says that the person does', () => {
  const skill = read('chromium/crescent/defaults/agents/skills/crescent-diagnose-crash/SKILL.md');
  const commands = [...skill.matchAll(/^```sh\n([\s\S]*?)^```$/gm)].flatMap(match => match[1].trim().split('\n'));
  assert.deepEqual(commands, ['crescent config check', 'crescent config history --days 7', 'crescent config diff 12'], 'all of them only read');
  assert.match(skill, /\*\*Send nothing\.\*\*/);
  assert.match(skill, /Never open, read, copy or list a crash file\*\*[^\n]*unless the person tells you to/);
  assert.match(skill, /Ask before you open the system report/);
  assert.match(skill, /They send it themselves, word for word as they approved it/);
  assert.match(read('native/core/config/crash_note.cc'), /the skill crescent-diagnose-crash says how/);
});
