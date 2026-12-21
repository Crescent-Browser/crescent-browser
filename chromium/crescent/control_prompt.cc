// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_prompt.h"

#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/ptr_util.h"
#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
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
#include "ui/views/controls/button/radio_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/input_event_activation_protector.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "ui/views/window/dialog_delegate.h"

namespace crescent {

namespace {

constexpr int kPromptWidth = 560;
constexpr int kPromptInset = 20;
constexpr int kAccessGroup = 1;

}  // namespace

class ControlPromptView : public views::View, public views::WidgetObserver {
 public:
  ControlPromptView(const control::PromptText& text, const std::vector<control::PromptChoice>& choices, ControlPrompt::Answered answered);
  ControlPromptView(const ControlPromptView&) = delete;
  ControlPromptView& operator=(const ControlPromptView&) = delete;
  ~ControlPromptView() override;

  // The dialog's own window, before it is shown: the half second runs from when the person can see it.
  void Watch(views::Widget* widget);
  // Whether the person can see the dialog and type into it, which may have changed.
  void Look();
  // Nothing is to be told from here on.
  void Silence() { answered_.Reset(); }
  views::View* not_now() { return not_now_; }
  base::WeakPtr<ControlPromptView> AsWeakPtr() { return weak_.GetWeakPtr(); }

  // views::WidgetObserver:
  void OnWidgetVisibilityChanged(views::Widget* widget, bool visible) override;
  void OnWidgetActivationChanged(views::Widget* widget, bool active) override;
  void OnWidgetDestroying(views::Widget* widget) override;

 private:
  void Press(control::PromptChoice choice, const ui::Event& event);
  // What is picked of the site's two choices; kAsAsked for a prompt without them.
  control::SiteAccess Access() const;

  ControlPrompt::Answered answered_;
  raw_ptr<views::RadioButton> read_only_ = nullptr;
  raw_ptr<views::View> not_now_ = nullptr;
  control::PromptGuard guard_;
  views::InputEventActivationProtector protector_;
  base::ScopedObservation<views::Widget, views::WidgetObserver> observation_{this};
  base::WeakPtrFactory<ControlPromptView> weak_{this};
};

ControlPromptView::ControlPromptView(const control::PromptText& text,
                                     const std::vector<control::PromptChoice>& choices,
                                     ControlPrompt::Answered answered)
    : answered_(std::move(answered)) {
  auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
                                                                     gfx::Insets::TLBR(4, kPromptInset, 16, kPromptInset), 8));
  layout->set_minimum_cross_axis_size(kPromptWidth);
  for (const std::string& line : text.lines) {
    auto* label = AddChildView(std::make_unique<views::Label>(base::UTF8ToUTF16(line)));
    label->SetMultiLine(true);
    label->SetAllowCharacterBreak(true);  // a program's path has no spaces
    label->SetMaximumWidth(kPromptWidth - 2 * kPromptInset);
    label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  }
  // Reading only is selected to begin with: the narrower of the two.
  for (size_t i = 0; i < text.access.size(); ++i) {
    auto* radio = AddChildView(std::make_unique<views::RadioButton>(base::UTF8ToUTF16(text.access[i]), kAccessGroup));
    radio->SetMultiLine(true);
    if (i == 0) {
      radio->SetChecked(true);
      read_only_ = radio;
    }
  }
  auto* row = AddChildView(std::make_unique<views::View>());
  auto* row_layout = row->SetLayoutManager(
      std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(8, 0, 0, 0), 8));
  row_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kEnd);
  for (size_t i = 0; i < choices.size(); ++i) {
    const control::PromptChoice choice = choices[i];
    auto* button = row->AddChildView(std::make_unique<views::MdTextButton>(
        base::BindRepeating(&ControlPromptView::Press, base::Unretained(this), choice),
        base::UTF8ToUTF16(i < text.buttons.size() ? text.buttons[i] : std::string(control::ChoiceLabel(choice)))));
    if (choice == control::PromptChoice::kNotNow) {
      button->SetStyle(ui::ButtonStyle::kProminent);  // the default
      not_now_ = button;
    }
  }
}

ControlPromptView::~ControlPromptView() {
  // Esc, or the window closing under the dialog.
  if (answered_) std::move(answered_).Run(control::PromptChoice::kNotNow, control::SiteAccess::kAsAsked);
}

control::SiteAccess ControlPromptView::Access() const {
  if (!read_only_) return control::SiteAccess::kAsAsked;
  return read_only_->GetChecked() ? control::SiteAccess::kRead : control::SiteAccess::kAct;
}

void ControlPromptView::Watch(views::Widget* widget) { observation_.Observe(widget); }

// On macOS a window-modal dialog is a sheet, a window of its own: IsActive() is that window's key status (NativeWidgetMac::IsActive, which AppKit's
// windowDidBecomeKey on the sheet sets), so it says that the sheet has the keyboard. IsVisible() is true from before the sheet slides down
// (NativeWidgetNSWindowBridge::ShowAsModalSheet), so it does not do alone.
void ControlPromptView::Look() {
  // A sheet behind another, in a minimized window or on another Space is not the one that has the keyboard.
  const views::Widget* const widget = observation_.GetSource();
  const bool in_view = widget && widget->IsVisible() && widget->IsActive() && !widget->IsMinimized();
  if (guard_.Look(in_view, (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds())) protector_.VisibilityChanged(in_view);
}

void ControlPromptView::OnWidgetVisibilityChanged(views::Widget* widget, bool visible) { Look(); }

void ControlPromptView::OnWidgetActivationChanged(views::Widget* widget, bool active) { Look(); }

void ControlPromptView::OnWidgetDestroying(views::Widget* widget) { observation_.Reset(); }

void ControlPromptView::Press(control::PromptChoice choice, const ui::Event& event) {
  if (choice != control::PromptChoice::kNotNow) {
    Look();
    if (!guard_.TakesInput(choice, (event.time_stamp() - base::TimeTicks()).InMilliseconds()) ||
        protector_.IsPossiblyUnintendedInteraction(event, /*allow_key_events=*/false)) {
      return;
    }
  }
  if (!answered_) return;
  ControlPrompt::Answered answered = std::move(answered_);
  const control::SiteAccess access = Access();
  GetWidget()->Close();
  std::move(answered).Run(choice, access);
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
  ControlPromptView* view = dialog->SetContentsView(std::make_unique<ControlPromptView>(text, choices, std::move(answered)));
  dialog->SetInitiallyFocusedView(view->not_now());
  views::Widget* widget = constrained_window::CreateBrowserModalDialogViews(std::move(dialog), window->GetWindow()->GetNativeWindow());
  auto prompt = base::WrapUnique(new ControlPrompt());
  prompt->widget_ = widget->GetWeakPtr();
  prompt->view_ = view->AsWeakPtr();
  view->Watch(widget);
  widget->Show();
  view->Look();
  return prompt;
}

}  // namespace crescent
