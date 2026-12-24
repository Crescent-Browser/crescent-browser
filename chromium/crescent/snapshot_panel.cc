// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/snapshot_panel.h"

#include "build/build_config.h"
#include "crescent/subtle_scroll.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/i18n/case_conversion.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "crescent/snapshot_capture.h"
#include "crescent/snapshot_policy.h"
#include "crescent/space_icon_policy.h"
#include "crescent/tab_appearance.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/gfx/canvas.h"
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
#include "ui/views/widget/widget.h"

namespace crescent {
namespace {

constexpr int kWidth = 300;
constexpr int kRowHeight = 28;
constexpr int kListHeight = 224;

views::Label* MakeLabel(views::View* parent, const std::u16string& text, ui::ColorId color, int size_delta = 0) {
  auto* label = parent->AddChildView(std::make_unique<views::Label>(text));
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  label->SetSubpixelRenderingEnabled(false);
  label->SetAutoColorReadabilityEnabled(false);
  label->SetEnabledColor(color);
  if (size_delta) label->SetFontList(label->font_list().DeriveWithSizeDelta(size_delta));
  return label;
}

// A Space: its icon and name, "Current" for the window's own. Hover highlights it; a click saves there.
class SpaceRow : public views::View {
  METADATA_HEADER(SpaceRow, views::View)

 public:
  SpaceRow(const std::u16string& icon, const std::u16string& name, bool current, base::RepeatingClosure click, base::RepeatingClosure hover)
      : click_(std::move(click)), hover_(std::move(hover)) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(0, 8), 6));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    auto* lead = MakeLabel(this, icon, ui::kColorMenuItemForegroundSecondary);
    lead->SetPreferredSize(gfx::Size(18, kRowHeight));
    lead->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    name_ = MakeLabel(this, name, ui::kColorMenuItemForeground);
    name_->SetElideBehavior(gfx::ELIDE_TAIL);
    layout->SetFlexForView(name_, 1);
    if (current) MakeLabel(this, u"Current", ui::kColorMenuItemForegroundSecondary, -1);
    for (views::View* child : children()) child->SetCanProcessEventsWithinSubtree(false);
    SetPreferredSize(gfx::Size(1, kRowHeight));
    GetViewAccessibility().SetRole(ax::mojom::Role::kMenuItem);
    GetViewAccessibility().SetName(name + (current ? u", current Space" : u""));
  }
  void SetHighlighted(bool on) {
    if (highlighted_ == on) return;
    highlighted_ = on;
    name_->SetEnabledColor(on ? ui::kColorMenuItemForegroundSelected : ui::kColorMenuItemForeground);
    SchedulePaint();
  }
  void OnPaintBackground(gfx::Canvas* canvas) override {
    if (!highlighted_ || !GetColorProvider()) return;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(GetColorProvider()->GetColor(ui::kColorMenuItemBackgroundSelected));
    canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), 6, flags);
  }
  void OnMouseEntered(const ui::MouseEvent&) override { hover_.Run(); }
  bool OnMousePressed(const ui::MouseEvent& event) override { return event.IsOnlyLeftMouseButton(); }
  void OnMouseReleased(const ui::MouseEvent& event) override {
    if (HitTestPoint(event.location())) base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, click_);
  }

 private:
  raw_ptr<views::Label> name_;
  bool highlighted_ = false;
  base::RepeatingClosure click_, hover_;
};
BEGIN_METADATA(SpaceRow)
END_METADATA

// One half of "Save as": Full Page or Reader.
class ModeChip : public views::View {
  METADATA_HEADER(ModeChip, views::View)

 public:
  ModeChip(const std::u16string& text, base::RepeatingClosure click) : click_(std::move(click)) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(4, 12)))
        ->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kCenter);
    label_ = MakeLabel(this, text, ui::kColorMenuItemForeground);
    label_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    label_->SetCanProcessEventsWithinSubtree(false);
    GetViewAccessibility().SetRole(ax::mojom::Role::kRadioButton);
    GetViewAccessibility().SetName(u"Save as " + text);
  }
  void Set(bool selected, bool enabled) {
    selected_ = selected;
    enabled_ = enabled;
    label_->SetEnabledColor(!enabled ? ui::kColorMenuItemForegroundDisabled : selected ? ui::kColorSysOnPrimary : ui::kColorMenuItemForeground);
    GetViewAccessibility().SetCheckedState(selected ? ax::mojom::CheckedState::kTrue : ax::mojom::CheckedState::kFalse);
    if (enabled) GetViewAccessibility().SetIsEnabled(true);
    else GetViewAccessibility().SetIsEnabled(false);
    SchedulePaint();
  }
  void OnPaintBackground(gfx::Canvas* canvas) override {
    if (!GetColorProvider()) return;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(GetColorProvider()->GetColor(selected_ && enabled_ ? ui::kColorSysPrimary : ui::kColorMenuSeparator));
    canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), 12, flags);
  }
  bool OnMousePressed(const ui::MouseEvent& event) override { return enabled_ && event.IsOnlyLeftMouseButton(); }
  void OnMouseReleased(const ui::MouseEvent& event) override {
    if (enabled_ && HitTestPoint(event.location())) base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, click_);
  }

 private:
  raw_ptr<views::Label> label_;
  bool selected_ = false;
  bool enabled_ = true;
  base::RepeatingClosure click_;
};
BEGIN_METADATA(ModeChip)
END_METADATA

class FindField : public views::Textfield {
  METADATA_HEADER(FindField, views::Textfield)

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
BEGIN_METADATA(FindField)
END_METADATA

class PanelBubble : public views::BubbleDialogDelegate {
 public:
  PanelBubble(views::View* anchor, gfx::Point at)
      : views::BubbleDialogDelegate(anchor, views::BubbleBorder::FLOAT, views::BubbleBorder::STANDARD_SHADOW), at_(at) {
    SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
    set_margins(gfx::Insets());
    SetShowCloseButton(false);
    SetShowTitle(false);
    SetTitle(u"Snapshot to");
    SetAccessibleTitle(u"Snapshot to");
    set_adjust_if_offscreen(false);
    set_highlight_button_when_shown(false);
    set_focus_traversable_from_anchor_view(false);
    set_close_on_deactivate(true);
    SetAnchorRect(gfx::Rect(at, gfx::Size(1, 1)));
  }
  gfx::Rect GetBubbleBounds() override {
    gfx::Rect bounds = views::BubbleDialogDelegate::GetBubbleBounds();
    bounds.set_origin(at_);
    bounds.AdjustToFit(display::Screen::Get()->GetDisplayNearestPoint(at_).work_area());
    return bounds;
  }

 private:
  gfx::Point at_;
};

class SnapshotPanel : public views::TextfieldController {
 public:
  SnapshotPanel(BrowserWindowInterface* browser, content::WebContents* contents)
      : browser_(browser->GetWeakPtr()), contents_(contents->GetWeakPtr()) {}
  ~SnapshotPanel() override = default;

  bool Show();
  void Close() {
    closed_ = true;
    pending_.reset();
    if (widget_) widget_->Close();
  }

  // views::TextfieldController:
  void ContentsChanged(views::Textfield*, const std::u16string&) override { BuildList(); }
  bool HandleKeyEvent(views::Textfield* sender, const ui::KeyEvent& event) override;

 private:
  struct Space {
    std::string id;
    std::u16string name, icon;
  };
  void BuildList();
  void SetActive(size_t index);
  void Save(size_t index);
  void SaveTo(const std::string& space);
  void SetMode(bool reader);
  void OnPrecheck(SnapshotPrecheck precheck);
  void UpdateMode();

  base::WeakPtr<BrowserWindowInterface> browser_;
  base::WeakPtr<content::WebContents> contents_;
  std::vector<Space> spaces_;
  std::vector<size_t> shown_;  // indexes into spaces_ that match the box
  std::vector<raw_ptr<SpaceRow>> rows_;
  size_t active_ = 0;
  std::string current_;
  bool reader_ = false;
  bool reader_available_ = false;
  bool pdf_ = false;
  bool picture_ = false;
  bool checked_ = false;
  bool closed_ = false;
  std::optional<std::string> pending_;  // the Space chosen before the instant check answered
  std::unique_ptr<PanelBubble> bubble_;
  std::unique_ptr<views::Widget> widget_;
  raw_ptr<FindField> field_;
  raw_ptr<views::View> list_;
  raw_ptr<ModeChip> page_chip_, reader_chip_;
  raw_ptr<views::Label> hint_;
  base::WeakPtrFactory<SnapshotPanel> weak_{this};
};

std::unique_ptr<SnapshotPanel>& OpenPanel() {
  static base::NoDestructor<std::unique_ptr<SnapshotPanel>> panel;
  return *panel;
}

bool SnapshotPanel::Show() {
  BrowserWindowInterface* browser = browser_.get();
  BrowserView* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (!view || !view->GetWidget() || !contents_) return false;
  PrefService* prefs = browser->GetProfile()->GetPrefs();
  if (const auto* list = prefs->GetDict(kWorkspaceRegistryPref).FindList("spaces")) {
    for (const auto& value : *list) {
      const auto* record = value.GetIfDict();
      const auto* id = record ? record->FindString("id") : nullptr;
      const auto* name = record ? record->FindString("name") : nullptr;
      if (id && name) spaces_.push_back({*id, base::UTF8ToUTF16(*name), SpaceIcon(*record)});
    }
  }
  if (spaces_.empty()) return false;
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(contents_.get());
  current_ = tab ? SpaceForTab(browser, tab) : std::string();
  reader_ = prefs->GetString(kSnapshotModePref) == "reader";

  // At the top of the sidebar, on whichever side it is.
  const gfx::Rect window = view->GetBoundsInScreen();
  const bool right = prefs->GetInteger(kSidebarSidePref) == 1;
  const gfx::Point at(right ? window.right() - kWidth - 28 : window.x() + 12, window.y() + 48);
  bubble_ = std::make_unique<PanelBubble>(view, at);
  auto contents = std::make_unique<views::View>();
  // As tall as it needs: the list grows with the Spaces up to kListHeight, then scrolls.
  contents->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(10, 8), 6))
      ->set_minimum_cross_axis_size(kWidth);
  auto* title = MakeLabel(contents.get(), u"Snapshot to", ui::kColorMenuItemForeground, 1);
  title->SetFontList(title->font_list().DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
  title->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 8)));
  auto field = std::make_unique<FindField>();
  field->SetController(this);
  field->SetPlaceholderText(u"Find a Space…");
  field->GetViewAccessibility().SetName(u"Find a Space");
  field->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(4, 8)));
  field->SetBackgroundColor(SK_ColorTRANSPARENT);
  field_ = contents->AddChildView(std::move(field));
  auto scroll = std::make_unique<views::ScrollView>();
  crescent::UseSubtleScrollBars(scroll.get(), ui::kColorMenuItemForeground);
  scroll->SetDrawOverflowIndicator(false);
  scroll->SetBackgroundColor(std::nullopt);
  scroll->ClipHeightTo(kRowHeight, kListHeight);
  auto list = std::make_unique<views::View>();
  list->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical));
  list->GetViewAccessibility().SetRole(ax::mojom::Role::kMenu);
  list->GetViewAccessibility().SetName(u"Spaces");
  list_ = list.get();
  scroll->SetContents(std::move(list));
  contents->AddChildView(std::move(scroll));
  auto* save_as = MakeLabel(contents.get(), u"Save as", ui::kColorMenuItemForegroundSecondary, -1);
  save_as->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 8)));
  auto* chips = contents->AddChildView(std::make_unique<views::View>());
  chips->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(0, 8), 6));
  chips->GetViewAccessibility().SetRole(ax::mojom::Role::kRadioGroup);
  chips->GetViewAccessibility().SetName(u"Save as");
  page_chip_ = chips->AddChildView(std::make_unique<ModeChip>(u"Full Page", base::BindRepeating(&SnapshotPanel::SetMode, weak_.GetWeakPtr(), false)));
  reader_chip_ = chips->AddChildView(std::make_unique<ModeChip>(u"Reader", base::BindRepeating(&SnapshotPanel::SetMode, weak_.GetWeakPtr(), true)));
  hint_ = MakeLabel(contents.get(), u"", ui::kColorMenuItemForegroundSecondary, -1);
  hint_->SetMultiLine(true);
  hint_->SetMaximumWidth(kWidth - 32);
  hint_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 8)));
#if BUILDFLAG(IS_WIN)
  constexpr char16_t kKeys[] = u"Enter saves · Tab switches Save as · Esc cancels";
#else
  constexpr char16_t kKeys[] = u"Return saves · Tab switches Save as · Esc cancels";
#endif
  auto* keys = MakeLabel(contents.get(), kKeys, ui::kColorMenuItemForegroundSecondary, -2);
  keys->SetMultiLine(true);
  keys->SetMaximumWidth(kWidth - 32);
  keys->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 8)));
  BuildList();
  UpdateMode();
  bubble_->SetContentsView(std::move(contents));
  bubble_->SetInitiallyFocusedView(field_);
  widget_ = views::BubbleDialogDelegate::CreateBubble(
      bubble_.get(), base::BindOnce(
                         [](base::WeakPtr<SnapshotPanel> panel, views::Widget::ClosedReason) {
                           if (!panel) return;
                           base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
                               FROM_HERE, base::BindOnce(
                                              [](base::WeakPtr<SnapshotPanel> panel) {
                                                if (panel && OpenPanel().get() == panel.get()) OpenPanel().reset();
                                              },
                                              panel));
                         },
                         weak_.GetWeakPtr()));
  if (!widget_) return false;
  widget_->Show();
  field_->RequestFocus();
  // Whether the page can be taken at all, and whether Reader has an article: the extractor's instant check.
  PrecheckSnapshot(contents_.get(), base::BindOnce(&SnapshotPanel::OnPrecheck, weak_.GetWeakPtr()));
  return true;
}

void SnapshotPanel::BuildList() {
  list_->RemoveAllChildViews();
  rows_.clear();
  shown_.clear();
  const std::u16string find = base::i18n::ToLower(field_ ? field_->GetText() : std::u16string());
  for (size_t i = 0; i < spaces_.size(); ++i) {
    if (!find.empty() && base::i18n::ToLower(spaces_[i].name).find(find) == std::u16string::npos) continue;
    shown_.push_back(i);
  }
  size_t select = 0;
  for (size_t k = 0; k < shown_.size(); ++k) {
    const Space& space = spaces_[shown_[k]];
    if (find.empty() && space.id == current_) select = k;
    rows_.push_back(list_->AddChildView(std::make_unique<SpaceRow>(
        space.icon, space.name, space.id == current_, base::BindRepeating(&SnapshotPanel::Save, weak_.GetWeakPtr(), k),
        base::BindRepeating(&SnapshotPanel::SetActive, weak_.GetWeakPtr(), k))));
  }
  if (shown_.empty()) MakeLabel(list_, u"No Space with that name", ui::kColorMenuItemForegroundSecondary)->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(6, 12)));
  active_ = select;
  SetActive(select);
  list_->InvalidateLayout();
  if (list_->parent()) list_->parent()->InvalidateLayout();
}

void SnapshotPanel::SetActive(size_t index) {
  if (index >= rows_.size()) return;
  active_ = index;
  for (size_t k = 0; k < rows_.size(); ++k) rows_[k]->SetHighlighted(k == index);
  rows_[index]->ScrollViewToVisible();
}

void SnapshotPanel::Save(size_t index) {
  if (closed_ || index >= shown_.size()) return;
  SaveTo(spaces_[shown_[index]].id);
}

void SnapshotPanel::SaveTo(const std::string& space) {
  if (closed_) return;
  if (!checked_) {
    pending_ = space;  // Cmd+Shift+D, Return: saved as soon as the instant check answers (a few milliseconds)
    return;
  }
  BrowserWindowInterface* browser = browser_.get();
  content::WebContents* contents = contents_.get();
  const std::string mode = reader_ && reader_available_ ? "reader" : "page";
  Close();
  if (browser && contents) TakeSnapshot(browser, contents, space, mode);
}

void SnapshotPanel::SetMode(bool reader) {
  // Before the instant check answers, the choice is kept; Reader then falls back to Full Page only if the page has no article.
  if (reader && checked_ && !reader_available_) return;
  reader_ = reader;
  UpdateMode();
}

void SnapshotPanel::UpdateMode() {
  // Until the instant check answers, both choices are open and the one chosen shows.
  const bool reader = reader_ && (reader_available_ || !checked_);
  page_chip_->Set(!reader, true);
  reader_chip_->Set(reader, reader_available_ || !checked_);
  if (!checked_) hint_->SetText(u"Reading the page…");
  else if (pdf_) hint_->SetText(u"The PDF's text, with pictures of its first page and of pages with figures or tables. A scan is kept as pictures of its pages.");
  else if (picture_) hint_->SetText(u"The picture as it is shown, with its file name.");
  else if (reader) hint_->SetText(u"Just the article's text and pictures.");
  else if (!reader_available_) hint_->SetText(u"Everything on the page; video and widgets become pictures. Reader: no article found on this page.");
  else hint_->SetText(u"Everything on the page; video and widgets become pictures.");
  // The hint's length changes: the panel follows it.
  if (widget_ && bubble_) bubble_->SizeToContents();
}

void SnapshotPanel::OnPrecheck(SnapshotPrecheck precheck) {
  if (closed_) return;
  if (!precheck.ok) {
    BrowserWindowInterface* browser = browser_.get();
    const std::u16string reason = precheck.reason;
    Close();
    ShowSnapshotNotice(browser, reason);
    return;
  }
  checked_ = true;
  reader_available_ = precheck.reader;
  pdf_ = precheck.pdf;
  picture_ = precheck.picture;
  UpdateMode();
  if (pending_) {
    const std::string space = *pending_;
    pending_.reset();
    SaveTo(space);
  }
}

bool SnapshotPanel::HandleKeyEvent(views::Textfield* sender, const ui::KeyEvent& event) {
  if (event.type() != ui::EventType::kKeyPressed) return false;
  switch (event.key_code()) {
    case ui::VKEY_ESCAPE:
      if (!sender->GetText().empty()) {
        sender->SetText(std::u16string());
        BuildList();
      } else {
        Close();
      }
      return true;
    case ui::VKEY_RETURN:
      Save(active_);
      return true;
    case ui::VKEY_TAB:
      SetMode(!reader_);
      return true;
    case ui::VKEY_DOWN:
      if (!rows_.empty()) SetActive((active_ + 1) % rows_.size());
      return true;
    case ui::VKEY_UP:
      if (!rows_.empty()) SetActive((active_ + rows_.size() - 1) % rows_.size());
      return true;
    default:
      return false;
  }
}

}  // namespace

void ShowSnapshotPanel(BrowserWindowInterface* browser, content::WebContents* contents) {
  if (!browser || !contents) return;
  OpenPanel().reset();
  auto panel = std::make_unique<SnapshotPanel>(browser, contents);
  if (!panel->Show()) return;
  OpenPanel() = std::move(panel);
}

}  // namespace crescent
