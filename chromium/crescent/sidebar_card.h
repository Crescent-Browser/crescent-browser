// Copyright 2026 Crescent Authors. MIT License.
// What the sidebar's cards share (sidebar_card_look.h has their colours): the look for the Space a window shows, the surface, and their round
// icon buttons. Compiled into //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <memory>
#include <string>

#include "crescent/sidebar_card_look.h"
#include "ui/views/controls/button/button.h"

namespace gfx {
class Canvas;
class RectF;
struct VectorIcon;
}
namespace views {
class BubbleDialogDelegate;
class ImageButton;
class View;
class Widget;
}

namespace crescent {

inline constexpr int kSidebarCardRadius = 12;

// The look of a card of the window `view` is in (or of the window its bubble belongs to), for the Space it shows. `place`: where the card stands in
// the sidebar (sidebar_card_look.h). It reads the theme: asked when the theme changes, not at every paint.
SidebarCardLook SidebarCardLookFor(const views::View* view, double place);
void PaintSidebarCard(gfx::Canvas* canvas, const gfx::RectF& bounds, const SidebarCardLook& look);

// A round icon button of a card, with a circle under the pointer.
std::unique_ptr<views::ImageButton> MakeSidebarCardButton(views::Button::PressedCallback pressed);
// Its icon now; one that is not enabled is drawn dim.
void SetSidebarCardButtonIcon(views::ImageButton* button, const gfx::VectorIcon& icon, int size, const SidebarCardLook& look);
void NameSidebarCardButton(views::ImageButton* button, const std::u16string& name);

// A bubble with nothing of its own (no title, buttons or margins), the card's surface and corners, that never takes the keyboard from the page.
void SetUpSidebarCardBubble(views::BubbleDialogDelegate* bubble, const SidebarCardLook& look);
// Shows it, with the window in use as it was. Its buttons take presses: Windows would throw away one on a window that is not to become active.
void ShowSidebarCard(views::Widget* card);

}  // namespace crescent
