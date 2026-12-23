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
#include "chrome/browser/ui/tab_ui_helper.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_muted_utils.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "components/tabs/public/tab_interface.h"
#include "components/vector_icons/vector_icons.h"
#include "ui/views/controls/slider.h"
#include "content/public/browser/media_session.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "crescent/now_playing_policy.h"
#include "crescent/workspace_commands.h"
#include "mojo/public/cpp/bindings/receiver.h"
#include "services/media_session/public/cpp/media_image.h"
#include "services/media_session/public/cpp/media_image_manager.h"
#include "services/media_session/public/cpp/media_metadata.h"
#include "services/media_session/public/cpp/media_position.h"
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
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"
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

// A card with only Pause and Mute is one row; with track or
// picture-in-picture buttons it has a second row under the first.
constexpr int kCardHeight = 48;
constexpr int kTopRowHeight = 44;
constexpr int kControlsRowHeight = 26;
constexpr int kButtonSize = 24;
// The artwork tile, and the artwork asked of the page (pixels).
constexpr int kArtSize = 32;
constexpr int kArtMinimumPx = 32;
constexpr int kArtDesiredPx = 128;
// How often a page partly covered by other windows is measured again.
constexpr base::TimeDelta kCoverRecheck = base::Seconds(1);
// Where the title, subtitle and seek bar start, right of the artwork.
constexpr int kTextInset = 8 + kArtSize + 8;
// Narrower than this (a collapsed sidebar), the card takes no room.
constexpr int kMinCardWidth = 150;
// Narrower than this, the buttons go on a second row so the title has room.
constexpr int kOneRowMinWidth = 200;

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

// The middle of a picture, square, at the tile's size. The page's artwork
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
  return gfx::ImageSkiaOperations::CreateResizedImage(gfx::ImageSkia::CreateFrom1xBitmap(square),
                                                      skia::ImageOperations::RESIZE_BEST,
                                                      gfx::Size(kArtSize, kArtSize));
}

// The media's artwork in a rounded tile; without artwork, the site's favicon
// on a faint tile.
class NowPlayingArt : public views::View {
  METADATA_HEADER(NowPlayingArt, views::View)

 public:
  NowPlayingArt() { SetCanProcessEventsWithinSubtree(false); }
  void Set(const gfx::ImageSkia& art, const ui::ImageModel& favicon, SkColor ink) {
    art_ = art;
    favicon_ = favicon;
    ink_ = ink;
    SchedulePaint();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::Rect tile(0, 0, kArtSize, kArtSize);
    gfx::ScopedCanvas scoped(canvas);
    canvas->ClipPath(SkPath::RRect(SkRRect::MakeRectXY(gfx::RectToSkRect(tile), 6, 6)), true);
    if (!art_.isNull()) {
      canvas->DrawImageInt(art_, 0, 0);
      return;
    }
    canvas->FillRect(tile, SkColorSetA(ink_, 28));
    if (favicon_.IsEmpty() || !GetColorProvider()) return;
    const gfx::ImageSkia icon = favicon_.Rasterize(GetColorProvider());
    canvas->DrawImageInt(icon, 0, 0, icon.width(), icon.height(), (kArtSize - 16) / 2, (kArtSize - 16) / 2, 16, 16,
                         true);
  }

 private:
  gfx::ImageSkia art_;
  ui::ImageModel favicon_;
  SkColor ink_ = SK_ColorWHITE;
};
BEGIN_METADATA(NowPlayingArt)
END_METADATA

// The card's text area: artwork (or favicon), title and artist or site.
// Pressing it goes back to the tab.
class NowPlayingBody : public views::Button {
  METADATA_HEADER(NowPlayingBody, views::Button)

 public:
  explicit NowPlayingBody(PressedCallback callback) : views::Button(std::move(callback)) {
    art_ = AddChildView(std::make_unique<NowPlayingArt>());
    title_ = AddChildView(std::make_unique<views::Label>());
    title_->SetFontList(title_->font_list().DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
    subtitle_ = AddChildView(std::make_unique<views::Label>());
    subtitle_->SetFontList(subtitle_->font_list().DeriveWithSizeDelta(-1));
    for (views::Label* label : {title_.get(), subtitle_.get()}) {
      label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      label->SetElideBehavior(gfx::ELIDE_TAIL);
      label->SetSubpixelRenderingEnabled(false);
      label->SetAutoColorReadabilityEnabled(false);
      label->SetCanProcessEventsWithinSubtree(false);
    }
  }
  void Set(const gfx::ImageSkia& art, const ui::ImageModel& favicon, SkColor ink, const std::u16string& title,
           const std::u16string& subtitle) {
    art_->Set(art, favicon, ink);
    title_->SetText(title);
    subtitle_->SetText(subtitle);
    GetViewAccessibility().SetName(base::StrCat({u"Go to ", title}));
    SetTooltipText(title);
  }
  void SetInk(SkColor ink) {
    title_->SetEnabledColor(ink);
    subtitle_->SetEnabledColor(SkColorSetA(ink, 170));
  }
  // The two lines move up to leave the seek bar room under them.
  void SetRaised(bool raised) {
    if (raised_ == raised) return;
    raised_ = raised;
    InvalidateLayout();
  }
  void Layout(PassKey) override {
    art_->SetBounds(8, (height() - kArtSize) / 2, kArtSize, kArtSize);
    const int x = kTextInset;
    const int w = std::max(0, width() - x - 4);
    const int middle = height() / 2 - (raised_ ? 4 : 0);
    title_->SetBounds(x, middle - 16, w, 16);
    subtitle_->SetBounds(x, middle, w, 15);
  }

 private:
  raw_ptr<NowPlayingArt> art_ = nullptr;
  raw_ptr<views::Label> title_ = nullptr;
  raw_ptr<views::Label> subtitle_ = nullptr;
  bool raised_ = false;
};
BEGIN_METADATA(NowPlayingBody)
END_METADATA

// The card's seek bar: a thin line under the title showing how far the media
// has played. Click or drag it to seek, or focus it and use the arrow keys
// (a tenth of the length a step). Only for media whose page lets Crescent
// seek and says how long it is; the card keeps it through a gap between
// tracks, when it takes no input (SetSeekable).
class NowPlayingSeekBar : public views::Slider,
                          public views::SliderListener,
                          public views::ViewObserver {
  METADATA_HEADER(NowPlayingSeekBar, views::Slider)

 public:
  explicit NowPlayingSeekBar(base::RepeatingCallback<void(base::TimeDelta)> seek)
      : views::Slider(this), seek_(std::move(seek)) {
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
  // The card moved to another tab: a drag in progress no longer seeks.
  void CancelDrag() { drag_cancelled_ = dragging_; }

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::RectF bounds(GetContentsBounds());
    // Between tracks (not seekable right now) it never looks grabbable.
    const bool active = seekable_ && (IsMouseHovered() || HasFocus() || dragging_);
    const float thickness = active ? 3 : 2;
    const float x = bounds.x() + kKnob;
    const float width = std::max(0.f, bounds.width() - 2 * kKnob);
    const float y = bounds.CenterPoint().y();
    const float played = GetAnimatingValue() * width;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(ink_, 56));
    canvas->DrawRoundRect(gfx::RectF(x, y - thickness / 2, width, thickness), thickness / 2, flags);
    flags.setColor(SkColorSetA(ink_, active ? 255 : 190));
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
  static constexpr float kKnob = 4;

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
  SkColor GetTroughColor() const override { return SkColorSetA(ink_, 56); }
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
    if (reason != views::SliderChangeReason::kByUser || dragging_) return;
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

// Calls back when a tab's page is shown, covered or hidden.
class VisibilityWatch : public content::WebContentsObserver {
 public:
  VisibilityWatch(content::WebContents* contents, base::RepeatingClosure changed)
      : content::WebContentsObserver(contents), changed_(std::move(changed)) {}
  void OnVisibilityChanged(content::Visibility) override { changed_.Run(); }

 private:
  base::RepeatingClosure changed_;
};

// The Profile's tabs across all its windows, each with its sound and, from
// its first sound on, its media session watched. Each window's stack of
// cards picks from these, so a page playing in one window can be paused from
// another, and closing or pausing it from a card counts everywhere. One per
// Profile, alive while a window shows cards. All event-driven.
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

  static NowPlayingTracker* For(Profile* profile) {
    auto& trackers = Trackers();
    auto it = trackers.find(profile);
    if (it == trackers.end()) {
      it = trackers.emplace(profile, base::WrapUnique(new NowPlayingTracker(profile))).first;
    }
    return it->second.get();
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
  void GoToTab(int32_t id) {
    Entry* entry = Find(id);
    if (!entry) return;
    base::WeakPtr<tabs::TabInterface> tab = entry->tab;
    // The tab's window now, even if it moved since the last update.
    BrowserWindowInterface* current = tab->GetBrowserWindowInterface();
    if (!current) return;
    base::WeakPtr<BrowserWindowInterface> window = current->GetWeakPtr();
    // A page in another window: bring that window forward first.
    if (ui::BaseWindow* frame = window->GetWindow(); frame && !frame->IsActive()) frame->Show();
    // Favorites belong to every Space: going to one keeps the current Space.
    if (window && tab && CanUseSpaces(window.get()) && !IsTabInActiveSpace(window.get(), tab.get())) {
      SwitchSpace(window.get(), SpaceForTab(window.get(), tab.get()));
    }
    // Showing a window or switching a Space runs observers: check again.
    if (!window || !tab || tab->GetBrowserWindowInterface() != window.get()) return;
    TabStripModel* model = window->GetTabStripModel();
    const int index = model->GetIndexOfTab(tab.get());
    if (index == TabStripModel::kNoTab) return;
    model->ActivateTabAt(index);
    if (window && CanUseSpaces(window.get())) RefreshSpaces(window.get());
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

  // ProfileObserver: windows can outlive this. Their stacks hold weak
  // pointers, and are told to empty their cards first.
  void OnProfileWillBeDestroyed(Profile*) override {
    entries_.clear();
    parked_.clear();
    Notify();
    Trackers().erase(profile_);
  }

 private:
  explicit NowPlayingTracker(Profile* profile) : profile_(profile) {
    profile_observation_.Observe(profile);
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

  // Every tab of the Profile's windows, each watched once. A tab that left
  // its window but is still alive (moving to another window) is parked, so
  // it keeps its state when it arrives; tabs that are gone are dropped.
  void Sync() {
    sync_pending_ = false;
    std::map<int32_t, Entry> next;
    if (GlobalBrowserCollection* browsers = GlobalBrowserCollection::GetInstance()) {
      browsers->ForEach([&](BrowserWindowInterface* browser) {
        if (browser->GetProfile() != profile_ || !ShowsCardsFor(browser)) return true;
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
    // Parked only while between windows: a tab that went to an app window or
    // another Profile's leaves.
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
      entry.dismissed = StaysDismissed(entry.was_playing, playing, rested, entry.dismissed);
      entry.was_playing = playing;
      entry.was_visited = visited;
      entry.playing = playing;
      entry.seen = seen;
      entry.controllable = controllable;
      entry.sustained = playing && now - entry.playing_since >= sustain;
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
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> browsers_observation_{this};
  base::WeakPtrFactory<NowPlayingTracker> weak_factory_{this};
};

// One card: a tab the stack chose, with its buttons.
class NowPlayingCard : public views::View, public views::WidgetObserver {
  METADATA_HEADER(NowPlayingCard, views::View)

 public:
  explicit NowPlayingCard(base::WeakPtr<NowPlayingTracker> tracker) : tracker_(std::move(tracker)) {
    GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    body_ = AddChildView(std::make_unique<NowPlayingBody>(
        base::BindRepeating(&NowPlayingCard::Act, base::Unretained(this), &NowPlayingTracker::GoToTab)));
    // Right after the body: above it for clicks, and next in keyboard order.
    seek_ = AddChildView(std::make_unique<NowPlayingSeekBar>(base::BindRepeating(
        [](NowPlayingCard* card, base::TimeDelta time) {
          if (card->shown_ && card->tracker_) card->tracker_->SeekTo(*card->shown_, time);
        },
        base::Unretained(this))));
    seek_->SetVisible(false);
    auto add = [this](void (NowPlayingTracker::*pressed)(int32_t)) {
      return AddChildView(std::make_unique<views::ImageButton>(
          base::BindRepeating(&NowPlayingCard::Act, base::Unretained(this), pressed)));
    };
    previous_ = add(&NowPlayingTracker::PreviousTrack);
    play_ = add(&NowPlayingTracker::TogglePlay);
    next_ = add(&NowPlayingTracker::NextTrack);
    picture_in_picture_ = add(&NowPlayingTracker::TogglePictureInPicture);
    mute_ = add(&NowPlayingTracker::ToggleMute);
    close_ = add(&NowPlayingTracker::Dismiss);
    close_->GetViewAccessibility().SetName(u"Close Now Playing");
    close_->SetTooltipText(u"Close");
    previous_->GetViewAccessibility().SetName(u"Previous track");
    previous_->SetTooltipText(u"Previous track");
    next_->GetViewAccessibility().SetName(u"Next track");
    next_->SetTooltipText(u"Next track");
    for (views::ImageButton* button : Buttons()) {
      button->SetImageHorizontalAlignment(views::ImageButton::ALIGN_CENTER);
      button->SetImageVerticalAlignment(views::ImageButton::ALIGN_MIDDLE);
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
    const int width = available.width().is_bounded() ? available.width().value() : 200;
    return gfx::Size(width, width < kMinCardWidth ? 0 : Card().height() + 6);
  }
  void OnBoundsChanged(const gfx::Rect& previous_bounds) override {
    const bool fits = width() >= kMinCardWidth;
    const bool narrow = width() < kOneRowMinWidth;
    if (fits == fits_ && narrow == narrow_) return;
    fits_ = fits;
    narrow_ = narrow;
    face_.reset();
    Refresh();
  }
  void Layout(PassKey) override {
    const gfx::Rect card = Card();
    const bool two_rows = TwoRows();
    const gfx::Rect top(card.x(), card.y(), card.width(), two_rows ? kTopRowHeight : kCardHeight);
    auto place = [](views::View* button, int x, int y, int row_height) {
      button->SetBounds(x, y + (row_height - kButtonSize) / 2, kButtonSize, kButtonSize);
    };
    // Close, then (on a one-row card) the other buttons, right to left.
    int right = top.right() - 6 - kButtonSize;
    place(close_, right, top.y(), top.height());
    const std::vector<NowPlayingButton> none;
    const std::vector<NowPlayingButton>& left = face_ ? face_->layout.left : none;
    const std::vector<NowPlayingButton>& rest = face_ ? face_->layout.right : none;
    if (!two_rows) {
      for (auto it = rest.rbegin(); it != rest.rend(); ++it) {
        right -= kButtonSize + 2;
        place(ButtonFor(*it), right, top.y(), top.height());
      }
    }
    body_->SetBounds(top.x(), top.y(), std::max(0, right - 2 - top.x()), top.height());
    // The seek bar under the two lines, as wide as they are, over the body's
    // lower edge.
    seek_->SetBounds(top.x() + kTextInset - 4, top.bottom() - 13, std::max(0, body_->width() - kTextInset), 12);
    if (!two_rows) return;
    // The second row: track buttons from the left, under the artwork;
    // picture-in-picture and Mute from the right.
    const int y = top.bottom();
    int x = card.x() + 6;
    for (NowPlayingButton button : left) {
      place(ButtonFor(button), x, y, kControlsRowHeight);
      x += kButtonSize + 4;
    }
    int end = card.right() - 6;
    for (auto it = rest.rbegin(); it != rest.rend(); ++it) {
      end -= kButtonSize;
      place(ButtonFor(*it), end, y, kControlsRowHeight);
      end -= 4;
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
    Refresh();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    if (!fits_) return;
    const SkColor ink = Ink();
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setColor(SkColorSetA(ink, 24));
    canvas->DrawRoundRect(gfx::RectF(Card()), 10, fill);
    cc::PaintFlags edge;
    edge.setAntiAlias(true);
    edge.setStyle(cc::PaintFlags::kStroke_Style);
    edge.setStrokeWidth(1);
    edge.setColor(SkColorSetA(ink, 36));
    gfx::RectF outline(Card());
    outline.Inset(0.5f);
    canvas->DrawRoundRect(outline, 10, edge);
  }


 private:
  void Act(void (NowPlayingTracker::*action)(int32_t)) {
    if (shown_ && tracker_) (tracker_.get()->*action)(*shown_);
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
    SkColor ink = SK_ColorTRANSPARENT;
    bool operator==(const Face&) const = default;
  };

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
    face.playing = entry->was_playing;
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
    // second row below, so the two lines and focus don't move; meanwhile it
    // takes no input. Live media (no end) lets go of it.
    bool seekable = false;
    bool live = false;
    if (const MediaWatch* watch = entry->watch.get(); watch && watch->position()) {
      const double duration = watch->position()->duration().InSecondsF();
      seekable = NowPlayingSeekable(watch->can(MediaSessionAction::kSeekTo), duration);
      live = !std::isfinite(duration);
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
    // Once the tab's card has a second row it keeps it, so the tab list above
    // doesn't jump while picture-in-picture or the track buttons come and go
    // (a second player, a gap between tracks). A narrow card always has two
    // rows, leaving the title room on the first. Going to another site in
    // that tab lets go.
    if (LayOutNowPlaying(abilities).two_rows) {
      two_rows_id_ = face.id;
      two_rows_origin_ = origin;
    } else if (two_rows_id_ != face.id || two_rows_origin_ != origin) {
      two_rows_id_.reset();
    }
    face.layout = LayOutNowPlaying(abilities, /*two_rows=*/narrow_ || two_rows_id_ == face.id);
    face.ink = Ink();
    if (face_ && *face_ == face && GetVisible()) {
      UpdateProgress();
      return;
    }
    GetViewAccessibility().SetName(base::StrCat({u"Now Playing: ", face.title}));
    const bool resize = !face_ || face_->layout.two_rows != face.layout.two_rows;
    const bool relayout = resize || face_->layout != face.layout;
    face_ = face;

    body_->Set(entry->art, face.favicon, face.ink, face.title, face.subtitle);
    body_->SetInk(face.ink);
    body_->SetVisible(fits_);
    body_->SetRaised(face.seekable);
    close_->SetVisible(fits_);
    seek_->SetInk(face.ink);
    if (seek_->GetVisible() != face.seekable) seek_->SetVisible(face.seekable);
    // Each button is shown or hidden once: hiding a focused button would move
    // keyboard and VoiceOver focus on.
    for (NowPlayingButton button : {NowPlayingButton::kPreviousTrack, NowPlayingButton::kPlayPause,
                                    NowPlayingButton::kNextTrack, NowPlayingButton::kPictureInPicture,
                                    NowPlayingButton::kMute}) {
      ButtonFor(button)->SetVisible(fits_ && (std::ranges::contains(face.layout.left, button) ||
                                              std::ranges::contains(face.layout.right, button)));
    }
    auto icon = [&face](const gfx::VectorIcon& vector) {
      return ui::ImageModel::FromVectorIcon(vector, face.ink, 16);
    };
    previous_->SetImageModel(views::Button::STATE_NORMAL, icon(vector_icons::kSkipPreviousIcon));
    next_->SetImageModel(views::Button::STATE_NORMAL, icon(vector_icons::kSkipNextIcon));
    picture_in_picture_->SetImageModel(
        views::Button::STATE_NORMAL,
        icon(face.in_picture_in_picture ? vector_icons::kPipExitIcon : vector_icons::kPictureInPictureAltIcon));
    const std::u16string pip_name = face.in_picture_in_picture ? u"Exit picture in picture" : u"Picture in picture";
    picture_in_picture_->GetViewAccessibility().SetName(pip_name);
    picture_in_picture_->SetTooltipText(pip_name);
    play_->SetImageModel(views::Button::STATE_NORMAL,
                         icon(face.playing ? vector_icons::kPauseIcon : vector_icons::kPlayArrowIcon));
    play_->GetViewAccessibility().SetName(face.playing ? u"Pause" : u"Play");
    play_->SetTooltipText(face.playing ? u"Pause" : u"Play");
    mute_->SetImageModel(views::Button::STATE_NORMAL,
                         icon(face.muted ? vector_icons::kVolumeOffIcon : vector_icons::kVolumeUpIcon));
    mute_->GetViewAccessibility().SetName(face.muted ? u"Unmute" : u"Mute");
    mute_->SetTooltipText(face.muted ? u"Unmute" : u"Mute");
    close_->SetImageModel(views::Button::STATE_NORMAL,
                          ui::ImageModel::FromVectorIcon(vector_icons::kCloseSmallIcon,
                                                         SkColorSetA(face.ink, 200), 14));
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
    if (!watch || !watch->position()) {
      seek_->Clear();
      progress_.Stop();
      return;
    }
    const media_session::MediaPosition& position = *watch->position();
    seek_->Show(position.GetPosition(), position.duration());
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

  bool TwoRows() const { return face_ && face_->layout.two_rows; }
  gfx::Rect Card() const {
    return gfx::Rect(0, 3, width(), TwoRows() ? kTopRowHeight + kControlsRowHeight + 4 : kCardHeight);
  }
  std::vector<views::ImageButton*> Buttons() const {
    return {previous_, play_, next_, picture_in_picture_, mute_, close_};
  }
  views::ImageButton* ButtonFor(NowPlayingButton button) const {
    switch (button) {
      case NowPlayingButton::kPreviousTrack:
        return previous_;
      case NowPlayingButton::kPlayPause:
        return play_;
      case NowPlayingButton::kNextTrack:
        return next_;
      case NowPlayingButton::kPictureInPicture:
        return picture_in_picture_;
      case NowPlayingButton::kMute:
        return mute_;
    }
    NOTREACHED();
  }
  SkColor Ink() const {
    return GetColorProvider() ? GetColorProvider()->GetColor(kColorToolbarButtonIcon) : SK_ColorWHITE;
  }

  base::WeakPtr<NowPlayingTracker> tracker_;
  raw_ptr<NowPlayingBody> body_ = nullptr;
  raw_ptr<views::ImageButton> previous_ = nullptr;
  raw_ptr<views::ImageButton> play_ = nullptr;
  raw_ptr<views::ImageButton> next_ = nullptr;
  raw_ptr<views::ImageButton> picture_in_picture_ = nullptr;
  raw_ptr<views::ImageButton> mute_ = nullptr;
  raw_ptr<views::ImageButton> close_ = nullptr;
  raw_ptr<NowPlayingSeekBar> seek_ = nullptr;
  base::RepeatingTimer progress_;
  base::ScopedObservation<views::Widget, views::WidgetObserver> widget_observation_{this};
  std::optional<int32_t> shown_;
  std::optional<Face> face_;
  bool fits_ = true;
  bool narrow_ = false;
  // The tab whose card has had a second row, on this site; it keeps it.
  std::optional<int> two_rows_id_;
  url::Origin two_rows_origin_;
  // The same for the seek bar, and when its current gap began.
  std::optional<int> seek_id_;
  url::Origin seek_origin_;
  base::TimeTicks seek_gap_since_;
};
BEGIN_METADATA(NowPlayingCard)
END_METADATA

// A window's cards, newest at the bottom next to the Space bar: up to
// kMaxNowPlayingCards tabs of the Profile still playing, or paused from a
// card, that aren't on screen. A tab in this window's front (or a page of
// its front split) and a tab shown in any uncovered window need no card.
class NowPlayingStack : public views::View, public NowPlayingTracker::Observer {
  METADATA_HEADER(NowPlayingStack, views::View)

 public:
  explicit NowPlayingStack(BrowserWindowInterface* browser)
      : window_(browser->GetWeakPtr()), tracker_(NowPlayingTracker::For(browser->GetProfile())->GetWeakPtr()) {
    GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    GetViewAccessibility().SetName(u"Now Playing");
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical));
    for (int i = 0; i < kMaxNowPlayingCards; ++i) {
      cards_.push_back(AddChildView(std::make_unique<NowPlayingCard>(tracker_)));
    }
    tracker_->AddObserver(this);
    OnNowPlayingChanged();
  }
  NowPlayingStack(const NowPlayingStack&) = delete;
  NowPlayingStack& operator=(const NowPlayingStack&) = delete;
  ~NowPlayingStack() override {
    if (tracker_) tracker_->RemoveObserver(this);
  }

  // NowPlayingTracker::Observer:
  void OnNowPlayingChanged() override {
    std::vector<NowPlayingCandidate> candidates;
    if (!tracker_) return;
    for (const auto& [id, entry] : tracker_->entries()) {
      if (!entry.window || !entry.tab || !entry.contents) continue;
      candidates.push_back({.id = id,
                            .playing = entry.playing,
                            .controllable = entry.controllable,
                            .sustained = entry.sustained,
                            .on_screen = entry.seen || InFront(entry),
                            .held = entry.held,
                            .dismissed = entry.dismissed,
                            .started = entry.started});
    }
    // Tabs that qualified lately are known, so a gap between tracks, or a
    // quick look at the tab, doesn't make it new playback.
    const base::TimeTicks now = base::TimeTicks::Now();
    std::erase_if(qualified_at_, [&now](const auto& item) {
      return now - item.second >= base::Seconds(kNowPlayingRestSeconds);
    });
    std::vector<int> known;
    for (const auto& [id, at] : qualified_at_) known.push_back(id);
    // Filled from the top; unused cards take no room, so the newest sits
    // next to the Space bar, and a new card doesn't shift the others' views.
    shown_ = StackNowPlaying(candidates, cards_.size(), shown_, known);
    for (int id : RankNowPlaying(candidates, candidates.size())) qualified_at_[id] = now;
    for (size_t i = 0; i < cards_.size(); ++i) {
      cards_[i]->Show(i < shown_.size() ? std::optional<int32_t>(shown_[i]) : std::nullopt);
    }
    SetVisible(!shown_.empty());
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
  std::vector<raw_ptr<NowPlayingCard>> cards_;
  // The tabs the cards show, top to bottom, and when each tab last qualified
  // for a card.
  std::vector<int> shown_;
  std::map<int, base::TimeTicks> qualified_at_;
};
BEGIN_METADATA(NowPlayingStack)
END_METADATA

}  // namespace

std::unique_ptr<views::View> CreateNowPlayingCard(BrowserWindowInterface* browser) {
  return std::make_unique<NowPlayingStack>(browser);
}

}  // namespace crescent
