// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/library_profile_observer.h"
#include "crescent/folder_registry.h"
#include "crescent/link_file_routes.h"
#include "crescent/space_icon_policy.h"
#include "crescent/space_row.h"
#include "crescent/tab_appearance.h"
#include "crescent/workspace_prefs.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/common/pref_names.h"
namespace crescent {
std::map<base::FilePath,size_t>& UnloadedSpaceCounts() {
 static base::NoDestructor<std::map<base::FilePath,size_t>> counts;
 return *counts;
}
std::u16string LocalProfileDisplayName(Profile* profile) {
 if(auto* manager=g_browser_process->profile_manager())
  if(auto* entry=manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath()))
   return entry->GetLocalProfileName();
 return base::UTF8ToUTF16(profile->GetPrefs()->GetString(prefs::kProfileName));
}

std::string LinkRouteProfileName(Profile* profile) { return LinkRouteProfileName(LocalProfileDisplayName(profile)); }

LibraryProfileObserver::LibraryProfileObserver(base::RepeatingClosure changed)
    : changed_(std::move(changed)) {
 if(auto* manager=g_browser_process->profile_manager()) {
  manager_.Observe(manager);
  attributes_.Observe(&manager->GetProfileAttributesStorage());
  for(auto* profile:manager->GetLoadedProfiles()) ObserveProfile(profile);
 }
 if(auto* browsers=GlobalBrowserCollection::GetInstance()) browsers_.Observe(browsers);
 // The order of the whole Space row is kept in Local State: every footer and
 // the Spaces page follows a change made from any window.
 if(PrefService* local=g_browser_process->local_state(); local && local->FindPreference(kSpaceRowOrderPref)) {
  local_changes_.Init(local);
  local_changes_.Add(kSpaceRowOrderPref,changed_);
 }
}
LibraryProfileObserver::~LibraryProfileObserver()=default;
void LibraryProfileObserver::ObserveProfile(Profile* profile) {
 if(!profile || !profile->IsRegularProfile() || prefs_.contains(profile)) return;
 auto changes=std::make_unique<PrefChangeRegistrar>();changes->Init(profile->GetPrefs());
 for(const char* key:{kWorkspaceRegistryPref,kSidebarFoldersPref,kProfileEmojiPref,kFavoriteColumnsPref,kDimUnloadedPref,kTabScalePref,kTabSpacingPref,prefs::kProfileName})
  if(profile->GetPrefs()->FindPreference(key)) changes->Add(key,changed_);
 profiles_.AddObservation(profile);prefs_.emplace(profile,std::move(changes));
}
void LibraryProfileObserver::OnProfileAdded(Profile* profile) {ObserveProfile(profile);changed_.Run();}
void LibraryProfileObserver::OnProfileAdded(const base::FilePath&) {changed_.Run();}
void LibraryProfileObserver::OnProfileWasRemoved(const base::FilePath& path,const std::u16string&) {
 // A Profile removed for good takes its places in the row with it.
 ForgetSpaceRowProfile(path);
 changed_.Run();
}
void LibraryProfileObserver::OnProfileNameChanged(const base::FilePath&,const std::u16string&) {changed_.Run();}
void LibraryProfileObserver::OnProfileIsOmittedChanged(const base::FilePath&) {changed_.Run();}
void LibraryProfileObserver::OnProfileWillBeDestroyed(Profile* profile) {
 prefs_.erase(profile);profiles_.RemoveObservation(profile);changed_.Run();
}
void LibraryProfileObserver::OnProfileManagerDestroying() {
 prefs_.clear();profiles_.RemoveAllObservations();attributes_.Reset();manager_.Reset();local_changes_.Reset();
}
void LibraryProfileObserver::OnBrowserCreated(BrowserWindowInterface*) {changed_.Run();}
void LibraryProfileObserver::OnBrowserClosed(BrowserWindowInterface*) {changed_.Run();}
}
