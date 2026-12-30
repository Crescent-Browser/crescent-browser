// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/dark_card.h"

#include <utility>

#include "cc/paint/paint_flags.h"
#include "ui/base/models/image_model.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/native_theme/native_theme.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/animation/ink_drop.h"
#include "ui/views/animation/ink_drop_host.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"

namespace crescent {

DarkCardLook DarkCardLookFor(const views::View* view) {
  const ui::ColorProvider* colors = view ? view->GetColorProvider() : nullptr;
  // (a view has neither before it is in a window; it asks again then: OnThemeChanged)
  const ui::NativeTheme* theme = view && view->GetWidget() ? view->GetNativeTheme() : nullptr;
  const SkColor sidebar = colors ? colors->GetColor(ui::kColorFrameActive) : SK_ColorBLACK;
  return DarkCardLookOn(SkColorSetA(sidebar, SK_AlphaOPAQUE),
                        theme && theme->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore);
}

void PaintDarkCard(gfx::Canvas* canvas, const gfx::RectF& bounds, const DarkCardLook& look) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(look.surface);
  canvas->DrawRoundRect(bounds, kDarkCardRadius, flags);
  gfx::RectF line = bounds;
  line.Inset(0.5f);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1);
  flags.setColor(look.edge);
  canvas->DrawRoundRect(line, kDarkCardRadius - 0.5f, flags);
}

std::unique_ptr<views::ImageButton> MakeDarkCardButton(views::Button::PressedCallback pressed) {
  auto button = std::make_unique<views::ImageButton>(std::move(pressed));
  button->SetImageHorizontalAlignment(views::ImageButton::ALIGN_CENTER);
  button->SetImageVerticalAlignment(views::ImageButton::ALIGN_MIDDLE);
  button->SetHasInkDropActionOnClick(true);
  views::InkDrop::Get(button.get())->SetMode(views::InkDropHost::InkDropMode::ON);
  views::InkDrop::Get(button.get())->SetBaseColor(SK_ColorWHITE);
  views::InstallCircleHighlightPathGenerator(button.get());
  return button;
}

void SetDarkCardButtonIcon(views::ImageButton* button, const gfx::VectorIcon& icon, int size, const DarkCardLook& look) {
  button->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(icon, SkColor(look.ink), size));
  button->SetImageModel(views::Button::STATE_DISABLED,
                        ui::ImageModel::FromVectorIcon(icon, color_utils::AlphaBlend(SkColor(look.ink), SkColor(look.surface), 0.32f), size));
}

void NameDarkCardButton(views::ImageButton* button, const std::u16string& name) {
  button->GetViewAccessibility().SetName(name);
  button->SetTooltipText(name);
}

void SetUpDarkCardBubble(views::BubbleDialogDelegate* bubble, const DarkCardLook& look) {
  bubble->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  bubble->SetShowCloseButton(false);
  bubble->SetShowTitle(false);
  bubble->SetCanActivate(false);
  bubble->set_close_on_deactivate(false);
  bubble->set_highlight_button_when_shown(false);
  bubble->set_margins(gfx::Insets());
  bubble->set_corner_radius(kDarkCardRadius);
  bubble->SetBackgroundColor(SkColor(look.surface));
}

}  // namespace crescent
