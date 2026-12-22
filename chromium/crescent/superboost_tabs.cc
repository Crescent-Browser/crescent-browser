// Copyright 2026 Crescent Authors. MIT License.
// SuperBoost CSS in the tabs: see superboost_tabs.h.
#include "crescent/superboost_tabs.h"

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "chrome/browser/extensions/tab_helper.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/page.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crescent/prism_views.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/superboost_plan.h"
#include "crescent/superboost_scripts.h"
#include "crescent/superboost_service.h"
#include "crescent/superboost_shim.h"
#include "crescent/theme_vars_handler.h"
#include "crescent/theme_vars_policy.h"
#include "crescent/workspace_registry.h"
#include "extensions/browser/extension_api_frame_id_map.h"
#include "extensions/browser/script_executor.h"
#include "extensions/common/mojom/code_injection.mojom.h"
#include "extensions/common/mojom/css_origin.mojom-shared.h"
#include "extensions/common/mojom/execution_world.mojom-shared.h"
#include "extensions/common/mojom/host_id.mojom.h"
#include "extensions/common/mojom/match_origin_as_fallback.mojom-shared.h"
#include "extensions/common/mojom/run_location.mojom-shared.h"
#include "third_party/blink/public/common/tokens/tokens.h"
#include "third_party/blink/public/mojom/script/script_evaluation_params.mojom-shared.h"
#include "ui/native_theme/os_settings_provider.h"
#include "url/gurl.h"

namespace crescent {
namespace {

const int kHubKey = 0;

// How long after the renderer dropped a request the page is looked at again. A moment, not at once: the change to the scripts that made it drop one may still be under way.
constexpr base::TimeDelta kAskAgainAfter = base::Milliseconds(200);

// Runs JavaScript of a boost in one frame, through the SuperBoost extension: in the boost's world, or in the page's own with an empty `world_id`.
void ExecuteBoostScript(content::WebContents* contents, content::RenderFrameHost* frame, const std::vector<std::pair<std::string, std::string>>& code_and_url,
                        const std::string& world_id, extensions::mojom::RunLocation run_at) {
  extensions::TabHelper* helper = extensions::TabHelper::FromWebContents(contents);
  if (!helper) return;
  std::vector<extensions::mojom::JSSourcePtr> sources;
  for (const auto& [code, url] : code_and_url) sources.push_back(extensions::mojom::JSSource::New(code, GURL(url)));
  std::optional<std::string> world;
  if (!world_id.empty()) world = world_id;
  helper->script_executor()->ExecuteScript(
      extensions::mojom::HostID(extensions::mojom::HostID::HostType::kExtensions, kSuperBoostExtensionId),
      extensions::mojom::CodeInjection::NewJs(extensions::mojom::JSInjection::New(
          std::move(sources), world_id.empty() ? extensions::mojom::ExecutionWorld::kMain : extensions::mojom::ExecutionWorld::kUserScript, std::move(world),
          blink::mojom::WantResultOption::kNoResult, blink::mojom::UserActivationOption::kDoNotActivate, blink::mojom::PromiseResultOption::kDoNotWait)),
      extensions::ScriptExecutor::SPECIFIED_FRAMES, {extensions::ExtensionApiFrameIdMap::GetFrameId(frame)}, extensions::mojom::MatchOriginAsFallbackBehavior::kNever,
      run_at, extensions::ScriptExecutor::DEFAULT_PROCESS, GURL(), base::DoNothing());
}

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
    engine_subscription_ = service->engine()->Subscribe(base::BindRepeating(&SuperBoostHub::BoostsChanged, base::Unretained(this)));
    PushKeys();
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
  void BoostsChanged() {
    PushKeys();
    Changed();
  }
  // The boosts' default keys come from the folders alone, which every Profile reads alike; whether one does anything on a page is asked of that page's Profile.
  void PushKeys() {
    SuperBoostService* service = profile_ ? SuperBoostServiceFactory::GetForProfile(profile_) : nullptr;
    if (!service || !service->engine() || !service->engine()->has_read()) return;
    std::vector<std::pair<std::vector<std::string>, config::KeyChord>> keys;
    if (!service->engine()->script_gate().unsupported) {
      for (const SuperBoostDefaultKey& key : SuperBoostDefaultKeys(*service->engine()->snapshot())) keys.emplace_back(key.command_ids, key.chord);
    }
    SetSuperBoostKeys(std::move(keys));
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
  std::string path;
  std::string path_and_query;
};

// The address of a frame whose stylesheets the SuperBoost looks after: a regular Profile's, shown (not in the back-forward cache, a prerender or a fenced frame), live,
// no error page, at http or https. Whatever the type of its document: Chromium puts a registered stylesheet on by address alone, so any such document may have one to
// take off. What may be added is another question (superboost_service.h SuperBoostMayAct), and a frame that the Web Store's address (config::BoostPageRefused) names is
// still looked at.
bool TrackedFrame(content::WebContents* contents, content::RenderFrameHost* frame, PageAddress* address) {
  if (!contents || !frame) return false;
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!profile || !profile->IsRegularProfile()) return false;
  if (!frame->IsActive() || !frame->GetPage().IsPrimary() || frame->IsNestedWithinFencedFrame() || !frame->IsRenderFrameLive() || frame->IsErrorDocument()) return false;
  const GURL& url = frame->GetLastCommittedURL();
  if (!url.SchemeIsHTTPOrHTTPS() || url.host().empty()) return false;
  if (address) {
    address->scheme = url.scheme();
    address->host = url.host();
    address->path = url.path();
    address->path_and_query = url.PathForRequest();
  }
  return true;
}

// The address of a frame whose document Chromium's own injection may have styled, shown or not: a page that is prerendered gets the registered CSS when it loads, before it
// is shown. What it was given has to be remembered then, because what is registered can change before it is.
bool StyledAddress(content::RenderFrameHost* frame, PageAddress* address) {
  if (!frame || frame->IsNestedWithinFencedFrame() || frame->IsErrorDocument()) return false;
  const GURL& url = frame->GetLastCommittedURL();
  if (!url.SchemeIsHTTPOrHTTPS() || url.host().empty()) return false;
  address->scheme = url.scheme();
  address->host = url.host();
  address->path = url.path();
  address->path_and_query = url.PathForRequest();
  return true;
}

// Carries the SuperBoost out on one page's frames. It stays with the page (a tab, or a Peek's or Quick Window's), whatever window it is in. What it knows each document has
// is kept for the document (its token), so a page restored from the back-forward cache, which was styled when it was left, is put right when it comes back.
//
// A change to a document is made one stylesheet at a time, and each is recorded only when the renderer has answered for that document with no error and the frame was still
// in the scope of the boost (superboost_plan.h, SuperBoostApplyOp). An answer that does not say so leaves the stylesheet uncertain, and the next pass takes it off before
// it puts it on. Before each one is sent, the frame is looked at again: it must be the same document and the boost must still be for its address.
class SuperBoostTabHelper : public content::WebContentsObserver, public content::WebContentsUserData<SuperBoostTabHelper> {
 public:
  ~SuperBoostTabHelper() override = default;

  // content::WebContentsObserver:
  void DidStartNavigation(content::NavigationHandle* navigation) override {
    if (navigation->IsSameDocument()) return;
    // What was registered when the document began to load: that is what Chromium's own injection puts on it (superboost_plan.h, SuperBoostTabStateAtCommit).
    SuperBoostEngine* engine = Engine();
    if (!engine) return;
    // One for each load under way, however many frames begin at once: every navigation that starts also finishes, and takes its entry with it.
    starts_[navigation->GetNavigationId()] = engine->registered();
  }
  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    std::shared_ptr<const SuperBoostRegisteredSet> start;
    if (const auto found = starts_.find(navigation->GetNavigationId()); found != starts_.end()) {
      start = std::move(found->second);
      starts_.erase(found);
    }
    if (!navigation->HasCommitted()) return;
    if (!navigation->IsSameDocument()) {
      // A page that was in the cache, or was prerendered, was not made by a navigation that this saw begin.
      const bool known = !navigation->IsServedFromBackForwardCache() && !navigation->IsPrerenderedPageActivation();
      NewDocument(navigation->GetRenderFrameHost(), known ? start : nullptr);
    }
    Refresh();
    RunScripts(navigation->GetRenderFrameHost());
  }
  void RenderFrameDeleted(content::RenderFrameHost* frame) override {
    const content::GlobalRenderFrameHostId id = frame->GetGlobalId();
    std::erase_if(documents_, [&](const std::unique_ptr<FrameDocument>& document) { return document->frame == id; });
  }
  void OnColorProviderChanged() override { Refresh(); }
  void OnVisibilityChanged(content::Visibility visibility) override {
    // The tab came back into view: its Space may have changed.
    if (visibility == content::Visibility::VISIBLE) Refresh();
  }

 private:
  friend class content::WebContentsUserData<SuperBoostTabHelper>;

  // What is known of one document of one frame. `busy`: a change to it has been sent and not answered; `again`: something changed meanwhile, so it is looked at again when
  // the answer is in.
  struct FrameDocument {
    blink::DocumentToken token;
    content::GlobalRenderFrameHostId frame;
    bool main_frame = false;
    SuperBoostTabState state;
    // The boosts whose script the browser has put on this document.
    std::set<std::string> scripted;
    bool busy = false;
    bool again = false;
  };
  using Steps = std::shared_ptr<const std::vector<SuperBoostCssOp>>;

  explicit SuperBoostTabHelper(content::WebContents* contents) : content::WebContentsObserver(contents), content::WebContentsUserData<SuperBoostTabHelper>(*contents) {
    profile_ = Profile::FromBrowserContext(contents->GetBrowserContext());
    SuperBoostService* service = profile_ ? SuperBoostServiceFactory::GetForProfile(profile_) : nullptr;
    if (!service) return;
    changes_ = SuperBoostHub::For(profile_, service)->Subscribe(base::BindRepeating(&SuperBoostTabHelper::Refresh, base::Unretained(this)));
    // A page that is already there (a tab restored, or of a window that was open before this was): nothing is known of what its frames have, so what is registered for
    // them is taken off and put on again, and the rest is put on. Refresh finds the frames.
    Refresh();
  }

  SuperBoostEngine* Engine() {
    SuperBoostService* service = profile_ ? SuperBoostServiceFactory::GetForProfile(profile_) : nullptr;
    return service ? service->engine() : nullptr;
  }

  FrameDocument* Find(const blink::DocumentToken& token) {
    for (const std::unique_ptr<FrameDocument>& document : documents_) {
      if (document->token == token) return document.get();
    }
    return nullptr;
  }

  // A frame's document that this has not seen is given the state Chromium's own injection left it with, as far as `start` (what was registered when it began to load;
  // null when that is not known) says. One seen before (back from the cache) keeps what it had.
  FrameDocument* NewDocument(content::RenderFrameHost* frame, const std::shared_ptr<const SuperBoostRegisteredSet>& start) {
    PageAddress address;
    if (!StyledAddress(frame, &address)) return nullptr;
    SuperBoostEngine* engine = Engine();
    if (!engine) return nullptr;
    if (FrameDocument* known = Find(frame->GetDocumentToken())) return known;
    // The frame's earlier document is gone for good, unless the frame itself is kept (the cache keeps its own).
    const content::GlobalRenderFrameHostId id = frame->GetGlobalId();
    std::erase_if(documents_, [&](const std::unique_ptr<FrameDocument>& document) { return document->frame == id && !document->busy; });
    // No limit of our own: each is dropped with its frame (RenderFrameDeleted), and one that was forgotten earlier would keep CSS that nothing takes off again.
    auto document = std::make_unique<FrameDocument>();
    document->token = frame->GetDocumentToken();
    document->frame = id;
    document->main_frame = frame->GetParent() == nullptr;  // of its page, which may not be shown yet
    const SuperBoostRegisteredSet none;
    document->state = SuperBoostTabStateAtCommit(start ? *start : none, *engine->registered(), address.scheme, address.host, address.path_and_query, document->main_frame);
    documents_.push_back(std::move(document));
    return documents_.back().get();
  }

  // Makes every frame of the page have what the boosts give it, and the theme variables where a boost does, and nothing where none does.
  void Refresh() {
    if (!profile_) return;
    SuperBoostService* service = SuperBoostServiceFactory::GetForProfile(profile_);
    // Without the extension nothing can be put on a page; it is tried again when the extension is there (the engine tells the pages when it registers).
    if (!service || !service->extension_attached() || !service->engine()->has_read()) return;
    std::vector<content::RenderFrameHost*> frames;
    web_contents()->ForEachRenderFrameHost([&](content::RenderFrameHost* frame) {
      if (TrackedFrame(web_contents(), frame, nullptr)) frames.push_back(frame);
    });
    for (content::RenderFrameHost* frame : frames) {
      FrameDocument* document = NewDocument(frame, nullptr);
      if (document) Drive(document);
    }
  }

  // Puts on a document that has just been committed (or has just moved into a boost's pages) the scripts of the boosts Chromium cannot register, each once. A script
  // that is switched on later runs from the next load, as a registered one does.
  void RunScripts(content::RenderFrameHost* frame) {
    SuperBoostService* service = profile_ ? SuperBoostServiceFactory::GetForProfile(profile_) : nullptr;
    PageAddress address;
    if (!service || !service->extension_attached() || !TrackedFrame(web_contents(), frame, &address) || !SuperBoostScriptMayAct(web_contents(), frame)) return;
    FrameDocument* document = Find(frame->GetDocumentToken());
    if (!document) return;
    SuperBoostEngine* engine = service->engine();
    const std::shared_ptr<const SuperBoostSnapshot> snapshot = engine->snapshot();
    for (const SuperBoostScriptRun& run : PlanSuperBoostScripts(*snapshot, engine->script_gate())) {
      if (run.registered) continue;
      const SuperBoostEntry* entry = snapshot->Find(run.boost_id);
      if (!entry || !SuperBoostScriptRunsAt(*entry, engine->script_gate(), address.scheme, address.host, address.path_and_query, document->main_frame)) continue;
      if (!document->scripted.insert(run.boost_id).second) continue;
      std::vector<std::pair<std::string, std::string>> sources;
      if (!run.shim.empty()) sources.emplace_back(run.shim, SuperBoostScriptUrl(run.script.script_id, true, run.shim));
      sources.emplace_back(run.code, SuperBoostScriptUrl(run.script.script_id, false, run.code));
      ExecuteBoostScript(web_contents(), frame, sources, run.script.world_id, SuperBoostRunLocation(run.script.run_at));
    }
  }

  // What the frame is to have now, by its address as it is now.
  struct Wanted {
    std::vector<const SuperBoostEntry*> boosts;
    std::string theme_css;
  };
  Wanted WantedFor(const FrameDocument& document, const std::shared_ptr<const SuperBoostSnapshot>& snapshot, const GURL& url) {
    Wanted wanted;
    if (!url.SchemeIsHTTPOrHTTPS() || url.host().empty()) return wanted;
    content::RenderFrameHost* frame = content::RenderFrameHost::FromID(document.frame);
    wanted.boosts = SuperBoostsForDocument(*snapshot, url.scheme(), url.host(), url.PathForRequest(), document.main_frame, SuperBoostMayAct(web_contents(), frame));
    // The look only for a frame a boost is for: a page with no boost never sees a variable, and costs no work.
    if (!wanted.boosts.empty()) wanted.theme_css = ThemeVariablesCssFor(ThemeTokensForContents(web_contents()));
    return wanted;
  }

  // The frame of a document, if it is still that document and still one that may be acted on.
  content::RenderFrameHost* LiveFrame(const FrameDocument& document, PageAddress* address) {
    content::RenderFrameHost* frame = content::RenderFrameHost::FromID(document.frame);
    if (!frame || frame->GetDocumentToken() != document.token || !TrackedFrame(web_contents(), frame, address)) return nullptr;
    return frame;
  }

  void Drive(FrameDocument* document) {
    if (document->busy) {
      document->again = true;
      return;
    }
    SuperBoostEngine* engine = Engine();
    PageAddress address;
    content::RenderFrameHost* frame = LiveFrame(*document, &address);
    if (!engine || !frame) return;
    const Wanted wanted = WantedFor(*document, engine->snapshot(), frame->GetLastCommittedURL());
    SuperBoostTabPlan plan = PlanSuperBoostTab(wanted.boosts, document->state, wanted.theme_css);
    if (plan.empty()) return;
    document->busy = true;
    document->again = false;
    Send(document->token, std::make_shared<const std::vector<SuperBoostCssOp>>(std::move(plan.ops)), 0);
  }

  // Ends a run of changes to a document; looks at it again if something changed meanwhile.
  void Finish(const blink::DocumentToken& token, bool run_again) {
    FrameDocument* document = Find(token);
    if (!document) return;
    document->busy = false;
    if (document->again || run_again) {
      document->again = false;
      Drive(document);
    }
  }

  // When the renderer carries a change out. A removal waits until the document's elements are there. Before its first element is, the renderer runs what the browser asked for
  // ahead of the registered stylesheets: a removal would find nothing, the registered stylesheet would come after it, and an addition that follows would be a second one of
  // the same key, of which Blink takes off only one. An addition is made as early as it can be (a boost with `paths` is not registered, and should not flash).
  static extensions::mojom::RunLocation RunLocationFor(const SuperBoostCssOp& op) {
    return op.remove && !op.theme ? extensions::mojom::RunLocation::kDocumentEnd : extensions::mojom::RunLocation::kDocumentStart;
  }

  void Send(const blink::DocumentToken& token, Steps steps, size_t index) {
    FrameDocument* document = Find(token);
    if (!document) return;
    // Each step is looked at again as it is sent: the document may be another, the frame gone, the page moved, a boost changed.
    PageAddress address;
    content::RenderFrameHost* frame = LiveFrame(*document, &address);
    SuperBoostEngine* engine = Engine();
    extensions::TabHelper* helper = extensions::TabHelper::FromWebContents(web_contents());
    if (!frame || !engine || !helper) {
      Finish(token, false);
      return;
    }
    const Wanted wanted = WantedFor(*document, engine->snapshot(), frame->GetLastCommittedURL());
    while (index < steps->size()) {
      const SuperBoostCssOp& op = (*steps)[index];
      // Never an addition on a page the core refuses, whatever else says it is wanted.
      if (op.remove || (SuperBoostOpStillWanted(op, wanted.boosts, wanted.theme_css) && !config::BoostPageRefused(address.host, address.path))) break;
      ++index;
    }
    if (index >= steps->size()) {
      Finish(token, false);
      return;
    }
    const SuperBoostCssOp& op = (*steps)[index];
    std::vector<extensions::mojom::CSSSourcePtr> sources;
    sources.push_back(extensions::mojom::CSSSource::New(op.css, op.theme ? std::string(kSuperBoostThemeKey) : SuperBoostCssKey(op.key)));
    const extensions::mojom::HostID host(extensions::mojom::HostID::HostType::kExtensions, kSuperBoostExtensionId);
    helper->script_executor()->ExecuteScript(
        host,
        extensions::mojom::CodeInjection::NewCss(extensions::mojom::CSSInjection::New(
            std::move(sources), op.theme ? extensions::mojom::CSSOrigin::kUser : extensions::mojom::CSSOrigin::kAuthor,
            op.remove ? extensions::mojom::CSSInjection::Operation::kRemove : extensions::mojom::CSSInjection::Operation::kAdd)),
        extensions::ScriptExecutor::SPECIFIED_FRAMES, {extensions::ExtensionApiFrameIdMap::GetFrameId(frame)}, extensions::mojom::MatchOriginAsFallbackBehavior::kNever,
        RunLocationFor(op), extensions::ScriptExecutor::DEFAULT_PROCESS, GURL(),
        base::BindOnce(&SuperBoostTabHelper::Answered, weak_factory_.GetWeakPtr(), token, std::move(steps), index, extensions::ExtensionApiFrameIdMap::GetDocumentId(frame)));
  }

  void Answered(const blink::DocumentToken& token, Steps steps, size_t index, extensions::ExtensionApiFrameIdMap::DocumentId document_id,
                std::vector<extensions::ScriptExecutor::FrameResult> results) {
    FrameDocument* document = Find(token);
    if (!document) return;
    const SuperBoostCssOp& op = (*steps)[index];
    // The renderer answered for this very document, with no error. And where the frame was when it answered still has the boost: a page can move between our address and its
    // own (history.pushState) before the renderer gets to the request.
    bool done = results.size() == 1 && results[0].frame_responded && results[0].error.empty() && results[0].document_id == document_id;
    // The renderer drops a request that is still waiting for its place in the load when the extension's scripts change (a boost switched on or off does that), and answers it as
    // it answers one that ran, but with no address. It did not run: the stylesheet is as it was, and it is asked for again.
    const bool dropped = done && !results[0].url.is_valid();
    if (dropped) done = false;
    bool moved = false;
    SuperBoostEngine* engine = Engine();
    if (done && !op.remove && engine) {
      const Wanted at = WantedFor(*document, engine->snapshot(), results[0].url);
      if (!SuperBoostOpStillWanted(op, at.boosts, at.theme_css) || config::BoostPageRefused(results[0].url.host(), results[0].url.path())) {
        done = false;
        moved = true;
      }
    }
    SuperBoostApplyOp(op, done ? SuperBoostOpResult::kDone : SuperBoostOpResult::kUnknown, &document->state);
    // A change that did not end well stops the run: the stylesheet is uncertain, and the next pass (a navigation, a change to a boost, the tab shown) takes it off before it
    // puts it on. One that landed on a page it should not be on is taken off at once.
    if (!done) {
      Finish(token, moved);
      if (dropped) {
        base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&SuperBoostTabHelper::Refresh, weak_factory_.GetWeakPtr()), kAskAgainAfter);
      }
      return;
    }
    Send(token, std::move(steps), index + 1);
  }

  raw_ptr<Profile> profile_ = nullptr;
  base::CallbackListSubscription changes_;
  std::vector<std::unique_ptr<FrameDocument>> documents_;
  std::map<int64_t, std::shared_ptr<const SuperBoostRegisteredSet>> starts_;
  base::WeakPtrFactory<SuperBoostTabHelper> weak_factory_{this};
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(SuperBoostTabHelper);

}  // namespace

bool SuperBoostHasCommand(content::WebContents* contents, const std::string& target) {
  Profile* profile = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
  SuperBoostService* service = profile && profile->IsRegularProfile() ? SuperBoostServiceFactory::GetForProfile(profile) : nullptr;
  return service && !SuperBoostPickCommand(target, service->CommandsFor(contents)).empty();
}

bool RunSuperBoostCommand(content::WebContents* contents, const std::string& command_id) {
  Profile* profile = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
  SuperBoostService* service = profile && profile->IsRegularProfile() ? SuperBoostServiceFactory::GetForProfile(profile) : nullptr;
  if (!service || !service->extension_attached()) return false;
  const std::vector<SuperBoostCommandRow> rows = service->CommandsFor(contents);
  const std::string picked = SuperBoostPickCommand(command_id, rows);
  for (const SuperBoostCommandRow& row : rows) {
    if (row.id != picked) continue;
    ExecuteBoostScript(contents, contents->GetPrimaryMainFrame(), {{BuildSuperBoostCommandCall(row.name), std::string()}}, row.world_id,
                       extensions::mojom::RunLocation::kDocumentStart);
    return true;
  }
  return false;
}

void AttachSuperBoosts(content::WebContents* contents) {
  if (!contents) return;
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!profile || !profile->IsRegularProfile()) return;
  if (!SuperBoostServiceFactory::GetForProfile(profile)) return;
  SuperBoostTabHelper::CreateForWebContents(contents);
}

}  // namespace crescent
