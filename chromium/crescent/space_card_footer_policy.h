// Copyright 2026 Crescent Authors. MIT License.
// The footer of a Space's card on the Library's Spaces page (library_views.cc): a
// drag handle at one end and the "⋯" button, which opens the Space's menu, at the
// other. The handle moves the card along the board (a press and drag, or the arrow
// keys) and saves through the same plan as a drag of the Space's icon in the
// sidebar's Space bar (SaveSpaceRowOrder, space_icon_views.cc), so the rules of the
// Profiles' registries and the saved row are the same. The geometry of a drag is
// space_drag_policy.h's; what is decided here is whether the handle works, where an
// arrow key moves a card, and which places of the whole row a move of cards is.
// Pure; unit-tested in sidebar_policy_smoke.
#pragma once
#include <cstddef>
#include <optional>
#include <vector>

#include "crescent/space_row_order_policy.h"
#include "ui/gfx/geometry/rect.h"

namespace crescent {

// What decides whether a card can be moved.
struct SpaceCardMoveFacts {
  size_t cards = 0;              // how many cards the board shows
  bool order_writable = false;   // the saved row can be written (SpaceRowOrderWritable)
  bool window_can_save = false;  // the window the page belongs to is a normal one, not off the record
  bool moving = false;           // this Space is being moved to another Profile now (a pending move names it)
};
// A lone card has no other place to take; a row that cannot be saved, a window that cannot save it and a
// Space that is on its way to another Profile cannot be moved either: the handle is disabled.
inline constexpr bool SpaceCardHandleEnabled(const SpaceCardMoveFacts& facts) {
  return facts.cards >= 2 && facts.order_writable && facts.window_can_save && !facts.moving;
}

// The place of the card at `index` (of `count` cards) after an arrow key, one place along the board as the
// board shows it: the Right arrow goes right, so in a right-to-left board it goes toward the first card.
// None at either end, or for a place the board does not have.
inline std::optional<size_t> SpaceCardKeyTarget(size_t index, size_t count, bool right_arrow, bool rtl) {
  if (index >= count) return std::nullopt;
  const bool later = right_arrow != rtl;  // a later place in the order
  if (later) return index + 1 < count ? std::optional<size_t>(index + 1) : std::nullopt;
  return index > 0 ? std::optional<size_t>(index - 1) : std::nullopt;
}

// A card moved to a place among the cards, as places of the whole row the sidebar's Space bar shows: the board
// lists only some of the row's icons (not a Profile that is not loaded, nor one whose registry cannot be
// written). The dragged card is `from` of the row; it takes the place `to` that the card now at the target place
// has, so that the icons between them, hidden ones too, are passed over as they are in the Space bar. None
// when the cards are not of that row (a stale board) or a place is out of range.
struct SpaceCardRowMove {
  size_t from = 0, to = 0;
};
inline std::optional<SpaceCardRowMove> SpaceCardRowIndices(const std::vector<SpaceRowItem>& row,
                                                           const std::vector<SpaceRowItem>& cards, size_t from,
                                                           size_t to) {
  if (from >= cards.size() || to >= cards.size()) return std::nullopt;
  const auto place = [&](const SpaceRowItem& card) -> std::optional<size_t> {
    for (size_t i = 0; i < row.size(); ++i)
      if (row[i] == card) return i;
    return std::nullopt;
  };
  const auto start = place(cards[from]), end = place(cards[to]);
  if (!start || !end) return std::nullopt;
  return SpaceCardRowMove{*start, *end};
}

// Where the Space menu is anchored when it opens up and back from a button at the foot of a card: the button's
// rectangle (screen) stretched down to the bottom of its display, so that the menu has no room below the button
// and opens above it, the button's right edge as its own (it extends to the left of the button; a
// right-to-left window mirrors that).
inline gfx::Rect SpaceMenuAboveAnchor(const gfx::Rect& button, int display_bottom) {
  gfx::Rect anchor = button;
  if (display_bottom > anchor.bottom()) anchor.set_height(display_bottom - anchor.y());
  return anchor;
}

}  // namespace crescent
