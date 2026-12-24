// Copyright 2026 Crescent Authors. MIT License.
// Sequences of keys on macOS. The first key is looked up where the browser looks up its single keys (Start), after Keyboard Lock and an extension's shortcut.
// Only then, for the wait and until the keys it took are up again, a local event monitor hands each key to KeySequenceSession (key_triggers.h): a key the
// session does not take goes on unchanged. A click, a menu, a sheet, a window closing or losing the keyboard, the app going to the back, the file read again
// and time end a wait. Kept apart from Chromium's browser so that key_sequences_smoke runs it with real NSEvents.
#ifndef CRESCENT_KEY_SEQUENCES_MAC_H_
#define CRESCENT_KEY_SEQUENCES_MAC_H_

#import <Cocoa/Cocoa.h>

#include <optional>
#include <set>
#include <string>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "crescent/key_triggers.h"
#include "ui/base/accelerators/accelerator.h"

namespace crescent {

class KeySequenceMonitor {
 public:
  class Delegate {
   public:
    virtual ~Delegate() = default;
    // Whether keys of this window run shortcuts of the file now: an ordinary browser window.
    virtual bool Handles(NSWindow* window) = 0;
    virtual base::RepeatingCallback<bool(const std::string&)> AbsentIn(NSWindow* window) = 0;
    virtual void Run(NSWindow* window, int command) = 0;
    virtual void ShowNotice(NSWindow* window, const std::u16string& text) = 0;
    virtual void HideNotice(NSWindow* window) = 0;
    virtual bool IsFullScreen(NSWindow* window) = 0;
    virtual bool InputMethodIsOn() = 0;  // the keyboard's input source composes (MacInputMethodIsOn)
  };

  // `delegate` outlives the monitor.
  explicit KeySequenceMonitor(Delegate* delegate);
  KeySequenceMonitor(const KeySequenceMonitor&) = delete;
  KeySequenceMonitor& operator=(const KeySequenceMonitor&) = delete;
  ~KeySequenceMonitor();

  // The file's keys, also when it was read again with nothing changed: any wait ends.
  void SetKeymap(const FileKeymap& keymap);
  // Whether the system hands this monitor any event.
  bool installed() const { return monitor_ != nil; }
  bool observes() const { return observers_ != nil; }  // for the smoke
  bool waiting() const { return session_.waiting(); }
  // A key press where the browser looks up its keys. True when it is taken: it started a sequence, or is a repeat of a key that would.
  bool Start(NSEvent* event);
  // What the monitor does with an event: the event to go on with, or nil when it is taken.
  NSEvent* Handle(NSEvent* event);
  // A key that never went through AppKit (the DevTools protocol), sent to a page of `window`. True when it is taken, its release too.
  bool HandleSynthesized(NSWindow* window, const ui::Accelerator& key, bool repeat, bool release);
  // A click: the wait is over.
  void End();
  // The browser is quitting: no wait, monitor or observer stays.
  void Shutdown();

 private:
  SequenceStroke StrokeOf(NSWindow* window, NSEvent* event);
  bool Apply(NSWindow* window, const SequenceStroke& stroke);
  void Ended();
  void OnTimer();
  // Puts the monitor in while there is a wait or a key it took is still down, and takes it out otherwise. AppKit may give none: then no wait begins.
  void Update();
  void Install();
  void Uninstall();

  const raw_ptr<Delegate> delegate_;
  KeySequenceSession session_;
  base::OneShotTimer timer_;
  std::set<unsigned short> taken_;  // key codes of the keys taken that have not come up
  std::set<int> synthesized_taken_;
  NSWindow* __weak notice_window_ = nil;
  bool no_monitor_ = false;  // AppKit gave none for the last first key, which went on, and so do its repeats
  id __strong monitor_ = nil;
  NSMutableArray* __strong observers_ = nil;
  base::WeakPtrFactory<KeySequenceMonitor> weak_{this};
};

// The chord an event is, as the file writes it, without Fn; none for a key the file has no name for.
std::optional<config::KeyChord> ChordOfKeyEvent(NSEvent* event);
// Whether a key press is the input method's: one is composing, or, where the focus takes text, the key is a dead key or (with an input method on) types a
// character. Never a key with Command or Control, unless something is being composed.
bool KeyGoesToInputMethod(NSEvent* event, bool input_method_on);
// Whether an input method composes text in the window's focus, and whether the page there holds the key of `event` with Keyboard Lock.
bool TextIsBeingComposed(NSWindow* window);
bool PageHoldsKey(NSWindow* window, NSEvent* event);
// Whether the keyboard's input source is an input method, not a plain layout.
bool MacInputMethodIsOn();

}  // namespace crescent

#endif  // CRESCENT_KEY_SEQUENCES_MAC_H_
