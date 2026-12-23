// Copyright 2026 Crescent Authors. MIT License.
// Appearance expansion, part 2 (port plan later backlog; the Crest study's
// Appearance row): how many Favorites sit in a row of the sidebar, and
// whether tabs that aren't loaded are drawn dimmer. Both are per Profile.
// Part 3: how tall the sidebar's rows are and how far apart, and which edge
// of the window the sidebar sits on. Tested in theme_smoke
// (TAB_APPEARANCE_PASS). Applied by the pinned tab container (Favorites grid),
// TabView (dimming), the layout constants and the tab containers (row height
// and gap) and the browser view's layout (the edge).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

#include "base/component_export.h"

namespace crescent {

// Favorites per row of the expanded sidebar: three or four, as Arc has it (never more: the owner capped it at four). The grid shrinks to fewer when
// the sidebar is too narrow for tiles of the minimum size. Fewer Favorites than that share the row evenly (sidebar_header_policy.h).
inline constexpr char kFavoriteColumnsPref[] = "crescent.appearance.favorite_columns";
inline constexpr int kDefaultFavoriteColumns = 4;
inline constexpr int kMaxFavoriteColumns = 4;
inline constexpr std::array<int, 2> kFavoriteColumnChoices = {3, 4};

// A stored value as a choice: one above the most (5 or 6 from before the cap, or anything larger) is the most; anything else that isn't a choice is
// the default.
inline int ParseFavoriteColumns(int value) {
  if (value > kMaxFavoriteColumns) return kMaxFavoriteColumns;
  return std::ranges::find(kFavoriteColumnChoices, value) != kFavoriteColumnChoices.end()
             ? value
             : kDefaultFavoriteColumns;
}

// The columns to lay Favorites out in: `wanted` (a stored value), as many as
// fit `full_width` with `gap` between and tiles of at least `min_tile`, and
// at least one. Collapsed: one per row.
inline int FavoriteColumns(int wanted, bool collapsed, int full_width, int gap, int min_tile) {
  if (collapsed) return 1;
  int columns = ParseFavoriteColumns(wanted);
  if (full_width > 0 && min_tile > 0)
    columns = std::min(columns, std::max(1, (full_width + gap) / (min_tile + gap)));
  return std::max(1, columns);
}

// Tabs that aren't loaded (a pin's unloaded copy, a tab put to sleep) are
// drawn at this opacity when the setting is on.
inline constexpr char kDimUnloadedPref[] = "crescent.appearance.dim_unloaded";
inline constexpr uint8_t kDimmedTabAlpha = 150;

inline uint8_t UnloadedTabAlpha(bool dim_setting, bool unloaded, bool selected) {
  return dim_setting && unloaded && !selected ? kDimmedTabAlpha : 255;
}

// Whether a tab counts as not loaded: a pin kept unloaded, one stashed, a tab
// put to sleep, or one restored without loading that still waits. The pages of
// a split view share one row, so one of them is dimmed only when every page of
// it is closed to its saved page (`split_closed`).
inline bool TabIsUnloaded(bool split, bool split_closed, bool pin_unloaded, bool stashed, bool discarded,
                          bool needs_reload) {
  if (split) return split_closed;
  return pin_unloaded || stashed || discarded || needs_reload;
}

// ------------------------------------------------- row size, spacing, edge --

// Per Profile: how tall the sidebar's rows are (tabs, pins, folders): Compact,
// Default (Arc's 34 pt) or Large; how much room there is between them; and
// which edge the sidebar is on. Every row of the sidebar reads the same
// metrics (SidebarRowHeight, SidebarRowGap), set when a window starts and
// whenever Settings changes one.
inline constexpr char kTabScalePref[] = "crescent.appearance.tab_scale";
inline constexpr char kTabSpacingPref[] = "crescent.appearance.tab_spacing";
inline constexpr char kSidebarSidePref[] = "crescent.appearance.sidebar_side";
inline constexpr int kDefaultTabScale = 1;    // Compact 0, Default 1, Large 2
inline constexpr int kDefaultTabSpacing = 1;  // Tight 0, Default 1, Roomy 2
inline constexpr int kDefaultSidebarSide = 0;  // Left 0, Right 1
inline constexpr std::array<int, 3> kTabRowHeights = {30, 34, 40};
inline constexpr std::array<int, 3> kTabRowGaps = {0, 2, 6};

// A stored value as one of the three choices; anything else is the default.
inline int ParseTabChoice(int value, int fallback) {
  return value >= 0 && value <= 2 ? value : fallback;
}
inline int ParseTabScale(int value) { return ParseTabChoice(value, kDefaultTabScale); }
inline int ParseTabSpacing(int value) { return ParseTabChoice(value, kDefaultTabSpacing); }
inline bool SidebarOnRight(int value) { return value == 1; }

inline int TabRowHeightFor(int scale) { return kTabRowHeights[static_cast<size_t>(ParseTabScale(scale))]; }
// A pinned row is two points shorter, as it has been.
inline int PinnedRowHeightFor(int scale) { return TabRowHeightFor(scale) - 2; }
inline int TabRowGapFor(int spacing) { return kTabRowGaps[static_cast<size_t>(ParseTabSpacing(spacing))]; }

// The metrics the sidebar's rows use now. One set for the whole app: the
// Profile of the window in front decides (a window applies its Profile's
// settings when it starts, when one changes and when it comes to the front).
struct SidebarMetrics {
  int row_height = 34;
  int pinned_height = 32;
  int row_gap = 2;
  bool on_right = false;
  bool operator==(const SidebarMetrics&) const = default;
};
// Defined in tab_appearance.cc, a library of its own in a development build: the layout constants are linked into more than one shared library (browser_ui_views and chrome), and on Windows each
// would have its own copy of a static in this header.
COMPONENT_EXPORT(CRESCENT_TAB_APPEARANCE) SidebarMetrics& CurrentSidebarMetrics();
// Builds rows with a given set of metrics for a moment (a window of one Profile rebuilding while another
// Profile's window is in front), then puts the shared ones back.
class ScopedSidebarMetrics {
 public:
  explicit ScopedSidebarMetrics(const SidebarMetrics& metrics) : saved_(CurrentSidebarMetrics()) {
    CurrentSidebarMetrics() = metrics;
  }
  ScopedSidebarMetrics(const ScopedSidebarMetrics&) = delete;
  ScopedSidebarMetrics& operator=(const ScopedSidebarMetrics&) = delete;
  ~ScopedSidebarMetrics() { CurrentSidebarMetrics() = saved_; }

 private:
  SidebarMetrics saved_;
};
inline int SidebarRowHeight() { return CurrentSidebarMetrics().row_height; }
inline int SidebarPinnedHeight() { return CurrentSidebarMetrics().pinned_height; }
inline int SidebarRowGap() { return CurrentSidebarMetrics().row_gap; }
inline bool SidebarIsOnRight() { return CurrentSidebarMetrics().on_right; }
// The metrics a Profile's three settings make (nothing else changes).
inline SidebarMetrics SidebarMetricsFor(int scale, int spacing, int side) {
  return SidebarMetrics{TabRowHeightFor(scale), PinnedRowHeightFor(scale), TabRowGapFor(spacing), SidebarOnRight(side)};
}
// Whether setting these changed anything (the views then lay out again).
inline bool SetSidebarMetrics(int scale, int spacing, int side) {
  const SidebarMetrics next = SidebarMetricsFor(scale, spacing, side);
  SidebarMetrics& now = CurrentSidebarMetrics();
  const bool changed = !(now == next);
  now = next;
  return changed;
}
// Which window may write the shared metrics. settings.toml (or Settings) can change one Profile's values and tell every Profile's windows in the order the
// Profiles were opened, so "the last window told" must not decide: only a window of the Profile in front does (`now_in_front`: it has just come to the front;
// `front_exists`: some window is in front; `same_profile_as_front`). Every other window works out its own metrics and builds its rows with those.
inline bool MaySetSharedSidebarMetrics(bool now_in_front, bool front_exists, bool same_profile_as_front) {
  return now_in_front || !front_exists || same_profile_as_front;
}

}  // namespace crescent
