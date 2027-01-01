// Copyright 2026 Crescent Authors. MIT License.
// Arc's Peek (crescent/peek.h, research/crest/peek-design.md).
#include "crescent/peek.h"
#include "crescent/boost_engine.h"
#include "crescent/url_display.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/files/file_path.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "components/input/native_web_keyboard_event.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/ui/browser_web_contents_delegate/browser_web_contents_delegate.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/frame/contents_container_view.h"
#include "chrome/browser/ui/views/frame/contents_web_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "chrome/browser/ui/views/frame/scrim_view.h"
#include "components/favicon/content/content_favicon_driver.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/vector_icons/vector_icons.h"
#include "components/prefs/pref_service.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/crescent_film_hooks.h"
#include "content/public/browser/file_select_listener.h"
#include "content/public/browser/keyboard_event_processing_result.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_delegate.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/common/referrer.h"
#include "crescent/peek_policy.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/site_preview.h"
#include "crescent/tab_switcher.h"
#include "crescent/quick_window.h"
#include "crescent/rules_browser.h"
#include "crescent/script_marks.h"
#include "crescent/settings_features.h"
#include "crescent/workspace_commands.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "third_party/blink/public/mojom/choosers/file_chooser.mojom.h"
#include "third_party/blink/public/mojom/favicon/favicon_url.mojom.h"
#include "third_party/blink/public/mojom/frame/triggering_event_info.mojom-shared.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/window_open_disposition.h"
#include "ui/color/color_id.h"
#include "ui/compositor/layer.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/canvas.h"
#include "ui/display/screen.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/animation_delegate.h"
#include "ui/gfx/animation/slide_animation.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/base/models/image_model.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/button/image_button_factory.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_observer.h"
#include "ui/views/view_tracker.h"
#include "url/gurl.h"

namespace crescent {

namespace {

constexpr int kHeaderHeight = 40;
// A panel beside the card (PeekView::SetPanel): its width and the space between it and the card.
constexpr int kPanelWidth = 200;
constexpr int kPanelGap = 10;
constexpr float kCardRadius = 12.f;

// The card's room in the page: a band of the page stays visible around it
// (how wide is Settings › Tabs › Peek; crescent/peek_policy.h).
gfx::Rect CardBounds(const gfx::Rect& area, PeekSize size) {
  gfx::Rect card = area;
  const PeekMargins margins = PeekCardMargins(size, area.width(), area.height());
  card.Inset(gfx::Insets::VH(margins.vertical, margins.horizontal));
  return card;
}

PrefService* PeekPrefs(tabs::TabInterface* source) {
  auto* browser = source ? source->GetBrowserWindowInterface() : nullptr;
  return browser && browser->GetProfile() ? browser->GetProfile()->GetPrefs() : nullptr;
}

int PeekInt(tabs::TabInterface* source, const char* name, int fallback) {
  PrefService* prefs = PeekPrefs(source);
  const auto* pref = prefs ? prefs->FindPreference(name) : nullptr;
  return pref && pref->GetValue()->is_int() ? pref->GetValue()->GetInt() : fallback;
}

std::string SiteOf(const GURL& url) {
  if (!url.SchemeIsHTTPOrHTTPS() || url.host().empty()) return {};
  return PeekSite(url.host(), net::registry_controlled_domains::GetDomainAndRegistry(
                                  url, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES));
}

bool PrefOn(BrowserWindowInterface* browser, const char* name) {
  PrefService* prefs = browser && browser->GetProfile() ? browser->GetProfile()->GetPrefs() : nullptr;
  const auto* pref = prefs ? prefs->FindPreference(name) : nullptr;
  return pref && pref->GetValue()->is_bool() && pref->GetValue()->GetBool();
}

class PeekController;

// The Peek page's delegate. Its loads stay in the Peek; a script popup (a
// sign-in window, with its opener) goes to the window as a tab's would; keys
// go to the window after the Peek's own Esc.
class PeekDelegate : public content::WebContentsDelegate {
 public:
  PeekDelegate(PeekController* controller, tabs::TabInterface* source) : controller_(controller), source_(source) {}

  content::WebContents* OpenURLFromTab(content::WebContents* source, const content::OpenURLParams& params,
                                       base::OnceCallback<void(content::NavigationHandle&)> callback) override;
  content::WebContents* AddNewContents(content::WebContents* source, std::unique_ptr<content::WebContents> new_contents,
                                       const GURL& target_url, WindowOpenDisposition disposition,
                                       const blink::mojom::WindowFeatures& features, bool user_gesture,
                                       bool* was_blocked) override;
  content::KeyboardEventProcessingResult PreHandleKeyboardEvent(content::WebContents* source,
                                                                const input::NativeWebKeyboardEvent& event) override;
  bool HandleKeyboardEvent(content::WebContents* source, const input::NativeWebKeyboardEvent& event) override;
  void CloseContents(content::WebContents* source) override;
  void NavigationStateChanged(content::WebContents* source, content::InvalidateTypes changed_flags) override;
  void RunFileChooser(content::RenderFrameHost* render_frame_host,
                      scoped_refptr<content::FileSelectListener> listener,
                      const blink::mojom::FileChooserParams& params) override;
  void EnumerateDirectory(content::WebContents* web_contents, scoped_refptr<content::FileSelectListener> listener,
                          const base::FilePath& path) override;
  // A page can't go full screen inside the card (part 1): it's refused, so
  // the page isn't told it went full screen.
  bool CanEnterFullscreenModeForTab(content::RenderFrameHost* requesting_frame) override { return false; }

 private:
  BrowserWebContentsDelegate* WindowDelegate();

  raw_ptr<PeekController> controller_;
  raw_ptr<tabs::TabInterface> source_;
};

// The scrim over the source's page area and the card holding the Peek page.
// It lives in the source pane's ContentsContainerView, above the page and
// below the tab-modal scrim, so focus, IME and ⌘W stay in the browser window.
class PeekView : public views::View,
                 public content::WebContentsObserver,
                 public views::ViewObserver,
                 public gfx::AnimationDelegate {
  METADATA_HEADER(PeekView, views::View)

 public:
  PeekView(PeekController* controller, tabs::TabInterface* source, content::WebContents* contents);
  ~PeekView() override = default;

  void SetPage(content::WebContents* contents);
  content::WebContents* Page() { return web_contents(); }
  base::WeakPtr<PeekView> AsWeakPtr() { return weak_.GetWeakPtr(); }
  // A panel beside the card (OpenPeekWithPanel): the card gives it room at the trailing side.
  void SetPanel(std::unique_ptr<views::View> panel);
  // Follows `page`, the source pane's page view, in bounds.
  void Follow(views::View* page);
  // The keyboard goes to the page. While the card grows its page is hidden
  // (a hidden view can't hold focus), so it waits for the card to arrive.
  void FocusPage() {
    if (Growing()) {
      wants_focus_ = true;
    } else {
      web_view_->RequestFocus();
    }
  }
  // The card grows from where the link was (`screen_point`, where the pointer
  // is). Does nothing when animations are off or the point isn't over the
  // page.
  void StartGrow(const gfx::Point& screen_point);
  bool HasFocusWithin();
  void UpdateHeader();

  // views::View:
  void Layout(PassKey) override;
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  void AddedToWidget() override;
  void OnThemeChanged() override;

  // content::WebContentsObserver:
  void TitleWasSet(content::NavigationEntry* entry) override { UpdateHeader(); }
  void PrimaryPageChanged(content::Page& page) override { UpdateHeader(); }

  // views::ViewObserver:
  void OnViewBoundsChanged(views::View* observed) override { SetBoundsRect(observed->bounds()); }
  void OnViewIsDeleting(views::View* observed) override { page_.Reset(); }

  // gfx::AnimationDelegate:
  void AnimationProgressed(const gfx::Animation* animation) override;
  void AnimationEnded(const gfx::Animation* animation) override;

 private:
  bool Growing() const { return growing_ && grow_.is_animating(); }
  views::ImageButton* AddHeaderButton(const gfx::VectorIcon& icon, const std::u16string& name, int command);
  views::ImageButton* AddRoundButton(const gfx::VectorIcon& icon, const std::u16string& name, int command,
                                     void (PeekController::*action)(tabs::TabInterface*));
  void Navigate(int command);

  raw_ptr<PeekController> controller_;
  raw_ptr<tabs::TabInterface> source_;
  raw_ptr<views::View> card_ = nullptr;
  raw_ptr<views::View> header_ = nullptr;
  raw_ptr<views::Label> host_ = nullptr;
  // The card's own back, forward and reload (the Peek's page has no toolbar of the window's).
  raw_ptr<views::ImageButton> back_ = nullptr;
  raw_ptr<views::ImageButton> forward_ = nullptr;
  raw_ptr<views::ImageButton> reload_ = nullptr;
  // Arc's Close, Expand and Split, outside the card's top trailing corner (peek_policy.h).
  raw_ptr<views::ImageButton> close_ = nullptr;
  raw_ptr<views::ImageButton> expand_ = nullptr;
  raw_ptr<views::ImageButton> split_ = nullptr;
  raw_ptr<views::WebView> web_view_ = nullptr;
  raw_ptr<views::View> panel_ = nullptr;
  base::ScopedObservation<views::View, views::ViewObserver> page_{this};
  // Growing from the link: the chip it starts as, and how far along it is.
  gfx::SlideAnimation grow_{this};
  gfx::Rect grow_origin_;
  bool growing_ = false;
  bool wants_focus_ = false;  // the page is to take the keyboard once it shows
  base::WeakPtrFactory<PeekView> weak_{this};
};

BEGIN_METADATA(PeekView)
END_METADATA

struct PeekEntry {
  std::unique_ptr<PeekDelegate> delegate;
  std::unique_ptr<content::WebContents> contents;
  // The view when it isn't shown; once shown, its pane owns it (`view`).
  std::unique_ptr<PeekView> detached;
  // The view wherever it is; empty once deleted (a pane deletes a shown Peek
  // with the window).
  views::ViewTracker tracker;
  // Where the pointer was when it opened (screen coordinates), until the card
  // first shows and grows from there.
  std::optional<gfx::Point> origin;
  PeekView* view() { return static_cast<PeekView*>(tracker.view()); }
};

// One per browser window (a BrowserView property): at most one Peek per
// source tab, shown while its source is the active tab (or the active tab's
// split partner).
class PeekController : public TabStripModelObserver {
 public:
  explicit PeekController(BrowserWindowInterface* browser) : browser_(browser) {
    browser_->GetTabStripModel()->AddObserver(this);
  }
  ~PeekController() override {
    for (auto& [source, entry] : peeks_) Drop(*entry);
  }

  static PeekController* For(BrowserWindowInterface* browser, bool create);

  BrowserWindowInterface* browser() { return browser_; }

  // `origin`: where the pointer was when the link was activated (screen
  // coordinates), which the card grows from.
  void Open(tabs::TabInterface* source, const content::OpenURLParams& params, std::optional<gfx::Point> origin);
  // Opens `url` over `source` with no link, and gives the view that `factory` makes the room beside the card.
  void OpenWithPanel(tabs::TabInterface* source, const GURL& url, PeekPanelFactory factory);
  void Close(tabs::TabInterface* source);
  // Posted: a Peek's own callbacks (a key, a button, window.close) can't
  // destroy it while it's still running them.
  void CloseSoon(tabs::TabInterface* source) { Post(source, &PeekController::Close); }
  void PromoteSoon(tabs::TabInterface* source) { Post(source, &PeekController::Promote); }
  void SplitSoon(tabs::TabInterface* source) { Post(source, &PeekController::Split); }
  // Takes `contents` (a new window the page opened) as the Peek's page.
  void AdoptSoon(tabs::TabInterface* source, std::unique_ptr<content::WebContents> contents);
  void Promote(tabs::TabInterface* source);
  // Split: the page joins its source in a split view in Today (PeekSplitFor).
  void Split(tabs::TabInterface* source);
  bool CanSplit(tabs::TabInterface* source) const;
  // A page the source opened on its own (a link or button that opens a new tab) becomes a Peek's page, as it is: it loads itself.
  void OpenWithContents(tabs::TabInterface* source, std::unique_ptr<content::WebContents> contents,
                        std::optional<gfx::Point> origin);
  // The source of the Peek shown for the active tab, if any.
  tabs::TabInterface* ShowingSource();
  bool Has(tabs::TabInterface* source) const { return peeks_.contains(source); }
  PeekView* ViewFor(tabs::TabInterface* source) {
    auto it = peeks_.find(source);
    return it == peeks_.end() ? nullptr : it->second->view();
  }

  // TabStripModelObserver:
  void OnTabStripModelChanged(TabStripModel* model, const TabStripModelChange& change,
                              const TabStripSelectionChange& selection) override;
  void OnSplitTabChanged(const SplitTabChange& change) override { Update(); }

 private:
  void Post(tabs::TabInterface* source, void (PeekController::*method)(tabs::TabInterface*));
  void Adopt(base::WeakPtr<tabs::TabInterface> source, std::unique_ptr<content::WebContents> contents);
  void Update();
  void Show(PeekEntry& entry, ContentsContainerView* pane);
  // Takes the view out of its pane, if shown.
  void Detach(PeekEntry& entry);
  void Drop(PeekEntry& entry);
  // Takes `source`'s Peek out of the map and makes its page a tab at `index` (in `group`), active. The tab, or null when there was no Peek.
  tabs::TabInterface* InsertAsTab(tabs::TabInterface* source, int index, std::optional<tab_groups::TabGroupId> group);
  // The entry for a new Peek over `source` (replacing its last): its page `contents`, with the Peek's delegate.
  PeekEntry& NewEntry(tabs::TabInterface* source, std::unique_ptr<content::WebContents> contents,
                      std::optional<gfx::Point> origin);
  bool IsVisibleSource(tabs::TabInterface* source, tabs::TabInterface* active) const;

  raw_ptr<BrowserWindowInterface> browser_;
  std::map<tabs::TabInterface*, std::unique_ptr<PeekEntry>> peeks_;
  base::WeakPtrFactory<PeekController> weak_{this};
};

}  // namespace
}  // namespace crescent

DEFINE_UI_CLASS_PROPERTY_TYPE(crescent::PeekController*)

namespace crescent {
namespace {

DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(PeekController, kPeekControllerKey)

PeekController* PeekController::For(BrowserWindowInterface* browser, bool create) {
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) return nullptr;
  auto* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!view) return nullptr;
  if (!view->GetProperty(kPeekControllerKey) && create)
    view->SetProperty(kPeekControllerKey, std::make_unique<PeekController>(browser));
  return view->GetProperty(kPeekControllerKey);
}

// --- PeekDelegate ----------------------------------------------------------

BrowserWebContentsDelegate* PeekDelegate::WindowDelegate() {
  return BrowserWebContentsDelegate::From(controller_->browser());
}

content::WebContents* PeekDelegate::OpenURLFromTab(content::WebContents* source,
                                                   const content::OpenURLParams& params,
                                                   base::OnceCallback<void(content::NavigationHandle&)> callback) {
  // Every link, ⌘-click and Shift-click included, loads here (no nesting).
  content::NavigationController::LoadURLParams load(params);
  if (params.disposition != WindowOpenDisposition::kCurrentTab) {
    load.frame_tree_node_id = content::FrameTreeNodeId();
    load.should_replace_current_entry = false;
  }
  base::WeakPtr<content::NavigationHandle> handle = source->GetController().LoadURLWithParams(load);
  if (callback && handle) std::move(callback).Run(*handle);
  return source;
}

content::WebContents* PeekDelegate::AddNewContents(content::WebContents* source,
                                                   std::unique_ptr<content::WebContents> new_contents,
                                                   const GURL& target_url, WindowOpenDisposition disposition,
                                                   const blink::mojom::WindowFeatures& features, bool user_gesture,
                                                   bool* was_blocked) {
  // The Peek page has no popup blocker of its own (it isn't a tab yet).
  if (!user_gesture) {
    if (was_blocked) *was_blocked = true;
    return nullptr;
  }
  if (disposition == WindowOpenDisposition::kNewPopup) {
    if (auto* window = WindowDelegate())
      return window->AddNewContents(source, std::move(new_contents), target_url, disposition, features, user_gesture,
                                    was_blocked);
    return nullptr;
  }
  // A new tab or window from the page (target=_blank) becomes the Peek's page.
  content::WebContents* adopted = new_contents.get();
  controller_->AdoptSoon(source_, std::move(new_contents));
  return adopted;
}

content::KeyboardEventProcessingResult PeekDelegate::PreHandleKeyboardEvent(
    content::WebContents* source, const input::NativeWebKeyboardEvent& event) {
  if (auto* window = WindowDelegate()) return window->PreHandleKeyboardEvent(source, event);
  return content::KeyboardEventProcessingResult::NOT_HANDLED;
}

bool PeekDelegate::HandleKeyboardEvent(content::WebContents* source, const input::NativeWebKeyboardEvent& event) {
  // Esc the page didn't take (a page's own dialog closes first).
  if (event.windows_key_code == ui::VKEY_ESCAPE && event.GetType() == blink::WebInputEvent::Type::kRawKeyDown &&
      !(event.GetModifiers() & blink::WebInputEvent::kKeyModifiers)) {
    controller_->CloseSoon(source_);
    return true;
  }
  if (auto* window = WindowDelegate()) return window->HandleKeyboardEvent(source, event);
  return false;
}

void PeekDelegate::CloseContents(content::WebContents* source) {
  controller_->CloseSoon(source_);
}

void PeekDelegate::NavigationStateChanged(content::WebContents* source, content::InvalidateTypes changed_flags) {
  if (auto* view = controller_->ViewFor(source_)) view->UpdateHeader();
}

void PeekDelegate::RunFileChooser(content::RenderFrameHost* render_frame_host,
                                  scoped_refptr<content::FileSelectListener> listener,
                                  const blink::mojom::FileChooserParams& params) {
  if (auto* window = WindowDelegate()) window->RunFileChooser(render_frame_host, std::move(listener), params);
}

void PeekDelegate::EnumerateDirectory(content::WebContents* web_contents,
                                      scoped_refptr<content::FileSelectListener> listener,
                                      const base::FilePath& path) {
  if (auto* window = WindowDelegate()) window->EnumerateDirectory(web_contents, std::move(listener), path);
}

// --- PeekView --------------------------------------------------------------

PeekView::PeekView(PeekController* controller, tabs::TabInterface* source, content::WebContents* contents)
    : controller_(controller), source_(source) {
  SetPaintToLayer();
  layer()->SetFillsBoundsOpaquely(false);
  // The pane's layout manager doesn't place it: it follows the page view.
  SetProperty(views::kViewIgnoredByLayoutKey, true);
  GetViewAccessibility().SetRole(ax::mojom::Role::kDialog);

  card_ = AddChildView(std::make_unique<views::View>());
  header_ = card_->AddChildView(std::make_unique<views::View>());
  // Arc's card: back, forward and reload at the leading side, the site in the middle.
  back_ = AddHeaderButton(vector_icons::kBackArrowOldIcon, u"Back", IDC_BACK);
  forward_ = AddHeaderButton(vector_icons::kForwardArrowOldIcon, u"Forward", IDC_FORWARD);
  reload_ = AddHeaderButton(vector_icons::kReloadChromeRefreshOldIcon, u"Reload", IDC_RELOAD);
  host_ = header_->AddChildView(std::make_unique<views::Label>());
  host_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
  host_->SetElideBehavior(gfx::ELIDE_HEAD);
  // The keys a Peek takes (PeekHandlesCommand), as the person's bindings have them; Split has none.
  close_ = AddRoundButton(vector_icons::kCloseIcon, u"Close", IDC_CLOSE_TAB, &PeekController::CloseSoon);
  expand_ = AddRoundButton(kOpenInFullIcon, u"Expand", IDC_OPEN_FILE, &PeekController::PromoteSoon);
  split_ = AddRoundButton(kSplitSceneIcon, u"Add to Split View", 0, &PeekController::SplitSoon);
  web_view_ = card_->AddChildView(std::make_unique<views::WebView>(contents->GetBrowserContext()));
  SetPage(contents);
}

void PeekView::SetPage(content::WebContents* contents) {
  web_view_->SetWebContents(contents);
  Observe(contents);
  UpdateHeader();
}

views::ImageButton* PeekView::AddHeaderButton(const gfx::VectorIcon& icon, const std::u16string& name, int command) {
  auto* button = header_->AddChildView(views::CreateVectorImageButtonWithNativeTheme(
      base::BindRepeating(&PeekView::Navigate, base::Unretained(this), command), icon, 16));
  button->SetTooltipText(name);
  button->GetViewAccessibility().SetName(name);
  return button;
}

views::ImageButton* PeekView::AddRoundButton(const gfx::VectorIcon& icon, const std::u16string& name, int command,
                                             void (PeekController::*action)(tabs::TabInterface*)) {
  auto* button = AddChildView(std::make_unique<views::ImageButton>(base::BindRepeating(
      [](PeekController* controller, tabs::TabInterface* source, void (PeekController::*action)(tabs::TabInterface*)) {
        (controller->*action)(source);
      },
      controller_.get(), source_.get(), action)));
  // White on a dark disc, as Arc draws them over any page.
  const ui::ImageModel image = ui::ImageModel::FromVectorIcon(icon, SK_ColorWHITE, 16);
  for (auto state : {views::Button::STATE_NORMAL, views::Button::STATE_HOVERED, views::Button::STATE_PRESSED})
    button->SetImageModel(state, image);
  button->SetImageModel(views::Button::STATE_DISABLED,
                        ui::ImageModel::FromVectorIcon(icon, SkColorSetA(SK_ColorWHITE, 0x60), 16));
  button->SetImageHorizontalAlignment(views::ImageButton::ALIGN_CENTER);
  button->SetImageVerticalAlignment(views::ImageButton::ALIGN_MIDDLE);
  button->SetBackground(views::CreateRoundedRectBackground(SkColorSetA(SK_ColorBLACK, 0xD0), kPeekButtonSize / 2.f));
  views::InstallCircleHighlightPathGenerator(button);
  button->SetTooltipText(name);
  button->GetViewAccessibility().SetName(name);
  if (command) SetShortcutTooltip(button, source_->GetBrowserWindowInterface(), name, command);
  return button;
}

void PeekView::Navigate(int command) {
  content::WebContents* contents = web_contents();
  if (!contents) return;
  content::NavigationController& history = contents->GetController();
  if (command == IDC_BACK && history.CanGoBack()) history.GoBack();
  if (command == IDC_FORWARD && history.CanGoForward()) history.GoForward();
  if (command == IDC_RELOAD) history.Reload(content::ReloadType::NORMAL, /*check_for_repost=*/true);
}

void PeekView::Follow(views::View* page) {
  page_.Reset();
  if (!page) return;
  page_.Observe(page);
  SetBoundsRect(page->bounds());
}

bool PeekView::HasFocusWithin() {
  views::FocusManager* focus = GetFocusManager();
  return focus && Contains(focus->GetFocusedView());
}

void PeekView::UpdateHeader() {
  content::WebContents* contents = web_contents();
  if (!contents) return;
  const GURL url = contents->GetVisibleURL();
  host_->SetText(base::UTF8ToUTF16(url.has_host() ? url.host() : DisplaySpec(url)));
  back_->SetEnabled(contents->GetController().CanGoBack());
  forward_->SetEnabled(contents->GetController().CanGoForward());
  split_->SetEnabled(controller_->CanSplit(source_));
  const std::u16string title = contents->GetTitle();
  GetViewAccessibility().SetName(u"Peek: " + (title.empty() ? std::u16string(host_->GetText()) : title));
}

void PeekView::StartGrow(const gfx::Point& screen_point) {
  if (!gfx::Animation::ShouldRenderRichAnimation() || gfx::Animation::PrefersReducedMotion()) return;
  gfx::Point click = screen_point;
  views::View::ConvertPointFromScreen(this, &click);
  // The chip is found where it shows on the screen; a child's bounds are
  // logical (mirrored in a right-to-left window), so it is converted.
  grow_origin_ = GetMirroredRect(PeekGrowOrigin(click, GetLocalBounds()));
  if (grow_origin_.IsEmpty()) return;
  growing_ = true;
  grow_.SetSlideDuration(kPeekGrowDuration);
  grow_.Reset(0);
  grow_.Show();
  InvalidateLayout();
}

void PeekView::AnimationProgressed(const gfx::Animation*) {
  InvalidateLayout();
  SchedulePaint();
}

void PeekView::AnimationEnded(const gfx::Animation*) {
  growing_ = false;
  InvalidateLayout();
  SchedulePaint();
  // The page is visible again: it takes the keyboard it was given, unless the
  // person has moved it somewhere else in the meantime.
  if (wants_focus_) {
    wants_focus_ = false;
    views::FocusManager* focus = GetFocusManager();
    views::View* focused = focus ? focus->GetFocusedView() : nullptr;
    if (!focused || Contains(focused) || (parent() && parent()->Contains(focused))) {
      // Laid out now, so the page can take it.
      DeprecatedLayoutImmediately();
      web_view_->RequestFocus();
    }
  }
}

void PeekView::SetPanel(std::unique_ptr<views::View> panel) {
  if (panel_) RemoveChildViewT(panel_.get());
  panel_ = panel ? AddChildView(std::move(panel)) : nullptr;
  InvalidateLayout();
}

void PeekView::Layout(PassKey) {
  // With a panel, the card gives up the room the panel and the gap need at the trailing side.
  gfx::Rect area = GetLocalBounds();
  if (panel_) area.set_width(std::max(0, area.width() - kPanelWidth - kPanelGap));
  // The card leaves room at its trailing side for the round buttons (peek_policy.h).
  const gfx::Rect full = PeekCardBesideButtons(
      CardBounds(area, PeekSizeFromInt(PeekInt(source_, kPeekSizePref, kDefaultPeekSize))), area);
  // While it grows, only the card's shape shows; its header, page and buttons appear
  // once it has arrived.
  const bool growing = Growing();
  const gfx::Rect card = growing ? PeekGrowRect(grow_origin_, full, grow_.GetCurrentValue()) : full;
  card_->SetBoundsRect(card);
  header_->SetVisible(!growing);
  web_view_->SetVisible(!growing);
  header_->SetBounds(0, 0, card.width(), kHeaderHeight);
  // The header: back, forward and reload at the leading side, the host in the middle.
  int left = 8;
  for (views::View* button : {back_.get(), forward_.get(), reload_.get()}) {
    const gfx::Size size = button->GetPreferredSize();
    button->SetBounds(left, (kHeaderHeight - size.height()) / 2, size.width(), size.height());
    left += size.width() + 2;
  }
  const int inset = std::min(left + 8, card.width() / 2);
  host_->SetBounds(inset, 0, std::max(0, card.width() - 2 * inset), kHeaderHeight);
  int index = 0;
  for (views::View* button : {close_.get(), expand_.get(), split_.get()}) {
    button->SetVisible(!growing);
    button->SetBoundsRect(PeekButtonBounds(full, index++));
  }
  web_view_->SetBounds(0, kHeaderHeight, card.width(), std::max(0, card.height() - kHeaderHeight));
  if (panel_) {
    // At the card's top, as tall as it needs and no taller than the card.
    panel_->SetVisible(!growing);
    const int height = std::min(card.height(), panel_->GetHeightForWidth(kPanelWidth));
    // After the round buttons.
    panel_->SetBounds(PeekButtonBounds(full, 0).right() + kPanelGap, card.y(), kPanelWidth, height);
  }
}

void PeekView::OnPaint(gfx::Canvas* canvas) {
  // How much the page behind darkens is Settings › Tabs › Peek.
  SkAlpha alpha = PeekScrimAlpha(PeekDimFromInt(PeekInt(source_, kPeekDimPref, kDefaultPeekDim)));
  if (Growing()) alpha = PeekGrowScrimAlpha(alpha, grow_.GetCurrentValue());
  if (alpha) canvas->DrawColor(SkColorSetA(SK_ColorBLACK, alpha));
}

bool PeekView::OnMousePressed(const ui::MouseEvent& event) {
  // A click on the scrim, beside the card, closes the Peek.
  if (card_->bounds().Contains(event.location()) || (panel_ && panel_->bounds().Contains(event.location()))) return false;
  for (views::View* button : {close_.get(), expand_.get(), split_.get()})
    if (button->bounds().Contains(event.location())) return false;
  controller_->CloseSoon(source_);
  return true;
}

void PeekView::AddedToWidget() {
  // The page's holder takes its corners only once it is in a window, and the theme comes before that.
  web_view_->holder()->SetNativeViewCornerRadii(gfx::RoundedCornersF(0, 0, kCardRadius, kCardRadius));
}

void PeekView::OnThemeChanged() {
  views::View::OnThemeChanged();
  card_->SetBackground(views::CreateRoundedRectBackground(ui::kColorDialogBackground, kCardRadius));
}

// --- PeekController --------------------------------------------------------

void PeekController::Post(tabs::TabInterface* source, void (PeekController::*method)(tabs::TabInterface*)) {
  if (!source) return;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<PeekController> controller, base::WeakPtr<tabs::TabInterface> tab,
                        void (PeekController::*method)(tabs::TabInterface*)) {
                       if (controller && tab) (controller.get()->*method)(tab.get());
                     },
                     weak_.GetWeakPtr(), source->GetWeakPtr(), method));
}

PeekEntry& PeekController::NewEntry(tabs::TabInterface* source, std::unique_ptr<content::WebContents> contents,
                                    std::optional<gfx::Point> origin) {
  Close(source);  // One Peek per source tab.
  auto entry = std::make_unique<PeekEntry>();
  entry->contents = std::move(contents);
  entry->contents->SetUserData(content::kCrescentPeekPageKey, std::make_unique<base::SupportsUserData::Data>());  // a page to tools, before its view has it
  AttachBoosts(entry->contents.get());  // the card's page gets its site's Boosts (crescent/boost_engine.h)
  entry->delegate = std::make_unique<PeekDelegate>(this, source);
  entry->contents->SetDelegate(entry->delegate.get());
  entry->detached = std::make_unique<PeekView>(this, source, entry->contents.get());
  entry->tracker.SetView(entry->detached.get());
  entry->origin = origin;
  PeekEntry& added = *entry;
  peeks_[source] = std::move(entry);
  return added;
}

void PeekController::Open(tabs::TabInterface* source, const content::OpenURLParams& params,
                          std::optional<gfx::Point> origin) {
  if (!source || source->GetBrowserWindowInterface() != browser_) return;
  PeekEntry& entry =
      NewEntry(source, content::WebContents::Create(content::WebContents::CreateParams(browser_->GetProfile())), origin);
  // The click's request, as a new load in the Peek: the referrer, initiator
  // and gesture carry over; the source's frame and SiteInstance don't.
  content::NavigationController::LoadURLParams load(params);
  load.frame_tree_node_id = content::FrameTreeNodeId();
  load.source_site_instance = nullptr;
  load.transition_type = ui::PAGE_TRANSITION_LINK;
  load.should_replace_current_entry = false;
  load.has_user_gesture = true;
  entry.contents->GetController().LoadURLWithParams(load);
  Update();
}

void PeekController::OpenWithContents(tabs::TabInterface* source, std::unique_ptr<content::WebContents> contents,
                                      std::optional<gfx::Point> origin) {
  if (!source || source->GetBrowserWindowInterface() != browser_ || !contents) return;
  NewEntry(source, std::move(contents), origin);
  Update();
}

void PeekController::OpenWithPanel(tabs::TabInterface* source, const GURL& url, PeekPanelFactory factory) {
  content::OpenURLParams params(url, content::Referrer(), WindowOpenDisposition::kNewForegroundTab, ui::PAGE_TRANSITION_LINK,
                                /*is_renderer_initiated=*/false);
  Open(source, params, std::nullopt);
  PeekView* view = ViewFor(source);
  if (!view || !factory) return;
  PeekPanelHooks hooks;
  hooks.page = base::BindRepeating([](base::WeakPtr<PeekView> view) -> content::WebContents* { return view ? view->Page() : nullptr; }, view->AsWeakPtr());
  hooks.close = base::BindRepeating(
      [](base::WeakPtr<PeekController> controller, base::WeakPtr<tabs::TabInterface> tab) {
        if (controller && tab) controller->CloseSoon(tab.get());
      },
      weak_.GetWeakPtr(), source->GetWeakPtr());
  view->SetPanel(std::move(factory).Run(std::move(hooks)));
}

void PeekController::Close(tabs::TabInterface* source) {
  auto it = peeks_.find(source);
  if (it == peeks_.end()) return;
  std::unique_ptr<PeekEntry> entry = std::move(it->second);
  peeks_.erase(it);
  const bool had_focus = entry->view() && entry->view()->HasFocusWithin();
  Drop(*entry);
  // Give the keyboard back to the source's page.
  auto* view = BrowserView::GetBrowserViewForBrowser(browser_);
  if (had_focus && view && view->multi_contents_view()) {
    if (auto* pane = view->multi_contents_view()->GetContentsContainerViewFor(source->GetContents()))
      pane->contents_view()->RequestFocus();
  }
}

void PeekController::AdoptSoon(tabs::TabInterface* source, std::unique_ptr<content::WebContents> contents) {
  if (!source) return;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&PeekController::Adopt, weak_.GetWeakPtr(), source->GetWeakPtr(), std::move(contents)));
}

void PeekController::Adopt(base::WeakPtr<tabs::TabInterface> source, std::unique_ptr<content::WebContents> contents) {
  auto it = source ? peeks_.find(source.get()) : peeks_.end();
  if (it == peeks_.end() || !contents) return;
  PeekEntry& entry = *it->second;
  if (!entry.view()) return;
  contents->SetDelegate(entry.delegate.get());
  AttachBoosts(contents.get());
  entry.view()->SetPage(contents.get());
  std::swap(entry.contents, contents);
  // The new page was created visible; it runs only while its card shows.
  if (entry.view()->parent())
    entry.contents->WasShown();
  else
    entry.contents->WasHidden();
  // `contents`, the old page, is destroyed here, after the view let it go.
}

tabs::TabInterface* PeekController::InsertAsTab(tabs::TabInterface* source, int index,
                                                std::optional<tab_groups::TabGroupId> group) {
  auto it = peeks_.find(source);
  if (it == peeks_.end()) return nullptr;
  std::unique_ptr<PeekEntry> entry = std::move(it->second);
  peeks_.erase(it);
  TabStripModel* model = browser_->GetTabStripModel();
  Detach(*entry);
  if (entry->view()) entry->view()->SetPage(nullptr);  // The page leaves the card before it becomes a tab.
  std::unique_ptr<content::WebContents> contents = std::move(entry->contents);
  content::WebContents* page = contents.get();
  const std::string space = ActiveSpace(browser_);
  if (!space.empty()) SetTabSpace(contents.get(), space);
  // The tab's own delegate and features take over in the insert; the Peek's
  // delegate stays alive until then.
  const int inserted = model->InsertWebContentsAt(
      index, std::move(contents), AddTabTypes::ADD_ACTIVE | AddTabTypes::ADD_INHERIT_OPENER, group);
  // The Peek's history so far was never in the session (insertion records only
  // the tab): write it, as a restored tab's is, or the next launch drops it.
  if (SessionService* service = SessionServiceFactory::GetForProfile(browser_->GetProfile()))
    service->TabRestored(page, model->IsTabPinned(inserted));
  entry->detached.reset();
  entry->delegate.reset();
  // The tab's favicon driver came with the insert, after the page had sent
  // its icons: give it the page's current ones, as a load would.
  if (auto* driver = favicon::ContentFaviconDriver::FromWebContents(page)) {
    driver->FetchFavicon(page->GetLastCommittedURL(), /*is_same_document=*/false);
    content::WebContentsObserver* observer = driver;
    observer->DidUpdateFaviconURL(page->GetPrimaryMainFrame(), page->GetFaviconURLs(),
                                  blink::mojom::FaviconUpdateReason::kPageLoad);
  }
  return model->GetTabAtIndex(inserted);
}

namespace {
// One past the last pane of `source`'s split, or -1 when it is in none.
int SplitEnd(TabStripModel* model, tabs::TabInterface* source) {
  int split_end = -1;
  if (const auto split = source->GetSplit()) {
    for (auto* pane : model->GetSplitData(*split)->ListTabs())
      split_end = std::max(split_end, model->GetIndexOfTab(pane) + 1);
  }
  return split_end;
}

int SplitPanes(TabStripModel* model, tabs::TabInterface* source) {
  const auto split = source->GetSplit();
  return split ? static_cast<int>(model->GetSplitData(*split)->ListTabs().size()) : 0;
}
}  // namespace

void PeekController::Promote(tabs::TabInterface* source) {
  if (!peeks_.contains(source)) return;
  TabStripModel* model = browser_->GetTabStripModel();
  const int source_index = model->GetIndexOfTab(source);
  if (source_index == TabStripModel::kNoTab) {
    Close(source);
    return;
  }
  // An unpinned place outside any split: beside the source, after a split's
  // last pane, or at the top of Today for a pin. Inside a tab group, the new
  // tab joins the group (an index within a group needs its id).
  const int index = PeekPromoteIndex(source->IsPinned(), source_index, SplitEnd(model, source),
                                     model->IndexOfFirstNonPinnedTab());
  std::optional<tab_groups::TabGroupId> group;
  if (!source->IsPinned()) group = source->GetGroup();
  InsertAsTab(source, index, group);
}

bool PeekController::CanSplit(tabs::TabInterface* source) const {
  TabStripModel* model = browser_->GetTabStripModel();
  if (!source || model->GetIndexOfTab(source) == TabStripModel::kNoTab) return false;
  return PeekSplitFor(source->IsPinned(), SplitPanes(model, source)) != PeekSplitPlace::kNone;
}

void PeekController::Split(tabs::TabInterface* source) {
  if (!peeks_.contains(source)) return;
  TabStripModel* model = browser_->GetTabStripModel();
  const int source_index = model->GetIndexOfTab(source);
  if (source_index == TabStripModel::kNoTab) {
    Close(source);
    return;
  }
  const PeekSplitPlace place = PeekSplitFor(source->IsPinned(), SplitPanes(model, source));
  if (place == PeekSplitPlace::kNone) return;
  // The pages the Peek's page joins, in order.
  std::vector<base::WeakPtr<tabs::TabInterface>> panes;
  std::optional<split_tabs::SplitTabVisualData> visual;
  std::optional<tab_groups::TabGroupId> group;
  int index = 0;
  switch (place) {
    case PeekSplitPlace::kCopyOfPin: {
      // The pin keeps its place and its page; a copy of the page goes to the top of Today (as Duplicate does: its history, loaded again).
      std::unique_ptr<content::WebContents> copy = source->GetContents()->Clone();
      const std::string space = ActiveSpace(browser_);
      if (!space.empty()) SetTabSpace(copy.get(), space);
      const int at = model->IndexOfFirstNonPinnedTab();
      const int copied = model->InsertWebContentsAt(at, std::move(copy), AddTabTypes::ADD_NONE, std::nullopt);
      panes.push_back(model->GetTabAtIndex(copied)->GetWeakPtr());
      index = copied + 1;
      break;
    }
    case PeekSplitPlace::kBesideSource:
      panes.push_back(source->GetWeakPtr());
      index = source_index + 1;
      group = source->GetGroup();
      break;
    case PeekSplitPlace::kIntoSplit: {
      const split_tabs::SplitTabId split = *source->GetSplit();
      for (auto* pane : model->GetSplitData(split)->ListTabs()) panes.push_back(pane->GetWeakPtr());
      visual = *model->GetSplitData(split)->visual_data();
      index = SplitEnd(model, source);
      group = source->GetGroup();
      // Made again with the new page after its last pane, as adding a pane does (command_bar.cc, OpenPaneInSplit).
      model->RemoveSplit(split);
      break;
    }
    case PeekSplitPlace::kNone:
      return;
  }
  tabs::TabInterface* page = InsertAsTab(source, index, group);
  if (!page) return;
  std::vector<int> indices;
  for (const auto& pane : panes)
    if (pane) indices.push_back(model->GetIndexOfTab(pane.get()));
  if (indices.empty()) return;
  indices.push_back(model->GetIndexOfTab(page));
  split_tabs::SplitTabVisualData layout = visual.value_or(split_tabs::SplitTabVisualData(split_tabs::SplitTabLayout::kSideBySide));
  layout.set_split_ratio(0.5);
  model->AddToNewSplit(indices, layout, split_tabs::SplitTabCreatedSource::kTabContextMenu);
  model->ActivateTabAt(model->GetIndexOfTab(page));
}

tabs::TabInterface* PeekController::ShowingSource() {
  tabs::TabInterface* active = browser_->GetTabStripModel()->GetActiveTab();
  if (!active) return nullptr;
  if (auto it = peeks_.find(active); it != peeks_.end() && it->second->view() && it->second->view()->parent())
    return active;
  for (auto& [source, entry] : peeks_)
    if (entry->view() && entry->view()->parent() && IsVisibleSource(source, active)) return source;
  return nullptr;
}

bool PeekController::IsVisibleSource(tabs::TabInterface* source, tabs::TabInterface* active) const {
  if (!active) return false;
  if (source == active) return true;
  return source->IsSplit() && active->IsSplit() && source->GetSplit() == active->GetSplit();
}

void PeekController::Update() {
  auto* view = BrowserView::GetBrowserViewForBrowser(browser_);
  MultiContentsView* panes = view ? view->multi_contents_view() : nullptr;
  tabs::TabInterface* active = browser_->GetTabStripModel()->GetActiveTab();
  for (auto& [source, entry] : peeks_) {
    ContentsContainerView* pane = nullptr;
    if (panes && IsVisibleSource(source, active)) pane = panes->GetContentsContainerViewFor(source->GetContents());
    Show(*entry, pane);
  }
}

void PeekController::Show(PeekEntry& entry, ContentsContainerView* pane) {
  PeekView* view = entry.view();
  if (!view) return;
  if (pane && view->parent() == pane) {
    view->Follow(pane->contents_view());
    return;
  }
  Detach(entry);
  if (!pane || !entry.detached) return;
  // Above the page and its overlays, below the tab-modal scrim.
  const size_t index = pane->GetIndexOf(pane->contents_scrim_view()).value_or(pane->children().size());
  pane->AddChildViewAt(std::move(entry.detached), index);
  view->Follow(pane->contents_view());
  if (entry.origin) {
    view->StartGrow(*entry.origin);
    entry.origin.reset();
  }
  entry.contents->WasShown();
  // The keyboard goes to the Peek when it was in the source's pane.
  views::FocusManager* focus = pane->GetFocusManager();
  views::View* focused = focus ? focus->GetFocusedView() : nullptr;
  if (!focused || pane->Contains(focused)) view->FocusPage();
}

void PeekController::Detach(PeekEntry& entry) {
  PeekView* view = entry.view();
  views::View* parent = view ? view->parent() : nullptr;
  if (!parent) return;
  view->Follow(nullptr);
  entry.detached = parent->RemoveChildViewT(view);
  if (entry.contents) entry.contents->WasHidden();
}

void PeekController::Drop(PeekEntry& entry) {
  Detach(entry);
  // The view lets the page go before the page is destroyed.
  entry.detached.reset();
  entry.contents.reset();
  entry.delegate.reset();
}

void PeekController::OnTabStripModelChanged(TabStripModel* model, const TabStripModelChange& change,
                                            const TabStripSelectionChange& selection) {
  if (change.type() == TabStripModelChange::kRemoved) {
    for (const auto& removed : change.GetRemove()->contents) Close(removed.tab);
  } else if (change.type() == TabStripModelChange::kReplaced) {
    // A discarded pin swaps its WebContents: its Peek goes with the old page.
    Close(change.GetReplace()->tab);
  }
  if (selection.active_tab_changed() || change.type() != TabStripModelChange::kSelectionOnly) Update();
}

// --- The pin throttle --------------------------------------------------------

class PeekNavigationThrottle : public content::NavigationThrottle {
 public:
  using content::NavigationThrottle::NavigationThrottle;

  ThrottleCheckResult WillStartRequest() override {
    content::NavigationHandle* handle = navigation_handle();
    content::WebContents* contents = handle->GetWebContents();
    tabs::TabInterface* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
    BrowserWindowInterface* browser = tab ? tab->GetBrowserWindowInterface() : nullptr;
    if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) return PROCEED;
    const GURL saved = SavedURL(contents);
    PeekNavigationFacts facts{
        .primary_main_frame = handle->IsInPrimaryMainFrame(),
        .renderer_initiated = handle->IsRendererInitiated(),
        .link_click = handle->WasInitiatedByLinkClick(),
        .transient_activation = handle->StartedWithTransientActivation(),
        .form = handle->IsFormSubmission(),
        .post = handle->IsPost(),
        .history = handle->IsHistory(),
        .same_document = handle->IsSameDocument(),
        .reload = handle->GetReloadType() != content::ReloadType::NONE,
        .http = handle->GetURL().SchemeIsHTTPOrHTTPS(),
        .source_is_pin = tab->IsPinned(),
        .pin_site = SiteOf(saved.is_valid() ? saved : contents->GetLastCommittedURL()),
        .current_site = SiteOf(contents->GetLastCommittedURL()),
        .target_site = SiteOf(handle->GetURL()),
        .setting = PeekOnForPage(contents, PrefOn(browser, kPeekLeavingPinsPref))};
    if (DecideLeavingPinPeek(facts) != PeekTrigger::kLeavesPin) return PROCEED;
    // The same request, replayed in the Peek: no frame or SiteInstance of
    // the pin's page, which stays where it is.
    content::OpenURLParams params(handle->GetURL(), content::Referrer(handle->GetReferrer()),
                                  WindowOpenDisposition::kNewForegroundTab, ui::PAGE_TRANSITION_LINK,
                                  /*is_renderer_initiated=*/true);
    params.initiator_origin = handle->GetInitiatorOrigin();
    params.initiator_frame_token = handle->GetInitiatorFrameToken();
    params.initiator_process_id = handle->GetInitiatorProcessId().GetUnsafeValue();
    // The initiator's policy container (sandbox flags and so on) carries over.
    params.initiator_navigation_state = handle->GetInitiatorNavigationState();
    params.user_gesture = true;
    // Where the pointer is as the link is followed, not when the Peek opens a moment later.
    const gfx::Point click = display::Screen::Get()->GetCursorScreenPoint();
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
                       [](base::WeakPtr<tabs::TabInterface> tab, content::OpenURLParams params, gfx::Point click) {
                         if (!tab || !tab->GetBrowserWindowInterface()) return;
                         if (auto* controller = PeekController::For(tab->GetBrowserWindowInterface(), true))
                           controller->Open(tab.get(), params, click);
                       },
                       tab->GetWeakPtr(), std::move(params), click));
    return CANCEL_AND_IGNORE;
  }

  const char* GetNameForLogging() override { return "CrescentPeekNavigationThrottle"; }
};

}  // namespace

bool MaybeOpenPeek(BrowserWindowInterface* browser, content::WebContents* source, const content::OpenURLParams& params) {
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL || !source) return false;
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(source);
  if (!tab || tab->GetBrowserWindowInterface() != browser) return false;
  const PeekClickFacts facts{
      .new_window = params.disposition == WindowOpenDisposition::kNewWindow,
      .user_gesture = params.user_gesture,
      .trusted_event = params.triggering_event_info == blink::mojom::TriggeringEventInfo::kFromTrustedEvent,
      .http = params.url.SchemeIsHTTPOrHTTPS(),
      .script_session = IsScriptContext(browser->GetProfile()),
      .setting = PeekOnForPage(source, PrefOn(browser, kPeekShiftClickPref))};
  if (DecideShiftClickPeek(facts) != PeekTrigger::kShiftClick) return false;
  PeekController* controller = PeekController::For(browser, true);
  if (!controller) return false;
  controller->Open(tab, params, display::Screen::Get()->GetCursorScreenPoint());
  return true;
}

bool MaybePeekNewContents(BrowserWindowInterface* browser, content::WebContents* source,
                          std::unique_ptr<content::WebContents>& new_contents, const GURL& target_url,
                          WindowOpenDisposition disposition, bool user_gesture) {
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL || !source || !new_contents) return false;
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(source);
  if (!tab || tab->GetBrowserWindowInterface() != browser) return false;
  // What a script's own click or key opens, in a tab its session holds, is a tab of that session: a Peek is none, and the script could not reach it. A window
  // with a size of its own, a new window and a tab behind go on as they do for the person.
  if (user_gesture && disposition == WindowOpenDisposition::kNewForegroundTab && TakePageForScript(source, new_contents, target_url)) return true;
  const PeekNewTabFacts facts{
      .foreground_tab = disposition == WindowOpenDisposition::kNewForegroundTab,
      .user_gesture = user_gesture,
      .command_held = IsCommandKeyHeld(),
      .http = target_url.SchemeIsHTTPOrHTTPS(),
      .script_session = IsScriptContext(browser->GetProfile()),
      .setting = PeekOnForPage(source, PrefOn(browser, kPeekNewTabsPref))};
  if (DecideNewTabPeek(facts) != PeekTrigger::kNewTab) return false;
  PeekController* controller = PeekController::For(browser, true);
  if (!controller) return false;
  controller->OpenWithContents(tab, std::move(new_contents), display::Screen::Get()->GetCursorScreenPoint());
  return true;
}

bool OpenPeekWithPanel(BrowserWindowInterface* browser, const GURL& url, PeekPanelFactory panel) {
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL || !url.SchemeIsHTTPOrHTTPS()) return false;
  tabs::TabInterface* tab = browser->GetTabStripModel()->GetActiveTab();
  PeekController* controller = tab ? PeekController::For(browser, true) : nullptr;
  if (!controller) return false;
  controller->OpenWithPanel(tab, url, std::move(panel));
  return true;
}

void MaybeAddPeekThrottle(content::NavigationThrottleRegistry& registry) {
  // A Favorite preview's page is in no tab and has its own throttle.
  if (MaybeAddPreviewThrottle(registry)) return;
  content::NavigationHandle& handle = registry.GetNavigationHandle();
  if (!handle.IsInPrimaryMainFrame()) return;
  tabs::TabInterface* tab = tabs::TabInterface::MaybeGetFromContents(handle.GetWebContents());
  if (!tab || !tab->IsPinned()) return;
  registry.AddThrottle(std::make_unique<PeekNavigationThrottle>(registry));
}

bool PeekReservesCommand(BrowserWindowInterface* browser, int command_id) {
  // The same key paths serve ⌘O in a Quick Window (crescent/quick_window.h).
  if (QuickWindowReservesCommand(browser, command_id)) return true;
  if (command_id != IDC_CLOSE_TAB && command_id != IDC_OPEN_FILE) return false;
  return PeekShows(browser);
}

bool PeekShows(BrowserWindowInterface* browser) {
  PeekController* controller = PeekController::For(browser, false);
  return controller && controller->ShowingSource();
}

bool PeekHandlesCommand(BrowserWindowInterface* browser, int command_id) {
  if (QuickWindowHandlesCommand(browser, command_id)) return true;
  if (!PeekReservesCommand(browser, command_id)) return false;
  PeekController* controller = PeekController::For(browser, false);
  tabs::TabInterface* source = controller->ShowingSource();
  if (command_id == IDC_CLOSE_TAB)
    controller->CloseSoon(source);
  else
    controller->PromoteSoon(source);
  return true;
}

content::WebContents* ShownPeekPage(BrowserWindowInterface* browser) {
  PeekController* controller = browser ? PeekController::For(browser, false) : nullptr;
  tabs::TabInterface* source = controller ? controller->ShowingSource() : nullptr;
  // Only the active tab's own Peek: one over the other pane of a split shows beside the page that has the focus.
  if (!source || source != browser->GetTabStripModel()->GetActiveTab()) return nullptr;
  PeekView* view = controller->ViewFor(source);
  return view ? view->Page() : nullptr;
}

bool TabOwnsPeek(tabs::TabInterface* tab) {
  PeekController* controller = tab ? PeekController::For(tab->GetBrowserWindowInterface(), false) : nullptr;
  return controller && controller->Has(tab);
}

}  // namespace crescent
