// Copyright 2026 Crescent Authors. MIT License.
// keybindings.toml on macOS (issue #282, PR 2): the keys the menus show, with Settings' choices above the file and the "chrome" preset's File > New Tab and
// Inspect Element; a key macOS cannot put in a menu; and Fn, read from real NSEvents. The file is resolved from text here; reading, watching and the lookup are
// file_keybindings_smoke.cc. No window and no user browser data.
#import <Cocoa/Cocoa.h>

#include <iostream>
#include <string>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/mac_fn_key.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/shortcut_menus_mac.h"
#include "crescent/sidebar_commands.h"
#include "ui/events/keycodes/keyboard_code_conversion_mac.h"

namespace {

namespace config = crescent::config;

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::cerr << "FAIL " << what << "\n";
  }
}

ui::Accelerator Key(const char* chord) {
  const auto parsed = config::ParseKeyChord(chord, config::Os::kMac);
  CHECK(parsed.chord) << chord;
  const auto accelerator = crescent::AcceleratorForChord(*parsed.chord);
  CHECK(accelerator) << chord;
  return *accelerator;
}

void Load(const char* text) {
  const config::KeybindingsResolved resolved = config::ResolveKeybindings(text, config::Os::kMac, {});
  Check(resolved.warnings.empty(), "the smoke's own file reads cleanly: " + (resolved.warnings.empty() ? std::string() : resolved.warnings.front()));
  crescent::SetFileKeymap(crescent::BuildFileKeymap(resolved));
}

NSMenuItem* Item(NSMenu* menu, int tag, NSString* key, NSEventModifierFlags mask) {
  NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:@"item" action:nil keyEquivalent:key];
  item.tag = tag;
  item.keyEquivalentModifierMask = mask;
  [menu addItem:item];
  return item;
}

bool Shows(NSMenuItem* item, const char* chord) { return crescent::MenuItemAccelerator(item) == Key(chord); }

constexpr char kKeys[] = R"(
[all]
"Mod+K" = "tab.new"
"Mod+Shift+F" = "command_bar.open"
"Mod+Alt+9" = { command = "page.find", priority = "website" }
"Mod+Shift+J" = ""
)";

void Menus() {
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterDictionaryPref(crescent::kShortcutOverrides);
  NSMenu* menu = [[NSMenu alloc] initWithTitle:@"main"];
  const NSEventModifierFlags cmd = NSEventModifierFlagCommand;
  NSMenuItem* open = Item(menu, crescent::kCommandBarCommand, @"t", cmd);
  NSMenuItem* find = Item(menu, IDC_FIND, @"f", cmd);
  NSMenuItem* downloads = Item(menu, IDC_SHOW_DOWNLOADS, @"J", cmd);
  NSMenuItem* tab = Item(menu, IDC_NEW_TAB, @"", 0);
  NSMenuItem* inspect = Item(menu, IDC_DEV_TOOLS_INSPECT, @"c", cmd | NSEventModifierFlagOption);
  NSMenuItem* copy = Item(menu, 0, @"c", cmd);
  const auto apply = [&] {
    crescent::RestoreShortcutMenu(menu);
    crescent::ApplyShortcutMenu(menu, crescent::ReadShortcutOverrides(&prefs).value_or(std::vector<crescent::ShortcutOverride>()),
                                crescent::ActiveFileKeymap());
  };
  const auto save = [&](int command, const char* chord) {
    crescent::SetShortcutOverrideForTesting(&prefs, command, Key(chord), crescent::ShortcutPriority::kBrowser);
  };

  apply();
  Check(Shows(open, "Mod+T") && Shows(find, "Mod+F") && Shows(copy, "Mod+C"), "no file: the menus are untouched");

  Load(kKeys);
  apply();
  Check(Shows(open, "Mod+Shift+F"), "the menu shows the file's key");
  Check(Shows(find, "Mod+Alt+9"), "for the table form too");
  Check(Shows(downloads, "Mod+Alt+L"), "a command that lost one key shows its other one");
  Check(Shows(tab, "Mod+K"), "a command with no shipped key gets one");
  Check(Shows(copy, "Mod+C"), "other items are untouched");
  crescent::RestoreShortcutMenu(menu);
  Check(Shows(open, "Mod+T") && Shows(find, "Mod+F") && Shows(downloads, "Mod+Shift+J") && tab.keyEquivalent.length == 0, "and everything can be put back");

  save(crescent::kCommandBarCommand, "Mod+Shift+U");
  apply();
  Check(Shows(open, "Mod+Shift+U"), "the menu follows Settings");
  save(IDC_FIND, "Mod+K");
  apply();
  Check(tab.keyEquivalent.length == 0 && Shows(find, "Mod+K"), "one menu item holds the key");
  prefs.ClearPref(crescent::kShortcutOverrides);

  // ---- The "chrome" preset ----
  Load("preset = \"chrome\"\n");
  apply();
  Check(Shows(open, "Mod+T"), "File > New Tab keeps Cmd+T, which is now New Tab's");
  Check(Shows(inspect, "Mod+Alt+C"), "Inspect Element goes on showing Cmd+Alt+C");
  Check(crescent::ResolveBoundShortcut(&prefs, Key("Mod+Shift+C"), std::nullopt).command == IDC_DEV_TOOLS_INSPECT, "and answers to Cmd+Shift+C too");
  save(IDC_FIND, "Mod+T");
  apply();
  Check(Shows(find, "Mod+T") && open.keyEquivalent.length == 0, "but not where Settings gave Cmd+T to something else");
  prefs.ClearPref(crescent::kShortcutOverrides);

  // ---- A key a menu cannot show ----
  crescent::RestoreShortcutMenu(menu);
  crescent::SetMenuItemShortcut(find, ui::Accelerator(ui::VKEY_F21, ui::EF_COMMAND_DOWN));
  Check(find.keyEquivalent.length == 0, "F21 leaves the item without a key");
  crescent::RestoreShortcutMenu(menu);
  Check(Shows(find, "Mod+F"), "and it can be put back");
}

// A real key press, as AppKit hands one over.
NSEvent* Press(NSString* characters, unsigned short key_code, NSEventModifierFlags flags) {
  return [NSEvent keyEventWithType:NSEventTypeKeyDown
                          location:NSZeroPoint
                     modifierFlags:flags
                         timestamp:0
                      windowNumber:0
                           context:nil
                        characters:characters
       charactersIgnoringModifiers:characters
                         isARepeat:NO
                           keyCode:key_code];
}

// What Chromium's web key event makes of it (ui::GetAcceleratorFromNativeWebKeyboardEvent): the key and these four modifiers, never Fn.
ui::Accelerator WithoutFn(NSEvent* event) {
  const NSEventModifierFlags flags = event.modifierFlags;
  return ui::Accelerator(ui::KeyboardCodeFromNSEvent(event),
                         ((flags & NSEventModifierFlagCommand) ? ui::EF_COMMAND_DOWN : 0) | ((flags & NSEventModifierFlagControl) ? ui::EF_CONTROL_DOWN : 0) |
                             ((flags & NSEventModifierFlagOption) ? ui::EF_ALT_DOWN : 0) | ((flags & NSEventModifierFlagShift) ? ui::EF_SHIFT_DOWN : 0));
}

void Fn() {
  using crescent::AcceleratorWithHeldFn;
  using crescent::ResolveBoundShortcut;
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterDictionaryPref(crescent::kShortcutOverrides);
  Load("[macos]\n\"Fn+K\" = \"tab.new\"\n\"Cmd+Fn+J\" = { command = \"history.open\", priority = \"both\" }\n\"Fn+F\" = \"\"\n\"Cmd+F6\" = \"page.find\"\n");
  const crescent::FileKeymap& keymap = crescent::ActiveFileKeymap();
  constexpr NSEventModifierFlags fn = NSEventModifierFlagFunction;
  constexpr NSEventModifierFlags cmd = NSEventModifierFlagCommand;
  // Key codes are the ANSI keyboard's (Carbon's kVK_ names).
  constexpr unsigned short kK = 40, kJ = 38, kF = 3, kT = 17, kF6 = 97, kLeft = 123;
  const auto held = [&](NSEvent* event) { return AcceleratorWithHeldFn(WithoutFn(event), event, keymap); };
  const auto runs = [&](NSEvent* event) { return ResolveBoundShortcut(&prefs, held(event), std::nullopt); };

  NSEvent* fn_k = Press(@"k", kK, fn);
  Check(WithoutFn(fn_k).key_code() == ui::VKEY_K && WithoutFn(fn_k).modifiers() == 0, "Chromium's own reading has no Fn");
  Check(held(fn_k) == Key("Fn+K") && runs(fn_k).command == IDC_NEW_TAB, "Fn+K runs its line");
  Check(crescent::BoundShortcutPriority(&prefs, IDC_NEW_TAB, held(fn_k)) == crescent::ShortcutPriority::kBrowser, "with its priority");
  Check(!runs(Press(@"k", kK, 0)).customized, "K alone does not");
  NSEvent* cmd_fn_j = Press(@"j", kJ, cmd | fn);
  Check(runs(cmd_fn_j).command == IDC_SHOW_HISTORY, "Cmd+Fn+J");
  Check(crescent::BoundShortcutPriority(&prefs, IDC_SHOW_HISTORY, held(cmd_fn_j)) == crescent::ShortcutPriority::kBoth, "with its own priority");
  const auto off = runs(Press(@"f", kF, fn));
  Check(off.customized && !off.command, "a Fn key turned off runs nothing");
  Check(held(Press(@"t", kT, cmd | fn)) == Key("Cmd+T"), "Fn changes nothing about a key the file does not bind with it");

  NSEvent* f6 = Press([NSString stringWithFormat:@"%C", static_cast<unichar>(NSF6FunctionKey)], kF6, cmd | fn);
  Check(held(f6) == Key("Cmd+F6") && runs(f6).command == IDC_FIND, "the Fn macOS puts on a function key is not one the person held");
  NSEvent* left = Press([NSString stringWithFormat:@"%C", static_cast<unichar>(NSLeftArrowFunctionKey)], kLeft, cmd | fn);
  Check(held(left) == WithoutFn(left), "nor on an arrow");
  Check(AcceleratorWithHeldFn(Key("Cmd+T"), nil, keymap) == Key("Cmd+T"), "no event, nothing added");

  Load("");
  Check(held(fn_k) == WithoutFn(fn_k), "without a file nothing changes");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  @autoreleasepool {
    Menus();
    Fn();
  }
  std::cout << "file_keybindings_menu: " << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
