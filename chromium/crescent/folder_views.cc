// Copyright 2026 Crescent Authors. MIT License.
#include <functional>
#include "base/trace_event/trace_event.h"
#include "crescent/sidebar_bench.h"
#include "crescent/sidebar_refresh_policy.h"
#include <limits>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include "crescent/boost_views.h"
#include "crescent/sidebar_list_scroll.h"
#include "crescent/subtle_scroll.h"
#include "crescent/split_widths.h"
#include "crescent/url_display.h"
#include "crescent/workspace_commands.h"
#include "crescent/window_pins.h"
#include "crescent/window_pins_policy.h"
#include "crescent/space_menu.h"
#include "crescent/space_title_row_policy.h"
#include "crescent/import_materializer.h"
#include "crescent/collapsed_folder_policy.h"
#include "crescent/hover_intent_policy.h"
#include "ui/display/screen.h"
#include "crescent/page_icon.h"
#include "chrome/browser/favicon/favicon_utils.h"
#include "chrome/browser/ui/tab_ui_helper.h"
#include "chrome/browser/ui/tabs/tab_favicon_theming.h"
#include "ui/views/controls/progress_bar.h"
#include "base/strings/string_number_conversions.h"
#include "crescent/settings_features.h"
#include "crescent/folder_preview_policy.h"
#include "crescent/folder_sort_policy.h"
#include "crescent/split_row_policy.h"
#include "crescent/pin_row_drag.h"
#include "crescent/sidebar_keys.h"
#include "crescent/residency.h"
#include "crescent/snooze_policy.h"
#include "crescent/spaces_snoozed_policy.h"
#include "crescent/spaces_board_policy.h"
#include "crescent/snooze_icon.h"
#include "crescent/all_snoozed_policy.h"
#include "crescent/pinned_divider_policy.h"
#include "ui/views/controls/separator.h"
#include "ui/views/style/platform_style.h"
#include "crescent/snooze_row_indicator.h"
#include "ui/views/controls/button/image_button.h"
#include "base/timer/timer.h"
#include "chrome/browser/sessions/session_restore.h"
#include "base/time/time.h"
#include "ui/gfx/text_utils.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "base/timer/timer.h"
#include "base/callback_list.h"
#include "ui/color/color_id.h"
#include "ui/color/color_variant.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "crescent/workspace_prefs.h"
#include "crescent/sidebar_commands.h"
#include "crescent/settings_shortcuts.h"
#include "chrome/browser/browser_process.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "components/vector_icons/vector_icons.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/class_property.h"
#include "ui/base/models/image_model.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/button/image_button_factory.h"
#include "build/build_config.h"
#include "chrome/browser/ui/browser_commands.h"
#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/prefs/pref_change_registrar.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/ui/layout_constants.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/geometry/skia_conversions.h"
#include "components/tabs/public/tab_interface.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/dialog_model.h"
#include "ui/views/context_menu_controller.h"
#include "ui/views/background.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/base/models/simple_combobox_model.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/border.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include <algorithm>
#include <cmath>
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view_tracker.h"
#include "base/scoped_multi_source_observation.h"
#include "ui/views/view_observer.h"
#include "crescent/sidebar_visible_band.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/view_utils.h"
#include <iterator>
#include "crescent/prism_views.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/paint_recorder.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/views/paint_info.h"
#include "components/tabs/public/tab_alert.h"
#include "chrome/browser/ui/tabs/alert/tab_alert_controller.h"
#include "chrome/browser/ui/tabs/alert/tab_alert_icon.h"
#include "crescent/attention_dot.h"
#include "crescent/themes.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/widget/widget.h"
#include "ui/views/focus/focus_manager.h"
#include "chrome/browser/ui/views/frame/vertical_tab_strip_region_view.h"
#include "chrome/browser/ui/views/tabs/common/pinned_tab_container_view.h"
#include "chrome/browser/ui/views/tabs/common/split_tab_view.h"
#include "chrome/browser/ui/views/tabs/common/tab_collection_animating_layout_manager.h"
#include "chrome/browser/ui/views/tabs/common/tab_view.h"
#include "chrome/browser/ui/views/tabs/common/unpinned_tab_container_view.h"
#include "chrome/browser/ui/views/tabs/hovercard/tab_hover_card_controller.h"
#include "chrome/browser/ui/views/tabs/hovercard/hover_card_update_type.h"
#include "crescent/keyboard_parity.h"
#include "crescent/row_glide.h"
#include "crescent/row_rename.h"
#include "crescent/row_rename_policy.h"
#include "crescent/sidebar_row_drop.h"
#include "crescent/sidebar_row_list.h"
#include "crescent/drop_mark.h"
#include "crescent/favorite_tile.h"
#include "crescent/sidebar_header_policy.h"
#include "crescent/sidebar_row_metrics.h"
#include "crescent/kept_pins.h"
#include "crescent/drag_source_policy.h"
#include "crescent/split_close.h"
#include "crescent/clear_today.h"
#include "crescent/command_bar.h"
#include "chrome/app/chrome_command_ids.h"
#include "crescent/row_card.h"
#include "crescent/shortcut_tooltip.h"
#include "ui/views/animation/ink_drop.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/view_targeter_delegate.h"
#include "ui/views/view_targeter.h"
#include "ui/native_theme/native_theme.h"
#include "chrome/browser/ui/tabs/split_tab_util.h"
#include "base/memory/ptr_util.h"
#include "components/tabs/public/split_tab_data.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/events/event_observer.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/event_monitor.h"

namespace crescent {
struct TabLayoutBatch::Impl {
  TabCollectionAnimatingLayoutManager::ScopedRecalculationBatch batch;
};
TabLayoutBatch::TabLayoutBatch() : impl_(std::make_unique<Impl>()) {}
TabLayoutBatch::~TabLayoutBatch() = default;
namespace internal {
// Whether AppKit is tracking a native menu or a window resize (floating_sidebar_mac.mm; floating_sidebar.cc
// answers false elsewhere). Chromium's own menus, a pin row's among them, are seen this way.
bool IsTrackingEvents();
}  // namespace internal

// The key that adds a row to a selection: ⌘ on macOS, Ctrl elsewhere, as Chromium's own tab rows.
bool IsSelectionModifierDown(const ui::Event& event) {
#if BUILDFLAG(IS_MAC)
  return event.IsCommandDown();
#else
  return event.IsControlDown();
#endif
}

namespace {
// Nonzero while Crescent's own code hands the window to another tab (snoozing a pin, moving tabs): that
// activation is not the person opening a pin, so it never wakes or clears a snooze.
int g_quiet_activations = 0;
struct ScopedQuietActivation {
  ScopedQuietActivation() { ++g_quiet_activations; }
  ~ScopedQuietActivation() { --g_quiet_activations; }
};
// Folder popups open quickly while another is open or just after one
// closed (moving down the folder list), as in Arc.
std::optional<base::TimeTicks>& LastFolderPopupClosed() {
  static std::optional<base::TimeTicks> closed;
  return closed;
}
int& OpenFolderPopups() {
  static int open = 0;
  return open;
}
constexpr int kFoldersPanelID = 2198;
// On a top-level folder's view (PlaceBlocks, FolderBlockOf).
DEFINE_UI_CLASS_PROPERTY_KEY(bool, kHoldsPlaceKey, false)
// On a tab row of the sidebar (MarkSidebarTabRow).
DEFINE_UI_CLASS_PROPERTY_KEY(bool, kSidebarTabRowKey, false)
bool InSidebarTabRow(views::View* view) {
  for (; view; view = view->parent())
    if (view->GetProperty(kSidebarTabRowKey)) return true;
  return false;
}

class SidebarRowDrag;
// Turns a press and drag on a folder's pin or header row into a row drag
// (study D1, part 2; SidebarRowDrag, at the end of this file).
class RowDragGesture {
 public:
  RowDragGesture();
  ~RowDragGesture();
  void Pressed(const ui::MouseEvent& event);
  // Starts or continues a drag of `tab` (a pin) or `folder`: true while a
  // drag has the event.
  bool Dragged(views::View* source, tabs::TabInterface* tab, const std::string& folder,
               const ui::MouseEvent& event);
  // Ends a drag: true when there was one, so the press is not a click.
  bool Released();
  void Cancel();
  bool active() const { return !!drag_; }

 private:
  std::optional<gfx::Point> press_;
  std::unique_ptr<SidebarRowDrag> drag_;
};
// Sidebar rows (folders, pins, imported pages) match Arc's spacing.
// The height of a sidebar row: Settings > Appearance > Tab size (tab_appearance.h), 34 pt by default.
int RowHeight() {
  return SidebarRowHeight();
}

// Indent each list through the same eight levels as the original folder
// headers. Reserve the trailing gutter once so deep rows keep their width.
gfx::Insets FolderChildRowInsets(size_t depth) {
  return gfx::Insets::TLBR(0, depth <= kFolderIndentLevels ? kFolderIndent : 0, 0, depth == 1 ? kFolderRowsEndInset : 0);
}

class SidebarFolderGroup : public views::View {
  METADATA_HEADER(SidebarFolderGroup, views::View)

 public:
  explicit SidebarFolderGroup(bool show_backdrop) : show_backdrop_(show_backdrop) {}

  // The folder's rows (every child but its header) start `insets` in. In the
  // collapsed sidebar, which is one icon wide, they do not: the indent would
  // leave no room for their icons.
  void SetRowInsets(const gfx::Insets& insets) {
    row_insets_ = insets;
    FitRows();
  }
  // What a row in a folder `width` wide, in a list at `depth`, is inset by.
  static gfx::Insets RowInsetsAt(int width, size_t depth) {
    return width <= kOneIconWidth ? gfx::Insets() : FolderChildRowInsets(depth);
  }
  void OnBoundsChanged(const gfx::Rect& previous_bounds) override {
    views::View::OnBoundsChanged(previous_bounds);
    const bool one_icon = width() > 0 && width() <= kOneIconWidth;
    if (one_icon == one_icon_) return;
    one_icon_ = one_icon;
    FitRows();
    InvalidateLayout();
  }

  void OnPaintBackground(gfx::Canvas* canvas) override {
    const auto* colors = GetColorProvider();
    if (!show_backdrop_ || children().size() <= 1 || !colors) return;

    constexpr int kRadius = 10;
    const SkColor ink = colors->GetColor(kColorTabForegroundInactiveFrameActive);
    const gfx::RectF bounds(GetLocalBounds());
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(ink, 0x1A));
    canvas->DrawRoundRect(bounds, kRadius, flags);

    gfx::RectF outline = bounds;
    outline.Inset(0.5f);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(1);
    flags.setColor(SkColorSetA(ink, 0x1A));
    canvas->DrawRoundRect(outline, kRadius - 0.5f, flags);
  }

 private:
  // A little over the collapsed sidebar's rows (and what is left for a deep
  // folder in the narrowest open sidebar): room for an icon, not for an indent.
  static constexpr int kOneIconWidth = 48;
  void FitRows();  // after the rows' classes
  const bool show_backdrop_;
  gfx::Insets row_insets_;
  bool one_icon_ = false;
};
BEGIN_METADATA(SidebarFolderGroup)
END_METADATA

// A folder's row: its name and buttons. The pointer anywhere on it, its buttons too, highlights the whole row as a
// page's row is highlighted (owner, 2026-12-09, as in Arc). The top-level folder's block draws the highlight
// (SidebarFolderSection), because it starts a little before the folder's icon, outside the row itself.
class SidebarFolderHeader : public views::View, public views::ContextMenuController {
  METADATA_HEADER(SidebarFolderHeader, views::View)

 public:
  using MenuRequest = base::RepeatingCallback<void(const gfx::Point&, ui::mojom::MenuSourceType)>;
  SidebarFolderHeader() {
    SetNotifyEnterExitOnChild(true);
    set_context_menu_controller(this);
  }
  // The folder's menu opens from any part of the row that is not the title (the "n due" pill, the margins around
  // it); the title is the row's keyboard and assistive-technology target and shows the menu itself.
  void set_menu_request(MenuRequest request) { menu_request_ = std::move(request); }
  void ShowContextMenuForViewImpl(views::View*, const gfx::Point& point, ui::mojom::MenuSourceType source) override {
    if (menu_request_) menu_request_.Run(point, source);
  }
  // Whether the row is highlighted: the pointer is on it and the row is not being dragged (a drag leaves the row it
  // carries in its place, faded; that place has no highlight).
  bool highlighted() const { return hovered_ && !Dragged(); }
  void OnMouseEntered(const ui::MouseEvent&) override { SetHovered(true); }
  void OnMouseExited(const ui::MouseEvent&) override { SetHovered(false); }

 private:
  static constexpr base::TimeDelta kCheck = base::Milliseconds(100);
  bool Dragged() const {
    if (layer() && layer()->GetTargetOpacity() < 1) return true;
    return std::ranges::any_of(children(), [](const views::View* child) {
      return child->layer() && child->layer()->GetTargetOpacity() < 1;
    });
  }
  void SetHovered(bool hovered) {
    if (hovered_ == hovered) return;
    hovered_ = hovered;
    shown_ = highlighted();
    // A pointer that leaves the row fast, straight into the page, may send it no exit (the folder preview's popup
    // polls for the same reason); while highlighted, the row checks the pointer itself, and whether it is dragged.
    if (hovered_) check_.Start(FROM_HERE, kCheck, base::BindRepeating(&SidebarFolderHeader::Check, base::Unretained(this)));
    else check_.Stop();
    RepaintSection();
  }
  void Check() {
    if (!IsMouseHovered()) { SetHovered(false); return; }
    if (const bool shown = highlighted(); shown != shown_) { shown_ = shown; RepaintSection(); }
  }
  void RepaintSection();
  bool hovered_ = false;
  bool shown_ = false;
  base::RepeatingTimer check_;
  MenuRequest menu_request_;
};
BEGIN_METADATA(SidebarFolderHeader)
END_METADATA

// One top-level folder in the sidebar, with everything in it. Paints the highlight of the folder row under the pointer
// (SidebarFolderHeader) with the tint and corners of a page's row, starting kLead before the folder's icon as a page's
// highlight starts before its site's icon: on the left, or on the right in a right-to-left language.
class SidebarFolderSection : public views::View {
  METADATA_HEADER(SidebarFolderSection, views::View)

 public:
  static constexpr int kLead = kSidebarListInset;
  static constexpr int kRadius = kFolderRowRadius;

  void OnPaintBackground(gfx::Canvas* canvas) override {
    const auto* colors = GetColorProvider();
    const SidebarFolderHeader* header = colors ? Highlighted(this) : nullptr;
    if (!header) return;
    // Mirrored already where the layout is right to left.
    gfx::RectF row = views::View::ConvertRectToTarget(header, this, gfx::RectF(header->GetLocalBounds()));
    if (base::i18n::IsRTL()) {
      row.set_width(row.width() + std::clamp<float>(width() - row.right(), 0, kLead));
    } else {
      const float lead = std::clamp<float>(row.x(), 0, kLead);
      row.Inset(gfx::InsetsF::TLBR(0, -lead, 0, 0));
    }
    const ui::NativeTheme* theme = GetNativeTheme();
    const bool contrast = theme && theme->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(colors->GetColor(kColorTabForegroundInactiveFrameActive), SplitRowHoverAlpha(contrast)));
    canvas->DrawRoundRect(row, kRadius, flags);
  }

 private:
  static const SidebarFolderHeader* Highlighted(const views::View* view) {
    for (const views::View* child : view->children()) {
      if (!child->GetVisible()) continue;
      if (const auto* header = views::AsViewClass<SidebarFolderHeader>(child); header && header->highlighted()) return header;
      if (const auto* found = Highlighted(child)) return found;
    }
    return nullptr;
  }
};
BEGIN_METADATA(SidebarFolderSection)
END_METADATA

void SidebarFolderHeader::RepaintSection() {
  for (views::View* up = parent(); up; up = up->parent()) {
    if (auto* section = views::AsViewClass<SidebarFolderSection>(up)) { section->SchedulePaint(); return; }
  }
}

// This window's own sidebar metrics, from its Profile's settings. The shared ones (read by every row as it is measured) are set to them only when this window
// is, or belongs to the Profile of, the window in front (MaySetSharedSidebarMetrics): one change of settings.toml tells every Profile's windows, and the last
// one told must not decide. `shared_changed` says whether the shared ones changed.
SidebarMetrics ApplySidebarMetrics(BrowserWindowInterface* window, bool now_in_front, bool* shared_changed) {
  const SidebarMetrics own = ReadSidebarMetrics(window->GetProfile()->GetPrefs());
  auto* front = GetLastActiveBrowserWindowInterfaceWithAnyProfile();
  const bool same_profile = front && front->GetProfile()->GetOriginalProfile() == window->GetProfile()->GetOriginalProfile();
  const bool sets_shared = MaySetSharedSidebarMetrics(now_in_front, front != nullptr, same_profile);
  *shared_changed = sets_shared && !(CurrentSidebarMetrics() == own);
  if (sets_shared) CurrentSidebarMetrics() = own;
  return own;
}

// Every view under `view` lays itself out again (a row's size comes from a
// constant read when it is measured).
void InvalidateWholeTree(views::View* view) {
  view->InvalidateLayout();
  for (views::View* child : view->children()) InvalidateWholeTree(child);
}
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kFolderNameField);
bool CanUseFolders(BrowserWindowInterface* browser) {
  return browser && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
      !browser->GetProfile()->IsOffTheRecord() &&
      (chrome::IsCommandEnabled(browser, kRenameSpaceCommand) ||
       chrome::IsCommandEnabled(browser, kCreateSpaceCommand)) &&
      HasWritableWorkspaceRegistry(browser->GetProfile()->GetPrefs()) &&
      HasWritableSidebarFolders(browser->GetProfile()->GetPrefs());
}
// The Space a folder is in: its menu and its dialogs act there, whichever Space the window shows (a folder on a card of the Spaces page).
std::string SpaceOfFolder(BrowserWindowInterface* browser, std::string_view id) {
  const auto* record = FindSidebarFolder(browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref), id);
  return record ? *record->FindString("space_id") : std::string();
}
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kFolderParentChoice);
class MoveFolderDelegate : public ui::DialogModelDelegate {
 public:
  MoveFolderDelegate(BrowserWindowInterface* browser, std::string folder, std::vector<std::string> ids)
      : window_(browser->GetWeakPtr()), folder_(std::move(folder)), ids_(std::move(ids)) {}
  bool Accept() {
    if (!window_ || !CanUseFolders(window_.get())) return true;
    auto* prefs = window_->GetProfile()->GetPrefs();
    auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
    if (!FindSidebarFolder(draft, folder_)) return true;
    const auto index = dialog_model()->GetComboboxByUniqueId(kFolderParentChoice)->selected_index();
    if (index >= ids_.size() || !MoveSidebarFolder(draft, prefs->GetDict(kWorkspaceRegistryPref), folder_, ids_[index])) return false;
    prefs->SetDict(kSidebarFoldersPref, std::move(draft));
    RefreshSpaces(window_.get(), false);
    return true;
  }
 private:
  base::WeakPtr<BrowserWindowInterface> window_;
  const std::string folder_;
  const std::vector<std::string> ids_;
};
void ShowMoveFolder(BrowserWindowInterface* browser, std::string_view id) {
  if (!CanUseFolders(browser)) return;
  auto* prefs = browser->GetProfile()->GetPrefs();
  const auto& data = prefs->GetDict(kSidebarFoldersPref);
  if (!IsFolderInSpace(data, prefs->GetDict(kWorkspaceRegistryPref), id, SpaceOfFolder(browser, id))) return;
  const auto choices = SidebarFolderParentChoices(data, prefs->GetDict(kWorkspaceRegistryPref), id);
  if (choices.empty()) return;
  std::vector<std::string> ids;
  std::vector<ui::SimpleComboboxModel::Item> items;
  for (const auto& [key, name] : choices) { ids.push_back(key); items.emplace_back(name); }
  auto delegate = std::make_unique<MoveFolderDelegate>(browser, std::string(id), std::move(ids));
  auto* ptr = delegate.get();
  auto model = ui::DialogModel::Builder(std::move(delegate)).SetTitle(u"Move Folder")
      .SetSubtitle(u"Move the folder and everything inside it.")
      .AddCombobox(kFolderParentChoice, u"Inside", std::make_unique<ui::SimpleComboboxModel>(std::move(items)),
          ui::DialogModelCombobox::Params().SetAccessibleName(u"Parent folder"))
      .AddOkButton(base::BindRepeating(&MoveFolderDelegate::Accept, base::Unretained(ptr)),
          ui::DialogModel::Button::Params().SetLabel(u"Move"))
      .AddCancelButton(base::DoNothing()).Build();
  constrained_window::ShowBrowserModal(std::move(model), DialogWindowFor(browser));
}
class RenameFolderDelegate : public ui::DialogModelDelegate {
 public:
  RenameFolderDelegate(BrowserWindowInterface* browser, std::string folder)
      : window_(browser->GetWeakPtr()), folder_(std::move(folder)) {}
  bool Accept() {
    if (!window_ || !CanUseFolders(window_.get())) return true;
    auto* prefs = window_->GetProfile()->GetPrefs();
    auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
    if (!IsFolderInSpace(draft, prefs->GetDict(kWorkspaceRegistryPref), folder_, SpaceOfFolder(window_.get(), folder_))) return true;
    const auto name = dialog_model()->GetTextfieldByUniqueId(kFolderNameField)->text();
    if (!RenameSidebarFolder(draft, prefs->GetDict(kWorkspaceRegistryPref), folder_, name)) return false;
    prefs->SetDict(kSidebarFoldersPref, std::move(draft));
    RefreshSpaces(window_.get(), false);
    return true;
  }
 private:
  base::WeakPtr<BrowserWindowInterface> window_;
  const std::string folder_;
};
void ShowRenameFolder(BrowserWindowInterface* browser, std::string_view id) {
  if (!CanUseFolders(browser)) return;
  auto* prefs = browser->GetProfile()->GetPrefs();
  const auto& data = prefs->GetDict(kSidebarFoldersPref);
  if (!IsFolderInSpace(data, prefs->GetDict(kWorkspaceRegistryPref), id, SpaceOfFolder(browser, id))) return;
  const auto name = base::UTF8ToUTF16(*FindSidebarFolder(data, id)->FindString("name"));
  auto delegate = std::make_unique<RenameFolderDelegate>(browser, std::string(id));
  auto* ptr = delegate.get();
  auto model = ui::DialogModel::Builder(std::move(delegate)).SetTitle(u"Rename Folder")
      .AddTextfield(kFolderNameField, u"Name", name,
          ui::DialogModelTextfield::Params().SetAccessibleName(u"Folder name"))
      .AddOkButton(base::BindRepeating(&RenameFolderDelegate::Accept, base::Unretained(ptr)),
          ui::DialogModel::Button::Params().SetLabel(u"Save"))
      .AddCancelButton(base::DoNothing()).SetInitiallyFocusedField(kFolderNameField).Build();
  constrained_window::ShowBrowserModal(std::move(model), DialogWindowFor(browser));
}
// ---- Sort (crescent/folder_sort_policy.h)
void KeepFolderOrder(BrowserWindowInterface* browser, const std::string& folder);
// A folder's record, edited in a copy of the folders and saved if the whole is still valid.
bool EditFolderRecord(BrowserWindowInterface* browser, const std::string& id, base::FunctionRef<void(base::DictValue&)> edit) {
  if (!browser || !CanUseFolders(browser)) return false;
  auto* prefs = browser->GetProfile()->GetPrefs();
  auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
  const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
  if (!IsFolderInSpace(draft, spaces, id, SpaceOfFolder(browser, id))) return false;
  bool found = false;
  for (auto& value : *draft.FindList("folders")) {
    auto& record = value.GetDict();
    if (*record.FindString("id") != id) continue;
    edit(record);
    found = true;
    break;
  }
  if (!found || !IsValidSidebarFolders(draft, spaces)) return false;
  prefs->SetDict(kSidebarFoldersPref, std::move(draft));
  RefreshSpaces(browser, false);
  return true;
}
FolderSort FolderSortOf(BrowserWindowInterface* browser, const std::string& id) {
  const auto* record = FindSidebarFolder(browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref), id);
  return record ? ReadFolderSort(*record) : FolderSort::kManual;
}
bool FoldersFirstOf(BrowserWindowInterface* browser, const std::string& id) {
  const auto* record = FindSidebarFolder(browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref), id);
  return !record || ReadFoldersFirst(*record);
}
// The rule of a folder and every folder below it, copied from `id`.
void ApplySortToSubfolders(BrowserWindowInterface* browser, const std::string& id) {
  if (!browser || !CanUseFolders(browser)) return;
  const auto* source = FindSidebarFolder(browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref), id);
  if (!source) return;
  const FolderSort sort = ReadFolderSort(*source);
  const bool first = ReadFoldersFirst(*source);
  auto* prefs = browser->GetProfile()->GetPrefs();
  auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
  const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
  const std::string space = SpaceOfFolder(browser, id);
  if (!IsFolderInSpace(draft, spaces, id, space)) return;
  std::set<std::string> below;
  const auto children = IndexSidebarFolderChildren(draft, space);
  std::vector<std::string> stack{id};
  for (size_t guard = 0; !stack.empty() && guard <= kMaxSidebarFolders; ++guard) {
    const std::string at = stack.back();
    stack.pop_back();
    if (const auto it = children.find(at); it != children.end())
      for (const auto* child : it->second)
        if (below.insert(*child->FindString("id")).second) stack.push_back(*child->FindString("id"));
  }
  for (auto& value : *draft.FindList("folders")) {
    auto& record = value.GetDict();
    if (!below.contains(*record.FindString("id"))) continue;
    WriteFolderSort(record, sort);
    WriteFoldersFirst(record, first);
  }
  if (!IsValidSidebarFolders(draft, spaces)) return;
  prefs->SetDict(kSidebarFoldersPref, std::move(draft));
  RefreshSpaces(browser, false);
}
// Whether a split view is among the pins of a folder: moving its panes one by one would take it apart.
bool FolderHoldsSplit(BrowserWindowInterface* browser, const std::string& folder) {
  const std::string space = SpaceOfFolder(browser, folder);
  for (auto* tab : *browser->GetTabStripModel())
    if (tab->IsPinned() && tab->IsSplit() && TabFolder(tab->GetContents()) == folder && SpaceForTab(browser, tab) == space)
      return true;
  return false;
}
// Whether a folder, or one above it, is sorted by when its pins were opened: opening a pin moves rows there.
bool RecentRuleAbove(BrowserWindowInterface* browser, std::string id) {
  const auto& data = browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref);
  for (size_t depth = 0; !id.empty() && depth <= kMaxSidebarFolderDepth; ++depth) {
    const auto* record = FindSidebarFolder(data, id);
    if (!record) return false;
    if (ReadFolderSort(*record) == FolderSort::kRecent) return true;
    const auto* parent = record->FindString("parent_id");
    id = parent ? *parent : std::string();
  }
  return false;
}
bool HasSubfolders(BrowserWindowInterface* browser, const std::string& id) {
  const auto children = IndexSidebarFolderChildren(browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref),
                                                    SpaceOfFolder(browser, id));
  const auto it = children.find(id);
  return it != children.end() && !it->second.empty();
}

// ---- ordering by a rule, shared by the panel and Keep This Order
using SortPins = std::map<std::string, std::vector<tabs::TabInterface*>>;
std::u16string PinLabel(tabs::TabInterface* tab);
// What a pin's row says when no window holds the pin.
std::u16string SavedPinLabel(const RetainedPin& pin) { return !pin.name.empty() ? pin.name : base::UTF8ToUTF16(pin.title.empty() ? pin.url : pin.title); }
// "github.com": a page's site, without a leading "www.".
std::string SortSite(const GURL& url) {
  std::string host = base::ToLowerASCII(url.host());
  if (host.starts_with("www.")) host.erase(0, 4);
  return host;
}
// `manual` in the order the folder's rule gives (folder_sort_policy.h). A tab sorts by what its row says, its site,
// when it was last in front and when it joined; a subfolder by its name and its newest tab.
std::vector<OutlineItem> SortedOutlineFor(const base::DictValue& record, const std::vector<OutlineItem>& manual,
    const std::vector<tabs::TabInterface*>& row_tabs, const std::vector<const base::DictValue*>& list_folders,
    const SidebarFolderChildren& children, const SortPins& pins,
                                          const std::vector<std::vector<RetainedPin>>& saved = {}) {
  std::vector<SortItem> items;
  for (const auto& item : manual) {
    SortItem sort;
    sort.folder = item.folder;
    sort.index = item.index;
    if (item.folder) {
      const auto& folder = *list_folders[item.index];
      sort.name = base::UTF8ToUTF16(*folder.FindString("name"));
      // Its newest tab, in it or in a folder inside it.
      std::vector<std::string> stack{*folder.FindString("id")};
      for (size_t guard = 0; !stack.empty() && guard <= kMaxSidebarFolders; ++guard) {
        const std::string at = stack.back();
        stack.pop_back();
        if (const auto it = pins.find(at); it != pins.end())
          for (auto* tab : it->second) sort.opened_ms = std::max(sort.opened_ms, PinOpenedMs(tab->GetContents()));
        if (const auto it = children.find(at); it != children.end())
          for (const auto* child : it->second) stack.push_back(*child->FindString("id"));
      }
    } else if (!saved.empty()) {  // (no window holds the pins: when one was last opened is not kept)
      const RetainedPin& pin = saved[item.index].front();
      sort.name = SavedPinLabel(pin);
      sort.site = SortSite(GURL(pin.url));
      sort.added_ms = pin.added_ms;
    } else {
      auto* tab = row_tabs[item.index];
      sort.name = PinLabel(tab);
      sort.site = SortSite(IsStashed(tab->GetContents()) ? SavedURL(tab->GetContents()) : tab->GetContents()->GetVisibleURL());
      sort.opened_ms = PinOpenedMs(tab->GetContents());
      sort.added_ms = PinAddedMs(tab->GetContents());
    }
    items.push_back(std::move(sort));
  }
  std::vector<OutlineItem> out;
  for (const auto& item : SortFolderItems(items, ReadFolderSort(record), ReadFoldersFirst(record))) out.push_back({item.folder, item.index});
  return out;
}
// The menu's commands for Sort.
constexpr int kSortMenuCommand = 4;
constexpr int kSortRuleBase = 10;   // 10–16, in kFolderSorts order
constexpr int kFoldersAboveCommand = 17;
constexpr int kApplySortCommand = 18;
constexpr int kKeepOrderCommand = 19;

// A folder's menu: the one definition, opened as the context menu of the folder's row (right-click, Control-click, the
// context-menu key, or a screen reader's "show menu"). The folder row has no buttons, as in Arc.
class FolderOptionsMenu : public ui::SimpleMenuModel::Delegate {
 public:
  FolderOptionsMenu(BrowserWindowInterface* browser, std::string id)
      : window_(browser->GetWeakPtr()), folder_(std::move(id)), menu_(this), sort_menu_(this) {
    menu_.AddItem(1, u"Move Folder…");
    menu_.AddItem(2, u"Rename Folder…");
    // Sort: a rule for what this folder shows, kept apart from the order you dragged.
    int command = kSortRuleBase;
    for (const FolderSort sort : kFolderSorts) {
      sort_menu_.AddRadioItem(command++, FolderSortLabel(sort), /*group_id=*/1);
      if (sort == FolderSort::kManual) sort_menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    }
    sort_menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    sort_menu_.AddCheckItem(kFoldersAboveCommand, u"Folders Above Tabs");
    sort_menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    sort_menu_.AddItem(kApplySortCommand, u"Apply to Subfolders");
    sort_menu_.AddItem(kKeepOrderCommand, u"Keep This Order");
    menu_.AddSubMenu(kSortMenuCommand, u"Sort", &sort_menu_);
    menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    menu_.AddItem(3, u"Delete Folder…");
  }
  bool IsCommandIdChecked(int command) const override {
    if (!window_) return false;
    if (command >= kSortRuleBase && command < kSortRuleBase + static_cast<int>(kFolderSorts.size()))
      return FolderSortOf(window_.get(), folder_) == kFolderSorts.at(static_cast<size_t>(command - kSortRuleBase));
    if (command == kFoldersAboveCommand) return FoldersFirstOf(window_.get(), folder_);
    return false;
  }
  bool IsCommandIdEnabled(int command) const override {
    const bool sort_command = command >= kSortRuleBase && command <= kKeepOrderCommand;
    if (!(command >= 1 && command <= 4) && !sort_command) return false;
    if (!window_ || !CanUseFolders(window_.get())) return false;
    auto* prefs = window_->GetProfile()->GetPrefs();
    if (!IsFolderInSpace(prefs->GetDict(kSidebarFoldersPref), prefs->GetDict(kWorkspaceRegistryPref), folder_, SpaceOfFolder(window_.get(), folder_)))
      return false;
    if (command == 1) return !SidebarFolderParentChoices(prefs->GetDict(kSidebarFoldersPref), prefs->GetDict(kWorkspaceRegistryPref), folder_).empty();
    // "Folders Above Tabs" only means something for the rules that give a subfolder a place among tabs.
    if (command == kFoldersAboveCommand) return FoldersCanMix(FolderSortOf(window_.get(), folder_));
    if (command == kApplySortCommand) return HasSubfolders(window_.get(), folder_);
    if (command == kKeepOrderCommand)
      return FolderSortOf(window_.get(), folder_) != FolderSort::kManual && !FolderHoldsSplit(window_.get(), folder_);
    return true;
  }
  // Opens the menu at `screen_point` of `anchor`'s widget. A menu already open stays the one menu (the context-menu key
  // can reach this by two routes).
  void Show(views::View* anchor, const gfx::Point& screen_point, ui::mojom::MenuSourceType source,
      const base::RepeatingClosure& on_open, const base::RepeatingClosure& on_closed) {
    if (!window_ || !anchor->GetWidget() || held_ || (runner_ && runner_->IsRunning())) return;
    // The panel holds its rows while the menu is open: one hold, let go exactly once whether the menu closes, never
    // starts (another Views menu may be active and refuse this one) or this object goes first.
    on_closed_ = on_closed;
    held_ = true;
    SidebarMenuOpened();
    on_open.Run();
    runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::HAS_MNEMONICS | views::MenuRunner::CONTEXT_MENU,
        base::BindRepeating(&FolderOptionsMenu::Release, weak_.GetWeakPtr()));
    // (On macOS RunMenuAt blocks while the native menu tracks, and the window, this row with it, may be torn down
    // meanwhile: only a menu still alive looks at its runner afterwards.)
    const base::WeakPtr<FolderOptionsMenu> alive = weak_.GetWeakPtr();
    runner_->RunMenuAt(anchor->GetWidget(), nullptr, gfx::Rect(screen_point, gfx::Size()),
        views::MenuAnchorPosition::kTopLeft, source);
    if (alive && !alive->runner_->IsRunning()) alive->Release();
  }
  ~FolderOptionsMenu() override { Release(); }
  // Whether the menu is open (or being opened).
  bool open() const { return held_ || (runner_ && runner_->IsRunning()); }
  void ExecuteCommand(int command, int) override {
    if (!IsCommandIdEnabled(command)) return;
    if (command >= kSortRuleBase && command < kSortRuleBase + static_cast<int>(kFolderSorts.size())) {
      const FolderSort sort = kFolderSorts.at(static_cast<size_t>(command - kSortRuleBase));
      EditFolderRecord(window_.get(), folder_, [&](base::DictValue& record) { WriteFolderSort(record, sort); });
      return;
    }
    if (command == kFoldersAboveCommand) {
      const bool first = FoldersFirstOf(window_.get(), folder_);
      EditFolderRecord(window_.get(), folder_, [&](base::DictValue& record) { WriteFoldersFirst(record, !first); });
      return;
    }
    if (command == kApplySortCommand) {
      ApplySortToSubfolders(window_.get(), folder_);
      return;
    }
    if (command == kKeepOrderCommand) {
      KeepFolderOrder(window_.get(), folder_);
      return;
    }
    // The dialog may outlive this menu (the folder list rebuilds).
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(
        [](base::WeakPtr<BrowserWindowInterface> window, std::string folder, int command) {
          if (!window) return;
          if (command == 1) ShowMoveFolder(window.get(), folder);
          else if (command == 2) ShowRenameFolder(window.get(), folder);
          else ConfirmDeleteFolder(window.get(), folder);
        }, window_, folder_, command));
  }
 private:
  void Release() {
    if (std::exchange(held_, false)) {
      SidebarMenuClosed();
      std::exchange(on_closed_, base::RepeatingClosure()).Run();
    }
  }
  base::WeakPtr<BrowserWindowInterface> window_;
  const std::string folder_;
  ui::SimpleMenuModel menu_;
  ui::SimpleMenuModel sort_menu_;
  base::RepeatingClosure on_closed_;
  bool held_ = false;
  std::unique_ptr<views::MenuRunner> runner_;
  base::WeakPtrFactory<FolderOptionsMenu> weak_{this};
};

class CreateFolderDelegate : public ui::DialogModelDelegate {
 public:
  CreateFolderDelegate(BrowserWindowInterface* browser, std::string space, base::WeakPtr<tabs::TabInterface> below)
      : window_(browser->GetWeakPtr()), space_(std::move(space)), below_(std::move(below)) {}
  bool Accept() {
    if (!window_ || !CanUseFolders(window_.get())) return true;
    const std::u16string name(dialog_model()->GetTextfieldByUniqueId(kFolderNameField)->text());
    return !MakeSidebarFolder(window_->GetProfile(), space_, name, below_.get()).empty();
  }
 private:
  base::WeakPtr<BrowserWindowInterface> window_;
  const std::string space_;
  const base::WeakPtr<tabs::TabInterface> below_;
};
// The dialog that asks for a new folder's name first: for a place with no row to type it in (MakeFolderAndName).
void ShowCreateFolderDialog(BrowserWindowInterface* browser, const std::string& space, tabs::TabInterface* below) {
  auto delegate = std::make_unique<CreateFolderDelegate>(browser, space, below ? below->GetWeakPtr() : base::WeakPtr<tabs::TabInterface>());
  auto* ptr = delegate.get();
  auto model = ui::DialogModel::Builder(std::move(delegate)).SetTitle(u"New Folder")
      .AddTextfield(kFolderNameField, u"Name", u"",
          ui::DialogModelTextfield::Params().SetAccessibleName(u"Folder name"))
      .AddOkButton(base::BindRepeating(&CreateFolderDelegate::Accept, base::Unretained(ptr)),
          ui::DialogModel::Button::Params().SetLabel(u"Create"))
      .AddCancelButton(base::DoNothing()).SetInitiallyFocusedField(kFolderNameField).Build();
  constrained_window::ShowBrowserModal(std::move(model), DialogWindowFor(browser));
}
// Whether the sidebar of `browser` shows the folders of `space` now, with rows wide enough for a name.
bool SidebarShowsFoldersOf(BrowserWindowInterface* browser, const std::string& space) {
  BrowserView* view = BrowserView::GetBrowserViewForBrowser(browser);
  views::View* panel = view ? view->GetViewByID(kFoldersPanelID) : nullptr;
  return panel && panel->IsDrawn() && ActiveSpace(browser) == space && !tabs::VerticalTabStripStateController::From(browser)->IsCollapsed();
}
// A new folder in `space` (right below the row of `below`, when given), named in its row: on the card of the Spaces page the person is on, or in the sidebar. The dialog asks for the name where neither shows the Space.
void MakeFolderAndName(BrowserWindowInterface* browser, std::string space, tabs::TabInterface* below) {
  if (!CanUseFolders(browser)) return;
  Profile* profile = browser->GetProfile();
  auto* prefs = profile->GetPrefs();
  if (prefs->GetDict(kWorkspaceRegistryPref).empty()) {
    if (GiveProfileItsFirstSpace(profile, "folder").empty()) return;
    RefreshSpaces(browser);
  }
  if (space.empty() || !HasSpaceID(prefs->GetDict(kWorkspaceRegistryPref), space)) space = ActiveSpace(browser);
  if (SpacesPageHasCard(profile, space)) {
    if (const std::string id = MakeSidebarFolder(profile, space, kNewFolderName, below); !id.empty()) NameFolderOnCard(profile, space, id);
    return;
  }
  BrowserWindowInterface* front = DialogBrowserFor(browser);
  if (front != browser || !SidebarShowsFoldersOf(browser, space)) {
    ShowCreateFolderDialog(browser, space, below);
    return;
  }
  const std::string id = MakeSidebarFolder(profile, space, kNewFolderName, below);
  if (!id.empty()) BeginFolderNaming(profile, id, BrowserView::GetBrowserViewForBrowser(browser)->GetWidget());
}
// A pin's row text: its name (or page title), "/" while away from its saved
// page, and its emoji. An unloaded pin shows no words of its own (Arc shows
// none): the row's accessible description says it, and its button. While another
// window has its page open, the emoji and name alone (crescent/window_pins_policy.h).
std::u16string PinLabel(tabs::TabInterface* tab) {
  auto label = ShownTitle(tab->GetContents());
  if (label.empty()) label = u"Saved tab";
  const bool elsewhere = PinOpenElsewhere(tab);
  if (!elsewhere && IsPinAwayFromSavedURL(tab)) label = u"/ " + label;
  const auto emoji = PinEmoji(tab->GetContents());
  if (!emoji.empty()) label = emoji + u" " + label;
  return label;
}
// A split view's pages side by side in a folder, with the row's own button
// (crescent/split_close.h) after them. One item, as the sidebar's other split
// rows: one shape behind its pages, highlighted whole under the pointer.
class FolderSplitRow : public views::View {
  METADATA_HEADER(FolderSplitRow, views::View)
 public:
  explicit FolderSplitRow(BrowserWindowInterface* browser) : window_(browser->GetWeakPtr()) {
    SetNotifyEnterExitOnChild(true);
    MarkSidebarTabRow(this);
  }
  void OnPaint(gfx::Canvas* canvas) override;
  // In the collapsed sidebar: the first page's icon stands for the split.
  void SetOneIcon(bool one_icon) {
    static_cast<views::BoxLayout*>(GetLayoutManager())->set_inside_border_insets(gfx::Insets::TLBR(0, one_icon ? 0 : 12, 0, 0));
    // What is about to hide gives the keyboard to the page that stays.
    views::FocusManager* const focus = GetFocusManager();
    const auto hides = [&](const views::View* view) { return one_icon && view && Contains(view) && !children().front()->Contains(view); };
    if (focus && hides(focus->GetFocusedView())) children().front()->RequestFocus();
    // In a window that is not in front it is only remembered, for when the window is in front again.
    else if (focus && hides(focus->GetStoredFocusView())) focus->SetStoredFocusView(children().front());
    for (views::View* page : children())
      if (page != children().front() && page != button_) page->SetVisible(!one_icon);
    one_icon_ = one_icon;
    Update();
    InvalidateLayout();
  }
  // After the pages are added.
  views::View* AddRowButton(tabs::TabInterface* first) {
    // Rows in folders show no hover card.
    button_ = AddChildView(CreateSplitRowButton(
        base::BindRepeating([](base::WeakPtr<tabs::TabInterface> page) { return page.get(); }, first->GetWeakPtr()),
        base::DoNothing()));
    Update();
    return button_;
  }
  void Update() {
    if (!button_ || !window_) return;
    const views::FocusManager* focus = GetFocusManager();
    auto* strip = tabs::VerticalTabStripStateController::From(window_.get());
    UpdateSplitRowButton(button_, hovered_ || (focus && Contains(focus->GetFocusedView())),
                         one_icon_ || (strip && strip->IsCollapsed()));
  }
  void OnMouseEntered(const ui::MouseEvent&) override { SetHovered(true); }
  // The row may be made again under a resting pointer: a move says so.
  void OnMouseMoved(const ui::MouseEvent&) override { SetHovered(true); }
  void OnMouseExited(const ui::MouseEvent&) override { SetHovered(false); }
  void AddedToWidget() override { Update(); }

 private:
  void SetHovered(bool hovered) {
    if (hovered_ == hovered) return;
    hovered_ = hovered;
    Update();
    SchedulePaint();
  }
  base::WeakPtr<BrowserWindowInterface> window_;
  raw_ptr<views::View> button_ = nullptr;
  bool hovered_ = false;
  bool one_icon_ = false;  // SetOneIcon
};
BEGIN_METADATA(FolderSplitRow)
END_METADATA

// The page a press on a pin's row, or on a folder preview's line, opens: of a split view, one item, the page it
// showed last, and the one the window shows keeps its page in front (crescent/split_row.h).
tabs::TabInterface* PageARowOpens(TabStripModel* model, tabs::TabInterface* pressed) {
  const auto split = pressed->GetSplit();
  if (!split) return pressed;
  return model->GetTabAtIndex(SplitPagePressShows(
      model->IsTabInForeground(model->GetIndexOfTab(pressed)) ? model->active_index() : -1,
      split_tabs::GetIndexOfLastActiveTab(model, *split)));
}
// The Space each tab's tag names, resolved against the registry once per tag for one pass over the tabs (SpaceForTab validates and
// searches the registry each time it is asked: with hundreds of pins that was most of what a pass cost).
class SpaceTags {
 public:
  explicit SpaceTags(BrowserWindowInterface* browser)
      : use_(CanUseSpaces(browser)),
        registry_(use_ ? &browser->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref) : nullptr) {}
  const std::string& Of(tabs::TabInterface* tab) {
    if (!use_) return none_;
    const std::string tag = TabSpace(tab->GetContents());
    auto it = resolved_.find(tag);
    if (it == resolved_.end()) it = resolved_.emplace(tag, ResolveSpaceID(*registry_, tag)).first;
    return it->second;
  }
 private:
  const bool use_;
  raw_ptr<const base::DictValue> registry_;
  std::map<std::string, std::string> resolved_;
  const std::string none_;
};
class FolderPinButton;
// The sidebar's rows of single pins in folders, by tab: a change to one tab (its title, being in front, being
// selected, loading or unloading) is told to its row, which brings itself up to date, rather than the folder's
// rows being made again (BlockKey).
class PinRows {
 public:
  void Add(int32_t handle, FolderPinButton* row) { rows_[handle] = row; }
  void Remove(int32_t handle, const FolderPinButton* row) {
    if (const auto it = rows_.find(handle); it != rows_.end() && it->second == row) rows_.erase(it);
  }
  FolderPinButton* Find(int32_t handle) const {
    const auto it = rows_.find(handle);
    return it == rows_.end() ? nullptr : it->second.get();
  }
  const std::map<int32_t, raw_ptr<FolderPinButton>>& rows() const { return rows_; }
  base::WeakPtr<PinRows> GetWeakPtr() { return weak_.GetWeakPtr(); }
  // A page in a folder began or stopped to sound, or to want attention: a shut folder that hides its row shows it.
  void set_marks_changed(base::RepeatingClosure changed) { marks_changed_ = std::move(changed); }
  void MarksChanged() { if (marks_changed_) marks_changed_.Run(); }
 private:
  base::RepeatingClosure marks_changed_;
  std::map<int32_t, raw_ptr<FolderPinButton>> rows_;
  base::WeakPtrFactory<PinRows> weak_{this};
};
// A pin row's "−" or "×". It is always in the row's layout and only drawn (and hit) while the row shows it, so the
// pointer coming onto a row changes no view's visibility and invalidates no layout above the row.
class PinRowButtonView : public views::ImageButton {
  METADATA_HEADER(PinRowButtonView, views::ImageButton)
 public:
  using views::ImageButton::ImageButton;
  bool drawn() const { return drawn_; }
  void SetDrawn(bool drawn) {
    if (drawn_ == drawn) return;
    drawn_ = drawn;
    SetCanProcessEventsWithinSubtree(drawn);
    GetViewAccessibility().SetIsIgnored(!drawn);
    // Not a stop for Tab while it is not drawn. One that has the keyboard when it goes gives it back to its row first (making a view that has
    // the focus unfocusable passes the focus on to whatever comes next).
    if (!drawn && HasFocus() && parent()) parent()->RequestFocus();
    SetFocusBehavior(drawn ? views::PlatformStyle::kDefaultFocusBehavior : FocusBehavior::NEVER);
    SchedulePaint();
  }
  void PaintButtonContents(gfx::Canvas* canvas) override {
    if (drawn_) views::ImageButton::PaintButtonContents(canvas);
  }
  // The row decides whether to draw it from its own focus and this one's: told when this one's changes.
  void set_focus_changed(base::RepeatingClosure changed) { focus_changed_ = std::move(changed); }
  void OnFocus() override {
    views::ImageButton::OnFocus();
    if (focus_changed_) focus_changed_.Run();
  }
  void OnBlur() override {
    views::ImageButton::OnBlur();
    if (focus_changed_) focus_changed_.Run();
  }
 private:
  bool drawn_ = false;
  base::RepeatingClosure focus_changed_;
};
BEGIN_METADATA(PinRowButtonView)
END_METADATA

constexpr int kSoundIconSize = 16;
// The dot on the icon of a pin's row or a folder's, over `fill`, and its speaker (or camera, ...) in `sound`.
void PaintRowMarks(const views::View& row, const views::View* icon_view, const views::PaintInfo& paint_info, const PageMarks& marks, SkColor fill, std::optional<gfx::Rect> sound, bool active) {
  const ui::ColorProvider* colors = row.GetColorProvider();
  ui::PaintRecorder recorder(paint_info.context(), row.size());
  gfx::Canvas* canvas = recorder.canvas();
  if (marks.attention && icon_view) {
    const SkColor frame = colors->GetColor(ui::kColorFrameActive);
    const gfx::Rect icon = icon_view->GetMirroredBounds();
    PaintAttentionDot(canvas, RowIconDot(icon.CenterPoint().x() - 8, icon.CenterPoint().y() - 8, base::i18n::IsRTL()),
                      AttentionRedFor(color_utils::IsDark(frame)), color_utils::GetResultingPaintColor(fill, frame));
  }
  if (marks.alert >= 0 && sound) {
    const auto alert = static_cast<tabs::TabAlert>(marks.alert);
    canvas->Translate(row.GetMirroredRect(*sound).OffsetFromOrigin());
    gfx::PaintVectorIcon(canvas, tabs::GetAlertIcon(alert), kSoundIconSize,
                         colors->GetColor(tabs::GetAlertIndicatorColor(alert, active, !row.GetWidget() || row.GetWidget()->ShouldPaintAsActive())));
  }
}

class FolderPinButton : public views::LabelButton, public views::ContextMenuController,
                        public views::ViewTargeterDelegate, public RenameRow {
  METADATA_HEADER(FolderPinButton, views::LabelButton)
 public:
  // `in_split_row`: one of the pages of a FolderSplitRow, which draws behind them.
  FolderPinButton(BrowserWindowInterface* browser, tabs::TabInterface* tab, std::u16string label,
                  bool in_split_row = false, base::WeakPtr<PinRows> rows = nullptr)
      : views::LabelButton(base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> window,
            base::WeakPtr<tabs::TabInterface> target, const ui::Event& event) {
  TRACE_EVENT0("views", "Crescent.PinRow.Click");
          if (!window || !target || target->GetBrowserWindowInterface() != window.get() ||
              !target->IsPinned() || !IsTabInActiveSpace(window.get(), target.get())) return;
          auto* model = window->GetTabStripModel();
          if (model->GetIndexOfTab(target.get()) == TabStripModel::kNoTab) return;
          // ⇧ selects the rows from the anchor to this one as the sidebar draws them, ⌘ adds or takes
          // this one (as on a Today tab): neither opens the pin.
          if (event.IsShiftDown() || IsSelectionModifierDown(event)) {
            // A sleeping pin stays asleep: opening it wakes it, selecting it would.
            if (!IsTabAsleep(target.get()))
              SelectPinRow(window.get(), target.get(), event.IsShiftDown(), IsSelectionModifierDown(event));
            return;
          }
          // Opening a snoozed or due pin wakes it, by this click and not by whatever activates it.
          const bool woke = SnoozeUntil(target->GetContents()) != 0;
          if (woke) SetSnoozeUntil(target.get(), 0);
          tabs::TabInterface* opened = PageARowOpens(model, target.get());
          LoadStashed(opened->GetContents());
          model->ActivateTabAt(model->GetIndexOfTab(opened));
          // The strip's own notification follows the Space the pin is in; only a pin that left the Snoozed section
          // changes what the sidebar lists.
          if (woke) RefreshSpaces(window.get());
        }, browser->GetWeakPtr(), tab->GetWeakPtr()), label),
        window_(browser->GetWeakPtr()), tab_(tab->GetWeakPtr()), in_split_row_(in_split_row), base_label_(label),
        rows_(std::move(rows)), handle_(tab->GetHandle().raw_value()) {
    // (named scopes for the harness: where building a row goes)
    TRACE_EVENT0("views", "Crescent.PinRow.Create");
    // In a split view's row the page also takes the row's space nearest to it.
    if (in_split_row) SetEventTargeter(std::make_unique<views::ViewTargeter>(this));
    MarkSidebarTabRow(this);
    SetTextSubpixelRenderingEnabled(false);
    SetHorizontalAlignment(gfx::ALIGN_LEFT);
    // Arc's row height: 34 pt rows, 36 pt apart.
    SetPreferredSize(gfx::Size(180, RowHeight()));
    // The site's icon, also before the pin has ever been opened.
    { TRACE_EVENT0("views", "Crescent.PinRow.Create.Icon"); LoadPageIcon(this, browser->GetProfile(), tab->GetContents(), tab->GetContents()->GetVisibleURL(), &icon_tasks_); }
    GetViewAccessibility().SetRole(ax::mojom::Role::kTab);
    GetViewAccessibility().SetIsSelected(tab->IsSelected());
    // An unloaded pin says so here and not in its label: the row's text is the page's title alone.
    const bool unloaded_row = tab->IsSplit() ? IsStashed(tab->GetContents())
                                             : PinRowButtonOf(tab) == PinRowButton::kRemove;  // unloaded, as the button says
    description_ = tab->IsActivated() ? u"Active pinned tab" : unloaded_row ? u"Unloaded pinned tab" : u"Pinned tab";
    GetViewAccessibility().SetDescription(description_);
    GetViewAccessibility().SetName(u"Open pin: " + label);
    // (its whole title is on the card beside the row: crescent/row_card.h)
    set_context_menu_controller(this);
    if (!in_split_row) { TRACE_EVENT0("views", "Crescent.PinRow.Create.Button"); CreateRowButton(); }
    icon_url_ = tab->GetContents()->GetVisibleURL();
    icon_size_ = FaviconSizeOf(tab->GetContents());
    marks_ = PageMarksOf(tab);
    DescribeSound();
    if (auto* alerts = tabs::TabAlertController::From(tab)) {
      sound_changed_ = alerts->AddAlertToShowChangedCallback(base::BindRepeating(
          [](FolderPinButton* row, std::optional<tabs::TabAlert>) { row->UpdateMarks(); }, base::Unretained(this)));
    }
    mark_ = MarkOf(tab);
    if (mark_ != 0) ShowMark(mark_);
    // A split view's pages are made again with it (BlockKey keeps all they show); a single pin takes the changes in place.
    if (rows_ && !in_split_row && !tab->IsSplit()) {
      rows_->Add(handle_, this);
      registered_ = true;
    }
  }
  ~FolderPinButton() override {
    RenameRowRemoved(this);
    if (row_button_) row_button_->set_focus_changed(base::RepeatingClosure());
    if (registered_ && rows_) rows_->Remove(handle_, this);
  }
  // Brings the row to what its tab is now: its title, its icon, being in front or selected, loaded or not, open in
  // another window. A folder's rows are made again only when what they stand for changes (BlockKey).
  void UpdateState() {
    if (!registered_ || !tab_ || !window_ || tab_->GetBrowserWindowInterface() != window_.get()) return;
    TRACE_EVENT0("views", "Crescent.PinRow.UpdateState");
    tabs::TabInterface* tab = tab_.get();
    const std::u16string label = PinLabel(tab);
    bool name_changed = false;
    if (label != base_label_) {
      base_label_ = label;
      if (!rename_prefix_) SetText(label);  // (a field is on the row: it keeps the start of the title only)
      name_changed = true;
    }
    // The icon is looked for again only when the page's address or its own icon changed.
    const GURL url = tab->GetContents()->GetVisibleURL();
    const gfx::Size favicon_size = FaviconSizeOf(tab->GetContents());
    if (url != icon_url_ || favicon_size != icon_size_) {
      icon_url_ = url;
      icon_size_ = favicon_size;
      LoadPageIcon(this, window_->GetProfile(), tab->GetContents(), url, &icon_tasks_, /*reset_to_globe=*/false);
    }
    const int mark = MarkOf(tab);
    if (mark != mark_) {
      mark_ = mark;
      press_marked_ = false;  // the page is in front now: the mark is no guess any more
      ShowMark(mark_);
    }
    GetViewAccessibility().SetIsSelected(tab->IsSelected());
    const bool unloaded_row = PinRowButtonOf(tab) == PinRowButton::kRemove;
    const std::u16string description = tab->IsActivated() ? u"Active pinned tab"
        : unloaded_row ? u"Unloaded pinned tab" : u"Pinned tab";
    if (description != description_) {
      description_ = description;
      DescribeSound();
    }
    UpdateMarks();
    if (name_changed) GetViewAccessibility().SetName(AccessibleName());
    UpdateRowButton();
  }
  // The dot on its icon and the speaker (or camera, ...) at its end, as any other row of the sidebar shows them.
  void UpdateMarks() {
    if (!tab_) return;
    const PageMarks marks = PageMarksOf(tab_.get());
    if (marks == marks_) return;
    const bool room = (marks.alert < 0) != (marks_.alert < 0);
    marks_ = marks;
    DescribeSound();
    if (room) {  // (the title's room changes: this row alone lays itself out again, as for its button)
      if (auto* layout = GetLayoutManager()) layout->InvalidateLayout();
      DeprecatedLayoutImmediately();
    }
    SchedulePaint();
    if (rows_) rows_->MarksChanged();
  }
  // A row with a snooze indicator says "Due" there, or is asleep; the collapsed sidebar has room for the icon and its dot alone.
  bool ShowsSound() const { return marks_.alert >= 0 && !indicator_ && !one_icon_; }
  // What a screen reader hears beside the name: the speaker is a picture only.
  void DescribeSound() {
    GetViewAccessibility().SetDescription(
        marks_.alert < 0 ? description_ : description_ + u", " + tabs::TabAlertController::GetTabAlertStateText(static_cast<tabs::TabAlert>(marks_.alert)));
  }
  gfx::Rect SoundRect() const {
    const int end = row_button_ && row_button_->drawn() ? std::max(0, width() - 6) - kRowButtonSize - 2 : width() - (in_split_row_ ? 0 : kFolderRowAlertEnd);
    return gfx::Rect(std::max(0, end - kSoundIconSize), (height() - kSoundIconSize) / 2, kSoundIconSize, kSoundIconSize);
  }
  // Over the icon, which is a view of its own.
  void PaintChildren(const views::PaintInfo& paint_info) override {
    views::LabelButton::PaintChildren(paint_info);
    const ui::ColorProvider* colors = GetColorProvider();
    if (!colors || indicator_ || (!marks_.attention && !ShowsSound())) return;
    const SkColor frame = colors->GetColor(ui::kColorFrameActive);
    const SkColor fill = shown_mark_ == 0 || in_split_row_ ? frame
        : colors->GetColor(shown_mark_ == 2 ? kColorTabBackgroundActiveFrameActive : kColorTabBackgroundSelectedFrameActive);
    PaintRowMarks(*this, image_container_view(), paint_info, marks_, fill, ShowsSound() ? std::make_optional(SoundRect()) : std::nullopt, shown_mark_ == 2);
  }
  // The size of the page's own icon (empty when it has none yet).
  static gfx::Size FaviconSizeOf(content::WebContents* contents) {
    auto* driver = favicon::ContentFaviconDriver::FromWebContents(contents);
    return driver && driver->FaviconIsValid() && !driver->GetFavicon().IsEmpty() ? driver->GetFavicon().Size() : gfx::Size();
  }
  // Draws the row as what `mark` says (MarkOf): its fill, and on a fill the title, the icon and the button in the colours a tab's own row has there.
  void ShowMark(int mark) {
    shown_mark_ = mark;
    // A split view's row is drawn as one shape behind its pages: none of them has a fill of its own.
    if (!in_split_row_)
      SetBackground(mark == 0 ? nullptr : views::CreateRoundedRectBackground(
          mark == 2 ? kColorTabBackgroundActiveFrameActive : kColorTabBackgroundSelectedFrameActive, kRowRadius));
    SetEnabledTextColors(mark == 0 ? std::nullopt : std::make_optional<ui::ColorVariant>(Ink()));
    // (a button's title has this one while the window is not in front; a tab's row keeps its own there)
    SetTextColor(STATE_DISABLED, mark == 0 ? ui::ColorVariant(ui::kColorLabelForegroundDisabled) : ui::ColorVariant(Ink()));
    UpdateImage();
    row_icon_stale_ = true;
    UpdateRowButton();
    SchedulePaint();
  }
  // The colour of what is drawn on the row.
  ui::ColorId Ink() const { return shown_mark_ == 0 ? kColorTabForegroundInactiveFrameActive : kColorTabForegroundActiveFrameActive; }
  // On a fill, the globe and a browser page's icon are the ones a tab's own row shows (TabIcon).
  gfx::ImageSkia GetImage(ButtonState state) const override {
    const auto& icon = GetImageModel(STATE_NORMAL);
    const ui::ColorProvider* colors = GetColorProvider();
    if (shown_mark_ == 0 || !icon || !colors || !tab_) return views::LabelButton::GetImage(state);
    if (icon->IsVectorIcon() && icon->GetVectorIcon().vector_icon() == &vector_icons::kGlobeIcon)
      return favicon::GetDefaultFaviconModel(kColorTabBackgroundActiveFrameActive).Rasterize(colors);
    TabUIHelper* helper = TabUIHelper::From(tab_.get());
    if (icon->IsImage() && helper && helper->ShouldThemifyFavicon()) return tabs::ThemeFaviconForTab(icon->Rasterize(colors), *colors);
    return views::LabelButton::GetImage(state);
  }
  // The press shows the row as the page in front at once, inside the press, not after the click's work (opening the page, laying the
  // window out): what the release does follows. A press that is no click (a drag, the pointer let go elsewhere) takes it back.
  void MarkPress(const ui::MouseEvent& event) {
    // (a row that takes no changes in place, a Snoozed section's, could not take the mark back either)
    if (in_split_row_ || !registered_ || press_marked_ || mark_ == 2 || !tab_ || !event.IsOnlyLeftMouseButton() || event.IsShiftDown() ||
        IsSelectionModifierDown(event))
      return;
    press_marked_ = true;
    ShowMark(2);
  }
  void UnmarkPress() {
    if (!std::exchange(press_marked_, false)) return;
    ShowMark(mark_);
  }
  // 0 none, 1 selected, 2 in front (a split view's row is drawn as one shape behind its pages: no mark of their own).
  static int MarkOf(tabs::TabInterface* tab) { return tab->IsActivated() ? 2 : tab->IsSelected() ? 1 : 0; }
  void ShowContextMenuForViewImpl(views::View*, const gfx::Point& point,
      ui::mojom::MenuSourceType source) override {
    if (window_ && tab_ && tab_->GetBrowserWindowInterface() == window_.get())
      ShowFolderPinContext(tab_.get(), point, source);
  }
  // The pin's own button at the right end of its row, as Arc's pinned tabs have: "−" closes the page and keeps
  // the pin, "×" (once it is unloaded) removes the pin (crescent/split_row.h PinRowButton).
  void CreateRowButton() {
    // (The button is this row's child, so the row outlives every press of it.) The press takes what the icon shows:
    // only that action is done, so a "−" still drawn on a pin that has unloaded since does not remove it.
    row_button_ = AddChildView(std::make_unique<PinRowButtonView>(base::BindRepeating(
        [](FolderPinButton* row, const ui::Event& event) {
          // (A moment after the click: the press changes the rows, this button among them.)
          if (row->tab_) PressPinRowButton(row->tab_.get(), event, row->row_kind_);
        },
        base::Unretained(this))));
    row_button_->SetImageHorizontalAlignment(views::ImageButton::ALIGN_CENTER);
    row_button_->SetImageVerticalAlignment(views::ImageButton::ALIGN_MIDDLE);
    row_button_->SetPreferredSize(gfx::Size(kRowButtonSize, kRowButtonSize));
    // As a tab's own close button: the mouse and assistive technology.
    row_button_->SetFocusBehavior(FocusBehavior::NEVER);  // until it is drawn (PinRowButtonView::SetDrawn)
    row_button_->set_focus_changed(base::BindRepeating([](FolderPinButton* row) { row->UpdateRowButton(); }, base::Unretained(this)));
    row_button_->SetHasInkDropActionOnClick(true);
    views::InkDrop::Get(row_button_.get())->SetMode(views::InkDropHost::InkDropMode::ON);
    views::InstallCircleHighlightPathGenerator(row_button_.get());
    // Laid out always, drawn and hit while the row shows it (PinRowButtonView).
    row_button_->GetViewAccessibility().SetIsIgnored(true);
    row_button_->SetCanProcessEventsWithinSubtree(false);
    // The pointer moving from the row onto its button is still on the row.
    SetNotifyEnterExitOnChild(true);
    SetShortcutTooltip(
        row_button_.get(),
        base::BindRepeating(
            [](base::WeakPtr<tabs::TabInterface> target) -> std::optional<ShortcutTip> {
              if (!target || !target->GetBrowserWindowInterface()) return std::nullopt;
              const PinRowButton kind = PinRowButtonOf(target.get());
              if (kind == PinRowButton::kNone) return std::nullopt;
              ShortcutTip tip{.name = PinRowButtonName(kind)};
              tip.before_show = base::BindRepeating(&CloseRowCard);  // it would cover the bubble
              if (PinRowButtonNamesCloseKey(kind, target->IsActivated()))
                tip.shortcut = CurrentShortcut(target->GetBrowserWindowInterface(), IDC_CLOSE_TAB);
              return tip;
            },
            tab_));
    UpdateRowButton();
  }
  // What the button is now, and whether it is drawn: while the pointer or the keyboard is on the row, and "−" on
  // the page in front. A row with a snooze indicator has none: the indicator has the room.
  // `in_layout`: called while this row's bounds change, which lays its children out right after.
  void UpdateRowButton(bool in_layout = false) {
    if (!row_button_) return;
    const PinRowButton kind = tab_ && !indicator_ ? PinRowButtonOf(tab_.get()) : PinRowButton::kNone;
    if (kind != PinRowButton::kNone && (kind != row_kind_ || row_icon_stale_)) {
      row_kind_ = kind;
      row_icon_stale_ = false;
      const ui::ColorProvider* colors = GetColorProvider();
      SetPinRowButtonIcon(row_button_.get(), kind, colors ? colors->GetColor(Ink()) : SK_ColorGRAY);
      // Without a color of its own the hover circle is Chromium's placeholder: red.
      views::InkDrop::Get(row_button_.get())->SetBaseColor(Ink());  // the icon's
      if (colors) views::InkDrop::Get(row_button_.get())->SetHighlightOpacity(RowButtonHoverOpacity(colors->GetColor(Ink())));
      row_button_->GetViewAccessibility().SetName(std::u16string(PinRowButtonName(kind)));
      RefreshShortcutTooltip(row_button_.get());
    }
    const bool hovered_or_focused = GetState() == STATE_HOVERED || GetState() == STATE_PRESSED || HasFocus() ||
                                    row_button_->HasFocus() || row_button_->GetState() == STATE_HOVERED || row_button_->GetState() == STATE_PRESSED;
    // A collapsed sidebar has no room for it.
    auto* strip = window_ ? tabs::VerticalTabStripStateController::From(window_.get()) : nullptr;
    const bool drawn = kind != PinRowButton::kNone &&
        PinRowButtonDrawn(kind, tab_->IsActivated(), hovered_or_focused, strip && strip->IsCollapsed());
    if (row_button_->drawn() != drawn) {
      row_button_->SetDrawn(drawn);
      // Only the title's room changes: this row lays its own children out again, the views above it are left alone.
      // (The row reuses its layout plan until it is told it is stale; it alone, not the views above it.)
      if (!in_layout) {
        if (auto* layout = GetLayoutManager()) layout->InvalidateLayout();
        DeprecatedLayoutImmediately();
      }
    }
  }
  void OnBoundsChanged(const gfx::Rect& previous_bounds) override {
    views::LabelButton::OnBoundsChanged(previous_bounds);
    UpdateRowButton(/*in_layout=*/true);  // the sidebar may have collapsed or opened
  }
  void OnThemeChanged() override {
    views::LabelButton::OnThemeChanged();
    row_icon_stale_ = true;
    UpdateRowButton();
  }
  void StateChanged(ButtonState old_state) override {
    views::LabelButton::StateChanged(old_state);
    UpdateRowButton();
  }
  tabs::TabInterface* tab() const { return tab_.get(); }
  // crescent::RenameRow: a double click renames a pin on its own in place. A page of a split view is not renamed (its name is not its own to
  // change, pin_state.h CanEditPageLook), nor a row of the collapsed sidebar.
  views::View* RenameView() override { return this; }
  views::Label* RenameLabel() override { return label(); }
  tabs::TabInterface* RenameTab() override {
    if (in_split_row_ || one_icon_ || !tab_ || !window_ || tab_->IsSplit() || tab_->GetBrowserWindowInterface() != window_.get()) return nullptr;
    return tab_.get();
  }
  gfx::Rect RenameArea() override {
    if (one_icon_) return gfx::Rect();
    const int start = label()->x();
    int end = width() - 6;
    if (indicator_ && indicator_->GetVisible()) end = std::min(end, indicator_->x() - 2);
    if (row_button_ && row_button_->drawn()) end = std::min(end, row_button_->x() - 2);
    if (ShowsSound()) end = std::min(end, SoundRect().x() - 2);
    return gfx::Rect(start, 0, std::max(0, end - start), height());
  }
  void SetRenamePrefix(std::optional<std::u16string> prefix) override {
    rename_prefix_ = std::move(prefix);
    SetText(rename_prefix_ ? *rename_prefix_ : base_label_);
  }
  void AddedToWidget() override {
    views::LabelButton::AddedToWidget();
    RenameRowAdded(this);
  }
  std::u16string AccessibleName() const {
    return u"Open pin: " + base_label_ + (spoken_.empty() ? std::u16string() : u", " + spoken_);
  }
  // Return opens no row of the sidebar (crescent/sidebar_keys.h); Space presses it, as any button.
  KeyClickAction GetKeyClickActionForEvent(const ui::KeyEvent& event) override {
    const KeyClickAction action = views::LabelButton::GetKeyClickActionForEvent(event);
    return SidebarRowKeyPresses(event.key_code() == ui::VKEY_RETURN, action != KeyClickAction::kNone)
        ? action : KeyClickAction::kNone;
  }
  // The hit area of a split view's page: its own bounds, and the points of the row nearest to it that are on no
  // page and not on the row's button (the indent, the gaps between pages, and above and below the button), so that
  // a press, a release, a right or middle click there acts as on the page (crescent/split_row.h).
  bool DoesIntersectRect(const views::View* target, const gfx::Rect& rect) const override {
    const views::View* row = target->parent();
    gfx::Point point = rect.CenterPoint();
    if (!row || target->GetLocalBounds().Contains(point)) return ViewTargeterDelegate::DoesIntersectRect(target, rect);
    views::View::ConvertPointToTarget(target, row, &point);
    if (!row->GetLocalBounds().Contains(point)) return false;
    std::vector<int> centres;
    int own = -1;
    for (const views::View* child : row->children()) {
      if (!child->GetVisible()) continue;
      if (views::IsViewClass<FolderPinButton>(child)) {
        if (child == target) own = static_cast<int>(centres.size());
        centres.push_back(child->GetMirroredBounds().CenterPoint().x());
      } else if (child->GetMirroredBounds().Contains(point)) {
        return false;
      }
    }
    return own >= 0 && SplitRowPageAt(centres, point.x()) == own;
  }
  void SetSnoozeIndicator(const std::u16string& text, bool sleeping) {
    in_snoozed_ = sleeping;
    spoken_ = sleeping ? u"snoozed, " + text + u" left" : u"due";
    GetViewAccessibility().SetName(AccessibleName());
    base::RepeatingClosure wake;
    if (sleeping) {
      SetNotifyEnterExitOnChild(true);
      wake = base::BindRepeating([](base::WeakPtr<tabs::TabInterface> tab) {
        if (tab && IsTabAsleep(tab.get())) WakeTab(tab.get());
      }, tab_);
    }
    indicator_ = AddChildView(std::make_unique<SnoozeRowIndicator>(text, std::move(wake), this, SnoozeRowSurface::kSidebarSection));
    SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(0, sleeping ? 0 : 12, 0,
                                                        indicator_->GetPreferredSize({}).width() + 6)));
    UpdateRowButton();  // the indicator has the room
  }
  views::ProposedLayout CalculateProposedLayout(const views::SizeBounds& bounds) const override {
    auto layout = views::LabelButton::CalculateProposedLayout(bounds);
    if (indicator_ && bounds.is_fully_bounded()) {
      const auto size = indicator_->GetPreferredSize({});
      const int end = std::max(0, width() - 6);
      const int w = std::min(size.width(), end);
      const int h = std::min(size.height(), height());
      const gfx::Rect room(end - w, (height() - h) / 2, w, h);
      layout.child_layouts.emplace_back(indicator_.get(), !one_icon_, room);
    }
    if (row_button_ && bounds.is_fully_bounded()) {
      const int end = std::max(0, width() - 6);
      const gfx::Rect room(std::max(0, end - kRowButtonSize), (height() - kRowButtonSize) / 2, kRowButtonSize, kRowButtonSize);
      layout.child_layouts.emplace_back(row_button_.get(), true, room);
      // The title ends before it, while it is drawn.
      if (row_button_->drawn())
        for (auto& child : layout.child_layouts)
          if (child.child_view == label()) child.bounds.set_width(std::max(0, room.x() - 2 - child.bounds.x()));
    }
    // And before the speaker.
    if (ShowsSound() && bounds.is_fully_bounded())
      for (auto& child : layout.child_layouts)
        if (child.child_view == label())
          child.bounds.set_width(std::min(child.bounds.width(), std::max(0, SoundRect().x() - kSidebarIconGap - child.bounds.x())));
    return layout;
  }
  // In the collapsed sidebar: the icon alone, in the middle of a row 28 wide.
  void SetOneIcon(bool one_icon) {
    if (one_icon_ == one_icon) return;
    one_icon_ = one_icon;
    if (one_icon) open_insets_ = GetInsets();
    SetBorder(views::CreateEmptyBorder(one_icon ? gfx::Insets::TLBR(0, 6, 0, 0) : open_insets_));
  }
  void RestoreSnoozedFocus(bool on_wake_button) {
    RequestFocus();
    if (on_wake_button) indicator_->FocusWakeButton();
  }
  bool in_snoozed() const { return in_snoozed_; }
  void PaintButtonContents(gfx::Canvas* canvas) override {
    views::LabelButton::PaintButtonContents(canvas);
    // A pin on its own under the pointer, as a split view's row is highlighted (crescent/split_row.h); a split
    // view's pages are highlighted by their row.
    if (!in_split_row_ && tab_ && GetColorProvider() &&
        TabRowHoverShows(GetState() == STATE_HOVERED || GetState() == STATE_PRESSED, tab_->IsActivated(),
                         /*favorite=*/false)) {
      const ui::NativeTheme* theme = GetNativeTheme();
      const bool contrast =
          theme && theme->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore;
      cc::PaintFlags flags;
      flags.setAntiAlias(true);
      flags.setColor(SkColorSetA(GetColorProvider()->GetColor(Ink()), SplitRowHoverAlpha(contrast)));
      canvas->DrawRoundRect(gfx::RectF(GetLocalBounds()), kRowRadius, flags);
    }
  }
  // The card beside the row (crescent/row_card.h); a split view's page has it beside the whole row.
  views::View* CardRow() { return in_split_row_ && parent() ? parent() : this; }
  void OnMouseEntered(const ui::MouseEvent& event) override {
    views::LabelButton::OnMouseEntered(event);
    if (indicator_) indicator_->Update();
    SidebarHoverCards().PointerMoved(event.IsSynthesized());
    RowCardHover(CardRow(), tab_.get(), /*entered=*/true, event.IsSynthesized());
  }
  void OnMouseMoved(const ui::MouseEvent& event) override {
    views::LabelButton::OnMouseMoved(event);
    SidebarHoverCards().PointerMoved(event.IsSynthesized());
    RowCardMoved(CardRow(), tab_.get(), event.IsSynthesized());
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    views::LabelButton::OnMouseExited(event);
    if (indicator_) indicator_->Update();
    RowCardHover(CardRow(), tab_.get(), /*entered=*/false, event.IsSynthesized());
  }
  void OnFocus() override {
    views::LabelButton::OnFocus();
    UpdateRowButton();
    if (indicator_) indicator_->Update();
    if (auto* row = views::AsViewClass<FolderSplitRow>(parent())) row->Update();
  }
  void OnBlur() override {
    views::LabelButton::OnBlur();
    UpdateRowButton();
    if (indicator_) indicator_->Update();
    if (auto* row = views::AsViewClass<FolderSplitRow>(parent())) row->Update();
  }
  // A press and drag lifts the pin out of the folder.
  bool OnMousePressed(const ui::MouseEvent& event) override {
  TRACE_EVENT0("views", "Crescent.PinRow.MousePressed");
    // A middle click on a split view's row closes it, as on the tab strip's rows.
    if (ClosesRow(event)) return true;
    RowPress press;
    press.left_only = event.IsOnlyLeftMouseButton();
    press.click_count = event.GetClickCount();
    press.modifier = event.IsShiftDown() || event.IsControlDown() || event.IsAltDown() || event.IsCommandDown();
    press.in_split = in_split_row_ || (tab_ && tab_->IsSplit());
    const bool second = IsSecondPressOnRow(this, press.click_count);
    rename_press_ = second && PressStartsRename(press);
    // The first click opened the page, and what the page says of itself has the folder make its rows again: not while this one is down, or the release has no row to rename.
    if (rename_press_) HoldRowsForClick(GetWidget(), event);
    drag_.Pressed(event);
    MarkPress(event);
    return views::LabelButton::OnMousePressed(event);
  }
  bool OnMouseDragged(const ui::MouseEvent& event) override {
    // A snoozed row is dragged out like any pinned row (its drop wakes it, ApplyRowDrop); nothing is dropped into the section.
    if (tab_ && drag_.Dragged(this, tab_.get(), std::string(), event)) {
      UnmarkPress();
      return true;
    }
    return views::LabelButton::OnMouseDragged(event);
  }
  void OnMouseReleased(const ui::MouseEvent& event) override {
    if (ClosesRow(event)) {
      if (HitTestPoint(event.location()) && window_ && SidebarCloseClickActs(event, /*split=*/true))
        window_->GetTabStripModel()->CloseWebContents(
            tab_->GetContents(), TabCloseTypes::CLOSE_USER_GESTURE | TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
      return;
    }
    const bool rename = std::exchange(rename_press_, false) && HitTestPoint(event.location());
    if (drag_.Released()) {
      UnmarkPress();
      SetState(STATE_NORMAL);
      return;
    }
    // (the click's work can remove this row)
    const auto self = weak_.GetWeakPtr();
    views::LabelButton::OnMouseReleased(event);
    if (!self) return;
    UnmarkPress();  // (a click that opened the page has made the mark its own: UpdateState)
    // The second click of a double click: the first one selected or opened the page as always; this one renames.
    if (rename) RequestRowRename(this);
  }
  void OnMouseCaptureLost() override {
    drag_.Cancel();
    views::LabelButton::OnMouseCaptureLost();
    UnmarkPress();
  }
 private:
  bool ClosesRow(const ui::MouseEvent& event) const {
    return event.IsOnlyMiddleMouseButton() && tab_ && tab_->IsSplit() && window_ &&
           tab_->GetBrowserWindowInterface() == window_.get();
  }
  static constexpr int kRowRadius = kFolderRowRadius;
  static constexpr int kRowButtonSize = 24;
  base::WeakPtr<BrowserWindowInterface> window_;
  base::WeakPtr<tabs::TabInterface> tab_;
  PageMarks marks_;
  base::CallbackListSubscription sound_changed_;
  const bool in_split_row_;
  raw_ptr<PinRowButtonView> row_button_ = nullptr;
  PinRowButton row_kind_ = PinRowButton::kNone;  // what its icon shows
  bool row_icon_stale_ = true;
  base::CancelableTaskTracker icon_tasks_;
  RowDragGesture drag_;
  raw_ptr<SnoozeRowIndicator> indicator_ = nullptr;
  bool in_snoozed_ = false;
  bool one_icon_ = false;     // SetOneIcon
  gfx::Insets open_insets_;   // the row's own, while it is one icon
  std::u16string base_label_;
  std::optional<std::u16string> rename_prefix_;  // a name field is on the row: its title shows only this
  bool rename_press_ = false;                     // the press that is down is a double click that renames
  // What the row showed last, so that a change is only a change.
  base::WeakPtr<PinRows> rows_;
  const int32_t handle_;
  bool registered_ = false;
  GURL icon_url_;
  gfx::Size icon_size_;
  int mark_ = 0;
  int shown_mark_ = 0;  // what the row is drawn as: `mark_`, or a press shown before the click did anything (ShowMark)
  bool press_marked_ = false;  // pressed and shown as the page in front before the click did anything (MarkPress)
  std::u16string description_;
  std::u16string spoken_;  // what a snooze indicator adds to the name ("due", "snoozed, 2h left")
  base::WeakPtrFactory<FolderPinButton> weak_{this};
};
BEGIN_METADATA(FolderPinButton)
END_METADATA

void SidebarFolderGroup::FitRows() {
  for (views::View* row : children()) {
    if (row == children().front()) {
      // The header: its icon alone, without the "2 due" beside it (its name says it).
      for (views::View* part : row->children())
        if (views::IsViewClass<views::Label>(part)) part->SetVisible(!one_icon_);
      continue;
    }
    row->SetProperty(views::kMarginsKey, one_icon_ ? gfx::Insets() : row_insets_);
    if (auto* page = views::AsViewClass<FolderPinButton>(row)) page->SetOneIcon(one_icon_);
    else if (auto* split = views::AsViewClass<FolderSplitRow>(row)) split->SetOneIcon(one_icon_);
  }
}

void FolderSplitRow::OnPaint(gfx::Canvas* canvas) {
  views::View::OnPaint(canvas);
  const ui::ColorProvider* colors = GetColorProvider();
  if (!window_ || !colors) return;
  TabStripModel* model = window_->GetTabStripModel();
  bool shown = false;
  bool selected = false;
  std::vector<gfx::Rect> pages;
  for (views::View* child : children()) {
    auto* page = views::AsViewClass<FolderPinButton>(child);
    if (!page || !page->GetVisible()) continue;
    pages.push_back(page->GetMirroredBounds());
    tabs::TabInterface* tab = page->tab();
    const int index = tab ? model->GetIndexOfTab(tab) : TabStripModel::kNoTab;
    if (index == TabStripModel::kNoTab) continue;
    shown |= model->IsTabInForeground(index);
    selected |= tab->IsSelected();
  }
  const ui::NativeTheme* theme = GetNativeTheme();
  const bool contrast = theme && theme->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore;
  constexpr int kRadius = 6;
  const gfx::RectF row(GetLocalBounds());
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  if (shown || selected) {
    flags.setColor(colors->GetColor(shown ? kColorTabBackgroundActiveFrameActive
                                          : kColorTabBackgroundSelectedFrameActive));
    canvas->DrawRoundRect(row, kRadius, flags);
  }
  const SkColor ink = colors->GetColor(shown ? kColorTabForegroundActiveFrameActive
                                             : kColorTabForegroundInactiveFrameActive);
  if (SplitRowHoverShows(hovered_, shown)) {
    flags.setColor(SkColorSetA(ink, SplitRowHoverAlpha(contrast)));
    canvas->DrawRoundRect(row, kRadius, flags);
  }
  constexpr int kDividerHeight = 16;
  for (size_t i = 1; i < pages.size(); ++i) {
    const int x = (std::min(pages[i - 1].right(), pages[i].right()) + std::max(pages[i - 1].x(), pages[i].x())) / 2;
    canvas->FillRect(gfx::Rect(x, pages[i].CenterPoint().y() - kDividerHeight / 2, 1, kDividerHeight),
                     SkColorSetA(ink, contrast ? 0xB0 : 0x4D));
  }
}

class FolderPreviewContents : public views::View,
    public views::TextfieldController, public TabStripModelObserver {
  METADATA_HEADER(FolderPreviewContents, views::View)
 public:
  FolderPreviewContents(BrowserWindowInterface* browser, std::string folder,
      base::RepeatingClosure close, base::RepeatingClosure enter,
      base::RepeatingClosure exit)
      : window_(browser->GetWeakPtr()), folder_(std::move(folder)),
        space_(ActiveSpace(browser)), close_(std::move(close)),
        enter_(std::move(enter)), exit_(std::move(exit)) {
    SetPreferredSize(gfx::Size(360, 300));
    SetNotifyEnterExitOnChild(true);
    SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(), 8));
    search_ = AddChildView(std::make_unique<views::Textfield>());
    search_->SetPlaceholderText(u"Search this folder");
    search_->GetViewAccessibility().SetName(u"Search this folder");
    search_->set_controller(this);
    auto scroll = std::make_unique<views::ScrollView>();
    crescent::UseSubtleScrollBars(scroll.get());
    scroll->ClipHeightTo(0, 250);
    auto rows = std::make_unique<views::View>();
    rows->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(), 4));
    rows_ = scroll->SetContents(std::move(rows));
    AddChildView(std::move(scroll));
    browser->GetTabStripModel()->AddObserver(this);
    search_changed_ = search_->AddTextChangedCallback(base::BindRepeating(
        &FolderPreviewContents::Rebuild, base::Unretained(this)));
    Rebuild();
  }
  views::Textfield* search() { return search_; }
  void OnMouseEntered(const ui::MouseEvent&) override { enter_.Run(); }
  void OnMouseExited(const ui::MouseEvent&) override { exit_.Run(); }
  bool HandleKeyEvent(views::Textfield*, const ui::KeyEvent& event) override {
    if (event.type() == ui::EventType::kKeyPressed && event.key_code() == ui::VKEY_RETURN && first_) {
      first_.Run();
      return true;
    }
    return false;
  }
  void OnTabStripModelChanged(TabStripModel*, const TabStripModelChange&,
      const TabStripSelectionChange&) override { Schedule(); }
  void OnTabChangedAt(tabs::TabInterface*, TabChangeType) override { Schedule(); }
  void OnTabPinnedStateChanged(tabs::TabHandle) override { Schedule(); }
  void OnTabStripModelDestroyed(TabStripModel*) override { close_.Run(); }
 private:
  void Schedule() {
    if (queued_) return;
    queued_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&FolderPreviewContents::Rebuild, weak_.GetWeakPtr()));
  }
  void Rebuild() {
  TRACE_EVENT0("views", "Crescent.FolderPreview.Rebuild");
    queued_ = false;
    if (!window_ || ActiveSpace(window_.get()) != space_ ||
        !LocalFeatureEnabled(window_->GetProfile()->GetPrefs(), kFolderPreviews)) {
      close_.Run(); return;
    }
    auto* prefs = window_->GetProfile()->GetPrefs();
    const auto ids = PreviewFolderIDs(prefs->GetDict(kSidebarFoldersPref),
        prefs->GetDict(kWorkspaceRegistryPref), folder_, space_);
    if (ids.empty()) { close_.Run(); return; }
    first_.Reset();
    rows_->RemoveAllChildViews();
    TabStripModel* listed_model = window_->GetTabStripModel();
    std::set<split_tabs::SplitTabId> listed;
    for (auto* tab : *listed_model) {
      if (!tab->IsPinned() || IsFavorite(tab->GetContents()) ||
          !IsTabInActiveSpace(window_.get(), tab) || !ids.contains(TabFolder(tab->GetContents()))) continue;
      // A pinned split view is one line naming its pages (crescent/folder_preview_policy.h), found by any of them.
      std::vector<tabs::TabInterface*> pages{tab};
      if (const auto split = tab->GetSplit()) {
        if (!listed.insert(*split).second) continue;
        pages = listed_model->GetSplitData(*split)->ListTabs();
      }
      std::vector<std::u16string> names;
      std::u16string addresses;
      bool matches = false;
      for (auto* page : pages) {
        auto name = ShownTitle(page->GetContents());
        const auto saved = SavedURL(page->GetContents());
        if (name.empty()) name = base::UTF8ToUTF16(DisplaySpec(saved));
        if (name.empty()) name = u"Saved tab";
        matches |= FolderPreviewMatches(name, base::UTF8ToUTF16(DisplaySpec(saved)), search_->GetText());
        addresses += (addresses.empty() ? u"" : u"\n") + base::UTF8ToUTF16(DisplaySpec(saved));
        names.push_back(std::move(name));
      }
      if (!matches) continue;
      const std::u16string label = FolderPreviewLine(names);
      auto action = base::BindRepeating([](base::WeakPtr<BrowserWindowInterface> window,
          base::WeakPtr<tabs::TabInterface> target, std::string folder,
          std::string space, base::RepeatingClosure close) {
        if (!window || !target || target->GetBrowserWindowInterface() != window.get() ||
            !target->IsPinned() || ActiveSpace(window.get()) != space ||
            !IsTabInActiveSpace(window.get(), target.get())) return;
        auto* prefs = window->GetProfile()->GetPrefs();
        if (!LocalFeatureEnabled(prefs, kFolderPreviews) ||
            !PreviewFolderIDs(prefs->GetDict(kSidebarFoldersPref), prefs->GetDict(kWorkspaceRegistryPref),
                folder, space).contains(TabFolder(target->GetContents()))) return;
        auto* model = window->GetTabStripModel();
        if (model->GetIndexOfTab(target.get()) == TabStripModel::kNoTab) return;
        // A split view's line opens the whole split view, on the page it showed last.
        target = PageARowOpens(model, target.get())->GetWeakPtr();
        LoadStashed(target->GetContents());
        // Navigation/model observers can detach the captured tab reentrantly.
        if (!window || !target || target->GetBrowserWindowInterface() != window.get() ||
            !target->IsPinned() || ActiveSpace(window.get()) != space ||
            !IsTabInActiveSpace(window.get(), target.get())) return;
        auto* current_prefs = window->GetProfile()->GetPrefs();
        if (!LocalFeatureEnabled(current_prefs, kFolderPreviews) ||
            !PreviewFolderIDs(current_prefs->GetDict(kSidebarFoldersPref), current_prefs->GetDict(kWorkspaceRegistryPref),
                folder, space).contains(TabFolder(target->GetContents()))) return;
        model = window->GetTabStripModel();
        const int current = model->GetIndexOfTab(target.get());
        if (current == TabStripModel::kNoTab) return;
        model->ActivateTabAt(current);
        close.Run();
        RefreshSpaces(window.get());
      }, window_, tab->GetWeakPtr(), folder_, space_, close_);
      auto* button = rows_->AddChildView(std::make_unique<views::LabelButton>(action, label));
      button->SetTextSubpixelRenderingEnabled(false);
      button->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      button->GetViewAccessibility().SetName(
          (pages.size() > 1 ? u"Preview split view: " : u"Preview pin: ") + label);
      button->SetTooltipText(addresses);
      if (!first_) {
        first_ = action;
        button->SetBackground(views::CreateRoundedRectBackground(kColorTabBackgroundSelectedFrameActive, 6));
      }
    }
    if (!first_) rows_->AddChildView(std::make_unique<views::Label>(
        search_->GetText().empty() ? u"No pinned tabs in this folder." : u"No matching tabs."));
    InvalidateLayout();
  }
  base::WeakPtr<BrowserWindowInterface> window_;
  const std::string folder_, space_;
  base::RepeatingClosure close_, enter_, exit_, first_;
  raw_ptr<views::Textfield> search_;
  raw_ptr<views::View> rows_;
  base::CallbackListSubscription search_changed_;
  bool queued_ = false;
  base::WeakPtrFactory<FolderPreviewContents> weak_{this};
};
BEGIN_METADATA(FolderPreviewContents)
END_METADATA

// How often an open folder popup checks where the pointer is.
constexpr base::TimeDelta kFolderPopupPoll = base::Milliseconds(50);

class FolderPreviewTitle : public views::LabelButton, public views::ContextMenuController, public RenameRow {
  METADATA_HEADER(FolderPreviewTitle, views::LabelButton)
 public:
  FolderPreviewTitle(BrowserWindowInterface* browser, std::string folder,
      std::u16string name, std::u16string label, base::RepeatingClosure toggle,
      base::RepeatingClosure opened, base::RepeatingClosure closed)
      : views::LabelButton(std::move(toggle), label), window_(browser->GetWeakPtr()),
        folder_(std::move(folder)), space_(ActiveSpace(browser)), name_(std::move(name)),
        options_(browser, folder_), opened_(std::move(opened)), closed_(std::move(closed)) {
    // The folder's menu is the row's context menu (there is no options button on the row).
    set_context_menu_controller(this);
    registrar_.Init(browser->GetProfile()->GetPrefs());
    for (const auto* key : {kFolderPreviews, kSidebarFoldersPref, kWorkspaceRegistryPref})
      registrar_.Add(key, base::BindRepeating(&FolderPreviewTitle::OnFolderPrefsChanged, base::Unretained(this)));
  }
  ~FolderPreviewTitle() override {
    RenameRowRemoved(this);
    weak_.InvalidateWeakPtrs();
    const bool open = !!bubble_;
    widget_.reset(); bubble_.reset();
    if (std::exchange(counted_open_, false)) --OpenFolderPopups();
    if (open) closed_.Run();
  }
  // Right-click, Control-click, the context-menu key and a screen reader's "show menu" all arrive here.
  void ShowContextMenuForViewImpl(views::View*, const gfx::Point& point,
      ui::mojom::MenuSourceType source) override {
    if (!window_ || !CanUseFolders(window_.get())) return;
    // Opening a menu takes the mouse from the sidebar's row drag without telling it, which would strand the drag.
    if (drag_.active() || (row_drag_active_ && row_drag_active_.Run())) return;
    // A hover preview that is open or waiting gives way to the menu.
    hover_.Stop();
    Close();
    options_.Show(this, point, source, opened_, closed_);
  }
  // Shift+F10. (The context-menu key is handled before a view sees it, and on a Mac the right Command key reaches a view
  // as that key, so no row-level branch takes it.)
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    if (event.key_code() == ui::VKEY_F10 && event.IsShiftDown() && !event.IsControlDown() && !event.IsAltDown() &&
        !event.IsCommandDown()) {
      ShowContextMenu(GetKeyboardContextMenuLocation(), ui::mojom::MenuSourceType::kKeyboard);
      return true;
    }
    return views::LabelButton::OnKeyPressed(event);
  }
  // crescent::RenameRow: a folder that was just made is named in its row.
  views::View* RenameView() override { return this; }
  views::Label* RenameLabel() override { return label(); }
  tabs::TabInterface* RenameTab() override { return nullptr; }
  std::string RenameFolder() override { return folder_; }
  gfx::Rect RenameArea() override { return gfx::Rect(label()->x(), 0, std::max(0, width() - label()->x() - 6), height()); }
  void SetRenamePrefix(std::optional<std::u16string> prefix) override { label()->SetText(prefix ? *prefix : name_); }
  void AddedToWidget() override {
    views::LabelButton::AddedToWidget();
    RenameRowAdded(this);
  }
  // Whether any row of the panel is being dragged.
  void set_row_drag_active(base::RepeatingCallback<bool()> active) { row_drag_active_ = std::move(active); }
  base::WeakPtr<FolderPreviewTitle> GetWeakPtr() { return weak_.GetWeakPtr(); }
  // A folder's name is a little heavier than a page's title, as in Arc.
  void UseMediumWeight() { label()->SetFontList(label()->font_list().DeriveWithWeight(gfx::Font::Weight::MEDIUM)); }
  // The name keeps the sidebar's text colour: left on, the label's readability check measures it
  // against a light default background and greys it on a dark sidebar (seen on a real Mac, 2026-12-09).
  void KeepTextColor() { label()->SetAutoColorReadabilityEnabled(false); }
  // ⌘-click selects the pins the folder holds (and those of the folders inside it), or takes them out
  // of the selection when they all are; the click that opens or closes the folder is the plain one.
  void NotifyClick(const ui::Event& event) override {
    if (IsSelectionModifierDown(event) && window_ && ToggleFolderSelection(window_.get(), folder_)) return;
    views::LabelButton::NotifyClick(event);
  }
  const std::string& folder_id() const { return folder_; }
  // Whether the folder is collapsed (its kept tabs may still show).
  bool collapsed() const { return collapsed_; }
  void set_collapsed(bool collapsed) { collapsed_ = collapsed; }
  // While it is shut, what the pins in it do that have no row in view: the dot on its icon and the speaker, which ends `sound_end` before the row's end.
  void set_sound_end(int sound_end) { sound_end_ = sound_end; }
  void SetMarks(const PageMarks& marks) {
    if (marks == marks_) return;
    const bool room = (marks.alert < 0) != (marks_.alert < 0);
    marks_ = marks;
    SetSpokenName(spoken_name_);
    if (room) {
      if (auto* layout = GetLayoutManager()) layout->InvalidateLayout();
      DeprecatedLayoutImmediately();
    }
    SchedulePaint();
  }
  // The row's name for a screen reader, which also hears what the marks show.
  void SetSpokenName(std::u16string name) {
    spoken_name_ = std::move(name);
    GetViewAccessibility().SetName(spoken_name_ + FolderMarksWords(marks_));
  }
  // (the collapsed sidebar has room for the icon and its dot alone)
  std::optional<gfx::Rect> SoundRect() const {
    const int start = width() - sound_end_ - kSoundIconSize;
    if (marks_.alert < 0 || start < 3 * kSoundIconSize) return std::nullopt;
    return gfx::Rect(start, (height() - kSoundIconSize) / 2, kSoundIconSize, kSoundIconSize);
  }
  void PaintChildren(const views::PaintInfo& paint_info) override {
    views::LabelButton::PaintChildren(paint_info);
    const ui::ColorProvider* colors = GetColorProvider();
    if (colors && marks_ != PageMarks())
      PaintRowMarks(*this, image_container_view(), paint_info, marks_, colors->GetColor(ui::kColorFrameActive), SoundRect(), /*active=*/false);
  }
  views::ProposedLayout CalculateProposedLayout(const views::SizeBounds& bounds) const override {
    auto layout = views::LabelButton::CalculateProposedLayout(bounds);
    if (const auto sound = SoundRect(); sound && bounds.is_fully_bounded())
      for (auto& child : layout.child_layouts)
        if (child.child_view == label()) child.bounds.set_width(std::min(child.bounds.width(), std::max(0, sound->x() - kSidebarIconGap - child.bounds.x())));
    return layout;
  }
  void ValidatePreview() {
    // Valid() checks the complete folder registry. Only a live popup needs
    // that work; validating every idle row makes each sidebar refresh O(N²).
    if (widget_ && !closing_ && !Valid()) Close();
  }
  void OnMouseEntered(const ui::MouseEvent& event) override {
    views::LabelButton::OnMouseEntered(event);
    close_timer_.Stop();
    // Rows that slid under a still pointer are not a hover; the first real
    // movement over the row starts one.
    if (event.IsSynthesized()) { armed_on_move_ = true; return; }
    StartHover();
  }
  // A hover that was waiting when the panel rebuilt its rows: when it was due.
  std::optional<base::TimeTicks> PendingHoverDeadline() const {
    return hover_.IsRunning() ? std::optional(hover_.desired_run_time()) : std::nullopt;
  }
  // Continues that hover on the new row, keeping its original deadline.
  void ResumeHover(base::TimeTicks deadline) {
    hover_.Start(FROM_HERE, std::max(base::TimeDelta(), deadline - base::TimeTicks::Now()),
        base::BindOnce(&FolderPreviewTitle::OpenIfPointerInside, weak_.GetWeakPtr()));
  }
  void OnMouseMoved(const ui::MouseEvent& event) override {
    views::LabelButton::OnMouseMoved(event);
    gfx::Point point = event.location();
    views::View::ConvertPointToScreen(this, &point);
    last_inside_ = gfx::PointF(point);
    if (!event.IsSynthesized() && std::exchange(armed_on_move_, false) && !hover_.IsRunning()) StartHover();
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    views::LabelButton::OnMouseExited(event);
    armed_on_move_ = false;
    hover_.Stop(); ScheduleClose();
  }
  // A press and drag lifts the folder out of its place.
  bool OnMousePressed(const ui::MouseEvent& event) override {
    // A press is not a rest: a hover still waiting to open its preview is dropped.
    hover_.Stop();
    drag_.Pressed(event);
    return views::LabelButton::OnMousePressed(event);
  }
  bool OnMouseDragged(const ui::MouseEvent& event) override {
    if (drag_.Dragged(this, nullptr, folder_, event)) {
      hover_.Stop();
      Close();
      return true;
    }
    return views::LabelButton::OnMouseDragged(event);
  }
  void OnMouseReleased(const ui::MouseEvent& event) override {
    if (drag_.Released()) {
      SetState(STATE_NORMAL);
      return;
    }
    views::LabelButton::OnMouseReleased(event);
  }
  void OnMouseCaptureLost() override {
    drag_.Cancel();
    views::LabelButton::OnMouseCaptureLost();
  }
 private:
  bool Valid() {
    if (!window_ || !CanUseFolders(window_.get()) || !GetWidget() ||
        ActiveSpace(window_.get()) != space_) return false;
    auto* prefs = window_->GetProfile()->GetPrefs();
    return LocalFeatureEnabled(prefs, kFolderPreviews) && IsFolderInSpace(
        prefs->GetDict(kSidebarFoldersPref), prefs->GetDict(kWorkspaceRegistryPref), folder_, space_);
  }
  void Open() {
    hover_.Stop(); close_timer_.Stop();
    if (!Valid()) return;
    if (widget_ && !closing_) return;
    Cleanup(generation_);
    const auto generation = ++generation_;
    closing_ = false;
    auto contents = std::make_unique<FolderPreviewContents>(window_.get(), folder_,
        base::BindRepeating(&FolderPreviewTitle::Close, weak_.GetWeakPtr()),
        base::BindRepeating(&FolderPreviewTitle::CancelClose, weak_.GetWeakPtr()),
        base::BindRepeating(&FolderPreviewTitle::ScheduleClose, weak_.GetWeakPtr()));
    auto* search = contents->search();
    bubble_ = std::make_unique<views::BubbleDialogDelegate>(this, views::BubbleBorder::LEFT_TOP);
    bubble_->SetTitle(name_);
    bubble_->SetShowTitle(true);
    bubble_->SetButtons(0);
    bubble_->SetShowCloseButton(true);
    bubble_->SetContentsView(std::move(contents));
    bubble_->SetInitiallyFocusedView(search);
    opened_.Run();
    widget_ = views::BubbleDialogDelegate::CreateBubble(bubble_.get(), base::BindOnce(
        [](base::WeakPtr<FolderPreviewTitle> title, uint64_t generation, views::Widget::ClosedReason) {
          if (title) {
            title->closing_ = true;
            base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                base::BindOnce(&FolderPreviewTitle::Cleanup, title, generation));
          }
        }, weak_.GetWeakPtr(), generation));
    widget_->ShowInactive();
    if (!std::exchange(counted_open_, true)) ++OpenFolderPopups();
    // Web content does not report the pointer leaving this row, so moving
    // from the row straight into the page sends no exit. Watch the pointer
    // instead, as Favorites previews do.
    leave_ = HoverLeaveTracker();
    poll_.Start(FROM_HERE, kFolderPopupPoll, base::BindRepeating(&FolderPreviewTitle::Poll, base::Unretained(this)));
  }
  void Poll() {
    if (!widget_ || closing_) { poll_.Stop(); return; }
    const gfx::Point point = display::Screen::Get()->GetCursorScreenPoint();
    const gfx::Rect card = widget_->GetWindowBoundsInScreen();
    // A popup the user clicked into (its search field) stays until dismissed.
    if (widget_->IsActive() || GetBoundsInScreen().Contains(point) || card.Contains(point)) {
      leave_.Inside(gfx::PointF(point));
      return;
    }
    if (leave_.Outside(gfx::PointF(point), gfx::RectF(card), base::TimeTicks::Now())) Close();
  }
  void CancelClose() { close_timer_.Stop(); }
  void StartHover() {
    // The pointer must rest on the row for a full second (crescent/hover_intent_policy.h FolderPreviewHoverTiming).
    hover_.Start(FROM_HERE, HoverShowDelay(OpenFolderPopups() > 0, LastFolderPopupClosed(), base::TimeTicks::Now(),
                                           FolderPreviewHoverTiming()),
        base::BindOnce(&FolderPreviewTitle::OpenIfPointerInside, weak_.GetWeakPtr()));
  }
  // An open popup closes on any folder change (it may now be stale); a hover
  // still waiting to open survives a change that leaves this folder valid.
  void OnFolderPrefsChanged() {
    if (widget_ || !Valid()) Close();
  }
  void OpenIfPointerInside() {
    if (!GetWidget()) return;
    // A row created by a rebuild may not have been laid out yet: wait for it
    // (a few frames) rather than treat its empty bounds as "pointer outside".
    if (bounds().IsEmpty()) {
      if (layout_waits_++ < 10)
        hover_.Start(FROM_HERE, base::Milliseconds(16),
            base::BindOnce(&FolderPreviewTitle::OpenIfPointerInside, weak_.GetWeakPtr()));
      return;
    }
    layout_waits_ = 0;
    // Not under a menu and not while a row is being dragged. A native macOS menu is no views::MenuController and its
    // RunMenuAt may return while it tracks: Crescent's sidebar menus (this folder's, another row's, a Space's) count
    // themselves, and any other native menu (a pin row's) is the event-tracking run loop mode this timer runs in.
    const bool menu_open = options_.open() || SidebarMenuOpen() || internal::IsTrackingEvents() ||
                           views::MenuController::GetActiveInstance() != nullptr;
    const bool dragging = drag_.active() || (row_drag_active_ && row_drag_active_.Run());
    if (FolderPreviewMayOpen(GetBoundsInScreen().Contains(display::Screen::Get()->GetCursorScreenPoint()), menu_open, dragging))
      Open();
  }
  void ScheduleClose() {
    if (widget_ && widget_->IsActive()) return;
    // Leaving towards the popup keeps it open longer than leaving elsewhere.
    const HoverIntentTiming timing;
    const bool aiming = widget_ && last_inside_ && InAimTriangle(*last_inside_,
        gfx::PointF(display::Screen::Get()->GetCursorScreenPoint()), gfx::RectF(widget_->GetWindowBoundsInScreen()));
    close_timer_.Start(FROM_HERE, aiming ? timing.aim : timing.leave,
        base::BindOnce(&FolderPreviewTitle::Close, weak_.GetWeakPtr()));
  }
  void Close() {
    hover_.Stop(); close_timer_.Stop(); poll_.Stop();
    if (widget_ && !closing_) widget_->Close();
  }
  void Cleanup(uint64_t generation) {
    if (generation != generation_ || !bubble_) return;
    poll_.Stop();
    widget_.reset(); bubble_.reset();
    LastFolderPopupClosed() = base::TimeTicks::Now();
    if (std::exchange(counted_open_, false)) --OpenFolderPopups();
    closed_.Run();
  }
  base::WeakPtr<BrowserWindowInterface> window_;
  const std::string folder_, space_;
  const std::u16string name_;
  FolderOptionsMenu options_;
  base::RepeatingCallback<bool()> row_drag_active_;
  std::optional<gfx::PointF> last_inside_;
  bool counted_open_ = false;
  bool armed_on_move_ = false;
  int layout_waits_ = 0;
  base::RepeatingClosure opened_, closed_;
  PrefChangeRegistrar registrar_;
  base::OneShotTimer hover_, close_timer_;
  base::RepeatingTimer poll_;
  HoverLeaveTracker leave_;
  uint64_t generation_ = 0;
  bool closing_ = false;
  std::unique_ptr<views::BubbleDialogDelegate> bubble_;
  std::unique_ptr<views::Widget> widget_;
  bool collapsed_ = false;
  PageMarks marks_;    // SetMarks
  int sound_end_ = 0;
  std::u16string spoken_name_;
  RowDragGesture drag_;
  base::WeakPtrFactory<FolderPreviewTitle> weak_{this};
};
BEGIN_METADATA(FolderPreviewTitle)
END_METADATA

// The footer's row of Space icons. A sideways swipe (or a mouse wheel) moves
// the row, clamped; the event is handled only when the row moved, and the
// sidebar's Space swipe leaves this area alone (see SwipeHandler).
class SpaceRowScrollView : public views::ScrollView {
  METADATA_HEADER(SpaceRowScrollView, views::ScrollView)
 public:
  SpaceRowScrollView() {
    SetID(kSpaceRowScrollViewID);
    crescent::UseSubtleScrollBars(this);
  }
  void OnScrollEvent(ui::ScrollEvent* event) override {
    if (!contents()) return;
    const float limit = std::max(0, contents()->width() - GetVisibleRect().width());
    const gfx::PointF before = CurrentOffset();
    const float delta = std::abs(event->x_offset()) >= std::abs(event->y_offset()) ? event->x_offset()
                                                                                 : event->y_offset();
    const float x = std::clamp(before.x() - delta, 0.f, limit);
    if (x == before.x()) return;
    SpaceRowScrolledByHand(contents());
    ScrollToOffset(gfx::PointF(x, before.y()));
    event->SetHandled();
    event->StopPropagation();
  }
  void OnGestureEvent(ui::GestureEvent* event) override {
    const gfx::PointF before = CurrentOffset();
    views::ScrollView::OnGestureEvent(event);
    if (contents() && CurrentOffset() != before) SpaceRowScrolledByHand(contents());
  }
#if BUILDFLAG(IS_WIN)
  // Windows sends wheels and touchpads as wheel messages, and a vertical wheel has to move this row too.
  bool OnMouseWheel(const ui::MouseWheelEvent& event) override {
    if (!contents()) return false;
    const float limit = std::max(0, contents()->width() - GetVisibleRect().width());
    const gfx::PointF before = CurrentOffset();
    const float x = std::clamp(before.x() - SidewaysWheelDelta(event.x_offset(), event.y_offset()), 0.f, limit);
    if (x == before.x()) return false;
    SpaceRowScrolledByHand(contents());
    ScrollToOffset(gfx::PointF(x, before.y()));
    return true;
  }
#endif
};
BEGIN_METADATA(SpaceRowScrollView)
END_METADATA

// The sidebar footer. Scrolls over its padding and buttons move the Space row
// too, so a sideways swipe anywhere on the footer scrolls the icons.
static_assert(kSidebarFooterViewID != kSpacesMenuButtonViewId);
// It also gives the sidebar's empty ground its menu, the Space's, as a card of the Spaces page has it: a right click on whatever has no menu of its own
// (under the rows, between them) comes to the footer's parent, which holds the whole column.
class SidebarFooter : public views::View, public views::ContextMenuController {
  METADATA_HEADER(SidebarFooter, views::View)
 public:
  explicit SidebarFooter(BrowserWindowInterface* browser) : window_(browser->GetWeakPtr()) { SetID(kSidebarFooterViewID); }
  ~SidebarFooter() override {
    if (views::View* column = column_.view(); column && column->context_menu_controller() == this) column->set_context_menu_controller(nullptr);
  }
  void AddedToWidget() override {
    views::View::AddedToWidget();
    if (!parent() || parent()->context_menu_controller()) return;
    column_.SetView(parent());
    parent()->set_context_menu_controller(this);
  }
  void ShowContextMenuForViewImpl(views::View* source, const gfx::Point& point, ui::mojom::MenuSourceType) override {
    if (!window_ || !source->GetWidget() || !CanUseSpaces(window_.get())) return;
    // (a button is no ground: "New Tab", "Clear", "+")
    views::View* root = source->GetWidget()->GetRootView();
    gfx::Point at = point;
    views::View::ConvertPointFromScreen(root, &at);
    for (views::View* hit = root->GetEventHandlerForPoint(at); hit && hit != source; hit = hit->parent())
      if (views::AsViewClass<views::Button>(hit)) return;
    ShowSpaceMenu(window_.get(), window_->GetProfile()->GetPath(), ActiveSpace(window_.get()), source, point, /*context_menu=*/true);
  }
  void set_row(SpaceRowScrollView* row) { row_ = row; }
  void OnScrollEvent(ui::ScrollEvent* event) override {
    if (row_) row_->OnScrollEvent(event);
  }
#if BUILDFLAG(IS_WIN)
  bool OnMouseWheel(const ui::MouseWheelEvent& event) override { return row_ && row_->OnMouseWheel(event); }
#endif
 private:
  const base::WeakPtr<BrowserWindowInterface> window_;
  views::ViewTracker column_;
  raw_ptr<SpaceRowScrollView> row_ = nullptr;
};
BEGIN_METADATA(SidebarFooter)
END_METADATA

// The sidebar's empty Favorites area (favorite_tile.h). Laid out by the pinned container over its empty Favorites band (which is also the drop target
// that starts the grid); closing it leaves a small band (see EmptyFavoritesHeight).
class FavoritesHint : public FavoritesHintCard {
  METADATA_HEADER(FavoritesHint, FavoritesHintCard)
 public:
  explicit FavoritesHint(BrowserWindowInterface* browser)
      : FavoritesHintCard(base::BindRepeating(
            [](base::WeakPtr<BrowserWindowInterface> window) {
              if (window) window->GetProfile()->GetPrefs()->SetBoolean(kFavoritesHintDismissedPref, true);
            },
            browser ? browser->GetWeakPtr() : base::WeakPtr<BrowserWindowInterface>())) {
    set_end_padding(GetLayoutConstant(LayoutConstant::kVerticalTabStripHorizontalPadding));
    if (browser) {
      registrar_.Init(browser->GetProfile()->GetPrefs());
      registrar_.Add(kFavoritesHintDismissedPref, base::BindRepeating(&FavoritesHint::Relayout, base::Unretained(this)));
    }
  }
 private:
  void Relayout() {
    // Every window of the Profile: the empty Favorites band shrinks.
    if (parent()) parent()->InvalidateLayout();
  }
  PrefChangeRegistrar registrar_;
};
BEGIN_METADATA(FavoritesHint)
END_METADATA

// The Snoozed section's header, a line like the one between the pinned tabs and Today (crescent/tab_strip_buttons.cc, TodayClearLine): the
// "Snoozed N" fold button at the start, the line after it, and "Wake All" at the right end while the pointer or the keyboard is on the row (the
// same rule as "↓ Clear": crescent/pinned_divider_policy.h, WakeAllShown). The label takes the place the line's start has on Today's, so the
// section costs one row and not two. "Wake All" is hidden, and so out of the keyboard's order, until the pointer comes or the header has the
// focus: Tab then reaches it.
class SnoozedHeaderBar : public views::View, public views::ViewObserver {
  METADATA_HEADER(SnoozedHeaderBar, views::View)

 public:
  SnoozedHeaderBar(views::Button::PressedCallback fold, const std::u16string& label, const std::u16string& fold_name, size_t count,
                   base::RepeatingClosure wake_all)
      : count_(static_cast<int>(count)), wake_all_pressed_(std::move(wake_all)) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    // The pointer moving from the row onto the button is still on the row.
    SetNotifyEnterExitOnChild(true);
    fold_ = AddChildView(std::make_unique<views::LabelButton>(std::move(fold), label));
    fold_->SetTextSubpixelRenderingEnabled(false);
    fold_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    fold_->SetMinSize(gfx::Size(0, 28));
    fold_->GetViewAccessibility().SetName(fold_name);
    // The line is the tab strip's own (the same colour, one pixel), between the label and the button.
    line_ = AddChildView(std::make_unique<views::Separator>());
    line_->SetColorId(kColorTabDividerFrameActive);
    line_->SetProperty(views::kMarginsKey, gfx::Insets::TLBR(0, 2, 0, 4));
    layout->SetFlexForView(line_, 1);
    wake_all_ = AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&SnoozedHeaderBar::WakeAllPressed, base::Unretained(this)), u"Wake All"));
    wake_all_->SetTextSubpixelRenderingEnabled(false);
    wake_all_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    wake_all_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(0, 6)));
    wake_all_->SetEnabledTextColors(ui::ColorVariant(kColorTabForegroundInactiveFrameActive));
    wake_all_->GetViewAccessibility().SetName(u"Wake all snoozed tabs");
    wake_all_->SetTooltipText(u"Wake all snoozed tabs");
    wake_all_->SetVisible(false);
    fold_->AddObserver(this);
    wake_all_->AddObserver(this);
  }
  ~SnoozedHeaderBar() override {
    if (fold_) fold_->RemoveObserver(this);
    if (wake_all_) wake_all_->RemoveObserver(this);
  }
  views::LabelButton* fold() const { return fold_; }
  views::LabelButton* wake_all() const { return wake_all_; }

  void OnMouseEntered(const ui::MouseEvent& event) override {
    views::View::OnMouseEntered(event);
    hovered_ = true;
    Update();
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    views::View::OnMouseExited(event);
    hovered_ = false;
    Update();
  }
  void OnBoundsChanged(const gfx::Rect& previous_bounds) override {
    views::View::OnBoundsChanged(previous_bounds);
    // The room for the button comes and goes with the width.
    if (previous_bounds.width() != width()) Update();
  }
  // views::ViewObserver: the keyboard on the header or on the button counts as on the row. After the focus change has settled: the
  // button is focused as the header is blurred.
  void OnViewFocused(views::View*) override { Update(); }
  void OnViewBlurred(views::View*) override {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&SnoozedHeaderBar::Update, weak_.GetWeakPtr()));
  }
  void OnViewIsDeleting(views::View* observed_view) override {
    observed_view->RemoveObserver(this);
    if (observed_view == fold_) fold_ = nullptr;
    if (observed_view == wake_all_) wake_all_ = nullptr;
  }

 private:
  void Update() {
    if (!fold_ || !wake_all_) return;
    const bool keyboard = fold_->HasFocus() || wake_all_->HasFocus();
    const bool shown = WakeAllShown(hovered_, keyboard, count_, width());
    if (wake_all_->GetVisible() != shown) wake_all_->SetVisible(shown);
  }
  void WakeAllPressed(const ui::Event&) {
    if (wake_all_pressed_) wake_all_pressed_.Run();
  }

  const int count_;
  base::RepeatingClosure wake_all_pressed_;
  raw_ptr<views::LabelButton> fold_ = nullptr;
  raw_ptr<views::Separator> line_ = nullptr;
  raw_ptr<views::LabelButton> wake_all_ = nullptr;
  bool hovered_ = false;
  base::WeakPtrFactory<SnoozedHeaderBar> weak_{this};
};
BEGIN_METADATA(SnoozedHeaderBar)
END_METADATA

// Wake All: every pin of the window's shown Space that is asleep wakes by the same call each row's own wake uses (WakeTab), and goes back to
// the pinned rows (its folder) where a wake puts it. The sidebar is rebuilt once.
void WakeAllSnoozed(base::WeakPtr<BrowserWindowInterface> window) {
  if (!window) return;
  std::vector<base::WeakPtr<tabs::TabInterface>> asleep;
  for (auto* tab : *window->GetTabStripModel())
    if (tab->IsPinned() && !IsFavorite(tab->GetContents()) && IsTabInActiveSpace(window.get(), tab) && IsTabAsleep(tab))
      asleep.push_back(tab->GetWeakPtr());
  PauseSpaceRefresh(true);
  for (const auto& weak : asleep)
    if (weak && IsTabAsleep(weak.get())) WakeTab(weak.get());
  PauseSpaceRefresh(false);
  RefreshSpaces(window.get(), false);
}

// The places of a list's folders as it is drawn, without its sleeping pins (AnchorToShownPins). `list`: "" for the top of the Space, else a folder; `shown`: the pins drawn.
void AnchorAwake(BrowserWindowInterface* browser, const std::string& space, const std::string& list, const std::vector<std::string>& shown, std::vector<OutlinePlacement>& folders) {
  if (std::ranges::all_of(folders, [&](const OutlinePlacement& folder) { return !folder.before_pin || folder.before_pin->empty() || std::ranges::contains(shown, *folder.before_pin); })) return;
  std::vector<std::string> all;
  for (auto* tab : *browser->GetTabStripModel()) {
    if (tab->IsPinned() && !IsFavorite(tab->GetContents()) && SpaceForTab(browser, tab) == space && TabFolder(tab->GetContents()) == list) all.push_back(TabArchiveIdentity(tab->GetContents()));
  }
  AnchorToShownPins(folders, all, shown);
}

class CrescentFolderPanel : public views::View, public views::ViewObserver, public TabStripModelObserver {
  METADATA_HEADER(CrescentFolderPanel, views::View)
  using FolderPins = std::map<std::string, std::vector<tabs::TabInterface*>>;
 public:
  explicit CrescentFolderPanel(BrowserWindowInterface* browser) : window_(browser->GetWeakPtr()) {
    rows_.set_marks_changed(base::BindRepeating(&CrescentFolderPanel::MarksChanged, weak_.GetWeakPtr()));
    SetID(kFoldersPanelID);
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
        gfx::Insets::VH(kSpaceTitleMarginV, kSpaceTitleMarginH), SidebarRowGap()));
    // Arc's Space title row (name, icon, "⋯" Space menu) above the pins.
    title_ = AddChildView(CreateSpaceTitleRow(browser));
    // Imported pins being created (a large library takes a few seconds per
    // Space): a count and a bar, shown only while that runs.
    pin_progress_ = AddChildView(std::make_unique<views::View>());
    pin_progress_->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets::TLBR(2, 8, 6, 8), 4));
    pin_progress_label_ = pin_progress_->AddChildView(std::make_unique<views::Label>());
    pin_progress_label_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    pin_progress_label_->SetSubpixelRenderingEnabled(false);
    pin_progress_label_->SetEnabledColor(kColorTabForegroundInactiveFrameActive);
    pin_progress_bar_ = pin_progress_->AddChildView(std::make_unique<views::ProgressBar>());
    pin_progress_bar_->SetPreferredHeight(3);
    pin_progress_bar_->GetViewAccessibility().SetName(u"Adding imported pins");
    pin_progress_->SetVisible(false);
    browser->GetTabStripModel()->AddObserver(this);
    // The labels count down and a snoozed tab comes due while the browser is open.
    snooze_tick_.Start(FROM_HERE, base::Seconds(20), base::BindRepeating(&CrescentFolderPanel::CheckSnooze, base::Unretained(this)));
    registrar_.Init(browser->GetProfile()->GetPrefs());
    for (const char* key : {kWorkspaceRegistryPref, kSidebarFoldersPref, kFolderPreviews, kImportedLibraryPref})
      registrar_.Add(key, base::BindRepeating(&CrescentFolderPanel::Schedule, base::Unretained(this)));
    // Settings › Appearance › Favorites per row and Dim tabs that aren't
    // loaded (tab_appearance.h): the pinned container around this panel lays
    // the Favorites out and its tabs draw themselves.
    for (const char* key : {kFavoriteColumnsPref, kDimUnloadedPref})
      registrar_.Add(key, base::BindRepeating(&CrescentFolderPanel::TabAppearanceChanged,
                                              base::Unretained(this), key));
    // The rows' height and gap, and the sidebar's edge (tab_appearance.h): read
    // before the first rows are built, and again when Settings changes one.
    bool shared_changed = false;
    applied_metrics_ = ApplySidebarMetrics(browser, /*now_in_front=*/false, &shared_changed);
    // The panel's own layout was made before the Profile's settings were read.
    if (auto* layout = static_cast<views::BoxLayout*>(GetLayoutManager())) layout->set_between_child_spacing(applied_metrics_.row_gap);
    for (const char* key : {kTabScalePref, kTabSpacingPref, kSidebarSidePref})
      registrar_.Add(key, base::BindRepeating(&CrescentFolderPanel::SidebarMetricsChanged, base::Unretained(this)));
    // The metrics are one set for the app: whichever window is in front applies
    // its own Profile's.
    activated_ = browser->RegisterDidBecomeActive(base::BindRepeating(
        [](CrescentFolderPanel* panel, BrowserWindowInterface*) { panel->UpdateSidebarMetrics(/*now_in_front=*/true); },
        base::Unretained(this)));
    Rebuild();
    MaybeStartSidebarBench(browser);
  }
  ~CrescentFolderPanel() override {
    if (window_) window_->GetTabStripModel()->RemoveObserver(this);
  }
  // TabStripModelObserver: opening a snoozed or due pin wakes it, and a pin in a
  // folder remembers when it was last in front (the rule Recently opened).
  void OnTabStripModelChanged(TabStripModel*, const TabStripModelChange& change, const TabStripSelectionChange& selection) override {
    // Only the front or selected rows change: each row says so for itself, the folders are not made again.
    if (change.type() == TabStripModelChange::kSelectionOnly &&
        (selection.active_tab_changed() || selection.selection_changed()))
      SelectionChanged(selection);
    if (!selection.active_tab_changed() || !selection.new_contents) return;
    // A session being restored selects its tabs one after another, and a window is busy settling
    // for its first moments: that is not the person opening a pin.
    const bool settling = base::TimeTicks::Now() - created_ < base::Seconds(3) &&
                          !(selection.reason & TabStripModelObserver::CHANGE_REASON_USER_GESTURE);
    if (settling || g_quiet_activations > 0 || (window_ && SessionRestore::IsRestoring(window_->GetProfile()))) return;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
            [](base::WeakPtr<CrescentFolderPanel> panel, base::WeakPtr<content::WebContents> contents) {
              if (!contents) return;
              auto* tab = tabs::TabInterface::MaybeGetFromContents(contents.get());
              // Only a pin still in front: something else may have taken the window since.
              if (!tab || !tab->IsPinned() || !tab->IsActivated()) return;
              if (SnoozeUntil(contents.get()) != 0) SetSnoozeUntil(tab, 0);
              if (TabFolder(contents.get()).empty()) return;
              StampPinOpened(contents.get());
              if (auto* browser = tab->GetBrowserWindowInterface();
                  panel && browser && RecentRuleAbove(browser, TabFolder(contents.get())))
                panel->Schedule();
            },
            weak_.GetWeakPtr(), selection.new_contents->GetWeakPtr()));
  }
  // The rows of single pins bring themselves up to date: the one in front, the selected ones, titles, loaded or not.
  // The row that shows the pin of tab `handle` (null when its folder is shut or it has none here).
  FolderPinButton* RowOf(int32_t handle) { return rows_.Find(handle); }
  // The bottom of the header kept on top of the list (Favorites and the Space's title), on the screen: it covers the rows scrolled under
  // it. The pinned container's backdrop of that header is there exactly while it is kept on top. None while the list is at its top.
  std::optional<int> HeaderBottomInScreen() const {
    if (parent()) {
      for (const views::View* child : parent()->children())
        if (child->GetVisible() && std::string_view(child->GetClassName()) == "CrescentHeaderBackdrop") return child->GetBoundsInScreen().bottom();
    }
    return std::nullopt;
  }
  void RefreshRows() {
    TabLayoutBatch batch;
    for (const auto& [handle, row] : rows_.rows()) row->UpdateState();
  }
  // Whether `folder`, or one above it, is shut (what a shut folder keeps in view follows the pages in front), or sorted by a rule when
  // `with_rule` (the order follows what the rows say).
  bool FolderChainLooksAtPages(const std::string& folder, bool with_rule) const {
    if (folder.empty() || !window_) return false;
    const auto& data = window_->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref);
    std::string at = folder;
    for (size_t depth = 0; !at.empty() && depth <= kMaxSidebarFolderDepth; ++depth) {
      const auto* record = FindSidebarFolder(data, at);
      if (!record) return false;
      if (IsSidebarFolderCollapsed(*record) || (with_rule && ReadFolderSort(*record) != FolderSort::kManual)) return true;
      const auto* parent = record->FindString("parent_id");
      at = parent ? *parent : std::string();
    }
    return false;
  }
  void SelectionChanged(const TabStripSelectionChange& selection) {
    RefreshRows();
    // A pin coming to the front or leaving it changes what a shut folder above it keeps in view (UpdateKeptTabs); in open folders
    // nothing but the rows' own marks changes.
    auto in_shut_folder = [this](content::WebContents* contents) {
      auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
      return tab && tab->IsPinned() && FolderChainLooksAtPages(TabFolder(contents), /*with_rule=*/false);
    };
    if (SelectionLooksAtFolders(in_shut_folder(selection.old_contents.get()), in_shut_folder(selection.new_contents.get()))) Schedule();
  }
  // A tab's title, address, icon or load state changed. A Today tab has no row here; a pin's row takes the change in
  // place, and the folders are looked at again only where the change can move or show rows: inside a shut folder
  // (what it keeps in view follows the pages' state), or one sorted by what its rows say.
  void TabChanged(tabs::TabInterface* tab) {
    if (!tab || !tab->IsPinned() || IsFavorite(tab->GetContents())) return;
    if (auto* row = rows_.Find(tab->GetHandle().raw_value())) row->UpdateState();
    const std::string folder = TabFolder(tab->GetContents());
    if (TabChangeLooksAtFolders(/*pinned=*/true, /*favorite=*/false, /*in_folder=*/!folder.empty(),
                                FolderChainLooksAtPages(folder, /*with_rule=*/true)))
      Schedule();
  }
  // What the snooze labels say now; the sidebar is built again when it changes.
  void CheckSnooze() {
  TRACE_EVENT0("views", "Crescent.FolderPanel.CheckSnooze");
    auto* browser = window_.get();
    if (!browser || !CanUseFolders(browser)) return;
    const int64_t now = NowMs();
    std::string signature;
    for (auto* tab : *browser->GetTabStripModel()) {
      const int64_t until = SnoozeUntil(tab->GetContents());
      if (until != 0) signature += TabArchiveIdentity(tab->GetContents()) + base::UTF16ToUTF8(SnoozeChipText(until, now)) + "|";
    }
    ArmDueTimer();
    if (signature == snooze_signature_) return;
    snooze_signature_ = std::move(signature);
    // A pin that came due shows the attention dot: its tab reads its data again.
    for (auto* tab : *browser->GetTabStripModel())
      if (SnoozeUntil(tab->GetContents()) != 0) tab->GetContents()->NotifyNavigationStateChanged(content::INVALIDATE_TYPE_TAB);
    RefreshSpaces(browser, false);
  }
  // A pin that comes due is noticed when its time comes, not at the next tick.
  void ArmDueTimer() {
    auto* browser = window_.get();
    if (!browser) return;
    const int64_t now = NowMs();
    int64_t next = 0;
    for (auto* tab : *browser->GetTabStripModel()) {
      const int64_t until = SnoozeUntil(tab->GetContents());
      if (until > now && (next == 0 || until < next)) next = until;
    }
    if (next == 0) {
      due_timer_.Stop();
      return;
    }
    due_timer_.Start(FROM_HERE, base::Milliseconds(std::clamp<int64_t>(next - now + 250, 250, 60000)),
                     base::BindOnce(&CrescentFolderPanel::CheckSnooze, base::Unretained(this)));
  }
  views::View* snoozed_block() {
    auto* view = snoozed_.view();
    return view && view->GetVisible() && !view->children().empty() ? view : nullptr;
  }
  // Settings > Appearance chose another row size, spacing or edge, or another
  // Profile's window came to the front: this window's Profile decides the
  // metrics. Rows made with other ones are made again and every view in the
  // window measures itself again. Another window of the same Profile does the
  // same when it is told: each panel remembers what it built its rows with.
  // Only the window in front (or one of its Profile) changes the shared metrics; a
  // window of another Profile builds its rows with its own and leaves them alone.
  void SidebarMetricsChanged() { UpdateSidebarMetrics(/*now_in_front=*/false); }
  void UpdateSidebarMetrics(bool now_in_front) {
    if (!window_) return;
    bool shared_changed = false;
    const SidebarMetrics own = ApplySidebarMetrics(window_.get(), now_in_front, &shared_changed);
    const bool rows_stale = !(applied_metrics_ == own);
    if (!shared_changed && !rows_stale) return;
    if (rows_stale) {
      // A menu, a preview or a drag is using a row: it is made again after.
      if (open_surfaces_) {
        metrics_deferred_ = true;
        deferred_rebuild_ = true;
        return;
      }
      metrics_deferred_ = false;
      applied_metrics_ = own;
      // The folder and pin rows were sized when they were made: they are made again.
      if (auto* layout = static_cast<views::BoxLayout*>(GetLayoutManager())) layout->set_between_child_spacing(own.row_gap);
      RemoveBlocks({});
      block_order_.clear();
      Rebuild();
    }
    if (GetWidget() && GetWidget()->GetRootView()) InvalidateWholeTree(GetWidget()->GetRootView());
  }
  void TabAppearanceChanged(const char* key) {
    if (parent()) parent()->InvalidateLayout();
    // Tabs pick their opacity when their colours update: a theme refresh of
    // this window's views.
    if (std::string_view(key) == kDimUnloadedPref && GetWidget()) GetWidget()->ThemeChanged();
  }
  void Schedule() {
    if (queued_) return;
    queued_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&CrescentFolderPanel::Rebuild, weak_.GetWeakPtr()));
  }
  // A shut folder shows what the pins it hides do (Rebuild asks them).
  void MarksChanged() {
    if (std::ranges::any_of(Titles(), [](const auto* title) { return title->collapsed(); })) Schedule();
  }
  // What the shut folders of a Space keep in view, for a card of the Spaces page: the sidebar's own memory of it (also of a Space it is not showing).
  KeptTabs KeptInView(const SidebarFolderChildren& children, const FolderPins& pins) {
    return window_ ? UpdateKeptTabs(window_.get(), children, pins) : KeptTabs();
  }
  // The pinned container lays these out among its loose rows.
  std::vector<std::vector<views::View*>> PlaceBlocks(const std::vector<std::string>& rows) {
    std::vector<OutlinePlacement> placements;
    std::vector<views::View*> views;
    for (const auto& id : block_order_) {
      const auto it = blocks_.find(id);
      if (it == blocks_.end() || !it->second.view.view()) continue;
      placements.push_back(it->second.placement);
      views.push_back(it->second.view.view());
    }
    if (window_) AnchorAwake(window_.get(), ActiveSpace(window_.get()), "", rows, placements);
    const auto at = PlaceFolders(rows, placements, /*unplaced_first=*/true);
    std::vector<std::vector<views::View*>> out(rows.size() + 1);
    for (size_t i = 0; i < views.size(); ++i) {
      out[at[i]].push_back(views[i]);
      // For a row dragged past it (KeepsStillOverFolder).
      const auto& anchor = placements[i].before_pin;
      views[i]->SetProperty(kHoldsPlaceKey, anchor && std::ranges::find(rows, *anchor) != rows.end());
    }
    return out;
  }
  views::View* imported_block() {
    auto* view = imported_.view();
    return view && !view->children().empty() ? view : nullptr;
  }
  // Whether a folder that isn't built (one far from view, see ShouldBuildFolder) lies between two
  // heights of `root`: its pins have no rows to be read there.
  bool HasUnbuiltFolderBetween(views::View* root, int top, int bottom) {
    const auto* prefs = window_ ? window_->GetProfile()->GetPrefs() : nullptr;
    for (auto& [id, block] : blocks_) {
      views::View* view = block.view.view();
      if (block.built || !view || !view->GetVisible() || !view->height()) continue;
      // A collapsed folder is only its header: it has no rows to read.
      if (prefs) {
        const auto* record = FindSidebarFolder(prefs->GetDict(kSidebarFoldersPref), id);
        if (record && IsSidebarFolderCollapsed(*record)) continue;
      }
      const int y = views::View::ConvertPointToTarget(view, root, gfx::Point()).y();
      if (y + view->height() > top && y < bottom) return true;
    }
    return false;
  }
  // While a row is dragged, its rows stay as they are (rebuilt afterwards).
  // A row drag holds every built row until the drop (see BuildIncoming).
  void HoldRows() {
    ++drag_holds_;
    MenuOpened();
  }
  void ReleaseRows() {
    if (drag_holds_ > 0) --drag_holds_;
    MenuClosed();
  }
  // The panel is built before the strip is put in the sidebar's list scroller: once it is, the band is the list's.
  void AddedToWidget() override {
    views::View::AddedToWidget();
    WatchScroll();
    ScheduleBand();
#if BUILDFLAG(IS_WIN)
    KeepDoubleClicksToTitleBar(GetWidget());  // (the window has a sidebar: crescent/row_rename.h)
#endif
  }
  void ViewHierarchyChanged(const views::ViewHierarchyChangedDetails& details) override {
    views::View::ViewHierarchyChanged(details);
    // The folder views live beside the panel, so they need its parent.
    if (details.is_add && details.child == this) Schedule();
  }
 private:
  // One top-level folder's view in the pinned container, and what it showed
  // when it was built: it is rebuilt only when that changes.
  struct Block {
    views::ViewTracker view;
    std::string key;
    OutlinePlacement placement;
    bool built = false;  // Its rows exist; otherwise an empty placeholder.
  };
  void Rebuild() {
  TRACE_EVENT0("views", "Crescent.FolderPanel.Rebuild");
    queued_ = false;
    // The rows are sized with this window's own metrics, also while another Profile's window is in front.
    ScopedSidebarMetrics own_metrics(applied_metrics_);
    // The tab strip's layouts calculate their target once, at the end, not for each view put in or changed (TabLayoutBatch). Declared after the metrics so that
    // it closes first: that calculation reads the row gap, and it is this window's.
    TabLayoutBatch batch;
    // The menu runner is owned by a row. Keep that row alive until the menu
    // finishes; unrelated title/loading notifications may arrive meanwhile.
    for (auto* title : Titles()) title->ValidatePreview();
    if (open_surfaces_) {
      deferred_rebuild_ = true;
      if (open_surfaces_ == drag_holds_) BuildIncoming();
      return;
    }
    std::string focused_folder, hovered_folder;
    std::optional<base::TimeTicks> hover_deadline;
    views::ViewTracker hovered_title;
    for (auto* title : Titles()) {
      if (auto* manager = GetFocusManager(); manager && title == manager->GetFocusedView())
        focused_folder = title->folder_id();
      // Only a hover actually waiting to open carries over, with its deadline.
      if (!hover_deadline && (hover_deadline = title->PendingHoverDeadline())) {
        hovered_folder = title->folder_id();
        hovered_title.SetView(title);
      }
    }
    auto* browser = window_.get();
    const bool available = CanUseFolders(browser);
    SetVisible(browser && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL && !browser->GetProfile()->IsOffTheRecord());
    UpdateSpaceTitleRow(title_);
    UpdatePinProgress();
    if (!parent()) return;  // Scheduled again once it is in the pinned container.
    if (!available || !CanUseSpaces(browser)) {
      RemoveBlocks({});
      block_order_.clear();
      parent()->InvalidateLayout();
      return;
    }
    const auto& data = browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref);
    const auto active_space = ActiveSpace(browser);
    const auto children = IndexSidebarFolderChildren(data, active_space);
    FolderPins pins;
    SpaceTags tags(browser);
    for (auto* tab : *browser->GetTabStripModel())
      // Favorites never list in a folder, even if an older build left one there.
      if (tab->IsPinned() && !IsFavorite(tab->GetContents()) && tags.Of(tab) == active_space &&
          !IsTabAsleep(tab))
        pins[TabFolder(tab->GetContents())].push_back(tab);
    const auto kept_tabs = UpdateKeptTabs(browser, children, pins);
    std::set<std::string> folder_ids;
    for (const auto& [folder_id, record] : IndexSidebarFolders(data)) folder_ids.insert(folder_id);
    keeper_.Retain(folder_ids);
    WatchScroll();
    const VisibleBand band = CurrentBand();
    // Only the folders whose rows changed are built again; a page's title or
    // a pin in another folder leaves the rest of the sidebar as it is.
    block_order_.clear();
    std::set<std::string> live;
    // Whether anything the list is made of changed: the views above this panel lay out again only then.
    bool changed = false;
    if (const auto top = children.find(""); top != children.end()) {
      // The folders of the Space that was shown go first, so that a new folder is put in where it belongs (a Space switch used to put
      // each one in at the front and then move every one of them into place).
      for (const auto* record : top->second) live.insert(*record->FindString("id"));
      changed |= RemoveBlocks(live);
      for (const auto* record : top->second) {
        const auto& id = *record->FindString("id");
        block_order_.push_back(id);
        auto& block = blocks_[id];
        block.placement = ReadOutlinePlacement(*record);
        views::View* view = block.view.view();
        if (!view) {
          changed = true;
          auto fresh = std::make_unique<SidebarFolderSection>();
          // The same side margins the panel gives its title row.
          fresh->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
              gfx::Insets::VH(0, 8)));
          // The folders before this one are already right after the panel, in order.
          view = parent()->AddChildViewAt(std::move(fresh), std::min(*parent()->GetIndexOf(this) + block_order_.size(), parent()->children().size()));
          block.view.SetView(view);
          block_observations_.AddObservation(view);
          block.built = false;
          block.key.clear();
        }
        // Far from what the sidebar shows, a folder is an empty placeholder
        // of its last height (sidebar_visible_band.h).
        const bool build = !view->height() || ShouldBuildFolder(block.built, view->y(), view->bounds().bottom(),
                                                                 band, IsHeld(view));
        if (!build) {
          if (block.built) {
            changed = true;
            const int height = view->height();
            view->RemoveAllChildViews();
            view->SetPreferredSize(gfx::Size(0, height));
            block.built = false;
            block.key.clear();
          }
          continue;
        }
        auto key = BlockKey(browser, children, pins, kept_tabs, *record);
        if (block.built && block.key == key) continue;
        changed = true;
        view->RemoveAllChildViews();
        view->SetPreferredSize(std::nullopt);
        AppendFolder(view, browser, children, pins, kept_tabs, *record, 0);
        Grayscale(view);
        block.built = true;
        block.key = std::move(key);
      }
    }
    changed |= RemoveBlocks(live);  // (those of the Space shown before are gone already when it has folders)
    // Keyboard and accessibility order: the folders right after the panel.
    size_t index = *parent()->GetIndexOf(this) + 1;
    for (const auto& id : block_order_)
      if (auto* view = blocks_[id].view.view()) {
        if (parent()->GetIndexOf(view) != index) {
          parent()->ReorderChildView(view, index);
          changed = true;
        }
        ++index;
      }
    RefreshRows();
    for (auto* title : Titles())
      if (title->collapsed()) title->SetMarks(FolderMarks(children, pins, kept_tabs, title->folder_id()));
    changed |= UpdateSnoozed(browser);
    changed |= UpdateImportedPages(browser);
    if (!hovered_folder.empty() && !hovered_title.view())
      for (auto* title : Titles())
        if (title->folder_id() == hovered_folder) { title->ResumeHover(*hover_deadline); break; }
    // A preference update replaces rows. Return keyboard focus to the same
    // disclosure, or its nearest visible ancestor if another window collapsed it.
    for (size_t depth = 0; !focused_folder.empty() && depth <= kMaxSidebarFolderDepth; ++depth) {
      auto titles = Titles();
      if (const auto it = std::ranges::find_if(titles, [&](auto* t) { return t->folder_id() == focused_folder; });
          it != titles.end()) {
        (*it)->RequestFocus();
        break;
      }
      const auto* record = FindSidebarFolder(data, focused_folder);
      focused_folder = record ? *record->FindString("parent_id") : "";
    }
    if (changed) parent()->InvalidateLayout();
  }
  // During a row drag: the placeholders the drag has scrolled into view get
  // their rows, so the drop can land in them. Nothing built is torn down or
  // rebuilt (the dragged row is in one of them); the full rebuild waits for
  // the drop.
  void BuildIncoming() {
  TRACE_EVENT0("views", "Crescent.FolderPanel.BuildIncoming");
    auto* browser = window_.get();
    if (!parent() || !CanUseFolders(browser) || !CanUseSpaces(browser)) return;
    const VisibleBand band = CurrentBand();
    std::vector<std::string> incoming;
    for (const auto& id : block_order_) {
      const auto& block = blocks_[id];
      const views::View* view = block.view.view();
      if (view && !block.built && view->height() &&
          ShouldBuildFolder(false, view->y(), view->bounds().bottom(), band, false))
        incoming.push_back(id);
    }
    if (incoming.empty()) return;
    const auto& data = browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref);
    const auto active_space = ActiveSpace(browser);
    const auto children = IndexSidebarFolderChildren(data, active_space);
    const auto top = children.find("");
    if (top == children.end()) return;
    FolderPins pins;
    SpaceTags tags(browser);
    for (auto* tab : *browser->GetTabStripModel())
      if (tab->IsPinned() && !IsFavorite(tab->GetContents()) && tags.Of(tab) == active_space &&
          !IsTabAsleep(tab))
        pins[TabFolder(tab->GetContents())].push_back(tab);
    const auto kept_tabs = UpdateKeptTabs(browser, children, pins);
    for (const auto& id : incoming) {
      const auto record = std::ranges::find_if(top->second, [&](const auto* r) { return *r->FindString("id") == id; });
      auto& block = blocks_[id];
      views::View* view = block.view.view();
      if (record == top->second.end() || !view) continue;
      view->RemoveAllChildViews();
      view->SetPreferredSize(std::nullopt);
      AppendFolder(view, browser, children, pins, kept_tabs, **record, 0);
      Grayscale(view);
      block.built = true;
      block.key = BlockKey(browser, children, pins, kept_tabs, **record);
    }
    parent()->InvalidateLayout();
  }
  // Everything a top-level folder's rows show, so an unchanged folder keeps
  // its views.
  std::string BlockKey(BrowserWindowInterface* browser, const SidebarFolderChildren& children,
      const FolderPins& pins, const KeptTabs& kept_tabs, const base::DictValue& record) {
  TRACE_EVENT0("views", "Crescent.FolderPanel.BlockKey");
    std::string key;
    // The structure: the folders (name, shut or open, rule, place), the pins in them in their order, the pages of a split
    // view. What a single pin's row shows (title, address, being in front or selected, loaded or not, open in another
    // window) is not in it: its row brings that up to date itself (FolderPinButton::UpdateState), so a click or a page's
    // title does not make the folder's rows again.
    // Under a rule the order follows what the rows say, so there they are part of it.
    bool sorted = false;
    {
      std::vector<const base::DictValue*> look{&record};
      for (size_t guard = 0; !look.empty() && guard <= kMaxSidebarFolders; ++guard) {
        const auto* folder = look.back();
        look.pop_back();
        sorted = sorted || ReadFolderSort(*folder) != FolderSort::kManual;
        if (const auto it = children.find(*folder->FindString("id")); it != children.end())
          for (const auto* child : it->second) look.push_back(child);
      }
    }
    std::vector<const base::DictValue*> stack{&record};
    for (size_t guard = 0; !stack.empty() && guard <= kMaxSidebarFolders; ++guard) {
      const auto* folder = stack.back();
      stack.pop_back();
      const auto& id = *folder->FindString("id");
      key += "|F" + id + ":" + *folder->FindString("name") + (IsSidebarFolderCollapsed(*folder) ? ":c" : ":o") +
             ":S" + FolderSortId(ReadFolderSort(*folder)) + (ReadFoldersFirst(*folder) ? "f" : "m");
      const auto placement = ReadOutlinePlacement(*folder);
      key += ":" + placement.before_pin.value_or("~") + ":" + base::NumberToString(placement.slot.value_or(-1));
      if (const auto it = kept_tabs.find(id); it != kept_tabs.end())
        for (const int32_t tab : it->second) key += ":k" + base::NumberToString(tab);
      if (const auto it = pins.find(id); it != pins.end()) for (auto* tab : it->second) {
        key += "|P" + base::NumberToString(tab->GetHandle().raw_value()) + ":" +
               TabArchiveIdentity(tab->GetContents()) + ":" +
               (tab->GetSplit() ? tab->GetSplit()->ToString() : std::string()) +
               (tab->IsSplit() && IsStashed(tab->GetContents()) ? ":closed" : "") + (IsTabDue(tab) ? ":due" : "");
        if (BlockKeyHoldsRowText(tab->IsSplit(), sorted)) {
          key += ":" + base::UTF16ToUTF8(PinLabel(tab)) + ":" +
                 (IsStashed(tab->GetContents()) ? SavedURL(tab->GetContents()) : tab->GetContents()->GetVisibleURL()).spec() +
                 ":t" + base::NumberToString(PinOpenedMs(tab->GetContents())) + "," + base::NumberToString(PinAddedMs(tab->GetContents()));
        }
        if (tab->IsSplit()) {
          // A split view's row is drawn whole behind its pages: it is made again with what they show.
          key += ":b" + base::NumberToString(static_cast<int>(PinRowButtonOf(tab))) + (tab->IsActivated() ? ":a" : "") +
                 (tab->IsSelected() ? ":s" : "");
        }
      }
      if (const auto it = children.find(id); it != children.end())
        for (const auto* child : it->second) stack.push_back(child);
    }
    return key;
  }
  // The tabs with a row in view in `folder`, which is shut: what the outermost shut folder round it keeps (AppendFolder's filter).
  const std::set<int32_t>* InViewUnder(const std::string& folder, const KeptTabs& kept_tabs) const {
    const auto& data = window_->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref);
    std::string at = folder, outermost = folder;
    for (size_t depth = 0; !at.empty() && depth <= kMaxSidebarFolderDepth; ++depth) {
      const auto* record = FindSidebarFolder(data, at);
      if (!record) break;
      if (IsSidebarFolderCollapsed(*record)) outermost = at;
      const auto* parent = record->FindString("parent_id");
      at = parent ? *parent : std::string();
    }
    const auto kept = kept_tabs.find(outermost);
    return kept == kept_tabs.end() ? nullptr : &kept->second;
  }
  // What the row of the shut folder `id` shows: of the pins in it that no other row in view shows (MarksOutOfView). One that is due is said with its words alone ("n due").
  PageMarks FolderMarks(const SidebarFolderChildren& children, const FolderPins& pins, const KeptTabs& kept_tabs, const std::string& id) const {
    const std::set<int32_t>* shown = InViewUnder(id, kept_tabs);
    std::vector<RowInFolder> inside;
    // Adds what is in `folder`; answers whether any of it is in view.
    auto add = [&](auto& self, const std::string& folder, size_t depth) -> bool {
      bool any = false;
      if (depth > kMaxSidebarFolderDepth + 1) return any;
      if (const auto it = pins.find(folder); it != pins.end())
        for (auto* tab : it->second) {
          // (a split view is one row: in view with any of its pages)
          const bool in_view = shown && std::ranges::any_of(it->second, [&](auto* page) {
            return (page == tab || (tab->GetSplit() && page->GetSplit() == tab->GetSplit())) && shown->contains(page->GetHandle().raw_value());
          });
          any |= in_view;
          inside.push_back({.depth = depth, .speaks = in_view, .marks = IsTabDue(tab) ? PageMarks() : PageMarksOf(tab)});
        }
      if (const auto it = children.find(folder); it != children.end())
        for (const auto* child : it->second) {
          const size_t at = inside.size();
          inside.push_back({.depth = depth, .folder = true});
          const bool in_view = self(self, *child->FindString("id"), depth + 1);
          inside[at].speaks = in_view && IsSidebarFolderCollapsed(*child);
          any |= in_view;
        }
      return any;
    };
    add(add, id, 1);
    return MarksOutOfView(inside, static_cast<int>(tabs::TabAlert::kAudioPlaying));
  }
  // Tabs that are due in the folder and every folder inside it.
  size_t DueInFolder(const SidebarFolderChildren& children, const FolderPins& pins, const std::string& id) const {
    size_t due = 0;
    std::vector<std::string> stack{id};
    for (size_t guard = 0; !stack.empty() && guard <= kMaxSidebarFolders; ++guard) {
      const std::string at = stack.back();
      stack.pop_back();
      if (const auto it = pins.find(at); it != pins.end())
        for (auto* tab : it->second) due += IsTabDue(tab) ? 1 : 0;
      if (const auto it = children.find(at); it != children.end())
        for (const auto* child : it->second) stack.push_back(*child->FindString("id"));
    }
    return due;
  }
  // The pinned section scrolls; folders far from view are released.
  void WatchScroll() {
    views::ScrollView* scroll = nullptr;
    for (views::View* view = parent(); view && !scroll; view = view->parent())
      scroll = views::AsViewClass<views::ScrollView>(view);
    // The sidebar's one list scroller scrolls it (and says what shows of it); the pinned section's own scroll view is as tall as the whole section.
    if (scroll) if (auto* list = SidebarListScrollOf(scroll)) scroll = list;
    if (scroll == scroll_.view()) return;
    scroll_.SetView(scroll);
    scrolled_ = scroll ? scroll->AddContentsScrolledCallback(base::BindRepeating(
                             &CrescentFolderPanel::ScheduleBand, base::Unretained(this)))
                       : base::CallbackListSubscription();
  }
  VisibleBand CurrentBand() {
    auto* scroll = views::AsViewClass<views::ScrollView>(scroll_.view());
    if (!scroll || !scroll->contents() || !parent()) return {};
    const gfx::Rect visible =
        views::View::ConvertRectToTarget(scroll->contents(), parent(), scroll->GetVisibleRect());
    return {visible.y(), visible.height()};
  }
  // Something in the folder is in use: keyboard focus or a popup it opened.
  bool IsHeld(views::View* view) {
    auto* manager = GetFocusManager();
    return open_surfaces_ > 0 || (manager && manager->GetFocusedView() && view->Contains(manager->GetFocusedView()));
  }
  // After a scroll or a layout: build or release only when a folder crosses
  // the band.
  void ScheduleBand() {
    if (band_queued_) return;
    band_queued_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&CrescentFolderPanel::CheckBand, weak_.GetWeakPtr()));
  }
  void CheckBand() {
  TRACE_EVENT0("views", "Crescent.FolderPanel.CheckBand");
    band_queued_ = false;
    const VisibleBand band = CurrentBand();
    for (auto& [id, block] : blocks_) {
      views::View* view = block.view.view();
      if (!view || !view->height()) continue;
      if (ShouldBuildFolder(block.built, view->y(), view->bounds().bottom(), band, IsHeld(view)) != block.built) {
        Schedule();
        return;
      }
    }
  }
  // views::ViewObserver: a folder moved or resized (the section was laid out).
  void OnViewBoundsChanged(views::View*) override { ScheduleBand(); }
  void OnViewIsDeleting(views::View* view) override { block_observations_.RemoveObservation(view); }
  // Whether it removed one.
  bool RemoveBlocks(const std::set<std::string>& keep) {
    bool removed = false;
    for (auto it = blocks_.begin(); it != blocks_.end();) {
      if (keep.contains(it->first)) { ++it; continue; }
      if (auto* view = it->second.view.view(); view && view->parent()) view->parent()->RemoveChildViewT(view);
      it = blocks_.erase(it);
      removed = true;
    }
    return removed;
  }
  // The Snoozed section: the Space's sleeping pins, soonest first, each with its
  // folder underneath and the time it has left.
  // Whether the section changed.
  bool UpdateSnoozed(BrowserWindowInterface* browser) {
  TRACE_EVENT0("views", "Crescent.FolderPanel.UpdateSnoozed");
    views::View* block = snoozed_.view();
    if (!block) {
      auto fresh = std::make_unique<views::View>();
      fresh->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
          gfx::Insets::VH(0, 8), SidebarRowGap()));
      block = parent()->AddChildView(std::move(fresh));
      snoozed_.SetView(block);
    }
    // Kept across rebuilds: the gap follows Settings > Appearance > Tab spacing.
    if (auto* layout = static_cast<views::BoxLayout*>(block->GetLayoutManager())) layout->set_between_child_spacing(SidebarRowGap());
    const auto active_space = ActiveSpace(browser);
    const int64_t now = NowMs();
    std::vector<SnoozedTab> order;
    std::map<std::string, tabs::TabInterface*> by_id;
    SpaceTags tags(browser);
    // Every sleeping pin of the window, whatever its Space: the All Snoozed panel lists them all.
    std::string all_sleeping;
    for (auto* tab : *browser->GetTabStripModel()) {
      if (!tab->IsPinned() || IsFavorite(tab->GetContents()) || !IsTabAsleep(tab)) continue;
      const std::string id = TabArchiveIdentity(tab->GetContents());
      all_sleeping += id + ":" + base::NumberToString(SnoozeUntil(tab->GetContents())) + ":" + base::UTF16ToUTF8(PinLabel(tab)) + "|";
      if (tags.Of(tab) != active_space) continue;
      by_id[id] = tab;
      order.push_back({id, PinLabel(tab), SnoozeUntil(tab->GetContents())});
    }
    SortSnoozed(order);
    ArmDueTimer();
    const bool usable = !order.empty() && CanUseFolders(browser);
    const auto& data = browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref);
    const auto folders = usable ? IndexSidebarFolders(data) : SidebarFolderIndex();
    // Every pass of Rebuild comes here: the section is made again only when what it shows changed (the pins, their titles,
    // the countdowns, where they live, shut or open, the rows' size and gap).
    std::string signature = std::string(usable ? "u" : "n") + (snoozed_collapsed_ ? "c" : "o") + base::NumberToString(SidebarRowGap()) +
                            "," + base::NumberToString(RowHeight());
    if (usable) {
      for (const auto& item : order) {
        const std::string folder = TabFolder(by_id[item.id]->GetContents());
        signature += "|" + item.id + ":" + base::UTF16ToUTF8(item.title) + ":" + base::UTF16ToUTF8(SnoozeChipText(item.until_ms, now)) +
                     ":" + folder + ":" + base::UTF16ToUTF8(folder.empty() ? u"" : SidebarFolderPath(folders, folder));
      }
    }
    // The panel, when it is open, lists the same pins (and those of the other Spaces): told when one of them changed (looking for the
    // panel walks the window's views).
    if (all_sleeping != all_sleeping_signature_) {
      all_sleeping_signature_ = std::move(all_sleeping);
      RefreshAllSnoozed(browser);
    }
    if (signature == snoozed_signature_) return false;
    snoozed_signature_ = std::move(signature);
    // The countdown replaces these views. Keep the keyboard on the same pin
    // (and on its wake button if Tab had taken it there).
    base::WeakPtr<tabs::TabInterface> focused_pin;
    bool on_wake_button = false;
    auto* focus_manager = block->GetFocusManager();
    auto* focused = focus_manager ? focus_manager->GetFocusedView() : nullptr;
    if (focused && block->Contains(focused)) {
      for (auto* view = focused; view != block; view = view->parent()) {
        if (auto* pin = views::AsViewClass<FolderPinButton>(view); pin && pin->tab()) {
          focused_pin = pin->tab()->GetWeakPtr();
          on_wake_button = view != focused;
          break;
        }
      }
    }
    block->RemoveAllChildViews();
    if (!usable) {
      block->SetVisible(false);
      return true;
    }
    // The header folds the section and is a line like Today's with "Wake All" at its right end (SnoozedHeaderBar). All Snoozed, the Library's
    // list of every pin asleep in every Space, is opened from the Library, the command bar and the Space menu, not from here.
    block->AddChildView(std::make_unique<SnoozedHeaderBar>(
        base::BindRepeating(&CrescentFolderPanel::ToggleSnoozedSection, weak_.GetWeakPtr()),
        (snoozed_collapsed_ ? u"▸ Snoozed  " : u"▾ Snoozed  ") + base::NumberToString16(order.size()),
        u"Snoozed tabs, " + base::NumberToString16(order.size()), order.size(),
        base::BindRepeating(&WakeAllSnoozed, browser->GetWeakPtr())));
    if (!snoozed_collapsed_) {
      for (const auto& item : order) {
        auto* tab = by_id[item.id];
        auto* row = block->AddChildView(std::make_unique<FolderPinButton>(browser, tab, item.title));
        row->SetSnoozeIndicator(SnoozeChipText(item.until_ms, now), /*sleeping=*/true);
        if (tab == focused_pin.get()) row->RestoreSnoozedFocus(on_wake_button);
        // Where the pin wakes to: the folder's name under the row. A pin that wakes to the top level has no second line.
        const std::string folder = TabFolder(tab->GetContents());
        const std::u16string home = folder.empty() ? std::u16string() : SidebarFolderPath(folders, folder);
        if (home.empty()) continue;
        auto* where = block->AddChildView(std::make_unique<views::Label>(home));
        where->SetFontList(gfx::FontList().DeriveWithSizeDelta(-2));
        where->SetEnabledColor(kColorTabForegroundInactiveFrameActive);
        where->SetHorizontalAlignment(gfx::ALIGN_LEFT);
        where->SetSubpixelRenderingEnabled(false);
        where->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(0, 30, 2, 0)));
      }
    }
    Grayscale(block);
    block->SetVisible(true);
    return true;
  }
  void ToggleSnoozedSection() {
    snoozed_collapsed_ = !snoozed_collapsed_;
    Schedule();
  }
  // Whether the section changed.
  bool UpdateImportedPages(BrowserWindowInterface* browser) {
  TRACE_EVENT0("views", "Crescent.FolderPanel.UpdateImportedPages");
    views::View* block = imported_.view();
    bool changed = false;
    if (!block) {
      changed = true;
      auto fresh = std::make_unique<views::View>();
      fresh->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
          gfx::Insets::VH(0, 8), SidebarRowGap()));
      block = parent()->AddChildView(std::move(fresh));
      imported_.SetView(block);
    }
    // Kept across rebuilds: the gap follows Settings > Appearance > Tab spacing.
    if (auto* layout = static_cast<views::BoxLayout*>(block->GetLayoutManager())) layout->set_between_child_spacing(SidebarRowGap());
    // A Profile with no imported pages (an empty section stays empty) changes nothing.
    changed |= !block->children().empty();
    block->RemoveAllChildViews();
    AppendImportedPages(block, browser,
        base::BindRepeating(&CrescentFolderPanel::MenuOpened, weak_.GetWeakPtr()),
        base::BindRepeating(&CrescentFolderPanel::MenuClosed, weak_.GetWeakPtr()));
    Grayscale(block);
    changed |= !block->children().empty();
    block->SetVisible(!block->children().empty());
    return changed;
  }
  // The folders' disclosure rows, in every block.
  std::vector<FolderPreviewTitle*> Titles() {
  TRACE_EVENT0("views", "Crescent.FolderPanel.Titles");
    std::vector<FolderPreviewTitle*> out;
    std::function<void(views::View*)> walk = [&](views::View* view) {
      if (auto* title = views::AsViewClass<FolderPreviewTitle>(view)) out.push_back(title);
      for (views::View* child : view->children()) walk(child);
    };
    for (auto& [id, block] : blocks_) if (auto* view = block.view.view()) walk(view);
    return out;
  }
  // The pinned section paints straight onto the sidebar's translucent layer,
  // which cannot host subpixel-antialiased text.
  static void Grayscale(views::View* view) {
    if (auto* label = views::AsViewClass<views::Label>(view)) label->SetSubpixelRenderingEnabled(false);
    if (auto* button = views::AsViewClass<views::LabelButton>(view)) button->SetTextSubpixelRenderingEnabled(false);
    for (views::View* child : view->children()) Grayscale(child);
  }
  void UpdatePinProgress() {
    const auto progress = window_ ? ImportedPinsInProgress(window_.get()) : std::nullopt;
    pin_progress_->SetVisible(progress.has_value());
    if (!progress) return;
    pin_progress_label_->SetText(u"Adding imported pins · " + base::NumberToString16(progress->created) +
                                 u" of " + base::NumberToString16(progress->total));
    pin_progress_bar_->SetValue(static_cast<double>(progress->created) / static_cast<double>(progress->total));
  }
  void MenuOpened() { ++open_surfaces_; }
  void MenuClosed() {
    if (open_surfaces_ > 0) --open_surfaces_;
    if (open_surfaces_) return;
    // A change of metrics and a rebuild of the content that waited are separate: either may be pending
    // without the other (the size may have changed back meanwhile).
    if (std::exchange(metrics_deferred_, false)) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
          base::BindOnce(&CrescentFolderPanel::SidebarMetricsChanged, weak_.GetWeakPtr()));
    }
    if (std::exchange(deferred_rebuild_, false)) Schedule();
  }
  // The pins of `id` and of every folder below it.
  // Whether a pin shows a live page: not stashed, not discarded, and not a
  // session-restored tab still waiting for its first load.
  static bool HasLivePage(tabs::TabInterface* tab) {
    auto* contents = tab->GetContents();
    return contents && !IsPinUnloaded(tab) && !contents->WasDiscarded() &&
           !contents->GetController().NeedsReload();
  }
  static void CollectMembers(BrowserWindowInterface* browser, const SidebarFolderChildren& children,
      const FolderPins& pins, const std::string& id, size_t depth, std::vector<FolderMember>& members) {
    if (depth > kMaxSidebarFolderDepth) return;
    if (const auto it = pins.find(id); it != pins.end()) for (auto* tab : it->second)
      members.push_back({tab->GetHandle().raw_value(), browser->GetTabStripModel()->GetActiveTab() == tab,
                         HasLivePage(tab)});
    if (const auto it = children.find(id); it != children.end())
      for (const auto* child : it->second) CollectMembers(browser, children, pins, *child->FindString("id"), depth + 1, members);
  }
  // Every folder of the Space updates the tabs it keeps while collapsed, even
  // when a collapsed ancestor hides it (collapsed_folder_policy.h).
  KeptTabs UpdateKeptTabs(BrowserWindowInterface* browser, const SidebarFolderChildren& children,
      const FolderPins& pins) {
    FolderTree tree;
    for (const auto& [parent_id, records] : children)
      for (const auto* record : records)
        tree[parent_id].push_back({*record->FindString("id"), IsSidebarFolderCollapsed(*record)});
    FolderPinsById direct;
    for (const auto& [folder_id, tabs] : pins)
      for (auto* tab : tabs)
        direct[folder_id].push_back({tab->GetHandle().raw_value(), browser->GetTabStripModel()->GetActiveTab() == tab,
                                     HasLivePage(tab)});
    return crescent::UpdateKeptTabs(keeper_, tree, direct, kMaxSidebarFolderDepth);
  }
  // `only`: below a collapsed folder, just the tabs it keeps visible (and the
  // folders on their path) are shown.
  views::View* AppendFolder(views::View* parent, BrowserWindowInterface* browser, const SidebarFolderChildren& children,
      const FolderPins& pins, const KeptTabs& kept_tabs, const base::DictValue& folder, size_t depth,
      const std::set<int32_t>* only = nullptr) {
  TRACE_EVENT0("views", "Crescent.FolderPanel.AppendFolder");
    if (depth > kMaxSidebarFolderDepth) return nullptr;
    {
      const auto& id = *folder.FindString("id");
      const auto name = base::UTF8ToUTF16(*folder.FindString("name"));
      std::vector<FolderMember> members;
      CollectMembers(browser, children, pins, id, depth, members);
      if (only && std::ranges::none_of(members, [&](const FolderMember& m) { return only->contains(m.tab); }))
        return nullptr;
      const bool collapsed = IsSidebarFolderCollapsed(folder);
      // No box around an open folder: Arc draws its rows as the Space's other rows (owner, 2026-12-08).
      // Built apart from the window and put in when it is whole: every view added to a tree that is in a window tells each view above it (the strip, the browser
      // view, ...); a tree that is not in one tells only its own.
      auto owned_group = std::make_unique<SidebarFolderGroup>(/*show_backdrop=*/false);
      auto* group = owned_group.get();
      if (depth) group->SetProperty(views::kMarginsKey, FolderChildRowInsets(depth));
      group->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,
          gfx::Insets(), SidebarRowGap()));
      group->GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
      group->GetViewAccessibility().SetName(u"Folder: " + name);
      auto* header = group->AddChildView(std::make_unique<SidebarFolderHeader>());
      auto* layout = header->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal));
      auto* title = header->AddChildView(std::make_unique<FolderPreviewTitle>(browser, id, name,
          name, base::BindRepeating(
          [](base::WeakPtr<BrowserWindowInterface> window, std::string key) {
            // (the pref observer of the panel builds the rows again: shutting or opening a folder moves no tab)
            if (window && CanUseFolders(window.get())) ToggleSpaceFolder(window->GetProfile(), ActiveSpace(window.get()), key);
          }, browser->GetWeakPtr(), id),
          base::BindRepeating(&CrescentFolderPanel::MenuOpened, weak_.GetWeakPtr()),
          base::BindRepeating(&CrescentFolderPanel::MenuClosed, weak_.GetWeakPtr())));
      title->SetTextSubpixelRenderingEnabled(false);
      title->set_row_drag_active(base::BindRepeating(
          [](base::WeakPtr<CrescentFolderPanel> panel) { return panel && panel->drag_holds_ > 0; }, weak_.GetWeakPtr()));
      header->set_menu_request(base::BindRepeating(
          [](base::WeakPtr<FolderPreviewTitle> row, const gfx::Point& point, ui::mojom::MenuSourceType source) {
            if (row) row->ShowContextMenu(point, source);
          }, title->GetWeakPtr()));
      // As Arc draws a folder: its icon where a page row has its site's icon (a closed folder, or an open one
      // while it shows what it holds), the name beside it in the same place as a page's title, a little
      // heavier, and no arrow or emoji (owner, 2026-12-08).
      title->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(
          collapsed ? vector_icons::kFolderFlippableIcon : vector_icons::kFolderOpenIcon,
          kColorTabForegroundInactiveFrameActive, 16));
      // No inset, and 5 pt less between icon and name than a button's default: the folder's icon is centred on the site
      // icons of the page rows around it and its name starts where their titles do (measured on a real Mac, build m7).
      title->SetBorder(nullptr);
      title->SetImageLabelSpacing(std::max(0, title->GetImageLabelSpacing() - 5));
      title->SetEnabledTextColors(kColorTabForegroundInactiveFrameActive);
      // macOS draws a button in a window that is not painting as active in its disabled colour (PlatformStyle::
      // kInactiveWidgetControlsAppearDisabled); the sidebar's rows keep one colour, so the name does too.
      title->SetTextColor(views::Button::STATE_DISABLED, kColorTabForegroundInactiveFrameActive);
      title->UseMediumWeight();
      title->KeepTextColor();
      title->set_collapsed(collapsed);
      const size_t due = DueInFolder(children, pins, id);
      const std::u16string due_words = due ? u", " + base::NumberToString16(due) + (due == 1 ? u" tab due" : u" tabs due") : std::u16string();
      title->SetSpokenName((collapsed ? u"Expand folder: " : u"Collapse folder: ") + name + due_words);
      if (collapsed) title->GetViewAccessibility().SetIsCollapsed();
      else title->GetViewAccessibility().SetIsExpanded();
      title->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      title->SetMinSize(gfx::Size(0, RowHeight()));
      title->SetTooltipText(name);
      layout->SetFlexForView(title, 1);
      // (where the speaker of a pin's row is; with "n due" at the end, right before that)
      title->set_sound_end(due ? 0 : kFolderRowAlertEnd + (FolderRowOverhangs(/*folder=*/true, depth) ? kFolderRowOverhang : 0));
      if (collapsed) title->SetMarks(FolderMarks(children, pins, kept_tabs, id));
      if (due > 0) {
        // Shown whether the folder is open or shut, so a folder that was closed still says.
        auto* pill = header->AddChildView(std::make_unique<views::Label>(base::NumberToString16(due) + u" due"));
        pill->SetFontList(gfx::FontList().DeriveWithSizeDelta(-2));
        pill->SetEnabledColor(ui::kColorSysOnPrimary);
        pill->SetAutoColorReadabilityEnabled(false);
        pill->SetSubpixelRenderingEnabled(false);
        pill->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(1, 7)));
        pill->SetBackground(views::CreateRoundedRectBackground(ui::kColorSysPrimary, 9));
        // The header row is as tall as a tab row: the pill is a small label in it.
        pill->SetProperty(views::kMarginsKey, gfx::Insets::TLBR(8, 4, 8, 2));
        pill->GetViewAccessibility().SetIsIgnored(true);  // the folder's own name says it
      }
      // Arc keeps the tabs you were using visible under a collapsed folder.
      const std::set<int32_t>* filter = only;
      if (!only && collapsed) {
        const auto kept = kept_tabs.find(id);
        if (kept == kept_tabs.end() || kept->second.empty()) return parent->AddChildView(std::move(owned_group));
        filter = &kept->second;
        const size_t shown = kept->second.size();
        title->SetSpokenName(u"Expand folder: " + name + u", " +
            base::NumberToString16(shown) + (shown == 1 ? u" tab shown" : u" tabs shown") + due_words);
      }
      AppendList(group, browser, children, pins, kept_tabs, id, depth + 1, filter);
      group->SetRowInsets(FolderChildRowInsets(depth + 1));
      return parent->AddChildView(std::move(owned_group));
    }
  }
  // A folder's own pins and the folders inside it, in outline order (a folder
  // without a place goes after the pins, as before; sidebar_outline.h). The
  // deepest folder there may be is at kMaxSidebarFolderDepth: its pins are one
  // further in (AppendFolder adds no folder there).
  void AppendList(views::View* group, BrowserWindowInterface* browser, const SidebarFolderChildren& children,
      const FolderPins& pins, const KeptTabs& kept_tabs, const std::string& id, size_t depth,
      const std::set<int32_t>* filter) {
    if (depth > kMaxSidebarFolderDepth + 1) return;
    std::vector<tabs::TabInterface*> list_pins;
    if (const auto it = pins.find(id); it != pins.end()) list_pins = it->second;
    // A split view is one row; its first pane stands for it in the order.
    std::vector<std::vector<tabs::TabInterface*>> rows;
    for (auto* tab : list_pins) {
      if (const auto split = tab->GetSplit(); split && !rows.empty() && rows.back().front()->GetSplit() == split) {
        rows.back().push_back(tab);
        continue;
      }
      rows.push_back({tab});
    }
    std::vector<std::string> identities;
    for (const auto& row : rows) identities.push_back(TabArchiveIdentity(row.front()->GetContents()));
    std::vector<const base::DictValue*> list_folders;
    std::vector<OutlinePlacement> placements;
    if (const auto it = children.find(id); it != children.end())
      for (const auto* record : it->second) {
        list_folders.push_back(record);
        placements.push_back(ReadOutlinePlacement(*record));
      }
    AnchorAwake(browser, ActiveSpace(browser), id, identities, placements);
    std::vector<OutlineItem> outline = OrderOutlineList(identities, placements, /*unplaced_first=*/false);
    // A rule shows the folder in its order, and leaves the order underneath as it is.
    if (const auto* own = FindSidebarFolder(browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref), id);
        own && ReadFolderSort(*own) != FolderSort::kManual) {
      std::vector<tabs::TabInterface*> row_tabs;
      for (const auto& row : rows) row_tabs.push_back(row.front());
      outline = SortedOutlineFor(*own, outline, row_tabs, list_folders, children, pins);
    }
    const gfx::Insets row_insets = FolderChildRowInsets(depth);
    for (const auto& item : outline) {
      if (item.folder) {
        AppendFolder(group, browser, children, pins, kept_tabs, *list_folders[item.index], depth, filter);
        continue;
      }
      const auto& row = rows[item.index];
      if (filter && std::ranges::none_of(row, [&](tabs::TabInterface* tab) {
            return filter->contains(tab->GetHandle().raw_value());
          })) {
        continue;
      }
      if (row.size() == 1) {
        TRACE_EVENT0("views", "Crescent.PinRow.Make");
        FolderPinButton* button = nullptr;
        { TRACE_EVENT0("views", "Crescent.PinRow.Make.New");
          auto made = std::make_unique<FolderPinButton>(browser, row.front(), PinLabel(row.front()), /*in_split_row=*/false, rows_.GetWeakPtr());
          TRACE_EVENT0("views", "Crescent.PinRow.Make.Add");
          button = group->AddChildView(std::move(made)); }
        button->SetProperty(views::kMarginsKey, row_insets);
        button->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(0, kFolderPinLead, 0, 0)));
        if (IsTabDue(row.front())) button->SetSnoozeIndicator(u"Due", /*sleeping=*/false);
        continue;
      }
      // A split view: its panes side by side; either opens the split.
      auto* split = group->AddChildView(std::make_unique<FolderSplitRow>(browser));
      split->SetProperty(views::kMarginsKey, row_insets);
      auto* layout = split->SetLayoutManager(std::make_unique<views::BoxLayout>(
          views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(0, 12, 0, 0), 4));
      layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
      std::u16string name;
      for (auto* tab : row) {
        const auto label = PinLabel(tab);
        name += (name.empty() ? u"" : u" | ") + label;
        auto* button = split->AddChildView(
            std::make_unique<FolderPinButton>(browser, tab, label, /*in_split_row=*/true, rows_.GetWeakPtr()));
        button->SetPreferredSize(gfx::Size(1, RowHeight()));
        layout->SetFlexForView(button, 1);
      }
      split->AddRowButton(row.front());
      split->GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
      split->GetViewAccessibility().SetName(u"Split view: " + name);
    }
  }
  base::WeakPtr<BrowserWindowInterface> window_;
  raw_ptr<views::View> title_;
  raw_ptr<views::View> pin_progress_;
  raw_ptr<views::Label> pin_progress_label_;
  raw_ptr<views::ProgressBar> pin_progress_bar_;
  PrefChangeRegistrar registrar_;
  std::map<std::string, Block> blocks_;
  PinRows rows_;
  std::vector<std::string> block_order_;  // Top-level folders, record order.
  views::ViewTracker imported_;
  views::ViewTracker snoozed_;
  base::RepeatingTimer snooze_tick_;
  base::OneShotTimer due_timer_;
  const base::TimeTicks created_ = base::TimeTicks::Now();
  std::string snooze_signature_;
  std::string snoozed_signature_;  // What the Snoozed section was made from (UpdateSnoozed).
  std::string all_sleeping_signature_;  // The window's sleeping pins as the All Snoozed panel last heard of them.
  bool snoozed_collapsed_ = false;
  views::ViewTracker scroll_;
  base::CallbackListSubscription scrolled_;
  base::ScopedMultiSourceObservation<views::View, views::ViewObserver> block_observations_{this};
  bool band_queued_ = false;
  CollapsedFolderKeeper keeper_;
  bool queued_ = false;
  size_t open_surfaces_ = 0;
  size_t drag_holds_ = 0;
  bool deferred_rebuild_ = false;
  // What this panel's rows were sized with, and whether a change waits for a
  // menu or drag to finish.
  SidebarMetrics applied_metrics_;
  bool metrics_deferred_ = false;
  base::CallbackListSubscription activated_;
  base::WeakPtrFactory<CrescentFolderPanel> weak_{this};
};

// Bottom-right creation menu. Opening it never changes the tab strip.
class SidebarCreateButton : public views::ImageButton,
                            public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(SidebarCreateButton, views::ImageButton)
 public:
  explicit SidebarCreateButton(BrowserWindowInterface* browser)
      : views::ImageButton(base::BindRepeating(&SidebarCreateButton::Open,
                                               base::Unretained(this))),
        window_(browser->GetWeakPtr()), menu_(this) {
    SetTooltipText(u"Create new…");
    GetViewAccessibility().SetName(u"Create new…");
    SetPreferredSize(gfx::Size(32, 32));
    views::ConfigureVectorImageButton(this);
    // Without a color of its own the hover circle is Chromium's placeholder: red.
    views::InkDrop::Get(this)->SetBaseColor(kColorToolbarButtonIcon);
    SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(
        kAddIcon, kColorToolbarButtonIcon, 20));
    auto icon = [](const gfx::VectorIcon& v) {
      return ui::ImageModel::FromVectorIcon(v, kColorToolbarButtonIcon, 18);
    };
    menu_.AddItemWithIcon(kSpace, u"New Space", icon(kTabGroupOldIcon));
    menu_.AddItemWithIcon(kFolder, u"New Folder", icon(vector_icons::kFolderFlippableIcon));
    menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    menu_.AddItem(kBoost, u"New Boost");
    menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    menu_.AddItemWithIcon(kSplit, u"New Split", icon(kDockToRightIcon));
    menu_.AddItemWithIcon(kTab, u"New Tab", icon(kAddIcon));
  }
  bool IsCommandIdEnabled(int command) const override {
    if (!window_) return false;
    switch (command) {
      case kSpace: return chrome::IsCommandEnabled(window_.get(), kCreateSpaceCommand);
      case kFolder: return CanUseFolders(window_.get());
      case kTab: return chrome::IsCommandEnabled(window_.get(), kCommandBarCommand);
      case kSplit: {
        auto* tab = window_->GetTabStripModel()->GetActiveTab();
        return tab && !tab->IsPinned() && !tab->IsSplit() &&
            chrome::IsCommandEnabled(window_.get(), kSplitRightCommandBarCommand);
      }
      case kBoost: return !crescent::HostForNewBoost(window_.get()).empty();  // an http(s) page in front
      default: return false;
    }
  }
  bool GetAcceleratorForCommandId(int command, ui::Accelerator* accelerator) const override {
    const int native = command == kTab ? kCommandBarCommand :
                       command == kSplit ? kSplitRightCommandBarCommand : 0;
    if (!native) return false;
    if (const auto chosen = ChosenShortcut(g_browser_process->local_state(), native)) {
      if (!*chosen) return false;
      *accelerator = **chosen; return true;
    }
    const auto keys = DefaultKeysFor(native);
    if (keys.empty()) return false;
    *accelerator = keys.front();
    return true;
  }
  void ExecuteCommand(int command, int) override {
    if (!IsCommandIdEnabled(command)) return;
    // Menu callbacks may close/destroy their anchor. Dispatch after the menu
    // unwinds, retaining only the owning window's weak identity.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window, int command) {
          if (!window) return;
          if (command == kFolder) { MakeFolderAndName(window.get(), std::string(), nullptr); return; }
          if (command == kBoost) { crescent::NewBoostForActivePage(window.get()); return; }
          const int native = command == kSpace ? kCreateSpaceCommand :
                             command == kSplit ? kSplitRightCommandBarCommand : kCommandBarCommand;
          chrome::ExecuteCommand(window.get(), native);
        }, window_, command));
  }
 private:
  enum { kSpace = 1, kFolder, kBoost, kSplit, kTab };
  void Open() {
    if (!window_ || !GetWidget() || (runner_ && runner_->IsRunning())) return;
    runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::HAS_MNEMONICS);
    runner_->RunMenuAt(GetWidget(), nullptr, GetBoundsInScreen(),
                      views::MenuAnchorPosition::kBubbleTopLeft, ui::mojom::MenuSourceType::kMouse);
  }
  base::WeakPtr<BrowserWindowInterface> window_;
  ui::SimpleMenuModel menu_;
  std::unique_ptr<views::MenuRunner> runner_;
};
BEGIN_METADATA(SidebarCreateButton)
END_METADATA

BEGIN_METADATA(CrescentFolderPanel)
END_METADATA
}  // namespace
std::unique_ptr<views::View> CreateSidebarFolderActions(BrowserWindowInterface* browser) {
  auto footer = std::make_unique<SidebarFooter>(browser);
  auto* layout = footer->SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(6, 8), 4));
  layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  footer->AddChildView(CreateLibraryButton(browser));
  auto center = std::make_unique<SpaceRowScrollView>();
  center->SetBackgroundColor(std::nullopt);
  center->SetUseContentsPreferredSize(true);
  center->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kHiddenButEnabled);
  center->SetVerticalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
  // Fills the footer between Library and "+"; more icons than fit scroll
  // sideways (two-finger swipe), with the scrollbar hidden as in Arc.
  center->SetPreferredSize(gfx::Size(140,30));
  center->SetDrawOverflowIndicator(false);
  center->SetContents(CreateSpaceSwitcher(browser));
  auto* row = footer->AddChildView(std::move(center));
  footer->set_row(row);
  layout->SetFlexForView(row, 1);
  footer->AddChildView(std::make_unique<SidebarCreateButton>(browser));
  return footer;
}
void ShowCreateFolderInSpace(BrowserWindowInterface* browser, const std::string& space_id) {
  MakeFolderAndName(browser, space_id, nullptr);
}
bool CanMakeFolderBelow(tabs::TabInterface* tab) {
  BrowserWindowInterface* browser = tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!browser || !tab->IsPinned() || IsFavorite(tab->GetContents()) || IsTabAsleep(tab) || !CanUseFolders(browser)) return false;
  auto* prefs = browser->GetProfile()->GetPrefs();
  const auto& data = prefs->GetDict(kSidebarFoldersPref);
  const auto* folders = data.FindList("folders");
  return HasWritableSidebarFolders(prefs) && (!folders || folders->size() < kMaxSidebarFolders) &&
         FolderDepth(data, TabFolder(tab->GetContents())) <= kMaxSidebarFolderDepth;
}
void MakeFolderBelow(tabs::TabInterface* tab) {
  if (CanMakeFolderBelow(tab)) MakeFolderAndName(tab->GetBrowserWindowInterface(), SpaceForTab(tab->GetBrowserWindowInterface(), tab), tab);
}
std::unique_ptr<views::View> CreateFavoritesHint(BrowserWindowInterface* browser) {
  return std::make_unique<FavoritesHint>(browser);
}
int FavoriteColumnsWanted(BrowserWindowInterface* browser) {
  if (!browser) return kDefaultFavoriteColumns;
  auto* prefs = browser->GetProfile()->GetOriginalProfile()->GetPrefs();
  const auto* pref = prefs->FindPreference(kFavoriteColumnsPref);
  return pref && pref->GetValue()->is_int() ? ParseFavoriteColumns(pref->GetValue()->GetInt()) : kDefaultFavoriteColumns;
}
uint8_t TabOpacity(tabs::TabInterface* tab) {
  auto* browser = tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!browser) return 255;
  auto* prefs = browser->GetProfile()->GetOriginalProfile()->GetPrefs();
  const auto* pref = prefs->FindPreference(kDimUnloadedPref);
  if (!pref || !pref->GetValue()->is_bool() || !pref->GetValue()->GetBool()) return 255;
  auto* contents = tab->GetContents();
  // A split view's pages share a row: closed only when every one of them is.
  bool split_closed = false;
  if (const auto split = tab->GetSplit(); split && browser->GetTabStripModel()->ContainsSplit(*split))
    split_closed = std::ranges::all_of(browser->GetTabStripModel()->GetSplitData(*split)->ListTabs(),
                                       [](tabs::TabInterface* page) { return IsStashed(page->GetContents()); });
  // Not loaded: a pin kept unloaded, a tab put to sleep, or one restored
  // without loading (an imported pin, a new window's copy) that still waits.
  const bool unloaded = contents && TabIsUnloaded(tab->IsSplit(), split_closed, IsPinUnloaded(tab),
                                                  IsStashed(contents), contents->WasDiscarded(),
                                                  contents->GetController().NeedsReload());
  return UnloadedTabAlpha(true, unloaded, tab->IsSelected());
}
bool IsFavoritesHintDismissed(BrowserWindowInterface* browser) {
  if (!browser) return false;
  auto* prefs = browser->GetProfile()->GetPrefs();
  return prefs->FindPreference(kFavoritesHintDismissedPref) && prefs->GetBoolean(kFavoritesHintDismissedPref);
}
std::unique_ptr<views::View> CreateFoldersPanel(BrowserWindowInterface* browser) {
  return std::make_unique<CrescentFolderPanel>(browser);
}
std::vector<std::vector<views::View*>> PlaceFolderBlocks(views::View* panel,
                                                         const std::vector<std::string>& rows) {
  if (auto* folders = views::AsViewClass<CrescentFolderPanel>(panel)) return folders->PlaceBlocks(rows);
  return std::vector<std::vector<views::View*>>(rows.size() + 1);
}
views::View* SnoozedPinsBlock(views::View* panel) {
  auto* folders = views::AsViewClass<CrescentFolderPanel>(panel);
  return folders ? folders->snoozed_block() : nullptr;
}
views::View* ImportedPagesBlock(views::View* panel) {
  auto* folders = views::AsViewClass<CrescentFolderPanel>(panel);
  return folders ? folders->imported_block() : nullptr;
}
void RefreshFoldersPanel(BrowserWindowInterface* browser) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!view) return;
  // The section of other computers' tabs follows the window's Space (crescent/other_computers.h).
  RefreshOtherComputers(browser);
  if (auto* panel = views::AsViewClass<CrescentFolderPanel>(view->GetViewByID(kFoldersPanelID))) panel->Schedule();
}
base::ScopedClosureRunner HoldFolderRows(BrowserWindowInterface* browser) {
  auto* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  auto* panel = view ? views::AsViewClass<CrescentFolderPanel>(view->GetViewByID(kFoldersPanelID)) : nullptr;
  if (!panel) return base::ScopedClosureRunner();
  panel->HoldRows();
  auto held = std::make_unique<views::ViewTracker>(panel);
  return base::ScopedClosureRunner(base::BindOnce([](std::unique_ptr<views::ViewTracker> held) {
    if (auto* panel = views::AsViewClass<CrescentFolderPanel>(held->view())) panel->ReleaseRows();
  }, std::move(held)));
}
std::optional<int> SidebarHeaderBottomInScreen(BrowserWindowInterface* browser) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  auto* panel = view ? views::AsViewClass<CrescentFolderPanel>(view->GetViewByID(kFoldersPanelID)) : nullptr;
  return panel ? panel->HeaderBottomInScreen() : std::nullopt;
}
std::optional<gfx::Rect> FolderRowBoundsInScreen(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!view || !tab) return std::nullopt;
  auto* panel = views::AsViewClass<CrescentFolderPanel>(view->GetViewByID(kFoldersPanelID));
  FolderPinButton* row = panel ? panel->RowOf(tab->GetHandle().raw_value()) : nullptr;
  if (!row || !row->IsDrawn() || row->height() <= 0) return std::nullopt;
  return row->GetBoundsInScreen();
}
namespace {
// The row that shows for `tab` below `view`: a pin's in a folder, or a row of the strip; a split view's row has a view for each page.
views::View* ShownRowOf(views::View* view, const tabs::TabInterface* tab) {
  if (!view->GetVisible()) return nullptr;
  if (auto* pin = views::AsViewClass<FolderPinButton>(view)) return pin->tab() == tab && pin->height() > 0 ? pin : nullptr;
  if (auto* row = views::AsViewClass<TabView>(view)) return row->GetTabInterface() == tab && row->height() > 0 ? row : nullptr;
  for (views::View* child : view->children()) {
    if (views::View* found = ShownRowOf(child, tab)) return found;
  }
  return nullptr;
}
void RevealTabRowSoon(base::WeakPtr<BrowserWindowInterface> window, base::WeakPtr<tabs::TabInterface> tab, int tries) {
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window, base::WeakPtr<tabs::TabInterface> tab, int tries) {
        // (another page has come to the front since: its row is the one to see)
        if (!window || !tab || window->GetTabStripModel()->GetActiveTab() != tab.get()) return;
        auto* view = BrowserView::GetBrowserViewForBrowser(window.get());
        views::View* sidebar = view ? view->crescent_sidebar() : nullptr;
        if (!sidebar) return;
        views::View* row = ShownRowOf(sidebar, tab.get());
        views::ScrollView* list = row ? SidebarListScrollOf(row) : nullptr;
        if (list && list->contents()) {
          gfx::Rect wanted = views::View::ConvertRectToTarget(row, list->contents(), row->GetLocalBounds());
          wanted.Outset(gfx::Outsets::TLBR(0, 0, 16, 0));  // (clear of the fade at the foot of the list)
          list->contents()->ScrollRectToVisible(wanted);
        } else if (tries > 0) {
          RevealTabRowSoon(std::move(window), std::move(tab), tries - 1);
        }
      }, std::move(window), std::move(tab), tries),
      base::Milliseconds(60));
}
}  // namespace
void RevealTabRow(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  if (browser && tab) RevealTabRowSoon(browser->GetWeakPtr(), tab->GetWeakPtr(), /*tries=*/8);
}
void RefreshFolderRow(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  // Only a pin has a row here; a Today tab's title ticking is none of the folders' business.
  if (!tab || !tab->IsPinned()) return;
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!view) return;
  if (auto* panel = views::AsViewClass<CrescentFolderPanel>(view->GetViewByID(kFoldersPanelID))) panel->TabChanged(tab);
}
bool SpaceRefreshWaitsForRestore(BrowserWindowInterface* browser) {
  // When the last restore finished: the refresh that follows it is not made to wait again.
  static base::TimeTicks g_restored_at;
  // Listening from the first ask on, not from the first ask that has to wait: a restore after a crash adds every tab and announces it is done in
  // one task, and the refreshes it posted only run after that. When it is done every window of the Profile is brought up to date once.
  static base::NoDestructor<base::CallbackListSubscription> restored(SessionRestore::RegisterOnSessionRestoredCallback(
      base::BindRepeating([](Profile* profile, int) {
        base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce([](base::WeakPtr<Profile> profile) {
          if (!profile) return;
          g_restored_at = base::TimeTicks::Now();
          for (auto* window : GetAllBrowserWindowInterfaces())
            if (window->GetProfile() == profile.get() && window->GetType() == BrowserWindowInterface::TYPE_NORMAL)
              RefreshSpaces(window, false);
        }, profile->GetWeakPtr()));
      })));
  if (!browser || !SpaceRefreshWaits(SessionRestore::IsRestoring(browser->GetProfile()),
                                     !g_restored_at.is_null() && base::TimeTicks::Now() - g_restored_at < base::Seconds(2)))
    return false;
  return true;
}
std::set<std::string> PresentedFolderIDs(BrowserWindowInterface* browser) {
  TRACE_EVENT0("views", "Crescent.PresentedFolderIDs");
  if (!CanUseFolders(browser)) return {};
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!view || !view->GetViewByID(kFoldersPanelID)) return {};
  auto* orientation = tabs::VerticalTabStripStateController::From(browser);
  if (!orientation || !orientation->ShouldDisplayVerticalTabs()) return {};
  auto* prefs = browser->GetProfile()->GetPrefs();
  return IndexSidebarFolderIDs(prefs->GetDict(kSidebarFoldersPref), ActiveSpace(browser));
}
std::vector<std::pair<std::string, std::u16string>> PinFolderChoices(tabs::TabInterface* tab) {
  std::vector<std::pair<std::string, std::u16string>> choices;
  if (!tab || !tab->IsPinned() || tab->IsSplit() || IsFavorite(tab->GetContents()) ||
      !CanMoveTabToSpace(tab) || !CanUseFolders(tab->GetBrowserWindowInterface())) return choices;
  auto* browser = tab->GetBrowserWindowInterface();
  const auto& folders = browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref);
  const auto index = IndexSidebarFolders(folders);
  if (const auto* records = folders.FindList("folders")) for (const auto& value : *records) {
    const auto& folder = value.GetDict();
    if (*folder.FindString("space_id") == SpaceForTab(browser, tab) && *folder.FindString("id") != TabFolder(tab->GetContents()))
      choices.emplace_back(*folder.FindString("id"), SidebarFolderPath(index, *folder.FindString("id")));
  }
  if (!TabFolder(tab->GetContents()).empty()) choices.emplace_back("", u"Outside folders");
  return choices;
}
bool MovePinToFolder(tabs::TabInterface* tab, std::string_view id) {
  const auto choices = PinFolderChoices(tab);
  if (std::ranges::none_of(choices, [id](const auto& choice) { return choice.first == id; })) return false;
  SetTabFolder(tab->GetContents(), id);
  RefreshSpaces(tab->GetBrowserWindowInterface(), false);
  return true;
}
std::vector<std::pair<std::string, std::u16string>> BulkFolderChoices(const std::vector<tabs::TabInterface*>& tabs) {
  std::vector<std::pair<std::string, std::u16string>> choices;
  if (tabs.empty() || !tabs.front()) return choices;
  auto* browser = tabs.front()->GetBrowserWindowInterface();
  std::vector<BulkTabFacts> facts;
  std::set<std::string> current;
  for (auto* tab : tabs) {
    if (!tab || tab->GetBrowserWindowInterface() != browser) return choices;
    facts.push_back(BulkFactsForTab(tab));
    current.insert(TabFolder(tab->GetContents()));
  }
  if (!CanBulkMoveToFolder(facts) || !CanUseFolders(browser)) return choices;
  const auto space = SpaceForTab(browser, tabs.front());
  const auto& folders = browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref);
  const auto index = IndexSidebarFolders(folders);
  // Every folder of the Space, except the one that already holds them all.
  if (const auto* records = folders.FindList("folders")) for (const auto& value : *records) {
    const auto& folder = value.GetDict();
    if (*folder.FindString("space_id") != space) continue;
    const std::string id = *folder.FindString("id");
    if (current.size() != 1 || *current.begin() != id)
      choices.emplace_back(id, SidebarFolderPath(index, id));
  }
  if (current.size() > 1 || !current.contains("")) choices.emplace_back("", u"Outside folders");
  return choices;
}
bool MovePinsToFolder(const std::vector<tabs::TabInterface*>& tabs, std::string_view id) {
  const auto choices = BulkFolderChoices(tabs);
  if (std::ranges::none_of(choices, [id](const auto& choice) { return choice.first == id; })) return false;
  for (auto* tab : tabs)
    if (TabFolder(tab->GetContents()) != id) SetTabFolder(tab->GetContents(), id);
  RefreshSpaces(tabs.front()->GetBrowserWindowInterface(), false);
  return true;
}

// The sidebar's rows top to bottom as they are drawn: Favorites and pins (their own scrolling region),
// then Today tabs (theirs). Read from the rows on screen, so a pin inside a collapsed folder, a tab of
// another Space and anything hidden are not in it. A split view's panes share a row, left to right.
struct SidebarTabRow {
  raw_ptr<tabs::TabInterface> tab;
  int section;  // 0 pinned, 1 Today
  gfx::Point origin;
};
std::vector<SidebarTabRow> SidebarTabRows(BrowserWindowInterface* browser, views::View** root_out) {
  std::vector<SidebarTabRow> rows;
  auto* model = browser ? browser->GetTabStripModel() : nullptr;
  auto* root = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (!model || !root) return rows;
  *root_out = root;
  // The live tabs, found once.
  std::unordered_map<const tabs::TabInterface*, tabs::TabInterface*> live;
  for (auto* tab : *model) live.emplace(tab, tab);
  std::function<void(views::View*)> walk = [&](views::View* view) {
    if (!view->GetVisible()) return;
    const tabs::TabInterface* tab = nullptr;
    if (auto* pin = views::AsViewClass<FolderPinButton>(view)) tab = pin->tab();
    else if (auto* row = views::AsViewClass<TabView>(view)) tab = row->GetTabInterface();
    if (tab) {
      const auto known = live.find(tab);
      // A sleeping pin takes no part in a range (it would wake when it became the active tab).
      if (known != live.end() && !view->size().IsEmpty() && !IsTabAsleep(known->second))
        rows.push_back({known->second, known->second->IsPinned() ? 0 : 1,
                        views::View::ConvertPointToTarget(view, root, gfx::Point())});
      return;
    }
    for (views::View* child : view->children()) walk(child);
  };
  walk(root);
  // Pinned and Today scroll apart, so their heights aren't comparable: section first.
  std::stable_sort(rows.begin(), rows.end(), [](const SidebarTabRow& a, const SidebarTabRow& b) {
    if (a.section != b.section) return a.section < b.section;
    if (a.origin.y() != b.origin.y()) return a.origin.y() < b.origin.y();
    // Left to right, or right to left in a mirrored (right-to-left) window.
    return base::i18n::IsRTL() ? a.origin.x() > b.origin.x() : a.origin.x() < b.origin.x();
  });
  std::unordered_set<const tabs::TabInterface*> seen;
  std::erase_if(rows, [&](const SidebarTabRow& row) { return !seen.insert(row.tab.get()).second; });
  return rows;
}
std::vector<tabs::TabInterface*> VisibleSidebarTabs(BrowserWindowInterface* browser) {
  views::View* root = nullptr;
  std::vector<tabs::TabInterface*> order;
  for (const auto& row : SidebarTabRows(browser, &root)) order.push_back(row.tab.get());
  return order;
}
// A split view's panes are selected together.
static void AppendWithSplit(TabStripModel* model, tabs::TabInterface* tab, std::unordered_set<tabs::TabInterface*>& out) {
  out.insert(tab);
  if (const auto split = tab->GetSplit())
    for (auto* pane : model->GetSplitData(*split)->ListTabs()) out.insert(pane);
}
bool ExtendSelectionInSidebar(BrowserWindowInterface* browser, tabs::TabInterface* target, bool add) {
  auto* model = browser ? browser->GetTabStripModel() : nullptr;
  if (!model || !target || !CanUseFolders(browser)) return false;
  // Only the vertical sidebar draws these rows; a horizontal strip keeps Chromium's own range.
  auto* orientation = tabs::VerticalTabStripStateController::From(browser);
  if (!orientation || !orientation->ShouldDisplayVerticalTabs()) return false;
  tabs::TabInterface* anchor = model->selection_model().anchor_tab();
  if (!anchor) return false;
  views::View* root = nullptr;
  const auto rows = SidebarTabRows(browser, &root);
  const auto find = [&](tabs::TabInterface* tab) {
    return std::ranges::find_if(rows, [tab](const SidebarTabRow& row) { return row.tab.get() == tab; });
  };
  const auto anchor_at = find(anchor);
  const auto target_at = find(target);
  if (anchor_at == rows.end() || target_at == rows.end()) return false;  // Not drawn: Chromium's own range.
  // A folder far from view has no rows to read: its pins would be left out, so Chromium's range runs. Only
  // the pinned region holds folders: a range of Today tabs needs no check, one from a pin to a Today tab
  // covers every pinned row below the pin.
  if (anchor_at->section == 0 || target_at->section == 0) {
    auto* panel = views::AsViewClass<CrescentFolderPanel>(root->GetViewByID(kFoldersPanelID));
    const bool both_pinned = anchor_at->section == 0 && target_at->section == 0;
    const int top = both_pinned ? std::min(anchor_at->origin.y(), target_at->origin.y())
                                : (anchor_at->section == 0 ? anchor_at->origin.y() : target_at->origin.y());
    const int bottom = both_pinned ? std::max(anchor_at->origin.y(), target_at->origin.y())
                                   : std::numeric_limits<int>::max();
    if (panel && panel->HasUnbuiltFolderBetween(root, top, bottom)) return false;
  }
  std::vector<tabs::TabInterface*> range;
  for (size_t at : SidebarRange(anchor_at - rows.begin(), target_at - rows.begin(), rows.size())) range.push_back(rows[at].tab.get());
  SelectTabRange(browser, range, target, add);
  return true;
}
void SelectTabRange(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& range, tabs::TabInterface* target, bool add) {
  auto* model = browser->GetTabStripModel();
  tabs::TabStripModelSelectionState next = model->selection_model();
  tabs::TabInterface* const anchor = next.anchor_tab();
  std::unordered_set<tabs::TabInterface*> members;
  for (tabs::TabInterface* tab : range)
    if (tab->GetBrowserWindowInterface() == browser && model->GetIndexOfTab(tab) != TabStripModel::kNoTab) AppendWithSplit(model, tab, members);
  if (!members.contains(target)) return;
  if (add) {
    next.AppendTabsToSelection(members);
    next.SetActiveTab(target);
  } else {
    next.SetSelectedTabs(std::move(members), target, anchor);
  }
  model->SetSelectionFromModel(std::move(next));
}
void SelectPinRow(BrowserWindowInterface* browser, tabs::TabInterface* tab, bool range, bool toggle) {
  auto* model = browser->GetTabStripModel();
  const int index = model->GetIndexOfTab(tab);
  if (index == TabStripModel::kNoTab) return;
  if (range) {
    if (!ExtendSelectionInSidebar(browser, tab, toggle)) {
      if (toggle) model->AddSelectionFromAnchorTo(index);
      else model->ExtendSelectionTo(index);
    }
  } else if (model->IsTabSelected(index)) {
    model->DeselectTabAt(index);
  } else {
    model->SelectTabAt(index);
  }
}
bool ToggleFolderSelection(BrowserWindowInterface* browser, const std::string& folder) {
  auto* model = browser ? browser->GetTabStripModel() : nullptr;
  if (!model || !CanUseFolders(browser)) return false;
  // Imported pins are still being added to the window: a folder's pins aren't all there yet, so the
  // plain click (open or close the folder) stands until they are.
  if (ImportedPinsInProgress(browser)) return false;
  const auto& data = browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref);
  const auto children = IndexSidebarFolderChildren(data, ActiveSpace(browser));
  // The folder and every folder inside it.
  std::set<std::string> ids{folder};
  std::vector<std::string> pending{folder};
  while (!pending.empty() && ids.size() <= kMaxSidebarFolders) {
    const std::string at = std::move(pending.back());
    pending.pop_back();
    if (const auto it = children.find(at); it != children.end())
      for (const auto* child : it->second)
        if (const auto* id = child->FindString("id"); id && ids.insert(*id).second) pending.push_back(*id);
  }
  std::vector<tabs::TabInterface*> pins;
  for (auto* tab : *model)
    if (tab->IsPinned() && !IsFavorite(tab->GetContents()) && ids.contains(TabFolder(tab->GetContents())) &&
        IsTabInActiveSpace(browser, tab))
      pins.push_back(tab);
  std::vector<bool> selected;
  for (auto* tab : pins) selected.push_back(model->selection_model().IsSelected(tab));
  const FolderSelectAction action = FolderSelection(selected);
  if (action == FolderSelectAction::kNone) return false;
  // The pins and the split panes that go with them: one set, for selecting and for deselecting.
  std::unordered_set<tabs::TabInterface*> members;
  for (auto* tab : pins) AppendWithSplit(model, tab, members);
  tabs::TabInterface* const active = model->GetActiveTab();
  tabs::TabStripModelSelectionState next = model->selection_model();
  if (action == FolderSelectAction::kSelect) {
    next.AppendTabsToSelection(members);
    next.SetAnchorTab(pins.front());
    if (!active || !next.IsSelected(active)) next.SetActiveTab(pins.front());
  } else {
    for (auto* tab : members) next.RemoveTabFromSelection(tab);
    // One tab is always selected and active: the one in front when it stays, else one that remains, else
    // the one in front again (removing the last selected one changes nothing).
    tabs::TabInterface* keep = nullptr;
    if (active && next.IsSelected(active)) keep = active;
    else if (!next.empty()) keep = next.selected_tabs().begin()->get();
    else keep = active;
    if (!keep) return false;
    if (!next.IsSelected(keep)) next.AddTabToSelection(keep);
    next.SetActiveTab(keep);
    next.SetAnchorTab(keep);
  }
  model->SetSelectionFromModel(std::move(next));
  return true;
}

// Saved widths of splits of three or four pages (crescent/split_widths.h), kept in the Profile by the
// pages' identities. A private window keeps none.
static std::string SplitWidthsKeyFor(const std::vector<tabs::TabInterface*>& panes) {
  std::vector<std::string> identities;
  for (auto* pane : panes) identities.push_back(TabArchiveIdentity(pane->GetContents()));
  return SplitWidthsKey(identities);
}
// A private window keeps them for the session only (never written to disk), in a store of its own.
static base::DictValue& PrivateSplitWidths() {
  static base::NoDestructor<base::DictValue> store;
  return *store;
}
std::vector<double> SavedSplitWidths(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& panes) {
  if (!browser) return {};
  const std::string key = SplitWidthsKeyFor(panes);
  if (key.empty()) return {};
  if (browser->GetProfile()->IsOffTheRecord()) return ReadSplitWidths(PrivateSplitWidths(), key, panes.size());
  return ReadSplitWidths(browser->GetProfile()->GetPrefs()->GetDict(kSplitWidthsPref), key, panes.size());
}
void SaveSplitWidths(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& panes,
                     const std::vector<double>& widths) {
  if (!browser) return;
  if (browser->GetProfile()->IsOffTheRecord()) {
    WriteSplitWidths(PrivateSplitWidths(), SplitWidthsKeyFor(panes), widths);
    return;
  }
  auto* prefs = browser->GetProfile()->GetPrefs();
  const auto* pref = prefs->FindPreference(kSplitWidthsPref);
  if (!pref || !pref->IsUserModifiable()) return;
  auto store = prefs->GetDict(kSplitWidthsPref).Clone();
  if (WriteSplitWidths(store, SplitWidthsKeyFor(panes), widths)) prefs->SetDict(kSplitWidthsPref, std::move(store));
}

int64_t NowMs() { return base::Time::Now().InMillisecondsSinceUnixEpoch(); }
namespace {
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kSnoozeAmountField);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kSnoozeUnitField);
class SnoozeCustomDelegate : public ui::DialogModelDelegate {
 public:
  explicit SnoozeCustomDelegate(base::OnceCallback<void(int64_t)> chosen) : chosen_(std::move(chosen)) {}
  bool Accept() {
    int64_t amount = 0;
    const auto text = dialog_model()->GetTextfieldByUniqueId(kSnoozeAmountField)->text();
    if (!base::StringToInt64(base::UTF16ToUTF8(text), &amount)) return false;
    SnoozeUnit unit = SnoozeUnit::kHours;
    switch (dialog_model()->GetComboboxByUniqueId(kSnoozeUnitField)->selected_index()) {
      case 0: unit = SnoozeUnit::kHours; break;
      case 1: unit = SnoozeUnit::kMinutes; break;
      case 2: unit = SnoozeUnit::kDays; break;
      case 3: unit = SnoozeUnit::kWeeks; break;
      default: return false;
    }
    const auto until = CustomSnoozeUntil(NowMs(), amount, unit);
    if (!until) return false;  // The dialog stays: a whole number from one up to a year.
    if (chosen_) std::move(chosen_).Run(*until);
    return true;
  }
 private:
  base::OnceCallback<void(int64_t)> chosen_;
};
}  // namespace
void ShowSnoozeCustom(BrowserWindowInterface* browser, base::OnceCallback<void(int64_t)> chosen) {
  if (!browser || !browser->GetWindow()) return;
  auto delegate = std::make_unique<SnoozeCustomDelegate>(std::move(chosen));
  auto* ptr = delegate.get();
  std::vector<ui::SimpleComboboxModel::Item> units;
  for (const char16_t* unit : {u"hours", u"minutes", u"days", u"weeks"}) units.emplace_back(unit);
  auto model = ui::DialogModel::Builder(std::move(delegate))
      .SetTitle(u"Snooze this tab")
      .SetSubtitle(u"It leaves its folder and comes back there when the time is up.")
      .AddTextfield(kSnoozeAmountField, u"In", u"1", ui::DialogModelTextfield::Params().SetAccessibleName(u"Amount"))
      .AddCombobox(kSnoozeUnitField, u"", std::make_unique<ui::SimpleComboboxModel>(std::move(units)),
                   ui::DialogModelCombobox::Params().SetAccessibleName(u"Unit of time"))
      .AddOkButton(base::BindRepeating(&SnoozeCustomDelegate::Accept, base::Unretained(ptr)),
                   ui::DialogModel::Button::Params().SetLabel(u"Snooze"))
      .AddCancelButton(base::DoNothing())
      .SetInitiallyFocusedField(kSnoozeAmountField)
      .Build();
  constrained_window::ShowBrowserModal(std::move(model), DialogWindowFor(browser));
}
bool IsTabAsleep(tabs::TabInterface* tab) {
  return tab && SnoozeStateAt(SnoozeUntil(tab->GetContents()), NowMs()) == SnoozeState::kAsleep;
}
bool IsTabDue(tabs::TabInterface* tab) {
  return tab && SnoozeStateAt(SnoozeUntil(tab->GetContents()), NowMs()) == SnoozeState::kDue;
}
bool CanSnoozeTab(tabs::TabInterface* tab) {
  if (!tab || !tab->GetBrowserWindowInterface()) return false;
  auto* browser = tab->GetBrowserWindowInterface();
  return CanUseFolders(browser) && tab->IsPinned() && !tab->IsSplit() && !IsFavorite(tab->GetContents()) &&
         browser->GetTabStripModel()->GetIndexOfTab(tab) != TabStripModel::kNoTab;
}
// A pin that is asleep leaves the front of its window (the nearest tab of the Space that is awake takes its
// place, or a new tab when there is none) and its page is unloaded.
void SettleSnoozedTab(tabs::TabInterface* tab) {
  if (!tab || !tab->GetBrowserWindowInterface() || !IsTabAsleep(tab)) return;
  auto* browser = tab->GetBrowserWindowInterface();
  auto* model = browser->GetTabStripModel();
  if (model->GetActiveTab() == tab) {
    ScopedQuietActivation quiet;
    std::vector<tabs::TabInterface*> leaving{tab};
    for (auto* other : *model)
      if (other != tab && IsTabInActiveSpace(browser, other) && IsTabAsleep(other)) leaving.push_back(other);
    tabs::TabInterface* next = nullptr;
    const int at = model->GetIndexOfTab(tab);
    for (int d = 1; !next && d < model->count(); ++d) {
      for (const int index : {at + d, at - d}) {
        if (index < 0 || index >= model->count()) continue;
        auto* other = model->GetTabAtIndex(index);
        if (std::ranges::find(leaving, other) == leaving.end() && IsTabInActiveSpace(browser, other)) {
          next = other;
          break;
        }
      }
    }
    if (next) model->ActivateTabAt(model->GetIndexOfTab(next));
    else EnsureSpaceSurvivor(browser, leaving);
  }
  if (!TabInUse(tab)) UnloadTab(tab);
  RefreshSpaces(browser, false);
}
bool SnoozeTab(tabs::TabInterface* tab, int64_t until_ms) {
  if (!CanSnoozeTab(tab) || SnoozeStateAt(until_ms, NowMs()) != SnoozeState::kAsleep) return false;
  if (!SetSnoozeUntil(tab, until_ms)) return false;
  SettleSnoozedTab(tab);
  return true;
}
void WakeTab(tabs::TabInterface* tab) {
  if (!tab || !tab->GetBrowserWindowInterface() || !SetSnoozeUntil(tab, 0)) return;
  RefreshSpaces(tab->GetBrowserWindowInterface(), false);
}
bool CanMoveTabsTo(const std::vector<tabs::TabInterface*>& tabs) {
  if (tabs.empty() || !tabs.front()) return false;
  auto* browser = tabs.front()->GetBrowserWindowInterface();
  if (!browser || !CanUseFolders(browser)) return false;
  return std::ranges::all_of(tabs, [browser](tabs::TabInterface* tab) {
    return tab && tab->GetBrowserWindowInterface() == browser && !tab->IsSplit() && !tab->GetGroup() &&
           !IsFavorite(tab->GetContents()) && CanMoveTabToSpace(tab);
  });
}
bool MoveTabsTo(const std::vector<tabs::TabInterface*>& tabs, const MoveTarget& target) {
  if (!CanMoveTabsTo(tabs)) return false;
  auto* browser = tabs.front()->GetBrowserWindowInterface();
  auto* prefs = browser->GetProfile()->GetPrefs();
  const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
  if (!HasSpaceID(spaces, target.space)) return false;
  if (!target.folder.empty() &&
      !IsFolderInSpace(prefs->GetDict(kSidebarFoldersPref), spaces, target.folder, target.space)) return false;
  const std::string source = SpaceForTab(browser, tabs.front());
  const bool cross = target.space != source;
  if (!target.pin) {
    // Keep in Today: only tabs that are not pins, to another Space.
    if (!target.folder.empty() || !cross || std::ranges::any_of(tabs, [](auto* tab) { return tab->IsPinned(); }))
      return false;
  } else if (!cross && target.snooze_until_ms == 0 && std::ranges::all_of(tabs, [&](auto* tab) {
               return tab->IsPinned() && TabFolder(tab->GetContents()) == target.folder;
             })) {
    return false;  // Already there.
  }
  if (target.snooze_until_ms != 0 && (!target.pin || SnoozeStateAt(target.snooze_until_ms, NowMs()) != SnoozeState::kAsleep))
    return false;
  auto* model = browser->GetTabStripModel();
  // Tabs of a Space the window does not show (a card of the Spaces page): it stays in the Space it shows.
  const bool shown = source == ActiveSpace(browser);
  // The strip changes as tabs are pinned: keep them as they are in the strip, by identity.
  std::vector<tabs::TabInterface*> ordered = tabs;
  std::ranges::sort(ordered, {}, [model](auto* tab) { return model->GetIndexOfTab(tab); });
  std::vector<base::WeakPtr<tabs::TabInterface>> moving;
  for (auto* tab : ordered) moving.push_back(tab->GetWeakPtr());
  tabs::TabInterface* active = model->GetActiveTab();
  const bool active_moves = std::ranges::find(ordered, active) != ordered.end();
  model->ExitFocusMode(TabGroupFocusExitReason::kActiveTabGroupOperation);
  PauseSpaceRefresh(true);
  for (const auto& weak : moving) {
    tabs::TabInterface* tab = weak.get();
    if (!tab) continue;
    auto* contents = tab->GetContents();
    if (cross) SetTabSpace(contents, target.space);  // Leaves its folder too.
    if (!target.pin) continue;
    int index = model->GetIndexOfTab(tab);
    if (index == TabStripModel::kNoTab) continue;
    if (!tab->IsPinned()) index = model->SetTabPinned(index, true);
    SetTabFolder(contents, target.folder);
    // Last among the pins, so it joins the end of its list.
    const int last = model->IndexOfFirstNonPinnedTab() - 1;
    if (index != last) model->MoveWebContentsAt(index, last, /*select_after_move=*/false);
  }
  PauseSpaceRefresh(false);
  if (!target.folder.empty()) {
    std::vector<std::string> recent;
    for (const auto& value : prefs->GetList(kMoveRecentPref))
      if (value.is_string()) recent.push_back(value.GetString());
    PushMoveRecent(recent, target.folder);
    base::ListValue list;
    for (const auto& id : recent) list.Append(id);
    prefs->SetList(kMoveRecentPref, std::move(list));
  }
  if (target.snooze_until_ms != 0) {
    // They sleep where they were put; the window stays in the Space it was in.
    for (const auto& weak : moving)
      if (weak) SnoozeTab(weak.get(), target.snooze_until_ms);
    RefreshSpaces(browser, false);
  } else if (cross && shown) {
    // The Space opens on the tab in front, or the first moved tab, that is awake: a sleeping pin stays asleep.
    tabs::TabInterface* open = active_moves && !IsTabAsleep(active) ? active : nullptr;
    for (const auto& weak : moving)
      if (!open && weak && !IsTabAsleep(weak.get())) open = weak.get();
    if (open) {
      ScopedQuietActivation quiet;
      LoadStashed(open->GetContents());
      model->ActivateTabAt(model->GetIndexOfTab(open));
    }
    RefreshSpaces(browser, /*follow_active=*/open != nullptr);
  } else {
    RefreshSpaces(browser, false);
  }
  return true;
}

bool MoveTabsToCreatedSpace(const std::vector<tabs::TabInterface*>& tabs, std::string_view space) {
  if (tabs.empty() || !tabs.front()) return false;
  auto* browser = tabs.front()->GetBrowserWindowInterface();
  if (!browser || !HasSpaceID(browser->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref), space)) return false;
  auto* model = browser->GetTabStripModel();
  // The window already shows the new Space, so these tabs are not "in its
  // Space" any more: check what moving them needs instead.
  for (auto* tab : tabs)
    if (!tab || tab->GetBrowserWindowInterface() != browser || tab->IsSplit() || tab->GetGroup() ||
        IsFavorite(tab->GetContents()) || model->GetIndexOfTab(tab) == TabStripModel::kNoTab) return false;
  model->ExitFocusMode(TabGroupFocusExitReason::kActiveTabGroupOperation);
  for (auto* tab : tabs) SetTabSpace(tab->GetContents(), space);
  // The window shows the new Space: it opens on the tab in front when that moved, else on the first moved tab
  // that is awake; with none awake, a new tab keeps the Space from showing nothing.
  tabs::TabInterface* open = model->GetActiveTab();
  if (std::ranges::find(tabs, open) == tabs.end() || IsTabAsleep(open)) {
    open = nullptr;
    for (auto* tab : tabs)
      if (!open && !IsTabAsleep(tab)) open = tab;
  }
  if (open) {
    ScopedQuietActivation quiet;
    LoadStashed(open->GetContents());
    model->ActivateTabAt(model->GetIndexOfTab(open));
  } else {
    std::vector<tabs::TabInterface*> asleep(tabs.begin(), tabs.end());
    EnsureSpaceSurvivor(browser, asleep);
  }
  RefreshSpaces(browser);
  return true;
}

namespace {
inline constexpr int kSidebarDropIndicatorViewId = 2195;

// A page of a row, as the join preview shows it.
struct JoinPreviewPage {
  int32_t handle = 0;
  std::u16string name;
  ui::ImageModel icon;
};

// What the join preview shows of a row and the page dropped on it, read once when the pointer enters the row (names and icons are taken from what
// the views already show, never looked up during the drag).
struct JoinPreview {
  int32_t row = 0;      // The row's first page.
  int32_t dragged = 0;  // The dragged page.
  std::vector<JoinPreviewPage> pages;  // The row's pages, in order.
  JoinPreviewPage dropped;
  std::u16string row_name;  // The row's names one after another (a full split view shows them).
};

// The preview of a row with the place the dragged page would take in it.
struct JoinMark {
  std::shared_ptr<const JoinPreview> preview;
  int place = 0;
};

// The highlight on what a dragged row would do: an outline on the folder or
// Space icon it would drop into, a line where it would go, or, over a row's
// middle, the row as the drop would leave it (its pages in n + 1 equal
// segments, the dragged page's at the place the pointer is over, in a split
// view) or that the split view there is full.
class SidebarDropIndicator : public views::View {
  METADATA_HEADER(SidebarDropIndicator, views::View)

 public:
  SidebarDropIndicator() {
    SetID(kSidebarDropIndicatorViewId);
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    SetCanProcessEventsWithinSubtree(false);
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    GetViewAccessibility().SetIsIgnored(true);
  }
  void SetColor(SkColor color) {
    if (color_ == color) return;
    color_ = color;
    SchedulePaint();
  }
  enum class Style { kOutline, kLine, kJoin, kFull };
  void SetStyle(Style style) {
    if (style_ == style) return;
    style_ = style;
    SchedulePaint();
  }
  void SetRowName(const std::u16string& row) {
    if (row_name_ == row) return;
    row_name_ = row;
    SchedulePaint();
  }
  // The row the pointer is over, with its preview and the place shown (kJoin), drawn over `row`: the whole row in this view's coordinates (this
  // view covers only what shows of it). It repaints when the row or the place changes, not on every move.
  void SetJoin(const JoinMark& mark, const gfx::Rect& row) {
    if (join_.preview == mark.preview && join_.place == mark.place && row_ == row) return;
    join_ = mark;
    row_ = row;
    SchedulePaint();
  }
  // The row and place shown, kept for the drag (the previous place, for the hysteresis, and the names and icons).
  const JoinMark& join() const { return join_; }
  // The colours of the row it is drawn over, for a card of the Spaces page, which has its Space's own look; nullopt: the window's.
  struct Look {
    SkColor ground, ink;
    friend bool operator==(const Look&, const Look&) = default;
  };
  void SetLook(std::optional<Look> look) {
    if (look_ == look) return;
    look_ = look;
    SchedulePaint();
  }
  void ClearJoin() {
    join_ = JoinMark();
    row_ = gfx::Rect();
  }
  void Hide() {
    SetVisible(false);
    ClearJoin();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    if (style_ == Style::kJoin) {
      PaintJoin(canvas);
      return;
    }
    if (style_ == Style::kFull) {
      PaintFull(canvas);
      return;
    }
    if (style_ == Style::kLine) PaintDropLine(canvas, size(), color_);
    else PaintDropOutline(canvas, size(), color_);
  }

 private:
  // The row's background and the accent outline round it.
  void PaintRowGround(gfx::Canvas* canvas, const gfx::Rect& row, SkColor ground) {
    gfx::RectF bounds(row);
    bounds.Inset(1);
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(ground);
    canvas->DrawRoundRect(bounds, 8, flags);
  }
  void PaintRowOutline(gfx::Canvas* canvas, const gfx::Rect& row, SkColor mark) {
    gfx::RectF bounds(row);
    bounds.Inset(1);
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(2);
    flags.setColor(mark);
    canvas->DrawRoundRect(bounds, 8, flags);
  }

  Look LookNow(const ui::ColorProvider& colors) const {
    return look_.value_or(Look{colors.GetColor(kColorTabBackgroundActiveFrameActive), colors.GetColor(kColorTabForegroundActiveFrameActive)});
  }

  // Over the middle of a split view of four: it keeps its name and says it is
  // full. A row too narrow for the name shows the picture of two panes struck
  // through and "Full", or the picture alone.
  void PaintFull(gfx::Canvas* canvas) {
    const auto* colors = GetColorProvider();
    if (!colors) return;
    const SkColor ink = LookNow(*colors).ink;
    PaintRowGround(canvas, GetLocalBounds(), SkColorSetA(LookNow(*colors).ground, 255));
    const auto glyph = [&](float x, SkColor color) {
      // Two pages side by side, struck through: nothing more fits.
      cc::PaintFlags line;
      line.setAntiAlias(true);
      line.setStyle(cc::PaintFlags::kStroke_Style);
      line.setStrokeWidth(1.5f);
      line.setColor(color);
      const float top = (height() - 10) / 2.f;
      canvas->DrawRoundRect(gfx::RectF(x + 0.75f, top, 4.5f, 10), 1.5f, line);
      canvas->DrawRoundRect(gfx::RectF(x + 6.75f, top, 4.5f, 10), 1.5f, line);
      canvas->DrawLine(gfx::PointF(x, top + 10), gfx::PointF(x + 12, top), line);
    };
    const gfx::FontList font = gfx::FontList().DeriveWithSizeDelta(-1).DeriveWithWeight(gfx::Font::Weight::SEMIBOLD);
    if (width() < 110) {
      const std::u16string word = u"Full";
      const int words = gfx::GetStringWidth(word, font);
      const bool fits = 12 + 5 + words <= width() - 8;
      const int x = (width() - (fits ? 12 + 5 + words : 12)) / 2;
      glyph(x, ink);
      if (fits)
        canvas->DrawStringRectWithFlags(word, font, ink, gfx::Rect(x + 17, 0, words + 2, height()),
                                        gfx::Canvas::TEXT_ALIGN_LEFT);
    } else {
      const std::u16string words = u"Split is full";
      const int chip_width = gfx::GetStringWidth(words, font) + 14 + 17;
      const gfx::Rect chip(width() - chip_width - 5, (height() - 20) / 2, chip_width, 20);
      canvas->DrawStringRectWithFlags(row_name_, gfx::FontList(), SkColorSetA(ink, 150),
                                      gfx::Rect(12, 0, std::max(0, chip.x() - 18), height()),
                                      gfx::Canvas::TEXT_ALIGN_LEFT);
      cc::PaintFlags fill;
      fill.setAntiAlias(true);
      fill.setColor(ink);
      canvas->DrawRoundRect(gfx::RectF(chip), 10, fill);
      glyph(chip.x() + 7, color_utils::GetColorWithMaxContrast(ink));
      canvas->DrawStringRectWithFlags(words, font, color_utils::GetColorWithMaxContrast(ink),
                                      gfx::Rect(chip.x() + 24, chip.y(), chip.width() - 31, chip.height()),
                                      gfx::Canvas::TEXT_ALIGN_LEFT);
    }
    PaintRowOutline(canvas, GetLocalBounds(), SkColorSetA(ink, 150));
  }

  // Over a row's middle. The dragged row covers the one under it, so this draws what the drop would make of that row: n + 1 equal segments
  // (n pages, and one more for the dragged page), the row's pages in order with their icons and, where the segment has room, their names, and
  // the dragged page's segment at the place the pointer is over, on the accent that means "join". The place is the segment under the pointer
  // (JoinSlotAt), so what is drawn is what decides. A row too narrow for that, or one stacked, shows n + 1 small boxes, one at the middle of
  // each segment, the chosen one filled. The row is laid out from the whole row (`row_`), which a scrolled list may show only part of.
  void PaintJoin(gfx::Canvas* canvas) {
    const auto* colors = GetColorProvider();
    if (!colors || !join_.preview) return;
    const JoinPreview& preview = *join_.preview;
    const gfx::Rect row = row_.IsEmpty() ? GetLocalBounds() : row_;
    const SkColor ink = LookNow(*colors).ink;
    const int count = static_cast<int>(preview.pages.size()) + 1;
    const int place = std::clamp(join_.place, 0, count - 1);
    const bool rtl = base::i18n::IsRTL();
    PaintRowGround(canvas, row, SkColorSetA(LookNow(*colors).ground, 255));
    // Segment `index` of the row, in page order; the first is at the right in a right-to-left window.
    const auto segment = [&](int index) {
      const int from = JoinSegmentEdge(row.width(), count, index);
      const int to = JoinSegmentEdge(row.width(), count, index + 1);
      return gfx::Rect(rtl ? row.right() - to : row.x() + from, row.y(), to - from, row.height());
    };
    const bool boxes = row.width() < 110 || row.height() >= RowHeight() * 3 / 2;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    if (boxes) {
      for (int i = 0; i < count; ++i) {
        const gfx::Rect cell = segment(i);
        const int box_width = std::clamp(cell.width() - 6, 4, 14);
        const int box_height = std::min(10, std::max(4, row.height() - 8));
        const gfx::RectF box(cell.CenterPoint().x() - box_width / 2.f, row.CenterPoint().y() - box_height / 2.f, box_width, box_height);
        if (i == place) {
          flags.setStyle(cc::PaintFlags::kFill_Style);
          flags.setColor(ink);
        } else {
          flags.setStyle(cc::PaintFlags::kStroke_Style);
          flags.setStrokeWidth(1.5f);
          flags.setColor(SkColorSetA(ink, 150));
        }
        canvas->DrawRoundRect(box, 1.5f, flags);
      }
      PaintRowOutline(canvas, row, color_);
      return;
    }
    const gfx::FontList font;
    for (int i = 0; i < count; ++i) {
      const gfx::Rect cell = segment(i);
      const JoinPreviewPage& page = i == place ? preview.dropped : preview.pages[static_cast<size_t>(i < place ? i : i - 1)];
      if (i == place) {
        // Marked in the row's text colour: a theme's accent can be the row's own colour.
        gfx::RectF mark(cell);
        mark.Inset(gfx::InsetsF::VH(3, 2));
        flags.setStyle(cc::PaintFlags::kFill_Style);
        flags.setColor(SkColorSetA(ink, 44));
        canvas->DrawRoundRect(mark, 6, flags);
        flags.setStyle(cc::PaintFlags::kStroke_Style);
        flags.setStrokeWidth(1);
        flags.setColor(SkColorSetA(ink, 150));
        canvas->DrawRoundRect(mark, 6, flags);
      } else if (i > 0 && i != place + 1) {
        // A divider on the segment's start edge (the highlight has its own outline).
        const int x = rtl ? cell.right() : cell.x();
        flags.setStyle(cc::PaintFlags::kStroke_Style);
        flags.setStrokeWidth(1);
        flags.setColor(SkColorSetA(ink, 60));
        canvas->DrawLine(gfx::PointF(x, row.y() + 8), gfx::PointF(x, row.bottom() - 8), flags);
      }
      // The icon, and the name where the segment has room (the icon alone, centred, under ~56 px).
      const bool named = cell.width() >= 56;
      const int icon_x = named ? (rtl ? cell.right() - 8 - 16 : cell.x() + 8) : cell.x() + (cell.width() - 16) / 2;
      const int icon_y = row.y() + (row.height() - 16) / 2;
      if (!page.icon.IsEmpty()) {
        const gfx::ImageSkia icon = page.icon.Rasterize(colors);
        if (!icon.isNull())
          canvas->DrawImageInt(icon, 0, 0, icon.width(), icon.height(), icon_x, icon_y, 16, 16, /*filter=*/true);
      }
      if (named) {
        const gfx::Rect text = rtl ? gfx::Rect(cell.x() + 6, row.y(), std::max(0, icon_x - 6 - (cell.x() + 6)), row.height())
                                    : gfx::Rect(icon_x + 16 + 6, row.y(), std::max(0, cell.right() - 6 - (icon_x + 16 + 6)), row.height());
        canvas->DrawStringRectWithFlags(page.name, font, ink, text,
                                        rtl ? gfx::Canvas::TEXT_ALIGN_RIGHT : gfx::Canvas::TEXT_ALIGN_LEFT);
      }
    }
    PaintRowOutline(canvas, row, color_);
  }

  SkColor color_ = SK_ColorWHITE;
  Style style_ = Style::kOutline;
  std::u16string row_name_;
  JoinMark join_;
  std::optional<Look> look_;
  gfx::Rect row_;  // The whole row, in this view's coordinates (kJoin).
};
BEGIN_METADATA(SidebarDropIndicator)
END_METADATA

views::ViewTracker& ShownDropIndicator() {
  static base::NoDestructor<views::ViewTracker> tracker;
  return *tracker;
}

// What a row dragged over the Favorites grid turns into, as in Arc: a square tile with only the favicon, the size of the grid's tiles, which follows
// the pointer while the grid opens a slot for it (PinnedTabContainerView::CrescentFavoritesDropTile). Never a row, never an outline round the grid.
// Layer-backed and ignored by layout: moving it is a layer move.
class SidebarFavoriteTile : public views::View {
  METADATA_HEADER(SidebarFavoriteTile, views::View)

 public:
  SidebarFavoriteTile() {
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    layer()->SetOpacity(kShownOpacity);
    SetCanProcessEventsWithinSubtree(false);
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    GetViewAccessibility().SetIsIgnored(true);
  }
  // `key` names what the icon is of (a tab's handle): it is read again only when that changes.
  int key() const { return key_; }
  void SetIcon(int key, const ui::ImageModel& icon) {
    key_ = key;
    icon_ = icon;
    SchedulePaint();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    const auto* colors = GetColorProvider();
    if (!colors) return;
    PaintFavoriteDragTile(canvas, gfx::RectF(GetLocalBounds()), colors->GetColor(kColorTabBackgroundActiveFrameActive),
                          colors->GetColor(kColorTabForegroundActiveFrameActive), icon_.IsEmpty() ? gfx::ImageSkia() : icon_.Rasterize(colors));
  }

 private:
  static constexpr float kShownOpacity = 0.94f;
  int key_ = 0;
  ui::ImageModel icon_;
};
BEGIN_METADATA(SidebarFavoriteTile)
END_METADATA

views::ViewTracker& ShownFavoriteTile() {
  static base::NoDestructor<views::ViewTracker> tracker;
  return *tracker;
}

// The tile is not shown (the pointer left the grid, or the drag is over).
void HideFavoriteTile() {
  if (views::View* tile = ShownFavoriteTile().view()) tile->SetVisible(false);
}

// Shows the tile of `size` centred on `point_in_screen`, inside `region`. `icon` is asked once per `key`, when the tile is first shown for it.
void ShowFavoriteTile(views::View* region, const gfx::Point& point_in_screen, const gfx::Size& size, int key,
                      base::FunctionRef<ui::ImageModel()> icon) {
  auto* tile = static_cast<SidebarFavoriteTile*>(ShownFavoriteTile().view());
  if (tile && tile->parent() != region) {
    // Another window's (or a gone one's): taken off its sidebar, not left there hidden.
    views::View* old = tile->parent();
    if (old && old->life_cycle_state() == views::View::LifeCycleState::kAlive) old->RemoveChildViewT(tile);
    ShownFavoriteTile().SetView(nullptr);
    tile = nullptr;
  }
  if (!tile) {
    tile = region->AddChildView(std::make_unique<SidebarFavoriteTile>());
    ShownFavoriteTile().SetView(tile);
  }
  if (tile->key() != key || !tile->GetVisible()) tile->SetIcon(key, icon());
  gfx::Point at = point_in_screen;
  views::View::ConvertPointFromScreen(region, &at);
  gfx::Rect bounds(at.x() - size.width() / 2, at.y() - size.height() / 2, size.width(), size.height());
  bounds.AdjustToFit(region->GetLocalBounds());
  region->ReorderChildView(tile, region->children().size());
  if (tile->bounds() != bounds) tile->SetBoundsRect(bounds);
  tile->SetVisible(true);
}

// The dragged row's own preview and the join preview (kJoin, kFull) are never shown together: over a row's middle the row is drawn as the drop would
// leave it, with the dragged page in it, so a copy of the dragged row under the pointer would only show a sliver of itself round the preview. A tab
// drag draws the strip's own views, dragged, under the pointer: while the join preview shows they are made transparent (their layer's opacity, which
// no layout reads) and made as they were when the pointer leaves the join zone, at the drop and when the drag is cancelled (EndSidebarDrop). Which
// views they are is read once per drag, the first time it joins. The switch follows the preview's own, so it flaps as little as the preview does.
struct HeldDragPreview {
  explicit HeldDragPreview(views::View* view) { tracker.SetView(view); }
  views::ViewTracker tracker;
  float opacity = 1.f;
  bool hidden_by_us = false;
};
struct DragPreviews {
  bool collected = false;
  std::vector<std::unique_ptr<HeldDragPreview>> views;
};
DragPreviews& HeldDragPreviews() {
  static base::NoDestructor<DragPreviews> previews;
  return *previews;
}

// The dragged views under `view` (a row holds none: it is not searched).
void CollectDraggedViews(views::View* view, base::FunctionRef<bool(const views::View&)> dragging, std::vector<views::View*>& out) {
  for (views::View* child : view->children()) {
    if (dragging(*child)) {
      out.push_back(child);
      continue;
    }
    if (views::IsViewClass<TabView>(child) || views::IsViewClass<FolderPinButton>(child) || views::IsViewClass<SidebarDropIndicator>(child)) continue;
    CollectDraggedViews(child, dragging, out);
  }
}

// Shows or hides the views a tab drag draws under the pointer, without any change of layout.
void SetDraggedPreviewHidden(views::View* region, base::FunctionRef<bool(const views::View&)> dragging, bool hidden) {
  DragPreviews& previews = HeldDragPreviews();
  if (!hidden && previews.views.empty()) return;
  if (hidden && !previews.collected && region) {
    previews.collected = true;
    std::vector<views::View*> found;
    CollectDraggedViews(region, dragging, found);
    for (views::View* view : found) previews.views.push_back(std::make_unique<HeldDragPreview>(view));
  }
  for (const auto& held : previews.views) {
    views::View* view = held->tracker.view();
    ui::Layer* layer = view ? view->layer() : nullptr;
    if (!layer) continue;
    if (hidden && layer->opacity() > 0.f) {
      held->opacity = layer->opacity();
      held->hidden_by_us = true;
      layer->SetOpacity(0.f);
    } else if (!hidden && held->hidden_by_us) {
      held->hidden_by_us = false;
      layer->SetOpacity(held->opacity);
    }
  }
}

// The drag is over (dropped or cancelled): the views are as they were, and the next drag reads them again.
void ReleaseDraggedPreviews() {
  SetDraggedPreviewHidden(nullptr, [](const views::View&) { return false; }, /*hidden=*/false);
  DragPreviews& previews = HeldDragPreviews();
  previews.views.clear();
  previews.collected = false;
}

// A folder's group: its header row holds the folder's title.
bool IsFolderGroup(const views::View* view) {
  if (view->children().empty()) return false;
  for (const views::View* child : view->children().front()->children())
    if (views::IsViewClass<FolderPreviewTitle>(child)) return true;
  return false;
}

// Every folder shown under `view`, clipped to the list it scrolls in.
void AppendFolderDropZones(views::View* root, views::View* view, std::vector<SidebarDropZone>& zones) {
  for (views::View* child : view->children()) {
    if (!child->GetVisible()) continue;
    if (auto* title = views::AsViewClass<FolderPreviewTitle>(child)) {
      views::View* group = title->parent() ? title->parent()->parent() : nullptr;
      if (!group || !group->IsDrawn()) continue;
      gfx::Rect rect = group->GetBoundsInScreen();
      int depth = 0;
      for (views::View* up = group->parent(); up && up != root; up = up->parent()) {
        if (IsFolderGroup(up)) ++depth;
        if (auto* scroll = views::AsViewClass<views::ScrollView>(up)) {
          rect.Intersect(scroll->GetBoundsInScreen());
          // The sidebar's one list scroller (crescent/sidebar_list_scroll.h) shows only part of this one: a row it hides (under the footer) takes no drop.
          if (auto* list = SidebarListScrollOf(scroll)) rect.Intersect(list->GetBoundsInScreen());
          break;
        }
      }
      if (!rect.IsEmpty())
        zones.push_back({SidebarDropKind::kFolder, rect, depth, SidebarDropEdge(RowHeight()), title->folder_id()});
      continue;
    }
    AppendFolderDropZones(root, child, zones);
  }
}

// Shows `zone` as the drop's mark. Over a row's middle (kJoin, kFull), `join` is the row's preview and the place the dragged page would take in it:
// the indicator keeps it for the drag, and repaints only when the row or the place changes.
void ShowDropIndicator(views::View* region, const SidebarDropZone* zone, BrowserWindowInterface* browser,
                       const JoinMark* join = nullptr, const ThemeTokens* card = nullptr) {
  auto* indicator = static_cast<SidebarDropIndicator*>(ShownDropIndicator().view());
  if (indicator && indicator->parent() != region) {
    indicator->Hide();
    indicator = nullptr;
  }
  if (!zone) {
    if (indicator) indicator->Hide();
    return;
  }
  if (!indicator) {
    indicator = views::AsViewClass<SidebarDropIndicator>(region->GetViewByID(kSidebarDropIndicatorViewId));
    if (!indicator) indicator = region->AddChildView(std::make_unique<SidebarDropIndicator>());
    ShownDropIndicator().SetView(indicator);
  }
  // On top of the lists' own layers.
  region->ReorderChildView(indicator, region->children().size());
  gfx::Rect bounds = zone->rect;
  gfx::Point origin = bounds.origin();
  views::View::ConvertPointFromScreen(region, &origin);
  bounds.set_origin(origin);
  using Style = SidebarDropIndicator::Style;
  if (zone->kind == SidebarDropKind::kFolder) bounds.Inset(gfx::Insets::VH(0, 4));
  else if (zone->kind == SidebarDropKind::kSpace) bounds.Outset(2);
  indicator->SetStyle(zone->kind == SidebarDropKind::kJoin ? Style::kJoin
                      : zone->kind == SidebarDropKind::kFull ? Style::kFull
                                                             : Style::kOutline);
  indicator->SetRowName(zone->row_name);
  indicator->SetBoundsRect(bounds);
  if (join && join->preview && (zone->kind == SidebarDropKind::kJoin || zone->kind == SidebarDropKind::kFull)) {
    // The whole row in the indicator's coordinates: the indicator covers only what shows of it.
    gfx::Rect row = zone->row.IsEmpty() ? zone->rect : zone->row;
    gfx::Point row_origin = row.origin();
    views::View::ConvertPointFromScreen(region, &row_origin);
    indicator->SetJoin(*join, gfx::Rect(row_origin.x() - bounds.x(), row_origin.y() - bounds.y(), row.width(), row.height()));
  } else {
    indicator->ClearJoin();
  }
  indicator->SetLook(card ? std::optional(SidebarDropIndicator::Look{SkColor(card->tab_selected), SkColor(card->tab_selected_text)}) : std::nullopt);
  indicator->SetColor(SkColor(card ? card->accent : CurrentThemeTokens(browser->GetProfile()).accent));
  indicator->SetVisible(true);
}

}  // namespace

std::optional<SidebarFolderBlock> FolderBlockOf(const views::View& view) {
  if (view.children().empty() || !IsFolderGroup(view.children().front())) return std::nullopt;
  const views::View* header = view.children().front()->children().front();
  SidebarFolderBlock block{.holds = view.GetProperty(kHoldsPlaceKey), .header = header->height()};
  for (const views::View* child : header->children())
    if (const auto* title = views::AsViewClass<FolderPreviewTitle>(child)) block.id = title->folder_id();
  return block;
}

namespace {
// What a page is called in the join indicator: its name and emoji as its row shows them, else its title.
std::u16string PageName(tabs::TabInterface* tab) {
  content::WebContents* contents = tab->GetContents();
  std::u16string name = ShownTitle(contents);
  if (const auto emoji = PinEmoji(contents); !emoji.empty()) name = emoji + u" " + name;
  return name;
}

// The pages of the row `tab` is in, in order.
std::vector<tabs::TabInterface*> JoinRowPages(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  if (const auto split = tab->GetSplit()) return browser->GetTabStripModel()->GetSplitData(*split)->ListTabs();
  return {tab};
}

// The image a pin's row already shows for `tab`, if any (an unloaded pin's icon is loaded by its row, asynchronously).
ui::ImageModel RowImageOf(views::View* view, const tabs::TabInterface* tab) {
  for (views::View* child : view->children()) {
    if (auto* pin = views::AsViewClass<FolderPinButton>(child)) {
      if (pin->tab() == tab) {
        const auto& image = pin->GetImageModel(views::Button::STATE_NORMAL);
        if (image && !image->IsEmpty()) return *image;
      }
      continue;
    }
    // (a row of a card of the Spaces page)
    if (auto* row = views::AsViewClass<SidebarRowView>(child)) {
      if (row->RenameTab() == tab && tab) return row->IconModel();
      continue;
    }
    if (ui::ImageModel found = RowImageOf(child, tab); !found.IsEmpty()) return found;
  }
  return ui::ImageModel();
}

// The icon a page shows now: its own once it has loaded, else what its pin row shows, else a globe. Never a lookup of its own.
ui::ImageModel IconOfPage(views::View* region, tabs::TabInterface* tab) {
  auto* driver = favicon::ContentFaviconDriver::FromWebContents(tab->GetContents());
  if (driver && driver->FaviconIsValid() && !driver->GetFavicon().IsEmpty()) return ui::ImageModel::FromImage(driver->GetFavicon());
  if (region) {
    if (ui::ImageModel found = RowImageOf(region, tab); !found.IsEmpty()) return found;
  }
  return ui::ImageModel::FromVectorIcon(vector_icons::kGlobeIcon, kColorToolbarButtonIcon, 16);
}

// The preview of the row `row` is in with `dragged` dropped on it, and the place shown for it on the last move: the indicator's, while the pointer
// stays in that row (it is read once per row entered, not on every move: the names and icons are cached on the indicator). `region`: where the
// views that show the icons are.
struct JoinContext {
  std::shared_ptr<const JoinPreview> preview;
  std::optional<int> previous;
};
JoinContext JoinContextFor(BrowserWindowInterface* browser, views::View* region, tabs::TabInterface* row, tabs::TabInterface* dragged) {
  const std::vector<tabs::TabInterface*> pages = JoinRowPages(browser, row);
  if (auto* indicator = static_cast<SidebarDropIndicator*>(ShownDropIndicator().view())) {
    const JoinMark& shown = indicator->join();
    if (shown.preview && shown.preview->row == pages.front()->GetHandle().raw_value() &&
        shown.preview->dragged == dragged->GetHandle().raw_value())
      return {shown.preview, shown.place};
  }
  auto preview = std::make_shared<JoinPreview>();
  preview->row = pages.front()->GetHandle().raw_value();
  preview->dragged = dragged->GetHandle().raw_value();
  for (tabs::TabInterface* page : pages) {
    preview->pages.push_back({page->GetHandle().raw_value(), PageName(page), IconOfPage(region, page)});
    preview->row_name += (preview->row_name.empty() ? u"" : u" | ") + preview->pages.back().name;
  }
  preview->dropped = {dragged->GetHandle().raw_value(), PageName(dragged), IconOfPage(region, dragged)};
  return {std::move(preview), std::nullopt};
}

// The place a dragged page would take in the row `preview` is of, with the pointer at `x` over the whole row `row` (screen coordinates).
int JoinPlaceAt(const JoinContext& context, const gfx::Rect& row, int x) {
  TRACE_EVENT0("views", "Crescent.JoinSlot");
  return JoinSlotAt(row, static_cast<int>(context.preview->pages.size()), x, base::i18n::IsRTL(), context.previous);
}

// The page of the row the dragged page goes before at `place`; none at the end.
tabs::TabInterface* JoinAnchorAt(const JoinPreview& preview, int place) {
  if (place < 0 || static_cast<size_t>(place) >= preview.pages.size()) return nullptr;
  return tabs::TabHandle(preview.pages[static_cast<size_t>(place)].handle).Get();
}

// The dragged row's own place, kept showing while it is dragged (as Arc does): the strip's views for a dragged tab are drawn under the pointer, and
// the place they came from is an empty gap in the list, so a dimmed copy of the row is drawn there instead (the Spaces page's and the pin drags' rows
// stay where they are, faded, themselves). One per dragged row, on the sidebar, ignored by layout and by events: moved with the list as it scrolls
// (UpdateDragSources), and gone when the drag ends (EndSidebarDrop). It is not drawn while the copy that follows the pointer covers it.
class SidebarDragSource : public views::View {
  METADATA_HEADER(SidebarDragSource, views::View)

 public:
  // `tile`: the place of a Favorite, which shows its icon alone, in the middle.
  SidebarDragSource(const ui::ImageModel& icon, const std::u16string& title, bool tile) : icon_(icon), title_(title), tile_(tile) {
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    SetCanProcessEventsWithinSubtree(false);
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    GetViewAccessibility().SetIsIgnored(true);
  }
  // `row`: the whole place, in this view's coordinates (this view covers only what shows of it).
  void SetRow(const gfx::Rect& row) {
    if (row_ == row) return;
    row_ = row;
    SchedulePaint();
  }
  void OnPaint(gfx::Canvas* canvas) override {
    const auto* colors = GetColorProvider();
    if (!colors || row_.IsEmpty()) return;
    const SkColor ink = colors->GetColor(kColorTabForegroundActiveFrameActive);
    gfx::RectF bounds(row_);
    bounds.Inset(1);
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(ink, 22));
    canvas->DrawRoundRect(bounds, 8, flags);
    const bool rtl = base::i18n::IsRTL();
    const int icon_x = tile_ ? row_.x() + (row_.width() - kIconSize) / 2 : rtl ? row_.right() - 12 - kIconSize : row_.x() + 12;
    if (!icon_.IsEmpty()) {
      const gfx::ImageSkia icon = icon_.Rasterize(colors);
      if (tile_) canvas->SaveLayerAlpha(kTileIconAlpha);
      if (!icon.isNull())
        canvas->DrawImageInt(icon, 0, 0, icon.width(), icon.height(), icon_x, row_.y() + (row_.height() - kIconSize) / 2, kIconSize,
                             kIconSize, /*filter=*/true);
      if (tile_) canvas->Restore();
    }
    if (tile_) return;
    const int text_from = rtl ? row_.x() + 10 : icon_x + kIconSize + 6;
    const int text_to = rtl ? icon_x - 6 : row_.right() - 10;
    canvas->DrawStringRectWithFlags(title_, gfx::FontList(), SkColorSetA(ink, 110),
                                    gfx::Rect(text_from, row_.y(), std::max(0, text_to - text_from), row_.height()),
                                    rtl ? gfx::Canvas::TEXT_ALIGN_RIGHT : gfx::Canvas::TEXT_ALIGN_LEFT);
  }

 private:
  static constexpr int kIconSize = 16;
  static constexpr uint8_t kTileIconAlpha = 0x60;
  ui::ImageModel icon_;
  std::u16string title_;
  const bool tile_;
  gfx::Rect row_;
};
BEGIN_METADATA(SidebarDragSource)
END_METADATA

struct HeldDragSource {
  views::ViewTracker mark, source, parent;
  gfx::Rect slot;  // The place, in `parent`'s coordinates, as it was when the drag began.
};
struct HeldDragSources {
  std::vector<std::unique_ptr<HeldDragSource>> items;
  // The places the layouts give the dragged views (in the coordinates of their parents), as of the last layout: the view's own bounds are not its
  // place while it is dragged (it is laid out at the drag's offset, then moved under the pointer). Told by the layouts (NoteDraggedSlot), so that a
  // grid that grows, a tab that opens above, move the marks with the rows.
  std::map<const views::View*, gfx::Rect> slots;
  std::unique_ptr<views::ViewTracker> region;
  bool refresh_posted = false;
};
HeldDragSources& DragSources() {
  static base::NoDestructor<HeldDragSources> sources;
  return *sources;
}
std::vector<gfx::Rect> UpdateDragSources(views::View* region);  // (defined with the list's scroll helpers)

// The marks are gone (the drag is over, or begins again).
void ReleaseDragSources() {
  HeldDragSources& held = DragSources();
  for (const auto& item : held.items) {
    views::View* mark = item->mark.view();
    views::View* parent = mark ? mark->parent() : nullptr;
    if (parent && parent->life_cycle_state() == views::View::LifeCycleState::kAlive) parent->RemoveChildViewT(mark);
  }
  held.items.clear();
  held.slots.clear();
  held.region.reset();
  held.refresh_posted = false;
}

// The pages a dragged strip view stands for: a tab's, or a split view's.
std::vector<tabs::TabInterface*> DraggedViewPages(views::View* view) {
  std::vector<tabs::TabInterface*> pages;
  if (auto* tab_view = views::AsViewClass<TabView>(view)) {
    pages.push_back(const_cast<tabs::TabInterface*>(tab_view->GetTabInterface()));
  } else {
    for (views::View* pane : view->children())
      if (auto* pane_view = views::AsViewClass<TabView>(pane)) pages.push_back(const_cast<tabs::TabInterface*>(pane_view->GetTabInterface()));
  }
  std::erase(pages, nullptr);
  return pages;
}

}  // namespace

// The rows a dragged page can join by a drop onto their middle: loose rows,
// rows in folders and Today's, single pages and split views, as far as they
// show. Not Favorites, sleeping pins or the rows being dragged; a split view
// of four takes nothing and says so.
void AppendRowDropZones(views::View* root, views::View* view, const std::vector<tabs::TabInterface*>& dragged,
                        base::FunctionRef<bool(const views::View&)> dragging, std::vector<SidebarDropZone>& zones) {
  for (views::View* child : view->children()) {
    if (!child->GetVisible() || IsSpaceViewHidden(child) || dragging(*child)) continue;
    tabs::TabInterface* tab = nullptr;
    views::View* row = child;
    if (views::IsViewClass<SplitTabView>(child)) {
      // The tab strip's split view row: any of its pages stands for it.
      for (views::View* pane : child->children())
        if (auto* tab_view = views::AsViewClass<TabView>(pane)) {
          tab = const_cast<tabs::TabInterface*>(tab_view->GetTabInterface());
          break;
        }
    } else if (auto* tab_view = views::AsViewClass<TabView>(child)) {
      tab = const_cast<tabs::TabInterface*>(tab_view->GetTabInterface());
    } else if (auto* pin = views::AsViewClass<FolderPinButton>(child)) {
      if (pin->in_snoozed()) continue;
      tab = pin->tab();
      // A split view in a folder is one row of pages side by side, taken once.
      if (tab && tab->IsSplit()) {
        if (child != view->children().front()) continue;
        row = view;
      }
    } else {
      AppendRowDropZones(root, child, dragged, dragging, zones);
      continue;
    }
    if (!tab || !row->IsDrawn()) continue;
    const RowJoin answer = RowJoinFor(dragged, tab);
    if (answer == RowJoin::kNo) continue;
    const gfx::Rect whole = row->GetBoundsInScreen();
    gfx::Rect rect = whole;
    int depth = 0;
    for (views::View* up = row->parent(); up && up != root; up = up->parent()) {
      if (IsFolderGroup(up)) ++depth;
      if (auto* scroll = views::AsViewClass<views::ScrollView>(up)) {
        rect.Intersect(scroll->GetBoundsInScreen());
        if (auto* list = SidebarListScrollOf(scroll)) rect.Intersect(list->GetBoundsInScreen());  // (as above)
        break;
      }
    }
    if (rect.IsEmpty()) continue;
    zones.push_back({.kind = answer == RowJoin::kFull ? SidebarDropKind::kFull : SidebarDropKind::kJoin,
                     .rect = rect,
                     .depth = depth,
                     .edge = SidebarDropEdge(rect.height()),
                     .id = base::NumberToString(tab->GetHandle().raw_value()),
                     .row = whole});
  }
}

// Whether the drag holds exactly the pages of one pinned split view shown in
// the window's Space: it files into a folder as one row.
bool DragsPinnedSplit(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& dragged) {
  if (dragged.empty() || !dragged.front() || !dragged.front()->IsSplit()) return false;
  const auto split = *dragged.front()->GetSplit();
  for (tabs::TabInterface* tab : dragged)
    if (!tab || tab->GetBrowserWindowInterface() != browser || tab->GetSplit() != split || !tab->IsPinned() ||
        !IsTabInActiveSpace(browser, tab))
      return false;
  return browser->GetTabStripModel()->GetSplitData(split)->ListTabs().size() == dragged.size();
}

// Whether every dragged view under `view` is a single tab (not a split view
// or a group) shown in the window's Space. `any`: one was found.
bool DragsFilableTabs(views::View* view, BrowserWindowInterface* browser,
                      base::FunctionRef<bool(const views::View&)> dragging, bool& any) {
  for (views::View* child : view->children()) {
    if (dragging(*child)) {
      any = true;
      auto* tab_view = views::AsViewClass<TabView>(child);
      const tabs::TabInterface* tab = tab_view ? tab_view->GetTabInterface() : nullptr;
      if (!tab || tab->IsSplit() || !IsTabInActiveSpace(browser, tab)) return false;
      continue;
    }
    if (!DragsFilableTabs(child, browser, dragging, any)) return false;
  }
  return true;
}

SidebarDropTarget UpdateSidebarDrop(views::View* region, const gfx::Point& point_in_screen, bool favorites,
                                    const std::vector<tabs::TabInterface*>& dragged,
                                    base::FunctionRef<bool(const views::View&)> dragging) {
  SidebarDropTarget target;
  views::Widget* widget = region ? region->GetWidget() : nullptr;
  BrowserView* browser_view = widget ? BrowserView::GetBrowserViewForNativeWindow(widget->GetNativeWindow()) : nullptr;
  BrowserWindowInterface* browser = browser_view ? browser_view->browser() : nullptr;
  if (!browser) return target;
  // All or nothing: only a drag of single tabs shown in this Space drops on a
  // folder or a Space icon, and a whole pinned split view on a folder; a tab
  // dragged in from a window on another Space keeps its Space, which the
  // folders and MoveTabToSpace refuse. A single page can also join a row
  // (never a dragged split view). Anything else is Chromium's own drag, with
  // no target shown.
  std::vector<SidebarDropZone> zones;
  bool any = false;
  const bool filable = DragsFilableTabs(region, browser, dragging, any) && any;
  const bool split_row = !filable && DragsPinnedSplit(browser, dragged);
  if ((filable || split_row) && CanUseFolders(browser)) AppendFolderDropZones(region, region, zones);
  if (filable && !favorites)
    std::ranges::move(SpaceDropZones(widget->GetRootView(), browser), std::back_inserter(zones));
  target.joins = CanDragJoin(browser, dragged);
  if (target.joins) AppendRowDropZones(region, region, dragged, dragging, zones);
  // One row (a page that can join rows, or a pinned split view) moves by the
  // pointer, so that what it can drop onto stays under it.
  target.by_pointer = target.joins || split_row;
  const auto chosen = ResolveSidebarDrop(zones, point_in_screen);
  // Over a row: its preview (names and icons cached on the indicator while the pointer stays in it) and the place the dragged page would take.
  JoinMark mark;
  if (chosen && target.joins && (zones[*chosen].kind == SidebarDropKind::kJoin || zones[*chosen].kind == SidebarDropKind::kFull)) {
    int handle = 0;
    tabs::TabInterface* row = base::StringToInt(zones[*chosen].id, &handle) ? tabs::TabHandle(handle).Get() : nullptr;
    if (row) {
      const JoinContext context = JoinContextFor(browser, region, row, dragged.front());
      mark.preview = context.preview;
      zones[*chosen].row_name = context.preview->row_name;
      if (zones[*chosen].kind == SidebarDropKind::kJoin) {
        mark.place = JoinPlaceAt(context, zones[*chosen].row, point_in_screen.x());
        if (tabs::TabInterface* before = JoinAnchorAt(*context.preview, mark.place))
          target.join_before = base::NumberToString(before->GetHandle().raw_value());
      }
    }
  }
  ShowDropIndicator(region, chosen ? &zones[*chosen] : nullptr, browser, &mark);
  SetDraggedPreviewHidden(region, dragging, chosen.has_value() && (zones[*chosen].kind == SidebarDropKind::kJoin || zones[*chosen].kind == SidebarDropKind::kFull));
  if (!chosen) return target;
  const SidebarDropZone& zone = zones[*chosen];
  switch (zone.kind) {
    case SidebarDropKind::kFolder: target.folder = zone.id; break;
    case SidebarDropKind::kSpace: target.space = zone.id; break;
    case SidebarDropKind::kJoin: target.join = zone.id; break;
    case SidebarDropKind::kFull: target.full = true; break;
  }
  target.zone = zone.rect;
  return target;
}

void BeginDragSources(views::View* region, const std::vector<views::View*>& dragged) {
  ReleaseDragSources();
  if (!region) return;
  HeldDragSources& held = DragSources();
  held.region = std::make_unique<views::ViewTracker>(region);
  for (views::View* view : dragged) {
    views::View* parent = view ? view->parent() : nullptr;
    if (!parent || !view->GetVisible() || view->bounds().IsEmpty()) continue;
    const std::vector<tabs::TabInterface*> pages = DraggedViewPages(view);
    if (pages.empty()) continue;
    std::u16string title;
    for (tabs::TabInterface* page : pages) title += (title.empty() ? u"" : u" | ") + PageName(page);
    // Under the list, so that the copy that follows the pointer (a view in the list) is above the mark where they overlap.
    views::ScrollView* list = SidebarListScrollOf(view);
    views::View* host = list && list->parent() ? list->parent() : region;
    auto* mark = host->AddChildView(std::make_unique<SidebarDragSource>(IconOfPage(region, pages.front()), title, IsFavorite(pages.front()->GetContents())));
    if (host != region)
      if (const auto at = host->GetIndexOf(list)) host->ReorderChildView(mark, static_cast<int>(*at));
    mark->SetVisible(false);
    auto item = std::make_unique<HeldDragSource>();
    item->mark.SetView(mark);
    item->source.SetView(view);
    item->parent.SetView(parent);
    item->slot = view->bounds();
    held.items.push_back(std::move(item));
  }
}

// After the layout that moved a dragged view's place (a tab opened above, the Favorites grew a row): the marks are put where the rows are now, once the
// layout is done (never inside it).
void RefreshDragSources() {
  HeldDragSources& held = DragSources();
  held.refresh_posted = false;
  if (held.items.empty() || !held.region) return;
  UpdateDragSources(held.region->view());
}

void NoteDraggedSlot(const views::View* view, const gfx::Rect& slot) {
  HeldDragSources& held = DragSources();
  if (held.items.empty()) return;
  const auto [it, inserted] = held.slots.try_emplace(view, slot);
  if (!inserted) {
    if (it->second == slot) return;
    it->second = slot;
  }
  if (held.refresh_posted) return;
  held.refresh_posted = true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&RefreshDragSources));
}

void HideDropMark() {
  if (auto* indicator = static_cast<SidebarDropIndicator*>(ShownDropIndicator().view())) indicator->Hide();
}

namespace {
// The copy of a Favorite that is dragged among the rows (ShowFavoriteRow, defined with the row's ghost).
views::ViewTracker& ShownFavoriteRow() {
  static base::NoDestructor<views::ViewTracker> tracker;
  return *tracker;
}
void HideFavoriteRow() {
  if (views::View* row = ShownFavoriteRow().view()) row->SetVisible(false);
}
}  // namespace

void ShowFavoritesDrop(views::View* region, const gfx::Point& point_in_screen, const std::vector<tabs::TabInterface*>& dragged,
                       base::FunctionRef<bool(const views::View&)> dragging) {
  HideDropMark();
  HideFavoriteRow();
  UpdateDragSources(region);
  views::View* panel = region ? region->GetViewByID(kFoldersPanelID) : nullptr;
  auto* pinned = panel ? views::AsViewClass<PinnedTabContainerView>(panel->parent()) : nullptr;
  const std::optional<gfx::Rect> slot = pinned ? pinned->CrescentFavoritesDropTile() : std::nullopt;
  // (a split view is never a tile)
  const bool brings_tile = !dragged.empty() && std::ranges::none_of(dragged, [](tabs::TabInterface* tab) { return !tab || tab->IsSplit(); });
  if (!slot || !brings_tile) {
    HideFavoriteTile();
    SetDraggedPreviewHidden(region, dragging, false);
    return;
  }
  // The row under the pointer gives way to the tile: the dragged views are made transparent (as under the join preview), never moved.
  SetDraggedPreviewHidden(region, dragging, true);
  // The icon of the tab that becomes a Favorite (the first that is not one already); of Favorites alone, the first.
  const auto new_one = std::ranges::find_if(dragged, [](tabs::TabInterface* tab) { return !IsFavorite(tab->GetContents()); });
  tabs::TabInterface* first = new_one == dragged.end() ? dragged.front() : *new_one;
  ShowFavoriteTile(region, point_in_screen, slot->size(), first->GetHandle().raw_value(),
                   [&] { return IconOfPage(region, first); });
}

void EndSidebarDrop() {
  if (auto* indicator = static_cast<SidebarDropIndicator*>(ShownDropIndicator().view())) indicator->Hide();
  ShownDropIndicator().SetView(nullptr);
  HideFavoriteTile();
  if (views::View* row = ShownFavoriteRow().view()) {
    views::View* parent = row->parent();
    ShownFavoriteRow().SetView(nullptr);
    if (parent && parent->life_cycle_state() == views::View::LifeCycleState::kAlive) parent->RemoveChildViewT(row);
  }
  ReleaseDragSources();
  ReleaseDraggedPreviews();
}

// Row drags (study D1, part 2): a folder's pin or a folder itself, lifted
// out of its place. A copy of the row follows the pointer; an accent line
// shows where it would go among the pinned rows or Today, and an outline
// shows a folder, the Favorites or a Space icon it would drop into. A drop
// that can't happen says why on the copy, and nothing changes. The rows stay
// as they are while dragging; the sidebar is rebuilt after the drop.
namespace {
constexpr int kRowDragScrollBand = 28;
constexpr int kRowDragReasonHeight = 16;

class SidebarRowGhost : public views::View {
  METADATA_HEADER(SidebarRowGhost, views::View)

 public:
  SidebarRowGhost(const ui::ImageModel& icon, const std::u16string& text) {
    SetPaintToLayer();
    layer()->SetFillsBoundsOpaquely(false);
    layer()->SetOpacity(kShownOpacity);
    SetCanProcessEventsWithinSubtree(false);
    SetProperty(views::kViewIgnoredByLayoutKey, true);
    GetViewAccessibility().SetIsIgnored(true);
    icon_ = AddChildView(std::make_unique<views::ImageView>(icon));
    label_ = AddChildView(std::make_unique<views::Label>(text));
    reason_ = AddChildView(std::make_unique<views::Label>());
    for (views::Label* label : {label_.get(), reason_.get()}) {
      label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      label->SetSubpixelRenderingEnabled(false);
      label->SetElideBehavior(gfx::ELIDE_TAIL);
    }
    label_->SetEnabledColor(kColorTabForegroundActiveFrameActive);
    reason_->SetEnabledColor(kColorTabForegroundInactiveFrameActive);
    reason_->SetFontList(reason_->font_list().DeriveWithSizeDelta(-1));
    reason_->SetVisible(false);
  }
  // Whether the card changed height (a reason line came or went).
  bool SetReason(const std::u16string& reason) {
    const std::u16string text = reason.empty() ? std::u16string() : u"⊘ " + reason;
    const bool resized = reason_->GetVisible() != !reason.empty();
    if (reason_->GetText() != text) reason_->SetText(text);
    reason_->SetVisible(!reason.empty());
    SchedulePaint();
    return resized;
  }
  // The copy is not shown while the join preview shows the row with the dragged page in it (over the row's middle); it is as it was after.
  void SetPreviewHidden(bool hidden) { layer()->SetOpacity(hidden ? 0.f : kShownOpacity); }
  int GetCardHeight() const {
    return RowHeight() + (reason_->GetVisible() ? kRowDragReasonHeight - 2 : 0);
  }
  void Layout(PassKey) override {
    int x = 12;
    const gfx::Size icon = icon_->GetPreferredSize();
    icon_->SetBounds(x, (RowHeight() - icon.height()) / 2, icon.width(), icon.height());
    if (icon.width()) x += icon.width() + 6;
    label_->SetBounds(x, 0, std::max(0, width() - x - 10), RowHeight());
    reason_->SetBounds(12, RowHeight() - 6, std::max(0, width() - 22), kRowDragReasonHeight);
  }
  void OnPaint(gfx::Canvas* canvas) override {
    const auto* colors = GetColorProvider();
    if (!colors) return;
    gfx::RectF bounds(GetLocalBounds());
    bounds.Inset(1);
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(colors->GetColor(kColorTabBackgroundActiveFrameActive));
    canvas->DrawRoundRect(bounds, 8, flags);
    flags.setStyle(cc::PaintFlags::kStroke_Style);
    flags.setStrokeWidth(1);
    flags.setColor(SkColorSetA(colors->GetColor(kColorTabForegroundActiveFrameActive),
                               reason_->GetVisible() ? 90 : 40));
    canvas->DrawRoundRect(bounds, 8, flags);
  }

 private:
  static constexpr float kShownOpacity = 0.94f;
  raw_ptr<views::ImageView> icon_;
  raw_ptr<views::Label> label_;
  raw_ptr<views::Label> reason_;
};
BEGIN_METADATA(SidebarRowGhost)
END_METADATA

// Out of the grid a dragged Favorite is a row, as a dragged pin's copy is: its icon and title follow the pointer (`point`, screen) over the pins and Today
// alike. (The strip's own view of it is a tile without a name, cut off where the pins end.) `reason`: why it cannot be dropped there.
void ShowFavoriteRow(views::View* region, const gfx::Point& point, const std::vector<tabs::TabInterface*>& dragged, const std::u16string& reason) {
  auto* row = static_cast<SidebarRowGhost*>(ShownFavoriteRow().view());
  if (!row) {
    row = region->AddChildView(std::make_unique<SidebarRowGhost>(
        IconOfPage(region, dragged.front()), dragged.size() > 1 ? base::NumberToString16(dragged.size()) + u" tabs" : PageName(dragged.front())));
    ShownFavoriteRow().SetView(row);
  }
  row->SetReason(reason);
  gfx::Point at = point;
  views::View::ConvertPointFromScreen(region, &at);
  constexpr int kInset = 12;
  const int height = row->GetCardHeight();
  row->SetBounds(kInset, std::clamp(at.y() - RowHeight() / 2, 0, std::max(0, region->height() - height)), std::max(0, region->width() - 2 * kInset), height);
  region->ReorderChildView(row, region->children().size());
  row->SetVisible(true);
}

// What a row drag is over, and how that shows.
struct RowDragTarget {
  enum class Kind { kNone, kPlace, kToday, kFavorites, kSpace, kJoin };
  Kind kind = Kind::kNone;
  RowPlace place;                                    // kPlace.
  base::WeakPtr<tabs::TabInterface> join;            // kJoin: a page of the row to join.
  base::WeakPtr<tabs::TabInterface> join_before;     // kJoin: the row's page the dragged page goes before; none: after the last.
  JoinMark join_mark;                                // kJoin: the row's preview and the place shown.
  base::WeakPtr<tabs::TabInterface> before, after;   // kToday: the neighbours, if any.
  std::string space;                                 // kSpace.
  std::optional<gfx::Rect> favorite_tile;            // kFavorites: the slot the grid opens for the row (screen); the row's preview is a tile that size.
  int favorite_slot = -1;                            // kFavorites: the place in the grid it takes (0 first); -1: the end.
  std::u16string refusal;                            // Why it can't drop here.
  std::optional<SidebarDropZone> outline;
  std::optional<gfx::Rect> line;                     // Screen; the line runs through its middle.
};

// Whether `view` and every view above it are alive (not being destroyed).
bool IsAliveChain(const views::View* view) {
  if (!view) return false;
  for (; view; view = view->parent())
    if (view->life_cycle_state() != views::View::LifeCycleState::kAlive) return false;
  return true;
}

// The scroll view `view` scrolls in; for the sidebar's rows that is the one list scroller (crescent/sidebar_list_scroll.h), whose viewport is what shows
// of them, not the strip's own pinned or Today scroll view, which is as tall as all its rows.
views::ScrollView* ScrollAncestor(views::View* view) {
  for (views::View* up = view ? view->parent() : nullptr; up; up = up->parent())
    if (auto* scroll = views::AsViewClass<views::ScrollView>(up)) {
      if (auto* list = SidebarListScrollOf(scroll)) return list;
      return scroll;
    }
  return nullptr;
}

// A list's bounds as far as they show.
gfx::Rect ShownInScreen(views::View* view) {
  gfx::Rect rect = view->GetBoundsInScreen();
  if (auto* scroll = ScrollAncestor(view)) rect.Intersect(scroll->GetBoundsInScreen());
  return rect;
}

// Moves the marks to where their places are now (the list may have scrolled), and returns each place on screen, whole. Called on each move of a
// drag by the line and after each scroll of it: a bounds change of a few views, no layout. A mark is not drawn where a copy that follows the pointer is
// (the dragged views, as they show now, transformed under the pointer; the ones drawn nowhere are not copies).
std::vector<gfx::Rect> UpdateDragSources(views::View* region) {
  std::vector<gfx::Rect> places;
  HeldDragSources& held = DragSources();
  if (!region || held.items.empty()) return places;
  std::vector<gfx::Rect> copies;
  for (const auto& item : held.items)
    if (views::View* source = item->source.view(); source && source->GetVisible()) copies.push_back(source->GetBoundsInScreen());
  for (const auto& item : held.items) {
    auto* mark = static_cast<SidebarDragSource*>(item->mark.view());
    views::View* parent = item->parent.view();
    views::View* host = mark ? mark->parent() : nullptr;
    if (!mark || !parent || !host) continue;
    // Its place as the last layout left it (else as it was when the drag began), mirrored in a right-to-left window as views draw it.
    gfx::Rect slot = item->slot;
    if (const auto it = held.slots.find(item->source.view()); it != held.slots.end()) slot = it->second;
    // (a Favorite's tile, while the grid has the drag: its slot is the mark)
    if (slot.IsEmpty()) {
      mark->SetVisible(false);
      continue;
    }
    // Kept on top of the list, the grid is drawn lower than it is laid out.
    if (auto* pinned = views::AsViewClass<PinnedTabContainerView>(parent)) {
      const auto pages = item->source.view() ? DraggedViewPages(item->source.view()) : std::vector<tabs::TabInterface*>();
      if (!pages.empty() && IsFavorite(pages.front()->GetContents())) slot.Offset(0, pinned->CrescentStickyHeader().header);
    }
    gfx::Rect place = views::View::ConvertRectToTarget(parent, host, parent->GetMirroredRect(slot));
    views::View::ConvertRectToScreen(host, &place);
    places.push_back(place);
    // Only what shows of the list, and not under a copy.
    gfx::Rect shown = place;
    if (views::View* source = item->source.view())
      if (views::ScrollView* scroll = ScrollAncestor(source)) shown.Intersect(scroll->GetBoundsInScreen());
    bool drawn = !shown.IsEmpty();
    for (const gfx::Rect& copy : copies)
      drawn = drawn && (copy.x() >= place.right() || copy.right() <= place.x() || SourceMarkShown(place.y(), place.bottom(), copy.y(), copy.bottom()));
    if (mark->GetVisible() != drawn) mark->SetVisible(drawn);
    if (!drawn) continue;
    gfx::Point origin = shown.origin();
    views::View::ConvertPointFromScreen(host, &origin);
    const gfx::Rect bounds(origin, shown.size());
    if (mark->bounds() != bounds) mark->SetBoundsRect(bounds);
    mark->SetRow(gfx::Rect(place.x() - shown.x(), place.y() - shown.y(), place.width(), place.height()));
  }
  return places;
}

// The tab a strip row stands for: the tab, or a split's first pane.
tabs::TabInterface* StripRowTab(views::View* view) {
  const TabView* tab_view = views::AsViewClass<TabView>(view);
  for (views::View* pane : view->children()) {
    if (tab_view) break;
    tab_view = views::AsViewClass<TabView>(pane);
  }
  return tab_view ? const_cast<tabs::TabInterface*>(tab_view->GetTabInterface()) : nullptr;
}

FolderPinButton* RowPin(views::View* view) {
  if (auto* pin = views::AsViewClass<FolderPinButton>(view)) return pin;
  for (views::View* child : view->children())
    if (auto* pin = views::AsViewClass<FolderPinButton>(child)) return pin;
  return nullptr;
}

// The pinned outline as rows, top to bottom, and each row's whole extent (a
// folder with everything shown inside it).
struct OutlineRows {
  std::vector<SidebarRow> rows;
  std::vector<gfx::Rect> blocks;
  std::vector<raw_ptr<tabs::TabInterface>> pages;  // A pin row's (first) page; null for a folder.
};

void AppendFolderRows(views::View* group, const std::string& list, int depth, OutlineRows& out) {
  views::View* header = group->children().front();
  FolderPreviewTitle* title = nullptr;
  for (views::View* child : header->children())
    if ((title = views::AsViewClass<FolderPreviewTitle>(child))) break;
  if (!title || !header->IsDrawn()) return;
  const size_t at = out.rows.size();
  out.rows.push_back({header->GetBoundsInScreen(), true, false, title->folder_id(), list, depth});
  out.blocks.push_back(group->GetBoundsInScreen());
  out.pages.push_back(nullptr);
  for (size_t i = 1; i < group->children().size(); ++i) {
    views::View* child = group->children()[i];
    if (!child->GetVisible()) continue;
    if (IsFolderGroup(child)) {
      AppendFolderRows(child, title->folder_id(), depth + 1, out);
    } else if (auto* pin = RowPin(child); pin && pin->tab()) {
      out.rows.push_back({child->GetBoundsInScreen(), false, false, TabArchiveIdentity(pin->tab()->GetContents()),
                          title->folder_id(), depth + 1});
      out.blocks.push_back(child->GetBoundsInScreen());
      out.pages.push_back(pin->tab());
    }
  }
  out.rows[at].expanded = !title->collapsed();
}

// `dragging`: whether a view is a dragged one (a tab drag's): it is no row to drop on or beside.
OutlineRows CollectOutlineRows(views::View* container, base::FunctionRef<bool(const views::View&)> dragging) {
  OutlineRows out;
  std::vector<views::View*> children;
  for (views::View* child : container->children())
    if (child->GetVisible() && !child->bounds().IsEmpty() && !dragging(*child)) children.push_back(child);
  std::ranges::stable_sort(children, {}, [](views::View* view) { return view->y(); });
  for (views::View* child : children) {
    if (!child->children().empty() && IsFolderGroup(child->children().front())) {
      for (views::View* group : child->children())
        if (group->GetVisible() && IsFolderGroup(group)) AppendFolderRows(group, "", 0, out);
      continue;
    }
    if (IsSpaceViewHidden(child)) continue;
    auto* tab = StripRowTab(child);
    if (!tab || !tab->IsPinned() || IsFavorite(tab->GetContents())) continue;
    out.rows.push_back({child->GetBoundsInScreen(), false, false, TabArchiveIdentity(tab->GetContents()), "", 0});
    out.blocks.push_back(child->GetBoundsInScreen());
    out.pages.push_back(tab);
  }
  return out;
}

// Today's rows (a split is one row): their bounds and first and last tabs.
struct TodayRow {
  gfx::Rect rect;
  raw_ptr<tabs::TabInterface> first = nullptr;
  raw_ptr<tabs::TabInterface> last = nullptr;
  gfx::Rect whole;  // `rect` before it is clipped to what shows of the list.
};
void AppendTodayRows(views::View* view, std::vector<TodayRow>& out, base::FunctionRef<bool(const views::View&)> dragging) {
  for (views::View* child : view->children()) {
    if (!child->GetVisible() || IsSpaceViewHidden(child) || dragging(*child)) continue;
    if (auto* tab_view = views::AsViewClass<TabView>(child)) {
      auto* tab = const_cast<tabs::TabInterface*>(tab_view->GetTabInterface());
      if (!tab || tab->IsPinned()) continue;
      if (!out.empty() && tab->GetSplit() && out.back().last->GetSplit() == tab->GetSplit()) {
        out.back().rect.Union(child->GetBoundsInScreen());
        out.back().whole = out.back().rect;
        out.back().last = tab;
        continue;
      }
      out.push_back({child->GetBoundsInScreen(), tab, tab, child->GetBoundsInScreen()});
      continue;
    }
    AppendTodayRows(child, out, dragging);
  }
}

// The rows as they show, top to bottom: a walk of the views finds the rows in the order of their views, which is not the order they show in once a
// tab has been moved (RowOrderByTop).
void SortTodayRows(std::vector<TodayRow>& rows) {
  std::vector<gfx::Rect> rects;
  for (const TodayRow& row : rows) rects.push_back(row.rect);
  std::vector<TodayRow> sorted;
  for (const size_t i : RowOrderByTop(rects)) sorted.push_back(rows[i]);
  rows = std::move(sorted);
}

views::View* FindToday(views::View* view) {
  if (views::IsViewClass<UnpinnedTabContainerView>(view)) return view;
  for (views::View* child : view->children())
    if (auto* found = FindToday(child)) return found;
  return nullptr;
}

std::map<std::string, std::string> FolderParents(const base::DictValue& data) {
  std::map<std::string, std::string> out;
  if (const auto* folders = data.FindList("folders"))
    for (const auto& value : *folders) {
      const auto* record = SidebarFolderRecord(value);
      if (record) out[*record->FindString("id")] = *record->FindString("parent_id");
    }
  return out;
}

base::DictValue* MutableFolder(base::DictValue& data, std::string_view id) {
  if (auto* folders = data.FindList("folders"))
    for (auto& value : *folders)
      if (const auto* record = SidebarFolderRecord(value); record && *record->FindString("id") == id) return &value.GetDict();
  return nullptr;
}

// One list of the active Space's pinned outline, in display order: "" the
// top level, else a folder (as the pinned section and the folders draw it).
// `without`: pins read as already gone from the list.
// `in_space`: the Space whose list this is (empty: the window's shown one), for the Spaces page, whose cards read any Space of the Profile.
std::vector<SourceItem> OutlineOrder(BrowserWindowInterface* browser, const base::DictValue& data,
                                     const std::string& list,
                                     std::map<std::string, tabs::TabInterface*>* tabs_by_id,
                                     const std::set<std::string>& without = {},
                                     const std::string& appended = {},
                                     const std::string& in_space = {}) {
  const auto active = in_space.empty() ? ActiveSpace(browser) : in_space;
  const auto imported = list.empty() ? PresentedImportedIDs(browser) : std::set<std::string>();
  std::vector<std::string> identities;
  std::optional<split_tabs::SplitTabId> last_split;
  for (auto* tab : *browser->GetTabStripModel()) {
    if (!tab->IsPinned() || IsFavorite(tab->GetContents()) || SpaceForTab(browser, tab) != active ||
        TabFolder(tab->GetContents()) != list || IsTabAsleep(tab)) continue;  // A sleeping pin is not in the list shown.
    const auto id = TabArchiveIdentity(tab->GetContents());
    if (imported.contains(id) || without.contains(id)) continue;
    // A split view is one row; its first pane stands for it.
    const auto split = tab->GetSplit();
    if (split && split == last_split) continue;
    last_split = split;
    identities.push_back(id);
    if (tabs_by_id) (*tabs_by_id)[id] = tab;
  }
  // A pin about to be made, after all the others.
  if (!appended.empty()) identities.push_back(appended);
  std::vector<std::string> folder_ids;
  std::vector<OutlinePlacement> placements;
  const auto children = IndexSidebarFolderChildren(data, active);
  if (const auto it = children.find(list); it != children.end())
    for (const auto* record : it->second) {
      folder_ids.push_back(*record->FindString("id"));
      placements.push_back(ReadOutlinePlacement(*record));
    }
  AnchorAwake(browser, active, list, identities, placements);
  std::vector<SourceItem> order;
  for (const auto& item : OrderOutlineList(identities, placements, /*unplaced_first=*/list.empty()))
    order.push_back(item.folder ? SourceItem{folder_ids[item.index], true} : SourceItem{identities[item.index], false});
  return order;
}

bool SameOrder(const std::vector<SourceItem>& a, const std::vector<SourceItem>& b) {
  return std::ranges::equal(a, b, [](const SourceItem& x, const SourceItem& y) {
    return x.id == y.id && x.folder == y.folder;
  });
}

// The folders of one list get the places that reproduce `order`.
void WritePlacements(base::DictValue& data, const std::vector<SourceItem>& order) {
  for (const auto& [id, placement] : PlacementsForOrder(order))
    if (auto* record = MutableFolder(data, id)) WriteOutlinePlacement(*record, placement);
}

// The pages of `tab`'s row: itself, or its split view's pages.
std::vector<tabs::TabInterface*> RowTabs(TabStripModel* model, tabs::TabInterface* tab) {
  if (const auto split = tab->GetSplit()) return model->GetSplitData(*split)->ListTabs();
  return {tab};
}

// Moves `tab` just before `before` (or just after `after`), keeping splits whole.
void MoveTabBeside(TabStripModel* model, tabs::TabInterface* tab, tabs::TabInterface* before,
                   tabs::TabInterface* after) {
  const int from = model->GetIndexOfTab(tab);
  if (from == TabStripModel::kNoTab) return;
  int to = from;
  if (before) {
    if (const auto split = before->GetSplit()) before = model->GetSplitData(*split)->ListTabs().front();
    to = model->GetIndexOfTab(before);
    if (to == TabStripModel::kNoTab) return;
    if (from < to) --to;
  } else if (after) {
    if (const auto split = after->GetSplit()) after = model->GetSplitData(*split)->ListTabs().back();
    to = model->GetIndexOfTab(after);
    if (to == TabStripModel::kNoTab) return;
    if (from > to) ++to;
  }
  if (to != from) model->MoveWebContentsAt(from, to, /*select_after_move=*/false);
}

// The same for a pinned row: a split view moves whole.
void MoveRowBeside(TabStripModel* model, tabs::TabInterface* tab, tabs::TabInterface* before,
                   tabs::TabInterface* after, bool pinned = true) {
  const auto split = tab->GetSplit();
  if (!split) {
    MoveTabBeside(model, tab, before, after);
    return;
  }
  const auto pages = RowTabs(model, tab);
  const int from = model->GetIndexOfTab(pages.front());
  const int size = static_cast<int>(pages.size());
  tabs::TabInterface* next_to = before ? before : after;
  if (from == TabStripModel::kNoTab || !next_to || next_to->GetSplit() == split) return;
  const auto neighbours = RowTabs(model, next_to);
  const int first = model->GetIndexOfTab(neighbours.front());
  const int last = model->GetIndexOfTab(neighbours.back());
  if (first == TabStripModel::kNoTab || last == TabStripModel::kNoTab) return;
  const int to = SplitRowTargetIndex(from, size, first, last, /*before=*/before != nullptr);
  if (to != from) model->MoveSplitTo(*split, to, pinned, std::nullopt);
}

// "Keep This Order": the order the rule shows becomes the folder's own (Manual): the pins move in the tab strip
// and the subfolders' places are written, so what you see stays.
void KeepFolderOrder(BrowserWindowInterface* browser, const std::string& folder) {
  if (!browser || !CanUseFolders(browser)) return;
  auto* prefs = browser->GetProfile()->GetPrefs();
  auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
  const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
  const std::string active = SpaceOfFolder(browser, folder);
  if (!IsFolderInSpace(draft, spaces, folder, active)) return;
  const auto* own = FindSidebarFolder(draft, folder);
  if (!own || ReadFolderSort(*own) == FolderSort::kManual || FolderHoldsSplit(browser, folder)) return;
  // The folder's rows as the panel builds them.
  std::map<std::string, tabs::TabInterface*> tabs_by_id;
  const auto manual_order = OutlineOrder(browser, draft, folder, &tabs_by_id, {}, {}, active);
  std::vector<std::string> identities;
  std::vector<tabs::TabInterface*> row_tabs;
  std::vector<const base::DictValue*> list_folders;
  std::vector<OutlinePlacement> placements;
  std::map<std::string, size_t> pin_index, folder_index;
  const auto children = IndexSidebarFolderChildren(draft, active);
  if (const auto it = children.find(folder); it != children.end())
    for (const auto* record : it->second) {
      folder_index[*record->FindString("id")] = list_folders.size();
      list_folders.push_back(record);
      placements.push_back(ReadOutlinePlacement(*record));
    }
  for (const auto& item : manual_order)
    if (!item.folder) {
      pin_index[item.id] = identities.size();
      identities.push_back(item.id);
      row_tabs.push_back(tabs_by_id.at(item.id));
    }
  std::map<std::string, std::vector<tabs::TabInterface*>> pins;
  for (auto* tab : *browser->GetTabStripModel())
    if (tab->IsPinned() && !IsFavorite(tab->GetContents()) && SpaceForTab(browser, tab) == active && !IsTabAsleep(tab))
      pins[TabFolder(tab->GetContents())].push_back(tab);
  AnchorAwake(browser, active, folder, identities, placements);
  const auto shown = SortedOutlineFor(*own, OrderOutlineList(identities, placements, /*unplaced_first=*/false),
                                             row_tabs, list_folders, children, pins);
  std::vector<SourceItem> order;
  for (const auto& item : shown)
    order.push_back(item.folder ? SourceItem{*list_folders[item.index]->FindString("id"), true}
                                : SourceItem{identities[item.index], false});
  WritePlacements(draft, order);
  OrderFolderRecords(draft, order);
  for (auto& value : *draft.FindList("folders")) {
    auto& record = value.GetDict();
    if (*record.FindString("id") == folder) WriteFolderSort(record, FolderSort::kManual);
  }
  if (!IsValidSidebarFolders(draft, spaces)) return;
  // The pins follow each other in the strip, in the order shown.
  auto* model = browser->GetTabStripModel();
  tabs::TabInterface* previous = nullptr;
  for (const auto& item : order) {
    if (item.folder) continue;
    auto* tab = tabs_by_id.at(item.id);
    if (previous) MoveTabBeside(model, tab, nullptr, previous);
    previous = tab;
  }
  prefs->SetDict(kSidebarFoldersPref, std::move(draft));
  RefreshSpaces(browser, false);
}

// A pin (`tab`, a split view's first page) or a folder (`folder`) of Space `active`, which sat in list `from_list`, goes to `place` in a list of the same Space: the
// order of that list is written (and the pin moved beside its new neighbours in the strip), the folder re-parented. What the sidebar's drop does, for any Space of the
// window's Profile (the Spaces page's cards). False when nothing was changed.
bool PlaceRowInSpace(BrowserWindowInterface* browser, const std::string& active, tabs::TabInterface* tab,
                     const std::string& folder, const std::string& from_list, RowPlace place) {
  auto* model = browser->GetTabStripModel();
  auto* prefs = browser->GetProfile()->GetPrefs();
  const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
  content::WebContents* contents = tab ? tab->GetContents() : nullptr;
  // In a folder that a rule orders: no new place by hand inside it; from elsewhere the tab joins the end of its
  // manual order (the rule shows where it lands).
  if (!place.list.empty() && FolderSortOf(browser, place.list) != FolderSort::kManual) {
    if (place.list == from_list) return false;
    place.before.clear();
    place.first = false;
  }
  auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
  if (!place.list.empty() && !IsFolderInSpace(draft, spaces, place.list, active)) return false;
  const SourceItem moved = tab ? SourceItem{TabArchiveIdentity(contents), false} : SourceItem{folder, true};
  std::map<std::string, tabs::TabInterface*> tabs_by_id;
  const auto source_order = OutlineOrder(browser, draft, from_list, nullptr, {}, {}, active);
  const auto order = MoveInOrder(OutlineOrder(browser, draft, place.list, &tabs_by_id, {}, {}, active), moved, place);
  if (place.list == from_list && SameOrder(order, source_order)) return false;
  if (!tab && place.list != from_list &&
      (IsWithinFolder(FolderParents(draft), place.list, folder) ||
       !MoveSidebarFolder(draft, spaces, folder, place.list))) {
    return false;
  }
  // The list it joins gets its new order; the list it left keeps its own.
  WritePlacements(draft, order);
  OrderFolderRecords(draft, order);
  if (place.list != from_list) {
    auto rest = source_order;
    std::erase_if(rest, [&](const SourceItem& item) { return item.id == moved.id && item.folder == moved.folder; });
    WritePlacements(draft, rest);
  }
  if (!IsValidSidebarFolders(draft, spaces)) return false;
  if (tab) {
    // Pins keep Chromium's order: the pin goes beside its new neighbours.
    const auto at = std::ranges::find_if(order, [&](const SourceItem& item) { return item.id == moved.id && !item.folder; });
    tabs::TabInterface* before = nullptr;
    tabs::TabInterface* after = nullptr;
    for (auto it = std::next(at); it != order.end() && !before; ++it)
      if (!it->folder && tabs_by_id.contains(it->id)) before = tabs_by_id[it->id];
    for (auto it = at; it != order.begin() && !before && !after;) {
      --it;
      if (!it->folder && tabs_by_id.contains(it->id)) after = tabs_by_id[it->id];
    }
    for (tabs::TabInterface* page : RowTabs(model, tab)) SetTabFolder(page->GetContents(), place.list);
    MoveRowBeside(model, tab, before, after);
  }
  prefs->SetDict(kSidebarFoldersPref, std::move(draft));
  RefreshSpaces(browser, false);
  return true;
}

void ApplyRowDrop(base::WeakPtr<BrowserWindowInterface> window, base::WeakPtr<tabs::TabInterface> dragged,
                  std::string folder, std::string from_list, RowDragTarget target) {
  const ScopedRowDrop dropping;
  if (!window || !CanUseFolders(window.get()) || target.kind == RowDragTarget::Kind::kNone) return;
  auto* browser = window.get();
  auto* model = browser->GetTabStripModel();
  auto* prefs = browser->GetProfile()->GetPrefs();
  const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
  const auto active = ActiveSpace(browser);
  tabs::TabInterface* tab = folder.empty() ? dragged.get() : nullptr;
  // The sidebar may have changed since the drop: the pin or folder must
  // still be where it was dragged from.
  if (folder.empty()) {
    if (!tab || tab->GetBrowserWindowInterface() != browser || !tab->IsPinned() ||
        model->GetIndexOfTab(tab) == TabStripModel::kNoTab || SpaceForTab(browser, tab) != active ||
        IsFavorite(tab->GetContents()) || TabFolder(tab->GetContents()) != from_list) return;
  } else if (!IsFolderInSpace(prefs->GetDict(kSidebarFoldersPref), spaces, folder, active)) {
    return;
  }
  // A split view moves as one row among the pinned rows, and nowhere else.
  if (tab && tab->IsSplit() && target.kind != RowDragTarget::Kind::kPlace) return;
  content::WebContents* contents = tab ? tab->GetContents() : nullptr;
  // A snoozed row dragged out wakes where it is dropped: the same change as its own wake (a due pin loses its label too, as opening it does).
  if (contents && SnoozeUntil(contents) != 0) WakeTab(tab);
  switch (target.kind) {
    case RowDragTarget::Kind::kNone:
      return;
    case RowDragTarget::Kind::kSpace:
      if (!tab) return;
      SetTabFolder(contents, "");
      if (!MoveTabToSpace(tab, target.space)) {
        SetTabFolder(contents, from_list);
        RefreshSpaces(browser, false);
      }
      return;
    case RowDragTarget::Kind::kFavorites:
      if (tab) ToggleFavorite(browser, tab, target.favorite_slot >= 0 ? std::optional<int>(target.favorite_slot) : std::nullopt);
      return;
    case RowDragTarget::Kind::kJoin:
      if (tab && target.join) JoinRow(tab, target.join.get(), target.join_before.get());
      return;
    case RowDragTarget::Kind::kToday: {
      if (!tab) return;
      SetTabFolder(contents, "");
      model->SetTabPinned(model->GetIndexOfTab(tab), false);
      const auto usable = [&](tabs::TabInterface* other) {
        return other && other != tab && other->GetBrowserWindowInterface() == browser && !other->IsPinned() &&
               model->GetIndexOfTab(other) != TabStripModel::kNoTab;
      };
      tabs::TabInterface* before = target.before.get();
      tabs::TabInterface* after = target.after.get();
      MoveTabBeside(model, tab, usable(before) ? before : nullptr, usable(after) ? after : nullptr);
      RefreshSpaces(browser, false);
      return;
    }
    case RowDragTarget::Kind::kPlace:
      break;
  }
  PlaceRowInSpace(browser, active, tab, folder, from_list, target.place);
}

void ShowDropLine(views::View* region, const gfx::Rect& line, BrowserWindowInterface* browser) {
  // The indicator is shared with tab drops: show it as an outline first, then
  // turn it into a line.
  SidebarDropZone zone{SidebarDropKind::kFolder, line, 0, 0, "line"};
  ShowDropIndicator(region, &zone, browser);
  if (auto* indicator = static_cast<SidebarDropIndicator*>(ShownDropIndicator().view())) {
    gfx::Rect bounds = line;
    gfx::Point origin = bounds.origin();
    views::View::ConvertPointFromScreen(region, &origin);
    bounds.set_origin(origin);
    indicator->SetStyle(SidebarDropIndicator::Style::kLine);
    indicator->SetBoundsRect(bounds);
  }
}

// A drop onto the middle of `page`'s row: the dragged page joins it, at the place of the row's n + 1 equal segments the pointer (`point`, over the
// whole `row`) is in, or the split view of four there says it is full. `area`: what shows of the list; `region`: the sidebar.
RowDragTarget JoinDragTarget(BrowserWindowInterface* browser, views::View* region, tabs::TabInterface* dragged,
                             tabs::TabInterface* page, const gfx::Rect& row, const gfx::Rect& area, RowJoin answer,
                             const gfx::Point& point) {
  RowDragTarget target;
  target.kind = RowDragTarget::Kind::kJoin;
  target.join = page->GetWeakPtr();
  gfx::Rect shown = row;
  shown.Intersect(area);
  const bool full = answer == RowJoin::kFull;
  const JoinContext context = JoinContextFor(browser, region, page, dragged);
  target.outline = SidebarDropZone{.kind = full ? SidebarDropKind::kFull : SidebarDropKind::kJoin,
                                   .rect = shown,
                                   .id = "row",
                                   .row_name = context.preview->row_name,
                                   .row = row};
  target.join_mark.preview = context.preview;
  if (full) {
    target.refusal = u"Split is full";
    return target;
  }
  target.join_mark.place = JoinPlaceAt(context, row, point.x());
  if (tabs::TabInterface* before = JoinAnchorAt(*context.preview, target.join_mark.place))
    target.join_before = before->GetWeakPtr();
  return target;
}

// What a drag of sidebar rows is, for the places it can go (ResolveRowDragTarget).
struct RowDragSubject {
  std::vector<raw_ptr<tabs::TabInterface>> pages;  // The pages of the dragged row (a split view's), or the tabs of a tab drag; none for a folder.
  std::string folder;                     // The dragged folder; else empty.
  std::string from_list;                  // The list a dragged row of the pinned section came from ("" the top level).
  std::set<std::string> ids;              // The dragged rows' ids in their lists (a pin's identity, or a folder's id): a drop on one stays still.
  bool follows_favorites = false;         // A row drag settles the Favorites area by the pointer; a tab drag has done so already.
  std::vector<gfx::Rect> sources;         // The places (screen) the dragged tabs' rows came from, which stay showing: dropping them back there is no change.
};

// Where the rows `subject` drags would land with the pointer at `point` (screen): the Space icon, the Favorites, a row of Today, or a place among
// the pinned rows or a folder, with the line or outline that shows it. `dragging`: whether a view is a dragged one, which is no place at all
// (a tab drag lifts its own views, which keep their slots in the list but are drawn under the pointer). `region`: the sidebar, which holds the
// footer's Space icons and `panel`, the folders' panel. The rows stay where they are for any of it.
RowDragTarget ResolveRowDragTarget(BrowserWindowInterface* browser, views::View* region, views::View* panel,
                                   const RowDragSubject& subject,
                                   base::FunctionRef<bool(const views::View&)> dragging, const gfx::Point& point) {
  RowDragTarget target;
  if (!browser || !region || !panel || !region->GetWidget()) return target;
  const bool folder = !subject.folder.empty();
  tabs::TabInterface* dragged = subject.pages.empty() ? nullptr : subject.pages.front().get();
  const bool split = std::ranges::any_of(subject.pages, [](tabs::TabInterface* tab) { return tab && tab->IsSplit(); });
  // Rows of Today stay in Today: a split view moves among its own section's rows only.
  const bool from_today = dragged && !dragged->IsPinned();
  // A single page's row can join the row under the pointer (a split view, a folder, or several rows, can't).
  const bool joins = dragged && CanDragJoin(browser, std::vector<tabs::TabInterface*>(subject.pages.begin(), subject.pages.end()));
  views::View* container = panel->parent();
  auto* pinned = views::AsViewClass<PinnedTabContainerView>(container);
  // The Favorites area follows a page's row: it settles its size once and
  // keeps it while the pointer is in it.
  if (pinned && subject.follows_favorites && dragged && !split) pinned->CrescentFollowFavoritesDrag(point, {dragged});
  // A Space icon in the footer.
  auto spaces = SpaceDropZones(region->GetWidget()->GetRootView(), browser);
  if (const auto hit = ResolveSidebarDrop(spaces, point)) {
    target.kind = RowDragTarget::Kind::kSpace;
    target.space = spaces[*hit].id;
    target.outline = spaces[*hit];
    if (folder) target.refusal = u"Folders can't move to another Space yet";
    if (split) target.refusal = u"Split views can't move to another Space yet";
    return target;
  }
  // The Favorites grid (or its empty card).
  if (pinned && pinned->CrescentIsOverFavorites(point)) {
    target.kind = RowDragTarget::Kind::kFavorites;
    // The grid opens a slot at the place and the row turns into a tile that size: no outline round the grid.
    target.favorite_tile = pinned->CrescentFavoritesDropTile();
    target.favorite_slot = pinned->CrescentFavoritesDropSlot();
    if (folder) target.refusal = u"Folders can't be Favorites";
    if (split) target.refusal = u"Split views can't be Favorites";
    return target;
  }
  // Today: its rows, and the empty space below them down to the footer.
  views::View* today = FindToday(region);
  const auto today_target = [&](bool rows_only) -> std::optional<RowDragTarget> {
    if (!today) return std::nullopt;
    gfx::Rect area = today->GetBoundsInScreen();
    const gfx::Rect today_bounds = area;  // (for the line of an empty Today: no taller than that line)
    // Only what shows of Today: its rows run on below the footer when the list is scrolled, and a row hidden there takes no drop.
    views::ScrollView* const list = ScrollAncestor(today);
    std::vector<TodayRow> rows;
    AppendTodayRows(today, rows, dragging);
    SortTodayRows(rows);
    const bool no_rows = rows.empty();  // (not just none in view: a list scrolled past its rows has no line)
    // The dragged tabs' own place among the rows that stay (counted over all of them, in view or not): a drop there changes nothing, so no line shows.
    std::vector<int> kept_tops, source_tops;
    for (const TodayRow& row : rows) kept_tops.push_back(row.whole.y());
    for (const gfx::Rect& source : subject.sources)
      if (source.CenterPoint().y() >= today_bounds.y() && source.CenterPoint().y() < today_bounds.bottom()) source_tops.push_back(source.y());
    // Only when every dragged row came from Today.
    const bool from_here = !subject.sources.empty() && source_tops.size() == subject.sources.size();
    size_t rows_above_view = 0;  // The rows that stay above what shows of the list.
    bool hidden_below = false;
    if (list) {
      const gfx::Rect shown = list->GetBoundsInScreen();
      area.Intersect(shown);
      std::vector<TodayRow> visible;
      for (TodayRow& row : rows) {
        hidden_below = hidden_below || row.rect.bottom() > shown.bottom();
        row.rect.Intersect(shown);
        if (!row.rect.IsEmpty()) visible.push_back(std::move(row));
        else if (visible.empty()) ++rows_above_view;
      }
      rows = std::move(visible);
    }
    if (!rows_only) {
      if (list) area = list->GetBoundsInScreen();
      int footer_top = region->GetBoundsInScreen().bottom();
      for (const auto& zone : spaces) footer_top = std::min(footer_top, zone.rect.y() - 8);
      // The empty space under the rows only when the rows end there: with some hidden below, the footer's background is not "after the last row".
      const int bottom = TodayDropBottom(area.bottom(), footer_top, hidden_below);
      if (bottom > area.bottom()) area.set_height(bottom - area.y());
    }
    area.Intersect(region->GetBoundsInScreen());
    if (!area.Contains(point)) return std::nullopt;
    RowDragTarget found;
    found.kind = RowDragTarget::Kind::kToday;
    if (folder) found.refusal = u"Folders stay with the pinned tabs";
    if (split && !from_today) found.refusal = u"Split views stay with the pinned tabs";
    // Where it would go: before the first row whose middle is below the pointer. On a row a page can join, its middle half joins it and its
    // quarters place.
    std::vector<gfx::Rect> rects;
    for (const TodayRow& row : rows) rects.push_back(row.rect);
    const auto join_of = [&](size_t i) { return joins ? RowJoinFor({dragged}, rows[i].first) : RowJoin::kNo; };
    const TodayDrop drop = TodayDropAt(rects, point.y(), join_of);
    if (drop.join) return JoinDragTarget(browser, region, dragged, rows[*drop.join].first, rows[*drop.join].whole, area, join_of(*drop.join), point);
    const size_t slot = drop.slot;
    // Where the row came from: it stays there, and nothing shows.
    if (from_here && (no_rows || !rows.empty()) && IsOwnViewSlot(kept_tops, source_tops, rows_above_view, slot)) return RowDragTarget();
    if (slot < rows.size()) found.before = rows[slot].first->GetWeakPtr();
    else if (!rows.empty()) found.after = rows.back().last->GetWeakPtr();
    if (!rows.empty()) found.line = InsertionLineFor(rects, slot);
    else if (no_rows) found.line = EmptyTodayLine(today_bounds);
    return found;
  };
  // Today's rows win where the pinned list's bounds reach over them.
  if (auto found = today_target(/*rows_only=*/true)) return *found;
  // The Snoozed section takes no drop: a tab sleeps by its menu and a time, never by where it was put. No line shows over it and a release there
  // does nothing (the ghost says why).
  if (views::View* snoozed = SnoozedPinsBlock(panel); snoozed && snoozed->IsDrawn() && ShownInScreen(snoozed).Contains(point)) {
    target.refusal = std::u16string(kSnoozedDropRefusal);
    return target;
  }
  // The pinned outline.
  if (container) {
    const gfx::Rect area = ShownInScreen(container);
    if (area.Contains(point)) {
      OutlineRows rows = CollectOutlineRows(container, dragging);
      // What the row under the pointer says to a join.
      for (size_t i = 0; joins && i < rows.rows.size(); ++i)
        if (rows.pages[i] && point.y() >= rows.rows[i].rect.y() && point.y() < rows.rows[i].rect.bottom())
          rows.rows[i].join = RowJoinFor({dragged}, rows.pages[i]);
      const RowDrop drop = ResolveRowDrop(rows.rows, point, area);
      // Over its own row: it stays where it is.
      if (drop.kind == RowDropKind::kNone ||
          (drop.kind != RowDropKind::kEnd && subject.ids.contains(rows.rows[drop.row].id))) return target;
      if (drop.kind == RowDropKind::kJoin || drop.kind == RowDropKind::kFull)
        return JoinDragTarget(browser, region, dragged, rows.pages[drop.row], rows.rows[drop.row].rect, area, rows.rows[drop.row].join, point);
      target.kind = RowDragTarget::Kind::kPlace;
      target.place = *RowDropPlace(rows.rows, drop);
      // Just after the row before it: the slot it already holds.
      if (target.place.list == subject.from_list && subject.ids.contains(target.place.before)) return RowDragTarget();
      // Tabs dragged from the top level of the pinned rows (their places stay showing) dropped back into the gap they came from: no change.
      if (target.place.list.empty() && !subject.sources.empty() && !target.place.first) {
        std::vector<int> kept, source_tops;
        std::optional<size_t> at;
        for (const SidebarRow& row : rows.rows) {
          if (!row.list.empty() || row.depth != 0) continue;
          if (!target.place.before.empty() && !at && row.id == target.place.before) at = kept.size();
          kept.push_back(row.rect.y());
        }
        const gfx::Rect pinned_area = container->GetBoundsInScreen();
        for (const gfx::Rect& source : subject.sources)
          if (pinned_area.Contains(source.CenterPoint())) source_tops.push_back(source.y());
        const size_t gap = target.place.before.empty() ? kept.size() : at.value_or(kept.size() + 1);
        if (source_tops.size() == subject.sources.size() && IsOwnGap(kept, source_tops, gap)) return RowDragTarget();
      }
      // A split view of Today stays among Today's rows.
      if (split && from_today) target.refusal = u"Split views stay in Today";
      // A folder in a rule's order can't be rearranged by hand; the tab can still be dropped in from elsewhere.
      if (const FolderSort rule = target.place.list.empty() ? FolderSort::kManual : FolderSortOf(browser, target.place.list);
          rule != FolderSort::kManual && target.place.list == subject.from_list)
        // One short line: the ghost shows it beside the dragged row. The rule is in the folder's Sort menu.
        target.refusal = u"Choose Manual to reorder";
      if (folder) {
        auto* prefs = browser->GetProfile()->GetPrefs();
        const auto& data = prefs->GetDict(kSidebarFoldersPref);
        if (IsWithinFolder(FolderParents(data), target.place.list, subject.folder)) {
          target.refusal = u"A folder can't go inside itself";
        } else if (target.place.list != subject.from_list &&
                   std::ranges::none_of(SidebarFolderParentChoices(data, prefs->GetDict(kWorkspaceRegistryPref), subject.folder),
                                        [&](const auto& choice) { return choice.first == target.place.list; })) {
          target.refusal = u"Folders can't nest that deep";
        }
      }
      const auto line = [](const gfx::Rect& row, int y) {
        return gfx::Rect(row.x(), y - 4, row.width(), 8);
      };
      switch (drop.kind) {
        case RowDropKind::kInto: {
          gfx::Rect block = rows.blocks[drop.row];
          block.Intersect(area);
          target.outline = SidebarDropZone{SidebarDropKind::kFolder, block, 0, 0, rows.rows[drop.row].id};
          break;
        }
        case RowDropKind::kBefore:
          target.line = line(rows.rows[drop.row].rect, rows.rows[drop.row].rect.y() - 1);
          break;
        case RowDropKind::kAfter:
          target.line = line(rows.rows[drop.row].rect, rows.blocks[drop.row].bottom() + 1);
          break;
        case RowDropKind::kFirstIn: {
          gfx::Rect child_row = rows.rows[drop.row].rect;
          const gfx::Insets insets = SidebarFolderGroup::RowInsetsAt(child_row.width(), rows.rows[drop.row].depth + 1);
          child_row.Inset(base::i18n::IsRTL()
                              ? gfx::Insets::TLBR(0, insets.right(), 0, insets.left())
                              : insets);
          target.line = line(child_row, child_row.bottom() + 1);
          break;
        }
        case RowDropKind::kEnd: {
          int bottom = area.y();
          for (const auto& block : rows.blocks) bottom = std::max(bottom, block.bottom());
          if (rows.blocks.empty()) bottom = panel->GetBoundsInScreen().bottom();
          target.line = gfx::Rect(area.x() + 8, bottom + 1 - 4, std::max(0, area.width() - 16), 8);
          break;
        }
        case RowDropKind::kNone:
        case RowDropKind::kJoin:  // Handled above.
        case RowDropKind::kFull:
          break;
      }
      // Into a folder that a rule orders, from another list: it lands where the rule puts it (a folder joins
      // the end of the subfolders), so the whole folder is outlined instead of a gap.
      if (target.refusal.empty() && !target.place.list.empty() && target.place.list != subject.from_list &&
          FolderSortOf(browser, target.place.list) != FolderSort::kManual) {
        for (size_t i = 0; i < rows.rows.size(); ++i) {
          if (!rows.rows[i].folder || rows.rows[i].id != target.place.list) continue;
          gfx::Rect block = rows.blocks[i];
          block.Intersect(area);
          target.line.reset();
          target.outline = SidebarDropZone{SidebarDropKind::kFolder, block, 0, 0, rows.rows[i].id};
          break;
        }
      }
      return target;
    }
  }
  if (auto found = today_target(/*rows_only=*/false)) return *found;
  return target;
}

// The mark a drop target gets: the outline of what it goes into (a full split view says so too, in its own outline), else the line where it goes;
// nothing for a drop that can't happen.
void ShowRowDragTarget(views::View* region, const RowDragTarget& target, BrowserWindowInterface* browser) {
  const bool full = target.outline && target.outline->kind == SidebarDropKind::kFull;
  if ((target.refusal.empty() || full) && target.outline) ShowDropIndicator(region, &*target.outline, browser, &target.join_mark);
  else if (target.refusal.empty() && target.line) ShowDropLine(region, *target.line, browser);
  else ShowDropIndicator(region, nullptr, browser);
}

class SidebarRowDrag : public ui::EventObserver {
 public:
  static std::unique_ptr<SidebarRowDrag> Start(views::LabelButton* source, tabs::TabInterface* tab,
                                               const std::string& folder, const gfx::Point& press) {
    views::Widget* widget = source->GetWidget();
    BrowserView* browser_view = widget ? BrowserView::GetBrowserViewForNativeWindow(widget->GetNativeWindow()) : nullptr;
    BrowserWindowInterface* browser = browser_view ? browser_view->browser() : nullptr;
    views::View* region = browser_view ? browser_view->crescent_sidebar() : nullptr;
    auto* panel = region ? views::AsViewClass<CrescentFolderPanel>(region->GetViewByID(kFoldersPanelID)) : nullptr;
    if (!browser || !panel || !CanUseFolders(browser)) return nullptr;
    auto* prefs = browser->GetProfile()->GetPrefs();
    std::string from_list, id;
    if (tab) {
      if (tab->GetBrowserWindowInterface() != browser || !tab->IsPinned() ||
          !IsTabInActiveSpace(browser, tab)) return nullptr;
      // A split view's row moves whole; its first page stands for it.
      tab = RowTabs(browser->GetTabStripModel(), tab).front();
      from_list = TabFolder(tab->GetContents());
      id = TabArchiveIdentity(tab->GetContents());
    } else {
      const auto& data = prefs->GetDict(kSidebarFoldersPref);
      if (!IsFolderInSpace(data, prefs->GetDict(kWorkspaceRegistryPref), folder, ActiveSpace(browser))) return nullptr;
      from_list = *FindSidebarFolder(data, folder)->FindString("parent_id");
      id = folder;
    }
    return base::WrapUnique(new SidebarRowDrag(source, browser, region, panel, tab, folder, from_list, id, press));
  }
  ~SidebarRowDrag() override {
    scroll_timer_.Stop();
    // A window closing mid-drag deletes the sidebar's children while it walks
    // them: only views whose whole chain is still alive are touched.
    if (IsAliveChain(region_.view())) {
      EndSidebarDrop();
      if (!lands_in_favorites_) PinnedTabContainerView::CrescentEndFavoritesDrag();
    }
    if (auto* ghost = ghost_.view(); ghost && IsAliveChain(ghost->parent())) ghost->parent()->RemoveChildViewT(ghost);
    if (auto* source = source_.view(); IsAliveChain(source)) {
      if (created_layer_) source->DestroyLayer();
      else if (source->layer()) source->layer()->SetOpacity(1);
    }
    if (auto* panel = views::AsViewClass<CrescentFolderPanel>(panel_.view()); IsAliveChain(panel)) panel->ReleaseRows();
  }

  void Update(const gfx::Point& point) {
    if (canceled_) return;
    last_ = point;
    MoveGhost();
    target_ = Resolve(point);
    Show();
    UpdateScroll();
  }

  // The drop is applied once this event is over (the rows rebuild).
  void Drop() {
    if (canceled_) return;
    RowDragTarget target = Resolve(last_);
    if (target.kind == RowDragTarget::Kind::kNone || !target.refusal.empty()) return;
    lands_in_favorites_ = target.kind == RowDragTarget::Kind::kFavorites;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&ApplyRowDrop, window_, tab_, folder_, from_list_, std::move(target)));
    // The Favorites area is let go once the row is a Favorite, so that it keeps its new size.
    if (lands_in_favorites_)
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
          base::BindOnce(&PinnedTabContainerView::CrescentEndFavoritesDrag));
  }

  // ui::EventObserver: Esc puts the row back.
  void OnEvent(const ui::Event& event) override {
    if (!event.IsKeyEvent() || event.AsKeyEvent()->key_code() != ui::VKEY_ESCAPE) return;
    canceled_ = true;
    scroll_timer_.Stop();
    EndSidebarDrop();
    PinnedTabContainerView::CrescentEndFavoritesDrag();
    if (auto* ghost = ghost_.view()) ghost->SetVisible(false);
    if (auto* source = source_.view(); source && source->layer()) source->layer()->SetOpacity(1);
  }

 private:
  SidebarRowDrag(views::LabelButton* source, BrowserWindowInterface* browser, views::View* region,
                 CrescentFolderPanel* panel, tabs::TabInterface* tab, std::string folder, std::string from_list,
                 std::string id, const gfx::Point& press)
      : window_(browser->GetWeakPtr()), tab_(tab ? tab->GetWeakPtr() : nullptr), folder_(std::move(folder)),
        from_list_(std::move(from_list)), id_(std::move(id)), grab_(press) {
    // A split view's row is its pages side by side: all of it fades, and the
    // copy names them.
    views::View* row = source;
    std::u16string text(source->GetText());
    if (tab && tab->IsSplit() && source->parent()) {
      row = source->parent();
      text.clear();
      for (views::View* child : row->children())
        if (auto* pane = views::AsViewClass<views::LabelButton>(child))
          text += (text.empty() ? u"" : u" | ") + std::u16string(pane->GetText());
    }
    source_.SetView(row);
    region_.SetView(region);
    panel_.SetView(panel);
    // No tab hover card while the row is dragged (a folder pin, a folder or a snoozed row: the ghost is drawn over the rows).
    hover_hold_ = HoldHoverCardsForDrag(region);
    panel->HoldRows();
    const auto& image = source->GetImageModel(views::Button::STATE_NORMAL);
    icon_ = image ? *image : ui::ImageModel();
    auto* ghost = region->AddChildView(std::make_unique<SidebarRowGhost>(icon_, text));
    ghost_.SetView(ghost);
    gfx::Point origin;
    views::View::ConvertPointToTarget(row, region, &origin);
    ghost_x_ = origin.x();
    ghost_width_ = std::max(160, row->width());
    // The row stays in its place, faded, until the drop.
    created_layer_ = !row->layer();
    if (created_layer_) row->SetPaintToLayer();
    row->layer()->SetFillsBoundsOpaquely(false);
    row->layer()->SetOpacity(0.35f);
    if (views::Widget* widget = region->GetWidget())
      keys_ = views::EventMonitor::CreateWindowMonitor(this, widget->GetNativeWindow(), {ui::EventType::kKeyPressed});
  }

  void MoveGhost() {
    auto* ghost = static_cast<SidebarRowGhost*>(ghost_.view());
    views::View* region = region_.view();
    if (!ghost || !region) return;
    gfx::Point point = last_;
    views::View::ConvertPointFromScreen(region, &point);
    const int height = ghost->GetCardHeight();
    const int y = std::clamp(point.y() - grab_.y(), 0, std::max(0, region->height() - height));
    ghost->SetBounds(ghost_x_, y, std::min(ghost_width_, std::max(0, region->width() - ghost_x_)), height);
    region->ReorderChildView(ghost, region->children().size());
  }

  RowDragTarget Resolve(const gfx::Point& point) {
    RowDragSubject subject;
    if (tab_) subject.pages.push_back(tab_.get());
    subject.folder = folder_;
    subject.from_list = from_list_;
    subject.ids = {id_};
    subject.follows_favorites = true;
    // (every row but the dragged one takes a drop; the dragged one stays where it is)
    return ResolveRowDragTarget(window_.get(), region_.view(), panel_.view(), subject,
                                [](const views::View&) { return false; }, point);
  }

  void Show() {
    views::View* region = region_.view();
    auto* ghost = static_cast<SidebarRowGhost*>(ghost_.view());
    BrowserWindowInterface* browser = window_.get();
    if (!region || !ghost || !browser) return;
    // The copy first: the indicator is drawn over it. A full split view says so
    // in the indicator, not on the copy too.
    const bool full = target_.outline && target_.outline->kind == SidebarDropKind::kFull;
    if (ghost->SetReason(full ? std::u16string() : target_.refusal)) MoveGhost();
    // Over a row's middle the join preview shows the row with the dragged page in it: the copy is not shown with it.
    // Over the Favorites grid the copy is a tile that size (the favicon alone) and the grid has opened its slot: the row is not shown there.
    const bool to_favorites = target_.kind == RowDragTarget::Kind::kFavorites && target_.refusal.empty() && target_.favorite_tile.has_value();
    ghost->SetPreviewHidden((target_.kind == RowDragTarget::Kind::kJoin && target_.outline.has_value()) || to_favorites);
    if (to_favorites) {
      ShowFavoriteTile(region, last_, target_.favorite_tile->size(), 1, [this] { return icon_; });
    } else {
      HideFavoriteTile();
    }
    ShowRowDragTarget(region, target_, browser);
  }

  // Near the top or bottom of the pinned rows or Today, the list scrolls.
  void UpdateScroll() {
    views::ScrollView* scroll = nullptr;
    int step = 0;
    views::View* region = region_.view();
    views::View* panel = panel_.view();
    for (views::View* list : {panel ? panel->parent() : nullptr, region ? FindToday(region) : nullptr}) {
      auto* candidate = ScrollAncestor(list);
      if (!candidate) continue;
      const gfx::Rect box = candidate->GetBoundsInScreen();
      if (last_.x() < box.x() || last_.x() >= box.right()) continue;
      const int top = last_.y() - box.y();
      const int bottom = box.bottom() - last_.y();
      if (top >= 0 && top < kRowDragScrollBand) step = -((kRowDragScrollBand - top) / 4 + 1);
      else if (bottom > 0 && bottom <= kRowDragScrollBand) step = (kRowDragScrollBand - bottom) / 4 + 1;
      if (step) {
        scroll = candidate;
        break;
      }
    }
    scrolling_.SetView(scroll);
    scroll_step_ = step;
    if (!scroll) scroll_timer_.Stop();
    else if (!scroll_timer_.IsRunning())
      scroll_timer_.Start(FROM_HERE, base::Milliseconds(16), this, &SidebarRowDrag::ScrollTick);
  }
  void ScrollTick() {
    auto* scroll = views::AsViewClass<views::ScrollView>(scrolling_.view());
    if (!scroll || canceled_ || !scroll_step_) {
      scroll_timer_.Stop();
      return;
    }
    const gfx::Point before = scroll->GetVisibleRect().origin();
    scroll->ScrollByOffset(gfx::PointF(0, scroll_step_));
    if (scroll->GetVisibleRect().origin() == before) return;
    target_ = Resolve(last_);
    Show();
  }

  base::WeakPtr<BrowserWindowInterface> window_;
  base::WeakPtr<tabs::TabInterface> tab_;  // A pin, or
  const std::string folder_;               // a folder.
  const std::string from_list_;            // The list it came from ("" the top level).
  const std::string id_;                   // Its id in that list.
  const gfx::Point grab_;                  // Where the row was pressed.
  views::ViewTracker source_, region_, panel_, ghost_, scrolling_;
  ui::ImageModel icon_;  // The row's icon: what the tile it turns into over the Favorites shows.
  int ghost_x_ = 0;
  int ghost_width_ = 0;
  gfx::Point last_;
  RowDragTarget target_;
  base::RepeatingTimer scroll_timer_;
  int scroll_step_ = 0;
  std::unique_ptr<views::EventMonitor> keys_;
  std::unique_ptr<HoverCardDragScope> hover_hold_;
  bool created_layer_ = false;
  bool canceled_ = false;
  bool lands_in_favorites_ = false;  // The posted drop lets the Favorites area go.
};

RowDragGesture::RowDragGesture() = default;
RowDragGesture::~RowDragGesture() = default;

void RowDragGesture::Pressed(const ui::MouseEvent& event) {
  drag_.reset();
  press_ = event.IsOnlyLeftMouseButton() ? std::optional(event.location()) : std::nullopt;
}

bool RowDragGesture::Dragged(views::View* source, tabs::TabInterface* tab, const std::string& folder,
                             const ui::MouseEvent& event) {
  if (!drag_) {
    if (!press_ || !event.IsOnlyLeftMouseButton() ||
        !views::View::ExceededDragThreshold(event.location() - *press_)) return false;
    const gfx::Point press = *std::exchange(press_, std::nullopt);
    drag_ = SidebarRowDrag::Start(static_cast<views::LabelButton*>(source), tab, folder, press);
    if (!drag_) return false;
  }
  gfx::Point point = event.location();
  views::View::ConvertPointToScreen(source, &point);
  drag_->Update(point);
  return true;
}

bool RowDragGesture::Released() {
  press_.reset();
  if (!drag_) return false;
  std::unique_ptr<SidebarRowDrag> drag = std::move(drag_);
  drag->Drop();
  return true;
}

void RowDragGesture::Cancel() {
  press_.reset();
  drag_.reset();
}
}  // namespace
namespace {
bool IsLooseRowPin(BrowserWindowInterface* browser, tabs::TabInterface* pin) {
  return pin->IsPinned() && !IsFavorite(pin->GetContents()) && IsTabInActiveSpace(browser, pin);
}
// In `draft`, `pins` leave their list, `list`: a folder placed before one keeps
// its place by the count of pins above it, and is anchored to the pins that stay,
// never to another of those leaving.
void DraftLeavingFolderPlaces(BrowserWindowInterface* browser, base::DictValue& draft, const std::string& list,
                              const std::set<std::string>& pins) {
  const auto order = OutlineOrder(browser, draft, list, nullptr, pins);
  WritePlacements(draft, order);
  OrderFolderRecords(draft, order);
}
}  // namespace

void MarkSidebarTabRow(views::View* view) {
  view->SetProperty(kSidebarTabRowKey, true);
}

bool StepPastSidebarTabRows(views::View* sidebar, bool up) {
  views::FocusManager* focus = sidebar->GetFocusManager();
  views::View* from = focus ? focus->GetFocusedView() : nullptr;
  if (!from || !sidebar->Contains(from)) return false;
  views::View* to = SidebarArrowFocus<views::View*>(
      from,
      [focus, up](views::View* at) {
        return focus->GetNextFocusableView(at, nullptr, /*reverse=*/up, /*dont_loop=*/false);
      },
      &InSidebarTabRow);
  if (!to) return false;
  if (to != from) focus->SetFocusedViewWithReason(to, views::FocusManager::FocusChangeReason::kFocusTraversal);
  return true;
}

void LeaveFolderPlaces(tabs::TabInterface* pin) {
  BrowserWindowInterface* browser = pin ? pin->GetBrowserWindowInterface() : nullptr;
  if (!browser || !CanUseFolders(browser) || !IsLooseRowPin(browser, pin)) return;
  auto* prefs = browser->GetProfile()->GetPrefs();
  auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
  DraftLeavingFolderPlaces(browser, draft, TabFolder(pin->GetContents()), {TabArchiveIdentity(pin->GetContents())});
  if (draft == prefs->GetDict(kSidebarFoldersPref) ||
      !IsValidSidebarFolders(draft, prefs->GetDict(kWorkspaceRegistryPref)))
    return;
  prefs->SetDict(kSidebarFoldersPref, std::move(draft));
}

namespace {
std::vector<std::string> PinIdentities(TabStripModel* model) {
  std::vector<std::string> pins;
  for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i)
    pins.push_back(TabArchiveIdentity(model->GetTabAtIndex(i)->GetContents()));
  return pins;
}
}  // namespace

std::optional<PinRowDrag> BeginPinRowDrag(const std::vector<tabs::TabInterface*>& dragged) {
  if (dragged.empty() || !dragged.front()) return std::nullopt;
  BrowserWindowInterface* browser = dragged.front()->GetBrowserWindowInterface();
  auto* orientation = browser ? tabs::VerticalTabStripStateController::From(browser) : nullptr;
  if (!browser || !CanUseFolders(browser) || !orientation || !orientation->ShouldDisplayVerticalTabs())
    return std::nullopt;
  for (tabs::TabInterface* tab : dragged)
    if (!tab || tab->GetBrowserWindowInterface() != browser || !IsLooseRowPin(browser, tab) ||
        !TabFolder(tab->GetContents()).empty())
      return std::nullopt;
  auto* prefs = browser->GetProfile()->GetPrefs();
  PinRowDrag drag{.window = browser->GetWeakPtr(), .pins = PinIdentities(browser->GetTabStripModel()),
                  .before = prefs->GetDict(kSidebarFoldersPref).Clone()};
  const auto order = OutlineOrder(browser, drag.before, "", nullptr);
  drag.left = drag.before.Clone();
  std::set<std::string> leaving;
  for (tabs::TabInterface* tab : dragged) {
    const std::string identity = TabArchiveIdentity(tab->GetContents());
    leaving.insert(identity);
    const auto at = std::ranges::find_if(
        order, [&identity](const SourceItem& item) { return !item.folder && item.id == identity; });
    for (auto it = at; at != order.end() && it != order.begin() && (it - 1)->folder; --it)
      drag.folders.push_back((it - 1)->id);
  }
  DraftLeavingFolderPlaces(browser, drag.left, "", leaving);
  drag.dragged.assign(leaving.begin(), leaving.end());
  if (drag.folders.empty() || drag.left == drag.before ||
      !IsValidSidebarFolders(drag.left, prefs->GetDict(kWorkspaceRegistryPref)))
    return std::nullopt;
  return drag;
}

namespace {
void SetPinRowFolders(PinRowDrag& drag, bool gone) {
  BrowserWindowInterface* browser = drag.window.get();
  if (!browser || drag.gone == gone) return;
  auto* prefs = browser->GetProfile()->GetPrefs();
  // Left as they are when anything else has changed them meanwhile.
  if (prefs->GetDict(kSidebarFoldersPref) != (drag.gone ? drag.left : drag.before)) return;
  prefs->SetDict(kSidebarFoldersPref, (gone ? drag.left : drag.before).Clone());
  drag.gone = gone;
  RefreshSpaces(browser, false);
}
}  // namespace

void LeavePinRowFolders(PinRowDrag& drag) {
  SetPinRowFolders(drag, true);
}

void PinRowDragAt(PinRowDrag& drag, const std::vector<SidebarFolderBlock>& folders, int y) {
  BrowserWindowInterface* browser = drag.window.get();
  if (!browser) return;
  std::vector<SidebarFolderBlock> before;
  std::ranges::copy_if(folders, std::back_inserter(before), [&drag](const SidebarFolderBlock& folder) {
    return std::ranges::find(drag.folders, folder.id) != drag.folders.end();
  });
  const auto step =
      PinRowFolderStepAt(before, y, drag.gone, PinIdentities(browser->GetTabStripModel()) == drag.pins);
  if (step != PinRowFolderStep::kKeep) SetPinRowFolders(drag, step == PinRowFolderStep::kLeave);
}

void FinishPinRowDrag(PinRowDrag drag, bool moved_away, bool called_off) {
  BrowserWindowInterface* browser = drag.window.get();
  if (!browser) return;
  const std::vector<std::string> now = PinIdentities(browser->GetTabStripModel());
  const bool first_order = now == drag.pins;
  const bool all_here = std::ranges::all_of(drag.dragged, [&](const std::string& id) { return std::ranges::find(now, id) != now.end(); });
  switch (PinRowFoldersAfterDrag(all_here, moved_away, first_order, called_off)) {
    case PinRowFolders::kKeepLeft: SetPinRowFolders(drag, true); break;
    case PinRowFolders::kPutBack: SetPinRowFolders(drag, false); break;
    case PinRowFolders::kNothing: break;
  }
}

HoverCardGate& SidebarHoverCards() {
  static HoverCardGate gate;
  return gate;
}

std::unique_ptr<HoverCardDragScope> HoldHoverCardsForDrag(views::View* in_window) {
  auto scope = std::make_unique<HoverCardDragScope>();
  views::Widget* widget = in_window ? in_window->GetWidget() : nullptr;
  BrowserView* browser_view = widget ? BrowserView::GetBrowserViewForNativeWindow(widget->GetNativeWindow()) : nullptr;
  VerticalTabStripRegionView* sidebar = browser_view ? browser_view->crescent_sidebar() : nullptr;
  // The card that shows, or waits to open (the same call cancels the timer): the scope keeps the next ones from being asked for.
  if (TabHoverCardController* controller = sidebar ? sidebar->GetHoverCardController() : nullptr)
    controller->UpdateHoverCard(nullptr, HoverCardUpdateType::kEvent);
  CloseRowCard();
  return scope;
}

void ShowSectionDrop(views::View* region, std::optional<bool> pinned, bool favorite,
                     const std::vector<tabs::TabInterface*>& dragged) {
  if (!favorite) HideFavoriteTile();
  views::Widget* widget = region ? region->GetWidget() : nullptr;
  BrowserView* browser_view = widget ? BrowserView::GetBrowserViewForNativeWindow(widget->GetNativeWindow()) : nullptr;
  BrowserWindowInterface* browser = browser_view ? browser_view->browser() : nullptr;
  // A split view stays in its section on this drag.
  if (!browser || !pinned || dragged.empty() ||
      std::ranges::any_of(dragged, [](tabs::TabInterface* tab) { return !tab || tab->IsSplit(); }))
    return;
  views::View* panel = region->GetViewByID(kFoldersPanelID);
  views::View* container = panel ? panel->parent() : nullptr;
  if (!*pinned) {
    // Unpinned, a page is the first of Today.
    views::View* today = FindToday(region);
    if (!today) return;
    std::vector<TodayRow> rows;
    AppendTodayRows(today, rows, [](const views::View&) { return false; });
    SortTodayRows(rows);
    ShowDropLine(region, rows.empty() ? EmptyTodayLine(today->GetBoundsInScreen()) : InsertionLineFor({rows.front().rect}, 0), browser);
    return;
  }
  if (!container) return;
  // The Favorites show their drop as a tile and a slot in the grid, not as a mark here (ShowFavoritesDrop).
  if (favorite) return;
  if (!CanUseFolders(browser)) return;
  // Pinned, it follows every pin, before the folders that sit after them all.
  const std::string next = TabArchiveIdentity(dragged.front()->GetContents());
  const auto order = OutlineOrder(browser, browser->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref), "", nullptr,
                                  {}, next);
  const auto at = std::ranges::find_if(order, [&next](const SourceItem& item) { return !item.folder && item.id == next; });
  const OutlineRows rows = CollectOutlineRows(container, [](const views::View&) { return false; });
  std::optional<gfx::Rect> above;
  if (at != order.end() && at != order.begin()) {
    const SourceItem& before = *(at - 1);
    for (size_t i = 0; i < rows.rows.size(); ++i)
      if (rows.rows[i].folder == before.folder && rows.rows[i].id == before.id) above = rows.blocks[i];
  }
  gfx::Rect line;
  if (above) {
    line = gfx::Rect(above->x(), above->bottom() + 1 - 4, above->width(), 8);
  } else if (!rows.blocks.empty()) {
    line = gfx::Rect(rows.blocks.front().x(), rows.blocks.front().y() - 1 - 4, rows.blocks.front().width(), 8);
  } else {
    const gfx::Rect area = ShownInScreen(container);
    line = gfx::Rect(area.x() + 8, panel->GetBoundsInScreen().bottom() + 1 - 4, std::max(0, area.width() - 16), 8);
  }
  ShowDropLine(region, line, browser);
}

void MoveSplitRowToFolder(tabs::TabInterface* page, const std::string& folder) {
  BrowserWindowInterface* browser = page ? page->GetBrowserWindowInterface() : nullptr;
  if (!browser || folder.empty() || !page->IsSplit()) return;
  tabs::TabInterface* first = RowTabs(browser->GetTabStripModel(), page).front();
  RowDragTarget target;
  target.kind = RowDragTarget::Kind::kPlace;
  target.place = RowPlace{folder, "", false};
  ApplyRowDrop(browser->GetWeakPtr(), first->GetWeakPtr(), std::string(), TabFolder(first->GetContents()),
               std::move(target));
}

// ---- Tab drags by the line: the tabs of the strip (loose pins, Today's, split views, a selection of them) show where they land with the
// one insertion line, as a pin dragged out of a folder does (SidebarRowDrag), and move there when they are dropped. Nothing moves meanwhile:
// Chromium's own drag moves the tabs in the strip as the pointer goes, which shuffles the rows under it.

// Where a drop of tabs goes: among Today's rows (before `before`, or after `after`; neither in an empty Today) or at `place` among the pins.
struct TabsDropPlan {
  bool today = false;
  RowPlace place;
  base::WeakPtr<tabs::TabInterface> before, after;
};

// QA only (sidebar_bench.cc): a drag by the line let go, applied as the strip applies it once the drag has ended (posted): `today`, the row
// goes to the top of Today, else last among the Space's pins.
void PostBenchDrop(tabs::TabInterface* tab, bool today) {
  if (!tab) return;
  auto plan = std::make_shared<TabsDropPlan>();
  plan->today = today;
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&ApplyTabsDrop, std::vector<base::WeakPtr<tabs::TabInterface>>{tab->GetWeakPtr()},
                                std::shared_ptr<const TabsDropPlan>(std::move(plan))));
}

bool DropsByLine(const std::vector<tabs::TabInterface*>& dragged) {
  if (dragged.empty() || !dragged.front()) return false;
  BrowserWindowInterface* browser = dragged.front()->GetBrowserWindowInterface();
  if (!CanUseFolders(browser)) return false;
  for (tabs::TabInterface* tab : dragged)
    if (!tab || tab->GetBrowserWindowInterface() != browser || tab->GetGroup() || !IsTabInActiveSpace(browser, tab))
      return false;
  return true;
}

SidebarDropTarget UpdateTabsDrop(views::View* region, const gfx::Point& point_in_screen,
                                 const std::vector<tabs::TabInterface*>& dragged,
                                 base::FunctionRef<bool(const views::View&)> dragging) {
  SidebarDropTarget out;
  views::Widget* widget = region ? region->GetWidget() : nullptr;
  BrowserView* browser_view = widget ? BrowserView::GetBrowserViewForNativeWindow(widget->GetNativeWindow()) : nullptr;
  BrowserWindowInterface* browser = browser_view ? browser_view->browser() : nullptr;
  views::View* sidebar = browser_view ? browser_view->crescent_sidebar() : nullptr;
  views::View* panel = sidebar ? sidebar->GetViewByID(kFoldersPanelID) : nullptr;
  if (!browser || !panel) {
    ShowDropIndicator(region, nullptr, browser);
    SetDraggedPreviewHidden(region, dragging, false);
    return out;
  }
  // While the Favorites area holds the drag (the pointer is over the grid, which the strip's drag target settles), a scroll of the list that runs this again
  // must not turn the tile back into a row: the tile and the slot stay.
  if (auto* pinned = views::AsViewClass<PinnedTabContainerView>(panel->parent()); pinned && pinned->CrescentFavoritesDropTile()) {
    ShowFavoritesDrop(region, point_in_screen, dragged, dragging);
    return out;
  }
  RowDragSubject subject;
  subject.pages.assign(dragged.begin(), dragged.end());
  // The rows' own places stay showing, dimmed (BeginDragSources); a drop back into them is no change and shows no line.
  subject.sources = UpdateDragSources(region);
  // (a Favorite came from the grid: no place among the rows is its own)
  const bool favorites = std::ranges::any_of(dragged, [](tabs::TabInterface* tab) { return tab && IsFavorite(tab->GetContents()); });
  if (favorites) subject.sources.clear();
  RowDragTarget target = ResolveRowDragTarget(browser, sidebar, panel, subject, dragging, point_in_screen);
  // A Favorite is of every Space: no Space icon takes it.
  if (favorites && target.kind == RowDragTarget::Kind::kSpace) target = RowDragTarget();
  // Over the Favorites grid it is the strip's own drag that says what happens (GetTabDragTarget: the grid's slot, the tile and the drop): this one
  // shows no mark there, never an outline round the grid.
  if (target.kind == RowDragTarget::Kind::kFavorites) target = RowDragTarget();
  HideFavoriteTile();
  ShowRowDragTarget(region, target, browser);
  // Over a row's middle the join preview shows the row with the dragged page in it: the tabs drawn under the pointer are not shown with it.
  const bool joins = target.kind == RowDragTarget::Kind::kJoin && target.outline.has_value();
  SetDraggedPreviewHidden(region, dragging, joins || favorites);
  if (favorites && !joins) ShowFavoriteRow(region, point_in_screen, dragged, target.refusal);
  else HideFavoriteRow();
  using Kind = RowDragTarget::Kind;
  switch (target.kind) {
    case Kind::kSpace:
      // A Space icon, a row and a full split view are the drop targets a tab drag has always had (ApplyCrescentDrop).
      if (target.refusal.empty() && target.outline) {
        out.space = target.space;
        out.zone = target.outline->rect;
      }
      break;
    case Kind::kJoin:
      if (target.join && target.outline) {
        out.zone = target.outline->rect;
        if (target.outline->kind == SidebarDropKind::kFull) out.full = true;
        else {
          out.join = base::NumberToString(target.join->GetHandle().raw_value());
          if (target.join_before) out.join_before = base::NumberToString(target.join_before->GetHandle().raw_value());
        }
      }
      break;
    case Kind::kPlace:
    case Kind::kToday:
      if (target.refusal.empty()) {
        auto plan = std::make_shared<TabsDropPlan>();
        plan->today = target.kind == Kind::kToday;
        plan->place = target.place;
        plan->before = target.before;
        plan->after = target.after;
        out.plan = std::move(plan);
        out.zone = sidebar->GetBoundsInScreen();
      }
      break;
    case Kind::kFavorites:  // The Favorites area is the strip's own (UpdateSidebarDrop's section).
    case Kind::kNone:
      break;
  }
  return out;
}

void ApplyTabsDrop(std::vector<base::WeakPtr<tabs::TabInterface>> weak_tabs, std::shared_ptr<const TabsDropPlan> plan) {
  const ScopedRowDrop dropping;
  if (!plan) return;
  std::vector<tabs::TabInterface*> tabs;
  for (const auto& weak : weak_tabs)
    if (weak) tabs.push_back(weak.get());
  // The drag may have changed what the tabs are since the line was shown: all must still be here, in one Space, and plain.
  if (tabs.empty() || tabs.size() != weak_tabs.size() || !DropsByLine(tabs)) return;
  BrowserWindowInterface* browser = tabs.front()->GetBrowserWindowInterface();
  auto* model = browser->GetTabStripModel();
  for (tabs::TabInterface* tab : tabs)
    if (model->GetIndexOfTab(tab) == TabStripModel::kNoTab) return;
  // In the order they have in the strip; a split view is one row, its first page standing for it.
  std::ranges::sort(tabs, {}, [model](tabs::TabInterface* tab) { return model->GetIndexOfTab(tab); });
  std::vector<tabs::TabInterface*> rows;
  for (tabs::TabInterface* tab : tabs) {
    tabs::TabInterface* first = RowTabs(model, tab).front();
    if (std::ranges::find(rows, first) == rows.end()) rows.push_back(first);
  }
  // A split view stays in the section it is in.
  for (tabs::TabInterface* row : rows)
    if (row->IsSplit() && row->IsPinned() == plan->today) return;
  const std::string active = ActiveSpace(browser);
  // A Favorite leaves the grid and is a pin of the Space shown; the rest is as for any pin.
  for (tabs::TabInterface* row : rows)
    if (IsFavorite(row->GetContents())) LeaveFavorites(browser, row, active);
  if (plan->today) {
    const auto usable = [&](tabs::TabInterface* other) {
      return other && std::ranges::find(rows, other) == rows.end() && other->GetBrowserWindowInterface() == browser &&
             !other->IsPinned() && model->GetIndexOfTab(other) != TabStripModel::kNoTab;
    };
    tabs::TabInterface* before = usable(plan->before.get()) ? plan->before.get() : nullptr;
    tabs::TabInterface* after = usable(plan->after.get()) ? plan->after.get() : nullptr;
    tabs::TabInterface* previous = nullptr;
    for (tabs::TabInterface* row : rows) {
      if (row->IsPinned()) {
        SetTabFolder(row->GetContents(), "");
        model->SetTabPinned(model->GetIndexOfTab(row), false);
      }
      // Each goes before the same row, one after another; at the end, each after the one before it.
      tabs::TabInterface* beside = before ? nullptr : (previous ? previous : after);
      if (row->IsSplit()) MoveRowBeside(model, row, before, beside, /*pinned=*/false);
      else MoveTabBeside(model, row, before, beside);
      previous = RowTabs(model, row).back();
    }
    RefreshSpaces(browser, false);
    return;
  }
  for (const size_t i : PlacementOrder(rows.size(), plan->place.first)) {
    tabs::TabInterface* row = rows[i];
    if (!row->IsPinned()) {
      SetTabFolder(row->GetContents(), "");
      model->SetTabPinned(model->GetIndexOfTab(row), true);
    }
    PlaceRowInSpace(browser, active, row, std::string(), TabFolder(row->GetContents()), plan->place);
  }
  RefreshSpaces(browser, false);
}


// ---- The Spaces page's cards: a Space's pinned section as rows, and a row moved within it.

namespace {
// What a Today tab's row says: the name it was given, else its page's title (ShownTitle), else its address's site, else "New Tab"; an emoji chosen for it comes first, as on a pin's.
std::u16string TodayLabel(tabs::TabInterface* tab) {
  content::WebContents* contents = tab ? tab->GetContents() : nullptr;
  if (!contents) return u"New Tab";
  if (!PinEmoji(contents).empty()) return PageName(tab);
  std::u16string label = ShownTitle(contents);
  if (label.empty()) {
    const GURL url = contents->GetVisibleURL();
    label = base::UTF8ToUTF16(url.host().empty() ? url.spec() : url.host());
  }
  return label.empty() ? std::u16string(u"New Tab") : label;
}
}  // namespace

namespace {
// What one Space's outline is read from: the window's strip, the folders, and the pins that wait to be made.
struct OutlineSource {
  std::string space;
  raw_ptr<const base::DictValue> data;
  SidebarFolderChildren children;
  SortPins pins;  // by list ("" the top level), in the strip's order
  std::map<std::string, std::vector<PendingSpaceRow>> pending;  // by list
  std::map<std::string, std::vector<RetainedPin>> saved;        // by list: the pins the Profile keeps, when it has no window to hold them
  std::map<std::string, std::vector<std::string>> all;          // by list: every pin, the sleeping ones too
  KeptTabs kept;  // by folder: what it keeps in view while it is shut
  bool folders_valid = false;
};

// The pins in `folder` and in every folder inside it.
void CollectFolderPins(const OutlineSource& source, const std::string& folder, size_t depth, std::vector<tabs::TabInterface*>& out) {
  if (depth > kMaxSidebarFolderDepth) return;
  if (const auto it = source.pins.find(folder); it != source.pins.end()) out.insert(out.end(), it->second.begin(), it->second.end());
  if (const auto it = source.children.find(folder); it != source.children.end())
    for (const auto* child : it->second) CollectFolderPins(source, *child->FindString("id"), depth + 1, out);
}

// (`list` by value: it is the id of a row of `out`, which grows below.) `kept`: the list is in a shut folder, which keeps these tabs in view.
void AppendOutlineList(const OutlineSource& source, const std::string list, size_t depth, std::vector<SpaceOutlineRow>& out,
                       const std::set<int32_t>* kept = nullptr) {
  // (the deepest folder there may be is at kMaxSidebarFolderDepth: its pins are one further in, and it holds no folder)
  if (depth > kMaxSidebarFolderDepth + 1) return;
  const auto keeps = [&](tabs::TabInterface* tab) { return kept && kept->contains(tab->GetHandle().raw_value()); };
  std::vector<tabs::TabInterface*> list_pins;
  if (const auto it = source.pins.find(list); it != source.pins.end()) list_pins = it->second;
  // A split view is one row; its first pane stands for it in the order (as the folder panel's rows).
  std::vector<std::vector<tabs::TabInterface*>> rows;
  for (auto* tab : list_pins) {
    if (const auto split = tab->GetSplit(); split && !rows.empty() && rows.back().front()->GetSplit() == split) {
      rows.back().push_back(tab);
      continue;
    }
    rows.push_back({tab});
  }
  std::vector<std::string> identities;
  for (const auto& row : rows) identities.push_back(TabArchiveIdentity(row.front()->GetContents()));
  // (with no window there are no tabs, and the pins it keeps stand for them: a split view as one row here too)
  std::vector<std::vector<RetainedPin>> saved;
  if (const auto it = source.saved.find(list); it != source.saved.end())
    for (const RetainedPin& pin : it->second) {
      if (!pin.split.empty() && !saved.empty() && saved.back().front().split == pin.split) {
        saved.back().push_back(pin);
        continue;
      }
      saved.push_back({pin});
      identities.push_back(pin.identity);
    }
  std::vector<const base::DictValue*> list_folders;
  std::vector<OutlinePlacement> placements;
  if (const auto it = source.children.find(list); it != source.children.end())
    for (const auto* record : it->second) {
      list_folders.push_back(record);
      placements.push_back(ReadOutlinePlacement(*record));
    }
  // The top level places an unplaced folder first, a folder's own list after its pins (OutlineOrder, AppendList).
  if (const auto it = source.all.find(list); it != source.all.end()) AnchorToShownPins(placements, it->second, identities);
  std::vector<OutlineItem> outline = OrderOutlineList(identities, placements, /*unplaced_first=*/list.empty());
  // A rule shows the folder in its order, and leaves the order underneath as it is.
  if (const auto* own = list.empty() ? nullptr : FindSidebarFolder(*source.data, list);
      own && ReadFolderSort(*own) != FolderSort::kManual) {
    std::vector<tabs::TabInterface*> row_tabs;
    for (const auto& row : rows) row_tabs.push_back(row.front());
    outline = SortedOutlineFor(*own, outline, row_tabs, list_folders, source.children, source.pins, saved);
  }
  for (const auto& item : outline) {
    if (item.folder) {
      const auto& record = *list_folders[item.index];
      SpaceOutlineRow row;
      row.kind = SpaceOutlineRow::Kind::kFolder;
      const std::string row_id = *record.FindString("id");
      row.id = row_id;
      row.list = list;
      row.depth = depth;
      row.title = base::UTF8ToUTF16(*record.FindString("name"));
      row.ruled = ReadFolderSort(record) != FolderSort::kManual;
      row.collapsed = IsSidebarFolderCollapsed(record);
      std::vector<tabs::TabInterface*> inside;
      CollectFolderPins(source, row_id, depth, inside);
      row.holds_split = std::ranges::any_of(inside, [](tabs::TabInterface* tab) { return tab->IsSplit(); });
      row.due_count = static_cast<int>(std::ranges::count_if(inside, [](tabs::TabInterface* tab) { return IsTabDue(tab); }));
      row.kept = std::ranges::any_of(inside, keeps);
      const std::set<int32_t>* in_view = kept;
      if (const auto own = source.kept.find(row_id); !in_view && row.collapsed && own != source.kept.end()) in_view = &own->second;
      out.push_back(std::move(row));
      AppendOutlineList(source, row_id, depth + 1, out, in_view);
      continue;
    }
    if (!saved.empty()) {
      const auto& panes = saved[item.index];
      SpaceOutlineRow row;
      row.kind = SpaceOutlineRow::Kind::kPending;
      row.id = panes.front().identity;
      row.list = list;
      row.depth = depth;
      row.split = panes.size() > 1;
      for (const RetainedPin& pin : panes) row.title += (row.title.empty() ? u"" : u" | ") + SavedPinLabel(pin);
      row.address = panes.front().url;
      out.push_back(std::move(row));
      continue;
    }
    const auto& pages = rows[item.index];
    SpaceOutlineRow row;
    row.kind = SpaceOutlineRow::Kind::kPin;
    row.id = identities[item.index];
    row.list = list;
    row.depth = depth;
    row.split = pages.size() > 1 || pages.front()->IsSplit();
    row.tab = pages.front()->GetWeakPtr();
    row.kept = std::ranges::any_of(pages, keeps);
    for (auto* tab : pages) row.title += (row.title.empty() ? u"" : u" | ") + PinLabel(tab);
    if (row.split) row.panes = SpaceRowPanes(pages.front());
    if (!list.empty() && !row.split && IsTabDue(pages.front())) row.chip = u"Due";
    out.push_back(std::move(row));
  }
  // Imported pins not made yet wait at the end of the folder they are in (their order among the others is the import's, which the sidebar's own list does not show).
  if (const auto it = source.pending.find(list); it != source.pending.end())
    for (const PendingSpaceRow& pending : it->second) {
      SpaceOutlineRow row;
      row.kind = SpaceOutlineRow::Kind::kPending;
      row.id = pending.id;
      row.list = list;
      row.depth = depth;
      row.split = pending.titles.size() > 1;
      row.title = JoinSplitTitles(pending.titles);
      out.push_back(std::move(row));
    }
}
}  // namespace

SpaceOutlineRow::SpaceOutlineRow() = default;
SpaceOutlineRow::SpaceOutlineRow(const SpaceOutlineRow&) = default;
SpaceOutlineRow::SpaceOutlineRow(SpaceOutlineRow&&) = default;
SpaceOutlineRow& SpaceOutlineRow::operator=(const SpaceOutlineRow&) = default;
SpaceOutlineRow& SpaceOutlineRow::operator=(SpaceOutlineRow&&) = default;
SpaceOutlineRow::~SpaceOutlineRow() = default;

bool ToggleSpaceFolder(Profile* profile, const std::string& space_id, const std::string& folder) {
  if (!profile || !HasWritableSidebarFolders(profile->GetPrefs())) return false;
  auto* prefs = profile->GetPrefs();
  const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
  auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
  if (!IsFolderInSpace(draft, spaces, folder, space_id)) return false;
  if (!SetSidebarFolderCollapsed(draft, spaces, folder, !IsSidebarFolderCollapsed(*FindSidebarFolder(draft, folder)))) return false;
  prefs->SetDict(kSidebarFoldersPref, std::move(draft));
  return true;
}

std::vector<SpaceRowPane> SpaceRowPanes(tabs::TabInterface* first) {
  std::vector<SpaceRowPane> out;
  if (!first) return out;
  std::vector<tabs::TabInterface*> pages{first};
  auto* window = first->GetBrowserWindowInterface();
  if (const auto split = first->GetSplit(); split && window && window->GetTabStripModel()->ContainsSplit(*split))
    pages = window->GetTabStripModel()->GetSplitData(*split)->ListTabs();
  for (tabs::TabInterface* page : pages) out.push_back({page->GetWeakPtr(), page->IsPinned() ? PinLabel(page) : TodayLabel(page)});
  return out;
}

BrowserWindowInterface* DialogBrowserFor(BrowserWindowInterface* window) {
  BrowserWindowInterface* over = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&over](BrowserWindowInterface* other) {
    if (other->GetType() == BrowserWindowInterface::TYPE_NORMAL && other->GetWindow()->IsActive()) over = other;
    return !over;
  });
  return over ? over : window;
}
gfx::NativeWindow DialogWindowFor(BrowserWindowInterface* window) { return DialogBrowserFor(window)->GetWindow()->GetNativeWindow(); }

void ShowSidebarFolderMenu(BrowserWindowInterface* window, const std::string& folder, views::View* over, const gfx::Point& point, ui::mojom::MenuSourceType source) {
  const auto* orientation = tabs::VerticalTabStripStateController::From(window);
  if (!orientation || !orientation->ShouldDisplayVerticalTabs() || !CanUseFolders(window)) return;
  static base::NoDestructor<std::unique_ptr<FolderOptionsMenu>> menu;
  if (*menu && (*menu)->open()) return;
  *menu = std::make_unique<FolderOptionsMenu>(window, folder);
  (*menu)->Show(over, point, source, base::DoNothing(), base::BindRepeating([] {
    // Let go once it has closed (not from inside its own call), so that no menu's views stay behind.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce([] {
      if (*menu && !(*menu)->open()) menu->reset();
    }));
  }));
}

std::vector<SpaceOutlineRow> SpaceFavorites(Profile* profile, BrowserWindowInterface* window) {
  std::vector<SpaceOutlineRow> out;
  if (!profile || profile->IsOffTheRecord() || (window && window->GetProfile() != profile)) return out;
  const auto add = [&out](std::string id, std::u16string title) -> SpaceOutlineRow& {
    SpaceOutlineRow row;
    row.kind = SpaceOutlineRow::Kind::kFavorite;
    row.id = std::move(id);
    row.title = std::move(title);
    out.push_back(std::move(row));
    return out.back();
  };
  if (window) {
    for (tabs::TabInterface* tab : *window->GetTabStripModel())
      if (tab->IsPinned() && !tab->IsSplit() && IsFavorite(tab->GetContents())) add(TabArchiveIdentity(tab->GetContents()), PinLabel(tab)).tab = tab->GetWeakPtr();
    return out;
  }
  for (const RetainedPin& pin : DecodeKeptPins(profile->GetPrefs()->GetList(kKeptPinsPref)))
    if (pin.favorite) add(pin.identity, SavedPinLabel(pin)).address = pin.url;
  return out;
}

std::u16string SpaceOutlinePinTitle(tabs::TabInterface* first) {
  if (!first) return std::u16string();
  std::vector<tabs::TabInterface*> pages{first};
  // A split view is one row: the text of its pages joined, as SpaceOutline makes it.
  if (first->IsSplit()) {
    if (auto* window = first->GetBrowserWindowInterface()) {
      const auto split = first->GetSplit();
      pages.clear();
      for (auto* tab : *window->GetTabStripModel())
        if (tab->IsPinned() && tab->GetSplit() == split) pages.push_back(tab);
      if (pages.empty()) pages.push_back(first);
    }
  }
  std::u16string title;
  for (auto* tab : pages) title += (title.empty() ? u"" : u" | ") + PinLabel(tab);
  return title;
}

std::vector<SpaceOutlineRow> SpaceOutline(Profile* profile, BrowserWindowInterface* window, const std::string& space_id) {
  std::vector<SpaceOutlineRow> out;
  if (!profile || space_id.empty() || profile->IsOffTheRecord() || (window && window->GetProfile() != profile)) return out;
  auto* prefs = profile->GetPrefs();
  const auto& registry = prefs->GetDict(kWorkspaceRegistryPref);
  if (!HasSpaceID(registry, space_id)) return out;
  OutlineSource source;
  source.space = space_id;
  source.data = &prefs->GetDict(kSidebarFoldersPref);
  source.folders_valid = IsValidSidebarFolders(*source.data, registry);
  if (source.folders_valid) source.children = IndexSidebarFolderChildren(*source.data, space_id);
  // A pin of a folder that is not in this Space's records (a stale record) shows at the top level, never nowhere.
  const auto known = IndexSidebarFolderIDs(*source.data, space_id);
  if (window) for (auto* tab : *window->GetTabStripModel()) {
    // The sidebar lists no Favorite and no sleeping pin in the Space's outline.
    if (!tab->IsPinned() || IsFavorite(tab->GetContents()) || SpaceForTab(window, tab) != space_id) continue;
    std::string list = TabFolder(tab->GetContents());
    if (!list.empty() && (!source.folders_valid || !known.contains(list))) list.clear();
    source.all[list].push_back(TabArchiveIdentity(tab->GetContents()));
    if (IsTabAsleep(tab)) continue;
    source.pins[list].push_back(tab);
  }
  // (With no window: the pins the Profile keeps for its next, but for the sleeping ones.)
  if (!window)
    for (RetainedPin& pin : DecodeKeptPins(prefs->GetList(kKeptPinsPref))) {
      if (pin.favorite || pin.space != space_id) continue;
      const std::string list = source.folders_valid && known.contains(pin.folder) ? pin.folder : std::string();
      source.all[list].push_back(pin.identity);
      if (SnoozeStateAt(pin.snooze_until_ms, NowMs()) == SnoozeState::kAsleep) continue;
      source.saved[list].push_back(std::move(pin));
    }
  for (const PendingSpaceRow& row : PendingRowsOfSpace(profile, space_id))
    source.pending[source.folders_valid && known.contains(row.folder_id) ? row.folder_id : std::string()].push_back(row);
  // What a shut folder keeps in view is the sidebar's to say, for any Space of the window.
  BrowserView* view = window ? BrowserView::GetBrowserViewForBrowser(window) : nullptr;
  if (auto* panel = view ? views::AsViewClass<CrescentFolderPanel>(view->GetViewByID(kFoldersPanelID)) : nullptr) source.kept = panel->KeptInView(source.children, source.pins);
  AppendOutlineList(source, "", 0, out);
  return out;
}

namespace {
// A sleeping pin that is dragged out of the Snoozed section wakes, as with its own wake button: once nothing can refuse the move, so that one that is refused leaves its reminder.
// (One that is due loses its reminder too, as by the sidebar's own drag.)
void WakeForMove(tabs::TabInterface* tab) {
  if (tab && SnoozeUntil(tab->GetContents()) != 0) WakeTab(tab);
}

void RefreshProfileSpaces(Profile* profile) {
  for (auto* browser : GetAllBrowserWindowInterfaces())
    if (browser->GetProfile() == profile && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL) RefreshSpaces(browser, /*follow_active=*/false);
}

// `moved` has left the Space (or the Favorites) for another place: a window that has it in front shows another tab of the Space it shows, and keeps showing that Space (the Spaces page stays open; the window is not moved
// to where the tab went). Never one of `with`, the tabs that are dragged with it: each would be loaded, and shown for a moment, only to go as well.
void KeepAnotherTabInFront(BrowserWindowInterface* window, tabs::TabInterface* moved, const std::vector<tabs::TabInterface*>& with) {
  const std::string identity = TabArchiveIdentity(moved->GetContents());
  std::set<std::string> dragged{identity};
  for (tabs::TabInterface* tab : with) dragged.insert(TabArchiveIdentity(tab->GetContents()));
  for (auto* browser : GetAllBrowserWindowInterfaces()) {
    if (browser->GetProfile() != window->GetProfile() || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL || !CanUseSpaces(browser)) continue;
    tabs::TabInterface* active = browser->GetTabStripModel()->GetActiveTab();
    if (!active || TabArchiveIdentity(active->GetContents()) != identity) continue;
    std::vector<tabs::TabInterface*> leaving;
    for (tabs::TabInterface* tab : *browser->GetTabStripModel())
      if (dragged.contains(TabArchiveIdentity(tab->GetContents()))) leaving.push_back(tab);
    KeepSpaceTabInFront(browser, leaving);
  }
}
}  // namespace

std::u16string PlaceSpaceRow(BrowserWindowInterface* window, const std::string& space_id, tabs::TabInterface* tab,
                   const std::string& folder, const std::string& from_list, const std::string& list,
                   const std::string& before, bool first) {
  if (!window || !CanUseFolders(window) || !HasWritableSidebarFolders(window->GetProfile()->GetPrefs())) return u"This Profile's Spaces can't be changed right now.";
  auto* model = window->GetTabStripModel();
  auto* prefs = window->GetProfile()->GetPrefs();
  const auto& folders = prefs->GetDict(kSidebarFoldersPref);
  const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
  // The pin or folder must still be where it was dragged from, and the list it goes to must still be there (the page may have changed since the drop).
  if (folder.empty()) {
    if (!tab || tab->GetBrowserWindowInterface() != window || !tab->IsPinned() ||
        model->GetIndexOfTab(tab) == TabStripModel::kNoTab || SpaceForTab(window, tab) != space_id ||
        IsFavorite(tab->GetContents()) || TabFolder(tab->GetContents()) != from_list) return u"That tab is not there any more.";
  } else if (!IsFolderInSpace(folders, spaces, folder, space_id)) {
    return u"That folder is not there any more.";
  }
  if (!list.empty() && !IsFolderInSpace(folders, spaces, list, space_id)) return u"That folder is not there any more.";
  WakeForMove(tab);
  PlaceRowInSpace(window, space_id, tab, folder, from_list, RowPlace{list, before, first});  // (false: it is where it was)
  return std::u16string();
}


bool CanPinCurrentPageBelow(tabs::TabInterface* tab) {
  BrowserWindowInterface* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!window || !CanUseFolders(window) || window->GetTabStripModel()->GetIndexOfTab(tab) == TabStripModel::kNoTab) return false;
  // (what is on its way to another page, or is a page no pin may keep, cannot be pinned: CanReplaceSavedURL)
  return !IsFavorite(tab->GetContents()) && !IsPinClosing(tab->GetContents()) && IsPinAwayFromSavedURL(tab) && CanReplaceSavedURL(tab);
}

bool PinCurrentPageBelow(tabs::TabInterface* tab) {
  if (!CanPinCurrentPageBelow(tab)) return false;
  // What was changed of the pin a moment ago (its name) is told now, while this tab still is that pin.
  const base::WeakPtr<tabs::TabInterface> alive = tab->GetWeakPtr();
  FlushPinSync();
  if (!alive || !CanPinCurrentPageBelow(tab)) return false;
  BrowserWindowInterface* window = tab->GetBrowserWindowInterface();
  Profile* profile = window->GetProfile();
  content::WebContents* contents = tab->GetContents();
  const std::string space = SpaceForTab(window, tab), identity = TabArchiveIdentity(contents);
  const PinFields pin = GetPinFields(contents);
  const bool kept_loaded = IsTabKeptLoaded(tab);
  // The row that follows it now, which will follow the new pin.
  const RowPlace below = PlaceBelow(OutlineOrder(window, profile->GetPrefs()->GetDict(kSidebarFoldersPref), pin.folder, nullptr, {}, {}, space), pin.folder, identity);

  // The pin, made again in its place and not loaded, with all that is its own.
  SpaceTabSpec spec;
  spec.identity = identity;
  spec.url = pin.saved_url.spec();
  spec.title = base::UTF16ToUTF8(OwnTitle(contents));
  spec.folder = pin.folder;
  spec.name = pin.name;
  spec.emoji = pin.emoji;
  spec.pinned = true;
  spec.snooze_until_ms = pin.snooze_until_ms;
  spec.added_ms = pin.added_ms;
  spec.pinned_index = window->GetTabStripModel()->GetIndexOfTab(tab);

  // The tab itself, with its live page, is a new pin from here on: nothing in it is loaded again.
  RenewIdentity(contents);
  PinFields page = pin;
  page.name.clear();
  page.emoji.clear();
  page.saved_url = contents->GetLastCommittedURL();
  page.snooze_until_ms = 0;
  page.added_ms = page.folder.empty() ? 0 : NowMs();
  ApplyPinFields(contents, page);
  SetTabKeptLoaded(tab, false);
  AddUnloadedSpaceTabs(window, {spec}, space);
  if (kept_loaded) {
    for (tabs::TabInterface* made : *window->GetTabStripModel()) {
      if (!made->IsPinned() || TabArchiveIdentity(made->GetContents()) != identity) continue;
      SetTabKeptLoaded(made, true);
      LoadStashed(made->GetContents());
      break;
    }
  }
  // Right below it, before the folder or pin that followed it. (A folder that a rule orders shows it where the rule says.)
  PlaceRowInSpace(window, space, tab, std::string(), page.folder, below);
  NotifyPinChanged(contents, PinChangeKind::kPinnedHere);
  FlushPinSync();
  RefreshSpaces(window, /*follow_active=*/false);
  PlayInteractionFeedback(profile, false);
  return true;
}

void KeepSpaceTabInFront(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& left, bool also_in_space) {
  if (!browser || !CanUseSpaces(browser)) return;
  auto* strip = browser->GetTabStripModel();
  tabs::TabInterface* active = strip->GetActiveTab();
  // Only a tab in front that is no longer in the Space the window shows (it was moved out of it).
  if (!active || std::ranges::find(left, active) == left.end() || (!also_in_space && IsTabInActiveSpace(browser, active))) return;
  ScopedQuietActivation quiet;
  tabs::TabInterface* next = nullptr;
  const int at = strip->GetIndexOfTab(active);
  for (int d = 1; !next && d < strip->count(); ++d) {
    for (const int index : {at + d, at - d}) {
      if (index < 0 || index >= strip->count()) continue;
      auto* other = strip->GetTabAtIndex(index);
      if (std::ranges::find(left, other) == left.end() && IsTabInActiveSpace(browser, other) && !IsTabAsleep(other)) {
        next = other;
        break;
      }
    }
  }
  if (next) strip->ActivateTabAt(strip->GetIndexOfTab(next));
  // For pages about to close, the window is kept as a person's own close of its last page keeps it: a blank tab in its Space (a programmatic close would close the window with them).
  else EnsureSpaceSurvivor(browser, left, also_in_space ? TabCloseKind::kUser : TabCloseKind::kProgrammatic);
}

void LeaveFavorites(BrowserWindowInterface* window, tabs::TabInterface* tab, const std::string& space) {
  if (!window || !tab || !IsFavorite(tab->GetContents())) return;
  PauseSpaceRefresh(true);
  ToggleFavorite(window, tab);
  if (!space.empty()) SetTabSpace(tab->GetContents(), space);
  PauseSpaceRefresh(false);
}

std::u16string JoinTabToRowAt(BrowserWindowInterface* window, tabs::TabInterface* tab, tabs::TabInterface* target, tabs::TabInterface* before, const std::string& space) {
  if (!window || !CanUseFolders(window)) return u"This Profile's Spaces can't be changed right now.";
  auto* model = window->GetTabStripModel();
  const auto here = [&](tabs::TabInterface* page) { return page && page->GetBrowserWindowInterface() == window && model->GetIndexOfTab(page) != TabStripModel::kNoTab; };
  if (!here(tab)) return u"That tab is not there any more.";
  // The row is looked at again: it may have gone, or filled up, since the pointer was over it.
  if (!here(target) || IsFavorite(target->GetContents()) || SpaceForTab(window, target) != space) return u"That row is not there any more.";
  switch (RowJoinFor({tab}, target, space)) {
    case RowJoin::kYes: break;
    case RowJoin::kFull: return u"The split view is full.";
    case RowJoin::kNo: return u"These tabs can't be shown side by side.";
  }
  WakeForMove(tab);
  const bool shown = ActiveSpace(window) == space;
  const base::WeakPtr<tabs::TabInterface> weak = tab->GetWeakPtr();
  const base::WeakPtr<BrowserWindowInterface> alive = window->GetWeakPtr();
  if (!shown) PauseSpaceRefresh(true);
  const bool joined = JoinRow(tab, target, before, space, /*bring_front=*/shown);
  if (!shown) PauseSpaceRefresh(false);
  if (!alive) return std::u16string();
  // Into a Space the window does not show: the window stays where it is, as after any other move to that card.
  if (!shown && weak) KeepAnotherTabInFront(window, weak.get(), {});
  RefreshSpaces(window, /*follow_active=*/false);
  return joined ? std::u16string() : std::u16string(u"The split view could not be made.");
}

tabs::TabInterface* ShowCardJoin(views::View* board, tabs::TabInterface* dragged, tabs::TabInterface* target, const gfx::Rect& row, const gfx::Rect& shown, bool full, const gfx::Point& point, const ThemeTokens& tokens) {
  BrowserWindowInterface* browser = target ? target->GetBrowserWindowInterface() : nullptr;
  if (!board || !browser || !dragged) return nullptr;
  const JoinContext context = JoinContextFor(browser, board, target, dragged);
  const SidebarDropZone zone{.kind = full ? SidebarDropKind::kFull : SidebarDropKind::kJoin, .rect = shown, .id = "row", .row_name = context.preview->row_name, .row = row};
  JoinMark mark;
  mark.preview = context.preview;
  if (!full) mark.place = JoinPlaceAt(context, row, point.x());
  ShowDropIndicator(board, &zone, browser, &mark, &tokens);
  return full ? nullptr : JoinAnchorAt(*context.preview, mark.place);
}

std::string MakeSidebarFolder(Profile* profile, const std::string& space, const std::u16string& name, tabs::TabInterface* below) {
  auto* prefs = profile ? profile->GetPrefs() : nullptr;
  if (!prefs || !HasWritableSidebarFolders(prefs)) return std::string();
  const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
  auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
  const auto id = CreateSidebarFolder(draft, spaces, space, name);
  if (!id) return std::string();
  BrowserWindowInterface* window = below ? below->GetBrowserWindowInterface() : nullptr;
  if (window && window->GetProfile() == profile && below->IsPinned() && SpaceForTab(window, below) == space) {
    // Right below that row, at its level: in its folder, when it is in one, which opens for it.
    std::string list = TabFolder(below->GetContents());
    if (!IsFolderInSpace(draft, spaces, list, space)) list.clear();
    if (!list.empty() && (!MoveSidebarFolder(draft, spaces, *id, list) || !ExpandSidebarFolderPath(draft, spaces, list))) return std::string();
    const std::string row = TabArchiveIdentity(RowTabs(window->GetTabStripModel(), below).front()->GetContents());
    auto rows = OutlineOrder(window, draft, list, nullptr, {}, {}, space);
    std::erase_if(rows, [&](const SourceItem& item) { return item.folder && item.id == *id; });
    const auto order = MoveInOrder(rows, {*id, true}, PlaceBelow(rows, list, row));
    WritePlacements(draft, order);
    OrderFolderRecords(draft, order);
    if (!IsValidSidebarFolders(draft, spaces)) return std::string();
  }
  prefs->SetDict(kSidebarFoldersPref, std::move(draft));
  RefreshProfileSpaces(profile);
  return *id;
}

bool NameSidebarFolder(Profile* profile, const std::string& folder, const std::u16string& name) {
  auto* prefs = profile ? profile->GetPrefs() : nullptr;
  if (!prefs || !HasWritableSidebarFolders(prefs)) return false;
  auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
  // (false for a folder that is gone, or a name that is none: RenameSidebarFolder writes no empty one)
  if (!RenameSidebarFolder(draft, prefs->GetDict(kWorkspaceRegistryPref), folder, name)) return false;
  prefs->SetDict(kSidebarFoldersPref, std::move(draft));
  RefreshProfileSpaces(profile);
  return true;
}

std::u16string MovePinToSpaceAt(BrowserWindowInterface* window, tabs::TabInterface* tab, const std::string& to_space, const std::string& list,
                                const std::string& before, bool first, const std::vector<tabs::TabInterface*>& with) {
  if (!window || !CanUseFolders(window)) return u"This Profile's Spaces can't be changed right now.";
  auto* model = window->GetTabStripModel();
  auto* prefs = window->GetProfile()->GetPrefs();
  const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
  if (!tab || tab->GetBrowserWindowInterface() != window || !tab->IsPinned() || tab->IsSplit() || model->GetIndexOfTab(tab) == TabStripModel::kNoTab)
    return u"That tab is not there any more.";
  // A Favorite is in no Space's pins, whichever Space it was made in.
  const bool favorite = IsFavorite(tab->GetContents());
  if ((!favorite && SpaceForTab(window, tab) == to_space) || !HasRealSpaceID(spaces, to_space)) return u"That Space is not there any more.";
  if (!list.empty() && !IsFolderInSpace(prefs->GetDict(kSidebarFoldersPref), spaces, list, to_space))
    return u"That folder is not there any more.";
  WakeForMove(tab);
  // As Move to Space does it (MoveTabsTo): the pin's Space and folder are set (the person's own change, so that sync records a move, not a close and an open).
  PauseSpaceRefresh(true);
  if (favorite) ToggleFavorite(window, tab);  // out of the grid, to the head of the pins
  SetTabSpace(tab->GetContents(), to_space);  // leaves its folder
  SetTabFolder(tab->GetContents(), list);
  PauseSpaceRefresh(false);
  // The place among the target list's pins: beside its new neighbours, and the list's folders keep theirs.
  PlaceRowInSpace(window, to_space, tab, std::string(), list, RowPlace{list, before, first});
  KeepAnotherTabInFront(window, tab, with);
  RefreshSpaces(window, /*follow_active=*/false);
  return std::u16string();
}

// ---- A Space's Today on its card of the Spaces page: the divider and the Today rows, Clear, and the moves of a row to and from Today.

std::u16string SpaceTodayRowTitle(tabs::TabInterface* first) {
  if (!first) return std::u16string();
  std::vector<std::u16string> titles;
  auto* window = first->GetBrowserWindowInterface();
  // A split view is one row: its pages' text joined, as a pinned one's is (SpaceOutlinePinTitle).
  if (const auto split = first->GetSplit(); split && window && window->GetTabStripModel()->ContainsSplit(*split))
    for (tabs::TabInterface* page : window->GetTabStripModel()->GetSplitData(*split)->ListTabs()) titles.push_back(TodayLabel(page));
  if (titles.empty()) titles.push_back(TodayLabel(first));
  return JoinSplitTitles(titles);
}

std::vector<SpaceOutlineRow> SpaceSnoozedOutline(Profile* profile, BrowserWindowInterface* window, const std::string& space_id) {
  std::vector<SpaceOutlineRow> out;
  if (!profile || !window || space_id.empty() || profile->IsOffTheRecord() || window->GetProfile() != profile || !CanUseFolders(window)) return out;
  if (!HasSpaceID(profile->GetPrefs()->GetDict(kWorkspaceRegistryPref), space_id)) return out;
  // As the sidebar's Snoozed section lists them: the sleeping pins of the Space, not Favorites, soonest first.
  std::vector<SnoozedTab> order;
  std::map<std::string, tabs::TabInterface*> by_id;
  for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
    if (!tab->IsPinned() || IsFavorite(tab->GetContents()) || !IsTabAsleep(tab) || SpaceForTab(window, tab) != space_id) continue;
    const std::string id = TabArchiveIdentity(tab->GetContents());
    by_id[id] = tab;
    order.push_back({id, PinLabel(tab), SnoozeUntil(tab->GetContents())});
  }
  if (order.empty()) return out;
  SortSnoozed(order);
  SpaceOutlineRow header;
  header.kind = SpaceOutlineRow::Kind::kSnoozeHeader;
  header.id = kSnoozedSectionId;
  header.title = u"Snoozed";
  header.snoozed_count = static_cast<int>(order.size());
  out.push_back(std::move(header));
  const auto folders = IndexSidebarFolders(profile->GetPrefs()->GetDict(kSidebarFoldersPref));
  const int64_t now = NowMs();
  for (const SnoozedTab& item : order) {
    SpaceOutlineRow row;
    row.kind = SpaceOutlineRow::Kind::kSnoozed;
    row.id = item.id;
    row.title = item.title;
    row.tab = by_id[item.id]->GetWeakPtr();
    if (const std::string folder = TabFolder(by_id[item.id]->GetContents()); !folder.empty()) row.where = SidebarFolderPath(folders, folder);
    row.snooze_until_ms = item.until_ms;
    row.chip = SnoozeChipText(item.until_ms, now);
    out.push_back(std::move(row));
  }
  return out;
}

bool RefreshSnoozedRow(SpaceOutlineRow& row) {
  if (row.kind != SpaceOutlineRow::Kind::kSnoozed || !row.tab || !IsTabAsleep(row.tab.get())) return false;
  const int64_t until = SnoozeUntil(row.tab->GetContents());
  const std::u16string chip = SnoozeChipText(until, NowMs());
  std::u16string title = PinLabel(row.tab.get());
  bool changed = false;
  if (until != row.snooze_until_ms) {
    row.snooze_until_ms = until;
    changed = true;
  }
  if (chip != row.chip) {
    row.chip = chip;
    changed = true;
  }
  if (!title.empty() && title != row.title) {
    row.title = std::move(title);
    changed = true;
  }
  return changed;
}

size_t WakeSpaceSnoozed(BrowserWindowInterface* window, const std::string& space_id) {
  if (!window || space_id.empty() || window->GetType() != BrowserWindowInterface::TYPE_NORMAL) return 0;
  // Captured first: each wake refreshes the Spaces, and the strip is not walked while it changes.
  std::vector<base::WeakPtr<tabs::TabInterface>> sleeping;
  for (tabs::TabInterface* tab : *window->GetTabStripModel())
    if (tab->IsPinned() && !IsFavorite(tab->GetContents()) && IsTabAsleep(tab) && SpaceForTab(window, tab) == space_id) sleeping.push_back(tab->GetWeakPtr());
  size_t woke = 0;
  for (const auto& tab : sleeping) {
    // As the sidebar's wake button does it (it looks again right before: another window may have woken the pin).
    if (!tab || !IsTabAsleep(tab.get())) continue;
    WakeTab(tab.get());
    ++woke;
  }
  return woke;
}

std::vector<SpaceOutlineRow> SpaceTodayOutline(Profile* profile, BrowserWindowInterface* window, const std::string& space_id) {
  std::vector<SpaceOutlineRow> out;
  if (!profile || !window || space_id.empty() || profile->IsOffTheRecord() || window->GetProfile() != profile) return out;
  if (!HasSpaceID(profile->GetPrefs()->GetDict(kWorkspaceRegistryPref), space_id)) return out;
  SpaceOutlineRow divider;
  divider.kind = SpaceOutlineRow::Kind::kDivider;
  divider.id = "today";
  out.push_back(std::move(divider));
  SpaceOutlineRow new_tab;
  new_tab.kind = SpaceOutlineRow::Kind::kNewTab;
  new_tab.id = "new";
  new_tab.title = u"New Tab";
  out.push_back(std::move(new_tab));
  int rows = 0;
  std::optional<split_tabs::SplitTabId> last_split;
  for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
    // The Space's empty state (its hidden Start Page) shows no row, as in the sidebar.
    if (tab->IsPinned() || SpaceForTab(window, tab) != space_id || IsSpaceFiller(tab)) {
      last_split.reset();
      continue;
    }
    if (const auto split = tab->GetSplit()) {
      // Another page of the row above (a split view's pages are next to each other).
      if (last_split == split) continue;
      last_split = split;
    } else {
      last_split.reset();
    }
    SpaceOutlineRow row;
    row.kind = SpaceOutlineRow::Kind::kToday;
    row.id = "h" + base::NumberToString(tab->GetHandle().raw_value());
    row.split = tab->IsSplit();
    row.tab = tab->GetWeakPtr();
    row.title = SpaceTodayRowTitle(tab);
    if (row.split) row.panes = SpaceRowPanes(tab);
    out.push_back(std::move(row));
    ++rows;
  }
  out.front().today_count = rows;
  return out;
}

void CloseTodayRow(tabs::TabInterface* first) {
  BrowserWindowInterface* window = first ? first->GetBrowserWindowInterface() : nullptr;
  if (!window || first->IsPinned() || window->GetTabStripModel()->GetIndexOfTab(first) == TabStripModel::kNoTab) return;
  // A split view goes to the Archive as one; any other tab closes as the sidebar's own close does (the row's pages may ask before they leave).
  if (first->IsSplit()) {
    CloseSplitView(first, SplitClose::kArchive);
    return;
  }
  window->GetTabStripModel()->CloseWebContents(first->GetContents(), TabCloseTypes::CLOSE_USER_GESTURE | TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
}

bool ClearSpaceToday(BrowserWindowInterface* window, const std::string& space_id) {
  if (!window || space_id.empty() || window->GetType() != BrowserWindowInterface::TYPE_NORMAL) return false;
  // The Space the window shows: the sidebar's own command (it also keeps the window's blank tab).
  if (ActiveSpace(window) == space_id) {
    if (!chrome::IsCommandEnabled(window, kClearTodayCommand)) return false;
    chrome::ExecuteCommand(window, kClearTodayCommand);
    return true;
  }
  const base::WeakPtr<BrowserWindowInterface> weak = window->GetWeakPtr();
  std::vector<base::WeakPtr<tabs::TabInterface>> targets;
  size_t closed = 0;
  // As the command does it: identities are captured once and each is looked at again right before it closes, as an earlier close can move, pin or destroy a later one.
  const auto eligible = [&](const base::WeakPtr<tabs::TabInterface>& tab) {
    return weak && tab && !tab->IsPinned() && SpaceForTab(weak.get(), tab.get()) == space_id &&
           weak->GetTabStripModel()->GetIndexOfTab(tab.get()) != TabStripModel::kNoTab;
  };
  ClearTodayTabs(
      [&] {
        for (tabs::TabInterface* tab : *window->GetTabStripModel())
          if (eligible(tab->GetWeakPtr())) targets.push_back(tab->GetWeakPtr());
        return targets;
      },
      [&] { return !!weak; }, eligible,
      [&](const base::WeakPtr<tabs::TabInterface>& tab) {
        if (!eligible(tab)) return;
        ++closed;
        // (a split view closes as one; its other pages are asked for again and passed over while it closes)
        if (tab->IsSplit()) {
          CloseSplitView(tab.get(), SplitClose::kArchive);
          return;
        }
        weak->GetTabStripModel()->CloseWebContents(tab->GetContents(), TabCloseTypes::CLOSE_USER_GESTURE | TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
      });
  return closed > 0;
}

bool PlaceTodayTab(BrowserWindowInterface* window, tabs::TabInterface* tab, tabs::TabInterface* before, tabs::TabInterface* after) {
  if (!window || !tab || tab->GetBrowserWindowInterface() != window || tab->IsPinned()) return false;
  auto* model = window->GetTabStripModel();
  if (model->GetIndexOfTab(tab) == TabStripModel::kNoTab) return false;
  const std::string space = SpaceForTab(window, tab);
  // A row that went meanwhile, was pinned, is in another Space or is the dragged row's own split view is passed over, as the sidebar's Today drop does.
  const auto usable = [&](tabs::TabInterface* other) {
    return other && other != tab && other->GetBrowserWindowInterface() == window && !other->IsPinned() && model->GetIndexOfTab(other) != TabStripModel::kNoTab &&
           SpaceForTab(window, other) == space && !(other->IsSplit() && other->GetSplit() == tab->GetSplit());
  };
  MoveRowBeside(model, tab, usable(before) ? before : nullptr, usable(after) ? after : nullptr, /*pinned=*/false);
  return true;
}

std::u16string MoveTabsToFavoritesAt(BrowserWindowInterface* window, const std::vector<tabs::TabInterface*>& tabs, int slot) {
  if (!window || !CanUseFolders(window)) return u"This Profile's Spaces can't be changed right now.";
  // All of them or none.
  for (tabs::TabInterface* tab : tabs) {
    if (!tab || tab->GetBrowserWindowInterface() != window || window->GetTabStripModel()->GetIndexOfTab(tab) == TabStripModel::kNoTab) return u"That tab is not there any more.";
    if (tab->GetGroup()) return u"A tab in a tab group can't be moved here yet.";
    if (tab->IsSplit()) return u"Split views can't be Favorites.";
  }
  PauseSpaceRefresh(true);
  for (tabs::TabInterface* tab : tabs) {
    WakeForMove(tab);
    MakeFavorite(window, tab);
  }
  PlaceFavorites(window, tabs, slot);
  PauseSpaceRefresh(false);
  RefreshSpaces(window, /*follow_active=*/false);
  return std::u16string();
}

std::u16string MoveTabToTodayAt(BrowserWindowInterface* window, tabs::TabInterface* tab, const std::string& to_space, tabs::TabInterface* before, tabs::TabInterface* after,
                                const std::vector<tabs::TabInterface*>& with) {
  if (!window || !CanUseFolders(window)) return u"This Profile's Spaces can't be changed right now.";
  auto* model = window->GetTabStripModel();
  const auto& spaces = window->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref);
  if (!tab || tab->GetBrowserWindowInterface() != window || model->GetIndexOfTab(tab) == TabStripModel::kNoTab) return u"That tab is not there any more.";
  if (tab->GetGroup()) return u"A tab in a tab group can't be moved here yet.";
  if (!HasRealSpaceID(spaces, to_space)) return u"That Space is not there any more.";
  const std::string from_space = SpaceForTab(window, tab);
  const bool was_pinned = tab->IsPinned();
  const bool favorite = IsFavorite(tab->GetContents());
  const bool cross = from_space != to_space;
  // A split view moves as one row, within Today.
  if (tab->IsSplit() && (was_pinned || cross)) return u"A split view stays where it is.";
  PauseSpaceRefresh(true);
  WakeForMove(tab);
  // As the sidebar's drop on Today does it for a pin (it leaves its folder and the pins), and as Move to Space does for another Space (the tab's own record of its Space).
  if (favorite) ToggleFavorite(window, tab);
  if (was_pinned) SetTabFolder(tab->GetContents(), "");
  if (cross) SetTabSpace(tab->GetContents(), to_space);
  if (was_pinned) model->SetTabPinned(model->GetIndexOfTab(tab), false);
  PauseSpaceRefresh(false);
  PlaceTodayTab(window, tab, before, after);
  // A window that showed the Space the tab left, with it in front, shows another tab of that Space; the window is not moved to the other Space. (A Favorite is in front in any Space, also
  // when it was made in the one it goes to.)
  if (cross || favorite) KeepAnotherTabInFront(window, tab, with);
  RefreshSpaces(window, /*follow_active=*/false);
  return std::u16string();
}

std::u16string PinTodayTabAt(BrowserWindowInterface* window, tabs::TabInterface* tab, const std::string& to_space, const std::string& list,
                             const std::string& before, bool first, const std::vector<tabs::TabInterface*>& with) {
  if (!window || !CanUseFolders(window)) return u"This Profile's Spaces can't be changed right now.";
  auto* model = window->GetTabStripModel();
  auto* prefs = window->GetProfile()->GetPrefs();
  const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
  if (!tab || tab->GetBrowserWindowInterface() != window || tab->IsPinned() || IsFavorite(tab->GetContents()) || model->GetIndexOfTab(tab) == TabStripModel::kNoTab)
    return u"That tab is not there any more.";
  if (tab->IsSplit()) return u"A split view stays in Today.";
  if (tab->GetGroup()) return u"A tab in a tab group can't be moved here yet.";
  if (!HasRealSpaceID(spaces, to_space)) return u"That Space is not there any more.";
  if (!list.empty() && !IsFolderInSpace(prefs->GetDict(kSidebarFoldersPref), spaces, list, to_space)) return u"That folder is not there any more.";
  const bool cross = SpaceForTab(window, tab) != to_space;
  PauseSpaceRefresh(true);
  SetTabFolder(tab->GetContents(), "");
  if (cross) SetTabSpace(tab->GetContents(), to_space);
  model->SetTabPinned(model->GetIndexOfTab(tab), true);
  PauseSpaceRefresh(false);
  // Then its place among the Space's pins, as the sidebar's drop of a Today tab among them puts it.
  PlaceRowInSpace(window, to_space, tab, std::string(), std::string(), RowPlace{list, before, first});
  if (cross) KeepAnotherTabInFront(window, tab, with);
  RefreshSpaces(window, /*follow_active=*/false);
  return std::u16string();
}

}  // namespace crescent
