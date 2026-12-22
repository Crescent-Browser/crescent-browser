// Copyright 2026 Crescent Authors. MIT License.
// SuperBoost CSS in the tabs: see superboost_tabs.h.
#include "crescent/superboost_tabs.h"

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/scoped_observation.h"
#include "base/supports_user_data.h"
#include "chrome/browser/extensions/tab_helper.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crescent/prism_views.h"
#include "crescent/superboost_plan.h"
#include "crescent/superboost_scripts.h"
#include "crescent/superboost_service.h"
#include "crescent/theme_vars_handler.h"
#include "crescent/theme_vars_policy.h"
#include "crescent/workspace_registry.h"
#include "extensions/browser/extension_api_frame_id_map.h"
#include "extensions/browser/script_executor.h"
#include "extensions/common/mojom/code_injection.mojom.h"
#include "extensions/common/mojom/css_origin.mojom-shared.h"
#include "extensions/common/mojom/host_id.mojom.h"
#include "extensions/common/mojom/match_origin_as_fallback.mojom-shared.h"
#include "extensions/common/mojom/run_location.mojom-shared.h"
#include "third_party/blink/public/common/tokens/tokens.h"
#include "ui/native_theme/os_settings_provider.h"
#include "url/gurl.h"

namespace crescent {
namespace {

const int kHubKey = 0;

// One per regular Profile: tells the pages of the Profile that what they are to have may have changed (a boost read, a boost registered, a Space's look, the theme, the
// computer's own appearance), once, whatever the number of pages. Each page then works out for itself whether anything is to be done: most are not boosted at all.
class SuperBoostHub : public base::SupportsUserData::Data, public ProfileObserver {
 public:
  static SuperBoostHub* For(Profile* profile, SuperBoostService* service) {
    auto* hub = static_cast<SuperBoostHub*>(profile->GetUserData(&kHubKey));
    if (!hub) {
      auto created = std::make_unique<SuperBoostHub>(profile, service);
      hub = created.get();
      profile->SetUserData(&kHubKey, std::move(created));
    }
    return hub;
  }

  SuperBoostHub(Profile* profile, SuperBoostService* service) : profile_(profile) {
    profile_observation_.Observe(profile);
    engine_subscription_ = service->engine()->Subscribe(base::BindRepeating(&SuperBoostHub::Changed, base::Unretained(this)));
    look_subscription_ = SubscribeShownLookChanged(base::BindRepeating(&SuperBoostHub::LookChanged, base::Unretained(this)));
    // The computer's own appearance changing (an Auto look follows it) is not always a change of any window's colours.
    system_subscription_ = ui::OsSettingsProvider::RegisterOsSettingsChangedCallback(base::BindRepeating(&SuperBoostHub::SystemChanged, base::Unretained(this)));
    // A Space deleted or added, or a Space's colours written, can change which look a tab's page has.
    registrar_.Init(profile->GetOriginalProfile()->GetPrefs());
    registrar_.Add(kWorkspaceRegistryPref, base::BindRepeating(&SuperBoostHub::Changed, base::Unretained(this)));
  }
  ~SuperBoostHub() override = default;

  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback) { return changes_.Add(std::move(callback)); }

  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile*) override {
    // The preferences go before this does.
    registrar_.RemoveAll();
    engine_subscription_ = base::CallbackListSubscription();
    look_subscription_ = base::CallbackListSubscription();
    system_subscription_ = base::CallbackListSubscription();
    profile_observation_.Reset();
    profile_ = nullptr;
  }

 private:
  void Changed() {
    if (profile_) changes_.Notify();
  }
  void LookChanged(const base::FilePath& profile_path, const std::string&) {
    if (profile_ && profile_->GetOriginalProfile()->GetPath() == profile_path) changes_.Notify();
  }
  void SystemChanged(bool) { Changed(); }

  raw_ptr<Profile> profile_;
  PrefChangeRegistrar registrar_;
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
  base::CallbackListSubscription engine_subscription_;
  base::CallbackListSubscription look_subscription_;
  base::CallbackListSubscription system_subscription_;
  base::RepeatingClosureList changes_;
};

struct PageAddress {
  std::string scheme;
  std::string host;
  std::string path_and_query;
};

// The one place that says whether the SuperBoost may act on a page. A regular Profile; the primary main frame is live, has committed and is not an error page; its
// document is an http or https address (not the source view of one) and an HTML document (not a PDF or another plugin document, nor an image or plain text).
bool EligiblePage(content::WebContents* contents, content::RenderFrameHost** frame, PageAddress* address) {
  if (!contents) return false;
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!profile || !profile->IsRegularProfile()) return false;
  content::RenderFrameHost* main = contents->GetPrimaryMainFrame();
  if (!main || !main->IsRenderFrameLive() || main->IsErrorDocument()) return false;
  const GURL& url = main->GetLastCommittedURL();
  if (!url.SchemeIsHTTPOrHTTPS() || url.host().empty()) return false;
  content::NavigationEntry* entry = contents->GetController().GetLastCommittedEntry();
  if (entry && entry->IsViewSourceMode()) return false;
  const std::string& mime = contents->GetContentsMimeType();
  if (mime != "text/html" && mime != "application/xhtml+xml") return false;
  if (frame) *frame = main;
  if (address) {
    address->scheme = url.scheme();
    address->host = url.host();
    address->path_and_query = url.PathForRequest();
  }
  return true;
}

// Carries the SuperBoost out on one page. It stays with the page (a tab, or a Peek's or Quick Window's), whatever window it is in. What it knows each document has is kept
// for the document (its token), so a page restored from the back-forward cache, which was styled when it was left, is put right when it comes back.
class SuperBoostTabHelper : public content::WebContentsObserver, public content::WebContentsUserData<SuperBoostTabHelper> {
 public:
  ~SuperBoostTabHelper() override = default;

  // content::WebContentsObserver:
  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (!navigation->IsInPrimaryMainFrame() || navigation->IsSameDocument()) return;
    // What the registered scripts were when the page began to load: that is what Chromium's own injection puts on it (superboost_plan.h, SuperBoostTabStateAtCommit).
    SuperBoostEngine* engine = Engine();
    if (!engine) return;
    start_snapshot_ = engine->snapshot();
    start_registered_ = engine->registered_urls();
  }
  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (!navigation->IsInPrimaryMainFrame() || !navigation->HasCommitted()) return;
    if (!navigation->IsSameDocument()) NewDocument(navigation->IsServedFromBackForwardCache() || navigation->IsPrerenderedPageActivation());
    Refresh();
  }
  void OnColorProviderChanged() override { Refresh(); }
  void OnVisibilityChanged(content::Visibility visibility) override {
    // The tab came back into view: its Space may have changed.
    if (visibility == content::Visibility::VISIBLE) Refresh();
  }

 private:
  friend class content::WebContentsUserData<SuperBoostTabHelper>;

  struct Document {
    blink::DocumentToken token;
    SuperBoostTabState state;
  };

  explicit SuperBoostTabHelper(content::WebContents* contents) : content::WebContentsObserver(contents), content::WebContentsUserData<SuperBoostTabHelper>(*contents) {
    profile_ = Profile::FromBrowserContext(contents->GetBrowserContext());
    SuperBoostService* service = profile_ ? SuperBoostServiceFactory::GetForProfile(profile_) : nullptr;
    if (!service) return;
    changes_ = SuperBoostHub::For(profile_, service)->Subscribe(base::BindRepeating(&SuperBoostTabHelper::Refresh, base::Unretained(this)));
    // A page that is already there (a tab restored, or of a window that was open before this was): nothing is known of what it has, so what is registered for it is taken
    // off and put on again, and the rest is put on.
    NewDocument(/*not_known=*/true);
    Refresh();
  }

  SuperBoostEngine* Engine() {
    SuperBoostService* service = profile_ ? SuperBoostServiceFactory::GetForProfile(profile_) : nullptr;
    return service ? service->engine() : nullptr;
  }

  Document& DocumentOf(const blink::DocumentToken& token) {
    for (Document& document : documents_) {
      if (document.token == token) return document;
    }
    // The newest few: a document that is still in the back-forward cache is among them.
    if (documents_.size() >= 16) documents_.erase(documents_.begin());
    documents_.push_back(Document{token, SuperBoostTabState()});
    return documents_.back();
  }

  // The primary document changed. If it is one this has not seen, it is given the state Chromium's own injection left it with; a document seen before (back from the
  // cache) keeps what it had. `not_known`: nothing is known of how it was made (a prerendered page, or one that was there before this).
  void NewDocument(bool not_known) {
    content::RenderFrameHost* frame = nullptr;
    PageAddress address;
    if (!EligiblePage(web_contents(), &frame, &address)) return;
    SuperBoostEngine* engine = Engine();
    if (!engine) return;
    for (const Document& document : documents_) {
      if (document.token == frame->GetDocumentToken()) return;
    }
    Document& document = DocumentOf(frame->GetDocumentToken());
    const SuperBoostSnapshot none;
    const std::set<std::string> no_urls;
    const bool known = !not_known && start_snapshot_ && start_registered_;
    document.state = SuperBoostTabStateAtCommit(known ? *start_snapshot_ : none, known ? *start_registered_ : no_urls, *engine->snapshot(), *engine->registered_urls(),
                                                address.scheme, address.host, address.path_and_query);
    start_snapshot_.reset();
    start_registered_.reset();
  }

  void Run(const extensions::mojom::HostID& host, std::vector<extensions::mojom::CSSSourcePtr> sources, extensions::mojom::CSSOrigin origin,
           extensions::mojom::CSSInjection::Operation operation) {
    extensions::TabHelper* helper = extensions::TabHelper::FromWebContents(web_contents());
    if (!helper) return;
    helper->script_executor()->ExecuteScript(host, extensions::mojom::CodeInjection::NewCss(extensions::mojom::CSSInjection::New(std::move(sources), origin, operation)),
                                             extensions::ScriptExecutor::SPECIFIED_FRAMES, {extensions::ExtensionApiFrameIdMap::kTopFrameId},
                                             extensions::mojom::MatchOriginAsFallbackBehavior::kNever, extensions::mojom::RunLocation::kDocumentStart,
                                             extensions::ScriptExecutor::DEFAULT_PROCESS, GURL(), base::DoNothing());
  }

  // Makes the page's document have what the boosts give it, and the theme variables when a boost does, and nothing when none does.
  void Refresh() {
    content::RenderFrameHost* frame = nullptr;
    PageAddress address;
    if (!profile_ || !EligiblePage(web_contents(), &frame, &address)) return;
    SuperBoostService* service = SuperBoostServiceFactory::GetForProfile(profile_);
    // Without the extension nothing can be put on a page; it is tried again when the extension is there (the engine tells the pages when it registers).
    if (!service || !service->extension_attached() || !service->engine()->has_read()) return;
    const std::shared_ptr<const SuperBoostSnapshot> snapshot = service->engine()->snapshot();
    const std::vector<const SuperBoostEntry*> boosts = SuperBoostsForPage(*snapshot, address.scheme, address.host, address.path_and_query);
    Document& document = DocumentOf(frame->GetDocumentToken());
    // The look only for a page a boost is for: a page with no boost never sees a variable, and costs no work.
    std::string theme_css;
    if (!boosts.empty()) theme_css = ThemeVariablesCssFor(ThemeTokensForContents(web_contents()));
    const SuperBoostTabPlan plan = PlanSuperBoostTab(boosts, document.state, theme_css);
    if (plan.empty()) return;
    const extensions::mojom::HostID host(extensions::mojom::HostID::HostType::kExtensions, kSuperBoostExtensionId);
    for (const SuperBoostCssOp& op : plan.ops) {
      std::vector<extensions::mojom::CSSSourcePtr> sources;
      sources.push_back(extensions::mojom::CSSSource::New(op.css, SuperBoostCssKey(op.key)));
      Run(host, std::move(sources), extensions::mojom::CSSOrigin::kAuthor,
          op.remove ? extensions::mojom::CSSInjection::Operation::kRemove : extensions::mojom::CSSInjection::Operation::kAdd);
    }
    if (plan.theme_remove) {
      std::vector<extensions::mojom::CSSSourcePtr> sources;
      sources.push_back(extensions::mojom::CSSSource::New(document.state.theme_css, kSuperBoostThemeKey));
      Run(host, std::move(sources), extensions::mojom::CSSOrigin::kUser, extensions::mojom::CSSInjection::Operation::kRemove);
    }
    if (plan.theme_add) {
      std::vector<extensions::mojom::CSSSourcePtr> sources;
      sources.push_back(extensions::mojom::CSSSource::New(plan.theme_css, kSuperBoostThemeKey));
      Run(host, std::move(sources), extensions::mojom::CSSOrigin::kUser, extensions::mojom::CSSInjection::Operation::kAdd);
    }
    ApplySuperBoostTabPlan(boosts, plan, &document.state);
  }

  raw_ptr<Profile> profile_ = nullptr;
  base::CallbackListSubscription changes_;
  std::vector<Document> documents_;
  std::shared_ptr<const SuperBoostSnapshot> start_snapshot_;
  std::shared_ptr<const std::set<std::string>> start_registered_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(SuperBoostTabHelper);

}  // namespace

void AttachSuperBoosts(content::WebContents* contents) {
  if (!contents) return;
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!profile || !profile->IsRegularProfile()) return;
  if (!SuperBoostServiceFactory::GetForProfile(profile)) return;
  SuperBoostTabHelper::CreateForWebContents(contents);
}

}  // namespace crescent
