// Copyright 2026 Crescent Authors. MIT License.
// Source guards for your own pages (v0.2 step 7, row 20): the page draws text as text, its policy loads nothing, a Private window is told nothing and the wiring
// no smoke without Chromium's build can see. The rules of pages/ are in the core's tests and in pages_smoke; the page itself is tools/chromium-pages-live-smoke.mjs.
import assert from 'node:assert/strict';
import {readFileSync, readdirSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const crescent = name => read(`chromium/crescent/${name}`);
const code = text => text.replace(/^\s*\/\/.*$/gm, '');

test('no section\'s text can become markup: page.js sets text and nothing else', () => {
  const js = code(crescent('pages/page.js'));
  assert.doesNotMatch(js, /innerHTML|outerHTML|insertAdjacentHTML|document\.write|createContextualFragment|DOMParser|setHTML|srcdoc|\beval\b|new Function|setTimeout\(\s*['"]/);
  // The only addresses it sets: a link, after the check that it is a web address, and the frame the browser named.
  assert.deepEqual([...js.matchAll(/\.(href|src)\s*=\s*([^;]+);/g)].map(m => `${m[1]}=${m[2]}`), ['href=item.url', 'src=section.frame']);
  assert.match(js, /if \(item\.url && isWebAddress\(item\.url\)\)/);
  assert.match(js, /protocol === 'http:' \|\| protocol === 'https:'/);
  assert.match(js, /node\.setAttribute\('sandbox', ''\);/, 'the frame is allowed nothing');
  assert.doesNotMatch(crescent('pages/page.html'), /<script>|\son[a-z]+=|style=|https?:/, 'no inline script or style and nothing from outside');
});

test('the policy of the page and of its frame loads nothing from the network', () => {
  const ui = crescent('pages_ui.cc');
  for (const [directive, value] of [['DefaultSrc', "default-src 'none';"], ['ScriptSrc', "script-src 'self';"], ['StyleSrc', "style-src 'self';"], ['ImgSrc', "img-src 'self';"],
    ['FontSrc', "font-src 'none';"], ['ConnectSrc', "connect-src 'none';"], ['FrameSrc', 'frame-src chrome-untrusted://crescent-page-html/;'], ['FormAction', "form-action 'none';"],
    ['BaseURI', "base-uri 'none';"]]) {
    assert.ok(ui.includes(`OverrideContentSecurityPolicy(Directive::${directive}, "${value}");`), `the page: ${value}`);
  }
  const frame = ui.slice(ui.indexOf('void SetUpHtmlSource'), ui.indexOf('// --- Handler'));
  for (const value of ["default-src 'none'; sandbox;", "script-src 'none';", "style-src 'unsafe-inline';", 'img-src data:;']) assert.ok(frame.includes(`"${value}"`), `the frame: ${value}`);
  // The frame's source is made by its own untrusted controller, so that it is the same document wherever it is opened.
  assert.match(ui, /class CrescentPageHtmlUI : public ui::UntrustedWebUIController \{[^}]*SetUpHtmlSource\(Profile::FromWebUI\(web_ui\)\);/);
  assert.match(ui, /DefaultWebUIConfig\(content::kChromeUIUntrustedScheme, kPageHtmlHost\)/);
  assert.match(ui, /map\.AddUntrustedWebUIConfig\(std::make_unique<CrescentPageHtmlUIConfig>\(\)\);/);
  assert.equal([...ui.matchAll(/SetUpHtmlSource\(/g)].length, 2, 'made nowhere else');
  assert.doesNotMatch(ui, /DisableTrustedTypesCSP|DisableDenyXFrameOptions|SetAllowAllOrigins/);
});

test('a Private window is told nothing of a page: no service is made for it', () => {
  assert.match(crescent('pages_profile.cc'), /if \(!profile \|\| !profile->IsRegularProfile\(\)\) return nullptr;/);
  assert.match(crescent('pages_ui.cc'), /if \(!service\) \{\s*ResolveJavascriptCallback\(args\[0\], PrivatePageView\(\)\);\s*return;/);
  assert.doesNotMatch(crescent('pages_ui.cc'), /GetOriginalProfile/);
});

test('a script runs through the script runner, with the page as the file that declares it', () => {
  const service = crescent('pages_service.cc');
  assert.match(service, /request\.kind = ScriptKind::kPage;/);
  assert.match(service, /request\.declared_in = [^;]*kPagesFolderName[^;]*kPageFileName\);/);
  assert.match(crescent('pages_profile.cc'), /ScriptRunner::Get\(\)\.Run\(/);
  assert.doesNotMatch(service + crescent('pages_read.cc'), /LaunchProcess|posix_spawn|execv/);
});

test('the pages are registered, built and followed', () => {
  assert.match(crescent('onboarding_ui.cc'), /RegisterPagesWebUIConfig\(map\);/);
  const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
  for (const added of ['"//crescent/pages_ui.cc"', '"//crescent:pages_profile",', '"//crescent:pages_resources",', '"//crescent:pages_ui_public",']) assert.ok(patch.includes(added), added);
  const build = crescent('BUILD.gn');
  assert.match(build, /action\("pages_resources"\) \{[^}]*"pages\/page\.html",\s*"pages\/page\.css",\s*"pages\/page\.js",\s*"theme_vars\/theme_vars\.js",/);
  assert.match(build, /executable\("pages_smoke"\)/);
  assert.match(read('tools/build-chromium.py'), /'pages_smoke'[,)]/);
  assert.match(crescent('pages_profile.cc'), /SubscribeToPages\(/);
  assert.match(crescent('config_service.cc'), /if \(batch\.pages_changed\) pages_subscribers_\.Notify\(\);/);
});

test('a pin of a page stays on this computer', () => {
  assert.match(crescent('phone_sync_collect.cc'), /if \(OwnPageName\(GURL\(url\)\)\) continue;/);
});

test('the page is named by the committed address of the main frame, by the one rule, and never by a message', () => {
  const ui = crescent('pages_ui.cc');
  assert.match(ui, /if \(args\.empty\(\) \|\| !frame \|\| !frame->IsInPrimaryMainFrame\(\)\) return;/);
  assert.match(ui, /OwnPageName\(frame->GetLastCommittedURL\(\)\)/);
  assert.doesNotMatch(ui, /args\[1\]/);
  assert.doesNotMatch(code(crescent('pages/page.js')), /location\./);
  assert.match(crescent('pages/page.js'), /!page\.state\) return;/);
});

test('programs run only for a page that is shown, and stop when its places go', () => {
  const ui = crescent('pages_ui.cc');
  assert.match(ui, /Watch\(web_contents\(\)->GetVisibility\(\) == content::Visibility::VISIBLE\);/);
  assert.match(ui, /Watch\(visibility == content::Visibility::VISIBLE\);/);
  assert.equal([...ui.matchAll(/AddViewer\(/g)].length, 1, 'only Watch counts a place');
  assert.match(ui, /void OnJavascriptDisallowed\(\) override \{ Leave\(\); \}/);
  assert.match(ui, /void PrimaryMainFrameRenderProcessGone\(base::TerminationStatus\) override \{ Leave\(\); \}/);
  assert.match(ui, /Watch\(false\);\s*if \(service_ && !name_\.empty\(\)\) service_->StopIfUnshown\(name_\);/);
});

test('a mod that goes takes its data in the same call, and nothing of a call is held while pages/ is read', () => {
  const service = crescent('mods_service.cc');
  const unloaded = service.slice(service.indexOf('void ModsService::OnExtensionUnloaded'), service.indexOf('void ModsService::OnExtensionEnabled'));
  assert.match(unloaded, /api_events_->OnModGone\(\*extension\);\s*if \(!engine_\) return;/);
  assert.match(crescent('mod_api_events.cc'), /pages->ForgetMod\(manifest->mod_id\)/);
  assert.doesNotMatch(crescent('mod_api_pages.cc'), /WhenLoaded|RespondLater/);
});

test('a page fetches only after a click of the person in the page: nothing else records the OK', () => {
  const ui = crescent('pages_ui.cc');
  assert.match(ui, /contents->GetVisibility\(\) != content::Visibility::VISIBLE \|\| !contents->GetPrimaryMainFrame\(\)->ConsumeTransientUserActivation\(\)\) return;[\s\S]{0,200}service_->Allow\(name_, hosts\);/);
  assert.equal((ui.match(/->Allow\(/g) || []).length, 1);
  const others = readdirSync(resolve(root, 'chromium/crescent'), {recursive: true}).map(String)
    .filter(name => /\.(cc|h|mm)$/.test(name) && !/_smoke\./.test(name));
  const writers = others.filter(name => /SetAllowedHosts\(|kPagesAllowedHostsPref/.test(crescent(name))).sort();
  assert.deepEqual(writers, ['pages_consent_prefs.h', 'pages_profile.cc', 'pages_service.cc', 'pages_service.h', 'workspace_prefs.h']);
  const service = code(crescent('pages_service.cc'));
  assert.deepEqual([...service.matchAll(/SetAllowedHosts\((\w+), (\{\}|\w+)\)/g)].map(m => m[2]), ['hosts', '{}', '{}'], 'recorded by Allow, forgotten by Revoke and for a removed page');
  assert.match(service, /if \(removed\(page_id\)\) host_->SetAllowedHosts\(page_id, \{\}\);/);
  assert.match(service, /if \(!page \|\| hosts\.empty\(\) \|\| FetchHosts\(page->file\) != hosts\) return false;/);
  assert.doesNotMatch(read('native/core/config/settings_map.cc'), /pages/);
});

test('what a page fetches carries nothing of the person and is kept nowhere', () => {
  const fetch = code(crescent('pages_fetch.cc'));
  for (const line of ['request->credentials_mode = network::mojom::CredentialsMode::kOmit;', 'request->referrer_policy = net::ReferrerPolicy::NO_REFERRER;',
    'request->load_flags = net::LOAD_DISABLE_CACHE | net::LOAD_DO_NOT_SAVE_COOKIES;', 'request->headers.SetHeader(net::HttpRequestHeaders::kUserAgent, kPagesUserAgent);',
    'local_network_access_request_policy = network::mojom::LocalNetworkAccessRequestPolicy::kBlock;', 'SetURLLoaderFactoryOptions(network::mojom::kURLLoadOptionBlockLocalRequest);',
    'request->headers.SetHeader(net::HttpRequestHeaders::kAcceptLanguage, kPagesAcceptLanguage);']) {
    assert.ok(fetch.includes(line), line);
  }
  assert.doesNotMatch(fetch + code(crescent('pages_service.cc')), /WriteFile|DownloadToFile|ImportantFileWriter/);
  assert.match(crescent('request_policy.cc'), /AnnotationHash\("crescent_page_section"\)/);
  assert.match(fetch, /DefineNetworkTrafficAnnotation\("crescent_page_section"/);
});
