// Copyright 2026 Crescent Authors. MIT License.
// Arc's Peek (research/crest/peek-design.md): which link opens in a Peek, a
// card over the page that can become a tab. Pure; tested in
// sidebar_policy_smoke. The facts come from Chromium's OpenURLParams (a
// Shift-click) and NavigationHandle (a pin's own link) in crescent/peek.cc.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "crescent/split_layout.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"

namespace crescent {

enum class PeekTrigger { kNone, kShiftClick, kLeavesPin, kNewTab };

// A Shift-clicked link: Chromium's NEW_WINDOW disposition (on macOS, Shift
// alone; ⌘-click and middle-click make tabs instead).
struct PeekClickFacts {
  bool new_window = false;
  bool user_gesture = false;
  // triggering_event_info is kFromTrustedEvent: a synthetic Shift-click stays
  // Chromium's popup path, with its blocker.
  bool trusted_event = false;
  bool http = false;  // The target is http(s).
  bool source_is_peek = false;
  bool script_session = false;  // A throwaway session's window (IsScriptContext).
  bool setting = true;  // crescent.peek.shift_click
};

inline PeekTrigger DecideShiftClickPeek(const PeekClickFacts& f) {
  if (!f.setting || f.source_is_peek || f.script_session || !f.http) return PeekTrigger::kNone;
  return f.new_window && f.user_gesture && f.trusted_event ? PeekTrigger::kShiftClick : PeekTrigger::kNone;
}

// A navigation of a pin's or Favorite's own page. Only a real link click
// counts: script navigations have a LINK transition too, so the transition
// isn't a fact.
struct PeekNavigationFacts {
  bool primary_main_frame = false;
  bool renderer_initiated = false;
  bool link_click = false;            // WasInitiatedByLinkClick()
  bool transient_activation = false;  // StartedWithTransientActivation()
  bool form = false;
  bool post = false;
  bool history = false;
  bool same_document = false;
  bool reload = false;
  bool http = false;  // The target is http(s).
  bool source_is_pin = false;  // A pin or a Favorite.
  // Sites (PeekSite) of the pin's saved URL, the page it shows now, and the
  // target. A link within either of the first two stays in the pin.
  std::string pin_site;
  std::string current_site;
  std::string target_site;
  bool setting = true;  // crescent.peek.leaving_pins
};

inline PeekTrigger DecideLeavingPinPeek(const PeekNavigationFacts& f) {
  if (!f.setting || !f.source_is_pin || !f.http || f.target_site.empty()) return PeekTrigger::kNone;
  if (!f.primary_main_frame || !f.renderer_initiated || !f.link_click || !f.transient_activation)
    return PeekTrigger::kNone;
  if (f.form || f.post || f.history || f.same_document || f.reload) return PeekTrigger::kNone;
  if (f.target_site == f.pin_site || f.target_site == f.current_site) return PeekTrigger::kNone;
  return PeekTrigger::kLeavesPin;
}

// A link or button that opens a new tab (a target=_blank link, or window.open from a click), from any tab: the page shows in a Peek, and is in
// Today only once the person keeps it (Expand or Split), as in Arc (owner request 2026-12-21). Comes from BrowserWebContentsDelegate::AddNewContents,
// which has no event: ⌘-click makes a background tab and keeps doing so, and ⌘⇧-click, which Chromium gives the same disposition as a plain click,
// keeps making a tab too, so ⌘ held when the page arrives is a fact. A popup (window.open with a size, a sign-in) and a new window stay as Chromium
// makes them. In the window of a script's throwaway session nothing opens in a Peek: a Peek is no tab, so the script could neither list nor read the page.
struct PeekNewTabFacts {
  bool foreground_tab = false;  // WindowOpenDisposition::kNewForegroundTab
  bool user_gesture = false;
  bool command_held = false;
  bool http = false;  // The page's URL is http(s).
  bool script_session = false;  // A throwaway session's window (IsScriptContext).
  bool setting = true;  // crescent.peek.new_tabs
};

inline PeekTrigger DecideNewTabPeek(const PeekNewTabFacts& f) {
  if (!f.setting || f.script_session || !f.http || !f.foreground_tab || !f.user_gesture || f.command_held) return PeekTrigger::kNone;
  return PeekTrigger::kNewTab;
}

// Where "Open as Tab" puts the page, among the unpinned tabs: beside its
// source, after the source's split (`split_end`: one past its last pane, or
// -1), or at the top of Today for a pin. The tab joins the source's group.
inline int PeekPromoteIndex(bool source_pinned, int source_index, int split_end, int first_unpinned) {
  if (source_pinned) return first_unpinned;
  return std::max(source_index + 1, split_end);
}

// Split (the card's third button): the Peek's page joins its source in a split view in Today. A Today tab: the page goes beside it as a split of
// the two. A page of a split with room left: it joins that split, after its last pane. A pin or a Favorite stays where it is, with its page loaded
// (the lifecycle unloads it later as any pin): a copy of its page goes to the top of Today, with the Peek's page beside it as a split. A full
// split has no room: the button is off.
enum class PeekSplitPlace { kNone, kBesideSource, kIntoSplit, kCopyOfPin };
inline PeekSplitPlace PeekSplitFor(bool source_pinned, int split_panes) {
  if (source_pinned) return PeekSplitPlace::kCopyOfPin;
  if (split_panes < 2) return PeekSplitPlace::kBesideSource;
  return split_panes < kMaxSplitPanes ? PeekSplitPlace::kIntoSplit : PeekSplitPlace::kNone;
}

// The site two URLs are compared by: the registrable domain (with private
// registries), or the host itself when it has none (an IP address,
// localhost), so two different IPs aren't one site. Lower case.
inline std::string PeekSite(std::string_view host, std::string_view domain_and_registry) {
  return base::ToLowerASCII(domain_and_registry.empty() ? host : domain_and_registry);
}


// ------------------------------------------------------------ size and dim --

// How much of the page a Peek covers (Settings › Tabs › Peek), and how much
// the page behind it is darkened. The middle values are what Peek has always
// looked like.
enum class PeekSize { kCompact = 0, kStandard = 1, kLarge = 2 };
enum class PeekDim { kNone = 0, kLight = 1, kStandard = 2, kStrong = 3 };
inline constexpr int kDefaultPeekSize = static_cast<int>(PeekSize::kStandard);
inline constexpr int kDefaultPeekDim = static_cast<int>(PeekDim::kStandard);

inline PeekSize PeekSizeFromInt(int value) {
  return value == static_cast<int>(PeekSize::kCompact) ? PeekSize::kCompact
         : value == static_cast<int>(PeekSize::kLarge) ? PeekSize::kLarge
                                                       : PeekSize::kStandard;
}
inline PeekDim PeekDimFromInt(int value) {
  return value == static_cast<int>(PeekDim::kNone)    ? PeekDim::kNone
         : value == static_cast<int>(PeekDim::kLight)  ? PeekDim::kLight
         : value == static_cast<int>(PeekDim::kStrong) ? PeekDim::kStrong
                                                       : PeekDim::kStandard;
}

// The band of the page that stays visible around the card, as insets (top and
// bottom, left and right) of the page area. Standard is a twenty-fifth of the
// height and a twentieth of the width, at least 20 and 24; Large keeps less of
// the page, Compact more. A page too small for the card gets no inset that
// would leave it nothing.
struct PeekMargins {
  int vertical = 0, horizontal = 0;
  bool operator==(const PeekMargins&) const = default;
};
inline PeekMargins PeekCardMargins(PeekSize size, int width, int height) {
  PeekMargins margins;
  switch (size) {
    case PeekSize::kCompact:
      margins = {std::max(40, height / 10), std::max(48, width / 6)};
      break;
    case PeekSize::kLarge:
      margins = {std::max(10, height / 60), std::max(12, width / 60)};
      break;
    case PeekSize::kStandard:
      margins = {std::max(20, height / 25), std::max(24, width / 20)};
      break;
  }
  // Never more than a third of the area each side, so the card keeps a third.
  margins.vertical = std::min(margins.vertical, std::max(0, height / 3));
  margins.horizontal = std::min(margins.horizontal, std::max(0, width / 3));
  return margins;
}

// The darkening over the page: none, about a sixth, about a third (as it has
// been), about half; as an alpha out of 255.
inline uint8_t PeekScrimAlpha(PeekDim dim) {
  switch (dim) {
    case PeekDim::kNone: return 0;
    case PeekDim::kLight: return 0x2C;
    case PeekDim::kStrong: return 0x80;
    case PeekDim::kStandard: break;
  }
  return 0x57;
}


// ------------------------------------------------------------ the buttons --

// Arc's buttons: Close, Expand (Open as Tab) and Split, round, one under the other outside the card's top trailing corner. The card leaves room
// for them: a trailing margin narrower than the column takes the rest from the card's width.
inline constexpr int kPeekButtonSize = 28;
inline constexpr int kPeekButtonGap = 8;
inline constexpr int kPeekButtonColumn = kPeekButtonSize + 2 * kPeekButtonGap;
inline constexpr int kPeekButtonCount = 3;

inline gfx::Rect PeekCardBesideButtons(const gfx::Rect& card, const gfx::Rect& area) {
  const int room = area.right() - card.right();
  if (room >= kPeekButtonColumn) return card;
  gfx::Rect fitted = card;
  fitted.set_width(std::max(0, card.width() - (kPeekButtonColumn - room)));
  return fitted;
}

// Button `index` (0 Close, 1 Expand, 2 Split) beside `card`.
inline gfx::Rect PeekButtonBounds(const gfx::Rect& card, int index) {
  return gfx::Rect(card.right() + kPeekButtonGap, card.y() + index * (kPeekButtonSize + kPeekButtonGap), kPeekButtonSize,
                   kPeekButtonSize);
}

// ----------------------------------------------------- growing from the link --

// A Peek opens from where the link was clicked: a small chip there grows into the card while the page behind darkens
// (and the card's header and page appear once it has grown). The click is where the pointer was when the Peek opened.
inline constexpr base::TimeDelta kPeekGrowDuration = base::Milliseconds(220);
inline constexpr int kPeekChipWidth = 56;
inline constexpr int kPeekChipHeight = 22;

// The chip the card starts as: centred on `click`, kept inside `area`. Empty when the click isn't inside the area (a link
// followed from the keyboard, with the pointer elsewhere): then the card just appears.
inline gfx::Rect PeekGrowOrigin(const gfx::Point& click, const gfx::Rect& area) {
  if (area.IsEmpty() || !area.Contains(click)) return gfx::Rect();
  gfx::Rect chip(click.x() - kPeekChipWidth / 2, click.y() - kPeekChipHeight / 2, kPeekChipWidth, kPeekChipHeight);
  chip.AdjustToFit(area);
  return chip;
}

// The card's rectangle `progress` (0 to 1, already eased) of the way from the chip to its place.
inline gfx::Rect PeekGrowRect(const gfx::Rect& origin, const gfx::Rect& card, double progress) {
  if (origin.IsEmpty()) return card;
  const double t = std::clamp(progress, 0.0, 1.0);
  const auto mix = [t](int from, int to) { return from + static_cast<int>(std::lround((to - from) * t)); };
  return gfx::Rect(mix(origin.x(), card.x()), mix(origin.y(), card.y()), mix(origin.width(), card.width()),
                   mix(origin.height(), card.height()));
}

// The darkening behind, coming up with the card.
inline uint8_t PeekGrowScrimAlpha(uint8_t alpha, double progress) {
  return static_cast<uint8_t>(std::lround(alpha * std::clamp(progress, 0.0, 1.0)));
}

}  // namespace crescent
