// Copyright 2026 Crescent Authors. MIT License.
// The extensions' icons in a page bar, before the shield: Chromium's own
// toolbar buttons (ToolbarActionView) for the extensions its toolbar has
// pinned, so each one's popup, badge, menu, site access and key work as they do
// there. Chromium's toolbar stays behind, hidden, and owns what the buttons
// show (ExtensionsToolbarViewModel); the ones that are hidden, or that a narrow
// bar has no room for (page_bar_policy.h, PageBarExtensionsShown), are in Page
// Controls with all the others (page_bar_panel.cc). They show in the bar of the
// active page only, as they are about that page. Compiled into
// //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "chrome/browser/ui/extensions/extensions_toolbar_view_model.h"
#include "chrome/browser/ui/views/toolbar/toolbar_action_view.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/views/view.h"

class ExtensionsToolbarDesktop;

namespace crescent {

class PageBar;

class PageBarExtensions : public views::View,
                          public ToolbarActionView::Delegate,
                          public ExtensionsToolbarViewModel::Observer {
  METADATA_HEADER(PageBarExtensions, views::View)

 public:
  // `toolbar` is the window's hidden one; it says when it goes.
  PageBarExtensions(PageBar* bar, ExtensionsToolbarDesktop* toolbar);
  PageBarExtensions(const PageBarExtensions&) = delete;
  PageBarExtensions& operator=(const PageBarExtensions&) = delete;
  ~PageBarExtensions() override;

  // How many icons want the bar.
  int count() const { return static_cast<int>(pinned_.size()); }
  // Shows the first `count` of them; the width they take is PageBarUsedWidth's.
  void SetShown(int count);
  // The icon of `id` while it shows; else null.
  ToolbarActionView* ShownIcon(const std::string& id) const;
  // The popup of `id` opened at its icon, or closed: the icon stays pressed meanwhile.
  void PopupChanged(const std::string& id, bool open, bool by_user);
  // The page changed: every icon, badge and tooltip is read again.
  void UpdateIcons();
  // Lets go of the toolbar's buttons and of what they show.
  void Clear();

  // views::View:
  void Layout(PassKey) override;
  bool GetDropFormats(int* formats, std::set<ui::ClipboardFormatType>* types) override;
  bool AreDropTypesRequired() override;
  bool CanDrop(const ui::OSExchangeData& data) override;
  int OnDragUpdated(const ui::DropTargetEvent& event) override;
  void OnDragExited() override;
  views::View::DropCallback GetDropCallback(const ui::DropTargetEvent& event) override;

  // ToolbarActionView::Delegate:
  content::WebContents* GetCurrentWebContents() override;
  views::LabelButton* GetOverflowReferenceView() const override;
  gfx::Size GetToolbarActionSize() override;
  void MovePinnedActionBy(const std::string& action_id, int move_by) override;
  void UpdateHoverCard(ToolbarActionView*, ToolbarActionHoverCardUpdateType) override {}
  void OnContextMenuShown(const std::string& action_id) override;
  void OnContextMenuClosed(const std::string&) override {}
  bool IsFocusOnExtensionAction() const override;
  void WriteDragDataForView(views::View* sender, const gfx::Point& press_pt, ui::OSExchangeData* data) override;
  int GetDragOperationsForView(views::View* sender, const gfx::Point& p) override;
  bool CanStartDragForView(views::View* sender, const gfx::Point& press_pt, const gfx::Point& p) override;

  // ExtensionsToolbarViewModel::Observer:
  void OnActionsInitialized() override;
  void OnActionAdded(const ToolbarActionsModel::ActionId&) override {}  // The pinned ones follow.
  void OnActionRemoved(const ToolbarActionsModel::ActionId& action_id) override;
  void OnActionUpdated(const ToolbarActionsModel::ActionId& action_id) override;
  void OnPinnedActionsChanged() override;
  void OnActiveWebContentsChanged(bool is_same_document, content::WebContents* web_contents) override;

 private:
  // The pinned extensions again, in their order.
  void Follow();
  ToolbarActionView* IconFor(const std::string& id) const;
  // Its place among the pinned ones.
  std::optional<int> PlaceOf(const std::string& id) const;
  void ShowInstalledOnce();
  void SetDropGap(std::optional<int> gap);

  const raw_ptr<PageBar> bar_;
  raw_ptr<ExtensionsToolbarDesktop> toolbar_;
  std::vector<std::string> pinned_;
  // An icon for each extension that was shown since the bar was made. A hidden
  // one keeps it, unseen, as in Chromium's toolbar: the menu that hid it is the
  // icon's own, and still open.
  std::vector<std::pair<std::string, raw_ptr<ToolbarActionView>>> icons_;
  int shown_ = 0;
  std::optional<int> drop_gap_;  // Where a dragged icon would land: a line there.
  raw_ptr<views::View> drop_line_ = nullptr;
  base::CallbackListSubscription toolbar_closing_;
  base::ScopedObservation<ExtensionsToolbarViewModel, ExtensionsToolbarViewModel::Observer> model_{this};
  base::WeakPtrFactory<PageBarExtensions> weak_{this};
};

}  // namespace crescent
