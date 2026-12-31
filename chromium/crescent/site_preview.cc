// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/site_preview.h"

#include <algorithm>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_multi_source_observation.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/navigation_throttle.h"
#include "content/public/browser/navigation_throttle_registry.h"
#include "content/public/browser/reload_type.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_delegate.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "content/public/common/referrer.h"
#include "services/network/public/mojom/web_sandbox_flags.mojom-shared.h"
#include "crescent/sidebar_card.h"
#include "crescent/hover_intent_policy.h"
#include "crescent/memory_relief.h"
#include "crescent/now_playing.h"
#include "crescent/sidebar_hover_cards.h"
#include "crescent/site_preview_policy.h"
#include "third_party/blink/public/common/page/page_zoom.h"
#include "third_party/blink/public/mojom/window_features/window_features.mojom-forward.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/page_transition_types.h"
#include "ui/display/screen.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/bubble/bubble_border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/view.h"
#include "ui/views/view_tracker.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"

namespace crescent {
namespace {

constexpr base::TimeDelta kPollInterval = base::Milliseconds(50);

// A page the person clicked to in the preview, as the page asked for it.
struct PreviewClick {
  GURL url;
  content::Referrer referrer;
  std::optional<url::Origin> initiator;
};

class PreviewDelegate;

// Marks a preview's page, or (`opened`) a window it has just opened, for the
// throttle below.
class PreviewMark : public content::WebContentsUserData<PreviewMark> {
 public:
  const base::WeakPtr<PreviewDelegate> delegate;
  const bool opened;
  bool spent = false;  // An opened window's one load has been seen.

 private:
  friend class content::WebContentsUserData<PreviewMark>;
  PreviewMark(content::WebContents* contents, base::WeakPtr<PreviewDelegate> delegate, bool opened)
      : content::WebContentsUserData<PreviewMark>(*contents), delegate(std::move(delegate)), opened(opened) {}
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(PreviewMark);

// Whether the preview's page is going somewhere because the person clicked (a
// link in a frame included, which says so only as transient activation). What
// the page does by itself, going back or reloading, and a form stay in the
// preview, where Chrome's own warnings for an insecure form still apply.
bool IsClick(content::NavigationHandle* navigation) {
  return navigation->IsInPrimaryMainFrame() && navigation->IsRendererInitiated() &&
         (navigation->HasUserGesture() || navigation->StartedWithTransientActivation()) && !navigation->IsPost() &&
         !navigation->IsFormSubmission() && !navigation->IsHistory() &&
         navigation->GetReloadType() == content::ReloadType::NONE && navigation->GetURL().SchemeIsHTTPOrHTTPS();
}

// A click that goes to a page (an email, an event) opens it in the Favorite's
// own tab, which comes to the front, as in Arc. A link opened apart (⌘-click)
// opens as a new tab of that window. Either way the preview closes.
class PreviewDelegate : public content::WebContentsDelegate {
 public:
  using Drop = base::RepeatingCallback<void(PreviewDelegate*)>;
  void set_target(base::WeakPtr<BrowserWindowInterface> window, base::WeakPtr<tabs::TabInterface> favorite,
                  base::RepeatingClosure close, Drop drop) {
    window_ = std::move(window);
    favorite_ = std::move(favorite);
    close_ = std::move(close);
    drop_ = std::move(drop);
  }
  base::WeakPtr<PreviewDelegate> AsWeakPtr() { return weak_.GetWeakPtr(); }

  // The page is drawn at `factor` of its size so a desktop layout fits the card. It is this WebContents' own zoom level, asked for by
  // content for every page, loading ones included (unlike HostZoomMap's temporary level, which a pending main-frame navigation ignores, so
  // each new page would lay out first at the site's saved zoom and then again). The site's saved zoom is not written, and the saved zoom of
  // the person's own tabs of the same site does not apply here.
  void set_zoom_factor(double factor) { zoom_level_ = blink::ZoomFactorToZoomLevel(factor); }
  std::optional<double> GetOverrideZoomLevel(content::WebContents*) override { return zoom_level_; }

  // Posted: the preview that reports the click is unloaded by opening it.
  void Clicked(PreviewClick click) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&PreviewDelegate::OpenInFavorite, weak_.GetWeakPtr(), std::move(click)));
  }
  // The held window has said what it was for. Posted: it is in that load.
  void ForgetOpened(content::WebContents* contents) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
                       [](base::WeakPtr<PreviewDelegate> self, base::WeakPtr<content::WebContents> opened) {
                         if (self && opened && self->opened_.get() == opened.get()) self->opened_.reset();
                       },
                       weak_.GetWeakPtr(), contents->GetWeakPtr()));
  }

  content::WebContents* OpenURLFromTab(content::WebContents* source, const content::OpenURLParams& params,
                                       base::OnceCallback<void(content::NavigationHandle&)>) override {
    if (params.disposition == WindowOpenDisposition::kCurrentTab) {
      source->GetController().LoadURLWithParams(content::NavigationController::LoadURLParams(params));
      return source;
    }
    if (!window_) return nullptr;
    NavigateParams navigate(window_.get(), params.url, ui::PAGE_TRANSITION_LINK);
    // The request as the preview made it: who asked (so the site can tell it from an address the person typed),
    // its referrer and a form's data. The preview itself is in no window, so the new tab has no source tab.
    navigate.FillNavigateParamsFromOpenURLParams(params);
    navigate.source_contents = nullptr;
    navigate.frame_tree_node_id = content::FrameTreeNodeId();
    if (params.disposition != WindowOpenDisposition::kOffTheRecord)
      navigate.disposition = WindowOpenDisposition::kNewForegroundTab;
    Navigate(&navigate);
    if (close_) close_.Run();
    return nullptr;
  }

  // A link to "a new tab" is a click on a page too. Its window is held, unseen,
  // only until the load that follows at once says which frame asked, with what
  // referrer and whether it is a form; nothing is loaded into it. A window
  // opened empty, and pop-up windows, stay unopened.
  content::WebContents* AddNewContents(content::WebContents*, std::unique_ptr<content::WebContents> new_contents,
                                       const GURL& target_url, WindowOpenDisposition disposition,
                                       const blink::mojom::WindowFeatures&, bool user_gesture, bool*) override {
    if (new_contents && user_gesture && disposition == WindowOpenDisposition::kNewForegroundTab &&
        target_url.SchemeIsHTTPOrHTTPS()) {
      PreviewMark::CreateForWebContents(new_contents.get(), weak_.GetWeakPtr(), /*opened=*/true);
      opened_ = std::move(new_contents);
      opened_wait_.Start(FROM_HERE, base::Seconds(3),
                         base::BindOnce([](PreviewDelegate* self) { self->opened_.reset(); }, base::Unretained(this)));
    }
    return nullptr;
  }

 private:
  void OpenInFavorite(PreviewClick click) {
    BrowserWindowInterface* window = favorite_ ? favorite_->GetBrowserWindowInterface() : nullptr;
    if (!window) return;
    TabStripModel* model = window->GetTabStripModel();
    const int index = model->GetIndexOfTab(favorite_.get());
    if (index == TabStripModel::kNoTab) return;
    model->ActivateTabAt(index, TabStripUserGestureDetails(TabStripUserGestureDetails::GestureType::kMouse));
    // Loaded by the browser, so Back returns to what the tab showed, but still
    // as asked by the frame that held the link (cookies, Sec-Fetch-Site).
    content::NavigationController::LoadURLParams load(click.url);
    load.transition_type = ui::PAGE_TRANSITION_LINK;
    load.referrer = click.referrer;
    load.initiator_origin = click.initiator;
    favorite_->GetContents()->GetController().LoadURLWithParams(load);
    const Drop drop = drop_;  // Running it destroys this preview.
    if (drop) drop.Run(this);
  }

  base::WeakPtr<BrowserWindowInterface> window_;
  base::WeakPtr<tabs::TabInterface> favorite_;
  base::RepeatingClosure close_;
  Drop drop_;
  std::optional<double> zoom_level_;
  std::unique_ptr<content::WebContents> opened_;
  base::OneShotTimer opened_wait_;
  base::WeakPtrFactory<PreviewDelegate> weak_{this};
};

// Stops a click's load before it is sent, so it is requested once, by the
// Favorite's tab.
class PreviewThrottle : public content::NavigationThrottle {
 public:
  using content::NavigationThrottle::NavigationThrottle;

  ThrottleCheckResult WillStartRequest() override {
    content::NavigationHandle* handle = navigation_handle();
    PreviewMark* mark = PreviewMark::FromWebContents(handle->GetWebContents());
    if (!mark || !mark->delegate) return PROCEED;
    if (mark->opened) {
      // Only a held window's first load counts, and the window goes with it.
      if (std::exchange(mark->spent, true)) return CANCEL_AND_IGNORE;
      mark->delegate->ForgetOpened(handle->GetWebContents());
      // A form stays unopened (its data can't go with the address), and so does
      // a window that keeps a frame's sandbox: an existing tab can't take it on.
      if (handle->IsPost() || handle->IsFormSubmission() || !handle->GetURL().SchemeIsHTTPOrHTTPS() ||
          handle->SandboxFlagsInherited() != network::mojom::WebSandboxFlags::kNone) {
        return CANCEL_AND_IGNORE;
      }
    } else if (!IsClick(handle)) {
      return PROCEED;
    }
    mark->delegate->Clicked({handle->GetURL(), content::Referrer(handle->GetReferrer()), handle->GetInitiatorOrigin()});
    return CANCEL_AND_IGNORE;
  }

  const char* GetNameForLogging() override { return "CrescentPreviewNavigationThrottle"; }
};

// The app moving to a new address within the page, on a click. No request is
// sent, so no throttle sees it. A replaced address stays in the preview.
class PreviewMoves : public content::WebContentsObserver {
 public:
  PreviewMoves(content::WebContents* contents, PreviewDelegate* delegate)
      : content::WebContentsObserver(contents), delegate_(delegate) {}
  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (!navigation->IsSameDocument() || !navigation->HasCommitted() || navigation->DidReplaceEntry() ||
        !IsClick(navigation)) {
      return;
    }
    delegate_->Clicked({navigation->GetURL(), content::Referrer(navigation->GetReferrer()),
                        navigation->GetInitiatorOrigin()});
  }

 private:
  const raw_ptr<PreviewDelegate> delegate_;
};

// Where a preview's first load ended up, after the app's own redirects.
class FirstLanding : public content::WebContentsObserver {
 public:
  explicit FirstLanding(content::WebContents* contents) : content::WebContentsObserver(contents) {}
  const GURL& url() const { return url_; }
  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (url_.is_empty() && navigation->IsInPrimaryMainFrame() && navigation->HasCommitted()) url_ = navigation->GetURL();
  }

 private:
  GURL url_;
};

// A preview stays loaded for a short while after it closes (kHiddenPreviewLifetime from when it closed, each on its own
// clock; site_preview_policy.h), so hovering again shows it at once (as in Arc). Dropped before their Profile goes away.
struct WarmPreview {
  raw_ptr<Profile> profile;
  GURL url;
  std::unique_ptr<PreviewDelegate> delegate;
  std::unique_ptr<content::WebContents> contents;
  base::TimeTicks hidden_since;  // When it last closed; null while it is on screen or not yet shown.
  std::unique_ptr<FirstLanding> landing;
  std::unique_ptr<PreviewMoves> moves;
};

// Arc's round "+" over the preview's corner.
class CreateButton : public views::LabelButton {
  METADATA_HEADER(CreateButton, views::LabelButton)
 public:
  CreateButton(PressedCallback callback, const std::u16string& name)
      : views::LabelButton(std::move(callback), u"+") {
    label()->SetFontList(label()->font_list().DeriveWithSizeDelta(10));
    SetHorizontalAlignment(gfx::ALIGN_CENTER);
    SetTextSubpixelRenderingEnabled(false);
    SetEnabledTextColors(SK_ColorWHITE);
    SetBackground(views::CreateRoundedRectBackground(SkColorSetARGB(235, 40, 40, 44), 20));
    GetViewAccessibility().SetName(name);
    SetTooltipText(name);
  }
};
BEGIN_METADATA(CreateButton)
END_METADATA

class PreviewView : public views::View {
  METADATA_HEADER(PreviewView, views::View)
 public:
  PreviewView(content::WebContents* contents, const SitePreview& site, base::RepeatingClosure create) {
    size_ = gfx::Size(site.width, site.height);
    web_ = AddChildView(std::make_unique<views::WebView>(contents->GetBrowserContext()));
    web_->SetWebContents(contents);
    GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    GetViewAccessibility().SetName(u"Preview: " + site.name);
    if (site.create.is_valid()) {
      create_ = AddChildView(std::make_unique<CreateButton>(std::move(create), site.create_label));
    }
  }
  gfx::Size CalculatePreferredSize(const views::SizeBounds&) const override { return size_; }
  void Layout(PassKey) override {
    web_->SetBoundsRect(GetLocalBounds());
    if (create_) create_->SetBounds(width() - 56, height() - 56, 40, 40);
  }

 private:
  gfx::Size size_;
  raw_ptr<views::WebView> web_ = nullptr;
  raw_ptr<views::LabelButton> create_ = nullptr;
};
BEGIN_METADATA(PreviewView)
END_METADATA

class PreviewController : public ProfileObserver {
 public:
  static PreviewController& Get() {
    static base::NoDestructor<PreviewController> controller;
    return *controller;
  }

  void Hover(views::View* tile, const tabs::TabInterface* tab, bool entered, bool synthesized) {
    if (!entered) {
      if (ignored_.view() == tile) ignored_.SetView(nullptr);
      if (!widget_) show_timer_.Stop();
      return;
    }
    // Rows that slid under a still pointer are not a hover; the first real
    // movement over the tile starts one (Moved()).
    if (synthesized) {
      ignored_.SetView(tile);
      return;
    }
    if (!tab || !tile->GetWidget()) return;
    const auto site = SitePreviewFor(const_cast<tabs::TabInterface*>(tab)->GetContents()->GetVisibleURL());
    // A page that plays shows its media, whatever its site has (now_playing.h).
    if (!site && !TabShowsMediaCard(tab)) return;
    if (widget_ && anchor_.view() == tile) return;  // Already showing it.
    pending_anchor_.SetView(tile);
    pending_window_ = const_cast<tabs::TabInterface*>(tab)->GetBrowserWindowInterface()
                          ? const_cast<tabs::TabInterface*>(tab)->GetBrowserWindowInterface()->GetWeakPtr()
                          : nullptr;
    pending_tab_ = const_cast<tabs::TabInterface*>(tab)->GetWeakPtr();
    pending_site_ = site;
    show_timer_.Start(FROM_HERE, HoverShowDelay(widget_ != nullptr, last_closed_, base::TimeTicks::Now()),
                      base::BindOnce(&PreviewController::Show, base::Unretained(this)));
  }

  void Moved(views::View* tile, const tabs::TabInterface* tab, bool synthesized) {
    if (synthesized || ignored_.view() != tile) return;
    ignored_.SetView(nullptr);
    Hover(tile, tab, /*entered=*/true, /*synthesized=*/false);
  }

  // Memory is short: every preview that is not on screen goes (the one on screen stays).
  void DropHidden() { Trim(PreviewTrim::kAllHidden, nullptr); }

  void OnProfileWillBeDestroyed(Profile* profile) override {
    if (widget_ && shown_profile_ == profile) Close();
    warm_.remove_if([&](const WarmPreview& warm) { return warm.profile == profile; });
    observations_.RemoveObservation(profile);
  }

 private:
  friend class base::NoDestructor<PreviewController>;
  PreviewController() {
    // Under memory pressure the hidden previews go; the one on screen stays.
    RegisterMemoryRelief(ReliefKind::kSitePreviews, base::BindRepeating([] {
                           ReleaseHiddenSitePreviews();
                           return true;
                         }));
  }

  void Show() {
    views::View* tile = pending_anchor_.view();
    if (!tile || !tile->GetWidget() || !tile->IsMouseHovered() || !pending_window_ || !pending_tab_ ||
        SidebarHoverCards().dragging()) {
      return;
    }
    // (asked now, not when the pointer came: the page may have begun to play, or stopped, meanwhile)
    if (TabShowsMediaCard(pending_tab_.get())) {
      ShowMedia(tile);
      return;
    }
    if (!pending_site_) return;
    Close();
    Profile* profile = pending_window_->GetProfile();
    content::WebContents* contents = Warm(profile, *pending_site_);  // Promotes it, then trims the others.
    warm_.front().delegate->set_target(
        pending_window_, pending_tab_, base::BindRepeating(&PreviewController::Close, weak_.GetWeakPtr()),
        base::BindRepeating(&PreviewController::Drop, weak_.GetWeakPtr()));
    shown_delegate_ = warm_.front().delegate.get();
    warm_.front().hidden_since = base::TimeTicks();
    SitePreview fitted = *pending_site_;
    const gfx::Rect tile_bounds = tile->GetBoundsInScreen();
    const gfx::Rect work_area = display::Screen::Get()->GetDisplayMatching(tile_bounds).work_area();
    fitted.height = PreviewHeightFor(fitted.height, tile_bounds.y() - work_area.y(), work_area.bottom() - tile_bounds.bottom());
    auto view = std::make_unique<PreviewView>(
        contents, fitted,
        base::BindRepeating(&PreviewController::Create, weak_.GetWeakPtr(), pending_window_,
                            pending_site_->create));
    bubble_ = std::make_unique<views::BubbleDialogDelegate>(tile, views::BubbleBorder::TOP_LEFT);
    bubble_->SetButtons(0);
    bubble_->set_margins(gfx::Insets());
    bubble_->set_close_on_deactivate(false);
    bubble_->SetContentsView(std::move(view));
    Open(tile, profile);
    // Another page's own expiry keeps running; only this page's has ended.
    ScheduleExpiry();
  }

  // The media card of a Favorite that plays, where its preview would be.
  void ShowMedia(views::View* tile) {
    Close();
    auto view = CreateMediaCardBeside(pending_tab_.get(), base::BindRepeating(&PreviewController::Close, weak_.GetWeakPtr()));
    if (!view) return;
    bubble_ = std::make_unique<views::BubbleDialogDelegate>(tile, views::BubbleBorder::TOP_LEFT);
    SetUpSidebarCardBubble(bubble_.get(), SidebarCardLookFor(tile, kFavoritesPlace));
    bubble_->SetContentsView(std::move(view));
    Open(tile, pending_window_->GetProfile());
  }

  void Open(views::View* tile, Profile* profile) {
    widget_ = views::BubbleDialogDelegate::CreateBubble(bubble_.get());
    ShowSidebarCard(widget_.get());
    anchor_.SetView(tile);
    shown_profile_ = profile;
    if (!observations_.IsObservingSource(profile)) observations_.AddObservation(profile);
    leave_ = HoverLeaveTracker(FavoriteHoverTiming());
    poll_.Start(FROM_HERE, kPollInterval, base::BindRepeating(&PreviewController::Poll, base::Unretained(this)));
  }

  // The preview stays while the pointer is over the tile or the preview (web
  // content does not report pointer exits to the tile, so poll).
  void Poll() {
    views::View* tile = anchor_.view();
    if (!widget_ || !tile || !tile->GetWidget() || SidebarHoverCards().dragging()) {
      Close();
      return;
    }
    const gfx::Point point = display::Screen::Get()->GetCursorScreenPoint();
    gfx::Rect tile_bounds = tile->GetBoundsInScreen();
    tile_bounds.Inset(-6);
    const gfx::Rect card = widget_->GetWindowBoundsInScreen();
    if (tile_bounds.Contains(point) || card.Contains(point)) {
      leave_.Inside(gfx::PointF(point));
      return;
    }
    // Heading for the preview keeps it open a little longer.
    if (leave_.Outside(gfx::PointF(point), gfx::RectF(card), base::TimeTicks::Now())) Close();
  }

  void Close() {
    const bool was_open = widget_ != nullptr;
    const base::TimeTicks now = base::TimeTicks::Now();
    if (was_open) last_closed_ = now;
    poll_.Stop();
    anchor_.SetView(nullptr);
    shown_profile_ = nullptr;
    for (WarmPreview& warm : warm_) {
      if (shown_delegate_ && warm.delegate.get() == shown_delegate_) warm.hidden_since = now;
    }
    shown_delegate_ = nullptr;
    widget_.reset();
    bubble_.reset();
    if (!was_open) return;
    // While the Mac is short of memory the page just closed goes at once; otherwise it stays for its lifetime, dropped
    // by the timer, not on the next hover (nothing else would ever drop the last one). Nothing is cut down to the newest
    // hidden page here: the next request may be for a hidden one (Warm()).
    Trim(PreviewTrimOnClose(MemoryIsShort()), nullptr);
  }

  // A preview a page was opened from: it has moved on, so the next hover loads the app again.
  void Drop(PreviewDelegate* delegate) {
    if (shown_delegate_ == delegate) Close();
    warm_.remove_if([&](const WarmPreview& warm) { return warm.delegate.get() == delegate; });
  }

  void Create(base::WeakPtr<BrowserWindowInterface> window, GURL url) {
    if (!window || !url.is_valid()) return;
    NavigateParams navigate(window.get(), url, ui::PAGE_TRANSITION_LINK);
    navigate.disposition = WindowOpenDisposition::kNewForegroundTab;
    Navigate(&navigate);
    Close();
  }

  // A loaded preview of `site` in `profile`, most recent first.
  content::WebContents* Warm(Profile* profile, const SitePreview& site) {
    const GURL& url = site.preview;
    for (auto it = warm_.begin(); it != warm_.end(); ++it) {
      if (it->profile != profile || it->url != url) continue;
      // The timer may run late: a hidden preview past its lifetime is not promoted (promotion would exempt it from the
      // cut), it is dropped and the app loads fresh. One never hidden (null) is not a hidden preview.
      if (!it->hidden_since.is_null() && HiddenPreviewExpired(it->hidden_since, base::TimeTicks::Now())) {
        warm_.erase(it);
        break;
      }
      if (!PreviewStillShowsApp(url, it->landing->url(), it->contents->GetLastCommittedURL())) {
        warm_.erase(it);  // It moved on to another site: load the app again.
        break;
      }
      warm_.splice(warm_.begin(), warm_, it);
      Trim(PreviewTrim::kCapped, warm_.front().delegate.get());  // Promoted first: it stays whatever else goes.
      return warm_.front().contents.get();
    }
    WarmPreview warm{profile, url, std::make_unique<PreviewDelegate>(),
                     content::WebContents::Create(content::WebContents::CreateParams(profile))};
    warm.contents->SetDelegate(warm.delegate.get());
    warm.landing = std::make_unique<FirstLanding>(warm.contents.get());
    warm.moves = std::make_unique<PreviewMoves>(warm.contents.get(), warm.delegate.get());
    PreviewMark::CreateForWebContents(warm.contents.get(), warm.delegate->AsWeakPtr(), /*opened=*/false);
    // The page is the app's desktop page, as the Profile's own tabs get it: nothing about the browser's identity is overridden (not the user
    // agent, not its client hints), so the site sees the same browser its cookies were made for. A phone's identity with the computer's
    // session made Google ask for the password again ("verify it's you"). The card is sized for the desktop layout (the delegate's zoom).
    warm.delegate->set_zoom_factor(site.zoom_factor);
    content::NavigationController::LoadURLParams load(url);
    load.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
    warm.contents->GetController().LoadURLWithParams(load);
    if (!observations_.IsObservingSource(profile)) observations_.AddObservation(profile);
    warm_.push_front(std::move(warm));
    Trim(PreviewTrim::kCapped, warm_.front().delegate.get());
    return warm_.front().contents.get();
  }

  // Drops the loaded previews site_preview_policy.h does not keep at this moment. `requested` is the page about to be
  // shown: it counts as on screen, so it is promoted before anything is cut. The one on screen is never dropped.
  void Trim(PreviewTrim trim, const PreviewDelegate* requested) {
    std::vector<PreviewSlot> slots;
    for (const WarmPreview& warm : warm_) {
      const PreviewDelegate* delegate = warm.delegate.get();
      slots.push_back({(shown_delegate_ && shown_delegate_.get() == delegate) || delegate == requested, warm.hidden_since});
    }
    const std::vector<bool> keep = PreviewsToKeep(slots, base::TimeTicks::Now(), trim);
    size_t index = 0;
    warm_.remove_if([&](const WarmPreview&) { return !keep[index++]; });
    ScheduleExpiry();
  }

  // The timer fired: hidden previews past their lifetime go.
  void Expire() { Trim(PreviewTrim::kExpired, nullptr); }

  // The timer waits for the earliest expiry among the hidden previews, whatever is on screen.
  void ScheduleExpiry() {
    std::vector<PreviewSlot> slots;
    for (const WarmPreview& warm : warm_)
      // One never hidden yet is about to be shown (Warm() to Show()): it has no expiry.
      slots.push_back({(shown_delegate_ && shown_delegate_ == warm.delegate.get()) || warm.hidden_since.is_null(),
                       warm.hidden_since});
    const std::optional<base::TimeTicks> next = NextPreviewExpiry(slots);
    if (!next) {
      expire_.Stop();
      return;
    }
    expire_.Start(FROM_HERE, std::max(*next - base::TimeTicks::Now(), base::TimeDelta()),
                  base::BindOnce(&PreviewController::Expire, base::Unretained(this)));
  }

  views::ViewTracker pending_anchor_, anchor_, ignored_;
  base::WeakPtr<BrowserWindowInterface> pending_window_;
  base::WeakPtr<tabs::TabInterface> pending_tab_;
  std::optional<SitePreview> pending_site_;
  raw_ptr<Profile> shown_profile_ = nullptr;
  raw_ptr<PreviewDelegate> shown_delegate_ = nullptr;
  std::unique_ptr<views::BubbleDialogDelegate> bubble_;
  std::unique_ptr<views::Widget> widget_;
  std::list<WarmPreview> warm_;
  base::OneShotTimer show_timer_;
  base::OneShotTimer expire_;  // Due at the earliest expiry of the hidden previews (ScheduleExpiry()).
  base::RepeatingTimer poll_;
  HoverLeaveTracker leave_;
  std::optional<base::TimeTicks> last_closed_;
  base::ScopedMultiSourceObservation<Profile, ProfileObserver> observations_{this};
  base::WeakPtrFactory<PreviewController> weak_{this};
};

}  // namespace

void SitePreviewHover(views::View* tile, const tabs::TabInterface* tab, bool entered, bool synthesized) {
  PreviewController::Get().Hover(tile, tab, entered, synthesized);
}

bool HoverCardShownForTab(const tabs::TabInterface* tab, bool favorite) {
  content::WebContents* contents = tab ? const_cast<tabs::TabInterface*>(tab)->GetContents() : nullptr;
  // (a Favorite that plays shows its media there)
  if (favorite && TabShowsMediaCard(tab)) return false;
  return HoverCardShownFor(favorite, contents && SitePreviewFor(contents->GetVisibleURL()).has_value());
}

void SitePreviewMoved(views::View* tile, const tabs::TabInterface* tab, bool synthesized) {
  PreviewController::Get().Moved(tile, tab, synthesized);
}

void ReleaseHiddenSitePreviews() { PreviewController::Get().DropHidden(); }

bool MaybeAddPreviewThrottle(content::NavigationThrottleRegistry& registry) {
  content::NavigationHandle& handle = registry.GetNavigationHandle();
  content::WebContents* contents = handle.GetWebContents();
  if (!handle.IsInPrimaryMainFrame() || !contents || !PreviewMark::FromWebContents(contents)) return false;
  registry.AddThrottle(std::make_unique<PreviewThrottle>(registry));
  return true;
}

}  // namespace crescent
