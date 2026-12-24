// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/key_triggers.h"

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/strings/utf_string_conversions.h"
#include "components/prefs/pref_service.h"
#include "crescent/default_keys.h"
#include "crescent/sidebar_commands.h"

namespace crescent {

namespace {

// How many of the keys that can follow are named in the notice.
constexpr size_t kNoticeChoices = 8;

std::u16string StrokeText(const config::KeyChord& chord) {
  const auto accelerator = AcceleratorForChord(chord);
  return accelerator ? accelerator->GetShortcutText() : base::UTF8ToUTF16(config::KeyChordText(chord, kKeySystem));
}

}  // namespace

SequenceStroke::SequenceStroke() = default;
SequenceStroke::SequenceStroke(const SequenceStroke&) = default;
SequenceStroke::~SequenceStroke() = default;

KeySequenceSession::KeySequenceSession() = default;
KeySequenceSession::~KeySequenceSession() = default;

bool KeySequenceSession::SetKeymap(const FileKeymap& keymap) {
  std::vector<FileTrigger> sequences;
  for (const FileTrigger& trigger : keymap.triggers) {
    if (trigger.trigger.kind == config::KeyTriggerKind::kSequence && trigger.command) sequences.push_back(trigger);
  }
  sequences_ = std::move(sequences);
  taken_key_.reset();
  return Cancel();
}

bool KeySequenceSession::Present(const FileTrigger& sequence, const base::RepeatingCallback<bool(const std::string&)>& absent) const {
  return !absent || !sequence.command || !IsKeybindingTargetId(*sequence.command) || !absent.Run(sequence.id);
}

SequenceResult KeySequenceSession::Key(const SequenceStroke& stroke, const base::RepeatingCallback<bool(const std::string&)>& absent) {
  SequenceResult result;
  if (waiting() && stroke.synthesized != synthesized_) return result;  // a script's keys and the person's do not mix
  if (waiting() && stroke.window != window_) result.ended = Cancel();
  if (tracker_.Expire(stroke.now_ms)) result.ended = true;
  if (stroke.composing) {
    result.ended = Cancel() || result.ended;
    return result;
  }
  const auto used = [this](const config::KeyChord& chord) {
    return std::ranges::any_of(sequences_, [&](const FileTrigger& sequence) { return std::ranges::find(sequence.trigger.strokes, chord) != sequence.trigger.strokes.end(); });
  };
  std::optional<config::KeyChord> chord = stroke.with_fn && used(*stroke.with_fn) ? stroke.with_fn : stroke.chord;
  const auto starts = [&] {
    return chord && std::ranges::any_of(sequences_, [&](const FileTrigger& sequence) { return sequence.trigger.strokes.front() == *chord && Present(sequence, absent); });
  };
  if (stroke.repeat) {
    // A held key is not a second press: it is never fed. The repeats of a key that was taken, and of a first key that does nothing alone, are taken too.
    if (waiting() || taken_key_ == stroke.key_code || starts()) result.verdict = SequenceVerdict::kSwallow;
    return result;
  }
  taken_key_.reset();
  if (!chord) {
    if (!Cancel()) return result;
    result.ended = true;
    if (stroke.command) return result;
    taken_key_ = stroke.key_code;
    result.verdict = SequenceVerdict::kSwallow;
    return result;
  }
  if (!waiting()) {
    if (!starts()) return result;
    // The sequences that run in this window, for this wait.
    std::vector<config::KeyBinding> present;
    for (const FileTrigger& sequence : sequences_) {
      if (!Present(sequence, absent)) continue;
      config::KeyBinding binding;
      binding.trigger = sequence.trigger;
      present.push_back(std::move(binding));
    }
    tracker_.SetBindings(present);
    window_ = stroke.window;
    synthesized_ = stroke.synthesized;
  }
  const config::KeySequenceStep step = tracker_.Feed(*chord, stroke.now_ms);
  if (step.result == config::KeySequenceResult::kNone) return result;
  // What ends a wait and is still a key of its own: one with Command or Control, and Escape where it also leaves full screen.
  if (step.result == config::KeySequenceResult::kCancelled && (stroke.command || (stroke.fullscreen && chord->key == "Escape"))) {
    result.ended = true;
    return result;
  }
  taken_key_ = stroke.key_code;
  if (step.result == config::KeySequenceResult::kWaiting) {
    result.verdict = SequenceVerdict::kWaiting;
    return result;
  }
  result.verdict = SequenceVerdict::kSwallow;
  result.ended = true;
  if (step.result == config::KeySequenceResult::kRun) {
    for (const FileTrigger& sequence : sequences_) {
      if (sequence.trigger == step.binding->trigger) {
        result.verdict = SequenceVerdict::kRun;
        result.command = sequence.command;
      }
    }
  }
  return result;
}

bool KeySequenceSession::Cancel() {
  const bool was = tracker_.waiting();
  tracker_.Reset();
  return was;
}

bool KeySequenceSession::Expire(int64_t now_ms) { return tracker_.Expire(now_ms); }

std::u16string KeySequenceSession::Notice() const {
  std::u16string text;
  if (!waiting()) return text;
  for (const config::KeyChord& chord : tracker_.pressed()) text += (text.empty() ? u"" : u" ") + StrokeText(chord);
  text += u":";
  size_t shown = 0;
  for (const config::KeyContinuation& next : tracker_.Continuations()) {
    if (shown++ == kNoticeChoices) {
      text += u"   …";
      break;
    }
    std::u16string what = u"…";
    if (next.binding) {
      for (const FileTrigger& sequence : sequences_) {
        if (sequence.trigger == next.binding->trigger) what = CommandDisplayName(sequence.id);
      }
    }
    text += (shown == 1 ? u"  " : u"   ") + StrokeText(next.stroke) + u" " + what;
  }
  return text;
}

FileKeymap KeymapForSequences(FileKeymap keymap, const std::vector<ShortcutOverride>& choices) {
  std::erase_if(keymap.triggers, [&choices](const FileTrigger& trigger) {
    return trigger.trigger.kind == config::KeyTriggerKind::kSequence && std::ranges::any_of(choices, [&trigger](const ShortcutOverride& choice) {
             return choice.accelerator && ChordForAccelerator(*choice.accelerator) == trigger.trigger.strokes.front();
           });
  });
  return keymap;
}

SequenceFeed::SequenceFeed(PrefService* local_state, base::RepeatingCallback<void(const FileKeymap&)> take) : local_state_(local_state), take_(std::move(take)) {
  const base::RepeatingClosure give = base::BindRepeating(&SequenceFeed::Give, base::Unretained(this));
  changed_ = SubscribeFileKeymap(give);
  read_again_ = SubscribeFileReread(give);
  if (local_state && local_state->FindPreference(kShortcutOverrides)) {
    choices_.Init(local_state);
    choices_.Add(kShortcutOverrides, give);
  }
  Give();
}

SequenceFeed::~SequenceFeed() = default;

void SequenceFeed::Give() {
  take_.Run(KeymapForSequences(ActiveFileKeymap(), ReadShortcutOverrides(local_state_).value_or(std::vector<ShortcutOverride>())));
}

std::optional<DeviceAction> BoundDevice(const FileKeymap& keymap, config::KeyTriggerKind kind, std::string_view device,
                                        const base::RepeatingCallback<bool(const std::string&)>& absent) {
  for (const FileTrigger& trigger : keymap.triggers) {
    if (trigger.trigger.kind != kind || trigger.trigger.device != device) continue;
    if (absent && trigger.command && IsKeybindingTargetId(*trigger.command) && absent.Run(trigger.id)) return std::nullopt;
    return DeviceAction(trigger.command, trigger.id);
  }
  return std::nullopt;
}

DeviceAction::DeviceAction() = default;
DeviceAction::DeviceAction(std::optional<int> run, std::string target) : command(run), id(std::move(target)) {}
DeviceAction::DeviceAction(const DeviceAction&) = default;
DeviceAction& DeviceAction::operator=(const DeviceAction&) = default;
DeviceAction::~DeviceAction() = default;

SideButtons::SideButtons() = default;
SideButtons::~SideButtons() = default;

bool SideButtons::Down(int button, uint64_t page, const std::optional<DeviceAction>& bound) {
  std::optional<Held>& held = held_[button == 5 ? 1 : 0];
  held.reset();
  if (!bound) return false;
  held = Held{page, *bound};
  return true;
}

SideButtons::Release SideButtons::Up(int button, uint64_t page, const std::optional<DeviceAction>& bound) {
  std::optional<Held>& held = held_[button == 5 ? 1 : 0];
  const std::optional<Held> press = std::exchange(held, std::nullopt);
  Release release;
  if (!press || press->page != page) return release;
  release.taken = true;
  if (bound == press->action) release.run = press->action.command;
  return release;
}

std::optional<std::string_view> SwipeDevice(const ui::GestureEventDetails& details) {
  if (details.type() != ui::EventType::kGestureSwipe || details.touch_points() != 3 || details.device_type() != ui::GestureDeviceType::DEVICE_TOUCHPAD) {
    return std::nullopt;
  }
  if (details.swipe_left()) return "swipe3_left";
  if (details.swipe_right()) return "swipe3_right";
  if (details.swipe_up()) return "swipe3_up";
  if (details.swipe_down()) return "swipe3_down";
  return std::nullopt;
}

}  // namespace crescent
