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
#include "ui/gfx/paint_vector_icon.h"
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
}
