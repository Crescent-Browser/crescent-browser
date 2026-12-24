// Copyright 2026 Crescent Authors. MIT License.
// Source guards for `open_with` of downloads.toml: what no smoke without Chromium's build can see. The rules are in the core's tests (downloads_map_test.cc), the look at
// the file and the reference to it in download_rules_smoke, and the whole in tools/chromium-download-rules-live-smoke.mjs.
import assert from 'node:assert/strict';
import {readdirSync, readFileSync} from 'node:fs';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import test from 'node:test';
import {EMPTY_LIST_STATE} from '../packages/safe-browsing/src/proxy.mjs';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const crescent = name => read(`chromium/crescent/${name}`);
const code = text => text.replace(/^\s*\/\/.*$/gm, '').replace(/\s\/\/ .*$/gm, '');
const patch = read('chromium/patches/0026-open-downloads.patch');
const added = file => (patch.split('diff --git ').find(part => part.startsWith('a/' + file + ' ')) ?? '').split('\n').filter(line => line.startsWith('+')).map(line => line.slice(1)).join('\n');
const browser = code(crescent('download_rules.cc'));
const body = (text, from) => {
  const at = text.indexOf(from);
  assert.ok(at >= 0, from);
  return text.slice(at, text.indexOf('\n  }\n', at));
};
const inOrder = (text, ...words) => words.reduce((from, word) => {
  const at = text.indexOf(word, from);
  assert.ok(at >= 0, word);
  return at + word.length;
}, 0);

test('Safe Browsing: no answer, a list the server does not have, and an old list are not "nothing found"', () => {
  const db = 'components/safe_browsing/core/browser/db/';
  // The word our server gives a list it does not have, which the browser must know.
  assert.ok(added(db + 'sb_local_database_manager.cc').includes(`kNoListState[] = "${new TextDecoder().decode(EMPTY_LIST_STATE)}"`));
  assert.match(added(db + 'database_manager.cc'), /CrescentProveDownloadUrlsUnlisted\([^{]*\{[^}]*std::move\(callback\)\.Run\(0\);\n\}/, 'a manager with no list proves nothing');
  assert.match(added(db + 'database_manager.cc'), /::CrescentIsDownloadListInForce\(\s*uint64_t list\) const \{\s*return false;/);
  const local = added(db + 'sb_local_database_manager.cc');
  assert.match(local, /WrapCallbackWithDefaultInvokeIfNotRun\(\s*std::move\(callback\), uint64_t\{0\}\)/, 'a lookup that is dropped is a no');
  // The answer is about the list that was searched, not the one that is here when it comes.
  assert.match(local, /const uint64_t list = crescent_download_list_number_;[^]*weak_factory_\.GetWeakPtr\(\), list,[^]*lookup_result\.results\.empty\(\) &&\s*CrescentIsDownloadListInForce\(list\);/);
  assert.match(local, /if \(list != crescent_download_list_number_ \|\|/);
  assert.match(local, /if \(crescent_download_list_state_ != response->new_client_state\(\)\) \{[^}]*\+\+crescent_download_list_number_;/);
  // A clock nobody sets, which goes on while the computer sleeps.
  assert.match(local, /RealTicks::Now\(\) - crescent_download_list_time_;/);
  assert.match(local, /crescent_download_list_time_ = base::time_internal::RealTicks::Now\(\);/);
  assert.doesNotMatch(local, /base::Time(Ticks)?::Now/);
  assert.match(local, /url\.is_valid\(\) && url\.SchemeIsHTTPOrHTTPS\(\)/, 'an address that is none is not hashed');
  assert.match(local, /crescent_download_list_state_\.clear\(\);/, 'and so is the answer of before Safe Browsing was off');
  assert.doesNotMatch(local, /get_hash_protocol_manager|PerformFullHashCheck|CheckDownloadUrl/, 'no lookup on the network, whose failures read as safe');
});

test('a download that a service worker answered says so', () => {
  const common = 'components/download/';
  assert.match(added(common + 'public/common/download_item.cc'), /DownloadItem::CrescentMayBeFromServiceWorker\(\) const \{\s*return true;/, 'an item that does not know');
  assert.match(added(common + 'internal/common/download_item_impl.cc'), /return request_info_\.fetched_via_service_worker;/);
});

test('the browser asks for that proof, and gives the core every fact', () => {
  const start = body(browser, 'void StartOpening(');
  assert.match(browser, /ListsOf\(Profile\* profile\) \{[^}]*!safe_browsing::IsSafeBrowsingEnabled\(\*profile->GetPrefs\(\)\)\) return nullptr;/);
  assert.match(body(browser, 'void VolumeKnown('), /if \(const auto lists = ListsOf\(profile\)\) \{\s*lists->CrescentProveDownloadUrlsUnlisted\(urls, std::move\(looked_up\)\);\s*\} else \{\s*std::move\(looked_up\)\.Run\(0\);/);
  assert.match(start, /from_service_worker = item->CrescentMayBeFromServiceWorker\(\);/);
  assert.match(start, /request\.urls = item->GetUrlChain\(\);/);
  assert.match(start, /every_hop_secure = !request\.urls\.empty\(\) && std::ranges::all_of\(request\.urls, .*url\.is_valid\(\) && url\.SchemeIs\(url::kHttpsScheme\)/);
  assert.match(start, /IsInsecure\(\) \|\| item->GetInsecureDownloadStatus\(\) != download::DownloadItem::InsecureDownloadStatus::SAFE/);
  assert.match(start, /user_gesture = item->HasUserGesture\(\);/);
  assert.match(start, /programs_quiet = start\.programs_quiet;/);
  // Chromium keeps the reason when the download goes on.
  assert.match(start, /interrupted = item->GetLastReason\(\) != download::DOWNLOAD_INTERRUPT_REASON_NONE;/);
  assert.match(start, /IsAllowedToOpenAutomatically\(finished\.file\)/);
  assert.equal((browser.match(/url_check_passed/g) ?? []).length, 1, 'set in one place');
  assert.match(body(browser, 'void AddressesLookedUp('), /url_check_passed = list != 0;/);
  const program = browser.slice(browser.indexOf('bool MayBeByProgram('), browser.indexOf('struct OpenRequest'));
  inOrder(program, 'source != download::DownloadSource::NAVIGATION && source != download::DownloadSource::FROM_RENDERER) return true;', 'kExtensionScheme', 'ScriptSessionCount() > 0', 'IsAnyPageDebugged()');
});

test('nothing is read for a download that is refused anyway, and few at a time', () => {
  inOrder(body(browser, 'void StartOpening('), 'EarlyDownloadOpenRefusal(', 'looked_up=*/false', 'kMaxRecordedDownloadBytes', 'NotOpened(', 'return;', 'CONTINUE_ON_SHUTDOWN', 'BindOnce(&IsOnLocalVolume, file)', '::VolumeKnown,');
  assert.doesNotMatch(body(browser, 'void StartOpening('), /open_limit_/, 'a volume that does not answer holds no place');
  inOrder(body(browser, 'void VolumeKnown('), 'if (IsEnding(profile)) return;', 'local_volume = local;', 'kDownloadNotOnLocalVolume', 'open_limit_.Reserve(', 'NotOpened(', 'return;', 'CrescentProveDownloadUrlsUnlisted(');
  assert.equal((browser.match(/IsOnLocalVolume\(/g) ?? []).length, 0, 'never asked on the UI thread');
  inOrder(body(browser, 'void AddressesLookedUp('), 'EarlyDownloadOpenRefusal(', 'looked_up=*/true', 'open_limit_.Release();', 'return;', 'BindOnce(&LookToOpen,');
  assert.equal((browser.match(/&LookToOpen\b/g) ?? []).length, 1);
});

test('a debugger or a script that let go shortly before the download is known, and nothing is asked for a rule that opens nothing', () => {
  const watch = browser.slice(browser.indexOf('class ProgramWatch'), browser.indexOf('bool MayBeByProgram('));
  assert.match(watch, /void DevToolsAgentHostDetached\(content::DevToolsAgentHost\* host\) override \{\s*if \(MayBeInNormalWindow\(host\)\) Seen\(\);/);
  assert.match(watch, /scripts_ = AddScriptMarksChanged\(base::BindRepeating\(&ProgramWatch::Seen,/);
  inOrder(watch, 'ProgramWatch() { Begin(/*nothing_before=*/true); }', 'if (on == watch_.running()) return;', 'Begin(/*nothing_before=*/false);', 'DevToolsAgentHost::RemoveObserver(this);', 'watch_.Stop();', 'watch_.Start(OpenClockMs(), nothing_before);', 'DevToolsAgentHost::AddObserver(this);');
  assert.match(browser, /programs_\.Set\(std::ranges::any_of\(rules\.rules, \[\]\(const config::DownloadRule& rule\) \{ return !rule\.open_with\.empty\(\); \}\)\);/);
  assert.equal((browser.match(/\bRulesChanged\(\)/g) ?? []).length, 3, 'the definition, at the start, and when the file changes');
  // The shorter time of the live test is not in a release.
  assert.match(crescent('download_rules.cc'), /#if !defined\(OFFICIAL_BUILD\)\n(?:(?!#endif)[^\n]*\n)*[^\n]*"crescent-test-download-quiet"/);
  // One that is there now, on a page or a worker. The live test itself holds the browser's own host all the time, and Chromium cannot say whose a tab that is gone was.
  assert.match(browser, /any_of\(content::DevToolsAgentHost::GetAll\(\), \[\]\(const auto& host\) \{ return host->IsAttached\(\) && MayBeInNormalWindow\(host\.get\(\)\); \}\);/);
  assert.match(browser, /if \(type == content::DevToolsAgentHost::kTypeBrowser\) return false;/);
  assert.match(browser, /type == content::DevToolsAgentHost::kTypeTab \? nullptr : host->GetBrowserContext\(\);/);
  // A script of a private window is not told by a download's fate.
  assert.match(browser, /return !context \|\| Profile::FromBrowserContext\(context\)->IsRegularProfile\(\);/);

  inOrder(body(browser, 'bool Apply('), 'rule.id == plan->rule_id && !rule.open_with.empty()', 'if (opens) {', 'start.places = request.places;', 'start.by_program = MayBeByProgram(item);', 'start.programs_quiet = programs_.Quiet();', '}');
  inOrder(body(browser, 'void Completed('), 'if (!opens && !cleans) return;', 'item->GetHash()');
});

test('what may have changed while the file was read is asked right before it is opened', () => {
  inOrder(body(browser, 'void LookedToOpen('), 'IsEnding(', 'LateRefusal(', 'open_limit_.Release();', 'return;', 'open_limit_.Opened(', 'OpenNow(');
  const late = body(browser, 'std::string LateRefusal(');
  assert.match(late, /ItemOf\(profile, answer\.ticket\.guid\)/);
  for (const word of ['item->GetState() == download::DownloadItem::COMPLETE', 'item->GetTargetFilePath() == answer.ticket.file', '!item->GetFileExternallyRemoved()',
    'DangerOf(item) == config::DownloadDanger::kNotDangerous', 'facts.opened = item->GetOpened()', 'lists = ListsOf(profile);',
    'facts.list_in_force = lists && lists->CrescentIsDownloadListInForce(answer.ticket.list);', 'facts.programs_allowed = ScriptRunner::Get().allowed();']) assert.ok(late.includes(word), word);
  assert.match(browser, /bool IsEnding\(Profile\* profile\) \{\s*return !profile \|\| profile->ShutdownStarted\(\) \|\| browser_shutdown::HasShutdownStarted\(\) \|\| browser_shutdown::IsTryingToQuit\(\);/);
  // The answer of macOS can come when the browser is closing, or after that of a newer download.
  inOrder(body(browser, 'void Opened('), 'if (IsEnding(profile.get())) return;', 'open_status_.Opened(ticket.number);');
  inOrder(body(browser, 'void NotOpened('), 'if (IsEnding(profile)) return;', 'open_status_.Refused(ticket.number,');
});

test('the app a rule names is the one of the rule\'s own reading, and its program is looked at too', () => {
  assert.match(body(browser, 'bool Apply('), /start\.places = request\.places;/);
  assert.match(body(browser, 'void StartOpening('), /request\.places = start\.places;/);
  assert.equal((browser.match(/PlacesNow\(\)/g) ?? []).length, 2, 'the definition, and the one reading');
  const app = browser.slice(browser.indexOf('std::string NamedAppRefusal('), browser.indexOf('OpenAnswer LookToOpen('));
  inOrder(app, 'LookAtCommandPath(', 'AppProgramRefusal(*real, ProgramOfApp(*real))');
});

test('once: the rule is taken off the download before anything is opened, and a file Chromium opened is left alone', () => {
  inOrder(body(browser, 'void Completed('), '!profile->IsRegularProfile()) return;', 'item->RemoveUserData(kRuleDataKey);', '!item->GetAutoOpened() && !item->GetOpened();', 'if (opens) StartOpening(');
  assert.equal((browser.match(/StartOpening\(/g) ?? []).length, 2, 'the one call and the definition');
  assert.equal((browser.match(/OpenNow\(/g) ?? []).length, 2);
});

test('only the reference to the file that was read is opened, never a path, and never by a test', () => {
  const sources = readdirSync(resolve(root, 'chromium/crescent')).filter(name => /\.(cc|h|mm)$/.test(name));
  assert.deepEqual(sources.filter(name => /HeldDownload::Open\(/.test(code(crescent(name)))).sort(), ['download_open_mac.mm', 'download_rules.cc']);
  const opener = code(crescent('download_open_mac.mm'));
  assert.equal((opener.match(/openURL/g) ?? []).length, 1);
  assert.match(opener, /openURLs:@\[ url \]\s*withApplicationAtURL:/, 'with an app that was chosen before');
  assert.match(opener, /NSURL\* url = held->reference_->url;/);
  for (const name of ['download_rules.cc', 'download_rules_files.cc', 'download_rules_mac.mm']) assert.doesNotMatch(code(crescent(name)), /openURL|platform_util::|OpenDownload\(|openFile/, name);
  // The stand-in is not in a release.
  assert.match(crescent('download_rules.cc'), /#if !defined\(OFFICIAL_BUILD\)\n(?:(?!#endif)[^\n]*\n)*constexpr char kTestOpenerSwitch\[\]/);
  assert.match(crescent('download_rules.cc'), /#if !defined\(OFFICIAL_BUILD\)\n  if \(const base::FilePath file = command_line\.GetSwitchValuePath\(kTestOpenerSwitch\)/);
});
