// Copyright 2026 Crescent Authors. MIT License.
// "Move to": a panel opened from the tab menu. The Spaces are on the left;
// hovering one shows its folders on the right, with a box that filters them
// as you type, the last folders used, and a first choice that pins the tab at
// the top level of the Space. Rules: crescent/move_to_policy.h; the move
// itself: MoveTabsTo (folder_views.cc).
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
  };
  PanelRow(Spec spec, base::RepeatingClosure click, base::RepeatingClosure hover,
           base::RepeatingClosure lead_click = base::RepeatingClosure())
      : enabled_(spec.enabled), click_(std::move(click)), hover_(std::move(hover)),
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
  void OnMouseEntered(const ui::MouseEvent&) override { if (hover_) hover_.Run(); }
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
  struct Space { std::string id; std::u16string name, icon; };
  void ReadWorld();
  std::vector<MoveFolder> FoldersOf(const std::string& space) const;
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
  std::string space_, current_space_, current_folder_;  // current_folder_: valid when uniform_ && any_pinned_.
  bool uniform_ = true, any_pinned_ = false, all_pinned_ = false;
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
  auto* prefs = browser->GetProfile()->GetPrefs();
  spaces_.clear();
  if (const auto* list = prefs->GetDict(kWorkspaceRegistryPref).FindList("spaces"))
    for (const auto& value : *list) {
      const auto& record = value.GetDict();
      if (!SpaceListedInRow(record.FindBool(kSpaceDraftKey).value_or(false))) continue;  // a Space still being made is no place to move to
      spaces_.push_back({*record.FindString("id"), base::UTF8ToUTF16(*record.FindString("name")), SpaceIcon(record)});
    }
  bool first = true;
  std::optional<std::string> folder;
  for (const auto& weak : tabs_) {
    tabs::TabInterface* tab = weak.get();
    if (!tab) continue;
    if (first) current_space_ = SpaceForTab(browser, tab);
    first = false;
    any_pinned_ |= tab->IsPinned();
    const std::string here = tab->IsPinned() ? TabFolder(tab->GetContents()) : std::string("\u0001today");
    if (!folder) folder = here;
    else if (*folder != here) uniform_ = false;
  }
  all_pinned_ = std::ranges::all_of(tabs_, [](const auto& weak) { return weak && weak->IsPinned(); });
  current_folder_ = uniform_ && all_pinned_ && folder ? *folder : std::string();
  space_ = current_space_;
}

std::vector<MoveFolder> MoveToPanel::FoldersOf(const std::string& space) const {
  std::vector<MoveFolder> out;
  const auto& data = browser_->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref);
  if (const auto* list = data.FindList("folders"))
    for (const auto& value : *list) {
      const auto& record = value.GetDict();
      if (*record.FindString("space_id") == space)
        out.push_back({*record.FindString("id"), *record.FindString("parent_id"),
                       base::UTF8ToUTF16(*record.FindString("name"))});
    }
  return out;
}

bool MoveToPanel::Show() {
  auto* browser = browser_.get();
  auto* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (!view || !view->GetWidget() || tabs_.empty()) return false;
  ReadWorld();
  if (spaces_.empty()) return false;
  open_ = MoveAncestors(FoldersOf(space_), current_folder_);
  bubble_ = std::make_unique<PanelBubble>(view, at_);
  auto contents = std::make_unique<views::View>();
  auto* layout = contents->SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(kPad, kPad), 6));
  layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStart);
  spaces_view_ = contents->AddChildView(std::make_unique<views::View>());
  spaces_view_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical));
  spaces_view_->SetPreferredSize(gfx::Size(kSpacesWidth, kFieldHeight + 4 + kListHeight + 4 + kChipsHeight));
  spaces_view_->GetViewAccessibility().SetRole(ax::mojom::Role::kMenu);
  spaces_view_->GetViewAccessibility().SetName(u"Spaces");
  auto* pane = contents->AddChildView(std::make_unique<views::View>());
  pane->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
                                                           gfx::Insets(), 4));
  pane->SetPreferredSize(gfx::Size(kPaneWidth, kFieldHeight + 4 + kListHeight + 4 + kChipsHeight));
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
  scroll->ClipHeightTo(kListHeight, kListHeight);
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
    const std::u16string lead = space.id == current_space_ ? u"✓" : space.icon;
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
      PanelRow::Spec{u"+", u"New Space…", can_create ? u"" : u"already open", 0, can_create},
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
  const bool here = space_ == current_space_;
  const std::string current_folder = here ? current_folder_ : std::string();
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
      choice.enabled = snooze_ >= 0 || !(here && all_pinned_ && uniform_ && current_folder_.empty());
      const std::u16string note = snooze_ >= 0 ? u"⏰ " + crescent::SnoozeChipName(static_cast<size_t>(snooze_)) + u" · ⏎" : u"⏎";
      AddChoice({u"📌", u"Pin at top level", choice.enabled || snooze_ >= 0 ? note : u"current", 0, true}, std::move(choice));
    }
    if (!any_pinned_ && !here && snooze_ < 0) {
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
  open_ = id == current_space_ ? MoveAncestors(FoldersOf(id), current_folder_) : std::set<std::string>();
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
  std::vector<tabs::TabInterface*> live;
  for (const auto& weak : tabs_)
    if (weak) live.push_back(weak.get());
  // A tab that closed meanwhile cancels the move: it is all or nothing.
  if (live.size() == tabs_.size() && browser_) {
    MoveTarget target;
    target.space = space_;
    target.folder = choice.kind == Kind::kFolder ? choice.folder : std::string();
    target.pin = choice.kind != Kind::kToday;
    if (snooze_ >= 0) target.snooze_until_ms = crescent::SnoozePresets(base::Time::Now())[static_cast<size_t>(snooze_)].until_ms;
    MoveTabsTo(live, target);
  }
  Close();
}

void MoveToPanel::NewSpace() {
  auto weak_browser = browser_;
  auto tabs = tabs_;
  Close();
  if (!weak_browser) return;
  // The Space is made in the sidebar panel; the tabs follow it once it is created.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<BrowserWindowInterface> browser, std::vector<base::WeakPtr<tabs::TabInterface>> tabs) {
                       if (!browser) return;
                       ShowCreateSpacePanel(browser.get(), base::BindOnce(
                           [](std::vector<base::WeakPtr<tabs::TabInterface>> tabs, const std::string& space) {
                             std::vector<tabs::TabInterface*> live;
                             for (const auto& weak : tabs)
                               if (weak) live.push_back(weak.get());
                             if (live.size() == tabs.size()) MoveTabsToCreatedSpace(live, space);
                           }, std::move(tabs)));
                     }, std::move(weak_browser), std::move(tabs)));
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

}  // namespace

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
