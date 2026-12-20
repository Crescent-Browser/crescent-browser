// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/key_sequence.h"

#include <algorithm>

namespace crescent::config {
namespace {

// Whether the sequence begins with these strokes (and may be just these).
bool BeginsWith(const KeyBinding& sequence, const std::vector<KeyChord>& strokes) {
  const std::vector<KeyChord>& own = sequence.trigger.strokes;
  return strokes.size() <= own.size() && std::equal(strokes.begin(), strokes.end(), own.begin());
}

}  // namespace

KeySequenceTracker::KeySequenceTracker() = default;
KeySequenceTracker::~KeySequenceTracker() = default;

void KeySequenceTracker::SetBindings(std::span<const KeyBinding> bindings) {
  Reset();
  sequences_.clear();
  for (const KeyBinding& binding : bindings) {
    if (binding.trigger.kind == KeyTriggerKind::kSequence) sequences_.push_back(binding);
  }
}

KeySequenceStep KeySequenceTracker::Feed(const KeyChord& stroke, int64_t now_ms) {
  Expire(now_ms);
  if (waiting() && stroke.key == "Escape") {
    Reset();
    return {KeySequenceResult::kCancelled, std::nullopt};
  }
  std::vector<KeyChord> next = pressed_;
  next.push_back(stroke);
  // A whole sequence runs at once, also where a longer one starts the same way.
  for (const KeyBinding& sequence : sequences_) {
    if (sequence.trigger.strokes == next) {
      Reset();
      return {KeySequenceResult::kRun, sequence};
    }
  }
  for (const KeyBinding& sequence : sequences_) {
    if (BeginsWith(sequence, next)) {
      pressed_ = std::move(next);
      last_ms_ = now_ms;
      return {KeySequenceResult::kWaiting, std::nullopt};
    }
  }
  if (!waiting()) return {KeySequenceResult::kNone, std::nullopt};
  Reset();
  return {KeySequenceResult::kCancelled, std::nullopt};
}

bool KeySequenceTracker::Expire(int64_t now_ms) {
  if (!waiting() || remaining_ms(now_ms) != 0) return false;
  Reset();
  return true;
}

void KeySequenceTracker::Reset() {
  pressed_.clear();
  last_ms_ = 0;
}

std::optional<int64_t> KeySequenceTracker::remaining_ms(int64_t now_ms) const {
  if (!waiting()) return std::nullopt;
  // The time between the two, never a time added to one: the clock may be anywhere in its range. Unsigned, as the two may be further apart than int64 holds.
  if (now_ms < last_ms_) return 0;
  const uint64_t passed = static_cast<uint64_t>(now_ms) - static_cast<uint64_t>(last_ms_);
  const uint64_t timeout = static_cast<uint64_t>(kKeySequenceTimeoutMs);
  return passed >= timeout ? 0 : static_cast<int64_t>(timeout - passed);
}

std::vector<KeyContinuation> KeySequenceTracker::Continuations() const {
  std::vector<KeyContinuation> out;
  if (!waiting()) return out;
  for (const KeyBinding& sequence : sequences_) {
    if (!BeginsWith(sequence, pressed_) || sequence.trigger.strokes.size() == pressed_.size()) continue;
    const KeyChord& stroke = sequence.trigger.strokes[pressed_.size()];
    const bool whole = sequence.trigger.strokes.size() == pressed_.size() + 1;
    auto listed = std::ranges::find_if(out, [&](const KeyContinuation& each) { return each.stroke == stroke; });
    if (listed == out.end()) {
      out.push_back({stroke, std::nullopt});
      listed = out.end() - 1;
    }
    // As Feed: the whole sequence is what the stroke does.
    if (whole && !listed->binding) listed->binding = sequence;
  }
  return out;
}

}  // namespace crescent::config
