// Copyright 2026 Crescent Authors. MIT License.
// Source guards for SuperBoost CSS (v0.2 step 6, PR 5): the wiring a refactor could quietly undo and no native smoke sees. The rules are checked by the ctest
// crescent_config_superboost_plan and by superboost_smoke.
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const crescent = name => read(`chromium/crescent/${name}`);

// The id Chromium gives an extension with this `key`: the first 16 bytes of the SHA-256 of the key's DER, as hex with 0-f written a-p.
function extensionIdFor(base64Key) {
  const hex = createHash('sha256').update(Buffer.from(base64Key, 'base64')).digest('hex').slice(0, 32);
  return [...hex].map(c => String.fromCharCode('a'.charCodeAt(0) + parseInt(c, 16))).join('');
}

test('the extension id in the code is the id of the manifest key', () => {
  const manifest = JSON.parse(crescent('superboost/extension/manifest.json'));
  const id = extensionIdFor(manifest.key);
  assert.match(crescent('superboost_plan.h'), new RegExp(`kSuperBoostExtensionId\\[\\] = "${id}"`));
  assert.ok(crescent('superboost_plan.h').includes(`chrome-extension://${id}/crescent-superboost/`), 'the stylesheets are under the extension\'s own address');
  // The blocking extension has its own key, so the two never share an id.
  assert.notEqual(id, extensionIdFor(JSON.parse(crescent('content_blocking/extension/manifest.json')).key ?? ''));
});

test('the manifest asks for what the boosts need and nothing a page can reach', () => {
  const manifest = JSON.parse(crescent('superboost/extension/manifest.json'));
  assert.equal(manifest.manifest_version, 3);
  // storage: a boost's own data. crescent: what a boost's script asks chrome.crescent, through the worker.
  assert.deepEqual(manifest.permissions, ['userScripts', 'storage', 'crescent']);
  assert.deepEqual(manifest.host_permissions, ['http://*/*', 'https://*/*']);
  assert.deepEqual(manifest.background, {service_worker: 'service_worker.js'});
  assert.ok(!manifest.content_scripts && !manifest.web_accessible_resources && !manifest.externally_connectable, 'no static script, nothing a page or another extension can reach');
  assert.ok(!/unsafe-eval|unsafe-inline|https?:/.test(manifest.content_security_policy.extension_pages), 'a strict policy');
});

test('patch 0016 adds the component, keeps inline CSS and gives each stylesheet its address as a key', () => {
  const patch = read('chromium/patches/0016-superboost-css.patch');
  for (const file of ['chrome/browser/extensions/component_loader.cc', 'chrome/browser/extensions/component_loader.h', 'extensions/browser/extension_user_script_loader.cc',
                      'extensions/renderer/user_script_injector.cc', 'chrome/browser/profiles/BUILD.gn', 'chrome/browser/profiles/chrome_browser_main_extra_parts_profiles.cc',
                      'chrome/browser/ui/views/frame/BUILD.gn', 'chrome/BUILD.gn'])
    assert.ok(patch.includes(`+++ b/${file}\n`), `${file} is in the patch`);
  assert.match(patch, /\+\s+AddCrescentSuperBoostExtension\(\);/);
  assert.match(patch, /resources\.AppendASCII\("crescent_superboost"\)/);
  assert.match(patch, /\+\s+for \(size_t i = 0; i < script_metadata->css_scripts\(\)\.size\(\); i\+\+\)/);
  assert.match(patch, /blink::WebStyleSheetKey\([\s+]*blink::WebString::FromAscii\(file->url\(\)\.spec\(\)\)\)/);
  // The key is the SuperBoost extension's only: its id and its scripts' prefix, so another extension's stylesheets have none, as before.
  assert.match(patch, /if \(script_->host_id\(\)\.id == "pghoofgodmipoaapiibacekpmjmcicgg" &&[\s+]*script_->id\(\)\.starts_with\("_dc_crescent-superboost\."\)\)/);
  assert.ok(!/^\+\s+sources\.push_back\(CSSSource\{[^\n]*\n?\s*blink::WebStyleSheetKey\(blink::WebString/m.test(patch), 'the key is not given to every script');
  // The copy keeps the whole text: by its length, not up to a NUL byte.
  assert.match(patch, /\+\s+std::string inline_code\(script\.css_scripts\(\)\.at\(i\)->GetContent\(\)\);/);
  assert.ok(!/css_scripts\(\)\.at\(i\)->GetContent\(\)\.data\(\)/.test(patch), 'no copy through data()');
  // Linux and Windows have the manifest in the build output too.
  assert.match(patch, /\+\s+data_deps \+= \[ "\/\/crescent:crescent_superboost_extension" \]/);
  assert.match(patch, /\+\s+crescent::SuperBoostServiceFactory::GetInstance\(\);/);
  assert.match(patch, /\+\s+"\/\/crescent:superboost_service",/);
  assert.match(patch, /\+\s+sources \+= \[ "\/\/crescent\/superboost_tabs\.cc" \]/);
  assert.match(patch, /\+\s+"\/\/crescent:crescent_superboost_extension",/);
  assert.match(patch, /\+\s+sources \+= \[ "\/\/crescent\/superboost_zap\.cc" \]/);
  // The extension is added where the blocking one is: not in a test run that skips session components.
  assert.match(patch, /if \(!skip_session_components\) \{\n\s+AddCrescentBlockingExtension\(\);\n\+\s+\/\/[^\n]*\n\+\s+\/\/[^\n]*\n\+\s+AddCrescentSuperBoostExtension\(\);/);
});

test('every source file is a target, the smoke is buildable, and the bundle carries the manifest', () => {
  const gn = crescent('BUILD.gn');
  for (const target of ['superboost_plan', 'superboost_read', 'superboost_scripts', 'superboost_engine', 'superboost_service'])
    assert.match(gn, new RegExp(`source_set\\("${target}"\\)`), `${target} is a target`);
  assert.match(gn, /executable\("superboost_smoke"\)/);
  assert.match(gn, /bundle_data\("crescent_superboost_extension"\) \{\n\s+sources = \[ "superboost\/extension\/manifest\.json", "superboost\/extension\/service_worker\.js", "superboost\/extension\/zap\.js" \]\n\s+outputs = \[ "\{\{bundle_resources_dir\}\}\/crescent_superboost\//);
  assert.match(gn, /\} else if \(is_win \|\| is_linux \|\| is_chromeos\) \{\n\s+copy\("crescent_superboost_extension"\) \{\n\s+sources = \[ "superboost\/extension\/manifest\.json", "superboost\/extension\/service_worker\.js", "superboost\/extension\/zap\.js" \]\n\s+outputs = \[ "\$root_out_dir\/resources\/crescent_superboost\//);
  assert.match(read('tools/build-chromium.py'), /'superboost_smoke'/);
  assert.match(read('native/core/config/CMakeLists.txt'), /crescent_config_superboost_plan_test/);
  const manifest = JSON.parse(crescent('PROVENANCE.json')).files;
  for (const file of ['superboost_plan.h', 'superboost_plan.cc', 'superboost_read.h', 'superboost_read.cc', 'superboost_scripts.h', 'superboost_scripts.cc', 'superboost_engine.h',
                      'superboost_engine.cc', 'superboost_service.h', 'superboost_service.cc', 'superboost_tabs.h', 'superboost_tabs.cc', 'superboost_smoke.cc', 'superboost/extension/manifest.json',
                      'superboost/extension/zap.js', 'superboost_zap.h', 'superboost_zap.cc', 'superboost_zap_policy.h',
                      'superboost_script_policy.h', 'superboost_script_policy.cc', 'superboost_shim.h', 'superboost_shim.cc', 'superboost_api.h', 'superboost_api.cc',
                      'superboost/extension/service_worker.js'])
    assert.ok(manifest[file], `${file} has a provenance entry`);
});

test('pages get the helper where the older Boosts helper is attached, and the service is a keyed service of regular Profiles only', () => {
  assert.match(crescent('boost_engine.cc'), /BoostPageHelper::CreateForWebContents\(contents\);\n[^\n]*\n\s+AttachSuperBoosts\(contents\);/);
  const service = crescent('superboost_service.cc');
  assert.match(service, /if \(!profile->IsRegularProfile\(\)\) return nullptr;/);
  const tabs = crescent('superboost_tabs.cc');
  // The tabs add by the one rule the button and the command ask. What they take off, they take off whatever the document's type, in a regular Profile only.
  assert.match(tabs, /SuperBoostsForDocument\([^;]*SuperBoostMayAct\(web_contents\(\), frame\)\)/);
  assert.match(tabs, /if \(!profile \|\| !profile->IsRegularProfile\(\)\) return false;/);
  assert.match(service, /if \(!profile \|\| !profile->IsRegularProfile\(\)\) return false;/);
  assert.match(tabs, /kSuperBoostThemeKey/);
  assert.match(tabs, /extensions::mojom::CSSOrigin::kUser/);
  // The theme sheet is never registered: it is only given to a tab a boost is for.
  assert.ok(!/ThemeVariablesCssFor|ThemeTokensForContents/.test(crescent('superboost_engine.cc') + crescent('superboost_scripts.cc') + crescent('superboost_plan.cc')));
});

test('a script runs only through the plan the policy makes, and only a click in Crescent\'s own window writes the switch', () => {
  const engine = crescent('superboost_engine.cc');
  const tabs = crescent('superboost_tabs.cc');
  // Both ways a script gets to a page start from the one plan, which holds safe mode, the switch and the approved bytes.
  assert.match(engine, /for \(const SuperBoostScriptRun& run : PlanSuperBoostScripts\(\*current, gate_\)\)/);
  assert.match(tabs, /for \(const SuperBoostScriptRun& run : PlanSuperBoostScripts\(\*snapshot, engine->script_gate\(\)\)\)/);
  assert.ok(!/PlanUserScript\(/.test(engine + tabs), 'no other plan');
  const callers = ['chromium/crescent/superboost_site.cc', 'chromium/crescent/settings_view.cc', 'chromium/crescent/command_bar.cc', 'chromium/crescent/superboost_api.cc',
                   'chromium/crescent/superboost_tabs.cc', 'chromium/crescent/superboost_engine.cc'];
  assert.deepEqual(callers.filter(file => /SetScriptsOn\(/.test(read(file))), ['chromium/crescent/superboost_site.cc', 'chromium/crescent/settings_view.cc']);
  // Besides the switch, only the approval of a boost as code from elsewhere writes a record: after it went through, from the bytes that were installed.
  const prompt = crescent('code_trust_prompt.cc');
  assert.match(prompt, /if \(outcome\.ok && asked\.kind == config::CodeKind::kBoost && asked\.profile\) \{\s*if \(SuperBoostService\* service [^\n]*\n\s*service->ApproveScriptsFromElsewhere\(asked\.id, boost\.toml, boost\.script, asked\.off_mark\);/);
  // Finish answers ok also when the last record was not written: the switch asks for the recorded state, and a later switch off wins.
  assert.match(prompt, /trust\.StateOf\(kind, id\) != CodeTrust::State::kApproved\) \{\s*boost = ApprovedBoost\(\);/);
  assert.match(crescent('superboost_service.cc'), /ApproveScriptsFromElsewhere\([^{]*\{[^}]*if \(off_mark != ScriptsOffMark\(id\)\) return;/);
  assert.match(prompt, /boost\.script = prepared\.File\(config::kBoostScriptFileName\);\s*config::ApprovalOutcome outcome = trust\.Finish\(std::move\(prepared\)/);
  assert.deepEqual([...callers, 'chromium/crescent/code_trust_prompt.cc', 'chromium/crescent/mods_service.cc', 'chromium/crescent/control_browser.cc']
    .filter(file => /ApproveScriptsFromElsewhere\(/.test(read(file))), ['chromium/crescent/code_trust_prompt.cc']);
  // A call for a boost: only the component may make it, and it has the permissions the service worked out for that boost and document, never others.
  assert.match(crescent('mod_api_gate.cc'), /RunForBoost\([^{]*\{\s*config::ModApiCaller caller = CallerOf\(function\);\s*if \(caller\.kind != config::ModCallerKind::kSuperBoost\) \{/);
  assert.match(crescent('superboost_api.cc'), /permissions = service->PermissionsFor\(frame, call\[0\]\.GetString\(\)\);[\s\S]*WorldIsOld\([\s\S]*runs an earlier version[\s\S]*[\s\S]*RunForBoost\(this, std::move\(permissions\)/);
  // The record is the Profile's, never the config folder's.
  const service = crescent('superboost_service.cc');
  assert.match(service, /RegisterDictionaryPref\(kScriptsPref\)/);
  assert.match(service, /gate\.safe_mode = !config \|\| config->safe_mode_on\(\);/);
  assert.match(service, /SuperBoostScriptSeen\(\*entry\) != seen/);
  // The boost is the world's: the worker never takes its name from the message.
  const worker = crescent('superboost/extension/service_worker.js');
  assert.match(worker, /const world = sender\.userScriptWorldId;/);
  assert.match(worker, /chrome\.crescentBoosts\.call\(world, document, method, args\)/);
  // What Chromium's own limit would put in the default world has no messaging there.
  assert.match(service, /UserScriptWorldInfo::New\(extension->id\(\), std::nullopt, kWorldPolicy, \/\*enable_messaging=\*\/false\)/);
  // Windows has no code trust, so no script runs there.
  assert.match(service, /gate\.unsupported = BUILDFLAG\(IS_WIN\);/);
  // A boost's key with no command on the page in front is as if unbound, on the path a mod panel's key takes.
  assert.match(crescent('mod_panels.cc'), /if \(target\.starts_with\("boost\."\)\) \{[^}]*return !SuperBoostHasCommand\(/);
  // The page is given a boost's default key first.
  assert.match(crescent('settings_shortcuts.cc'), /key\.priority = ShortcutPriority::kWebsite;/);
  assert.ok(!/message\??\.(boost|id)\b/.test(worker), 'nothing in the message names a boost');
  assert.ok(!/onMessage\.|onMessageExternal|onConnect/.test(worker), 'only user scripts are heard');
});

test('patch 0019 tells the worker the world a message came from, and registers crescentBoosts', () => {
  const patch = read('chromium/patches/0019-superboost-js.patch');
  for (const file of ['extensions/common/mojom/message_port.mojom', 'extensions/renderer/ipc_message_sender.cc', 'extensions/renderer/api/messaging/native_renderer_messaging_service.cc',
                      'chrome/common/extensions/api/crescent_boosts.json', 'chrome/common/extensions/api/api_sources.gni', 'chrome/browser/extensions/api/BUILD.gn'])
    assert.ok(patch.includes(`+++ b/${file}\n`), `${file} is in the patch`);
  assert.match(patch, /\+\s+sender_builder\.Set\("userScriptWorldId",/);
  assert.match(patch, /\+\s+data\.ReadUserScriptWorldId\(&out->user_script_world_id\);/);
  assert.match(patch, /\+\s+"\/\/crescent:superboost_api",/);
  assert.match(patch, /\+\s+CRESCENTBOOSTS_CALL = 2010,/);
  // Only the component's own worlds are named to its worker.
  assert.match(patch, /\+\s+if \(extension->id\(\) == "pghoofgodmipoaapiibacekpmjmcicgg" &&[\s+]*script_context->blink_isolated_world_id\(\)\) \{\n\+\s+info->source_endpoint\.user_script_world_id =/);
  assert.equal(patch.match(/^\+.*source_endpoint\.user_script_world_id =/gm).length, 1, 'no other place sets it');
});

test('the manual has the SuperBoost page, and the index links it', () => {
  assert.match(read('docs/manual/README.md'), /\(superboost\.md\)/);
  const page = read('docs/manual/superboost.md');
  assert.match(page, /superboosts\//);
  assert.match(page, /style\.css/);
});

test('Zap: the picker runs only when the person asks, in the extension\'s isolated world, and only what the core builds again is written', () => {
  const zap = crescent('superboost_zap.cc');
  assert.match(zap, /extensions::mojom::ExecutionWorld::kIsolated/);
  assert.match(zap, /config::ReportedZapSelector\(\*text\)/);
  // Picking ends with its tab's turn, the extension and Escape anywhere in the window; the page is told only its own line.
  assert.match(zap, /tab->RegisterWillDeactivate\(/);
  assert.match(zap, /tab->RegisterWillDetach\(/);
  assert.match(zap, /CreateWindowMonitor\(this, browser->GetWindow\(\)->GetNativeWindow\(\), \{ui::EventType::kKeyPressed\}\)/);
  assert.match(zap, /if \(extension->id\(\) == kSuperBoostExtensionId\) End\(\);/);
  assert.match(zap, /GetQuotedJSONString\(target_\.line\)/);
  assert.ok(!/GetQuotedJSONString\(target_\.(more|line \+)/.test(zap));
  assert.match(zap, /AddKeyPressEventCallback/);
  assert.match(zap, /config::BoostPageRefused\(url\.host\(\), url\.path\(\)\)/);
  assert.match(zap, /if \(!SuperBoostMayAct\(page, main\)|if \(!service \|\| !SuperBoostMayAct\(page, main\)\)/);
  // No script, file or command of a script starts it.
  assert.match(read('native/core/control/command_classes.cc'), /\{"superboost\.zap", kNever, kKeeps\}/);
  assert.match(crescent('defaults/keybindings.reference.toml'), /id = "superboost\.zap"[\s\S]{0,120}macos = \[\]/);
  // The picker is not a content script and the manifest asks for no more than before.
  const manifest = JSON.parse(crescent('superboost/extension/manifest.json'));
  assert.ok(!manifest.content_scripts && !manifest.web_accessible_resources);
});
