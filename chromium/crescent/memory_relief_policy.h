// Copyright 2026 Crescent Authors. MIT License.
// What the browser gives back when the Mac runs short of memory (docs/plans/memory.md, stage 1b). Pure rules, checked by
// memory_relief_smoke; memory_relief.cc listens for the pressure and calls the owners of each cache.
#ifndef CRESCENT_MEMORY_RELIEF_POLICY_H_
#define CRESCENT_MEMORY_RELIEF_POLICY_H_

#include <array>
#include <cstddef>

namespace crescent {

enum class PressureLevel { kNone, kModerate, kCritical };

// The limits base::MemoryLimit gives the levels: 100 % with no pressure, 50 % under moderate pressure, 0 % under critical
// pressure (base/memory_coordinator/memory_limit.h; memory_relief.cc checks these against it at compile time).
inline constexpr int kModerateLimitPercent = 50;
inline constexpr int kCriticalLimitPercent = 0;

// The level a consumer's limit stands for. Anything between the two thresholds is the lighter level.
constexpr PressureLevel PressureForLimitPercent(int percent) {
  if (percent <= kCriticalLimitPercent) return PressureLevel::kCritical;
  if (percent <= kModerateLimitPercent) return PressureLevel::kModerate;
  return PressureLevel::kNone;
}

// What can be given back. Tab pictures (thumbnails) of discarded tabs are not here on purpose: dropping them blanks the
// hover cards and the tab switcher.
enum class ReliefKind {
  kSitePreviews,    // Hidden Favorite previews (site_preview.cc).
  kSpacePictures,   // The Space pictures kept for swipes (profile_handoff.cc).
  kBackdropCaches,  // Hidden windows' sidebar backdrops (prism_views.cc).
};
inline constexpr size_t kReliefKindCount = 3;

struct ReliefPlan {
  std::array<bool, kReliefKindCount> release = {};  // Indexed by ReliefKind.
  bool critical_hook = false;                       // Run the place stage 2 hooks into.
};

constexpr bool Releases(const ReliefPlan& plan, ReliefKind kind) { return plan.release[static_cast<size_t>(kind)]; }

// Moderate pressure releases what nobody can see going. A Mac that runs near its memory limit stays at that level for hours
// and the signal repeats every few seconds, so the Space pictures, without which a swipe shows no neighbour, go only under
// critical pressure, which also reaches the stage 2 hook.
constexpr ReliefPlan PlanRelief(PressureLevel level) {
  ReliefPlan plan;
  if (level == PressureLevel::kNone) return plan;
  const bool critical = level == PressureLevel::kCritical;
  plan.release = {true, critical, true};
  plan.critical_hook = critical;
  return plan;
}

// An owner whose cache is in the middle of a short, bounded change (the sidebar backdrop while a blend or fade runs)
// says so and is asked again a little later, while the pressure lasts: the system says it once, so the request would
// otherwise be lost. Nothing that can be stuck may answer this way.
inline constexpr int kBusyRetryDelayMs = 2000;
inline constexpr int kMaxBusyRetries = 5;

// Whether a window's neighbour-picture view may be destroyed right now: it is not on screen and no swipe, slide or
// animation of that window is running. Decided from the state of that moment only.
constexpr bool SpaceClipMayBeDestroyed(bool clip_visible, bool gesture_running) {
  return !clip_visible && !gesture_running;
}

constexpr bool ShouldRetryBusy(PressureLevel level, bool any_busy, int retries_so_far) {
  return level != PressureLevel::kNone && any_busy && retries_so_far < kMaxBusyRetries;
}

}  // namespace crescent

#endif  // CRESCENT_MEMORY_RELIEF_POLICY_H_
