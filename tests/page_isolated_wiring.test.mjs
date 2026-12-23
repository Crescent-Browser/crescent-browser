// What keeps a script's own JavaScript, and the person's extensions, apart from each other's pages, where no smoke can see it. The behaviour is
// chromium/crescent/control_smoke.cc (ThrowawaySessions) and tools/chromium-page-isolated-live-smoke.mjs.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';

const read = path => readFileSync(new URL('../' + path, import.meta.url), 'utf8');
const crescent = file => read('chromium/crescent/' + file);
const patch = read('chromium/patches/0024-page-isolated.patch');
const section = file => patch.split('diff --git ').find(part => part.startsWith('a/' + file + ' ')) ?? '';
// Each of `words` is in `text`, after the one before it.
const inOrder = (text, ...words) => words.reduce((from, word) => {
  const at = text.indexOf(word, from);
  assert.ok(at >= 0, word);
  return at + word.length;
}, 0);
const added = file => section(file).split('\n').filter(line => line.startsWith('+')).map(line => line.slice(1)).join('\n');

test('the protocol client sends Runtime.evaluate only to a page of a throwaway session that goes on', () => {
  const client = crescent('page_devtools_client.cc');
  const message = client.slice(client.indexOf('int PageDevToolsClient::Message('));
  const gate = message.indexOf('if (method == kEvaluate && (!web_contents() || ScriptContextPlace(web_contents()->GetBrowserContext()).empty())) return 0;');
  assert.ok(gate > 0 && gate < message.indexOf('++last_id_'), 'before the message is written');
  // Every message to a page is written there.
  assert.equal((client.match(/\\"method\\":/g) ?? []).length, 1);
});

test('only a context made for a session is marked with a place, and the mark is emptied before its windows close', () => {
  const contexts = crescent('script_contexts.cc');
  assert.match(contexts, /CreateUniqueForDevTools\(\), \/\*create_if_needed=\*\/true\);\n  SetScriptContext\(profile, place\);/);
  inOrder(contexts.slice(contexts.indexOf('void Release('), contexts.indexOf('struct WhenGone')), 'SetScriptContext(profile, std::string());', 'GetAllDownloads(', '->Cancel(');
  inOrder(contexts.slice(contexts.indexOf('void ScriptContexts::End(Profile* profile)')), 'Release(profile);', '&Close');
  inOrder(contexts.slice(contexts.indexOf('ScriptContexts::~ScriptContexts('), contexts.indexOf('Profile* ScriptContexts::Make(')), 'Release(context.profile);', 'RemoveFolder(context.folder);');
  assert.equal((crescent('control_browser.cc').match(/SetScriptContext\(/g) ?? []).length, 0);
});

test('one picture of a tab at a time, and a page whose picture was lost gets its size back', () => {
  const client = crescent('page_devtools_client.cc');
  assert.match(client, /if \(method == kPicture && picture_\) return 0;\n  const int id = \+\+last_id_;/);
  // Only the answer to a picture may be larger than a page is let be.
  assert.match(client, /const bool picture = leading && PictureAnswered\(\*leading\);\n  if \(message\.size\(\) > \(picture \? control::kMaxCdpPicture : control::kMaxCdpMessage\)\)/);
  for (const from of ['PageDevToolsClient::~PageDevToolsClient() {', 'void PageDevToolsClient::AgentHostClosed(', 'void PageDevToolsClient::PrimaryPageChanged(']) {
    const body = client.slice(client.indexOf(from), client.indexOf('\n}', client.indexOf(from)));
    assert.ok(body.includes('PictureLost();'), from);
  }
  assert.match(crescent('control_browser.cc'), /facts\.may_capture = CanCaptureContents\(page\);/);
});

test('a private or Guest window has no place, so no call finds it', () => {
  assert.match(crescent('control_browser.cc'), /std::string PlaceOf\(Profile\* profile\) \{ return profile->IsRegularProfile\(\) \? DirOf\(profile\) : ScriptContextPlace\(profile\); \}/);
});

test('nothing is downloaded in a throwaway session but into its own folder, whatever a policy says of downloads', () => {
  // The answer is a mark of the context, off whenever the place is set or emptied, and no preference, which a policy could win over.
  const marks = crescent('script_marks.cc');
  assert.match(marks, /return mark && !mark->downloads;/);
  assert.match(marks, /  bool downloads = false;/);
  inOrder(marks.slice(marks.indexOf('void SetScriptContext(')), 'MarkOf(context)->downloads = false;', 'void AllowScriptDownloads(', 'mark->downloads = true;');
  const contexts = crescent('script_contexts.cc');
  assert.ok(!contexts.includes('kDownloadRestrictions'));
  assert.equal((contexts.match(/AllowScriptDownloads\(/g) ?? []).length, 1);
  const made = contexts.slice(contexts.indexOf('void ScriptContexts::FolderMade('), contexts.indexOf('void ScriptContexts::Keep('));
  inOrder(made, 'downloads.empty() || ScriptContextPlace(profile.get()).empty()) return;', 'if (prefs->IsDownloadPathManaged() || prefs->PromptForDownload()) return;', 'SetDownloadPath(', 'AllowScriptDownloads(');
  // Asked before a file is there: for every download that comes from an address, and for a page that is saved.
  const delegate = section('chrome/browser/download/chrome_download_manager_delegate.cc').replaceAll('\n ', '\n');
  assert.match(delegate, /bool is_content_initiated,\n    content::WebContents\* web_contents\) \{\n(?:\+  \/\/.*\n)+\+  if \(crescent::AreDownloadsOff\(profile_\)\) \{\n\+    return true;/);
  // Asked too when a download comes to be given its place, before anything else: one whose first answer was an error comes only here, and may start again.
  assert.match(delegate, /DownloadTargetCallback\* callback\) \{\n(?:\+  \/\/.*\n)+\+  if \(crescent::AreDownloadsOff\(profile_\)\) \{\n\+    download::DownloadTargetInfo target_info;\n\+    target_info\.interrupt_reason =\n\+        download::DOWNLOAD_INTERRUPT_REASON_USER_CANCELED;\n\+    std::move\(\*callback\)\.Run\(std::move\(target_info\)\);\n\+    return true;/);
  // Making the download manager turns the question of where to save on, so it is made first.
  inOrder(contexts.slice(contexts.indexOf('Profile* ScriptContexts::Make('), contexts.indexOf('void ScriptContexts::FolderMade(')),
    'DownloadPrefs::FromBrowserContext(profile)', 'SetBoolean(prefs::kPromptForDownload, false);', 'base::BindOnce(&MakeFolder');
  assert.match(delegate, /SavePackagePathPickedCallback callback\) \{\n(?:\+  \/\/.*\n)+\+  if \(crescent::AreDownloadsOff\(profile_\)\) \{\n\+    return;/);
  assert.match(added('chrome/browser/download/BUILD.gn'), /"\/\/crescent:script_marks"/);
  // The folder is removed again when the context has really gone.
  assert.match(contexts, /SetUserData\(&kWhenGoneKey, std::make_unique<WhenGone>\(base::BindOnce\(&ScriptContexts::RemoveFolder,/);
});

test('a throwaway session signs in with no certificate of the person, before anything is chosen or asked', () => {
  assert.match(section('chrome/browser/chrome_content_browser_client.cc').replaceAll('\n ', '\n'),
    /ClientCertificateDelegate> delegate\) \{\n(?:\+  \/\/.*\n)+\+  if \(Profile::FromBrowserContext\(browser_context\)->IsDevToolsOTRProfile\(\)\) \{\n\+    delegate->ContinueWithCertificate\(nullptr, nullptr\);\n\+    return base::OnceClosure\(\);/);
});

test('a page that opens in a new tab is a tab of the session, and never a Peek', () => {
  const peek = crescent('peek.cc');
  for (const from of ['bool MaybeOpenPeek(', 'bool MaybePeekNewContents(']) {
    const body = peek.slice(peek.indexOf(from), peek.indexOf('\n}', peek.indexOf(from)));
    assert.ok(body.includes('.script_session = IsScriptContext(browser->GetProfile()),'), from);
  }
});

test('a line of the log says no site when the call named a throwaway session, whatever refused it', () => {
  const finish = crescent('control_dispatcher.cc');
  inOrder(finish.slice(finish.indexOf('void ControlDispatcher::Finish(')), 'IsPageVerb(asked->verb) ? asked->session : pending.of_session', 'pages_.IsThrowaway(pending.profile_dir, name)', 'log_.Run(');
});

test('extensions are kept out of such a context wherever they are let into a private window', () => {
  assert.match(added('chrome/browser/extensions/chrome_extensions_browser_client.cc'), /return Profile::FromBrowserContext\(context\)->IsDevToolsOTRProfile\(\);/);
  assert.equal((added('extensions/browser/extension_util.cc').match(/IsContextClosedToExtensions/g) ?? []).length, 2);
  // The event only compares its context, which may be gone.
  assert.match(added('extensions/browser/events/event_dispatch_helper.cc'), /IsValidContext\(from\) &&\n\s+client->IsContextClosedToExtensions\(from\)/);
  assert.equal((added('extensions/browser/api/web_request/extension_web_request_event_router.cc').match(/IsClosedToExtensions\(browser_context\)/g) ?? []).length, 2);
  for (const file of ['chrome/browser/extensions/api/tabs/tabs_api.cc', 'chrome/browser/extensions/browser_window_util.cc', 'chrome/browser/net/profile_network_context_service.cc']) {
    assert.match(added(file), /IsDevToolsOTRProfile\(\)/, file);
  }
});

test('nothing the person saved goes into a page a script holds, or into a throwaway session, and nothing is saved from one', () => {
  assert.match(crescent('script_marks.cc'), /bool IsAutofillOff\(content::WebContents\* page\) \{ return page && \(IsScriptPage\(page\) \|\| IsScriptContext\(page->GetBrowserContext\(\)\)\); \}/);
  // Each hook is the first thing its function does.
  const hooks = {
    'chrome/browser/password_manager/chrome_password_manager_client.cc': /base::optional_ref<const GURL> url\) const \{\n(?:\+  \/\/.*\n)+\+  if \(crescent::IsAutofillOff\(web_contents\(\)\)\) \{\n\+    return false;/,
    'components/password_manager/content/browser/content_password_manager_driver.cc': /PasswordFormFillData& form_data\) \{\n(?:\+  \/\/.*\n)+\+  if \(crescent::IsAutofillOff\(\n\+          content::WebContents::FromRenderFrameHost\(render_frame_host_\)\)\) \{\n\+    return;/,
    'components/autofill/content/browser/content_autofill_driver.cc': /mojom::SubmissionSource submission_source\) \{\n(?:\+  \/\/.*\n)+\+  if \(crescent::IsAutofillOff\(\n\+          content::WebContents::FromRenderFrameHost\(render_frame_host\(\)\)\)\) \{\n\+    return;/,
    'chrome/browser/ui/autofill/chrome_autofill_client.cc': /FieldGlobalId expected_field_id\) \{\n(?:\+  \/\/.*\n)+\+  if \(crescent::IsAutofillOff\(web_contents\(\)\)\) \{\n\+    return;/,
    'chrome/browser/ui/autofill/payments/chrome_payments_autofill_client.cc': /IsAutofillPaymentMethodsEnabled\(\) const \{\n(?:\+  \/\/.*\n)+\+  if \(crescent::IsAutofillOff\(web_contents\(\)\)\) \{\n\+    return false;/,
  };
  for (const [file, hook] of Object.entries(hooks)) assert.match(section(file).replaceAll('\n ', '\n'), hook, file);
  for (const file of ['chrome/browser/password_manager/BUILD.gn', 'components/password_manager/content/browser/BUILD.gn', 'components/autofill/content/browser/BUILD.gn', 'chrome/browser/ui/autofill/BUILD.gn', 'chrome/browser/ui/autofill/payments/BUILD.gn']) {
    assert.match(added(file), /"\/\/crescent:script_marks"/, file);
  }
});
