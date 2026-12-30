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
  bool bar_open = false;  // the command bar is: the pointer still rests on the row whose menu opened it ("New Tab Below")
};
inline bool RowCardMayOpen(const RowCardMoment& now) {
  return now.pointer_on_row && now.window_in_front && !now.dragging && !now.menu_open && !now.renaming && !now.bar_open;
}

// Split View: a new page beside the row's own, with the command bar in it (OpenSplitPaneFromRow, command_bar.h). A tab of Today is split where it is. A pin
// or a Favorite is not: the pages of a split view are all pins or none, a new page never is one, and a pin does not leave the pins. A copy of its page is
// opened in Today and split.
enum class RowSplit {
  kYes,
  kFull,       // its split view has as many pages as one can have
  kNoAddress,  // a pin with no page to open a copy of
};
inline RowSplit RowSplitFor(bool pinned, bool has_address, int pages, int max_pages) {
  if (pages >= max_pages) return RowSplit::kFull;
  return pinned && !has_address ? RowSplit::kNoAddress : RowSplit::kYes;
}
// Why the button is dim, said in its tip.
inline constexpr const char16_t* RowSplitProblem(RowSplit split) {
  switch (split) {
    case RowSplit::kYes: return u"";
    case RowSplit::kFull: return u"Split is full";
    case RowSplit::kNoAddress: return u"This pin has no page to open beside another";
  }
  return u"";
}

enum class RowCardButton { kPin, kFavorite, kSplit, kCopyLink };
inline constexpr std::array<RowCardButton, 4> kRowCardButtons = {RowCardButton::kPin, RowCardButton::kFavorite, RowCardButton::kSplit,
                                                                 RowCardButton::kCopyLink};

struct RowCardFacts {
  bool pinned = false;
  bool split = false;     // a page of a split view
  bool asleep = false;    // a snoozed pin
  bool has_link = false;  // its address can be copied
  RowSplit split_view = RowSplit::kYes;
};

// Every card has the four buttons in the same places; one that cannot act is dim.
inline bool RowCardButtonActs(RowCardButton button, const RowCardFacts& facts) {
  switch (button) {
    case RowCardButton::kPin:
      return !facts.asleep;
    case RowCardButton::kFavorite:
      return !facts.split && !facts.asleep;
    case RowCardButton::kSplit:
      return facts.split_view == RowSplit::kYes;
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
