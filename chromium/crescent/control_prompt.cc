// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_prompt.h"

#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/ptr_util.h"
#include "base/memory/raw_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "components/constrained_window/constrained_window_views.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/base/mojom/ui_base_types.mojom-shared.h"
#include "ui/base/base_window.h"
#include "ui/events/event.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/text_constants.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/input_event_activation_protector.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/window/dialog_delegate.h"

namespace crescent {

namespace {

constexpr int kPromptWidth = 560;
constexpr int kPromptInset = 20;

}  // namespace

class ControlPromptView : public views::View {
 public:
  ControlPromptView(const std::vector<std::string>& lines, const std::vector<control::PromptChoice>& choices, ControlPrompt::Answered answered);
  ControlPromptView(const ControlPromptView&) = delete;
  ControlPromptView& operator=(const ControlPromptView&) = delete;
  ~ControlPromptView() override;

  // The dialog is on screen: the half second starts.
  void Shown();
  // Nothing is to be told from here on.
  void Silence() { answered_.Reset(); }
  views::View* not_now() { return not_now_; }
  base::WeakPtr<ControlPromptView> AsWeakPtr() { return weak_.GetWeakPtr(); }

 private:
  void Press(control::PromptChoice choice, const ui::Event& event);

  ControlPrompt::Answered answered_;
  raw_ptr<views::View> not_now_ = nullptr;
  base::TimeTicks shown_at_;
  views::InputEventActivationProtector protector_;
  base::WeakPtrFactory<ControlPromptView> weak_{this};
};

ControlPromptView::ControlPromptView(const std::vector<std::string>& lines,
                                     const std::vector<control::PromptChoice>& choices,
                                     ControlPrompt::Answered answered)
    : answered_(std::move(answered)) {
  auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
                                                                     gfx::Insets::TLBR(4, kPromptInset, 16, kPromptInset), 8));
  layout->set_minimum_cross_axis_size(kPromptWidth);
  for (const std::string& line : lines) {
    auto* label = AddChildView(std::make_unique<views::Label>(base::UTF8ToUTF16(line)));
    label->SetMultiLine(true);
    label->SetAllowCharacterBreak(true);  // a program's path has no spaces
    label->SetMaximumWidth(kPromptWidth - 2 * kPromptInset);
    label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  }
  auto* row = AddChildView(std::make_unique<views::View>());
  auto* row_layout = row->SetLayoutManager(
      std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(8, 0, 0, 0), 8));
  row_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kEnd);
  for (const control::PromptChoice choice : choices) {
    auto* button = row->AddChildView(std::make_unique<views::MdTextButton>(
        base::BindRepeating(&ControlPromptView::Press, base::Unretained(this), choice),
        base::UTF8ToUTF16(std::string(control::ChoiceLabel(choice)))));
    if (choice == control::PromptChoice::kNotNow) {
      button->SetStyle(ui::ButtonStyle::kProminent);  // the default
      not_now_ = button;
    }
  }
}

ControlPromptView::~ControlPromptView() {
  // Esc, or the window closing under the dialog.
  if (answered_) std::move(answered_).Run(control::PromptChoice::kNotNow);
}

void ControlPromptView::Shown() {
  shown_at_ = base::TimeTicks::Now();
  protector_.VisibilityChanged(true);
}

void ControlPromptView::Press(control::PromptChoice choice, const ui::Event& event) {
  if (choice != control::PromptChoice::kNotNow) {
    if (shown_at_.is_null() || !control::ChoiceTakesInput(choice, (event.time_stamp() - shown_at_).InMilliseconds()) ||
        protector_.IsPossiblyUnintendedInteraction(event, /*allow_key_events=*/false)) {
      return;
    }
  }
  if (!answered_) return;
  ControlPrompt::Answered answered = std::move(answered_);
  GetWidget()->Close();
  std::move(answered).Run(choice);
}

ControlPrompt::ControlPrompt() = default;

ControlPrompt::~ControlPrompt() {
  if (view_) view_->Silence();
  if (widget_) widget_->Close();
}

// static
std::unique_ptr<ControlPrompt> ControlPrompt::Show(BrowserWindowInterface* window,
                                                   const control::PromptText& text,
                                                   const std::vector<control::PromptChoice>& choices,
                                                   Answered answered) {
  auto dialog = std::make_unique<views::DialogDelegate>();
  dialog->SetTitle(base::UTF8ToUTF16(text.title));
  dialog->SetModalType(ui::mojom::ModalType::kWindow);
  dialog->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  dialog->SetShowCloseButton(false);
  ControlPromptView* view = dialog->SetContentsView(std::make_unique<ControlPromptView>(text.lines, choices, std::move(answered)));
  dialog->SetInitiallyFocusedView(view->not_now());
  views::Widget* widget = constrained_window::CreateBrowserModalDialogViews(std::move(dialog), window->GetWindow()->GetNativeWindow());
  auto prompt = base::WrapUnique(new ControlPrompt());
  prompt->widget_ = widget->GetWeakPtr();
  prompt->view_ = view->AsWeakPtr();
  widget->Show();
  view->Shown();
  return prompt;
}

}  // namespace crescent
