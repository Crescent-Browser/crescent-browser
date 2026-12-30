// Copyright 2026 Crescent Authors. MIT License.
// The page controls panel, from the page bar's button, as in the owner's Arc
// reference: Share, Capture, Copy Link and Zoom; all the extensions, each with
// an eye that shows or hides its icon in the bar (page_bar_extensions.h), and
// "+" for more; what the page uses or has blocked and
// the site's settings; and the security chip, which opens Page Info, beside
// "More", Chromium's own menu. Whatever a narrow bar has no room for is here.
#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/i18n/case_conversion.h"
#include "base/location.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ssl/chrome_security_state_util.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_content_setting_bubble_model_delegate.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/chrome_pages.h"
#include "chrome/browser/ui/content_settings/content_setting_image_model.h"
#include "chrome/browser/ui/extensions/extensions_container.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/toolbar/toolbar_action_view_model.h"
#include "chrome/browser/ui/toolbar/toolbar_actions_model.h"
#include "chrome/browser/ui/views/content_setting_bubble_contents.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/page_action/page_action_container_view.h"
#include "chrome/browser/ui/views/page_action/page_action_view.h"
#include "components/security_state/core/security_state.h"
#include "components/vector_icons/vector_icons.h"
#include "components/zoom/page_zoom.h"
#include "components/zoom/zoom_controller.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/page_zoom.h"
#include "crescent/keyboard_parity.h"
#include "crescent/page_bar.h"
#include "crescent/page_bar_view.h"
#include "crescent/sidebar_commands.h"
#include "extensions/common/extension_urls.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/actions/actions.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider.h"
#include "ui/compositor/layer.h"
#include "ui/events/event.h"
#include "ui/gfx/image/image.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/layout/table_layout_view.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "url/gurl.h"

namespace crescent {
namespace {

constexpr int kPanelWidth = 256;
constexpr int kTileRadius = 9;
constexpr int kColumns = 4;

// The macOS share arrow. An original Crescent glyph.
constexpr gfx::PathElement kSharePath[] = {
    gfx::CANVAS_DIMENSIONS, 24, gfx::STROKE, 1.8f,
    gfx::MOVE_TO, 8, 9, gfx::LINE_TO, 6, 9, gfx::LINE_TO, 6, 20, gfx::LINE_TO, 18, 20,
    gfx::LINE_TO, 18, 9, gfx::LINE_TO, 16, 9,
    gfx::MOVE_TO, 12, 14, gfx::LINE_TO, 12, 4,
    gfx::MOVE_TO, 8.5f, 7, gfx::LINE_TO, 12, 3.5f, gfx::LINE_TO, 15.5f, 7};
constexpr gfx::VectorIconRep kShareReps[] = {{kSharePath}};
constexpr gfx::VectorIcon kShareGlyph(kShareReps, 1, "CrescentShare");

// A rounded button with a quiet background, in the panel's colours.
class PanelButton : public views::LabelButton {
  METADATA_HEADER(PanelButton, views::LabelButton)

 public:
  PanelButton(PressedCallback callback, const std::u16string& text, const gfx::VectorIcon* icon,
              bool tile)
      : views::LabelButton(std::move(callback), text), icon_(icon), tile_(tile) {
    SetTextSubpixelRenderingEnabled(false);
    SetFocusBehavior(FocusBehavior::ALWAYS);
    SetBorder(views::CreateEmptyBorder(tile ? gfx::Insets::VH(8, 8) : gfx::Insets::VH(5, 8)));
    SetImageLabelSpacing(8);
    SetHorizontalAlignment(tile ? gfx::ALIGN_CENTER : gfx::ALIGN_LEFT);
    SetMinSize(gfx::Size(tile ? 0 : 0, tile ? 36 : 30));
    views::InstallRoundRectHighlightPathGenerator(this, gfx::Insets(), kTileRadius);
  }
  void OnThemeChanged() override {
    views::LabelButton::OnThemeChanged();
    const auto* colors = GetColorProvider();
    if (icon_)
      SetImageModel(STATE_NORMAL, ui::ImageModel::FromVectorIcon(*icon_, ui::kColorIcon, 16));
    SetEnabledTextColors(colors->GetColor(ui::kColorLabelForeground));
    Update();
  }
  void StateChanged(ButtonState old_state) override {
    views::LabelButton::StateChanged(old_state);
    Update();
  }

 private:
  void Update() {
    if (!GetColorProvider()) return;
    const SkColor ink = GetColorProvider()->GetColor(ui::kColorLabelForeground);
    const bool hover = GetState() == STATE_HOVERED || GetState() == STATE_PRESSED;
    if (!tile_ && !hover) {
      SetBackground(nullptr);
      return;
    }
    SetBackground(views::CreateRoundedRectBackground(SkColorSetA(ink, hover ? 0x2E : 0x17), kTileRadius));
  }
  const raw_ptr<const gfx::VectorIcon> icon_;
  const bool tile_;
};
BEGIN_METADATA(PanelButton)
END_METADATA

// The eye in the corner of an extension's tile: whether its icon is in the bar,
// and the way to change it.
class ToolbarEye : public views::ImageButton {
  METADATA_HEADER(ToolbarEye, views::ImageButton)

 public:
  static constexpr int kSide = 18;
  // `focus_changed`: the keyboard came to it or left it.
  ToolbarEye(PressedCallback pressed, base::RepeatingClosure focus_changed)
      : views::ImageButton(std::move(pressed)), focus_changed_(std::move(focus_changed)) {
    SetImageHorizontalAlignment(ALIGN_CENTER);
    SetImageVerticalAlignment(ALIGN_MIDDLE);
    SetFocusBehavior(FocusBehavior::ALWAYS);
    SetInstallFocusRingOnFocus(true);
    views::InstallCircleHighlightPathGenerator(this);
  }
  void SetOn(bool on, const std::u16string& extension) {
    SetImageModel(STATE_NORMAL, ui::ImageModel::FromVectorIcon(
                                    on ? vector_icons::kVisibilityOldIcon : vector_icons::kVisibilityOffOldIcon, ui::kColorIcon, 12));
    const std::u16string does = on ? u"Hide from Toolbar" : u"Show in Toolbar";
    SetTooltipText(does);
    GetViewAccessibility().SetName(does + u": " + extension);
  }
  void OnThemeChanged() override {
    views::ImageButton::OnThemeChanged();
    UpdateSurface();
  }
  void StateChanged(ButtonState old_state) override {
    views::ImageButton::StateChanged(old_state);
    UpdateSurface();
  }
  void OnFocus() override {
    views::ImageButton::OnFocus();
    focus_changed_.Run();
  }
  void OnBlur() override {
    views::ImageButton::OnBlur();
    focus_changed_.Run();
  }

 private:
  void UpdateSurface() {
    if (!GetColorProvider()) return;
    const bool hover = GetState() == STATE_HOVERED || GetState() == STATE_PRESSED;
    SetBackground(hover ? views::CreateRoundedRectBackground(
                              SkColorSetA(GetColorProvider()->GetColor(ui::kColorLabelForeground), 0x2E), kSide / 2)
                        : nullptr);
  }
  const base::RepeatingClosure focus_changed_;
};
BEGIN_METADATA(ToolbarEye)
END_METADATA

// An extension's tile: its icon with its badge; a right click opens its menu.
// Its eye is there under the pointer and for the keyboard, and always, crossed
// out, on one that is hidden from the bar.
class ExtensionTile : public PanelButton, public views::ContextMenuController {
  METADATA_HEADER(ExtensionTile, PanelButton)

 public:
  ExtensionTile(PressedCallback callback, base::WeakPtr<BrowserWindowInterface> browser, std::string id,
                base::WeakPtr<content::WebContents> page)
      : PanelButton(std::move(callback), std::u16string(), nullptr, /*tile=*/true),
        browser_(std::move(browser)),
        id_(std::move(id)),
        page_(std::move(page)) {
    set_context_menu_controller(this);
    if (auto* action = Action())
      icon_changed_ = action->RegisterIconUpdateObserver(
          base::BindRepeating(&ExtensionTile::UpdateIcon, base::Unretained(this)));
    UpdateIcon();
    // Which extensions show is not a private window's to change, nor the person's where an organization has decided.
    auto* model = Model();
    if (model && Action() && !browser_->GetProfile()->IsOffTheRecord() && !model->IsActionForcePinned(id_)) {
      SetNotifyEnterExitOnChild(true);
      eye_ = AddChildView(std::make_unique<ToolbarEye>(base::BindRepeating(&ExtensionTile::Toggle, base::Unretained(this)),
                                                       base::BindRepeating(&ExtensionTile::FocusChanged, weak_.GetWeakPtr())));
      eye_->SetProperty(views::kViewIgnoredByLayoutKey, true);
      UpdateEye();
    }
  }
  void Layout(PassKey) override {
    LayoutSuperclass<PanelButton>(this);
    if (eye_) eye_->SetBounds(width() - ToolbarEye::kSide, 0, ToolbarEye::kSide, ToolbarEye::kSide);
  }
  void OnMouseEntered(const ui::MouseEvent& event) override {
    PanelButton::OnMouseEntered(event);
    UpdateEye();
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    PanelButton::OnMouseExited(event);
    UpdateEye();
  }
  void OnFocus() override {
    PanelButton::OnFocus();
    FocusChanged();
  }
  void OnBlur() override {
    PanelButton::OnBlur();
    FocusChanged();
  }
  void ShowContextMenuForViewImpl(views::View*, const gfx::Point& point,
                                  ui::mojom::MenuSourceType source) override {
    auto* action = Action();
    auto* model = action ? action->GetContextMenu(extensions::ExtensionContextMenuModel::ContextMenuSource::kToolbarAction)
                         : nullptr;
    if (!model) return;
    runner_ = std::make_unique<views::MenuRunner>(model, views::MenuRunner::CONTEXT_MENU);
    runner_->RunMenuAt(GetWidget(), nullptr, gfx::Rect(point, gfx::Size()), views::MenuAnchorPosition::kTopLeft,
                       source);
    // The menu may have shown or hidden it.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&ExtensionTile::UpdateEye, weak_.GetWeakPtr()));
  }

 private:
  ToolbarActionsModel* Model() { return browser_ ? ToolbarActionsModel::Get(browser_->GetProfile()) : nullptr; }
  void Toggle() {
    auto* model = Model();
    if (!model || !model->HasAction(id_) || model->IsActionForcePinned(id_)) return;
    model->SetActionVisibility(id_, !model->IsActionPinned(id_));
    UpdateEye();
  }
  // The keyboard is on the tile or its eye, or left them: read once it has moved.
  void FocusChanged() {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&ExtensionTile::UpdateEye, weak_.GetWeakPtr()));
  }
  void UpdateEye() {
    auto* model = Model();
    auto* action = Action();
    if (!eye_ || !model || !action) return;
    const bool on = model->IsActionPinned(id_);
    eye_->SetOn(on, action->GetActionName());
    eye_->SetVisible(!on || IsMouseHovered() || HasFocus() || eye_->HasFocus());
  }
  ToolbarActionViewModel* Action() {
    if (!browser_) return nullptr;
    auto* container = ExtensionsContainer::From(*browser_);
    return container ? container->GetActionForId(id_) : nullptr;
  }
  void UpdateIcon() {
    auto* action = Action();
    if (!action) return;
    content::WebContents* contents = page_.get();
    SetImageModel(STATE_NORMAL, action->GetIcon(contents, gfx::Size(20, 20)));
    const std::u16string name = action->GetActionName();
    const std::u16string tooltip = action->GetTooltip(contents);
    SetTooltipText(tooltip.empty() ? name : tooltip);
    GetViewAccessibility().SetName(name);
    // An action that can't act here reads dimmed; its menu still opens.
    if (contents && !action->IsEnabled(contents)) {
      SetPaintToLayer();
      layer()->SetFillsBoundsOpaquely(false);
      layer()->SetOpacity(0.45f);
    }
  }
  base::WeakPtr<BrowserWindowInterface> browser_;
  const std::string id_;
  base::WeakPtr<content::WebContents> page_;
  base::CallbackListSubscription icon_changed_;
  std::unique_ptr<views::MenuRunner> runner_;
  raw_ptr<ToolbarEye> eye_ = nullptr;
  base::WeakPtrFactory<ExtensionTile> weak_{this};
};
BEGIN_METADATA(ExtensionTile)
END_METADATA

class SitePanel : public views::BoxLayoutView {
  METADATA_HEADER(SitePanel, views::BoxLayoutView)

 public:
  explicit SitePanel(PageBar* bar) : bar_(bar->GetWeakPtr()) {
    SetOrientation(views::BoxLayout::Orientation::kVertical);
    SetBetweenChildSpacing(6);
    SetCrossAxisAlignment(views::BoxLayout::CrossAxisAlignment::kStretch);
    SetPreferredSize(std::nullopt);
    BuildActions(bar);
    BuildNarrow(bar);
    BuildExtensions(bar);
    BuildSettings(bar);
    BuildFooter(bar);
  }
  gfx::Size CalculatePreferredSize(const views::SizeBounds& bounds) const override {
    gfx::Size size = views::BoxLayoutView::CalculatePreferredSize(views::SizeBounds(kPanelWidth, {}));
    size.set_width(kPanelWidth);
    return size;
  }

 private:
  // Closes the panel, then runs `action` on this pane's page once its popup
  // has gone, so what it opens anchors to the bar.
  template <typename Action>
  views::Button::PressedCallback Then(Action action) {
    return base::BindRepeating(
        [](base::WeakPtr<PageBar> bar, Action action) {
          if (!bar || !bar->page()) return;
#if BUILDFLAG(IS_WIN)
          // The document the button was pressed for: the panel's window takes its time to go here (CloseSitePanelThen), and the pane may show another by then.
          content::WebContents* const page = bar->page();
          bar->CloseSitePanelThen(base::BindOnce(
              [](base::WeakPtr<PageBar> bar, base::WeakPtr<content::WebContents> page, blink::DocumentToken document, Action action) {
                const auto same = [&] { return bar && page && bar->page() == page.get() && page->GetPrimaryMainFrame()->GetDocumentToken() == document; };
                if (!same()) return;
                bar->ActivatePage();
                if (same()) action(bar.get());
              },
              bar, page->GetWeakPtr(), page->GetPrimaryMainFrame()->GetDocumentToken(), action));
#else
          bar->CloseSitePanelThen(base::BindOnce(
              [](base::WeakPtr<PageBar> bar, Action action) {
                if (!bar || !bar->page()) return;
                bar->ActivatePage();
                action(bar.get());
              },
              bar, action));
#endif
        },
        bar_, action);
  }
  views::View* Row(int spacing = 6) {
    auto* row = AddChildView(std::make_unique<views::BoxLayoutView>());
    row->SetOrientation(views::BoxLayout::Orientation::kHorizontal);
    row->SetBetweenChildSpacing(spacing);
    return row;
  }
  void Header(const std::u16string& text) {
    auto* label = AddChildView(std::make_unique<views::Label>(text, views::style::CONTEXT_LABEL,
                                                              views::style::STYLE_SECONDARY));
    label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    label->SetSubpixelRenderingEnabled(false);
    label->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(6, 2, 0, 0)));
    label->GetViewAccessibility().SetRole(ax::mojom::Role::kHeading);
  }
  PanelButton* Tile(views::View* row, const std::u16string& name, const gfx::VectorIcon& icon,
                    views::Button::PressedCallback callback) {
    auto* tile = row->AddChildView(std::make_unique<PanelButton>(std::move(callback), std::u16string(), &icon, true));
    tile->SetTooltipText(name);
    tile->GetViewAccessibility().SetName(name);
    static_cast<views::BoxLayoutView*>(row)->SetFlexForView(tile, 1);
    return tile;
  }
  // The tile's bubble: its name and key (crescent/shortcut_tooltip.h).
  void Key(views::View* tile, const std::u16string& name, int command) {
    if (bar_) SetShortcutTooltip(tile, bar_->browser_view()->browser(), name, command);
  }
  PanelButton* Entry(const std::u16string& name, const gfx::VectorIcon& icon,
                     views::Button::PressedCallback callback) {
    return AddChildView(std::make_unique<PanelButton>(std::move(callback), name, &icon, false));
  }

  void BuildActions(PageBar* bar) {
    content::WebContents* page = bar->page();
    const GURL url = CopyableAddress(page);  // the link Copy URL copies, also while the page loads
    const bool web = url.SchemeIsHTTPOrHTTPS();
    auto* row = Row();
    auto* share = Tile(row, u"Share", kShareGlyph, Then([](PageBar* b) { SharePage(b->browser_view(), b->site_button()); }));
    share->SetEnabled(web);
    auto* capture = Tile(row, u"Capture Area", vector_icons::kPhotoIcon, Then([](PageBar* b) {
                           chrome::ExecuteCommand(b->browser_view()->browser(), IDC_SHARING_HUB_SCREENSHOT);
                         }));
    capture->SetEnabled(chrome::IsCommandEnabled(bar->browser_view()->browser(), IDC_SHARING_HUB_SCREENSHOT));
    Key(capture, u"Capture Area", IDC_SHARING_HUB_SCREENSHOT);
    auto* link = Tile(row, u"Copy Link", vector_icons::kLinkIcon, Then([](PageBar* b) { b->CopyLink(); }));
    link->SetEnabled(!url.is_empty());
    Key(link, u"Copy Link", kCopyCleanURLCommand);
    Tile(row, u"Zoom", kZoomInIcon, base::BindRepeating(&SitePanel::ToggleZoom, base::Unretained(this)));

    zoom_row_ = Row();
    zoom_row_->SetVisible(false);
    auto step = [this](content::PageZoom zoom) {
      return base::BindRepeating(&SitePanel::ZoomPage, base::Unretained(this), zoom);
    };
    Key(Tile(zoom_row_, u"Zoom Out", kZoomOutIcon, step(content::PAGE_ZOOM_OUT)), u"Zoom Out", IDC_ZOOM_MINUS);
    zoom_value_ = zoom_row_->AddChildView(std::make_unique<PanelButton>(step(content::PAGE_ZOOM_RESET),
                                                                        std::u16string(), nullptr, true));
    static_cast<views::BoxLayoutView*>(zoom_row_.get())->SetFlexForView(zoom_value_, 2);
    Key(zoom_value_, u"Reset Zoom", IDC_ZOOM_NORMAL);
    Key(Tile(zoom_row_, u"Zoom In", kZoomInIcon, step(content::PAGE_ZOOM_IN)), u"Zoom In", IDC_ZOOM_PLUS);
    UpdateZoom();
  }
  void ToggleZoom() {
    zoom_row_->SetVisible(!zoom_row_->GetVisible());
    UpdateZoom();
    SizeToContents();
  }
  void ZoomPage(content::PageZoom zoom) {
    if (bar_ && bar_->page()) zoom::PageZoom::Zoom(bar_->page(), zoom);
    UpdateZoom();
  }
  void UpdateZoom() {
    if (!bar_ || !bar_->page() || !zoom_value_) return;
    auto* controller = zoom::ZoomController::FromWebContents(bar_->page());
    const std::u16string percent = base::NumberToString16(controller ? controller->GetZoomPercent() : 100) + u"%";
    zoom_value_->SetText(percent);
    zoom_value_->SetTooltipText(u"Reset Zoom");
    zoom_value_->GetViewAccessibility().SetName(u"Zoom " + percent + u", reset");
  }

  // What the bar has no room for.
  void BuildNarrow(PageBar* bar) {
    std::vector<views::View*> before(children().begin(), children().end());
    bool any = false;
    auto nav = [&](const std::u16string& name, const gfx::VectorIcon& icon, int command) {
      if (!any) Header(u"Page");
      any = true;
      auto* entry = Entry(name, icon, Then([command](PageBar* b) { b->RunCommand(command, 0); }));
      entry->SetEnabled(chrome::IsCommandEnabled(bar->browser_view()->browser(), command));
    };
    if (!bar->ControlShown(PageBarControl::kBack)) nav(u"Back", vector_icons::kArrowBackIcon, IDC_BACK);
    if (!bar->ControlShown(PageBarControl::kForward)) nav(u"Forward", vector_icons::kArrowForwardIcon, IDC_FORWARD);
    if (!bar->ControlShown(PageBarControl::kReload)) nav(u"Reload", vector_icons::kRefreshIcon, IDC_RELOAD);
    if (!bar->ControlShown(PageBarControl::kAddress)) {
      if (!any) Header(u"Page");
      any = true;
      Entry(bar->address_label(), vector_icons::kSearchIcon,
            Then([](PageBar* b) { b->RunCommand(kCommandBarCurrentURLCommand, 0); }));
    }
    if (!bar->ControlShown(PageBarControl::kSplit)) {
      if (!any) Header(u"Page");
      any = true;
      Entry(u"Split View…", kSplitSceneIcon,
            Then([](PageBar* b) { b->ShowSplitMenu(ui::mojom::MenuSourceType::kMouse); }));
    }
    if (!bar->ControlShown(PageBarControl::kClose) && bar->ClosesPage()) {
      if (!any) Header(u"Page");
      any = true;
      Entry(bar->CloseName(), vector_icons::kCloseIcon,
            Then([](PageBar* b) { b->RunCommand(kCloseSplitPaneCommand, 0); }));
    }
    // The active page's icons (password, translate and the like) the bar left out.
    if (bar->role().active && !bar->ControlShown(PageBarControl::kIcons)) {
      for (page_actions::PageActionView* view : bar->DeclaredPageActions()) {
        if (!any) Header(u"Page");
        any = true;
        std::u16string name = view->GetTooltipText();
        if (name.empty()) name = view->GetAccessibleName();
        const actions::ActionId id = view->GetActionId();
        Entry(name, vector_icons::kInfoIcon, Then([id](PageBar* b) { b->InvokePageAction(id); }));
      }
    }
  }

  void BuildExtensions(PageBar* bar) {
    BrowserWindowInterface* browser = bar->browser_view()->browser();
    auto* container = ExtensionsContainer::From(*browser);
    auto* model = browser->GetProfile()->IsGuestSession() ? nullptr : ToolbarActionsModel::Get(browser->GetProfile());
    if (!container || !model) return;
    std::vector<std::pair<std::u16string, std::string>> actions;
    for (const auto& id : model->action_ids()) {
      if (auto* action = container->GetActionForId(id))
        actions.emplace_back(base::i18n::ToLower(action->GetActionName()), id);
    }
    std::ranges::sort(actions);
    Header(u"Extensions");
    const base::WeakPtr<content::WebContents> page = bar->page() ? bar->page()->GetWeakPtr()
                                                                 : base::WeakPtr<content::WebContents>();
    views::View* row = nullptr;
    int column = 0;
    auto place = [&](std::unique_ptr<views::Button> tile) {
      if (column % kColumns == 0) row = Row();
      auto* added = row->AddChildView(std::move(tile));
      added->SetPreferredSize(gfx::Size((kPanelWidth - 6 * (kColumns - 1)) / kColumns, 36));
      ++column;
    };
    for (const auto& [name, id] : actions) {
      place(std::make_unique<ExtensionTile>(Then([id](PageBar* b) {
              auto* host = ExtensionsContainer::From(*b->browser_view()->browser());
              if (auto* action = host ? host->GetActionForId(id) : nullptr)
                action->ExecuteUserAction(ToolbarActionViewModel::InvocationSource::kMenuEntry);
            }),
            browser->GetWeakPtr(), id, page));
    }
    auto add = std::make_unique<PanelButton>(Then([](PageBar* b) {
                                               NavigateParams params(b->browser_view()->browser(),
                                                                     extension_urls::GetWebstoreLaunchURL(),
                                                                     ui::PAGE_TRANSITION_LINK);
                                               params.disposition = WindowOpenDisposition::kNewForegroundTab;
                                               Navigate(&params);
                                             }),
                                             std::u16string(), &kAddIcon, true);
    add->SetTooltipText(u"Add Extensions");
    add->GetViewAccessibility().SetName(u"Add Extensions");
    place(std::move(add));
  }

  // What the page uses or has blocked, and the site's settings.
  void BuildSettings(PageBar* bar) {
    content::WebContents* page = bar->page();
    if (!page) return;
    Header(u"Settings");
    for (auto& model : ContentSettingImageModel::GenerateContentSettingImageModels()) {
      model->Update(page);
      if (!model->is_visible() || !model->icon()) continue;
      const auto type = model->image_type();
      std::u16string words = model->get_tooltip();
      if (words.empty()) continue;
      Entry(words, *model->icon(), Then([type](PageBar* b) { b->ShowContentSettingBubble(type); }));
    }
    const GURL url = page->GetLastCommittedURL();
    if (url.SchemeIsHTTPOrHTTPS()) {
      Entry(u"Site Settings", vector_icons::kSettingsIcon, Then([](PageBar* b) {
              chrome::ShowSiteSettings(b->browser_view()->browser(), b->page()->GetLastCommittedURL());
            }));
    }
  }

  void BuildFooter(PageBar* bar) {
    auto* row = static_cast<views::BoxLayoutView*>(Row());
    row->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(6, 0, 0, 0)));
    content::WebContents* page = bar->page();
    const auto level = page ? chrome_security_state::GetSecurityLevel(page) : security_state::NONE;
    std::u16string words = u"Page Info";
    const gfx::VectorIcon* icon = &vector_icons::kInfoIcon;
    if (level == security_state::SECURE) {
      words = u"Secure";
      icon = &vector_icons::kLockIcon;
    } else if (level == security_state::WARNING || level == security_state::DANGEROUS) {
      words = PageWarningText(bar->Warning());
      icon = &vector_icons::kNotSecureWarningChromeRefreshOldIcon;
    }
    auto* secure = row->AddChildView(std::make_unique<PanelButton>(
        Then([](PageBar* b) { b->ShowPageInformation(); }), words, icon, true));
    secure->GetViewAccessibility().SetName(words + u", view page information");
    auto* space = row->AddChildView(std::make_unique<views::View>());
    row->SetFlexForView(space, 1);
    auto* more = row->AddChildView(std::make_unique<PanelButton>(
        base::BindRepeating(&SitePanel::ShowBrowserMenu, base::Unretained(this)), std::u16string(),
        &kMoreVertIcon, true));
    more->SetTooltipText(u"More");
    more->GetViewAccessibility().SetName(u"More");
  }

  // "More": Chromium's menu, ready for the arrow keys when a key opened it.
  void ShowBrowserMenu(const ui::Event& event) {
    const bool keyboard = event.IsKeyEvent();
    Then([keyboard](PageBar* b) { ShowAppMenuAt(b->browser_view(), b->site_button(), keyboard); }).Run(event);
  }

  void SizeToContents() {
    PreferredSizeChanged();
    if (GetWidget()) {
      if (auto* delegate = GetWidget()->widget_delegate()->AsBubbleDialogDelegate()) delegate->SizeToContents();
    }
  }

  base::WeakPtr<PageBar> bar_;
  raw_ptr<views::View> zoom_row_ = nullptr;
  raw_ptr<PanelButton> zoom_value_ = nullptr;
};
BEGIN_METADATA(SitePanel)
END_METADATA

}  // namespace

std::unique_ptr<views::View> CreateSitePanelContents(PageBar* bar) {
  return std::make_unique<SitePanel>(bar);
}

}  // namespace crescent
