// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/key_hold.h"

#include <bit>

#include "native/core/config/keybindings_map.h"

namespace crescent::config {

std::optional<uint8_t> HoldModifierFlag(std::string_view name) {
  if (name == "Alt") return kKeyAlt;
  if (name == "Ctrl") return kKeyCtrl;
  if (name == "Shift") return kKeyShift;
  if (name == "Cmd") return kKeyMeta;
  if (name == "Fn") return kKeyFn;
  return std::nullopt;
}

void KeyHoldTracker::SetModifiers(uint8_t with_line) {
  with_line_ = with_line;
  Interrupt();
}

bool KeyHoldTracker::Modifiers(uint8_t down, const KeyHoldNow& now, int64_t pressed_ms, int64_t now_ms) {
  if (down == 0) {
    state_ = State::kUp;
    return false;
  }
  // Unsigned: a press from the future is as far off as can be.
  const bool in_time = static_cast<uint64_t>(now_ms) - static_cast<uint64_t>(pressed_ms) < static_cast<uint64_t>(kKeyHoldMs);
  const bool starts = in_time && state_ == State::kUp && std::has_single_bit(down) && (down & with_line_) != 0 && now.modifiers == down && !now.blocked;
  state_ = starts ? State::kWaiting : State::kSpent;
  if (starts) {
    modifier_ = down;
    input_ = now.input;
    since_ms_ = pressed_ms;
  }
  return starts;
}

void KeyHoldTracker::Interrupt() {
  if (state_ == State::kWaiting) state_ = State::kSpent;
}

void KeyHoldTracker::Reset(uint8_t down) { state_ = down == 0 ? State::kUp : State::kSpent; }

std::optional<uint8_t> KeyHoldTracker::Expire(const KeyHoldNow& now, int64_t now_ms) {
  if (!waiting() || remaining_ms(now_ms) != 0) return std::nullopt;
  // A clock that went back says nothing about how long the key was held. Unsigned, as the two times may be further apart than int64 holds.
  const bool in_time = now_ms >= since_ms_ && static_cast<uint64_t>(now_ms) - static_cast<uint64_t>(since_ms_) < static_cast<uint64_t>(kKeyHoldMs + kKeyHoldLateMs);
  const bool runs = in_time && now.modifiers == modifier_ && !now.blocked && now.input == input_;
  Reset(now.modifiers);
  return runs ? std::optional<uint8_t>(modifier_) : std::nullopt;
}

std::optional<int64_t> KeyHoldTracker::remaining_ms(int64_t now_ms) const {
  if (!waiting()) return std::nullopt;
  if (now_ms < since_ms_) return 0;
  const uint64_t passed = static_cast<uint64_t>(now_ms) - static_cast<uint64_t>(since_ms_);
  const uint64_t whole = static_cast<uint64_t>(kKeyHoldMs);
  return passed >= whole ? 0 : static_cast<int64_t>(whole - passed);
}

}  // namespace crescent::config
