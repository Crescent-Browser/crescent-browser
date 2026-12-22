// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/code_trust_prompt.h"

#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/ref_counted.h"
#include "base/no_destructor.h"
#include "base/memory/weak_ptr.h"
#include "base/path_service.h"
#include "base/scoped_observation.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/chrome_paths.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/config_service.h"
#include "crescent/keychain_retry.h"
#include "crescent/mods_engine.h"
#include "crescent/subtle_scroll.h"
#include "native/core/control/grants.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/base/mojom/ui_base_types.mojom-shared.h"
#include "ui/accessibility/ax_action_data.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/base_window.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_id.h"
#include "ui/color/color_variant.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/text_constants.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/input_event_activation_protector.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "ui/views/window/dialog_delegate.h"

namespace crescent {

namespace {

constexpr int kPromptWidth = 640;
constexpr int kPromptInset = 20;
constexpr int kListHeight = 340;

// The most that one label is given (Chromium's text layout cuts a label at 10,000 characters and shows the rest as nothing; its limit is kMaxTextLength in render_text_harfbuzz.cc).
// A text is shown in pieces of at most config::kMaxDisplayChunkBytes bytes, far below that, and the screen says where a line goes on.
constexpr size_t kLabelClipsAt = 10000;

views::Label* AddOneLabel(views::View* parent, const std::string& text, int width, const gfx::FontList* fixed_font, bool* clipped) {
  const std::u16string wide = base::UTF8ToUTF16(text);
  // A label that could be cut shows less than it was given: whoever asked is told, and approval is blocked.
  if (wide.size() >= kLabelClipsAt && clipped) *clipped = true;
  auto* label = parent->AddChildView(std::make_unique<views::Label>(wide));
  label->SetMultiLine(true);
  label->SetAllowCharacterBreak(true);  // a path or a long line has no spaces
  label->SetMaximumWidth(width);
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  label->SetSelectable(true);
  if (fixed_font) label->SetFontList(*fixed_font);
  return label;
}

// Adds `text` as one label for each chunk (whole lines; a longer line is split, and marked). A chunk ends with the line end it holds, which the next label's own line makes again.
void AddLine(views::View* parent, const std::string& text, int width, const gfx::FontList* fixed_font = nullptr, bool* clipped = nullptr) {
  if (text.empty()) {
    AddOneLabel(parent, text, width, fixed_font, clipped);
    return;
  }
  for (const config::DisplayChunk& chunk : config::ChunkForDisplay(text, config::kMaxDisplayChunkBytes)) {
    std::string shown = chunk.text;
    if (!shown.empty() && shown.back() == '\n') shown.pop_back();
    if (!shown.empty() && shown.back() == '\r') shown.pop_back();
    AddOneLabel(parent, shown, width, fixed_font, clipped);
    if (chunk.continues) AddOneLabel(parent, "(this line goes on)", width, nullptr, clipped);
  }
}

// The Approve button. It takes a press only from what a person does with the pointer, a finger or the keyboard: an accessibility "default action" (the press a program can ask of
// any control) is refused, Return does not press it, and a press counts only when its own start (a pointer press, a Space key down, a finger's tap-down) came first, as a real
// event, at a time the button could take it (the half second of guard was over, the button was on, the window had the keyboard). Whatever was seen is forgotten when the
// touch is cancelled or becomes a scroll or a long press, when the pointer capture or the focus goes, when the button is turned on or off and when the window is deactivated
// or hidden (ClearSeen). It is the only button here that grants anything.
class ApproveButton : public views::MdTextButton {
  METADATA_HEADER(ApproveButton, views::MdTextButton)

 public:
  // Whether `event`, which starts a press, may count now.
  using Allowed = base::RepeatingCallback<bool(const ui::Event&)>;

  ApproveButton(PressedCallback callback, const std::u16string& text);
  ApproveButton(const ApproveButton&) = delete;
  ApproveButton& operator=(const ApproveButton&) = delete;
  ~ApproveButton() override;

  void SetAllowed(Allowed allowed) { allowed_ = std::move(allowed); }
  void ClearSeen() {
    pointer_down_ = false;
    space_down_ = false;
    tap_down_ = false;
  }

  // Whether `event`, which is what presses the button now, is the end of a real press that this button saw begin. One use.
  bool TakeRealInput(const ui::Event& event) {
    const bool pointer = pointer_down_;
    const bool space = space_down_;
    const bool tap = tap_down_;
    ClearSeen();
    if (event.IsSynthesized()) return false;
    if (event.IsMouseEvent()) return pointer && event.AsMouseEvent()->IsLeftMouseButton();
    if (event.IsGestureEvent()) return tap && event.type() == ui::EventType::kGestureTap;
    if (event.IsKeyEvent()) return space && event.AsKeyEvent()->key_code() == ui::VKEY_SPACE && !event.AsKeyEvent()->is_repeat();
    return false;
  }

  // views::View:
  bool HandleAccessibleAction(const ui::AXActionData& action_data) override {
    if (action_data.action == ax::mojom::Action::kDoDefault) return false;
    return views::MdTextButton::HandleAccessibleAction(action_data);
  }
  bool OnMousePressed(const ui::MouseEvent& event) override {
    pointer_down_ = !event.IsSynthesized() && event.IsOnlyLeftMouseButton() && AllowedNow(event);
    return views::MdTextButton::OnMousePressed(event);
  }
  void OnMouseCaptureLost() override {
    ClearSeen();
    views::MdTextButton::OnMouseCaptureLost();
  }
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    space_down_ = event.key_code() == ui::VKEY_SPACE && !event.IsSynthesized() && !event.is_repeat() && AllowedNow(event);
    return views::MdTextButton::OnKeyPressed(event);
  }
  void OnGestureEvent(ui::GestureEvent* event) override {
    switch (event->type()) {
      case ui::EventType::kGestureTapDown:
        tap_down_ = !event->IsSynthesized() && AllowedNow(*event);
        break;
      case ui::EventType::kGestureTap:
        break;
      default:
        // A cancelled touch, one that became a scroll or a long press, or anything else that is not the tap itself: what was seen does not count.
        tap_down_ = false;
        break;
    }
    views::MdTextButton::OnGestureEvent(event);
  }
  void OnBlur() override {
    ClearSeen();
    views::MdTextButton::OnBlur();
  }

  // views::Button:
  KeyClickAction GetKeyClickActionForEvent(const ui::KeyEvent& event) override {
    return event.key_code() == ui::VKEY_SPACE ? views::MdTextButton::GetKeyClickActionForEvent(event) : KeyClickAction::kNone;
  }

 private:
  bool AllowedNow(const ui::Event& event) const { return allowed_ && allowed_.Run(event); }

  Allowed allowed_;
  bool pointer_down_ = false;
  bool space_down_ = false;
  bool tap_down_ = false;
};

ApproveButton::ApproveButton(PressedCallback callback, const std::u16string& text) : views::MdTextButton(std::move(callback), text) {}
ApproveButton::~ApproveButton() = default;

BEGIN_METADATA(ApproveButton)
END_METADATA

// Owns the dialog's delegate. Chromium does not: CreateBrowserModalDialogViews takes the raw pointer and the delegate may only be owned by the widget where Chromium's own list of
// grandfathered cases says so. So the delegate lives here, from the dialog being made to the widget being destroyed (which is after the widget has called the delegate's
// DeleteDelegate), and is deleted then, by a task, so that nothing the widget does after telling its observers runs on a delegate that is gone.
class DialogOwner : public views::WidgetObserver {
 public:
  explicit DialogOwner(std::unique_ptr<views::DialogDelegate> dialog);
  DialogOwner(const DialogOwner&) = delete;
  DialogOwner& operator=(const DialogOwner&) = delete;
  ~DialogOwner() override;

  views::DialogDelegate* dialog() { return dialog_.get(); }
  void Own(views::Widget* widget) { observation_.Observe(widget); }

  // views::WidgetObserver:
  void OnWidgetDestroyed(views::Widget*) override {
    observation_.Reset();
    base::SingleThreadTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, this);
  }

 private:
  std::unique_ptr<views::DialogDelegate> dialog_;
  base::ScopedObservation<views::Widget, views::WidgetObserver> observation_{this};
};

DialogOwner::DialogOwner(std::unique_ptr<views::DialogDelegate> dialog) : dialog_(std::move(dialog)) {}
DialogOwner::~DialogOwner() = default;

std::string AskLine(const config::CodeAsk& ask) {
  std::string line = ask.is_new ? "New: " : "";
  line += ask.text.empty() ? ask.name : ask.text;
  if (ask.later) line += " (asked for when it is first needed)";
  return line;
}

}  // namespace

class CodeTrustPromptView : public views::View, public views::WidgetObserver {
 public:
  CodeTrustPromptView(const CodeDescription& description, CodeTrustPrompt::Approved approved, CodeTrustPrompt::Declined declined);
  CodeTrustPromptView(const CodeTrustPromptView&) = delete;
  CodeTrustPromptView& operator=(const CodeTrustPromptView&) = delete;
  ~CodeTrustPromptView() override;

  void Watch(views::Widget* widget);
  void Look();
  views::View* not_now() { return not_now_; }

  // views::WidgetObserver:
  void OnWidgetVisibilityChanged(views::Widget* widget, bool visible) override;
  void OnWidgetActivationChanged(views::Widget* widget, bool active) override;
  void OnWidgetDestroying(views::Widget* widget) override;

 private:
  void PressApprove(const ui::Event& event);
  void PressNotNow(const ui::Event& event);
  // The half second of guard starts again, as when the window came back: the content or the button changed under the person's hand.
  void RestartGuard();
  // Whether the press that starts now may count: the button is on, the text can be read, and the half second of guard is over.
  bool StartsNow(const ui::Event& event);
  // Whether the person has seen the text to its end (or none had to be scrolled), and so whether Approve may work.
  void CheckEnd();
  bool ReadToEnd() const;

  const bool must_read_to_end_;
  const bool can_read_to_end_;
  bool blocked_;  // a file of code cannot be shown in full, or a piece of text could be cut by the label: Approve never works
  const gfx::FontList mono_font_;
  CodeTrustPrompt::Approved approved_;
  CodeTrustPrompt::Declined declined_;
  raw_ptr<views::ScrollView> scroll_ = nullptr;
  raw_ptr<views::View> list_ = nullptr;
  raw_ptr<ApproveButton> approve_ = nullptr;
  raw_ptr<views::View> not_now_ = nullptr;
  bool seen_end_ = false;
  control::PromptGuard guard_;
  views::InputEventActivationProtector protector_;
  base::RepeatingTimer end_timer_;
  base::ScopedObservation<views::Widget, views::WidgetObserver> observation_{this};
};

CodeTrustPromptView::CodeTrustPromptView(const CodeDescription& description, CodeTrustPrompt::Approved approved, CodeTrustPrompt::Declined declined)
    : must_read_to_end_(description.view.must_read_to_end),
      can_read_to_end_(description.view.can_read_to_end),
      blocked_(!description.view.blocked.empty()),
      mono_font_(std::vector<std::string>{"Menlo", "Consolas", "DejaVu Sans Mono", "Courier New"}, gfx::Font::NORMAL, 12, gfx::Font::Weight::NORMAL),
      approved_(std::move(approved)),
      declined_(std::move(declined)) {
  const config::ApprovalView& view = description.view;
  const int inner = kPromptWidth - 2 * kPromptInset;
  auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::TLBR(4, kPromptInset, 16, kPromptInset), 8));
  layout->set_minimum_cross_axis_size(kPromptWidth);

  // Everything a person has to read goes in one scrolling list, so that "to its end" means all of it.
  scroll_ = AddChildView(std::make_unique<views::ScrollView>());
  UseSubtleScrollBars(scroll_, ui::ColorVariant(ui::kColorLabelForeground));
  scroll_->ClipHeightTo(120, kListHeight);
  auto list = std::make_unique<views::View>();
  auto* list_layout = list->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::TLBR(0, 0, 0, 12), 6));
  list_layout->set_minimum_cross_axis_size(inner - 12);
  const int width = inner - 12;
  bool clipped = false;
  AddLine(list.get(), view.kind_line, width, nullptr, &clipped);
  if (!view.runs_inside.empty()) AddLine(list.get(), view.runs_inside, width, nullptr, &clipped);
  AddLine(list.get(), view.from_line, width, nullptr, &clipped);
  AddLine(list.get(), view.signature_line, width, nullptr, &clipped);
  AddLine(list.get(), view.version_line, width, nullptr, &clipped);
  if (!view.replaces_line.empty()) AddLine(list.get(), view.replaces_line, width, nullptr, &clipped);
  if (!view.prompt.asks.empty()) {
    AddLine(list.get(), "It asks for:", width, nullptr, &clipped);
    for (const config::CodeAsk& ask : view.prompt.asks) AddLine(list.get(), "  " + AskLine(ask), width, nullptr, &clipped);
  } else {
    AddLine(list.get(), "It asks for nothing beyond running.", width, nullptr, &clipped);
  }
  for (const config::CodeAsk& ask : view.prompt.no_longer) AddLine(list.get(), "No longer asks for: " + (ask.text.empty() ? ask.name : ask.text), width, nullptr, &clipped);
  for (const std::string& change : view.prompt.match_changes) AddLine(list.get(), change, width, nullptr, &clipped);
  for (const config::ApprovalFileText& file : view.files) {
    AddLine(list.get(), file.path + " - " + file.summary, width, nullptr, &clipped);
    if (!file.text.empty()) AddLine(list.get(), file.text, width, &mono_font_, &clipped);
    if (file.cut) AddLine(list.get(), "(The rest of this file is not shown, so this cannot be approved here.)", width, nullptr, &clipped);
  }
  if (view.files_not_shown > 0) AddLine(list.get(), "And " + std::to_string(view.files_not_shown) + " more files that are not shown here.", width, nullptr, &clipped);
  list_ = scroll_->SetContents(std::move(list));
  if (clipped) blocked_ = true;

  AddLine(this, view.after_line, inner);
  if (blocked_) {
    AddLine(this, view.blocked.empty() ? std::string("Some of this text could not be shown whole, so it cannot be approved here.") : view.blocked, inner);
  } else if (must_read_to_end_) {
    AddLine(this, can_read_to_end_ ? "Scroll to the end of the code to approve it." : "This is too long to be read here, so it cannot be approved.", inner);
  }

  auto* row = AddChildView(std::make_unique<views::View>());
  auto* row_layout = row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(8, 0, 0, 0), 8));
  row_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kEnd);
  approve_ = row->AddChildView(std::make_unique<ApproveButton>(base::BindRepeating(&CodeTrustPromptView::PressApprove, base::Unretained(this)), u"Approve"));
  auto* not_now = row->AddChildView(std::make_unique<views::MdTextButton>(base::BindRepeating(&CodeTrustPromptView::PressNotNow, base::Unretained(this)), u"Not now"));
  not_now->SetStyle(ui::ButtonStyle::kProminent);  // the default
  not_now_ = not_now;
  approve_->SetAllowed(base::BindRepeating(&CodeTrustPromptView::StartsNow, base::Unretained(this)));
  approve_->SetEnabled(!must_read_to_end_ && !blocked_);
  if (must_read_to_end_ && can_read_to_end_ && !blocked_) {
    end_timer_.Start(FROM_HERE, base::Milliseconds(200), base::BindRepeating(&CodeTrustPromptView::CheckEnd, base::Unretained(this)));
  }
}

CodeTrustPromptView::~CodeTrustPromptView() {
  // Esc, or the window closing under the dialog.
  if (declined_) std::move(declined_).Run();
}

bool CodeTrustPromptView::ReadToEnd() const {
  if (blocked_) return false;
  if (!must_read_to_end_) return true;
  if (!can_read_to_end_ || !scroll_ || !list_) return false;
  // The list fits, or its last pixel was in view.
  return scroll_->GetVisibleRect().bottom() >= list_->height();
}

void CodeTrustPromptView::CheckEnd() {
  if (!seen_end_ && ReadToEnd()) {
    seen_end_ = true;
    end_timer_.Stop();
    approve_->SetEnabled(true);
    approve_->ClearSeen();
    // The button was off a moment ago and is on now, under a hand that may be on it: the half second begins again.
    RestartGuard();
  }
}

bool CodeTrustPromptView::StartsNow(const ui::Event& event) {
  Look();
  return !blocked_ && approve_->GetEnabled() && guard_.TakesInput(control::PromptChoice::kOnce, (event.time_stamp() - base::TimeTicks()).InMilliseconds());
}

void CodeTrustPromptView::RestartGuard() {
  approve_->ClearSeen();
  guard_.Look(false, (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds());
  protector_.VisibilityChanged(false);
  Look();
}

void CodeTrustPromptView::Watch(views::Widget* widget) {
  observation_.Observe(widget);
}

void CodeTrustPromptView::Look() {
  const views::Widget* const widget = observation_.GetSource();
  const bool in_view = widget && widget->IsVisible() && widget->IsActive() && !widget->IsMinimized();
  if (guard_.Look(in_view, (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds())) protector_.VisibilityChanged(in_view);
}

void CodeTrustPromptView::OnWidgetVisibilityChanged(views::Widget*, bool) {
  if (approve_) approve_->ClearSeen();
  Look();
}
void CodeTrustPromptView::OnWidgetActivationChanged(views::Widget*, bool) {
  if (approve_) approve_->ClearSeen();
  Look();
}
void CodeTrustPromptView::OnWidgetDestroying(views::Widget*) {
  observation_.Reset();
}

void CodeTrustPromptView::PressApprove(const ui::Event& event) {
  Look();
  // The press has to be a person's: a pointer or a touch, or Space, that began as a real event on this button. What a program can ask of any control (the accessibility
  // default action) never gets here, and what is not input at all is not a press.
  if (!approve_->TakeRealInput(event)) return;
  if (blocked_ || !approve_->GetEnabled() || !approved_) return;
  if (!guard_.TakesInput(control::PromptChoice::kOnce, (event.time_stamp() - base::TimeTicks()).InMilliseconds()) ||
      protector_.IsPossiblyUnintendedInteraction(event, /*allow_key_events=*/false)) {
    return;
  }
  // The text must have been seen to its end when the press happens, whatever the button's state says.
  if (must_read_to_end_ && !seen_end_ && !ReadToEnd()) return;
  CodeTrustPrompt::Approved approved = std::move(approved_);
  declined_.Reset();
  GetWidget()->Close();
  std::move(approved).Run(ApprovalClick());
}

void CodeTrustPromptView::PressNotNow(const ui::Event&) {
  CodeTrustPrompt::Declined declined = std::move(declined_);
  approved_.Reset();
  GetWidget()->Close();
  if (declined) std::move(declined).Run();
}

// static
void CodeTrustPrompt::Show(BrowserWindowInterface* window, const CodeDescription& description, Approved approved, Declined declined) {
  auto dialog = std::make_unique<views::DialogDelegate>();
  dialog->SetTitle(base::UTF8ToUTF16(description.view.title));
  dialog->SetModalType(ui::mojom::ModalType::kWindow);
  dialog->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  // Nothing in the dialog is its default button, so Return presses only what has the keyboard, and never Approve.
  dialog->SetDefaultButton(static_cast<int>(ui::mojom::DialogButton::kNone));
  dialog->SetShowCloseButton(false);
  CodeTrustPromptView* view = dialog->SetContentsView(std::make_unique<CodeTrustPromptView>(description, std::move(approved), std::move(declined)));
  dialog->SetInitiallyFocusedView(view->not_now());
  // The owner deletes itself when the widget is destroyed (see DialogOwner).
  DialogOwner* owner = new DialogOwner(std::move(dialog));
  views::Widget* widget = constrained_window::CreateBrowserModalDialogViews(owner->dialog(), window->GetWindow()->GetNativeWindow());
  owner->Own(widget);
  view->Watch(widget);
  widget->Show();
  view->Look();
}

// ---- The glue ----

namespace {

bool g_review_open = false;

// The mods whose approval could not be settled, kept off (ModsEngine::HoldOff) until a listing finds them settled. UI thread.
std::set<std::string>& StuckMods() {
  static base::NoDestructor<std::set<std::string>> stuck;
  return *stuck;
}

base::FilePath UserDataFolder() {
  base::FilePath path;
  base::PathService::Get(chrome::DIR_USER_DATA, &path);
  return path;
}

// The config service's own file sequence: everything that changes quarantine, the config folder or the approvals (the install, the backup, settling an approval a crash cut short)
// runs there, one task at a time, so two windows (two Settings pages, say) cannot be in the middle of an approval, a backup and an install at once.
scoped_refptr<base::SequencedTaskRunner> FileRunner() {
  ConfigService* service = ConfigService::Get();
  return service ? service->file_runner() : nullptr;
}

// Everything that only reads (the listing, reading a version, hashing it, comparing it with the approved one) runs on this sequence, so that a big version never holds the
// config service's own sequence, nor the UI. The store is opened by one call at a time in the process (code_trust_store.cc), whichever sequence asks.
scoped_refptr<base::SequencedTaskRunner> ReadRunner() {
  static base::NoDestructor<scoped_refptr<base::SequencedTaskRunner>> runner(
      base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN}));
  return *runner;
}

struct Folders {
  Folders();
  Folders(const Folders&);
  Folders& operator=(const Folders&);
  ~Folders();
  base::FilePath data;
  base::FilePath config;
};
Folders::Folders() = default;
Folders::Folders(const Folders&) = default;
Folders& Folders::operator=(const Folders&) = default;
Folders::~Folders() = default;
Folders FoldersNow() {
  Folders folders;
  folders.data = UserDataFolder();
  if (ConfigService* service = ConfigService::Get()) folders.config = service->config_folder();
  return folders;
}

void FinishReview(base::OnceCallback<void(std::string)> finished, std::string text) {
  g_review_open = false;
  std::move(finished).Run(std::move(text));
}

std::string OutcomeText(const config::ApprovalOutcome& outcome, const std::string& title, bool is_mod) {
  if (!outcome.ok) {
    std::string text = "Nothing was changed. " + outcome.error;
    // A mod that was on is off now: an approval turns it off before anything is published and does not turn it on again, whatever came of it.
    if (is_mod) text += " The mod was turned off while this was tried, and stays off.";
    return text;
  }
  std::string text = "Approved: " + title + ".";
  if (outcome.replaced) text += " What was there is kept in config-backups.";
  if (!outcome.note.empty()) text += " " + outcome.note;
  return text;
}

// On the UI thread, when the approval ended in any way: the hold on a mod ends, and the person is told.
void OnApproved(base::OnceCallback<void(std::string)> finished, std::string title, config::CodeKind kind, std::string id, config::ApprovalOutcome outcome) {
  if (kind == config::CodeKind::kMod) ModsEngine::ReleaseHold(id);
  FinishReview(std::move(finished), OutcomeText(outcome, title, kind == config::CodeKind::kMod));
}

// On the file sequence: settles an approval left over for this item, installs, records.
void FinishNow(Folders folders, scoped_refptr<os_crypt_async::Encryptor> encryptor, PreparedApproval prepared, base::OnceCallback<void(config::ApprovalOutcome)> done) {
  CodeTrust trust(folders.data, folders.config, std::move(encryptor));
  std::move(done).Run(trust.Finish(std::move(prepared), base::Time::Now()));
}

// On the read sequence: the click is a person's, the version is read from quarantine and built again (the hash); then the install goes to the file sequence.
void PrepareNow(Folders folders, scoped_refptr<os_crypt_async::Encryptor> encryptor, config::CodeKind kind, std::string id, std::string hash, ApprovalClick click,
                base::OnceCallback<void(config::ApprovalOutcome)> done) {
  CodeTrust trust(folders.data, folders.config, encryptor);
  PreparedApproval prepared = trust.Prepare(std::move(click), kind, id, hash);
  const scoped_refptr<base::SequencedTaskRunner> runner = FileRunner();
  if (!runner) {
    config::ApprovalOutcome closing;
    closing.error = "The browser is closing.";
    std::move(done).Run(closing);
    return;
  }
  runner->PostTask(FROM_HERE, base::BindOnce(&FinishNow, std::move(folders), std::move(encryptor), std::move(prepared), std::move(done)));
}

using FinishedHolder = base::RefCountedData<base::OnceCallback<void(std::string)>>;

void StartApproval(scoped_refptr<FinishedHolder> shared, scoped_refptr<os_crypt_async::Encryptor> encryptor, Folders folders, config::CodeKind kind, std::string id, std::string hash,
                   std::string title, ApprovalClick click) {
  // A mod that is on in a Profile (an identical copy, say) is a new decision: it is turned off in every Profile, and kept off while this is under way, before anything is
  // published. When the approval does not go through, it stays off.
  if (kind == config::CodeKind::kMod) ModsEngine::HoldOff(id);
  auto reply = base::BindPostTaskToCurrentDefault(base::BindOnce(&OnApproved, std::move(shared->data), title, kind, id));
  ReadRunner()->PostTask(FROM_HERE, base::BindOnce(&PrepareNow, std::move(folders), std::move(encryptor), kind, std::move(id), std::move(hash), std::move(click), std::move(reply)));
}

void OnDescribed(base::WeakPtr<BrowserWindowInterface> window, base::RepeatingCallback<bool()> still_wanted, scoped_refptr<os_crypt_async::Encryptor> encryptor, Folders folders,
                 base::OnceCallback<void(std::string)> finished, CodeDescription description) {
  if (!window || !still_wanted.Run()) {
    // Whoever asked has gone: nothing is shown.
    FinishReview(std::move(finished), "Nothing was changed.");
    return;
  }
  if (!description.ok) {
    FinishReview(std::move(finished), "Nothing was changed. " + description.error);
    return;
  }
  const config::CodeKind kind = description.kind;
  const std::string id = description.id;
  const std::string hash = description.hash;
  const std::string title = description.view.title;
  // Both answers share `finished`: the one that runs takes it.
  auto shared = base::MakeRefCounted<FinishedHolder>(std::move(finished));
  auto approved = base::BindOnce(&StartApproval, shared, std::move(encryptor), std::move(folders), kind, id, hash, title);
  auto declined = base::BindOnce([](scoped_refptr<FinishedHolder> shared) { FinishReview(std::move(shared->data), "Nothing was changed."); }, shared);
  CodeTrustPrompt::Show(window.get(), description, std::move(approved), std::move(declined));
}

void OnEncryptorForReview(base::WeakPtr<BrowserWindowInterface> window, base::RepeatingCallback<bool()> still_wanted, config::CodeKind kind, std::string id, std::string hash,
                          base::OnceCallback<void(std::string)> finished, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
  const Folders folders = FoldersNow();
  if (!window || !still_wanted.Run()) {
    FinishReview(std::move(finished), "Nothing was changed.");
    return;
  }
  if (!encryptor || folders.data.empty() || folders.config.empty()) {
    FinishReview(std::move(finished), "Nothing was changed. The browser's keys or folders are not ready.");
    return;
  }
  auto describe = base::BindOnce(
      [](Folders folders, scoped_refptr<os_crypt_async::Encryptor> encryptor, config::CodeKind kind, std::string id, std::string hash) {
        CodeTrust trust(folders.data, folders.config, std::move(encryptor));
        return trust.Describe(kind, id, hash);
      },
      folders, encryptor, kind, std::move(id), std::move(hash));
  base::OnceCallback<void(CodeDescription)> reply = base::BindOnce(&OnDescribed, window, std::move(still_wanted), encryptor, folders, std::move(finished));
  ReadRunner()->PostTaskAndReplyWithResult(FROM_HERE, std::move(describe), std::move(reply));
}

// What a listing found: the approvals a crash cut short were settled (file sequence); what could not be settled is said, and a mod in that state stays off.
void OnRecovered(base::OnceCallback<void(config::WaitingVersions)> done, Folders folders, scoped_refptr<os_crypt_async::Encryptor> encryptor, CodeRecovery recovery) {
  std::set<std::string> now(recovery.stuck_mods.begin(), recovery.stuck_mods.end());
  for (const std::string& id : now) ModsEngine::HoldOff(id);
  for (const std::string& id : StuckMods()) {
    if (!now.contains(id)) ModsEngine::ReleaseHold(id);
  }
  StuckMods() = now;
  const std::string problem = recovery.problems.empty() ? std::string() : recovery.problems.front();
  ReadRunner()->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](Folders folders, scoped_refptr<os_crypt_async::Encryptor> encryptor, std::string problem) {
            CodeTrust trust(folders.data, folders.config, std::move(encryptor));
            config::WaitingVersions waiting = trust.Waiting();
            if (!problem.empty()) {
              waiting.whole = false;
              waiting.note = waiting.note.empty() ? problem : problem + " " + waiting.note;
            }
            return waiting;
          },
          std::move(folders), std::move(encryptor), std::move(problem)),
      std::move(done));
}

}  // namespace

void ListCodeFromElsewhere(base::OnceCallback<void(config::WaitingVersions)> done) {
  keychain_retry::GetEncryptor(
      g_browser_process->os_crypt_async(), keychain_retry::Ask::kQuietly,
      base::BindOnce(
          [](base::OnceCallback<void(config::WaitingVersions)> done, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
            const Folders folders = FoldersNow();
            const scoped_refptr<base::SequencedTaskRunner> runner = FileRunner();
            if (!encryptor || !runner || folders.data.empty() || folders.config.empty()) {
              config::WaitingVersions none;
              none.whole = false;
              none.note = "The browser's keys or folders are not ready.";
              std::move(done).Run(std::move(none));
              return;
            }
            runner->PostTaskAndReplyWithResult(
                FROM_HERE,
                base::BindOnce(
                    [](Folders folders, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
                      CodeTrust trust(folders.data, folders.config, std::move(encryptor));
                      // An approval that a crash cut short is settled from its record the first time anything looks (the old copy comes back, or the new files are recorded).
                      return trust.RecoverTransactions();
                    },
                    folders, encryptor),
                base::BindOnce(&OnRecovered, std::move(done), folders, encryptor));
          },
          std::move(done)));
}

void ReviewCodeFromElsewhere(BrowserWindowInterface* window, config::CodeKind kind, const std::string& id, const std::string& hash, base::RepeatingCallback<bool()> still_wanted,
                             base::OnceCallback<void(std::string)> finished) {
  if (g_review_open) {
    std::move(finished).Run("Another review is open. Finish it first.");
    return;
  }
  g_review_open = true;
  // A person is waiting: the Keychain may be asked again.
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), keychain_retry::Ask::kAgain,
                               base::BindOnce(&OnEncryptorForReview, window->GetWeakPtr(), std::move(still_wanted), kind, id, hash, std::move(finished)));
}

}  // namespace crescent
