// Copyright 2026 Crescent Authors. MIT License.
// The window join_prompt.h describes, on Windows: what join_prompt.mm shows, with the same title, text and buttons. Allow is the default button and Esc is Don’t Allow; there is no close button, so it
// cannot be dismissed without an answer (Settings can still answer it). It floats above other windows, is shown without taking the keyboard, and blocks nothing.
#include "crescent/join_prompt.h"

#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/task/sequenced_task_runner.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/base/ui_base_types.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/layout_provider.h"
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

}  // namespace

void ShowJoinPrompt(const std::u16string& title, const std::u16string& text, base::OnceCallback<void(bool)> answer) {
  CloseJoinPrompt();
  auto prompt = std::make_unique<Prompt>();
  prompt->answer = std::move(answer);
  prompt->delegate = std::make_unique<views::DialogDelegate>();
  views::DialogDelegate* delegate = prompt->delegate.get();
  delegate->SetOwnershipOfNewWidget(views::Widget::InitParams::CLIENT_OWNS_WIDGET);
  delegate->SetTitle(title);
  delegate->SetShowCloseButton(false);
  delegate->SetButtonLabel(ui::mojom::DialogButton::kOk, u"Allow");
  delegate->SetButtonLabel(ui::mojom::DialogButton::kCancel, u"Don’t Allow");
  delegate->SetDefaultButton(static_cast<int>(ui::mojom::DialogButton::kOk));
  const views::LayoutProvider* layout = views::LayoutProvider::Get();
  delegate->set_fixed_width(layout->GetDistanceMetric(views::DISTANCE_MODAL_DIALOG_PREFERRED_WIDTH));
  delegate->set_margins(layout->GetDialogInsetsForContentType(views::DialogContentType::kText, views::DialogContentType::kText));
  auto label = std::make_unique<views::Label>(text);
  label->SetMultiLine(true);
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  delegate->SetContentsView(std::move(label));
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
