// Copyright 2026 Crescent Authors. MIT License.
// Source guards for how the browser is wired to the programs of the sidebar's widgets (crescent/script_widgets.h). script_widgets_smoke runs them with stand-ins; these check
// the places in the browser that call them, and what a view may not do. The browser cannot be built on every machine that runs these tests.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = (name) => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
/** The text from `from` to the first `to` after it. */
const between = (text, from, to) => {
  const start = text.indexOf(from);
  const end = text.indexOf(to, start + from.length);
  assert.ok(start >= 0 && end > start, `${from} ... ${to} is where the test expects it`);
  return text.slice(start, end);
};

const view = read('chromium/crescent/sidebar_widgets.cc');
const widgets = read('chromium/crescent/script_widgets.cc');
const service = read('chromium/crescent/config_service.cc');
const services = read('chromium/crescent/settings_services.cc');

test('programs start by the one runner, as widgets, and nothing else starts one', () => {
  assert.match(widgets, /ScriptRunner::Get\(\)\.Run\(std::move\(request\), std::move\(done\)\)/);
  assert.match(widgets, /request\.kind = ScriptKind::kWidget;/);
  assert.match(widgets, /request\.declared_in = platform_->DeclaredIn\(run->file\);/);
  assert.match(widgets, /request\.secrets = std::move\(run->secrets\);/);
  assert.doesNotMatch(widgets, /LaunchProcess|base\/process|WriteFile|PrefService/, 'it starts no process of its own and writes nothing');
  assert.doesNotMatch(view, /ScriptRunner|script_runner\.h/, 'a view never runs a program');
});

test("the browser's service is followed from its start and let go before the runner ends", () => {
  const start = between(service, 'LiveFolderFileEntries::Get().Attach(service.get());', 'service->Start();');
  assert.match(start, /ScriptWidgets::Get\(\)\.Attach\(service\.get\(\)\);/);
  const stop = between(service, 'LiveFolderFileEntries::Get().Detach(BrowserService().get());', 'BrowserService().reset();');
  assert.ok(stop.indexOf('ScriptWidgets::Get().Detach(') > 0 && stop.indexOf('ScriptWidgets::Get().Detach(') < stop.indexOf('ScriptRunner::Get().Detach('));
  assert.doesNotMatch(service, /LayoutProgramEntries/, 'the service does not list the widgets itself any more');
});

test('a sidebar that goes is looked at, and a service that goes is forgotten', () => {
  assert.match(widgets, /places_\.set_removal_callback\(base::BindRepeating\(&ScriptWidgets::LookSoon, weak_\.GetWeakPtr\(\)\)\);/);
  assert.match(between(widgets, 'void ScriptWidgets::Detach(', '\n}\n'), /source_\.Forget\(\);\s*runs_\.clear\(\);/);
  assert.match(widgets, /CancelUnlessStarted\(uint64_t run\) override \{ ScriptRunner::Get\(\)\.CancelUnlessStarted\(run\); \}/);
});

test('the switch and the secrets are followed', () => {
  assert.match(between(services, 'class ProgramsSwitchWatch', 'void Stop()'), /SetAllowed\([\s\S]*ScriptWidgets::Get\(\)\.LookSoon\(\);/);
  assert.match(between(services, 'void StartSecrets()', '\n}\n'), /secrets\.OnChanged\([^\n]*ScriptWidgets::Get\(\)\.SecretChanged\(name\);/);
});

test('a Private or Guest window is no place, and shows nothing', () => {
  const made = between(view, 'SidebarWidgets(BrowserWindowInterface* browser, config::WidgetSlot slot)', '\n  }\n');
  const leaves = made.indexOf('if (!widgets) return;');
  assert.ok(leaves > 0 && leaves < made.indexOf('ScriptWidgets::Get()'), 'it leaves before it asks for anything');
  assert.match(between(view, 'void VisibilityChanged(', '\n  }\n'), /if \(has_place_\)/);
  assert.match(between(view, 'void AddedToWidget()', '\n  }\n'), /if \(has_place_\)/);
});

test('a slot counts while the sidebar around it is drawn, also when it has no line yet', () => {
  const place = between(view, 'void AddShownSlot(', '\n  }\n\n');
  assert.match(place, /facts\.window_visible = widget->IsVisible\(\);/);
  assert.match(place, /facts\.minimized = widget->IsMinimized\(\);/);
  assert.match(place, /facts\.sidebar_drawn = parent\(\)->IsDrawn\(\);/);
  assert.match(place, /facts\.width = parent\(\)->width\(\);/);
});

test("a click on a program's line is looked at again, once more in the task that acts on it", () => {
  const now = between(view, 'RowNow(BrowserWindowInterface* window', '\n}\n');
  assert.match(now, /config::CurrentRow\(\*config->layout_resolved\(\), RowsOf\(\*widgets\), row\)/);
  const run = between(view, '  void Run() {', '\n  }\n');
  assert.match(run, /current = RowNow\(window_\.get\(\), row_\);\s*if \(!current\) return;\s*if \(current->program\) \{/);
  assert.match(run, /PostTask\(FROM_HERE, base::BindOnce\(&RunProgramWidgetClick, window_, \*current, EntryOfClick\(\*current\)\)\)/);
  const click = between(view, 'void RunProgramWidgetClick(', '\n}\n');
  assert.match(click, /\{\s*if \(!window \|\| !RowNow\(window\.get\(\), row\) \|\| EntryOfClick\(row\) != entry\) return;/, 'a layout.toml or commands.jsonc that changed since the press');
  assert.match(click, /!address\.SchemeIsHTTPOrHTTPS\(\) \|\| address\.has_username\(\) \|\| address\.has_password\(\)/);
  assert.match(click, /case CommandByIdResult::kNotRunnable:[\s\S]*?RunCommandFileEntry\(browser, on_click\);/, 'an entry of commands.jsonc runs by its own rules');
});

test('a text is drawn as plain text, and a stale one is marked', () => {
  assert.match(view, /mark_->SetVisible\(row_\.stale\);/);
  assert.match(between(view, 'ui::ColorVariant ProgramColor() const {', '\n  }\n'), /if \(row_\.stale\) return ui::kColorDisabledForeground;/);
  assert.doesNotMatch(view, /StyledLabel|SetMultiLine\(true\)/);
});
