// Copyright 2026 Crescent Authors. MIT License.
// The Favorites at the top of a Space's card on the Library's Spaces page: the sidebar's grid (sidebar_header_policy.h: the same columns, tiles and gaps; favorite_tile.h: the
// same drawing), or, with none, the sidebar's "Drag to add Favorites" card. The card is always there, also when its tip was closed in the sidebar: it has no "x", so that there is
// always a place to drop on. A drag over it is the sidebar's (FavoritesDrag): the area settles its size once, and opens a slot where the drop would go.
#pragma once

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "crescent/favorite_tile.h"
#include "crescent/sidebar_header_policy.h"
#include "crescent/sidebar_row_list.h"
#include "crescent/themes.h"
#include "crescent/workspace_commands.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/views/context_menu_controller.h"
#include "ui/views/view.h"

class Profile;

namespace crescent {

class CardFavoriteTile;

// What a card asks of the page for its tiles, as SidebarRowListHooks for its rows.
struct CardFavoritesHooks {
  base::RepeatingCallback<void(const SpaceOutlineRow&)> activate;
  // A ⌘-click or (`range`) a ⇧-click.
  base::RepeatingCallback<void(const SpaceOutlineRow&, bool range, bool add)> select;
  base::RepeatingClosure pressed;
  base::RepeatingClosure press_ended;
  base::RepeatingCallback<bool(views::View* tile, const SpaceOutlineRow&, const gfx::Point& press, const ui::MouseEvent&)> dragged;
  base::RepeatingCallback<bool(views::View* tile, const ui::MouseEvent&)> released;
  base::RepeatingCallback<void(const SpaceOutlineRow&, const gfx::Point& point, ui::mojom::MenuSourceType)> menu;
};

class CardFavorites : public views::View {
  METADATA_HEADER(CardFavorites, views::View)
 public:
  // `columns`: Settings > Appearance > Favorites per row, of the card's Profile. `most_shown`: the height the card gives the area at most; a grid with more rows scrolls in its scroll view.
  CardFavorites(const ThemeTokens& tokens, base::WeakPtr<Profile> profile, int columns, int most_shown, CardFavoritesHooks hooks);
  ~CardFavorites() override;

  // The Favorites now (SpaceFavorites, with their facts read). True when tiles came, went or moved.
  bool SetFavorites(std::vector<SpaceOutlineRow> favorites, int columns);
  const std::vector<SpaceOutlineRow>& favorites() const { return favorites_; }
  // What these tabs (their handles) say now, of those that are here.
  void RefreshFacts(const std::set<int64_t>& only);
  void SetTokens(const ThemeTokens& tokens);
  const ThemeTokens& tokens() const { return tokens_; }
  base::WeakPtr<Profile> profile() const { return profile_; }
  const CardFavoritesHooks& hooks() const { return hooks_; }

  // A drag over the area. `brings`: how many tiles it would add to or move in the grid; `dragged`: the identities among them that are Favorites here already (their tiles leave the grid while
  // the area has the drag, and the slot opens for them). True when what the area shows changed (the card is then laid out again); DropSlot says whether the pointer (`point`, screen) is in it.
  bool FollowDrag(const gfx::Point& point, int brings, const std::set<std::string>& dragged);
  void EndDrag();
  // Whether a drag has been over the area since it began.
  bool following() const { return drag_.has_value(); }
  // Whether this Favorite's tile is out of the grid while the area has the drag.
  bool Dragged(const SpaceOutlineRow& favorite) const;
  // These Favorites are being dragged, from this card or another of the Profile: their tiles are faded where they are, until EndDrag.
  void SetLifted(const std::set<std::string>& ids);
  bool Lifted(const SpaceOutlineRow& favorite) const { return lifted_.contains(favorite.id); }
  // Where the drop would go among the Favorites that are not dragged (0 first), and its tile on screen; nullopt while the area does not have the drag.
  std::optional<int> DropSlot() const;
  std::optional<gfx::Rect> DropTile() const;
  // Whether `point` (screen) is on the grid (or the empty card) as it shows now, not in the gap under it.
  bool ContainsScreenPoint(const gfx::Point& point) const;

  // The Favorite whose tile has the keyboard (empty: none), and a way to give it back after the card was built again.
  std::string FocusedId() const;
  bool FocusTile(const std::string& id);
  bool FocusNeighbour(size_t index, int dx, int dy);

  // views::View:
  gfx::Size CalculatePreferredSize(const views::SizeBounds& available) const override;
  void Layout(PassKey) override;
  void OnPaint(gfx::Canvas* canvas) override;

 private:
  // The part of the area that shows, in its own coordinates.
  gfx::Rect Shown() const;
  int Columns(int width) const;
  int StayingTiles() const;  // the Favorites, less the dragged ones while the area has the drag
  int RestHeight(int width) const;

  ThemeTokens tokens_;
  base::WeakPtr<Profile> profile_;
  int columns_;
  const int most_shown_;
  CardFavoritesHooks hooks_;
  std::vector<SpaceOutlineRow> favorites_;
  std::vector<raw_ptr<CardFavoriteTile>> tiles_;
  raw_ptr<FavoritesHintCard> hint_ = nullptr;
  std::optional<FavoritesDrag> drag_;
  std::set<std::string> dragged_, lifted_;
};

// One tile: a button with the page's icon alone.
class CardFavoriteTile : public views::View, public views::ContextMenuController {
  METADATA_HEADER(CardFavoriteTile, views::View)
 public:
  explicit CardFavoriteTile(CardFavorites* grid);
  ~CardFavoriteTile() override;
  // The grid's Favorite `index` is this tile's; Place: it is the one it was, or says what it did.
  void Bind(size_t index);
  void Place(size_t index);
  const SpaceOutlineRow& favorite() const { return grid_->favorites()[index_]; }
  bool HasMenu() const;
  ui::ImageModel IconModel() const;

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  bool OnMouseDragged(const ui::MouseEvent& event) override;
  void OnMouseReleased(const ui::MouseEvent& event) override;
  void OnMouseCaptureLost() override;
  void OnMouseEntered(const ui::MouseEvent& event) override;
  void OnMouseExited(const ui::MouseEvent& event) override;
  bool OnKeyPressed(const ui::KeyEvent& event) override;
  void OnFocus() override;
  void OnBlur() override;
  ui::Cursor GetCursor(const ui::MouseEvent& event) override;
  bool HandleAccessibleAction(const ui::AXActionData& action_data) override;
  // views::ContextMenuController:
  void ShowContextMenuForViewImpl(views::View* source, const gfx::Point& point, ui::mojom::MenuSourceType source_type) override;

 private:
  void Activate();
  bool said_selected_ = false;
  raw_ptr<CardFavorites> grid_;
  size_t index_ = 0;
  bool hot_ = false, pressed_ = false, focus_visible_ = false;
  std::optional<gfx::Point> press_;
  PageIconFinder icon_;
};

}  // namespace crescent
