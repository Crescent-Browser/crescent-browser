// Copyright 2026 Crescent Authors. MIT License.
// The Library's Spaces page: how wide it is, and how wide its cards are
// (library_views.cc; docs/plans/space-row-shuffle.md section 7). The page is as
// wide as its cards and the + button need, up to what the window can give it
// (the web page keeps `kSpacesPageMinContent`); cards shrink before the board
// scrolls. Pure; tested in sidebar_policy_smoke (SPACES_PAGE_WIDTH_PASS).
#pragma once

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace crescent {

inline constexpr int kSpacesRailWidth = 112;   // The Library's left rail.
inline constexpr int kSpacesRailGap = 8;       // Between the rail and the board.
inline constexpr int kSpacesBoardInset = 12;   // Each side of the cards.
inline constexpr int kSpacesCardMax = 240;      // As wide as the sidebar starts out, so that a card with room is the Space's sidebar.
inline constexpr int kSpacesCardMin = 184;
inline constexpr int kSpacesCardGap = 18;
// A card narrower than this shows its Profile chip as the Profile's emoji (or first letter) alone: the footer has the drag handle, the chip, the brush and "⋯" side by side. The chip's full
// name is its tooltip and its accessible name either way.
inline constexpr int kSpacesCardChipCompactBelow = 212;
inline constexpr bool SpaceCardChipCompact(int card_width) { return card_width < kSpacesCardChipCompactBelow; }
inline constexpr int kSpacesAddWidth = 34;     // The + (New Space) button.
inline constexpr int kSpacesAddGap = 18;       // Between the cards' board and the +.
// The web page keeps at least this much beside the Spaces page.
inline constexpr int kSpacesPageMinContent = 320;
// A floating or hidden sidebar's card keeps this much of the window.
inline constexpr int kSpacesFloatingMargin = 48;

struct SpacesPageWidths {
  int card = kSpacesCardMax;  // Each card's width.
  int panel = 0;              // The whole page: rail, board and +.
  bool scrolls = false;       // The cards are wider than the board: it scrolls sideways.
};

// What is not cards: the rail, its gap, the insets, the gaps between cards, the
// gap before the + and the +.
inline int SpacesPageFixed(int cards) {
  return kSpacesRailWidth + kSpacesRailGap + 2 * kSpacesBoardInset + std::max(0, cards - 1) * kSpacesCardGap +
         kSpacesAddGap + kSpacesAddWidth;
}

// The page for `cards` columns in `available` width (the page's allocation).
// `available` <= 0 means no limit: the page's own width.
inline SpacesPageWidths SpacesPageFit(int cards, int available) {
  cards = std::max(cards, 0);
  const int fixed = SpacesPageFixed(cards);
  const int natural = fixed + cards * kSpacesCardMax;
  SpacesPageWidths out;
  if (available <= 0 || available >= natural || cards == 0) {
    out.card = kSpacesCardMax;
    out.panel = natural;
    return out;
  }
  const int card = (available - fixed) / cards;
  if (card >= kSpacesCardMin) {
    out.card = card;
    out.panel = fixed + cards * card;
    return out;
  }
  out.card = kSpacesCardMin;
  out.scrolls = true;
  out.panel = available;
  return out;
}

// The least the page is given: the rail, one card at its smallest and the +.
inline int SpacesPageMinimumWidth() { return SpacesPageFixed(1) + kSpacesCardMin; }

// The width the browser layout gives the page in a client area `client_width`
// wide, when the page wants `preferred`. `reserved` is what the layout keeps for
// what lies beside the sidebar (the toolbar's least width and the caption
// buttons); the web page also keeps `kSpacesPageMinContent`: the larger of the
// two is kept. Never below the page's own minimum, `floor`.
inline int SpacesPageAllocation(int preferred, int client_width, int reserved, int floor) {
  return std::max(floor, std::min(preferred, client_width - std::max(reserved, kSpacesPageMinContent)));
}

// A floating or hidden sidebar's card (which shows the Spaces page over the web
// page when the Library is open) over a page `page_width` wide: at most the
// page's width less the margin on both sides, so the + stays on screen.
inline int FloatingCardWidth(int preferred, int page_width) {
  return std::clamp(preferred, 0, std::max(0, page_width - kSpacesFloatingMargin));
}


// A refresh of the Spaces page: which of its cards are made again. The page is built whole when the cards on it are not the cards it should have (a
// Space or a Profile came or went, or the order changed): `whole`. Otherwise only the cards whose signature (what the card shows) changed are made
// again, in `changed` (indices), and the others, with their scroll and keyboard focus, stay as they are.
struct CardRefreshPlan {
  bool whole = false;
  std::vector<size_t> changed;
};
inline CardRefreshPlan PlanCardRefresh(const std::vector<std::string>& shown_keys, const std::vector<std::string>& now_keys,
                                       const std::vector<std::string>& shown_signatures,
                                       const std::vector<std::string>& now_signatures) {
  CardRefreshPlan plan;
  if (shown_keys != now_keys || shown_signatures.size() != shown_keys.size() || now_signatures.size() != now_keys.size()) {
    plan.whole = true;
    return plan;
  }
  for (size_t i = 0; i < now_signatures.size(); ++i)
    if (shown_signatures[i] != now_signatures[i]) plan.changed.push_back(i);
  return plan;
}
// Whether a control the page tracks for the keyboard ("pin:<card key>/<identity>#0", "title:<card key>") belongs to the card with `card_key`
// ("<Profile>/<Space>"); another card's key that merely starts with it ("<Profile>/<Space>2") does not.
inline bool SpaceCardOwnsKey(std::string_view tracked, std::string_view card_key) {
  const size_t colon = tracked.find(':');
  if (colon == std::string_view::npos) return false;
  const std::string_view rest = tracked.substr(colon + 1);
  return rest == card_key || (rest.size() > card_key.size() && rest.starts_with(card_key) && rest[card_key.size()] == '/');
}

}  // namespace crescent
