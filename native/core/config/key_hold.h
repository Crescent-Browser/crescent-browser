// Copyright 2026 Crescent Authors. MIT License.
// One modifier held alone ("hold:Alt"): when its line runs. A state machine only: the caller turns the system's events into calls, asks the system what is down, gives
// the time with each call and runs the line. keybindings_map.h reads the lines.
//
//   Up       no modifier is down, as far as is known. One modifier with a line going down starts a wait, if the system says the same and nothing else is going on.
//   Waiting  for kKeyHoldMs. Whatever else happens ends it: another modifier, a second key of the same one, any other input (Interrupt).
//   Spent    a line ran, or a wait ended, or a modifier went down when no wait could start. Nothing starts again until every modifier is up. The caller asks the
//            system for that too while spent() (Reset), as a loop of the system's or of the browser's own may swallow the release.
//
// It runs a line only on the system's word at the end of the time (KeyHoldNow), never on what it remembers: a release that nobody saw runs nothing, and nor does a key
// that went somewhere else. It takes no event away and keeps nothing about a key but which modifiers are down.
//
// C++20, standard library only, no exceptions, no file I/O, no clock and no thread.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace crescent::config {

// How long the modifier is held.
inline constexpr int64_t kKeyHoldMs = 400;
// An answer this much later than that comes too late: the browser was busy or the computer slept, and what happened meanwhile is not known.
inline constexpr int64_t kKeyHoldLateMs = 400;

// The flag (kKeyAlt, ...) of a name after "hold:"; none for any other name.
std::optional<uint8_t> HoldModifierFlag(std::string_view name);

// What the system says at one moment.
struct KeyHoldNow {
  uint8_t modifiers = 0;  // every modifier that is down (kKeyCtrl, kKeyAlt, kKeyShift, kKeyMeta, kKeyFn). Caps Lock is none
  bool blocked = false;   // a hold means nothing now: another key or a mouse button is down, or this is no window or no moment for it
  uint64_t input = 0;     // any number that changes with each key pressed, click and scroll, wherever it went
};

class KeyHoldTracker {
 public:
  // The modifiers that have a line. Ends a wait.
  void SetModifiers(uint8_t with_line);

  // A modifier went down or up, and `down` are all that are down after it, as the event says. Whether a wait goes on. The event may have waited in a queue: the
  // time counts from when the key went down (`pressed_ms`, of the same clock), and a press that is as old as the whole time, or from the future, starts nothing.
  bool Modifiers(uint8_t down, const KeyHoldNow& now, int64_t pressed_ms, int64_t now_ms);
  // Any other input, or anything that makes the wait pointless.
  void Interrupt();
  // Events may have been missed (another app or window had the keyboard, a menu was open): `down` is what the system says is down now.
  void Reset(uint8_t down);
  // For the caller's timer: the modifier whose line runs now, once for each wait. None while there is time left, and when the wait ended with nothing.
  std::optional<uint8_t> Expire(const KeyHoldNow& now, int64_t now_ms);

  bool waiting() const { return state_ == State::kWaiting; }
  // Whether a modifier is down, as far as is known, and nothing starts until all are up.
  bool spent() const { return state_ == State::kSpent; }
  // How long the wait has left, for the caller's timer; none when not waiting.
  std::optional<int64_t> remaining_ms(int64_t now_ms) const;

 private:
  enum class State { kUp, kWaiting, kSpent };

  State state_ = State::kUp;
  uint8_t with_line_ = 0;
  // Of the wait.
  uint8_t modifier_ = 0;
  uint64_t input_ = 0;
  int64_t since_ms_ = 0;
};

}  // namespace crescent::config
