// Copyright 2026 Crescent Authors. MIT License.
// The events of chrome.crescent, version 1 (v0.2 step 7, PR 15): `theme.onChanged`, `spaces.onChanged` and `spaces.onActiveChanged`. One per regular Profile, owned by the mods
// service (mods_service.h), which is also what keeps the engine these events ask about. An event goes only to extensions the gate would let call the method of the same name
// (the mod is on, holds the permission), so a mod that may not read Spaces never learns that they changed, and neither does an extension loaded by hand.
//
// Each event is told only when what a mod would read has changed: the look as `theme.get` gives it to each of the mod's pages and to its service worker (ThemeChangedFor; the event has no argument, each page asks `theme.get()`), the list as `spaces.list` gives
// it, and a window's active Space as `spaces.getActive` gives it (a draft Space, which the Create a Space panel makes, is reported as the Space it replaced: ActiveSpaceMemory).
// What each is judged against is taken at once when the first mod that could be told appears (OnModsChanged), so a change that comes a moment later is told, not taken as
// what was there. Chromium has no notification of "this window's active Space changed" (it is a property of the window, kept by workspace_commands), so the tab
// strips of every window are watched: a Space switch activates a tab of the Space (or opens one), which is a change of selection, and the look's own notification covers a switch
// to a Space that looks different. Both only ask for a check, made once on the next turn of the message loop, which reads the active Space of every window and tells what changed.
//
// Not for Windows (there is no mods service there). UI thread.
#ifndef CRESCENT_MOD_API_EVENTS_H_
#define CRESCENT_MOD_API_EVENTS_H_

#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/values.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "components/prefs/pref_change_registrar.h"
#include "crescent/mod_api_methods.h"
#include <native/core/config/mod_api_gate.h>

class Profile;

namespace extensions {
class Extension;
}  // namespace extensions

namespace content {
class WebContents;
}

namespace crescent {

class ModsEngine;

class ModApiEvents : public TabStripModelObserver, public BrowserCollectionObserver {
 public:
  // `profile` is the original Profile; `engine` is its mods engine and outlives this.
  ModApiEvents(Profile* profile, const ModsEngine* engine);
  ModApiEvents(const ModApiEvents&) = delete;
  ModApiEvents& operator=(const ModApiEvents&) = delete;
  ~ModApiEvents() override;

  // TabStripModelObserver:
  void OnTabStripModelChanged(TabStripModel* tab_strip_model, const TabStripModelChange& change, const TabStripSelectionChange& selection) override;

  // BrowserCollectionObserver: a window is watched from its start to its end.
  void OnBrowserCreated(BrowserWindowInterface* browser) override;
  void OnBrowserClosed(BrowserWindowInterface* browser) override;

  // Sends `event` ("crescent.spaces.onChanged") with `args` to the extensions the gate allows it to (those that listen: the router says).
  void Dispatch(const std::string& event, base::ListValue args);
  // Looks at the look, the list and the windows' Spaces, and sends what changed. With no state taken yet it only takes it.
  void Check();
  // Asks for a check on the next turn of the message loop (once, however many ask).
  void ScheduleCheck();
  // An extension was loaded or enabled: when this is the first mod that could be told, what there is now is taken at once as what changes are told against (before any change
  // that follows can be seen), and a check is asked for.
  void OnModsChanged();
  // An extension was unloaded: it was turned off, changed or removed. What it sent to pages is dropped in this call.
  void OnModGone(const extensions::Extension& extension);
  // `theme.get()` gave `look` to the page `sender` of the extension `id` (null for its service worker): a change is told against that.
  void NoteTheme(const std::string& id, content::WebContents* sender, const base::DictValue& look);

 private:
  void LookChanged(const base::FilePath& profile_path, const std::string& space);
  void SystemChanged(bool);
  bool HasPossibleRecipients() const;
  // Reads everything; tells what changed when `tell`, and only takes it as the state when not.
  void Look(bool tell);
  void CheckTheme(const std::vector<std::pair<std::string, config::ModApiCaller>>& callers, bool tell);
  void CheckSpaces(bool tell);
  void CheckActiveSpaces(bool tell);
  void ResetState();
  // ---- pages ----
  // Tells the page service which mods are on, and hears from it when a page is shown.
  void UpdatePages();
  void PageShown(const std::string& page, const std::set<std::string>& mods);
  // ---- widgets ----
  void WidgetClicked(const std::string& extension_id, const std::string& widget_id);
  // The pages of the extension `id` that are open and the look each shows, and for an extension with a service worker the look of the Profile (the worker has no page).
  std::vector<ThemeContext> ThemeContextsOf(const std::string& id) const;
  void DispatchTo(const std::string& id, const std::string& event, base::ListValue args);

  raw_ptr<Profile> profile_;
  raw_ptr<const ModsEngine> engine_;
  bool check_scheduled_ = false;
  // Whether the state below is of some moment (taken by Look(false) or by a check); false when no mod could be told.
  bool has_state_ = false;
  // The look each page of each extension was last told or read: extension id, then page.
  std::map<std::string, std::map<std::string, base::DictValue>> last_theme_;
  std::optional<base::ListValue> last_spaces_;
  // The active Space last seen of each normal window (its number); a window that has none is not in it.
  std::optional<std::map<int, std::string>> last_active_;
  PrefChangeRegistrar registry_;
  base::CallbackListSubscription look_changed_;
  base::CallbackListSubscription system_changed_;
  base::CallbackListSubscription pages_shown_;
  base::CallbackListSubscription widget_clicked_;
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> browsers_{this};
  base::WeakPtrFactory<ModApiEvents> weak_factory_{this};
};

}  // namespace crescent

#endif  // CRESCENT_MOD_API_EVENTS_H_
