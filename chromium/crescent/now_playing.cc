// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/now_playing.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/containers/flat_map.h"
#include "base/containers/flat_set.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ptr_util.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/notreached.h"
#include "base/observer_list.h"
#include "base/observer_list_types.h"
#include "base/scoped_observation.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "base/timer/timer.h"
#include "base/unguessable_token.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "skia/ext/image_operations.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/recently_audible_helper.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/ui/tab_ui_helper.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_muted_utils.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "components/tabs/public/tab_interface.h"
#include "components/vector_icons/vector_icons.h"
#include "ui/views/controls/slider.h"
#include "content/public/browser/media_session.h"
#include "content/public/browser/media_session_service.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "crescent/sidebar_card.h"
#include "crescent/now_playing_policy.h"
#include "crescent/profile_handoff.h"
#include "crescent/workspace_commands.h"
#include "mojo/public/cpp/bindings/receiver.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "services/media_session/public/cpp/media_image.h"
#include "services/media_session/public/cpp/media_image_manager.h"
#include "services/media_session/public/cpp/media_metadata.h"
#include "services/media_session/public/cpp/media_position.h"
#include "services/media_session/public/mojom/media_controller.mojom.h"
#include "services/media_session/public/mojom/media_session.mojom.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkImageInfo.h"
#include "ui/base/base_window.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/native_ui_types.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/base_window.h"
#include "ui/base/models/image_model.h"
#include "ui/color/color_provider.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/geometry/skia_conversions.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/image/image_skia_operations.h"
#include "ui/gfx/scoped_canvas.h"
#include "ui/gfx/text_constants.h"
#include "ui/gfx/text_utils.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/fill_layout.h"
#include "ui/views/style/typography.h"
#include "ui/views/style/typography_provider.h"
#include "ui/views/view.h"
#include "ui/views/view_observer.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace crescent {

#if !BUILDFLAG(IS_MAC) && !BUILDFLAG(IS_WIN)
std::vector<gfx::Rect> WindowsAbove(gfx::NativeWindow) {
  return {};
}
#endif

namespace {

using media_session::mojom::MediaSessionAction;
using media_session::mojom::MediaSessionInfo;

// The card at the foot of the sidebar: the artwork with the title and the artist beside it, the bar with its times (only for media with a length), and
// the buttons in the middle of the last row.
constexpr int kDockArt = 40;
constexpr int kDockTop = 9;       // above the artwork
constexpr int kDockSide = 9;
constexpr int kDockSeekHeight = 14;
constexpr int kDockButtonsHeight = 30;
// The card beside a Favorite, wide and low, as Dia's: the artwork, the title and the artist, the buttons at the right, the bar under them.
constexpr int kBesideWidth = 344;
constexpr int kBesideHeight = 86;
constexpr int kBesideArt = 64;
constexpr int kBesideSide = 11;
constexpr int kButtonSize = 26;
constexpr int kPlayButtonSize = 32;
constexpr int kCloseSize = 20;
// The page's icon on the corner of the artwork: how far it stands out of it.
constexpr int kBadge = 18;
constexpr int kBadgeOut = 4;
// The room for a time at either end of the bar ("-1:02:05" fits).
constexpr int kTimeWidth = 34;
constexpr int kLongTimeWidth = 44;
// The artwork asked of the page (pixels), which is also the size it is kept at.
constexpr int kArtMinimumPx = 32;
constexpr int kArtDesiredPx = 128;
// How often a page partly covered by other windows is measured again.
constexpr base::TimeDelta kCoverRecheck = base::Seconds(1);
// Narrower than this (a collapsed sidebar), the card takes no room.
constexpr int kMinCardWidth = 150;
// Narrower than this, a card with track buttons has no room for picture-in-picture (which its tab's page has too).
constexpr int kAllButtonsWidth = 2 * 6 + 5 * kButtonSize + kPlayButtonSize;

// One tab's media session: whether it plays, can be paused, and what it is.
class MediaWatch : public media_session::mojom::MediaSessionObserver {
 public:
  MediaWatch(content::MediaSession* session, base::RepeatingClosure changed) : changed_(std::move(changed)) {
    info_ = session->GetMediaSessionInfoSync();
    metadata_ = session->GetMediaSessionMetadata();
    for (MediaSessionAction action : session->GetMediaSessionActionsSync()) actions_.insert(action);
    session->AddObserver(receiver_.BindNewPipeAndPassRemote());
  }
  MediaWatch(const MediaWatch&) = delete;
  MediaWatch& operator=(const MediaWatch&) = delete;
  ~MediaWatch() override = default;

  bool active() const { return info_ && info_->state != MediaSessionInfo::SessionState::kInactive; }
  bool playing() const {
    return active() && info_->playback_state == media_session::mojom::MediaPlaybackState::kPlaying;
  }
  bool controllable() const { return active() && info_->is_controllable; }
  // The page handles this action (track buttons), or Chromium can do it for
  // the page's players (picture-in-picture).
  bool can(MediaSessionAction action) const { return active() && actions_.contains(action); }
  bool in_picture_in_picture() const {
    return active() &&
           info_->picture_in_picture_state == media_session::mojom::MediaPictureInPictureState::kInPictureInPicture;
  }
  const media_session::MediaMetadata& metadata() const { return metadata_; }
  const std::vector<media_session::MediaImage>& artwork() const { return artwork_; }
  // Where the media is, and its length; none when the page doesn't say.
  const std::optional<media_session::MediaPosition>& position() const { return position_; }

  // media_session::mojom::MediaSessionObserver:
  void MediaSessionInfoChanged(media_session::mojom::MediaSessionInfoPtr info) override {
    info_ = std::move(info);
    changed_.Run();
  }
  void MediaSessionMetadataChanged(const std::optional<media_session::MediaMetadata>& metadata) override {
    metadata_ = metadata.value_or(media_session::MediaMetadata());
    changed_.Run();
  }
  void MediaSessionActionsChanged(const std::vector<MediaSessionAction>& actions) override {
    actions_ = base::flat_set<MediaSessionAction>(actions.begin(), actions.end());
    changed_.Run();
  }
  void MediaSessionImagesChanged(
      const base::flat_map<media_session::mojom::MediaSessionImageType, std::vector<media_session::MediaImage>>&
          images) override {
    auto it = images.find(media_session::mojom::MediaSessionImageType::kArtwork);
    artwork_ = it != images.end() ? it->second : std::vector<media_session::MediaImage>();
    changed_.Run();
  }
  void MediaSessionPositionChanged(const std::optional<media_session::MediaPosition>& position) override {
    position_ = position;
    changed_.Run();
  }

 private:
  media_session::mojom::MediaSessionInfoPtr info_;
  media_session::MediaMetadata metadata_;
  base::flat_set<MediaSessionAction> actions_;
  std::vector<media_session::MediaImage> artwork_;
  std::optional<media_session::MediaPosition> position_;
  base::RepeatingClosure changed_;
  mojo::Receiver<media_session::mojom::MediaSessionObserver> receiver_{this};
};

// The site a page is on, as the card's second line ("www." dropped).
std::u16string SiteOf(const GURL& url) {
  std::string host(url.host());
  if (host.starts_with("www.")) host.erase(0, 4);
  return base::UTF8ToUTF16(host);
}

// The middle of a picture, square, at the size it is asked for (drawn smaller, it is sharp on every screen). The page's artwork
// comes back as RGBA; images on screen need the native pixel order.
gfx::ImageSkia CoverSquare(const SkBitmap& bitmap) {
  const int side = std::min(bitmap.width(), bitmap.height());
  if (side <= 0) return gfx::ImageSkia();
  SkBitmap square;
  const SkImageInfo info = SkImageInfo::MakeN32Premul(side, side);
  if (!square.tryAllocPixels(info) ||
      !bitmap.readPixels(info, square.getPixels(), square.rowBytes(), (bitmap.width() - side) / 2,
                         (bitmap.height() - side) / 2)) {
    return gfx::ImageSkia();
  }
  square.setImmutable();
  const gfx::ImageSkia whole = gfx::ImageSkia::CreateFrom1xBitmap(square);
  if (side <= kArtDesiredPx) return whole;
  return gfx::ImageSkiaOperations::CreateResizedImage(whole, skia::ImageOperations::RESIZE_BEST,
                                                      gfx::Size(kArtDesiredPx, kArtDesiredPx));
}

// The media's artwork in a rounded tile with the page's icon on its corner; without artwork, the icon alone in the tile. An icon stands on
// white, as sites draw theirs for a light tab: a black one would not show on the card.
class NowPlayingArt : public views::View {
  METADATA_HEADER(NowPlayingArt, views::View)

 public:
  // `badge`: the page's icon on the corner (not beside a Favorite, whose tile shows it).
  NowPlayingArt(int size, bool badge) : size_(size), badge_(badge) { SetCanProcessEventsWithinSubtree(false); }
  void Set(const gfx::ImageSkia& art, const ui::ImageModel& favicon, const SidebarCardLook& look) {
    art_ = art;
    favicon_ = favicon;
    look_ = look;
    SchedulePaint();
  }
  // The tile, and the room its badge takes beyond it.
  int Extent() const { return size_ + (badge_ ? kBadgeOut : 0); }
  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::Rect tile(0, 0, size_, size_);
    if (art_.isNull()) {
      PaintIcon(canvas, gfx::RectF(tile), 8, size_ >= kBesideArt ? 32 : 22);
      return;
    }
    {
      gfx::ScopedCanvas scoped(canvas);
      canvas->ClipPath(SkPath::RRect(SkRRect::MakeRectXY(gfx::RectToSkRect(tile), 7, 7)), true);
      canvas->DrawImageInt(art_, 0, 0, art_.width(), art_.height(), 0, 0, size_, size_, true);
    }
    if (!badge_ || favicon_.IsEmpty()) return;
    const gfx::RectF plate(size_ + kBadgeOut - kBadge, size_ + kBadgeOut - kBadge, kBadge, kBadge);
    // A ring of the card's own colour sets it off from the picture.
    gfx::RectF ring = plate;
    ring.Outset(1.5f);
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(look_.surface);
    canvas->DrawRoundRect(ring, 6.5f, flags);
    PaintIcon(canvas, plate, 5, 14);
  }

 private:
  void PaintIcon(gfx::Canvas* canvas, const gfx::RectF& plate, float radius, int icon_size) {
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetRGB(0xF6, 0xF6, 0xF7));
    canvas->DrawRoundRect(plate, radius, flags);
    if (favicon_.IsEmpty() || !GetColorProvider()) return;
    // The browser's own icon (a globe) takes the theme's colour, which may be as light as the plate.
    const ui::ImageModel model = favicon_.IsVectorIcon()
                                     ? ui::ImageModel::FromVectorIcon(*favicon_.GetVectorIcon().vector_icon(),
                                                                      SkColorSetRGB(0x5F, 0x60, 0x66), icon_size)
                                     : favicon_;
    const gfx::ImageSkia icon = model.Rasterize(GetColorProvider());
    canvas->DrawImageInt(icon, 0, 0, icon.width(), icon.height(),
                         static_cast<int>(plate.x() + (plate.width() - icon_size) / 2),
                         static_cast<int>(plate.y() + (plate.height() - icon_size) / 2), icon_size, icon_size, true);
  }

  const int size_;
  const bool badge_;
  gfx::ImageSkia art_;
  ui::ImageModel favicon_;
  SidebarCardLook look_;
};
BEGIN_METADATA(NowPlayingArt)
END_METADATA

// The card's text area: artwork (or the page's icon), title and artist or site.
// Pressing it goes back to the tab.
class NowPlayingBody : public views::Button {
  METADATA_HEADER(NowPlayingBody, views::Button)

 public:
  NowPlayingBody(PressedCallback callback, bool beside) : views::Button(std::move(callback)), beside_(beside) {
    art_ = AddChildView(std::make_unique<NowPlayingArt>(beside ? kBesideArt : kDockArt, /*badge=*/!beside));
    title_ = AddChildView(std::make_unique<views::Label>());
    title_->SetFontList(title_->font_list().DeriveWithSizeDelta(beside ? 1 : 0).DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
    subtitle_ = AddChildView(std::make_unique<views::Label>());
    subtitle_->SetFontList(subtitle_->font_list().DeriveWithSizeDelta(beside ? 0 : -1));
    for (views::Label* label : {title_.get(), subtitle_.get()}) {
      label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      label->SetElideBehavior(gfx::ELIDE_TAIL);
      label->SetSubpixelRenderingEnabled(false);
      label->SetAutoColorReadabilityEnabled(false);
      label->SetCanProcessEventsWithinSubtree(false);
    }
  }
  void Set(const gfx::ImageSkia& art, const ui::ImageModel& favicon, const SidebarCardLook& look, const std::u16string& title,
           const std::u16string& subtitle) {
    art_->Set(art, favicon, look);
    title_->SetText(title);
    subtitle_->SetText(subtitle);
    title_->SetEnabledColor(SkColor(look.ink));
    subtitle_->SetEnabledColor(SkColor(look.dim));
    GetViewAccessibility().SetName(base::StrCat({u"Go to ", title}));
    SetTooltipText(title);
    // The second line, the artist or the site, for a screen reader. (After the tooltip, which may set a description of its own.)
    if (subtitle.empty()) GetViewAccessibility().RemoveDescription();
    else GetViewAccessibility().SetDescription(subtitle);
  }
  // Where the two lines end (the buttons beside them begin), from the body's left edge, and whether the bar is under them.
  void SetTextEnd(int end, bool bar) {
    if (text_end_ == end && bar_ == bar) return;
    text_end_ = end;
    bar_ = bar;
    InvalidateLayout();
  }
  static int TextInset(bool beside) { return beside ? kBesideSide + kBesideArt + 12 : kDockSide + kDockArt + kBadgeOut + 7; }
  void Layout(PassKey) override {
    const int x = TextInset(beside_);
    const int w = std::max(0, std::min(text_end_, width()) - x);
    if (beside_) {
      art_->SetBounds(kBesideSide, (height() - kBesideArt) / 2, art_->Extent(), art_->Extent());
      const int top = bar_ ? 13 : (height() - 36) / 2;
      title_->SetBounds(x, top, w, 18);
      subtitle_->SetBounds(x, top + 19, w, 17);
      return;
    }
    art_->SetBounds(kDockSide, kDockTop, art_->Extent(), art_->Extent());
    title_->SetBounds(x, kDockTop + 3, w, 17);
    subtitle_->SetBounds(x, kDockTop + 21, w, 15);
  }

 private:
  const bool beside_;
  raw_ptr<NowPlayingArt> art_ = nullptr;
  raw_ptr<views::Label> title_ = nullptr;
  raw_ptr<views::Label> subtitle_ = nullptr;
  int text_end_ = 0;
  bool bar_ = false;
};
BEGIN_METADATA(NowPlayingBody)
END_METADATA

// The time at one end of the bar. Painted, not a label: a label that says something else lays the whole sidebar out again, every second.
class NowPlayingClock : public views::View {
  METADATA_HEADER(NowPlayingClock, views::View)

 public:
  explicit NowPlayingClock(bool at_end) : at_end_(at_end) {
    SetCanProcessEventsWithinSubtree(false);
    // (the bar says both)
    GetViewAccessibility().SetIsIgnored(true);
    font_ = views::TypographyProvider::Get().GetFont(views::style::CONTEXT_LABEL, views::style::STYLE_PRIMARY).DeriveWithSizeDelta(-2);
  }
  void Set(const std::u16string& text, SkColor color) {
    if (text == text_ && color == color_) return;
    text_ = text;
    color_ = color;
    SchedulePaint();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    canvas->DrawStringRectWithFlags(text_, font_, color_, GetLocalBounds(),
                                    (at_end_ ? gfx::Canvas::TEXT_ALIGN_RIGHT : gfx::Canvas::TEXT_ALIGN_LEFT) |
                                        gfx::Canvas::NO_SUBPIXEL_RENDERING);
  }

 private:
  const bool at_end_;
  gfx::FontList font_;
  std::u16string text_;
  SkColor color_ = SK_ColorWHITE;
};
BEGIN_METADATA(NowPlayingClock)
END_METADATA

// The card's seek bar: a line between the two times showing how far the media
// has played. Click or drag it to seek, or focus it and use the arrow keys
// (a tenth of the length a step). Only for media whose page lets Crescent
// seek and says how long it is; the card keeps it through a gap between
// tracks, when it takes no input (SetSeekable).
class NowPlayingSeekBar : public views::Slider,
                          public views::SliderListener,
                          public views::ViewObserver {
  METADATA_HEADER(NowPlayingSeekBar, views::Slider)

 public:
  // `dragged`: the knob moved under the pointer, or the drag is over: DraggedTo() has changed.
  NowPlayingSeekBar(base::RepeatingCallback<void(base::TimeDelta)> seek, base::RepeatingClosure dragged)
      : views::Slider(this), seek_(std::move(seek)), dragged_(std::move(dragged)) {
    GetViewAccessibility().SetName(u"Position");
    self_observation_.Observe(this);
  }
  NowPlayingSeekBar(const NowPlayingSeekBar&) = delete;
  NowPlayingSeekBar& operator=(const NowPlayingSeekBar&) = delete;
  ~NowPlayingSeekBar() override = default;

  void SetInk(SkColor ink) {
    if (ink_ == ink) return;
    ink_ = ink;
    SchedulePaint();
  }
  // Whether the media can be sought right now.
  void SetSeekable(bool seekable) { seekable_ = seekable; }
  // Shows where the media is; while the bar is dragged, only remembers it.
  // Moving on by itself fires no accessibility events: a screen reader
  // resting on the bar reads the time when asked, not every step.
  void Show(base::TimeDelta position, base::TimeDelta duration) {
    if (!duration.is_positive()) {
      Clear();
      return;
    }
    duration_ = duration;
    shown_value_ = static_cast<float>(std::clamp(position / duration, 0.0, 1.0));
    if (!dragging_) SetQuietly(shown_value_);
  }
  // No position to show, between tracks: back to the start.
  void Clear() {
    duration_ = base::TimeDelta();
    shown_value_ = 0;
    if (!dragging_) SetQuietly(0);
  }
  // Where the media would go if the knob were let go now; none while it is not dragged, or would seek nothing.
  std::optional<base::TimeDelta> DraggedTo() const {
    if (!dragging_ || drag_cancelled_ || !seekable_) return std::nullopt;
    return duration_ * GetValue();
  }
  // The card moved to another tab: a drag in progress no longer seeks.
  void CancelDrag() { drag_cancelled_ = dragging_; }

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::RectF bounds(GetContentsBounds());
    // Between tracks (not seekable right now) it never looks grabbable.
    const bool active = seekable_ && (IsMouseHovered() || HasFocus() || dragging_);
    const float thickness = active ? 6 : 5;
    const float x = bounds.x() + kKnob;
    const float width = std::max(0.f, bounds.width() - 2 * kKnob);
    const float y = bounds.CenterPoint().y();
    const float played = GetAnimatingValue() * width;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(ink_, 72));
    canvas->DrawRoundRect(gfx::RectF(x, y - thickness / 2, width, thickness), thickness / 2, flags);
    flags.setColor(SkColorSetA(ink_, active ? 255 : 225));
    canvas->DrawRoundRect(gfx::RectF(x, y - thickness / 2, played, thickness), thickness / 2, flags);
    if (active) canvas->DrawCircle(gfx::PointF(x + played, y), kKnob, flags);
  }
  void OnMouseEntered(const ui::MouseEvent&) override { SchedulePaint(); }
  void OnMouseExited(const ui::MouseEvent&) override { SchedulePaint(); }
  // Capture can go (a menu opens) without a release.
  void OnMouseCaptureLost() override {
    views::Slider::OnMouseCaptureLost();
    AbandonDrag();
  }
  // After an abandoned drag, the root view may still send its drags here
  // (capture stays with the bar): they move nothing and seek nothing.
  void OnMouseEvent(ui::MouseEvent* event) override {
    const bool drag = event->type() == ui::EventType::kMouseDragged ||
                      (event->type() == ui::EventType::kMouseMoved && event->IsAnyButton());
    if (stray_drag_ && drag) {
      event->SetHandled();
      return;
    }
    views::Slider::OnMouseEvent(event);
  }

 private:
  static constexpr float kKnob = 5;

  void SetQuietly(float value) {
    SetEnableAccessibilityEvents(false);
    SetValue(value);
    SetEnableAccessibilityEvents(true);
    UpdateAccessibleValue();
  }
  // Ends a drag without seeking, back to where the media is. Drags the root
  // view still sends here are dropped until the release or the next press.
  void AbandonDrag() {
    if (!dragging_) return;
    dragging_ = false;
    stray_drag_ = true;
    SetQuietly(shown_value_);
    SchedulePaint();
  }

  // views::Slider:
  SkColor GetThumbColor() const override { return ink_; }
  SkColor GetTroughColor() const override { return SkColorSetA(ink_, 72); }
  void UpdateAccessibleValue() override {
    views::ScopedAccessibilityEventBlocker blocker(GetViewAccessibility());
    GetViewAccessibility().SetValue(
        duration_.is_positive()
            ? base::StrCat({NowPlayingTime((duration_ * GetValue()).InSecondsF()), u" of ",
                            NowPlayingTime(duration_.InSecondsF())})
            : std::u16string(u"Unknown"));
    GetViewAccessibility().SetValueForRange(GetValue());
  }

  // views::ViewObserver: hidden mid-drag (the card switched to a tab that
  // can't seek, or went away), the bar never gets the release, since a view
  // that isn't drawn takes no events.
  void OnViewVisibilityChanged(views::View*, views::View*, bool visible) override {
    if (!visible) AbandonDrag();
  }

  // views::SliderListener:
  void SliderValueChanged(views::Slider*, float value, float, views::SliderChangeReason reason) override {
    // A key or an accessibility action seeks at once; a drag on release.
    if (reason != views::SliderChangeReason::kByUser) return;
    if (dragging_) {
      dragged_.Run();
      return;
    }
    if (!seekable_) {
      // Nothing to seek: the knob goes back to where the media is. The inner
      // change comes back here as kByApi.
      SetQuietly(shown_value_);
      return;
    }
    seek_.Run(duration_ * value);
  }
  void SliderDragStarted(views::Slider*) override {
    // Before the press moves the knob to the pointer; the knob is drawn where
    // it is sliding to, so that is where the press found it.
    dragging_ = true;
    stray_drag_ = false;
    // A drag that starts while nothing can be sought (between tracks) never
    // seeks, even if the next track allows it before the release.
    drag_cancelled_ = !seekable_;
    press_value_ = GetAnimatingValue();
    SchedulePaint();
  }
  void SliderDragEnded(views::Slider*) override {
    if (!dragging_) {
      // The end of a drag abandoned above.
      stray_drag_ = false;
      SetQuietly(shown_value_);
      return;
    }
    dragging_ = false;
    SchedulePaint();
    // Pressing the knob and letting go without moving rounds the value to a
    // whole pixel; that isn't a seek.
    const float track = std::max(1.f, width() - 2 * kKnob);
    if (drag_cancelled_ || !seekable_ || std::abs(GetValue() - press_value_) * track < 1.5f) {
      SetQuietly(shown_value_);
      return;
    }
    seek_.Run(duration_ * GetValue());
  }

  base::RepeatingCallback<void(base::TimeDelta)> seek_;
  base::RepeatingClosure dragged_;
  base::TimeDelta duration_;
  // Where the media is, as last shown or reported.
  float shown_value_ = 0;
  SkColor ink_ = SK_ColorWHITE;
  bool seekable_ = false;
  bool dragging_ = false;
  bool stray_drag_ = false;
  bool drag_cancelled_ = false;
  float press_value_ = 0;
  base::ScopedObservation<views::View, views::ViewObserver> self_observation_{this};
};
BEGIN_METADATA(NowPlayingSeekBar)
END_METADATA

// Which page the media keys act on: the media session the browser's active media controller is bound to, which is the one it tells macOS's Now
// Playing of and sends the keys to (content's ActiveMediaSessionController follows the same). Any Profile's.
class KeysWatch : public media_session::mojom::MediaControllerObserver {
 public:
  explicit KeysWatch(base::RepeatingClosure changed) : changed_(std::move(changed)) {
    content::GetMediaSessionService().BindMediaControllerManager(manager_.BindNewPipeAndPassReceiver());
    manager_->CreateActiveMediaController(controller_.BindNewPipeAndPassReceiver());
    controller_->AddObserver(receiver_.BindNewPipeAndPassRemote());
  }
  KeysWatch(const KeysWatch&) = delete;
  KeysWatch& operator=(const KeysWatch&) = delete;
  ~KeysWatch() override = default;

  // Asked only of a page that has a media session.
  bool On(content::WebContents* contents) const {
    return session_ && content::MediaSession::GetRequestIdFromWebContents(contents) == *session_;
  }

  // media_session::mojom::MediaControllerObserver:
  void MediaSessionChanged(const std::optional<base::UnguessableToken>& session) override {
    if (session_ == session) return;
    session_ = session;
    changed_.Run();
  }
  void MediaSessionInfoChanged(media_session::mojom::MediaSessionInfoPtr) override {}
  void MediaSessionMetadataChanged(const std::optional<media_session::MediaMetadata>&) override {}
  void MediaSessionActionsChanged(const std::vector<MediaSessionAction>&) override {}
  void MediaSessionPositionChanged(const std::optional<media_session::MediaPosition>&) override {}

 private:
  base::RepeatingClosure changed_;
  std::optional<base::UnguessableToken> session_;
  mojo::Remote<media_session::mojom::MediaControllerManager> manager_;
  mojo::Remote<media_session::mojom::MediaController> controller_;
  mojo::Receiver<media_session::mojom::MediaControllerObserver> receiver_{this};
};

// Calls back when a tab's page is shown, covered or hidden.
class VisibilityWatch : public content::WebContentsObserver {
 public:
  VisibilityWatch(content::WebContents* contents, base::RepeatingClosure changed)
      : content::WebContentsObserver(contents), changed_(std::move(changed)) {}
  void OnVisibilityChanged(content::Visibility) override { changed_.Run(); }

 private:
  base::RepeatingClosure changed_;
};

// The tabs of every Profile's windows (a private window's alone, for its own), each with its sound and, from
// its first sound on, its media session watched. Each window's
// card picks from these, so a page playing in one window can be paused from
// another, and closing or pausing it from a card counts everywhere. One per
// Profile, alive while a window has a place for the card. All event-driven.
class NowPlayingTracker : public TabStripModelObserver, public BrowserCollectionObserver, public ProfileObserver {
 public:
  class Observer : public base::CheckedObserver {
   public:
    virtual void OnNowPlayingChanged() = 0;
  };

  struct Entry {
    base::WeakPtr<BrowserWindowInterface> window;
    base::WeakPtr<tabs::TabInterface> tab;
    base::WeakPtr<content::WebContents> contents;
    std::unique_ptr<MediaWatch> watch;
    std::unique_ptr<VisibilityWatch> visibility;
    base::CallbackListSubscription audible;
    // As of the last update.
    bool playing = false;
    bool controllable = false;
    bool sustained = false;
    // Shown in a window, at least kNowPlayingShownFraction of it uncovered.
    bool seen = false;
    // Its media is gone, or cannot be paused yet, since a moment ago: it may be between two tracks.
    bool gap = false;
    bool was_controllable = false;
    base::TimeTicks lost_since;
    // The media keys act on it (KeysWatch).
    bool keys = false;
    // Carried from update to update.
    bool was_playing = false;
    // In front of you: the front tab (or a page of the front split) of the
    // key window.
    bool was_visited = false;
    bool held = false;
    bool dismissed = false;
    int64_t started = 0;
    base::TimeTicks playing_since;
    base::TimeTicks stopped_since;
    // The artwork asked for, and what came back (none until it does).
    GURL art_src;
    gfx::ImageSkia art;
    int art_serial = 0;
  };

  // One for all Profiles: a page goes on playing when the window is handed to another Profile, and its card with it. A private window's pages are
  // told to nobody else, and it is told of nobody's.
  static Profile* KeyOf(Profile* profile) { return profile->IsOffTheRecord() ? profile : nullptr; }
  static NowPlayingTracker* For(Profile* profile) {
    auto& trackers = Trackers();
    auto it = trackers.find(KeyOf(profile));
    if (it == trackers.end()) {
      it = trackers.emplace(KeyOf(profile), base::WrapUnique(new NowPlayingTracker(KeyOf(profile)))).first;
    }
    return it->second.get();
  }
  // The Profile's tracker when it has one, without making it.
  static NowPlayingTracker* Existing(Profile* profile) {
    auto& trackers = Trackers();
    const auto it = trackers.find(KeyOf(profile));
    return it == trackers.end() ? nullptr : it->second.get();
  }
  NowPlayingTracker(const NowPlayingTracker&) = delete;
  NowPlayingTracker& operator=(const NowPlayingTracker&) = delete;
  ~NowPlayingTracker() override { entries_.clear(); }

  void AddObserver(Observer* observer) { observers_.AddObserver(observer); }
  // The last window to stop showing cards lets the tracker go, on the next
  // turn, so cards being torn down with it can still reach it.
  void RemoveObserver(Observer* observer) {
    observers_.RemoveObserver(observer);
    if (observers_.empty()) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(&NowPlayingTracker::DeleteIfUnused, weak_factory_.GetWeakPtr()));
    }
  }

  const std::map<int32_t, Entry>& entries() const { return entries_; }
  Entry* Find(int32_t id) {
    auto it = entries_.find(id);
    if (it == entries_.end()) return nullptr;
    Entry& entry = it->second;
    return entry.window && entry.tab && entry.contents ? &entry : nullptr;
  }

  // The best artwork the page offers, fetched once per picture; a card shows
  // the favicon until it arrives.
  void EnsureArtwork(int32_t id) {
    Entry* entry = Find(id);
    if (!entry) return;
    std::optional<media_session::MediaImage> image;
    if (entry->watch) image = art_picker_.SelectImage(entry->watch->artwork());
    const GURL src = image ? image->src : GURL();
    if (src == entry->art_src) return;
    entry->art_src = src;
    entry->art = gfx::ImageSkia();
    ++entry->art_serial;
    if (!image) return;
    content::MediaSession::Get(entry->contents.get())
        ->GetMediaImageBitmap(*image, kArtMinimumPx, kArtDesiredPx,
                              base::BindOnce(&NowPlayingTracker::OnArtwork, weak_factory_.GetWeakPtr(), id, src));
  }

  // What a card's buttons do.
  // "Go to Tab", and a click on the title: the page comes to the front of `from`'s place on the screen, whichever window, Space or Profile it is in
  // (NowPlayingWayTo). Nothing is loaded, stopped or started. Later, not now: the window whose button this is may be hidden by it.
  void GoToTabFrom(BrowserWindowInterface* from, int32_t id) {
    if (!from || !Find(id)) return;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&NowPlayingTracker::GoToTab, weak_factory_.GetWeakPtr(), from->GetWeakPtr(), id));
  }
  void GoToTab(base::WeakPtr<BrowserWindowInterface> from, int32_t id) {
    Entry* entry = Find(id);
    if (!entry || !from) return;
    const base::WeakPtr<tabs::TabInterface> tab = entry->tab;
    // The tab's window now, even if it moved since the last update.
    BrowserWindowInterface* current = tab->GetBrowserWindowInterface();
    if (!current) return;
    const base::WeakPtr<BrowserWindowInterface> window = current->GetWeakPtr();
    const auto ordinary = [](BrowserWindowInterface* browser) {
      return browser->GetType() == BrowserWindowInterface::TYPE_NORMAL && !browser->GetProfile()->IsOffTheRecord();
    };
    const NowPlayingWay way =
        NowPlayingWayTo({.there = window->GetTabStripModel()->GetIndexOfTab(tab.get()) != TabStripModel::kNoTab,
                         .unloaded = IsPinUnloaded(tab.get()) || IsTabAsleep(tab.get()),
                         .this_window = window.get() == from.get(),
                         .hidden = IsHiddenByHandOff(window.get()),
                         .can_hand_over = ordinary(from.get()) && ordinary(window.get())});
    if (way == NowPlayingWay::kNowhere) return;
    CloseLibrary(window.get());
    // Favorites belong to every Space: going to one keeps the current Space.
    if (window && tab && CanUseSpaces(window.get()) && !IsTabInActiveSpace(window.get(), tab.get())) {
      SwitchSpace(window.get(), SpaceForTab(window.get(), tab.get()), tab.get());
    }
    // Switching a Space runs observers: check again.
    if (!window || !tab || tab->GetBrowserWindowInterface() != window.get()) return;
    TabStripModel* model = window->GetTabStripModel();
    const int index = model->GetIndexOfTab(tab.get());
    if (index == TabStripModel::kNoTab) return;
    model->ActivateTabAt(index);
    if (window && CanUseSpaces(window.get())) RefreshSpaces(window.get());
    if (!window) return;
    // Its row comes into view, also one far down the list in a shut folder.
    if (tab) RevealTabRow(window.get(), tab.get());
    switch (way) {
      case NowPlayingWay::kHandOver:
        if (from) {
          HandOffToWindow(from.get(), window.get());
          break;
        }
        [[fallthrough]];
      case NowPlayingWay::kShowHidden:
        ShowHandedOffWindow(window.get());
        break;
      case NowPlayingWay::kOtherWindow:
        // (also brings back a minimized one)
        if (ui::BaseWindow* frame = window->GetWindow()) frame->Show();
        break;
      case NowPlayingWay::kHere:
      case NowPlayingWay::kNowhere:
        break;
    }
  }
  void TogglePlay(int32_t id) {
    Entry* entry = Find(id);
    if (!entry || !entry->watch) return;
    content::MediaSession* session = content::MediaSession::Get(entry->contents.get());
    if (entry->was_playing) {
      session->Suspend(media_session::mojom::MediaSession::SuspendType::kUI);
    } else {
      session->Resume(media_session::mojom::MediaSession::SuspendType::kUI);
    }
  }
  void SeekTo(int32_t id, base::TimeDelta time) {
    Entry* entry = Find(id);
    if (!entry || !entry->watch || !entry->watch->can(MediaSessionAction::kSeekTo)) return;
    content::MediaSession::Get(entry->contents.get())->SeekTo(std::max(base::TimeDelta(), time));
  }
  void PreviousTrack(int32_t id) {
    if (Entry* entry = Find(id)) content::MediaSession::Get(entry->contents.get())->PreviousTrack();
  }
  void NextTrack(int32_t id) {
    if (Entry* entry = Find(id)) content::MediaSession::Get(entry->contents.get())->NextTrack();
  }
  void TogglePictureInPicture(int32_t id) {
    Entry* entry = Find(id);
    if (!entry || !entry->watch) return;
    content::MediaSession* session = content::MediaSession::Get(entry->contents.get());
    if (entry->watch->in_picture_in_picture()) {
      session->ExitPictureInPicture();
    } else {
      session->EnterPictureInPicture();
    }
  }
  void ToggleMute(int32_t id) {
    Entry* entry = Find(id);
    if (!entry) return;
    content::WebContents* contents = entry->contents.get();
    SetTabAudioMuted(contents, !contents->IsAudioMuted(), TabMutedReason::kAudioIndicator, std::string());
    Notify();
  }
  void Dismiss(int32_t id) {
    if (Entry* entry = Find(id)) entry->dismissed = true;
    Update();
  }

  // TabStripModelObserver:
  // Changes come in bursts (a session restore, a page loading in every
  // window), so they are gathered and handled once per turn.
  void OnTabStripModelChanged(TabStripModel*, const TabStripModelChange& change,
                              const TabStripSelectionChange&) override {
    if (change.type() == TabStripModelChange::kSelectionOnly) {
      ScheduleUpdate();
    } else {
      ScheduleSync();
    }
  }
  void OnTabChangedAt(tabs::TabInterface*, TabChangeType) override { ScheduleUpdate(); }
  // A split formed or changed: a page in it may now be on screen.
  void OnSplitTabChanged(const SplitTabChange&) override { ScheduleUpdate(); }
  // Handled at once, so the strip's address can't be reused in between.
  void OnTabStripModelDestroyed(TabStripModel* model) override {
    observed_.erase(model);
    gone_.insert(model);
    Sync();
  }

  // BrowserCollectionObserver:
  void OnBrowserCreated(BrowserWindowInterface*) override { ScheduleSync(); }
  void OnBrowserClosed(BrowserWindowInterface*) override { ScheduleSync(); }
  // The key window changed: which tab is in front of you did too.
  void OnBrowserActivated(BrowserWindowInterface*) override { ScheduleUpdate(); }
  void OnBrowserDeactivated(BrowserWindowInterface*) override { ScheduleUpdate(); }

  // ProfileObserver: windows can outlive this. Their cards hold weak
  // pointers, and are told to empty their cards first.
  void OnProfileWillBeDestroyed(Profile*) override {
    entries_.clear();
    parked_.clear();
    Notify();
    Trackers().erase(profile_);
  }

 private:
  // `profile`: a private one; null for all the others.
  explicit NowPlayingTracker(Profile* profile) : profile_(profile) {
    if (profile) profile_observation_.Observe(profile);
    if (GlobalBrowserCollection* browsers = GlobalBrowserCollection::GetInstance()) {
      browsers_observation_.Observe(browsers);
    }
    Sync();
  }

 public:
  base::WeakPtr<NowPlayingTracker> GetWeakPtr() { return weak_factory_.GetWeakPtr(); }

 private:

  static std::map<Profile*, std::unique_ptr<NowPlayingTracker>>& Trackers() {
    static base::NoDestructor<std::map<Profile*, std::unique_ptr<NowPlayingTracker>>> trackers;
    return *trackers;
  }
  void DeleteIfUnused() {
    if (observers_.empty()) Trackers().erase(profile_);
  }

  void ScheduleSync() {
    sync_pending_ = true;
    ScheduleUpdate();
  }
  void ScheduleUpdate() {
    if (update_pending_) return;
    update_pending_ = true;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&NowPlayingTracker::Flush, weak_factory_.GetWeakPtr()));
  }
  void Flush() {
    update_pending_ = false;
    if (sync_pending_) {
      Sync();
    } else {
      Update();
    }
  }

  // Normal windows and popups; not app windows, picture-in-picture or
  // DevTools.
  static bool ShowsCardsFor(BrowserWindowInterface* browser) {
    return browser->GetType() == BrowserWindowInterface::TYPE_NORMAL ||
           browser->GetType() == BrowserWindowInterface::TYPE_POPUP;
  }

  // Every tab of those windows, each watched once. A tab that left
  // its window but is still alive (moving to another window) is parked, so
  // it keeps its state when it arrives; tabs that are gone are dropped.
  void Sync() {
    sync_pending_ = false;
    std::map<int32_t, Entry> next;
    if (GlobalBrowserCollection* browsers = GlobalBrowserCollection::GetInstance()) {
      browsers->ForEach([&](BrowserWindowInterface* browser) {
        if (KeyOf(browser->GetProfile()) != profile_ || !ShowsCardsFor(browser)) return true;
        TabStripModel* model = browser->GetTabStripModel();
        if (!model || gone_.contains(model)) return true;
        if (observed_.insert(model).second) model->AddObserver(this);
        for (int i = 0; i < model->count(); ++i) {
          tabs::TabInterface* tab = model->GetTabAtIndex(i);
          const int32_t id = tab->GetHandle().raw_value();
          auto it = entries_.find(id);
          if (it == entries_.end() || it->second.contents.get() != tab->GetContents()) {
            if (auto parked = parked_.find(id);
                parked != parked_.end() && parked->second.contents.get() == tab->GetContents()) {
              it = entries_.insert_or_assign(id, std::move(parked->second)).first;
              parked_.erase(parked);
            }
          }
          if (it != entries_.end() && it->second.contents.get() == tab->GetContents()) {
            it->second.window = browser->GetWeakPtr();
            // A page may have made its media session while its tab was
            // parked: watch it now.
            Watch(next.emplace(id, std::move(it->second)).first->second);
            continue;
          }
          Entry entry;
          entry.window = browser->GetWeakPtr();
          entry.tab = tab->GetWeakPtr();
          entry.contents = tab->GetContents()->GetWeakPtr();
          entry.visibility = std::make_unique<VisibilityWatch>(
              tab->GetContents(),
              base::BindRepeating(&NowPlayingTracker::ScheduleUpdate, weak_factory_.GetWeakPtr()));
          if (auto* helper = RecentlyAudibleHelper::From(tab)) {
            entry.audible = helper->RegisterRecentlyAudibleChangedCallback(base::BindRepeating(
                &NowPlayingTracker::OnAudibleChanged, weak_factory_.GetWeakPtr(), id));
          }
          next.emplace(id, std::move(entry));
          Watch(next.at(id));
        }
        return true;
      });
    }
    gone_.clear();
    // Parked only while between windows: a tab that went to an app window leaves.
    for (auto& [id, entry] : entries_) {
      if (entry.tab && entry.contents && !entry.tab->GetBrowserWindowInterface() && !next.contains(id)) {
        parked_.insert_or_assign(id, std::move(entry));
      }
    }
    std::erase_if(parked_, [](const auto& item) {
      return !item.second.tab || !item.second.contents || item.second.tab->GetBrowserWindowInterface();
    });
    entries_ = std::move(next);
    Update();
  }

  // A tab that started or stopped making sound: its media session (if it has
  // one by now) is watched from here on.
  void OnAudibleChanged(int32_t id, bool) {
    if (auto it = entries_.find(id); it != entries_.end()) Watch(it->second);
    ScheduleUpdate();
  }
  void Watch(Entry& entry) {
    if (entry.watch || !entry.contents) return;
    if (content::MediaSession* session = content::MediaSession::GetIfExists(entry.contents.get())) {
      entry.watch = std::make_unique<MediaWatch>(
          session, base::BindRepeating(&NowPlayingTracker::ScheduleUpdate, weak_factory_.GetWeakPtr()));
    }
  }
  void OnArtwork(int32_t id, const GURL& src, const SkBitmap& bitmap) {
    auto it = entries_.find(id);
    if (it == entries_.end() || it->second.art_src != src || bitmap.drawsNothing()) return;
    it->second.art = CoverSquare(bitmap);
    ++it->second.art_serial;
    Notify();
  }

  // The front tab (or a page of the front split) of the key window.
  static bool Visited(const Entry& entry) {
    BrowserWindowInterface* window = entry.window.get();
    if (!window || !window->IsActive()) return false;
    tabs::TabInterface* active = window->GetTabStripModel()->GetActiveTab();
    return active && (active == entry.tab.get() ||
                      (active->IsSplit() && active->GetSplit() == entry.tab->GetSplit()));
  }

  static bool Playing(const Entry& entry) {
    if (entry.watch && entry.watch->active()) return entry.watch->playing();
    auto* helper = entry.tab ? RecentlyAudibleHelper::From(entry.tab.get()) : nullptr;
    return helper && helper->WasRecentlyAudible();
  }

  // macOS reports a window as shown unless it is minimized or fully covered.
  // A page in a window that isn't the key window counts as shown only while
  // at least kNowPlayingShownFraction of it is uncovered. The windows in
  // front can move without telling Crescent, so `look_again` asks for another
  // look soon. `above` keeps each window's covers for this update.
  static bool MostlyUncovered(const Entry& entry,
                              std::map<BrowserWindowInterface*, std::vector<gfx::Rect>>& above,
                              bool& look_again) {
    BrowserWindowInterface* window = entry.window.get();
    if (!window || window->IsActive() || !window->GetWindow()) return true;
    const gfx::Rect page = entry.contents->GetContainerBounds();
    if (page.IsEmpty()) return true;
    auto it = above.find(window);
    if (it == above.end())
      it = above.emplace(window, WindowsAbove(window->GetWindow()->GetNativeWindow())).first;
    look_again = true;
    return UncoveredFraction(page, it->second) >= kNowPlayingShownFraction;
  }

  // Each tab's state moves on, then the cards look again.
  void Update() {
    const base::TimeTicks now = base::TimeTicks::Now();
    const base::TimeDelta sustain = base::Seconds(kNowPlayingSustainedSeconds);
    const base::TimeDelta gap = base::Seconds(kNowPlayingGapSeconds);
    std::optional<base::TimeDelta> recheck;
    std::map<BrowserWindowInterface*, std::vector<gfx::Rect>> above;
    bool look_again = false;
    for (auto& [id, entry] : entries_) {
      if (!entry.tab || !entry.contents) continue;
      const bool playing = Playing(entry);
      bool seen = entry.contents->GetVisibility() == content::Visibility::VISIBLE;
      // Only pages that could have a card are measured, and only where
      // another of the Profile's windows could show it; only macOS and Windows
      // report the windows in front.
      if ((BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)) && observed_.size() > 1 && seen && (playing || entry.held) &&
          !entry.dismissed) {
        seen = MostlyUncovered(entry, above, look_again);
      }
      const bool visited = Visited(entry);
      const bool controllable = entry.watch && entry.watch->controllable();
      bool rested = false;
      if (playing && !entry.was_playing) {
        rested = entry.stopped_since.is_null() ||
                 now - entry.stopped_since >= base::Seconds(kNowPlayingRestSeconds);
        entry.started = ++clock_;
        entry.playing_since = now;
      } else if (!playing && entry.was_playing) {
        entry.stopped_since = now;
      }
      entry.held = HoldsPausedCard(entry.was_playing, playing, entry.was_visited, visited, entry.held);
      entry.dismissed = StaysDismissed(entry.was_playing, playing, rested, entry.was_visited, visited, entry.dismissed);
      entry.was_playing = playing;
      entry.was_visited = visited;
      entry.playing = playing;
      entry.seen = seen;
      entry.controllable = controllable;
      entry.keys = entry.watch && keys_.On(entry.contents.get());
      entry.sustained = playing && now - entry.playing_since >= sustain;
      // Between two tracks a page has no media for a moment, or media that plays and cannot be paused until its length is known.
      if (entry.was_controllable && !controllable) entry.lost_since = now;
      entry.was_controllable = controllable;
      entry.gap = !controllable && !entry.lost_since.is_null() && now - entry.lost_since < gap;
      if (entry.gap) {
        const base::TimeDelta wait = entry.lost_since + gap - now;
        recheck = recheck ? std::min(*recheck, wait) : wait;
      }
      // A sound that can't be paused is looked at again once it has lasted.
      if (playing && !controllable && !entry.sustained) {
        const base::TimeDelta wait = entry.playing_since + sustain - now;
        recheck = recheck ? std::min(*recheck, wait) : wait;
      }
    }
    if (look_again) recheck = std::min(recheck.value_or(kCoverRecheck), kCoverRecheck);
    if (recheck) {
      recheck_.Start(FROM_HERE, *recheck + base::Milliseconds(50),
                     base::BindOnce(&NowPlayingTracker::Update, weak_factory_.GetWeakPtr()));
    } else {
      recheck_.Stop();
    }
    Notify();
  }
  void Notify() {
    for (Observer& observer : observers_) observer.OnNowPlayingChanged();
  }

  raw_ptr<Profile> profile_;
  std::map<int32_t, Entry> entries_;
  // Tabs between windows; see Sync().
  std::map<int32_t, Entry> parked_;
  std::set<raw_ptr<TabStripModel>> observed_;
  // Tab strips being destroyed, left out of the next Sync().
  std::set<raw_ptr<const TabStripModel>> gone_;
  bool sync_pending_ = false;
  bool update_pending_ = false;
  base::ObserverList<Observer> observers_;
  media_session::MediaImageManager art_picker_{kArtMinimumPx, kArtDesiredPx};
  int64_t clock_ = 0;
  base::OneShotTimer recheck_;
  // (the callback comes in a later turn, never while this is made or goes away)
  KeysWatch keys_{base::BindRepeating(&NowPlayingTracker::ScheduleUpdate, base::Unretained(this))};
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> browsers_observation_{this};
  base::WeakPtrFactory<NowPlayingTracker> weak_factory_{this};
};

// One tab's media with its buttons: at the foot of the sidebar, or (`beside`) in a bubble beside a Favorite.
class NowPlayingCard : public views::View, public views::WidgetObserver {
  METADATA_HEADER(NowPlayingCard, views::View)

 public:
  // `window`: the one the card is in, or beside.
  NowPlayingCard(base::WeakPtr<BrowserWindowInterface> window, base::WeakPtr<NowPlayingTracker> tracker, bool beside)
      : window_(std::move(window)), tracker_(std::move(tracker)), beside_(beside) {
    GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    body_ = AddChildView(std::make_unique<NowPlayingBody>(
        base::BindRepeating(&NowPlayingCard::GoToTab, base::Unretained(this)), beside));
    // Right after the body: above it for clicks, and next in keyboard order.
    played_ = AddChildView(std::make_unique<NowPlayingClock>(/*at_end=*/false));
    seek_ = AddChildView(std::make_unique<NowPlayingSeekBar>(base::BindRepeating(
        [](NowPlayingCard* card, base::TimeDelta time) {
          if (card->shown_ && card->tracker_) card->tracker_->SeekTo(*card->shown_, time);
        },
        base::Unretained(this)), base::BindRepeating(&NowPlayingCard::UpdateProgress, base::Unretained(this))));
    left_ = AddChildView(std::make_unique<NowPlayingClock>(/*at_end=*/true));
    ShowBar(false);
    auto add = [this](void (NowPlayingTracker::*pressed)(int32_t)) {
      return AddChildView(MakeSidebarCardButton(base::BindRepeating(&NowPlayingCard::Act, base::Unretained(this), pressed)));
    };
    previous_ = add(&NowPlayingTracker::PreviousTrack);
    play_ = add(&NowPlayingTracker::TogglePlay);
    next_ = add(&NowPlayingTracker::NextTrack);
    NameSidebarCardButton(previous_, u"Previous track");
    NameSidebarCardButton(next_, u"Next track");
    if (!beside_) {
      go_ = AddChildView(MakeSidebarCardButton(base::BindRepeating(&NowPlayingCard::GoToTab, base::Unretained(this))));
      NameSidebarCardButton(go_, u"Go to Tab");
      picture_in_picture_ = add(&NowPlayingTracker::TogglePictureInPicture);
      mute_ = add(&NowPlayingTracker::ToggleMute);
      close_ = add(&NowPlayingTracker::Dismiss);
      close_->GetViewAccessibility().SetName(u"Close Now Playing");
      close_->SetTooltipText(u"Close");
    }
    SetVisible(false);
  }
  NowPlayingCard(const NowPlayingCard&) = delete;
  NowPlayingCard& operator=(const NowPlayingCard&) = delete;
  ~NowPlayingCard() override = default;

  // Shows this tab, or nothing.
  void Show(std::optional<int32_t> id) {
    if (id != shown_) seek_->CancelDrag();
    shown_ = id;
    Refresh();
  }

  // views::View:
  gfx::Size CalculatePreferredSize(const views::SizeBounds& available) const override {
    if (beside_) return gfx::Size(kBesideWidth, kBesideHeight);
    const int width = available.width().is_bounded() ? available.width().value() : 200;
    return gfx::Size(width, width < kMinCardWidth ? 0 : Card().height() + 8);
  }
  void OnBoundsChanged(const gfx::Rect& previous_bounds) override {
    const bool fits = beside_ || width() >= kMinCardWidth;
    const bool roomy = width() >= kAllButtonsWidth;
    if (fits == fits_ && roomy == roomy_) return;
    fits_ = fits;
    roomy_ = roomy;
    face_.reset();
    Refresh();
  }
  void Layout(PassKey) override {
    const gfx::Rect card = Card();
    if (beside_) {
      LayOutBeside(card);
    } else {
      LayOutDock(card);
    }
  }
  void AddedToWidget() override {
    widget_observation_.Reset();
    widget_observation_.Observe(GetWidget());
  }
  void RemovedFromWidget() override { widget_observation_.Reset(); }
  // views::WidgetObserver: the seek bar stops while the window is minimized
  // and starts again when it comes back.
  void OnWidgetShowStateChanged(views::Widget*) override { UpdateProgress(); }
  void OnWidgetDestroying(views::Widget*) override { widget_observation_.Reset(); }
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    look_ = SidebarCardLookFor(this, beside_ ? kFavoritesPlace : kNowPlayingPlace);
    Refresh();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    if (fits_ && face_) PaintSidebarCard(canvas, gfx::RectF(Card()), look_);
  }

 private:
  void Act(void (NowPlayingTracker::*action)(int32_t)) {
    if (shown_ && tracker_) (tracker_.get()->*action)(*shown_);
  }

  void GoToTab() {
    if (shown_ && tracker_) tracker_->GoToTabFrom(window_.get(), *shown_);
  }

  // What the card shows. Tab changes arrive for every title, favicon and
  // loading step of any tab; the card is only touched when this changes.
  struct Face {
    int id = 0;
    ui::ImageModel favicon;
    int art_serial = 0;
    std::u16string title;
    std::u16string subtitle;
    bool playing = false;
    bool muted = false;
    bool in_picture_in_picture = false;
    bool seekable = false;
    NowPlayingLayout layout;
    SidebarCardLook look;
    bool operator==(const Face&) const = default;
  };

  static void Place(views::View* view, int x, int middle, int size) { view->SetBounds(x, middle - size / 2, size, size); }
  // The buttons that act on the tracks, `gap` apart, from `x`. Returns where they end.
  int PlaceTransport(int x, int middle, int gap) {
    if (!face_) return x;
    for (const NowPlayingControl& control : face_->layout.transport) {
      const int size = SizeOf(control.button);
      Place(ButtonFor(control.button), x, middle, size);
      x += size + gap;
    }
    return x - gap;
  }
  static int SizeOf(NowPlayingButton button) { return button == NowPlayingButton::kPlayPause ? kPlayButtonSize : kButtonSize; }
  int TransportWidth(int gap) const {
    int width = 0;
    if (face_) {
      for (const NowPlayingControl& control : face_->layout.transport) width += SizeOf(control.button) + gap;
    }
    return std::max(0, width - gap);
  }
  // The bar from `x` to `end` with a time at either end.
  void PlaceBar(int x, int end, int y, int height) {
    const int time = long_times_ ? kLongTimeWidth : kTimeWidth;
    played_->SetBounds(x, y, time, height);
    left_->SetBounds(std::max(x, end - time), y, time, height);
    seek_->SetBounds(x + time - 3, y, std::max(0, end - x - 2 * time + 6), height);
  }
  void LayOutDock(const gfx::Rect& card) {
    body_->SetBounds(card.x(), card.y(), card.width(), kDockTop + kDockArt + kBadgeOut);
    const int close = card.right() - 5 - kCloseSize;
    close_->SetBounds(close, card.y() + 5, kCloseSize, kCloseSize);
    body_->SetTextEnd(close - 2 - card.x(), false);
    int y = card.y() + kDockTop + kDockArt + kBadgeOut + 3;
    if (Bar()) {
      PlaceBar(card.x() + kDockSide + 1, card.right() - kDockSide - 1, y, kDockSeekHeight);
      y += kDockSeekHeight;
    }
    const int middle = y + kDockButtonsHeight / 2;
    const int gap = card.width() < 200 ? 0 : 6;
    // The track buttons in the middle, or a little beside it where the buttons at the left need the room.
    int left = card.x() + 6;
    Place(go_, left, middle, kButtonSize);
    left += kButtonSize;
    if (face_ && face_->layout.picture_in_picture) {
      Place(picture_in_picture_, left, middle, kButtonSize);
      left += kButtonSize;
    }
    PlaceTransport(std::max(left, card.x() + (card.width() - TransportWidth(gap)) / 2), middle, gap);
    Place(mute_, card.right() - 6 - kButtonSize, middle, kButtonSize);
  }
  void LayOutBeside(const gfx::Rect& card) {
    constexpr int kGap = 2;
    body_->SetBoundsRect(card);
    const int end = card.right() - kBesideSide;
    const int buttons = end - TransportWidth(kGap) + 3;
    PlaceTransport(buttons, Bar() ? 31 : card.height() / 2, kGap);
    body_->SetTextEnd(buttons - 8, Bar());
    PlaceBar(NowPlayingBody::TextInset(true), end - 2, 58, 16);
  }

  void Refresh() {
    NowPlayingTracker::Entry* entry = shown_ && tracker_ ? tracker_->Find(*shown_) : nullptr;
    if (!entry) {
      face_.reset();
      progress_.Stop();
      SetVisible(false);
      return;
    }
    content::WebContents* contents = entry->contents.get();
    tracker_->EnsureArtwork(*shown_);
    Face face;
    face.id = *shown_;
    face.art_serial = entry->art_serial;
    std::u16string tab_title;
    if (TabUIHelper* helper = TabUIHelper::From(entry->tab.get())) {
      tab_title = helper->GetTitle();
      face.favicon = helper->GetFavicon();
    }
    const media_session::MediaMetadata empty;
    const media_session::MediaMetadata& metadata = entry->watch ? entry->watch->metadata() : empty;
    face.title = NowPlayingTitle(metadata.title, tab_title);
    face.subtitle = NowPlayingSubtitle(metadata.artist, SiteOf(contents->GetLastCommittedURL()));
    // (Between two tracks the button does not turn into Play for a moment.)
    face.playing = entry->was_playing || entry->gap;
    face.muted = contents->IsAudioMuted();
    NowPlayingAbilities abilities;
    if (const MediaWatch* watch = entry->watch.get()) {
      abilities = {.controllable = watch->controllable(),
                   .previous_track = watch->can(MediaSessionAction::kPreviousTrack),
                   .next_track = watch->can(MediaSessionAction::kNextTrack),
                   .enter_picture_in_picture = watch->can(MediaSessionAction::kEnterPictureInPicture),
                   .exit_picture_in_picture = watch->can(MediaSessionAction::kExitPictureInPicture),
                   .in_picture_in_picture = watch->in_picture_in_picture()};
    }
    face.in_picture_in_picture = abilities.in_picture_in_picture;
    const url::Origin origin = url::Origin::Create(contents->GetLastCommittedURL());
    // The seek bar stays through a gap between tracks (no position, or no
    // length yet, for a moment) while the tab stays on the site, like the
    // track buttons below, so the card's height and focus don't move; meanwhile it
    // takes no input. Live media (no end) lets go of it.
    bool seekable = false;
    bool live = false;
    if (const MediaWatch* watch = entry->watch.get(); watch && watch->position()) {
      const double duration = watch->position()->duration().InSecondsF();
      seekable = NowPlayingSeekable(watch->can(MediaSessionAction::kSeekTo), duration);
      live = !std::isfinite(duration);
      long_times_ = !live && duration >= 3600;
    }
    // A gap lasts kNowPlayingRestSeconds at most: media that never reports
    // where it is (a live stream behind a second player) lets go of it then.
    const base::TimeTicks now = base::TimeTicks::Now();
    if (seekable) {
      seek_id_ = face.id;
      seek_origin_ = origin;
      seek_gap_since_ = base::TimeTicks();
    } else if (live || seek_id_ != face.id || seek_origin_ != origin) {
      seek_id_.reset();
    } else if (seek_gap_since_.is_null()) {
      seek_gap_since_ = now;
    } else if (now - seek_gap_since_ >= base::Seconds(kNowPlayingRestSeconds)) {
      seek_id_.reset();
    }
    face.seekable = fits_ && seek_id_ == face.id;
    seek_->SetSeekable(seekable);
    // Once the tab's card has track buttons it keeps their places, dim, so that
    // Pause doesn't move while they come and go (a second player, a gap between
    // tracks). Going to another site in that tab lets go.
    if (abilities.previous_track || abilities.next_track) {
      tracks_id_ = face.id;
      tracks_origin_ = origin;
    } else if (tracks_id_ != face.id || tracks_origin_ != origin) {
      tracks_id_.reset();
    }
    face.layout = LayOutNowPlaying(abilities, /*had_tracks=*/tracks_id_ == face.id);
    if (!beside_ && width() < kAllButtonsWidth && face.layout.transport.size() > 1) face.layout.picture_in_picture = false;
    face.look = look_;
    if (face_ && *face_ == face && GetVisible()) {
      UpdateProgress();
      return;
    }
    GetViewAccessibility().SetName(base::StrCat({u"Now Playing: ", face.title}));
    const bool resize = !face_ || face_->seekable != face.seekable;
    const bool relayout = resize || face_->layout != face.layout;
    face_ = face;

    const SkColor ink = SkColor(face.look.ink);
    body_->Set(entry->art, face.favicon, face.look, face.title, face.subtitle);
    body_->SetVisible(fits_);
    seek_->SetInk(ink);
    ShowBar(face.seekable);
    // Each button is shown or hidden once: hiding a focused button would move
    // keyboard and VoiceOver focus on.
    for (NowPlayingButton button :
         {NowPlayingButton::kPreviousTrack, NowPlayingButton::kPlayPause, NowPlayingButton::kNextTrack}) {
      const auto control = std::ranges::find(face.layout.transport, button, &NowPlayingControl::button);
      const bool there = fits_ && control != face.layout.transport.end();
      ButtonFor(button)->SetVisible(there);
      if (there) ButtonFor(button)->SetEnabled(control->acts);
    }
    SetSidebarCardButtonIcon(previous_, vector_icons::kSkipPreviousFilledIcon, 20, face.look);
    SetSidebarCardButtonIcon(next_, vector_icons::kSkipNextFilledIcon, 20, face.look);
    SetSidebarCardButtonIcon(play_, face.playing ? vector_icons::kPauseFilledIcon : vector_icons::kPlayArrowFilledFlippableIcon, 26,
                          face.look);
    NameSidebarCardButton(play_, face.playing ? u"Pause" : u"Play");
    if (!beside_) {
      go_->SetVisible(fits_);
      picture_in_picture_->SetVisible(fits_ && face.layout.picture_in_picture);
      mute_->SetVisible(fits_);
      close_->SetVisible(fits_);
      SidebarCardLook quiet = face.look;
      quiet.ink = face.look.dim;
      SetSidebarCardButtonIcon(go_, kTabIcon, 16, quiet);
      SetSidebarCardButtonIcon(picture_in_picture_,
                            face.in_picture_in_picture ? vector_icons::kPipExitIcon : vector_icons::kPictureInPictureAltIcon, 16,
                            quiet);
      NameSidebarCardButton(picture_in_picture_, face.in_picture_in_picture ? u"Exit picture in picture" : u"Picture in picture");
      SetSidebarCardButtonIcon(mute_, face.muted ? vector_icons::kVolumeOffIcon : vector_icons::kVolumeUpIcon, 16, quiet);
      NameSidebarCardButton(mute_, face.muted ? u"Unmute" : u"Mute");
      SetSidebarCardButtonIcon(close_, vector_icons::kCloseSmallIcon, 14, quiet);
    }
    SetVisible(true);
    if (resize) {
      PreferredSizeChanged();
    } else if (relayout) {
      InvalidateLayout();
    }
    SchedulePaint();
    UpdateProgress();
  }

  // Moves the seek bar to where the media is, and keeps it moving while the
  // media plays.
  void UpdateProgress() {
    NowPlayingTracker::Entry* entry = shown_ && tracker_ ? tracker_->Find(*shown_) : nullptr;
    const MediaWatch* watch = entry ? entry->watch.get() : nullptr;
    if (!face_ || !face_->seekable) {
      progress_.Stop();
      return;
    }
    const SkColor dim = SkColor(face_->look.dim);
    if (!watch || !watch->position()) {
      seek_->Clear();
      played_->Set(NowPlayingTime(0), dim);
      left_->Set(std::u16string(), dim);
      progress_.Stop();
      return;
    }
    const media_session::MediaPosition& position = *watch->position();
    const base::TimeDelta at = position.GetPosition();
    seek_->Show(at, position.duration());
    // While the knob is dragged, the times are those of where it is.
    const double told = seek_->DraggedTo().value_or(at).InSecondsF();
    played_->Set(NowPlayingTime(told), dim);
    left_->Set(NowPlayingTimeLeft(told, position.duration().InSecondsF()), dim);
    // Nothing to move on while paused, or while the window is minimized
    // (OnWidgetShowStateChanged starts it again).
    const views::Widget* widget = GetWidget();
    if (!face_->playing || position.playback_rate() <= 0 || !widget || widget->IsMinimized()) {
      progress_.Stop();
      return;
    }
    const base::TimeDelta interval =
        base::Seconds(NowPlayingProgressInterval(position.duration().InSecondsF(), seek_->width()));
    if (!progress_.IsRunning() || progress_.GetCurrentDelay() != interval) {
      progress_.Start(FROM_HERE, interval,
                      base::BindRepeating(&NowPlayingCard::UpdateProgress, base::Unretained(this)));
    }
  }

  bool Bar() const { return face_ && face_->seekable; }
  void ShowBar(bool shown) {
    for (views::View* view : std::initializer_list<views::View*>{played_, seek_, left_}) {
      if (view->GetVisible() != shown) view->SetVisible(shown);
    }
  }
  gfx::Rect Card() const {
    if (beside_) return gfx::Rect(0, 0, kBesideWidth, kBesideHeight);
    return gfx::Rect(0, 4, width(), kDockTop + kDockArt + kBadgeOut + 3 + (Bar() ? kDockSeekHeight : 0) + kDockButtonsHeight + 5);
  }
  views::ImageButton* ButtonFor(NowPlayingButton button) const {
    switch (button) {
      case NowPlayingButton::kPreviousTrack:
        return previous_;
      case NowPlayingButton::kPlayPause:
        return play_;
      case NowPlayingButton::kNextTrack:
        return next_;
    }
    NOTREACHED();
  }

  const base::WeakPtr<BrowserWindowInterface> window_;
  base::WeakPtr<NowPlayingTracker> tracker_;
  const bool beside_;
  raw_ptr<NowPlayingBody> body_ = nullptr;
  raw_ptr<NowPlayingClock> played_ = nullptr;
  raw_ptr<NowPlayingSeekBar> seek_ = nullptr;
  raw_ptr<NowPlayingClock> left_ = nullptr;
  raw_ptr<views::ImageButton> previous_ = nullptr;
  raw_ptr<views::ImageButton> play_ = nullptr;
  raw_ptr<views::ImageButton> next_ = nullptr;
  // At the foot of the sidebar only.
  raw_ptr<views::ImageButton> go_ = nullptr;
  raw_ptr<views::ImageButton> picture_in_picture_ = nullptr;
  raw_ptr<views::ImageButton> mute_ = nullptr;
  raw_ptr<views::ImageButton> close_ = nullptr;
  base::RepeatingTimer progress_;
  base::ScopedObservation<views::Widget, views::WidgetObserver> widget_observation_{this};
  std::optional<int32_t> shown_;
  std::optional<Face> face_;
  SidebarCardLook look_;  // the Space's (OnThemeChanged)
  bool fits_ = true;
  bool roomy_ = true;  // all the buttons fit (kAllButtonsWidth)
  bool long_times_ = false;
  // The tab whose card has had track buttons, on this site; it keeps their places.
  std::optional<int> tracks_id_;
  url::Origin tracks_origin_;
  // The same for the seek bar, and when its current gap began.
  std::optional<int> seek_id_;
  url::Origin seek_origin_;
  base::TimeTicks seek_gap_since_;
};
BEGIN_METADATA(NowPlayingCard)
END_METADATA

// A window's place for the card, above the Space bar: one card at most, for the page of any Profile the media keys act on that isn't on screen
// (now_playing_policy.h NowPlayingOwner). A tab in this window's front (or a page of its front split) and a tab shown in any uncovered window need
// no card.
class NowPlayingDock : public views::View, public NowPlayingTracker::Observer {
  METADATA_HEADER(NowPlayingDock, views::View)

 public:
  explicit NowPlayingDock(BrowserWindowInterface* browser)
      : window_(browser->GetWeakPtr()), tracker_(NowPlayingTracker::For(browser->GetProfile())->GetWeakPtr()) {
    SetID(kNowPlayingDockViewId);
    SetLayoutManager(std::make_unique<views::FillLayout>());
    card_ = AddChildView(std::make_unique<NowPlayingCard>(window_, tracker_, /*beside=*/false));
    tracker_->AddObserver(this);
    OnNowPlayingChanged();
  }
  NowPlayingDock(const NowPlayingDock&) = delete;
  NowPlayingDock& operator=(const NowPlayingDock&) = delete;
  ~NowPlayingDock() override {
    if (tracker_) tracker_->RemoveObserver(this);
  }

  // NowPlayingTracker::Observer:
  void OnNowPlayingChanged() override {
    if (!tracker_) return;
    std::vector<NowPlayingCandidate> candidates;
    for (const auto& [id, entry] : tracker_->entries()) {
      if (!entry.window || !entry.tab || !entry.contents) continue;
      candidates.push_back({.id = id,
                            .playing = entry.playing,
                            .controllable = entry.controllable,
                            .sustained = entry.sustained,
                            .on_screen = entry.seen || InFront(entry),
                            .held = entry.held,
                            .dismissed = entry.dismissed,
                            .gap = entry.gap,
                            .muted = entry.contents->IsAudioMuted(),
                            .keys = entry.keys,
                            .started = entry.started});
    }
    owner_ = NowPlayingOwner(candidates, owner_);
    card_->Show(owner_ ? std::optional<int32_t>(*owner_) : std::nullopt);
    SetVisible(owner_.has_value());
  }

 private:
  // The front tab of this window, or a page of its front split.
  bool InFront(const NowPlayingTracker::Entry& entry) const {
    if (!window_ || entry.window.get() != window_.get()) return false;
    tabs::TabInterface* active = window_->GetTabStripModel()->GetActiveTab();
    return active && (active == entry.tab.get() ||
                      (active->IsSplit() && active->GetSplit() == entry.tab->GetSplit()));
  }

  base::WeakPtr<BrowserWindowInterface> window_;
  base::WeakPtr<NowPlayingTracker> tracker_;
  raw_ptr<NowPlayingCard> card_ = nullptr;
  std::optional<int> owner_;
};
BEGIN_METADATA(NowPlayingDock)
END_METADATA

// The tab's media, when a Favorite's hover shows it.
bool ShowsMediaFor(const NowPlayingTracker::Entry* entry) {
  const MediaWatch* watch = entry ? entry->watch.get() : nullptr;
  return watch && FavoriteShowsMedia(watch->playing(), watch->controllable(), !watch->metadata().title.empty() || watch->position());
}

// The card beside a Favorite: whatever its page plays, on screen or not. It says when there is nothing to show any more.
class NowPlayingBeside : public views::View, public NowPlayingTracker::Observer {
  METADATA_HEADER(NowPlayingBeside, views::View)

 public:
  NowPlayingBeside(base::WeakPtr<BrowserWindowInterface> window, NowPlayingTracker* tracker, int32_t id, base::RepeatingClosure gone)
      : tracker_(tracker->GetWeakPtr()), id_(id), gone_(std::move(gone)) {
    SetLayoutManager(std::make_unique<views::FillLayout>());
    card_ = AddChildView(std::make_unique<NowPlayingCard>(window, tracker_, /*beside=*/true));
    tracker_->AddObserver(this);
    card_->Show(id_);
  }
  NowPlayingBeside(const NowPlayingBeside&) = delete;
  NowPlayingBeside& operator=(const NowPlayingBeside&) = delete;
  ~NowPlayingBeside() override {
    if (tracker_) tracker_->RemoveObserver(this);
  }

  // NowPlayingTracker::Observer:
  void OnNowPlayingChanged() override {
    const NowPlayingTracker::Entry* entry = tracker_ ? tracker_->Find(id_) : nullptr;
    if (ShowsMediaFor(entry) || (entry && entry->gap)) {
      card_->Show(id_);
      return;
    }
    // Later: the bubble this is in goes with it, and the tracker is telling its observers.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, gone_);
  }

 private:
  base::WeakPtr<NowPlayingTracker> tracker_;
  const int32_t id_;
  base::RepeatingClosure gone_;
  raw_ptr<NowPlayingCard> card_ = nullptr;
};
BEGIN_METADATA(NowPlayingBeside)
END_METADATA

NowPlayingTracker* TrackerOf(const tabs::TabInterface* tab) {
  BrowserWindowInterface* window = tab ? const_cast<tabs::TabInterface*>(tab)->GetBrowserWindowInterface() : nullptr;
  return window ? NowPlayingTracker::Existing(window->GetProfile()) : nullptr;
}

}  // namespace

std::unique_ptr<views::View> CreateNowPlayingCard(BrowserWindowInterface* browser) {
  return std::make_unique<NowPlayingDock>(browser);
}

bool TabShowsMediaCard(const tabs::TabInterface* tab) {
  NowPlayingTracker* tracker = TrackerOf(tab);
  return tracker && ShowsMediaFor(tracker->Find(tab->GetHandle().raw_value()));
}

std::unique_ptr<views::View> CreateMediaCardBeside(const tabs::TabInterface* tab, base::RepeatingClosure gone) {
  if (!TabShowsMediaCard(tab)) return nullptr;
  return std::make_unique<NowPlayingBeside>(
      const_cast<tabs::TabInterface*>(tab)->GetBrowserWindowInterface()->GetWeakPtr(), TrackerOf(tab), tab->GetHandle().raw_value(), std::move(gone));
}

}  // namespace crescent
