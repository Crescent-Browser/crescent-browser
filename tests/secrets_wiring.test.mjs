// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the person's secrets (v0.2 step 5): who may set, read and ask for one, and the wiring no smoke without Chromium's build can see. The names in the config
// files are in the core's tests, the store and the service in secrets_smoke, the field that takes a value in secret_field_smoke, the uses in script_runner_smoke, pages_smoke and command_providers_smoke, and the whole in tools/chromium-secrets-live-smoke.mjs.
import assert from 'node:assert/strict';
import {readdirSync, readFileSync} from 'node:fs';
import {dirname, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const crescent = name => read(`chromium/crescent/${name}`);
const code = text => text.replace(/^\s*\/\/.*$/gm, '').replace(/\s\/\/ .*$/gm, '');
const sources = readdirSync(resolve(root, 'chromium/crescent')).filter(name => /\.(cc|h|mm)$/.test(name) && !/_smoke\.(cc|mm)$/.test(name));
const using = pattern => sources.filter(name => pattern.test(code(crescent(name)))).sort();

test('one service, and only Settings, the startup wiring and the pages reach it', () => {
  assert.deepEqual(using(/\bSecretsService\b/), ['pages_profile.cc', 'secrets_service.cc', 'secrets_service.h', 'settings_services.cc', 'settings_view.cc']);
  assert.deepEqual(using(/\bSecretsStore\b/), ['secrets_service.cc', 'secrets_service.h', 'secrets_store.cc', 'secrets_store.h'], 'the file is the service\'s alone');
  assert.deepEqual(using(/SecretsService::Get\(\)\.(Add|Replace|Remove|List)\(/), ['settings_view.cc'], 'only the Settings page sets, removes and lists');
  assert.deepEqual(using(/SecretsService::Get\(\)\.Values\(/), ['pages_profile.cc', 'settings_services.cc'], 'the values go to the pages and to the program runner');
  assert.doesNotMatch(code(crescent('settings_view.cc')), /SecretsService::Get\(\)\.Values|SecretSource|SecretAnswer/, 'Settings never reads a value');
});

test('the control channel, the tool, the mods, the hooks and the boosts have no way to a secret', () => {
  const names = sources.filter(name => /^(control|hook|mod_|mods_|superboost|boost|script_marks|phone_sync|look_sync|theme_sync|config_sync|code_trust)/.test(name));
  assert.ok(names.length > 40, 'the files are where they were');
  for (const name of names) assert.doesNotMatch(code(crescent(name)), /secret_source\.h|secrets_(service|store)\.h|SecretSource|CRESCENT_SECRET_|kSecretEnvironmentPrefix/, name);
  for (const name of readdirSync(resolve(root, 'native/core/control')).filter(name => /\.(cc|h)$/.test(name))) {
    assert.doesNotMatch(code(read(`native/core/control/${name}`)), /config\/secrets\.h|crescent secret\b|"secrets?\./, name);
  }
});

test('the browser starts it once, before the programs, and asks the person for the key only when a person waits', () => {
  const services = crescent('settings_services.cc');
  const start = services.indexOf('  StartSecrets();');
  assert.ok(start > 0 && start < services.indexOf('  ProgramsSwitchWatch::Ensure(g_browser_process->local_state());'), 'before a program can start');
  assert.match(services, /PathService::Get\(chrome::DIR_USER_DATA, &data_folder\)/, 'one for the browser, not for each Profile');
  assert.match(services, /person_waits \? keychain_retry::Ask::kAgain : keychain_retry::Ask::kQuietly/);
  assert.match(services, /ScriptRunner::Get\(\)\.SetSecretSource\(/);
  const service = crescent('secrets_service.cc');
  assert.match(service.slice(service.indexOf('void SecretsService::Values')), /key_source_\.Run\(\/\*person_waits=\*\/false/, 'a program or a page never makes the system ask');
});

test('a value is not logged, not in a status, a notice, a preference or a crash key', () => {
  for (const name of ['secrets_service.cc', 'secrets_store.cc', 'secret_source.cc', 'pages_fetch.cc']) {
    assert.doesNotMatch(code(crescent(name)), /\bLOG\(|VLOG|DLOG|std::cerr|fprintf|crash_key|SCOPED_CRASH|TRACE_EVENT|SetString\(|ShowNotice/, name);
  }
  const runner = code(crescent('script_runner.cc'));
  for (const [line] of runner.matchAll(/LOG\([A-Z]+\)[^;]*;/g)) assert.doesNotMatch(line, /secrets|environment|value/, line);
  // The runner gives the entry's own names to its one process, and lets go of the values once it has started.
  assert.match(runner, /config::AddSecretsToEnvironment\(request\.secrets, secrets\.values, &environment\);/);
  assert.match(runner, /const auto forget_values = [^\n]*\n[^\n]*config::WipeText\([^\n]*\n\s+config::WipeSecrets\(&secrets\.values\);/);
  assert.match(runner, /HookProcess::Start\([^\n]*\n\s*forget_values\(\);/);
});

test('Settings takes a value in a password field and shows only names', () => {
  const view = crescent('settings_view.cc');
  const card = view.slice(view.indexOf('  void SecretsCard() {'), view.indexOf('  // Settings > Advanced > Mode: which mode of modes/ is on.'));
  assert.ok(card.length > 1000);
  // The dialog model's own password field gives accessibility what was typed, and has a button that shows it.
  assert.doesNotMatch(code(view), /AddPasswordField\(|GetPasswordFieldByUniqueId\(/);
  assert.match(card, /MakeSecretField\(u"Value", u"Value of the secret", &field\);\n\s+ptr->SetValueField\(field\);\n\s+builder\.AddCustomField\([^\n]+FieldType::kControl, field\), kSecretValueField\);/);
  assert.match(card, /builder\.SetInitiallyFocusedField\(kSecretValueField\);/);
  const field = code(crescent('secret_field.cc'));
  assert.match(field, /make_unique<views::Textfield>\(\);\s+text->SetTextInputType\(ui::TEXT_INPUT_TYPE_PASSWORD\);\s+text->GetViewAccessibility\(\)\.SetName\(accessible_name\);/, 'masked before there is any text');
  assert.equal([...card.matchAll(/AddTextfield\(/g)].length, 1, 'the only plain field is the name');
  assert.match(card, /AddTextfield\(kSecretNameField, /);
  assert.match(card, /if \(browser_->GetProfile\(\)->IsGuestSession\(\) \|\| browser_->GetProfile\(\)->IsOffTheRecord\(\)\) return;/);
  assert.match(view.slice(view.indexOf('  void AdvancedPage() {')), /ProgramsCard\(\);\n\s+SecretsCard\(\);/);
  // Told apart from "not set": the state is on the page, with the way to ask again.
  assert.match(card, /state != SecretsState::kOk\)[\s\S]{0,400}&SettingsView::ListSecrets, weak_\.GetWeakPtr\(\), true/);
});

test('what the person confirms is for the secret the page showed, and nothing is made or changed before the file was judged', () => {
  const view = crescent('settings_view.cc');
  assert.match(view, /&SettingsView::SaveSecret, weak_\.GetWeakPtr\(\), replace \? std::optional<std::string>\(SecretRevision\(name\)\) : std::nullopt\)/);
  assert.match(view, /&SettingsView::RemoveSecret, weak_\.GetWeakPtr\(\), name, SecretRevision\(name\)\)/);
  const store = code(crescent('secrets_store.cc'));
  assert.equal([...store.matchAll(/store_\.Open\(path_\)/g)].length, 1, 'a file is made in one place');
  assert.match(store, /if \(file\.LostItsKey\(\)\) return SecretWrite::kDamaged;\s+if \(!file\.OpenToWrite\(\)\) return SecretWrite::kDamaged;/);
  assert.match(store, /bool Commit\(const crescent_store\* table\) \{\s+NoteSecretsChange\(\);/, 'a change is noted before it is made');
});

test('a value that was read is not used once a secret has changed, and what a provider said with it goes', () => {
  assert.match(crescent('secrets_service.cc'), /SecretAnswer answer;[^\n]*\n\s+SecretsRead read = /, 'the number is taken before the values');
  assert.match(crescent('script_runner.cc'), /!request\.secrets\.empty\(\) && secrets\.generation != SecretsGeneration\(\)\) \{\n\s+forget_values\(\);\n\s+StartOne\(run\);\n\s+return;\n\s+\}\n[^\n]*\n[^\n]*HookProcess::Start\(/, 'right before the process is made');
  assert.match(crescent('pages_fetch.cc'), /if \(secret\.generation != SecretsGeneration\(\)\) \{\n\s+Start\(address, \*found->second\);\n\s+return;/);
  assert.match(crescent('command_providers.cc'), /if \(cache_secrets_ != SecretsGeneration\(\)\) FileChanged\(\);\n[^\n]*cache_\.Get\(/);
  assert.match(crescent('settings_services.cc'), /secrets\.OnChanged\([^\n]*CommandProviders::Get\(\)\.SecretChanged\(name\)/);
});

test('every place that makes a program of an entry passes the names on, and hooks have none', () => {
  assert.match(crescent('command_actions.cc'), /request\.secrets = step\.secrets;/);
  assert.match(crescent('command_providers.cc'), /request\.secrets = entry->secrets;/);
  assert.match(crescent('live_folder_engine.cc'), /request\.secrets = entry\.secrets;/);
  assert.match(crescent('pages_service.cc'), /request\.secrets = section\.secrets;/);
});

test('a page is told the name of a secret and not its address', () => {
  assert.match(crescent('pages/page.js'), /host\.startsWith\('secret:'\) \? `the address in your secret \$\{host\.slice\(7\)\}` : host/);
  const fetch = crescent('pages_fetch.cc');
  assert.match(fetch, /if \(!IsSecretAddress\(address\)\) answer\.address = /);
  assert.match(crescent('pages_service.cc'), /config::ReadCalendar\([^\n]*, answer\.secret_addresses\);/, 'what a calendar says of its own address is left out before the page is told');
  assert.match(fetch, /IsSecretAddress\(address\) && !url::IsSameOriginWith\(from, redirect\.new_url\)/);
});

test('it is built where the programs are, and its smoke with the others', () => {
  const gn = crescent('BUILD.gn');
  assert.match(gn, /source_set\("secrets"\) \{\n\s+sources = \[ "secrets_service\.cc", "secrets_service\.h", "secrets_store\.cc", "secrets_store\.h" \]/);
  assert.match(gn, /public_deps \+= \[ ":secrets" \]/);
  assert.match(gn, /public_deps \+= \[ ":secret_source" \]/);
  assert.match(read('tools/build-chromium.py'), /'secrets_smoke', 'secret_field_smoke'/);
  assert.match(gn, /if \(!is_win\) \{\n\s+source_set\("secret_field"\) \{/);
  assert.match(gn.slice(gn.indexOf('source_set("settings_icons")')), /^[^}]*if \(!is_win\) \{\n\s+public_deps \+= \[ ":secret_field" \]/, 'the Settings view reaches the field');
  for (const name of ['secrets', 'secret_uses', 'secret_scan']) assert.ok(gn.includes(`"native/core/config/${name}.cc"`), name);
  // Windows has neither the store nor the programs.
  for (const name of ['pages_profile.cc', 'settings_services.cc']) {
    assert.match(crescent(name), /#if !BUILDFLAG\(IS_WIN\)\n(#include [^\n]+\n)*#include "crescent\/secrets_service\.h"/, name);
  }
});
