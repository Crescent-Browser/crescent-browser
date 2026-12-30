// Copyright 2026 Crescent Authors. MIT License.
// What the Favorites look like, drawn in one place for the sidebar (pinned_tab_container_view.cc and tab_view.cc in patch 0006, folder_views.cc) and for the
// cards of the Library's Spaces page (card_favorites.cc): a tile, the dashed slot a drag opens in the grid, the tile a dragged row turns into over it, the
// attention dot, and the "Drag to add Favorites" card that stands where a grid would be. Sizes and places are sidebar_header_policy.h's and attention_dot.h's.
#pragma once

#include <memory>
#include <optional>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "crescent/attention_dot.h"
#include "crescent/themes.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/views/view.h"

namespace gfx {
class Canvas;
class ImageSkia;
class Size;
}
namespace views {
class Label;
class LabelButton;
}

namespace crescent {

// The colours of a tile, as the colour mixer gives them to the sidebar's tiles (theme_mixer.cc).
struct FavoriteTileLook {
  SkColor fill = SK_ColorTRANSPARENT;
  SkColor outline = SK_ColorTRANSPARENT;  // transparent on a dark sidebar, which has none
  SkColor ink = SK_ColorBLACK;
};
FavoriteTileLook FavoriteTileLookFor(const ThemeTokens& tokens, bool active);
void PaintFavoriteTile(gfx::Canvas* canvas, const gfx::RectF& bounds, const FavoriteTileLook& look);
// Where the tiles a drag brings would go: a dashed tile, in the sidebar's icon colour.
void PaintFavoriteSlot(gfx::Canvas* canvas, gfx::RectF bounds, SkColor ink);
// What a dragged row turns into over the grid: a tile with the favicon alone.
void PaintFavoriteDragTile(gfx::Canvas* canvas, gfx::RectF bounds, SkColor fill, SkColor ink, const gfx::ImageSkia& icon);
// The notes that rise from the icon of a Favorite whose page plays (playing_notes.h): a small view over the icon's corner, for a tile to keep as a
// child its layout ignores. It draws itself anew only while it shows notes and its window can be seen; with reduced motion one note stands still.
std::unique_ptr<views::View> CreatePlayingNotes();
// `playing`: the notes show. They take the main colour of `icon`, as far as it can be seen on the tile (`fill`), else `ink`. `tile`: the size of the tile.
void UpdatePlayingNotes(views::View* notes, bool playing, const gfx::ImageSkia& icon, SkColor fill, SkColor ink, const gfx::Size& tile);
void PaintAttentionDot(gfx::Canvas* canvas, const AttentionDot& dot, SkColor red, SkColor ring);

// Arc's empty Favorites area: a dashed card with a star, "Drag to add Favorites" and a line of help. With `close`, a close button (the sidebar's; the
// cards have none, so that the place to drop on is always there).
class FavoritesHintCard : public views::View {
  METADATA_HEADER(FavoritesHintCard, views::View)
 public:
  explicit FavoritesHintCard(base::RepeatingClosure close);
  // Drawn in this colour, not the window's (a card has its Space's own look).
  void SetInk(SkColor ink);
  // What the card leaves free at its end (the sidebar's container keeps a padding there).
  void set_end_padding(int padding) { end_padding_ = padding; }

  // views::View:
  void OnThemeChanged() override;
  void OnBoundsChanged(const gfx::Rect& previous_bounds) override;
  void Layout(PassKey) override;
  void OnPaint(gfx::Canvas* canvas) override;

 private:
  gfx::Rect Card() const;
  SkColor Ink() const;
  void UpdateInk();
  std::optional<SkColor> ink_;
  bool narrow_ = false;  // the words do not fit at their full size: smaller, and nearer the border
  int end_padding_ = 0;
  raw_ptr<views::Label> title_ = nullptr;
  raw_ptr<views::Label> subtitle_ = nullptr;
  raw_ptr<views::LabelButton> close_ = nullptr;
};

}  // namespace crescent
