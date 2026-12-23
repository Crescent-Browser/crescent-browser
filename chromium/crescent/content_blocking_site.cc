// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/content_blocking_site.h"

#include <memory>
#include <optional>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/weak_ptr.h"
#include "base/supports_user_data.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/tabs/public/tab_interface.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/reload_type.h"
#include "content/public/browser/web_contents.h"
#include "crescent/content_blocking_mirror.h"
#include "crescent/content_blocking_prefs.h"
#include "url/gurl.h"

namespace crescent {
namespace {

content::WebContents* ActivePage(BrowserWindowInterface* browser) {
  auto* tab = browser ? browser->GetTabStripModel()->GetActiveTab() : nullptr;
  return tab ? tab->GetContents() : nullptr;
}

}  // namespace

bool BlockingShieldShownFor(Profile* profile, const GURL& url) {
  PrefService* local = g_browser_process->local_state();
  // Only where the blocker is loaded and enabled in the Profile: a shield is a promise.
  return profile && ShieldVisible(url, AdsAndTrackersBlocked(local), CookieBannersBlocked(local), profile->IsOffTheRecord(),
                                  ContentBlockingAvailable(profile->GetOriginalProfile()));
}

bool BlockingIsOffForSite(Profile* profile, const GURL& url) {
  const auto key = SiteKey(url);
  return profile && key && SiteIsOff(BlockingSitesOff(profile->GetOriginalProfile()->GetPrefs()), *key);
}

std::string BlockingSiteName(Profile* profile, const GURL& url) {
  const auto key = SiteKey(url);
  if (!key) return std::string();
  return profile ? CoveringSiteOff(BlockingSitesOff(profile->GetOriginalProfile()->GetPrefs()), *key).value_or(*key) : *key;
}

SiteChange SetBlockingForSite(Profile* profile, const GURL& url, bool off, BlockingActor actor) {
  const auto key = SiteKey(url);
  if (!profile || !key || profile->IsOffTheRecord()) return SiteChange::kUnchanged;
  return SetBlockingSiteOff(profile->GetPrefs(), *key, off, actor);
}

namespace {

const char kReloadWatchKey[] = "crescent.content_blocking_reload_watch";

// Kept on a page for as long as it lives: the number of the last request to reload it (a newer toggle makes every older request give up), and a count of its main-frame
// navigations (each start and each finish), which an old request compares so that it never reloads a document it was not made for.
class ReloadWatch : public base::SupportsUserData::Data, public content::WebContentsObserver {
 public:
  explicit ReloadWatch(content::WebContents* contents) : content::WebContentsObserver(contents) {}

  int NextGeneration() { return ++generation_; }

  ReloadPage Now() const {
    content::NavigationController& controller = web_contents()->GetController();
    ReloadPage page;
    page.generation = generation_;
    page.navigation = navigations_;
    if (content::NavigationEntry* entry = controller.GetLastCommittedEntry()) {
      page.entry_id = entry->GetUniqueID();
      page.committed_url = entry->GetURL().spec();
    }
    // A pending entry is a navigation that has not committed: another page on its way, or a reload already under way. Reload() would discard it.
    page.navigating = controller.GetPendingEntry() != nullptr;
    return page;
  }

 private:
  void DidStartNavigation(content::NavigationHandle* handle) override {
    if (handle->IsInPrimaryMainFrame()) ++navigations_;
  }
  void DidFinishNavigation(content::NavigationHandle* handle) override {
    if (handle->IsInPrimaryMainFrame()) ++navigations_;
  }

  int generation_ = 0;
  int navigations_ = 0;
};

ReloadWatch* WatchOf(content::WebContents* contents) {
  auto* watch = static_cast<ReloadWatch*>(contents->GetUserData(kReloadWatchKey));
  if (!watch) {
    auto created = std::make_unique<ReloadWatch>(contents);
    watch = created.get();
    contents->SetUserData(kReloadWatchKey, std::move(created));
  }
  return watch;
}

void LookForAcknowledgment(base::WeakPtr<content::WebContents> contents, base::WeakPtr<Profile> profile, ReloadPage request, base::TimeTicks started);

void AcknowledgmentRead(base::WeakPtr<content::WebContents> contents, base::WeakPtr<Profile> profile, ReloadPage request, base::TimeTicks started,
                        std::optional<ContentBlockingAck> ack) {
  if (!contents || !profile) return;
  // The acknowledgment that satisfies a request is one of the last write the browser made, whoever made it, not of the request's own.
  const std::optional<ContentBlockingWrite> latest = LastContentBlockingWrite(profile->GetOriginalProfile());
  const int waited_ms = static_cast<int>((base::TimeTicks::Now() - started).InMilliseconds());
  const ReloadStep step = NextReloadStep(request, WatchOf(contents.get())->Now(), latest ? latest->session : std::string(), latest ? latest->seq : 0,
                                         ack ? std::optional<std::string>(ack->session) : std::nullopt, ack ? std::optional<int>(ack->seq) : std::nullopt, waited_ms);
  switch (step) {
    case ReloadStep::kReload:
      contents->GetController().Reload(content::ReloadType::NORMAL, /*check_for_repost=*/true);
      return;
    case ReloadStep::kGiveUp:
      return;
    case ReloadStep::kWait:
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce(&LookForAcknowledgment, contents, profile, request, started), base::Milliseconds(kReloadPollMs));
      return;
  }
}

void LookForAcknowledgment(base::WeakPtr<content::WebContents> contents, base::WeakPtr<Profile> profile, ReloadPage request, base::TimeTicks started) {
  if (!contents || !profile) return;
  ReadContentBlockingAcknowledgment(profile->GetOriginalProfile(), base::BindOnce(&AcknowledgmentRead, contents, profile, request, started));
}

}  // namespace

void ReloadWhenBlockingApplied(content::WebContents* contents) {
  if (!contents) return;
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!profile) return;
  // The write the change just made (the mirror follows the preference at once); none means no blocker is loaded, so nothing was told and nothing is reloaded.
  if (!LastContentBlockingWrite(profile->GetOriginalProfile())) return;
  // This request replaces every older one for the page, and is for the document it shows now at the navigation count it has now.
  ReloadWatch* watch = WatchOf(contents);
  ReloadPage request = watch->Now();
  request.generation = watch->NextGeneration();
  LookForAcknowledgment(contents->GetWeakPtr(), profile->GetWeakPtr(), request, base::TimeTicks::Now());
}

bool CanToggleSiteBlocking(BrowserWindowInterface* browser) {
  auto* page = ActivePage(browser);
  return page && BlockingShieldShownFor(browser->GetProfile(), page->GetVisibleURL());
}

void ToggleSiteBlocking(BrowserWindowInterface* browser) {
  auto* page = ActivePage(browser);
  if (!page || !CanToggleSiteBlocking(browser)) return;
  Profile* profile = browser->GetProfile();
  const GURL url = page->GetVisibleURL();
  // The person asked for this, from the command bar.
  if (SetBlockingForSite(profile, url, !BlockingIsOffForSite(profile, url), BlockingActor::kUser) == SiteChange::kChanged) ReloadWhenBlockingApplied(page);
}

std::u16string SiteBlockingCommandName(BrowserWindowInterface* browser) {
  auto* page = ActivePage(browser);
  return SiteCommandTitle(page && BlockingIsOffForSite(browser->GetProfile(), page->GetVisibleURL()));
}

}  // namespace crescent
