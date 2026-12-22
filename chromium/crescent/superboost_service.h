// Copyright 2026 Crescent Authors. MIT License.
// The SuperBoost service (v0.2 step 6, PR 5): one per regular Profile (a Private or Guest Profile has none, so a boost never touches one). It owns the SuperBoost engine
// (superboost_engine.h) and connects it to Chromium: the built-in "Crescent SuperBoost" extension (loaded by ComponentLoader, 0016-superboost-css.patch), that extension's
// script loader, and the config service's signal that superboosts/ changed. When the extension has loaded it sets the extension's per-extension user-scripts switch (a
// component extension has no page to flip it on) and hands the engine its loader; when it unloads the engine forgets what it had registered. What the tabs do with the
// result is superboost_tabs.h.
//
// Scripts (PR 10). The Scripts switch of each boost is kept in this Profile's preferences, never in the config folder; the service gives the engine that record and
// safe mode (superboost_script_policy.h), and writes it for the person's click and for their approval of a boost as code from elsewhere.
#ifndef CRESCENT_SUPERBOOST_SERVICE_H_
#define CRESCENT_SUPERBOOST_SERVICE_H_

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <optional>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "chrome/browser/profiles/profile_keyed_service_factory.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/keyed_service/core/keyed_service.h"
#include "crescent/superboost_engine.h"
#include "crescent/superboost_policy.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_registry_observer.h"

class Profile;
namespace user_prefs {
class PrefRegistrySyncable;
}
namespace content {
class RenderFrameHost;
class WebContents;
}

namespace crescent {

class SuperBoostService : public KeyedService, public extensions::ExtensionRegistryObserver {
 public:
  explicit SuperBoostService(Profile* profile);
  SuperBoostService(const SuperBoostService&) = delete;
  SuperBoostService& operator=(const SuperBoostService&) = delete;
  ~SuperBoostService() override;

  // The service of a regular Profile; null for any other.
  static SuperBoostService* Get(Profile* profile);

  // Never null while the service lives. It reads nothing until Chromium's extension system is ready.
  SuperBoostEngine* engine() { return engine_.get(); }

  // Whether the SuperBoost extension is loaded and enabled in this Profile, with its script switch on.
  bool extension_attached() const { return loader_ != nullptr; }

  // The Scripts switch, for the person's click in Crescent's own window and for nothing else. Turning it on takes `seen` (SuperBoostScriptSeen of what the person
  // was shown) and refuses when the boost is not that any more; turning it off always works.
  bool SetScriptsOn(const std::string& id, bool on, const std::string& seen);
  // The record for a boost the person has just approved as code from elsewhere, from the approved bytes of its boost.toml and script.js.
  // `off_mark` is ScriptsOffMark(id) at the click that approved: a switch off since then wins, and nothing is recorded.
  void ApproveScriptsFromElsewhere(const std::string& id, const std::optional<std::string>& toml, const std::optional<std::string>& script, int off_mark);
  int ScriptsOffMark(const std::string& id) const;
  // The permissions a call from the user script world `world_id` in `frame` has: none when that boost does not run in that frame, or the world is of an earlier
  // version of it (superboost_script_policy.h).
  std::optional<std::vector<std::string>> PermissionsFor(content::RenderFrameHost* frame, const std::string& world_id);
  bool WorldIsOld(const std::string& world_id) const;
  // The boosts' commands for the page `contents` shows.
  std::vector<SuperBoostCommandRow> CommandsFor(content::WebContents* contents);

  // extensions::ExtensionRegistryObserver:
  void OnExtensionLoaded(content::BrowserContext* browser_context, const extensions::Extension* extension) override;
  void OnExtensionUnloaded(content::BrowserContext* browser_context, const extensions::Extension* extension, extensions::UnloadedExtensionReason reason) override;
  void OnShutdown(extensions::ExtensionRegistry* registry) override;

  // KeyedService:
  void Shutdown() override;

 private:
  class LoaderAdapter;

  void OnExtensionsReady();
  void PushScriptGate();
  void ForgetScripts(const std::vector<std::string>& ids);
  void Attach();
  void Detach();

  raw_ptr<Profile> profile_;
  raw_ptr<extensions::ExtensionRegistry> registry_;
  std::unique_ptr<SuperBoostEngine> engine_;
  std::unique_ptr<LoaderAdapter> loader_;
  base::ScopedObservation<extensions::ExtensionRegistry, extensions::ExtensionRegistryObserver> registry_observation_{this};
  base::CallbackListSubscription config_subscription_;
  std::map<std::string, int> off_marks_;  // how often each boost's switch was turned off by the person
  PrefChangeRegistrar prefs_;
  base::WeakPtrFactory<SuperBoostService> weak_factory_{this};
};

// Whether `frame` of `contents` holds a document the SuperBoost acts on: a regular Profile; the frame belongs to the page that is shown (not one in the back-forward cache, a
// prerender or a fenced frame) and is live; and SuperBoostDocumentEligible says yes to its address, its main frame's kind of document and whether either is an error page
// or a source view. The tabs ask it before they add to a frame (they take a stylesheet off one it refuses), and the button, the popover and the command ask it of the main frame.
bool SuperBoostMayAct(content::WebContents* contents, content::RenderFrameHost* frame);

// SuperBoostMayAct for a script and its calls. A frame inside the page is judged by its own document, not the page's: the browser knows only the page's type, and the
// script looks at its own document's before it runs (superboost_shim.h, SuperBoostGuardedCode).
bool SuperBoostScriptMayAct(content::WebContents* contents, content::RenderFrameHost* frame);

// The boosts that are for the page `contents` shows (superboost_policy.h SuperBoostRows): empty for a page no boost is for, one SuperBoostMayAct refuses, a Profile with
// no service (a Private or Guest window) and a null page. The page is its last committed address.
std::vector<SuperBoostRow> SuperBoostRowsForPage(Profile* profile, content::WebContents* contents);

class SuperBoostServiceFactory : public ProfileKeyedServiceFactory {
 public:
  // Null for a Profile that has no service (every one that is not regular).
  static SuperBoostService* GetForProfile(Profile* profile);
  static SuperBoostServiceFactory* GetInstance();

  SuperBoostServiceFactory(const SuperBoostServiceFactory&) = delete;
  SuperBoostServiceFactory& operator=(const SuperBoostServiceFactory&) = delete;

 private:
  friend class base::NoDestructor<SuperBoostServiceFactory>;
  SuperBoostServiceFactory();
  ~SuperBoostServiceFactory() override;

  // BrowserContextKeyedServiceFactory:
  void RegisterProfilePrefs(user_prefs::PrefRegistrySyncable* registry) override;
  std::unique_ptr<KeyedService> BuildServiceInstanceForBrowserContext(content::BrowserContext* context) const override;
  bool ServiceIsCreatedWithBrowserContext() const override;
  bool ServiceIsNULLWhileTesting() const override;
};

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_SERVICE_H_
