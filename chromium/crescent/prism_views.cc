// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/preview_look_policy.h"
#include "crescent/prism_views.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/animation_delegate.h"
#include "ui/gfx/animation/slide_animation.h"
#include "ui/gfx/animation/tween.h"
#include "ui/gfx/geometry/vector2d_conversions.h"
#include "ui/gfx/scoped_canvas.h"
#include "base/no_destructor.h"
#include "crescent/memory_relief.h"
#include "ui/views/widget/widget.h"

#include <algorithm>
#include <string_view>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "build/build_config.h"
#include "cc/paint/paint_flags.h"
#include "cc/paint/paint_shader.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "components/prefs/pref_change_registrar.h"
#include "crescent/appearance.h"
#include "crescent/command_bar_look.h"
#include "crescent/prism_mark.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/cloud_account.h"
#include "crescent/desktop_sync_join.h"
#include "crescent/hosted_follow.h"
#include "crescent/hosted_move.h"
#include "crescent/hosted_move_text.h"
#include "crescent/hub_presence.h"
#include "crescent/mac_sync.h"
#include "crescent/phone_sync.h"
#include "crescent/plan_end.h"
#include "crescent/sync_status_policy.h"
#include "crescent/workspace_commands.h"
#include "base/task/single_thread_task_runner.h"
#include "base/callback_list.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/image/canvas_image_source.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/text_utils.h"
#include "ui/views/controls/button/button.h"
#include "crescent/space_picture_policy.h"
#include "crescent/sidebar_commands.h"
#include "crescent/tab_appearance.h"
#include "crescent/theme_checks.h"
#include "crescent/themes.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/views/view_utils.h"
#include "third_party/skia/include/core/SkMatrix.h"
#include "chrome/browser/ui/views/infobars/infobar_view.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/vertical_tab_strip_region_view.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "ui/gfx/geometry/skia_conversions.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_provider.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/text_elider.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/button/image_button_factory.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/compositor/layer.h"
#include "ui/views/view_observer.h"
#include "ui/views/view_tracker.h"

namespace crescent {

namespace hub_presence {
// hub_presence.h: its one instance, constructor and destructor live here, beside the indicator that uses them.
HubPresence* HubPresence::Get() {
  static base::NoDestructor<HubPresence> instance;
  return instance.get();
}
HubPresence::HubPresence() {
  phone_sync_ = phone_sync::PhoneSync::Get()->Subscribe(base::BindRepeating(&HubPresence::Follow, base::Unretained(this)));
}
HubPresence::~HubPresence() = default;
}  // namespace hub_presence

namespace {

// Registers the theme prefs (and Prism's colour mode) on a registrar.
void ObserveThemePrefs(PrefChangeRegistrar& registrar, Profile* profile,
                       const base::RepeatingClosure& changed) {
  if (!profile) return;
  registrar.Init(profile->GetOriginalProfile()->GetPrefs());
  for (const char* pref : {kAppearanceModePref, kThemePref, kThemeOptionsPref})
    if (registrar.prefs()->FindPreference(pref)) registrar.Add(pref, changed);
}

// Deterministic film grain: mid-grey speckles whose alpha carries strength.
SkBitmap GrainTile(int alpha) {
  constexpr int kSize = 96;
  SkBitmap bitmap;
  bitmap.allocN32Pixels(kSize, kSize, /*isOpaque=*/false);
  uint32_t state = 0x2545F491u;
  for (int y = 0; y < kSize; ++y) {
    for (int x = 0; x < kSize; ++x) {
      state ^= state << 13;
      state ^= state >> 17;
      state ^= state << 5;
      const int value = 70 + static_cast<int>(state % 116);       // 70..185 grey
      const int a = alpha * static_cast<int>((state >> 8) % 100) / 100;  // varied
      *bitmap.getAddr32(x, y) = SkPreMultiplyARGB(a, value, value, value);
    }
  }
  bitmap.setImmutable();
  return bitmap;
}

// One noise tile per grain strength, made once.
const gfx::ImageSkia& GrainImage(int alpha) {
  static base::NoDestructor<std::map<int, gfx::ImageSkia>> tiles;
  auto it = tiles->find(alpha);
  if (it == tiles->end()) it = tiles->emplace(alpha, gfx::ImageSkia::CreateFrom1xBitmap(GrainTile(alpha))).first;
  return it->second;
}

// The sidebar's backdrop: the theme's fill, a Space's texture, then grain.
void PaintGradientWash(gfx::Canvas* canvas, const gfx::RectF& bounds, const ThemeTokens& t) {
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    const SidebarWash wash = SidebarWashIn(bounds.width(), bounds.height());
    const SkPoint points[2] = {SkPoint::Make(0, 0), SkPoint::Make(static_cast<float>(wash.end_x), static_cast<float>(wash.end_y))};
    // Two stops, or three where the look has a middle colour.
    const bool three = themecolor::A(t.sidebar_middle) != 0;
    const SkColor4f colors[3] = {SkColor4f::FromColor(SkColor(t.sidebar_top)),
                                 SkColor4f::FromColor(SkColor(three ? t.sidebar_middle : t.sidebar_bottom)),
                                 SkColor4f::FromColor(SkColor(t.sidebar_bottom))};
    const SkScalar stops[3] = {0, three ? 0.5f : 1.0f, 1};
    flags.setShader(cc::PaintShader::MakeLinearGradient(points, colors, stops, three ? 3 : 2,
                                                        SkTileMode::kClamp));
    canvas->DrawRect(bounds, flags);
    const SkScalar positions[2] = {0, 1};
    // The afterglow: an elliptical horizon glow rising from the bottom edge.
    if (themecolor::A(t.glow) > 0) {
      const SkScalar radius = static_cast<float>(wash.glow_radius);
      const SkPoint center = SkPoint::Make(static_cast<float>(wash.glow_x), static_cast<float>(wash.glow_y));
      SkMatrix local;
      local.setScale(1.0f, static_cast<float>(wash.glow_stretch), center.x(), center.y());
      const SkColor4f glow[2] = {SkColor4f::FromColor(SkColor(t.glow)),
                                 SkColor4f::FromColor(SkColor(themecolor::WithAlpha(t.glow, 0)))};
      cc::PaintFlags glow_flags;
      glow_flags.setAntiAlias(true);
      glow_flags.setShader(cc::PaintShader::MakeRadialGradient(
          center, radius, glow, positions, 2, SkTileMode::kClamp,
          SkGradient::Interpolation(), 0, &local));
      canvas->DrawRect(bounds, glow_flags);
    }
  }


void PaintTexture(gfx::Canvas* canvas, const gfx::RectF& bounds, const ThemeTokens& t) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  const SkColor ink = SkColorSetA(SkColor(t.text), t.dark ? 0x1C : 0x24);
  if (t.texture == SidebarTexture::kDots) {
    flags.setColor(ink);
    constexpr float kStep = 9;
    for (float y = kStep / 2; y < bounds.height(); y += kStep)
      for (float x = kStep / 2; x < bounds.width(); x += kStep) canvas->DrawCircle(gfx::PointF(x, y), 1.0f, flags);
  } else if (t.texture == SidebarTexture::kRipples) {
    flags.setColor(ink);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(1.2f);
    constexpr float kRow = 22, kWave = 64, kHeight = 4.5f;
    for (float y = kRow / 2; y < bounds.height() + kRow; y += kRow) {
      SkPathBuilder path;
      path.moveTo(0, y);
      for (float x = 0; x <= bounds.width() + 4; x += 4) {
        // Each row drifts a little, like water.
        path.lineTo(x, y + kHeight * std::sin((x + y * 1.7f) * 2 * 3.14159265f / kWave));
      }
      canvas->DrawPath(path.detach(), flags);
    }
  }
}

}  // namespace

void PaintSidebarBackdrop(gfx::Canvas* canvas, const gfx::RectF& bounds, const ThemeTokens& tokens,
                          AppearanceMode prism_mode, float facet_cell) {
  // Every layer draws from its own origin: paint in `bounds`' coordinates.
  gfx::ScopedCanvas scoped(canvas);
  canvas->Translate(gfx::ToRoundedVector2d(bounds.OffsetFromOrigin()));
  const gfx::RectF local(bounds.size());
  if (SidebarIsFlat(tokens)) {
    FillPrismRect(canvas, local, SkColor(tokens.sidebar_top));
    const bool mono = prism_mode == AppearanceMode::kMono;
    PaintFacetField(canvas, local, mono ? SkColorSetRGB(0x3A, 0x41, 0x50) : SkColor(prism::kSpectrumAccent),
                    mono ? SkColorSetRGB(0x8A, 0x93, 0xA1) : SkColorSetRGB(0x3C, 0xF0, 0xC5), prism::kVoid1,
                    facet_cell, 9, 0.6f, facet_cell < 20 ? 0.45f : mono ? 0.16f : 0.2f);
  } else {
    PaintGradientWash(canvas, local, tokens);
    if (tokens.sidebar_fill == SidebarFill::kFacets) {
      // Facets for any theme, in the Space's own colours.
      PaintFacetField(canvas, local, SkColor(tokens.accent), SkColor(tokens.sidebar_bottom),
                      SkColor(tokens.sidebar_top), facet_cell, 9, 0.6f, tokens.dark ? 0.18f : 0.14f);
    }
  }
  PaintTexture(canvas, local, tokens);
  if (tokens.grain_alpha > 0) {
    canvas->TileImageInt(GrainImage(tokens.grain_alpha), 0, 0, local.width(), local.height());
  }
}

namespace {

// The window's frame and page bars turning toward the next Space's colours with the same swipe: solid fills over the
// margin (everything but the sidebar and the pages) and over each page bar, painted once; the layer's opacity follows
// the fingers.
class FrameBlend : public views::View {
  METADATA_HEADER(FrameBlend, views::View)

 public:
  struct Fill {
    gfx::Rect rect;
    SkColor color;
  };
  FrameBlend() {
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    layer()->SetOpacity(0);
    SetCanProcessEventsWithinSubtree(false);
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    GetViewAccessibility().SetIsIgnored(true);
  }
  void SetFills(std::vector<Fill> fills) {
    fills_ = std::move(fills);
    SchedulePaint();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    for (const Fill& fill : fills_) canvas->FillRect(fill.rect, fill.color);
  }

 private:
  std::vector<Fill> fills_;
};
BEGIN_METADATA(FrameBlend)
END_METADATA

// Where the overlay paints for `toward`: the margin in its frame colour, each page bar in its bar colour. Nothing (no
// overlay) when the pages can't be told from the margin, so a page is never tinted.
std::vector<FrameBlend::Fill> FrameBlendFills(BrowserView* browser_view, const ThemeTokens& toward) {
  std::vector<PictureRect> holes;
  std::vector<FrameBlend::Fill> bars;
  bool found_page = false;
  // From the view's own bounds, so a right to left window (where a view's bounds are mirrored in its parent) lands on the
  // right side; the same conversion the pictures use.
  const auto in_window = [&](views::View* view) {
    const gfx::Rect rect = views::View::ConvertRectToTarget(view, browser_view, view->GetLocalBounds());
    return PictureRect{rect.x(), rect.y(), rect.width(), rect.height()};
  };
  views::View* sidebar = browser_view->crescent_sidebar();
  std::function<void(views::View*, int)> visit = [&](views::View* parent, int depth) {
    for (views::View* child : parent->children()) {
      if (!child->GetVisible() || child == sidebar) continue;
      // This layer paints above the window's other views: leave the infobars and the split view's handle uncovered.
      if (FrameBlendKeepsClear(child->GetClassName())) {
        holes.push_back(in_window(child));
        continue;
      }
      if (std::string_view(child->GetClassName()) == "ContentsContainerView" || views::IsViewClass<views::WebView>(child)) {
        holes.push_back(in_window(child));
        found_page = true;
        if (std::string_view(child->GetClassName()) == "ContentsContainerView") {
          for (views::View* inner : child->children()) {
            if (inner->GetVisible() && std::string_view(inner->GetClassName()) == "PageBar") {
              const PictureRect bar = in_window(inner);
              bars.push_back({gfx::Rect(bar.x, bar.y, bar.width, bar.height), SkColorSetA(SkColor(toward.page_bar), kPageBarTintAlpha)});
            }
          }
        }
      } else if (depth < 8) {
        visit(child, depth + 1);
      }
    }
  };
  visit(browser_view, 0);
  if (!found_page) return {};
  if (sidebar && sidebar->GetVisible()) holes.push_back(in_window(sidebar));
  std::vector<FrameBlend::Fill> fills;
  const gfx::Rect window = browser_view->GetLocalBounds();
  for (const PictureRect& rect : SubtractPictureRects({0, 0, window.width(), window.height()}, holes))
    fills.push_back({gfx::Rect(rect.x, rect.y, rect.width, rect.height), SkColor(toward.frame) | 0xFF000000u});
  fills.insert(fills.end(), bars.begin(), bars.end());
  return fills;
}

class SidebarFacetWash;
// Every window's backdrop, for giving back the hidden windows' (below).
std::set<SidebarFacetWash*>& LiveFacetWashes() {
  static base::NoDestructor<std::set<SidebarFacetWash*>> washes;
  return *washes;
}
// The Mac is short of memory (crescent/memory_relief.h): windows that are not on screen drop their backdrop picture. It is
// drawn again when the window paints next.
bool ReleaseHiddenBackdrops();

class SidebarFacetWash : public views::View, public views::ViewObserver, public gfx::AnimationDelegate {
  METADATA_HEADER(SidebarFacetWash, views::View)

 public:
  explicit SidebarFacetWash(BrowserWindowInterface* browser) : browser_(browser->GetWeakPtr()) {
    LiveFacetWashes().insert(this);
    RegisterMemoryRelief(ReliefKind::kBackdropCaches, base::BindRepeating(&ReleaseHiddenBackdrops));
    fade_.SetSlideDuration(base::Milliseconds(240));
    fade_.SetTweenType(gfx::Tween::EASE_OUT);
    SetID(kSidebarFacetWashViewId);
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    SetCanProcessEventsWithinSubtree(false);
    SetFocusBehavior(FocusBehavior::NEVER);
    GetViewAccessibility().SetIsIgnored(true);
    ObserveThemePrefs(preferences_, browser->GetProfile(),
                      base::BindRepeating(&SidebarFacetWash::LookChanged, base::Unretained(this)));
  }

  ~SidebarFacetWash() override { LiveFacetWashes().erase(this); }

  // The window is not on screen: drops the backdrop picture and a swipe's blend picture. A hidden window paints nothing,
  // and both are drawn again when it paints next. A swipe's blend state does not hold this up (a window hidden mid-swipe
  // may keep it for good); only a fade does, which lasts 240 ms and reads the old look while it runs: false, asked again
  // soon.
  bool ReleaseCacheIfHidden() {
    const views::Widget* widget = GetWidget();
    if (widget && widget->IsVisible()) return true;
    if (fade_.is_animating()) return false;
    cache_ = gfx::ImageSkia();
    cache_size_ = gfx::Size();
    blend_ = gfx::ImageSkia();
    return true;
  }

  // views::View:
  void AddedToWidget() override {
    if (parent() && !parent_observation_.IsObservingSource(parent())) {
      parent_observation_.Observe(parent());
      SetBoundsRect(parent()->GetLocalBounds());
    }
  }
  void RemovedFromWidget() override { parent_observation_.Reset(); }
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    LookChanged();
  }
  // The theme, a Space's look or the system's light/dark changed: what a swipe held on to is stale.
  void LookChanged() {
    blend_look_.reset();
    SchedulePaint();
  }
  void OnPaint(gfx::Canvas* canvas) override { PaintLook(canvas); }
  // Something drawn over the sidebar paints the backdrop under it (PaintSidebarWashUnder): the wash as it is now, its fade
  // and a swipe's blend included, with the wash's origin at `origin`.
  void PaintLookAt(gfx::Canvas* canvas, const gfx::Vector2d& origin) {
    gfx::ScopedCanvas scoped(canvas);
    canvas->Translate(origin);
    PaintLook(canvas);
  }
  // Every repaint of a wash: what copies a part of it paints again (OnSidebarWashRepainted).
  void OnDidSchedulePaint(const gfx::Rect& rect) override {
    views::View::OnDidSchedulePaint(rect);
    WashRepaints().Notify();
  }
  static base::RepeatingClosureList& WashRepaints() {
    static base::NoDestructor<base::RepeatingClosureList> repaints;
    return *repaints;
  }
  void PaintLook(gfx::Canvas* canvas) {
    if (!browser_ || width() < 8 || height() < 8) return;
    // While a swipe's blend is active the tokens and settings are read once, not by every frame of the swipe (prefs
    // lookups and the theme's resolve); LookChanged() and the end of the blend drop them.
    std::optional<Look> read;
    if (blend_tokens_) {
      if (!blend_look_) blend_look_ = ReadLook();
    } else {
      blend_look_.reset();
      read = ReadLook();
    }
    const Look& look = blend_look_ ? *blend_look_ : *read;
    const ThemeTokens& tokens = look.tokens;
    const ThemeSettings& settings = look.settings;
    const gfx::Size size = GetLocalBounds().size();
    if (cache_.isNull() || cache_size_ != size || !(cache_tokens_ == tokens) ||
        cache_glow_ != settings.glow() || cache_grain_ != settings.grain()) {
      // A new look of the same size (another Space's, or a theme change)
      // crossfades from the old one instead of jumping, unless light/dark
      // switches: the text follows the colour provider at once, so a fade would
      // paint the new text over the old backdrop (crescent/preview_look_policy.h).
      if (BackdropCrossfades(!cache_.isNull(), cache_size_ == size, gfx::Animation::PrefersReducedMotion(),
                             cache_tokens_.dark, tokens.dark)) {
        previous_ = cache_;
        fade_.Reset(1.0);
        fade_.Hide();
      } else if (!cache_.isNull() && cache_tokens_.dark != tokens.dark) {
        // A switch of light/dark: no old backdrop under the new one (one still fading out would show through it).
        previous_ = gfx::ImageSkia();
        fade_.Reset(0.0);
      }
      gfx::Canvas layer(size, 1.f, false);
      layer.DrawColor(SK_ColorTRANSPARENT, SkBlendMode::kSrc);
      const gfx::RectF bounds(0, 0, size.width(), size.height());
      PaintSidebarBackdrop(&layer, bounds, tokens, settings.prism_mode);
      cache_ = gfx::ImageSkia::CreateFrom1xBitmap(layer.GetBitmap());
      cache_size_ = size;
      cache_tokens_ = tokens;
      cache_glow_ = settings.glow();
      cache_grain_ = settings.grain();
    }
    canvas->DrawImageInt(cache_, 0, 0);
    if (!previous_.isNull() && fade_.GetCurrentValue() > 0)
      canvas->DrawImageInt(previous_, 0, 0, static_cast<uint8_t>(255 * fade_.GetCurrentValue()));
    // The swipe's blend is drawn here, in the wash's own paint, not as a layer of its own: a layer paints above every
    // sibling that has none, which would fade out the sidebar's header buttons, the Space title and the footer. Drawn
    // here it is under them, as the wash is. Per offset change that is two cached bitmaps drawn; the bitmaps are rendered
    // again only when the size or the look changes, and the look is read once for the whole blend.
    if (blend_tokens_ && blend_fraction_ > 0) {
      if (blend_.isNull() || blend_.size() != size) RenderBlendImage(*blend_tokens_);
      if (!blend_.isNull()) canvas->DrawImageInt(blend_, 0, 0, static_cast<uint8_t>(255 * blend_fraction_));
    }
  }

  // A swipe toward a Space with the look `toward` (BlendSidebarBackdrop).
  void SetBlend(const ThemeTokens* toward, double fraction) {
    if (!toward || gfx::Animation::PrefersReducedMotion() || *toward == cache_tokens_) {
      EndBlend();
      return;
    }
    if (!blend_tokens_ || !(*blend_tokens_ == *toward)) {
      blend_tokens_ = *toward;
      PaintBlend(*toward);  // Once per swipe, at the current size.
    }
    fraction = std::clamp(fraction, 0.0, 1.0);
    if (fraction == blend_fraction_) return;
    blend_fraction_ = fraction;
    // The wash draws its cached blend bitmap a little more; the frame's layer only changes its opacity.
    SchedulePaint();
    if (auto* frame = frame_blend_.view()) frame->layer()->SetOpacity(static_cast<float>(fraction));
  }
  // gfx::AnimationDelegate:
  void AnimationProgressed(const gfx::Animation*) override { SchedulePaint(); }
  void AnimationEnded(const gfx::Animation*) override {
    previous_ = gfx::ImageSkia();
    SchedulePaint();
  }

 private:
  struct Look {
    ThemeTokens tokens;
    ThemeSettings settings;
  };
  Look ReadLook() const {
    Profile* profile = browser_->GetProfile();
    return {CurrentThemeTokens(profile), ReadThemeSettings(profile->GetOriginalProfile()->GetPrefs())};
  }
  // The blend as a bitmap of the sidebar in the next Space's look (rendered once per swipe, and again only if the sidebar
  // is resized meanwhile); and the frame's fills in its colours.
  void RenderBlendImage(const ThemeTokens& toward) {
    const gfx::Size size = GetLocalBounds().size();
    blend_ = gfx::ImageSkia();
    if (size.IsEmpty() || !browser_) return;
    gfx::Canvas layer(size, 1.f, false);
    layer.DrawColor(SK_ColorTRANSPARENT, SkBlendMode::kSrc);
    const AppearanceMode mode = blend_look_ ? blend_look_->settings.prism_mode
                                            : ReadThemeSettings(browser_->GetProfile()->GetOriginalProfile()->GetPrefs()).prism_mode;
    PaintSidebarBackdrop(&layer, gfx::RectF(0, 0, size.width(), size.height()), toward, mode);
    blend_ = gfx::ImageSkia::CreateFrom1xBitmap(layer.GetBitmap());
  }
  void PaintBlend(const ThemeTokens& toward) {
    RenderBlendImage(toward);
    PrepareFrameBlend(toward);
  }
  void PrepareFrameBlend(const ThemeTokens& toward) {
    auto* browser_view = browser_ ? BrowserView::GetBrowserViewForBrowser(browser_.get()) : nullptr;
    if (!browser_view) return;
    auto* frame = views::AsViewClass<FrameBlend>(frame_blend_.view());
    auto fills = FrameBlendFills(browser_view, toward);
    if (fills.empty()) {
      if (frame) frame->SetVisible(false);
      return;
    }
    if (!frame) {
      frame = browser_view->AddChildView(std::make_unique<FrameBlend>());
      frame_blend_.SetView(frame);
    }
    frame->SetBoundsRect(browser_view->GetLocalBounds());
    frame->SetFills(std::move(fills));
    frame->layer()->SetOpacity(0);
    frame->SetVisible(true);
  }
  void EndBlend() {
    if (!blend_tokens_) return;
    const ThemeTokens toward = *std::exchange(blend_tokens_, std::nullopt);
    blend_look_.reset();  // The comparison below reads the window's look as it is now.
    const gfx::ImageSkia image = std::exchange(blend_, gfx::ImageSkia());
    const double shown = std::exchange(blend_fraction_, 0.0);
    if (auto* frame = frame_blend_.view()) {
      frame->layer()->SetOpacity(0);
      frame->SetVisible(false);
    }
    SchedulePaint();
    if (shown <= 0 || image.isNull() || cache_.isNull() || image.size() != cache_.size() || !browser_) return;
    // `previous_` is drawn over the look at the fade's value.
    const bool arrived = CurrentThemeTokens(browser_->GetProfile()) == toward;
    if (arrived) {
      // The window now shows that Space: keep its look and fade out the rest
      // of the old one, from where the swipe left it.
      previous_ = std::exchange(cache_, image);
      cache_tokens_ = toward;
    } else {
      // The swipe went back, or another window took over: fade the preview out.
      previous_ = image;
    }
    const double left = arrived ? 1.0 - shown : shown;
    fade_.Reset(left);
    if (left > 0) fade_.Hide();
    else previous_ = gfx::ImageSkia();
  }

 public:
  // views::ViewObserver:
  void OnViewBoundsChanged(views::View* observed) override {
    SetBoundsRect(observed->GetLocalBounds());
  }
  void OnViewIsDeleting(views::View* observed) override { parent_observation_.Reset(); }

 private:
  base::WeakPtr<BrowserWindowInterface> browser_;
  PrefChangeRegistrar preferences_;
  base::ScopedObservation<views::View, views::ViewObserver> parent_observation_{this};
  gfx::ImageSkia cache_;
  gfx::ImageSkia previous_;  // The look being faded out.
  gfx::SlideAnimation fade_{this};
  // A swipe's preview of the next Space's look, drawn `blend_fraction_` over.
  std::optional<ThemeTokens> blend_tokens_;
  gfx::ImageSkia blend_;
  std::optional<Look> blend_look_;  // The window's tokens and settings, held while the blend is active (OnPaint).
  double blend_fraction_ = 0;
  views::ViewTracker frame_blend_;             // The window's FrameBlend, added to the BrowserView on the first swipe.
  gfx::Size cache_size_;
  ThemeTokens cache_tokens_;
  int cache_glow_ = -1;
  int cache_grain_ = -1;
};

BEGIN_METADATA(SidebarFacetWash)
END_METADATA

bool ReleaseHiddenBackdrops() {
  bool done = true;
  for (SidebarFacetWash* wash : LiveFacetWashes()) {
    if (!wash->ReleaseCacheIfHidden()) done = false;
  }
  return done;
}

// The sidebar's header, beside the traffic lights: the button that hides it.
// Back, forward, reload and the address are in the page bars.
// The sync chip beside the sidebar toggle, quieter than the toggle (the secondary text colour, small, no fill but a faint hover): nothing on a browser that does not sync, the sync status (a cloud and one short word)
// on a Mac that syncs through a Hub elsewhere, and on the Mac that is the Hub the Hub indicator (a Hub icon and "Hub · 3 devices"). From the Profile's real state: this Mac's connection to the Hub (MacSync, DesktopSyncJoin),
// whether the Hub is on this Mac (CloudAccount, PhoneSync) and how many other devices are connected to it now (HubPresence), and whether a move of the library to or from Crescent Cloud, or a Crescent Cloud plan that ends,
// waits for the person (HostedMove, PlanEnd). What shows, and the words, are decided in crescent/sync_status_policy.h; a click opens Settings > Account, and the tooltip and the accessible name say it in a sentence.
#if BUILDFLAG(IS_MAC)
SyncStatusPhase StatusPhaseOf(mac_sync::View::Phase phase) {
  using Phase = mac_sync::View::Phase;
  switch (phase) {
    case Phase::kOff: return SyncStatusPhase::kOff;
    case Phase::kWaiting: return SyncStatusPhase::kWaiting;
    case Phase::kUpdateHub: return SyncStatusPhase::kUpdateHub;
    case Phase::kChoose: return SyncStatusPhase::kChoose;
    case Phase::kLinking: return SyncStatusPhase::kLinking;
    case Phase::kSyncing: return SyncStatusPhase::kSyncing;
    case Phase::kUpToDate: return SyncStatusPhase::kUpToDate;
    case Phase::kHubSilent: return SyncStatusPhase::kHubSilent;
    case Phase::kNeedsWindow: return SyncStatusPhase::kNeedsWindow;
    case Phase::kError: return SyncStatusPhase::kError;
  }
  return SyncStatusPhase::kOff;
}
#endif

SyncStatusFacts SyncStatusFactsFor(Profile* profile) {
  SyncStatusFacts facts;
  if (!profile || !profile->IsRegularProfile()) return facts;  // Incognito and Guest do not sync
  Profile* account_profile = nullptr;
#if BUILDFLAG(IS_MAC)  // Sync between computers is only built on macOS so far; elsewhere the chip shows only a Hub that runs here.
  auto* sync = mac_sync::MacSync::Get();
  const mac_sync::View view = sync->view();
  facts.phase = StatusPhaseOf(view.phase);
  facts.unsent = view.unsent;
  facts.unplaced = !view.unplaced.empty();
  facts.removed = view.error == "DEVICE_REVOKED";
  facts.profile_linked = sync->IsLinkedProfile(profile);
  const auto join = DesktopSyncJoin::Get()->view();
  facts.cloud = join.hosted;
  facts.paused = join.phase == "paused";
  facts.hub_silent = join.reach == DesktopSyncJoin::View::Reach::kSilent;
  account_profile = sync->AccountProfile();
#endif
  if (auto* account = cloud::CloudAccount::ForProfile(account_profile ? account_profile : profile)) facts.hub_mac = account->HostsHubHere();
  // The Hub that runs on this Mac, whoever started it (the account's, or phone sync turned on here), and the devices connected to it now.
  using HubKind = phone_sync::View::Kind;
  switch (phone_sync::PhoneSync::Get()->view().kind) {
    case HubKind::kOff: facts.hub_service = HubService::kOff; break;
    case HubKind::kStarting: facts.hub_service = HubService::kStarting; break;
    case HubKind::kOn: facts.hub_service = HubService::kOn; break;
    case HubKind::kError: facts.hub_service = HubService::kError; break;
  }
  facts.hub_devices = hub_presence::HubPresence::Get()->connected();
#if BUILDFLAG(IS_MAC)
  const hosted_move::View& move = hosted_move::HostedMove::Get()->view();
  facts.move = hosted_move::NeedFor(move.state, move.problem);
  facts.plan = plan_end::NeedFor(plan_end::PlanEnd::Get()->view());
  if (const HostedFollow::View& follow = HostedFollow::Get()->view(); follow.waiting) facts.moved_waiting = base::UTF8ToUTF16(hosted_follow::WaitingText(follow.computer));
#endif
  return facts;
}

// The cloud: a filled one, or the same dimmed, with a slash (offline) or a dot (error).
class CloudIcon : public gfx::CanvasImageSource {
 public:
  CloudIcon(SkColor ink, SyncStatusKind kind) : gfx::CanvasImageSource(gfx::Size(16, 16)), ink_(ink), kind_(kind) {}
  void Draw(gfx::Canvas* canvas) override {
    const bool strong = kind_ == SyncStatusKind::kSynced || kind_ == SyncStatusKind::kSyncing || kind_ == SyncStatusKind::kPartial ||
                        kind_ == SyncStatusKind::kError;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setStyle(cc::PaintFlags::kFill_Style);
    flags.setColor(SkColorSetA(ink_, strong ? 0xFF : 0x7A));
    // A base and two lobes.
    canvas->DrawRoundRect(gfx::RectF(2, 8, 12, 5), 2.5f, flags);
    canvas->DrawCircle(gfx::PointF(6.2f, 8.2f), 3.0f, flags);
    canvas->DrawCircle(gfx::PointF(10.4f, 7.2f), 3.6f, flags);
    if (kind_ == SyncStatusKind::kOffline) {
      cc::PaintFlags slash;
      slash.setAntiAlias(true);
      slash.setStyle(cc::PaintFlags::kStroke_Style);
      slash.setStrokeWidth(1.6f);
      slash.setColor(ink_);
      slash.setStrokeCap(cc::PaintFlags::kRound_Cap);
      canvas->DrawLine(gfx::PointF(2.5f, 14.5f), gfx::PointF(13.5f, 2.5f), slash);
    } else if (kind_ == SyncStatusKind::kError) {
      cc::PaintFlags dot;
      dot.setAntiAlias(true);
      dot.setColor(SkColorSetRGB(0xE5, 0x6B, 0x5D));
      canvas->DrawCircle(gfx::PointF(13, 3.5f), 2.4f, dot);
    }
  }

 private:
  SkColor ink_;
  SyncStatusKind kind_;
};

// The Hub: a centre joined to three devices round it; dimmed, with a dot, while the Hub is not running.
class HubIcon : public gfx::CanvasImageSource {
 public:
  HubIcon(SkColor ink, SyncStatusKind kind) : gfx::CanvasImageSource(gfx::Size(16, 16)), ink_(ink), kind_(kind) {}
  void Draw(gfx::Canvas* canvas) override {
    const bool down = kind_ == SyncStatusKind::kHubDown;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(ink_, down ? 0x7A : 0xFF));
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(1.3f);
    flags.setStrokeCap(cc::PaintFlags::kRound_Cap);
    const gfx::PointF centre(8, 8.5f);
    const gfx::PointF devices[] = {gfx::PointF(3, 4), gfx::PointF(13, 4), gfx::PointF(8, 14)};
    for (const gfx::PointF& device : devices) canvas->DrawLine(centre, device, flags);
    flags.setStyle(cc::PaintFlags::kFill_Style);
    canvas->DrawCircle(centre, 3.0f, flags);
    for (const gfx::PointF& device : devices) canvas->DrawCircle(device, 1.9f, flags);
    if (down) {
      cc::PaintFlags dot;
      dot.setAntiAlias(true);
      dot.setColor(SkColorSetRGB(0xE5, 0x6B, 0x5D));
      canvas->DrawCircle(gfx::PointF(13, 12.5f), 2.4f, dot);
    }
  }

 private:
  SkColor ink_;
  SyncStatusKind kind_;
};

class SyncStatusButton : public views::Button {
  METADATA_HEADER(SyncStatusButton, views::Button)

 public:
  explicit SyncStatusButton(BrowserWindowInterface* browser)
      : views::Button(base::BindRepeating(
            [](base::WeakPtr<BrowserWindowInterface> browser) {
              if (browser) ShowCrescentAccountSettings(browser.get());
            },
            browser->GetWeakPtr())),
        browser_(browser->GetWeakPtr()) {
    SetFocusBehavior(FocusBehavior::ACCESSIBLE_ONLY);
    GetViewAccessibility().SetRole(ax::mojom::Role::kButton);
    // Changes come as the sync services announce them (MacSync, the connection, the account): the same notifications Settings > Account redraws on.
    const auto changed = base::BindRepeating(&SyncStatusButton::Changed, weak_.GetWeakPtr());
#if BUILDFLAG(IS_MAC)
    mac_subscription_ = mac_sync::MacSync::Get()->Subscribe(changed);
    join_subscription_ = DesktopSyncJoin::Get()->Subscribe(changed);
    move_subscription_ = hosted_move::HostedMove::Get()->Subscribe(changed);
    plan_subscription_ = plan_end::PlanEnd::Get()->Subscribe(changed);
    follow_subscription_ = HostedFollow::Get()->Subscribe(changed);
#endif
    hub_subscription_ = phone_sync::PhoneSync::Get()->Subscribe(changed);               // the Hub on this Mac starting, running, stopped
    presence_subscription_ = hub_presence::HubPresence::Get()->Subscribe(changed);     // and the devices connected to it
    if (auto* account = cloud::CloudAccount::ForProfile(browser->GetProfile())) account_subscription_ = account->Subscribe(changed);
    SetVisible(false);  // until the Profile's state says there is something to show
    Update();
  }

  gfx::Size CalculatePreferredSize(const views::SizeBounds&) const override {
    if (status_.kind == SyncStatusKind::kHidden) return gfx::Size();
    return gfx::Size(WidthFor(Word()), 26);
  }
  // The width from this chip's left edge to the sidebar's edge, which the header that holds it works out (SidebarNavigationControls::FitChip), 0 until it is laid out. The chip takes what its words need of it;
  // when even that is not enough for the full word it shows the short one (ChipIsCompact, ChipWord in sync_status_policy.h). Independent of the chip's own size, so that it cannot flip back and forth.
  void SetRoom(int room) {
    if (room == room_) return;
    room_ = room;
    Fit();
  }
  void PaintButtonContents(gfx::Canvas* canvas) override {
    if (status_.kind == SyncStatusKind::kHidden) return;
    const SkColor ink = Ink();
    if (GetState() == STATE_HOVERED || GetState() == STATE_PRESSED) {
      cc::PaintFlags flags;
      flags.setAntiAlias(true);
      flags.setColor(SkColorSetA(ink, GetState() == STATE_PRESSED ? 0x26 : 0x18));
      canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), 6, flags);
    }
    const bool hub = status_.kind == SyncStatusKind::kHub || status_.kind == SyncStatusKind::kHubDown;
    canvas->DrawImageInt(hub ? gfx::CanvasImageSource::MakeImageSkia<HubIcon>(ink, status_.kind) : gfx::CanvasImageSource::MakeImageSkia<CloudIcon>(ink, status_.kind), kPad,
                         (height() - kIcon) / 2);
    canvas->DrawStringRectWithFlags(Word(), Font(), SkColorSetA(ink, 0xE0),
                                    gfx::Rect(kPad + kIcon + kGap, 0, std::max(0, width() - kPad - kIcon - kGap - kPad), height()),
                                    gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  }
  void OnThemeChanged() override {
    views::Button::OnThemeChanged();
    SchedulePaint();
  }
  void StateChanged(ButtonState) override { SchedulePaint(); }

 private:
  static constexpr int kPad = 6, kIcon = 16, kGap = 3;
  static gfx::FontList Font() { return gfx::FontList().DeriveWithSizeDelta(-1); }
  static int WidthFor(const std::u16string& word) { return kPad + kIcon + kGap + gfx::GetStringWidth(word, Font()) + kPad; }
  // What the chip writes: the status's word, or the short form of it while the header has no room for the whole word. The tooltip and the accessible name are the sentence either way.
  const std::u16string& Word() const { return compact_ ? short_word_ : status_.word; }
  // Whether the full word fits in the room; true if it does not. Called when the room or the word changes.
  void Fit() {
    const bool compact = ChipIsCompact(room_, WidthFor(status_.word));
    if (compact == compact_) return;
    compact_ = compact;
    PreferredSizeChanged();
    SchedulePaint();
  }
  // The secondary text colour of the sidebar's theme: quieter than the toggle's icon.
  SkColor Ink() const {
    if (browser_) return SkColor(CurrentThemeTokens(browser_->GetProfile()).text_dim);
    return SK_ColorGRAY;
  }
  // The services announce often (every round); the button follows once per task, and only repaints when the word changed.
  void Changed() {
    if (queued_) return;
    queued_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&SyncStatusButton::Update, weak_.GetWeakPtr()));
  }
  void Update() {
    queued_ = false;
    if (!browser_) return;
    const SyncStatusFacts facts = SyncStatusFactsFor(browser_->GetProfile());
    const SyncStatus next = SyncStatusOf(facts);
    if (next.kind == status_.kind && next.sentence == status_.sentence) return;
    status_ = next;
    short_word_ = ChipWord(facts, status_, /*compact=*/true);
    compact_ = ChipIsCompact(room_, WidthFor(status_.word));
    SetVisible(status_.kind != SyncStatusKind::kHidden);
    SetTooltipText(status_.sentence);
    GetViewAccessibility().SetName(status_.sentence.empty() ? u"Sync status" : status_.sentence);
    PreferredSizeChanged();
    SchedulePaint();
  }

  base::WeakPtr<BrowserWindowInterface> browser_;
  SyncStatus status_;
  std::u16string short_word_;  // status_.word in its short form (ChipWord), for when the header has no room
  int room_ = 0;
  bool compact_ = false;
  bool queued_ = false;
  base::CallbackListSubscription mac_subscription_, join_subscription_, account_subscription_, move_subscription_, plan_subscription_, follow_subscription_, hub_subscription_, presence_subscription_;
  base::WeakPtrFactory<SyncStatusButton> weak_{this};
};
BEGIN_METADATA(SyncStatusButton)
END_METADATA

class SidebarNavigationControls : public views::View {
  METADATA_HEADER(SidebarNavigationControls, views::View)
 public:
  explicit SidebarNavigationControls(BrowserWindowInterface* browser)
      : browser_(browser->GetWeakPtr()) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), kSpacing));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    auto button = views::CreateVectorImageButtonWithNativeTheme(
        base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> browser) {
          if (browser) chrome::ExecuteCommand(browser.get(), kToggleSidebarCommand);
        }, browser_), SidebarToggleIcon(on_right_), 16,
        kColorToolbarButtonIcon, kColorToolbarButtonIconInactive, kColorToolbarButtonIconHovered);
    button->SetTooltipText(u"Hide Sidebar");
    button->GetViewAccessibility().SetName(u"Hide Sidebar");
    button->SetPreferredSize(gfx::Size(kToggleWidth, 28));
    button_ = AddChildView(std::move(button));
    SetShortcutTooltip(button_, browser, u"Hide Sidebar", kToggleSidebarCommand);
    // The sync status, right of the toggle (not in a window without one: Incognito, Guest).
    chip_ = AddChildView(std::make_unique<SyncStatusButton>(browser));
  }
  // The header is as wide as the sidebar less the window buttons (VerticalTabStripTopContainer lays these controls out to the sidebar's edge).
  void OnBoundsChanged(const gfx::Rect&) override { FitChip(); }
  // The sidebar may have moved to the window's other side: every view is laid out then, also where the width stays the same (Windows, whose window buttons are not in the header).
  void Layout(PassKey) override {
    LayoutSuperclass<views::View>(this);
    if (on_right_ == SidebarIsOnRight()) return;
    on_right_ = SidebarIsOnRight();
    views::SetImageFromVectorIconWithColor(
        button_, SidebarToggleIcon(on_right_), 16,
        views::IconColors(kColorToolbarButtonIcon, kColorToolbarButtonIconInactive, kColorToolbarButtonIconHovered));
  }
 private:
  static constexpr int kSpacing = 2, kToggleWidth = 26;
  // The chip may use everything right of the toggle up to the sidebar's edge, and only when the full word does not fit there does it show the short one (ChipIsCompact in sync_status_policy.h). From this
  // view's own width and the toggle's, never from the chip's: its size follows its words, so it cannot say how much room there is.
  void FitChip() { chip_->SetRoom(std::max(0, width() - kToggleWidth - kSpacing)); }

  base::WeakPtr<BrowserWindowInterface> browser_;
  raw_ptr<views::ImageButton> button_ = nullptr;
  raw_ptr<SyncStatusButton> chip_ = nullptr;
  bool on_right_ = SidebarIsOnRight();
};
BEGIN_METADATA(SidebarNavigationControls)
END_METADATA

}  // namespace

// Chromium's "dock to the right" glyph draws its divider on the left.
const gfx::VectorIcon& SidebarToggleIcon(bool on_right) {
  return on_right ? kDockToLeftIcon : kDockToRightIcon;
}

gfx::ImageSkia BuildThemePreview(const ThemeSettings& settings, bool system_dark, int width,
                                 int height, float scale) {
  const ThemeTokens t = ResolveTheme(settings, system_dark);
  gfx::Canvas canvas(gfx::Size(width, height), scale, false);
  canvas.DrawColor(SK_ColorTRANSPARENT, SkBlendMode::kSrc);
  const gfx::RectF all(0, 0, width, height);
  canvas.Save();
  canvas.ClipPath(SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(all), 6, 6)), true);
  // Window base, then the sidebar (left third). A see-through frame is worked out over kWindowBackdrop, the fixed backdrop of the preview and of the theme
  // templates (not the card the preview sits on), and painted once: two fills would each blend the antialiased edge on their own.
  FillPrismRect(&canvas, all, SkColor(config::MixThemeColorParts(config::kWindowBackdrop, t.frame, t.frame >> 24, 255)));
  const gfx::RectF sidebar(0, 0, width * 0.34f, height);
  {
    gfx::ScopedCanvas clip(&canvas);
    canvas.ClipRect(sidebar);
    PaintSidebarBackdrop(&canvas, sidebar, t, settings.prism_mode, /*facet_cell=*/9);
  }
  // A selected tab pill in the sidebar.
  cc::PaintFlags pill;
  pill.setAntiAlias(true);
  pill.setColor(SkColor(t.tab_selected));
  canvas.DrawRoundRect(gfx::RectF(3, height * 0.42f, sidebar.width() - 6, 6), 2, pill);
  // The page card, with its bar above it.
  const float inset = t.content_inset ? 3.f : 0.f;
  const gfx::RectF card(sidebar.right(), inset, width - sidebar.right() - inset, height - 2 * inset);
  const float radius = t.content_radius ? 3 : 0;
  cc::PaintFlags paper;
  paper.setAntiAlias(true);
  paper.setColor(t.dark ? SkColorSetRGB(0x1C, 0x1D, 0x21) : SK_ColorWHITE);
  canvas.DrawRoundRect(card, radius, paper);
  {
    gfx::ScopedCanvas clip(&canvas);
    canvas.ClipRect(gfx::RectF(card.x(), card.y(), card.width(), std::max(5.f, height * 0.14f)));
    cc::PaintFlags bar;
    bar.setAntiAlias(true);
    bar.setColor(SkColor(t.page_bar));
    canvas.DrawRoundRect(card, radius, bar);
    // The address, centred.
    bar.setColor(SkColor(t.page_bar_dim));
    canvas.DrawRoundRect(gfx::RectF(card.CenterPoint().x() - card.width() * 0.16f,
                                    card.y() + std::max(5.f, height * 0.14f) / 2 - 1, card.width() * 0.32f, 2),
                         1, bar);
  }
  canvas.Restore();
  return gfx::ImageSkia::CreateFromBitmap(canvas.GetBitmap(), scale);
}

SkBitmap BuildThemeLook(const ThemeTokens& t) {
  constexpr int kSidebar = kThemeLookSidebar, kRow = 32, kBar = 40, kPageBar = 36;
  const ThemeSurfaces on = ThemeSurfacesOf(t);
  gfx::Canvas canvas(gfx::Size(kThemeLookWidth, kThemeLookHeight), 1.f, /*is_opaque=*/true);
  const gfx::FontList usual;
  const gfx::FontList font = usual.DeriveWithSizeDelta(13 - usual.GetFontSize());
  const auto write = [&canvas, &font](std::u16string_view words, PrismColor color, const gfx::Rect& place) {
    canvas.DrawStringRectWithFlags(words, font, SkColor(color), place, gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  };
  const auto plate = [&canvas](const gfx::RectF& place, float radius, PrismColor color) {
    cc::PaintFlags fill;
    fill.setAntiAlias(true);
    fill.setColor(SkColor(color));
    canvas.DrawRoundRect(place, radius, fill);
  };
  const auto outline = [&canvas](const gfx::RectF& place, float radius, PrismColor color) {
    cc::PaintFlags line;
    line.setAntiAlias(true);
    line.setStyle(cc::PaintFlags::kStroke_Style);
    line.setStrokeWidth(1.5f);
    line.setColor(SkColor(color));
    canvas.DrawRoundRect(place, radius, line);
  };

  // The window's frame, then the sidebar. Every flat surface is drawn opaque, as ThemeSurfacesOf works it out; what lies on the sidebar is drawn over it.
  FillPrismRect(&canvas, gfx::RectF(0, 0, kThemeLookWidth, kThemeLookHeight), SkColor(on.frame));
  const gfx::RectF sidebar(0, 0, kSidebar, kThemeLookHeight);
  {
    gfx::ScopedCanvas clip(&canvas);
    canvas.ClipRect(sidebar);
    PaintSidebarBackdrop(&canvas, sidebar, t, AppearanceMode::kSpectrum);
  }

  // The sidebar's rows: a plain one near the top, one under the pointer, the selected one, quiet words, and a plain one at the bottom.
  const auto row = [&](int y, std::u16string_view words, PrismColor color, PrismColor icon) {
    outline(gfx::RectF(22, y + 10, 12, 12), 3, icon);
    write(words, color, gfx::Rect(44, y, kSidebar - 60, kRow));
  };
  write(u"A Space", t.text, gfx::Rect(20, 84, kSidebar - 32, kRow));
  row(120, u"A tab", t.tab_text, t.icon);
  plate(gfx::RectF(10, 156, kSidebar - 20, kRow), 8, t.tab_hover);
  row(156, u"A tab under the pointer", t.tab_text, t.tab_text);
  plate(gfx::RectF(10, 192, kSidebar - 20, kRow), 8, t.tab_selected);
  row(192, u"The selected tab", t.tab_selected_text, t.tab_selected_text);
  canvas.FillRect(gfx::Rect(16, 238, kSidebar - 32, 1), SkColor(t.separator));
  write(u"Quiet words", t.text_dim, gfx::Rect(20, 246, kSidebar - 32, kRow));
  row(kThemeLookHeight - 80, u"The lowest tab", t.tab_text, t.icon);
  write(u"More quiet words", t.text_dim, gfx::Rect(20, kThemeLookHeight - 44, kSidebar - 32, kRow));

  // The page's card with its bar, which is where a normal window has the address.
  const int card_top = t.content_inset;
  const gfx::RectF card(kSidebar, card_top, kThemeLookWidth - kSidebar - t.content_inset, kThemeLookHeight - 2 * card_top);
  const float radius = static_cast<float>(t.content_radius);
  plate(card, radius, on.page);
  {
    gfx::ScopedCanvas clip(&canvas);
    canvas.ClipRect(gfx::RectF(card.x(), card.y(), card.width(), kPageBar));
    plate(card, radius, on.page_bar);
  }
  const int bar_x = kSidebar + 20;
  write(u"example.com", t.page_bar_text, gfx::Rect(bar_x, card_top, 110, kPageBar));
  write(u"A quiet note", t.page_bar_dim, gfx::Rect(bar_x + 120, card_top, 110, kPageBar));
  write(u"Dangerous", t.page_bar_danger, gfx::Rect(bar_x + 240, card_top, 90, kPageBar));
  plate(gfx::RectF(bar_x + 340, card_top + 4, 160, kPageBar - 8), 6, on.page_bar_hover);
  write(u"A hovered button", t.page_bar_text, gfx::Rect(bar_x + 352, card_top, 140, kPageBar));

  // The command bar over the page.
  const gfx::Rect panel(kSidebar + 100, 180, 520, 252);
  // Its panel as the bar itself paints it, line and outline too, on the opaque surface as every other one here.
  CommandBarLook bar_look = CommandBarLookFor(t, AppearanceMode::kSpectrum);
  bar_look.panel = on.panel;
  PaintCommandBarPanel(&canvas, gfx::RectF(panel), bar_look);
  const int panel_x = panel.x() + 24;
  write(u"What was typed", t.panel_text, gfx::Rect(panel_x, panel.y() + 12, 300, kBar));
  canvas.FillRect(gfx::Rect(panel.x() + 12, panel.y() + 58, panel.width() - 24, 1), SkColor(t.panel_line));
  plate(gfx::RectF(panel.x() + 12, panel.y() + 68, panel.width() - 24, kBar), 8, on.panel_selected);
  if (bar_look.selection_edge) canvas.FillRect(gfx::Rect(panel.x() + 12, panel.y() + 76, 2, kBar - 16), SkColor(t.accent));
  write(u"The selected answer", t.panel_selected_text, gfx::Rect(panel_x, panel.y() + 68, 300, kBar));
  write(u"Another answer", t.panel_text, gfx::Rect(panel_x, panel.y() + 114, 200, kBar));
  write(u"with quiet words beside it", t.panel_dim, gfx::Rect(panel_x + 200, panel.y() + 114, 260, kBar));
  plate(gfx::RectF(panel_x, panel.y() + 192, 110, kRow), 8, on.panel_button);
  write(u"A button", t.panel_text, gfx::Rect(panel_x + 22, panel.y() + 192, 84, kRow));
  plate(gfx::RectF(panel_x + 126, panel.y() + 192, 110, kRow), 8, on.accent);

  // A small window (a pop-up), the only kind with a toolbar.
  const gfx::Rect popup(kSidebar + 100, 456, 520, 112);
  plate(gfx::RectF(popup), 10, on.page);
  {
    gfx::ScopedCanvas clip(&canvas);
    canvas.ClipRect(gfx::RectF(popup.x(), popup.y(), popup.width(), kBar));
    plate(gfx::RectF(popup), 10, on.toolbar);
  }
  outline(gfx::RectF(popup), 10, t.separator);
  outline(gfx::RectF(popup.x() + 14, popup.y() + 13, 14, 14), 7, t.icon);
  write(u"A pop-up", t.text, gfx::Rect(popup.x() + 40, popup.y(), 80, kBar));
  plate(gfx::RectF(popup.x() + 130, popup.y() + 6, 376, kBar - 12), 8, on.omnibox);
  write(u"example.com/harbor", t.text, gfx::Rect(popup.x() + 142, popup.y() + 6, 352, kBar - 12));
  return canvas.GetBitmap();
}

void RepaintSidebarBackdrop(BrowserWindowInterface* browser) {
  auto* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (auto* wash = view ? view->GetViewByID(kSidebarFacetWashViewId) : nullptr) {
    if (auto* facet = views::AsViewClass<SidebarFacetWash>(wash)) facet->LookChanged();
    else wash->SchedulePaint();
  }
  // The Create a Space panel paints the same backdrop on its own layer.
  if (auto* panel = view ? view->GetViewByID(kCreateSpacePanelViewId) : nullptr) panel->SchedulePaint();
}
void BlendSidebarBackdrop(BrowserWindowInterface* browser, const ThemeTokens* toward, double fraction) {
  auto* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (auto* wash = view ? views::AsViewClass<SidebarFacetWash>(view->GetViewByID(kSidebarFacetWashViewId)) : nullptr)
    wash->SetBlend(toward, fraction);
}
std::unique_ptr<views::View> CreateSidebarFacetWash(BrowserWindowInterface* browser) {
  return std::make_unique<SidebarFacetWash>(browser);
}
namespace {
// The backdrop `view` is over: a child of the sidebar's region view, under everything else in it.
SidebarFacetWash* SidebarWashUnder(const views::View* view) {
  for (const views::View* up = view ? view->parent() : nullptr; up; up = up->parent()) {
    for (views::View* child : up->children()) {
      if (child->GetID() != kSidebarFacetWashViewId) continue;
      if (auto* wash = views::AsViewClass<SidebarFacetWash>(child)) return wash;
    }
  }
  return nullptr;
}
}  // namespace
std::optional<gfx::Point> SidebarWashOriginIn(const views::View* view) {
  const SidebarFacetWash* const wash = SidebarWashUnder(view);
  if (!wash) return std::nullopt;
  gfx::Point origin;
  views::View::ConvertPointToTarget(wash, view, &origin);
  return origin;
}
void PaintSidebarWashUnder(const views::View* view, gfx::Canvas* canvas) {
  SidebarFacetWash* const wash = SidebarWashUnder(view);
  if (!wash) return;
  // The region's own fill first: the wash is not opaque everywhere.
  views::View* const sidebar = wash->parent();
  if (const views::Background* fill = sidebar->background()) {
    gfx::Point region;
    views::View::ConvertPointToTarget(sidebar, view, &region);
    gfx::ScopedCanvas scoped(canvas);
    canvas->Translate(region.OffsetFromOrigin());
    fill->Paint(canvas, sidebar);
  }
  gfx::Point origin;
  views::View::ConvertPointToTarget(wash, view, &origin);
  wash->PaintLookAt(canvas, origin.OffsetFromOrigin());
}
base::CallbackListSubscription OnSidebarWashRepainted(base::RepeatingClosure repainted) {
  return SidebarFacetWash::WashRepaints().Add(std::move(repainted));
}
void RepaintSidebarWashCopies() {
  SidebarFacetWash::WashRepaints().Notify();
}

bool IsWindowDragPoint(views::View* container, const gfx::Point& point) {
  if (!container || !container->IsDrawn() || !container->HitTestPoint(point)) return false;
  // Layout-only classes; anything else under the pointer keeps the click.
  static constexpr std::string_view kPlain[] = {
      "View", "ContainerView", "ToolbarView", "TopContainerView", "MultiContentsView",
      "ContentsContainerView", "SidebarNavigationControls",
      "VerticalTabStripTopContainer", "VerticalTabStripRegionView", "BrowserView"};
  views::View* view = container->GetEventHandlerForPoint(point);
  for (; view && view != container; view = view->parent()) {
    if (!std::ranges::contains(kPlain, view->GetClassName())) return false;
  }
  return view == container;
}

bool IsInfoBarDragPoint(views::View* container, const gfx::Point& point) {
  if (!container || !container->IsDrawn() || !container->HitTestPoint(point)) return false;
  // Text, icons and layout, and the infobar itself (any InfoBarView
  // subclass, such as ConfirmInfoBarWithNormalLabel). Links, buttons and
  // anything else keep the click.
  static constexpr std::string_view kInert[] = {"View", "Label", "ImageView"};
  views::View* view = container->GetEventHandlerForPoint(point);
  for (; view && view != container; view = view->parent()) {
    if (!views::IsViewClass<InfoBarView>(view) &&
        !std::ranges::contains(kInert, view->GetClassName()))
      return false;
  }
  return view == container;
}

std::unique_ptr<views::View> CreateSidebarNavigationControls(BrowserWindowInterface* browser) {
  return std::make_unique<SidebarNavigationControls>(browser);
}

}  // namespace crescent
