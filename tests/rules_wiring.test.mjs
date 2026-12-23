// Copyright 2026 Crescent Authors. MIT License.
// The places rules.toml is wired into the browser that no smoke reaches: they are read as text, since the browser cannot be built here.
import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';

const read = path => readFileSync(new URL(`../${path}`, import.meta.url), 'utf8');
const count = (text, part) => text.split(part).length - 1;

test('every way into Peek from a link asks the rules', () => {
  const peek = read('chromium/crescent/peek.cc');
  for (const pref of ['kPeekLeavingPinsPref', 'kPeekShiftClickPref', 'kPeekNewTabsPref']) {
    assert.match(peek, new RegExp(`\\.setting = PeekOnForPage\\((contents|source), PrefOn\\(browser, ${pref}\\)\\)`));
  }
  assert.equal(count(peek, '.setting = PrefOn('), 0);
});

test('a rule\'s Keep Loaded is never saved or copied with the tab', () => {
  const patch = read('chromium/patches/0004-pinned-stash-lifecycle.patch');
  assert.ok(patch.includes('kKeepLoadedKey, IsKeptLoadedByPerson(contents) ? "1" : "0");'));
  assert.ok(patch.includes('(*data)[kKeepLoadedKey] = IsKeptLoadedByPerson(contents) ? "1" : "0";'));
  assert.ok(patch.includes('SetKeptLoadedFlag(to, IsKeptLoadedByPerson(from));'));
  assert.ok(patch.includes('if (!contents || IsKeptLoadedByPerson(contents) == kept) return;'));
});

test('the tab menu names the rule and does not offer to undo it', () => {
  const patch = read('chromium/patches/0022-rules-browser.patch');
  assert.ok(patch.includes('crescent::KeepLoadedMenuLabel(tab_interface_.get())'));
  assert.ok(patch.includes('return !crescent::IsTabKeptByRule(tab_interface_.get());'));
});

test('Cmd+D asks the rules around the pin', () => {
  const patch = read('chromium/patches/0022-rules-browser.patch');
  assert.match(patch, /TabsAboutToBePinned\(bwi\);\n.*chrome::PinTab\(bwi\);\n\+\s+crescent::PinByRules\(bwi, pinning\);/);
});

test('the archive pass asks each tab\'s rules, and archives nothing when the Profile\'s choice is unknown', () => {
  const services = read('chromium/crescent/settings_services.cc');
  assert.ok(services.includes('const int hours = crescent::ArchiveHoursFor(tab, profile_hours);'));
  assert.ok(services.includes('if (!hours) return;'));
});

test('a Private or a Guest window has no rules', () => {
  const browser = read('chromium/crescent/rules_browser.cc');
  assert.ok(browser.includes('return profile && !profile->IsOffTheRecord() && !profile->IsGuestSession();'));
  assert.ok(browser.includes('if (!RulesApplyTo(profile)) return config::RuleOutcome();'));
});

test('a rule\'s archive time waits while the tab is busy', () => {
  const browser = read('chromium/crescent/rules_browser.cc');
  assert.ok(browser.includes('if (outcome.archive_hours && ArchiveByRuleWaits(TabResidencyFacts(tab))) return 0;'));
});

test('no rules file is read on the UI thread, and only a link from another app waits for the answer', () => {
  const service = read('chromium/crescent/config_service.cc');
  assert.equal(count(service, 'ReadRulesOnceForStartup'), 0);
  const quick = read('chromium/crescent/quick_window.cc');
  assert.ok(quick.includes('service && !service->loaded() && !profile->IsOffTheRecord() && !untrusted_launch && url.SchemeIsHTTPOrHTTPS()) {'));
  assert.ok(quick.includes('waiting.deadline.Start(FROM_HERE, kRulesWait, base::BindOnce(&OpenLinksAwaitingRules, true));'));
});

test('a link with no window open takes the rule\'s Space into the new window', () => {
  const quick = read('chromium/crescent/quick_window.cc');
  assert.ok(quick.includes('ExternalLinkDestinationFor(link, space.has_value(), by_rule);'));
  assert.ok(quick.includes('return OpenByRuleInNewWindow(profile, url);'));
  assert.ok(quick.includes('} else if (MainWindow(profile.get()) || !OpenByRuleInNewWindow(profile.get(), url)) {'));
});

test('a new pin is looked at before it is made', () => {
  const browser = read('chromium/crescent/rules_browser.cc');
  assert.ok(browser.includes('tabs.emplace_back(tab->GetWeakPtr(), tab->GetGroup().has_value() || tab->IsSplit());'));
  assert.ok(browser.includes('if (!RulePinMayMove(place, current, was_grouped_or_split) || !MoveTabsTo({tab}, target)) {'));
});

test('Keep Loaded looks at the tab that changed, with one watcher for each', () => {
  const browser = read('chromium/crescent/rules_browser.cc');
  assert.ok(browser.includes('if (!contents || pages_.contains(contents)) return;'));
  const apply = browser.slice(browser.indexOf('void RulesWindowWatch::Apply()'), browser.indexOf('void RulesWindowWatch::Look('));
  assert.equal(count(apply, 'GetTabStripModel'), 0);
});

test('Copy as Rules writes the clipboard and no file', () => {
  const settings = read('chromium/crescent/settings_view.cc');
  const copy = settings.slice(settings.indexOf('void CopyLinksAsRules()'), settings.indexOf('// Settings > Links > Open links.toml'));
  assert.ok(copy.includes('if (!LinkRulesText(&text).empty()) {'));
  assert.ok(copy.includes('ui::ScopedClipboardWriter(ui::ClipboardBuffer::kCopyPaste).WriteText(base::UTF8ToUTF16(text));'));
  assert.equal(count(read('chromium/crescent/config_service.cc'), 'LinksAsRules'), 0);
});

test('the Profile\'s own archive time waits for typed input and capture, and every kind of sharing counts', () => {
  const services = read('chromium/crescent/settings_services.cc');
  assert.ok(services.includes('crescent::IsSavablePinURL(contents->GetLastCommittedURL())) &&'));
  assert.ok(services.includes('!crescent::ArchiveWaits(crescent::TabResidencyFacts(tab));'));
  const residency = read('chromium/crescent/residency.cc');
  for (const kind of ['IsCapturingUserMedia', 'IsBeingMirrored', 'IsCapturingTab', 'IsCapturingWindow', 'IsCapturingDisplay']) {
    assert.ok(residency.includes(`indicator->${kind}(contents)`), kind);
  }
  assert.ok(residency.includes('facts.edited = page->HadFormInteraction() || page->HadUserEdits();'));
});
