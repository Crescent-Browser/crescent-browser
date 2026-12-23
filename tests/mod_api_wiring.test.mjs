// Copyright 2026 Crescent Authors. MIT License.
// Source guards for chrome.crescent, version 1 (v0.2 step 7, PR 15): the wiring a refactor, or a rebase of the patch, could quietly undo, and that no smoke that
// runs without Chromium's build can see. The rules themselves are in the core's crescent_config_mod_api_gate test and in mod_api_smoke; the page side is
// tools/chromium-crescent-api-live-smoke.mjs.
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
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
  // 0008 holds a placeholder; 0019 puts the SuperBoost component's id there, hashed as Chromium compares it.
  const id = /kSuperBoostExtensionId\[\] = "([a-p]{32})";/.exec(crescent('superboost_plan.h'))[1];
  const hashed = createHash('sha1').update(id).digest('hex').toUpperCase();
  const later = read('chromium/patches/0019-superboost-js.patch');
  assert.ok(later.includes(`-      "${component.allowlist[0]}"  // SuperBoost (placeholder)\n`), '0019 takes the placeholder out');
  assert.ok(later.includes(`+      "${hashed}"  // Crescent SuperBoost\n`), '0019 allows the component');
  // The internal namespace: the component only.
  const start = later.indexOf('+  "crescentBoosts": {');
  const boosts = later.slice(start, later.indexOf('+  },', start));
  assert.match(boosts, /"location": "component",/);
  assert.match(boosts, /"dependencies": \["permission:crescent"\],/);
  assert.ok(boosts.includes(`"${hashed}"`), 'allowed to that id alone');
  assert.equal(boosts.match(/"[0-9A-F]{40}"/g).length, 1);
});

test('the features: every namespace needs the permission, in an extension page only, and the manifest key is unpacked and MV3', () => {
  const api = features('chrome/common/extensions/api/_api_features.json');
  for (const name of ['crescent.folders', 'crescent.pages', 'crescent.pins', 'crescent.spaces', 'crescent.tabs', 'crescent.theme']) {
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
  for (const [file, header] of ['folders', 'pages', 'pins', 'spaces', 'tabs', 'theme'].map(name => [`crescent_${name}.json`, `mod_api_${name}.h`])) {
    const api = schema(file);
    assert.equal(api.compiler_options.implemented_in, `crescent/${header}`);
    for (const fn of api.functions) functions.push(`${api.namespace}.${fn.name}`);
    for (const event of api.events ?? []) events.push(`${api.namespace}.${event.name}`);
    // Each function is declared by the header the schema names.
    for (const fn of api.functions) {
      const declared = [...crescent(header).matchAll(/DECLARE_EXTENSION_FUNCTION\("([^"]+)"/g)].map(m => m[1]);
      assert.ok(declared.includes(`${api.namespace}.${fn.name}`), `${api.namespace}.${fn.name} is declared in ${header}`);
    }
  }
  assert.deepEqual(functions.sort(), ['crescent.folders.list', 'crescent.pages.list', 'crescent.pages.setSection', 'crescent.pins.add', 'crescent.pins.list', 'crescent.spaces.getActive', 'crescent.spaces.list', 'crescent.spaces.switch',
    'crescent.tabs.getSpace', 'crescent.tabs.list', 'crescent.tabs.open', 'crescent.theme.get']);
  assert.deepEqual(events.sort(), ['crescent.pages.onShown', 'crescent.spaces.onActiveChanged', 'crescent.spaces.onChanged', 'crescent.theme.onChanged']);
  // The names the browser sends events under are the schema's.
  const constants = crescent('mod_api_permissions.h');
  for (const event of events) assert.ok(constants.includes(`"${event}"`), `${event} is a constant in mod_api_permissions.h`);
  // Each handler asks the gate, with its own name, and nothing else decides.
  for (const full of functions) {
    const name = full.replace('crescent.', '');
    const file = `mod_api_${name.split('.')[0]}.cc`;
    assert.ok(crescent(file).includes(`crescent::ModApiGate::Run(this, "${name}", args())`), `${file} runs ${name} through the gate, with its own arguments`);
  }
  // The method a name needs is in the core's table (and the schema has no function the table does not know).
  const table = read('native/core/config/mod_permissions.h');
  for (const name of [...functions, ...events]) assert.ok(table.includes(name.replace('crescent.', '')), `${name} is in the permission table or the free list`);
});

test('the registration is generated and built: schemas, custom implementation paths, inputs and dependencies', () => {
  const sources = added('chrome/common/extensions/api/api_sources.gni');
  const names = ['folders', 'pages', 'pins', 'spaces', 'tabs', 'theme'];
  for (const name of names) assert.ok(sources.includes(`"crescent_${name}.json"`), `crescent_${name}.json is built`);
  const api = added('chrome/browser/extensions/api/BUILD.gn');
  // A schema with its own implemented_in is named in custom_impl_schemas, and its header is an input: without them GN asks for crescent_theme/crescent_theme_api.h.
  for (const name of names) {
    assert.match(api, new RegExp(`^\\s*"crescent_${name}",$`, 'm'));
    assert.ok(api.includes(`"//crescent/mod_api_${name}.h"`), `mod_api_${name}.h is an input`);
  }
  assert.equal((api.match(/"\/\/crescent:mod_api"/g) ?? []).length, 2, 'the group and the registration both depend on it');
  const target = /source_set\("mod_api"\) \{[^]*?\n\}/.exec(crescent('BUILD.gn'))[0];
  for (const file of ['mod_api_gate.cc', ...names.map(name => `mod_api_${name}.cc`)]) assert.ok(target.includes(`"${file}"`), `${file} is in mod_api`);
});

test('every new file has a provenance entry and a smoke target, and the smoke is a build target', () => {
  const manifest = JSON.parse(crescent('PROVENANCE.json')).files;
  for (const file of ['browsing_actions', 'mod_api_backend', 'mod_api_caller', 'mod_api_events', 'mod_api_folders', 'mod_api_gate', 'mod_api_methods', 'mod_api_pages', 'mod_api_permissions', 'mod_api_pins', 'mod_api_spaces', 'mod_api_tabs', 'mod_api_theme', 'mod_manifest_handler']) {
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
  const headers = ['folders', 'pins', 'spaces', 'tabs', 'theme'].map(name => crescent(`mod_api_${name}.h`)).join('\n');
  for (const [name, value] of [['CRESCENTTHEME_GET', 1997], ['CRESCENTSPACES_LIST', 1998], ['CRESCENTSPACES_GETACTIVE', 1999], ['CRESCENTTABS_LIST', 2000], ['CRESCENTTABS_GETSPACE', 2001],
    ['CRESCENTTABS_OPEN', 2002], ['CRESCENTPINS_LIST', 2003], ['CRESCENTPINS_ADD', 2004], ['CRESCENTFOLDERS_LIST', 2005], ['CRESCENTSPACES_SWITCH', 2006]]) {
    assert.match(functions, new RegExp(`^\\s*${name} = ${value},$`, 'm'));
    assert.ok(enums.includes(`<int value="${value}" label="${name}"/>`), `${name} is in enums.xml`);
    assert.ok(headers.includes(`, ${name})`), `${name} is declared by a function`);
  }
  // pages
  assert.match(events, /^\s*CRESCENT_PAGES_ON_SHOWN = 589,$/m);
  assert.ok(enums.includes('<int value="589" label="CRESCENT_PAGES_ON_SHOWN"/>'));
  assert.ok(crescent('mod_api_events.cc').includes('extensions::events::CRESCENT_PAGES_ON_SHOWN'));
  for (const [name, value] of [['CRESCENTPAGES_LIST', 2007], ['CRESCENTPAGES_SETSECTION', 2008]]) {
    assert.match(functions, new RegExp(`^\\s*${name} = ${value},$`, 'm'));
    assert.ok(enums.includes(`<int value="${value}" label="${name}"/>`), `${name} is in enums.xml`);
    assert.ok(crescent('mod_api_pages.h').includes(`, ${name})`), `${name} is declared by a function`);
  }
  // No gap: extensions/browser's two unit tests want as many entries in enums.xml as ENUM_BOUNDARY.
  for (const [added, first] of [[events, 586], [functions, 1997]]) {
    const values = [...added.matchAll(/^\s*\w+ = (\d+),$/gm)].map(m => Number(m[1])).filter(v => v >= first).sort((a, b) => a - b);
    assert.deepEqual(values, values.map((_, i) => first + i));
  }
  // Nothing is sent or declared as UNKNOWN.
  assert.ok(!/events::UNKNOWN|, UNKNOWN\)/.test(crescent('mod_api_events.cc') + headers + crescent('mod_api_pages.h')));
});

test('history has its own values after the boosts\', in patch 0020', () => {
  const later = read('chromium/patches/0020-mod-history.patch');
  for (const [name, value] of [['CRESCENTHISTORY_VISITED', 2011], ['CRESCENTHISTORY_SEARCH', 2012]]) {
    assert.match(later, new RegExp(`^\\+\\s*${name} = ${value},$`, 'm'));
    assert.ok(later.includes(`+  <int value="${value}" label="${name}"/>`), `${name} is in enums.xml`);
    assert.ok(crescent('mod_api_history.h').includes(`, ${name})`), `${name} is declared by a function`);
  }
});

test('the history question is asked beside the page that called, for one turn-on', () => {
  const gate = crescent('mod_api_gate.cc');
  assert.match(gate, /BrowserModApiBackend::WindowOf\(sender\)/);
  assert.match(gate, /function->GetSenderWebContents\(\), function->extension\(\)/);
  assert.match(crescent('mods_engine.cc'), /turn_on != GenerationOf\(mod_id\)\) return false;/);
  const later = read('chromium/patches/0020-mod-history.patch');
  assert.ok(later.includes('+    deps += [ "//crescent:mod_history_prompt" ]'), 'browser_view compiles the dialog and needs its header');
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

test('a mod acts by the functions the control channel uses, under its own id, within its limit, and in listed windows only', () => {
  const backend = crescent('mod_api_backend.cc');
  const control = crescent('control_browser.cc');
  for (const shared of ['OpenScriptTab', 'MoveScriptTabs', 'ReadProfileOrganization']) {
    assert.ok(backend.includes(`${shared}(`), `chrome.crescent calls ${shared}`);
    assert.ok(control.includes(`${shared}(`), `the control channel calls ${shared}`);
  }
  assert.match(read('chromium/patches/0006-sidebar-and-window-views.patch'), /"\/\/crescent\/browsing_actions\.cc"/);
  // Each of the three changes is made under the script actor with the mod's id.
  for (const name of ['OpenTab', 'PinTab', 'SwitchSpace']) {
    const start = backend.indexOf(` BrowserModApiBackend::${name}(`);
    const body = backend.slice(start, backend.indexOf('\n}\n', start));
    assert.match(body, /const ScopedChangeOrigin origin\(ChangeActor::kScript, actor_\);/, name);
    assert.match(body, /ListedWindows?\(/, `${name} acts in a listed window`);
  }
  const gate = crescent('mod_api_gate.cc');
  assert.match(gate, /return info \? info->mod_id : std::string\(\);/);
  assert.match(gate, /ActorOf\(function, caller\), function->extension\(\)->id\(\), ActionLimitOf\(ProfileOf\(function\)\)/);
  assert.match(backend, /bool BrowserModApiBackend::MayAct\(\) \{ return limit_ && limit_->Allows\(extension_id_, Now\(\)\); \}/);
  assert.match(backend, /if \(limit_\) limit_->Count\(extension_id_, Now\(\)\);/);
  assert.match(crescent('mods_service.cc'), /action_limit_\(std::make_unique<config::ModActionLimit>\(\)\)/);
  // Tabs, pins, the busy window and every window a call names come from the listed ones: a Private window changes no answer.
  assert.match(backend, /if \(IsListedWindow\(browser, profile_\)\) windows\.push_back\(browser\);/);
  for (const name of ['Tabs', 'Busy']) {
    const start = backend.indexOf(` BrowserModApiBackend::${name}()`);
    assert.match(backend.slice(start, backend.indexOf('\n}\n', start)), /for \(BrowserWindowInterface\* browser : ListedWindows\(\)\)/, name);
  }
  assert.match(backend, /ReadProfileOrganization\(profile_, ListedWindows\(\), spaces\)/);
  assert.equal((backend.match(/ForEachCurrentBrowserWindowInterfaceOrderedByActivation/g) ?? []).length, 3, 'ThemeNow, SpacesGetActive and ListedWindows walk the windows; nothing else does');
});

const body = (text, head) => {
  const start = text.indexOf(head);
  assert.ok(start >= 0, head);
  return text.slice(start, text.indexOf('\n}\n', start));
};

test('change_origin.h has a header target, and the backend depends on it', () => {
  const build = crescent('BUILD.gn');
  assert.match(build, /source_set\("change_origin_public"\) \{\s*public = \[ "change_origin\.h" \]\s*\}/);
  assert.match(/source_set\("mod_api_backend"\) \{[^]*?\n\}/.exec(build)[0], /":change_origin_public",/);
});

test('nothing a mod does runs the pin pass of every Profile; the control channel still does', () => {
  assert.ok(!/FlushPinSync\(\);/.test(crescent('mod_api_backend.cc')), 'the backend calls no pin flush');
  assert.match(crescent('mod_api_backend.cc'), /MoveScriptTabs\(browser, \{tab\}, space, folder, \/\*pin=\*\/true, \/\*carry_now=\*\/false\)/);
  assert.match(crescent('browsing_actions.cc'), /if \(carry_now\) FlushPinSync\(\);/);
  assert.equal((crescent('browsing_actions.cc').match(/FlushPinSync\(\)/g) ?? []).length, 1);
  assert.match(crescent('control_browser.cc'), /MoveScriptTabs\(browser, moving, space, folder, pin, \/\*carry_now=\*\/true\)/);
});

test('a mod is told only what is saved with a pin, and reads folders without the pins', () => {
  const backend = crescent('mod_api_backend.cc');
  const pins = body(backend, 'std::vector<ModPin> BrowserModApiBackend::Pins()');
  assert.match(pins, /pin\.url = std::move\(from\.saved_url\);\s*pin\.title = std::move\(from\.saved_title\);/);
  assert.ok(!/from\.(url|title)\b/.test(pins), 'the live address and title are not used');
  const shared = crescent('browsing_actions.cc');
  assert.match(shared, /if \(at != kept_urls\.end\(\) && at->second == saved\.spec\(\)\) pin\.saved_title = kept_titles\[identity\];/);
  const folders = body(backend, 'std::vector<ModFolder> BrowserModApiBackend::Folders()');
  assert.ok(!/ReadProfileOrganization|Pins\(\)|SpaceOutline/.test(folders), 'no pin is read for the folders');
});

test('the parsed address is checked before a tab is made, and what pinning would save before it is pinned', () => {
  const backend = crescent('mod_api_backend.cc');
  const may = body(backend, 'bool BrowserModApiBackend::MayOpen(');
  for (const rule of ['address.is_valid()', 'address.SchemeIsHTTPOrHTTPS()', '!address.has_username()', '!address.has_password()', 'address.spec().size() <= config::kMaxPinAddressBytes']) {
    assert.ok(may.includes(rule), rule);
  }
  assert.match(backend, /found\.saved_url = AddressPinningWouldSave\(contents\)\.spec\(\);/);
  const stash = read('chromium/patches/0004-pinned-stash-lifecycle.patch');
  assert.ok(stash.includes('+GURL AddressPinningWouldSave(content::WebContents* contents);'));
  assert.ok(stash.includes('+    if (kept.ReturnsOn(contents->GetVisibleURL())) return kept.saved_url;'));
});

test('a window is resolved by its number, and a Create a Space panel is seen', () => {
  const answer = body(crescent('mod_api_backend.cc'), 'ModApiBackend::ActiveSpaceAnswer BrowserModApiBackend::SpacesGetActive(');
  assert.match(answer, /answer\.window_id = found->GetSessionID\(\)\.id\(\);/);
  assert.match(answer, /answer\.draft = CanUseSpaces\(found\) && IsDraftSpaceId\(/);
});

test('the control channel keeps its order: pin request before the Spaces are refreshed, window shown before the navigation is read', () => {
  const shared = body(crescent('browsing_actions.cc'), 'content::WebContents* OpenScriptTab(');
  assert.ok(shared.indexOf('stays();') > shared.indexOf('CloseWebContents') && shared.indexOf('stays();') < shared.indexOf('ActivateTabAt'));
  assert.ok(shared.indexOf('stays();') < shared.indexOf('RefreshSpaces('));
  const control = crescent('control_browser.cc');
  assert.match(control, /\[&\] \{ if \(made && !throwaway\) RequestWindowPinsFor\(browser\); \}, &navigation\);/);
  assert.ok(control.indexOf('opened_navigation_ = navigation ? navigation->GetNavigationId() : 0;') > control.indexOf('browser->GetWindow()->ShowInactive();'));
});

test('the pins of an imported Space keep who switched to it, through the queued work', () => {
  const views = read('chromium/patches/0006-sidebar-and-window-views.patch');
  assert.ok(views.includes('+                       if (window) RunAsAsked(asked, [&] { MaterializeImportedPins(window.get()); });'));
  assert.ok(views.includes('+                     browser->GetWeakPtr(), CurrentChangeOrigin()));'));
  const materializer = crescent('import_materializer.cc');
  assert.match(materializer, /const ScopedChangeOrigin origin\(asked\.actor, asked\.name\);/);
  assert.match(materializer, /std::move\(created\), std::move\(asked\)\)/);
  assert.match(materializer, /std::move\(done\), CurrentChangeOrigin\(\)\)/);
  assert.match(materializer, /RunAsAsked\(asked, \[&\] \{ MaterializeImportedPins\(window\.get\(\)\); \}\);/);
});

test('the count of a mod\'s changes is made with the Profile\'s service and never reset', () => {
  const service = crescent('mods_service.cc');
  assert.equal((service.match(/action_limit_/g) ?? []).length, 1, 'set where the service is made, and nowhere else');
});
