// Copyright 2026 Crescent Authors. MIT License.
#include <iostream>
#include <vector>
#include "base/at_exit.h"
#include "base/check.h"
#include "base/check_op.h"
#include "crescent/sidebar_header_policy.h"
#include "crescent/split_row.h"
#include "crescent/site_preview_policy.h"
namespace {
// The Favorites area during a drag. In these, 240 is the sidebar's width, four
// tiles go in a row unless said, a row of tiles is 44 tall and two are 92.
using crescent::FavoritesDrag;
using crescent::StartFavoritesDrag;

// The height the area shows with the pointer moved to `y`.
int HeightAt(FavoritesDrag& drag, int y, int x = 120) {
  drag.MoveTo(x, y, 240);
  return drag.Height();
}
// Pixel by pixel from `from` to `to`, each way, resting twice on every point and
// wobbling by one: the area shows `height` throughout.
void CheckSteady(FavoritesDrag drag, int from, int to, int height) {
  for (int y = from; y <= to; ++y) {
    for (int at : {y, y, y > from ? y - 1 : y, y, y < to ? y + 1 : y, y}) CHECK_EQ(HeightAt(drag, at), height);
  }
  for (int y = to; y >= from; --y) CHECK_EQ(HeightAt(drag, y), height);
}

// One change on the way in, none after it, wherever the drag came from.
void CheckOneChangeThroughTheCard() {
  FavoritesDrag drag = StartFavoritesDrag(0, 1, 0, 4);
  int changes = 0;
  for (int y = 300, shown = drag.Height(); y >= 0; --y) {
    const int height = HeightAt(drag, y);
    changes += height != shown;
    shown = height;
  }
  CHECK_EQ(changes, 1);
  CheckSteady(drag, 0, 123, 44);
}
void CheckEmptyBecomesOneRow() {
  FavoritesDrag drag = StartFavoritesDrag(0, 1, 0, 4);
  CHECK_EQ(drag.Height(), 116);
  CHECK_EQ(HeightAt(drag, 116), 116);
  CHECK_EQ(HeightAt(drag, 90), 44);
  CHECK(drag.entered);
  CheckSteady(drag, 0, 115, 44);
}
void CheckAFullRowAddsOne() {
  FavoritesDrag drag = StartFavoritesDrag(4, 1, 0, 4);
  CHECK_EQ(drag.Height(), 44);
  CHECK_EQ(HeightAt(drag, 60), 44);  // Below the grid: not in yet.
  CHECK_EQ(HeightAt(drag, 20), 92);
  CheckSteady(drag, 0, 104, 92);  // Down into the new row and under it.
  FavoritesDrag two = StartFavoritesDrag(8, 1, 0, 4);
  CHECK_EQ(two.Height(), 92);
  CHECK_EQ(HeightAt(two, 20), 140);
  FavoritesDrag three_wide = StartFavoritesDrag(3, 1, 0, 3);
  CHECK_EQ(HeightAt(three_wide, 20), 92);
  FavoritesDrag pair = StartFavoritesDrag(3, 2, 0, 4);
  CHECK_EQ(HeightAt(pair, 20), 92);
}
void CheckARowWithRoomDoesNotGrow() {
  FavoritesDrag drag = StartFavoritesDrag(3, 1, 0, 4);
  CHECK_EQ(drag.Height(), 44);
  CHECK_EQ(HeightAt(drag, 20), 44);
  CheckSteady(drag, 0, 56, 44);
  CHECK_EQ(HeightAt(drag, 56), 44);
  CHECK(drag.entered);  // The slack under the row is still the Favorites'.
  FavoritesDrag two = StartFavoritesDrag(5, 1, 0, 4);
  CHECK_EQ(HeightAt(two, 20), 92);
  CheckSteady(two, 0, 104, 92);
  CHECK_EQ(HeightAt(two, 104), 92);
  CHECK(two.entered);
}
void CheckLeavingRestoresWithSlack() {
  FavoritesDrag drag = StartFavoritesDrag(0, 1, 0, 4);
  CHECK_EQ(HeightAt(drag, 100), 44);
  CHECK_EQ(HeightAt(drag, 123), 44);  // Past the card, within the slack.
  CHECK_EQ(HeightAt(drag, 124), 116);
  CHECK_EQ(HeightAt(drag, 123), 116);  // Sitting on the border: no flicker.
  CHECK_EQ(HeightAt(drag, 115), 44);
  CHECK_EQ(HeightAt(drag, 116), 44);
  CHECK_EQ(HeightAt(drag, 60, -8), 44);
  CHECK_EQ(HeightAt(drag, 60, -9), 116);
  CHECK_EQ(HeightAt(drag, 60, -1), 116);
  CHECK_EQ(HeightAt(drag, 60, 0), 44);
  CHECK_EQ(HeightAt(drag, 60, 247), 44);
  CHECK_EQ(HeightAt(drag, 60, 248), 116);
  FavoritesDrag full = StartFavoritesDrag(4, 1, 0, 4);
  CHECK_EQ(HeightAt(full, 20), 92);
  CHECK_EQ(HeightAt(full, 104), 92);
  CHECK_EQ(HeightAt(full, 105), 44);
  CHECK_EQ(HeightAt(full, 100), 44);
  CHECK_EQ(HeightAt(full, 48), 92);
}
void CheckADropKeepsTheSize() {
  // What the area showed is what the grid is once the drop is made.
  for (int columns : {3, 4}) {
    for (int favorites = 0; favorites <= 13; ++favorites) {
      FavoritesDrag drag = StartFavoritesDrag(favorites, 1, 0, columns);
      const int after = crescent::FavoriteGridHeight(favorites + 1, columns);
      CHECK_EQ(HeightAt(drag, 20), after);
      // Dropped on the last row's tile, as shown.
      CHECK_EQ(HeightAt(drag, after - 10), after);
      CHECK(drag.entered);
      CHECK_EQ(drag.dropped, favorites + 1);
    }
  }
  CHECK_EQ(crescent::FavoriteGridHeight(0, 4), 0);
  CHECK_EQ(crescent::FavoriteGridHeight(4, 4), 44);
  CHECK_EQ(crescent::FavoriteGridHeight(5, 4), 92);
}
void CheckAReorderAddsNoRow() {
  FavoritesDrag row = StartFavoritesDrag(4, 1, 1, 4);
  CHECK(row.entered);
  CHECK_EQ(row.Height(), 44);
  CheckSteady(row, 0, 56, 44);
  // The Favorite alone on the second row: its row stays while it is in.
  FavoritesDrag second = StartFavoritesDrag(5, 1, 1, 4);
  CHECK_EQ(HeightAt(second, 70), 92);
  CheckSteady(second, 0, 104, 92);
  CHECK_EQ(HeightAt(second, 200), 44);  // Taken out, four are left.
  CHECK_EQ(HeightAt(second, 20), 92);
  // The only Favorite keeps its row out of the area, not the taller card.
  FavoritesDrag only = StartFavoritesDrag(1, 1, 1, 4);
  CHECK_EQ(HeightAt(only, 20), 44);
  CheckSteady(only, 0, 300, 44);
}
// A closed card comes back for a drag (as in Arc): the drag behaves as if it
// had never been closed, and the area shows the whole card while it lasts.
void CheckADragBringsTheClosedCardBack() {
  FavoritesDrag closed = StartFavoritesDrag(0, 1, 0, 4, /*hint_dismissed=*/true);
  FavoritesDrag open = StartFavoritesDrag(0, 1, 0, 4);
  CHECK_EQ(closed.Height(), 116);
  CHECK_EQ(closed.empty_height, open.empty_height);
  CHECK_EQ(closed.enter_above, open.enter_above);
  CHECK_EQ(closed.stay_above, open.stay_above);
  // Coming from below the card (a Today tab, a row further down), it takes the
  // pointer as the open card does.
  closed.first_y = open.first_y = 400;
  for (int y = 300; y >= 0; --y) CHECK_EQ(HeightAt(closed, y), HeightAt(open, y));
  closed.entered = false;
  // The container shows the card during the drag, the band at rest.
  const int band = crescent::EmptyFavoritesHeight(true, false, 0, /*hint_dismissed=*/true);
  CHECK(crescent::ArrangeFavoritesArea(&closed, band).ShowsCard());
  CHECK(!crescent::ArrangeFavoritesArea(nullptr, band).ShowsCard());
  CHECK_EQ(crescent::ArrangeFavoritesArea(nullptr, band).card, 8);
  // In the card, the grid's first tile; a drop there starts the grid.
  CHECK(closed.MoveTo(10, 30, 240));
  CHECK_EQ(crescent::ArrangeFavoritesArea(&closed, band).held, 44);
  // A pinned row picked up where the card now shows stays a row: released
  // without moving toward the card, it is not a Favorite.
  FavoritesDrag row = StartFavoritesDrag(0, 1, 0, 4, /*hint_dismissed=*/true);
  CHECK(!row.MoveTo(120, 80, 240));
  CHECK(!row.entered);
  CHECK(!row.MoveTo(120, 85, 240));  // Down, or still: still a row.
  CHECK(!row.entered);
  CHECK(row.MoveTo(120, 70, 240));   // Up toward the card: now the card's.
  CHECK(row.entered);
  // The band a drop always had takes it at once.
  FavoritesDrag top = StartFavoritesDrag(0, 1, 0, 4, /*hint_dismissed=*/true);
  CHECK(top.MoveTo(120, 20, 240));
  // With Favorites there is no card, closed or not.
  FavoritesDrag some = StartFavoritesDrag(2, 1, 0, 4, /*hint_dismissed=*/true);
  CHECK(!crescent::ArrangeFavoritesArea(&some, 0).ShowsCard());
}
// The pointer at rest never changes the area: no feedback from the size.
void CheckAStillPointerSettles() {
  for (int favorites = 0; favorites <= 9; ++favorites) {
    for (int dragged_favorites = 0; dragged_favorites <= (favorites ? 1 : 0); ++dragged_favorites) {
      for (bool dismissed : {false, true}) {
        FavoritesDrag drag = StartFavoritesDrag(favorites, 1, dragged_favorites, 4, dismissed);
        for (int y = 0; y <= 300; ++y) {
          const int height = HeightAt(drag, y);
          CHECK_EQ(HeightAt(drag, y), height);
          CHECK_EQ(HeightAt(drag, y), height);
        }
      }
    }
  }
}
// The container's top: the layout and the minimum size both ask for it. The
// last argument is the card's height as the Favorite flags have it, and 30 is
// the least of the pinned rows.
using crescent::ArrangeFavoritesArea;
using crescent::FavoritesArea;
void CheckAHeldGridSetsTheMinimum() {
  // A Today tab over the empty card: the flags still say there are no Favorites.
  FavoritesDrag drag = StartFavoritesDrag(0, 1, 0, 4);
  CHECK_EQ(ArrangeFavoritesArea(&drag, 116).MinimumHeight(30), 146);  // Not in yet.
  drag.MoveTo(120, 20, 240);
  const FavoritesArea area = ArrangeFavoritesArea(&drag, 116);
  CHECK(!area.ShowsCard());
  CHECK_EQ(area.card, 0);
  CHECK_EQ(area.RowsStart(), 56);
  CHECK_EQ(area.MinimumHeight(0), area.RowsStart());
  CHECK_EQ(area.MinimumHeight(30), 86);
  // A reorder with nothing but Favorites: the held grid is all there is.
  FavoritesDrag reorder = StartFavoritesDrag(5, 1, 1, 4);
  const FavoritesArea grid = ArrangeFavoritesArea(&reorder, 0);
  CHECK_EQ(grid.TabsUnder(5, 5), 0);
  CHECK_EQ(grid.TabsUnder(7, 5), 2);
  CHECK_EQ(grid.MinimumHeight(0), 104);
}
void CheckTheOnlyFavoriteDraggedOutSetsTheMinimum() {
  FavoritesDrag drag = StartFavoritesDrag(1, 1, 1, 4);
  drag.MoveTo(120, 300, 240);
  CHECK(!drag.entered);
  // Out of the area it is no Favorite, so the flags ask for the card.
  const FavoritesArea area = ArrangeFavoritesArea(&drag, 116);
  CHECK(!area.ShowsCard());
  CHECK_EQ(area.RowsStart(), 56);
  CHECK_EQ(area.MinimumHeight(30), 86);
}
void CheckAtRestTheMinimumIsUnchanged() {
  for (int card : {116, 8, 0}) {
    const FavoritesArea area = ArrangeFavoritesArea(nullptr, card);
    CHECK_EQ(area.card, card);
    CHECK_EQ(area.RowsStart(), card);
    CHECK_EQ(area.MinimumHeight(30), 30 + card);
    CHECK_EQ(area.TabsUnder(5, 2), 5);
    CHECK_EQ(area.ShowsCard(), card == 116);
  }
}
// A pointer in the card's slack, where the pinned rows moved up to, is the
// Favorites': its tile, centred 22 above, picks a slot in the held grid.
void CheckADeadZoneTileStaysInTheGrid() {
  FavoritesDrag drag = StartFavoritesDrag(0, 1, 0, 4);
  drag.MoveTo(120, 20, 240);
  const int pins_start = ArrangeFavoritesArea(&drag, 116).RowsStart();
  for (int y = pins_start; y < 124; ++y) {
    CHECK(drag.Contains(120, y, 240));
    CHECK_EQ(drag.ClampTileY(y - 22), 0);
  }
  CHECK_EQ(drag.ClampTileY(-30), 0);
  // Two rows: no lower than the second row's top.
  FavoritesDrag full = StartFavoritesDrag(4, 1, 0, 4);
  CHECK_EQ(full.ClampTileY(20), 20);
  CHECK_EQ(full.ClampTileY(104 - 22), 48);
  CHECK_EQ(full.ClampTileY(300), 48);
}
// Below the grid, still the area's, the tile as drawn: wholly in the held grid,
// in the slot a drop leaves it in. Tiles 54 wide, so the second column begins
// at 58.
void CheckADeadZoneTileIsDrawnInTheGrid() {
  FavoritesDrag drag = StartFavoritesDrag(0, 1, 0, 4);
  CHECK(!drag.DraggedTile(0, 54));  // Not in the area yet: under the pointer.
  drag.MoveTo(200, 100, 240);
  // Two pins below: their rows' x picks a place after them, never the drop's.
  const int slot = crescent::ClampFavoriteSlot(2, 0);
  for (int y = drag.GridHeight(); y < 124; ++y) {
    drag.MoveTo(200, y, 240);
    const auto tile = drag.DraggedTile(slot, 54);
    CHECK(tile);
    CHECK_EQ(tile->x, 0);
    CHECK_EQ(tile->y, 0);
    CHECK_LE(tile->y + 44, drag.GridHeight());
  }
  drag.MoveTo(200, 124, 240);  // Out of the area: under the pointer again.
  CHECK(!drag.DraggedTile(slot, 54));
  // After four Favorites it begins the second row, with the pointer under it.
  FavoritesDrag full = StartFavoritesDrag(4, 1, 0, 4);
  full.MoveTo(120, 20, 240);
  full.MoveTo(200, 104, 240);
  const auto wrapped = full.DraggedTile(crescent::ClampFavoriteSlot(6, 4), 54);
  CHECK(wrapped);
  CHECK_EQ(wrapped->x, 0);
  CHECK_EQ(wrapped->y, 48);
  CHECK_EQ(wrapped->y + 44, full.GridHeight());
  // A Favorite reordered keeps the column of the slot it holds.
  FavoritesDrag reorder = StartFavoritesDrag(4, 1, 1, 4);
  reorder.MoveTo(200, 55, 240);  // Just under its one row.
  const auto third = reorder.DraggedTile(2, 54);
  CHECK(third);
  CHECK_EQ(third->x, 116);
  CHECK_EQ(third->y, 0);
}
// In the grid's rows the tile is not moved: it follows the pointer, so an
// ordinary reorder looks as it always did.
void CheckATileInTheGridFollowsThePointer() {
  // Four Favorites and a fifth coming: two rows, 92 tall.
  FavoritesDrag drag = StartFavoritesDrag(4, 1, 0, 4);
  for (int y = 0; y < 92; ++y) {
    drag.MoveTo(200, y, 240);
    CHECK(drag.entered);
    CHECK(!drag.DraggedTile(3, 54));
  }
  drag.MoveTo(200, 92, 240);  // Below them.
  CHECK(drag.DraggedTile(3, 54));
  drag.MoveTo(200, 91, 240);  // And back up.
  CHECK(!drag.DraggedTile(3, 54));
  // A Favorite reordered, from the moment its drag begins in the area.
  FavoritesDrag reorder = StartFavoritesDrag(4, 1, 1, 4);
  CHECK(reorder.entered);
  CHECK(!reorder.DraggedTile(2, 54));
  for (int y = 0; y < 44; ++y) {
    reorder.MoveTo(120, y, 240);
    CHECK(!reorder.DraggedTile(2, 54));
  }
}
// With two or more pins under the area, whatever place the pointer's x picks on
// a pinned row, the drop goes no further than before the first of them.
void CheckADropStopsBeforeThePins() {
  for (int favorites = 0; favorites <= 5; ++favorites) {
    for (int pins = 2; pins <= 4; ++pins) {
      for (int slot = 0; slot <= favorites + pins; ++slot) {
        const int to = crescent::ClampFavoriteSlot(slot, favorites);
        CHECK_LE(to, favorites);
        if (slot <= favorites) CHECK_EQ(to, slot);
      }
      CHECK_EQ(crescent::ClampFavoriteSlot(favorites + pins, favorites), favorites);
    }
  }
}
void CheckFavoritesAddedMidDragAreNotCovered() {
  FavoritesDrag drag = StartFavoritesDrag(4, 1, 0, 4);
  drag.MoveTo(120, 20, 240);
  const FavoritesArea area = ArrangeFavoritesArea(&drag, 0);
  // The tiles there are fit the held two rows.
  CHECK_EQ(area.GridBottom(44), 92);
  CHECK_EQ(area.RowsStartUnder(44), area.RowsStart());
  // A third row appeared.
  CHECK_EQ(area.GridBottom(140), 140);
  CHECK_EQ(area.RowsStartUnder(140), 152);
}
void CheckTheDashedTileFollowsAClose() {
  const FavoritesDrag drag = StartFavoritesDrag(4, 1, 0, 4);
  CHECK_EQ(drag.FirstNewSlot(4), 4);
  CHECK_EQ(drag.FirstNewSlot(3), 3);
  CHECK_EQ(drag.FirstNewSlot(0), 0);
  CHECK_EQ(drag.FirstNewSlot(5), 4);
}
// The Favorites grid as Arc lays it out: at most `columns` to a row; fewer tiles than that share the whole width, favicon only.
void CheckTilesShareTheWidth() {
  using crescent::FavoriteTile;
  using crescent::FavoriteTileAt;
  const int full = 232;  // a 240 wide sidebar less its padding
  // One tile is all of it, two are halves, three are thirds, with the 4 px gap between.
  CHECK(FavoriteTileAt(0, 1, 4, full) == (FavoriteTile{0, 0, 232, 44}));
  CHECK(FavoriteTileAt(0, 2, 4, full) == (FavoriteTile{0, 0, 114, 44}));
  CHECK(FavoriteTileAt(1, 2, 4, full) == (FavoriteTile{118, 0, 114, 44}));
  CHECK(FavoriteTileAt(0, 3, 4, full) == (FavoriteTile{0, 0, 74, 44}));
  CHECK(FavoriteTileAt(1, 3, 4, full) == (FavoriteTile{78, 0, 75, 44}));
  CHECK(FavoriteTileAt(2, 3, 4, full) == (FavoriteTile{157, 0, 75, 44}));
  // Four or more: four equal columns and more rows; a short last row keeps the columns' widths.
  for (int count = 4; count <= 9; ++count) CHECK_EQ(crescent::FavoriteColumnsFor(count, 4), 4);
  CHECK(FavoriteTileAt(3, 4, 4, full) == (FavoriteTile{177, 0, 55, 44}));
  CHECK(FavoriteTileAt(4, 5, 4, full) == (FavoriteTile{0, 48, 55, 44}));
  CHECK_EQ(FavoriteTileAt(5, 6, 4, full).width, FavoriteTileAt(1, 6, 4, full).width);
  CHECK_EQ(FavoriteTileAt(5, 6, 4, full).x, FavoriteTileAt(1, 6, 4, full).x);
  // A different number of columns (Settings can choose 3 or 4), and nonsense, are as wide as they can be.
  CHECK_EQ(crescent::FavoriteColumnsFor(7, 3), 3);
  CHECK_EQ(crescent::FavoriteColumnsFor(2, 3), 2);
  CHECK_EQ(crescent::FavoriteColumnsFor(0, 4), 1);
  CHECK_EQ(crescent::FavoriteColumnsFor(5, 0), 1);
  // For every width and count: the tiles of a row end exactly at the full width, differ by at most one pixel, and never overlap.
  for (int count = 1; count <= 9; ++count) {
    for (int width = 120; width < 420; width += 7) {
      const int columns = crescent::FavoriteColumnsFor(count, 4);
      int least = 1 << 30, most = 0, edge = -crescent::kFavoriteTileGap;
      for (int column = 0; column < columns; ++column) {
        const FavoriteTile tile = FavoriteTileAt(column, count, 4, width);
        CHECK_EQ(tile.x, edge + crescent::kFavoriteTileGap);
        edge = tile.x + tile.width;
        least = std::min(least, tile.width);
        most = std::max(most, tile.width);
      }
      CHECK_EQ(edge, width);
      CHECK(most - least <= 1);
    }
  }
  // The slot a pointer is over, among the tiles as they will be: a new tile among 3 Favorites makes a grid of 4.
  for (int slot = 0; slot < 4; ++slot) {
    const FavoriteTile tile = FavoriteTileAt(slot, 4, 4, full);
    CHECK_EQ(crescent::FavoriteSlotAt(4, 4, full, 3, tile.x + tile.width / 2, 20), slot);
    CHECK_EQ(crescent::FavoriteSlotAt(4, 4, full, 3, tile.x + tile.width + 1, 20), slot);  // the gap after a tile is its
  }
  CHECK_EQ(crescent::FavoriteSlotAt(4, 4, full, 3, -40, 20), 0);
  CHECK_EQ(crescent::FavoriteSlotAt(4, 4, full, 3, 900, 20), 3);
  // Into 5 Favorites: a grid of 6 in two rows; the slot goes no further than the end of the tiles that stay.
  CHECK_EQ(crescent::FavoriteSlotAt(6, 4, full, 5, 3, 2), 0);
  CHECK_EQ(crescent::FavoriteSlotAt(6, 4, full, 5, 3, 60), 4);
  CHECK_EQ(crescent::FavoriteSlotAt(6, 4, full, 5, full - 3, 60), 5);
  CHECK_EQ(crescent::FavoriteSlotAt(6, 4, full, 5, full - 3, 5000), 5);
  CHECK_EQ(crescent::FavoriteSlotAt(1, 4, full, 0, 100, 10), 0);  // the empty card: the only slot
  // A drag over the grid opens the slot where it is, and only while it is in the area and brings a tile of its own.
  FavoritesDrag drag = StartFavoritesDrag(3, 1, 0, 4);
  CHECK_EQ(drag.brings, 1);
  CHECK_EQ(drag.gap, -1);
  CHECK(!drag.FollowGap(2, 10, full));  // not in the area yet
  drag.MoveTo(100, 10, 240);
  CHECK(drag.entered);
  CHECK(drag.FollowGap(2, 10, full));
  CHECK_EQ(drag.gap, 0);
  CHECK(!drag.FollowGap(5, 10, full));  // the same slot: nothing to lay out again
  CHECK(drag.FollowGap(full - 2, 10, full));
  CHECK_EQ(drag.gap, 3);
  drag.MoveTo(100, 400, 240);  // out of the area
  CHECK(!drag.entered);
  CHECK_EQ(drag.gap, -1);
  FavoritesDrag reorder = StartFavoritesDrag(4, 1, 1, 4);  // a Favorite dragged is its own tile
  CHECK_EQ(reorder.brings, 0);
  reorder.MoveTo(10, 10, 240);
  CHECK(!reorder.FollowGap(10, 10, full));
  CHECK_EQ(reorder.gap, -1);
  FavoritesDrag empty = StartFavoritesDrag(0, 1, 0, 4);  // onto the empty card: a tile the whole width
  empty.MoveTo(100, 10, 240);
  empty.FollowGap(100, 10, full);
  CHECK_EQ(empty.gap, 0);
  CHECK_EQ(empty.over_grid, 44);
  // A tile held while the pointer is below the grid takes the width its place has in the grid the drop leaves.
  FavoritesDrag held = StartFavoritesDrag(1, 1, 1, 4);
  held.MoveTo(10, 10, 240);
  CHECK(!held.DraggedTileRect(0, full));  // the pointer is in the grid's rows: the tile follows it
  held.MoveTo(10, 50, 240);  // just below the one row, still in the area
  CHECK(held.DraggedTileRect(0, full) == (FavoriteTile{0, 0, 232, 44}));
  // A mixed drag (a Favorite and two Today tabs, over 4 Favorites): the cells are those of the grid as laid out, the dragged Favorite's tile included.
  FavoritesDrag mixed = StartFavoritesDrag(4, 3, 1, 4);
  CHECK_EQ(mixed.others, 3);
  CHECK_EQ(mixed.dropped, 6);
  CHECK_EQ(mixed.brings, 2);
  mixed.MoveTo(10, 10, 240);
  CHECK(mixed.entered);
  mixed.FollowGap(full - 2, 60, full);  // second row, last column: no further than the end of the tiles there
  CHECK_EQ(mixed.gap, 4);
  // The slot the layout opens agrees with where the tile lands in the model: tiles before it keep their slots, the others shift by the new tiles, and
  // the tile dropped at `gap` becomes the `gap`th Favorite.
  for (int favorites = 0; favorites <= 6; ++favorites) {
    for (int gap = 0; gap <= favorites; ++gap) {
      std::vector<crescent::FavoritePlace> pins(static_cast<size_t>(favorites), crescent::FavoritePlace{.favorite = true});
      pins.push_back({});  // the pin that joins, last among the pins
      const int moving = favorites;
      const int to = crescent::FavoriteSlotIndex(pins, moving, gap);
      CHECK_EQ(to, gap);
      for (int j = 0; j < favorites; ++j) CHECK_EQ(crescent::FavoriteLayoutSlot(j, gap, 1), j < gap ? j : j + 1);
      CHECK_EQ(crescent::FavoriteLayoutSlot(gap, -1, 1), gap);  // no gap: the slots are the indexes
    }
  }
  // A grid that grows a row under the drag (4 Favorites and a fifth coming) keeps its cells: the second row's first cell is slot 4, whatever the gap.
  {
    // A drag by the line: the Favorite keeps its place in the grid until slots open in it, and is brought like any other tab.
    using crescent::StartFavoritesLineDrag;
    FavoritesDrag out = StartFavoritesLineDrag(5, 1, 1, 4);
    CHECK(out.entered && out.brings == 1 && out.others == 4 && out.dropped == 5);
    CHECK_EQ(out.GridHeight(), crescent::FavoriteGridHeight(5, 4));
    CHECK(out.FollowGap(2, 10, full));
    CHECK_EQ(out.gap, 0);
    CHECK(out.FollowGap(5, 60, full));  // the second row: no further than the end of the tiles that stay
    CHECK_EQ(out.gap, 4);
    CHECK(out.MoveTo(10, 400, full));
    CHECK(!out.entered && out.gap == -1);
    CHECK_EQ(out.GridHeight(), crescent::FavoriteGridHeight(5, 4));  // out of it the grid is as tall as it was: no row moves
    FavoritesDrag only = StartFavoritesLineDrag(1, 1, 1, 4);
    only.MoveTo(10, 400, full);
    CHECK_EQ(only.GridHeight(), crescent::FavoriteGridHeight(1, 4));
    FavoritesDrag two = StartFavoritesLineDrag(3, 2, 2, 4);
    CHECK(two.brings == 2 && two.others == 1 && two.dropped == 3);
    // Tabs that are no Favorites: the same area as a drag that moves them.
    CHECK_EQ(StartFavoritesLineDrag(0, 1, 0, 4).Height(), StartFavoritesDrag(0, 1, 0, 4).Height());
  }
  FavoritesDrag grows = StartFavoritesDrag(4, 1, 0, 4);
  grows.MoveTo(100, 20, 240);
  grows.FollowGap(5, 20, full);
  CHECK_EQ(grows.gap, 0);
  grows.MoveTo(100, 50, 240);  // the second row, which the held grid already has
  grows.FollowGap(5, 52, full);
  CHECK_EQ(grows.gap, 4);
  grows.FollowGap(5, 20, full);
  CHECK_EQ(grows.gap, 0);
  grows.FollowGap(5, 52, full);
  CHECK_EQ(grows.gap, 4);
  std::cout << "FAVORITES_TILES_PASS\n";
}
}  // namespace
int main() {
  base::AtExitManager manager;
  CHECK_EQ(crescent::EmptyFavoritesHeight(true, false, 0), 116);
  CHECK_EQ(crescent::EmptyFavoritesHeight(true, false, 0, /*hint_dismissed=*/true), 8);
  CHECK_EQ(crescent::EmptyFavoritesHeight(true, false, 2, /*hint_dismissed=*/true), 0);
  // A dismissed card still leaves a drop band at the top of the sidebar.
  CHECK(crescent::IsInEmptyFavoritesRow(10, 30, 240, 8));
  CHECK(!crescent::IsInEmptyFavoritesRow(10, 32, 240, 8));
  CHECK_EQ(crescent::EmptyFavoritesHeight(true, false, 1), 0);
  CHECK_EQ(crescent::EmptyFavoritesHeight(false, false, 0), 0);
  CHECK_EQ(crescent::EmptyFavoritesHeight(true, true, 0), 0);
  CHECK(crescent::IsInEmptyFavoritesRow(0, 0, 240));
  CHECK(crescent::IsInEmptyFavoritesRow(239, 115, 240));
  CHECK(!crescent::IsInEmptyFavoritesRow(-1, 20, 240));
  CHECK(!crescent::IsInEmptyFavoritesRow(240, 20, 240));
  CHECK(!crescent::IsInEmptyFavoritesRow(40, 116, 240));
  CheckOneChangeThroughTheCard();
  CheckEmptyBecomesOneRow();
  CheckAFullRowAddsOne();
  CheckARowWithRoomDoesNotGrow();
  CheckLeavingRestoresWithSlack();
  CheckADropKeepsTheSize();
  CheckAReorderAddsNoRow();
  CheckADragBringsTheClosedCardBack();
  CheckAStillPointerSettles();
  CheckAHeldGridSetsTheMinimum();
  CheckTheOnlyFavoriteDraggedOutSetsTheMinimum();
  CheckAtRestTheMinimumIsUnchanged();
  CheckADeadZoneTileStaysInTheGrid();
  CheckADeadZoneTileIsDrawnInTheGrid();
  CheckATileInTheGridFollowsThePointer();
  CheckADropStopsBeforeThePins();
  CheckFavoritesAddedMidDragAreNotCovered();
  CheckTheDashedTileFollowsAClose();
  CheckTilesShareTheWidth();
  std::cout << "SIDEBAR_HEADER_PASS: empty Favorites geometry and drag area checks\n";
  // Hover previews: supported apps only, https only, Outlook by path.
  using crescent::SitePreviewFor;
  CHECK(SitePreviewFor(GURL("https://mail.google.com/mail/u/0/#inbox"))->create.is_valid());
  CHECK(SitePreviewFor(GURL("https://calendar.google.com/calendar/u/0/r"))->create_label == u"New event");
  CHECK(SitePreviewFor(GURL("https://outlook.office.com/calendar/view/week"))->name == u"Outlook Calendar");
  CHECK(SitePreviewFor(GURL("https://outlook.office.com/mail/inbox"))->name == u"Outlook");
  CHECK(!SitePreviewFor(GURL("https://github.com/org/repo"))->create.is_valid());
  CHECK(!SitePreviewFor(GURL("http://mail.google.com/")));
  CHECK(!SitePreviewFor(GURL("https://example.com/")));
  CHECK(!SitePreviewFor(GURL("https://mail.google.com.evil.example/")));
  // A kept preview is shown again only while it still shows the app.
  using crescent::PreviewStillShowsApp;
  const GURL preview("https://github.com/notifications");
  CHECK(PreviewStillShowsApp(preview, GURL(), GURL()));  // still loading
  CHECK(PreviewStillShowsApp(preview, preview, preview));
  CHECK(PreviewStillShowsApp(preview, preview, GURL("https://github.com/org/repo/pull/1")));
  CHECK(!PreviewStillShowsApp(preview, preview, GURL("https://evil.example/phish")));
  CHECK(!PreviewStillShowsApp(preview, preview, GURL("http://github.com/notifications")));
  CHECK(!PreviewStillShowsApp(preview, preview, GURL("https://gist.github.com/")));
  CHECK(!PreviewStillShowsApp(preview, preview, GURL("data:text/html,x")));
  const GURL landed("https://outlook.cloud.microsoft/mail/");
  const GURL outlook("https://outlook.office.com/mail/");
  CHECK(PreviewStillShowsApp(outlook, landed, GURL("https://outlook.cloud.microsoft/mail/inbox")));
  CHECK(PreviewStillShowsApp(outlook, landed, outlook));
  CHECK(!PreviewStillShowsApp(outlook, landed, GURL("https://evil.example/")));
  // How many previews stay loaded, and for how long: each hidden one for its own lifetime from when it closed, one hidden
  // page once a page is requested, and the one on screen always.
  using crescent::NextPreviewExpiry;
  using crescent::PreviewSlot;
  using crescent::PreviewsToKeep;
  using crescent::PreviewTrim;
  using Slots = std::vector<PreviewSlot>;
  using Keep = std::vector<bool>;
  CHECK_EQ(crescent::kMaxHiddenPreviews, 1u);
  CHECK(crescent::kHiddenPreviewLifetime >= base::Seconds(30) && crescent::kHiddenPreviewLifetime <= base::Seconds(60));
  const base::TimeTicks t0 = base::TimeTicks() + base::Seconds(1000);
  const auto at = [&](int seconds) { return t0 + base::Seconds(seconds); };
  const PreviewSlot on_screen{true, base::TimeTicks()};
  const auto hidden = [&](int since) { return PreviewSlot{false, at(since)}; };
  CHECK(PreviewsToKeep({}, t0, PreviewTrim::kCapped).empty());
  CHECK(!NextPreviewExpiry({}));
  CHECK(!NextPreviewExpiry({on_screen}));

  // A shown then closed (hidden at 0), then B shown at 10: A expires on time though B is on screen all along.
  const Slots a_hidden_b_shown = {on_screen, hidden(0)};  // B, A
  CHECK((PreviewsToKeep(a_hidden_b_shown, at(44), PreviewTrim::kExpired) == Keep{true, true}));
  CHECK((PreviewsToKeep(a_hidden_b_shown, at(45), PreviewTrim::kExpired) == Keep{true, false}));
  CHECK((PreviewsToKeep(a_hidden_b_shown, at(500), PreviewTrim::kExpired) == Keep{true, false}));  // B stays on screen.
  CHECK(NextPreviewExpiry(a_hidden_b_shown) == at(45));  // B being shown does not move A's expiry.

  // B closed at 20, then A requested at 30 (within 45 s of A closing): A is promoted before the cut, so both stay; A would
  // have been the one cut had it not been promoted.
  const Slots b_closed_a_requested = {PreviewSlot{true, at(0)}, hidden(20)};  // A (requested), B
  CHECK((PreviewsToKeep(b_closed_a_requested, at(30), PreviewTrim::kCapped) == Keep{true, true}));
  const Slots unpromoted = {hidden(0), hidden(20)};  // A, B
  CHECK((PreviewsToKeep(unpromoted, at(30), PreviewTrim::kCapped) == Keep{false, true}));
  // Each keeps its own clock: A's expiry comes first, and B's after it.
  CHECK(NextPreviewExpiry(unpromoted) == at(45));
  CHECK((PreviewsToKeep(unpromoted, at(45), PreviewTrim::kExpired) == Keep{false, true}));
  CHECK((PreviewsToKeep(unpromoted, at(65), PreviewTrim::kExpired) == Keep{false, false}));
  CHECK(NextPreviewExpiry({on_screen, hidden(20)}) == at(65));

  // Once a page is requested, only the newest hidden one stays, whatever order they are listed in.
  CHECK((PreviewsToKeep({on_screen, hidden(0), hidden(5), hidden(9)}, at(10), PreviewTrim::kCapped) ==
         Keep{true, false, false, true}));
  CHECK((PreviewsToKeep({hidden(9), on_screen, hidden(0)}, at(10), PreviewTrim::kCapped) == Keep{true, true, false}));
  // The timer alone does not cut to one: two within their lifetime both stay.
  CHECK((PreviewsToKeep({hidden(0), hidden(5)}, at(10), PreviewTrim::kExpired) == Keep{true, true}));
  // An expired one is gone even when it would be the newest.
  CHECK((PreviewsToKeep({hidden(0)}, at(50), PreviewTrim::kCapped) == Keep{false}));

  // Memory pressure drops every hidden one at once and never the one on screen, in every mode, however late.
  CHECK((PreviewsToKeep({on_screen, hidden(0), hidden(40)}, at(41), PreviewTrim::kAllHidden) == Keep{true, false, false}));
  for (const PreviewTrim trim : {PreviewTrim::kExpired, PreviewTrim::kCapped, PreviewTrim::kAllHidden}) {
    CHECK((PreviewsToKeep({on_screen}, at(100000), trim) == Keep{true}));
    CHECK((PreviewsToKeep({hidden(0), on_screen}, at(100000), trim) == Keep{false, true}));
  }
  // A closing preview goes at once while memory is short, and otherwise stays for its lifetime.
  CHECK(crescent::PreviewTrimOnClose(true) == PreviewTrim::kAllHidden);
  CHECK(crescent::PreviewTrimOnClose(false) == PreviewTrim::kExpired);
  CHECK((PreviewsToKeep({hidden(0)}, at(1), crescent::PreviewTrimOnClose(false)) == Keep{true}));
  CHECK((PreviewsToKeep({hidden(0)}, at(1), crescent::PreviewTrimOnClose(true)) == Keep{false}));
  // The timer may run late, so a hidden one about to be reused is checked on its own: gone at its lifetime, not before.
  CHECK(!crescent::HiddenPreviewExpired(at(0), at(44)));
  CHECK(crescent::HiddenPreviewExpired(at(0), at(45)));
  CHECK(crescent::HiddenPreviewExpired(at(0), at(300)));
  CHECK(crescent::HiddenPreviewExpired(base::TimeTicks(), at(1)));
  // A hidden one with no time recorded counts as expired, and is due at once.
  CHECK((PreviewsToKeep({PreviewSlot{}}, at(1), PreviewTrim::kExpired) == Keep{false}));
  std::cout << "SITE_PREVIEW_POLICY_PASS\n";
}
