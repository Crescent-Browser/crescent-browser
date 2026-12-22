// Copyright 2026 Crescent Authors. MIT License.
// The SuperBoost service (v0.2 step 6, PR 5): one per regular Profile (a Private or Guest Profile has none, so a boost never touches one). It owns the SuperBoost engine
// (superboost_engine.h) and connects it to Chromium: the built-in "Crescent SuperBoost" extension (loaded by ComponentLoader, 0016-superboost-css.patch), that extension's
// script loader, and the config service's signal that superboosts/ changed. When the extension has loaded it sets the extension's per-extension user-scripts switch (a
// component extension has no page to flip it on) and hands the engine its loader; when it unloads the engine forgets what it had registered. What the tabs do with the
// result is superboost_tabs.h.
#ifndef CRESCENT_SUPERBOOST_SERVICE_H_
#define CRESCENT_SUPERBOOST_SERVICE_H_

#include <memory>
#include <string>

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "chrome/browser/profiles/profile_keyed_service_factory.h"
#include "components/keyed_service/core/keyed_service.h"
#include "crescent/superboost_engine.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/extension_registry_observer.h"

class Profile;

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

  // extensions::ExtensionRegistryObserver:
  void OnExtensionLoaded(content::BrowserContext* browser_context, const extensions::Extension* extension) override;
  void OnExtensionUnloaded(content::BrowserContext* browser_context, const extensions::Extension* extension, extensions::UnloadedExtensionReason reason) override;
  void OnShutdown(extensions::ExtensionRegistry* registry) override;

  // KeyedService:
  void Shutdown() override;

 private:
  class LoaderAdapter;

  void OnExtensionsReady();
  void Attach();
  void Detach();

  raw_ptr<Profile> profile_;
  raw_ptr<extensions::ExtensionRegistry> registry_;
  std::unique_ptr<SuperBoostEngine> engine_;
  std::unique_ptr<LoaderAdapter> loader_;
  base::ScopedObservation<extensions::ExtensionRegistry, extensions::ExtensionRegistryObserver> registry_observation_{this};
  base::CallbackListSubscription config_subscription_;
  base::WeakPtrFactory<SuperBoostService> weak_factory_{this};
};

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
  std::unique_ptr<KeyedService> BuildServiceInstanceForBrowserContext(content::BrowserContext* context) const override;
  bool ServiceIsCreatedWithBrowserContext() const override;
  bool ServiceIsNULLWhileTesting() const override;
};

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_SERVICE_H_
