// Copyright 2026 Crescent Authors. MIT License.
// Tests for the key sequence state machine (key_sequence.h), one stroke at a time with the time given: the wait and its exact end, three strokes, sequences that
// start the same way, a sequence that is also the start of another, Escape and keys that complete nothing, and reset.
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/key_sequence.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

KeyChord Stroke(std::string_view text) {
  // A later stroke may be a plain key, so the strokes are read as the second of a sequence.
  const ParsedTrigger parsed = ParseKeyTrigger("Mod+G " + std::string(text), Os::kMac);
  Check(parsed.trigger.has_value(), "the test's own stroke parses: " + std::string(text) + " " + parsed.problem);
  return parsed.trigger ? parsed.trigger->strokes.back() : KeyChord{};
}

// "none", "waiting", "cancelled" or "run <id>".
std::string Fed(KeySequenceTracker& tracker, std::string_view stroke, int64_t now) {
  const KeySequenceStep step = tracker.Feed(Stroke(stroke), now);
  if (step.result != KeySequenceResult::kRun) Check(!step.binding, "only a run has a binding: " + std::string(stroke));
  switch (step.result) {
    case KeySequenceResult::kNone:
      return "none";
    case KeySequenceResult::kWaiting:
      return "waiting";
    case KeySequenceResult::kRun:
      return "run " + (step.binding ? step.binding->id : std::string("nothing"));
    case KeySequenceResult::kCancelled:
      return "cancelled";
  }
  return "?";
}

std::string Pressed(const KeySequenceTracker& tracker) {
  std::string out;
  for (const KeyChord& stroke : tracker.pressed()) out += (out.empty() ? "" : " ") + KeyChordText(stroke, Os::kMac);
  return out;
}

// "A=space.previous S=space.next J=..." where "..." has more strokes after it.
std::string Follows(const KeySequenceTracker& tracker) {
  std::string out;
  for (const KeyContinuation& next : tracker.Continuations()) {
    out += (out.empty() ? "" : " ") + KeyChordText(next.stroke, Os::kMac) + "=" + (next.binding ? next.binding->id : std::string("..."));
  }
  return out;
}

std::vector<KeyBinding> Bindings(std::string_view text) {
  const KeybindingsResolved resolved = ResolveKeybindings(text, Os::kMac, {});
  Check(resolved.warnings.empty(), "the test's own file has no warnings: " + std::string(resolved.warnings.empty() ? "" : resolved.warnings.front()));
  return resolved.triggers;
}

// A sequence as no file can give it, for what the reader rules out.
KeyBinding Made(const std::vector<std::string_view>& strokes, const std::string& id) {
  KeyBinding binding;
  binding.trigger.kind = KeyTriggerKind::kSequence;
  for (std::string_view stroke : strokes) binding.trigger.strokes.push_back(Stroke(stroke));
  binding.target = KeyTarget::kCommand;
  binding.id = id;
  return binding;
}

constexpr char kFile[] =
    "[all]\n"
    "\"Mod+G A\" = \"space.previous\"\n"
    "\"Mod+G S\" = \"space.next\"\n"
    "\"Mod+J J A\" = \"tab.new\"\n"
    "\"Mod+J J B\" = \"page.find\"\n"
    "\"Mod+J K\" = \"history.open\"\n"
    "\"mouse:4\" = \"page.back\"\n";

void Idle() {
  KeySequenceTracker tracker;
  Check(Fed(tracker, "Mod+G", 0) == "none", "no bindings, nothing waits");
  tracker.SetBindings(Bindings(kFile));
  Check(!tracker.waiting() && !tracker.remaining_ms(0) && tracker.pressed().empty() && tracker.Continuations().empty(), "idle");
  Check(Fed(tracker, "Mod+T", 0) == "none" && Fed(tracker, "A", 1) == "none" && tracker.Feed(KeyChord{0, "Escape"}, 2).result == KeySequenceResult::kNone &&
            !tracker.waiting(),
        "a stroke that starts nothing goes on to the page");
  Check(!tracker.Expire(100000), "there is no wait to end");
}

void TwoStrokes() {
  KeySequenceTracker tracker;
  tracker.SetBindings(Bindings(kFile));
  Check(Fed(tracker, "Mod+G", 1000) == "waiting", "the first chord waits");
  Check(tracker.waiting() && Pressed(tracker) == "Mod+G" && tracker.remaining_ms(1000) == 1500 && tracker.remaining_ms(2499) == 1 && tracker.remaining_ms(2500) == 0 &&
            tracker.remaining_ms(9000) == 0, "for 1.5 s");
  Check(Follows(tracker) == "A=space.previous S=space.next", "what can follow, in the order of the lines: " + Follows(tracker));
  Check(Fed(tracker, "A", 1001) == "run space.previous", "the second stroke runs it");
  Check(!tracker.waiting() && !tracker.remaining_ms(1001) && tracker.pressed().empty() && Follows(tracker).empty(), "and the wait is over");
  Check(Fed(tracker, "A", 1002) == "none", "the plain key is a plain key again");
  Check(Fed(tracker, "Mod+G", 2000) == "waiting" && Fed(tracker, "S", 2100) == "run space.next", "the other one");
}

void Timeouts() {
  KeySequenceTracker tracker;
  tracker.SetBindings(Bindings(kFile));
  Check(Fed(tracker, "Mod+G", 0) == "waiting" && Fed(tracker, "A", 1499) == "run space.previous", "1499 ms is in time");
  Check(Fed(tracker, "Mod+G", 0) == "waiting" && Fed(tracker, "A", 1500) == "none" && !tracker.waiting(), "1500 ms is too late, and A is a plain key");
  Check(Fed(tracker, "Mod+G", 0) == "waiting" && !tracker.Expire(1499) && tracker.waiting(), "a timer a moment early ends nothing");
  Check(tracker.Expire(1500) && !tracker.waiting() && !tracker.Expire(1500), "at 1500 ms the wait ends, once");
  Check(Fed(tracker, "Mod+G", 0) == "waiting" && Fed(tracker, "Mod+G", 1500) == "waiting" && tracker.remaining_ms(1500) == 1500,
        "after a wait that ran out, the first chord starts afresh");
  const int64_t late = int64_t{1} << 40;
  Check(Fed(tracker, "Mod+G", late) == "waiting" && Fed(tracker, "S", late + 10) == "run space.next", "a time of days");
}

// The clock is the caller's: any value of the type, and it may go back.
void ClockEdges() {
  KeySequenceTracker tracker;
  tracker.SetBindings(Bindings(kFile));
  constexpr int64_t kMax = std::numeric_limits<int64_t>::max();
  constexpr int64_t kMin = std::numeric_limits<int64_t>::min();
  // Near the top, where the last stroke's time plus 1.5 s is past the type.
  Check(Fed(tracker, "Mod+G", kMax - 1000) == "waiting" && tracker.remaining_ms(kMax) == 500 && !tracker.Expire(kMax) && Fed(tracker, "A", kMax) == "run space.previous",
        "1000 ms later at the top of the range");
  Check(Fed(tracker, "Mod+G", kMax - 1500) == "waiting" && Fed(tracker, "A", kMax - 1) == "run space.previous", "1499 ms is in time there");
  Check(Fed(tracker, "Mod+G", kMax - 1500) == "waiting" && tracker.remaining_ms(kMax) == 0 && Fed(tracker, "A", kMax) == "none", "1500 ms is too late there");
  Check(Fed(tracker, "Mod+G", kMax - 1500) == "waiting" && tracker.Expire(kMax) && !tracker.waiting(), "and a timer ends it");
  Check(Fed(tracker, "Mod+G", kMin) == "waiting" && tracker.remaining_ms(kMax) == 0 && Fed(tracker, "A", kMax) == "none", "times further apart than the type holds");
  // Backwards, by one millisecond and by the whole range.
  Check(Fed(tracker, "Mod+G", 5000) == "waiting" && tracker.remaining_ms(4999) == 0 && Fed(tracker, "A", 4999) == "none" && !tracker.waiting(),
        "a time before the last stroke ends the wait");
  Check(Fed(tracker, "Mod+G", 5000) == "waiting" && tracker.Expire(4999) && !tracker.waiting(), "also for a timer");
  Check(Fed(tracker, "Mod+G", kMax) == "waiting" && Fed(tracker, "Mod+G", kMin) == "waiting" && tracker.remaining_ms(kMin) == 1500,
        "and the stroke that shows it starts afresh");
  Check(Fed(tracker, "A", kMin + 1499) == "run space.previous", "the bottom of the range");
}

void ThreeStrokes() {
  KeySequenceTracker tracker;
  tracker.SetBindings(Bindings(kFile));
  Check(Fed(tracker, "Mod+J", 0) == "waiting", "first");
  Check(Follows(tracker) == "J=... K=history.open", "J leads on, listed once: " + Follows(tracker));
  Check(Fed(tracker, "J", 1400) == "waiting" && Pressed(tracker) == "Mod+J J", "second");
  Check(tracker.remaining_ms(1400) == 1500, "each stroke has its own 1.5 s");
  Check(Follows(tracker) == "A=tab.new B=page.find", "what follows two: " + Follows(tracker));
  Check(Fed(tracker, "B", 2899) == "run page.find" && !tracker.waiting(), "third");
  Check(Fed(tracker, "Mod+J", 0) == "waiting" && Fed(tracker, "K", 1) == "run history.open", "the two-stroke one beside them");
  Check(Fed(tracker, "Mod+J", 0) == "waiting" && Fed(tracker, "J", 1) == "waiting" && Fed(tracker, "A", 1501) == "none", "the third stroke can be too late");
}

void Cancelled() {
  KeySequenceTracker tracker;
  tracker.SetBindings(Bindings(kFile));
  Check(Fed(tracker, "Mod+G", 0) == "waiting" && Fed(tracker, "Z", 1) == "cancelled", "a key that completes nothing");
  Check(!tracker.waiting() && Fed(tracker, "A", 2) == "none", "and the wait is gone");
  for (const char* other : {"Mod+A", "Shift+A"}) {
    Check(Fed(tracker, "Mod+G", 0) == "waiting" && Fed(tracker, other, 1) == "cancelled", std::string(other) + " is not A");
  }
  Check(Fed(tracker, "Mod+G", 0) == "waiting" && Fed(tracker, "Mod+J", 1) == "cancelled" && !tracker.waiting(), "another first chord cancels and starts nothing");
  Check(Fed(tracker, "Mod+G", 0) == "waiting" && Fed(tracker, "Mod+G", 1) == "cancelled", "so does the same one again");
  Check(Fed(tracker, "Mod+J", 0) == "waiting" && Fed(tracker, "J", 1) == "waiting" && Fed(tracker, "S", 2) == "cancelled", "at the third stroke");

  // Escape is no stroke of any sequence, so it is made by hand.
  auto escape = [&](uint8_t modifiers) { return tracker.Feed(KeyChord{modifiers, "Escape"}, 1).result; };
  Check(Fed(tracker, "Mod+G", 0) == "waiting" && escape(0) == KeySequenceResult::kCancelled && !tracker.waiting(), "Escape ends the wait");
  Check(Fed(tracker, "Mod+G", 0) == "waiting" && escape(kKeyShift) == KeySequenceResult::kCancelled, "with a modifier too");
  Check(escape(0) == KeySequenceResult::kNone, "Escape outside a wait is the page's");
  // Also over a binding that names it, which the reader never gives.
  KeyBinding with_escape = Made({"Mod+G", "A"}, "space.next");
  with_escape.trigger.strokes[1] = KeyChord{0, "Escape"};
  tracker.SetBindings(std::vector<KeyBinding>{with_escape});
  Check(Fed(tracker, "Mod+G", 0) == "waiting" && escape(0) == KeySequenceResult::kCancelled, "Escape always cancels");
}

void WholeAndLonger() {
  // The reader skips the longer of two such sequences; given both, the tracker does what the reader would: the whole one runs.
  for (const bool longer_first : {true, false}) {
    std::vector<KeyBinding> both = {Made({"Mod+G", "A", "B"}, "space.next"), Made({"Mod+G", "A"}, "space.previous")};
    if (!longer_first) std::swap(both[0], both[1]);
    KeySequenceTracker tracker;
    tracker.SetBindings(both);
    Check(Fed(tracker, "Mod+G", 0) == "waiting", "the first chord");
    Check(Follows(tracker) == "A=space.previous", "the notice names what the stroke will do: " + Follows(tracker));
    Check(Fed(tracker, "A", 1) == "run space.previous" && !tracker.waiting(), "a whole binding runs at once, also where a longer one starts so");
  }
}

void Resets() {
  KeySequenceTracker tracker;
  tracker.SetBindings(Bindings(kFile));
  Check(Fed(tracker, "Mod+G", 0) == "waiting", "waiting");
  tracker.Reset();
  Check(!tracker.waiting() && !tracker.remaining_ms(1) && Fed(tracker, "A", 1) == "none", "reset ends the wait");
  Check(Fed(tracker, "Mod+G", 0) == "waiting", "waiting again");
  tracker.SetBindings(Bindings("[all]\n\"Mod+G A\" = \"page.find\"\n"));
  Check(!tracker.waiting() && Fed(tracker, "A", 1) == "none", "new bindings end the wait");
  Check(Fed(tracker, "Mod+G", 0) == "waiting" && Fed(tracker, "A", 1) == "run page.find", "and are the ones in use");
  Check(Fed(tracker, "Mod+J", 0) == "none", "the old ones are gone");

  // Only sequences are taken: a chord binding given with them does not run from here.
  const KeybindingsResolved resolved = ResolveKeybindings("[all]\n\"Mod+Alt+9\" = \"page.find\"\n", Os::kMac, {});
  Check(!resolved.keys.empty(), "there is a chord binding");
  tracker.SetBindings(resolved.keys);
  Check(Fed(tracker, "Mod+Alt+9", 0) == "none", "a chord is not a sequence");
}

}  // namespace

int main() {
  Idle();
  TwoStrokes();
  Timeouts();
  ClockEdges();
  ThreeStrokes();
  Cancelled();
  WholeAndLonger();
  Resets();
  std::printf("key_sequence: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
