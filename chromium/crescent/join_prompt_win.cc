// Copyright 2026 Crescent Authors. MIT License.
// The window join_prompt.h describes, on Windows: what join_prompt.mm shows, with the same words, number, buttons and size. Allow has to be pressed itself (Enter alone does nothing) and Esc is Don’t Allow; there is no close button, so it
// cannot be dismissed without an answer (Settings can still answer it). It floats above other windows, is shown without taking the keyboard, and blocks nothing.
#include "crescent/join_prompt.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/grit/chrome_unscaled_resources.h"
#include "ui/base/models/image_model.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/base/resource/resource_bundle.h"
#include "ui/base/ui_base_types.h"
#include "ui/color/color_id.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/widget/widget.h"
#include "ui/views/window/dialog_delegate.h"

namespace crescent::phone_sync {
namespace {

struct Prompt {
  std::unique_ptr<views::DialogDelegate> delegate;
  std::unique_ptr<views::Widget> widget;  // (after the delegate: it goes first)
  base::OnceCallback<void(bool)> answer;
};

std::unique_ptr<Prompt>& Current() {
  static base::NoDestructor<std::unique_ptr<Prompt>> prompt;
  return *prompt;
}

// Takes the window off the screen. It is destroyed from a fresh task: this may run from inside one of its own button presses.
void Remove() {
  std::unique_ptr<Prompt> prompt = std::move(Current());
  if (!prompt) return;
  prompt->widget->Hide();
  base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, std::move(prompt));
}

void Finish(views::Widget::ClosedReason reason) {
  if (!Current()) return;
  const bool allow = reason == views::Widget::ClosedReason::kAcceptButtonClicked;
  const bool refuse = reason == views::Widget::ClosedReason::kCancelButtonClicked || reason == views::Widget::ClosedReason::kEscKeyPressed;
  // Closed any other way (Alt+F4) is no answer, and the window stays: whoever asked goes on to the next device only once there is one.
  if (!allow && !refuse) return;
  base::OnceCallback<void(bool)> answer = std::move(Current()->answer);
  Remove();
  if (answer) base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(answer), allow));
}

// The row of buttons stands below the contents and is part of the window's height.
constexpr int kButtonRow = 72;

// One centred line or paragraph. `pixels` is the height of its font.
std::unique_ptr<views::Label> Words(const std::u16string& text, int pixels, gfx::Font::Weight weight, ui::ColorId color, int width) {
  auto label = std::make_unique<views::Label>(text);
  const gfx::FontList base = label->font_list();
  label->SetFontList(base.DeriveWithSizeDelta(pixels - base.GetFontSize()).DeriveWithWeight(weight));
  label->SetMultiLine(true);
  label->SetMaximumWidth(width);
  label->SetHorizontalAlignment(gfx::ALIGN_CENTER);
  label->SetEnabledColor(color);
  return label;
}

// The icon, the question, what the device gets and the number, one below the other in the middle of `size`.
std::unique_ptr<views::View> Contents(const JoinPromptText& text, const gfx::Size& size) {
  const int width = std::min(640, size.width() - 96), wide = std::min(880, size.width() - 96);
  const bool compact = size.height() < kJoinPromptCompactBelow - kButtonRow;
  auto view = std::make_unique<views::View>();
  auto* layout = view->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(compact ? 12 : 24), compact ? 10 : 20));
  layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
  layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  auto icon = std::make_unique<views::ImageView>(ui::ImageModel::FromImageSkia(*ui::ResourceBundle::GetSharedInstance().GetImageSkiaNamed(IDR_PRODUCT_LOGO_128)));
  icon->GetViewAccessibility().SetIsIgnored(true);  // (a picture that says nothing more)
  icon->SetImageSize(compact ? gfx::Size(56, 56) : gfx::Size(112, 112));
  view->AddChildView(std::move(icon));
  view->AddChildView(Words(text.title, compact ? 24 : 42, gfx::Font::Weight::BOLD, ui::kColorLabelForeground, wide));
  view->AddChildView(Words(text.text, compact ? 13 : 17, gfx::Font::Weight::NORMAL, ui::kColorLabelForegroundSecondary, width));
  if (!text.number.empty()) {
    view->AddChildView(Words(text.caption, compact ? 12 : 15, gfx::Font::Weight::MEDIUM, ui::kColorLabelForegroundSecondary, width));
    auto box = std::make_unique<views::View>();
    box->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, compact ? gfx::Insets::VH(4, 28) : gfx::Insets::VH(14, 44)));
    box->SetBackground(views::CreateRoundedRectBackground(ui::kColorSysTonalContainer, 20));
    box->AddChildView(Words(text.number, compact ? 36 : 64, gfx::Font::Weight::SEMIBOLD, ui::kColorSysOnTonalContainer, width));
    view->AddChildView(std::move(box));
  }
  // A long device name can need more than the window was to have.
  view->SetPreferredSize(gfx::Size(size.width(), std::max(size.height(), layout->GetPreferredHeightForWidth(view.get(), size.width()))));
  return view;
}

}  // namespace

void ShowJoinPrompt(const JoinPromptText& text, base::OnceCallback<void(bool)> answer) {
  CloseJoinPrompt();
  auto prompt = std::make_unique<Prompt>();
  prompt->answer = std::move(answer);
  prompt->delegate = std::make_unique<views::DialogDelegate>();
  views::DialogDelegate* delegate = prompt->delegate.get();
  delegate->SetOwnershipOfNewWidget(views::Widget::InitParams::CLIENT_OWNS_WIDGET);
  delegate->SetTitle(text.title);
  delegate->SetShowTitle(false);  // (it stands in the contents, large; a screen reader and the taskbar have it from here)
  delegate->SetShowCloseButton(false);
  delegate->SetButtonLabel(ui::mojom::DialogButton::kOk, u"Allow");
  delegate->SetButtonLabel(ui::mojom::DialogButton::kCancel, u"Don’t Allow");
  // No default button: a click on the window gives it the keyboard, and the next Enter, meant for something else, would hand the library over.
  delegate->SetDefaultButton(static_cast<int>(ui::mojom::DialogButton::kNone));
  delegate->SetButtonStyle(ui::mojom::DialogButton::kOk, ui::ButtonStyle::kProminent);
  const gfx::Size free = display::Screen::Get()->GetPrimaryDisplay().work_area().size();
  delegate->set_margins(gfx::Insets());
  delegate->SetContentsView(Contents(text, gfx::Size(std::min(kJoinPromptWidth, static_cast<int>(free.width() * kJoinPromptShareOfScreen)),
                                                     std::min(kJoinPromptHeight, static_cast<int>(free.height() * kJoinPromptShareOfScreen)) - kButtonRow)));
  prompt->widget.reset(views::DialogDelegate::CreateDialogWidget(delegate, gfx::NativeWindow(), gfx::NativeView()));
  prompt->widget->MakeCloseSynchronous(base::BindOnce(&Finish));
  prompt->widget->SetZOrderLevel(ui::ZOrderLevel::kFloatingWindow);
  prompt->widget->ShowInactive();
  prompt->widget->FlashFrame(true);
  Current() = std::move(prompt);
}

void CloseJoinPrompt() {
  if (!Current()) return;
  Current()->answer.Reset();
  Remove();
}

bool PressJoinPromptButton(bool allow) {
  if (!Current() || !Current()->widget->IsVisible()) return false;
  views::Button* button = allow ? Current()->delegate->GetOkButton() : Current()->delegate->GetCancelButton();
  return button && button->GetVisible() && button->GetEnabled() && button->OnKeyPressed(ui::KeyEvent(ui::EventType::kKeyPressed, ui::VKEY_RETURN, ui::EF_NONE));
}

}  // namespace crescent::phone_sync
