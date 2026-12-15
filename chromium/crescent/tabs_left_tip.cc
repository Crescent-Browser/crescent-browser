// Copyright 2026 Crescent Authors. MIT License.
// The "try tabs on the left" bubble (crescent/tabs_left_tip.h).
#include "crescent/tabs_left_tip.h"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "cc/paint/paint_flags.h"
#include "cc/paint/paint_shader.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/tabs/common/tab_view.h"
#include "chrome/browser/ui/views/tabs/tab/tab_title.h"
#include "components/prefs/pref_service.h"
#include "crescent/prism_views.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/shortcut_tooltip_policy.h"
#include "crescent/sidebar_commands.h"
#include "crescent/tab_appearance.h"
#include "crescent/tabs_left_tip_policy.h"
#include "crescent/themes.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/class_property.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/color/color_provider_key.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/skia_conversions.h"
#include "ui/gfx/text_utils.h"
#include "ui/native_theme/native_theme.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/bubble/bubble_border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/bubble/bubble_frame_view.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/view.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "ui/views/window/dialog_delegate.h"

namespace crescent {
namespace {

constexpr char16_t kTitle[] = u"Running out of room up here?";
// The film is the bubble's width: 340 less its margins and edge.
constexpr int kContentWidth = 314;
constexpr int kFilmHeight = 164;
constexpr int kCornerRadius = 16;
// The strip settles (tabs sliding in, names fading) before it is read.
constexpr base::TimeDelta kSettle = base::Milliseconds(700);

// The bubble's colours, from the window's theme.
struct Colors {
  bool dark = true, contrast = false;
  SkColor panel = 0, edge = 0, text = 0, dim = 0, accent = 0, accent_ink = 0, button = 0, lit = 0;
  // The film: its ground, the crowded strip's tabs, the side panel and its rows,
  // the page and its text lines, and the keys.
  SkColor film = 0, film_tab = 0, side_top = 0, side_bottom = 0, row = 0, divider = 0;
  SkColor page = 0, page_line = 0, page_edge = 0, key = 0, key_edge = 0, key_shadow = 0;
};

Colors ReadColors(Profile* profile) {
  const ThemeTokens t = CurrentThemeTokens(profile);
  const auto* native = ui::NativeTheme::GetInstanceForNativeUi();
  const auto mix = [](SkColor base, SkColor over, float amount) {
    return color_utils::AlphaBlend(over, base, amount);
  };
  Colors c;
  c.dark = t.dark;
  c.contrast = native && native->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore;
  c.panel = SkColorSetA(SkColor(t.panel), 0xFF);
  c.text = SkColorSetA(SkColor(t.panel_text), 0xFF);
  c.dim = c.contrast ? c.text : SkColor(t.panel_dim);
  c.edge = c.contrast ? c.text : SkColor(t.panel_line);
  c.accent = SkColor(t.accent);
  c.accent_ink = SkColor(t.accent_ink);
  c.button = mix(c.panel, c.text, 0.10f);
  c.lit = mix(c.panel, c.accent, c.dark ? 0.26f : 0.16f);
  c.film = mix(c.panel, SK_ColorBLACK, c.dark ? 0.45f : 0.06f);
  c.film_tab = mix(c.film, c.text, c.contrast ? 0.30f : 0.13f);
  c.side_top = mix(c.film, c.accent, c.dark ? 0.20f : 0.16f);
  c.side_bottom = mix(c.film, c.accent, c.dark ? 0.06f : 0.05f);
  c.row = SkColorSetA(c.text, c.contrast ? 0x30 : 0x14);
  c.divider = SkColorSetA(c.text, c.contrast ? 0xFF : 0x50);
  c.page = SkColorSetRGB(0xFB, 0xFA, 0xF7);
  c.page_line = SkColorSetRGB(0xDC, 0xDA, 0xD3);
  c.page_edge = c.dark ? SK_ColorTRANSPARENT : SkColorSetA(SK_ColorBLACK, 0x22);
  c.key = mix(c.panel, c.text, c.dark ? 0.04f : 0.0f);
  c.key_edge = c.contrast ? c.text : mix(c.panel, c.text, 0.28f);
  c.key_shadow = SkColorSetA(SK_ColorBLACK, c.dark ? 0xB0 : 0x40);
  return c;
}

// The favicons of the film's made-up pages.
SkColor Favicon(int index) {
  constexpr std::array<SkColor, 8> kHues = {
      SkColorSetRGB(0xE4, 0x57, 0x2E), SkColorSetRGB(0x17, 0xBE, 0xBB), SkColorSetRGB(0xFF, 0xC9, 0x14),
      SkColorSetRGB(0x76, 0xB0, 0x41), SkColorSetRGB(0x83, 0x38, 0xEC), SkColorSetRGB(0xFF, 0x00, 0x6E),
      SkColorSetRGB(0x3A, 0x86, 0xFF), SkColorSetRGB(0xFB, 0x85, 0x00)};
  return kHues[(index * 3) % kHues.size()];
}

void Fill(gfx::Canvas* canvas, const gfx::RectF& rect, float radius, SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(color);
  canvas->DrawRoundRect(rect, radius, flags);
}

void Outline(gfx::Canvas* canvas, gfx::RectF rect, float radius, SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1);
  flags.setColor(color);
  rect.Inset(0.5f);
  canvas->DrawRoundRect(rect, radius, flags);
}

SkColor Faded(SkColor color, float amount) {
  return SkColorSetA(color, static_cast<U8CPU>(SkColorGetA(color) * std::clamp(amount, 0.f, 1.f) + 0.5f));
}

float Between(float from, float to, double at) {
  return from + (to - from) * static_cast<float>(at);
}

// The film, drawn live: it runs only while its bubble shows. With Reduce Motion
// it holds one frame (TabsLeftTipStillFrame).
class TipFilm : public views::View, public views::WidgetObserver {
  METADATA_HEADER(TipFilm, views::View)

 public:
  TipFilm(const Colors& colors, bool on_right, std::vector<std::u16string> pin_keys,
          std::vector<std::u16string> side_keys, base::RepeatingCallback<void(int)> on_step)
      : colors_(colors),
        on_right_(on_right),
        pin_keys_(std::move(pin_keys)),
        side_keys_(std::move(side_keys)),
        on_step_(std::move(on_step)),
        still_(gfx::Animation::PrefersReducedMotion()),
        frame_(still_ ? TabsLeftTipStillFrame() : TabsLeftTipFrameAt(0)) {
    SetPreferredSize(gfx::Size(kContentWidth, kFilmHeight));
    SetCanProcessEventsWithinSubtree(false);
    GetViewAccessibility().SetRole(ax::mojom::Role::kImage);
    GetViewAccessibility().SetName(TabsLeftTipFilmName(on_right_), ax::mojom::NameFrom::kAttribute);
  }
  ~TipFilm() override = default;

  // views::View:
  void AddedToWidget() override {
    widget_observation_.Reset();
    widget_observation_.Observe(GetWidget());
    Run(GetWidget()->IsVisible());
  }
  void RemovedFromWidget() override {
    widget_observation_.Reset();
    Run(false);
  }
  void OnPaint(gfx::Canvas* canvas) override;

  // views::WidgetObserver:
  void OnWidgetVisibilityChanged(views::Widget* widget, bool visible) override { Run(visible); }
  void OnWidgetDestroying(views::Widget* widget) override {
    widget_observation_.Reset();
    Run(false);
  }

  int step() const { return frame_.step; }

 private:
  void Run(bool visible) {
    if (still_ || !visible) return timer_.Stop();
    if (timer_.IsRunning()) return;
    started_ = base::TimeTicks::Now();
    timer_.Start(FROM_HERE, base::Milliseconds(33), base::BindRepeating(&TipFilm::Tick, base::Unretained(this)));
  }
  void Tick() {
    const int step = frame_.step;
    frame_ = TabsLeftTipFrameAt(TabsLeftTipMoment(base::TimeTicks::Now() - started_));
    SchedulePaint();
    if (frame_.step != step) on_step_.Run(frame_.step);
  }
  // A rectangle given for a panel on the left, mirrored where the panel is on
  // the right: the panel, the page beside it and the keys.
  gfx::RectF Placed(float x, float y, float w, float h) const {
    return gfx::RectF(TabsLeftTipPlace(x, w, width(), on_right_), y, w, h);
  }
  // `w` of `box`, `x` from where reading starts in it: what is written in the
  // page and the panel, and the strip's tabs, go the way the window reads.
  static gfx::RectF Within(const gfx::RectF& box, float x, float y, float w, float h) {
    return gfx::RectF(box.x() + TabsLeftTipPlace(x, w, box.width(), base::i18n::IsRTL()), box.y() + y, w, h);
  }
  void PaintPage(gfx::Canvas* canvas);
  void PaintStrip(gfx::Canvas* canvas);
  void PaintPanel(gfx::Canvas* canvas);
  void PaintKeys(gfx::Canvas* canvas, const std::vector<std::u16string>& keys, double shown, double press);

  const Colors colors_;
  const bool on_right_;
  const std::vector<std::u16string> pin_keys_, side_keys_;
  const base::RepeatingCallback<void(int)> on_step_;
  const bool still_;
  TabsLeftTipFrame frame_;
  base::TimeTicks started_;
  base::RepeatingTimer timer_;
  base::ScopedObservation<views::Widget, views::WidgetObserver> widget_observation_{this};
};

void TipFilm::PaintPage(gfx::Canvas* canvas) {
  const float left = Between(6, 132, frame_.panel);
  const float top = Between(24, 6, frame_.page_up);
  const float page_width = width() - 6 - left;
  const gfx::RectF page = Placed(left, top, page_width, height() - 6 - top);
  Fill(canvas, page, 7, colors_.page);
  if (SkColorGetA(colors_.page_edge)) Outline(canvas, page, 7, colors_.page_edge);
  constexpr std::array<float, 4> kLines = {0.46f, 1, 1, 0.70f};
  float y = 10;
  for (float share : kLines) {
    Fill(canvas, Within(page, 12, y, std::max(0.f, (page_width - 24) * share), 6), 3, colors_.page_line);
    y += 16;
  }
}

void TipFilm::PaintStrip(gfx::Canvas* canvas) {
  if (frame_.top <= 0) return;
  constexpr int kTabs = 14;
  const float dy = static_cast<float>(frame_.top - 1) * 24;
  const float tab = (width() - 12.f - (kTabs - 1) * 2) / kTabs;
  const gfx::RectF strip(0, 0, width(), height());
  for (int i = 0; i < kTabs; ++i) {
    const float x = 6 + i * (tab + 2);
    Fill(canvas, Within(strip, x, 5 + dy, tab, 14), 5, Faded(colors_.film_tab, frame_.top));
    Fill(canvas, Within(strip, x + (tab - 7) / 2, 8.5f + dy, 7, 7), 2, Faded(Favicon(i), frame_.top));
  }
}

void TipFilm::PaintPanel(gfx::Canvas* canvas) {
  if (frame_.panel <= 0) return;
  const float dx = static_cast<float>(frame_.panel - 1) * 130;
  const gfx::RectF panel = Placed(dx, 0, 126, height());
  {
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    const SkPoint points[2] = {SkPoint::Make(panel.x(), 0), SkPoint::Make(panel.right(), panel.bottom())};
    const SkColor4f colors[2] = {SkColor4f::FromColor(colors_.side_top), SkColor4f::FromColor(colors_.side_bottom)};
    const SkScalar positions[2] = {0, 1};
    flags.setShader(cc::PaintShader::MakeLinearGradient(points, colors, positions, 2, SkTileMode::kClamp));
    canvas->DrawRect(panel, flags);
  }
  static constexpr std::array<const char16_t*, 5> kNames = {u"Reading list", u"Weekend trip plan", u"Garden notes",
                                                            u"Recipe: lemon tart", u"City weather"};
  const float pinned = static_cast<float>(frame_.pinned);
  const std::array<float, 5> tops = {12, Between(49, 72, pinned), Between(72, 35, pinned), 95, 118};
  const gfx::FontList base;
  const gfx::FontList font = base.DeriveWithSizeDelta(10 - base.GetFontSize())
                                 .DeriveWithWeight(gfx::Font::Weight::MEDIUM);
  const bool rtl = base::i18n::IsRTL();
  Fill(canvas, Placed(dx + 10, Between(40, 63, pinned), 106, 1), 0, colors_.divider);
  for (size_t i = 0; i < kNames.size(); ++i) {
    const gfx::RectF row = Placed(dx + 7, tops[i], 112, 20);
    // The row on the move is drawn over the one it passes.
    if (i == 2) Fill(canvas, row, 6, colors_.side_bottom);
    Fill(canvas, row, 6, colors_.row);
    if (colors_.contrast) Outline(canvas, row, 6, colors_.edge);
    Fill(canvas, Within(row, 6, 5, 10, 10), 3, Favicon(static_cast<int>(i)));
    // A long name may run into the row's end padding, as it is never cut.
    const gfx::RectF words = Within(row, 22, 0, 96, 20);
    canvas->DrawStringRectWithFlags(kNames[i], font, colors_.text, gfx::ToEnclosingRect(words),
                                    (rtl ? gfx::Canvas::TEXT_ALIGN_RIGHT : gfx::Canvas::TEXT_ALIGN_LEFT) |
                                        gfx::Canvas::NO_SUBPIXEL_RENDERING);
  }
}

void TipFilm::PaintKeys(gfx::Canvas* canvas, const std::vector<std::u16string>& keys, double shown, double press) {
  if (keys.empty() || shown <= 0) return;
  const gfx::FontList base;
  const gfx::FontList font = base.DeriveWithSizeDelta(12 - base.GetFontSize())
                                 .DeriveWithWeight(gfx::Font::Weight::SEMIBOLD);
  std::vector<float> widths;
  float total = 0;
  for (const std::u16string& key : keys) {
    widths.push_back(std::max(24, gfx::GetStringWidth(key, font) + 12));
    total += widths.back() + (total > 0 ? 4 : 0);
  }
  canvas->Save();
  // Pressed, the keys sink onto their shadow and shrink a little.
  const gfx::RectF all = Placed(width() - 12 - total, height() - 14 - 24, total, 24);
  const float scale = 1 - 0.06f * static_cast<float>(press);
  const float drop = static_cast<float>((1 - shown) * 4 + press * 3);
  canvas->sk_canvas()->translate(all.CenterPoint().x(), all.CenterPoint().y() + drop);
  canvas->sk_canvas()->scale(scale, scale);
  canvas->sk_canvas()->translate(-all.CenterPoint().x(), -all.CenterPoint().y());
  float x = all.x();
  for (size_t i = 0; i < keys.size(); ++i) {
    const gfx::RectF cap(x, all.y(), widths[i], 24);
    gfx::RectF shadow = cap;
    shadow.Offset(0, 3 - static_cast<float>(press) * 2);
    Fill(canvas, shadow, 6, Faded(colors_.key_shadow, shown));
    Fill(canvas, cap, 6, Faded(colors_.key, shown));
    Outline(canvas, cap, 6, Faded(colors_.key_edge, shown));
    canvas->DrawStringRectWithFlags(keys[i], font, Faded(colors_.text, shown), gfx::ToEnclosingRect(cap),
                                    gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    x += widths[i] + 4;
  }
  canvas->Restore();
}

void TipFilm::OnPaint(gfx::Canvas* canvas) {
  const gfx::RectF all(GetLocalBounds());
  canvas->Save();
  canvas->ClipPath(SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(all), 11, 11)), true);
  canvas->DrawColor(colors_.film);
  PaintPage(canvas);
  PaintStrip(canvas);
  PaintPanel(canvas);
  PaintKeys(canvas, pin_keys_, frame_.pin_keys, frame_.pin_press);
  PaintKeys(canvas, side_keys_, frame_.side_keys, frame_.side_press);
  canvas->Restore();
  if (colors_.contrast) Outline(canvas, all, 11, colors_.edge);
}

BEGIN_METADATA(TipFilm)
END_METADATA

// The bubble's mark: a small window with its panel on the sidebar's side.
class TipBadge : public views::View {
  METADATA_HEADER(TipBadge, views::View)

 public:
  explicit TipBadge(bool on_right) : on_right_(on_right) {
    SetPreferredSize(gfx::Size(28, 30));
    GetViewAccessibility().SetIsIgnored(true);
  }
  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::RectF circle(0, 2, 28, 28);
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    const SkPoint points[2] = {SkPoint::Make(0, 2), SkPoint::Make(28, 30)};
    const SkColor4f colors[2] = {SkColor4f::FromColor(SkColorSetRGB(0x6C, 0x5B, 0xFF)),
                                 SkColor4f::FromColor(SkColorSetRGB(0xFF, 0x6C, 0xCB))};
    const SkScalar positions[2] = {0, 1};
    flags.setShader(cc::PaintShader::MakeLinearGradient(points, colors, positions, 2, SkTileMode::kClamp));
    canvas->DrawRoundRect(circle, 14, flags);
    const gfx::RectF window(6, 9, 16, 14);
    Outline(canvas, window, 3, SK_ColorWHITE);
    Outline(canvas, gfx::RectF(6.8f, 9.8f, 14.4f, 12.4f), 2.5f, SK_ColorWHITE);
    Fill(canvas, gfx::RectF(TabsLeftTipPlace(7.5f, 4, 28, on_right_), 10.5f, 4, 11), 1,
         SkColorSetA(SK_ColorWHITE, 0xE6));
  }

 private:
  const bool on_right_;
};
BEGIN_METADATA(TipBadge)
END_METADATA

// One line under the film: its number, its words and its keys, lit while the
// film shows it.
class TipStep : public views::BoxLayoutView {
  METADATA_HEADER(TipStep, views::BoxLayoutView)

 public:
  TipStep(const Colors& colors, int number, const std::u16string& words, std::unique_ptr<views::View> keys)
      : colors_(colors) {
    SetOrientation(views::BoxLayout::Orientation::kHorizontal);
    SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    SetBetweenChildSpacing(8);
    SetInsideBorderInsets(gfx::Insets::VH(4, 6));
    SetMinimumCrossAxisSize(28);
    number_ = AddChildView(std::make_unique<views::Label>(base::NumberToString16(number)));
    number_->SetPreferredSize(gfx::Size(17, 17));
    number_->SetFontList(number_->font_list()
                             .DeriveWithSizeDelta(10 - number_->font_list().GetFontSize())
                             .DeriveWithWeight(gfx::Font::Weight::BOLD));
    number_->SetAutoColorReadabilityEnabled(false);
    number_->SetSubpixelRenderingEnabled(false);
    number_->GetViewAccessibility().SetIsIgnored(true);
    words_ = AddChildView(std::make_unique<views::Label>(words));
    words_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    words_->SetMultiLine(true);
    words_->SetAutoColorReadabilityEnabled(false);
    words_->SetSubpixelRenderingEnabled(false);
    SetFlexForView(words_, 1);
    if (keys) AddChildView(std::move(keys));
    SetLit(false);
  }
  void SetLit(bool lit) {
    SetBackground(lit ? views::CreateRoundedRectBackground(colors_.lit, 8) : nullptr);
    SetBorder(lit && colors_.contrast ? views::CreateRoundedRectBorder(1, 8, colors_.text) : nullptr);
    // The border's pixel comes out of the row's insets, so nothing moves.
    SetInsideBorderInsets(lit && colors_.contrast ? gfx::Insets::VH(3, 5) : gfx::Insets::VH(4, 6));
    words_->SetEnabledColor(lit ? colors_.text : colors_.dim);
    words_->SetBackgroundColor(lit ? colors_.lit : colors_.panel);
    number_->SetEnabledColor(lit ? colors_.text : colors_.dim);
    number_->SetBackgroundColor(colors_.button);
    number_->SetBackground(views::CreateRoundedRectBackground(colors_.button, 9));
  }

 private:
  const Colors colors_;
  raw_ptr<views::Label> number_;
  raw_ptr<views::Label> words_;
};
BEGIN_METADATA(TipStep)
END_METADATA

// The bubble's "×", in the corner.
class TipClose : public views::LabelButton {
  METADATA_HEADER(TipClose, views::LabelButton)

 public:
  TipClose(PressedCallback pressed, SkColor ink) : views::LabelButton(std::move(pressed), u"×") {
    SetPreferredSize(gfx::Size(24, 24));
    SetHorizontalAlignment(gfx::ALIGN_CENTER);
    label()->SetFontList(label()->font_list().DeriveWithSizeDelta(4));
    SetEnabledTextColors(ink);
    GetViewAccessibility().SetName(u"Close", ax::mojom::NameFrom::kAttribute);
    SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
    views::InstallRoundRectHighlightPathGenerator(this, gfx::Insets(), 12);
  }
};
BEGIN_METADATA(TipClose)
END_METADATA

class TipDelegate : public views::BubbleDialogDelegate {
 public:
  // A shadow the frame draws itself, which a pointer on its edge needs.
  explicit TipDelegate(views::View* strip)
      : views::BubbleDialogDelegate(strip, views::BubbleBorder::TOP_RIGHT, views::BubbleBorder::STANDARD_SHADOW) {}
  // The last tab, in the strip's coordinates: the bubble points at it.
  void SetLastTab(const gfx::Rect& tab) {
    if (tab == last_) return;
    last_ = tab;
    OnAnchorBoundsChanged();
  }
  gfx::Rect GetAnchorRect() const override {
    gfx::Rect rect = views::BubbleDialogDelegate::GetAnchorRect();
    const views::View* strip = GetAnchorView();
    if (!strip || last_.IsEmpty()) return rect;
    gfx::Rect tab = last_;
    views::View::ConvertRectToScreen(strip, &tab);
    return gfx::Rect(tab.x(), rect.y(), tab.width(), rect.height());
  }
  using views::BubbleDialogDelegate::GetBubbleFrameView;

 private:
  gfx::Rect last_;
};

// The Today tabs the strip shows.
void AppendTodayTabs(views::View* view, std::vector<TabView*>& tabs) {
  for (views::View* child : view->children()) {
    if (!child->GetVisible()) continue;
    if (auto* tab = views::AsViewClass<TabView>(child)) {
      if (!tab->pinned() && !tab->IsClosing() && tab->width() > 0) tabs.push_back(tab);
      continue;
    }
    AppendTodayTabs(child, tabs);
  }
}

bool ShowsNoName(const TabView& tab) {
  for (const views::View* child : tab.children())
    if (const auto* title = views::AsViewClass<TabTitle>(child))
      return TabShowsNoName(title->GetVisible(), title->width());
  return true;
}

// The last of `tabs` along the strip, in the strip's coordinates.
gfx::Rect LastTab(views::View* strip, const std::vector<TabView*>& tabs) {
  gfx::Rect last;
  for (const TabView* tab : tabs) {
    gfx::Rect bounds = views::View::ConvertRectToTarget(tab, strip, tab->GetLocalBounds());
    if (last.IsEmpty() || (base::i18n::IsRTL() ? bounds.x() < last.x() : bounds.right() > last.right()))
      last = bounds;
  }
  return last;
}

// Whether a menu, a dialog or a bubble of the window is up. Tooltips and other
// bubbles that take no events don't count.
bool PopupOpen(views::Widget* window) {
  if (views::MenuController::GetActiveInstance()) return true;
  for (views::Widget* owned : views::Widget::GetAllOwnedWidgets(window->GetNativeView())) {
    if (owned == window || !owned->IsVisible() || !owned->widget_delegate()) continue;
    views::DialogDelegate* dialog = owned->widget_delegate()->AsDialogDelegate();
    if (!dialog) continue;
    const auto* bubble = dialog->AsBubbleDialogDelegate();
    if (bubble && !bubble->accept_events()) continue;
    return true;
  }
  return false;
}

// The bubble of one window's strip, owned by the strip.
class TabsLeftTip : public ui::AcceleratorTarget {
 public:
  explicit TabsLeftTip(views::View* strip) : strip_(strip) {}
  ~TabsLeftTip() override {
    weak_.InvalidateWeakPtrs();
    Forget();
    // The bubble goes with the strip, at once.
    widget_.reset();
    delegate_.reset();
  }

  void Laid() {
    if (widget_) {
      std::vector<TabView*> tabs;
      AppendTodayTabs(strip_, tabs);
      delegate_->SetLastTab(LastTab(strip_, tabs));
      return;
    }
    PrefService* state = g_browser_process ? g_browser_process->local_state() : nullptr;
    if (!state || state->GetBoolean(kTabsLeftTipShownPref)) return;
    settle_.Start(FROM_HERE, kSettle, base::BindOnce(&TabsLeftTip::Consider, base::Unretained(this)));
  }

  // ui::AcceleratorTarget: Esc, when the page and the window's own fields have
  // let it pass.
  bool AcceleratorPressed(const ui::Accelerator& accelerator) override {
    Close(views::Widget::ClosedReason::kEscKeyPressed);
    return true;
  }
  bool CanHandleAccelerators() const override { return widget_ && widget_->IsVisible(); }

 private:
  BrowserWindowInterface* Window() const {
    views::Widget* widget = strip_->GetWidget();
    views::Widget* window = widget ? widget->GetPrimaryWindowWidget() : nullptr;
    BrowserView* view = window ? BrowserView::GetBrowserViewForNativeWindow(window->GetNativeWindow()) : nullptr;
    return view ? view->browser() : nullptr;
  }

  void Consider() {
    PrefService* state = g_browser_process ? g_browser_process->local_state() : nullptr;
    BrowserWindowInterface* browser = Window();
    if (!state || !browser || widget_ || !strip_->IsDrawn()) return;
    views::Widget* window = strip_->GetWidget()->GetPrimaryWindowWidget();
    std::vector<TabView*> tabs;
    AppendTodayTabs(strip_, tabs);
    const auto* orientation = tabs::VerticalTabStripStateController::From(browser);
    const TabsLeftTipWindow facts{
        .shown_before = state->GetBoolean(kTabsLeftTipShownPref),
        .normal = browser->GetType() == BrowserWindowInterface::TYPE_NORMAL,
        .off_the_record = browser->GetProfile()->IsOffTheRecord(),
        .tabs_on_top = !orientation || !orientation->ShouldDisplayVerticalTabs(),
        .in_front = window->IsVisible() && !window->IsMinimized() && window->ShouldPaintAsActive(),
        .popup_open = PopupOpen(window),
        .today_tabs = static_cast<int>(tabs.size()),
        .nameless = static_cast<int>(std::ranges::count_if(tabs, [](TabView* tab) { return ShowsNoName(*tab); }))};
    if (TabsLeftTipDue(facts)) Show(browser, LastTab(strip_, tabs));
  }

  void Show(BrowserWindowInterface* browser, const gfx::Rect& last) {
    // Remembered as it shows: quitting with it open doesn't bring it back.
    g_browser_process->local_state()->SetBoolean(kTabsLeftTipShownPref, true);
    const Colors colors = ReadColors(browser->GetProfile());
    delegate_ = std::make_unique<TipDelegate>(strip_);
    delegate_->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
    delegate_->SetShowCloseButton(false);
    delegate_->SetShowTitle(false);
    on_right_ = TabsLeftTipOnRight(
        SidebarOnRight(browser->GetProfile()->GetPrefs()->GetInteger(kSidebarSidePref)), base::i18n::IsRTL());
    delegate_->SetAccessibleTitle(std::u16string(kTitle) + u" " + TabsLeftTipSubtitle(on_right_));
    delegate_->set_close_on_deactivate(false);
    delegate_->set_highlight_button_when_shown(false);
    delegate_->set_margins(gfx::Insets(12));
    delegate_->set_corner_radius(kCornerRadius);
    delegate_->SetBackgroundColor(colors.panel);
    delegate_->SetLastTab(last);
    views::View* dismiss = nullptr;
    delegate_->SetContentsView(Contents(browser, colors, &dismiss));
    delegate_->SetInitiallyFocusedView(dismiss);
    widget_ = views::BubbleDialogDelegate::CreateBubble(
        delegate_.get(), base::BindOnce(&TabsLeftTip::OnClosed, weak_.GetWeakPtr()));
    if (!widget_) return Drop();
    widget_->SetColorModeOverride(colors.dark ? ui::ColorProviderKey::ColorMode::kDark
                                              : ui::ColorProviderKey::ColorMode::kLight);
    // The frame hides the pointer by default.
    delegate_->GetBubbleFrameView()->SetDisplayVisibleArrow(true);
    delegate_->SizeToContents();
    // Shown without the keyboard, which stays where it was.
    widget_->ShowInactive();
    // Said once to a screen reader, which the window's focus doesn't move for.
    delegate_->GetContentsView()->GetViewAccessibility().AnnounceText(std::u16string(kTitle) + u" " +
                                                                      TabsLeftTipSubtitle(on_right_));
    window_ = browser->GetWeakPtr();
    if (auto* orientation = tabs::VerticalTabStripStateController::From(browser)) {
      mode_ = orientation->RegisterOnModeChanged(base::BindRepeating(
          [](base::WeakPtr<TabsLeftTip> tip, tabs::VerticalTabStripStateController* controller) {
            if (tip && controller->ShouldDisplayVerticalTabs()) tip->Close(views::Widget::ClosedReason::kUnspecified);
          },
          weak_.GetWeakPtr()));
    }
    if (views::Widget* window = strip_->GetWidget()->GetPrimaryWindowWidget();
        window && window->GetFocusManager()) {
      focus_widget_ = window->GetWeakPtr();
      window->GetFocusManager()->RegisterAccelerator(ui::Accelerator(ui::VKEY_ESCAPE, ui::EF_NONE),
                                                     ui::AcceleratorManager::kNormalPriority, this);
    }
  }

  std::unique_ptr<views::View> Contents(BrowserWindowInterface* browser, const Colors& colors,
                                        views::View** dismiss_out) {
    auto contents = std::make_unique<views::BoxLayoutView>();
    contents->SetOrientation(views::BoxLayout::Orientation::kVertical);
    contents->SetBetweenChildSpacing(10);

    auto* head = contents->AddChildView(std::make_unique<views::BoxLayoutView>());
    head->SetBetweenChildSpacing(9);
    head->SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kStart);
    head->AddChildView(std::make_unique<TipBadge>(on_right_));
    auto* words = head->AddChildView(std::make_unique<views::BoxLayoutView>());
    words->SetOrientation(views::BoxLayout::Orientation::kVertical);
    head->SetFlexForView(words, 1);
    const auto line = [&](const char16_t* text, int size, gfx::Font::Weight weight, SkColor ink) {
      auto* label = words->AddChildView(std::make_unique<views::Label>(text));
      label->SetFontList(
          label->font_list().DeriveWithSizeDelta(size - label->font_list().GetFontSize()).DeriveWithWeight(weight));
      label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      label->SetMultiLine(true);
      label->SetMaximumWidth(kContentWidth - 28 - 24 - 18);
      label->SetAutoColorReadabilityEnabled(false);
      label->SetSubpixelRenderingEnabled(false);
      label->SetEnabledColor(ink);
      label->SetBackgroundColor(colors.panel);
    };
    line(kTitle, 14, gfx::Font::Weight::SEMIBOLD, colors.text);
    line(TabsLeftTipSubtitle(on_right_), 13, gfx::Font::Weight::NORMAL, colors.contrast ? colors.text : colors.dim);
    head->AddChildView(std::make_unique<TipClose>(
        base::BindRepeating(&TabsLeftTip::Close, weak_.GetWeakPtr(),
                            views::Widget::ClosedReason::kCloseButtonClicked),
        colors.dim));

    const auto pin = CurrentShortcut(browser, IDC_WINDOW_PIN_TAB);
    const auto side = CurrentShortcut(browser, kToggleSidebarCommand);
    const auto keys = [](const std::optional<ui::Accelerator>& shortcut) {
      return shortcut ? ShortcutKeycaps(*shortcut, ThisShortcutPlatform()) : std::vector<std::u16string>();
    };
    film_ = contents->AddChildView(std::make_unique<TipFilm>(
        colors, on_right_, keys(pin), keys(side), base::BindRepeating(&TabsLeftTip::Light, weak_.GetWeakPtr())));

    auto* steps = contents->AddChildView(std::make_unique<views::BoxLayoutView>());
    steps->SetOrientation(views::BoxLayout::Orientation::kVertical);
    steps->SetBetweenChildSpacing(3);
    steps_[0] = steps->AddChildView(std::make_unique<TipStep>(colors, 1, u"See each tab’s full name", nullptr));
    steps_[1] = steps->AddChildView(
        std::make_unique<TipStep>(colors, 2, u"Pin the tabs you want to keep", CreateShortcutKeycaps(pin)));
    steps_[2] = steps->AddChildView(
        std::make_unique<TipStep>(colors, 3, u"Show or hide the sidebar", CreateShortcutKeycaps(side)));
    Light(film_->step());

    auto* buttons = contents->AddChildView(std::make_unique<views::BoxLayoutView>());
    buttons->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(2, 0, 0, 0)));
    const auto button = [&](const char16_t* name, views::Button::PressedCallback pressed, SkColor fill,
                            SkColor ink) {
      auto* made = buttons->AddChildView(std::make_unique<views::MdTextButton>(std::move(pressed), name));
      made->SetBgColorOverride(fill);
      made->SetEnabledTextColors(ink);
      made->SetStrokeColorOverride(colors.contrast ? colors.text : fill);
      made->SetCornerRadius(9);
      made->SetMinSize(gfx::Size(96, 30));
      made->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
      return made;
    };
    auto* dismiss = button(u"Dismiss",
                           base::BindRepeating(&TabsLeftTip::Close, weak_.GetWeakPtr(),
                                               views::Widget::ClosedReason::kCancelButtonClicked),
                           colors.button, colors.text);
    auto* gap = buttons->AddChildView(std::make_unique<views::View>());
    buttons->SetFlexForView(gap, 1);
    button(u"Sure", base::BindRepeating(&TabsLeftTip::MoveTabsLeft, weak_.GetWeakPtr()), colors.accent,
           colors.accent_ink);
    contents->SetMinimumCrossAxisSize(kContentWidth);
    *dismiss_out = dismiss;
    return contents;
  }

  void Light(int step) {
    for (int i = 0; i < 3; ++i)
      if (steps_[i]) steps_[i]->SetLit(i == step);
  }

  void MoveTabsLeft() {
    BrowserWindowInterface* browser = window_.get();
    auto* orientation = browser ? tabs::VerticalTabStripStateController::From(browser) : nullptr;
    // Closed first: the strip it points at goes away.
    Close(views::Widget::ClosedReason::kAcceptButtonClicked);
    if (orientation) orientation->SetVerticalTabsEnabled(true);
  }

  void Close(views::Widget::ClosedReason reason) {
    if (widget_) widget_->CloseWithReason(reason);
  }
  void OnClosed(views::Widget::ClosedReason reason) { Drop(); }

  void Forget() {
    mode_ = base::CallbackListSubscription();
    if (focus_widget_ && focus_widget_->GetFocusManager())
      focus_widget_->GetFocusManager()->UnregisterAccelerators(this);
    focus_widget_.reset();
    film_ = nullptr;
    steps_ = {};
  }
  // Lets go of the bubble: the widget goes before what it shows through, on a
  // later task, as this may run inside one of its buttons' presses.
  void Drop() {
    Forget();
    if (!widget_) {
      delegate_.reset();
      return;
    }
    widget_->Hide();
    auto runner = base::SingleThreadTaskRunner::GetCurrentDefault();
    runner->DeleteSoon(FROM_HERE, std::move(widget_));
    runner->DeleteSoon(FROM_HERE, std::move(delegate_));
  }

  const raw_ptr<views::View> strip_;
  bool on_right_ = false;  // The side the sidebar comes to, as the bubble shows.
  base::OneShotTimer settle_;
  base::WeakPtr<BrowserWindowInterface> window_;
  base::WeakPtr<views::Widget> focus_widget_;
  base::CallbackListSubscription mode_;
  std::unique_ptr<TipDelegate> delegate_;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<TipFilm> film_ = nullptr;
  std::array<raw_ptr<TipStep>, 3> steps_ = {};
  base::WeakPtrFactory<TabsLeftTip> weak_{this};
};

}  // namespace
}  // namespace crescent

DEFINE_UI_CLASS_PROPERTY_TYPE(crescent::TabsLeftTip*)

namespace crescent {
namespace {
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(TabsLeftTip, kTabsLeftTipKey)
}  // namespace

void ConsiderTabsLeftTip(views::View* strip) {
  if (!strip) return;
  TabsLeftTip* tip = strip->GetProperty(kTabsLeftTipKey);
  if (!tip) {
    PrefService* state = g_browser_process ? g_browser_process->local_state() : nullptr;
    if (!state || state->GetBoolean(kTabsLeftTipShownPref)) return;
    tip = strip->SetProperty(kTabsLeftTipKey, std::make_unique<TabsLeftTip>(strip));
  }
  tip->Laid();
}

}  // namespace crescent
