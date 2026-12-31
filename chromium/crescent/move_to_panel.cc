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
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/i18n/time_formatting.h"
#include "base/time/time.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "crescent/subtle_scroll.h"
#include "crescent/folder_registry.h"
#include "crescent/library_profile_observer.h"
#include "crescent/profile_delete.h"
#include "crescent/profile_handoff.h"
#include "crescent/space_menu.h"
#include "crescent/space_row.h"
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

// Wide enough for "Epsilon Space  —  Epsilon" (a Space of another Profile names its Profile).
constexpr int kSpacesWidth = 240;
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

// A Space of the list: its Profile (by the directory it lives in) and its id, which only mean something together.
struct MoveSpace {
  base::FilePath path;
  std::string profile, id;
  std::u16string name, icon, profile_name;
  bool own = false;       // of the window's own Profile
  bool pickable = true;   // a Space of another Profile needs a window of it (MoveSpacePickable)
  std::u16string Title() const { return MoveSpaceTitle(name, profile_name, !own); }
};

Profile* LoadedProfileAt(const base::FilePath& path) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  return manager ? manager->GetProfileByPath(path) : nullptr;
}

// A window of the Profile that can take the moved pages (the one used last), not a hidden-or-not distinction: a Profile's hand-off window is as good.
BrowserWindowInterface* WindowOfProfile(Profile* profile) {
  BrowserWindowInterface* found = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* candidate) {
    if (candidate->GetProfile() != profile || candidate->GetType() != BrowserWindowInterface::TYPE_NORMAL || candidate->IsDeleteScheduled() ||
        !CanUseSpaces(candidate))
      return true;
    found = candidate;
    return false;
  });
  return found;
}

// The Spaces a tab can move to: every real Space of every Profile that is loaded, in the sidebar footer's order. A Space of another Profile is
// listed with its Profile's name. Profiles that are not loaded are left out: their Spaces are not known without loading them.
std::vector<MoveSpace> ReadMoveSpaces(BrowserWindowInterface* browser) {
  Profile* own = browser->GetProfile();
  const std::string own_name = SpaceRowProfileName(own->GetPath());
  const auto read = [](Profile* profile, const std::string& id) -> const base::DictValue* {
    if (const auto* list = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).FindList("spaces"))
      for (const auto& value : *list) {
        const std::string* found = value.is_dict() ? value.GetDict().FindString("id") : nullptr;
        if (found && *found == id) return &value.GetDict();
      }
    return nullptr;
  };
  std::vector<std::string> own_spaces;
  if (const auto* list = own->GetPrefs()->GetDict(kWorkspaceRegistryPref).FindList("spaces"))
    for (const auto& value : *list)
      if (const std::string* id = value.is_dict() ? value.GetDict().FindString("id") : nullptr) own_spaces.push_back(*id);
  std::map<std::string, base::FilePath> paths{{own_name, own->GetPath()}};
  std::vector<MoveRowEntry> row;
  for (const SpaceRowEntry& entry : CurrentSpaceRow()) {
    paths.emplace(SpaceRowProfileName(entry.profile), entry.profile);
    row.push_back({SpaceRowProfileName(entry.profile), entry.space});
  }
  std::vector<MoveSpace> spaces;
  for (const MoveRowEntry& entry : MoveListedSpaces(row, own_name, own_spaces)) {
    const bool is_own = entry.profile == own_name;
    Profile* profile = is_own ? own : LoadedProfileAt(paths.at(entry.profile));
    // Another Profile's Spaces and folders are checked as the window's own are (CanUseFolders): a damaged preference leaves that Profile's Spaces out, and is never read.
    if (profile && !is_own && !(HasWritableWorkspaceRegistry(profile->GetPrefs()) && HasWritableSidebarFolders(profile->GetPrefs()))) continue;
    const base::DictValue* record = profile ? read(profile, entry.space) : nullptr;
    const std::string* record_name = record ? record->FindString("name") : nullptr;
    if (!record || !record_name) continue;
    // (a Space still being made is no place to move to)
    if (!MoveSpaceListed(IsDraftSpaceRecord(*record), is_own, true,
                         profile->IsRegularProfile() && !profile->IsGuestSession() && !profile->IsOffTheRecord()))
      continue;
    MoveSpace space;
    space.path = profile->GetPath();
    space.profile = entry.profile;
    space.id = entry.space;
    space.name = base::UTF8ToUTF16(*record_name);
    space.icon = SpaceIcon(*record);
    space.profile_name = is_own ? std::u16string() : LocalProfileDisplayName(profile);
    space.own = is_own;
    space.pickable = MoveSpacePickable(is_own, is_own || WindowOfProfile(profile));
    spaces.push_back(std::move(space));
  }
  return spaces;
}

std::vector<MoveFolder> ReadMoveFolders(const MoveSpace& space) {
  std::vector<MoveFolder> out;
  Profile* profile = LoadedProfileAt(space.path);
  if (!profile || !HasWritableSidebarFolders(profile->GetPrefs())) return out;
  const auto& data = profile->GetPrefs()->GetDict(kSidebarFoldersPref);
  if (const auto* list = data.FindList("folders"))
    for (const auto& value : *list) {
      const base::DictValue* record = value.is_dict() ? &value.GetDict() : nullptr;
      if (!record) continue;
      const std::string* space_id = record->FindString("space_id");
      const std::string* id = record->FindString("id");
      const std::string* parent = record->FindString("parent_id");
      const std::string* name = record->FindString("name");
      if (space_id && id && parent && name && *space_id == space.id) out.push_back({*id, *parent, base::UTF8ToUTF16(*name)});
    }
  return out;
}

// The last folders used in the Space's Profile.
std::vector<std::string> ReadMoveRecent(const MoveSpace& space) {
  std::vector<std::string> recent;
  if (Profile* profile = LoadedProfileAt(space.path))
    for (const auto& value : profile->GetPrefs()->GetList(kMoveRecentPref))
      if (value.is_string()) recent.push_back(value.GetString());
  return recent;
}

// Where the tabs are now (crescent/move_to_policy.h MoveFacts).
MoveFacts ReadMoveFacts(BrowserWindowInterface* browser, const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs) {
  MoveFacts facts;
  facts.profile = SpaceRowProfileName(browser->GetProfile()->GetPath());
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
  // (the tabs may be in a window behind the one with the menu: a card of the Spaces page)
  if (!browser->GetWindow()->IsActive()) browser->GetWindow()->Activate();
  ShowCreateSpacePanel(browser.get(), base::BindOnce(
      [](std::vector<base::WeakPtr<tabs::TabInterface>> tabs, const std::string& space) {
        const auto live = LiveTabs(tabs);
        if (!live.empty()) MoveTabsToCreatedSpace(live, space);
      }, std::move(tabs)));
}

// The page of a move that goes to another Profile's window, once the move has really finished: that window goes to the Space and shows the moved page,
// as a move within a Profile does (MoveTabsTo). Not when the pages were put to sleep (a reminder): the window stays where it is.
struct AcrossMove {
  base::WeakPtr<BrowserWindowInterface> from, to;
  base::FilePath profile;
  std::string from_space;  // the Space the pages were in
  MoveTarget target;
  std::vector<MovedPage> pages;         // and how each was in its window
};

void AfterMoveAcross(AcrossMove move, bool moved, std::vector<std::string> made_identities) {
  Profile* profile = LoadedProfileAt(move.profile);
  if (!moved || !profile) return;  // taken back: the window stays where it is, and the person has been told
  if (!move.target.folder.empty()) {
    // The last folders used are the target Profile's own.
    std::vector<std::string> recent;
    auto* prefs = profile->GetPrefs();
    for (const auto& value : prefs->GetList(kMoveRecentPref))
      if (value.is_string()) recent.push_back(value.GetString());
    PushMoveRecent(recent, move.target.folder);
    base::ListValue list;
    for (const auto& id : recent) list.Append(id);
    prefs->SetList(kMoveRecentPref, std::move(list));
  }
  if (!MoveWindowFollows(true, move.target.snooze_until_ms != 0)) return;
  // Only if the person is still where the pages were: the window shows that Space and is the window in use. Otherwise every window is left alone.
  BrowserWindowInterface* from = move.from.get();
  BrowserWindowInterface* to = move.to.get();
  if (!from || !from->GetWindow() || !from->GetWindow()->IsActive() || ActiveSpace(from) != move.from_space) return;
  if (!to || !to->GetWindow() || !SwitchSpace(to, move.target.space)) return;
  if (const std::optional<size_t> shown = MovePageToShow(move.pages); shown && *shown < made_identities.size()) {
    auto* model = to->GetTabStripModel();
    for (auto* tab : *model) {
      if (tab->IsPinned() != move.target.pin || TabArchiveIdentity(tab->GetContents()) != made_identities[*shown]) continue;
      LoadStashed(tab->GetContents());
      model->ActivateTabAt(model->GetIndexOfTab(tab));
      break;
    }
  }
  HandOffToWindow(from, to);
}

// Moves the tabs to a Space of another Profile (the pages are made there, and leave here only when they have arrived: MoveTabsToOtherProfile).
void MoveTabsAcross(BrowserWindowInterface* from, const std::vector<tabs::TabInterface*>& live, const base::FilePath& profile_path, const MoveTarget& target) {
  if (!CanMoveTabsTo(live) || (!target.pin && std::ranges::any_of(live, [](auto* tab) { return tab->IsPinned(); })) ||
      (target.snooze_until_ms != 0 && (!target.pin || SnoozeStateAt(target.snooze_until_ms, NowMs()) != SnoozeState::kAsleep)))
    return;
  const auto note = [from](const std::u16string& text) {
    if (from->GetWindow()) ShowProfileNote(DialogWindowFor(from), u"Nothing was moved", text);
  };
  Profile* profile = LoadedProfileAt(profile_path);
  BrowserWindowInterface* to = profile ? WindowOfProfile(profile) : nullptr;
  if (!to) return note(u"That Profile has no window open. Open one first.");
  // In the strip's order, as the same Profile's move keeps them.
  auto* model = from->GetTabStripModel();
  std::vector<tabs::TabInterface*> ordered = live;
  std::ranges::sort(ordered, {}, [model](auto* tab) { return model->GetIndexOfTab(tab); });
  AcrossMove move;
  move.from = from->GetWeakPtr();
  move.to = to->GetWeakPtr();
  move.profile = profile_path;
  move.from_space = SpaceForTab(from, live.front());
  move.target = target;
  std::vector<base::WeakPtr<tabs::TabInterface>> weak;
  for (auto* tab : ordered) {
    weak.push_back(tab->GetWeakPtr());
    move.pages.push_back({tab == model->GetActiveTab(), IsTabAsleep(tab)});
  }
  const std::u16string refused = MoveTabsToOtherProfile(from, weak, to, target.space, target.folder, target.pin, target.snooze_until_ms,
                                                        base::BindOnce(&AfterMoveAcross, std::move(move)));
  if (!refused.empty()) note(refused);
}

// A choice of the menu or the panel: within the tabs' own Profile the ordinary move, else the move across.
void ApplyMove(base::WeakPtr<BrowserWindowInterface> browser, const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs, const base::FilePath& profile,
               const MoveTarget& target) {
  // A tab that closed meanwhile cancels the move: it is all or nothing.
  const auto live = LiveTabs(tabs);
  if (!browser || live.empty()) return;
  if (profile == browser->GetProfile()->GetPath()) MoveTabsTo(live, target);
  else MoveTabsAcross(browser.get(), live, profile, target);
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
  void BuildSpaces();
  void BuildPane();
  void AddLabel(const std::u16string& text);
  void AddChoice(PanelRow::Spec spec, Choice choice);
  void SetSpace(size_t index);
  const MoveSpace& Current() const { return spaces_[space_]; }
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
  size_t space_ = 0;  // The Space shown on the right (an index of spaces_).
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
  space_ = 0;
  for (size_t i = 0; i < spaces_.size(); ++i)
    if (spaces_[i].own && spaces_[i].id == facts_.space) space_ = i;
}

bool MoveToPanel::Show() {
  auto* browser = browser_.get();
  auto* view = browser ? BrowserView::GetBrowserViewForBrowser(DialogBrowserFor(browser)) : nullptr;
  if (!view || !view->GetWidget() || tabs_.empty()) return false;
  ReadWorld();
  if (spaces_.empty()) return false;
  open_ = MoveAncestors(ReadMoveFolders(Current()), MoveCurrentFolder(facts_, Current().profile, Current().id));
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
  for (size_t i = 0; i < spaces_.size(); ++i) {
    const Space& space = spaces_[i];
    const std::u16string lead = MoveHere(facts_, space.profile, space.id) ? u"✓" : space.icon;
    auto* row = spaces_view_->AddChildView(std::make_unique<PanelRow>(
        PanelRow::Spec{lead, space.Title(), space.pickable ? u"›" : kMoveNoWindowNote, 0, space.pickable},
        base::BindRepeating(&MoveToPanel::SetSpace, weak_.GetWeakPtr(), i),
        base::BindRepeating(&MoveToPanel::SetSpace, weak_.GetWeakPtr(), i)));
    row->SetHighlighted(i == space_);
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
  const auto folders = ReadMoveFolders(Current());
  const std::string current_folder = MoveCurrentFolder(facts_, Current().profile, Current().id);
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
      choice.enabled = MovePinTopEnabled(facts_, Current().profile, Current().id, snooze_ >= 0);
#if BUILDFLAG(IS_MAC)
      const std::u16string key = u"⏎";
#else
      const std::u16string key = u"Enter";
#endif
      const std::u16string note = snooze_ >= 0 ? u"⏰ " + crescent::SnoozeChipName(static_cast<size_t>(snooze_)) + u" · " + key : key;
      AddChoice({u"📌", u"Pin at top level", choice.enabled || snooze_ >= 0 ? note : u"current", 0, true}, std::move(choice));
    }
    if (MoveKeepTodayShown(facts_, Current().profile, Current().id, snooze_ >= 0)) {
      Choice choice;
      choice.kind = Kind::kToday;
      AddChoice({u"", u"Keep in Today", u"", 0, true}, std::move(choice));
    }
    std::set<std::string> live;
    for (const auto& folder : folders) live.insert(folder.id);
    const auto shown = MoveRecentFor(ReadMoveRecent(Current()), live, current_folder);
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

void MoveToPanel::SetSpace(size_t index) {
  // A Space of a Profile with no window open shows nothing to pick from.
  if (index == space_ || index >= spaces_.size() || !spaces_[index].pickable) return;
  space_ = index;
  open_ = MoveAncestors(ReadMoveFolders(Current()), MoveCurrentFolder(facts_, Current().profile, Current().id));
  field_->SetText(std::u16string());
  for (size_t i = 0; i < spaces_.size() && i < space_rows_.size(); ++i)
    space_rows_[i]->SetHighlighted(i == space_);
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
  ApplyMove(browser_, tabs_, Current().path,
            MoveTargetFor(Current().id, choice.kind == Kind::kFolder ? choice.folder : std::string(), choice.kind != Kind::kToday, snooze_));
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
        // (the Spaces that cannot be picked are passed over)
        const int count = static_cast<int>(spaces_.size());
        for (int step = 1; step < count; ++step) {
          const size_t next = static_cast<size_t>((static_cast<int>(space_) + direction * step % count + count) % count);
          if (!spaces_[next].pickable) continue;
          SetSpace(next);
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
  // What a Space's fixed rows can need: Pin at Top Level five times, Keep in Today, Remind Me and its four times, up to three Recent folders in each of five lists, and a few spare.
  static constexpr size_t kFixedIdsPerSpace = 32;
  enum class ActionKind { kSubmenu, kPlace, kNewSpace, kFindFolder };
  struct Action {
    ActionKind kind = ActionKind::kPlace;
    base::FilePath profile;  // the Space's Profile: an id means something only together with it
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
    if (actions_.size() >= ceiling_) return -1;
    actions_.push_back(std::move(action));
    return kFirstCommand + static_cast<int>(actions_.size()) - 1;
  }
  void AddPlace(ui::SimpleMenuModel* menu, const std::u16string& label, const MoveSpace& space,
                const std::string& folder, bool pin, int remind, bool enabled) {
    Action action;
    action.profile = space.path;
    action.space = space.id;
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
  void AddPlaces(ui::SimpleMenuModel* menu, const MoveSpace& space, int remind, size_t folder_ids);
  void AddFolders(ui::SimpleMenuModel* menu, const MoveSpace& space, const std::vector<MoveFolder>& folders, int remind);
  std::u16string RemindLabel(const crescent::SnoozePreset& preset) const;
  // The Space's row: the mark of the Space the tabs are in, as the panel has it, else the Space's icon, then its name (and its Profile's, when another).
  std::u16string MoveSpaceLabel(const MoveSpace& space) const {
    const std::u16string lead = MoveHere(facts_, space.profile, space.id) ? u"✓" : space.icon;
    return lead.empty() ? space.Title() : lead + u"  " + space.Title();
  }

  base::WeakPtr<BrowserWindowInterface> browser_;
  std::vector<base::WeakPtr<tabs::TabInterface>> tabs_;
  MoveFacts facts_;
  std::vector<Action> actions_;
  size_t ceiling_ = kMaxActions;  // the ids a Space's contents may use now (Build)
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
  // Every Space's row and the two fixed items keep their ids; the rest is shared, so that a Profile with thousands of folders cannot use up the others' (move_to_policy.h).
  const size_t own_count = static_cast<size_t>(std::ranges::count_if(spaces, [](const MoveSpace& space) { return space.own; }));
  const MoveIdBudget budget = MoveSpaceIdBudget(kMaxActions, own_count, spaces.size() - own_count);
  size_t rows_after = spaces.size();
  for (const MoveSpace& space : spaces) {
    --rows_after;
    ceiling_ = std::min(actions_.size() + (space.own ? budget.per_own : budget.per_other), kMaxActions - 2 - rows_after - 1);
    // The Space's fixed rows (Pin at Top Level in the menu and in each reminder time, Keep in Today, the last folders used, Remind Me and its four times) come first;
    // what is left is shared by the five lists of folders (the menu's and each reminder time's).
    const size_t room = ceiling_ > actions_.size() ? ceiling_ - actions_.size() : 0;
    const size_t folder_ids = room > kFixedIdsPerSpace ? (room - kFixedIdsPerSpace) / 5 : 0;
    if (!space.pickable) {
      ceiling_ = kMaxActions;
      // A Profile with no window open: shown, not to be chosen (the pages are made in one of its windows).
      AddPlace(this, MoveSpaceLabel(space) + u"  (" + kMoveNoWindowNote + u")", space, std::string(), true, -1, /*enabled=*/false);
      continue;
    }
    auto* menu = NewMenu();
    AddPlaces(menu, space, -1, folder_ids);
    // Remind me: a time first, then the place; the tabs are pinned there and sleep until then.
    auto* remind = NewMenu();
    for (size_t i = 0; i < presets.size() && i < 4; ++i) {
      auto* places = NewMenu();
      AddPlaces(places, space, static_cast<int>(i), folder_ids);
      AddSubmenu(remind, RemindLabel(presets[i]), places);
    }
    menu->AddSeparator(ui::NORMAL_SEPARATOR);
    AddSubmenu(menu, u"Remind Me", remind);
    ceiling_ = kMaxActions;
    AddSubmenu(this, MoveSpaceLabel(space), menu);
  }
  ceiling_ = kMaxActions;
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
void MoveToMenu::AddPlaces(ui::SimpleMenuModel* menu, const MoveSpace& space, int remind, size_t folder_ids) {
  auto* browser = browser_.get();
  if (!browser) return;
  const auto folders = ReadMoveFolders(space);
  const std::string current = MoveCurrentFolder(facts_, space.profile, space.id);
  const bool top_ok = MovePinTopEnabled(facts_, space.profile, space.id, remind >= 0);
  AddPlace(menu, top_ok ? u"Pin at Top Level" : u"Pin at Top Level (current)", space, std::string(), true, remind, top_ok);
  if (MoveKeepTodayShown(facts_, space.profile, space.id, remind >= 0))
    AddPlace(menu, u"Keep in Today", space, std::string(), false, remind, true);
  std::set<std::string> live;
  for (const auto& folder : folders) live.insert(folder.id);
  const auto shown = MoveRecentFor(ReadMoveRecent(space), live, current);
  menu->AddSeparator(ui::NORMAL_SEPARATOR);
  if (!shown.empty()) {
    menu->AddTitle(u"Recent");
    for (const auto& id : shown) {
      auto segments = MoveSegments(folders, id);
      const std::u16string name = segments.empty() ? u"" : segments.back();
      if (!segments.empty()) segments.pop_back();
      const std::u16string path = MovePathText(segments);
      AddPlace(menu, u"📁 " + name + (path.empty() ? u"" : u"  —  " + path), space, id, true, remind, true);
    }
    menu->AddSeparator(ui::NORMAL_SEPARATOR);
  }
  if (folders.empty()) {
    menu->AddTitle(u"No folders in this Space");
  } else {
    menu->AddTitle(u"Folders");
    // The folders use only their share of the ids (the Remind Me times after them are attached first in effect: their rows are counted in the fixed part).
    const size_t whole = ceiling_;
    ceiling_ = std::min(ceiling_, actions_.size() + folder_ids);
    AddFolders(menu, space, folders, remind);
    ceiling_ = whole;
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
  for (const MoveRow& row : MoveTreeRows(folders, all, MoveCurrentFolder(facts_, space.profile, space.id))) {
    chain.resize(std::min(chain.size(), row.depth + 1));
    if (chain.size() != row.depth + 1) continue;
    const std::u16string label = u"📁 " + row.name + (row.current ? u"  (current)" : u"");
    if (!row.has_children) {
      AddPlace(chain.back(), label, space, row.id, true, remind, !row.current);
      continue;
    }
    auto* submenu = NewMenu();
    AddPlace(submenu, row.current ? u"This Folder (current)" : u"This Folder", space, row.id, true, remind, !row.current);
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
          FROM_HERE, base::BindOnce(&ApplyMove, std::move(browser), std::move(tabs), action.profile,
                                    MoveTargetFor(action.space, action.folder, action.pin, action.remind)));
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
