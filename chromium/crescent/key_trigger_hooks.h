// Copyright 2026 Crescent Authors. MIT License.
// What Chromium's window asks about the triggers of keybindings.toml that are not one key (0023-key-triggers.patch). Declarations only, so a patched target needs
// no path to anything else of Crescent's; the definitions are compiled into //chrome/browser/ui/views/frame:browser_view.
#ifndef CRESCENT_KEY_TRIGGER_HOOKS_H_
#define CRESCENT_KEY_TRIGGER_HOOKS_H_

#include "build/build_config.h"

class BrowserWindowInterface;
#if defined(__OBJC__)
@class NSEvent;
#endif

namespace blink {
class WebMouseEvent;
}
namespace content {
class WebContents;
}
namespace input {
struct NativeWebKeyboardEvent;
}
namespace ui {
class GestureEvent;
}

namespace crescent {

// A mouse event over `page` of `browser`, before the page sees it. True for the press of a side button a line of the file has, and for the release of that same
// press on the same page: neither the page nor Chromium's Back and Forward gets them. The command runs at the release. A press of any button also ends a wait for
// the next key of a sequence.
bool HandleBoundMouseEvent(BrowserWindowInterface* browser, content::WebContents* page, const blink::WebMouseEvent& event);
// Runs `command` as a key would, soon: not inside the event that asked for it. Nothing happens if the window goes first.
// Nor if the number has another entry of the file behind it by then (KeybindingTargetId).
void RunTriggerCommand(BrowserWindowInterface* browser, int command);
// The same at once, for a caller that is not inside an event.
void RunTriggerCommandNow(BrowserWindowInterface* browser, int command);
// A swipe on `browser`'s window. True when a line of the file has it, and Back or Forward does not happen.
bool HandleBoundSwipe(BrowserWindowInterface* browser, const ui::GestureEvent& event);

#if BUILDFLAG(IS_MAC)
#if defined(__OBJC__)
// A key press where chrome_command_dispatcher_delegate.mm looks up the browser's keys. True when it starts a sequence: nothing else gets it.
bool StartKeySequence(NSEvent* event);
#endif
// A key of a page, before the page sees it: one a script sent through the DevTools protocol never went through AppKit, and a press AppKit did not offer as a key
// equivalent can still start a sequence here. True when a sequence takes it.
bool HandleSequenceKey(BrowserWindowInterface* browser, const input::NativeWebKeyboardEvent& event);
// A click in a page, however it was made.
void EndKeySequence();
#endif

}  // namespace crescent

#endif  // CRESCENT_KEY_TRIGGER_HOOKS_H_
