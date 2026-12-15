// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <map>
#include <memory>
#include "base/functional/callback.h"
#include "base/scoped_observation.h"
#include "base/scoped_multi_source_observation.h"
#include "chrome/browser/profiles/profile_attributes_storage_observer.h"
#include "chrome/browser/profiles/profile_manager_observer.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "components/prefs/pref_change_registrar.h"
class ProfileAttributesStorage;
class ProfileManager;
namespace crescent {
std::u16string LocalProfileDisplayName(Profile* profile);
// Library and footer display metadata from multiple local Profiles. Observe
// every loaded Profile while leaving unloaded Profiles' services untouched.
// Callers coalesce the callback and rebuild asynchronously after notifications.
class LibraryProfileObserver : public ProfileAttributesStorageObserver,
                               public ProfileManagerObserver,
                               public ProfileObserver,
                               public BrowserCollectionObserver {
 public:
  explicit LibraryProfileObserver(base::RepeatingClosure changed);
  ~LibraryProfileObserver() override;
 private:
  void ObserveProfile(Profile* profile);
  void OnProfileAdded(Profile* profile) override;
  void OnProfileAdded(const base::FilePath&) override;
  void OnProfileWasRemoved(const base::FilePath&, const std::u16string&) override;
  void OnProfileNameChanged(const base::FilePath&, const std::u16string&) override;
  void OnProfileIsOmittedChanged(const base::FilePath&) override;  // an import published it, or it is being removed
  void OnProfileWillBeDestroyed(Profile* profile) override;
  void OnProfileManagerDestroying() override;
  void OnBrowserCreated(BrowserWindowInterface*) override;
  void OnBrowserClosed(BrowserWindowInterface*) override;
  base::RepeatingClosure changed_;
  std::map<Profile*,std::unique_ptr<PrefChangeRegistrar>> prefs_;
  PrefChangeRegistrar local_changes_;  // Local State: the Space row's order.
  base::ScopedObservation<ProfileManager,ProfileManagerObserver> manager_{this};
  base::ScopedObservation<ProfileAttributesStorage,ProfileAttributesStorageObserver> attributes_{this};
  base::ScopedMultiSourceObservation<Profile,ProfileObserver> profiles_{this};
  base::ScopedObservation<GlobalBrowserCollection,BrowserCollectionObserver> browsers_{this};
};
}
