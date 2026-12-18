// Copyright 2026 Crescent Authors. MIT License.
// Where tabs dragged in the sidebar land, beyond Chromium's own reordering:
// on a folder (they join it), on a page's row (a single dragged page joins it
// in a split view, sidebar_row_drop.h) or on a Space icon (they move to that
// Space). The sidebar offers drop zones; the one under the pointer wins by
// specificity (a Space icon, then a folder or a row), then by nesting depth
// (the innermost), then by size (the smaller). A folder and a row leave a band
// along their top and bottom to reordering, so the rows just before and after
// can still be reached: a collapsed folder's header row nests only in its
// middle half, as in Arc. Pure; unit-tested in sidebar_policy_smoke.
#pragma once
#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"

namespace crescent {

// kJoin: a page's row; a drop onto it joins the dragged page to it. kFull: a
// split view of four, which takes nothing. Rows rank with folders, so a row
// inside an open folder (one level deeper) wins over the folder in its middle
// band.
enum class SidebarDropKind { kJoin = 1, kFolder = 2, kSpace = 3, kFull = 4 };
inline int SidebarDropRank(SidebarDropKind kind) {
  return kind == SidebarDropKind::kSpace ? 3 : 2;
}

struct SidebarDropZone {
  SidebarDropKind kind = SidebarDropKind::kFolder;
  gfx::Rect rect;  // Screen coordinates, clipped to what shows.
  int depth = 0;   // Folders: 0 at the top of a Space.
  int edge = 0;    // The band along the top and bottom left to reordering.
  std::string id;  // The folder's or Space's id.
  // kJoin and kFull: the row's name (what a full split view shows), and the
  // whole row on screen (`rect` is clipped to what shows of it; the preview is
  // drawn from the whole row).
  std::u16string row_name;
  gfx::Rect row;
  friend bool operator==(const SidebarDropZone&, const SidebarDropZone&) = default;
};

// A folder's band is a quarter of a row; never more than a quarter of the zone.
inline int SidebarDropEdge(int row_height) {
  return std::max(0, row_height / 4);
}

inline bool SidebarDropZoneContains(const SidebarDropZone& zone, const gfx::Point& point) {
  gfx::Rect inner = zone.rect;
  inner.Inset(gfx::Insets::VH(std::clamp(zone.edge, 0, zone.rect.height() / 4), 0));
  return !inner.IsEmpty() && inner.Contains(point);
}

// The zone `point` drops into, if any.
inline std::optional<size_t> ResolveSidebarDrop(const std::vector<SidebarDropZone>& zones,
                                                const gfx::Point& point) {
  std::optional<size_t> best;
  for (size_t i = 0; i < zones.size(); ++i) {
    if (zones[i].id.empty() || !SidebarDropZoneContains(zones[i], point)) continue;
    if (!best) {
      best = i;
      continue;
    }
    const auto& a = zones[i];
    const auto& b = zones[*best];
    const auto area = [](const gfx::Rect& r) { return static_cast<long long>(r.width()) * r.height(); };
    const int rank_a = SidebarDropRank(a.kind), rank_b = SidebarDropRank(b.kind);
    if (rank_a != rank_b ? rank_a > rank_b : a.depth != b.depth ? a.depth > b.depth : area(a.rect) < area(b.rect))
      best = i;
  }
  return best;
}

}  // namespace crescent
