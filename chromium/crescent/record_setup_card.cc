// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/record_setup_card.h"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/barrier_callback.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/threading/sequence_bound.h"
#include "base/timer/timer.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/viz/common/frame_sinks/copy_output_result.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "crescent/page_capture.h"
#include "crescent/page_recorder.h"
#include "crescent/record_page_prefs.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkCanvas.h"
#include "third_party/skia/include/core/SkImage.h"
#include "third_party/skia/include/core/SkSamplingOptions.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/compositor/compositor.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect_conversions.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/size_conversions.h"
#include "ui/gfx/geometry/skia_conversions.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/button/checkbox.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"

namespace crescent {

RecordSetup::RecordSetup() = default;
RecordSetup::RecordSetup(RecordSetup&&) = default;
RecordSetup& RecordSetup::operator=(RecordSetup&&) = default;
RecordSetup::~RecordSetup() = default;

namespace {

// The preview has the shape of a video with a background: 16 by 9.
constexpr gfx::Size kPreview(536, 302);
constexpr gfx::Size kTile(57, 36);
constexpr int kGap = 9;
constexpr int kLabels = 84;
constexpr float kRadius = 7;
// How often the page is pictured again, so that the preview is of the page as it is.
constexpr base::TimeDelta kAgain = base::Seconds(1);
constexpr base::TimeDelta kPictureLongest = base::Seconds(2);
// More than the preview shows, also on a fine screen.
constexpr int kPageWidest = 1400;

struct Background {
  const char* name;
  const char16_t* title;
};
constexpr auto kBackgrounds = std::to_array<Background>({{"none", u"None"}, {"dawn", u"Dawn"}, {"dusk", u"Dusk"}, {"night", u"Night"}, {"paper", u"Paper"}, {"desktop", u"Your Desktop Picture"}, {"picture", u"Your Own Picture"}});
constexpr auto kMargins = std::to_array<Background>({{"narrow", u"Narrow"}, {"medium", u"Medium"}, {"wide", u"Wide"}});

PrefService* Choices() { return g_browser_process ? g_browser_process->local_state() : nullptr; }

// One choice of a row: a picture or a word, with a ring around the one that is chosen. The arrow keys go along the row.
class Choice : public views::Button {
  METADATA_HEADER(Choice, views::Button)

 public:
  Choice(PressedCallback pressed, const std::u16string& name, const std::u16string& word, bool is_radio) : views::Button(std::move(pressed)), word_(word) {
    SetFocusBehavior(FocusBehavior::ALWAYS);
    views::InstallRoundRectHighlightPathGenerator(this, gfx::Insets(), kRadius);
    GetViewAccessibility().SetRole(is_radio ? ax::mojom::Role::kRadioButton : ax::mojom::Role::kButton);
    Rename(name);
    SetPreferredSize(kTile);
  }

  void Rename(const std::u16string& name) {
    GetViewAccessibility().SetName(name);
    SetTooltipText(name);
  }
  void SetChosen(bool chosen) {
    chosen_ = chosen;
    UpdateAccessibleCheckedState();
    SchedulePaint();
  }
  void SetPicture(SkBitmap picture, float scale) {
    picture_ = picture.drawsNothing() ? gfx::ImageSkia() : gfx::ImageSkia::CreateFromBitmap(std::move(picture), scale);
    SchedulePaint();
  }

  // views::Button:
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    const int step = event.key_code() == ui::VKEY_RIGHT ? 1 : event.key_code() == ui::VKEY_LEFT ? -1 : 0;
    if (!step) return views::Button::OnKeyPressed(event);
    const auto& row = parent()->children();
    for (int at = static_cast<int>(*parent()->GetIndexOf(this)) + step; at >= 0 && at < static_cast<int>(row.size()); at += step) {
      views::View* const next = row[static_cast<size_t>(at)];
      if (!views::IsViewClass<Choice>(next) || !next->IsFocusable()) continue;
      next->RequestFocus();
      break;
    }
    return true;
  }
  void PaintButtonContents(gfx::Canvas* canvas) override {
    const ui::ColorProvider* const colours = GetColorProvider();
    if (!colours) return;
    const bool off = GetState() == STATE_DISABLED;
    const SkColor ink = colours->GetColor(off ? ui::kColorLabelForegroundDisabled : ui::kColorLabelForeground);
    gfx::RectF box(GetLocalBounds());
    box.Inset(3);
    SkPath shape = SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(box), kRadius - 2, kRadius - 2));
    canvas->Save();
    canvas->ClipPath(shape, true);
    if (!picture_.isNull()) {
      canvas->DrawImageInt(picture_, 0, 0, picture_.width(), picture_.height(), static_cast<int>(box.x()), static_cast<int>(box.y()), static_cast<int>(box.width()), static_cast<int>(box.height()), true);
    } else {
      canvas->DrawColor(SkColorSetA(ink, GetState() == STATE_HOVERED || GetState() == STATE_PRESSED ? 44 : 24));
      if (!word_.empty()) canvas->DrawStringRectWithFlags(word_, gfx::FontList().DeriveWithSizeDelta(word_.size() == 1 ? 4 : 0), ink, GetLocalBounds(), gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    }
    canvas->Restore();
    if (!chosen_ || off) return;
    cc::PaintFlags ring;
    ring.setAntiAlias(true);
    ring.setStyle(cc::PaintFlags::kStroke_Style);
    ring.setStrokeWidth(2);
    ring.setColor(colours->GetColor(ui::kColorSysPrimary));
    gfx::RectF around(GetLocalBounds());
    around.Inset(1);
    canvas->DrawRoundRect(around, kRadius, ring);
  }

 private:
  // Button resets it each time its state changes.
  void UpdateAccessibleCheckedState() override {
    if (GetViewAccessibility().GetCachedRole() != ax::mojom::Role::kRadioButton) return;
    GetViewAccessibility().SetCheckedState(chosen_ ? ax::mojom::CheckedState::kTrue : ax::mojom::CheckedState::kFalse);
  }

  const std::u16string word_;
  gfx::ImageSkia picture_;
  bool chosen_ = false;
};
BEGIN_METADATA(Choice)
END_METADATA

// The picture of the video, as large as it fits, in the middle.
class PreviewView : public views::View {
  METADATA_HEADER(PreviewView, views::View)

 public:
  PreviewView() {
    SetPreferredSize(kPreview);
    GetViewAccessibility().SetRole(ax::mojom::Role::kImage);
    GetViewAccessibility().SetName(u"How the video will look");
  }
  void Show(SkBitmap picture, float scale) {
    picture_ = gfx::ImageSkia::CreateFromBitmap(std::move(picture), scale);
    SchedulePaint();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    const ui::ColorProvider* const colours = GetColorProvider();
    if (!colours) return;
    canvas->ClipPath(SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(gfx::RectF(GetLocalBounds())), 8, 8)), true);
    canvas->DrawColor(SkColorSetA(colours->GetColor(ui::kColorLabelForeground), 20));
    if (!picture_.isNull()) canvas->DrawImageInt(picture_, (width() - picture_.width()) / 2, (height() - picture_.height()) / 2);
  }

 private:
  gfx::ImageSkia picture_;
};
BEGIN_METADATA(PreviewView)
END_METADATA

// One of the pages that are shown, and where it is in the filmed area, in its pixels.
struct Part {
  size_t order = 0;
  gfx::Rect at;
  SkBitmap picture;
};

class Painter {
 public:
  SkBitmap Draw(RecordingLook look, std::vector<Part> parts, gfx::Size film, gfx::Size page, int width) {
    SkBitmap all;
    if (!all.tryAllocN32Pixels(page.width(), page.height())) return all;
    all.eraseColor(SK_ColorWHITE);
    SkCanvas canvas(all);
    std::ranges::sort(parts, {}, &Part::order);
    for (const Part& part : parts) {
      if (!part.picture.drawsNothing()) canvas.drawImageRect(part.picture.asImage(), gfx::RectToSkRect(part.at), SkSamplingOptions(SkFilterMode::kLinear));
    }
    return preview_.Draw(look, all, film, width);
  }
  SkBitmap Swatch(RecordingLook look, gfx::Size size) { return RecordingSwatch(look, size); }

 private:
  RecordingPreview preview_;
};

class CardDelegate : public views::BubbleDialogDelegate {
 public:
  CardDelegate(views::View* anchor, const gfx::Rect& over) : views::BubbleDialogDelegate(anchor, views::BubbleBorder::FLOAT, views::BubbleBorder::STANDARD_SHADOW), over_(over) {
    SetTitle(u"Record Page");
    SetAccessibleTitle(u"Record Page");
    SetButtonLabel(ui::mojom::DialogButton::kOk, u"Start Recording");
    SetButtonLabel(ui::mojom::DialogButton::kCancel, u"Cancel");
    SetShowCloseButton(false);
    // The page can be made ready while it is open, beside it or under it, and the system's panel for a picture comes over it.
    set_close_on_deactivate(false);
    set_draggable(true);
    set_highlight_button_when_shown(false);
    set_focus_traversable_from_anchor_view(false);
    SetAnchorRect(gfx::Rect(over.CenterPoint(), gfx::Size(1, 1)));
  }
  // Who runs the command and presses Return at once means it. A click that soon may have been meant for what was there before.
  bool ShouldAllowKeyEventsDuringInputProtection() const override { return true; }
  // In the middle of the pages when it opens. Afterwards it stays where the person put it.
  gfx::Rect GetBubbleBounds() override {
    gfx::Rect bounds = views::BubbleDialogDelegate::GetBubbleBounds();
    if (placed_ && GetWidget()) {
      bounds.set_origin(GetWidget()->GetWindowBoundsInScreen().origin());
      return bounds;
    }
    placed_ = true;
    bounds.set_origin(gfx::Point(over_.CenterPoint().x() - bounds.width() / 2, over_.CenterPoint().y() - bounds.height() / 2));
    bounds.AdjustToFit(display::Screen::Get()->GetDisplayMatching(over_).work_area());
    return bounds;
  }

 private:
  const gfx::Rect over_;
  bool placed_ = false;
};

class Card {
 public:
  Card(BrowserWindowInterface* browser, RecordSetup setup)
      : browser_(browser->GetWeakPtr()), setup_(std::move(setup)), painter_(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN})) {}

  bool Show();
  bool IsIn(const BrowserWindowInterface* browser) const { return browser_.get() == browser; }
  void Start() {
    if (!widget_ || widget_->IsClosed()) return;
    start_ = true;
    widget_->CloseWithReason(views::Widget::ClosedReason::kAcceptButtonClicked);
  }

 private:
  views::View* Area() const {
    BrowserView* const view = browser_ ? BrowserView::GetBrowserViewForBrowser(browser_.get()) : nullptr;
    return view ? view->multi_contents_view() : nullptr;
  }
  float Scale() const { return widget_ && widget_->GetCompositor() ? widget_->GetCompositor()->device_scale_factor() : 2.f; }

  views::View* AddRow(views::View* parent, const std::u16string& name, int gap, ax::mojom::Role role);
  void Refresh();
  void RefreshTiles();
  void TileDrawn(size_t at, SkBitmap picture);
  void Photograph();
  void Photographed(gfx::Size film, gfx::Size page, std::vector<Part> parts);
  void Draw();
  void Drawn(SkBitmap picture);
  void Closed(views::Widget::ClosedReason reason);

  base::WeakPtr<BrowserWindowInterface> browser_;
  RecordSetup setup_;
  PrefChangeRegistrar watch_;
  std::unique_ptr<CardDelegate> delegate_;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<PreviewView> preview_ = nullptr;
  raw_ptr<views::Label> background_name_ = nullptr;
  std::vector<raw_ptr<Choice>> tiles_, margins_;
  raw_ptr<views::Checkbox> bar_ = nullptr, page_sound_ = nullptr, microphone_ = nullptr;
  base::FilePath own_picture_;
  bool has_desktop_ = true;  // until its picture could not be read
  bool start_ = false;
  // The page as it was pictured last.
  std::vector<Part> parts_;
  gfx::Size film_, page_;
  bool photographing_ = false;
  // While one preview is drawn, the next one waits, and there is never more than one waiting.
  bool drawing_ = false, draw_again_ = false;
  base::RepeatingTimer again_;
  base::SequenceBound<Painter> painter_;
  base::WeakPtrFactory<Card> weak_{this};
};

std::unique_ptr<Card>& Open() {
  static base::NoDestructor<std::unique_ptr<Card>> open;
  return *open;
}

views::View* Card::AddRow(views::View* parent, const std::u16string& name, int gap, ax::mojom::Role role) {
  auto* const row = parent->AddChildView(std::make_unique<views::BoxLayoutView>());
  row->SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  auto* const label = row->AddChildView(std::make_unique<views::Label>(name));
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  label->SetPreferredSize(gfx::Size(kLabels, label->GetPreferredSize().height()));
  auto* const choices = row->AddChildView(std::make_unique<views::BoxLayoutView>());
  choices->SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  choices->SetBetweenChildSpacing(gap);
  choices->GetViewAccessibility().SetRole(role);
  choices->GetViewAccessibility().SetName(name);
  return choices;
}

bool Card::Show() {
  views::View* const area = Area();
  PrefService* const choices = Choices();
  if (!area || !area->GetWidget() || !choices) return false;
  delegate_ = std::make_unique<CardDelegate>(area, area->GetBoundsInScreen());

  auto contents = std::make_unique<views::BoxLayoutView>();
  contents->SetOrientation(views::BoxLayout::Orientation::kVertical);
  contents->SetBetweenChildSpacing(12);
  preview_ = contents->AddChildView(std::make_unique<PreviewView>());

  // Seven tiles and the one that asks for a picture are as wide as the preview.
  auto* const head = contents->AddChildView(std::make_unique<views::BoxLayoutView>());
  head->SetBetweenChildSpacing(6);
  head->AddChildView(std::make_unique<views::Label>(u"Background"));
  background_name_ = head->AddChildView(std::make_unique<views::Label>(std::u16string()));
  background_name_->SetEnabledColor(ui::kColorLabelForegroundSecondary);
  background_name_->SetElideBehavior(gfx::ELIDE_MIDDLE);
  background_name_->SetMaximumWidthSingleLine(kPreview.width() - kLabels - 20);
  auto* const tiles = contents->AddChildView(std::make_unique<views::BoxLayoutView>());
  tiles->SetBetweenChildSpacing(kGap);
  tiles->SetProperty(views::kMarginsKey, gfx::Insets::TLBR(-4, 0, 0, 0));
  tiles->GetViewAccessibility().SetRole(ax::mojom::Role::kRadioGroup);
  tiles->GetViewAccessibility().SetName(u"Background");
  for (const Background& one : kBackgrounds) {
    tiles_.push_back(tiles->AddChildView(std::make_unique<Choice>(
        base::BindRepeating([](const char* name) { if (PrefService* const choices = Choices()) choices->SetString(kRecordBackgroundPref, name); }, one.name), one.title, one.name == std::string_view("none") ? u"None" : u"", /*is_radio=*/true)));
  }
  tiles->AddChildView(std::make_unique<Choice>(setup_.choose_picture, u"Choose Picture\u2026", u"+", /*is_radio=*/false));

  views::View* const margins = AddRow(contents.get(), u"Margin", 3, ax::mojom::Role::kRadioGroup);
  for (const Background& one : kMargins) {
    margins_.push_back(margins->AddChildView(std::make_unique<Choice>(
        base::BindRepeating([](const char* name) { if (PrefService* const choices = Choices()) choices->SetString(kRecordMarginPref, name); }, one.name), base::StrCat({one.title, u" Margin"}), one.title, /*is_radio=*/true)));
    margins_.back()->SetPreferredSize(gfx::Size(74, 32));
  }
  const auto flip = [](const char* pref) {
    return base::BindRepeating([](const char* which) { if (PrefService* const choices = Choices()) choices->SetBoolean(which, !choices->GetBoolean(which)); }, pref);
  };
  bar_ = margins->AddChildView(std::make_unique<views::Checkbox>(u"Title bar", flip(kRecordBarPref)));
  bar_->SetProperty(views::kMarginsKey, gfx::Insets::TLBR(0, 14, 0, 0));
  views::View* const sounds = AddRow(contents.get(), u"Sound", 18, ax::mojom::Role::kGroup);
  page_sound_ = sounds->AddChildView(std::make_unique<views::Checkbox>(u"The page\u2019s sound", flip(kRecordPageSoundPref)));
  // It is ticked once the person has allowed it, not before.
  microphone_ = sounds->AddChildView(std::make_unique<views::Checkbox>(u"Microphone", base::BindRepeating(
                                                                                          [](Card* card) {
                                                                                            card->setup_.toggle_microphone.Run();
                                                                                            card->Refresh();
                                                                                          },
                                                                                          base::Unretained(this))));
  delegate_->SetContentsView(std::move(contents));
  watch_.Init(choices);
  for (const char* pref : {kRecordBackgroundPref, kRecordPicturePref, kRecordMarginPref, kRecordBarPref, kRecordPageSoundPref, kRecordMicrophonePref}) watch_.Add(pref, base::BindRepeating(&Card::Refresh, base::Unretained(this)));
  Refresh();
  widget_ = views::BubbleDialogDelegate::CreateBubble(delegate_.get(), base::BindOnce(&Card::Closed, weak_.GetWeakPtr()));
  if (!widget_) return false;
  widget_->Show();
  RefreshTiles();
  Photograph();
  again_.Start(FROM_HERE, kAgain, base::BindRepeating(&Card::Photograph, base::Unretained(this)));
  return true;
}

// In a task of its own: the widget is in the middle of closing.
void Card::Closed(views::Widget::ClosedReason reason) {
  again_.Stop();
  const bool start = start_ || reason == views::Widget::ClosedReason::kAcceptButtonClicked;
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(
                                                                          [](base::WeakPtr<Card> card, bool start) {
                                                                            if (!card || Open().get() != card.get()) return;
                                                                            const std::unique_ptr<Card> gone = std::move(Open());
                                                                            if (start && gone->browser_) gone->setup_.start.Run(gone->browser_.get());
                                                                          },
                                                                          weak_.GetWeakPtr(), start));
}

void Card::Refresh() {
  const PrefService* const choices = Choices();
  if (!choices) return;
  const std::string background = choices->GetString(kRecordBackgroundPref), margin = choices->GetString(kRecordMarginPref);
  const base::FilePath own = choices->GetFilePath(kRecordPicturePref);
  const bool framed = background != "none";
  for (size_t i = 0; i < kBackgrounds.size(); ++i) {
    const std::string_view name = kBackgrounds[i].name;
    tiles_[i]->SetChosen(name == background);
    const std::u16string title = name == "picture" && !own.empty() ? own.BaseName().LossyDisplayName() : kBackgrounds[i].title;
    if (name == background) background_name_->SetText(title);
    if (name == "picture") {
      tiles_[i]->Rename(title);
      tiles_[i]->SetVisible(!own.empty());
    }
    if (name == "desktop") tiles_[i]->SetVisible(has_desktop_ || name == background);
  }
  for (size_t i = 0; i < kMargins.size(); ++i) {
    margins_[i]->SetChosen(margin == kMargins[i].name);
    margins_[i]->SetEnabled(framed);
  }
  bar_->SetChecked(choices->GetBoolean(kRecordBarPref));
  bar_->SetEnabled(framed);
  page_sound_->SetChecked(choices->GetBoolean(kRecordPageSoundPref));
  microphone_->SetChecked(setup_.microphone_on.Run());
  if (own != own_picture_ && widget_) RefreshTiles();
  Draw();
}

void Card::RefreshTiles() {
  const PrefService* const choices = Choices();
  if (!choices || !browser_) return;
  own_picture_ = choices->GetFilePath(kRecordPicturePref);
  gfx::Size size = kTile;
  size.Enlarge(-6, -6);
  RecordingLook look = setup_.look.Run(browser_.get());
  for (size_t i = 0; i < kBackgrounds.size(); ++i) {
    look.background = *RecordingBackgroundFrom(kBackgrounds[i].name);
    if (look.background == RecordingBackground::kNone) continue;
    painter_.AsyncCall(&Painter::Swatch).WithArgs(look, gfx::ScaleToCeiledSize(size, Scale())).Then(base::BindOnce(&Card::TileDrawn, weak_.GetWeakPtr(), i));
  }
}

void Card::TileDrawn(size_t at, SkBitmap picture) {
  // A desktop that is one colour has no picture to offer.
  if (kBackgrounds[at].name == std::string_view("desktop") && picture.drawsNothing() == has_desktop_) {
    has_desktop_ = !has_desktop_;
    Refresh();
  }
  tiles_[at]->SetPicture(std::move(picture), Scale());
}

// What the film would show now: every page of the window that is on screen, each at its place.
void Card::Photograph() {
  const gfx::Rect bounds = FilmedPartOf(browser_.get());
  if (bounds.IsEmpty() || photographing_) return;
  struct Shot {
    raw_ptr<content::RenderWidgetHostView> view;
    gfx::Rect at;
  };
  std::vector<Shot> shots;
  const gfx::Size film = gfx::ScaleToRoundedSize(bounds.size(), Scale());
  const float smaller = std::min(1.f, static_cast<float>(kPageWidest) / film.width()) * Scale();
  for (content::WebContents* const page : PagesShownIn(browser_.get())) {
    content::RenderWidgetHostView* const view = page->GetRenderWidgetHostView();
    gfx::Rect at = page->GetContainerBounds();
    at.Offset(-bounds.OffsetFromOrigin());
    // One that may not be pictured stays white; its recording will not start.
    if (view && view->IsSurfaceAvailableForCopy() && !at.IsEmpty() && !IsCaptureBlocked(page)) shots.push_back({view, gfx::ScaleToEnclosingRect(at, smaller)});
  }
  const gfx::Size page = gfx::ScaleToCeiledSize(bounds.size(), smaller);
  if (shots.empty()) return Photographed(film, page, {});
  photographing_ = true;
  const auto one = base::BarrierCallback<Part>(shots.size(), base::BindOnce(&Card::Photographed, weak_.GetWeakPtr(), film, page));
  for (size_t i = 0; i < shots.size(); ++i) {
    shots[i].view->CopyFromSurface(gfx::Rect(), shots[i].at.size(), kPictureLongest,
                                   base::BindPostTaskToCurrentDefault(base::BindOnce(
                                       [](base::RepeatingCallback<void(Part)> done, size_t order, gfx::Rect at, const content::CopyFromSurfaceResult& copy) {
                                         done.Run(Part{order, at, copy.has_value() ? copy->bitmap : SkBitmap()});
                                       },
                                       one, i, shots[i].at)));
  }
}

void Card::Photographed(gfx::Size film, gfx::Size page, std::vector<Part> parts) {
  photographing_ = false;
  film_ = film;
  page_ = page;
  parts_ = std::move(parts);
  Draw();
}

void Card::Draw() {
  if (film_.IsEmpty() || !browser_ || !widget_) return;
  if (drawing_) {
    draw_again_ = true;
    return;
  }
  const RecordingLook look = setup_.look.Run(browser_.get());
  double width = kPreview.width();
  // Without a background the video has the page's shape.
  if (look.background == RecordingBackground::kNone) width = std::min(width, double{1} * kPreview.height() * film_.width() / film_.height());
  drawing_ = true;
  painter_.AsyncCall(&Painter::Draw).WithArgs(look, parts_, film_, page_, static_cast<int>(width * Scale())).Then(base::BindOnce(&Card::Drawn, weak_.GetWeakPtr()));
}

void Card::Drawn(SkBitmap picture) {
  drawing_ = false;
  if (!picture.drawsNothing()) preview_->Show(std::move(picture), Scale());
  if (std::exchange(draw_again_, false)) Draw();
}

}  // namespace

void ShowRecordSetupCard(BrowserWindowInterface* browser, RecordSetup setup) {
  CloseRecordSetupCard();
  Open() = std::make_unique<Card>(browser, std::move(setup));
  if (!Open()->Show()) Open().reset();
}

bool StartFromRecordSetupCard(BrowserWindowInterface* browser) {
  if (!Open() || !Open()->IsIn(browser)) return false;
  Open()->Start();
  return true;
}

void CloseRecordSetupCard() { Open().reset(); }

}  // namespace crescent
