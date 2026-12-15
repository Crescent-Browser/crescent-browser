// Copyright 2026 Crescent Authors. MIT License.
#import <Cocoa/Cocoa.h>
#import <ServiceManagement/ServiceManagement.h>
#include <string_view>
#include "crescent/mac_fn_key.h"
#include "crescent/native_menu_shortcuts_mac.h"
#include "crescent/settings_icons.h"
#include "crescent/settings_shortcut_catalog.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/shortcut_menus_mac.h"
#include "crescent/use_both.h"
#include "chrome/browser/ui/cocoa/accelerators_cocoa.h"
#include "chrome/browser/global_keyboard_shortcuts_mac.h"
#include "chrome/browser/app_controller_mac.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/ui/accelerator_table.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "base/apple/owned_objc.h"
#include "components/input/native_web_keyboard_event.h"
#include "ui/content_accelerators/accelerator_util.h"
#include "ui/base/accelerators/platform_accelerator_cocoa.h"
#include "ui/events/keycodes/keyboard_code_conversion_mac.h"
#include "ui/gfx/native_ui_types.h"
#include "ui/views/widget/widget.h"
#include <map>
#import "ui/base/cocoa/command_dispatcher.h"
#include "ui/gfx/image/image_skia_util_mac.h"
#include "ui/gfx/image/image_skia.h"
static ui::Accelerator RecordedAccelerator(NSEvent* event) {
  input::NativeWebKeyboardEvent native_event{base::apple::OwnedNSEvent(event)};
  auto accelerator = ui::GetAcceleratorFromNativeWebKeyboardEvent(native_event);
  switch (accelerator.key_code()) {
    case ui::VKEY_LEFT: case ui::VKEY_RIGHT: case ui::VKEY_UP: case ui::VKEY_DOWN:
    case ui::VKEY_HOME: case ui::VKEY_END: case ui::VKEY_PRIOR: case ui::VKEY_NEXT:
    case ui::VKEY_BACK: case ui::VKEY_DELETE:
      return ui::Accelerator(accelerator.key_code(), accelerator.modifiers() & ~ui::EF_FUNCTION_DOWN);
    default: return accelerator;
  }
}
@interface CrescentShortcutKeyDelegate : NSObject <CommandDispatcherDelegate> {
 @public
  base::RepeatingCallback<void(std::optional<ui::Accelerator>)> callback_;
}
@property(strong) id<CommandDispatcherDelegate> previous;
@end
@implementation CrescentShortcutKeyDelegate
@synthesize previous = _previous;
- (ui::PerformKeyEquivalentResult)prePerformKeyEquivalent:(NSEvent*)event window:(NSWindow*)window {
  if (event.type == NSEventTypeKeyDown) {
    const auto key = RecordedAccelerator(event);
    callback_.Run(key.key_code() == ui::VKEY_ESCAPE && key.modifiers() == 0
        ? std::nullopt : std::make_optional(key));
    return ui::PerformKeyEquivalentResult::kHandled;
  }
  return self.previous ? [self.previous prePerformKeyEquivalent:event window:window]
                       : ui::PerformKeyEquivalentResult::kUnhandled;
}
- (ui::PerformKeyEquivalentResult)postPerformKeyEquivalent:(NSEvent*)event window:(NSWindow*)window isRedispatch:(BOOL)redispatch {
  return self.previous ? [self.previous postPerformKeyEquivalent:event window:window isRedispatch:redispatch]
                       : ui::PerformKeyEquivalentResult::kUnhandled;
}
@end
namespace crescent {
std::string_view OnboardingLoginItemState() {
  if (@available(macOS 13.0, *)) {
    switch (SMAppService.mainAppService.status) {
      case SMAppServiceStatusEnabled:
        return "enabled";
      case SMAppServiceStatusNotRegistered:
        return "disabled";
      case SMAppServiceStatusRequiresApproval:
        return "approval";
      case SMAppServiceStatusNotFound:
        break;
    }
  }
  return "unavailable";
}

std::string_view SetOnboardingLoginItem(bool enabled) {
  if (@available(macOS 13.0, *)) {
    SMAppService* service = SMAppService.mainAppService;
    const std::string_view state = OnboardingLoginItemState();
    if (state == "unavailable") return "unavailable";
    if (enabled && state == "approval") return "approval";
    if ((enabled && state == "enabled") || (!enabled && state == "disabled")) return "applied";
    const BOOL changed = enabled ? [service registerAndReturnError:nullptr]
                                 : [service unregisterAndReturnError:nullptr];
    if (enabled && OnboardingLoginItemState() == "approval") return "approval";
    return changed ? "applied" : "failed";
  }
  return "unavailable";
}

bool OpenOnboardingLoginItemSettings() {
  if (@available(macOS 13.0, *)) {
    [SMAppService openSystemSettingsLoginItems];
    return true;
  }
  return false;
}

namespace {
ui::Accelerator EventAccelerator(NSEvent* event) { return RecordedAccelerator(event); }
// A key of the hidden table (shortcuts with no menu item).
ui::Accelerator HiddenShortcut(const KeyboardShortcutData& entry) {
  const int flags = (entry.command_key ? ui::EF_COMMAND_DOWN : 0) |
      (entry.shift_key ? ui::EF_SHIFT_DOWN : 0) |
      (entry.cntrl_key ? ui::EF_CONTROL_DOWN : 0) |
      (entry.opt_key ? ui::EF_ALT_DOWN : 0);
  return ui::Accelerator(ui::KeyboardCodeFromKeyCode(entry.vkey_code), flags);
}

class MacShortcutKeyCapture final : public ShortcutKeyCapture {
 public:
  MacShortcutKeyCapture(const std::vector<views::Widget*>& windows,
      base::RepeatingCallback<void(std::optional<ui::Accelerator>)> callback) {
    for (auto* widget : windows) {
      if (!widget) continue;
      auto native = widget->GetNativeWindow();
      auto* window = native.GetNativeNSWindow();
      if (![window conformsToProtocol:@protocol(CommandDispatchingWindow)]) continue;
      if (std::ranges::any_of(entries_, [&](const auto& e) { return e->window == native; })) continue;
      auto entry = std::make_unique<Entry>();
      entry->window = native;
      entry->delegate = [[CrescentShortcutKeyDelegate alloc] init];
      entry->delegate->callback_ = callback;
      auto* dispatcher = [(id<CommandDispatchingWindow>)window commandDispatcher];
      entry->delegate.previous = dispatcher.delegate;
      dispatcher.delegate = entry->delegate;
      entries_.push_back(std::move(entry));
    }
  }
  ~MacShortcutKeyCapture() override {
    for (auto& entry : entries_) {
      auto* window = entry->window.GetNativeNSWindow();
      if (!window) continue;
      auto* dispatcher = [(id<CommandDispatchingWindow>)window commandDispatcher];
      if (dispatcher.delegate == entry->delegate)
        dispatcher.delegate = entry->delegate.previous;
    }
  }
 private:
  struct Entry {
    gfx::NativeWindow window;
    CrescentShortcutKeyDelegate* __strong delegate = nil;
  };
  std::vector<std::unique_ptr<Entry>> entries_;
};
}  // namespace
std::vector<ShortcutDefault> GetPlatformShortcutDefaults() {
  std::map<ui::Accelerator, int> keys;
  auto* map = AcceleratorsCocoa::GetInstance();
  for (const auto& [command, key] : *map) keys.try_emplace(key, command);
  // The browser catalog wins over context-only aliases such as PWA Settings.
  for (const auto& entry : kSettingsShortcutCommands)
    if (const auto* key = map->GetAcceleratorForCommand(entry.id)) keys[*key] = entry.id;
  for (const auto& entry : GetShortcutsNotPresentInMainMenu())
    keys.try_emplace(HiddenShortcut(entry), entry.chrome_command);
  for (const auto& entry : GetAcceleratorList())
    keys.try_emplace(ui::Accelerator(entry.keycode, entry.modifiers), entry.command_id);
  keys.try_emplace(ui::Accelerator(ui::VKEY_LEFT, ui::EF_COMMAND_DOWN), IDC_BACK);
  keys.try_emplace(ui::Accelerator(ui::VKEY_RIGHT, ui::EF_COMMAND_DOWN), IDC_FORWARD);
  ProtectNativeMenu(NSApp.mainMenu, &keys);
  std::vector<ShortcutDefault> result;
  for (const auto& [key, command] : keys) result.push_back({command, key});
  return result;
}
std::vector<ui::Accelerator> PlatformShortcutsFor(int command) {
  std::vector<ui::Accelerator> keys;
  ui::Accelerator menu;
  if (GetMacSettingsShortcut(command, &menu)) keys.push_back(menu);
  for (const auto& entry : GetShortcutsNotPresentInMainMenu())
    if (entry.chrome_command == command) keys.push_back(HiddenShortcut(entry));
  return keys;
}
void RestoreMacShortcutMenus() { RestoreShortcutMenu(NSApp.mainMenu); }
void ApplyMacShortcutMenus() {
  if (!g_browser_process || !g_browser_process->local_state()) return;
  const auto keys = ReadShortcutOverrides(g_browser_process->local_state()).value_or(std::vector<ShortcutOverride>());
  const FileKeymap& file = ActiveFileKeymap();
  if ((keys.empty() && file.keys.empty()) || !g_browser_process->GetFeatures()) return;
  auto* collection = GlobalBrowserCollection::GetInstance();
  if (!collection) return;
  auto* browser = collection->FindBrowserWithWindow(gfx::NativeWindow(NSApp.mainWindow));
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) return;
  ApplyShortcutMenu(NSApp.mainMenu, keys, file);
}
void UpdateMacShortcutMenus() { [AppController.sharedController updateMenuItemKeyEquivalents]; }
std::unique_ptr<ShortcutKeyCapture> CaptureMacShortcut(
    const std::vector<views::Widget*>& windows,
    base::RepeatingCallback<void(std::optional<ui::Accelerator>)> callback) {
  return std::make_unique<MacShortcutKeyCapture>(windows, std::move(callback));
}
ShortcutResolution ResolveMacShortcut(NSEvent* event, int default_command) {
  const auto fallback = default_command == NO_COMMAND ? std::nullopt : std::make_optional(default_command);
  if (!event.window || event.type != NSEventTypeKeyDown || !g_browser_process || !g_browser_process->local_state()) return {false, fallback};
  const auto keys = ReadShortcutOverrides(g_browser_process->local_state()).value_or(std::vector<ShortcutOverride>());
  const FileKeymap& file = ActiveFileKeymap();
  if ((keys.empty() && file.keys.empty()) || !g_browser_process->GetFeatures()) return {false, fallback};
  auto* collection = GlobalBrowserCollection::GetInstance();
  if (!collection) return {false, fallback};
  auto* browser = collection->FindBrowserWithWindow(gfx::NativeWindow(event.window));
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) return {false, fallback};
  const auto accelerator = AcceleratorWithHeldFn(EventAccelerator(event), event, file);
  auto resolved = ResolveBoundShortcut(keys, file, accelerator, fallback);
  if (resolved.customized) return resolved;
  // Moving a menu binding must not uncover a legacy alias it used to shadow.
  for (const auto& entry : GetPlatformShortcutDefaults()) {
    if (entry.accelerator != accelerator) continue;
    auto original = ResolveShortcut(keys, accelerator, entry.command);
    if (original.customized) return original;
  }
  return resolved;
}
ui::Accelerator WithHeldFn(const ui::Accelerator& pressed, const input::NativeWebKeyboardEvent* event) {
  return AcceleratorWithHeldFn(pressed, event ? event->os_event.Get() : NSApp.currentEvent, ActiveFileKeymap());
}
std::optional<ui::Accelerator> KeyBeingHandled() {
  NSEvent* event = NSApp.currentEvent;
  if (ActiveFileKeymap().keys.empty() || event.type != NSEventTypeKeyDown) return std::nullopt;
  return AcceleratorWithHeldFn(EventAccelerator(event), event, ActiveFileKeymap());
}
bool GetMacSettingsShortcut(int command, ui::Accelerator* accelerator) {
  const auto* value = AcceleratorsCocoa::GetInstance()->GetAcceleratorForCommand(command);
  if (!value) return false;
  *accelerator = *value;
  return true;
}
void ApplyAppIcon(int code) {
  if (!NSApp || ![NSThread isMainThread]) return;
  // The bundle icon (Assets.car / app.icns) is the Prism icon; restoring it
  // keeps the system's own rendering of that icon.
  if (code == kAppIconPrism) {
    NSApp.applicationIconImage = nil;
    return;
  }
  // Every other icon is the shared 512 px PNG from branding/app-icons: the
  // master inside the macOS icon-grid plate, so the runtime Dock image keeps
  // the same size and plate as the bundle icon. A code the catalogue does not
  // have draws nothing, and the bundle icon stays.
  const gfx::ImageSkia icon = BuildAppIcon(code, 512);
  if (icon.isNull()) {
    NSApp.applicationIconImage = nil;
    return;
  }
  NSImage* image = gfx::NSImageFromImageSkia(icon);
  image.size = NSMakeSize(256, 256);
  NSApp.applicationIconImage = image;
}
void ConfigureSettingsWindowChrome(gfx::NativeWindow window) {
  NSWindow* ns_window = window.GetNativeNSWindow();
  if (!ns_window) return;
  // An empty unified toolbar gives the title bar a toolbar's height and centres the traffic lights in it, and draws nothing of its own (the bar is transparent).
  NSToolbar* toolbar = [[NSToolbar alloc] initWithIdentifier:@"CrescentSettingsToolbar"];
  toolbar.allowsUserCustomization = NO;
  ns_window.toolbar = toolbar;
  ns_window.toolbarStyle = NSWindowToolbarStyleUnified;
}
void PlayMacInteractionFeedback(bool sound, bool haptic) {
  if (!NSApp || ![NSThread isMainThread]) return;
  // Standard macOS feedback; no Arc sound assets are copied. Unsupported
  // haptic hardware silently ignores the request through the native API.
  if (sound) [[NSSound soundNamed:@"Pop"] play];
  if (haptic) [[NSHapticFeedbackManager defaultPerformer]
      performFeedbackPattern:NSHapticFeedbackPatternAlignment
             performanceTime:NSHapticFeedbackPerformanceTimeNow];
}
}
