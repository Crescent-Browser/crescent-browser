// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/row_rename.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "cc/paint/paint_flags.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/render_text.h"
#include "ui/gfx/geometry/rect_f.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/functional/callback_helpers.h"
#include "base/scoped_multi_source_observation.h"
#include "base/scoped_observation.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_ui_controller/browser_ui_controller.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_change_type.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "crescent/row_rename_policy.h"
#include "crescent/window_pins.h"
#include "crescent/workspace_commands.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/events/event.h"
#include "ui/events/event_observer.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/range/range.h"
#include "ui/gfx/text_utils.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/border.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/event_monitor.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/layout/fill_layout.h"
#include "ui/views/view.h"
#include "ui/views/view_observer.h"
#include "ui/views/view_tracker.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/native_widget_private.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>
#include <commctrl.h>

#include "ui/views/win/hwnd_util.h"
#endif

namespace crescent {
namespace {

// A field narrower than this is no use (the collapsed sidebar's rows).
constexpr int kMinFieldWidth = 40;
// How long a field waits for a row to be made again before it saves what was typed.
constexpr base::TimeDelta kWaitForRow = base::Milliseconds(800);
constexpr base::TimeDelta kRetryAttach = base::Milliseconds(40);
constexpr int kAttachTries = 20;
// How long the row of a new folder may take to come (the sidebar builds its rows again, a card its list).
constexpr base::TimeDelta kWaitForNewRow = base::Milliseconds(1600);
// How often in a second a field takes the keyboard back from the page at once. After that it waits a moment before it does again (two that never give in
// would keep the browser busy); it never gives up, and nothing is saved by it.
constexpr int kMostTakenBack = 20;
constexpr base::TimeDelta kTakeBackPause = base::Milliseconds(300);
// How far the field's faint fill reaches beyond its text.
constexpr int kPadX = 4;
constexpr int kPadY = 3;

std::vector<RenameRow*>& Rows() {
  static base::NoDestructor<std::vector<RenameRow*>> rows;
  return *rows;
}

// The name a row shows for `tab`: its own name, else the page's title (ShownTitle).
std::u16string ShownName(tabs::TabInterface* tab) {
  content::WebContents* contents = tab ? tab->GetContents() : nullptr;
  if (!contents) return std::u16string();
  return ShownTitle(contents);
}

// The text field.
class RenameField : public views::Textfield {
  METADATA_HEADER(RenameField, views::Textfield)

 public:
  void set_blurred(base::RepeatingClosure blurred) { blurred_ = std::move(blurred); }
  // The row's own text colour: the text, and the selection (the colour at about 30 % behind its text) are made from it, so they show on any row colour,
  // theme, active or not. (The caret takes the text colour the field's colour id gives, which is the row's.)
  void SetInk(SkColor ink) {
    ink_ = ink;
    ApplyLook();
  }
  void OnThemeChanged() override {
    views::Textfield::OnThemeChanged();
    ApplyLook();
  }
  // What the field says in grey while it is empty (the name a folder keeps without one of its own). Painted here, in the row's own ink: a card of the
  // Spaces page has other colours than its window.
  void SetGhost(const std::u16string& ghost) { ghost_ = ghost; }
  void OnPaint(gfx::Canvas* canvas) override {
    if (!ghost_.empty() && GetText().empty())
      canvas->DrawStringRectWithFlags(ghost_, GetFontList(), SkColorSetA(ink_, 0x80), GetContentsBounds(),
                                      gfx::Canvas::DefaultCanvasTextAlignment() | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    views::Textfield::OnPaint(canvas);
  }
  // Tab is the field's own key: it ends the rename (Session::HandleKeyEvent) and moves no focus.
  bool SkipDefaultKeyEventProcessing(const ui::KeyEvent& event) override {
    return event.key_code() == ui::VKEY_TAB || views::Textfield::SkipDefaultKeyEventProcessing(event);
  }
  // The next press goes on the clicks that opened the field (a triple click, or a click and a double click right after it): it puts no caret into the
  // name, which stays selected for the first letter to replace.
  void set_ignore_press(bool ignore) { ignore_press_ = ignore; }
  bool OnMousePressed(const ui::MouseEvent& event) override {
    ignored_ = ignore_press_;
    return ignored_ || views::Textfield::OnMousePressed(event);
  }
  bool OnMouseDragged(const ui::MouseEvent& event) override { return ignored_ || views::Textfield::OnMouseDragged(event); }
  void OnMouseReleased(const ui::MouseEvent& event) override {
    if (!ignored_) views::Textfield::OnMouseReleased(event);
  }
  void OnBlur() override {
    views::Textfield::OnBlur();
    if (blurred_) blurred_.Run();
  }

 private:
  void ApplyLook() {
    if (ink_ == SK_ColorTRANSPARENT) return;
    gfx::RenderText* text = GetRenderText();
    text->SetColor(ink_);
    text->set_selection_color(ink_);
    text->set_selection_background_focused_color(SkColorSetA(ink_, 0x4D));
    SchedulePaint();
  }
  base::RepeatingClosure blurred_;
  bool ignore_press_ = false;
  bool ignored_ = false;  // the press going on is such a one
  std::u16string ghost_;
  SkColor ink_ = SK_ColorTRANSPARENT;
};
BEGIN_METADATA(RenameField)
END_METADATA

// The field's parent in the row. A key the field does not use goes up to its parent, and the rows and lists above would act on it (Space
// opens the row, arrows select another one): this takes every key that is left, so nothing reaches the list while the field is there.
//
// A typed letter is such a key: the input method sends it round as a key first and puts it into the field after that, when nobody has used
// it. On macOS "used" is any handled event, so the letter is put into the field here; on Windows and Linux only an event whose propagation
// was stopped (what OnKeyPressed returning true does) counts, so it is marked handled, which ends its way up and lets the letter in.
class RenameHost : public views::View {
  METADATA_HEADER(RenameHost, views::View)

 public:
  RenameHost() {
    SetLayoutManager(std::make_unique<views::FillLayout>());
    field_ = AddChildView(std::make_unique<RenameField>());
  }
  RenameField* field() { return field_; }
  // A faint rounded fill from the row's text colour, so the field reads as part of the row and shows on every row colour.
  void SetInk(SkColor ink) {
    ink_ = ink;
    field_->SetInk(ink);
    SchedulePaint();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    if (ink_ == SK_ColorTRANSPARENT) return;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(ink_, 0x24));
    canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), 4.5f, flags);
  }
  void OnKeyEvent(ui::KeyEvent* event) override {
#if BUILDFLAG(IS_MAC)
    if (event->is_char()) field_->InsertChar(*event);
#endif
    event->SetHandled();
  }

 private:
  raw_ptr<RenameField> field_ = nullptr;
  SkColor ink_ = SK_ColorTRANSPARENT;
};
BEGIN_METADATA(RenameHost)
END_METADATA

// Gives `browser`'s page in front the keyboard: now when its window is the active one, else when the person comes back to it. (Focusing a page of a
// window that is not active would bring that window to the front.)
void GiveKeyboardToPage(BrowserWindowInterface* browser) {
  BrowserView* const view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (!view || !view->GetWidget()) return;
  if (view->GetWidget()->IsActive()) {
    if (content::WebContents* page = view->GetActiveWebContents()) page->Focus();
  } else {
    view->GetFocusManager()->SetStoredFocusView(view->GetActiveContentsWebView());
  }
}

// The key that ended the last rename, until it is let go or its window loses the keyboard, which then hears no more of it (EndedRename in row_rename.h).
class EndKey : public views::WidgetObserver {
 public:
  static EndKey& Get() {
    static base::NoDestructor<EndKey> key;
    return *key;
  }
  void Remember(ui::KeyboardCode key, views::Widget* widget) {
    key_ = key;
    window_.Reset();
    window_.Observe(widget);
  }
  void Forget() {
    key_ = ui::VKEY_UNKNOWN;
    window_.Reset();
  }
  ui::KeyboardCode key() const { return key_; }
  void OnWidgetActivationChanged(views::Widget*, bool active) override {
    if (!active) Forget();
  }
  void OnWidgetDestroying(views::Widget*) override { Forget(); }

 private:
  ui::KeyboardCode key_ = ui::VKEY_UNKNOWN;
  base::ScopedObservation<views::Widget, views::WidgetObserver> window_{this};
};

// The mouse button, or the finger, that a press or a release is of.
int PresserOf(const ui::Event& event) {
  return event.IsTouchEvent() ? -1 - event.AsTouchEvent()->pointer_details().id : event.AsMouseEvent()->changed_button_flags();
}

// Keeps the folders' rows as they are from a press of the mouse until its release has done its work: the name just saved has the rows of a folder with a
// sort rule made again, and a click on one of them would lose the row it began on. In every window: each one of the Profile shows the folder, and the
// press may be in another one than the field. It ends itself.
class RowsHeldForClick : public ui::EventObserver {
 public:
  // `by`: whose press it is (PresserOf).
  static void Begin(views::Widget* widget, int by) { Current() = std::make_unique<RowsHeldForClick>(widget, by); }
  RowsHeldForClick(views::Widget* widget, int by)
      : widget_(widget->GetWeakPtr()), by_(by),
        monitor_(views::EventMonitor::CreateApplicationMonitor(this, widget->GetNativeWindow(), {ui::EventType::kMouseReleased, ui::EventType::kTouchReleased})) {
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([this](BrowserWindowInterface* browser) {
      held_.push_back(HoldFolderRows(browser));
      return true;
    });
    // (a release the app is not told of, as after a drag of the window)
    look_.Start(FROM_HERE, base::Milliseconds(500), base::BindRepeating(&RowsHeldForClick::Look, base::Unretained(this)));
  }
  void OnEvent(const ui::Event& event) override {
    if (PresserOf(event) != by_) return;
    // This is told before the release does its work: after it.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&RowsHeldForClick::End, weak_.GetWeakPtr()));
  }

 private:
  static std::unique_ptr<RowsHeldForClick>& Current() {
    static base::NoDestructor<std::unique_ptr<RowsHeldForClick>> current;
    return *current;
  }
  void Look() {
    if (!widget_ || !widget_->native_widget_private()->IsMouseButtonDown()) End();
  }
  void End() { Current().reset(); }

  const base::WeakPtr<views::Widget> widget_;
  const int by_;
  std::vector<base::ScopedClosureRunner> held_;
  const std::unique_ptr<views::EventMonitor> monitor_;
  base::RepeatingTimer look_;
  base::WeakPtrFactory<RowsHeldForClick> weak_{this};
};

class Session;
std::unique_ptr<Session>& CurrentSession() {
  static base::NoDestructor<std::unique_ptr<Session>> session;
  return *session;
}

// Tells about every press of the mouse or a finger in one window, before the press does its own work, and in the app's other windows, just after. Most
// of the sidebar, the page bar and the window's title bar take no keyboard focus, so a click there takes none from the field, and a page that has the
// keyboard already tells nobody of a click in it: the focus cannot say that the person went elsewhere.
class PressWatch {
 public:
  struct Press {
    gfx::Point where;  // in the window's coordinates
    int click = 1;     // which one of a double or triple click
    int by = 0;        // the button or finger (PresserOf)
  };
  using Told = base::RepeatingCallback<void(const Press&)>;
  PressWatch(views::Widget* widget, Told here, Told elsewhere)
      : here_(std::move(here)), elsewhere_(std::move(elsewhere)),
        window_(this), app_(this),
        window_monitor_(views::EventMonitor::CreateWindowMonitor(&window_, widget->GetNativeWindow(), kPresses)),
        app_monitor_(views::EventMonitor::CreateApplicationMonitor(&app_, widget->GetNativeWindow(), kPresses)) {}

 private:
  static constexpr ui::EventTypeSet kPresses = {ui::EventType::kMousePressed, ui::EventType::kTouchPressed};

  class InWindow : public ui::EventObserver {
   public:
    explicit InWindow(PressWatch* watch) : watch_(watch) {}
    void OnEvent(const ui::Event& event) override {
      ++watch_->here_count_;
      watch_->here_.Run(PressOf(event));
    }

   private:
    const raw_ptr<PressWatch> watch_;
  };
  // Every press in the app, those of the window too (before or after it is told of them): one the window did not have is elsewhere.
  class InApp : public ui::EventObserver {
   public:
    explicit InApp(PressWatch* watch) : watch_(watch) {}
    void OnEvent(const ui::Event& event) override {
      ++watch_->app_count_;
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PressWatch::Compare, watch_->weak_.GetWeakPtr(), PressOf(event)));
    }

   private:
    const raw_ptr<PressWatch> watch_;
  };
  static Press PressOf(const ui::Event& event) {
    return {event.AsLocatedEvent()->root_location(), event.IsMouseEvent() ? event.AsMouseEvent()->GetClickCount() : 1, PresserOf(event)};
  }
  void Compare(const Press& press) {
    if (app_count_ != here_count_) elsewhere_.Run(press);
  }

  const Told here_;
  const Told elsewhere_;
  int here_count_ = 0, app_count_ = 0;
  InWindow window_;
  InApp app_;
  std::unique_ptr<views::EventMonitor> window_monitor_, app_monitor_;
  base::WeakPtrFactory<PressWatch> weak_{this};
};

// The browser window `widget` is.
BrowserWindowInterface* BrowserOf(views::Widget* widget) {
  BrowserView* const view = widget ? BrowserView::GetBrowserViewForNativeWindow(widget->GetNativeWindow()) : nullptr;
  return view ? view->browser() : nullptr;
}

// One rename: the tab (or the new folder), the text so far, and the row the field is on now (none for a moment while the row is made again).
class Session : public views::TextfieldController, public views::ViewObserver, public views::WidgetObserver {
 public:
  // `clicked`: a double click opened it, and more presses of the same clicks may come.
  Session(tabs::TabInterface* tab, bool clicked) : tab_(tab->GetWeakPtr()), initial_(ShownName(tab)), draft_(initial_), opening_clicks_(clicked) {
    selection_ = gfx::Range(0, static_cast<uint32_t>(draft_.size()));
  }

  // A folder that was just made, named on its row in `window`: it begins with no text.
  Session(Profile* profile, const std::string& folder, views::Widget* window, base::RepeatingClosure reveal)
      : folder_(folder), profile_(profile->GetWeakPtr()), folder_window_(window->GetWeakPtr()), reveal_(std::move(reveal)), opening_clicks_(false) {}
  // Looks for the folder's row until it is there. Without one the folder keeps the name it was made with.
  void WaitForRow() {
    orphan_timer_.Start(FROM_HERE, kWaitForNewRow, base::BindOnce(&Session::NoRow, weak_.GetWeakPtr()));
    TryAttach(static_cast<int>(kWaitForNewRow / kRetryAttach));
  }

  // Whether `row` is the one of what is being renamed.
  bool IsOf(RenameRow* row) const {
    if (folder_.empty()) return tab_ && row->RenameTab() == tab_.get();
    views::View* view = row->RenameView();
    return profile_ && row->RenameFolder() == folder_ && view && view->GetWidget() && folder_window_ &&
           view->GetWidget()->GetPrimaryWindowWidget() == folder_window_.get();
  }

  tabs::TabInterface* tab() const { return tab_.get(); }
  bool has_field() const { return field_.view() != nullptr; }

  static bool IsUsable(RenameRow* row) {
    views::View* view = row->RenameView();
    return view && view->GetWidget() && view->GetWidget()->IsVisible() && view->IsDrawn() && !view->GetVisibleBounds().IsEmpty() &&
           row->RenameArea().width() >= kMinFieldWidth;
  }

  // Puts the field on `row`, with the text so far selected as it was. False when the row cannot take it.
  bool Attach(RenameRow* row) {
    views::View* view = row->RenameView();
    views::Label* label = row->RenameLabel();
    tabs::TabInterface* tab = tab_.get();
    if (!view || !view->GetWidget() || !IsOf(row)) return false;
    const gfx::Rect area = row->RenameArea();
    if (area.width() < kMinFieldWidth) return false;
    orphan_timer_.Stop();
    ForgetField();
    row_ = row;
    row_view_ = view;
    left_ = area.x();
    const RenameRow::Title title = row->RenameTitle();
    prefix_ = tab ? RowTitlePrefix(title.text, ShownName(tab)) : std::u16string();
    row->SetRenamePrefix(prefix_);
    auto host = std::make_unique<RenameHost>();
    RenameField* field = host->field();
    field->SetFontList(title.font);
    text_id_ = TextColorId();
    field->SetTextColorId(text_id_);
    field->SetBackgroundEnabled(false);
    host->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, kPadX)));
    field->SetBorder(views::CreateEmptyBorder(gfx::Insets()));  // no frame and no focus ring: the row's own look
    field->GetViewAccessibility().SetName(tab ? u"Tab name" : u"Folder name");
    if (!tab) field->SetGhost(kNewFolderName);
    field->set_controller(this);
    // The row may turn active or change theme after this (the first click of the double click opened it): the colours follow its title.
    ink_timer_.Start(FROM_HERE, base::Milliseconds(80), base::BindRepeating(&Session::RefreshInk, base::Unretained(this)));
    field->set_blurred(base::BindRepeating(&Session::Blurred, weak_.GetWeakPtr()));
    field->SetText(draft_);
    field->SetSelectedRange(selection_);
    RenameHost* raw_host = view->AddChildView(std::move(host));
    field_.SetView(raw_host);
    ink_ = SK_ColorTRANSPARENT;
    RefreshInk();  // (in the row now: the theme's colours can be asked for)
    observations_.AddObservation(view);
    if (label) observations_.AddObservation(label);
    Layout();
    field->RequestFocus();
    window_observation_.Reset();
    window_observation_.Observe(view->GetWidget());
    if (BrowserWindowInterface* browser = BrowserOf(view->GetWidget()->GetPrimaryWindowWidget())) window_ = browser->GetWeakPtr();
    DropPressWatch();
    presses_ = std::make_unique<PressWatch>(view->GetWidget(), base::BindRepeating(&Session::PressedHere, weak_.GetWeakPtr()),
                                            base::BindRepeating(&Session::PressedElsewhere, weak_.GetWeakPtr()));
    return true;
  }

  void Refocus() {
    if (RenameField* field = Field(); field && field->GetWidget() && !finishing_) field->RequestFocus();
  }

  // The tab's row is being deleted (the sidebar made its rows again, a Space was left): the typed text is kept for the row that shows the
  // tab next, and saved if none does.
  void RowGone(RenameRow* row, bool view_stays) {
    if (row_ != row) return;
    views::View* const host = view_stays ? field_.view() : nullptr;
    Orphan();
    // (this can run inside the field's own key handler: it is deleted a moment later)
    if (host && host->parent()) base::SingleThreadTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, host->parent()->RemoveChildViewT(host));
  }

  // A row was added to a window: the one that shows the tab takes the field.
  void RowAdded(RenameRow* row) {
    if (finishing_ || !IsOf(row)) return;
    if (row_ == row) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&Session::Refocus, weak_.GetWeakPtr()));
      return;
    }
    // A new row made before the old one goes takes the field when the old one is gone (Orphan looks for it then); one made after takes it now.
    if (!row_) TryAttachLater(kAttachTries);
  }

  // Ends the session: saves what was typed, or not. The session is deleted when this returns.
  void Finish(bool save, bool focus_page) {
    if (finishing_) return;
    finishing_ = true;
    orphan_timer_.Stop();
    DropPressWatch();
    const std::u16string typed = Field() ? std::u16string(Field()->GetText()) : draft_;
    base::WeakPtr<tabs::TabInterface> tab = tab_;
    RemoveField();
    std::unique_ptr<Session> self = std::move(CurrentSession());
    if (tab && save) Apply(tab.get(), typed);
    // (a folder left without a name keeps "New Folder", which it was made with: an empty one is never written)
    if (profile_ && save)
      if (const std::u16string name = CleanRowName(typed); !name.empty()) NameSidebarFolder(profile_.get(), folder_, name);
    // (the page in front may be another tab's than the one renamed, and the window the row was in another one than the tab's: Rename Tab… in the menu
    // of any row, a card of the Spaces page)
    if (window_ && focus_page) GiveKeyboardToPage(window_.get());
  }

  // Escape, come as the browser's command for it. False when there is no field for it to be of.
  bool Escaped() {
    RenameField* field = Field();
    if (!field || !field->GetWidget()) return false;
    EndKey::Get().Remember(ui::VKEY_ESCAPE, field->GetWidget());
    Finish(/*save=*/false, /*focus_page=*/true);
    return true;
  }

  // views::TextfieldController:
  void ContentsChanged(views::Textfield* sender, const std::u16string& contents) override {
    // A name is at most kMaxRowName units, as the dialog has it.
    if (contents.size() > kMaxRowName)
      sender->SetText(contents.substr(0, kMaxRowName - (IsLeadSurrogate(contents[kMaxRowName - 1]) ? 1 : 0)));
  }
  bool HandleKeyEvent(views::Textfield* sender, const ui::KeyEvent& event) override {
    if (event.type() != ui::EventType::kKeyPressed || finishing_) return false;
    // (A key an input method uses, to choose among its words, does not come here: BridgedContentView -keyDown: on macOS, the input method on Windows and Linux.)
    const bool save = event.key_code() == ui::VKEY_RETURN || event.key_code() == ui::VKEY_TAB;
    if (!save && event.key_code() != ui::VKEY_ESCAPE) return false;
    EndKey::Get().Remember(event.key_code(), sender->GetWidget());
    Finish(save, /*focus_page=*/true);
    return true;
  }

  // views::WidgetObserver:
  void OnWidgetActivationChanged(views::Widget*, bool active) override {
    // While the window was in the background the page may have been given the focus, which nobody told the field: it is looked at now.
    if (active) Blurred();
  }
  void OnWidgetDestroying(views::Widget*) override { window_observation_.Reset(); }

  // views::ViewObserver:
  void OnViewBoundsChanged(views::View*) override { Layout(); }
  void OnViewIsDeleting(views::View* view) override {
    if (observations_.IsObservingSource(view)) observations_.RemoveObservation(view);
    if (row_view_ == view) Orphan();
  }

 private:
  RenameHost* Host() { return static_cast<RenameHost*>(field_.view()); }
  RenameField* Field() {
    RenameHost* host = Host();
    return host ? host->field() : nullptr;
  }

  // The field's colours follow the row's title, read again as the row and the theme change.
  void RefreshInk() {
    RenameHost* host = Host();
    if (!host || !row_ || !row_view_) return;
    if (folder_.empty() && !tab_) return;
    const int id = TextColorId();
    const SkColor ink = row_->RenameTitle().ink;
    if (ink == ink_ && id == text_id_) return;
    ink_ = ink;
    if (id != text_id_) {
      text_id_ = id;
      host->field()->SetTextColorId(text_id_);
    }
    host->SetInk(ink_);
  }

  int TextColorId() const { return tab_ && tab_->IsActivated() ? kColorTabForegroundActiveFrameActive : kColorTabForegroundInactiveFrameActive; }

  void Layout() {
    RefreshInk();
    RenameField* field = Field();
    if (!row_ || !field) return;
    const gfx::Rect area = row_->RenameArea();
    const int start = left_ + gfx::GetStringWidth(prefix_, field->GetFontList());
    // The fill reaches a little beyond the text on every side; the text stays where the title's was.
    const int height = std::min(area.height() + 2 * kPadY, field->GetFontList().GetHeight() + 2 * kPadY);
    Host()->SetBoundsRect(gfx::Rect(start - kPadX, area.CenterPoint().y() - height / 2, std::max(0, area.right() - start) + 2 * kPadX, height));
  }

  void ForgetField() {
    observations_.RemoveAllObservations();
    if (RenameHost* host = Host()) {
      host->field()->set_blurred(base::RepeatingClosure());
      host->field()->set_controller(nullptr);
      if (views::View* parent = host->parent()) parent->RemoveChildViewT(host);
    }
    field_.SetView(nullptr);
  }

  // The field goes and the row shows its whole title again.
  void RemoveField() {
    RenameRow* row = row_;
    row_ = nullptr;
    row_view_ = nullptr;
    observations_.RemoveAllObservations();
    if (RenameHost* host = Host()) {
      host->field()->set_blurred(base::RepeatingClosure());
      host->field()->set_controller(nullptr);  // (the field lives a moment longer than this session)
      host->SetVisible(false);
      if (views::View* parent = host->parent()) {
        // This can run inside the field's own key handler: it is deleted a moment later.
        std::unique_ptr<views::View> owned = parent->RemoveChildViewT(static_cast<views::View*>(host));
        base::SingleThreadTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, std::move(owned));
      }
    }
    field_.SetView(nullptr);
    if (row && std::ranges::find(Rows(), row) != Rows().end()) row->SetRenamePrefix(std::nullopt);
  }

  // Keeps the typed text while the field's row goes.
  void Orphan() {
    views::View* going = row_view_;
    if (RenameField* field = Field()) {
      draft_ = field->GetText();
      selection_ = field->GetSelectedRange();
      field->set_blurred(base::RepeatingClosure());
      field->set_controller(nullptr);
    }
    observations_.RemoveAllObservations();
    field_.SetView(nullptr);
    row_ = nullptr;
    row_view_ = nullptr;
    // Another row of the tab that is already there (made before this one goes) takes the field at once; else the one made next does (RowAdded).
    for (RenameRow* row : Rows()) {
      if (row->RenameView() != going && IsOf(row) && IsUsable(row) && Attach(row)) return;
    }
    orphan_timer_.Start(FROM_HERE, kWaitForRow, base::BindOnce(&Session::NoRow, weak_.GetWeakPtr()));
  }
  void NoRow() {
    if (!row_) Finish(/*save=*/true, /*focus_page=*/false);
  }

  void TryAttachLater(int tries) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&Session::TryAttach, weak_.GetWeakPtr(), tries), kRetryAttach);
  }
  void TryAttach(int tries) {
    if (finishing_ || row_ || (folder_.empty() ? !tab_ : !profile_)) return;
    if (reveal_) reveal_.Run();
    for (RenameRow* row : Rows()) {
      if (!IsOf(row)) continue;
      if (IsUsable(row)) {
        if (Attach(row)) return;
      } else if (!folder_.empty() && row->RenameView()->IsDrawn()) {
        // A new folder's row may be out of sight: the list goes to it.
        row->RenameView()->ScrollViewToVisible();
      }
    }
    if (tries > 0) TryAttachLater(tries - 1);
  }

  // A press in the field's window: anywhere but on the field it ends the rename and saves, and then does what it does. The page gets the
  // keyboard first; a press on something that takes it (the address bar) takes it from there.
  void PressedHere(const PressWatch::Press& press) {
    opening_clicks_ = opening_clicks_ && press.click > 1;  // (a first click begins new ones)
    RenameHost* host = Host();
    if (finishing_ || !host) return;
    // What the press goes to, not whose bounds it is in: a field that was scrolled away lies under the Favorites and the Space title.
    views::Widget* const widget = host->GetWidget();
    views::View* const pressed = widget->GetRootView()->GetEventHandlerForPoint(press.where);
    host->field()->set_ignore_press(opening_clicks_);
    if (host->Contains(pressed)) return;
    // A press that goes on the clicks that opened the field (a triple click on the row's icon) does not close it.
    if (opening_clicks_ && row_ && row_->RenameView()->Contains(pressed)) return;
    RowsHeldForClick::Begin(widget, press.by);
    Finish(/*save=*/true, /*focus_page=*/true);
  }
  void PressedElsewhere(const PressWatch::Press& press) {
    if (RenameHost* host = Host(); host && !finishing_) RowsHeldForClick::Begin(host->GetWidget(), press.by);
    Finish(/*save=*/true, /*focus_page=*/true);
  }
  // (A watch can be the one that is telling now: it goes a moment later.)
  void DropPressWatch() {
    if (presses_) base::SingleThreadTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, std::move(presses_));
  }

  // The focus left the field without a press. The page in front takes it by itself when it has loaded (a pin that was not open yet): the field
  // takes it back. Anything else is the person's doing (a key, a screen reader): that saves too. The window going to the background, or the row
  // going away, does not end it.
  void Blurred() {
    if (finishing_) return;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&Session::CheckBlurred, weak_.GetWeakPtr()));
  }
  void CheckBlurred() {
    RenameField* field = Field();
    if (finishing_ || !field || !field->GetWidget()) return;
    if (!field->GetWidget()->IsActive() || field->HasFocus()) return;
    views::View* const focused = field->GetFocusManager()->GetFocusedView();
    if (!focused || views::IsViewClass<views::WebView>(focused)) {
      if (const base::TimeTicks now = base::TimeTicks::Now(); now - taken_back_since_ > base::Seconds(1)) {
        taken_back_since_ = now;
        taken_back_ = 0;
      }
      if (++taken_back_ > kMostTakenBack) {
        taken_back_since_ = base::TimeTicks();
        base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&Session::CheckBlurred, weak_.GetWeakPtr()), kTakeBackPause);
        return;
      }
      field->RequestFocus();
      return;
    }
    Finish(/*save=*/true, /*focus_page=*/false);
  }

  // Saves `typed` as the tab's name, as the dialog does: the tab and the sidebar show it at once.
  void Apply(tabs::TabInterface* tab, const std::u16string& typed) {
    const RowRenameResult result = RowRenameFor(typed, initial_, PinName(tab->GetContents()));
    if (!result.change || !SetPinName(tab, result.name)) return;
    BrowserWindowInterface* browser = tab->GetBrowserWindowInterface();
    if (!browser) return;
    if (BrowserUiController* ui = BrowserUiController::From(browser)) ui->NotifyTabUIChanged(tab, TabChangeType::kAll);
    RefreshSpaces(browser, /*follow_active=*/false);
    // The pin sync would bring the other windows and the Profile's kept pins in step a moment later: a window that closes or a quit right after would lose it.
    FlushPinSync();
  }

  base::WeakPtr<tabs::TabInterface> tab_;
  // A new folder in the place of a tab: its id, its Profile, and the window whose row takes the field.
  const std::string folder_;
  const base::WeakPtr<Profile> profile_;
  const base::WeakPtr<views::Widget> folder_window_;
  const base::RepeatingClosure reveal_;
  base::WeakPtr<BrowserWindowInterface> window_;  // the one the field was last in
  const std::u16string initial_;  // what the field began with
  std::u16string draft_;          // the text while no field is shown
  gfx::Range selection_;
  raw_ptr<RenameRow, DanglingUntriaged> row_ = nullptr;
  raw_ptr<views::View, DanglingUntriaged> row_view_ = nullptr;  // only compared, never used: the row may be gone
  views::ViewTracker field_;
  std::unique_ptr<PressWatch> presses_;
  int left_ = 0;                  // where the row's title starts, in its coordinates
  std::u16string prefix_;
  bool finishing_ = false;
  bool opening_clicks_;  // the clicks that opened the field may still be going on
  int taken_back_ = 0;   // since taken_back_since_
  base::TimeTicks taken_back_since_;
  base::OneShotTimer orphan_timer_;
  base::RepeatingTimer ink_timer_;
  SkColor ink_ = SK_ColorTRANSPARENT;
  int text_id_ = 0;
  base::ScopedMultiSourceObservation<views::View, views::ViewObserver> observations_{this};
  base::ScopedObservation<views::Widget, views::WidgetObserver> window_observation_{this};
  base::WeakPtrFactory<Session> weak_{this};
};

}  // namespace

RenameRow::Title RenameRow::RenameTitle() {
  views::Label* label = RenameLabel();
  if (!label) return Title();
  return {std::u16string(label->GetText()), label->font_list(), label->GetEnabledColor()};
}

views::Label* RenameRow::RenameLabel() { return nullptr; }
std::string RenameRow::RenameFolder() { return std::string(); }

void RenameRowAdded(RenameRow* row) {
  if (!row) return;
  if (std::ranges::find(Rows(), row) == Rows().end()) Rows().push_back(row);
  if (Session* session = CurrentSession().get()) session->RowAdded(row);
}

void RenameRowRemoved(RenameRow* row, bool view_stays) {
  if (!row) return;
  std::erase(Rows(), row);
  if (Session* session = CurrentSession().get()) session->RowGone(row, view_stays);
}

namespace {
// `window`: only on a row of that window; null: of any.
bool BeginRename(tabs::TabInterface* tab, bool clicked, views::Widget* window = nullptr) {
  if (!tab) return false;
  if (Session* session = CurrentSession().get()) {
    if (session->tab() == tab && session->has_field()) {
      session->Refocus();
      return true;
    }
    // Another tab's field (or this one's, waiting for a row) ends first: what was typed is saved.
    session->Finish(/*save=*/true, /*focus_page=*/false);
  }
  for (RenameRow* row : Rows()) {
    if (row->RenameTab() != tab || !Session::IsUsable(row) || (window && row->RenameView()->GetWidget()->GetPrimaryWindowWidget() != window)) continue;
    CurrentSession() = std::make_unique<Session>(tab, clicked);
    if (CurrentSession()->Attach(row)) return true;
    CurrentSession().reset();
    return false;
  }
  return false;
}
}  // namespace

bool BeginRowRenameFor(tabs::TabInterface* tab) { return BeginRename(tab, /*clicked=*/false); }

bool BeginRowRenameInFront(tabs::TabInterface* tab) {
  BrowserView* const front = tab ? BrowserView::GetBrowserViewForBrowser(DialogBrowserFor(tab->GetBrowserWindowInterface())) : nullptr;
  return front && front->GetWidget() && BeginRename(tab, /*clicked=*/false, front->GetWidget());
}

void BeginFolderNaming(Profile* profile, const std::string& folder, views::Widget* window, base::RepeatingClosure reveal) {
  if (!profile || folder.empty() || !window) return;
  CommitRowRename();
  CurrentSession() = std::make_unique<Session>(profile, folder, window, std::move(reveal));
  CurrentSession()->WaitForRow();
}

bool IsSecondPressOnRow(RenameRow* row, int click_count) {
  static base::NoDestructor<base::WeakPtr<tabs::TabInterface>> first;
  tabs::TabInterface* const tab = row ? row->RenameTab() : nullptr;
  if (click_count == 2) return tab && first->get() == tab;
  *first = tab ? tab->GetWeakPtr() : base::WeakPtr<tabs::TabInterface>();
  return false;
}

void HoldRowsForClick(views::Widget* widget, const ui::Event& press) {
  if (widget) RowsHeldForClick::Begin(widget, PresserOf(press));
}

void RequestRowRename(RenameRow* row) {
  tabs::TabInterface* tab = row ? row->RenameTab() : nullptr;
  if (!tab) return;
  // After the click's own work (selecting the tab, opening a pin) has finished and settled the focus.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce([](base::WeakPtr<tabs::TabInterface> tab) {
                   if (tab) BeginRename(tab.get(), /*clicked=*/true);
                 }, tab->GetWeakPtr()));
}

void CommitRowRename() {
  if (Session* session = CurrentSession().get()) session->Finish(/*save=*/true, /*focus_page=*/false);
}

bool CommitRowRenameForCommand(int command) {
  Session* session = CurrentSession().get();
  if (!session) return false;
  switch (command) {
    case IDC_CUT:
    case IDC_COPY:
    case IDC_PASTE:
      return false;
    case IDC_CLOSE_FIND_OR_STOP:
      return session->Escaped();
  }
  session->Finish(/*save=*/true, /*focus_page=*/true);
  return false;
}

bool EndedRename(int key_code, bool pressed, bool repeat) {
  EndKey& end = EndKey::Get();
  if (end.key() == ui::VKEY_UNKNOWN || end.key() != key_code) return false;
  if (!pressed || !repeat) end.Forget();
  return !pressed || repeat;
}

bool IsRenamingTab(const tabs::TabInterface* tab) {
  const Session* session = CurrentSession().get();
  return session && tab && session->tab() == tab;
}

#if BUILDFLAG(IS_WIN)
namespace {

constexpr UINT_PTR kDoubleClickSubclass = 1;  // (the id is this procedure's own: subclasses are told apart by both)

LRESULT CALLBACK DoubleClickProc(HWND window, UINT message, WPARAM w_param, LPARAM l_param, UINT_PTR id, DWORD_PTR) {
  // The window whose last press of the left button was on its title bar. A press in the page reaches this window too (its own child window sends it on).
  static HWND on_title_bar = nullptr;
  switch (message) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
      on_title_bar = nullptr;
      break;
    case WM_NCLBUTTONDBLCLK:
      // (as a first press: it can still drag the window)
      if (w_param == HTCAPTION && on_title_bar != window) message = WM_NCLBUTTONDOWN;
      [[fallthrough]];
    case WM_NCLBUTTONDOWN:
      on_title_bar = w_param == HTCAPTION ? window : nullptr;
      break;
    case WM_NCDESTROY:
      ::RemoveWindowSubclass(window, &DoubleClickProc, id);
      break;
  }
  return ::DefSubclassProc(window, message, w_param, l_param);
}

}  // namespace

void KeepDoubleClicksToTitleBar(views::Widget* widget) {
  const HWND window = widget ? views::HWNDForWidget(widget) : nullptr;
  if (window) ::SetWindowSubclass(window, &DoubleClickProc, kDoubleClickSubclass, 0);  // (again for one window: the same one)
}
#endif

}  // namespace crescent
