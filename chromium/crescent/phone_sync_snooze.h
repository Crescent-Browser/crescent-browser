// Copyright 2026 Crescent Authors. MIT License.
// Snooze over phone sync, the choices that are pure (docs/plans/profile-delete-and-snooze-integration.md, "Snooze"): what the collector passes as a pin's snooze, and which copies of a pin
// can take one. Checked by phone_sync_snooze_smoke.
#ifndef CRESCENT_PHONE_SYNC_SNOOZE_H_
#define CRESCENT_PHONE_SYNC_SNOOZE_H_

#include <cstdint>
#include <optional>

namespace crescent::phone_sync {

// What the collector passes for a pin (native/core/sync/publisher.h: PublishNode::snooze): the snooze of a tab that holds the pin when there is one (0 awake, else the wake time, which
// a due pin keeps until it is opened, dismissed or woken), else what the Profile kept for it when it kept the pin (crescent/window_pins.h: RetainedPin), else nothing. Nothing is not 0: a
// pin whose snooze the browser cannot read (a kept pin with no tab and no wake time kept, an imported pin not made yet) must not be sent as awake, which wakes it on every phone.
inline std::optional<int64_t> PinSnooze(std::optional<int64_t> of_a_tab, std::optional<int64_t> kept) {
  return of_a_tab ? of_a_tab : kept;
}

// Whether a copy of a pin (a tab) can be given the snooze `until` (crescent/workspace_commands.h: SetSnoozeUntil refuses anything else): a pinned page that is not a Favorite and not a
// page of a split view can sleep; anything can be woken. A copy that cannot is left as it is, and the action still counts as done: the core then leaves the phone's snooze alone and does not
// send the copy's awake over it.
inline bool CopyCanHoldSnooze(bool pinned, bool in_split, bool favorite, int64_t until) {
  return until == 0 || (pinned && !in_split && !favorite);
}

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PHONE_SYNC_SNOOZE_H_
