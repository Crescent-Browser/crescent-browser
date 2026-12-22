// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_backend.h"

#include <string>
#include <vector>

#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "base/no_destructor.h"
#include "components/sessions/content/session_tab_helper.h"
#include "content/public/browser/web_contents.h"
#include "crescent/theme_vars_handler.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/core/session_id.h"
#include "crescent/prism_views.h"
#include "crescent/theme_vars_policy.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"

namespace crescent {

namespace {

// What was last reported for each window, for the draft rule (ActiveSpaceMemory). One for the browser: window numbers are unique across Profiles. UI thread.
ActiveSpaceMemory& Memory() {
  static base::NoDestructor<ActiveSpaceMemory> memory;
  return *memory;
}

ModApiWindowFacts FactsOf(BrowserWindowInterface* browser, Profile* original) {
  ModApiWindowFacts facts;
  facts.in_this_profile = browser->GetProfile()->GetOriginalProfile() == original;
  facts.off_the_record = browser->GetProfile()->IsOffTheRecord();
  facts.normal_type = browser->GetType() == BrowserWindowInterface::TYPE_NORMAL;
  facts.delete_scheduled = browser->IsDeleteScheduled();
  facts.closing_all = browser->GetTabStripModel()->closing_all();
  return facts;
}

}  // namespace

BrowserModApiBackend::BrowserModApiBackend(Profile* profile, content::WebContents* sender) : profile_(profile->GetOriginalProfile()), sender_(sender) {}

BrowserModApiBackend::~BrowserModApiBackend() = default;

// static
bool BrowserModApiBackend::IsListedWindow(BrowserWindowInterface* browser, Profile* profile) {
  return ModApiWindowListed(FactsOf(browser, profile->GetOriginalProfile()));
}

// static
base::DictValue BrowserModApiBackend::ThemeNow(Profile* profile) {
  Profile* original = profile->GetOriginalProfile();
  // The Space of the regular window of this Profile used last. Not the Space Crescent's own windows record as shown: a Private window being activated sets that
  // one to none, and a script must not be told of it.
  std::vector<BrowserWindowInterface*> windows;
  std::vector<ModApiWindowFacts> facts;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    windows.push_back(browser);
    facts.push_back(FactsOf(browser, original));
    return true;
  });
  const int first = FirstListedWindow(facts);
  const std::string space = first < 0 ? std::string() : ActiveSpace(windows[static_cast<size_t>(first)]);
  return ThemeVariablesDict(SpaceThemeTokens(original, space));
}

// static
base::ListValue BrowserModApiBackend::SpacesNow(Profile* profile) {
  Profile* original = profile->GetOriginalProfile();
  return SpacesListValue(original->GetPrefs()->GetDict(kWorkspaceRegistryPref), original->GetPath().BaseName().AsUTF8Unsafe());
}

// static
BrowserWindowInterface* BrowserModApiBackend::WindowOf(content::WebContents* contents) {
  // As Chromium answers the page's own chrome.windows.getCurrent(): also for a side panel, which is no tab.
  if (BrowserWindowInterface* host = WindowOfExtensionPage(contents)) return host;
  // A tab, or a popup: the number Chromium keeps for the window that holds it, which is also what chrome.windows gives.
  const SessionID window_id = sessions::SessionTabHelper::IdForWindowContainingTab(contents);
  return window_id.is_valid() ? BrowserWindowInterface::FromSessionID(window_id) : nullptr;
}

// static
base::DictValue BrowserModApiBackend::ThemeFor(Profile* profile, content::WebContents* contents) {
  if (!contents) return ThemeNow(profile);
  BrowserWindowInterface* owner = WindowOf(contents);
  // A page with no window found is told what the Profile shows, not the look of a Private window's Space.
  if (!owner) return ThemeNow(profile);
  return ThemeVariablesDict(ThemeTokensForContents(contents, owner));
}

// static
std::string BrowserModApiBackend::ListedActiveSpaceOf(BrowserWindowInterface* browser) {
  if (!CanUseSpaces(browser)) {
    Memory().Forget(browser->GetSessionID().id());
    return std::string();
  }
  Profile* profile = browser->GetProfile();
  return Memory().Resolve(profile->GetPrefs()->GetDict(kWorkspaceRegistryPref), browser->GetSessionID().id(), ActiveSpace(browser));
}

// static
void BrowserModApiBackend::ForgetWindow(int window_id) { Memory().Forget(window_id); }

base::DictValue BrowserModApiBackend::ThemeGet() { return ThemeFor(profile_, sender_); }

base::ListValue BrowserModApiBackend::SpacesList() { return SpacesNow(profile_); }

ModApiBackend::ActiveSpaceAnswer BrowserModApiBackend::SpacesGetActive(int window_id) {
  ActiveSpaceAnswer answer;
  BrowserWindowInterface* found = nullptr;
  // Most recently used first: the window a missing windowId means is the first listed one.
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    if (!IsListedWindow(browser, profile_)) return true;
    if (window_id != kModApiWindowIdCurrent && browser->GetSessionID().id() != window_id) return true;
    found = browser;
    return false;
  });
  if (!found) return answer;
  answer.space = ListedActiveSpaceOf(found);
  answer.kind = answer.space.empty() ? ActiveSpaceAnswer::Kind::kNoSpaces : ActiveSpaceAnswer::Kind::kSpace;
  return answer;
}

}  // namespace crescent
