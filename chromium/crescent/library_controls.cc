// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/library_controls.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_provider.h"
#include "ui/views/background.h"
#include "ui/views/controls/label.h"
#include "ui/views/border.h"
#include "components/vector_icons/vector_icons.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/paint_vector_icon.h"
#include "base/functional/bind.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/models/image_model.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/style/platform_style.h"
namespace crescent {
LibrarySearchField::LibrarySearchField() {
  SetFontList(gfx::FontList().DeriveWithSizeDelta(2));
  SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(10,38,10,14)));
  SetCornerRadius(14);
  SetTextColorId(kColorToolbarButtonIcon);
  SetPlaceholderTextColorId(kColorToolbarButtonIcon);
}
void LibrarySearchField::OnPaint(gfx::Canvas* canvas) {
  views::Textfield::OnPaint(canvas);
  canvas->DrawImageInt(gfx::CreateVectorIcon(vector_icons::kSearchIcon,20,
    GetColorProvider()->GetColor(kColorToolbarButtonIcon)),11,(height()-20)/2);
}
void LibrarySearchField::OnThemeChanged() {
  views::Textfield::OnThemeChanged();
  SetBackgroundColor(SkColorSetA(GetColorProvider()->GetColor(kColorToolbarButtonIcon),18));
}
BEGIN_METADATA(LibrarySearchField)
END_METADATA

LibraryTextButton::LibraryTextButton(PressedCallback callback, const std::u16string& text, bool selected)
    : views::LabelButton(std::move(callback), text), selected_(selected) {
  SetTextSubpixelRenderingEnabled(false);
  SetEnabledTextColors(kColorToolbarButtonIcon);
  SetMinSize(gfx::Size(32,32));
  SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(6,8)));
  SetHorizontalAlignment(gfx::ALIGN_CENTER);
  // Only a button that is off looks off: macOS draws every button of a window in the background in its disabled look, and a button with a faint
  // disabled image (a Space card's handle, its brush) then read as off on the Spaces page.
  SetAppearDisabledInInactiveWidget(false);
  // Its icon and its texts are parts of it: the highlight stays while the pointer goes over them.
  SetNotifyEnterExitOnChild(true);
}
void LibraryTextButton::SetTextSizeDelta(int delta) {label()->SetFontList(gfx::FontList().DeriveWithSizeDelta(delta));}
void LibraryTextButton::SetSelected(bool selected) { selected_ = selected; UpdateBackground(); }
void LibraryTextButton::OnThemeChanged() { views::LabelButton::OnThemeChanged(); UpdateBackground(); }
void LibraryTextButton::StateChanged(ButtonState old_state) { views::LabelButton::StateChanged(old_state); UpdateBackground(); }
void LibraryTextButton::UpdateBackground() {
  const bool hover = GetState() == STATE_HOVERED || GetState() == STATE_PRESSED;
  if (!selected_ && !hover) { SetBackground(nullptr); return; }
  const auto color = GetColorProvider() ? GetColorProvider()->GetColor(kColorToolbarButtonIcon) : SK_ColorGRAY;
  SetBackground(views::CreateRoundedRectBackground(SkColorSetA(color, hover ? 32 : 22), 10));
}
BEGIN_METADATA(LibraryTextButton)
END_METADATA

LibraryKeyboardWatch::LibraryKeyboardWatch(views::View* view) : view_(view) { view_->AddPreTargetHandler(this); }
LibraryKeyboardWatch::~LibraryKeyboardWatch() { view_->RemovePreTargetHandler(this); }
void LibraryKeyboardWatch::OnKeyEvent(ui::KeyEvent* event) {
  if (event->type() == ui::EventType::kKeyPressed) SetRings(true);
}
void LibraryKeyboardWatch::OnMouseEvent(ui::MouseEvent* event) {
  if (event->type() == ui::EventType::kMousePressed) SetRings(false);
}
void LibraryKeyboardWatch::SetRings(bool on) {
  if (rings_ == on) return;
  rings_ = on;
  views::FocusManager* focus = view_->GetFocusManager();
  views::View* focused = focus ? focus->GetFocusedView() : nullptr;
  if (focused && view_->Contains(focused))
    if (views::FocusRing* ring = views::FocusRing::Get(focused)) ring->Refresh();
}
void UseLibraryRing(views::Button* button, std::optional<int> radius, base::WeakPtr<const LibraryKeyboardWatch> watch) {
  if (radius) views::InstallRoundRectHighlightPathGenerator(button, gfx::Insets(), *radius);
  else views::InstallPillHighlightPathGenerator(button);
  if (views::FocusRing* ring = views::FocusRing::Get(button))
    ring->SetHasFocusPredicate(base::BindRepeating([](base::WeakPtr<const LibraryKeyboardWatch> watch, const views::View* view) {
      return watch && view->HasFocus() && watch->rings();
    }, std::move(watch)));
}

LibraryFilterChip::LibraryFilterChip(base::WeakPtr<const LibraryKeyboardWatch> watch, const std::u16string& text, const std::u16string& name,
                                     bool on, base::RepeatingCallback<void(bool)> changed)
    : views::LabelButton(views::Button::PressedCallback(), text), on_(on), changed_(std::move(changed)) {
  SetCallback(base::BindRepeating(&LibraryFilterChip::Toggle, base::Unretained(this)));
  SetTextSubpixelRenderingEnabled(false);
  SetFocusBehavior(FocusBehavior::ALWAYS);
  SetInstallFocusRingOnFocus(true);
  UseLibraryRing(this, std::nullopt, std::move(watch));
  SetHorizontalAlignment(gfx::ALIGN_CENTER);
  SetElideBehavior(gfx::ELIDE_TAIL);
  GetViewAccessibility().SetRole(ax::mojom::Role::kToggleButton);
  SetTip(name);
  Update();
}
LibraryFilterChip::~LibraryFilterChip() = default;
void LibraryFilterChip::SetLook(const std::u16string& text, const std::u16string& name) {
  SetText(text);
  SetTip(name);
}
void LibraryFilterChip::SetTip(const std::u16string& name) {
  // Off macOS the view with the keyboard shows its tooltip, also when a click on Filter moves the keyboard here: none that only repeats the chip.
  const bool same = name == GetText() && views::LabelButton::CalculatePreferredSize({}).width() <= kMaxWidth;
  SetTooltipText(same ? std::u16string() : name);
  GetViewAccessibility().SetName(name);
}
bool LibraryFilterChip::OnKeyPressed(const ui::KeyEvent& event) {
  // Views presses a focused button with Return except on macOS (PlatformStyle::kReturnClicksFocusedControl).
  if (!views::PlatformStyle::kReturnClicksFocusedControl && event.key_code() == ui::VKEY_RETURN) {
    Toggle();
    return true;
  }
  return views::LabelButton::OnKeyPressed(event);
}
gfx::Size LibraryFilterChip::CalculatePreferredSize(const views::SizeBounds& available) const {
  gfx::Size size = views::LabelButton::CalculatePreferredSize(available);
  size.set_width(std::min(size.width(), kMaxWidth));
  return size;
}
void LibraryFilterChip::OnThemeChanged() {
  views::LabelButton::OnThemeChanged();
  Update();
}
void LibraryFilterChip::StateChanged(ButtonState old_state) {
  views::LabelButton::StateChanged(old_state);
  UpdateBackground();
}
void LibraryFilterChip::Toggle() {
  on_ = !on_;
  Update();
  if (changed_) changed_.Run(on_);
}
SkColor LibraryFilterChip::Ink() const { return GetColorProvider() ? GetColorProvider()->GetColor(kColorToolbarButtonIcon) : SK_ColorGRAY; }
void LibraryFilterChip::UpdateAccessibleCheckedState() {
  GetViewAccessibility().SetCheckedState(on_ ? ax::mojom::CheckedState::kTrue : ax::mojom::CheckedState::kFalse);
}
// Off: an outline, filled a little under the pointer. On: filled solid in the theme's text colour, with the text
// (and a check mark) in whatever contrasts most with that fill.
void LibraryFilterChip::Update() {
  UpdateAccessibleCheckedState();
  const SkColor ink = Ink();
  const SkColor on_text = color_utils::GetColorWithMaxContrast(ink);
  if (on_) {
    SetEnabledTextColors(on_text);
    SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(kCheckIcon, ui::ColorVariant(on_text), 14));
  } else {
    SetEnabledTextColors(kColorToolbarButtonIcon);
    SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel());
  }
  SetBorder(views::CreatePaddedBorder(views::CreateRoundedRectBorder(1, kRadius, SkColorSetA(ink, on_ ? 255 : 80)),
                                      gfx::Insets::VH(5, 11)));
  UpdateBackground();
}
void LibraryFilterChip::UpdateBackground() {
  const bool hover = GetState() == STATE_HOVERED || GetState() == STATE_PRESSED;
  if (!on_ && !hover) {
    SetBackground(nullptr);
    return;
  }
  SetBackground(views::CreateRoundedRectBackground(SkColorSetA(Ink(), on_ ? (hover ? 225 : 255) : 26), kRadius, 1));
}
BEGIN_METADATA(LibraryFilterChip)
END_METADATA

gfx::Size LibraryChipWrap::CalculatePreferredSize(const views::SizeBounds& available) const {
  return Place(available.width().is_bounded() && available.width().value() > 0 ? std::optional<int>(available.width().value()) : std::nullopt, false);
}
void LibraryChipWrap::Layout(PassKey) { Place(width() > 0 ? std::optional<int>(width()) : std::nullopt, true); }
gfx::Size LibraryChipWrap::Place(std::optional<int> width, bool apply) const {
  int x = 0, y = 0, line = 0, widest = 0;
  for (views::View* child : children()) {
    if (!child->GetVisible()) continue;
    gfx::Size size = child->GetPreferredSize();
    if (width) size.set_width(std::min(size.width(), *width));  // a chip never grows past its line
    if (x > 0 && width && x + size.width() > *width) {
      x = 0;
      y += line + kGap;
      line = 0;
    }
    if (apply) child->SetBoundsRect(gfx::Rect(gfx::Point(x, y), size));  // logical bounds: Views mirrors them itself
    x += size.width();
    widest = std::max(widest, x);
    x += kGap;
    line = std::max(line, size.height());
  }
  return gfx::Size(widest, y + line);
}
BEGIN_METADATA(LibraryChipWrap)
END_METADATA

void AddLibraryFilterTitle(views::View* panel, const std::u16string& title, base::RepeatingClosure done, base::WeakPtr<const LibraryKeyboardWatch> watch) {
  auto* title_row = panel->AddChildView(std::make_unique<views::View>());
  auto* title_layout = title_row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 6));
  title_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  auto* label = title_row->AddChildView(std::make_unique<views::Label>(title));
  label->SetFontList(label->font_list().Derive(1, gfx::Font::NORMAL, gfx::Font::Weight::SEMIBOLD));
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  label->SetSubpixelRenderingEnabled(false);
  label->SetEnabledColor(kColorToolbarButtonIcon);
  title_layout->SetFlexForView(label, 1);
  auto* button = title_row->AddChildView(std::make_unique<LibraryTextButton>(std::move(done), u"Done"));
  button->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
  UseLibraryRing(button, 10, std::move(watch));
}
LibraryChipWrap* AddLibraryFilterSection(views::View* panel, const std::u16string& question) {
  auto* label = panel->AddChildView(std::make_unique<views::Label>(question));
  label->SetFontList(label->font_list().DeriveWithSizeDelta(-1));
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  label->SetSubpixelRenderingEnabled(false);
  label->SetEnabledColor(kColorToolbarButtonIcon);
  auto* row = panel->AddChildView(std::make_unique<LibraryChipWrap>());
  row->GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
  row->GetViewAccessibility().SetName(question);
  return row;
}
void SetLibraryFilterSectionVisible(LibraryChipWrap* chips, bool visible) {
  views::View* before = nullptr;
  for (views::View* child : chips->parent()->children()) {
    if (child == chips) break;
    before = child;
  }
  if (before) before->SetVisible(visible);
  chips->SetVisible(visible);
}
}
