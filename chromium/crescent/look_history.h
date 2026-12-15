// Copyright 2026 Crescent Authors. MIT License.
// The Space theme editor's Undo and Shuffle (port plan later backlog; the
// Crest study's theme editor tools row). Pure; tested in theme_smoke
// (LOOK_HISTORY_PASS). Used by space_theme_editor.cc.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <utility>

#include "base/check_op.h"
#include "base/time/time.h"
#include "base/values.h"
#include "crescent/space_operations.h"
#include "crescent/themes.h"

namespace crescent {

// A Space record's own colours, "color" and "color2" (unset when absent):
// its footer and Library colour, and what an Afterglow Profile theme shows
// the Space in. Saving a look with chosen colours replaces them.
struct SpaceColors {
  std::optional<std::string> color, color2;
  bool operator==(const SpaceColors&) const = default;
};
inline SpaceColors ReadSpaceColors(const base::DictValue& record) {
  SpaceColors colors;
  if (const auto* color = record.FindString("color")) colors.color = *color;
  if (const auto* color = record.FindString("color2")) colors.color2 = *color;
  return colors;
}
// The record's colours after saving `look` (none: the Space follows the
// Profile's theme): a look's chosen colours, else `restore` (an Undo puts
// back the colours of the step it returns to), else unchanged.
inline void WriteSpaceColors(base::DictValue& record, const std::optional<ThemeSettings>& look,
                             const SpaceColors* restore) {
  auto set = [&record](const char* key, const std::optional<std::string>& value) {
    if (value) record.Set(key, *value);
    else record.Remove(key);
  };
  if (look && look->custom1) {
    set("color", themecolor::ToHex(*look->custom1));
    set("color2", look->custom2 ? std::optional<std::string>(themecolor::ToHex(*look->custom2)) : std::nullopt);
  } else if (restore) {
    set("color", restore->color);
    set("color2", restore->color2);
  }
}

// The record's colours once `look` is the Space's own: its chosen colours,
// else `current` (a texture or preset keeps the colours the Space had).
inline SpaceColors ColorsWithLook(const SpaceColors& current, const ThemeSettings& look) {
  if (!look.custom1) return current;
  return {themecolor::ToHex(*look.custom1),
          look.custom2 ? std::optional<std::string>(themecolor::ToHex(*look.custom2)) : std::nullopt};
}

// The "look" a save writes on the Space's record: `look` over what the record
// has now, so that of a theme that is not on this computer only what changed is
// written. `restoring`: what an Undo puts back, written as it is. Empty without
// a `look` (the Space follows the Profile).
inline base::DictValue SpaceLookToSave(const base::DictValue& registry, std::string_view space,
                                       const std::optional<ThemeSettings>& look,
                                       const base::DictValue* restoring = nullptr) {
  if (!look) return base::DictValue();
  if (restoring) return restoring->Clone();
  const base::DictValue* record = FindSpaceRecord(registry, space);
  return SpaceLookDict(*look, record ? record->FindDict("look") : nullptr);
}

// The "look" an Undo step keeps for `look`, the settings the editor shows: the
// record's own, exactly, where it reads as them, else the one the next save
// writes (`restoring` as above).
inline base::DictValue SpaceLookStep(const base::DictValue& registry, std::string_view space, const ThemeSettings& look,
                                     const base::DictValue* restoring = nullptr) {
  if (const base::DictValue* record = FindSpaceRecord(registry, space); record && !restoring) {
    if (auto read = SpaceLookSettings(*record, look.prism_mode)) {
      read->space_look = look.space_look;
      if (*read == look) return record->FindDict("look")->Clone();
    }
  }
  return SpaceLookToSave(registry, space, look, restoring);
}

// A look to go back to: the Space's settings, whether they were its own
// (false: the Space followed the Profile's theme), and its record's colours.
struct LookStep {
  ThemeSettings look;
  bool own = false;
  SpaceColors colors;
  // The record's "look" then (SpaceLookStep) as JSON, which Undo puts back as
  // it was; empty when there is none to put back.
  std::string stored;
  // Whether going back would change what is shown: `stored` aside.
  bool operator==(const LookStep& other) const {
    return look == other.look && own == other.own && colors == other.colors;
  }
};

// The control a change came from. A change from kOther is always a step of
// its own; the others merge while their control is held, or while keyboard
// steps come closer together than kLookHistoryMerge.
enum class LookSource { kOther, kField, kGlow, kGrain };

inline constexpr size_t kLookHistoryLimit = 40;
inline constexpr base::TimeDelta kLookHistoryMerge = base::Milliseconds(800);

class LookHistory {
 public:
  LookHistory();
  ~LookHistory();
  LookHistory(const LookHistory&) = delete;
  LookHistory& operator=(const LookHistory&) = delete;

  // Call before a change from `source` replaces `before`.
  void Record(const LookStep& before, LookSource source, base::TimeTicks now) {
    const bool merge = source != LookSource::kOther && source == last_source_ && !steps_.empty() &&
                       (holding_ || now - last_time_ < kLookHistoryMerge);
    last_source_ = source;
    last_time_ = now;
    if (merge) return;
    steps_.push_back(before);
    if (steps_.size() > kLookHistoryLimit) steps_.pop_front();
  }
  // A press on a control starts one step, which lasts until the release.
  void BeginGesture() {
    holding_ = true;
    last_source_ = LookSource::kOther;
  }
  void EndGesture() {
    holding_ = false;
    last_source_ = LookSource::kOther;
  }
  bool CanUndo() const { return !steps_.empty(); }
  size_t size() const { return steps_.size(); }
  // The look before the last step, which is dropped. Not itself recorded.
  std::optional<LookStep> Undo() {
    if (steps_.empty()) return std::nullopt;
    LookStep step = std::move(steps_.back());
    steps_.pop_back();
    last_source_ = LookSource::kOther;
    return step;
  }

 private:
  std::deque<LookStep> steps_;
  LookSource last_source_ = LookSource::kOther;
  base::TimeTicks last_time_;
  bool holding_ = false;
};
inline LookHistory::LookHistory() = default;
inline LookHistory::~LookHistory() = default;

// The editor's colour field at (x, y), each 0..1: x picks the hue, y runs
// from vivid (0) to pale (1).
inline PrismColor FieldColor(double x, double y) {
  const double h = std::clamp(x, 0.0, 0.999);
  const double t = std::clamp(y, 0.0, 1.0);
  const double s = 0.92 - 0.5 * t, l = 0.45 + 0.45 * t;
  const double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
  auto channel = [p, q](double c) {
    c = c < 0 ? c + 1 : c > 1 ? c - 1 : c;
    const double v = c < 1.0 / 6 ? p + (q - p) * 6 * c
                     : c < 0.5   ? q
                     : c < 2.0 / 3 ? p + (q - p) * (2.0 / 3 - c) * 6
                                   : p;
    return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255));
  };
  return PrismRGB(channel(h + 1.0 / 3), channel(h), channel(h - 1.0 / 3));
}

// SplitMix64: small and seedable, so a Shuffle can be replayed in tests.
class LookRandom {
 public:
  explicit LookRandom(uint64_t seed) : state_(seed) {}
  uint64_t Next() {
    uint64_t z = (state_ += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  double Unit() { return static_cast<double>(Next() >> 11) * 0x1.0p-53; }  // [0, 1)
  int Range(int low, int high) {  // [low, high]
    DCHECK_LE(low, high);
    return low + static_cast<int>(Next() % static_cast<uint64_t>(high - low + 1));
  }

 private:
  uint64_t state_;
};

// Shuffle: a new look in the same theme, keeping its light or dark choice.
// Prism, which has no colours to choose, becomes Afterglow, as picking a
// colour does. One colour from the field (two, a little round the wheel,
// for Afterglow more often than not), a texture, intensity and grain.
// Text stays readable whatever the colours (ResolveTheme's EnsureContrast).
inline ThemeSettings ShuffledLook(const ThemeSettings& current, uint64_t seed) {
  LookRandom random(seed);
  ThemeSettings next = current;
  if (next.theme.rules == Theme::kPrism) next.ChangeThemeKeepingLook(Theme::kAfterglow);
  const double hue = random.Unit();
  const double pale = 0.1 + 0.75 * random.Unit();
  next.custom1 = FieldColor(hue, pale);
  next.custom2.reset();
  next.custom3.reset();
  if (next.theme.rules == Theme::kAfterglow && random.Unit() < 0.6) {
    const double turn = (0.06 + 0.24 * random.Unit()) * (random.Unit() < 0.5 ? -1 : 1);
    next.custom2 = FieldColor(std::fmod(hue + turn + 1.0, 1.0), pale + 0.3 * (random.Unit() - 0.5));
  }
  next.SetTexture(kAllSidebarTextures[random.Next() % kAllSidebarTextures.size()]);
  next.SetGlow(random.Range(30, 90));
  next.SetGrain(random.Range(0, 70));
  return next;
}

}  // namespace crescent
