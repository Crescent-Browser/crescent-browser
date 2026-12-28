// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/card_favorites.h"

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/strings/string_number_conversions.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/layout_constants.h"
#include "chrome/browser/ui/tabs/alert/tab_alert_icon.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "components/tabs/public/tab_alert.h"
#include "components/tabs/public/tab_interface.h"
#include "crescent/split_row.h"
#include "crescent/tab_appearance.h"
#include "ui/accessibility/ax_action_data.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/cursor/cursor.h"
#include "ui/base/cursor/mojom/cursor_type.mojom.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/color/color_provider.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/gfx/scoped_canvas.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/style/platform_style.h"
#include "ui/views/view_utils.h"
#include "url/gurl.h"

namespace crescent {
namespace {
constexpr int kIcon = 16;
constexpr uint8_t kLiftedAlpha = 90;  // as a row that is dragged (35%)
}  // namespace

CardFavorites::CardFavorites(const ThemeTokens& tokens, base::WeakPtr<Profile> profile, int columns, int most_shown, CardFavoritesHooks hooks)
    : tokens_(tokens), profile_(std::move(profile)), columns_(columns), most_shown_(most_shown), hooks_(std::move(hooks)) {
  GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
  GetViewAccessibility().SetName(u"Favorites");
  hint_ = AddChildView(std::make_unique<FavoritesHintCard>(base::RepeatingClosure()));
  hint_->SetInk(SkColor(tokens_.icon));
}

CardFavorites::~CardFavorites() = default;

bool CardFavorites::SetFavorites(std::vector<SpaceOutlineRow> favorites, int columns) {
  const bool same = columns == columns_ && std::ranges::equal(favorites, favorites_, {}, &SpaceOutlineRow::id, &SpaceOutlineRow::id);
  // (the keyboard stays with its Favorite, wherever that went)
  const std::string focused = same ? std::string() : FocusedId();
  columns_ = columns;
  // (a tile whose Favorite is and says what it did is left alone)
  std::vector<bool> differs(favorites.size(), true);
  for (size_t i = 0; i < std::min(favorites.size(), tiles_.size()); ++i) differs[i] = !(EntryOf(favorites[i]) == EntryOf(favorites_[i]));
  favorites_ = std::move(favorites);
  while (tiles_.size() > favorites_.size()) {
    CardFavoriteTile* tile = tiles_.back();
    tiles_.pop_back();
    RemoveChildViewT(tile);
  }
  while (tiles_.size() < favorites_.size()) tiles_.push_back(AddChildView(std::make_unique<CardFavoriteTile>(this)));
  for (size_t i = 0; i < tiles_.size(); ++i)
    if (differs[i]) tiles_[i]->Bind(i);
    else tiles_[i]->Place(i);
  hint_->SetVisible(favorites_.empty());
  if (same) return false;
  if (!focused.empty()) FocusTile(focused);
  PreferredSizeChanged();
  InvalidateLayout();
  return true;
}

void CardFavorites::RefreshFacts(const std::set<int64_t>& only) {
  for (size_t i = 0; i < favorites_.size(); ++i)
    if (only.contains(favorites_[i].handle)) {
      // (also when it says what it did: its icon may be another picture)
      RefreshOutlinePin(favorites_[i]);
      tiles_[i]->Bind(i);
    }
}

void CardFavorites::SetTokens(const ThemeTokens& tokens) {
  tokens_ = tokens;
  hint_->SetInk(SkColor(tokens_.icon));
  for (CardFavoriteTile* tile : tiles_) tile->SchedulePaint();
  SchedulePaint();
}

bool CardFavorites::Dragged(const SpaceOutlineRow& favorite) const {
  return drag_ && drag_->entered && dragged_.contains(favorite.id);
}

int CardFavorites::StayingTiles() const {
  return static_cast<int>(std::ranges::count_if(favorites_, [this](const SpaceOutlineRow& favorite) { return !Dragged(favorite); }));
}

gfx::Rect CardFavorites::Shown() const {
  const views::ScrollView* scroll = views::ScrollView::GetScrollViewForContents(const_cast<CardFavorites*>(this));
  return scroll ? scroll->GetVisibleRect() : GetLocalBounds();
}

int CardFavorites::Columns(int width) const {
  return FavoriteColumns(columns_, /*collapsed=*/false, width, kFavoriteTileGap, GetLayoutConstant(LayoutConstant::kVerticalTabMinWidth));
}

bool CardFavorites::FollowDrag(const gfx::Point& point, int brings, const std::set<std::string>& dragged) {
  if (brings <= 0) return false;
  bool changed = false;
  if (!drag_) {
    dragged_ = dragged;
    const int here = static_cast<int>(std::ranges::count_if(favorites_, [&](const SpaceOutlineRow& favorite) { return dragged.contains(favorite.id); }));
    drag_ = StartFavoritesDrag(static_cast<int>(favorites_.size()), brings, here, Columns(width()));
    // The dragged tiles are drawn as the slot, here too: the grid makes room for all of them, wherever they come from.
    drag_->brings = brings;
    // (the page asks every card on every move: only a pointer in the area is in it. A tile that is dragged keeps its place until then, so the area is as tall as it was.)
    drag_->entered = false;
    drag_->enter_above = std::max(drag_->enter_above, RestHeight(width()) + kFavoriteTileGap + 1);
    drag_->stay_above = std::max(drag_->stay_above, drag_->enter_above + kFavoritesDragSlack);
    changed = true;
  }
  gfx::Point at = point;
  views::View::ConvertPointFromScreen(this, &at);
  // Rows that are scrolled out of sight are not under the pointer, whatever is there: the title and the pins, or the card's edge.
  const int below_top = at.y() - Shown().y(), slack = drag_->entered ? kFavoritesDragSlack : 0;
  if (below_top < -slack || below_top >= most_shown_ + slack) at.set_y(-kFavoritesDragSlack - 1);
  changed |= drag_->MoveTo(at.x(), at.y(), width());
  changed |= drag_->FollowGap(GetMirroredXInView(at.x()), at.y(), width());
  if (changed) {
    PreferredSizeChanged();
    InvalidateLayout();
    SchedulePaint();
    for (CardFavoriteTile* tile : tiles_) tile->SchedulePaint();
  }
  return changed;
}

void CardFavorites::EndDrag() {
  if (!drag_ && lifted_.empty()) return;
  drag_.reset();
  lifted_.clear();
  dragged_.clear();
  PreferredSizeChanged();
  InvalidateLayout();
  SchedulePaint();
  for (CardFavoriteTile* tile : tiles_) tile->SchedulePaint();
}

void CardFavorites::SetLifted(const std::set<std::string>& ids) {
  lifted_ = ids;
  for (CardFavoriteTile* tile : tiles_) tile->SchedulePaint();
}

std::optional<int> CardFavorites::DropSlot() const {
  if (!drag_ || !drag_->entered || drag_->gap < 0) return std::nullopt;
  return drag_->gap;
}

std::optional<gfx::Rect> CardFavorites::DropTile() const {
  const auto slot = DropSlot();
  if (!slot) return std::nullopt;
  const FavoriteTile tile = FavoriteTileAt(*slot, StayingTiles() + drag_->brings, drag_->columns, width());
  gfx::Rect bounds = GetMirroredRect(gfx::Rect(tile.x, tile.y, tile.width, tile.height));
  views::View::ConvertRectToScreen(this, &bounds);
  return bounds;
}

bool CardFavorites::ContainsScreenPoint(const gfx::Point& point) const {
  gfx::Rect area = GetBoundsInScreen();
  if (!favorites_.empty()) area.set_height(std::max(0, area.height() - kFavoritesRowsGap));
  if (parent()) area.Intersect(parent()->GetBoundsInScreen());
  return area.Contains(point);
}

gfx::Size CardFavorites::CalculatePreferredSize(const views::SizeBounds& available) const {
  // Under a grid comes the sidebar's gap (FavoritesArea::RowsStart); the empty card has its own room.
  if (drag_ && drag_->entered) return gfx::Size(0, drag_->over_grid + kFavoritesRowsGap);
  return gfx::Size(0, RestHeight(available.width().is_bounded() ? available.width().value() : width()) + (favorites_.empty() ? 0 : kFavoritesRowsGap));
}

int CardFavorites::RestHeight(int width) const {
  return favorites_.empty() ? kEmptyFavoritesRowHeight : FavoriteGridHeight(static_cast<int>(favorites_.size()), Columns(width));
}

void CardFavorites::Layout(PassKey) {
  // The hint is the grid's stand-in: gone while a slot is open.
  if (hint_->GetVisible()) hint_->SetBoundsRect(DropSlot() ? gfx::Rect() : gfx::Rect(0, 0, width(), kEmptyFavoritesRowHeight));
  const int columns = drag_ ? drag_->columns : Columns(width());
  const int new_tiles = DropSlot() ? drag_->brings : 0;
  const int gap = DropSlot().value_or(-1);
  const int count = StayingTiles() + new_tiles;
  int placed = 0;
  for (size_t i = 0; i < tiles_.size(); ++i) {
    // (left where it is, not painted: the press that drags it is its own, and a hidden view loses the mouse)
    if (Dragged(favorites_[i])) continue;
    const FavoriteTile tile = FavoriteTileAt(FavoriteLayoutSlot(placed++, gap, new_tiles), count, columns, width());
    tiles_[i]->SetBoundsRect(gfx::Rect(tile.x, tile.y, tile.width, tile.height));
  }
}

void CardFavorites::OnPaint(gfx::Canvas* canvas) {
  views::View::OnPaint(canvas);
  const auto slot = DropSlot();
  if (!slot) return;
  for (int i = 0; i < drag_->brings; ++i) {
    const FavoriteTile tile = FavoriteTileAt(*slot + i, StayingTiles() + drag_->brings, drag_->columns, width());
    PaintFavoriteSlot(canvas, gfx::RectF(GetMirroredRect(gfx::Rect(tile.x, tile.y, tile.width, tile.height))), SkColor(tokens_.icon));
  }
}

std::string CardFavorites::FocusedId() const {
  const auto* manager = GetFocusManager();
  const views::View* focused = manager ? manager->GetFocusedView() : nullptr;
  for (size_t i = 0; i < tiles_.size() && i < favorites_.size(); ++i)
    if (tiles_[i] == focused) return favorites_[i].id;
  return std::string();
}

bool CardFavorites::FocusTile(const std::string& id) {
  for (size_t i = 0; i < tiles_.size(); ++i)
    if (favorites_[i].id == id) {
      tiles_[i]->RequestFocus();
      return tiles_[i]->HasFocus();
    }
  return false;
}

// The arrow keys go along the grid's rows and from one row to the next.
bool CardFavorites::FocusNeighbour(size_t index, int dx, int dy) {
  const int to = static_cast<int>(index) + (base::i18n::IsRTL() ? -dx : dx) + dy * FavoriteColumnsFor(static_cast<int>(tiles_.size()), Columns(width()));
  if (to < 0 || to >= static_cast<int>(tiles_.size())) return false;
  tiles_[static_cast<size_t>(to)]->RequestFocus();
  return true;
}

BEGIN_METADATA(CardFavorites)
END_METADATA

CardFavoriteTile::CardFavoriteTile(CardFavorites* grid)
    : grid_(grid), icon_(base::BindRepeating(&views::View::SchedulePaint, base::Unretained(this))) {
  SetFocusBehavior(views::PlatformStyle::kDefaultFocusBehavior);
  GetViewAccessibility().SetRole(ax::mojom::Role::kButton);
  GetViewAccessibility().SetDefaultActionVerb(ax::mojom::DefaultActionVerb::kPress);
  set_context_menu_controller(this);
}

CardFavoriteTile::~CardFavoriteTile() = default;

void CardFavoriteTile::Place(size_t index) {
  index_ = index;
  GetViewAccessibility().SetPosInSet(static_cast<int>(index) + 1);
  GetViewAccessibility().SetSetSize(static_cast<int>(grid_->favorites().size()));
}

void CardFavoriteTile::Bind(size_t index) {
  Place(index);
  const SpaceOutlineRow& data = favorite();
  GetViewAccessibility().SetName(u"Open Favorite: " + data.title);
  if (const bool selected = data.active || data.selected; selected != said_selected_) GetViewAccessibility().SetIsSelected(said_selected_ = selected);
  SetTooltipText(data.title);
  if (data.tab) icon_.Look(grid_->profile().get(), data.tab.get());
  else icon_.LookAddress(grid_->profile().get(), GURL(data.address));
  SchedulePaint();
}

bool CardFavoriteTile::HasMenu() const {
  tabs::TabInterface* tab = favorite().tab.get();
  const auto* orientation = tab && tab->GetBrowserWindowInterface() ? tabs::VerticalTabStripStateController::From(tab->GetBrowserWindowInterface()) : nullptr;
  return orientation && orientation->ShouldDisplayVerticalTabs();
}

ui::ImageModel CardFavoriteTile::IconModel() const {
  return icon_.Model(SkColor(grid_->tokens().tab_text));
}

void CardFavoriteTile::OnPaint(gfx::Canvas* canvas) {
  const SpaceOutlineRow& data = favorite();
  // A tile a drag has taken out of the grid: its slot is drawn where it would go.
  if (grid_->Dragged(data)) return;
  const ThemeTokens& tokens = grid_->tokens();
  const FavoriteTileLook look = FavoriteTileLookFor(tokens, data.active || data.selected);
  const gfx::RectF bounds(GetLocalBounds());
  const uint8_t alpha = grid_->Lifted(data) ? kLiftedAlpha : data.alpha;
  if (alpha != 255) canvas->SaveLayerAlpha(alpha);
  PaintFavoriteTile(canvas, bounds, look);
  // Under the pointer a tile goes toward the look of the page in front, as the sidebar's does.
  if ((hot_ || pressed_) && !data.active) {
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(tokens.tab_text, SplitRowHoverAlpha(tokens.increase_contrast)));
    canvas->DrawRoundRect(bounds, GetLayoutConstant(LayoutConstant::kVerticalTabCornerRadius), flags);
  }
  const gfx::Rect at((width() - kIcon) / 2, (height() - kIcon) / 2, kIcon, kIcon);
  if (data.alert >= 0) {
    // A tile is one icon: a page that plays (or records) shows that instead of its own.
    const auto alert = static_cast<tabs::TabAlert>(data.alert);
    const ui::ColorProvider* colors = GetColorProvider();
    gfx::ScopedCanvas scoped(canvas);
    canvas->Translate(at.OffsetFromOrigin());
    gfx::PaintVectorIcon(canvas, tabs::GetAlertIcon(alert), kIcon,
                         alert == tabs::TabAlert::kAudioPlaying || !colors ? look.ink : colors->GetColor(tabs::GetAlertIndicatorColor(alert, data.active, /*is_frame_active=*/true)));
  } else {
    icon_.Paint(canvas, at, data.active || data.selected ? color_utils::IsDark(look.fill) : tokens.dark, tokens);
  }
  if (data.attention) PaintAttentionDot(canvas, FavoriteTileDot(width(), height(), base::i18n::IsRTL()), AttentionRedFor(tokens.dark), look.fill);
  if (alpha != 255) canvas->Restore();
  if (HasFocus() && focus_visible_) {
    cc::PaintFlags ring;
    ring.setAntiAlias(true);
    ring.setStyle(cc::PaintFlags::kStroke_Style);
    ring.setStrokeWidth(2);
    ring.setColor(SkColor(tokens.accent));
    gfx::RectF edge = bounds;
    edge.Inset(1.f);
    canvas->DrawRoundRect(edge, GetLayoutConstant(LayoutConstant::kVerticalTabCornerRadius) - 1, ring);
  }
}

void CardFavoriteTile::Activate() {
  // (a copy: what the page does may give the grid other Favorites)
  const SpaceOutlineRow copy = favorite();
  if (grid_->hooks().activate) grid_->hooks().activate.Run(copy);
}

bool CardFavoriteTile::OnMousePressed(const ui::MouseEvent& event) {
  press_.reset();
  if (!event.IsOnlyLeftMouseButton()) return false;
  pressed_ = true;
  // (one of a Profile with no window cannot be moved: it has no tab)
  if (favorite().tab) press_ = event.location();
  if (press_ ? !!grid_->hooks().pressed : !!grid_->hooks().press_ended) (press_ ? grid_->hooks().pressed : grid_->hooks().press_ended).Run();
  focus_visible_ = false;
  SchedulePaint();
  return true;
}

bool CardFavoriteTile::OnMouseDragged(const ui::MouseEvent& event) {
  if (press_ && grid_->hooks().dragged && grid_->hooks().dragged.Run(this, favorite(), *press_, event)) return true;
  if (const bool inside = HitTestPoint(event.location()); inside != pressed_) {
    pressed_ = inside;
    SchedulePaint();
  }
  return true;
}

void CardFavoriteTile::OnMouseReleased(const ui::MouseEvent& event) {
  const bool had_press = press_.has_value();
  press_.reset();
  pressed_ = false;
  SchedulePaint();
  if (had_press && grid_->hooks().released && grid_->hooks().released.Run(this, event)) return;
  if (!event.IsLeftMouseButton() || !HitTestPoint(event.location())) return;
  if ((event.IsShiftDown() || IsSelectionModifierDown(event)) && favorite().tab && grid_->hooks().select) {
    grid_->hooks().select.Run(SpaceOutlineRow(favorite()), event.IsShiftDown(), IsSelectionModifierDown(event));
    return;
  }
  Activate();
}

void CardFavoriteTile::OnMouseCaptureLost() {
  press_.reset();
  pressed_ = false;
  if (grid_->hooks().press_ended) grid_->hooks().press_ended.Run();
  SchedulePaint();
}

void CardFavoriteTile::OnMouseEntered(const ui::MouseEvent&) {
  hot_ = true;
  SchedulePaint();
}

void CardFavoriteTile::OnMouseExited(const ui::MouseEvent&) {
  hot_ = false;
  SchedulePaint();
}

bool CardFavoriteTile::OnKeyPressed(const ui::KeyEvent& event) {
  if (HasMenu() && event.key_code() == ui::VKEY_F10 && event.IsShiftDown() && !event.IsControlDown() && !event.IsAltDown() && !event.IsCommandDown()) {
    ShowContextMenu(GetKeyboardContextMenuLocation(), ui::mojom::MenuSourceType::kKeyboard);
    return true;
  }
  if (event.flags() & (ui::EF_SHIFT_DOWN | ui::EF_CONTROL_DOWN | ui::EF_ALT_DOWN | ui::EF_COMMAND_DOWN)) return false;
  switch (event.key_code()) {
    case ui::VKEY_RETURN:
    case ui::VKEY_SPACE:
      Activate();
      return true;
    case ui::VKEY_LEFT: return grid_->FocusNeighbour(index_, -1, 0);
    case ui::VKEY_RIGHT: return grid_->FocusNeighbour(index_, 1, 0);
    case ui::VKEY_UP: return grid_->FocusNeighbour(index_, 0, -1);
    case ui::VKEY_DOWN: return grid_->FocusNeighbour(index_, 0, 1);
    default: return false;
  }
}

void CardFavoriteTile::OnFocus() {
  views::View::OnFocus();
  focus_visible_ = !pressed_;
  ScrollRectToVisible(GetLocalBounds());
  SchedulePaint();
}

void CardFavoriteTile::OnBlur() {
  views::View::OnBlur();
  SchedulePaint();
}

ui::Cursor CardFavoriteTile::GetCursor(const ui::MouseEvent&) {
  return ui::Cursor(ui::mojom::CursorType::kPointer);
}

bool CardFavoriteTile::HandleAccessibleAction(const ui::AXActionData& action_data) {
  if (action_data.action == ax::mojom::Action::kDoDefault) {
    Activate();
    return true;
  }
  return views::View::HandleAccessibleAction(action_data);
}

void CardFavoriteTile::ShowContextMenuForViewImpl(views::View*, const gfx::Point& point, ui::mojom::MenuSourceType source_type) {
  // (The menu is of a tab, and of its sidebar: a Favorite of a Profile with no window, or with its tabs on top, has none. Answered here also then: the card behind would open the Space's.)
  if (!HasMenu()) return;
  const SpaceOutlineRow copy = favorite();
  if (grid_->hooks().menu) grid_->hooks().menu.Run(copy, point, source_type);
}

BEGIN_METADATA(CardFavoriteTile)
END_METADATA

}  // namespace crescent
