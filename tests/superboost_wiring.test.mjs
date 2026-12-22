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

test('the manifest asks for the user-scripts permission and web pages, nothing else', () => {
  const manifest = JSON.parse(crescent('superboost/extension/manifest.json'));
  assert.equal(manifest.manifest_version, 3);
  assert.deepEqual(manifest.permissions, ['userScripts']);
  assert.deepEqual(manifest.host_permissions, ['http://*/*', 'https://*/*']);
  assert.ok(!manifest.background && !manifest.content_scripts && !manifest.web_accessible_resources, 'no page, no worker, no static script, nothing a page can reach');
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
  assert.match(gn, /bundle_data\("crescent_superboost_extension"\) \{\n\s+sources = \[ "superboost\/extension\/manifest\.json", "superboost\/extension\/zap\.js" \]\n\s+outputs = \[ "\{\{bundle_resources_dir\}\}\/crescent_superboost\//);
  assert.match(gn, /\} else if \(is_win \|\| is_linux \|\| is_chromeos\) \{\n\s+copy\("crescent_superboost_extension"\) \{\n\s+sources = \[ "superboost\/extension\/manifest\.json", "superboost\/extension\/zap\.js" \]\n\s+outputs = \[ "\$root_out_dir\/resources\/crescent_superboost\//);
  assert.match(read('tools/build-chromium.py'), /'superboost_smoke'/);
  assert.match(read('native/core/config/CMakeLists.txt'), /crescent_config_superboost_plan_test/);
  const manifest = JSON.parse(crescent('PROVENANCE.json')).files;
  for (const file of ['superboost_plan.h', 'superboost_plan.cc', 'superboost_read.h', 'superboost_read.cc', 'superboost_scripts.h', 'superboost_scripts.cc', 'superboost_engine.h',
                      'superboost_engine.cc', 'superboost_service.h', 'superboost_service.cc', 'superboost_tabs.h', 'superboost_tabs.cc', 'superboost_smoke.cc', 'superboost/extension/manifest.json',
                      'superboost/extension/zap.js', 'superboost_zap.h', 'superboost_zap.cc', 'superboost_zap_policy.h'])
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
  // No JavaScript is registered by this row.
  assert.ok(!/BuildSuperBoostUserScript|PlanUserScript/.test(crescent('superboost_engine.cc') + crescent('superboost_service.cc') + tabs));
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
