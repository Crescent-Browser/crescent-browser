// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/favorite_tile.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/layout_constants.h"
#include "crescent/playing_notes.h"
#include "crescent/sidebar_header_policy.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_provider.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_analysis.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/text_utils.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/style/typography.h"
#include "ui/views/style/typography_provider.h"
#include "ui/views/border.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"

namespace crescent {
namespace {
constexpr int kHintTextInset = 16;
constexpr int kHintTitleInset = 28;
constexpr int kHintNarrowInset = 7;
// The hint's title and text; `narrow`: in a column where they would be cut.
gfx::FontList HintFont(bool title, bool narrow) {
  const gfx::FontList base = views::TypographyProvider::Get().GetFont(views::style::CONTEXT_LABEL, views::style::STYLE_PRIMARY);
  if (title) return base.DeriveWithSizeDelta(narrow ? 0 : 1).DeriveWithWeight(gfx::Font::Weight::SEMIBOLD);
  return narrow ? base.DeriveWithSizeDelta(-1) : base;
}
constexpr float kSlotRadius = 10;
constexpr int kTileIcon = 16;
constexpr SkScalar kDashes[] = {5, 4};

// How often the notes look whether their window can be seen again.
constexpr base::TimeDelta kNotesLook = base::Seconds(1);

class PlayingNotes : public views::View {
  METADATA_HEADER(PlayingNotes, views::View)
 public:
  PlayingNotes() {
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    SetCanProcessEventsWithinSubtree(false);
    GetViewAccessibility().SetIsIgnored(true);
    // A layer of its own: a frame of the notes draws nothing of the sidebar anew.
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    SetVisible(false);
  }
  void SetNotes(bool playing, SkColor color) {
    if (color != color_) {
      color_ = color;
      SchedulePaint();
    }
    if (playing == playing_) return;
    playing_ = playing;
    began_ = base::TimeTicks::Now();
    SetVisible(playing);
    if (playing) {
      Tick();
    } else {
      timer_.Stop();
    }
  }
  void OnPaint(gfx::Canvas* canvas) override {
    const double seconds = (base::TimeTicks::Now() - began_).InSecondsF();
    for (const PlayingNote& note : PlayingNotesAt(seconds, gfx::Animation::PrefersReducedMotion())) {
      if (note.alpha > 0) PaintNote(canvas, note);
    }
  }

 private:
  void Tick() {
    SchedulePaint();
    // Nothing moves with reduced motion, nor in a window that is minimized or covered; both are looked at again now and then.
    const views::Widget* widget = GetWidget();
    const bool moves = !gfx::Animation::PrefersReducedMotion() && IsDrawn() && widget && !widget->IsMinimized() && widget->IsVisibleOnScreen();
    timer_.Start(FROM_HERE, moves ? base::Seconds(kPlayingNotesFrame) : kNotesLook, base::BindOnce(&PlayingNotes::Tick, base::Unretained(this)));
  }
  // An eighth note: a slanted head, a stem and a flag.
  void PaintNote(gfx::Canvas* canvas, const PlayingNote& note) {
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(color_, static_cast<U8CPU>(255 * std::clamp(note.alpha, 0.f, 1.f))));
    const float s = note.scale;
    const auto at = [&note, s](float x, float y) { return SkPoint::Make(note.x + x * s, note.y + y * s); };
    SkPathBuilder path;
    path.addOval(SkRect::MakeLTRB(note.x - 2.3f * s, note.y - 1.7f * s, note.x + 2.1f * s, note.y + 1.7f * s));
    path.moveTo(at(1.1f, 0)).lineTo(at(1.1f, -8)).lineTo(at(2.1f, -8));
    path.quadTo(at(2.5f, -5.9f), at(4.6f, -5.0f)).lineTo(at(4.2f, -3.6f)).quadTo(at(2.9f, -4.3f), at(2.1f, -5.3f));
    path.lineTo(at(2.1f, 0)).close();
    canvas->DrawPath(path.detach(), flags);
  }

  bool playing_ = false;
  SkColor color_ = SK_ColorWHITE;
  base::TimeTicks began_;
  base::OneShotTimer timer_;
};
BEGIN_METADATA(PlayingNotes)
END_METADATA
}  // namespace

FavoriteTileLook FavoriteTileLookFor(const ThemeTokens& tokens, bool active) {
  FavoriteTileLook look;
  look.fill = SkColor(active ? tokens.tab_selected : tokens.tab_hover);
  // kColorVerticalTabPinnedOutline: the strip's shadow on a dark sidebar (none: theme_mixer.cc), else the line between tabs.
  if (!tokens.dark) look.outline = SkColor(tokens.separator);
  look.ink = SkColor(active ? tokens.tab_selected_text : tokens.tab_text);
  return look;
}

void PaintFavoriteTile(gfx::Canvas* canvas, const gfx::RectF& bounds, const FavoriteTileLook& look) {
  const float radius = GetLayoutConstant(LayoutConstant::kVerticalTabCornerRadius);
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(look.fill);
  canvas->DrawRoundRect(bounds, radius, flags);
  if (SkColorGetA(look.outline) == 0) return;
  const float line = GetLayoutConstant(LayoutConstant::kVerticalTabPinnedBorderThickness);
  gfx::RectF edge = bounds;
  edge.Inset(line / 2);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(line);
  flags.setColor(look.outline);
  canvas->DrawRoundRect(edge, radius - line / 2, flags);
}

void PaintFavoriteSlot(gfx::Canvas* canvas, gfx::RectF bounds, SkColor ink) {
  bounds.Inset(1);
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(SkColorSetA(ink, 30));
  canvas->DrawRoundRect(bounds, kSlotRadius, flags);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1.5f);
  flags.setColor(SkColorSetA(ink, 110));
  flags.setPathEffect(cc::PathEffect::MakeDash(kDashes, 2, 0));
  canvas->DrawRoundRect(bounds, kSlotRadius, flags);
}

void PaintFavoriteDragTile(gfx::Canvas* canvas, gfx::RectF bounds, SkColor fill, SkColor ink, const gfx::ImageSkia& icon) {
  const gfx::PointF centre = bounds.CenterPoint();
  bounds.Inset(1);
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(fill);
  canvas->DrawRoundRect(bounds, kSlotRadius, flags);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1);
  flags.setColor(SkColorSetA(ink, 40));
  canvas->DrawRoundRect(bounds, kSlotRadius, flags);
  if (icon.isNull()) return;
  canvas->DrawImageInt(icon, 0, 0, icon.width(), icon.height(), static_cast<int>(centre.x()) - kTileIcon / 2, static_cast<int>(centre.y()) - kTileIcon / 2,
                       kTileIcon, kTileIcon, /*filter=*/true);
}

std::unique_ptr<views::View> CreatePlayingNotes() { return std::make_unique<PlayingNotes>(); }

void UpdatePlayingNotes(views::View* view, bool playing, const gfx::ImageSkia& icon, SkColor fill, SkColor ink, const gfx::Size& tile) {
  auto* notes = views::AsViewClass<PlayingNotes>(view);
  if (!notes) return;
  SkColor color = ink;
  if (playing && !icon.isNull() && icon.bitmap() && !icon.bitmap()->drawsNothing()) {
    // (the icon's own colour, moved towards the ink until it can be seen on the tile)
    color = color_utils::BlendForMinContrast(color_utils::CalculateKMeanColorOfBitmap(*icon.bitmap()), SkColorSetA(fill, SK_AlphaOPAQUE), ink, 2.6f).color;
  }
  const int middle = tile.width() / 2;
  const int x = base::i18n::IsRTL() ? middle - kPlayingNotesFromIconX - kPlayingNotesWidth : middle + kPlayingNotesFromIconX;
  notes->SetBounds(x, tile.height() / 2 + kPlayingNotesFromIconY - kPlayingNotesHeight, kPlayingNotesWidth, kPlayingNotesHeight);
  notes->SetNotes(playing, color);
}

void PaintAttentionDot(gfx::Canvas* canvas, const AttentionDot& dot, SkColor red, SkColor ring) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(ring);
  canvas->DrawCircle(gfx::PointF(dot.x, dot.y), dot.Outer(), flags);
  flags.setColor(red);
  canvas->DrawCircle(gfx::PointF(dot.x, dot.y), dot.radius, flags);
}

FavoritesHintCard::FavoritesHintCard(base::RepeatingClosure close) {
  GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
  GetViewAccessibility().SetName(u"Drag to add Favorites");
  title_ = AddChildView(std::make_unique<views::Label>(u"Drag to add Favorites"));
  title_->SetFontList(HintFont(/*title=*/true, narrow_));
  subtitle_ = AddChildView(std::make_unique<views::Label>(u"Favorites keep your most used sites and apps close"));
  subtitle_->SetMultiLine(true);
  subtitle_->SetMaxLines(2);
  for (views::Label* label : {title_.get(), subtitle_.get()}) {
    label->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    label->SetSubpixelRenderingEnabled(false);
    label->SetAutoColorReadabilityEnabled(false);
  }
  if (!close) return;
  close_ = AddChildView(std::make_unique<views::LabelButton>(std::move(close), u"✕"));
  close_->SetTextSubpixelRenderingEnabled(false);
  close_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
  close_->SetBorder(nullptr);
  close_->GetViewAccessibility().SetName(u"Close the Favorites tip");
  close_->SetTooltipText(u"Close");
}

void FavoritesHintCard::SetInk(SkColor ink) {
  ink_ = ink;
  UpdateInk();
}

void FavoritesHintCard::OnThemeChanged() {
  views::View::OnThemeChanged();
  UpdateInk();
}

void FavoritesHintCard::UpdateInk() {
  const SkColor ink = Ink();
  title_->SetEnabledColor(ink);
  subtitle_->SetEnabledColor(SkColorSetA(ink, 190));
  if (close_) close_->SetEnabledTextColors(SkColorSetA(ink, 200));
  SchedulePaint();
}

void FavoritesHintCard::OnBoundsChanged(const gfx::Rect&) {
  // (a line breaks at a word: two lines hold a little less than twice their width)
  const int width = Card().width();
  const bool narrow = gfx::GetStringWidth(title_->GetText(), HintFont(true, false)) > width - 2 * kHintTitleInset ||
                      gfx::GetStringWidth(subtitle_->GetText(), HintFont(false, false)) > 2 * (width - 2 * kHintTextInset) * 9 / 10;
  if (narrow == narrow_) return;
  narrow_ = narrow;
  title_->SetFontList(HintFont(true, narrow_));
  subtitle_->SetFontList(HintFont(false, narrow_));
}

void FavoritesHintCard::Layout(PassKey) {
  const gfx::Rect card = Card();
  if (close_) close_->SetBounds(card.right() - 26, card.y() + 4, 22, 22);
  // The text keeps clear of the dashed border: 16 at the sides, at least 12 below the second line.
  const int title_inset = narrow_ ? kHintNarrowInset : kHintTitleInset, text_inset = narrow_ ? kHintNarrowInset : kHintTextInset;
  title_->SetBounds(card.x() + title_inset, card.y() + 38, std::max(0, card.width() - 2 * title_inset), 20);
  const int text_width = std::max(0, card.width() - 2 * text_inset);
  subtitle_->SetBounds(card.x() + text_inset, card.y() + 60, text_width,
                       std::min(subtitle_->GetHeightForWidth(text_width), card.height() - 60 - 12));
}

void FavoritesHintCard::OnPaint(gfx::Canvas* canvas) {
  const gfx::Rect card = Card();
  const SkColor ink = Ink();
  cc::PaintFlags border;
  border.setAntiAlias(true);
  border.setStyle(cc::PaintFlags::kStroke_Style);
  border.setStrokeWidth(1.5f);
  border.setColor(SkColorSetA(ink, 110));
  border.setPathEffect(cc::PathEffect::MakeDash(kDashes, 2, 0));
  canvas->DrawRoundRect(gfx::RectF(card), 12, border);
  // A star in a filled circle, as in Arc.
  const gfx::PointF center(card.CenterPoint().x(), card.y() + 22);
  cc::PaintFlags disc;
  disc.setAntiAlias(true);
  disc.setColor(ink);
  canvas->DrawCircle(center, 11, disc);
  SkPathBuilder star;
  for (int i = 0; i < 10; ++i) {
    const float radius = i % 2 ? 2.9f : 7.0f;
    const float angle = -1.5707963f + i * 0.62831853f;
    const SkPoint point = SkPoint::Make(center.x() + radius * std::cos(angle), center.y() + radius * std::sin(angle));
    if (i == 0) star.moveTo(point); else star.lineTo(point);
  }
  star.close();
  cc::PaintFlags fill;
  fill.setAntiAlias(true);
  fill.setColor(color_utils::IsDark(ink) ? SK_ColorWHITE : SkColorSetRGB(36, 36, 40));
  canvas->DrawPath(star.detach(), fill);
}

// The grid's width (the sidebar's container keeps a right-hand padding).
gfx::Rect FavoritesHintCard::Card() const {
  return gfx::Rect(1, 4, std::max(0, width() - end_padding_ - 2), kEmptyFavoritesRowHeight - 12);
}

SkColor FavoritesHintCard::Ink() const {
  if (ink_) return *ink_;
  return GetColorProvider() ? GetColorProvider()->GetColor(kColorToolbarButtonIcon) : SK_ColorWHITE;
}

BEGIN_METADATA(FavoritesHintCard)
END_METADATA

}  // namespace crescent
