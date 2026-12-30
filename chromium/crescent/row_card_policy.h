// Copyright 2026 Crescent Authors. MIT License.
// The card beside a tab's row in the sidebar (row_card.h): when it opens and closes, and which of its buttons can be pressed. Pure; tested in
// sidebar_policy_smoke (ROW_CARD_PASS).
//
// - The pointer rests on a row for a second (half a second in the collapsed sidebar, whose rows have no title). With a card open, or just closed,
//   the next row's opens almost at once.
// - It stays while the pointer is on the row, on the card, or on its way from one to the other (hover_intent_policy.h). Rows crossed on that way
//   do not take it over.
// - It goes with a press, a key, a scroll, a drag and a menu, and a pressed row opens none until the pointer has left it.
#pragma once

#include <array>

#include "base/time/time.h"
#include "crescent/hover_intent_policy.h"

namespace crescent {

inline HoverIntentTiming RowCardTiming(bool collapsed_sidebar) {
  HoverIntentTiming timing;
  timing.rest = collapsed_sidebar ? base::Milliseconds(500) : base::Seconds(1);
  timing.warm = base::Milliseconds(120);
  timing.warm_window = base::Milliseconds(400);
  timing.follow = true;
  return timing;
}

// What is so when a card is about to open.
struct RowCardMoment {
  bool pointer_on_row = false;
  bool window_in_front = false;
  bool dragging = false;
  bool menu_open = false;
  bool renaming = false;  // this row's name is being typed
};
inline bool RowCardMayOpen(const RowCardMoment& now) {
  return now.pointer_on_row && now.window_in_front && !now.dragging && !now.menu_open && !now.renaming;
}

enum class RowCardButton { kPin, kFavorite, kSplit, kCopyLink };
inline constexpr std::array<RowCardButton, 4> kRowCardButtons = {RowCardButton::kPin, RowCardButton::kFavorite, RowCardButton::kSplit,
                                                                 RowCardButton::kCopyLink};

struct RowCardFacts {
  bool pinned = false;
  bool split = false;          // a page of a split view
  bool asleep = false;         // a snoozed pin
  bool has_link = false;       // its address can be copied
  bool in_front = false;       // the window's active tab
  bool can_split_new = false;  // in front: the window can take another page beside it
  bool front_pinned = false;   // the active tab is a pin
  bool can_join_front = false; // not in front: the active tab's row has room for it
};

// Every card has the four buttons in the same places; one that cannot act is dim.
inline bool RowCardButtonActs(RowCardButton button, const RowCardFacts& facts) {
  switch (button) {
    case RowCardButton::kPin:
      return !facts.asleep;
    case RowCardButton::kFavorite:
      return !facts.split && !facts.asleep;
    case RowCardButton::kSplit:
      if (facts.split || facts.asleep) return false;
      if (facts.in_front) return facts.can_split_new;
      // Beside the page in front, and only like with like: a pin does not leave the pins, and no page becomes one, by this button.
      return facts.can_join_front && facts.pinned == facts.front_pinned;
    case RowCardButton::kCopyLink:
      return facts.has_link;
  }
  return false;
}

inline constexpr const char16_t* RowCardButtonName(RowCardButton button, bool pinned) {
  switch (button) {
    case RowCardButton::kPin: return pinned ? u"Unpin" : u"Pin";
    case RowCardButton::kFavorite: return u"Add to Favorites";
    case RowCardButton::kSplit: return u"Split View";
    case RowCardButton::kCopyLink: return u"Copy Link";
  }
  return u"";
}

}  // namespace crescent
