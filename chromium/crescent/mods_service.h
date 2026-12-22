// Copyright 2026 Crescent Authors. MIT License.
// The mods service (v0.2 step 7, PR 13): one per regular Profile (a Private or Guest Profile has none, so it never loads a mod). It wires the mods engine
// (mods_engine.h) to Chromium: the Profile's preferences, Chromium's extension registry and the unpacked-extension installer, and the config service's signal that mods/
// changed. Everything that decides is in the engine and in native/core/config/mods_state.h.
//
// Mods are POSIX only for now: on Windows the factory makes no service.
#ifndef CRESCENT_MODS_SERVICE_H_
#define CRESCENT_MODS_SERVICE_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/profile_keyed_service_factory.h"
#include "components/keyed_service/core/keyed_service.h"
#if !BUILDFLAG(IS_WIN)
#include "crescent/mods_engine.h"
#endif
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_registry_observer.h"

class Profile;

namespace crescent {

class ModsService;
class ModsPolicyProvider;
class ModApiEvents;

namespace config {
class ModActionLimit;
class ModRefusalLog;
}

#if !BUILDFLAG(IS_WIN)
class ModsService : public KeyedService, public ModsHost, public extensions::ExtensionRegistryObserver {
 public:
  explicit ModsService(Profile* profile);
  ModsService(const ModsService&) = delete;
  ModsService& operator=(const ModsService&) = delete;
  ~ModsService() override;

  // The service of a regular Profile; null for any other.
  static ModsService* Get(Profile* profile);

  // The mods that were on when this run first read mods/ (empty before that). For a panel that layout.toml opens at start.
  const std::vector<std::string>& mods_on_at_start() const { return on_at_start_; }
  bool start_noted() const { return start_noted_; }
  // When the first Profile of this run first read mods/: the browser's start, as far as mods go. None before.
  static std::optional<base::TimeTicks> FirstScanAt();
  // `changed` runs after a change of which mods are on in this Profile, until what this returns is dropped.
  base::CallbackListSubscription SubscribeToChanges(base::RepeatingClosure changed);
  // `changed` runs after a change of which mods run, for every Profile's service (mod_panels.cc, which this target cannot name).
  using PanelsChanged = void (*)(Profile* profile);
  static void SetPanelsChanged(PanelsChanged changed);

  // Null until Chromium's extension system is ready.
  ModsEngine* engine() { return engine_.get(); }
  const ModsEngine* engine() const { return engine_.get(); }
  // The refusals of chrome.crescent to the mods of this Profile (mod_api_gate.h), kept until the Profile is gone.
  config::ModRefusalLog* refusals() { return refusals_.get(); }
  // How often each mod of this Profile has acted through chrome.crescent (mod_api_refusals.h), so that one that loops is stopped.
  config::ModActionLimit* action_limit() { return action_limit_.get(); }
  // The same count for the questions about history (chrome.crescent.history), and the turn-ons (mod id and generation) the person has been asked about it for.
  config::ModActionLimit* history_limit() { return history_limit_.get(); }
  std::set<std::pair<std::string, uint64_t>>& history_asked() { return history_asked_; }
  // What tells the mods of changes; null before the extension system is ready and after Shutdown.
  ModApiEvents* api_events() { return api_events_.get(); }

  // ModsHost:
  Installed Find(const std::string& extension_id) override;
  void Load(const base::FilePath& path, LoadDone done) override;
  void Enable(const std::string& extension_id) override;
  void Disable(const std::string& extension_id) override;
  void Uninstall(const std::string& extension_id) override;
  std::vector<std::string> StoredGrants(const std::string& extension_id) override;

  // extensions::ExtensionRegistryObserver:
  void OnExtensionLoaded(content::BrowserContext* browser_context, const extensions::Extension* extension) override;
  void OnExtensionUnloaded(content::BrowserContext* browser_context, const extensions::Extension* extension, extensions::UnloadedExtensionReason reason) override;
  void OnExtensionEnabled(content::BrowserContext* browser_context, const extensions::Extension* extension) override;
  void OnExtensionReloaded(content::BrowserContext* browser_context, const extensions::Extension* extension) override;
  void OnExtensionUninstalled(content::BrowserContext* browser_context, const extensions::Extension* extension, extensions::UninstallReason reason) override;
  void OnShutdown(extensions::ExtensionRegistry* registry) override;

  // KeyedService:
  void Shutdown() override;

 private:
  void OnExtensionsReady();
  // The start page addresses of the mods that run, for the start page slot (crescent/start_slot.h). `without` is an extension that is being unloaded.
  void PublishStartPages(const std::string& without);
  std::string DisabledBecause(const std::string& extension_id) const;
  void OnModsChanged();
  void OnEngineChanged();
  // config-status.json's `mods`: the engine's statuses and the last refusals, written a moment after they change (a mod that is refused in a loop writes once a second).
  void StatusLater();
  void PublishStatus();
  void OnInstallerDone(LoadDone done, const extensions::Extension* extension, const base::FilePath& path, const std::u16string& error);

  raw_ptr<Profile> profile_;
  raw_ptr<extensions::ExtensionRegistry> registry_;
  std::unique_ptr<ModsEngine> engine_;
  std::unique_ptr<config::ModRefusalLog> refusals_;
  std::unique_ptr<config::ModActionLimit> action_limit_;
  std::unique_ptr<config::ModActionLimit> history_limit_;
  std::set<std::pair<std::string, uint64_t>> history_asked_;
  // Crescent's management-policy provider: what Chromium asks where it acts (mods_service.cc). Registered in Chromium's ManagementPolicy once the extension system is ready.
  std::unique_ptr<ModsPolicyProvider> provider_;
  // The events of chrome.crescent (mod_api_events.h): they ask the engine whether an extension is a mod that is on, so they are made after it and end before it.
  std::unique_ptr<ModApiEvents> api_events_;
  base::ScopedObservation<extensions::ExtensionRegistry, extensions::ExtensionRegistryObserver> registry_observation_{this};
  base::CallbackListSubscription mods_subscription_;
  base::CallbackListSubscription engine_subscription_;
  base::OneShotTimer status_timer_;
  std::vector<std::string> on_at_start_;
  bool start_noted_ = false;
  // The lines the mods show in the sidebar, which change often: config-status.json follows them at most every five seconds.
  base::OneShotTimer widgets_status_timer_;
  base::CallbackListSubscription widgets_subscription_;
  base::CallbackListSubscription layout_subscription_;
  void WidgetsStatusLater();
  base::WeakPtrFactory<ModsService> weak_factory_{this};
};
#endif  // !BUILDFLAG(IS_WIN)

class ModsServiceFactory : public ProfileKeyedServiceFactory {
 public:
  // Null for a Profile that has no mods service (every one that is not regular, and every one on Windows).
  static ModsService* GetForProfile(Profile* profile);
  static ModsServiceFactory* GetInstance();

  ModsServiceFactory(const ModsServiceFactory&) = delete;
  ModsServiceFactory& operator=(const ModsServiceFactory&) = delete;

 private:
  friend class base::NoDestructor<ModsServiceFactory>;
  ModsServiceFactory();
  ~ModsServiceFactory() override;

  // BrowserContextKeyedServiceFactory:
  std::unique_ptr<KeyedService> BuildServiceInstanceForBrowserContext(content::BrowserContext* context) const override;
  bool ServiceIsCreatedWithBrowserContext() const override;
  bool ServiceIsNULLWhileTesting() const override;
  void RegisterProfilePrefs(user_prefs::PrefRegistrySyncable* registry) override;
};

}  // namespace crescent

#endif  // CRESCENT_MODS_SERVICE_H_
