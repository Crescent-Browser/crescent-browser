// Copyright 2026 Crescent Authors. MIT License.
#import <Cocoa/Cocoa.h>
#include <string_view>
#include <AudioToolbox/AudioToolbox.h>
#include "crescent/key_hold_mac.h"
#include "crescent/key_sequences_mac.h"
#include "crescent/key_trigger_hooks.h"
#include "crescent/key_triggers.h"
#include "crescent/mac_fn_key.h"
#include "crescent/notices.h"
#include "crescent/peek.h"
#include "crescent/plan_end_gate.h"
#include "crescent/row_rename.h"
#include "crescent/mod_panel_hooks.h"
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
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/ui/accelerator_table.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "ui/base/base_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "base/apple/owned_objc.h"
#include "base/no_destructor.h"
#include "chrome/browser/ui/toasts/api/toast_id.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/focus/focus_manager.h"
#include "components/input/native_web_keyboard_event.h"
#include "components/permissions/permission_request_manager.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "ui/content_accelerators/accelerator_util.h"
#include "ui/base/accelerators/platform_accelerator_cocoa.h"
#include "ui/events/keycodes/keyboard_code_conversion_mac.h"
#include "ui/gfx/native_ui_types.h"
#include "ui/views/widget/widget.h"
#include <algorithm>
#include <map>
#include <vector>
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

// How many recorders of shortcuts are open. One takes the keys of the browser's window too, so no held modifier runs its line meanwhile.
int& OpenRecorders() {
  static int count = 0;
  return count;
}

class MacShortcutKeyCapture final : public ShortcutKeyCapture {
 public:
  MacShortcutKeyCapture(const std::vector<views::Widget*>& windows,
      base::RepeatingCallback<void(std::optional<ui::Accelerator>)> callback) {
    ++OpenRecorders();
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
    --OpenRecorders();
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
  // A sequence's first key that is the input method's (a dead key) is as if the file did not name it: nothing here takes it from the text field.
  // Unless a saved choice has the key: then the file's sequences do not (SequenceFeed).
  if (!ResolveShortcut(keys, accelerator, std::nullopt).customized && StartsASequence(file, accelerator) && KeyGoesToInputMethod(event, MacInputMethodIsOn())) return {false, fallback};
  auto resolved = ResolveBoundShortcut(keys, file, accelerator, fallback, ModPanelKeyAbsentFor(browser));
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
// ---- Sequences of keys and held modifiers (crescent/key_sequences_mac.h, crescent/key_hold_mac.h) ----
namespace {
BrowserWindowInterface* BrowserOf(NSWindow* window) {
  auto* collection = g_browser_process && g_browser_process->GetFeatures() ? GlobalBrowserCollection::GetInstance() : nullptr;
  return collection ? collection->FindBrowserWithWindow(gfx::NativeWindow(window)) : nullptr;
}
// Whether the file's keys run in this window now: an ordinary browser window.
bool RunsFileKeys(NSWindow* window) {
  if (plan_end::Blocked()) return false;
  auto* browser = BrowserOf(window);
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) return false;
  // A page that records shortcuts (chrome://extensions/shortcuts) has the keys to itself.
  auto* widget = views::Widget::GetWidgetForNativeWindow(gfx::NativeWindow(window));
  return !widget || !widget->GetFocusManager() || !widget->GetFocusManager()->shortcut_handling_suspended();
}

class BrowserSequenceDelegate final : public KeySequenceMonitor::Delegate {
 public:
  bool Handles(NSWindow* window) override { return RunsFileKeys(window); }
  base::RepeatingCallback<bool(const std::string&)> AbsentIn(NSWindow* window) override {
    auto* browser = BrowserOf(window);
    return browser ? ModPanelKeyAbsentFor(browser) : base::RepeatingCallback<bool(const std::string&)>();
  }
  void Run(NSWindow* window, int command) override {
    if (auto* browser = BrowserOf(window)) RunTriggerCommand(browser, command);
  }
  void ShowNotice(NSWindow* window, const std::u16string& text) override {
    if (auto* browser = BrowserOf(window)) ShowTextNotice(browser, text);
  }
  void HideNotice(NSWindow* window) override {
    auto* browser = BrowserOf(window);
    if (auto* toasts = browser ? ToastController::From(browser) : nullptr) toasts->CloseCrescentToast(ToastId::kCrescentCapture);
  }
  bool IsFullScreen(NSWindow* window) override {
    auto* browser = BrowserOf(window);
    return browser && browser->GetWindow()->IsFullscreen();
  }
  bool InputMethodIsOn() override { return MacInputMethodIsOn(); }
};

KeySequenceMonitor& Sequences() {
  static base::NoDestructor<BrowserSequenceDelegate> delegate;
  static base::NoDestructor<KeySequenceMonitor> monitor(delegate.get());
  return *monitor;
}

// Whether a page of the window shows its question for a permission. The bubble opens without the keyboard, which stays with the window. A quiet icon is none.
bool PermissionQuestionShows(BrowserWindowInterface* browser) {
  TabStripModel* model = browser->GetTabStripModel();
  tabs::TabInterface* active = model->GetActiveTab();
  if (!active) return false;
  std::vector<tabs::TabInterface*> shown = {active};
  if (const auto split = active->GetSplit()) shown = model->GetSplitData(*split)->ListTabs();
  return std::ranges::any_of(shown, [](tabs::TabInterface* tab) {
    const auto* requests = permissions::PermissionRequestManager::FromWebContents(tab->GetContents());
    return requests && requests->GetPromptBubbleViewBoundsInScreen();
  });
}

class BrowserHoldDelegate final : public KeyHoldMonitor::Delegate {
 public:
  // Asked as the modifier goes down and again at the end of the time.
  NSWindow* Window() override {
    // A child window (the command bar, a dialog of a page, a bubble) that has the keyboard is no browser window. A sheet, an app-modal dialog and Chromium's own
    // menus leave it with the browser's.
    NSWindow* window = NSApp.active ? NSApp.keyWindow : nil;
    if (!window || window.attachedSheet || NSApp.modalWindow || views::MenuController::GetActiveInstance() || OpenRecorders() > 0 || Sequences().waiting()) return nil;
    if (!RunsFileKeys(window)) return nil;
    // These are in the browser's own window, or leave the keyboard with it.
    auto* browser = BrowserOf(window);
    return PeekShows(browser) || PermissionQuestionShows(browser) || IsRenamingInWindow(browser) ? nil : window;
  }
  base::RepeatingCallback<bool(const std::string&)> AbsentIn(NSWindow* window) override {
    auto* browser = BrowserOf(window);
    return browser ? ModPanelKeyAbsentFor(browser) : base::RepeatingCallback<bool(const std::string&)>();
  }
  void Run(NSWindow* window, int command) override {
    // From the timer, outside any event.
    if (auto* browser = BrowserOf(window)) RunTriggerCommandNow(browser, command);
  }
  config::KeyHoldNow Keyboard() override { return KeyboardNow(); }
  uint8_t Modifiers() override { return HoldModifiersOf(NSEvent.modifierFlags); }
};

KeyHoldMonitor& Holds() {
  static base::NoDestructor<BrowserHoldDelegate> delegate;
  static base::NoDestructor<KeyHoldMonitor> monitor(delegate.get());
  return *monitor;
}
}  // namespace

void StartKeySequences() {
  struct Held {
    std::unique_ptr<SequenceFeed> feed;
    base::CallbackListSubscription terminating;
  };
  static base::NoDestructor<Held> held;
  if (held->terminating) return;
  held->terminating = browser_shutdown::AddAppTerminatingCallback(base::BindOnce([] {
    held->feed.reset();
    Sequences().Shutdown();
    Holds().Shutdown();
  }));
  held->feed = std::make_unique<SequenceFeed>(g_browser_process->local_state(),
                                              base::BindRepeating([](const FileKeymap& keymap) {
                                                Sequences().SetKeymap(keymap);
                                                Holds().SetHolds(keymap);
                                              }));
}

bool StartKeySequence(NSEvent* event) { return Sequences().Start(event); }

bool HandleSequenceKey(BrowserWindowInterface* browser, const input::NativeWebKeyboardEvent& event) {
  const auto type = event.GetType();
  const bool press = type == blink::WebInputEvent::Type::kRawKeyDown || type == blink::WebInputEvent::Type::kKeyDown;
  if (!browser || !browser->GetWindow() || (!press && type != blink::WebInputEvent::Type::kKeyUp)) return false;
  // A person's key has an AppKit event of a window. One the DevTools protocol made has none, or one of no window.
  NSEvent* native = event.os_event.Get();
  if (native.window) return press && Sequences().Start(native);
  return Sequences().HandleSynthesized(browser->GetWindow()->GetNativeWindow().GetNativeNSWindow(), ui::GetAcceleratorFromNativeWebKeyboardEvent(event),
                                       event.GetModifiers() & blink::WebInputEvent::kIsAutoRepeat, !press);
}

void EndKeySequence() { Sequences().End(); }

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
  // The sound is a system sound made once from the same Pop file: NSSound's first play opened the audio output on the main thread, 309 ms,
  // and each press after it ran 20 ms in the browser before the first frame; AudioServicesPlaySystemSound returns in 0.1 ms and plays on
  // its own thread. (It plays at the Sound settings' alert volume, NSSound's played at the output volume.)
  if (sound) {
    static const SystemSoundID pop = [] {
      SystemSoundID id = 0;
      NSURL* url = [NSURL fileURLWithPath:@"/System/Library/Sounds/Pop.aiff"];
      return AudioServicesCreateSystemSoundID((__bridge CFURLRef)url, &id) == noErr ? id : 0;
    }();
    if (pop) AudioServicesPlaySystemSound(pop);
  }
  if (haptic) [[NSHapticFeedbackManager defaultPerformer]
      performFeedbackPattern:NSHapticFeedbackPatternAlignment
             performanceTime:NSHapticFeedbackPerformanceTimeNow];
}
}
