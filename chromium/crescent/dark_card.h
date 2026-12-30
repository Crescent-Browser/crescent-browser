// Copyright 2026 Crescent Authors. MIT License.
// What the sidebar's dark cards share (dark_card_look.h has their colours): the look for the sidebar a view is in, the surface, and their round
// icon buttons. Compiled into //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <memory>
#include <string>

#include "crescent/dark_card_look.h"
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

inline constexpr int kDarkCardRadius = 12;

// The look of a card of the window `view` is in: over the sidebar's own colour.
DarkCardLook DarkCardLookFor(const views::View* view);
void PaintDarkCard(gfx::Canvas* canvas, const gfx::RectF& bounds, const DarkCardLook& look);

// A round icon button of a card, with a circle under the pointer.
std::unique_ptr<views::ImageButton> MakeDarkCardButton(views::Button::PressedCallback pressed);
// Its icon now; one that is not enabled is drawn dim.
void SetDarkCardButtonIcon(views::ImageButton* button, const gfx::VectorIcon& icon, int size, const DarkCardLook& look);
void NameDarkCardButton(views::ImageButton* button, const std::u16string& name);

// A bubble with nothing of its own (no title, buttons or margins), the card's surface and corners, that never takes the keyboard from the page.
void SetUpDarkCardBubble(views::BubbleDialogDelegate* bubble, const DarkCardLook& look);

}  // namespace crescent
