// What the sequences, side buttons and swipes need from the build and from Chromium that no smoke can see: where the first key is looked up, and the two ways a
// compile has failed. The behaviour is chromium/crescent/key_sequences_smoke.mm and tools/chromium-key-triggers-live-smoke.mjs.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';

const read = path => readFileSync(new URL('../' + path, import.meta.url), 'utf8');
const patch = read('chromium/patches/0023-key-triggers.patch');
const section = file => patch.split('diff --git ').find(part => part.startsWith('a/' + file + ' '));
const added = text => text.split('\n').filter(line => line.startsWith('+')).join('\n');

test('the first key of a sequence is looked up after Keyboard Lock and an extension\'s shortcut, and before the single keys', () => {
  const hunk = section('chrome/browser/ui/cocoa/chrome_command_dispatcher_delegate.mm');
  // prePerformKeyEquivalent comes to its command lookup only after the Keyboard Lock check and the high-priority accelerators.
  assert.match(hunk, /By not passing the event to AppKit[\s\S]*\n\+  if \(crescent::StartKeySequence\(event\)\) return ui::PerformKeyEquivalentResult::kHandled;\n\+\n   CommandForKeyEventResult result = CommandForKeyEvent/);
  assert.match(section('chrome/browser/ui/cocoa/BUILD.gn'), /\+    "\/\/crescent:key_trigger_hooks",/);
});

test('C++ files of Chromium take no Objective-C member of a key event', () => {
  for (const file of ['chrome/browser/ui/views/frame/browser_view.cc', 'chrome/browser/ui/browser_web_contents_delegate/browser_web_contents_delegate.cc']) {
    assert.doesNotMatch(added(section(file)), /os_event|\.Get\(\)/, file);
  }
});

test('the headers browser_view includes are public where a target lists them', () => {
  const build = read('chromium/crescent/BUILD.gn');
  assert.match(build, /source_set\("key_sequences_mac"\) \{[\s\S]*?public = \[ "key_sequences_mac.h", "mac_fn_key.h" \]/);
});

test('the monitor and the subscriptions go when the browser quits', () => {
  const mac = read('chromium/crescent/settings_platform_mac.mm');
  assert.match(mac, /AddAppTerminatingCallback[\s\S]*?held->feed\.reset\(\);[\s\S]*?Sequences\(\)\.Shutdown\(\);/);
});

test('a first key that is the input method\'s is not taken by the lookup of single keys either', () => {
  assert.match(read('chromium/crescent/settings_platform_mac.mm'),
    /if \(!ResolveShortcut\(keys, accelerator, std::nullopt\)\.customized && StartsASequence\(file, accelerator\) && KeyGoesToInputMethod\(event, MacInputMethodIsOn\(\)\)\) return \{false, fallback\};/);
});

test('the browser\'s sequences come through the feed that leaves out a saved choice\'s, and no other way', () => {
  const mac = read('chromium/crescent/settings_platform_mac.mm');
  assert.match(mac, /std::make_unique<SequenceFeed>\(g_browser_process->local_state\(\),\s*base::BindRepeating\(\[\]\(const FileKeymap& keymap\) \{ Sequences\(\)\.SetKeymap\(keymap\); \}\)\)/);
  assert.equal(mac.match(/SetKeymap\(/g).length, 1);
});
