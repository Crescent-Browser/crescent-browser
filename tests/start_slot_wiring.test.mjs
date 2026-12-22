// Copyright 2026 Crescent Authors. MIT License.
// Source guards for the start page slot (v0.2 step 7, row 21): the wiring of the mark into the browser, which no smoke without Chromium's build can see. The rules
// themselves are in the core's tests (start_slot_test) and in start_pages_smoke; the behaviour is tools/chromium-start-page-live-smoke.mjs.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = name => readFileSync(resolve(root, name), 'utf8').replace(/\r\n/g, '\n');
const crescent = name => read(`chromium/crescent/${name}`);
// From the first line that starts a definition to its closing brace at the same depth.
const block = (text, start) => {
  const at = text.indexOf(start);
  assert.ok(at >= 0, `${start} is there`);
  const indent = text.slice(text.lastIndexOf('\n', at) + 1, at);
  return text.slice(at, text.indexOf(`\n${indent}}`, at));
};

test('a waiting tab is filled only when every fact allows it, and only its own navigation', () => {
  const fill = block(crescent('start_page_ui.cc'), 'void FillIfWaiting(content::WebContents* contents) {\n  Profile');
  for (const fact of [
    'facts.loaded = contents->GetPrimaryMainFrame()->GetLastCommittedURL() == entry->GetURL();', 'facts.only_entry = controller.GetEntryCount() == 1;',
    'facts.pending = controller.GetPendingEntry() != nullptr;', 'facts.new_tab = entry->GetVirtualURL() == chrome::ChromeUINewTabURLAsGURL();',
    'facts.used = watch && watch->used();', 'facts.pinned = tab->IsPinned();', 'facts.split = tab->IsSplit();', 'facts.closing = contents->GetClosedByUserGesture();',
    'facts.bar_open = tab->IsActivated() && IsCommandBarOpen(browser);', 'if (!MayFill(facts)) return;', 'pages->TakeFill(entry->GetURL())',
  ]) assert.ok(fill.includes(fact), fact);
});

test('use of the page takes the mark away, and a key that went to the command bar gives it back', () => {
  const ui = crescent('start_page_ui.cc');
  const use = block(ui, 'void DidGetUserInteraction(const blink::WebInputEvent& event) override {');
  assert.match(use, /if \(!IsPageUseKey\(pressed\.windows_key_code, command\)\) return;/);
  assert.match(use, /used_ = true;/);
  assert.match(use, /SetOwnAddress\(entry, GURL\(UnmarkedAddress\(entry->GetURL\(\)\.spec\(\)\)\)\);/);
  assert.match(block(ui, 'void OpenBar(const base::ListValue& args) {'), /watch->KeyWentToBar\(\);\s*OpenCommandBarForStartPage\(/);
  assert.match(crescent('boost_engine.cc'), /AttachNewTabWatch\(contents\);/);
});

test('every place that asks whether a tab is empty asks for the mark, and no address alone answers', () => {
  const bar = crescent('command_bar.cc');
  const filler = block(bar, 'bool IsSpaceFiller(const tabs::TabInterface* tab) {');
  assert.match(filler, /!IsNewTabPageURL\(pending->GetURL\(\)\) && !IsScheduledNewTab\(contents, pending\)/);
  assert.match(filler, /IsNewTabPageURL\(page\) \|\| IsScheduledNewTab\(contents, controller\.GetLastCommittedEntry\(\)\)/);
  assert.match(block(bar, 'bool IsUntouchedNewTab(tabs::TabInterface* tab) {'), /IsScheduledNewTab\(contents, controller\.GetLastCommittedEntry\(\)\)/);
  assert.match(crescent('start_page.h'), /if \(url\.host\(\) == kStartPageHost && url\.query\(\)\.starts_with\("page="\)\) return false;/);
  assert.doesNotMatch(crescent('space_menu.cc'), /IsStartPageURL\(url\)/);
  // A mod that is gone takes only the tabs with this Profile's mark.
  const leave = block(crescent('start_page_ui.cc'), 'void LeaveGoneStartPages(const std::string& owner, std::vector<std::string> gone) {');
  assert.equal([...leave.matchAll(/HasNewTabMark\(/g)].length, 2);
  assert.doesNotMatch(leave, /ChromeUINewTabURLAsGURL/);
});

test('the registry says what Chromium runs, and a new tab reads nothing', () => {
  const mods = crescent('mods_service.cc');
  const publish = block(mods, 'void ModsService::PublishStartPages(const std::string& without) {');
  assert.match(publish, /registry_->enabled_extensions\(\)\.GetByID\(status\.extension_id\)/);
  assert.match(publish, /extension->manifest\(\)->FindStringPath\("crescent\.entries\.start_page\.path"\)/);
  assert.match(mods, /if \(reason != extensions::UnloadedExtensionReason::PROFILE_SHUTDOWN\) PublishStartPages\(extension->id\(\)\);/);
  const pages = crescent('start_pages.cc');
  assert.doesNotMatch(block(pages, 'GURL StartPages::Answer(bool launching) {'), /Facts\(\)|IcuZoneRules|BuildPagesSettings|ReadPagesFile/);
  assert.match(block(pages, 'std::unique_ptr<StartPages::File> StartPages::ReadFile(base::FilePath config_folder) {'), /config::ReadPagesFile\(file->text\)/);
  assert.match(crescent('start_page_ui.cc'), /return engine && engine->has_scan\(\) && !engine->Loading\(\);/);
  assert.match(crescent('start_page_ui.cc'), /pages->UrlFor\(StartupBrowserCreator::InSynchronousProfileLaunch\(\)\)/);
});
