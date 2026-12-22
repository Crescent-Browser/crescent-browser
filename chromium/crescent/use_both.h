// Copyright 2026 Crescent Authors. MIT License.
// "Use Both" shortcuts for one browser window (see use_both_policy.h).
#pragma once

#include <optional>

#include "base/memory/raw_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "crescent/use_both_policy.h"
#include "ui/base/accelerators/accelerator.h"

class BrowserView;
class BrowserWindowInterface;
namespace input {
struct NativeWebKeyboardEvent;
}

namespace crescent {

// Who gets `command`'s key in `browser` when a website also uses it: the saved
// choice, else Use Both for DefaultsToUseBoth() commands, else Chromium's
// reserved-key rule. App windows and fullscreen keep Chromium's rule.
// Defined in browser_command_controller.cc.
ShortcutPriority EffectiveShortcutPriority(BrowserWindowInterface* browser, int command);

// Whether `browser`'s active tab has docked DevTools open and the focus is not on its page: DevTools forwards its keys to the window, and a key there (Cmd+S in Sources)
// is DevTools', not the browser's. Browser first defaults do not reserve a key then. Defined in use_both.cc.
bool DevToolsFrontEndHasFocus(BrowserWindowInterface* browser);

// The person's own choice for the key `event` that runs `command` (BoundShortcutPriority, crescent/settings_shortcuts.h): none leaves the rules above. An event
// without a key asks about the command and the key being handled, if any (KeyBeingHandled). Defined in settings_services.cc.
std::optional<ShortcutPriority> ChosenShortcutPriority(int command, const input::NativeWebKeyboardEvent& event);

// Who gets the key `pressed` (none: the command has no key to ask about) when it runs `command`: EffectiveShortcutPriority, except that a line of
// keybindings.toml says it for its own key (PriorityWithLine, use_both_policy.h). Without a file it is EffectiveShortcutPriority.
ShortcutPriority KeyShortcutPriority(BrowserWindowInterface* browser, int command, const std::optional<ui::Accelerator>& pressed);

// `pressed`, with the Fn key of `event` (null: the event being handled) where keybindings.toml binds that key with Fn: Chromium's key events carry no Fn.
// Only macOS has anything to add (crescent/mac_fn_key.h). Defined in settings_platform_mac.mm and, elsewhere, settings_services.cc.
ui::Accelerator WithHeldFn(const ui::Accelerator& pressed, const input::NativeWebKeyboardEvent* event);
// macOS asks whether a key is reserved with an empty event (browser_native_widget_mac.mm), so the key is the one AppKit is handing out. None when there is no
// keybindings.toml (nothing then depends on the key), outside a key press, and on other systems, whose events carry their keys. Defined beside WithHeldFn.
std::optional<ui::Accelerator> KeyBeingHandled();

class UseBothController {
 public:
  explicit UseBothController(BrowserView* view);
  UseBothController(const UseBothController&) = delete;
  UseBothController& operator=(const UseBothController&) = delete;
  ~UseBothController();

  // Before the page sees a key bound to `command`. Returns true for a second
  // press of a Use Both command: the caller runs the command and does not
  // forward the key. Keys pressed while the page is not focused are ignored.
  bool BeforePage(int command, const ui::Accelerator& accelerator,
                  base::TimeTicks event_time, bool repeat);

  // The page did not handle the key event stamped `event_time`. Returns true
  // when the caller must drop it: a second press already ran its command.
  bool ReturnedUnhandled(base::TimeTicks event_time);

 private:
  UseBothContext CurrentContext() const;
  void ShowHint();
  void CloseHint();

  const raw_ptr<BrowserView> view_;
  UseBothTracker tracker_;
  base::OneShotTimer hint_timer_;
  ui::Accelerator accelerator_;
};

}  // namespace crescent
