// What the sequences, held modifiers, side buttons and swipes need from the build and from Chromium that no smoke can see: where the first key is looked up, what a
// held modifier is not for, and the two ways a compile has failed. The behaviour is chromium/crescent/key_sequences_smoke.mm, key_hold_smoke.mm and
// tools/chromium-key-triggers-live-smoke.mjs.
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
  assert.match(build, /source_set\("key_sequences_mac"\) \{[\s\S]*?public = \[ "key_hold_mac.h", "key_sequences_mac.h", "mac_fn_key.h" \]/);
});

test('the monitor and the subscriptions go when the browser quits', () => {
  const mac = read('chromium/crescent/settings_platform_mac.mm');
  assert.match(mac, /AddAppTerminatingCallback[\s\S]*?held->feed\.reset\(\);[\s\S]*?Sequences\(\)\.Shutdown\(\);\s*Holds\(\)\.Shutdown\(\);/);
});

test('a first key that is the input method\'s is not taken by the lookup of single keys either', () => {
  assert.match(read('chromium/crescent/settings_platform_mac.mm'),
    /if \(!ResolveShortcut\(keys, accelerator, std::nullopt\)\.customized && StartsASequence\(file, accelerator\) && KeyGoesToInputMethod\(event, MacInputMethodIsOn\(\)\)\) return \{false, fallback\};/);
});

test('the browser\'s sequences come through the feed that leaves out a saved choice\'s, and no other way', () => {
  const mac = read('chromium/crescent/settings_platform_mac.mm');
  assert.match(mac, /std::make_unique<SequenceFeed>\(g_browser_process->local_state\(\),\s*base::BindRepeating\(\[\]\(const FileKeymap& keymap\) \{\s*Sequences\(\)\.SetKeymap\(keymap\);\s*Holds\(\)\.SetHolds\(keymap\);\s*\}\)\)/);
  assert.equal(mac.match(/SetKeymap\(/g).length, 1);
});

// The window, dialog and recorder rules are the browser's half, which key_hold_smoke replaces with its own.
test('a held modifier is for an ordinary browser window with nothing in front and no sequence waiting', () => {
  const mac = read('chromium/crescent/settings_platform_mac.mm');
  const window = mac.match(/class BrowserHoldDelegate final[\s\S]*?NSWindow\* Window\(\) override \{([\s\S]*?)\n  \}/)[1];
  assert.match(window, /NSWindow\* window = NSApp\.active \? NSApp\.keyWindow : nil;/);
  for (const reason of ['!window', 'window.attachedSheet', 'NSApp.modalWindow', 'views::MenuController::GetActiveInstance()', 'OpenRecorders() > 0', 'Sequences().waiting()']) {
    assert.ok(window.match(/if \((.*)\) return nil;/)[1].split(' || ').includes(reason), reason);
  }
  assert.match(window, /if \(!RunsFileKeys\(window\)\) return nil;/);
  // A Peek is in the browser's window, and the question for a permission opens without the keyboard.
  assert.match(window, /return PeekShows\(browser\) \|\| PermissionQuestionShows\(browser\) \|\| IsRenamingInWindow\(browser\) \? nil : window;\s*$/);
  assert.match(mac, /bool PermissionQuestionShows\([^)]*\) \{[\s\S]*?PermissionRequestManager::FromWebContents\(tab->GetContents\(\)\);\s*return requests && requests->GetPromptBubbleViewBoundsInScreen\(\);/);
  // Of the active tab and the tabs beside it in a split, never of all: this is asked as a modifier goes down.
  const asked = mac.match(/bool PermissionQuestionShows\([^)]*\) \{([\s\S]*?)\n\}/)[1];
  assert.match(asked, /shown = \{active\};\s*if \(const auto split = active->GetSplit\(\)\) shown = model->GetSplitData\(\*split\)->ListTabs\(\);/);
  assert.doesNotMatch(asked, /count\(\)|GetWebContentsAt|\bfor \(/);
  assert.match(read('chromium/crescent/peek.cc'), /bool PeekShows\([^)]*\) \{[\s\S]*?return controller && controller->ShowingSource\(\);/);
  assert.match(mac, /MacShortcutKeyCapture\(const [\s\S]*?\{\s*\+\+OpenRecorders\(\);/);
  assert.match(mac, /~MacShortcutKeyCapture\(\) override \{\s*--OpenRecorders\(\);/);
});

test('the monitor of held modifiers takes no event and writes nothing down', () => {
  const hold = read('chromium/crescent/key_hold_mac.mm');
  const handlers = hold.match(/handler:\^NSEvent\*\(NSEvent\* event\) \{[\s\S]*?\}\];/g);
  assert.equal(handlers.length, 2);
  for (const handler of handlers) assert.match(handler, /if \(weak\) weak->Handle\(event\);\s*return event;/);
  // Asked at the start and at the end.
  assert.equal(hold.match(/delegate_->Window\(\);/g).length, 2);
  assert.doesNotMatch(hold, /LOG\(|NSLog|addGlobalMonitor|CGEventTap|characters/);
});

test('a hold that is over runs its command, at once', () => {
  assert.match(read('chromium/crescent/key_hold_mac.mm'), /void KeyHoldMonitor::OnTimer\(\) \{[\s\S]*?if \(const FileTrigger\* line = LineFor\(\*modifier, window\)\) delegate_->Run\(window, \*line->command\);\n\}/);
  const mac = read('chromium/crescent/settings_platform_mac.mm');
  const run = mac.match(/class BrowserHoldDelegate final[\s\S]*?void Run\(NSWindow\* window, int command\) override \{([\s\S]*?)\n  \}/)[1];
  assert.match(run, /\n    if \(auto\* browser = BrowserOf\(window\)\) RunTriggerCommandNow\(browser, command\);$/);
  assert.match(read('chromium/crescent/settings_services.cc'),
    /void RunTriggerCommandNow\([^)]*\) \{[^}]*\n  if \(!PeekHandlesCommand\(browser, command\)\) chrome::ExecuteCommand\(browser, command\);\n\}/);
});

test('a command that runs a moment later runs only while its number has the same entry behind it', () => {
  const later = read('chromium/crescent/settings_services.cc').match(/void RunTriggerCommand\([^)]*\) \{([\s\S]*?)\n\}/)[1];
  assert.match(later, /if \(window && KeybindingTargetId\(command\) == id\) RunTriggerCommandNow\(window\.get\(\), command\);/);
  assert.match(later, /browser->GetWeakPtr\(\), command, KeybindingTargetId\(command\)\)\);/);
});
