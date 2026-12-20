// Copyright 2026 Crescent Authors. MIT License.
// Sequences of keys in use ("Mod+G A"): which stroke starts a wait, which one completes it and what can follow. A state machine only: the caller turns key
// events into chords, gives the time with each, draws the notice and runs the binding. keybindings_map.h decides which sequences are in use.
//
//   Idle       a stroke that starts a sequence waits (kWaiting); any other is none of this (kNone): it goes on as it would without the tracker.
//   Waiting    for kKeySequenceTimeoutMs after the last stroke (a time before it ends the wait too). A stroke that completes a sequence runs it (kRun); one that goes on towards a sequence waits
//              again; Escape, or a stroke that completes nothing, ends the wait (kCancelled). The caller keeps every stroke it was answered kWaiting, kRun or
//              kCancelled for: the page never sees it.
//
// The caller calls Reset when the wait no longer makes sense (the window or the focus changed), and feeds no auto-repeat of a held key and no modifier pressed
// alone.
//
// C++20, standard library only, no exceptions, no file I/O, no clock and no thread.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "native/core/config/keybindings_map.h"

namespace crescent::config {

// How long the next stroke may take. A stroke this long after the one before is too late.
inline constexpr int64_t kKeySequenceTimeoutMs = 1500;

enum class KeySequenceResult { kNone, kWaiting, kRun, kCancelled };

struct KeySequenceStep {
  KeySequenceResult result = KeySequenceResult::kNone;
  std::optional<KeyBinding> binding;  // kRun: the sequence that was completed
};

// One stroke that can come next, for the notice ("A Previous Space   S Next Space").
struct KeyContinuation {
  KeyChord stroke;
  std::optional<KeyBinding> binding;  // the sequence it completes; none when more strokes follow it
};

class KeySequenceTracker {
 public:
  KeySequenceTracker();
  KeySequenceTracker(const KeySequenceTracker&) = delete;
  KeySequenceTracker& operator=(const KeySequenceTracker&) = delete;
  ~KeySequenceTracker();

  // Takes the sequences of KeybindingsResolved::triggers (the other triggers are passed over) and ends any wait.
  void SetBindings(std::span<const KeyBinding> bindings);

  // A key that was pressed. `now_ms` is the caller's monotonic time.
  KeySequenceStep Feed(const KeyChord& stroke, int64_t now_ms);
  // Ends a wait whose time is up, or whose time has gone backwards, and says whether it did: for the caller's timer, which takes the notice down.
  bool Expire(int64_t now_ms);
  void Reset();

  bool waiting() const { return !pressed_.empty(); }
  // How long the wait has left at `now_ms`, for the caller's timer; none when not waiting.
  std::optional<int64_t> remaining_ms(int64_t now_ms) const;
  // The strokes so far, for the notice ("Mod+G:").
  const std::vector<KeyChord>& pressed() const { return pressed_; }
  // What can follow them, in the order the lines are written; empty when not waiting.
  std::vector<KeyContinuation> Continuations() const;

 private:
  std::vector<KeyBinding> sequences_;
  std::vector<KeyChord> pressed_;
  int64_t last_ms_ = 0;  // when the last stroke of the wait came
};

}  // namespace crescent::config
