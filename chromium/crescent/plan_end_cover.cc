// Copyright 2026 Crescent Authors. MIT License.
// The cover (plan_end_cover.h) and what the patches ask of it (plan_end_gate.h).
//
// A covered window keeps everything it had: the panel is one opaque view added over the window's root view, and what was under it is hidden rather than taken apart, so that no page is
// closed or loaded again. The windows that belong to it (bubbles, dialogs, the command bar, Settings) are hidden too and shown again afterwards. Every kind of window is covered, a private
// and a Guest one too: left alone they would be a way around the block, for they browse as well as any other.
#include "crescent/plan_end_cover.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/i18n/time_formatting.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_multi_source_observation.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/reload_type.h"
#include "content/public/browser/restore_type.h"
#include "content/public/browser/web_contents.h"
#include "crescent/cloud_account.h"
#include "crescent/plan_end.h"
#include "crescent/plan_end_gate.h"
#include "crescent/recovery_kit_file.h"
#include "crescent/sidebar_commands.h"
#include "crescent/subtle_scroll.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "ui/base/hit_test.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/ui_base_types.h"
#include "ui/color/color_id.h"
#include "ui/events/event.h"
#include "ui/events/event_handler.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/font.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/text_constants.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/progress_bar.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/controls/scrollbar/scroll_bar.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/style/typography.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_tracker.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_observer.h"
#include "ui/views/window/non_client_view.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_WIN)
#include "chrome/browser/lifetime/browser_close_manager.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/view_ids.h"
#include "ui/views/window/client_view.h"
#endif

namespace crescent::plan_end {

hosted_move::MoveFacts MoveFactsOf(const hosted_move::View& view) {
  hosted_move::MoveFacts facts;
  facts.state = view.state;
  facts.direction = view.direction;
  facts.problem = view.problem;
  facts.files_done = view.files_done;
  facts.files_total = view.files_total;
  facts.bytes_done = view.bytes_done;
  facts.bytes_total = view.bytes_total;
  facts.need_bytes = view.need_bytes;
  facts.free_bytes = view.free_bytes;
  facts.can_cancel = view.can_cancel;
  facts.can_dismiss = view.can_dismiss;
  facts.has_kit = !view.kit_code.empty();
  return facts;
}

Facts ScreenFacts() {
  PlanEnd* plan = PlanEnd::Get();
  if (const std::optional<Shown>& shown = plan->shown()) return shown->facts;
  Facts facts;
  facts.view = plan->view();
  facts.move = MoveFactsOf(hosted_move::HostedMove::Get()->view());
  const auto date = [](int64_t ms) {
    return ms > 0 ? base::UTF16ToUTF8(base::TimeFormatShortDate(base::Time::FromMillisecondsSinceUnixEpoch(ms))) : std::string();
  };
  facts.ends_on = date(facts.view.ends_at);
  facts.remove_on = date(facts.view.delete_at);
  for (const Computer& computer : facts.view.choices) facts.used_on.push_back(date(computer.last_seen_at));
  return facts;
}

namespace {

constexpr int kColumnWidth = 440;

// What a covered window still does: leave, step aside and change its size.
bool AllowedCovered(int command) {
  switch (command) {
    case IDC_EXIT:
    case IDC_HIDE_APP:
    case IDC_ALL_WINDOWS_FRONT:
    case IDC_MINIMIZE_WINDOW:
    case IDC_MAXIMIZE_WINDOW:
    case IDC_FULLSCREEN:
      return true;
    default:
      return false;
  }
}

// What one window's panel draws; the same for every window.
struct Screen {
  Panel panel;
  std::optional<ComputerList> list;  // drawn in place of the panel
  std::string kit;                   // the new Recovery Kit, while panel.kit
  std::string kit_note;
  std::string note;                  // what became of the last choice
  bool operator==(const Screen&) const = default;
  // True when `other` differs only in how far the move has come, which is drawn without building anything again.
  bool OnlyProgressDiffers(const Screen& other) const {
    Screen same = *this;
    same.panel.fraction = other.panel.fraction;
    same.panel.progress_text = other.panel.progress_text;
    return same == other;
  }
};

// A button of the panel was pressed.
struct Press {
  enum class Kind { kButton, kRow, kBack };
  Kind kind = Kind::kButton;
  Action action = Action::kRead;  // kButton
  std::string computer, name;     // kRow
};

class CoverPanel : public views::View {
  METADATA_HEADER(CoverPanel, views::View)

 public:
  using Pressed = base::RepeatingCallback<void(Press)>;
  explicit CoverPanel(Pressed pressed) : pressed_(std::move(pressed)) {
    SetBackground(views::CreateSolidBackground(ui::kColorDialogBackground));
    GetViewAccessibility().SetRole(ax::mojom::Role::kDialog);
    scroll_ = AddChildView(std::make_unique<views::ScrollView>());
    UseSubtleScrollBars(scroll_.get(), ui::kColorLabelForeground);
    scroll_->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
    scroll_->SetBackgroundColor(std::nullopt);
    scroll_->SetDrawOverflowIndicator(false);  // (the line at the scroller's edge)
    column_ = scroll_->SetContents(std::make_unique<views::View>());
    auto* layout = column_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(40, 24), 10));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
  }

  void Show(const Screen& screen) {
    if (screen_ && *screen_ == screen) return;
    if (screen_ && !screen.list && screen_->OnlyProgressDiffers(screen)) {
      screen_ = screen;
      if (progress_) progress_->SetValue(screen.panel.fraction);
      if (progress_text_) progress_text_->SetText(base::UTF8ToUTF16(screen.panel.progress_text));
      return;
    }
    const std::string title = screen.list ? screen.list->title : screen.panel.title;
    const bool other_case = title != title_;
    const std::string focused = other_case ? std::string() : FocusedKey();
    screen_ = screen;
    title_ = title;
    Build();
    Focus(focused);
    GetViewAccessibility().SetName(base::UTF8ToUTF16(title_));
    // Once, from the window in front.
    if (other_case && GetWidget() && GetWidget()->IsActive()) GetViewAccessibility().AnnouncePolitely(base::UTF8ToUTF16(title_));
    InvalidateLayout();
  }

  // The button that had `key`, or the first one.
  void Focus(const std::string& key = std::string()) {
    if (buttons_.empty()) return;
    for (const auto& [button, name] : buttons_) {
      if (name == key) {
        button->RequestFocus();
        return;
      }
    }
    buttons_.front().first->RequestFocus();
  }
  bool HasFocusInside() const {
    const views::FocusManager* focus = GetFocusManager();
    return focus && focus->GetFocusedView() && Contains(focus->GetFocusedView());
  }
  // Whether `point` (of this view) is on something to click or to scroll with: the rest of the panel drags the window.
  bool OnControl(const gfx::Point& point) {
    for (views::View* view = GetEventHandlerForPoint(point); view && view != this; view = view->parent())
      if (views::Button::AsButton(view) || views::IsViewClass<views::ScrollBar>(view)) return true;
    return false;
  }

  // views::View:
  void Layout(PassKey) override {
    const gfx::Rect area = GetContentsBounds();
    const int width = std::min(area.width(), kColumnWidth);
    const int height = std::min(area.height(), column_->GetHeightForWidth(width));
    scroll_->SetBounds(area.x() + (area.width() - width) / 2, area.y() + (area.height() - height) / 2, width, height);
    LayoutSuperclass<views::View>(this);
  }

 private:
  views::Label* Text(const std::string& text, int context, int style) {
    auto* label = column_->AddChildView(std::make_unique<views::Label>(base::UTF8ToUTF16(text), context, style));
    label->SetMultiLine(true);
    label->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    return label;
  }
  // What the window is about: the one large thing on it.
  void Title(const std::string& text) {
    auto* label = Text(text, views::style::CONTEXT_DIALOG_TITLE, views::style::STYLE_PRIMARY);
    label->SetFontList(label->font_list().DeriveWithSizeDelta(7).DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
    label->SetProperty(views::kMarginsKey, gfx::Insets::TLBR(0, 0, 4, 0));
  }
  void Line(const std::string& text) { Text(text, views::style::CONTEXT_DIALOG_BODY_TEXT, views::style::STYLE_PRIMARY); }
  void Quiet(const std::string& text) {
    if (!text.empty()) Text(text, views::style::CONTEXT_DIALOG_BODY_TEXT, views::style::STYLE_SECONDARY);
  }
  // A group of buttons, one under the other, each as wide as its words.
  views::View* Group() {
    auto* group = column_->AddChildView(std::make_unique<views::View>());
    auto* layout = group->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::TLBR(8, 0, 0, 0), 8));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    return group;
  }
  views::MdTextButton* Add(views::View* parent, std::string_view label, std::string key, Press press) {
    auto* button = parent->AddChildView(std::make_unique<views::MdTextButton>(base::BindRepeating(pressed_, std::move(press)), base::UTF8ToUTF16(label)));
    buttons_.emplace_back(button, std::move(key));
    return button;
  }

  void Build() {
    buttons_.clear();
    progress_ = nullptr;
    progress_text_ = nullptr;
    column_->RemoveAllChildViews();
    const Screen& screen = *screen_;
    Title(title_);
    if (screen.list) {
      BuildList(*screen.list);
      return;
    }
    const Panel& panel = screen.panel;
    for (const std::string& line : panel.lines) Line(line);
    if (panel.progress) {
      progress_ = column_->AddChildView(std::make_unique<views::ProgressBar>());
      progress_->SetValue(panel.fraction);
      progress_->GetViewAccessibility().SetName(base::UTF8ToUTF16(title_));
      progress_text_ = Text(panel.progress_text, views::style::CONTEXT_DIALOG_BODY_TEXT, views::style::STYLE_SECONDARY);
    }
    if (panel.kit && !screen.kit.empty()) {
      Text(screen.kit, views::style::CONTEXT_DIALOG_TITLE, views::style::STYLE_PRIMARY);
      Quiet(std::string(hosted_move::kKitText));
      Quiet(screen.kit_note);
    }
    Quiet(screen.note);
    if (panel.buttons.empty()) return;
    views::View* group = Group();
    for (const Button& button : panel.buttons) {
      auto* added = Add(group, button.label, "b" + std::to_string(static_cast<int>(button.action)), Press{Press::Kind::kButton, button.action, {}, {}});
      if (added == buttons_.front().first) added->SetStyle(ui::ButtonStyle::kProminent);
    }
  }

  void BuildList(const ComputerList& list) {
    if (!list.empty.empty()) Line(list.empty);
    for (const ComputerRow& computer : list.rows) {
      auto* row = column_->AddChildView(std::make_unique<views::View>());
      auto* layout = row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(4, 0), 12));
      layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
      auto* words = row->AddChildView(std::make_unique<views::View>());
      words->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical))
          ->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
      for (const auto& [text, style] : {std::pair(computer.name, views::style::STYLE_PRIMARY), std::pair(computer.detail, views::style::STYLE_SECONDARY)}) {
        auto* label = words->AddChildView(std::make_unique<views::Label>(base::UTF8ToUTF16(text), views::style::CONTEXT_DIALOG_BODY_TEXT, style));
        label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      }
      layout->SetFlexForView(words, 1);
      auto* button = Add(row, kChooseRow, "r" + computer.id, Press{Press::Kind::kRow, Action::kChoose, computer.id, computer.name});
      // Read with the computer it chooses, not as one "Choose" of several.
      button->GetViewAccessibility().SetName(base::UTF8ToUTF16(std::string(kChooseRow) + " " + computer.name + ", " + computer.detail));
    }
    Quiet(screen_->note);
    Add(Group(), kBack, "back", Press{Press::Kind::kBack, Action::kRead, {}, {}});
  }

  std::string FocusedKey() const {
    const views::FocusManager* focus = GetFocusManager();
    if (!focus) return std::string();
    for (const auto& [button, name] : buttons_)
      if (focus->GetFocusedView() == button) return name;
    return std::string();
  }

  Pressed pressed_;
  std::optional<Screen> screen_;
  std::string title_;
  raw_ptr<views::ScrollView> scroll_ = nullptr;
  raw_ptr<views::View> column_ = nullptr;
  raw_ptr<views::ProgressBar> progress_ = nullptr;
  raw_ptr<views::Label> progress_text_ = nullptr;
  std::vector<std::pair<raw_ptr<views::MdTextButton>, std::string>> buttons_;  // in the column's order, each with what names it across a rebuild
};
BEGIN_METADATA(CoverPanel)
END_METADATA

// The cover of one window, for as long as this object lives.
class WindowCover : public views::WidgetObserver, public ui::EventHandler {
 public:
  WindowCover(BrowserView* view, CoverPanel::Pressed pressed) : view_(view->GetAsWeakPtr()), widget_(view->GetWidget()) {
    views::View* root = widget_->GetRootView();
    if (auto* focus = widget_->GetFocusManager()) focused_before_.SetView(focus->GetFocusedView());
    observed_.AddObservation(widget_);
    auto* panel = root->AddChildView(std::make_unique<CoverPanel>(std::move(pressed)));
    panel->SetPaintToLayer();
#if BUILDFLAG(IS_WIN)
    panel->SetProperty(views::kViewIgnoredByLayoutKey, true);  // (PlacePanel lays it)
#endif
    panel_.SetView(panel);
    root->AddPreTargetHandler(this);
    HideUnder();
#if BUILDFLAG(IS_WIN)
    PlacePanel();
#endif
    widget_->ClearNativeFocus();  // keys come to the views, not to a page that had them
    for (views::Widget* owned : views::Widget::GetAllOwnedWidgets(widget_->GetNativeView())) Watch(owned);
    SetCoveredWindowClose(widget_->GetNativeWindow(), false);
    root->InvalidateLayout();
  }

  // Takes the cover off a window that lives on.
  ~WindowCover() override {
    observed_.RemoveAllObservations();
    if (!widget_) return;
    views::View* root = widget_->GetRootView();
    root->RemovePreTargetHandler(this);  // (the root view does not forget a handler by itself)
    if (widget_->IsClosed()) return;
    if (auto* panel = static_cast<CoverPanel*>(panel_.view())) root->RemoveChildViewT(panel);
    ShowUnder();
    SetCoveredWindowClose(widget_->GetNativeWindow(), true);
    for (const base::WeakPtr<views::Widget>& hidden : hidden_)
      if (hidden && !hidden->IsClosed()) hidden->ShowInactive();
    root->InvalidateLayout();
    // Back to where it was; to the page when that place has gone.
    views::View* before = focused_before_.view();
    if (before && before->GetWidget() == widget_ && before->IsDrawn()) {
      before->RequestFocus();
    } else if (view_) {
      if (views::WebView* contents = view_->GetActiveContentsWebView()) contents->RequestFocus();
    }
  }

  void Show(const Screen& screen) {
    if (auto* panel = static_cast<CoverPanel*>(panel_.view())) panel->Show(screen);
  }

  int HitTest(const gfx::Point& point) {
    auto* panel = static_cast<CoverPanel*>(panel_.view());
    if (!panel) return HTNOWHERE;
    gfx::Point in_panel = point;
    views::View::ConvertPointFromWidget(panel, &in_panel);
#if BUILDFLAG(IS_WIN)
    if (!panel->HitTestPoint(in_panel)) return HTNOWHERE;  // above the panel are the frame's own buttons and its bar
#endif
    return panel->OnControl(in_panel) ? HTCLIENT : HTCAPTION;
  }

  // views::WidgetObserver:
  void OnWidgetChildAdded(views::Widget* widget, views::Widget* child) override { Watch(child); }
  void OnWidgetVisibilityChanged(views::Widget* widget, bool visible) override {
    if (widget != widget_ && visible) HideLater(widget);
#if BUILDFLAG(IS_WIN)
    if (widget == widget_ && visible) PlacePanel();
#endif
  }
  // (Full screen is where the frame makes windows of its own and shows its parts again.)
  void OnWidgetBoundsChanged(views::Widget* widget, const gfx::Rect& bounds) override {
    if (widget != widget_) return;
    HideUnder();
#if BUILDFLAG(IS_WIN)
    PlacePanel();
#endif
    SetCoveredWindowClose(widget_->GetNativeWindow(), false);
  }
#if BUILDFLAG(IS_WIN)
  // (Windows may have the frame made again for a theme, with other buttons in another place. Posted: the new one is laid out first.)
  void OnWidgetThemeChanged(views::Widget* widget) override {
    if (widget == widget_) base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&WindowCover::PlacePanel, weak_.GetWeakPtr()));
  }
#endif
  void OnWidgetActivationChanged(views::Widget* widget, bool active) override {
    if (widget != widget_ || !active) return;
    widget_->ClearNativeFocus();
    auto* panel = static_cast<CoverPanel*>(panel_.view());
    if (panel && !panel->HasFocusInside()) panel->Focus();
  }
  void OnWidgetDestroying(views::Widget* widget) override {
    observed_.RemoveObservation(widget);
    if (widget != widget_) return;
    widget_->GetRootView()->RemovePreTargetHandler(this);
    widget_ = nullptr;
  }

  // ui::EventHandler: a key with a modifier, and a function key, is for no one while the window is covered. What the main menu still does (quit, minimise) never comes this way.
  void OnKeyEvent(ui::KeyEvent* event) override {
#if BUILDFLAG(IS_WIN)
    // A PC has no menu bar, and the browser under the panel takes no shortcut while it is hidden. So the two a covered window keeps are done here: full screen, which is the only way out of it, and leaving.
    if (event->type() == ui::EventType::kKeyPressed && !event->IsControlDown()) {
      if (event->key_code() == ui::VKEY_F11 && !event->IsAltDown() && view_) chrome::ExecuteCommand(view_->browser(), IDC_FULLSCREEN);
      if (event->key_code() == ui::VKEY_F4 && event->IsAltDown()) LeaveCoveredBrowser();
    }
#endif
    if (event->IsControlDown() || event->IsAltDown() || event->IsCommandDown() || (event->key_code() >= ui::VKEY_F1 && event->key_code() <= ui::VKEY_F24)) {
      event->SetHandled();
      event->StopPropagation();
    }
  }

 private:
#if BUILDFLAG(IS_WIN)
  // The frame of a PC's window holds its minimize, maximize and close buttons, so it stays and the browser inside it is what is hidden.
  views::View* Under() const { return widget_->client_view(); }
  // Below the row of those buttons, which stay to be used (there are none in full screen).
  void PlacePanel() {
    views::View* panel = panel_.view();
    if (!panel || !widget_) return;
    widget_->LayoutRootViewIfNecessary();
    views::View* root = widget_->GetRootView();
    int top = 0;
    if (views::View* close = widget_->non_client_view()->frame_view()->GetViewByID(VIEW_ID_CLOSE_BUTTON); close && close->IsDrawn())
      top = views::View::ConvertRectToTarget(close, root, close->GetLocalBounds()).bottom() - 1;  // (a line under them would be left unpainted in a Little Crescent)
    panel->SetBoundsRect(gfx::Rect(0, top, root->width(), std::max(0, root->height() - top)));
  }
#else
  views::View* Under() const { return widget_->non_client_view(); }
#endif
  // The browser under the panel: the frame with all that is in it (a PC keeps the frame), and full screen's own windows of toolbar and tabs. They are hidden whole, so that nothing of them is drawn, takes a click
  // or is read out, and each page stays as it is. Only what was showing is shown again.
  void HideUnder() {
    Hide(Under(), hid_frame_);
#if BUILDFLAG(IS_MAC)
    if (!view_) return;
    Hide(view_->overlay_view(), hid_overlay_);
    Hide(view_->tab_overlay_view(), hid_tab_overlay_);
#endif
  }
  void ShowUnder() {
    if (hid_frame_) Unhide(Under());
#if BUILDFLAG(IS_MAC)
    if (!view_) return;
    if (hid_overlay_) Unhide(view_->overlay_view());
    if (hid_tab_overlay_) Unhide(view_->tab_overlay_view());
#endif
  }
  // Hidden views leave the accessibility tree by themselves, but the page among them is no view and would stay, with its links and fields. So the hidden part has nothing under it meanwhile.
  static void Hide(views::View* view, bool& hid) {
    if (!view || !view->GetVisible()) return;
    view->SetVisible(false);
    view->GetViewAccessibility().SetIsLeaf(true);
    hid = true;
  }
  static void Unhide(views::View* view) {
    if (!view) return;
    view->GetViewAccessibility().SetIsLeaf(false);
    view->SetVisible(true);
  }
#if BUILDFLAG(IS_MAC)
  bool IsFramesOwn(const views::Widget* widget) const { return view_ && (widget == view_->overlay_widget() || widget == view_->tab_overlay_widget()); }
#else
  bool IsFramesOwn(const views::Widget*) const { return false; }  // full screen has no windows of its own here
#endif
  void Watch(views::Widget* owned) {
    if (!owned || owned == widget_ || observed_.IsObservingSource(owned)) return;
    observed_.AddObservation(owned);
    if (owned->IsVisible()) HideLater(owned);
  }
  // Posted: a window is not hidden from inside the call that shows it.
  void HideLater(views::Widget* widget) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&WindowCover::HideWindow, weak_.GetWeakPtr(), widget->GetWeakPtr()));
  }
  void HideWindow(base::WeakPtr<views::Widget> widget) {
#if BUILDFLAG(IS_WIN)
    // The browser is being quit: what a page or a download asks first ("Leave site?") is shown, or the quit would wait for an answer nobody can give. Looked at again, for a quit that is taken back.
    if (BrowserCloseManager::IsWaitingForAnswer()) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&WindowCover::HideWindow, weak_.GetWeakPtr(), widget), base::Milliseconds(500));
      return;
    }
#endif
    if (!widget || widget->IsClosed() || !widget->IsVisible() || IsFramesOwn(widget.get())) return;
    widget->Hide();
    if (std::ranges::none_of(hidden_, [&widget](const base::WeakPtr<views::Widget>& other) { return other.get() == widget.get(); })) hidden_.push_back(widget);
  }

  base::WeakPtr<BrowserView> view_;
  raw_ptr<views::Widget> widget_;  // null once it is being destroyed
  bool hid_frame_ = false;
#if BUILDFLAG(IS_MAC)
  bool hid_overlay_ = false, hid_tab_overlay_ = false;
#endif
  views::ViewTracker panel_, focused_before_;
  std::vector<base::WeakPtr<views::Widget>> hidden_;  // shown again afterwards
  base::ScopedMultiSourceObservation<views::Widget, views::WidgetObserver> observed_{this};
  base::WeakPtrFactory<WindowCover> weak_{this};
};

// Covers the windows while the browser is blocked.
class Cover : public BrowserCollectionObserver {
 public:
  static Cover* Get() {
    static base::NoDestructor<Cover> cover;
    return cover.get();
  }

  void Start() {
    if (started_) return;
    started_ = true;
    windows_.Observe(GlobalBrowserCollection::GetInstance());
    plan_ = PlanEnd::Get()->Subscribe(base::BindRepeating(&Cover::Update, weak_.GetWeakPtr()));
    move_ = hosted_move::HostedMove::Get()->Subscribe(base::BindRepeating(&Cover::Update, weak_.GetWeakPtr()));
    Update();
  }

  int HitTest(BrowserView* view, const gfx::Point& point) {
    const auto found = covers_.find(view->browser());
    return found == covers_.end() ? HTNOWHERE : found->second->HitTest(point);
  }

  // BrowserCollectionObserver: a window made while blocked is covered before it is first shown.
  void OnBrowserCreated(BrowserWindowInterface* browser) override { Update(); }
  void OnBrowserClosed(BrowserWindowInterface* browser) override { covers_.erase(browser); }

 private:
  friend class base::NoDestructor<Cover>;
  Cover() = default;

  // Covers, uncovers and redraws to match what the service and the move say now.
  void Update() {
    if (updating_) {
      again_ = true;  // something changed while it was being drawn
      return;
    }
    updating_ = true;
    do {
      again_ = false;
      Draw();
    } while (again_);
    updating_ = false;
  }

  void Draw() {
    const std::optional<Shown>& shown = PlanEnd::Get()->shown();
    // A case QA shows starts over: its list is open or shut as the case says.
    const std::optional<std::pair<View, bool>> qa = shown ? std::optional(std::pair(shown->facts.view, shown->list)) : std::nullopt;
    if (qa != qa_) {
      qa_ = qa;
      list_open_ = shown && shown->list;
      chosen_.clear();
    }
    const Facts facts = ScreenFacts();
    const std::optional<Panel> panel = PanelFor(facts);
    if (!panel) {
      covers_.clear();
      for (const base::WeakPtr<views::Widget>& widget : free_)
        if (widget && !widget->IsClosed()) widget->ShowInactive();
      free_.clear();
      list_open_ = false;
      chosen_.clear();
      chosen_name_.clear();
      kit_note_.clear();
      return;
    }
    Screen screen;
    screen.panel = *panel;
    if (!panel->kit) kit_note_.clear();
    if (panel->kit) screen.kit = shown ? std::string(kQaKit) : hosted_move::HostedMove::Get()->view().kit_code;
    screen.kit_note = kit_note_;
    screen.note = panel->note;
    // The list closes when nothing can be chosen from it (the service can’t be reached, or this Mac must sign in again), and when the move to here goes on after all.
    const bool moving_here = hosted_move::UnderWay(facts.move.state) && facts.move.direction == "home" && !DiskStoppedMove(facts);
    if (!shown && (facts.view.unreachable || facts.view.sign_in_again || moving_here)) list_open_ = false;
    if (list_open_) {
      screen.list = ListFor(facts);
    } else if (!chosen_.empty() && (shown || (facts.view.target && facts.view.target->id == chosen_))) {
      screen.note = ChosenText(chosen_name_);
    }
    GlobalBrowserCollection::GetInstance()->ForEach([this, &screen](BrowserWindowInterface* browser) {
      CoverWindow(browser, screen);
      return true;
    });
    HideFreeWindows();
  }

  // A window that belongs to no browser window (Settings, the Library) has no panel to stand behind: it is hidden, and shown again afterwards. (None is opened meanwhile: their commands are off.)
  void HideFreeWindows() {
    for (views::Widget* widget : FreeWidgets()) {
      if (widget->IsClosed() || !widget->IsVisible() || BrowserView::GetBrowserViewForNativeWindow(widget->GetNativeWindow())) continue;
      widget->Hide();
      free_.push_back(widget->GetWeakPtr());
    }
  }

  void CoverWindow(BrowserWindowInterface* browser, const Screen& screen) {
    auto found = covers_.find(browser);
    if (found == covers_.end()) {
      BrowserView* view = BrowserView::GetBrowserViewForBrowser(browser);
      if (!view || !view->GetWidget() || view->GetWidget()->IsClosed()) return;
      found = covers_.emplace(browser, std::make_unique<WindowCover>(view, base::BindRepeating(&Cover::Pressed, weak_.GetWeakPtr(), view->GetAsWeakPtr()))).first;
    }
    found->second->Show(screen);
  }

  // Posted: what a button does may build the panel it is on again.
  void Pressed(base::WeakPtr<BrowserView> view, Press press) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&Cover::Do, weak_.GetWeakPtr(), view, std::move(press)));
  }

  void Do(base::WeakPtr<BrowserView> view, Press press) {
    PlanEnd* plan = PlanEnd::Get();
    hosted_move::HostedMove* move = hosted_move::HostedMove::Get();
    const bool qa = plan->shown().has_value();  // a case that does not exist: nothing is asked of the move or the account
    chosen_.clear();
    if (press.kind == Press::Kind::kBack) {
      list_open_ = false;
    } else if (press.kind == Press::Kind::kRow) {
      plan->Retarget(press.computer, base::BindOnce(&Cover::Retargeted, weak_.GetWeakPtr(), press.computer, press.name));
    } else {
      const auto done = [] { return base::BindOnce([](std::string) {}); };  // the view says what became of it
      switch (press.action) {
        case Action::kChoose: list_open_ = true; break;
        case Action::kClaim: plan->Claim(done()); break;
        case Action::kSpaceRetry: plan->SpaceCheck(/*later=*/false, done()); break;
        case Action::kLater: plan->SpaceCheck(/*later=*/true, done()); break;
        case Action::kRead: plan->Read(); break;
        case Action::kSignOut: plan->SignOut(); break;
        case Action::kMoveRetry:
          if (!qa) move->Retry();
          break;
        case Action::kCancelMove:
          if (!qa) move->Cancel();
          break;
        case Action::kKitSaved:
          if (!qa) move->KitSaved();
          break;
        case Action::kCopyKit: CopyKit(); break;
        case Action::kSaveKit: SaveKit(view); break;
        // Not in a tab here: it would open behind the panel.
        case Action::kAccountPage: OpenOutsideThisBrowser(cloud::CloudAccount::ServiceOrigin()); break;
        // Settings' own: the panel offers none of them.
        case Action::kResume:
        case Action::kCancelPlan:
        case Action::kCancelAgain: break;
      }
    }
    Update();
  }

  void Retargeted(const std::string& computer, const std::string& name, std::string code) {
    // "changed": someone else chose a moment ago, so the list stays, with that said on it.
    if (code != "changed") list_open_ = false;
    if (code.empty()) {
      chosen_ = computer;
      chosen_name_ = name;
    }
    Update();
  }

  void CopyKit() {
    const std::string kit = PlanEnd::Get()->shown() ? std::string(kQaKit) : hosted_move::HostedMove::Get()->view().kit_code;
    if (kit.empty()) return;
    {
      ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
      writer.MarkAsConfidential();
      writer.WriteText(base::UTF8ToUTF16(kit));
    }
    kit_note_ = "Recovery Kit copied.";
  }

  void SaveKit(base::WeakPtr<BrowserView> view) {
    if (!view || !view->GetWidget() || PlanEnd::Get()->shown()) return;
    phone_sync::SaveRecoveryKitFile(
        view->browser()->GetTabStripModel()->GetActiveWebContents(), view->GetWidget()->GetNativeWindow(),
        base::BindRepeating([] { return hosted_move::HostedMove::Get()->view().kit_code; }), base::BindOnce([] { return Blocked(); }),
        base::BindOnce(&Cover::KitFile, weak_.GetWeakPtr()));
  }

  void KitFile(phone_sync::KitFileResult result) {
    if (result == phone_sync::KitFileResult::kCancelled) return;
    kit_note_ = result == phone_sync::KitFileResult::kSaved ? "Recovery Kit file saved." : "Couldn’t save the Recovery Kit file. Try again.";
    Update();
  }

  bool started_ = false, updating_ = false, again_ = false, list_open_ = false;
  std::string chosen_, chosen_name_, kit_note_;
  std::optional<std::pair<View, bool>> qa_;  // QA only: the case last drawn
  std::map<BrowserWindowInterface*, std::unique_ptr<WindowCover>> covers_;
  std::vector<base::WeakPtr<views::Widget>> free_;  // hidden by HideFreeWindows
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> windows_{this};
  base::CallbackListSubscription plan_, move_;
  base::WeakPtrFactory<Cover> weak_{this};
};

// A navigation a menu asked of a page that is open behind the panel.
class BlockThrottle : public content::NavigationThrottle {
 public:
  using content::NavigationThrottle::NavigationThrottle;
  ThrottleCheckResult WillStartRequest() override { return Blocked() ? CANCEL_AND_IGNORE : PROCEED; }
  const char* GetNameForLogging() override { return "CrescentPlanEndBlockThrottle"; }
};

}  // namespace

void StartCover() { Cover::Get()->Start(); }

bool Blocked() {
  const View& view = PlanEnd::Get()->view();
  return view.signed_in && view.known && view.block;
}

bool CommandBlocked(int command) { return Blocked() && !AllowedCovered(command); }

bool SwallowAppCommand(int command) {
  if (!CommandBlocked(command)) return false;
  const bool asks_for_window =
      command == IDC_NEW_WINDOW || command == IDC_NEW_TAB || command == IDC_NEW_INCOGNITO_WINDOW || command == crescent::kCommandBarCommand;
  return !asks_for_window || !GlobalBrowserCollection::GetInstance()->IsEmpty();
}

int CoverHitTest(BrowserView* view, const gfx::Point& point) { return Blocked() ? Cover::Get()->HitTest(view, point) : HTNOWHERE; }

void AddBlockThrottle(content::NavigationThrottleRegistry& registry) {
  if (!Blocked()) return;
  content::NavigationHandle& handle = registry.GetNavigationHandle();
  // Only what the person asked of a page that is there: a page's own navigations go on, a tab being restored loads, and a link from another app opens in a tab of its own behind the panel.
  if (!handle.IsInPrimaryMainFrame() || handle.IsRendererInitiated() || handle.GetReloadType() != content::ReloadType::NONE ||
      handle.GetRestoreType() != content::RestoreType::kNotRestored)
    return;
  const ui::PageTransition transition = handle.GetPageTransition();
  if (!ui::PageTransitionCoreTypeIs(transition, ui::PAGE_TRANSITION_AUTO_BOOKMARK) && !ui::PageTransitionCoreTypeIs(transition, ui::PAGE_TRANSITION_TYPED)) return;
  content::WebContents* contents = handle.GetWebContents();
  if (!contents || contents->GetController().GetLastCommittedEntry()->IsInitialEntry()) return;
  if (!GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(contents)) return;
  registry.AddThrottle(std::make_unique<BlockThrottle>(registry));
}

}  // namespace crescent::plan_end
