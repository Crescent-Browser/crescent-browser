// Copyright 2026 Crescent Authors. MIT License.
// The page bar's view (crescent/page_bar.cc), for the other parts of the page
// bars: their place in the window (page_bar_window.cc) and the site panel
// (page_bar_panel.cc). Other code uses crescent/page_bar.h.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "components/prefs/pref_change_registrar.h"
#include "chrome/browser/ui/content_settings/content_setting_image_model.h"
#include "chrome/browser/ui/content_settings/content_setting_image_view_delegate.h"
#include "chrome/browser/ui/views/location_bar/icon_label_bubble_view.h"
#include "content/public/browser/web_contents_observer.h"
#include "crescent/page_bar_policy.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/themes.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/views/accessible_pane_view.h"
#include "ui/views/widget/widget_observer.h"

class BrowserView;
class ContentSettingImageView;
class ContentsWebView;
namespace tabs {
class TabInterface;
}
namespace page_actions {
class PageActionContainerView;
class PageActionView;
}
namespace views {
class BubbleDialogDelegate;
class Button;
class ImageView;
class Label;
class MenuRunner;
class WebView;
class Widget;
}

namespace crescent {

// The bar's colours: the theme's (and Space look's) page_bar tokens as painted.
struct PageBarColors {
  SkColor background = SK_ColorBLACK;
  SkColor text = SK_ColorWHITE;
  SkColor dim = SK_ColorWHITE;
  SkColor hover = SK_ColorGRAY;
  SkColor danger = SK_ColorRED;
  SkColor accent = SK_ColorBLUE;
  SkColor accent_ink = SK_ColorWHITE;
  SkColor separator = SK_ColorTRANSPARENT;  // Under the bar, with Increase Contrast.
};

// Where a bar sits in its window (page_bar_window.cc).
struct PageBarRole {
  bool toggle = false;         // The sidebar toggle: the leading bar, sidebar hidden.
  bool private_label = false;  // The leading bar of a private window.
  int buttons_room = 0;        // The window buttons' room at one end:
  bool buttons_trailing = false;  // the leading one (macOS) or the trailing one (Windows).
  int view = 1;                // This pane, from 1, of `views`.
  int views = 1;
  bool stacked = false;
  bool active = true;          // The active page: page-action icons and Copy Quote.
  bool throwaway = false;      // The private label is that of a script's throwaway session (crescent/script_marks.h).
  friend bool operator==(const PageBarRole&, const PageBarRole&) = default;
};

class PageBarButton;
class PageBarAddressButton;
class PageBarChip;

// What a narrow bar may leave to the site panel.
enum class PageBarControl { kBack, kForward, kReload, kAddress, kSplit, kClose, kIcons };

class PageBar : public views::AccessiblePaneView,
                public content::WebContentsObserver,
                public ContentSettingImageViewDelegate,
                public IconLabelBubbleView::Delegate,
                public ui::SimpleMenuModel::Delegate,
                public views::WidgetObserver {
  METADATA_HEADER(PageBar, views::AccessiblePaneView)

 public:
  PageBar(BrowserView* browser_view, ContentsWebView* page);
  PageBar(const PageBar&) = delete;
  PageBar& operator=(const PageBar&) = delete;
  ~PageBar() override;

  void SetRole(const PageBarRole& role);
  const PageBarRole& role() const { return role_; }
  // Reads the page again: address, security, loading, history, split state.
  void Refresh();
  void SetCorners(float upper_left, float upper_right);
  void SetQuote(bool visible);
  void UpdateContentSettings();
  void UpdateColors();

  content::WebContents* page() const { return web_contents(); }
  views::View* site_button() const;
  BrowserView* browser_view() const { return browser_view_; }
  const PageBarColors& colors() const { return colors_; }
  base::WeakPtr<PageBar> GetWeakPtr() { return weak_.GetWeakPtr(); }
  bool IsSplit() const;
  // The pane closes on its own, from its bar (crescent/split_row.h
  // SplitPageShowsClose): a page of a split view that is not pinned.
  bool ClosesPage() const;
  // What that close is called: "Archive This Tab", or "Close This Tab" in a
  // private window.
  const char16_t* CloseName() const;
  PageWarning Warning() const;
  // The address as the bar names it (never a path).
  const std::u16string& address_label() const { return shown_address_.label; }
  bool ControlShown(PageBarControl control) const;
  std::vector<page_actions::PageActionView*> DeclaredPageActions() const;
  // The action's icon while this bar shows it, else null.
  views::View* PageActionIcon(int action_id) const;
  void InvokePageAction(int action_id);
  // False when the page has nothing of that type to show.
  bool ShowContentSettingBubble(ContentSettingImageModel::ImageType type);
  // Whether `point` (the bar's coordinates, as painted: mirrored in a
  // right-to-left window) is on the bar but on no control.
  bool IsDragPoint(const gfx::Point& point) const;
  // Makes this bar's page the active one.
  void ActivatePage();
  // Activates the page, then runs a browser command with `event`'s modifiers.
  void RunCommand(int command, int event_flags);
  void CopyLink();
  void ShowPageInformation();
  // What the capture icon opens: the camera and microphone bubble, or for
  // sharing the page information.
  void ShowCapture();
  void ShowSplitMenu(ui::mojom::MenuSourceType source);
  void ToggleSitePanel();
  void CloseSitePanel();
  // Closes it and runs `then` in a later task, once its window is gone. On Windows the browser's window is activated when that window goes,
  // which would end a menu, or a share, that opened before.
  void CloseSitePanelThen(base::OnceClosure then);
  // Blocking ads, trackers and cookie banners on the page's site (crescent/content_blocking_policy.h): the shield's bubble.
  void ToggleBlockingBubble();
  void CloseBlockingBubble();
  // The SuperBoosts for the page (crescent/superboost_policy.h): the button's popover, a switch for each.
  void ToggleSuperBoostPopover();
  void ShowSuperBoostPopover();
  void CloseSuperBoostPopover();
  void CheckSuperBoostAnchor();
  void CheckSuperBoostAnchorSoon();
  bool ShieldShown() const;
  views::View* shield_button() const;
  // A menu (an extension action's) at the site button.
  void ShowMenuAtSite(ui::MenuModel* model);

  // views::AccessiblePaneView:
  views::View* GetDefaultFocusableChild() override;

  // views::View:
  gfx::Size CalculatePreferredSize(const views::SizeBounds& available_size) const override;
  gfx::Size GetMinimumSize() const override;
  void Layout(PassKey) override;
  void OnPaint(gfx::Canvas* canvas) override;
  void OnThemeChanged() override;
  void AddedToWidget() override;
  void ChildPreferredSizeChanged(views::View* child) override;
  void ChildVisibilityChanged(views::View* child) override;
  void VisibilityChanged(views::View* starting_from, bool is_visible) override;

  // content::WebContentsObserver:
  void DidStartNavigation(content::NavigationHandle* navigation) override;
  void DidRedirectNavigation(content::NavigationHandle* navigation) override;
  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void DidChangeVisibleSecurityState() override;
  void NavigationEntryCommitted(const content::LoadCommittedDetails& details) override;
  void NavigationEntriesDeleted() override;
  void NavigationEntryChanged(const content::EntryChangedDetails& details) override;
  void DidStartLoading() override;
  void DidStopLoading() override;
  void LoadProgressChanged(double progress) override;
  void PrimaryPageChanged(content::Page& page) override;
  void WebContentsDestroyed() override;

  // ContentSettingImageViewDelegate:
  bool ShouldHideContentSettingImage() override;
  content::WebContents* GetContentSettingWebContents() override;
  ContentSettingBubbleModelDelegate* GetContentSettingBubbleModelDelegate() override;

  // IconLabelBubbleView::Delegate:
  SkColor GetIconLabelBubbleSurroundingForegroundColor() const override;
  SkColor GetIconLabelBubbleBackgroundColor() const override;

  // ui::SimpleMenuModel::Delegate (the split menu):
  bool IsCommandIdEnabled(int command) const override;
  void ExecuteCommand(int command, int event_flags) override;

  // views::WidgetObserver (the site panel):
  void OnWidgetDestroying(views::Widget* widget) override;

 private:
  // The bubble of one of the bar's buttons now (crescent/shortcut_tooltip.h):
  // its name and the key that does what it does.
  std::optional<ShortcutTip> Tip(const PageBarButton* button) const;
  // The buttons that have such a bubble.
  std::vector<PageBarButton*> ShortcutButtons() const;
  void CreateIcons();
  void Attach(views::WebView* web_view);
  void Detach(views::WebView* web_view);
  void UpdateAddress();
  void UpdateShield();
  void BlockingSettingsChanged();
  void UpdateSuperBoost();
  void ScriptMarksChanged();
  void UpdateNavigationButtons();
  void BindPageActions();
  void UpdateSurface();
  // The bar's plan at its present width and state.
  PageBarPlan Plan();
  PageBarRequest Request() const;
  bool AddressFits(const PageBarRequest& request, const PageBarPlan& plan) const;
  int VisibleIconCount() const;
  int VisibleIconsWidth() const;
  // Follows the recording and sharing state of the page's tab.
  void WatchCapture();
  void UpdateCapture();
  std::optional<tabs::TabAlert> CaptureAlert() const;
  bool CameraIconShown() const;
  void ShowCopiedNotice();
  void CloseCopiedNotice();

  const raw_ptr<BrowserView> browser_view_;
  PageBarRole role_;
  bool UsesBlankBackdrop() const;
  bool blank_backdrop_ = false;
  PageBarColors colors_;
  float upper_left_ = 0;
  float upper_right_ = 0;
  bool quote_ = false;
  bool plan_icons_ = true;

  raw_ptr<PageBarButton> toggle_ = nullptr;
  raw_ptr<PageBarChip> private_ = nullptr;
  raw_ptr<PageBarChip> script_ = nullptr;  // Stop, while a script holds the page.
  raw_ptr<PageBarButton> back_ = nullptr;
  raw_ptr<PageBarButton> forward_ = nullptr;
  raw_ptr<PageBarButton> reload_ = nullptr;
  raw_ptr<PageBarButton> link_ = nullptr;
  raw_ptr<PageBarChip> warning_ = nullptr;
  raw_ptr<PageBarAddressButton> address_ = nullptr;
  raw_ptr<PageBarButton> quote_button_ = nullptr;
  raw_ptr<PageBarButton> capture_ = nullptr;
  raw_ptr<page_actions::PageActionContainerView> page_actions_ = nullptr;
  std::vector<raw_ptr<ContentSettingImageView>> content_settings_;
  // The multiple-downloads permission, which Page Controls shows.
  std::unique_ptr<ContentSettingImageModel> downloads_setting_ = ContentSettingImageModel::CreateForContentType(
      ContentSettingImageModel::ImageType::kAutomaticDownloads);
  raw_ptr<PageBarButton> superboost_ = nullptr;
  raw_ptr<PageBarButton> shield_ = nullptr;
  raw_ptr<PageBarButton> site_ = nullptr;
  raw_ptr<PageBarButton> split_ = nullptr;
  raw_ptr<PageBarButton> close_ = nullptr;

  PageAddress shown_address_;
  size_t keep_ = 0;  // The registrable domain's length at the end of it.

  base::WeakPtr<tabs::TabInterface> capture_tab_;
  base::CallbackListSubscription capture_changed_;

  ui::SimpleMenuModel split_menu_{this};
  std::vector<PageSplitItem> split_items_;
  std::unique_ptr<views::MenuRunner> menu_runner_;

  std::unique_ptr<views::BubbleDialogDelegate> panel_delegate_;
  std::unique_ptr<views::Widget> panel_;
  base::OnceClosure after_panel_;  // What waits for its window to be gone (CloseSitePanelThen).
  std::unique_ptr<views::BubbleDialogDelegate> blocking_delegate_;
  std::unique_ptr<views::Widget> blocking_;
  std::unique_ptr<views::BubbleDialogDelegate> superboost_delegate_;
  std::unique_ptr<views::Widget> superboost_popover_;
  base::CallbackListSubscription superboost_changed_;  // the boosts changed (crescent/superboost_engine.h)
  PrefChangeRegistrar local_prefs_;
  PrefChangeRegistrar profile_prefs_;
  base::CallbackListSubscription blocking_available_;  // the blocker loaded or unloaded in this Profile (content_blocking_mirror.h)
  std::unique_ptr<views::BubbleDialogDelegate> notice_delegate_;
  std::unique_ptr<views::Widget> notice_;
  base::OneShotTimer notice_timer_;

  base::CallbackListSubscription attached_;
  base::CallbackListSubscription detached_;
  base::CallbackListSubscription script_changed_;
  base::WeakPtrFactory<PageBar> weak_{this};
};

// Every page bar of `browser_view`, in pane order.
std::vector<PageBar*> PageBarsOf(const BrowserView* browser_view);
PageBar* ActivePageBarView(BrowserWindowInterface* browser);

// The site panel of `bar`'s page, anchored on its site button
// (page_bar_panel.cc).
std::unique_ptr<views::View> CreateSitePanelContents(PageBar* bar);
// The system's share picker for the page's clean link, at `anchor`.
void SharePage(BrowserView* browser_view, views::View* anchor);
// Chromium's app menu (More, and tabs on top's menu button), at `anchor`;
// opened by keyboard it starts with its first item selected.
void ShowAppMenuAt(BrowserView* browser_view, views::View* anchor, bool from_keyboard);

}  // namespace crescent
