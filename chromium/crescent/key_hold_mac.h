// Copyright 2026 Crescent Authors. MIT License.
// One modifier held alone on macOS ("hold:Alt" in keybindings.toml). native/core/config/key_hold.h decides; this hands it the system's events and asks the system what
// is down. While the file has such a line, one local event monitor sees modifiers go down and up. Another sees keys, clicks and gestures, and only while a wait
// goes on (0.4 s). Both hand every event on as it is, so the page and the browser get what they always got. No key is kept: only which modifiers are down, the
// modifier's own press during the wait, and how often a key, button or scroll was used, which the system counts itself. Kept apart from Chromium's browser so that
// key_hold_smoke runs it with real NSEvents.
#ifndef CRESCENT_KEY_HOLD_MAC_H_
#define CRESCENT_KEY_HOLD_MAC_H_

#import <Cocoa/Cocoa.h>

#include <cstdint>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "crescent/settings_shortcuts.h"
#include <native/core/config/key_hold.h>

namespace crescent {

class KeyHoldMonitor {
 public:
  class Delegate {
   public:
    virtual ~Delegate() = default;
    // The window a held modifier is for now: an ordinary browser window that has the keyboard, with no sheet, dialog, menu, Peek, question for a
    // permission or recorder of shortcuts, and no sequence waiting. Nil when there is none. Asked at the start and at the end of the time.
    virtual NSWindow* Window() = 0;
    virtual base::RepeatingCallback<bool(const std::string&)> AbsentIn(NSWindow* window) = 0;
    virtual void Run(NSWindow* window, int command) = 0;
    virtual config::KeyHoldNow Keyboard() = 0;  // KeyboardNow
    // Only which modifiers are down, for the moments that need no more: it asks the system much less.
    virtual uint8_t Modifiers() = 0;
    virtual base::TimeTicks Now();
  };

  // `delegate` outlives the monitor.
  explicit KeyHoldMonitor(Delegate* delegate);
  KeyHoldMonitor(const KeyHoldMonitor&) = delete;
  KeyHoldMonitor& operator=(const KeyHoldMonitor&) = delete;
  ~KeyHoldMonitor();

  // The file's keys, also when it was read again with nothing changed: a wait ends.
  void SetHolds(const FileKeymap& keymap);
  // Whether the system hands this monitor any event, and whether it hands it more than the modifiers.
  bool installed() const { return modifiers_monitor_ != nil; }
  bool watches_input() const { return input_monitor_ != nil; }
  bool waiting() const { return tracker_.waiting(); }
  // For the smoke: whether it observes the application, and whether it asks the system now and then if all modifiers are up.
  bool observes() const { return observers_ != nil || workspace_observers_ != nil; }
  bool asks_for_release() const { return release_timer_.IsRunning(); }
  // An event of the application. It always goes on as it is.
  void Handle(NSEvent* event);
  // The browser is quitting: no wait, monitor or observer stays.
  void Shutdown();

 private:
  // The line for a modifier; null when it has none, and for more than one modifier.
  const FileTrigger* LineOf(uint8_t modifier) const;
  // The same if it runs in `window`.
  const FileTrigger* LineFor(uint8_t modifier, NSWindow* window) const;
  // What the system says, with `blocked` also where the window or the moment is not one for a hold of the key that `press` is, at the start and at the end.
  config::KeyHoldNow Look(NSEvent* press, NSWindow* window) const;
  // Events may have gone elsewhere: a wait ends, and what is down is asked again.
  void Again();
  // A wait ended or its line ran, and the modifier is still down or its release was swallowed: the loop of "Hold ⌘Q to Quit" throws events away. Asked a few times
  // only. After that the next event of the modifiers, or the next change of window or app, puts it right. Only the system's word that all are up counts.
  void AskForRelease();
  // Since the press that a wait is for, by its event's own time.
  int64_t SincePressMs() const;
  void OnTimer();
  void StartTimer();
  // Watches keys, clicks and gestures while a wait goes on, and only then. Asks for the release after it.
  void Update();
  void Install();
  void Uninstall();

  const raw_ptr<Delegate> delegate_;
  config::KeyHoldTracker tracker_;
  std::vector<FileTrigger> holds_;
  base::OneShotTimer timer_;
  base::RepeatingTimer release_timer_;
  int questions_left_ = 0;       // of AskForRelease
  base::TimeTicks pressed_at_;   // of the wait
  NSWindow* __weak window_ = nil;  // of the wait
  NSEvent* __strong press_ = nil;  // the modifier's press that started it: a page's Keyboard Lock is asked about it again at the end
  bool menu_open_ = false;
  id __strong modifiers_monitor_ = nil;
  id __strong input_monitor_ = nil;
  NSMutableArray* __strong observers_ = nil;            // of the application's notifications
  NSMutableArray* __strong workspace_observers_ = nil;  // of the workspace's
  base::WeakPtrFactory<KeyHoldMonitor> weak_{this};
};

// What ends a wait: every kind of event but a modifier's that a person makes.
NSEventMask HoldInputMask();
// The modifiers of an event or of the system, as the file's flags. Caps Lock is none of them, and nor is which of two keys it is.
uint8_t HoldModifiersOf(NSEventModifierFlags flags);
// What the keyboard and the mouse say now. Blocked: another key or a mouse button is down, Sticky Keys is on (a tap then looks held), or some app has secure input
// on, as a password field does (the system may then not say what is down).
config::KeyHoldNow KeyboardNow();

}  // namespace crescent

#endif  // CRESCENT_KEY_HOLD_MAC_H_
