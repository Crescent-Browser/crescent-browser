// Copyright 2026 Crescent Authors. MIT License.
// Boosts in the browser (crescent/boost_engine.h).
#include "crescent/boost_engine.h"

#include <map>
#include <memory>
#include <optional>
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
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crescent/boost_policy.h"
#include "crescent/boost_store.h"
#include "crescent/start_pages_profile.h"
#include "crescent/superboost_tabs.h"
#include "ui/base/class_property.h"
#include "url/gurl.h"

namespace crescent {
namespace {

const int kHubKey = 0;

// What a host's pages get: the stylesheet of its Boosts that are on, and the scripts (Boost id and code) of those that have one.
struct HostLook {
  std::string css;
  std::vector<std::pair<std::string, std::string>> scripts;
};
using Looks = std::map<std::string, HostLook>;

Looks BuildLooks(const std::vector<boost::Boost>& list) {
  std::set<std::string> hosts;
  for (const boost::Boost& b : list)
    if (b.enabled) hosts.insert(b.host);
  Looks looks;
  for (const std::string& host : hosts) {
    const std::vector<const boost::Boost*> active = boost::ActiveFor(list, host);
    HostLook look;
    look.css = boost::BuildStylesheetFor(active);
    for (const boost::Boost* b : active)
      if (!b->js.empty()) look.scripts.emplace_back(b->id, b->js);
    if (!look.css.empty() || !look.scripts.empty()) looks.emplace(host, std::move(look));
  }
  return looks;
}

// One per Profile: what each host's pages get, built once for each change of the preference (not once for each page), and the pages to tell, with the hosts whose
// stylesheet changed: a page of another host is not touched.
class BoostHub : public base::SupportsUserData::Data, public ProfileObserver {
 public:
  using ChangedHosts = base::RepeatingCallback<void(const std::set<std::string>&)>;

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
    looks_ = BuildLooks(boost::ReadBoosts(profile->GetPrefs()));
    registrar_.Init(profile->GetPrefs());
    registrar_.Add(boost::kBoostsPref, base::BindRepeating(&BoostHub::Changed, base::Unretained(this)));
  }
  ~BoostHub() override = default;

  const HostLook* LookFor(const std::string& host) const {
    const auto it = looks_.find(host);
    return it == looks_.end() ? nullptr : &it->second;
  }
  base::CallbackListSubscription Subscribe(ChangedHosts changed) { return changes_.Add(std::move(changed)); }

  // ProfileObserver:
  void OnProfileWillBeDestroyed(Profile*) override {
    // The preferences go before this does.
    registrar_.RemoveAll();
    profile_observation_.Reset();
    profile_ = nullptr;
    looks_.clear();
  }

 private:
  void Changed() {
    if (!profile_) return;
    Looks now = BuildLooks(boost::ReadBoosts(profile_->GetPrefs()));
    std::set<std::string> changed;
    for (const auto& [host, look] : now) {
      const auto old = looks_.find(host);
      if (old == looks_.end() || old->second.css != look.css) changed.insert(host);
    }
    for (const auto& [host, look] : looks_)
      if (!now.count(host)) changed.insert(host);
    looks_ = std::move(now);
    if (!changed.empty()) changes_.Notify(changed);
  }

  raw_ptr<Profile> profile_;
  PrefChangeRegistrar registrar_;
  base::ScopedObservation<Profile, ProfileObserver> profile_observation_{this};
  Looks looks_;
  base::RepeatingCallbackList<void(const std::set<std::string>&)> changes_;
};

void RunInWorld(content::RenderFrameHost* frame, const std::string& script, content::RenderFrameHost::JavaScriptResultCallback done) {
  frame->ExecuteJavaScriptInIsolatedWorld(base::UTF8ToUTF16(script), std::move(done), kBoostWorldId);
}

// The one place that says whether Boosts may act on a page: its host when they may (and the main frame in `frame`), else empty. A regular Profile; the primary main frame is live,
// has committed and is not an error page; its document is an http or https address with a host a Boost can name; and it is an HTML document (not a PDF or another plugin
// document, nor an image or plain text).
std::string EligibleHost(content::WebContents* contents, content::RenderFrameHost** frame) {
  if (!contents) return {};
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!profile || profile->IsOffTheRecord()) return {};
  content::RenderFrameHost* main = contents->GetPrimaryMainFrame();
  if (!main || !main->IsRenderFrameLive() || main->IsErrorDocument()) return {};
  const GURL& url = main->GetLastCommittedURL();
  if (!url.SchemeIsHTTPOrHTTPS() || !boost::IsValidHost(url.host())) return {};
  // view-source: shows the page's source, not the page: its committed address is the inner one.
  content::NavigationEntry* entry = contents->GetController().GetLastCommittedEntry();
  if (entry && entry->IsViewSourceMode()) return {};
  const std::string& mime = contents->GetContentsMimeType();
  if (mime != "text/html" && mime != "application/xhtml+xml") return {};
  if (frame) *frame = main;
  return std::string(url.host());
}

// Styles one page. It stays with the page (a tab, or a Peek's or Quick Window's), whatever window it is in. What it has put on each document is kept for the document (its
// token), so a page restored from the back-forward cache, which was styled when it was left, is put right when it comes back.
class BoostPageHelper : public content::WebContentsObserver, public content::WebContentsUserData<BoostPageHelper> {
 public:
  ~BoostPageHelper() override = default;

  // content::WebContentsObserver:
  void DidFinishNavigation(content::NavigationHandle* navigation) override {
    if (!navigation->IsInPrimaryMainFrame() || !navigation->HasCommitted() || navigation->IsSameDocument()) return;
    // A new document, an old one back from the cache, or a prerendered one made the page: made to match the Boosts as they are now. A document whose DOMContentLoaded came
    // before this (a prerendered page, activated) gets the person's scripts now; one still loading gets them at DOMContentLoaded. A script runs once for a document either way.
    // (A page back from the back-forward cache is always loaded, but it has had its scripts: they are not run for it again, even if its record here was dropped.)
    Apply(MainFrameIsLoaded() && !navigation->IsServedFromBackForwardCache());
  }
  void DOMContentLoaded(content::RenderFrameHost* frame) override {
    if (frame != web_contents()->GetPrimaryMainFrame()) return;
    // Again (a page that rewrote its document does not lose the look), and the person's script, once for the document.
    Apply(/*run_scripts=*/true);
  }

 private:
  friend class content::WebContentsUserData<BoostPageHelper>;

  struct Document {
    blink::DocumentToken token;
    bool styled = false;                // our stylesheet is on it
    std::set<std::string> scripts_run;  // the Boosts whose script has run in it
  };

  explicit BoostPageHelper(content::WebContents* contents)
      : content::WebContentsObserver(contents), content::WebContentsUserData<BoostPageHelper>(*contents) {
    profile_ = Profile::FromBrowserContext(contents->GetBrowserContext());
    if (!profile_) return;
    changes_ = BoostHub::For(profile_)->Subscribe(base::BindRepeating(&BoostPageHelper::HostsChanged, base::Unretained(this)));
    // A page that is already there (a tab of a window that was open before): the look goes on now, and the scripts of a page that has loaded.
    Apply(MainFrameIsLoaded());
  }

  bool MainFrameIsLoaded() {
    content::RenderFrameHost* frame = web_contents()->GetPrimaryMainFrame();
    return frame && frame->IsDOMContentLoaded();
  }

  // Only a page of a host whose stylesheet changed is touched.
  void HostsChanged(const std::set<std::string>& hosts) {
    content::RenderFrameHost* frame = nullptr;
    const std::string host = EligibleHost(web_contents(), &frame);
    if (!host.empty() && hosts.count(host)) Apply(/*run_scripts=*/false);
  }

  Document& DocumentOf(const blink::DocumentToken& token) {
    for (Document& document : documents_)
      if (document.token == token) return document;
    // The newest few: a document that is still in the back-forward cache is among them.
    if (documents_.size() >= 16) documents_.erase(documents_.begin());
    documents_.push_back(Document{token});
    return documents_.back();
  }

  void Apply(bool run_scripts) {
    content::RenderFrameHost* frame = nullptr;
    const std::string host = EligibleHost(web_contents(), &frame);
    if (host.empty() || !profile_) return;
    Document& document = DocumentOf(frame->GetDocumentToken());
    const HostLook* look = BoostHub::For(profile_)->LookFor(host);
    if (look && !look->css.empty()) {
      RunInWorld(frame, boost::ApplyScript(host, look->css), base::DoNothing());
      document.styled = true;
    } else if (document.styled) {
      // Nothing to say on this page now: what a Boost put there before goes (also from a page that came back from the cache).
      RunInWorld(frame, boost::RemoveScript(host), base::DoNothing());
      document.styled = false;
    }
    if (!run_scripts || !look) return;
    for (const auto& [id, js] : look->scripts) {
      if (!document.scripts_run.insert(id).second) continue;
      RunInWorld(frame, boost::UserScript(host, js), base::DoNothing());
    }
  }

  raw_ptr<Profile> profile_ = nullptr;
  base::CallbackListSubscription changes_;
  std::vector<Document> documents_;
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
  // The pages of the boost folders (superboosts/) are looked after by their own helper.
  AttachSuperBoosts(contents);
  // A new tab that shows a page of the person's or a mod's (start_pages_profile.h).
  AttachNewTabWatch(contents);
}

std::optional<blink::DocumentToken> BoostDocumentFor(content::WebContents* contents, std::string_view host) {
  content::RenderFrameHost* frame = nullptr;
  if (EligibleHost(contents, &frame) != host) return std::nullopt;
  return frame->GetDocumentToken();
}

void RunBoostScript(content::WebContents* contents, const blink::DocumentToken& document, const std::string& script, base::OnceCallback<void(base::Value)> done) {
  content::RenderFrameHost* frame = nullptr;
  if (EligibleHost(contents, &frame).empty() || !(frame->GetDocumentToken() == document)) {
    std::move(done).Run(base::Value());
    return;
  }
  RunInWorld(frame, script, std::move(done));
}

}  // namespace crescent
