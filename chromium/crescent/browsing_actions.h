// Copyright 2026 Crescent Authors. MIT License.
// What a script or a mod reads of a Profile's tabs, pins and folders, and the two ways it changes tabs that the sidebar has no one function for (v0.2 step 7, PR 16). One
// implementation for the control channel (control_browser.cc, macOS and Linux) and for chrome.crescent (mod_api_backend.cc), so that neither can read or act differently from the
// other. Compiled into //chrome/browser/ui/views/frame:browser_view by 0006-sidebar-and-window-views.patch, beside the sidebar's own functions it calls; declared in
// //crescent:sidebar_commands. No type of the control channel's core is used: that core is not built where there is no channel. UI thread.
//
// Who is changing is the caller's to say: each change is made under its own ScopedChangeOrigin (change_origin.h).
#ifndef CRESCENT_BROWSING_ACTIONS_H_
#define CRESCENT_BROWSING_ACTIONS_H_

#include <string>
#include <vector>

#include "base/functional/function_ref.h"
#include "base/memory/weak_ptr.h"

class BrowserWindowInterface;
class GURL;
class Profile;

namespace content {
class NavigationHandle;
class WebContents;
}

namespace tabs {
class TabInterface;
}

namespace crescent {

// A window a script or a mod may name or be asked in: a normal one that is not closing. It says nothing of Private windows or Profiles, which are the caller's to leave out.
bool IsOpenNormalWindow(BrowserWindowInterface* browser);
// Whether the tab has a row of its own: not a Space's empty state, and not a pin that is being removed.
bool IsListedTab(tabs::TabInterface* tab);
// Whether the tab's page is loaded: not unloaded, asleep or discarded.
bool IsLoadedTab(tabs::TabInterface* tab);
// One id for the panes of one split view; empty outside a split.
std::string SplitOf(tabs::TabInterface* tab);

// A pin of the Profile, whether or not a window holds it.
struct BrowsingPin {
  BrowsingPin();
  BrowsingPin(const BrowsingPin&);
  BrowsingPin& operator=(const BrowsingPin&);
  BrowsingPin(BrowsingPin&&);
  BrowsingPin& operator=(BrowsingPin&&);
  ~BrowsingPin();
  std::string id;
  std::string space;  // empty for a Favorite
  std::string folder;
  std::string split;
  std::string url;    // the pin's saved address, without a user name or password
  std::string title;  // the page's
  std::string name;   // what the person called it; empty for the page's title
  // Only what is saved with the pin, never what its page shows now: the saved address (empty when it has none) and the title kept for that address (empty when none).
  std::string saved_url;
  std::string saved_title;
  bool favorite = false;
  bool loaded = false;
};

struct BrowsingFolder {
  BrowsingFolder();
  BrowsingFolder(const BrowsingFolder&);
  BrowsingFolder& operator=(const BrowsingFolder&);
  BrowsingFolder(BrowsingFolder&&);
  BrowsingFolder& operator=(BrowsingFolder&&);
  ~BrowsingFolder();
  std::string id;
  std::string name;
  std::string space;
  std::string parent;  // empty at the top of its Space
  // The name is a page's text: a Live Folder still called what its feed's title was.
  bool name_from_page = false;
};

struct ProfileOrganization {
  ProfileOrganization();
  ProfileOrganization(const ProfileOrganization&);
  ProfileOrganization& operator=(const ProfileOrganization&);
  ProfileOrganization(ProfileOrganization&&);
  ProfileOrganization& operator=(ProfileOrganization&&);
  ~ProfileOrganization();
  std::vector<BrowsingPin> pins;        // in the sidebar's order
  std::vector<BrowsingFolder> folders;  // siblings in the sidebar's order
};

// The pins of `profile` and the folders of the Spaces `spaces`, in the sidebar's order. `windows` are the Profile's normal windows, the most recently used first.
ProfileOrganization ReadProfileOrganization(Profile* profile, const std::vector<BrowserWindowInterface*>& windows, const std::vector<std::string>& spaces);

// A new tab at `address` (http, https or about:blank) at the top of Today of `browser`, in the Space `space` (empty: the one the window shows). It is selected only once its load
// has started, when `activate` or when the window is new (`new_window`: it has no other tab), so that a failure leaves what is selected. Null when the browser would not start
// loading the address, and then no tab is left. `stays` is run once the tab is known to stay, before it is selected and the Spaces are refreshed. `navigation` (may be null)
// is given the navigation, which may be gone by the time it is looked at.
content::WebContents* OpenScriptTab(BrowserWindowInterface* browser, const GURL& address, const std::string& space, bool new_window,
                                    bool activate,
                                    base::FunctionRef<void()> stays,
                                    base::WeakPtr<content::NavigationHandle>* navigation);

// Puts the tabs `tabs` of `browser`, given in the order its strip holds them, in the Space `space`, as one move. A pin stays a pin and goes into `folder` (empty: the top of the
// Space). A Today tab is pinned there too with `pin`, else it stays in Today. None may be a Favorite, a pane of a split view, in a tab group or a Live Folder's item. With
// `carry_now` the pins are written out before this returns, for every Profile (as the control channel does); without it the browser does that by itself a moment
// later (a mod's change must not touch another Profile). Returns the archive ids now there.
std::vector<std::string> MoveScriptTabs(BrowserWindowInterface* browser,
                                        const std::vector<tabs::TabInterface*>& tabs,
                                        const std::string& space,
                                        const std::string& folder,
                                        bool pin,
                                        bool carry_now);

}  // namespace crescent

#endif  // CRESCENT_BROWSING_ACTIONS_H_
