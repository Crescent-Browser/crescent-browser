// Copyright 2026 Crescent Authors. MIT License.
// The page bar (crescent/page_bar_policy.h): back, forward and reload at the
// start; the link icon (or the security warning) and the domain in the middle;
// at the end Copy Quote while text is selected, the active page's own icons,
// the recording or sharing icon, the page controls button, Split View and, in
// a split, Close. One bar per pane, each reading only its own page.
// Compiled into //chrome/browser/ui/views/frame:browser_view.
#include "crescent/page_bar.h"
#include "crescent/last_tab_navigation.h"
#include "crescent/last_tab_policy.h"
#include "crescent/start_page_policy.h"
#include "crescent/workspace_commands.h"
#include "crescent/page_bar_view.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/i18n/rtl.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ssl/chrome_security_state_util.h"
#include "chrome/browser/ui/actions/chrome_action_id.h"
#include "chrome/browser/ui/browser_actions.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_content_setting_bubble_model_delegate.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/bubble_anchor_util.h"
#include "chrome/browser/ui/content_settings/content_setting_image_model.h"
#include "chrome/browser/ui/page_action/page_action_controller.h"
#include "chrome/browser/ui/page_action/page_action_properties_provider.h"
#include "chrome/browser/ui/page_info/page_info_dialog.h"
#include "chrome/browser/ui/tabs/alert/tab_alert_controller.h"
#include "chrome/browser/ui/tabs/alert/tab_alert_icon.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_user_gesture_details.h"
#include "chrome/browser/ui/toolbar/back_forward_menu_model.h"
#include "chrome/browser/ui/views/content_setting_bubble_contents.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/contents_web_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "chrome/browser/ui/views/location_bar/content_setting_image_view.h"
#include "chrome/browser/ui/views/page_action/page_action_container_view.h"
#include "chrome/browser/ui/views/page_action/page_action_view.h"
#include "chrome/browser/ui/views/page_action/page_action_view_params.h"
#include "chrome/browser/ui/views/toolbar/toolbar_button.h"
#include "components/security_state/core/security_state.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "crescent/command_bar.h"
#include "crescent/content_blocking_mirror.h"
#include "crescent/content_blocking_policy.h"
#include "crescent/content_blocking_site.h"
#include "crescent/keyboard_parity.h"
#include "crescent/prism_views.h"
#include "crescent/script_marks.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/split_row.h"
#include "crescent/sidebar_commands.h"
#include "crescent/split_layout.h"
#include "crescent/superboost_policy.h"
#include "crescent/superboost_service.h"
#include "crescent/superboost_site.h"
#include "crescent/tab_appearance.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/actions/actions.h"
#include "ui/base/menu_source_utils.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/base/window_open_disposition_utils.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/gfx/paint_vector_icon.h"
#include "ui/gfx/text_utils.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "ui/views/animation/ink_drop.h"
#include "ui/views/controls/button/toggle_button.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/style/typography.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace crescent {
namespace {

// Two opening quotation marks: Copy Quote. An original Crescent glyph.
constexpr gfx::PathElement kQuotePath[] = {
    gfx::CANVAS_DIMENSIONS, 24,
    gfx::MOVE_TO, 5, 18,
    gfx::LINE_TO, 8, 18, gfx::LINE_TO, 10.5f, 13, gfx::LINE_TO, 10.5f, 6,
    gfx::LINE_TO, 4, 6, gfx::LINE_TO, 4, 13, gfx::LINE_TO, 7.2f, 13, gfx::CLOSE,
    gfx::MOVE_TO, 14.5f, 18,
    gfx::LINE_TO, 17.5f, 18, gfx::LINE_TO, 20, 13, gfx::LINE_TO, 20, 6,
    gfx::LINE_TO, 13.5f, 6, gfx::LINE_TO, 13.5f, 13, gfx::LINE_TO, 16.7f, 13, gfx::CLOSE};
constexpr gfx::VectorIconRep kQuoteReps[] = {{kQuotePath}};
constexpr gfx::VectorIcon kQuoteIcon(kQuoteReps, 1, "CrescentQuote");

// The blocking shield, on (solid) and off (an outline with a slash across it). Original Crescent glyphs.
constexpr gfx::PathElement kShieldPath[] = {
    gfx::CANVAS_DIMENSIONS, 20,
    gfx::MOVE_TO, 10, 2,
    gfx::LINE_TO, 16.5f, 4.4f, gfx::LINE_TO, 16.5f, 9.6f,
    gfx::CUBIC_TO, 16.5f, 13.6f, 13.8f, 16.4f, 10, 18,
    gfx::CUBIC_TO, 6.2f, 16.4f, 3.5f, 13.6f, 3.5f, 9.6f,
    gfx::LINE_TO, 3.5f, 4.4f, gfx::CLOSE};
constexpr gfx::PathElement kShieldSlashedPath[] = {
    gfx::CANVAS_DIMENSIONS, 20,
    // the outline: the shield, and the same shield smaller and wound the other way, which is the hole
    gfx::MOVE_TO, 10, 2,
    gfx::LINE_TO, 16.5f, 4.4f, gfx::LINE_TO, 16.5f, 9.6f,
    gfx::CUBIC_TO, 16.5f, 13.6f, 13.8f, 16.4f, 10, 18,
    gfx::CUBIC_TO, 6.2f, 16.4f, 3.5f, 13.6f, 3.5f, 9.6f,
    gfx::LINE_TO, 3.5f, 4.4f, gfx::CLOSE,
    gfx::MOVE_TO, 10, 3.9f,
    gfx::LINE_TO, 5.1f, 5.7f,
    gfx::LINE_TO, 5.1f, 9.6f,
    gfx::CUBIC_TO, 5.1f, 12.7f, 7.1f, 14.9f, 10, 16.3f,
    gfx::CUBIC_TO, 12.9f, 14.9f, 14.9f, 12.7f, 14.9f, 9.6f,
    gfx::LINE_TO, 14.9f, 5.7f, gfx::CLOSE,
    // the slash, from the upper left to the lower right
    gfx::MOVE_TO, 2.6f, 4.2f, gfx::LINE_TO, 4.2f, 2.6f, gfx::LINE_TO, 17.4f, 15.8f, gfx::LINE_TO, 15.8f, 17.4f, gfx::CLOSE};
constexpr gfx::VectorIconRep kShieldReps[] = {{kShieldPath}};
constexpr gfx::VectorIconRep kShieldSlashedReps[] = {{kShieldSlashedPath}};
constexpr gfx::VectorIcon kShieldIcon(kShieldReps, 1, "CrescentShield");
constexpr gfx::VectorIcon kShieldSlashedIcon(kShieldSlashedReps, 1, "CrescentShieldSlashed");

// SuperBoost: a bolt, solid while one of the page's boosts is on, its outline while all are off. Original Crescent glyphs.
constexpr gfx::PathElement kSuperBoostPath[] = {
    gfx::CANVAS_DIMENSIONS, 20,
    gfx::MOVE_TO, 11.5f, 2, gfx::LINE_TO, 4.5f, 11.2f, gfx::LINE_TO, 9.4f, 11.2f, gfx::LINE_TO, 8.4f, 18,
    gfx::LINE_TO, 15.5f, 8.6f, gfx::LINE_TO, 10.7f, 8.6f, gfx::CLOSE};
constexpr gfx::PathElement kSuperBoostOffPath[] = {
    gfx::CANVAS_DIMENSIONS, 20,
    gfx::STROKE, 1.4f,
    gfx::MOVE_TO, 11.5f, 2, gfx::LINE_TO, 4.5f, 11.2f, gfx::LINE_TO, 9.4f, 11.2f, gfx::LINE_TO, 8.4f, 18,
    gfx::LINE_TO, 15.5f, 8.6f, gfx::LINE_TO, 10.7f, 8.6f, gfx::CLOSE};
constexpr gfx::VectorIconRep kSuperBoostReps[] = {{kSuperBoostPath}};
constexpr gfx::VectorIconRep kSuperBoostOffReps[] = {{kSuperBoostOffPath}};
constexpr gfx::VectorIcon kSuperBoostIcon(kSuperBoostReps, 1, "CrescentSuperBoost");
constexpr gfx::VectorIcon kSuperBoostOffIcon(kSuperBoostOffReps, 1, "CrescentSuperBoostOff");

constexpr int kIconSize = 16;
constexpr int kAddressPadding = 6;
constexpr int kChipHeight = 24;
// The chip of a page that a script holds; in a narrow bar the second alone, and in the narrowest its icon.
constexpr char16_t kScriptWords[] = u"A script is using this tab \u00b7 Stop";
constexpr char16_t kScriptStop[] = u"Stop";
// What the label of a window that keeps nothing says.
std::u16string PrivateWords(const PageBarRole& role) { return role.throwaway ? u"Script session" : u"Private"; }

gfx::Rect ButtonBounds(int x, int height) {
  return gfx::Rect(x, (height - kPageBarButton) / 2, kPageBarButton, kPageBarButton);
}

}  // namespace

// A bar button: Chromium's toolbar button (ink drop, focus ring, long-press
// menus) in the bar's colours. Its history menu reads the active page, so
// showing it activates the bar's page first.
class PageBarButton : public ToolbarButton {
  METADATA_HEADER(PageBarButton, ToolbarButton)

 public:
  PageBarButton(PageBar* bar, PressedCallback callback, const gfx::VectorIcon& icon,
                const std::u16string& name, std::unique_ptr<ui::MenuModel> model = nullptr,
                TabStripModel* strip = nullptr)
      : ToolbarButton(std::move(callback), std::move(model), strip), bar_(bar), icon_(&icon) {
    SetLayoutInsets(gfx::Insets((kPageBarButton - kIconSize) / 2));
    SetName(name);
    SetVectorIcon(icon);
  }
  void SetName(const std::u16string& name) {
    SetTooltipText(name);
    GetViewAccessibility().SetName(name);
  }
  void SetIcon(const gfx::VectorIcon& icon) {
    if (icon_ == &icon) return;
    icon_ = &icon;
    SetVectorIcon(icon);
  }
  // In the warning colour: the capture icon.
  void SetAlarm() { alarm_ = true; }
  void ApplyColors() {
    views::InkDrop::Get(this)->SetBaseColor(bar_->colors().text);
    UpdateIcon();
    PaintBadge();
    SchedulePaint();
  }
  // A dot over the icon's upper corner: something is waiting in the panel.
  void SetBadge(bool badge) {
    if (badge && !badge_) {
      badge_ = AddChildView(std::make_unique<views::View>());
      badge_->SetCanProcessEventsWithinSubtree(false);
      badge_->SetBounds(kPageBarButton - 11, 3, 8, 8);
      PaintBadge();
    }
    if (badge_) badge_->SetVisible(badge);
  }
  gfx::Size CalculatePreferredSize(const views::SizeBounds&) const override {
    return gfx::Size(kPageBarButton, kPageBarButton);
  }
  SkColor GetForegroundColor(ButtonState state) const override {
    const PageBarColors& c = bar_->colors();
    if (state == STATE_DISABLED) return SkColorSetA(c.dim, 0x66);
    return alarm_ ? c.danger : c.text;
  }
  int GetIconSize() const override { return kIconSize; }
  void ShowDropDownMenu(ui::mojom::MenuSourceType source) override {
    bar_->ActivatePage();
    ToolbarButton::ShowDropDownMenu(source);
  }
 private:
  void PaintBadge() {
    if (badge_) badge_->SetBackground(views::CreateRoundedRectBackground(bar_->colors().accent, 4));
  }

  const raw_ptr<PageBar> bar_;
  raw_ptr<const gfx::VectorIcon> icon_;
  raw_ptr<views::View> badge_ = nullptr;
  bool alarm_ = false;
};
BEGIN_METADATA(PageBarButton)
END_METADATA

// An icon and a few words: "Private", or the security warning.
class PageBarChip : public views::LabelButton {
  METADATA_HEADER(PageBarChip, views::LabelButton)

 public:
  explicit PageBarChip(PressedCallback callback) : views::LabelButton(std::move(callback), std::u16string()) {
    SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(3, 6)));
    SetImageLabelSpacing(4);
    SetTextSubpixelRenderingEnabled(false);
    SetFocusBehavior(FocusBehavior::ACCESSIBLE_ONLY);
    SetMinSize(gfx::Size(0, kChipHeight));
    SetMaxSize(gfx::Size(0, kChipHeight));
  }
  // The name screen readers hear, whether or not its words show.
  void SetName(const std::u16string& name) {
    name_ = name;
    GetViewAccessibility().SetName(name_);
  }
  // `words` may be hidden (a narrow bar), never the icon.
  void Update(const gfx::VectorIcon& icon, const std::u16string& words, bool show_words, SkColor color,
              SkColor background) {
    SetImageModel(STATE_NORMAL, ui::ImageModel::FromVectorIcon(icon, color, 14));
    SetText(show_words ? words : std::u16string());
    if (!name_.empty()) GetViewAccessibility().SetName(name_);
    SetEnabledTextColors(color);
    SetTextColor(STATE_DISABLED, color);
    SetBackground(SkColorGetA(background) ? views::CreateRoundedRectBackground(background, 7) : nullptr);
  }
  // The width with its words.
  int FullWidth(const std::u16string& words) const {
    return gfx::GetStringWidth(words, label()->font_list()) + 14 + 4 + 12;
  }

 private:
  std::u16string name_;
};
BEGIN_METADATA(PageBarChip)
END_METADATA

// The domain: a button that opens the command bar on this page. Its text is
// laid out as a URL (left to right) and shortened only by the policy.
class PageBarAddressButton : public views::Button {
  METADATA_HEADER(PageBarAddressButton, views::Button)

 public:
  PageBarAddressButton(PageBar* bar, PressedCallback callback) : views::Button(std::move(callback)), bar_(bar) {
    auto label = std::make_unique<views::Label>(std::u16string(), views::style::CONTEXT_LABEL,
                                                views::style::STYLE_PRIMARY,
                                                gfx::DirectionalityMode::DIRECTIONALITY_AS_URL);
    label->SetElideBehavior(gfx::NO_ELIDE);
    label->SetSubpixelRenderingEnabled(false);
    label->SetAutoColorReadabilityEnabled(false);
    label->SetCanProcessEventsWithinSubtree(false);
    label_ = AddChildView(std::move(label));
    // As Chrome's address field: it takes the keyboard even where macOS does not
    // let it reach buttons (keyboard navigation off), so focusing the bar works.
    SetFocusBehavior(FocusBehavior::ALWAYS);
    views::InstallRoundRectHighlightPathGenerator(this, gfx::Insets(), 7);
  }
  void SetText(const std::u16string& text, bool dim) {
    dim_ = dim;
    label_->SetText(text);
    label_->SetEnabledColor(dim_ ? bar_->colors().dim : bar_->colors().text);
  }
  int TextWidth(std::u16string_view text) const {
    return gfx::GetStringWidth(std::u16string(text), label_->font_list());
  }
  void ApplyColors() {
    label_->SetEnabledColor(dim_ ? bar_->colors().dim : bar_->colors().text);
    label_->SetBackgroundColor(bar_->colors().background);
    UpdateBackground();
  }
  void Layout(PassKey) override {
    LayoutSuperclass<views::Button>(this);  // The focus ring.
    label_->SetBoundsRect(GetLocalBounds());
  }
  void StateChanged(ButtonState old_state) override {
    views::Button::StateChanged(old_state);
    UpdateBackground();
  }

 private:
  void UpdateBackground() {
    const bool hover = GetState() == STATE_HOVERED || GetState() == STATE_PRESSED;
    SetBackground(hover ? views::CreateRoundedRectBackground(bar_->colors().hover, 7) : nullptr);
  }
  const raw_ptr<PageBar> bar_;
  raw_ptr<views::Label> label_ = nullptr;
  bool dim_ = false;
};
BEGIN_METADATA(PageBarAddressButton)
END_METADATA

PageBar::PageBar(BrowserView* browser_view, ContentsWebView* page) : browser_view_(browser_view) {
  BrowserWindowInterface* browser = browser_view->browser();
  GetViewAccessibility().SetRole(ax::mojom::Role::kToolbar);
  GetViewAccessibility().SetName(PageBarAccessibleName(1, 1));
  SetVisible(false);
  // A layer of its own: in a split the panes' backdrop is a layer, which would
  // cover anything painted into the layer under it.
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);

  // Children from left to right, for the keyboard and screen readers.
  toggle_ = AddChildView(std::make_unique<PageBarButton>(
      this, base::BindRepeating([](PageBar* bar, const ui::Event&) {
              chrome::ExecuteCommand(bar->browser_view_->browser(), kToggleSidebarCommand);
            }, base::Unretained(this)),
      SidebarToggleIcon(SidebarIsOnRight()), u"Show Sidebar"));
  auto command = [](PageBar* bar, int command, const ui::Event& event) {
    bar->RunCommand(command, event.flags());
  };
  back_ = AddChildView(std::make_unique<PageBarButton>(
      this, base::BindRepeating(command, base::Unretained(this), IDC_BACK), vector_icons::kArrowBackIcon, u"Back",
      std::make_unique<BackForwardMenuModel>(browser, BackForwardMenuModel::ModelType::kBackward),
      browser->GetTabStripModel()));
  forward_ = AddChildView(std::make_unique<PageBarButton>(
      this, base::BindRepeating(command, base::Unretained(this), IDC_FORWARD), vector_icons::kArrowForwardIcon,
      u"Forward", std::make_unique<BackForwardMenuModel>(browser, BackForwardMenuModel::ModelType::kForward),
      browser->GetTabStripModel()));
  for (PageBarButton* button : {back_.get(), forward_.get()})
    button->SetTriggerableEventFlags(ui::EF_LEFT_MOUSE_BUTTON | ui::EF_MIDDLE_MOUSE_BUTTON);
  reload_ = AddChildView(std::make_unique<PageBarButton>(
      this, base::BindRepeating([](PageBar* bar, const ui::Event& event) {
              const bool loading = bar->page() && bar->page()->ShouldShowLoadingUI();
              const int id = loading ? IDC_STOP
                             : event.IsShiftDown() ? IDC_RELOAD_BYPASSING_CACHE
                                                   : IDC_RELOAD;
              bar->RunCommand(id, loading ? 0 : event.flags() & ~ui::EF_SHIFT_DOWN);
            }, base::Unretained(this)),
      vector_icons::kRefreshIcon, u"Reload"));
  reload_->SetTriggerableEventFlags(ui::EF_LEFT_MOUSE_BUTTON | ui::EF_MIDDLE_MOUSE_BUTTON);
  private_ = AddChildView(std::make_unique<PageBarChip>(views::Button::PressedCallback()));
  private_->SetCanProcessEventsWithinSubtree(false);
  private_->SetFocusBehavior(FocusBehavior::NEVER);
  private_->SetName(u"Private window");
  private_->GetViewAccessibility().SetRole(ax::mojom::Role::kStaticText);
  // While a script holds the page (crescent/script_marks.h): pressing it is Stop.
  script_ = AddChildView(std::make_unique<PageBarChip>(
      base::BindRepeating([](PageBar* bar, const ui::Event&) { StopScriptPage(bar->page()); }, base::Unretained(this))));
  script_->SetName(u"A script is using this tab. Stop");
  script_->SetTooltipText(kScriptWords);
  script_->SetVisible(false);
  script_changed_ = AddScriptMarksChanged(base::BindRepeating(&PageBar::ScriptMarksChanged, base::Unretained(this)));

  link_ = AddChildView(std::make_unique<PageBarButton>(
      this, base::BindRepeating([](PageBar* bar, const ui::Event&) { bar->CopyLink(); }, base::Unretained(this)),
      vector_icons::kLinkIcon, u"Copy Link"));
  warning_ = AddChildView(std::make_unique<PageBarChip>(
      base::BindRepeating([](PageBar* bar, const ui::Event&) { bar->ShowPageInformation(); }, base::Unretained(this))));
  address_ = AddChildView(std::make_unique<PageBarAddressButton>(
      this, base::BindRepeating([](PageBar* bar, const ui::Event&) {
              bar->RunCommand(kCommandBarCurrentURLCommand, 0);
            }, base::Unretained(this))));
  quote_button_ = AddChildView(std::make_unique<PageBarButton>(
      this, base::BindRepeating(command, base::Unretained(this), kCopyQuoteCommand), kQuoteIcon, u"Copy Quote"));
  // Named and drawn by UpdateCapture; the page's own icons go before it.
  capture_ = AddChildView(std::make_unique<PageBarButton>(
      this, base::BindRepeating([](PageBar* bar, const ui::Event&) { bar->ShowCapture(); }, base::Unretained(this)),
      vector_icons::kRadioButtonCheckedIcon, u"Recording"));
  capture_->SetAlarm();
  capture_->SetVisible(false);

  // The SuperBoosts for this page (superboost_policy.h): its popover has a switch for each. Shown only on a page a boost is for.
  superboost_ = AddChildView(std::make_unique<PageBarButton>(
      this, base::BindRepeating([](PageBar* bar, const ui::Event&) { bar->ToggleSuperBoostPopover(); }, base::Unretained(this)), kSuperBoostIcon,
      u"SuperBoosts"));
  superboost_->GetViewAccessibility().SetHasPopup(ax::mojom::HasPopup::kDialog);
  superboost_->SetVisible(false);

  // Blocking ads, trackers and cookie banners on this page's site (content_blocking_policy.h): its bubble has the switch.
  shield_ = AddChildView(std::make_unique<PageBarButton>(
      this, base::BindRepeating([](PageBar* bar, const ui::Event&) { bar->ToggleBlockingBubble(); }, base::Unretained(this)), kShieldIcon,
      u"Blocking"));
  shield_->GetViewAccessibility().SetHasPopup(ax::mojom::HasPopup::kDialog);
  shield_->SetVisible(false);

  site_ = AddChildView(std::make_unique<PageBarButton>(
      this, base::BindRepeating([](PageBar* bar, const ui::Event&) { bar->ToggleSitePanel(); }, base::Unretained(this)),
      vector_icons::kTuneIcon, u"Page Controls"));
  split_ = AddChildView(std::make_unique<PageBarButton>(
      this, base::BindRepeating([](PageBar* bar, const ui::Event& event) {
              bar->ShowSplitMenu(ui::GetMenuSourceTypeForEvent(event));
            }, base::Unretained(this)),
      kSplitSceneIcon, u"Split View"));
  split_->GetViewAccessibility().SetHasPopup(ax::mojom::HasPopup::kMenu);
  close_ = AddChildView(std::make_unique<PageBarButton>(
      this, base::BindRepeating([](PageBar* bar, const ui::Event&) { bar->RunCommand(kCloseSplitPaneCommand, 0); },
                                base::Unretained(this)),
      vector_icons::kCloseIcon, SplitPageCloseName(browser->GetProfile()->IsOffTheRecord())));

  // These show their key in a bubble instead of the system tooltip.
  for (PageBarButton* button : ShortcutButtons()) {
    SetShortcutTooltip(button, base::BindRepeating(
                                   [](base::WeakPtr<PageBar> bar, const PageBarButton* button) {
                                     return bar ? bar->Tip(button) : std::optional<ShortcutTip>();
                                   },
                                   weak_.GetWeakPtr(), base::Unretained(button)));
  }

  attached_ = page->AddWebContentsAttachedCallback(
      base::BindRepeating(&PageBar::Attach, base::Unretained(this)));
  detached_ = page->AddWebContentsDetachedCallback(
      base::BindRepeating(&PageBar::Detach, base::Unretained(this)));
  Observe(page->web_contents());
  // The shield follows the two switches (local state) and this Profile's list of sites.
  if (PrefService* local = g_browser_process->local_state()) {
    local_prefs_.Init(local);
    for (const char* name : {kBlockAdsAndTrackersPref, kBlockCookieBannersPref})
      local_prefs_.Add(name, base::BindRepeating(&PageBar::BlockingSettingsChanged, base::Unretained(this)));
  }
  profile_prefs_.Init(browser_view->GetProfile()->GetPrefs());
  profile_prefs_.Add(kBlockingSitesOffPref, base::BindRepeating(&PageBar::BlockingSettingsChanged, base::Unretained(this)));
  // ... and whether the blocker is loaded in this Profile: the shield is a promise, so it comes and goes with the blocker (it loads a moment after the Profile starts).
  blocking_available_ = SubscribeToContentBlockingAvailability(browser_view->GetProfile()->GetOriginalProfile(), g_browser_process->local_state(),
                                                               base::BindRepeating(&PageBar::BlockingSettingsChanged, base::Unretained(this)));
  // The button follows the boosts (null service: a Private or Guest window, which has none).
  if (SuperBoostService* superboost = SuperBoostService::Get(browser_view->GetProfile()))
    superboost_changed_ = superboost->engine()->Subscribe(base::BindRepeating(&PageBar::UpdateSuperBoost, base::Unretained(this)));
}

std::vector<PageBarButton*> PageBar::ShortcutButtons() const {
  return {toggle_.get(), back_.get(),  forward_.get(), reload_.get(), link_.get(),
          quote_button_.get(), split_.get(), close_.get()};
}

std::optional<ShortcutTip> PageBar::Tip(const PageBarButton* button) const {
  ShortcutTip tip{.name = button->GetTooltipText()};
  std::optional<int> command;
  if (button == toggle_) {
    command = kToggleSidebarCommand;
  } else if (button == back_) {
    command = IDC_BACK;
  } else if (button == forward_) {
    command = IDC_FORWARD;
  } else if (button == reload_) {
    command = page() && page()->ShouldShowLoadingUI() ? IDC_STOP : IDC_RELOAD;
  } else if (button == link_) {
    command = kCopyCleanURLCommand;
  } else if (button == quote_button_) {
    command = kCopyQuoteCommand;
  } else if (button == split_) {
    // On a page that is not split the menu only adds a split, as the key does;
    // in a split it offers more than any one key.
    if (split_->GetEnabled() && !IsSplit()) {
      tip.name = u"Add Split View";
      command = kSplitRightCommandBarCommand;
    }
  } else if (button == close_) {
    // The key closes the pane in use, which may not be this one.
    if (role_.active) command = kCloseSplitPaneCommand;
  }
  if (command) tip.shortcut = CurrentShortcut(browser_view_->browser(), *command);
  return tip;
}

PageBar::~PageBar() {
  weak_.InvalidateWeakPtrs();
  menu_runner_.reset();
  CloseCopiedNotice();
  CloseBlockingBubble();
  CloseSuperBoostPopover();
  if (panel_) panel_->RemoveObserver(this);
  panel_.reset();
  panel_delegate_.reset();
}

// The active page's icons (password, translate, zoom and the like) and the
// content-setting icons (blocked pop-ups, camera, notifications), shown only
// while relevant, before the page controls button. No bookmark star: Cmd+D
// pins. Made once the window's actions exist, after the browser view is built.
void PageBar::CreateIcons() {
  if (page_actions_) return;
  BrowserWindowInterface* browser = browser_view_->browser();
  std::vector<actions::ActionItem*> actions = page_actions::GetActivePageActionItems(*browser);
  if (actions.empty()) return;
  std::erase_if(actions, [](actions::ActionItem* item) {
    return item->GetActionId() == kActionBookmarkThisTab || item->GetActionId() == kActionAiMode;
  });
  const page_actions::PageActionViewParams params{.icon_size = kIconSize,
                                                   .icon_insets = gfx::Insets((kChipHeight - kIconSize) / 2),
                                                   .between_icon_spacing = kPageBarGap,
                                                   .icon_label_bubble_delegate = this,
                                                   .should_bridge_containers = false,
                                                   .hide_icon_on_space_constraint = false};
  size_t at = GetIndexOf(capture_).value();
  page_actions_ = AddChildViewAt(std::make_unique<page_actions::PageActionContainerView>(
                                     actions, page_actions::PageActionPropertiesProvider(), params),
                                 at++);
  for (auto& model : ContentSettingImageModel::GenerateContentSettingImageModels()) {
    // The downloads permission is in Page Controls only (page_bar_policy.h).
    if (!PageBarShowsContentSetting(model->image_type())) continue;
    auto view = std::make_unique<ContentSettingImageView>(std::move(model), this, this, browser, gfx::FontList());
    view->SetVisible(false);
    view->SetIconColor(colors_.text);
    content_settings_.push_back(AddChildViewAt(std::move(view), at++));
  }
}

void PageBar::Attach(views::WebView* web_view) {
  CloseSuperBoostPopover();
  CloseSitePanel();
  CloseCopiedNotice();
  quote_ = false;
  Observe(web_view->web_contents());
  Refresh();
}

void PageBar::Detach(views::WebView*) {
  CloseSuperBoostPopover();
  CloseSitePanel();
  CloseCopiedNotice();
  quote_ = false;
  Observe(nullptr);
  BindPageActions();
  WatchCapture();
}

void PageBar::SetRole(const PageBarRole& role) {
  const bool made = page_actions_;
  CreateIcons();
  if (role == role_ && made == !!page_actions_) return;
  role_ = role;
  if (!role_.active) quote_ = false;
  GetViewAccessibility().SetName(PageBarAccessibleName(role_.view, role_.views));
  Refresh();
}

bool PageBar::IsSplit() const {
  auto* tab = page() ? tabs::TabInterface::MaybeGetFromContents(page()) : nullptr;
  return tab && tab->IsSplit();
}

bool PageBar::ClosesPage() const {
  auto* tab = page() ? tabs::TabInterface::MaybeGetFromContents(page()) : nullptr;
  return tab && tab->IsSplit() && SplitPageShowsClose(tab->IsPinned(), /*shown=*/true);
}

const char16_t* PageBar::CloseName() const {
  return SplitPageCloseName(browser_view_->browser()->GetProfile()->IsOffTheRecord());
}

PageWarning PageBar::Warning() const {
  if (!page()) return PageWarning::kNone;
  switch (chrome_security_state::GetSecurityLevel(page())) {
    case security_state::WARNING:
      return PageWarning::kNotSecure;
    case security_state::DANGEROUS: {
      const auto state = chrome_security_state::GetVisibleSecurityState(page());
      const auto status = state->malicious_content_status;
      const bool malicious =
          status != security_state::MALICIOUS_CONTENT_STATUS_NONE &&
          status != security_state::MALICIOUS_CONTENT_STATUS_BILLING &&
          status != security_state::MALICIOUS_CONTENT_STATUS_MANAGED_POLICY_BLOCK &&
          status != security_state::MALICIOUS_CONTENT_STATUS_MANAGED_POLICY_WARN;
      return malicious ? PageWarning::kDangerous : PageWarning::kBroken;
    }
    default:
      return PageWarning::kNone;
  }
}

void PageBar::UpdateAddress() {
  const GURL url = page() ? page()->GetVisibleURL() : GURL();
  const GURL site = PageBarHostURL(url);
  // A new split pane waiting for the command bar (or a bar with no page yet):
  // nobody else could write on it.
  const bool blank = !page() || IsCrescentBlankPane(page());
  shown_address_ = PageBarAddress(url, PageBarHost(site), blank);
  const std::string domain = net::registry_controlled_domains::GetDomainAndRegistry(
      site, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES);
  const int labels = domain.empty() ? 0 : static_cast<int>(std::ranges::count(domain, '.')) + 1;
  keep_ = PageAddressKeep(shown_address_.label, shown_address_.is_host ? labels : 0);
  const PageWarning warning = Warning();
  address_->GetViewAccessibility().SetName(PageAddressAccessibleName(shown_address_.label, warning));
  address_->SetTooltipText(shown_address_.label);
  // The link a person could share: not an empty page's, nor a URL that is itself
  // the content.
  const bool copyable = url.is_valid() && !url.SchemeIs("data") && !url.SchemeIs("javascript") &&
                        !url.IsAboutBlank() && shown_address_.label != kPageAddressPlaceholder && page() &&
                        page()->GetLastCommittedURL() == url;
  link_->SetEnabled(copyable);
  warning_->SetName(std::u16string(PageWarningText(warning)) + u", view page information");
  warning_->SetTooltipText(u"View page information");
}

void PageBar::UpdateNavigationButtons() {
  content::WebContents* contents = page();
  back_->SetEnabled(contents && chrome::CanGoBack(contents));
  forward_->SetEnabled(contents && chrome::CanGoForward(contents));
  reload_->SetEnabled(contents != nullptr);
  const bool loading = contents && contents->ShouldShowLoadingUI();
  reload_->SetIcon(loading ? kNavigateStopChromeRefreshOldIcon : vector_icons::kRefreshIcon);
  const std::u16string name = loading ? u"Stop" : u"Reload";
  if (reload_->GetTooltipText() != name) {
    reload_->SetName(name);
    RefreshShortcutTooltip(reload_);  // Stop has its own key.
  }
}

bool PageBar::UsesBlankBackdrop() const {
  auto* contents = page();
  auto* entry = contents ? contents->GetController().GetLastCommittedEntry() : nullptr;
  const bool marked = entry && HasLastTabBlankMark(*entry);
  auto* tab = marked ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  return BlendBlankPageBar(tab && tab->IsActivated(), marked, IsSpaceFiller(tab));
}

void PageBar::Refresh() {
  if (blank_backdrop_ != UsesBlankBackdrop()) UpdateColors();
  UpdateAddress();
  UpdateNavigationButtons();
  auto* tab = page() ? tabs::TabInterface::MaybeGetFromContents(page()) : nullptr;
  // A pinned page starts no split.
  split_->SetEnabled(tab && (tab->IsSplit() || !tab->IsPinned()));
  split_->SetName(split_->GetEnabled() ? u"Split View" : u"Split View, not for pinned pages");
  toggle_->SetIcon(SidebarToggleIcon(SidebarIsOnRight()));
  BindPageActions();
  UpdateContentSettings();
  WatchCapture();
  UpdateCapture();
  UpdateShield();
  UpdateSuperBoost();
  // The pane's place or split state may have changed which keys apply.
  for (PageBarButton* button : ShortcutButtons()) RefreshShortcutTooltip(button);
  InvalidateLayout();
  SchedulePaint();
}

void PageBar::WatchCapture() {
  tabs::TabInterface* tab = page() ? tabs::TabInterface::MaybeGetFromContents(page()) : nullptr;
  if (tab == capture_tab_.get()) return;
  capture_changed_ = {};
  capture_tab_ = tab ? tab->GetWeakPtr() : nullptr;
  if (auto* alerts = tab ? tabs::TabAlertController::From(tab) : nullptr) {
    capture_changed_ = alerts->AddAlertToShowChangedCallback(base::BindRepeating(
        [](PageBar* bar, std::optional<tabs::TabAlert>) {
          bar->UpdateCapture();
          bar->InvalidateLayout();
        },
        base::Unretained(this)));
  }
}

// The tab's recording or sharing alert; capture outranks the others, so the
// alert to show is one whenever any capture goes on.
std::optional<tabs::TabAlert> PageBar::CaptureAlert() const {
  tabs::TabInterface* tab = capture_tab_.get();
  auto* alerts = tab ? tabs::TabAlertController::From(tab) : nullptr;
  const std::optional<tabs::TabAlert> alert = alerts ? alerts->GetAlertToShow() : std::nullopt;
  return alert && IsPageCaptureAlert(*alert) ? alert : std::nullopt;
}

void PageBar::UpdateCapture() {
  const std::optional<tabs::TabAlert> alert = CaptureAlert();
  if (!alert) return;
  capture_->SetIcon(tabs::GetAlertIcon(*alert));
  capture_->SetName(tabs::TabAlertController::GetTabAlertStateText(*alert));
}

// Whether the camera and microphone icon is among the page's visible icons.
bool PageBar::CameraIconShown() const {
  for (const auto& view : content_settings_) {
    if (view->GetType() == ContentSettingImageModel::ImageType::kMediaStream) return view->GetVisible();
  }
  return false;
}

void PageBar::BindPageActions() {
  page_actions::PageActionController* controller = nullptr;
  if (!page_actions_) return;
  if (role_.active && page()) {
    if (auto* tab = tabs::TabInterface::MaybeGetFromContents(page()))
      controller = page_actions::PageActionController::From(tab);
  }
  page_actions_->SetController(controller);
}

void PageBar::UpdateContentSettings() {
  for (const auto& view : content_settings_) view->Update();
  if (page()) downloads_setting_->Update(page());
  InvalidateLayout();
}

// A page action or a content-setting icon appeared, went or grew its words.
void PageBar::ChildPreferredSizeChanged(views::View* child) {
  if (child == page_actions_ || views::IsViewClass<ContentSettingImageView>(child)) InvalidateLayout();
}
void PageBar::ChildVisibilityChanged(views::View* child) {
  if (views::IsViewClass<ContentSettingImageView>(child)) InvalidateLayout();
}

bool PageBar::ShouldHideContentSettingImage() { return !role_.active; }
content::WebContents* PageBar::GetContentSettingWebContents() { return page(); }
ContentSettingBubbleModelDelegate* PageBar::GetContentSettingBubbleModelDelegate() {
  return BrowserContentSettingBubbleModelDelegate::From(browser_view_->browser());
}
SkColor PageBar::GetIconLabelBubbleSurroundingForegroundColor() const { return colors_.text; }
SkColor PageBar::GetIconLabelBubbleBackgroundColor() const { return colors_.background; }

int PageBar::VisibleIconCount() const {
  if (!role_.active || !page_actions_) return 0;
  int count = 0;
  for (views::View* child : page_actions_->children()) count += child->GetVisible() ? 1 : 0;
  for (const auto& view : content_settings_) count += view->GetVisible() ? 1 : 0;
  return count;
}

int PageBar::VisibleIconsWidth() const {
  if (!role_.active || !page_actions_) return 0;
  int used = 0;
  for (const auto& view : content_settings_)
    if (view->GetVisible()) used += view->GetPreferredSize().width() + kPageBarGap;
  if (page_actions_->GetPreferredSize().width() > 0)
    used += page_actions_->GetPreferredSize().width() + kPageBarGap;
  return used;
}

PageBarRequest PageBar::Request() const {
  PageBarRequest request;
  request.width = width();
  request.leading = role_.buttons_room;
  request.closable = ClosesPage();
  request.toggle = role_.toggle;
  request.private_width = role_.private_label ? private_->FullWidth(PrivateWords(role_)) + kPageBarGap : 0;
  if (IsScriptPage(page())) {
    request.script_width = script_->FullWidth(kScriptWords) + kPageBarGap;
    request.stop_width = script_->FullWidth(kScriptStop) + kPageBarGap;
  }
  request.quote = quote_;
  request.warning = Warning() != PageWarning::kNone;
  request.capture = PageBarNeedsCaptureIcon(CaptureAlert(), CameraIconShown());
  request.shield = ShieldShown();
  request.superboost = !SuperBoostRowsForPage(browser_view_->GetProfile(), page()).empty();
  request.icons = VisibleIconCount();
  request.icons_width = VisibleIconsWidth();
  return request;
}

PageBarPlan PageBar::Plan() {
  PageBarRequest request = Request();
  PageBarPlan plan = PlanPageBar(request);
  // Without room for the page's icons, the camera one is not there to say it.
  if (!request.capture && !plan.icons && CaptureAlert()) {
    request.capture = true;
    plan = PlanPageBar(request);
  }
  // The domain matters more than the buttons beside it: they leave until it
  // fits, and stay if it would not fit even without them.
  for (PageBarPlan trial = plan; plan.address && !AddressFits(request, plan) && GivePageAddressRoom(trial);) {
    if (AddressFits(request, trial)) plan = trial;
  }
  return plan;
}

void PageBar::Layout(PassKey) {
  const int h = height();
  const int icon_count = VisibleIconCount();
  const PageBarPlan plan = Plan();
  const int icon_y = (h - kChipHeight) / 2;
  constexpr int kSlot = kPageBarButton + kPageBarGap;
  auto place = [](views::View* view, bool visible, const gfx::Rect& bounds) {
    view->SetVisible(visible);
    if (visible) view->SetBoundsRect(bounds);
  };

  int x = kPageBarPadding + (role_.buttons_trailing ? 0 : role_.buttons_room);
  place(toggle_, plan.toggle, ButtonBounds(x, h));
  if (plan.toggle) x += kSlot;
  place(back_, plan.back, ButtonBounds(x, h));
  if (plan.back) x += kSlot;
  place(forward_, plan.forward, ButtonBounds(x, h));
  if (plan.forward) x += kSlot;
  place(reload_, plan.reload, ButtonBounds(x, h));
  if (plan.reload) x += kSlot;
  private_->SetVisible(plan.private_label);
  if (plan.private_label) {
    const std::u16string words = PrivateWords(role_);
    private_->SetName(role_.throwaway ? words : std::u16string(u"Private window"));
    private_->Update(role_.throwaway ? vector_icons::kCodeIcon : kIncognitoIcon, words, plan.private_text, colors_.text, colors_.hover);
    const int w = plan.private_text ? private_->FullWidth(words) : kPageBarButton;
    private_->SetBounds(x, icon_y, w, kChipHeight);
    x += w + kPageBarGap;
  }
  script_->SetVisible(plan.script);
  if (plan.script) {
    const bool worded = plan.script_text || plan.script_word;
    const std::u16string words = plan.script_text ? kScriptWords : kScriptStop;
    // Alone, the icon says what pressing it does.
    script_->Update(worded ? vector_icons::kCodeIcon : vector_icons::kStopCircleIcon, words, worded, colors_.text, colors_.hover);
    const int w = worded ? script_->FullWidth(words) : kPageBarButton;
    script_->SetBounds(x, icon_y, w, kChipHeight);
    x += w + kPageBarGap;
  }
  const int leading_end = x;

  // At the end, from the edge inwards.
  const int bar_end = width() - (role_.buttons_trailing ? role_.buttons_room : 0);
  int right = bar_end - kPageBarPadding;
  auto place_end = [&](views::View* view, bool visible) {
    if (visible) right -= kPageBarButton;
    place(view, visible, ButtonBounds(right, h));
    if (visible) right -= kPageBarGap;
  };
  place_end(close_, plan.close);
  place_end(split_, plan.split_button);
  plan_icons_ = plan.icons || icon_count == 0;
  place_end(site_, plan.site);
  place_end(shield_, plan.shield);
  place_end(superboost_, plan.superboost);
  CheckSuperBoostAnchorSoon();
  place_end(capture_, plan.capture);
  // The page's icons, as many as the plan gives room; hidden ones are in the
  // panel. What waits there, in each icon's words.
  std::vector<std::u16string> waiting;
  for (auto it = content_settings_.rbegin(); it != content_settings_.rend(); ++it) {
    ContentSettingImageView* view = it->get();
    if (!view->GetVisible()) continue;
    if (!plan.icons) {
      waiting.push_back(view->content_setting_image_model()->get_tooltip());
      view->SetBounds(0, 0, 0, 0);
      continue;
    }
    const int w = view->GetPreferredSize().width();
    right -= w;
    view->SetBounds(right, icon_y, w, kChipHeight);
    right -= kPageBarGap;
  }
  const gfx::Size actions = page_actions_ ? page_actions_->GetPreferredSize() : gfx::Size();
  const bool show_actions = plan.icons && actions.width() > 0;
  if (page_actions_) page_actions_->SetVisible(show_actions);
  if (show_actions) {
    right -= actions.width();
    page_actions_->SetBounds(right, icon_y, actions.width(), kChipHeight);
    right -= kPageBarGap;
  }
  // The dot: something of this page is in Page Controls, among it a site's
  // permission to download several files. The button's name says what.
  if (role_.active && page() && downloads_setting_->is_visible())
    waiting.push_back(downloads_setting_->get_tooltip());
  site_->SetBadge(!waiting.empty());
  place_end(quote_button_, plan.quote);
  const int right_start = right;

  // The middle: the link icon or the warning, then the domain, centred.
  const PageWarning warning = Warning();
  const gfx::VectorIcon& warning_icon = warning == PageWarning::kDangerous ? vector_icons::kDangerousFilledIcon
                                                                          : vector_icons::kNotSecureWarningChromeRefreshOldIcon;
  const bool alarming = warning == PageWarning::kBroken || warning == PageWarning::kDangerous;
  const SkColor warning_color = alarming ? colors_.danger : colors_.text;
  const int space = std::max(0, right_start - leading_end - 2 * kPageBarGap);
  std::u16string text;
  bool warning_words = plan.warning_text;
  int lead = 0;
  // The words of a warning give way to the domain; its icon never does.
  for (;;) {
    lead = plan.warning                      ? (warning_words ? warning_->FullWidth(PageWarningText(warning))
                                                             : kPageBarButton)
           : plan.link && link_->GetEnabled() ? kPageBarButton - 4
                                              : 0;
    text = plan.address ? FitPageAddress(shown_address_, keep_, space - lead - 2 * kAddressPadding,
                                         [this](std::u16string_view value) { return address_->TextWidth(value); })
                        : std::u16string();
    if (!text.empty() || !warning_words) break;
    warning_words = false;
  }
  const int address_width = text.empty() ? 0 : address_->TextWidth(text) + 2 * kAddressPadding;
  PageAddressSlot slot = PlacePageAddress(width(), leading_end + kPageBarGap, right_start - kPageBarGap,
                                          lead + address_width);
  // A bar too narrow even for what it can't give up (a row no floor fits): the
  // warning goes to the bar's end, up to whatever button is there, so it stays
  // clear of the window buttons.
  if (plan.warning && slot.width < lead) {
    const int end = right_start == bar_end - kPageBarPadding ? bar_end : right_start - kPageBarGap;
    slot = {std::max(0, end - lead), lead};
  }
  warning_->SetVisible(plan.warning);
  if (plan.warning) {
    warning_->Update(warning_icon, PageWarningText(warning), warning_words, warning_color,
                     alarming ? SkColorSetA(colors_.danger, 0x24) : colors_.hover);
    warning_->SetBounds(slot.x, icon_y, lead, kChipHeight);
  }
  place(link_, !plan.warning && plan.link && link_->GetEnabled(),
        gfx::Rect(slot.x, (h - kPageBarButton) / 2, lead, kPageBarButton));
  address_->SetVisible(address_width > 0);
  if (address_width > 0) {
    address_->SetText(text, !shown_address_.is_host && shown_address_.label == kPageAddressPlaceholder);
    address_->SetBounds(slot.x + lead, icon_y, std::min(address_width, std::max(0, slot.width - lead)), kChipHeight);
  }
  // A bar too narrow for the address names it on the page controls button, which
  // then takes the keyboard in its place.
  site_->SetFocusBehavior(address_width > 0 ? FocusBehavior::ACCESSIBLE_ONLY : FocusBehavior::ALWAYS);
  site_->SetName(PageControlsName(
      address_width > 0 ? std::u16string() : PageAddressAccessibleName(shown_address_.label, warning), waiting));
}

// Whether the middle of a bar laid out as `plan` has room for the address (its
// registrable domain at least) beside the link or warning icon.
bool PageBar::AddressFits(const PageBarRequest& request, const PageBarPlan& plan) const {
  const int lead = plan.warning                      ? kPageBarButton
                   : plan.link && link_->GetEnabled() ? kPageBarButton - 4
                                                      : 0;
  const int space = width() - PageBarUsedWidth(request, plan) - 2 * kPageBarGap - lead - 2 * kAddressPadding;
  return !FitPageAddress(shown_address_, keep_, std::max(0, space),
                         [this](std::u16string_view value) { return address_->TextWidth(value); })
              .empty();
}

gfx::Size PageBar::CalculatePreferredSize(const views::SizeBounds&) const {
  return gfx::Size(0, kPageBarHeight);
}
gfx::Size PageBar::GetMinimumSize() const { return gfx::Size(0, kPageBarHeight); }

void PageBar::OnPaint(gfx::Canvas* canvas) {
  views::AccessiblePaneView::OnPaint(canvas);
  if (SkColorGetA(colors_.separator))
    canvas->FillRect(gfx::Rect(0, height() - 1, width(), 1), colors_.separator);
}

// The surface, rounded at the top as the page card is. A view background, so
// the labels in the bar know they paint on something opaque.
void PageBar::UpdateSurface() {
  const float upper_left = GetMirrored() ? upper_right_ : upper_left_;
  const float upper_right = GetMirrored() ? upper_left_ : upper_right_;
  SetBackground(views::CreateRoundedRectBackground(
      colors_.background, gfx::RoundedCornersF(upper_left, upper_right, 0, 0)));
}

void PageBar::SetCorners(float upper_left, float upper_right) {
  if (upper_left == upper_left_ && upper_right == upper_right_) return;
  upper_left_ = upper_left;
  upper_right_ = upper_right;
  UpdateSurface();
}

void PageBar::UpdateColors() {
  const ThemeTokens t = CurrentThemeTokens(browser_view_->GetProfile());
  colors_ = {.background = SkColor(t.page_bar),
             .text = SkColor(t.page_bar_text),
             .dim = SkColor(t.page_bar_dim),
             .hover = SkColor(t.page_bar_hover),
             .danger = SkColor(t.page_bar_danger),
             .accent = SkColor(t.accent),
             .accent_ink = SkColor(t.accent_ink),
             .separator = SkColor(t.page_bar_line)};
  blank_backdrop_ = UsesBlankBackdrop();
  if (blank_backdrop_) {
    auto* tab = tabs::TabInterface::GetFromContents(page());
    const auto space = SpaceForTab(browser_view_->browser(), tab);
    const auto tokens = space.empty() ? t : SpaceThemeTokens(browser_view_->GetProfile(), space);
    const auto look = StartPageLookFor(tokens, tokens.accent);
    const auto ink = BlankPageBarInkFor(tokens, look);
    colors_.background = look.top;
    colors_.text = ink.icon;
    colors_.dim = ink.label;
    colors_.separator = SK_ColorTRANSPARENT;
  }
  UpdateSurface();
  for (PageBarButton* button : {toggle_.get(), back_.get(), forward_.get(), reload_.get(), link_.get(),
                                quote_button_.get(), capture_.get(), superboost_.get(), shield_.get(), site_.get(), split_.get(), close_.get()})
    button->ApplyColors();
  address_->ApplyColors();
  for (const auto& view : content_settings_) view->SetIconColor(colors_.text);
  InvalidateLayout();
  SchedulePaint();
}

void PageBar::OnThemeChanged() {
  views::AccessiblePaneView::OnThemeChanged();
  UpdateColors();
}

void PageBar::AddedToWidget() {
  views::AccessiblePaneView::AddedToWidget();
  UpdateColors();
  Refresh();
}

views::View* PageBar::GetDefaultFocusableChild() {
  for (views::View* view : {static_cast<views::View*>(address_), static_cast<views::View*>(site_)})
    if (view->GetVisible() && view->GetEnabled()) return view;
  return nullptr;
}

views::View* PageBar::site_button() const { return site_; }
views::View* PageBar::shield_button() const { return shield_; }

bool PageBar::ControlShown(PageBarControl control) const {
  switch (control) {
    case PageBarControl::kBack: return back_->GetVisible();
    case PageBarControl::kForward: return forward_->GetVisible();
    case PageBarControl::kReload: return reload_->GetVisible();
    case PageBarControl::kAddress: return address_->GetVisible();
    case PageBarControl::kSplit: return split_->GetVisible();
    case PageBarControl::kClose: return close_->GetVisible();
    case PageBarControl::kIcons: return plan_icons_;
  }
}

std::vector<page_actions::PageActionView*> PageBar::DeclaredPageActions() const {
  std::vector<page_actions::PageActionView*> shown;
  if (!page_actions_) return shown;
  for (views::View* child : page_actions_->children()) {
    auto* view = views::AsViewClass<page_actions::PageActionView>(child);
    if (view && view->GetDeclaredVisible()) shown.push_back(view);
  }
  return shown;
}

views::View* PageBar::PageActionIcon(int action_id) const {
  if (!page_actions_ || !page_actions_->GetVisible()) return nullptr;
  auto* view = page_actions_->GetPageActionView(action_id);
  return view && view->IsDrawn() && view->width() > 0 ? view : nullptr;
}

void PageBar::InvokePageAction(int action_id) {
  auto* actions = BrowserActions::From(browser_view_->browser());
  auto* item = actions ? actions::ActionManager::Get().FindAction(action_id, actions->root_action_item()) : nullptr;
  if (item) item->InvokeAction();
}

bool PageBar::ShowContentSettingBubble(ContentSettingImageModel::ImageType type) {
  if (!page()) return false;
  auto model = ContentSettingImageModel::CreateForContentType(type);
  model->Update(page());
  if (!model->is_visible()) return false;
  auto bubble_model = model->CreateBubbleModel(GetContentSettingBubbleModelDelegate(), page());
  if (!bubble_model) return false;
  // At the page controls button, or in a bar too narrow for it the capture icon.
  views::View* anchor = site_->GetVisible() ? static_cast<views::View*>(site_) : capture_;
  auto* bubble = new ContentSettingBubbleContents(std::move(bubble_model), page(), views::BubbleAnchor(anchor),
                                                  views::BubbleBorder::TOP_RIGHT);
  views::BubbleDialogDelegateView::CreateBubble(bubble)->Show();
  return true;
}

void PageBar::ShowCapture() {
  const std::optional<tabs::TabAlert> alert = CaptureAlert();
  ActivatePage();
  if (alert && IsCameraOrMicrophoneAlert(*alert) &&
      ShowContentSettingBubble(ContentSettingImageModel::ImageType::kMediaStream))
    return;
  ShowPageInformation();
}

// Children are compared as painted (mirrored), as the point is.
bool PageBar::IsDragPoint(const gfx::Point& point) const {
  if (!HitTestPoint(point)) return false;
  for (const views::View* child : children()) {
    if (!child->GetVisible() || child == private_ || child == page_actions_) continue;
    if (child->GetMirroredBounds().Contains(point)) return false;
  }
  // The icon strip: only its icons keep a click.
  if (page_actions_ && page_actions_->GetVisible()) {
    const gfx::Vector2d strip = page_actions_->GetMirroredBounds().OffsetFromOrigin();
    for (const views::View* icon : page_actions_->children()) {
      if (icon->GetVisible() && (icon->GetMirroredBounds() + strip).Contains(point)) return false;
    }
  }
  return true;
}

void PageBar::ActivatePage() {
  if (!page()) return;
  TabStripModel* model = browser_view_->browser()->GetTabStripModel();
  const int index = model->GetIndexOfWebContents(page());
  if (index != TabStripModel::kNoTab && index != model->active_index())
    model->ActivateTabAt(index, TabStripUserGestureDetails(TabStripUserGestureDetails::GestureType::kOther));
}

void PageBar::RunCommand(int command, int event_flags) {
  BrowserWindowInterface* browser = browser_view_->browser();
  ActivatePage();
  if (command == kCloseSplitPaneCommand || command == kCommandBarCurrentURLCommand ||
      command == kCopyQuoteCommand) {
    if (chrome::IsCommandEnabled(browser, command)) chrome::ExecuteCommand(browser, command);
    return;
  }
  chrome::ExecuteCommandWithDisposition(browser, command, ui::DispositionFromEventFlags(event_flags));
}

void PageBar::CopyLink() {
  ActivatePage();
  if (page() && CopyCleanLink(browser_view_->browser(), page())) ShowCopiedNotice();
}

void PageBar::ShowPageInformation() {
  ActivatePage();
  if (page()) ShowPageInfoDialog(page(), base::DoNothing(), bubble_anchor_util::Anchor::kLocationBar);
}

void PageBar::ShowCopiedNotice() {
  CloseCopiedNotice();
  views::View* anchor = link_->GetVisible() ? static_cast<views::View*>(link_) : site_;
  notice_delegate_ = std::make_unique<views::BubbleDialogDelegate>(anchor, views::BubbleBorder::TOP_CENTER);
  notice_delegate_->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  notice_delegate_->SetShowCloseButton(false);
  notice_delegate_->set_margins(gfx::Insets::VH(8, 14));
  notice_delegate_->SetCanActivate(false);
  auto label = std::make_unique<views::Label>(u"Link copied");
  label->SetSubpixelRenderingEnabled(false);
  notice_delegate_->SetContentsView(std::move(label));
  notice_ = views::BubbleDialogDelegate::CreateBubble(notice_delegate_.get());
  notice_->ShowInactive();
  GetViewAccessibility().AnnounceAlert(u"Link copied");
  notice_timer_.Start(FROM_HERE, base::Milliseconds(1500),
                      base::BindOnce(&PageBar::CloseCopiedNotice, base::Unretained(this)));
}

void PageBar::CloseCopiedNotice() {
  notice_timer_.Stop();
  if (notice_ && !notice_->IsClosed()) notice_->CloseNow();
  notice_.reset();
  notice_delegate_.reset();
}

// ---- Blocking ads, trackers and cookie banners ---------------------------------------------------------------------------------------------------------------

bool PageBar::ShieldShown() const {
  return page() && BlockingShieldShownFor(browser_view_->GetProfile(), page()->GetVisibleURL());
}

// The shield's icon and words for the page's site: solid while blocking is on there, slashed while it is off.
void PageBar::UpdateShield() {
  const GURL url = page() ? page()->GetVisibleURL() : GURL();
  const bool shown = ShieldShown();
  const bool off = shown && BlockingIsOffForSite(browser_view_->GetProfile(), url);
  shield_->SetIcon(off ? kShieldSlashedIcon : kShieldIcon);
  const std::string site = BlockingSiteName(url);
  shield_->SetTooltipText(shown ? std::u16string(ShieldTooltip(off)) : u"Blocking");
  // After the tooltip, which would otherwise be taken for the name: a screen reader hears the site too.
  shield_->GetViewAccessibility().SetName(shown ? ShieldAccessibleValue(site, off) : u"Blocking");
  if (!shown) CloseBlockingBubble();
  InvalidateLayout();
}

void PageBar::BlockingSettingsChanged() {
  UpdateShield();
}

// ---- SuperBoost ----------------------------------------------------------------------------------------------------------------------------------------------

// The button's icon and words for the page's boosts; a page no boost is for has no button and no popover.
void PageBar::UpdateSuperBoost() {
  const std::vector<SuperBoostRow> rows = SuperBoostRowsForPage(browser_view_->GetProfile(), page());
  superboost_->SetIcon(SuperBoostAllOff(rows) ? kSuperBoostOffIcon : kSuperBoostIcon);
  superboost_->SetName(SuperBoostButtonName(rows));
  if (rows.empty()) CloseSuperBoostPopover();
  InvalidateLayout();
}

void PageBar::CloseSuperBoostPopover() {
  if (superboost_popover_ && !superboost_popover_->IsClosed()) superboost_popover_->CloseNow();
  superboost_popover_.reset();
  superboost_delegate_.reset();
}

void PageBar::ToggleSuperBoostPopover() {
  if (superboost_popover_ && !superboost_popover_->IsClosed()) {
    CloseSuperBoostPopover();
    return;
  }
  ShowSuperBoostPopover();
}

void PageBar::ShowSuperBoostPopover() {
  CloseSuperBoostPopover();
  ActivatePage();
  if (!page() || SuperBoostRowsForPage(browser_view_->GetProfile(), page()).empty()) return;
  // At its button, or in a bar too narrow for it at the page controls button.
  views::View* anchor = superboost_->GetVisible() ? static_cast<views::View*>(superboost_) : site_;
  superboost_delegate_ = std::make_unique<views::BubbleDialogDelegate>(anchor, views::BubbleBorder::TOP_RIGHT);
  superboost_delegate_->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  superboost_delegate_->SetShowCloseButton(false);
  superboost_delegate_->SetShowTitle(false);
  superboost_delegate_->SetAccessibleTitle(u"SuperBoosts");
  superboost_delegate_->set_margins(gfx::Insets(14));
  superboost_delegate_->SetContentsView(CreateSuperBoostPopoverContents(browser_view_->browser(), page(), colors_.dim));
  superboost_popover_ = views::BubbleDialogDelegate::CreateBubble(superboost_delegate_.get());
  // Dismissed (Escape, a click outside), it goes at once, with what its rows subscribed to.
  superboost_popover_->MakeCloseSynchronous(base::IgnoreArgs<views::Widget::ClosedReason>(base::BindOnce(&PageBar::CloseSuperBoostPopover, weak_.GetWeakPtr())));
  superboost_popover_->Show();
}

// The popover goes with the button it hangs from: a narrow bar leaves the button out, and in full screen the bar is hidden.
void PageBar::CheckSuperBoostAnchor() {
  if (!superboost_popover_) return;
  const views::View* anchor = superboost_delegate_->GetAnchorView();
  if (!anchor || !anchor->IsDrawn()) CloseSuperBoostPopover();
}

// On a later task: both callers are in the middle of changing the views.
void PageBar::CheckSuperBoostAnchorSoon() {
  if (!superboost_popover_) return;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&PageBar::CheckSuperBoostAnchor, weak_.GetWeakPtr()));
}

void PageBar::VisibilityChanged(views::View* starting_from, bool is_visible) {
  views::AccessiblePaneView::VisibilityChanged(starting_from, is_visible);
  CheckSuperBoostAnchorSoon();
}

void PageBar::ScriptMarksChanged() {
  InvalidateLayout();
  SchedulePaint();
}

void PageBar::CloseBlockingBubble() {
  if (blocking_ && !blocking_->IsClosed()) blocking_->CloseNow();
  blocking_.reset();
  blocking_delegate_.reset();
}

// The bubble: "Blocking on example.com", the one switch for the three kinds, and what it is and is not.
void PageBar::ToggleBlockingBubble() {
  if (blocking_ && !blocking_->IsClosed()) {
    CloseBlockingBubble();
    return;
  }
  CloseBlockingBubble();
  ActivatePage();
  if (!ShieldShown()) return;
  const GURL url = page()->GetVisibleURL();
  const std::string site = BlockingSiteName(url);
  Profile* profile = browser_view_->GetProfile();
  blocking_delegate_ = std::make_unique<views::BubbleDialogDelegate>(shield_, views::BubbleBorder::TOP_RIGHT);
  blocking_delegate_->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  blocking_delegate_->SetShowCloseButton(false);
  blocking_delegate_->SetShowTitle(false);
  blocking_delegate_->SetAccessibleTitle(BubbleTitle(site));
  blocking_delegate_->set_margins(gfx::Insets(14));
  auto contents = std::make_unique<views::View>();
  contents->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 10));
  auto title = std::make_unique<views::Label>(BubbleTitle(site), views::style::CONTEXT_DIALOG_TITLE);
  title->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  title->SetSubpixelRenderingEnabled(false);
  title->SetID(2240);
  contents->AddChildView(std::move(title));
  auto row = std::make_unique<views::View>();
  auto* row_layout = row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 12));
  row_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  auto label = std::make_unique<views::Label>(BubbleSwitchLabel());
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  label->SetSubpixelRenderingEnabled(false);
  auto* label_view = row->AddChildView(std::move(label));
  row_layout->SetFlexForView(label_view, 1);
  auto toggle = std::make_unique<views::ToggleButton>();
  toggle->GetViewAccessibility().SetName(BubbleSwitchLabel());
  toggle->SetIsOn(!BlockingIsOffForSite(profile, url));
  toggle->SetID(2241);
  toggle->SetCallback(base::BindRepeating(
      [](base::WeakPtr<PageBar> bar, views::ToggleButton* button) {
        if (!bar || !bar->page()) return;
        // The person's own change, from the shield's switch.
        content::WebContents* page = bar->page();
        const SiteChange change = SetBlockingForSite(bar->browser_view()->GetProfile(), page->GetVisibleURL(), /*off=*/!button->GetIsOn(), BlockingActor::kUser);
        if (change == SiteChange::kFull) {
          button->SetIsOn(!button->GetIsOn());  // the list holds no more sites
          return;
        }
        if (change == SiteChange::kChanged) ReloadWhenBlockingApplied(page);
      },
      weak_.GetWeakPtr(), base::Unretained(toggle.get())));
  row->AddChildView(std::move(toggle));
  contents->AddChildView(std::move(row));
  auto note = std::make_unique<views::Label>(BubbleNote());
  note->SetMultiLine(true);
  note->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  note->SetSubpixelRenderingEnabled(false);
  note->SetEnabledColor(colors_.dim);
  note->SetMaximumWidth(300);
  note->SetID(2242);
  contents->AddChildView(std::move(note));
  contents->SetPreferredSize(gfx::Size(320, contents->GetHeightForWidth(320)));
  blocking_delegate_->SetContentsView(std::move(contents));
  blocking_ = views::BubbleDialogDelegate::CreateBubble(blocking_delegate_.get());
  blocking_->Show();
}

void PageBar::ToggleSitePanel() {
  if (panel_ && !panel_->IsClosed()) {
    CloseSitePanel();
    return;
  }
  panel_.reset();
  panel_delegate_.reset();
  ActivatePage();
  if (!page()) return;
  panel_delegate_ = std::make_unique<views::BubbleDialogDelegate>(site_, views::BubbleBorder::TOP_RIGHT);
  panel_delegate_->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  panel_delegate_->SetShowCloseButton(false);
  panel_delegate_->SetShowTitle(false);
  panel_delegate_->SetAccessibleTitle(u"Page controls");
  panel_delegate_->set_margins(gfx::Insets(12));
  panel_delegate_->SetContentsView(CreateSitePanelContents(this));
  panel_ = views::BubbleDialogDelegate::CreateBubble(panel_delegate_.get());
  panel_->AddObserver(this);
  panel_->Show();
}

void PageBar::CloseSitePanel() {
  if (panel_ && !panel_->IsClosed()) panel_->Close();
}

void PageBar::CloseSitePanelThen(base::OnceClosure then) {
#if BUILDFLAG(IS_WIN)
  if (panel_) {
    after_panel_ = std::move(then);
    CloseSitePanel();
    return;
  }
#else
  CloseSitePanel();
#endif
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(then));
}

void PageBar::OnWidgetDestroying(views::Widget* widget) {
  widget->RemoveObserver(this);
  if (after_panel_) base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(after_panel_));
  // Released on a later task: the widget is still being torn down here.
  base::SingleThreadTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, std::move(panel_));
  base::SingleThreadTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, std::move(panel_delegate_));
}

void PageBar::ShowMenuAtSite(ui::MenuModel* model) {
  menu_runner_ = std::make_unique<views::MenuRunner>(model, views::MenuRunner::HAS_MNEMONICS);
  menu_runner_->RunMenuAt(GetWidget(), nullptr, site_->GetBoundsInScreen(), views::MenuAnchorPosition::kTopRight,
                          ui::mojom::MenuSourceType::kNone);
}

void PageBar::ShowSplitMenu(ui::mojom::MenuSourceType source) {
  ActivatePage();
  auto* tab = page() ? tabs::TabInterface::MaybeGetFromContents(page()) : nullptr;
  if (!tab) return;
  TabStripModel* model = browser_view_->browser()->GetTabStripModel();
  int pages = 1, position = 0;
  bool stacked = false;
  if (const auto split = tab->GetSplit()) {
    auto* data = model->GetSplitData(*split);
    const auto list = data->ListTabs();
    pages = static_cast<int>(list.size());
    position = static_cast<int>(std::ranges::find(list, tab) - list.begin());
    stacked = data->visual_data()->split_layout() == split_tabs::SplitTabLayout::kStacked;
  }
  split_items_ = PageSplitMenu(pages, position, stacked, base::i18n::IsRTL(), tab->IsPinned(), kMaxSplitPanes);
  menu_runner_.reset();
  split_menu_.Clear();
  for (size_t i = 0; i < split_items_.size(); ++i) {
    if (split_items_[i].action == PageSplitAction::kSeparator)
      split_menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    else
      split_menu_.AddItem(static_cast<int>(i), split_items_[i].label);
  }
  menu_runner_ = std::make_unique<views::MenuRunner>(&split_menu_, views::MenuRunner::HAS_MNEMONICS);
  views::View* anchor = split_->GetVisible() ? static_cast<views::View*>(split_) : site_;
  menu_runner_->RunMenuAt(GetWidget(), nullptr, anchor->GetBoundsInScreen(), views::MenuAnchorPosition::kTopRight,
                          source);
}

bool PageBar::IsCommandIdEnabled(int command) const {
  return command >= 0 && command < static_cast<int>(split_items_.size()) && split_items_[command].enabled;
}

void PageBar::ExecuteCommand(int command, int) {
  if (!IsCommandIdEnabled(command)) return;
  const PageSplitAction action = split_items_[command].action;
  // The menu and the pane it hangs from may be rebuilt: act after it closes.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<PageBar> bar, PageSplitAction action, base::WeakPtr<content::WebContents> contents) {
                       if (!bar || !contents) return;
                       auto* tab = tabs::TabInterface::MaybeGetFromContents(contents.get());
                       auto* browser = bar->browser_view_->browser();
                       if (!tab || tab->GetBrowserWindowInterface() != browser) return;
                       TabStripModel* model = browser->GetTabStripModel();
                       switch (action) {
                         case PageSplitAction::kMoveEarlier:
                         case PageSplitAction::kMoveLater:
                           MoveSplitPane(browser, tab, action == PageSplitAction::kMoveLater);
                           break;
                         case PageSplitAction::kAddAfter:
                         case PageSplitAction::kAddBefore:
                           OpenSplitPaneBeside(browser, tab, action == PageSplitAction::kAddBefore);
                           break;
                         case PageSplitAction::kSeparate:
                           SeparateSplitPane(browser, tab);
                           break;
                         case PageSplitAction::kConvert:
                           if (const auto split = tab->GetSplit()) {
                             const bool stacked = model->GetSplitData(*split)->visual_data()->split_layout() ==
                                                  split_tabs::SplitTabLayout::kStacked;
                             model->UpdateSplitLayout(*split, stacked ? split_tabs::SplitTabLayout::kSideBySide
                                                                      : split_tabs::SplitTabLayout::kStacked);
                           }
                           break;
                         case PageSplitAction::kCopyLinks:
                           CopySplitLinks(browser, tab);
                           break;
                         case PageSplitAction::kSeparator:
                           break;
                       }
                     },
                     weak_.GetWeakPtr(), action, page() ? page()->GetWeakPtr() : base::WeakPtr<content::WebContents>()));
}

void PageBar::SetQuote(bool visible) {
  const bool shown = visible && role_.active;
  if (quote_ == shown) return;
  quote_ = shown;
  InvalidateLayout();
}

void PageBar::DidStartNavigation(content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame()) Refresh();
}
void PageBar::DidRedirectNavigation(content::NavigationHandle* navigation) {
  if (navigation->IsInPrimaryMainFrame()) Refresh();
}
void PageBar::DidFinishNavigation(content::NavigationHandle* navigation) {
  if (!navigation->IsInPrimaryMainFrame()) return;
  // A new document leaves the panel and the "Link copied" note behind.
  if (navigation->HasCommitted() && !navigation->IsSameDocument()) {
    CloseSitePanel();
    CloseCopiedNotice();
    CloseBlockingBubble();
    CloseSuperBoostPopover();
  }
  Refresh();
}
void PageBar::DidChangeVisibleSecurityState() { Refresh(); }
void PageBar::NavigationEntryCommitted(const content::LoadCommittedDetails&) { Refresh(); }
void PageBar::NavigationEntriesDeleted() { Refresh(); }
void PageBar::NavigationEntryChanged(const content::EntryChangedDetails&) { Refresh(); }
void PageBar::DidStartLoading() { UpdateNavigationButtons(); }
void PageBar::DidStopLoading() { Refresh(); }
void PageBar::LoadProgressChanged(double) { UpdateNavigationButtons(); }
void PageBar::PrimaryPageChanged(content::Page&) { Refresh(); }
void PageBar::WebContentsDestroyed() {
  CloseSuperBoostPopover();
  CloseSitePanel();
  CloseCopiedNotice();
  Observe(nullptr);
  BindPageActions();
  WatchCapture();
}

BEGIN_METADATA(PageBar)
END_METADATA

std::unique_ptr<views::View> CreatePageBar(BrowserView* browser_view, ContentsWebView* page) {
  return std::make_unique<PageBar>(browser_view, page);
}

void SetPageBarCorners(views::View* bar, float upper_left, float upper_right) {
  if (auto* page_bar = views::AsViewClass<PageBar>(bar)) page_bar->SetCorners(upper_left, upper_right);
}

}  // namespace crescent
