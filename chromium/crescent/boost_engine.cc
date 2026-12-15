// Copyright 2026 Crescent Authors. MIT License.
// Boosts in the browser (crescent/boost_engine.h).
#include "crescent/boost_engine.h"

#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/supports_user_data.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crescent/boost_policy.h"
#include "crescent/boost_store.h"
#include "ui/base/class_property.h"
#include "url/gurl.h"

namespace crescent {
namespace {

const int kHubKey = 0;

// One per Profile: the Profile's Boosts as the preference holds them (read again only after a change) and the list of pages to tell when it changes.
class BoostHub : public base::SupportsUserData::Data, public ProfileObserver {
 public:
  static BoostHub* For(Profile* profile) {
    auto* hub = static_cast<BoostHub*>(profile->GetUserData(&kHubKey));
    if (!hub) {
      auto created = std::make_unique<BoostHub>(profile);
      hub = created.get();
      profile->SetUserData(&kHubKey, std::move(created));
    }
    return hub;
  }

  explicit BoostHub(Profile* profile) : profile_(profile) {
    profile_observation_.Observe(profile);
    registrar_.Init(profile->GetPrefs());
    registrar_.Add(boost::kBoostsPref, base::BindRepeating(&BoostHub::Changed, base::Unretained(this)));
  }
  ~BoostHub() override = default;

  const std::vector<boost::Boost>& Boosts() {
    if (dirty_ && profile_) {
      list_ = boost::ReadBoosts(profile_->GetPrefs());
      dirty_ = false;
    }
    return list_;
  }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure changed) { return changes_.Add(std::move(changed)); }

  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile*) override {
    // The preferences go before this does.
    registrar_.RemoveAll();
    profile_observation_.Reset();
    profile_ = nullptr;
    list_.clear();
  }

 private:
  void Changed() {
    dirty_ = true;
    changes_.Notify();
  }

  raw_ptr<Profile> profile_;
  PrefChangeRegistrar registrar_;
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
  std::vector<boost::Boost> list_;
  bool dirty_ = true;
  base::RepeatingClosureList changes_;
};

void RunInWorld(content::RenderFrameHost* frame, const std::string& script, content::RenderFrameHost::JavaScriptResultCallback done) {
  frame->ExecuteJavaScriptInIsolatedWorld(base::UTF8ToUTF16(script), std::move(done), kBoostWorldId);
}

// Styles one page. It stays with the page (a tab, or a Peek's or Quick Window's), whatever window it is in.
class BoostPageHelper : public content::WebContentsObserver, public content::WebContentsUserData<BoostPageHelper> {
 public:
  ~BoostPageHelper() override = default;

  // The page has a document that is loaded or loading and commits: put the Boosts' look on it now.
  void ApplyNow() { Apply(/*run_scripts=*/false); }

  // content::WebContentsObserver:
  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (!navigation->IsInPrimaryMainFrame() || !navigation->HasCommitted() || navigation->IsSameDocument()) return;
    // A new document: nothing of the last one is on it.
    applied_ = false;
    scripts_run_.clear();
    Apply(/*run_scripts=*/false);
  }
  void DOMContentLoaded(content::RenderFrameHost* frame) override {
    if (frame != web_contents()->GetPrimaryMainFrame()) return;
    // Again (a page that rewrote its document does not lose the look), and the person's script, once.
    Apply(/*run_scripts=*/true);
  }

 private:
  friend class content::WebContentsUserData<BoostPageHelper>;
  explicit BoostPageHelper(content::WebContents* contents)
      : content::WebContentsObserver(contents), content::WebContentsUserData<BoostPageHelper>(*contents) {
    profile_ = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (!profile_) return;
    BoostHub* hub = BoostHub::For(profile_);
    changes_ = hub->Subscribe(base::BindRepeating(&BoostPageHelper::ApplyNow, base::Unretained(this)));
    // A page that is already there (a tab of a window that was open before): the look goes on now.
    if (contents->GetPrimaryMainFrame() && contents->GetPrimaryMainFrame()->IsRenderFrameLive() && !contents->GetLastCommittedURL().is_empty()) ApplyNow();
  }

  void Apply(bool run_scripts) {
    content::WebContents* contents = web_contents();
    if (!contents || !profile_ || profile_->IsOffTheRecord()) return;
    content::RenderFrameHost* frame = contents->GetPrimaryMainFrame();
    if (!frame || !frame->IsRenderFrameLive() || frame->IsErrorDocument()) return;
    const GURL& url = contents->GetLastCommittedURL();
    if (!url.SchemeIsHTTPOrHTTPS() || url.host().empty()) return;
    const std::string host = url.host();
    const std::vector<boost::Boost>& all = BoostHub::For(profile_)->Boosts();
    const std::vector<const boost::Boost*> active = boost::ActiveFor(all, host);
    const std::string css = boost::BuildStylesheetFor(active);
    if (css.empty()) {
      // Nothing to say on this page now: what an earlier Boost put there goes.
      if (applied_) RunInWorld(frame, boost::RemoveScript(host), base::DoNothing());
      applied_ = false;
    } else {
      RunInWorld(frame, boost::ApplyScript(host, css), base::DoNothing());
      applied_ = true;
    }
    if (!run_scripts) return;
    for (const boost::Boost* b : active) {
      if (b->js.empty() || scripts_run_.count(b->id)) continue;
      scripts_run_.insert(b->id);
      RunInWorld(frame, boost::UserScript(host, b->js), base::DoNothing());
    }
  }

  raw_ptr<Profile> profile_ = nullptr;
  base::CallbackListSubscription changes_;
  bool applied_ = false;
  std::set<std::string> scripts_run_;  // the Boosts whose script has run for this document
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(BoostPageHelper);

}  // namespace
}  // namespace crescent

// A window's tabs: each one that is in the window gets the helper (kept for as long as the page lives).
class CrescentBoostWatch : public TabStripModelObserver {
 public:
  explicit CrescentBoostWatch(BrowserWindowInterface* browser) {
    TabStripModel* model = browser->GetTabStripModel();
    model->AddObserver(this);
    for (tabs::TabInterface* tab : *model) crescent::AttachBoosts(tab->GetContents());
  }
  void OnTabStripModelChanged(TabStripModel*, const TabStripModelChange& change, const TabStripSelectionChange&) override {
    if (change.type() == TabStripModelChange::kInserted) {
      for (const auto& inserted : change.GetInsert()->contents) crescent::AttachBoosts(inserted.tab->GetContents());
    } else if (change.type() == TabStripModelChange::kReplaced) {
      // A discarded tab's new page.
      crescent::AttachBoosts(change.GetReplace()->new_contents);
    }
  }
};
DEFINE_UI_CLASS_PROPERTY_TYPE(CrescentBoostWatch*)

namespace crescent {
namespace {
DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(CrescentBoostWatch, kBoostWatch)
}  // namespace

void EnsureBoosts(BrowserWindowInterface* browser) {
  if (!browser || browser->GetProfile()->IsOffTheRecord()) return;
  if (auto* view = BrowserView::GetBrowserViewForBrowser(browser))
    if (!view->GetProperty(kBoostWatch)) view->SetProperty(kBoostWatch, std::make_unique<CrescentBoostWatch>(browser));
}

void AttachBoosts(content::WebContents* contents) {
  if (!contents) return;
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!profile || profile->IsOffTheRecord()) return;
  BoostPageHelper::CreateForWebContents(contents);
}

void RunBoostScript(content::WebContents* contents, const std::string& script, base::OnceCallback<void(base::Value)> done) {
  content::RenderFrameHost* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !frame->IsRenderFrameLive()) {
    std::move(done).Run(base::Value());
    return;
  }
  RunInWorld(frame, script, std::move(done));
}

}  // namespace crescent
