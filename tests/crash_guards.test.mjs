// Copyright 2026 Crescent Authors. MIT License.
// Source guards for crashes of released versions, in files that only the Chromium build compiles. A Chromium rebase or a later edit could bring one back quietly:
// Chromium's help bubbles must not need a key for Focus Next Pane (Crescent gives it none on macOS), an answered WebSocket ping must not be answered again, and
// a change of the window's theme must not reach for the widget of a bubble that has closed.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {dirname, resolve} from 'node:path';
import test from 'node:test';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replace(/\r\n/g, '\n');

test('a help bubble without a key for Focus Next Pane has no keyboard hint, and does not end the browser', () => {
  const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
  const path = 'chrome/browser/ui/views/user_education/browser_help_bubble.cc';
  const start = patch.indexOf(`diff --git a/${path} b/${path}`);
  assert.ok(start >= 0, `${path} is not in the patch`);
  const end = patch.indexOf('\ndiff --git ', start + 10);
  const lines = patch.slice(start, end < 0 ? undefined : end).split('\n');
  const added = lines.filter(line => line.startsWith('+') && !line.startsWith('+++')).map(line => line.slice(1)).join('\n');
  assert.ok(lines.includes('-  CHECK(provider->GetAcceleratorForCommandId(kAccelerator, &accelerator));'), "Chromium's CHECK is taken out");
  assert.match(added, /if \(!provider->GetAcceleratorForCommandId\(kAccelerator, &accelerator\)\) \{\s*return std::u16string\(\);/);
  assert.equal([...added.matchAll(/if \(accelerator_text\.empty\(\)\) \{\s*return std::u16string\(\);/g)].length, 2, 'both hints are left out without a key');
});

test("Chromium's tutorial tips are off", () => {
  const defaults = read('chromium/crescent/feature_defaults.h');
  for (const feature of ['kIPHSideBySideTabSwitchFeature', 'kIPHVerticalTabstripTutorialFeature', 'kIPHGMCSaveVideoFrameFeature'])
    assert.ok(defaults.includes(`overrides.DisableFeature(feature_engagement::${feature});`), feature);
});

test('only the first answer to a WebSocket ping runs its callback', () => {
  const socket = read('chromium/crescent/hosted_watch_socket.mm');
  const handler = /sendPingWithPongReceiveHandler:\^\(NSError\* error\) \{(.*?)\n  \}\];/s.exec(socket)[1].replace(/^\s*\/\/.*$/gm, '');
  assert.match(handler, /^\s*if \(!\*completion\) return;\s*std::move\(\*completion\)\.Run\(error == nil\);\s*$/);
});

test('a theme change passes over a bubble that has closed', () => {
  const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
  const path = 'ui/views/bubble/bubble_dialog_delegate_view.cc';
  const start = patch.indexOf(`diff --git a/${path} b/${path}`);
  assert.ok(start >= 0, `${path} is not in the patch`);
  const end = patch.indexOf('\ndiff --git ', start + 10);
  const lines = patch.slice(start, end < 0 ? undefined : end).split('\n');
  const added = lines.filter(line => line.startsWith('+') && !line.startsWith('+++')).map(line => line.slice(1)).join('\n');
  assert.ok(lines.includes('-    owner_->GetWidget()->ThemeChanged();'), "Chromium's unchecked call is taken out");
  assert.match(added, /Widget\* const bubble_widget = owner_->GetWidget\(\);\s*if \(bubble_widget && !bubble_widget->IsClosed\(\)\) \{\s*bubble_widget->ThemeChanged\(\);\s*\}/);
});

test("the shield's bubble leaves no delegate behind when it closes by itself", () => {
  const bar = read('chromium/crescent/page_bar.cc');
  const body = name => new RegExp(`^void PageBar::${name}\\([^)]*\\) \\{\\n(.*?)^\\}`, 'ms').exec(bar)[1];
  assert.match(body('ToggleBlockingBubble'), /blocking_->AddObserver\(this\);\s*blocking_->Show\(\);/);
  assert.match(body('OnWidgetDestroying'), /^\s*widget->RemoveObserver\(this\);[^{}]*if \(widget == blocking_\.get\(\)\) \{[^}]*DeleteSoon\(FROM_HERE, std::move\(blocking_\)\);[^}]*DeleteSoon\(FROM_HERE, std::move\(blocking_delegate_\)\);\s*return;\s*\}/);
  // Closed by the page bar itself, it goes at once: the observer must be off before, or the widget would be taken from under CloseNow().
  assert.match(body('CloseBlockingBubble'), /^\s*if \(blocking_\) blocking_->RemoveObserver\(this\);/);
});

test('Archive Tab with several pins selected needs no key', () => {
  const patch = read('chromium/patches/0004-pinned-stash-lifecycle.patch');
  const path = 'chrome/browser/ui/browser_commands.cc';
  const start = patch.indexOf(`diff --git a/${path} b/${path}`);
  assert.ok(start >= 0, `${path} is not in the patch`);
  const section = patch.slice(start, patch.indexOf('\ndiff --git ', start + 10));
  assert.match(section, /^-    CHECK\(\n-        browser_view->GetAcceleratorForCommandId\(IDC_CLOSE_TAB, &accelerator\)\);$/m, "Chromium's CHECK is taken out");
  assert.match(section, /^\+    if \(browser_view->GetAcceleratorForCommandId\(IDC_CLOSE_TAB, &accelerator\)\) \{$/m);
  assert.match(section, /^\+    \} else \{\n\+      params\.body_string_override =\n/m, 'the notice names no key');
});

test('the full-screen notice needs no key for Full Screen (from Chromium 162 its check would end the browser)', () => {
  const patch = read('chromium/patches/0006-sidebar-and-window-views.patch');
  const path = 'chrome/browser/ui/views/exclusive_access/exclusive_access_bubble_views.cc';
  const start = patch.indexOf(`diff --git a/${path} b/${path}`);
  assert.ok(start >= 0, `${path} is not in the patch`);
  const end = patch.indexOf('\ndiff --git ', start + 10);
  assert.match(patch.slice(start, end < 0 ? undefined : end), /^-  CHECK\(got_accelerator, base::NotFatalUntil::M162\);$/m);
});
