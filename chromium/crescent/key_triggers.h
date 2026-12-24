// Copyright 2026 Crescent Authors. MIT License.
// What the lines of keybindings.toml that are not one key do in the browser: sequences ("Mod+G A"), the mouse's side buttons and three-finger swipes (a modifier
// held alone is in key_hold_mac.h). No window and no event source: the adapters (key_sequences_mac.h, key_trigger_hooks.h) turn what happens into calls here. Nothing is logged or stored.
#ifndef CRESCENT_KEY_TRIGGERS_H_
#define CRESCENT_KEY_TRIGGERS_H_

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "components/prefs/pref_change_registrar.h"
#include "crescent/settings_shortcuts.h"
#include <native/core/config/key_sequence.h>
#include "ui/events/gesture_event_details.h"

namespace crescent {

// One key press as the sequences see it.
struct SequenceStroke {
  SequenceStroke();
  SequenceStroke(const SequenceStroke&);
  ~SequenceStroke();
  std::optional<config::KeyChord> chord;    // none: a key the file has no name for
  std::optional<config::KeyChord> with_fn;  // the same with Fn, when Fn is held on a key it says something about
  int key_code = 0;                         // which physical key it is, to know its repeats
  bool repeat = false;
  bool composing = false;    // an input method holds the keyboard, or this key is its: a dead key or one that would start composing
  bool command = false;      // Command or Control is held
  bool fullscreen = false;   // the window is full screen
  bool synthesized = false;  // made by the DevTools protocol, with no system event
  uintptr_t window = 0;
  int64_t now_ms = 0;  // any monotonic clock
};

enum class SequenceVerdict {
  kPass,     // none of this: the key goes on as it would with no sequences
  kSwallow,  // taken: nothing gets it
  kWaiting,  // taken: the wait goes on (Notice)
  kRun,      // taken: run `command`
};

struct SequenceResult {
  SequenceVerdict verdict = SequenceVerdict::kPass;
  std::optional<int> command;  // kRun
  bool ended = false;          // a wait is over: its notice goes
};

// The one wait of the browser. A key is taken only when it starts a sequence that runs in its window, or is a next step of the one waiting; every other key
// passes without a change. A wait ends with a key that is no next step: with Command or Control it passes, and is handled as usual; a plain key, or one with Shift
// or Option, is taken, and so is Escape, but in full screen it passes, to leave it too. An input method's key, another window, Cancel and time end it and take
// nothing.
class KeySequenceSession {
 public:
  KeySequenceSession();
  KeySequenceSession(const KeySequenceSession&) = delete;
  KeySequenceSession& operator=(const KeySequenceSession&) = delete;
  ~KeySequenceSession();

  // Takes the sequences of the keymap, and ends any wait: the file was read again. Whether there was one.
  bool SetKeymap(const FileKeymap& keymap);
  bool has_sequences() const { return !sequences_.empty(); }
  // `absent` says of a target that it is not there in the stroke's window (ModPanelKeyAbsentFor); it may be null.
  SequenceResult Key(const SequenceStroke& stroke, const base::RepeatingCallback<bool(const std::string&)>& absent);
  bool Cancel();  // ends a wait; whether there was one
  bool Expire(int64_t now_ms);
  bool waiting() const { return tracker_.waiting(); }
  uintptr_t window() const { return window_; }
  std::optional<int64_t> remaining_ms(int64_t now_ms) const { return tracker_.remaining_ms(now_ms); }
  // What is shown while it waits: "⌘G:  A Previous Space   S Next Space". Empty when not waiting.
  std::u16string Notice() const;

 private:
  bool Present(const FileTrigger& sequence, const base::RepeatingCallback<bool(const std::string&)>& absent) const;

  std::vector<FileTrigger> sequences_;
  config::KeySequenceTracker tracker_;
  std::optional<int> taken_key_;  // the last key taken, whose repeats are taken too
  uintptr_t window_ = 0;
  bool synthesized_ = false;
};

// The keymap as a handler of sequences gets it: without the sequences whose first key a choice saved in Settings has. The choice wins over every line of that key,
// and a handler sees the key before the choice is looked up. (A saved choice is always a key, so no side button or swipe is ever left out.)
FileKeymap KeymapForSequences(FileKeymap keymap, const std::vector<ShortcutOverride>& choices);
// Gives `take` that keymap at once, and again each time the file is read or the saved choices change.
class SequenceFeed {
 public:
  // `local_state` may be null, and otherwise outlives this.
  SequenceFeed(PrefService* local_state, base::RepeatingCallback<void(const FileKeymap&)> take);
  SequenceFeed(const SequenceFeed&) = delete;
  SequenceFeed& operator=(const SequenceFeed&) = delete;
  ~SequenceFeed();

 private:
  void Give();

  const raw_ptr<PrefService> local_state_;
  const base::RepeatingCallback<void(const FileKeymap&)> take_;
  base::CallbackListSubscription changed_, read_again_;
  PrefChangeRegistrar choices_;
};

// What a side button ("4", "5") or swipe ("swipe3_left") does in place of its own meaning; none when no line says anything about it, so it does what it did.
struct DeviceAction {
  DeviceAction();
  explicit DeviceAction(std::optional<int> run, std::string target = std::string());
  DeviceAction(const DeviceAction&);
  DeviceAction& operator=(const DeviceAction&);
  ~DeviceAction();
  bool operator==(const DeviceAction&) const = default;
  std::optional<int> command;  // none: it does nothing
  std::string id;              // of the line: reading the file again may give the number to another entry
};
std::optional<DeviceAction> BoundDevice(const FileKeymap& keymap, config::KeyTriggerKind kind, std::string_view device,
                                        const base::RepeatingCallback<bool(const std::string&)>& absent);
// A press of a side button that a line took, until its release: the release is taken only for that press, on the same page, and runs what the press would have
// run only when the line still says so. `button` is 4 or 5; `page` is any number that changes when the page does.
class SideButtons {
 public:
  SideButtons();
  SideButtons(const SideButtons&) = delete;
  SideButtons& operator=(const SideButtons&) = delete;
  ~SideButtons();

  struct Release {
    bool taken = false;
    std::optional<int> run;
  };
  // Whether the press is taken: a line has the button (`bound`).
  bool Down(int button, uint64_t page, const std::optional<DeviceAction>& bound);
  Release Up(int button, uint64_t page, const std::optional<DeviceAction>& bound);

 private:
  struct Held {
    uint64_t page = 0;
    DeviceAction action;
  };
  std::array<std::optional<Held>, 2> held_;
};
// The name of a three-finger swipe on a touchpad as the file writes it; none for any other gesture.
std::optional<std::string_view> SwipeDevice(const ui::GestureEventDetails& details);

}  // namespace crescent

#endif  // CRESCENT_KEY_TRIGGERS_H_
