// Copyright 2026 Crescent Authors. MIT License.
// Source guards for chrome.crescent, version 1 (v0.2 step 7, PR 15): the wiring a refactor, or a rebase of the patch, could quietly undo, and that no smoke that
// runs without Chromium's build can see. The rules themselves are in the core's crescent_config_mod_api_gate test and in mod_api_smoke; the page side is
// tools/chromium-crescent-api-live-smoke.mjs.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const crescent = name => read(`chromium/crescent/${name}`);
const patch = read('chromium/patches/0008-browser-services-and-features.patch');

// The added lines of the patch's block for one file, without the plus signs.
function added(file) {
  const start = patch.indexOf(`diff --git a/${file} b/${file}\n`);
  assert.ok(start >= 0, `${file} is in patch 0008`);
  const next = patch.indexOf('\ndiff --git ', start + 1);
  const block = patch.slice(start, next < 0 ? undefined : next);
  return block.split('\n').filter(line => line.startsWith('+') && !line.startsWith('+++')).map(line => line.slice(1)).join('\n');
}
// A schema file's JSON, comments out.
const schema = file => JSON.parse(added(`chrome/common/extensions/api/${file}`).split('\n').filter(line => !line.trimStart().startsWith('//')).join('\n'))[0];
// What the patch adds to a feature file (Chromium's, with // comments): whole entries, so they are an object once the comments and the last comma are gone.
const features = file => JSON.parse('{' + added(file).replace(/^\s*\/\/.*$/gm, '').replace(/\s\/\/[^"\n]*$/gm, '').trim().replace(/,$/, '') + '}');

test('the permission, its id, name, flag and message', () => {
  assert.match(added('extensions/common/mojom/api_permission_id.mojom'), /^\s*kCrescent = 276,$/m);
  assert.match(added('chrome/common/extensions/permissions/chrome_api_permissions.cc'), /APIPermissionID::kCrescent, "crescent",\s*APIPermissionInfo::kFlagCannotBeOptional/);
  assert.match(added('chrome/common/extensions/permissions/chrome_permission_message_rules.cc'), /IDS_EXTENSION_PROMPT_WARNING_CRESCENT,\s*\{APIPermissionID::kCrescent\}/);
  assert.match(added('chrome/app/generated_resources.grd'), /IDS_EXTENSION_PROMPT_WARNING_CRESCENT[^\n]*\n\s*Use Crescent's API for mods\n/);
  assert.match(added('tools/metrics/histograms/metadata/extensions/enums.xml'), /value="276" label="kCrescent"/);
  // The sentence is the one the approval prompt shows for the same permission (the core's table).
  assert.match(read('native/core/config/mod_permissions.h'), /\{"crescent", "Use Crescent's API for mods", false\}/);
});

test('the permission is for an unpacked extension, and for the SuperBoost component only through an allowlist', () => {
  const entries = features('chrome/common/extensions/api/_permission_features.json').crescent;
  assert.equal(entries.length, 2);
  const [unpacked, component] = entries;
  assert.equal(unpacked.location, 'unpacked');
  assert.deepEqual(unpacked.extension_types, ['extension']);
  // An MV2 extension, and a component that is not the SuperBoost one, cannot get the bindings.
  for (const entry of entries) {
    assert.equal(entry.min_manifest_version, 3, `${entry.location}: manifest version 3 or more`);
    assert.equal(entry.component_extensions_auto_granted, false, `${entry.location}: no component is given it for being a component`);
  }
  assert.ok(!('allowlist' in unpacked), 'an unpacked extension needs no allowlist: the gate decides');
  assert.equal(component.location, 'component');
  assert.equal(component.allowlist.length, 1);
  // One line changes when row 5 gives the component an id: this is the check that the other changes with it.
  const id = /kSuperBoostExtensionId\[\] = "([a-p]*)";/.exec(crescent('mod_api_permissions.h'))[1];
  const placeholder = /^0{40}$/.test(component.allowlist[0]);
  assert.equal(id === '', placeholder, 'the SuperBoost id is empty exactly while the allowlist holds the placeholder');
});

test('the features: both namespaces need the permission, in an extension page only, and the manifest key is unpacked and MV3', () => {
  const api = features('chrome/common/extensions/api/_api_features.json');
  for (const name of ['crescent.spaces', 'crescent.theme']) {
    assert.deepEqual(api[name].dependencies, ['permission:crescent'], name);
    assert.deepEqual(api[name].contexts, ['privileged_extension'], name);
  }
  const manifest = features('chrome/common/extensions/api/_manifest_features.json').crescent;
  assert.equal(manifest.location, 'unpacked');
  assert.deepEqual(manifest.extension_types, ['extension']);
  assert.equal(manifest.min_manifest_version, 3);
  assert.equal(manifest.component_extensions_auto_granted, false);
});

test('the manifest handler is registered, in the renderer too, and depends on the core and on extensions/common alone', () => {
  assert.match(added('chrome/common/extensions/chrome_manifest_handlers.cc'), /#include "crescent\/mod_manifest_handler.h"/);
  assert.match(added('chrome/common/extensions/chrome_manifest_handlers.cc'), /RegisterHandler\(std::make_unique<ModManifestHandler>\(\)\)/);
  assert.match(added('chrome/common/extensions/BUILD.gn'), /"\/\/crescent:mod_manifest_handler"/);
  const target = /source_set\("mod_manifest_handler"\) \{[^}]*\}/.exec(crescent('BUILD.gn'))[0];
  assert.match(target, /public_deps = \[ ":config_core", "\/\/base", "\/\/extensions\/common" \]/);
  // It never refuses an extension: a hand-loaded one with the key still loads.
  const handler = crescent('mod_manifest_handler.cc');
  assert.match(handler, /ParseStagedModManifest/);
  assert.ok(!/return false;/.test(handler.slice(handler.indexOf('bool ModManifestHandler::Parse'), handler.indexOf('::Keys'))), 'Parse never returns false');
});

test('the schemas, the registration and the handlers agree on every function and event', () => {
  const functions = [];
  const events = [];
  for (const [file, header] of [['crescent_theme.json', 'mod_api_theme.h'], ['crescent_spaces.json', 'mod_api_spaces.h']]) {
    const api = schema(file);
    assert.equal(api.compiler_options.implemented_in, `crescent/${header}`);
    for (const fn of api.functions) functions.push(`${api.namespace}.${fn.name}`);
    for (const event of api.events) events.push(`${api.namespace}.${event.name}`);
    // Each function is declared by the header the schema names.
    for (const fn of api.functions) {
      const declared = [...crescent(header).matchAll(/DECLARE_EXTENSION_FUNCTION\("([^"]+)"/g)].map(m => m[1]);
      assert.ok(declared.includes(`${api.namespace}.${fn.name}`), `${api.namespace}.${fn.name} is declared in ${header}`);
    }
  }
  assert.deepEqual(functions.sort(), ['crescent.spaces.getActive', 'crescent.spaces.list', 'crescent.theme.get']);
  assert.deepEqual(events.sort(), ['crescent.spaces.onActiveChanged', 'crescent.spaces.onChanged', 'crescent.theme.onChanged']);
  // The names the browser sends events under are the schema's.
  const constants = crescent('mod_api_permissions.h');
  for (const event of events) assert.ok(constants.includes(`"${event}"`), `${event} is a constant in mod_api_permissions.h`);
  // Each handler asks the gate, with its own name, and nothing else decides.
  for (const [file, name] of [['mod_api_theme.cc', 'theme.get'], ['mod_api_spaces.cc', 'spaces.list'], ['mod_api_spaces.cc', 'spaces.getActive']]) {
    assert.ok(crescent(file).includes(`crescent::ModApiGate::Run(this, "${name}", args())`), `${file} runs ${name} through the gate, with its own arguments`);
  }
  // The method a name needs is in the core's table (and the schema has no function the table does not know).
  const table = read('native/core/config/mod_permissions.h');
  for (const name of [...functions, ...events]) assert.ok(table.includes(name.replace('crescent.', '')), `${name} is in the permission table or the free list`);
});

test('the registration is generated and built: schemas, custom implementation paths, inputs and dependencies', () => {
  const sources = added('chrome/common/extensions/api/api_sources.gni');
  assert.match(sources, /"crescent_spaces.json"/);
  assert.match(sources, /"crescent_theme.json"/);
  const api = added('chrome/browser/extensions/api/BUILD.gn');
  // A schema with its own implemented_in is named in custom_impl_schemas, and its header is an input: without them GN asks for crescent_theme/crescent_theme_api.h.
  assert.match(api, /"crescent_spaces",\n\s*"crescent_theme",/);
  assert.match(api, /"\/\/crescent\/mod_api_spaces.h"/);
  assert.match(api, /"\/\/crescent\/mod_api_theme.h"/);
  assert.equal((api.match(/"\/\/crescent:mod_api"/g) ?? []).length, 2, 'the group and the registration both depend on it');
  const target = /source_set\("mod_api"\) \{[^]*?\n\}/.exec(crescent('BUILD.gn'))[0];
  for (const file of ['mod_api_gate.cc', 'mod_api_spaces.cc', 'mod_api_theme.cc']) assert.ok(target.includes(`"${file}"`), `${file} is in mod_api`);
});

test('every new file has a provenance entry and a smoke target, and the smoke is a build target', () => {
  const manifest = JSON.parse(crescent('PROVENANCE.json')).files;
  for (const file of ['mod_api_backend', 'mod_api_caller', 'mod_api_events', 'mod_api_gate', 'mod_api_methods', 'mod_api_permissions', 'mod_api_spaces', 'mod_api_theme', 'mod_manifest_handler']) {
    for (const ext of ['h', 'cc']) assert.ok(manifest[`${file}.${ext}`], `${file}.${ext} has a provenance entry`);
  }
  assert.ok(manifest['mod_api_smoke.cc']);
  assert.match(crescent('BUILD.gn'), /executable\("mod_api_smoke"\)/);
  assert.match(read('tools/build-chromium.py'), /'mod_api_smoke'[,)]/);
});

test('the events are owned by the mods service, which has none on Windows, and a Profile that has no mod watches nothing', () => {
  assert.match(crescent('mods_service.h'), /std::unique_ptr<ModApiEvents> api_events_;/);
  const service = crescent('mods_service.cc');
  assert.match(service, /api_events_ = std::make_unique<ModApiEvents>\(profile_, engine_\.get\(\)\);/);
  assert.match(service, /#if !BUILDFLAG\(IS_WIN\)\n#include "crescent\/mod_api_events.h"\n#include <native\/core\/config\/mod_api_refusals.h>\n#endif/);
  assert.match(crescent('mod_api_events.cc'), /if \(!HasPossibleRecipients\(\)\) \{\s*ResetState\(\);/);
  assert.match(crescent('mod_api_events.cc'), /void ModApiEvents::ResetState\(\) \{[^}]*last_theme_\.clear\(\);/);
  // The gate's answer for an extension is the one the events use.
  assert.match(crescent('mod_api_events.cc'), /ClassifyExtension\(profile_, extension\.get\(\), engine_\)/);
  assert.match(crescent('mod_api_gate.cc'), /ClassifyExtension\(profile, function->extension\(\), EngineOf\(profile\)\)/);
});

test('the mods live smoke expects no warning but the one that stays', () => {
  const live = read('tools/chromium-mods-live-smoke.mjs');
  const known = /const KNOWN_WARNINGS = \[([^\]]*)\]/.exec(live)[1];
  assert.ok(known.includes("externally_connectable"));
  assert.ok(!known.includes('Unrecognized manifest key'), 'the unrecognized-key warning is gone');
  assert.ok(!known.includes("Permission 'crescent'"), 'the unknown-permission warning is gone');
});

test('the gate reads no protected member: the handlers hand it their own arguments (ExtensionFunction::args() is protected)', () => {
  const gate = crescent('mod_api_gate.cc');
  assert.ok(!/->args\(\)|\.args\(\)/.test(gate), 'mod_api_gate.cc does not call args()');
  assert.match(crescent('mod_api_gate.h'), /static ModApiResult Run\(::ExtensionFunction\* function, std::string_view method, const base::ListValue& args\);/);
});

test('every function and event has a real histogram value, added at the end of Chromium\'s lists (the router refuses UNKNOWN)', () => {
  const events = added('extensions/browser/extension_event_histogram_value.h');
  const functions = added('extensions/browser/extension_function_histogram_value.h');
  const enums = added('tools/metrics/histograms/metadata/extensions/enums.xml');
  for (const [name, value] of [['CRESCENT_THEME_ON_CHANGED', 586], ['CRESCENT_SPACES_ON_CHANGED', 587], ['CRESCENT_SPACES_ON_ACTIVE_CHANGED', 588]]) {
    assert.match(events, new RegExp(`^\\s*${name} = ${value},$`, 'm'));
    assert.ok(enums.includes(`<int value="${value}" label="${name}"/>`), `${name} is in enums.xml`);
    assert.ok(crescent('mod_api_events.cc').includes(`extensions::events::${name}`), `${name} is what the events are sent with`);
  }
  for (const [name, value] of [['CRESCENTTHEME_GET', 1997], ['CRESCENTSPACES_LIST', 1998], ['CRESCENTSPACES_GETACTIVE', 1999]]) {
    assert.match(functions, new RegExp(`^\\s*${name} = ${value},$`, 'm'));
    assert.ok(enums.includes(`<int value="${value}" label="${name}"/>`), `${name} is in enums.xml`);
    assert.ok(crescent('mod_api_theme.h').includes(`, ${name})`) || crescent('mod_api_spaces.h').includes(`, ${name})`), `${name} is declared by a function`);
  }
  // Nothing is sent or declared as UNKNOWN.
  assert.ok(!/events::UNKNOWN|, UNKNOWN\)/.test(crescent('mod_api_events.cc') + crescent('mod_api_theme.h') + crescent('mod_api_spaces.h')));
});

test('a refusal carries its code and permission in a fixed form, and a bounded record of them is kept for each mod', () => {
  assert.match(read('native/core/config/mod_api_gate.h'), /kModApiRefusalPattern\[\] = /);
  assert.match(crescent('mod_api_gate.cc'), /log->Record\(function->extension\(\)->id\(\), method, verdict, /);
  // A call the gate allowed that fails later is kept too, and the log is the Profile's: the mods service owns it, no process-wide one is left.
  assert.match(crescent('mod_api_gate.cc'), /log->RecordFailure\(function->extension\(\)->id\(\), method, result\.error, /);
  assert.ok(!/NoDestructor<config::ModRefusalLog>/.test(crescent('mod_api_gate.cc')), 'the refusal log is not a process-wide one');
  assert.match(crescent('mods_service.h'), /std::unique_ptr<config::ModRefusalLog> refusals_;/);
  assert.match(crescent('mods_service.cc'), /refusals_\(std::make_unique<config::ModRefusalLog>\(\)\)/);
  assert.match(crescent('mod_api_gate.h'), /RecentRefusals\(Profile\* profile, const std::string& extension_id\)/);
  assert.match(read('native/core/config/mod_api_refusals.h'), /kModRefusalsPerMod = 10;/);
  assert.match(crescent('BUILD.gn'), /"native\/core\/config\/mod_api_refusals\.cc"/);
  assert.match(read('native/core/config/library.cmake'), /mod_api_refusals\.cc/);
});

test('the active Space and the look come from resolvers shared by the call and the event', () => {
  const backend = crescent('mod_api_backend.cc');
  const events = crescent('mod_api_events.cc');
  assert.match(backend, /ThemeTokensForContents\(contents, owner\)/);
  assert.match(events, /BrowserModApiBackend::ThemeFor\(profile_, contents\)/);
  assert.match(backend, /answer\.space = ListedActiveSpaceOf\(found\);/);
  // The windows a script sees are listed by one rule (ModApiWindowListed), in the call and in the event; neither keeps a copy of it.
  assert.match(backend, /return ModApiWindowListed\(FactsOf\(browser, profile->GetOriginalProfile\(\)\)\);/);
  assert.match(backend, /facts\.off_the_record = browser->GetProfile\(\)->IsOffTheRecord\(\);/);
  assert.match(events, /BrowserModApiBackend::IsListedWindow\(browser, profile_\)/);
  assert.ok(!/bool IsListedWindow\(/.test(events), 'the events keep no copy of the rule');
  assert.match(backend, /if \(!IsListedWindow\(browser, profile_\)\) return true;/);
  assert.match(events, /BrowserModApiBackend::ListedActiveSpaceOf\(browser\)/);
  assert.ok(!/ActiveSpace\(/.test(events.replace(/ListedActiveSpaceOf/g, '')), 'the events never read the raw active Space');
  // The baseline is taken at once, when the first mod appears, not on the next turn of the loop.
  assert.match(events, /void ModApiEvents::OnModsChanged\(\) \{[^}]*Look\(\/\*tell=\*\/false\);/);
  assert.match(crescent('mods_service.cc'), /api_events_->OnModsChanged\(\);/);
});

test('ExtensionFunction is named from the global namespace (Chromium declares it there, not in extensions::)', () => {
  for (const file of ['mod_api_gate.h', 'mod_api_gate.cc']) {
    const text = crescent(file);
    assert.ok(!/extensions::ExtensionFunction/.test(text), `${file} names extensions::ExtensionFunction, which is a second, incomplete type`);
    assert.ok(!/namespace extensions \{\s*class ExtensionFunction;/.test(text), `${file} declares extensions::ExtensionFunction`);
  }
  assert.match(crescent('mod_api_gate.h'), /^class ExtensionFunction;$/m);
  assert.match(crescent('mod_api_gate.cc'), /#include "extensions\/browser\/extension_function\.h"/);
});

test('a type that holds a base::DictValue or base::ListValue is not copied by default (they cannot be copied)', () => {
  const methods = crescent('mod_api_methods.cc');
  assert.ok(!/ThemeContext::ThemeContext\(const ThemeContext&\) = default;/.test(methods));
  assert.ok(!/ThemeContext::operator=\(const ThemeContext&\) = default;/.test(methods));
  assert.match(methods, /look\(other\.look\.Clone\(\)\)/);
});

test('a Private window is never seen: the look of the Profile is that of the regular window used last, and a page with no window is given it', () => {
  const backend = crescent('mod_api_backend.cc');
  const now = backend.slice(backend.indexOf('base::DictValue BrowserModApiBackend::ThemeNow'), backend.indexOf('base::ListValue BrowserModApiBackend::SpacesNow'));
  assert.match(now, /const int first = FirstListedWindow\(facts\);/);
  assert.match(now, /SpaceThemeTokens\(original, space\)/);
  // Not the Space Crescent's own windows record as shown: a Private window being activated sets that to none.
  assert.ok(!/CurrentThemeTokens/.test(backend), 'the API never reads the shown Space, which a Private window changes');
  const themeFor = backend.slice(backend.indexOf('base::DictValue BrowserModApiBackend::ThemeFor'), backend.indexOf('std::string BrowserModApiBackend::ListedActiveSpaceOf'));
  assert.match(themeFor, /if \(!owner\) return ThemeNow\(profile\);/);
  // The patch of the window's own look is left alone.
  assert.ok(!/mod_api|ModApi/.test(read('chromium/patches/0006-sidebar-and-window-views.patch')), 'patch 0006 does not know the API');
});

test('theme.onChanged has no argument, no windowId, and is told once for the extension', () => {
  const api = schema('crescent_theme.json');
  const event = api.events.find(e => e.name === 'onChanged');
  assert.deepEqual(event.parameters, []);
  const look = api.types.find(t => t.id === 'Look');
  assert.ok(!('windowId' in look.properties), 'the look has no windowId');
  const events = crescent('mod_api_events.cc');
  assert.match(events, /DispatchTo\(id, kModApiThemeChangedEvent, base::ListValue\(\)\)/);
  assert.ok(!/PlanThemeEvents/.test(events + crescent('mod_api_methods.cc') + crescent('mod_api_methods.h')), 'the per-page plan is gone');
  assert.match(events, /ThemeChangedFor\(last_theme_\[id\], ThemeContextsOf\(id\), \/\*baseline=\*\/!tell \|\| first\)/);
  // What theme.get() gives is what a change is told against: opening a page is no change.
  assert.match(crescent('mod_api_gate.cc'), /api_events\(\)->NoteTheme\(function->extension\(\)->id\(\), function->GetSenderWebContents\(\), result\.values\[0\]\.GetDict\(\)\);/);
  // A service worker has no page: its look is the Profile's, followed whether or not it runs.
  assert.match(events, /if \(extension && extensions::BackgroundInfo::IsServiceWorkerBased\(extension\)\) \{/);
  // The skeleton asks theme.get() for each event, and an older answer does not win over a newer one.
  const skeleton = read('native/core/config/mod_manifest.cc');
  assert.match(skeleton, /chrome\.crescent\.theme\.onChanged\.addListener\(refresh\)/);
  assert.match(skeleton, /if \(ask === latest\) apply\(theme\)/);
});

test('a side panel is in the window it is open in, and a draft whose Space was deleted is reported in none', () => {
  const backend = crescent('mod_api_backend.cc');
  assert.match(backend, /if \(BrowserWindowInterface\* host = WindowOfExtensionPage\(contents\)\) return host;/);
  assert.match(crescent('theme_vars_handler.cc'), /observer->dispatcher\(\)->GetExtensionWindowController\(\)/);
  assert.match(crescent('mod_api_methods.cc'), /if \(!HasRealSpaceID\(registry, before->second\)\) \{/);
  assert.match(crescent('mod_api_methods.cc'), /bool ActiveSpaceTold\(const std::string\* before, const std::string& now\) \{ return before \? \*before != now : !now\.empty\(\); \}/);
  assert.match(crescent('mod_api_events.cc'), /^    now\[browser->GetSessionID\(\)\.id\(\)\] = BrowserModApiBackend::ListedActiveSpaceOf\(browser\);$/m);
});
