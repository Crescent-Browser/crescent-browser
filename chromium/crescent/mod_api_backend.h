// Copyright 2026 Crescent Authors. MIT License.
// What chrome.crescent reads of the browser (v0.2 step 7, PR 15): the same functions Crescent's own windows use, so what a mod is told cannot differ from what the person sees.
// The look is the one Crescent's pages draw with (theme_vars_policy.h, ThemeVariablesDict), and the Spaces and each window's active Space come from the registry and from
// ActiveSpace (workspace_commands.h). The questions and what is made of the answers are in mod_api_methods.h.
#ifndef CRESCENT_MOD_API_BACKEND_H_
#define CRESCENT_MOD_API_BACKEND_H_

#include <string>

#include "base/memory/raw_ptr.h"
#include "base/values.h"
#include "crescent/mod_api_methods.h"

class BrowserWindowInterface;
class Profile;

namespace content {
class WebContents;
}

namespace crescent {

class BrowserModApiBackend : public ModApiBackend {
 public:
  // `profile` is the Profile the call is in. `sender` is the page the call comes from (null for a service worker, which has no page): the look it is given is the one that page
  // shows (ThemeFor).
  BrowserModApiBackend(Profile* profile, content::WebContents* sender);
  BrowserModApiBackend(const BrowserModApiBackend&) = delete;
  BrowserModApiBackend& operator=(const BrowserModApiBackend&) = delete;
  ~BrowserModApiBackend() override;

  // ModApiBackend:
  base::DictValue ThemeGet() override;
  base::ListValue SpacesList() override;
  ActiveSpaceAnswer SpacesGetActive(int window_id) override;

  // The same answers for the event router, which has no call to answer.
  // The look the page `contents` shows: that of its tab's Space, or for a page that is no tab (a side panel) of its window's active Space (the same resolver Crescent's own pages
  // use, ThemeTokensForContents). A page whose window is not known, and a caller with no page, get the look of the Profile (ThemeNow).
  static base::DictValue ThemeFor(Profile* profile, content::WebContents* contents);
  // The look of the Profile: that of the Space of the regular window of the Profile used last. A Private window in front changes nothing of it.
  static base::DictValue ThemeNow(Profile* profile);
  // The window the page `contents` is in: for a tab or popup its window, for a side panel the window it is open in. Null when there is none.
  static BrowserWindowInterface* WindowOf(content::WebContents* contents);
  // A window a script may see (ModApiWindowListed): a normal, open window of this Profile, never a Private or Guest one.
  static bool IsListedWindow(BrowserWindowInterface* browser, Profile* profile);
  static base::ListValue SpacesNow(Profile* profile);
  // The Space `browser` is reported in (see ActiveSpaceMemory): its active Space, a draft being reported as the Space it replaced. "" for a window with no Spaces.
  static std::string ListedActiveSpaceOf(BrowserWindowInterface* browser);
  // A window that is gone.
  static void ForgetWindow(int window_id);

 private:
  raw_ptr<Profile> profile_;
  raw_ptr<content::WebContents> sender_;
};

}  // namespace crescent

#endif  // CRESCENT_MOD_API_BACKEND_H_
