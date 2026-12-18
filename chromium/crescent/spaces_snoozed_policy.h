// Copyright 2026 Crescent Authors. MIT License.
// A Space's Snoozed section on its card of the Library's Spaces page, as plain rules (no views): what the section says, which of its rows a refresh has to build again, and how the fold is kept.
// (docs/sidebar-rows-design.md 19.)
//
// The section is the sidebar's Snoozed section on the card: after the pinned rows and before Today's divider, the Space's sleeping pins soonest first. Its header is a line with the label
// ("▾ Snoozed  3") at its start and a "Wake All" text button at its end, shown under the same rules as Today's "↓ Clear" (while the pointer or the keyboard is on the line). A snoozed row has
// the pin's icon and title, and at its end the alarm clock with the time left ("15h"), which the slashed clock (wake) takes the place of while the pointer or the keyboard is on the row.
// Nothing can be dropped into the section: a pin sleeps through its menu, which asks for a time (spaces_board_policy.h BoardDropRefusal).
// Pure; unit-tested in sidebar_policy_smoke (SPACES_SNOOZED_PASS).
#pragma once
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "base/strings/string_number_conversions.h"

namespace crescent {

// The header row's id: the one the section's fold goes by in a card's set of open folders (it cannot be a real folder's id).
inline constexpr char kSnoozedSectionId[] = "snoozed:section";
inline constexpr char16_t kWakeAllLabel[] = u"Wake All";

// The header's text: its fold and the number of sleeping pins ("▾ Snoozed  3", "▸ Snoozed  3" while folded), as the sidebar's header says it.
inline std::u16string SnoozedHeaderText(size_t count, bool open) {
  return std::u16string(open ? u"\u25BE Snoozed  " : u"\u25B8 Snoozed  ") + base::NumberToString16(count);
}

// What a card holds of its Space's snoozed pins that a refresh compares with the pins now: each pin's identity and wake time, in the section's order. A pin that was snoozed, woken, moved to
// another Space or given another time makes it differ; a title or a time left that only counts down does not (those repaint the row).
struct SnoozedPinFact {
  std::string id;
  int64_t until_ms = 0;
};
inline std::string SnoozedSignature(const std::vector<SnoozedPinFact>& pins) {
  std::string out;
  for (const SnoozedPinFact& pin : pins) out += pin.id + ":" + base::NumberToString(pin.until_ms) + "|";
  return out;
}

// The page keeps the sections' folds in the set of folders opened on its cards, which starts empty (every folder shut). The Snoozed section starts open, as the sidebar's does, so for it the key
// being in that set means it is folded.
inline bool SnoozedSectionOpen(bool key_in_set) { return !key_in_set; }

}  // namespace crescent
