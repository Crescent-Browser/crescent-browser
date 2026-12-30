// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_bar_extensions.h"

#include <algorithm>
#include <memory>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/extensions/extensions_container.h"
#include "chrome/browser/ui/toolbar/toolbar_action_view_model.h"
#include "chrome/browser/ui/toolbar/toolbar_actions_model.h"
#include "chrome/browser/ui/views/extensions/browser_action_drag_data.h"
#include "chrome/browser/ui/views/extensions/extensions_toolbar_desktop.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/web_contents.h"
#include "crescent/blocking_pack.h"
#include "crescent/page_bar.h"
#include "crescent/page_bar_policy.h"
#include "crescent/page_bar_view.h"
#include "crescent/workspace_prefs.h"
#include "extensions/browser/extension_prefs.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/ui_util.h"
#include "extensions/common/extension.h"
#include "extensions/common/manifest.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/dragdrop/drag_drop_types.h"
#include "ui/base/dragdrop/mojom/drag_drop_types.mojom.h"
#include "ui/base/dragdrop/os_exchange_data.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/compositor/layer_tree_owner.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/focus/focus_manager.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"

namespace crescent {
namespace {

constexpr int kSlot = kPageBarButton + kPageBarGap;

// Chromium's button, but the extension's key stays with the one in the hidden
// toolbar: a second button would take it away as it goes.
class PageBarExtensionIcon : public ToolbarActionView {
  METADATA_HEADER(PageBarExtensionIcon, ToolbarActionView)

 public:
  PageBarExtensionIcon(ToolbarActionViewModel* model, Delegate* delegate) : ToolbarActionView(model, delegate) {
    views::FocusRing::Get(this)->SetOutsetFocusRingDisabled(true);
  }

 private:
  void AddedToWidget() override { views::MenuButton::AddedToWidget(); }
  void RemovedFromWidget() override { views::MenuButton::RemovedFromWidget(); }
};
BEGIN_METADATA(PageBarExtensionIcon)
END_METADATA

}  // namespace

PageBarExtensions::PageBarExtensions(PageBar* bar, ExtensionsToolbarDesktop* toolbar) : bar_(bar), toolbar_(toolbar) {
  GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
  GetViewAccessibility().SetName(std::u16string(u"Extensions"));
  SetVisible(false);
  toolbar_closing_ = toolbar->AddCrescentClosingCallback(base::BindOnce(&PageBarExtensions::Clear, base::Unretained(this)));
  model_.Observe(toolbar->GetToolbarViewModel());
  if (toolbar->GetToolbarViewModel()->AreActionsInitialized()) OnActionsInitialized();
}

PageBarExtensions::~PageBarExtensions() { Clear(); }

void PageBarExtensions::Clear() {
  model_.Reset();
  toolbar_closing_ = {};
  weak_.InvalidateWeakPtrs();
  drop_line_ = nullptr;
  // An icon that goes closes its popup, which asks here for its icon.
  pinned_.clear();
  shown_ = 0;
  icons_.clear();
  RemoveAllChildViews();
  toolbar_ = nullptr;
}

ToolbarActionView* PageBarExtensions::IconFor(const std::string& id) const {
  auto it = std::ranges::find(icons_, id, &std::pair<std::string, raw_ptr<ToolbarActionView>>::first);
  return it == icons_.end() ? nullptr : it->second.get();
}

std::optional<int> PageBarExtensions::PlaceOf(const std::string& id) const {
  auto it = std::ranges::find(pinned_, id);
  return it == pinned_.end() ? std::nullopt : std::make_optional(static_cast<int>(it - pinned_.begin()));
}

ToolbarActionView* PageBarExtensions::ShownIcon(const std::string& id) const {
  ToolbarActionView* icon = IconFor(id);
  return icon && icon->IsDrawn() && icon->width() > 0 ? icon : nullptr;
}

void PageBarExtensions::PopupChanged(const std::string& id, bool open, bool by_user) {
  // Closed: also when the icon has gone out of sight meanwhile.
  ToolbarActionView* icon = open ? ShownIcon(id) : IconFor(id);
  if (!icon) return;
  if (open) icon->OnPopupShown(by_user);
  else icon->OnPopupClosed();
}

void PageBarExtensions::UpdateIcons() {
  for (const auto& [id, icon] : icons_) icon->UpdateState();
}

void PageBarExtensions::Follow() {
  if (!toolbar_) return;
  ExtensionsToolbarViewModel* model = toolbar_->GetToolbarViewModel();
  std::vector<std::string> pinned;
  if (ToolbarActionsModel::CanShowActionsInToolbar(*bar_->browser_view()->browser())) {
    for (const std::string& id : model->GetPinnedActionIds())
      if (model->GetActionModelForId(id)) pinned.push_back(id);
  }
  for (const std::string& id : pinned) {
    if (IconFor(id)) continue;
    auto icon = std::make_unique<PageBarExtensionIcon>(model->GetActionModelForId(id), this);
    icon->SetVisible(false);
    icons_.emplace_back(id, AddChildView(std::move(icon)));
  }
  pinned_ = std::move(pinned);
  // The keyboard and screen readers go through them in their order.
  for (size_t i = 0; i < pinned_.size(); ++i) ReorderChildView(IconFor(pinned_[i]), i);
  bar_->InvalidateLayout();
  InvalidateLayout();
}

void PageBarExtensions::SetShown(int count) {
  count = std::clamp(count, 0, this->count());
  if (shown_ != count) {
    shown_ = count;
    InvalidateLayout();
  }
  SetVisible(shown_ > 0);
}

void PageBarExtensions::Layout(PassKey) {
  for (const auto& [id, icon] : icons_) {
    const std::optional<int> place = PlaceOf(id);
    const bool visible = place && *place < shown_;
    icon->SetVisible(visible);
    if (visible) icon->SetBounds(*place * kSlot, (height() - kPageBarButton) / 2, kPageBarButton, kPageBarButton);
  }
  if (drop_line_) {
    drop_line_->SetVisible(drop_gap_.has_value());
    drop_line_->SetBounds(std::clamp(drop_gap_.value_or(0) * kSlot - kPageBarGap, 0, std::max(0, width() - 2)), height() / 2 - 9, 2, 18);
  }
}

// ---- ToolbarActionView::Delegate ----------------------------------------------------------------

content::WebContents* PageBarExtensions::GetCurrentWebContents() { return bar_->page(); }

views::LabelButton* PageBarExtensions::GetOverflowReferenceView() const {
  return views::AsViewClass<views::LabelButton>(bar_->site_button());
}

gfx::Size PageBarExtensions::GetToolbarActionSize() { return gfx::Size(kPageBarButton, kPageBarButton); }

void PageBarExtensions::MovePinnedActionBy(const std::string& action_id, int move_by) {
  if (toolbar_ && toolbar_->GetToolbarViewModel()->IsActionDraggable(action_id))
    toolbar_->GetToolbarViewModel()->MovePinnedActionBy(action_id, move_by);
}

void PageBarExtensions::OnContextMenuShown(const std::string&) {
  // As Chromium's toolbar does on macOS, where an open popup would stay over the menu.
  if (toolbar_) toolbar_->HideActivePopup();
}

bool PageBarExtensions::IsFocusOnExtensionAction() const {
  const views::FocusManager* focus = GetFocusManager();
  return focus && focus->GetFocusedView() && Contains(focus->GetFocusedView());
}

// ---- Dragging an icon among the others -----------------------------------------------------------

void PageBarExtensions::WriteDragDataForView(views::View* sender, const gfx::Point& press_pt, ui::OSExchangeData* data) {
  auto* icon = views::AsViewClass<ToolbarActionView>(sender);
  if (!icon) return;
  const std::string id = icon->view_model()->GetId();
  data->provider().SetDragImage(
      icon->view_model()->GetIcon(GetCurrentWebContents(), GetToolbarActionSize()).Rasterize(GetColorProvider()),
      press_pt.OffsetFromOrigin());
  BrowserActionDragData(id, PlaceOf(id).value_or(0)).Write(bar_->browser_view()->GetProfile(), data);
}

int PageBarExtensions::GetDragOperationsForView(views::View*, const gfx::Point&) {
  return bar_->browser_view()->GetProfile()->IsOffTheRecord() ? ui::DragDropTypes::DRAG_NONE : ui::DragDropTypes::DRAG_MOVE;
}

bool PageBarExtensions::CanStartDragForView(views::View* sender, const gfx::Point&, const gfx::Point&) {
  auto* icon = views::AsViewClass<ToolbarActionView>(sender);
  return icon && toolbar_ && toolbar_->GetToolbarViewModel()->IsActionDraggable(icon->view_model()->GetId());
}

bool PageBarExtensions::GetDropFormats(int*, std::set<ui::ClipboardFormatType>* types) {
  return BrowserActionDragData::GetDropFormats(types);
}
bool PageBarExtensions::AreDropTypesRequired() { return BrowserActionDragData::AreDropTypesRequired(); }
bool PageBarExtensions::CanDrop(const ui::OSExchangeData& data) {
  return toolbar_ && BrowserActionDragData::CanDrop(data, bar_->browser_view()->GetProfile());
}

int PageBarExtensions::OnDragUpdated(const ui::DropTargetEvent& event) {
  BrowserActionDragData data;
  // It may have been uninstalled or hidden while it was dragged.
  if (!data.Read(event.data()) || !PlaceOf(data.id())) {
    SetDropGap(std::nullopt);
    return ui::DragDropTypes::DRAG_NONE;
  }
  SetDropGap(ExtensionDropGap(GetMirroredXInView(event.x()), shown_));
  return ui::DragDropTypes::DRAG_MOVE;
}

void PageBarExtensions::OnDragExited() { SetDropGap(std::nullopt); }

views::View::DropCallback PageBarExtensions::GetDropCallback(const ui::DropTargetEvent& event) {
  BrowserActionDragData data;
  const std::optional<int> gap = drop_gap_;
  SetDropGap(std::nullopt);
  if (!gap || !data.Read(event.data())) return base::NullCallback();
  return base::BindOnce(
      [](base::WeakPtr<PageBarExtensions> self, std::string id, int gap, const ui::DropTargetEvent&,
         ui::mojom::DragOperation& done, std::unique_ptr<ui::LayerTreeOwner>) {
        const std::optional<int> from = self && self->toolbar_ ? self->PlaceOf(id) : std::nullopt;
        if (!from) return;
        self->toolbar_->GetToolbarViewModel()->MovePinnedAction(id, ExtensionDropPlace(*from, gap));
        done = ui::mojom::DragOperation::kMove;
      },
      weak_.GetWeakPtr(), data.id(), *gap);
}

void PageBarExtensions::SetDropGap(std::optional<int> gap) {
  if (drop_gap_ == gap) return;
  drop_gap_ = gap;
  if (gap && !drop_line_) {
    drop_line_ = AddChildView(std::make_unique<views::View>());
    drop_line_->SetCanProcessEventsWithinSubtree(false);
    drop_line_->GetViewAccessibility().SetIsIgnored(true);
  }
  if (drop_line_) drop_line_->SetBackground(views::CreateSolidBackground(bar_->colors().accent));
  InvalidateLayout();
}

// ---- ExtensionsToolbarViewModel::Observer --------------------------------------------------------

void PageBarExtensions::OnActionsInitialized() {
  Follow();
  // In a later task: another window may not have heard yet that the extensions are there.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&PageBarExtensions::ShowInstalledOnce, weak_.GetWeakPtr()));
}

void PageBarExtensions::OnActionRemoved(const ToolbarActionsModel::ActionId& action_id) {
  // What the icon shows lives until this returns.
  auto it = std::ranges::find(icons_, action_id, &std::pair<std::string, raw_ptr<ToolbarActionView>>::first);
  if (it != icons_.end()) {
    ToolbarActionView* icon = it->second;
    icons_.erase(it);
    RemoveChildViewT(icon);
  }
  std::erase(pinned_, action_id);
  shown_ = std::min(shown_, count());
  bar_->InvalidateLayout();
}

void PageBarExtensions::OnActionUpdated(const ToolbarActionsModel::ActionId& action_id) {
  if (ToolbarActionView* icon = IconFor(action_id)) icon->UpdateState();
}

void PageBarExtensions::OnPinnedActionsChanged() { Follow(); }

void PageBarExtensions::OnActiveWebContentsChanged(bool, content::WebContents*) { UpdateIcons(); }

// The first start of a Profile with the icons (page_bar_policy.h, ExtensionsToShowAtFirst).
void PageBarExtensions::ShowInstalledOnce() {
  Profile* profile = bar_->browser_view()->GetProfile();
  if (profile->IsOffTheRecord() || profile->GetPrefs()->GetBoolean(kExtensionsShownOncePref)) return;
  auto* model = ToolbarActionsModel::Get(profile);
  auto* extension_prefs = extensions::ExtensionPrefs::Get(profile);
  auto* registry = extensions::ExtensionRegistry::Get(profile);
  if (!model || !extension_prefs || !registry) return;
  profile->GetPrefs()->SetBoolean(kExtensionsShownOncePref, true);
  const extensions::ExtensionIdList stored = extension_prefs->GetPinnedExtensions();
  std::vector<InstalledExtension> installed;
  // The ones that are turned off too: they come back shown. Chromium leaves out
  // of its list what has no button.
  for (const auto* set : {&registry->enabled_extensions(), &registry->disabled_extensions()}) {
    for (const auto& extension : *set) {
      const std::string& id = extension->id();
      if (!extensions::ui_util::ShouldDisplayInExtensionSettings(*extension) || IsManagedBlockingPack(extension.get()) ||
          extensions::Manifest::IsComponentLocation(extension->location()))
        continue;
      const bool shown = std::ranges::contains(stored, id) || model->IsActionPinned(id);
      installed.push_back({.id = id,
                           .name = base::UTF8ToUTF16(extension->name()),
                           .shown = shown,
                           .taken_off = !shown && extension_prefs->WasPinnedByDefault(id) == true});
    }
  }
  const std::vector<std::string> add = ExtensionsToShowAtFirst(std::move(installed));
  if (add.empty()) return;
  extensions::ExtensionIdList list = stored;
  list.insert(list.end(), add.begin(), add.end());
  extension_prefs->SetPinnedExtensions(list);
}

BEGIN_METADATA(PageBarExtensions)
END_METADATA

}  // namespace crescent
