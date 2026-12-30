// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <algorithm>
#include <optional>
namespace crescent {
// With no Favorites the top of the sidebar shows Arc's "Drag to add
// Favorites" card (it is also where a drag starts the grid). Once the card is
// dismissed only a little space is left; a tab dragged over the sidebar brings
// the card back for as long as the drag lasts, as Arc does, so it can still be
// dropped there to start the grid (or lower, among the pinned rows).
inline constexpr int kEmptyFavoritesRowHeight = 116;
inline constexpr int kDismissedFavoritesRowHeight = 8;
inline constexpr int kEmptyFavoritesMinDropBand = 32;
inline constexpr int EmptyFavoritesHeight(bool vertical, bool collapsed, int favorites,
                                          bool hint_dismissed = false) {
  if (!vertical || collapsed || favorites != 0) return 0;
  return hint_dismissed ? kDismissedFavoritesRowHeight : kEmptyFavoritesRowHeight;
}
inline constexpr bool IsInEmptyFavoritesRow(int x, int y, int width,
                                            int band = kEmptyFavoritesRowHeight) {
  const int height = band > kEmptyFavoritesMinDropBand ? band : kEmptyFavoritesMinDropBand;
  return x >= 0 && x < width && y >= 0 && y < height;
}

// The Favorites grid: tiles this tall and this far apart.
inline constexpr int kFavoriteTileHeight = 44;
inline constexpr int kFavoriteTileGap = 4;
// Between the grid and the pinned rows under it.
inline constexpr int kFavoritesRowsGap = 3 * kFavoriteTileGap;
// How far past the Favorites area a drag that is in it goes before it has left.
inline constexpr int kFavoritesDragSlack = 8;
inline constexpr int FavoriteGridHeight(int favorites, int columns) {
  if (favorites <= 0) return 0;
  const int rows = (favorites + std::max(1, columns) - 1) / std::max(1, columns);
  return rows * kFavoriteTileHeight + (rows - 1) * kFavoriteTileGap;
}
// A tile's top left corner in the grid.
struct FavoriteTilePlace {
  int x = 0;
  int y = 0;
};

// The grid as Arc lays it out: at most `max_columns` tiles to a row. A grid of fewer tiles than that is one row whose tiles share the whole width
// evenly (one tile: all of it, two: halves, three: thirds); with `max_columns` tiles or more it is `max_columns` equal columns and more rows. The
// tiles show the favicon only, whatever their width.
inline constexpr int FavoriteColumnsFor(int count, int max_columns) {
  return std::clamp(count, 1, std::max(1, max_columns));
}
struct FavoriteTile {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = kFavoriteTileHeight;
  constexpr bool operator==(const FavoriteTile&) const = default;
};
// The `slot`th tile (reading order) of a grid of `count` tiles that has `full_width` to spread: column edges are rounded from the whole width, so the
// columns differ by at most one pixel and the last one ends exactly at `full_width`.
inline constexpr FavoriteTile FavoriteTileAt(int slot, int count, int max_columns, int full_width) {
  const int columns = FavoriteColumnsFor(count, max_columns);
  const int slot_in_row = std::max(0, slot) % columns;
  const long long unit = std::max(0, full_width) + kFavoriteTileGap;
  const int left = static_cast<int>(unit * slot_in_row / columns);
  const int right = static_cast<int>(unit * (slot_in_row + 1) / columns) - kFavoriteTileGap;
  return {left, (std::max(0, slot) / columns) * (kFavoriteTileHeight + kFavoriteTileGap), std::max(0, right - left), kFavoriteTileHeight};
}
// Where the tile that is `index`th among those already in the grid (reading order, the drag's new tiles not counted) sits in the grid the layout makes
// when a drag opens `new_tiles` slots from `gap` on (-1: none): from the gap on, the tiles make room.
inline constexpr int FavoriteLayoutSlot(int index, int gap, int new_tiles) {
  return gap >= 0 && index >= gap ? index + new_tiles : index;
}
// The slot of a grid of `count` tiles that the point (`x`, `y`, in the grid's own coordinates, left to right) is in: the tile that holds it, or the
// nearest one past an edge. At most `last_slot` (a dragged tile goes no further than the end of the tiles that stay).
inline constexpr int FavoriteSlotAt(int count, int max_columns, int full_width, int last_slot, int x, int y) {
  const int columns = FavoriteColumnsFor(count, max_columns);
  const int rows = std::max(1, (std::max(1, count) + columns - 1) / columns);
  const int row = y < 0 ? 0 : std::min(rows - 1, y / (kFavoriteTileHeight + kFavoriteTileGap));
  int column = columns - 1;
  for (int c = 0; c < columns; ++c) {
    const FavoriteTile tile = FavoriteTileAt(c, count, max_columns, full_width);
    // The gap after a tile belongs to it.
    if (x < tile.x + tile.width + kFavoriteTileGap) {
      column = c;
      break;
    }
  }
  return std::clamp(row * columns + column, 0, std::max(0, last_slot));
}
// The Favorites area while tabs are dragged. It is settled once, from what the
// drag holds, and never from what the area shows: otherwise a drag resizes it,
// tests the pointer against the new size and resizes it back, on every move.
struct FavoritesDrag {
  int others = 0;        // Favorites that are not being dragged.
  int dropped = 0;       // Favorites a drop into the area leaves.
  int columns = 1;
  int away_grid = 0;     // The grid's height while the drag is not in the area;
                         // 0: the empty card, or the band left of it.
  int over_grid = 0;     // While it is: the grid the drop leaves.
  int empty_height = 0;  // The card or the band.
  int enter_above = 0;   // A pointer above this y comes in,
  int stay_above = 0;    // and one that is in stays while above this one.
  bool entered = false;
  int brings = 0;        // Tiles the drag brings of its own to the grid (rows that are not Favorites yet).
  int gap = -1;          // While it is in the area: the slot those tiles would take (the tiles from it on make room); -1 none.
  int pointer_y = 0;     // Where the drag last was.
  // The closed card came back for this drag: it covers rows a drag may start
  // on, so the area takes the pointer only once it has moved up toward the
  // card from where the drag was first seen (or into the band a drop always
  // had). A pinned row picked up under the card stays a row until then.
  bool card_returned = false;
  int first_y = -1;      // Where the drag was first seen; -1: not yet.

  // Whether the pointer is the area's, given whether it was.
  constexpr bool Contains(int x, int y, int width) const {
    const int slack = entered ? kFavoritesDragSlack : 0;
    if (!(x >= -slack && x < width + slack && y >= -slack &&
          y < (entered ? stay_above : enter_above))) {
      return false;
    }
    return entered || !card_returned || y < kEmptyFavoritesMinDropBand ||
           (first_y >= 0 && y <= first_y - kFavoritesDragSlack);
  }
  // Follows the pointer; true when that changes what the area shows.
  constexpr bool MoveTo(int x, int y, int width) {
    if (first_y < 0) first_y = y;
    const bool was = entered;
    entered = Contains(x, y, width);
    pointer_y = y;
    if (!entered) gap = -1;
    return entered != was;
  }
  // The slot the tiles the drag brings would take, with the pointer at (`x`, `y`) in the area, given `full_width` for the grid: the tile it is over
  // among the grid as it would be (the tiles that stay and the new ones), no further than the end of the tiles that stay. The cells do not depend on
  // where the gap is, so a gap that opens under the pointer does not move the answer. True when the slot changed.
  constexpr bool FollowGap(int x, int y, int full_width) {
    // The grid as the layout has it: every tile of the drop (the Favorites that stay, any dragged along with the new ones, and the new ones), with the
    // slot no further than the end of the tiles already there.
    const int slot = entered && brings > 0 ? FavoriteSlotAt(dropped, columns, full_width, dropped - brings, x, y) : -1;
    const bool changed = slot != gap;
    gap = slot;
    return changed;
  }
  constexpr int GridHeight() const { return entered ? over_grid : away_grid; }
  // The height the area shows.
  constexpr int Height() const { return GridHeight() ? GridHeight() : empty_height; }
  // While the area has a dragged tile, its slot is picked from a y in the held
  // grid, no lower than the last row's top: the pinned rows moved up under a
  // pointer that is still the Favorites'.
  constexpr int ClampTileY(int y) const {
    return std::clamp(y, 0, std::max(0, over_grid - kFavoriteTileHeight));
  }
  // The `slot`th tile of the grid, in reading order.
  constexpr FavoriteTilePlace Slot(int slot, int tile_width) const {
    return {(slot % columns) * (tile_width + kFavoriteTileGap),
            (slot / columns) * (kFavoriteTileHeight + kFavoriteTileGap)};
  }
  // Where a dragged Favorite's tile is drawn: while the area has a pointer that
  // is below the grid, down where the pinned rows moved up to, in its own
  // `slot`, where a drop leaves it. nullopt: it follows the pointer, as it does
  // in the grid's rows and outside the area.
  constexpr std::optional<FavoriteTilePlace> DraggedTile(int slot, int tile_width) const {
    if (!entered || pointer_y < over_grid) return std::nullopt;
    return Slot(slot, tile_width);
  }
  // Where the dragged Favorite's tile is held (DraggedTile), with its width as the grid of the held drag gives it.
  constexpr std::optional<FavoriteTile> DraggedTileRect(int slot, int full_width) const {
    if (!DraggedTile(slot, 0)) return std::nullopt;
    return FavoriteTileAt(slot, dropped, columns, full_width);
  }
  // The first of the dashed tiles, with `favorites` Favorites there now: one
  // that closed during the drag leaves no hole before them.
  constexpr int FirstNewSlot(int favorites) const { return std::min(others, favorites); }
};
// Where a tile the area has may be dropped. `slot` counts the places among the
// tabs not dragged, the `favorites` Favorites first: it goes no further than
// before the first pinned row, whatever that row's own halves would say.
inline constexpr int ClampFavoriteSlot(int slot, int favorites) { return std::min(slot, favorites); }
// The top of the pinned container. The layout and the minimum size both take it
// from here, so that they cannot disagree about a held grid or the card.
struct FavoritesArea {
  int held = 0;  // The grid's height settled for a drag; 0: none is held.
  int card = 0;  // Else the empty card or the band left of it; 0 with Favorites.
  constexpr bool ShowsCard() const { return card == kEmptyFavoritesRowHeight; }
  // Where the pinned rows begin under an area with no tiles of its own.
  constexpr int RowsStart() const { return held ? held + kFavoritesRowsGap : card; }
  // Under a held grid whose tiles reach `tiles_bottom`: Favorites that came
  // during the drag push the grid's end and the rows down.
  constexpr int GridBottom(int tiles_bottom) const { return std::max(tiles_bottom, held); }
  constexpr int RowsStartUnder(int tiles_bottom) const { return GridBottom(tiles_bottom) + kFavoritesRowsGap; }
  // Of `tabs` pins, those that need room of their own: a held grid is already
  // all the room of the `favorites` among them.
  constexpr int TabsUnder(int tabs, int favorites) const { return held ? std::max(0, tabs - favorites) : tabs; }
  // The container's least height, `rows` being the least of what follows.
  constexpr int MinimumHeight(int rows) const { return RowsStart() + rows; }
};
// `empty_height`: EmptyFavoritesHeight() for the Favorites there are now. A
// drag shows the card it settled on (the whole card, even after it was closed).
inline constexpr FavoritesArea ArrangeFavoritesArea(const FavoritesDrag* drag, int empty_height) {
  const int held = drag ? drag->GridHeight() : 0;
  if (held) return {held, 0};
  return {0, drag && empty_height ? std::max(empty_height, drag->empty_height) : empty_height};
}
// A drag of `dragged` tabs over an expanded sidebar that had `favorites`
// Favorites when it began, `dragged_favorites` of them among the dragged.
inline constexpr FavoritesDrag StartFavoritesDrag(int favorites, int dragged, int dragged_favorites,
                                                  int columns, bool hint_dismissed = false) {
  FavoritesDrag drag;
  drag.columns = std::max(1, columns);
  drag.others = std::max(0, favorites - dragged_favorites);
  drag.dropped = drag.others + dragged;
  drag.brings = std::max(0, dragged - dragged_favorites);
  // The only Favorite, dragged out, keeps its row until the drag ends: the card
  // would push everything under the pointer down.
  drag.away_grid = FavoriteGridHeight(drag.others ? drag.others : std::min(1, dragged_favorites), columns);
  drag.over_grid = FavoriteGridHeight(drag.dropped, columns);
  // The whole card, also when it was closed: a drag brings it back (owner,
  // 2026-12-09, as in Arc); `hint_dismissed` only sizes the area at rest.
  drag.empty_height = EmptyFavoritesHeight(true, false, 0);
  drag.card_returned = hint_dismissed && favorites == 0;
  drag.enter_above = drag.away_grid ? drag.away_grid + kFavoriteTileGap + 1
                                    : std::max(drag.empty_height, kEmptyFavoritesMinDropBand);
  // The larger of what the area was and what it becomes.
  drag.stay_above = std::max(drag.enter_above, drag.over_grid + kFavoriteTileGap + 1) + kFavoritesDragSlack;
  // A Favorite's drag begins in the area.
  drag.entered = dragged_favorites > 0;
  return drag;
}
// The same for a drag that moves nothing until its drop (the sidebar's drag by the insertion line, and every drag on a card of the Spaces page): the
// dragged Favorites are brought like any other tab. Out of the area their tiles keep their places, so the grid is as tall as it was; in it their
// tiles are taken out and slots are opened for all that is dragged.
inline constexpr FavoritesDrag StartFavoritesLineDrag(int favorites, int dragged, int dragged_favorites,
                                                      int columns, bool hint_dismissed = false) {
  FavoritesDrag drag = StartFavoritesDrag(favorites, dragged, dragged_favorites, columns, hint_dismissed);
  drag.brings = dragged;
  drag.away_grid = FavoriteGridHeight(favorites, columns);
  const int rest = drag.away_grid ? drag.away_grid : drag.empty_height;
  drag.enter_above = std::max(drag.enter_above, rest + kFavoriteTileGap + 1);
  drag.stay_above = std::max(drag.stay_above, drag.enter_above + kFavoritesDragSlack);
  return drag;
}
}
