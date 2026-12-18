// Copyright 2026 Crescent Authors. MIT License.
// "Move To": the tab menu's submenu (MakeMoveToMenu) and, under "Find Folder…",
// a panel. The submenu is a real menu submenu, so it opens on hover next to its
// item, is as tall as its rows, and takes the arrow keys, Return and Escape as
// any submenu does (the tab menu is a native menu on macOS, which cannot hold
// a text box, hence the panel for finding a folder by typing). The Spaces are
// its rows; each opens a submenu of "Pin at Top Level", "Keep in Today", the
// last folders used and the Space's folders (a folder with folders in it is a
// submenu), then "Remind Me" with the times, each time opening the same places
// to pin at. The panel has the Spaces on the left; hovering one shows its
// folders on the right, with a box that filters them as you type, the last
// folders used, a first choice that pins the tab at the top level of the Space
// and the "Remind me" chips. Rules: crescent/move_to_policy.h; the move itself:
// MoveTabsTo (folder_views.cc).
#include <algorithm>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/i18n/time_formatting.h"
#include "base/time/time.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "crescent/subtle_scroll.h"
#include "crescent/folder_registry.h"
#include "crescent/move_to_policy.h"
#include "crescent/space_icon_policy.h"
#include "crescent/snooze_policy.h"
#include "crescent/space_theme_editor.h"
#include "crescent/workspace_commands.h"
#include "crescent/space_create_policy.h"
#include "crescent/workspace_prefs.h"
#include "crescent/workspace_registry.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/color/color_id.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/text_constants.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/widget/widget.h"

namespace crescent {
namespace {

constexpr int kSpacesWidth = 190;
constexpr int kPaneWidth = 320;
constexpr int kRowHeight = 28;
// The folder list is as tall as its rows, from one row up to this much.
constexpr int kListHeight = 280;
constexpr int kFieldHeight = 30;
// "Remind me": a label, the chips, and when it wakes.
constexpr int kChipsHeight = 78;
constexpr int kPad = 6;

// One row of either column: a lead mark, a name, a trailing note. The mouse
// moving onto it highlights it; a click picks it (the lead mark has a click
// of its own on tree rows: it opens or closes the folder).
class PanelRow : public views::View {
  METADATA_HEADER(PanelRow, views::View)

 public:
  struct Spec {
    std::u16string lead, text, trailing;
    int indent = 0;
    bool enabled = true;
    // Lit while the pointer is on it (a row that is no choice of the list, "New Space…").
    bool lit_on_hover = false;
  };
  PanelRow(Spec spec, base::RepeatingClosure click, base::RepeatingClosure hover,
           base::RepeatingClosure lead_click = base::RepeatingClosure())
      : enabled_(spec.enabled), lit_on_hover_(spec.lit_on_hover), click_(std::move(click)), hover_(std::move(hover)),
        lead_click_(std::move(lead_click)) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(0, 8 + spec.indent, 0, 8), 4));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    lead_ = AddChildView(std::make_unique<views::Label>(spec.lead));
    lead_->SetPreferredSize(gfx::Size(18, kRowHeight));
    lead_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    text_ = AddChildView(std::make_unique<views::Label>(spec.text));
    text_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    text_->SetElideBehavior(gfx::ELIDE_TAIL);
    layout->SetFlexForView(text_, 1);
    trailing_ = AddChildView(std::make_unique<views::Label>(spec.trailing));
    trailing_->SetElideBehavior(gfx::ELIDE_MIDDLE);
    trailing_->SetMaximumWidthSingleLine(150);
    for (views::Label* label : {lead_.get(), text_.get(), trailing_.get()}) {
      label->SetSubpixelRenderingEnabled(false);
      label->SetAutoColorReadabilityEnabled(false);
      label->SetCanProcessEventsWithinSubtree(false);
    }
    lead_->SetEnabledColor(ui::kColorMenuItemForegroundSecondary);
    text_->SetEnabledColor(enabled_ ? ui::kColorMenuItemForeground : ui::kColorMenuItemForegroundDisabled);
    trailing_->SetEnabledColor(ui::kColorMenuItemForegroundSecondary);
    SetPreferredSize(gfx::Size(1, kRowHeight));
    GetViewAccessibility().SetRole(ax::mojom::Role::kMenuItem);
    GetViewAccessibility().SetName(spec.text + (spec.trailing.empty() ? u"" : u", " + spec.trailing));
  }
  bool enabled() const { return enabled_; }
  void SetHighlighted(bool on) {
    if (highlighted_ == on) return;
    highlighted_ = on;
    const bool lit = on && enabled_;
    text_->SetEnabledColor(!enabled_ ? ui::kColorMenuItemForegroundDisabled
                                       : lit ? ui::kColorMenuItemForegroundSelected : ui::kColorMenuItemForeground);
    SchedulePaint();
  }
  void OnPaintBackground(gfx::Canvas* canvas) override {
    if (!highlighted_ || !enabled_ || !GetColorProvider()) return;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(GetColorProvider()->GetColor(ui::kColorMenuItemBackgroundSelected));
    canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), 6, flags);
  }
  void OnMouseEntered(const ui::MouseEvent&) override {
    if (lit_on_hover_) SetHighlighted(true);
    if (hover_) hover_.Run();
  }
  void OnMouseExited(const ui::MouseEvent&) override {
    if (lit_on_hover_) SetHighlighted(false);
  }
  void OnMouseMoved(const ui::MouseEvent&) override { if (hover_ && !highlighted_) hover_.Run(); }
  bool OnMousePressed(const ui::MouseEvent& event) override { return event.IsOnlyLeftMouseButton(); }
  void OnMouseReleased(const ui::MouseEvent& event) override {
    if (!enabled_ || !HitTestPoint(event.location())) return;
    // After this handler has returned: the action rebuilds the rows, this one included.
    const base::RepeatingClosure action = lead_click_ && lead_->bounds().Contains(event.location()) ? lead_click_ : click_;
    if (action) base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, action);
  }

 private:
  bool enabled_ = true;
  bool lit_on_hover_ = false;
  bool highlighted_ = false;
  raw_ptr<views::Label> lead_, text_, trailing_;
  base::RepeatingClosure click_, hover_, lead_click_;
};
BEGIN_METADATA(PanelRow)
END_METADATA

// One of the "Remind me" chips: Off, 1h, 3h, Tomorrow, Next week.
class Chip : public views::View {
  METADATA_HEADER(Chip, views::View)

 public:
  Chip(std::u16string text, bool selected, base::RepeatingClosure click)
      : selected_(selected), click_(std::move(click)) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                        gfx::Insets::VH(3, 9)));
    auto* label = AddChildView(std::make_unique<views::Label>(text));
    label->SetSubpixelRenderingEnabled(false);
    label->SetAutoColorReadabilityEnabled(false);
    label->SetFontList(label->font_list().DeriveWithSizeDelta(-1));
    label->SetEnabledColor(selected ? ui::kColorSysOnPrimary : ui::kColorMenuItemForeground);
    label->SetCanProcessEventsWithinSubtree(false);
    GetViewAccessibility().SetRole(ax::mojom::Role::kRadioButton);
    GetViewAccessibility().SetName(text == u"Off" ? std::u16string(u"No reminder") : u"Remind me: " + text);
    GetViewAccessibility().SetCheckedState(selected ? ax::mojom::CheckedState::kTrue : ax::mojom::CheckedState::kFalse);
  }
  void OnPaintBackground(gfx::Canvas* canvas) override {
    if (!GetColorProvider()) return;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(GetColorProvider()->GetColor(selected_ ? ui::kColorSysPrimary : ui::kColorMenuSeparator));
    canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), 11, flags);
  }
  bool OnMousePressed(const ui::MouseEvent& event) override { return event.IsOnlyLeftMouseButton(); }
  void OnMouseReleased(const ui::MouseEvent& event) override {
    // After this handler has returned: choosing a chip builds the chips again.
    if (HitTestPoint(event.location()) && click_) base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, click_);
  }

 private:
  bool selected_;
  base::RepeatingClosure click_;
};
BEGIN_METADATA(Chip)
END_METADATA

// Keys the panel handles go to it, not to focus traversal.
class FilterField : public views::Textfield {
  METADATA_HEADER(FilterField, views::Textfield)

 public:
  bool SkipDefaultKeyEventProcessing(const ui::KeyEvent& event) override {
    switch (event.key_code()) {
      case ui::VKEY_TAB:
      case ui::VKEY_ESCAPE:
      case ui::VKEY_RETURN:
      case ui::VKEY_UP:
      case ui::VKEY_DOWN:
        return true;
      default:
        return views::Textfield::SkipDefaultKeyEventProcessing(event);
    }
  }
};
BEGIN_METADATA(FilterField)
END_METADATA

class PanelBubble : public views::BubbleDialogDelegate {
 public:
  PanelBubble(views::View* anchor, gfx::Point at)
      : views::BubbleDialogDelegate(anchor, views::BubbleBorder::FLOAT, views::BubbleBorder::STANDARD_SHADOW),
        at_(at) {
    SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
    set_margins(gfx::Insets());
    SetShowCloseButton(false);
    SetShowTitle(false);
    SetTitle(u"Move to");
    SetAccessibleTitle(u"Move to");
    set_adjust_if_offscreen(false);
    set_highlight_button_when_shown(false);
    set_focus_traversable_from_anchor_view(false);
    set_close_on_deactivate(true);
    SetAnchorRect(gfx::Rect(at, gfx::Size(1, 1)));
  }
  // Where the menu was: the panel's corner at the pointer, kept on the screen.
  gfx::Rect GetBubbleBounds() override {
    gfx::Rect bounds = views::BubbleDialogDelegate::GetBubbleBounds();
    bounds.set_origin(gfx::Point(at_.x() - 8, at_.y() - 8));
    bounds.AdjustToFit(display::Screen::Get()->GetDisplayNearestPoint(at_).work_area());
    return bounds;
  }

 private:
  gfx::Point at_;
};

struct MoveSpace {
  std::string id;
  std::u16string name, icon;
};

// The Spaces a tab can move to, in the sidebar's order.
std::vector<MoveSpace> ReadMoveSpaces(BrowserWindowInterface* browser) {
  std::vector<MoveSpace> spaces;
  if (const auto* list = browser->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref).FindList("spaces"))
    for (const auto& value : *list) {
      const auto& record = value.GetDict();
      if (!SpaceListedInRow(record.FindBool(kSpaceDraftKey).value_or(false))) continue;  // a Space still being made is no place to move to
      spaces.push_back({*record.FindString("id"), base::UTF8ToUTF16(*record.FindString("name")), SpaceIcon(record)});
    }
  return spaces;
}

std::vector<MoveFolder> ReadMoveFolders(BrowserWindowInterface* browser, const std::string& space) {
  std::vector<MoveFolder> out;
  const auto& data = browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref);
  if (const auto* list = data.FindList("folders"))
    for (const auto& value : *list) {
      const auto& record = value.GetDict();
      if (*record.FindString("space_id") == space)
        out.push_back({*record.FindString("id"), *record.FindString("parent_id"),
                       base::UTF8ToUTF16(*record.FindString("name"))});
    }
  return out;
}

// Where the tabs are now (crescent/move_to_policy.h MoveFacts).
MoveFacts ReadMoveFacts(BrowserWindowInterface* browser, const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs) {
  MoveFacts facts;
  bool first = true;
  std::optional<std::string> folder;
  for (const auto& weak : tabs) {
    tabs::TabInterface* tab = weak.get();
    if (!tab) continue;
    if (first) facts.space = SpaceForTab(browser, tab);
    first = false;
    facts.any_pinned |= tab->IsPinned();
    const std::string here = tab->IsPinned() ? TabFolder(tab->GetContents()) : std::string("\u0001today");
    if (!folder) folder = here;
    else if (*folder != here) facts.uniform = false;
  }
  facts.all_pinned = std::ranges::all_of(tabs, [](const auto& weak) { return weak && weak->IsPinned(); });
  facts.folder = facts.uniform && facts.all_pinned && folder ? *folder : std::string();
  return facts;
}

// The tabs, all still open; nothing when one has closed meanwhile, because a move is all or nothing.
std::vector<tabs::TabInterface*> LiveTabs(const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs) {
  std::vector<tabs::TabInterface*> live;
  for (const auto& weak : tabs) {
    if (!weak) return {};
    live.push_back(weak.get());
  }
  return live;
}

// "Remind me" times, read when the choice is made: the same in the submenu and the chips.
MoveTarget MoveTargetFor(const std::string& space, const std::string& folder, bool pin, int remind) {
  MoveTarget target;
  target.space = space;
  target.folder = folder;
  target.pin = pin;
  if (remind >= 0) target.snooze_until_ms = crescent::SnoozePresets(base::Time::Now())[static_cast<size_t>(remind)].until_ms;
  return target;
}

// "New Space…": the Space is made in the sidebar panel; the tabs follow it once it is created.
void StartNewSpaceFor(base::WeakPtr<BrowserWindowInterface> browser, std::vector<base::WeakPtr<tabs::TabInterface>> tabs) {
  if (!browser) return;
  ShowCreateSpacePanel(browser.get(), base::BindOnce(
      [](std::vector<base::WeakPtr<tabs::TabInterface>> tabs, const std::string& space) {
        const auto live = LiveTabs(tabs);
        if (!live.empty()) MoveTabsToCreatedSpace(live, space);
      }, std::move(tabs)));
}

enum class Kind { kPinTop, kToday, kFolder };
struct Choice {
  Kind kind = Kind::kPinTop;
  std::string folder;
  bool enabled = true;
  std::string tree_id;  // A tree row: the folder it opens and closes.
};

class MoveToPanel : public views::TextfieldController {
 public:
  MoveToPanel(BrowserWindowInterface* browser, std::vector<base::WeakPtr<tabs::TabInterface>> tabs, gfx::Point at)
      : browser_(browser->GetWeakPtr()), tabs_(std::move(tabs)), at_(at) {}
  ~MoveToPanel() override = default;

  bool Show();
  void Close() {
    if (widget_) widget_->Close();
  }

  // views::TextfieldController:
  void ContentsChanged(views::Textfield*, const std::u16string&) override { BuildPane(); }
  bool HandleKeyEvent(views::Textfield* sender, const ui::KeyEvent& event) override;

 private:
  using Space = MoveSpace;
  void ReadWorld();
  std::vector<MoveFolder> FoldersOf(const std::string& space) const { return ReadMoveFolders(browser_.get(), space); }
  void BuildSpaces();
  void BuildPane();
  void AddLabel(const std::u16string& text);
  void AddChoice(PanelRow::Spec spec, Choice choice);
  void SetSpace(const std::string& id);
  void SetActive(size_t index);
  void Step(int direction);
  void Pick(size_t index);
  void ToggleOpen(const std::string& folder);
  void NewSpace();
  void SetSnooze(int index);
  void BuildChips();
  std::u16string WakeText(int64_t until_ms) const;
  bool FolderRow(size_t index) const { return index < choices_.size() && !choices_[index].tree_id.empty(); }

  base::WeakPtr<BrowserWindowInterface> browser_;
  std::vector<base::WeakPtr<tabs::TabInterface>> tabs_;
  gfx::Point at_;
  std::vector<Space> spaces_;
  MoveFacts facts_;
  std::string space_;  // The Space shown on the right.
  std::set<std::string> open_;
  std::vector<Choice> choices_;
  std::vector<raw_ptr<PanelRow>> rows_;
  size_t active_ = 0;
  std::unique_ptr<PanelBubble> bubble_;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<views::View> spaces_view_, list_;
  raw_ptr<views::ScrollView> scroll_;
  raw_ptr<FilterField> field_;
  int snooze_ = -1;  // The chip chosen (an index into SnoozePresets), -1 for Off.
  raw_ptr<views::View> chips_;
  raw_ptr<views::Label> wake_;
  std::vector<raw_ptr<PanelRow>> space_rows_;
  base::WeakPtrFactory<MoveToPanel> weak_{this};
};

std::unique_ptr<MoveToPanel>& OpenPanel() {
  static base::NoDestructor<std::unique_ptr<MoveToPanel>> panel;
  return *panel;
}

void MoveToPanel::ReadWorld() {
  auto* browser = browser_.get();
  spaces_ = ReadMoveSpaces(browser);
  facts_ = ReadMoveFacts(browser, tabs_);
  space_ = facts_.space;
}

bool MoveToPanel::Show() {
  auto* browser = browser_.get();
  auto* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (!view || !view->GetWidget() || tabs_.empty()) return false;
  ReadWorld();
  if (spaces_.empty()) return false;
  open_ = MoveAncestors(FoldersOf(space_), MoveCurrentFolder(facts_, space_));
  bubble_ = std::make_unique<PanelBubble>(view, at_);
  auto contents = std::make_unique<views::View>();
  auto* layout = contents->SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(kPad, kPad), 6));
  layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStart);
  spaces_view_ = contents->AddChildView(std::make_unique<views::View>());
  // As tall as its rows: the panel is no taller than what it shows.
  spaces_view_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical))
      ->set_minimum_cross_axis_size(kSpacesWidth);
  spaces_view_->GetViewAccessibility().SetRole(ax::mojom::Role::kMenu);
  spaces_view_->GetViewAccessibility().SetName(u"Spaces");
  auto* pane = contents->AddChildView(std::make_unique<views::View>());
  pane->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
                                                           gfx::Insets(), 4));
  auto field = std::make_unique<FilterField>();
  field->SetController(this);
  field->SetPlaceholderText(u"Filter folders…");
  field->GetViewAccessibility().SetName(u"Filter folders");
  field->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(4, 8)));
  field->SetBackgroundColor(SK_ColorTRANSPARENT);
  field->SetPreferredSize(gfx::Size(kPaneWidth, kFieldHeight));
  field_ = pane->AddChildView(std::move(field));
  auto scroll = std::make_unique<views::ScrollView>();
  crescent::UseSubtleScrollBars(scroll.get(), ui::kColorMenuItemForeground);
  scroll->SetDrawOverflowIndicator(false);
  scroll->SetBackgroundColor(std::nullopt);
  scroll->ClipHeightTo(kRowHeight, kListHeight);
  auto list = std::make_unique<views::View>();
  list->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical));
  list_ = list.get();
  scroll_ = pane->AddChildView(std::move(scroll));
  scroll_->SetContents(std::move(list));
  // Remind me: pick a time first, then a folder, and the tab is pinned there and sleeps until then.
  auto* remind = pane->AddChildView(std::make_unique<views::View>());
  remind->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
                                                              gfx::Insets::VH(2, 6), 4));
  remind->SetPreferredSize(gfx::Size(kPaneWidth, kChipsHeight));
  auto* remind_label = remind->AddChildView(std::make_unique<views::Label>(u"Remind me"));
  remind_label->SetEnabledColor(ui::kColorMenuItemForegroundSecondary);
  remind_label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  remind_label->SetSubpixelRenderingEnabled(false);
  chips_ = remind->AddChildView(std::make_unique<views::View>());
  chips_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                              gfx::Insets(), 4));
  chips_->GetViewAccessibility().SetRole(ax::mojom::Role::kRadioGroup);
  chips_->GetViewAccessibility().SetName(u"Remind me");
  wake_ = remind->AddChildView(std::make_unique<views::Label>());
  wake_->SetEnabledColor(ui::kColorMenuItemForegroundSecondary);
  wake_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  wake_->SetSubpixelRenderingEnabled(false);
  BuildChips();
  BuildSpaces();
  BuildPane();
  bubble_->SetContentsView(std::move(contents));
  bubble_->SetInitiallyFocusedView(field_);
  widget_ = views::BubbleDialogDelegate::CreateBubble(
      bubble_.get(), base::BindOnce(
                         [](base::WeakPtr<MoveToPanel> panel, views::Widget::ClosedReason) {
                           if (!panel) return;
                           // After the widget has gone: this object owns both.
                           base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
                               FROM_HERE, base::BindOnce([](base::WeakPtr<MoveToPanel> panel) {
                                 if (panel && OpenPanel().get() == panel.get()) OpenPanel().reset();
                               }, panel));
                         },
                         weak_.GetWeakPtr()));
  if (!widget_) return false;
  widget_->Show();
  field_->RequestFocus();
  return true;
}

void MoveToPanel::BuildSpaces() {
  spaces_view_->RemoveAllChildViews();
  space_rows_.clear();
  for (const Space& space : spaces_) {
    const std::u16string lead = space.id == facts_.space ? u"✓" : space.icon;
    auto* row = spaces_view_->AddChildView(std::make_unique<PanelRow>(
        PanelRow::Spec{lead, space.name, u"›", 0, true},
        base::BindRepeating(&MoveToPanel::SetSpace, weak_.GetWeakPtr(), space.id),
        base::BindRepeating(&MoveToPanel::SetSpace, weak_.GetWeakPtr(), space.id)));
    row->SetHighlighted(space.id == space_);
    space_rows_.push_back(row);
  }
  auto* sep = spaces_view_->AddChildView(std::make_unique<views::View>());
  sep->SetPreferredSize(gfx::Size(1, 1));
  sep->SetProperty(views::kMarginsKey, gfx::Insets::VH(4, 8));
  sep->SetBackground(views::CreateSolidBackground(ui::kColorMenuSeparator));
  // One Create a Space panel at a time: with one open, the tabs would not follow this one.
  const bool can_create = !IsCreateSpacePanelOpen(browser_.get());
  spaces_view_->AddChildView(std::make_unique<PanelRow>(
      PanelRow::Spec{u"+", u"New Space…", can_create ? u"" : u"already open", 0, can_create, /*lit_on_hover=*/true},
      base::BindRepeating(&MoveToPanel::NewSpace, weak_.GetWeakPtr()), base::RepeatingClosure()));
}

void MoveToPanel::AddLabel(const std::u16string& text) {
  auto* label = list_->AddChildView(std::make_unique<views::Label>(text));
  label->SetEnabledColor(ui::kColorMenuItemForegroundSecondary);
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  label->SetSubpixelRenderingEnabled(false);
  label->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(6, 10, 2, 0)));
}

void MoveToPanel::AddChoice(PanelRow::Spec spec, Choice choice) {
  const size_t index = choices_.size();
  auto hover = base::BindRepeating(&MoveToPanel::SetActive, weak_.GetWeakPtr(), index);
  base::RepeatingClosure lead;
  if (!choice.tree_id.empty())
    lead = base::BindRepeating(&MoveToPanel::ToggleOpen, weak_.GetWeakPtr(), choice.tree_id);
  spec.enabled = choice.enabled;
  auto* row = list_->AddChildView(std::make_unique<PanelRow>(
      std::move(spec), base::BindRepeating(&MoveToPanel::Pick, weak_.GetWeakPtr(), index), hover, std::move(lead)));
  rows_.push_back(row);
  choices_.push_back(std::move(choice));
}

void MoveToPanel::BuildPane() {
  list_->RemoveAllChildViews();
  rows_.clear();
  choices_.clear();
  const auto folders = FoldersOf(space_);
  const std::string current_folder = MoveCurrentFolder(facts_, space_);
  const std::u16string query(field_->GetText());
  if (!MoveFold(query).empty()) {
    for (const MoveMatch& match : FilterMoveFolders(folders, query, current_folder)) {
      Choice choice;
      choice.kind = Kind::kFolder;
      choice.folder = match.id;
      choice.enabled = !match.current;
      AddChoice({u"📁", match.name, match.current ? u"current" : match.path, 0, true}, std::move(choice));
    }
    if (choices_.empty()) AddLabel(u"No folders match");
  } else {
    // The first choice: pinned at the top level of the Space.
    {
      Choice choice;
      choice.kind = Kind::kPinTop;
      // Already at the top level: there is nothing to move, unless it is to be snoozed there.
      choice.enabled = MovePinTopEnabled(facts_, space_, snooze_ >= 0);
      const std::u16string note = snooze_ >= 0 ? u"⏰ " + crescent::SnoozeChipName(static_cast<size_t>(snooze_)) + u" · ⏎" : u"⏎";
      AddChoice({u"📌", u"Pin at top level", choice.enabled || snooze_ >= 0 ? note : u"current", 0, true}, std::move(choice));
    }
    if (MoveKeepTodayShown(facts_, space_, snooze_ >= 0)) {
      Choice choice;
      choice.kind = Kind::kToday;
      AddChoice({u"", u"Keep in Today", u"", 0, true}, std::move(choice));
    }
    std::set<std::string> live;
    for (const auto& folder : folders) live.insert(folder.id);
    std::vector<std::string> recent;
    for (const auto& value : browser_->GetProfile()->GetPrefs()->GetList(kMoveRecentPref))
      if (value.is_string()) recent.push_back(value.GetString());
    const auto shown = MoveRecentFor(recent, live, current_folder);
    if (!shown.empty()) {
      AddLabel(u"Recent");
      for (const auto& id : shown) {
        auto segments = MoveSegments(folders, id);
        const std::u16string name = segments.empty() ? u"" : segments.back();
        if (!segments.empty()) segments.pop_back();
        Choice choice;
        choice.kind = Kind::kFolder;
        choice.folder = id;
        AddChoice({u"📁", name, MovePathText(segments), 0, true}, std::move(choice));
      }
    }
    if (folders.empty()) {
      AddLabel(u"No folders in this Space");
    } else {
      AddLabel(u"Folders");
      for (const MoveRow& row : MoveTreeRows(folders, open_, current_folder)) {
        Choice choice;
        choice.kind = Kind::kFolder;
        choice.folder = row.id;
        choice.enabled = !row.current;
        choice.tree_id = row.has_children ? row.id : std::string();
        const std::u16string arrow = row.has_children ? (row.open ? u"▾" : u"›") : u"";
        AddChoice({arrow, u"📁 " + row.name, row.current ? u"current" : u"",
                   static_cast<int>(std::min<size_t>(row.depth, 8)) * 14, true}, std::move(choice));
      }
    }
  }
  active_ = 0;
  while (active_ < choices_.size() && !choices_[active_].enabled) ++active_;
  if (active_ < rows_.size()) rows_[active_]->SetHighlighted(true);
  list_->InvalidateLayout();
  // The list is as tall as its rows, so the panel is too.
  if (bubble_ && widget_) bubble_->SizeToContents();
}

std::u16string MoveToPanel::WakeText(int64_t until_ms) const {
  const base::Time at = base::Time::FromMillisecondsSinceUnixEpoch(until_ms);
  base::Time::Exploded now, then;
  base::Time::Now().LocalExplode(&now);
  at.LocalExplode(&then);
  const std::u16string time = base::TimeFormatTimeOfDay(at);
  if (now.year == then.year && now.month == then.month && now.day_of_month == then.day_of_month) return u"today " + time;
  const base::Time::Exploded& n = now;
  const int64_t days = (at - base::Time::Now()).InDays();
  if (days <= 1 && then.day_of_week == (n.day_of_week + 1) % 7) return u"tomorrow " + time;
  return crescent::SnoozeWeekday(then.day_of_week) + u" " + time;
}

void MoveToPanel::BuildChips() {
  chips_->RemoveAllChildViews();
  const auto chip = [&](std::u16string text, int index) {
    chips_->AddChildView(std::make_unique<Chip>(std::move(text), snooze_ == index,
                                                base::BindRepeating(&MoveToPanel::SetSnooze, weak_.GetWeakPtr(), index)));
  };
  chip(u"Off", -1);
  for (int i = 0; i < 4; ++i) chip(crescent::SnoozeChipName(static_cast<size_t>(i)), i);
  const auto presets = crescent::SnoozePresets(base::Time::Now());
  wake_->SetText(snooze_ >= 0 ? u"Snoozed until " + WakeText(presets[static_cast<size_t>(snooze_)].until_ms)
                              : std::u16string());
}

void MoveToPanel::SetSnooze(int index) {
  if (index < -1 || index > 3 || index == snooze_) return;
  snooze_ = index;
  BuildChips();
  BuildPane();
}

void MoveToPanel::SetSpace(const std::string& id) {
  if (id == space_) return;
  space_ = id;
  open_ = MoveAncestors(FoldersOf(id), MoveCurrentFolder(facts_, id));
  field_->SetText(std::u16string());
  for (size_t i = 0; i < spaces_.size() && i < space_rows_.size(); ++i)
    space_rows_[i]->SetHighlighted(spaces_[i].id == space_);
  BuildPane();
}

void MoveToPanel::SetActive(size_t index) {
  if (index >= rows_.size() || index == active_ || !choices_[index].enabled) return;
  if (active_ < rows_.size()) rows_[active_]->SetHighlighted(false);
  active_ = index;
  rows_[active_]->SetHighlighted(true);
}

void MoveToPanel::Step(int direction) {
  const int count = static_cast<int>(rows_.size());
  if (count == 0) return;
  int at = static_cast<int>(active_);
  for (int tries = 0; tries < count; ++tries) {
    at = (at + direction + count) % count;
    if (choices_[static_cast<size_t>(at)].enabled) break;
  }
  SetActive(static_cast<size_t>(at));
  rows_[static_cast<size_t>(at)]->ScrollViewToVisible();
}

void MoveToPanel::ToggleOpen(const std::string& folder) {
  // The row that was lit stays lit (the folder that was opened or closed).
  const std::string keep = active_ < choices_.size() ? choices_[active_].folder : std::string();
  if (!open_.erase(folder)) open_.insert(folder);
  BuildPane();
  if (keep.empty()) return;
  for (size_t i = 0; i < choices_.size(); ++i)
    if (choices_[i].enabled && choices_[i].kind == Kind::kFolder && choices_[i].folder == keep) {
      SetActive(i);
      rows_[i]->ScrollViewToVisible();
      break;
    }
}

void MoveToPanel::Pick(size_t index) {
  if (index >= choices_.size() || !choices_[index].enabled) return;
  const Choice choice = choices_[index];
  // A tab that closed meanwhile cancels the move: it is all or nothing.
  const auto live = LiveTabs(tabs_);
  if (!live.empty() && browser_)
    MoveTabsTo(live, MoveTargetFor(space_, choice.kind == Kind::kFolder ? choice.folder : std::string(),
                                   choice.kind != Kind::kToday, snooze_));
  Close();
}

void MoveToPanel::NewSpace() {
  auto weak_browser = browser_;
  auto tabs = tabs_;
  Close();
  // After the panel has closed.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&StartNewSpaceFor, std::move(weak_browser), std::move(tabs)));
}

bool MoveToPanel::HandleKeyEvent(views::Textfield* sender, const ui::KeyEvent& event) {
  if (event.type() != ui::EventType::kKeyPressed) return false;
  const bool empty = sender->GetText().empty();
  switch (event.key_code()) {
    case ui::VKEY_ESCAPE:
      if (!empty) sender->SetText(std::u16string());
      else Close();
      if (!empty) BuildPane();
      return true;
    case ui::VKEY_RETURN:
      Pick(active_);
      return true;
    case ui::VKEY_DOWN:
    case ui::VKEY_UP: {
      const int direction = event.key_code() == ui::VKEY_DOWN ? 1 : -1;
      if (event.IsAltDown()) {
        // ⌥↑ and ⌥↓ change the Space.
        const int count = static_cast<int>(spaces_.size());
        for (int i = 0; i < count; ++i) {
          if (spaces_[static_cast<size_t>(i)].id != space_) continue;
          SetSpace(spaces_[static_cast<size_t>((i + direction + count) % count)].id);
          break;
        }
      } else {
        Step(direction);
      }
      return true;
    }
    case ui::VKEY_RIGHT:
      if (event.IsAltDown()) {
        SetSnooze(std::min(snooze_ + 1, 3));
        return true;
      }
      if (empty && FolderRow(active_) && !open_.contains(choices_[active_].tree_id)) {
        ToggleOpen(choices_[active_].tree_id);
        return true;
      }
      return false;
    case ui::VKEY_LEFT:
      if (event.IsAltDown()) {
        SetSnooze(std::max(snooze_ - 1, -1));
        return true;
      }
      if (empty && FolderRow(active_) && open_.contains(choices_[active_].tree_id)) {
        ToggleOpen(choices_[active_].tree_id);
        return true;
      }
      return false;
    default:
      return false;
  }
}

// The tab menu's Move To submenu. Every submenu of it shares this one delegate, so each item has a command
// id of its own: kFirstCommand and up, an index into actions_ (the ids of Chromium's tab menu are all lower or
// much higher). The picks run a moment after the menu has closed, which may tear this object down.
class MoveToMenu : public ui::SimpleMenuModel, public ui::SimpleMenuModel::Delegate {
 public:
  MoveToMenu(BrowserWindowInterface* browser, std::vector<base::WeakPtr<tabs::TabInterface>> tabs)
      : ui::SimpleMenuModel(this), browser_(browser->GetWeakPtr()), tabs_(std::move(tabs)) {}

  // False when there is no Space to move to.
  bool Build();

  // ui::SimpleMenuModel::Delegate:
  bool IsCommandIdEnabled(int command) const override {
    const size_t index = static_cast<size_t>(command - kFirstCommand);
    return command >= kFirstCommand && index < actions_.size() && actions_[index].enabled;
  }
  void ExecuteCommand(int command, int event_flags) override;

 private:
  static constexpr int kFirstCommand = 20000;
  // A very large Profile gets the first of its folders only: the ids stay below Chromium's (33000 and up).
  static constexpr size_t kMaxActions = 10000;
  enum class ActionKind { kSubmenu, kPlace, kNewSpace, kFindFolder };
  struct Action {
    ActionKind kind = ActionKind::kPlace;
    std::string space, folder;
    bool pin = true;
    int remind = -1;  // An index into SnoozePresets, -1 for no reminder.
    bool enabled = true;
  };

  ui::SimpleMenuModel* NewMenu() {
    models_.push_back(std::make_unique<ui::SimpleMenuModel>(this));
    return models_.back().get();
  }
  // The command id of a new action, or -1 when there is no room for more.
  int Add(Action action) {
    if (actions_.size() >= kMaxActions) return -1;
    actions_.push_back(std::move(action));
    return kFirstCommand + static_cast<int>(actions_.size()) - 1;
  }
  void AddPlace(ui::SimpleMenuModel* menu, const std::u16string& label, const std::string& space,
                const std::string& folder, bool pin, int remind, bool enabled) {
    Action action;
    action.space = space;
    action.folder = folder;
    action.pin = pin;
    action.remind = remind;
    action.enabled = enabled;
    if (const int command = Add(std::move(action)); command >= 0) menu->AddItem(command, label);
  }
  void AddSubmenu(ui::SimpleMenuModel* menu, const std::u16string& label, ui::SimpleMenuModel* submenu) {
    Action action;
    action.kind = ActionKind::kSubmenu;
    if (const int command = Add(std::move(action)); command >= 0) menu->AddSubMenu(command, label, submenu);
  }
  void AddPlaces(ui::SimpleMenuModel* menu, const MoveSpace& space, int remind);
  void AddFolders(ui::SimpleMenuModel* menu, const MoveSpace& space, const std::vector<MoveFolder>& folders, int remind);
  std::u16string RemindLabel(const crescent::SnoozePreset& preset) const;

  base::WeakPtr<BrowserWindowInterface> browser_;
  std::vector<base::WeakPtr<tabs::TabInterface>> tabs_;
  MoveFacts facts_;
  std::vector<Action> actions_;
  std::vector<std::unique_ptr<ui::SimpleMenuModel>> models_;
};

// "In 1 hour (7:15 pm)", the way the Snooze submenu words its times.
std::u16string MoveToMenu::RemindLabel(const crescent::SnoozePreset& preset) const {
  const base::Time at = base::Time::FromMillisecondsSinceUnixEpoch(preset.until_ms);
  std::u16string time = base::TimeFormatTimeOfDay(at);
  if (preset.weekday) {
    base::Time::Exploded local;
    at.LocalExplode(&local);
    time = crescent::SnoozeWeekday(local.day_of_week) + u" " + time;
  }
  return preset.title + u" (" + time + u")";
}

bool MoveToMenu::Build() {
  auto* browser = browser_.get();
  if (!browser) return false;
  const std::vector<MoveSpace> spaces = ReadMoveSpaces(browser);
  if (spaces.empty()) return false;
  facts_ = ReadMoveFacts(browser, tabs_);
  const auto presets = crescent::SnoozePresets(base::Time::Now());
  for (const MoveSpace& space : spaces) {
    auto* menu = NewMenu();
    AddPlaces(menu, space, -1);
    // Remind me: a time first, then the place; the tabs are pinned there and sleep until then.
    auto* remind = NewMenu();
    for (size_t i = 0; i < presets.size() && i < 4; ++i) {
      auto* places = NewMenu();
      AddPlaces(places, space, static_cast<int>(i));
      AddSubmenu(remind, RemindLabel(presets[i]), places);
    }
    menu->AddSeparator(ui::NORMAL_SEPARATOR);
    AddSubmenu(menu, u"Remind Me", remind);
    // The mark of the Space the tabs are in, as the panel has it, else the Space's icon.
    const std::u16string lead = space.id == facts_.space ? u"✓" : space.icon;
    AddSubmenu(this, lead.empty() ? space.name : lead + u"  " + space.name, menu);
  }
  AddSeparator(ui::NORMAL_SEPARATOR);
  {
    // One Create a Space panel at a time: with one open, the tabs would not follow this one.
    Action action;
    action.kind = ActionKind::kNewSpace;
    action.enabled = !IsCreateSpacePanelOpen(browser);
    const bool enabled = action.enabled;
    if (const int command = Add(std::move(action)); command >= 0)
      AddItem(command, enabled ? u"+  New Space…" : u"+  New Space… (already open)");
  }
  {
    // A folder found by typing: the panel.
    Action action;
    action.kind = ActionKind::kFindFolder;
    if (const int command = Add(std::move(action)); command >= 0) AddItem(command, u"Find Folder…");
  }
  return true;
}

// What one Space offers: the top level, Today, the last folders used, then its folders. With a reminder
// (`remind` an index of the times) the tabs are pinned wherever they go, so Today is not offered.
void MoveToMenu::AddPlaces(ui::SimpleMenuModel* menu, const MoveSpace& space, int remind) {
  auto* browser = browser_.get();
  if (!browser) return;
  const auto folders = ReadMoveFolders(browser, space.id);
  const std::string current = MoveCurrentFolder(facts_, space.id);
  const bool top_ok = MovePinTopEnabled(facts_, space.id, remind >= 0);
  AddPlace(menu, top_ok ? u"Pin at Top Level" : u"Pin at Top Level (current)", space.id, std::string(), true, remind, top_ok);
  if (MoveKeepTodayShown(facts_, space.id, remind >= 0))
    AddPlace(menu, u"Keep in Today", space.id, std::string(), false, remind, true);
  std::set<std::string> live;
  for (const auto& folder : folders) live.insert(folder.id);
  std::vector<std::string> recent;
  for (const auto& value : browser->GetProfile()->GetPrefs()->GetList(kMoveRecentPref))
    if (value.is_string()) recent.push_back(value.GetString());
  const auto shown = MoveRecentFor(recent, live, current);
  menu->AddSeparator(ui::NORMAL_SEPARATOR);
  if (!shown.empty()) {
    menu->AddTitle(u"Recent");
    for (const auto& id : shown) {
      auto segments = MoveSegments(folders, id);
      const std::u16string name = segments.empty() ? u"" : segments.back();
      if (!segments.empty()) segments.pop_back();
      const std::u16string path = MovePathText(segments);
      AddPlace(menu, u"📁 " + name + (path.empty() ? u"" : u"  —  " + path), space.id, id, true, remind, true);
    }
    menu->AddSeparator(ui::NORMAL_SEPARATOR);
  }
  if (folders.empty()) {
    menu->AddTitle(u"No folders in this Space");
  } else {
    menu->AddTitle(u"Folders");
    AddFolders(menu, space, folders, remind);
  }
}

// The Space's folders as nested submenus: a folder with folders in it is a submenu whose first item is the
// folder itself ("This Folder"), then the folders in it.
void MoveToMenu::AddFolders(ui::SimpleMenuModel* menu, const MoveSpace& space, const std::vector<MoveFolder>& folders,
                            int remind) {
  std::set<std::string> all;
  for (const auto& folder : folders) all.insert(folder.id);
  // The rows come in tree order, each with its depth: the submenus open as the depth goes down and close as it comes up.
  std::vector<ui::SimpleMenuModel*> chain{menu};
  for (const MoveRow& row : MoveTreeRows(folders, all, MoveCurrentFolder(facts_, space.id))) {
    chain.resize(std::min(chain.size(), row.depth + 1));
    if (chain.size() != row.depth + 1) continue;
    const std::u16string label = u"📁 " + row.name + (row.current ? u"  (current)" : u"");
    if (!row.has_children) {
      AddPlace(chain.back(), label, space.id, row.id, true, remind, !row.current);
      continue;
    }
    auto* submenu = NewMenu();
    AddPlace(submenu, row.current ? u"This Folder (current)" : u"This Folder", space.id, row.id, true, remind, !row.current);
    submenu->AddSeparator(ui::NORMAL_SEPARATOR);
    const size_t before = actions_.size();
    AddSubmenu(chain.back(), label, submenu);
    // Out of room: nothing was added, so the rows inside are not either.
    if (actions_.size() == before) continue;
    chain.push_back(submenu);
  }
}

void MoveToMenu::ExecuteCommand(int command, int) {
  const size_t index = static_cast<size_t>(command - kFirstCommand);
  if (command < kFirstCommand || index >= actions_.size() || !actions_[index].enabled) return;
  const Action action = actions_[index];
  auto browser = browser_;
  auto tabs = tabs_;
  switch (action.kind) {
    case ActionKind::kSubmenu:
      return;
    case ActionKind::kPlace:
      // After the menu has closed: the move changes the rows the menu was opened on.
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(
                         [](base::WeakPtr<BrowserWindowInterface> browser, std::vector<base::WeakPtr<tabs::TabInterface>> tabs,
                            MoveTarget target) {
                           // A tab that closed meanwhile cancels the move: it is all or nothing.
                           const auto live = LiveTabs(tabs);
                           if (browser && !live.empty()) MoveTabsTo(live, target);
                         },
                         std::move(browser), std::move(tabs), MoveTargetFor(action.space, action.folder, action.pin, action.remind)));
      return;
    case ActionKind::kNewSpace:
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(&StartNewSpaceFor, std::move(browser), std::move(tabs)));
      return;
    case ActionKind::kFindFolder:
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(
                         [](std::vector<base::WeakPtr<tabs::TabInterface>> tabs) {
                           const auto live = LiveTabs(tabs);
                           if (!live.empty()) ShowMoveToPanel(live);
                         },
                         std::move(tabs)));
      return;
  }
}

}  // namespace

std::unique_ptr<ui::SimpleMenuModel> MakeMoveToMenu(const std::vector<tabs::TabInterface*>& tabs) {
  if (tabs.empty() || !CanMoveTabsTo(tabs)) return nullptr;
  std::vector<base::WeakPtr<tabs::TabInterface>> weak;
  for (auto* tab : tabs) weak.push_back(tab->GetWeakPtr());
  auto menu = std::make_unique<MoveToMenu>(tabs.front()->GetBrowserWindowInterface(), std::move(weak));
  if (!menu->Build()) return nullptr;
  return menu;
}

void ShowMoveToPanel(const std::vector<tabs::TabInterface*>& tabs) {
  if (!CanMoveTabsTo(tabs)) return;
  OpenPanel().reset();
  std::vector<base::WeakPtr<tabs::TabInterface>> weak;
  for (auto* tab : tabs) weak.push_back(tab->GetWeakPtr());
  auto panel = std::make_unique<MoveToPanel>(tabs.front()->GetBrowserWindowInterface(), std::move(weak),
                                             display::Screen::Get()->GetCursorScreenPoint());
  if (!panel->Show()) return;
  OpenPanel() = std::move(panel);
}

}  // namespace crescent
