// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/code_trust_prompt.h"

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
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
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/common/chrome_paths.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/config_service.h"
#include "crescent/keychain_retry.h"
#include "crescent/mod_history_prompt.h"
#include "crescent/mods_engine.h"
#include "crescent/subtle_scroll.h"
#include "crescent/superboost_service.h"
#include "native/core/config/boost_files.h"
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

struct PromptLine {
  std::string text;
  bool fixed = false;  // a file's text
};

// What one window shows: the lines of the scrolling list, what stays under it, and the button that needs a person (none: only the one that closes).
struct PromptContent {
  PromptContent();
  PromptContent(const PromptContent&);
  PromptContent& operator=(const PromptContent&);
  ~PromptContent();
  void Add(std::string text, bool fixed = false) { lines.push_back({std::move(text), fixed}); }
  void AddFiles(const std::vector<config::ApprovalFileText>& files, size_t not_shown, const char* cut) {
    for (const config::ApprovalFileText& file : files) {
      Add(file.path + " - " + file.summary);
      if (!file.text.empty()) Add(file.text, /*fixed=*/true);
      if (file.cut) Add(cut);
    }
    if (not_shown > 0) Add("And " + std::to_string(not_shown) + " more files that are not shown here.");
  }
  std::u16string title;
  std::vector<PromptLine> lines;
  std::string after;
  std::string blocked;  // not empty: the button never works, and this says why
  bool must_read_to_end = false;
  bool can_read_to_end = true;
  std::u16string button;
  std::u16string close = u"Not now";
};
PromptContent::PromptContent() = default;
PromptContent::PromptContent(const PromptContent&) = default;
PromptContent& PromptContent::operator=(const PromptContent&) = default;
PromptContent::~PromptContent() = default;

class CodeTrustPromptView : public views::View, public views::WidgetObserver {
 public:
  // Exactly one of `approved` (code from elsewhere: the press makes the ApprovalClick) and `confirmed` (a mod's turn-on) is set, or neither, with no button.
  CodeTrustPromptView(const PromptContent& content, CodeTrustPrompt::Approved approved, base::OnceClosure confirmed, CodeTrustPrompt::Declined declined);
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
  base::OnceClosure confirmed_;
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

CodeTrustPromptView::CodeTrustPromptView(const PromptContent& content, CodeTrustPrompt::Approved approved, base::OnceClosure confirmed, CodeTrustPrompt::Declined declined)
    : must_read_to_end_(content.must_read_to_end),
      can_read_to_end_(content.can_read_to_end),
      blocked_(!content.blocked.empty()),
      mono_font_(std::vector<std::string>{"Menlo", "Consolas", "DejaVu Sans Mono", "Courier New"}, gfx::Font::NORMAL, 12, gfx::Font::Weight::NORMAL),
      approved_(std::move(approved)),
      confirmed_(std::move(confirmed)),
      declined_(std::move(declined)) {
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
  for (const PromptLine& line : content.lines) AddLine(list.get(), line.text, width, line.fixed ? &mono_font_ : nullptr, &clipped);
  list_ = scroll_->SetContents(std::move(list));
  if (clipped) blocked_ = true;

  if (!content.after.empty()) AddLine(this, content.after, inner);
  if (!content.button.empty() && blocked_) {
    AddLine(this, content.blocked.empty() ? std::string("Some of this text could not be shown whole, so it cannot be approved here.") : content.blocked, inner);
  } else if (!content.button.empty() && must_read_to_end_) {
    AddLine(this, can_read_to_end_ ? "Scroll to the end of the code to approve it." : "This is too long to be read here, so it cannot be approved.", inner);
  }

  auto* row = AddChildView(std::make_unique<views::View>());
  auto* row_layout = row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(8, 0, 0, 0), 8));
  row_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kEnd);
  if (!content.button.empty()) {
    approve_ = row->AddChildView(std::make_unique<ApproveButton>(base::BindRepeating(&CodeTrustPromptView::PressApprove, base::Unretained(this)), content.button));
  }
  auto* not_now = row->AddChildView(std::make_unique<views::MdTextButton>(base::BindRepeating(&CodeTrustPromptView::PressNotNow, base::Unretained(this)), content.close));
  not_now->SetStyle(ui::ButtonStyle::kProminent);  // the default
  not_now_ = not_now;
  if (!approve_) return;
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
  if (blocked_ || !approve_->GetEnabled() || (!approved_ && !confirmed_)) return;
  if (!guard_.TakesInput(control::PromptChoice::kOnce, (event.time_stamp() - base::TimeTicks()).InMilliseconds()) ||
      protector_.IsPossiblyUnintendedInteraction(event, /*allow_key_events=*/false)) {
    return;
  }
  // The text must have been seen to its end when the press happens, whatever the button's state says.
  if (must_read_to_end_ && !seen_end_ && !ReadToEnd()) return;
  CodeTrustPrompt::Approved approved = std::move(approved_);
  base::OnceClosure confirmed = std::move(confirmed_);
  declined_.Reset();
  GetWidget()->Close();
  if (approved) {
    std::move(approved).Run(ApprovalClick());
  } else {
    std::move(confirmed).Run();
  }
}

void CodeTrustPromptView::PressNotNow(const ui::Event&) {
  CodeTrustPrompt::Declined declined = std::move(declined_);
  approved_.Reset();
  confirmed_.Reset();
  GetWidget()->Close();
  if (declined) std::move(declined).Run();
}

namespace {

void ShowPromptDialog(BrowserWindowInterface* window, const PromptContent& content, CodeTrustPrompt::Approved approved, base::OnceClosure confirmed,
                      CodeTrustPrompt::Declined declined) {
  auto dialog = std::make_unique<views::DialogDelegate>();
  dialog->SetTitle(content.title);
  dialog->SetModalType(ui::mojom::ModalType::kWindow);
  dialog->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  // Nothing in the dialog is its default button, so Return presses only what has the keyboard, and never Approve.
  dialog->SetDefaultButton(static_cast<int>(ui::mojom::DialogButton::kNone));
  dialog->SetShowCloseButton(false);
  CodeTrustPromptView* view =
      dialog->SetContentsView(std::make_unique<CodeTrustPromptView>(content, std::move(approved), std::move(confirmed), std::move(declined)));
  dialog->SetInitiallyFocusedView(view->not_now());
  // The owner deletes itself when the widget is destroyed (see DialogOwner).
  DialogOwner* owner = new DialogOwner(std::move(dialog));
  views::Widget* widget = constrained_window::CreateBrowserModalDialogViews(owner->dialog(), window->GetWindow()->GetNativeWindow());
  owner->Own(widget);
  view->Watch(widget);
  widget->Show();
  view->Look();
}

// What the approval window says of one version from elsewhere.
PromptContent ContentOf(const CodeDescription& description) {
  const config::ApprovalView& view = description.view;
  PromptContent content;
  content.title = base::UTF8ToUTF16(view.title);
  content.button = u"Approve";
  content.after = view.after_line;
  content.blocked = view.blocked;
  content.must_read_to_end = view.must_read_to_end;
  content.can_read_to_end = view.can_read_to_end;
  content.Add(view.kind_line);
  if (!view.runs_inside.empty()) content.Add(view.runs_inside);
  content.Add(view.from_line);
  content.Add(view.signature_line);
  content.Add(view.version_line);
  if (!view.replaces_line.empty()) content.Add(view.replaces_line);
  if (!view.prompt.asks.empty()) {
    content.Add("It asks for:");
    for (const config::CodeAsk& ask : view.prompt.asks) content.Add("  " + AskLine(ask));
  } else {
    content.Add("It asks for nothing beyond running.");
  }
  for (const config::CodeAsk& ask : view.prompt.no_longer) content.Add("No longer asks for: " + (ask.text.empty() ? ask.name : ask.text));
  for (const std::string& change : view.prompt.match_changes) content.Add(change);
  content.AddFiles(view.files, view.files_not_shown, "(The rest of this file is not shown, so this cannot be approved here.)");
  return content;
}

}  // namespace

// static
void CodeTrustPrompt::Show(BrowserWindowInterface* window, const CodeDescription& description, Approved approved, Declined declined) {
  ShowPromptDialog(window, ContentOf(description), std::move(approved), base::OnceClosure(), std::move(declined));
}

// ---- The glue ----

namespace {

bool g_review_open = false;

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

// Who is told that what waits may be another list now (AddQuarantineChangedCallback). UI thread.
base::RepeatingClosureList& QuarantineListeners() {
  static base::NoDestructor<base::RepeatingClosureList> listeners;
  return *listeners;
}

// Reads one waiting version and shows it; `note` is why it is shown once more, or empty. The caller holds the one review.
void StartReview(base::WeakPtr<BrowserWindowInterface> window, config::CodeKind kind, std::string id, std::string hash, base::RepeatingCallback<bool()> still_wanted,
                 std::string note, base::OnceCallback<void(std::string)> finished);

// What the person was asked about when they pressed Approve.
struct Asked {
  Asked();
  Asked(const Asked&);
  Asked& operator=(const Asked&);
  ~Asked();
  base::WeakPtr<BrowserWindowInterface> window;
  base::RepeatingCallback<bool()> still_wanted;
  config::CodeKind kind = config::CodeKind::kMod;
  std::string id;
  std::string hash;
  config::CodeOrigin origin;
  std::string title;
  // The Profile of the window the click was in, and its switch-off mark then (superboost_service.h), for an approved boost's Scripts switch.
  base::WeakPtr<Profile> profile;
  int off_mark = 0;
};
Asked::Asked() = default;
Asked::Asked(const Asked&) = default;
Asked& Asked::operator=(const Asked&) = default;
Asked::~Asked() = default;

// What the person approved of a boost, for its Scripts switch.
struct ApprovedBoost {
  ApprovedBoost();
  ApprovedBoost(const ApprovedBoost&);
  ApprovedBoost& operator=(const ApprovedBoost&);
  ~ApprovedBoost();
  std::optional<std::string> toml;
  std::optional<std::string> script;
};
ApprovedBoost::ApprovedBoost() = default;
ApprovedBoost::ApprovedBoost(const ApprovedBoost&) = default;
ApprovedBoost& ApprovedBoost::operator=(const ApprovedBoost&) = default;
ApprovedBoost::~ApprovedBoost() = default;

using Done = base::OnceCallback<void(config::ApprovalOutcome, ApprovedBoost)>;

// On the UI thread, when the approval ended in any way: the hold of the approval ends (the one of a record that is left does not), and the person is told. A version that now says
// another origin than the one shown is shown again.
void OnApproved(Asked asked, base::OnceCallback<void(std::string)> finished, config::ApprovalOutcome outcome, ApprovedBoost boost) {
  const bool is_mod = asked.kind == config::CodeKind::kMod;
  if (is_mod) ModsEngine::ReleaseHold(asked.id, outcome.record_left);
  QuarantineListeners().Notify();
  if (outcome.ok && asked.kind == config::CodeKind::kBoost && asked.profile) {
    if (SuperBoostService* service = SuperBoostServiceFactory::GetForProfile(asked.profile.get())) {
      service->ApproveScriptsFromElsewhere(asked.id, boost.toml, boost.script, asked.off_mark);
    }
  }
  if (outcome.origin_changed && asked.window && asked.still_wanted.Run()) {
    StartReview(std::move(asked.window), asked.kind, std::move(asked.id), std::move(asked.hash), std::move(asked.still_wanted), outcome.error, std::move(finished));
    return;
  }
  FinishReview(std::move(finished), OutcomeText(outcome, asked.title, is_mod));
}

// On the file sequence: settles an approval left over for this item, installs, records.
void FinishNow(Folders folders, scoped_refptr<os_crypt_async::Encryptor> encryptor, config::CodeKind kind, std::string id, PreparedApproval prepared, Done done) {
  CodeTrust trust(folders.data, folders.config, std::move(encryptor));
  ApprovedBoost boost;
  boost.toml = prepared.File(config::kBoostFileName);
  boost.script = prepared.File(config::kBoostScriptFileName);
  config::ApprovalOutcome outcome = trust.Finish(std::move(prepared), base::Time::Now());
  // Finish says ok when the files are in place, also if the approval could not be recorded yet. A script is switched on only for one that is on record.
  if (boost.script && outcome.ok && trust.StateOf(kind, id) != CodeTrust::State::kApproved) {
    boost = ApprovedBoost();
    outcome.note += (outcome.note.empty() ? "" : " ") + std::string("Its Scripts switch was not turned on.");
  }
  std::move(done).Run(std::move(outcome), std::move(boost));
}

// On the read sequence: the click is a person's, the version is read from quarantine and built again (the hash); then the install goes to the file sequence.
// `files` was taken on the UI thread: the config service, which has it, may be gone by the time this runs.
void PrepareNow(scoped_refptr<base::SequencedTaskRunner> files, Folders folders, scoped_refptr<os_crypt_async::Encryptor> encryptor, config::CodeKind kind, std::string id,
                std::string hash, config::CodeOrigin origin, ApprovalClick click, Done done) {
  CodeTrust trust(folders.data, folders.config, encryptor);
  PreparedApproval prepared = trust.Prepare(std::move(click), kind, id, hash, origin);
  auto answer = base::SplitOnceCallback(std::move(done));
  if (!files->PostTask(FROM_HERE, base::BindOnce(&FinishNow, std::move(folders), std::move(encryptor), kind, std::move(id), std::move(prepared), std::move(answer.first)))) {
    config::ApprovalOutcome closing;
    closing.error = "The browser is closing.";
    closing.record_left = true;  // nothing looked, so nothing says there is none
    std::move(answer.second).Run(std::move(closing), ApprovedBoost());
  }
}

using FinishedHolder = base::RefCountedData<base::OnceCallback<void(std::string)>>;

void StartApproval(scoped_refptr<FinishedHolder> shared, scoped_refptr<os_crypt_async::Encryptor> encryptor, Folders folders, Asked asked, ApprovalClick click) {
  const scoped_refptr<base::SequencedTaskRunner> files = FileRunner();
  if (!files) {
    FinishReview(std::move(shared->data), "Nothing was changed. The browser is closing.");
    return;
  }
  const config::CodeKind kind = asked.kind;
  std::string id = asked.id;
  // Where the script is switched on: the Profile of this click, if the window is still there and that Profile runs boosts.
  if (kind == config::CodeKind::kBoost && asked.window) {
    Profile* const profile = asked.window->GetProfile();
    if (SuperBoostService* service = SuperBoostServiceFactory::GetForProfile(profile)) {
      asked.profile = profile->GetWeakPtr();
      asked.off_mark = service->ScriptsOffMark(id);
    }
  }
  std::string hash = asked.hash;
  config::CodeOrigin origin = asked.origin;
  // A mod that is on in a Profile (an identical copy, say) is a new decision: it is turned off in every Profile, and kept off while this is under way, before anything is
  // published. When the approval does not go through, it stays off.
  if (kind == config::CodeKind::kMod) ModsEngine::HoldOff(id);
  auto reply = base::BindPostTaskToCurrentDefault(base::BindOnce(&OnApproved, std::move(asked), std::move(shared->data)));
  ReadRunner()->PostTask(FROM_HERE, base::BindOnce(&PrepareNow, files, std::move(folders), std::move(encryptor), kind, std::move(id), std::move(hash), std::move(origin), std::move(click),
                                                   std::move(reply)));
}

// The engine of the window's Profile; null for a Private or Guest window.
ModsEngine* EngineOf(BrowserWindowInterface* window) {
  Profile* const profile = window->GetProfile();
  return profile->IsRegularProfile() ? ModsEngine::ForProfile(profile->GetPath()) : nullptr;
}

void OnDescribed(base::WeakPtr<BrowserWindowInterface> window, base::RepeatingCallback<bool()> still_wanted, scoped_refptr<os_crypt_async::Encryptor> encryptor, Folders folders,
                 std::string note, base::OnceCallback<void(std::string)> finished, CodeDescription description) {
  if (!window || !still_wanted.Run()) {
    // Whoever asked has gone: nothing is shown.
    FinishReview(std::move(finished), "Nothing was changed.");
    return;
  }
  if (!description.ok) {
    FinishReview(std::move(finished), "Nothing was changed. " + description.error);
    return;
  }
  Asked asked;
  asked.window = window;
  asked.still_wanted = still_wanted;
  asked.kind = description.kind;
  asked.id = description.id;
  asked.hash = description.hash;
  asked.origin = description.origin;
  asked.title = description.view.title;
  const config::CodeKind kind = asked.kind;
  const std::string id = asked.id;
  if (!note.empty()) description.view.replaces_line = note + (description.view.replaces_line.empty() ? "" : " ") + description.view.replaces_line;
  // A mod of this id that is on in this Profile is replaced by what is approved here, and the person is told before they press.
  if (kind == config::CodeKind::kMod) {
    const ModsEngine* const engine = EngineOf(window.get());
    const ModStatus* const status = engine ? engine->StatusOf(id) : nullptr;
    if (status && status->on) {
      description.view.replaces_line += std::string(description.view.replaces_line.empty() ? "" : " ") +
                                        "A mod with this id is on in this Profile. This replaces it, it is turned off, and when you turn it on again it has that mod's stored data.";
    }
  }
  // Both answers share `finished`: the one that runs takes it.
  auto shared = base::MakeRefCounted<FinishedHolder>(std::move(finished));
  auto approved = base::BindOnce(&StartApproval, shared, std::move(encryptor), std::move(folders), std::move(asked));
  auto declined = base::BindOnce([](scoped_refptr<FinishedHolder> shared) { FinishReview(std::move(shared->data), "Nothing was changed."); }, shared);
  CodeTrustPrompt::Show(window.get(), description, std::move(approved), std::move(declined));
}

void OnEncryptorForReview(base::WeakPtr<BrowserWindowInterface> window, base::RepeatingCallback<bool()> still_wanted, config::CodeKind kind, std::string id, std::string hash,
                          std::string note, base::OnceCallback<void(std::string)> finished, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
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
  base::OnceCallback<void(CodeDescription)> reply = base::BindOnce(&OnDescribed, window, std::move(still_wanted), encryptor, folders, std::move(note), std::move(finished));
  ReadRunner()->PostTaskAndReplyWithResult(FROM_HERE, std::move(describe), std::move(reply));
}

void StartReview(base::WeakPtr<BrowserWindowInterface> window, config::CodeKind kind, std::string id, std::string hash, base::RepeatingCallback<bool()> still_wanted,
                 std::string note, base::OnceCallback<void(std::string)> finished) {
  // A person is waiting: the Keychain may be asked again.
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), keychain_retry::Ask::kAgain,
                               base::BindOnce(&OnEncryptorForReview, std::move(window), std::move(still_wanted), kind, std::move(id), std::move(hash), std::move(note), std::move(finished)));
}

// What a listing found: the approvals a crash cut short were settled (file sequence); what could not be settled is said, and a mod in that state stays off.
void OnRecovered(base::OnceCallback<void(config::WaitingVersions)> done, Folders folders, scoped_refptr<os_crypt_async::Encryptor> encryptor, CodeRecovery recovery) {
  ModsEngine::SettleHolds(recovery.stuck_mods, recovery.whole);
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

base::CallbackListSubscription AddQuarantineChangedCallback(base::RepeatingClosure callback) {
  return QuarantineListeners().Add(std::move(callback));
}

void NotifyQuarantineChanged() { QuarantineListeners().Notify(); }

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
  StartReview(window->GetWeakPtr(), kind, id, hash, std::move(still_wanted), std::string(), std::move(finished));
}

// ---- Mods ----

namespace {

// Fetches run one after another, away from the listing and the review: a slow repository holds up only the next one.
scoped_refptr<base::SequencedTaskRunner> FetchRunner() {
  static base::NoDestructor<scoped_refptr<base::SequencedTaskRunner>> runner(
      base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN}));
  return *runner;
}

// The press on Turn on. The engine reads the mod again and takes only the hash that was shown.
void TurnOnShown(base::WeakPtr<BrowserWindowInterface> window, std::string mod_id, std::string hash, std::vector<std::string> stored, base::OnceCallback<void(std::string)> finished) {
  g_review_open = false;
  ModsEngine* const engine = window ? EngineOf(window.get()) : nullptr;
  if (!engine) {
    std::move(finished).Run("Nothing was changed. Mods do not run in this window.");
    return;
  }
  engine->TurnOn(mod_id, hash, std::move(stored), base::BindOnce(
                                   [](std::string id, base::OnceCallback<void(std::string)> reply, bool ok, const std::string& refusal) {
                                     std::move(reply).Run(ok ? "Turned on: " + id + "." : "Nothing was turned on. " + refusal);
                                   },
                                   mod_id, std::move(finished)));
}

void OnTurnOnRead(base::WeakPtr<BrowserWindowInterface> window, base::RepeatingCallback<bool()> still_wanted, std::string mod_id,
                  base::OnceCallback<void(std::string)> finished, config::ModTurnOnView view) {
  if (!window || !still_wanted.Run()) {
    FinishReview(std::move(finished), "Nothing was changed.");
    return;
  }
  if (!view.ok) {
    FinishReview(std::move(finished), "Nothing was changed. " + view.error);
    return;
  }
  PromptContent content;
  content.title = base::UTF8ToUTF16(view.title);
  content.button = u"Turn on";
  content.close = u"Cancel";
  content.after = "Only in this Profile. You can turn it off here at any time.";
  content.Add(view.kind_line);
  if (!view.replaces_line.empty()) content.Add(view.replaces_line);
  if (!view.history.empty()) {
    content.Add("The strongest thing it asks for: your browsing history.");
    for (const std::string& line : view.history) content.Add("  " + line);
    content.Add("A mod is a program: Crescent cannot promise what it does with what it reads. Nothing is read until you allow it when it first asks.");
  }
  content.Add(view.can.empty() ? "As soon as it is on it asks for nothing beyond running." : "As soon as it is on it can:");
  for (const std::string& line : view.can) content.Add("  " + line);
  if (!view.later.empty()) {
    content.Add("It can ask you for more later, when it first needs it:");
    for (const std::string& line : view.later) content.Add("  " + line);
  }
  if (!view.not_given.empty()) {
    content.Add("It would also like this, which this version of Crescent never gives:");
    for (const std::string& line : view.not_given) content.Add("  " + line);
  }
  auto shared = base::MakeRefCounted<FinishedHolder>(std::move(finished));
  auto confirmed = base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window, std::string id, std::string hash, std::vector<std::string> stored,
                                     scoped_refptr<FinishedHolder> shared) {
    TurnOnShown(std::move(window), std::move(id), std::move(hash), std::move(stored), std::move(shared->data));
  }, window, mod_id, view.hash, view.stored, shared);
  auto declined = base::BindOnce([](scoped_refptr<FinishedHolder> shared) { FinishReview(std::move(shared->data), "Nothing was changed."); }, shared);
  ShowPromptDialog(window.get(), content, CodeTrustPrompt::Approved(), std::move(confirmed), std::move(declined));
}

void OnFilesRead(base::WeakPtr<BrowserWindowInterface> window, base::RepeatingCallback<bool()> still_wanted, base::OnceCallback<void(std::string)> finished, ModFilesView files) {
  if (!window || !still_wanted.Run() || !files.ok) {
    FinishReview(std::move(finished), files.ok ? std::string() : files.error);
    return;
  }
  PromptContent content;
  content.title = base::UTF8ToUTF16("The files of " + files.name);
  content.close = u"Close";
  content.AddFiles(files.files, files.files_not_shown, "(The rest of this file is not shown here.)");
  auto declined = base::BindOnce([](base::OnceCallback<void(std::string)> reply) { FinishReview(std::move(reply), std::string()); }, std::move(finished));
  ShowPromptDialog(window.get(), content, CodeTrustPrompt::Approved(), base::OnceClosure(), std::move(declined));
}

}  // namespace

bool AskForModHistory(BrowserWindowInterface* window, const std::string& mod_id, const std::string& content_hash, uint64_t turn_on, const std::string& name,
                      const std::vector<std::string>& optional, const std::vector<std::string>& hosts) {
  const config::ModHistoryAsk ask = config::BuildHistoryAsk(name, optional, hosts);
  if (g_review_open || ask.permissions.empty() || !window || !EngineOf(window)) return false;
  g_review_open = true;
  PromptContent content;
  content.title = base::UTF8ToUTF16(ask.title);
  content.button = u"Allow";
  content.close = u"Don\u2019t allow";
  for (const std::string& line : ask.lines) content.Add(line);
  auto confirmed = base::BindOnce(
      [](base::WeakPtr<BrowserWindowInterface> window, std::string id, std::string hash, uint64_t turn_on, std::vector<std::string> permissions) {
        g_review_open = false;
        // The engine refuses when the mod is off by now, runs other content, or was turned off and on since the question.
        if (ModsEngine* const engine = window ? EngineOf(window.get()) : nullptr) engine->GrantHistory(id, hash, turn_on, permissions);
      },
      window->GetWeakPtr(), mod_id, content_hash, turn_on, ask.permissions);
  ShowPromptDialog(window, content, CodeTrustPrompt::Approved(), std::move(confirmed), base::BindOnce([]() { g_review_open = false; }));
  return true;
}

void AddModFromElsewhere(ModAddRequest request, base::OnceCallback<void(ModAddResult)> done) {
  // Nobody is at the browser to answer a Keychain prompt: ask quietly.
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), keychain_retry::Ask::kQuietly,
                               base::BindOnce(
                                   [](ModAddRequest request, base::OnceCallback<void(ModAddResult)> done, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
                                     const Folders folders = FoldersNow();
                                     if (!encryptor || folders.data.empty() || folders.config.empty()) {
                                       ModAddResult result;
                                       result.error = "The browser's keys or folders are not ready.";
                                       std::move(done).Run(std::move(result));
                                       return;
                                     }
                                     request.data_folder = folders.data;
                                     request.config_folder = folders.config;
                                     // Whatever came of it, what waits may be another list now.
                                     base::OnceCallback<void(ModAddResult)> reply = base::BindOnce(
                                         [](base::OnceCallback<void(ModAddResult)> done, ModAddResult result) {
                                           QuarantineListeners().Notify();
                                           std::move(done).Run(std::move(result));
                                         },
                                         std::move(done));
                                     FetchRunner()->PostTaskAndReplyWithResult(
                                         FROM_HERE, base::BindOnce(&AddModToQuarantine, std::move(request), std::move(encryptor), ModFetchOptions()), std::move(reply));
                                   },
                                   std::move(request), std::move(done)));
}

void ReviewModTurnOn(BrowserWindowInterface* window, const std::string& mod_id, base::RepeatingCallback<bool()> still_wanted, base::OnceCallback<void(std::string)> finished) {
  if (g_review_open) {
    std::move(finished).Run("Another review is open. Finish it first.");
    return;
  }
  ModsEngine* const engine = EngineOf(window);
  const Folders folders = FoldersNow();
  if (!engine || folders.config.empty()) {
    std::move(finished).Run("Nothing was changed. Mods do not run in this window.");
    return;
  }
  g_review_open = true;
  ReadRunner()->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadTurnOnView, folders.config, mod_id, engine->RecordOf(mod_id), engine->StoredGrantsOf(mod_id)),
                                           base::BindOnce(&OnTurnOnRead, window->GetWeakPtr(), std::move(still_wanted), mod_id, std::move(finished)));
}

void ShowModFiles(BrowserWindowInterface* window, const std::string& mod_id, base::RepeatingCallback<bool()> still_wanted, base::OnceCallback<void(std::string)> finished) {
  if (g_review_open) {
    std::move(finished).Run("Another review is open. Finish it first.");
    return;
  }
  const Folders folders = FoldersNow();
  if (folders.config.empty()) {
    std::move(finished).Run("The config folder is not ready.");
    return;
  }
  g_review_open = true;
  ReadRunner()->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&ReadModFiles, folders.config, mod_id),
                                           base::BindOnce(&OnFilesRead, window->GetWeakPtr(), std::move(still_wanted), std::move(finished)));
}

}  // namespace crescent
