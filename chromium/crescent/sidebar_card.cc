// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sidebar_card.h"

#include <utility>

#include "build/build_config.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "crescent/prism_views.h"
#include "ui/base/models/image_model.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/animation/ink_drop.h"
#include "ui/views/animation/ink_drop_host.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include "ui/base/win/internal_constants.h"
#include "ui/views/win/hwnd_util.h"
#endif

namespace crescent {

SidebarCardLook SidebarCardLookFor(const views::View* view, double place) {
  // (a view that is in no window yet asks again when it is: OnThemeChanged)
  const views::Widget* widget = view ? view->GetWidget() : nullptr;
  BrowserView* browser_view =
      widget ? BrowserView::GetBrowserViewForNativeWindow(widget->GetPrimaryWindowWidget()->GetNativeWindow()) : nullptr;
  return SidebarCardLookOn(CurrentThemeTokens(browser_view ? browser_view->GetProfile() : nullptr), place);
}

void PaintSidebarCard(gfx::Canvas* canvas, const gfx::RectF& bounds, const SidebarCardLook& look) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(look.surface);
  canvas->DrawRoundRect(bounds, kSidebarCardRadius, flags);
  gfx::RectF line = bounds;
  line.Inset(0.5f);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1);
  flags.setColor(look.edge);
  canvas->DrawRoundRect(line, kSidebarCardRadius - 0.5f, flags);
}

std::unique_ptr<views::ImageButton> MakeSidebarCardButton(views::Button::PressedCallback pressed) {
  auto button = std::make_unique<views::ImageButton>(std::move(pressed));
  button->SetImageHorizontalAlignment(views::ImageButton::ALIGN_CENTER);
  button->SetImageVerticalAlignment(views::ImageButton::ALIGN_MIDDLE);
  button->SetHasInkDropActionOnClick(true);
  views::InkDrop::Get(button.get())->SetMode(views::InkDropHost::InkDropMode::ON);
  views::InstallCircleHighlightPathGenerator(button.get());
  return button;
}

void SetSidebarCardButtonIcon(views::ImageButton* button, const gfx::VectorIcon& icon, int size, const SidebarCardLook& look) {
  views::InkDrop::Get(button)->SetBaseColor(SkColor(look.ink));  // the circle under the pointer
  button->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(icon, SkColor(look.ink), size));
  button->SetImageModel(views::Button::STATE_DISABLED,
                        ui::ImageModel::FromVectorIcon(icon, color_utils::AlphaBlend(SkColor(look.ink), SkColor(look.surface), 0.32f), size));
}

void NameSidebarCardButton(views::ImageButton* button, const std::u16string& name) {
  button->GetViewAccessibility().SetName(name);
  button->SetTooltipText(name);
}

void SetUpSidebarCardBubble(views::BubbleDialogDelegate* bubble, const SidebarCardLook& look) {
  bubble->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  bubble->SetShowCloseButton(false);
  bubble->SetShowTitle(false);
  bubble->SetCanActivate(false);
  bubble->set_close_on_deactivate(false);
  bubble->set_highlight_button_when_shown(false);
  bubble->set_margins(gfx::Insets());
  bubble->set_corner_radius(kSidebarCardRadius);
  bubble->SetBackgroundColor(SkColor(look.surface));
}

void ShowSidebarCard(views::Widget* card) {
#if BUILDFLAG(IS_WIN)
  ::SetProp(views::HWNDForWidget(card), ui::kCrescentTakesPresses, reinterpret_cast<HANDLE>(1));
#endif
  card->ShowInactive();
}

}  // namespace crescent
