// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/computer_word.h"
#include "crescent/subtle_scroll.h"
#include "crescent/removal_prefs.h"
#include "crescent/profile_handoff.h"
#include "crescent/cloud_account.h"
#include "crescent/profile_delete.h"
#include "crescent/themes.h"
#include "crescent/space_icon_policy.h"
#include "crescent/folder_registry.h"
#include "crescent/imported_state.h"
#include "build/build_config.h"
#include "crescent/import_review.h"
#include "crescent/import_review_view.h"
#include "crescent/browser_import.h"
#include "crescent/browser_import_files.h"
#include "crescent/import_sources.h"
#include "crescent/import_keychain.h"
#include "base/containers/span.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "ui/base/models/simple_combobox_model.h"
#include <algorithm>
#include <optional>
#include <set>
#include "crescent/import_persistence.h"
#include "crescent/window_pins.h"
#include "crescent/import_default_policy.h"
#include "crescent/import_in_place_gate.h"
#include "base/containers/flat_set.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/string_view_util.h"
#include "crypto/hash.h"
#include "base/task/cancelable_task_tracker.h"
#include "base/task/sequenced_task_runner.h"
#include "components/favicon_base/favicon_callback.h"
#include "components/favicon_base/favicon_types.h"
#include "base/memory/ref_counted.h"
#include "crescent/appearance.h"
#include "crescent/settings_actions.h"
#include "crescent/workspace_registry.h"
#include "chrome/browser/bookmarks/bookmark_model_factory.h"
#include "components/bookmarks/browser/bookmark_model.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/common/extension.h"
#include "extensions/common/manifest.h"
#include "crescent/browser_import_parser.mojom.h"
#include "crescent/workspace_commands.h"
#include "crescent/onboarding.h"
#include "crescent/page_icon.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/favicon/favicon_service_factory.h"
#include "chrome/browser/password_manager/factories/profile_password_store_factory.h"
#include "components/password_manager/core/browser/password_form.h"
#include "components/password_manager/core/browser/password_store/password_store_backend_error.h"
#include "components/password_manager/core/browser/password_store/password_store_consumer.h"
#include "components/password_manager/core/browser/password_store/password_store_interface.h"
#include "components/password_manager/core/browser/password_store/stored_credential.h"
#include "components/password_manager/core/browser/password_string.h"
#include "crescent/login_import.h"
#include "crescent/source_safe_storage.h"
#include "base/time/time.h"
#include "components/favicon/core/favicon_service.h"
#include "components/keyed_service/core/service_access_type.h"
#include "mojo/public/cpp/base/big_buffer.h"
#include "ui/gfx/codec/png_codec.h"
#include "crescent/workspace_prefs.h"
#include "crescent/crescent_export.h"
#include "crescent/import_icon_policy.h"
#include "crescent/site_icon_fetch.h"
#include "content/public/browser/storage_partition.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/callback_list.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/thread_pool.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/timer/timer.h"
#include "content/public/browser/service_process_host.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_avatar_icon_util.h"
#include "chrome/browser/profiles/profile_attributes_storage_observer.h"
#include "chrome/browser/profiles/keep_alive/scoped_profile_keep_alive.h"
#include "chrome/browser/profiles/keep_alive/profile_keep_alive_types.h"
#include "chrome/browser/profiles/profile_window.h"
#include "chrome/browser/ui/webui/profile_helper.h"
#include "chrome/browser/profiles/profile_metrics.h"
#include "ui/base/models/dialog_model.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "ui/views/widget/widget.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/select_file_policy/chrome_select_file_policy.h"
#include "chrome/common/pref_names.h"
#include "chrome/common/chrome_constants.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/prefs/pref_service.h"
#include "base/json/json_reader.h"
#include "ui/shell_dialogs/selected_file_info.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/simple_combobox_model.h"
#include "ui/shell_dialogs/select_file_dialog.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/button/checkbox.h"
#include "ui/views/controls/combobox/combobox.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/progress_bar.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/window/dialog_delegate.h"
#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <set>
#include <tuple>
#include <utility>
#include <string_view>

namespace crescent {
namespace {
// Registry lives in the initiating regular Profile, outside temporary target
// Profiles. Only a proven token/path mapping can be reused. No merge-by-name.
constexpr char kJobs[]="crescent.import_jobs";
// The sheet's steps for one source Profile, for its progress bar and the
// onboarding page (ImportProgressFor). One sheet runs at a time.
constexpr size_t kImportSteps=8;
std::map<std::string,ImportProgress>& Progress() {
  static base::NoDestructor<std::map<std::string,ImportProgress>> progress;
  return *progress;
}
// The sources each initiating Profile (by path) has brought something in from since the browser
// started, for the onboarding page: the sheet may import from a folder the page never previewed.
std::map<base::FilePath,std::set<std::string>>& ImportedSources() {
  static base::NoDestructor<std::map<base::FilePath,std::set<std::string>>> imported;
  return *imported;
}
// What became of each sheet the welcome page opened, by the run id it gave that sheet (ImportRunFor), and those
// ids oldest first. Past kMaxRuns the oldest whose sheets have closed are forgotten (one sheet is open at a time).
constexpr size_t kMaxRuns=64;
std::map<std::string,ImportRunOutcome>& Runs() {
  static base::NoDestructor<std::map<std::string,ImportRunOutcome>> runs;
  return *runs;
}
std::deque<std::string>& RunOrder() {
  static base::NoDestructor<std::deque<std::string>> order;
  return *order;
}
// A new run: refused (false) for an id already used, so an outcome is never overwritten.
bool AddRun(const std::string& run) {
  if(run.empty() || Runs().contains(run)) return false;
  Runs().emplace(run,ImportRunOutcome());
  RunOrder().push_back(run);
  for(auto it=RunOrder().begin();Runs().size()>kMaxRuns && it!=RunOrder().end();) {
    const auto found=Runs().find(*it);
    if(found!=Runs().end() && !found->second.closed) { ++it; continue; }
    if(found!=Runs().end()) Runs().erase(found);
    it=RunOrder().erase(it);
  }
  return true;
}
ImportRunOutcome* FindRun(const std::string& run) {
  const auto it=Runs().find(run);
  return it==Runs().end()?nullptr:&it->second;
}
void CommitVerified(PrefService* prefs,base::FilePath file,
                    base::DictValue expected,base::OnceCallback<void(bool)> done) {
  prefs->CommitPendingWrite(base::BindOnce(
      [](base::FilePath file,base::DictValue expected,base::OnceCallback<void(bool)> done) {
        base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE,
            {base::MayBlock(),base::TaskPriority::USER_VISIBLE},
            base::BindOnce(&VerifyImportPreferences,std::move(file),std::move(expected)),std::move(done));
      },std::move(file),std::move(expected),std::move(done)));
}
// ---- The first source of a first setup goes into the default Profile itself (import_default_policy.h) ----
// State, facts and the undo record, in the Profile's own prefs. Default keeps its sign-in, its Hub id (`crescent.profile_id`), the import journal (kJobs) and Welcome's prefs: none of them is written here
// except the journal's one entry for this source.
import_default::State ReadInPlaceState(const PrefService* prefs) {
  import_default::State state;
  const auto& dict=prefs->GetDict(kImportInPlacePref);
  const auto* phase=dict.FindString("phase");const auto* token=dict.FindString("token");
  if(phase && token && !token->empty()) {
    state.phase=*phase=="committed"?import_default::Phase::kCommitted:*phase=="reserved"?import_default::Phase::kReserved:import_default::Phase::kNone;
    if(state.phase!=import_default::Phase::kNone) state.token=*token;
  }
  return state;
}
void WriteInPlaceState(PrefService* prefs,const import_default::State& state) {
  if(state.phase==import_default::Phase::kNone) {prefs->ClearPref(kImportInPlacePref);return;}
  prefs->SetDict(kImportInPlacePref,base::DictValue().Set("phase",state.phase==import_default::Phase::kCommitted?"committed":"reserved").Set("token",state.token));
}
size_t UserExtensionCount(Profile* profile) {
  size_t count=0;
  if(auto* registry=extensions::ExtensionRegistry::Get(profile)) {
    for(const auto& extension:registry->GenerateInstalledExtensionsSet())
      if(extension->is_extension() && !extensions::Manifest::IsComponentLocation(extension->location()) && !extension->was_installed_by_default()) ++count;
  }
  return count;
}
size_t BookmarkCount(Profile* profile) {
  auto* model=BookmarkModelFactory::GetForBrowserContext(profile);
  // (A model that has not loaded yet has nothing the person made: the Profile is new.)
  return model && model->loaded() ? model->bookmark_bar_node()->children().size()+model->other_node()->children().size()+model->mobile_node()->children().size() : 0;
}
// Default's own check, from its prefs and stores: it needs no window (the sync's starter test does, and the first-run window has none).
import_default::ProfileFacts DefaultFacts(Profile* profile) {
  import_default::ProfileFacts facts;
  auto* prefs=profile->GetPrefs();
  facts.regular=profile->IsRegularProfile();
  const auto& registry=prefs->GetDict(kWorkspaceRegistryPref);
  facts.readable=(registry.empty() || HasWritableWorkspaceRegistry(prefs)) && prefs->IsUserModifiablePreference(kWorkspaceRegistryPref) && prefs->IsUserModifiablePreference(kSidebarFoldersPref);
  if(const auto* spaces=registry.FindList("spaces")) {
    facts.spaces=spaces->size();
    // The Space the browser made is called Home and has nothing else set (NewSpaceRecord: an id and a name).
    for(const auto& value:*spaces) {
      const auto* record=value.GetIfDict();const auto* name=record?record->FindString("name"):nullptr;
      facts.first_space_untouched=facts.first_space_untouched && record && name && *name=="Home" && record->size()==2;
    }
  }
  if(const auto* list=prefs->GetDict(kSidebarFoldersPref).FindList("folders")) {
    for(const auto& value:*list) if(!value.is_dict() || !value.GetDict().FindBool(kLocalWelcomeFolderKey).value_or(false)) ++facts.folders;
  }
  if(const auto retained=RetainedProfilePins(profile)) {
    for(const auto& pin:*retained) ++(pin.favorite?facts.favorites:facts.pins);
  }
  // A window's live pins (a first-run Profile has no window; one that has is read too).
  for(auto* window:GetAllBrowserWindowInterfaces()) {
    if(window->GetProfile()!=profile || window->GetType()!=BrowserWindowInterface::TYPE_NORMAL) continue;
    auto* model=window->GetTabStripModel();
    for(int i=0;model && i<model->IndexOfFirstNonPinnedTab();++i) ++facts.pins;
  }
  facts.bookmarks=BookmarkCount(profile);
  facts.extensions=UserExtensionCount(profile);
  facts.has_import_library=!prefs->GetDict(kImportedLibraryPref).empty();
  return facts;
}
std::vector<std::string> IdsOf(const base::DictValue& dict,const char* list_key) {
  std::vector<std::string> ids;
  if(const auto* list=dict.FindList(list_key)) for(const auto& value:*list) if(const auto* record=value.GetIfDict()) if(const auto* id=record->FindString("id")) ids.push_back(*id);
  return ids;
}
base::ListValue ListOf(const std::vector<std::string>& ids) {
  base::ListValue list;
  for(const auto& id:ids) list.Append(id);
  return list;
}
std::vector<std::string> StringsOf(const base::DictValue& dict,const char* key) {
  std::vector<std::string> out;
  if(const auto* list=dict.FindList(key)) for(const auto& value:*list) if(value.is_string()) out.push_back(value.GetString());
  return out;
}
std::set<std::string> ImportedBookmarkIds(const base::DictValue& library) {
  std::set<std::string> ids;
  if(const auto* nodes=library.FindList("nodes")) for(const auto& value:*nodes) {
    const auto& node=value.GetDict();
    const auto* category=node.FindString("category");const auto* id=node.FindString("id");
    if(category && id && *category=="bookmark" && !node.FindBool("removed").value_or(false)) ids.insert(*id);
  }
  return ids;
}
// What Default was before the import, saved with the reservation: a failed or undone import puts it back. (The theme is kept in memory only.)
struct InPlaceBefore {
  base::DictValue registry,folders;
  std::string name,emoji;
  bool name_was_default=true;
  std::optional<ThemeSettings> theme;
};
// The Space the browser made for Default (its id), "" when Default had none yet.
std::string StarterSpaceOf(const base::DictValue& registry) {
  if(const auto* spaces=registry.FindList("spaces")) if(!spaces->empty()) if(const auto* record=(*spaces)[0].GetIfDict()) if(const auto* id=record->FindString("id")) return *id;
  return std::string();
}
base::DictValue UndoRecordOf(const InPlaceBefore& before,const std::string& token) {
  return base::DictValue().Set("token",token).Set("registry_before",before.registry.Clone()).Set("folders_before",before.folders.Clone())
      .Set("name_before",before.name).Set("name_was_default",before.name_was_default).Set("emoji_before",before.emoji)
      .Set("starter_space",StarterSpaceOf(before.registry));
}
InPlaceBefore BeforeOf(const base::DictValue& record) {
  InPlaceBefore before;
  if(const auto* registry=record.FindDict("registry_before")) before.registry=registry->Clone();
  if(const auto* folders=record.FindDict("folders_before")) before.folders=folders->Clone();
  if(const auto* name=record.FindString("name_before")) before.name=*name;
  if(const auto* emoji=record.FindString("emoji_before")) before.emoji=*emoji;
  before.name_was_default=record.FindBool("name_was_default").value_or(true);
  return before;
}
// `why`: a rollback of an attempt (kImported) or the person's own Undo of an import (kPersonDeleted: what the import added and was sent is deleted, and gets markers).
void RestoreDict(PrefService* prefs,const char* key,const base::DictValue& before,removals::Why why) {
  const bool spaces=std::string_view(key)==kWorkspaceRegistryPref;
  const bool folders=std::string_view(key)==kSidebarFoldersPref;
  if(spaces||folders) {
    if(spaces) SetSpaceRegistry(prefs,before.Clone(),why); else SetSidebarFolders(prefs,before.Clone(),why);
    if(before.empty()) prefs->ClearPref(key);
    return;
  }
  if(before.empty()) prefs->ClearPref(key);
  else prefs->SetDict(key,before.Clone());
}
// The Welcome folder is local and Default's own: it moves with Default into the first imported Space (re-homed, at the top) instead of being replaced. Its pending guide pins follow.
void CarryWelcome(PrefService* prefs,const std::string& space,base::DictValue& imported_folders) {
  base::ListValue carried;
  if(const auto* list=prefs->GetDict(kSidebarFoldersPref).FindList("folders")) {
    for(const auto& value:*list) {
      if(!value.is_dict() || !value.GetDict().FindBool(kLocalWelcomeFolderKey).value_or(false)) continue;
      auto record=value.GetDict().Clone();
      record.Set("space_id",space);
      record.Set("parent_id","");
      carried.Append(std::move(record));
    }
  }
  if(carried.empty() || space.empty()) return;
  if(imported_folders.empty()) {imported_folders.Set("version",1);imported_folders.Set("folders",base::ListValue());}
  auto* list=imported_folders.FindList("folders");
  for(size_t i=0;i<carried.size();++i) list->Insert(list->begin()+i,std::move(carried[i]));
  auto welcome=prefs->GetDict(kWelcomeLibraryPref).Clone();
  if(auto* pending=welcome.FindList("pending_pins")) for(auto& pin:*pending) if(pin.is_dict()) pin.GetDict().Set("space",space);
  prefs->SetDict(kWelcomeLibraryPref,std::move(welcome));
}
// ---- Recording what an in-place import stores, entry by entry (for Undo) ----
// Written BEFORE the entries are stored, so a crash in between still has them. Only for the Profile Welcome imported into (it has an undo record); any other Profile is left out.
// Older builds recorded, in these preferences, a fingerprint of each imported login's password and fields (a plain SHA-256, then an HMAC under a sealed key), where a copied Profile could guess it. Undo no
// longer removes saved passwords, so none of that is needed: every such value and any sealed key is removed wherever it is found, and the logins they named are only counted (ScrubLegacyLoginRecords).
void ScrubLegacyLoginFingerprints(Profile* profile) {
  if(!profile) return;
  auto* prefs=profile->GetPrefs();
  auto record=prefs->GetDict(kImportInPlaceUndoPref).Clone();
  if(record.empty() || !ScrubLegacyLoginRecords(&record)) return;
  prefs->SetDict(kImportInPlaceUndoPref,std::move(record));
  prefs->CommitPendingWrite();
}
// Logins the import is about to add: only how many (a number, nothing derived from them), so that Undo can say how many saved passwords it kept.
void RecordImportedLogins(Profile* profile,size_t count) {
  if(!profile || count==0) return;
  auto* prefs=profile->GetPrefs();
  auto record=prefs->GetDict(kImportInPlaceUndoPref).Clone();
  if(record.empty() || ReadInPlaceState(prefs).phase==import_default::Phase::kNone) return;
  record.Set(kLoginsAddedField,record.FindInt(kLoginsAddedField).value_or(0)+static_cast<int>(count));
  prefs->SetDict(kImportInPlaceUndoPref,std::move(record));
}
void RecordInPlaceStore(Profile* profile,const char* key,const std::vector<std::string>& entries) {
  if(!profile || entries.empty()) return;
  auto* prefs=profile->GetPrefs();
  auto record=prefs->GetDict(kImportInPlaceUndoPref).Clone();
  if(record.empty() || ReadInPlaceState(prefs).phase==import_default::Phase::kNone) return;
  base::ListValue list;
  if(const auto* old=record.FindList(key)) list=old->Clone();
  for(const auto& entry:entries) {
    bool present=false;
    for(const auto& value:list) present=present || (value.is_string() && value.GetString()==entry);
    if(!present) list.Append(entry);
  }
  record.Set(key,std::move(list));
  prefs->SetDict(kImportInPlaceUndoPref,std::move(record));
}
// A hash of bytes, in hex: what an Undo receipt records for an icon it stored, so that a replacement with the same address or the same modification time is told from what the import wrote.
std::string FingerprintOf(std::string_view bytes) {
  return base::ToLowerASCII(base::HexEncode(crypto::hash::Sha256(bytes)));
}
std::string IconFingerprint(base::span<const uint8_t> bytes) {
  return FingerprintOf(base::as_string_view(bytes));
}
// Does an import node carry a Favorite? Favorites suppression follows what was actually imported, never what the source merely supports.
bool HasImportedFavorites(const base::DictValue& library) {
  if(const auto* nodes=library.FindList("nodes")) for(const auto& value:*nodes) {
    const auto* node=value.GetIfDict();if(!node) continue;
    const auto* kind=node->FindString("kind");const auto* category=node->FindString("category");
    if(kind && category && *kind=="tab" && *category=="favorite" && !node->FindBool("removed").value_or(false)) return true;
  }
  return false;
}

// ---- Putting Default back as it was (a failed attempt, a crash, Undo): defined after the password store consumer below ----
// `done(true)` once Default is as it was AND its receipt is cleared; `done(false)` when something could not be confirmed (the bookmark model never loaded, the bookmarks file was not written): the receipt stays,
// Default stays held back from sync, and RecoverInPlaceImport tries again.
void RollBackInPlace(Profile* profile,std::optional<import_default::Step> last_done,base::OnceCallback<void(bool)> done);

// An import into Default does not belong to the sheet that started it: closing the sheet during a save must neither skip the rollback nor leave Default held back. This object owns the transaction,
// keeps itself alive through its callbacks, and always ends it: committed (saved and read back from disk, THEN released to sync) or rolled back.
class InPlaceImport : public base::RefCounted<InPlaceImport> {
 public:
  using Progress=base::RepeatingCallback<void(size_t step,std::u16string message)>;
  using Finished=base::OnceCallback<void(bool saved,std::u16string why)>;
  static void Begin(base::WeakPtr<Profile> profile,base::DictValue applied,std::string token,Progress progress,Finished finished) {
    base::WrapRefCounted(new InPlaceImport(profile,std::move(applied),std::move(token),std::move(progress),std::move(finished)))->Write();
  }
 private:
  friend class base::RefCounted<InPlaceImport>;
  InPlaceImport(base::WeakPtr<Profile> profile,base::DictValue applied,std::string token,Progress progress,Finished finished)
      : profile_(profile),path_(profile?profile->GetPath():base::FilePath()),applied_(std::move(applied)),token_(std::move(token)),progress_(std::move(progress)),finished_(std::move(finished)) {}
  ~InPlaceImport()=default;
  void Step(size_t step,std::u16string message) {if(progress_) progress_.Run(step,std::move(message));}
  void Write() {
    Profile* profile=profile_.get();
    if(!profile) {Done(false,u"The Profile is closed. Nothing was imported.");return;}
    auto* prefs=profile->GetPrefs();
    auto organization=BuildImportedOrganization(applied_);
    if(organization.registry.empty()) {
      WriteInPlaceState(prefs,import_default::RolledBack({}));
      Done(false,u"Source exceeds destination Space limits. Nothing was imported.");return;
    }
    // 1. What Default is now, saved first (in its prefs, so that a crash can put it back).
    before_.registry=prefs->GetDict(kWorkspaceRegistryPref).Clone();
    before_.folders=prefs->GetDict(kSidebarFoldersPref).Clone();
    before_.name=prefs->GetString(prefs::kProfileName);
    before_.name_was_default=prefs->GetBoolean(prefs::kProfileUsingDefaultName);
    before_.emoji=prefs->GetString(kProfileEmojiPref);
    before_.theme=ReadThemeSettings(prefs);
    prefs->SetDict(kImportInPlaceUndoPref,UndoRecordOf(before_,token_));
    last_=import_default::Step::kCaptured;
    // 2. Held back from sync until the commit is on disk (the Hub route publishes the library under Default's own Hub id only then).
    SetImportInPlaceActive(path_,true);
    last_=import_default::Step::kGated;
    Step(1,u"Adding Spaces, folders and pages");
    // 3. The library: Spaces, folders, the look, the name and icon, the stored library and the journal entry. Nothing here replaces what must stay.
    const std::vector<std::string> space_ids=IdsOf(organization.registry,"spaces");
    base::ListValue made;
    for(const auto& id:IdsOf(organization.folders,"folders")) made.Append(id);
    const std::vector<std::string> folder_ids=IdsOf(organization.folders,"folders");
    base::DictValue folders=std::move(organization.folders);
    CarryWelcome(prefs,space_ids.empty()?std::string():space_ids.front(),folders);
    SetSpaceRegistry(prefs,std::move(organization.registry),removals::Why::kImported);
    if(!folders.empty()) SetSidebarFolders(prefs,std::move(folders),removals::Why::kImported);
    else {SetSidebarFolders(prefs,base::DictValue(),removals::Why::kImported);prefs->ClearPref(kSidebarFoldersPref);}
    if(!organization.profile_icon.empty()) prefs->SetString(kProfileEmojiPref,organization.profile_icon);
    if(const auto* name=applied_.FindString("name")) SetProfileDisplayName(prefs,prefs::kProfileName,prefs::kProfileUsingDefaultName,base::UTF8ToUTF16(*name));
    if(const auto* crescent_profile=applied_.FindDict("crescent_profile")) {
      ApplyImportedProfile(prefs,*crescent_profile);
    } else if(organization.profile_color.size()==7) {
      uint32_t rgb=0;
      if(base::HexStringToUInt(organization.profile_color.substr(1),&rgb)) {
        ThemeSettings theme=ReadThemeSettings(prefs,Theme::kAfterglow);
        theme.theme=Theme::kAfterglow;theme.custom1=0xFF000000u|rgb;
        WriteThemeSettings(prefs,theme);
      }
    }
    auto stored=applied_.Clone();
    stored.Remove("crescent_profile");
    stored.Set(kMadeFoldersKey,made.Clone());
    const std::set<std::string> bookmark_ids=ImportedBookmarkIds(stored);
    prefs->SetDict(kImportedLibraryPref,std::move(stored));
    auto jobs=prefs->GetDict(kJobs).Clone();
    jobs.Set(token_,profile->GetPath().BaseName().AsUTF8Unsafe());
    prefs->SetDict(kJobs,std::move(jobs));
    last_=import_default::Step::kOrganizationWritten;
    // What Undo (and a rollback) needs to know about what this added: every Space, folder and bookmark id, written before the bookmarks are touched.
    auto record=UndoRecordOf(before_,token_);
    record.Set("name_imported",prefs->GetString(prefs::kProfileName));
    record.Set("emoji_imported",prefs->GetString(kProfileEmojiPref));
    record.Set("spaces_added",ListOf(space_ids));
    record.Set("folders_added",ListOf(folder_ids));
    base::ListValue bookmarks;
    for(const auto& id:bookmark_ids) bookmarks.Append(id);
    record.Set("bookmarks_added",std::move(bookmarks));
    record.Set("icon_pages",base::ListValue());
    prefs->SetDict(kImportInPlaceUndoPref,std::move(record));
    // 4. The journal, verified on disk.
    Step(2,u"Saving the import record");
    base::DictValue expected;expected.Set(kJobs,prefs->GetDict(kJobs).Clone());
    CommitVerified(prefs,path_.Append(chrome::kPreferencesFilename),std::move(expected),base::BindOnce(&InPlaceImport::Journaled,base::WrapRefCounted(this)));
  }
  void Journaled(bool saved) {
    if(!saved || !profile_) {Fail(u"Saving import data failed. Your Profile was put back as it was; retry the import.");return;}
    last_=import_default::Step::kJournalSaved;
    Step(3,u"Adding bookmarks");
    // The step has begun: whatever it added before it failed is removed by the rollback (import_default_policy.h: RollbackAfter).
    last_=import_default::Step::kBookmarksStarted;
    ApplyImportedBookmarks(profile_.get(),base::BindOnce(&InPlaceImport::Bookmarked,base::WrapRefCounted(this)));
  }
  void Bookmarked(bool success) {
    if(!success || !profile_) {Fail(u"Bookmark storage failed. Your Profile was put back as it was; retry the import.");return;}
    last_=import_default::Step::kBookmarksAdded;
    Step(4,u"Saving Spaces, folders and pages");
    base::DictValue expected;
    expected.Set(kImportedLibraryPref,profile_->GetPrefs()->GetDict(kImportedLibraryPref).Clone());
    expected.Set(kWorkspaceRegistryPref,profile_->GetPrefs()->GetDict(kWorkspaceRegistryPref).Clone());
    if(!profile_->GetPrefs()->GetDict(kSidebarFoldersPref).empty()) expected.Set(kSidebarFoldersPref,profile_->GetPrefs()->GetDict(kSidebarFoldersPref).Clone());
    CommitVerified(profile_->GetPrefs(),path_.Append(chrome::kPreferencesFilename),std::move(expected),base::BindOnce(&InPlaceImport::Saved,base::WrapRefCounted(this)));
  }
  void Saved(bool saved) {
    if(!saved || !profile_) {Fail(u"Saving the library failed. Your Profile was put back as it was; retry the import.");return;}
    last_=import_default::Step::kPrefsSaved;
    // The commit is saved AND read back from disk before Default may be read or published again: a crash after the release would otherwise find a reservation on disk and roll back what the Hub has.
    auto* prefs=profile_->GetPrefs();
    WriteInPlaceState(prefs,import_default::Committed(ReadInPlaceState(prefs)));
    base::DictValue expected;
    expected.Set(kImportInPlacePref,prefs->GetDict(kImportInPlacePref).Clone());
    CommitVerified(prefs,path_.Append(chrome::kPreferencesFilename),std::move(expected),base::BindOnce(&InPlaceImport::CommitSaved,base::WrapRefCounted(this)));
  }
  void CommitSaved(bool saved) {
    if(!saved || !profile_) {Fail(u"Saving the import failed. Your Profile was put back as it was; retry the import.");return;}
    last_=import_default::Step::kCommitSaved;
    SetImportInPlaceActive(path_,false);  // (only now may Default be read and published again)
    last_=import_default::Step::kReleased;
    Done(true,std::u16string());
  }
  void Fail(std::u16string why) {
    if(!profile_) {
      SetImportInPlaceActive(path_,false);  // (the Profile is gone: its reservation, if any, is rolled back at its next start)
      Done(false,std::move(why));
      return;
    }
    RollBackInPlace(profile_.get(),last_,base::BindOnce(&InPlaceImport::RolledBack,base::WrapRefCounted(this),std::move(why)));
  }
  void RolledBack(std::u16string why,bool restored) {
    if(profile_ && before_.theme && last_ && *last_>=import_default::Step::kOrganizationWritten) WriteThemeSettings(profile_->GetPrefs(),*before_.theme);
    if(!restored) why+=u" Some of what the attempt added could not be taken out yet; the Profile stays out of sync until it has been, and Crescent finishes that by itself.";
    Done(false,std::move(why));
  }
  void Done(bool saved,std::u16string why) {
    if(finished_) std::move(finished_).Run(saved,std::move(why));
  }
  base::WeakPtr<Profile> profile_;
  base::FilePath path_;
  base::DictValue applied_;
  std::string token_;
  Progress progress_;
  Finished finished_;
  InPlaceBefore before_;
  std::optional<import_default::Step> last_;
};

// The logins a Profile's password store already holds, handed to `done` once.
class StoredLogins : public password_manager::PasswordStoreConsumer {
 public:
  using Done=base::OnceCallback<void(std::optional<std::vector<password_manager::StoredCredential>>)>;
  explicit StoredLogins(Done done):done_(std::move(done)) {}
  ~StoredLogins() override=default;
  void OnGetPasswordStoreResultsOrErrorFrom(password_manager::PasswordStoreInterface*,
      base::expected<std::vector<password_manager::StoredCredential>,password_manager::PasswordStoreBackendError> results) override {
    if(!done_) return;
    if(results.has_value()) std::move(done_).Run(std::move(results.value()));
    else std::move(done_).Run(std::nullopt);
  }
  base::WeakPtr<StoredLogins> GetWeakPtr() {return weak_.GetWeakPtr();}
 private:
  Done done_;
  base::WeakPtrFactory<StoredLogins> weak_{this};
};
// ---- Taking out what an in-place import stored: bookmarks and page icons (saved passwords stay) ----
// Every entry is removed only if it is still exactly what the import WROTE: an icon the page has been given since (a refresh at the same address has other bytes) is theirs and stays. The recorded entries say what
// was written (page + icon address + a hash of its bytes), and the previous value was none (the import writes an icon only for a page that has no icon). SAVED PASSWORDS ARE NOT REMOVED: taking a credential out
// safely needs a store transaction that does not exist (a password or note edited at the same moment could be deleted), and proving a login unchanged would need a password-derived value kept in preferences. Undo
// keeps them and says how many (import_default::KeptLoginsNote). The bookmarks are waited for (the model may not have loaded) and confirmed on disk (a flush with a result). Whether it all worked is `done`: a
// favicon service that is unavailable, or an entry still there after its removal, is false (the receipt stays).
class InPlaceCleanup : public base::RefCounted<InPlaceCleanup> {
 public:
  static void Run(base::WeakPtr<Profile> profile,std::set<std::string> bookmarks,std::vector<std::string> icons,base::OnceCallback<void(bool)> done) {
    auto op=base::WrapRefCounted(new InPlaceCleanup(profile,std::move(bookmarks),std::move(icons),std::move(done)));
    op->timer_.Start(FROM_HERE,base::Seconds(90),base::BindOnce(&InPlaceCleanup::Finish,op,false));
    op->Bookmarks();
  }
 private:
  friend class base::RefCounted<InPlaceCleanup>;
  InPlaceCleanup(base::WeakPtr<Profile> profile,std::set<std::string> bookmarks,std::vector<std::string> icons,base::OnceCallback<void(bool)> done)
      : profile_(profile),bookmarks_(std::move(bookmarks)),icons_(std::move(icons)),done_(std::move(done)) {}
  ~InPlaceCleanup()=default;
  void Bookmarks() {
    if(!profile_) {Finish(false);return;}
    RemoveImportedBookmarks(profile_.get(),bookmarks_,base::BindOnce(&InPlaceCleanup::BookmarksDone,base::WrapRefCounted(this)));
  }
  void BookmarksDone(bool confirmed) {
    if(!import_default::ReceiptMayClear(/*loaded=*/confirmed,/*flushed=*/confirmed)) {Finish(false);return;}  // the receipt stays: the model never loaded, or the bookmarks file does not hold the removal
    Icons();
  }
  void Icons() {
    auto* service=profile_?FaviconServiceFactory::GetForProfile(profile_.get(),ServiceAccessType::EXPLICIT_ACCESS):nullptr;
    for(const auto& text:icons_) {
      const auto entry=import_default::ParseIconEntry(text);
      if(!entry) continue;
      const GURL page(entry->page),icon(entry->icon);
      if(page.is_valid() && icon.is_valid()) entries_.push_back({page,*entry});
    }
    if(entries_.empty()) {Finish(true);return;}
    // Entries were recorded, so the favicon service is needed: one that is unavailable is "retry later" (the receipt stays), never "nothing to remove".
    if(!service) {Finish(false);return;}
    pending_icons_=entries_.size();
    for(const auto& [page,entry]:entries_) {
      service->GetRawFaviconForPageURL(page,favicon_base::IconTypeSet({favicon_base::IconType::kFavicon}),0,/*fallback_to_host=*/false,
          base::BindOnce(&InPlaceCleanup::IconAnswered,base::WrapRefCounted(this),page,entry),&tracker_);
    }
  }
  static std::optional<import_default::IconNow> IconNowOf(const favicon_base::FaviconRawBitmapResult& current) {
    if(!current.is_valid()) return std::nullopt;
    return import_default::IconNow{current.icon_url.spec(),IconFingerprint(base::span<const uint8_t>(*current.bitmap_data))};
  }
  void IconAnswered(GURL page,import_default::IconEntry entry,const favicon_base::FaviconRawBitmapResult& current) {
    if(import_default::IconRemovable(entry,IconNowOf(current))) delete_pages_.insert(page);  // still exactly what the import stored (same address, same bytes)
    if(--pending_icons_>0) return;
    auto* service=profile_?FaviconServiceFactory::GetForProfile(profile_.get(),ServiceAccessType::EXPLICIT_ACCESS):nullptr;
    if(!service) {Finish(false);return;}
    if(delete_pages_.empty()) {Finish(true);return;}
    service->DeleteFaviconMappings(delete_pages_,favicon_base::IconType::kFavicon);
    // Confirmed by asking again (the deletion runs on the history sequence, in order with this question): an icon that is still what the import wrote is not removed yet, and the receipt stays.
    pending_icons_=0;
    for(const auto& [checked_page,checked_entry]:entries_) {
      if(!delete_pages_.contains(checked_page)) continue;
      ++pending_icons_;
      service->GetRawFaviconForPageURL(checked_page,favicon_base::IconTypeSet({favicon_base::IconType::kFavicon}),0,/*fallback_to_host=*/false,
          base::BindOnce(&InPlaceCleanup::IconChecked,base::WrapRefCounted(this),checked_entry),&tracker_);
    }
  }
  void IconChecked(import_default::IconEntry entry,const favicon_base::FaviconRawBitmapResult& current) {
    if(import_default::IconRemovable(entry,IconNowOf(current))) icon_still_there_=true;
    if(--pending_icons_>0) return;
    Finish(!icon_still_there_);
  }
  void Finish(bool ok) {
    scoped_refptr<InPlaceCleanup> self(this);
    timer_.Stop();
    tracker_.TryCancelAll();
    if(done_) std::move(done_).Run(ok);
  }
  base::WeakPtr<Profile> profile_;
  std::set<std::string> bookmarks_;
  std::vector<std::string> icons_;
  base::OnceCallback<void(bool)> done_;
  base::OneShotTimer timer_;
  base::CancelableTaskTracker tracker_;
  size_t pending_icons_=0;
  base::flat_set<GURL> delete_pages_;
  std::vector<std::pair<GURL,import_default::IconEntry>> entries_;
  bool icon_still_there_=false;
};

// Rolls the Profile back to what it was before the attempt, as far as the attempt got (import_default_policy.h: RollbackAfter), and clears the receipt (the undo record and the reservation) only AFTER the
// bookmarks the attempt added are confirmed gone from disk: a receipt cleared on a bookmark model that had not loaded would leave those bookmarks for good, and open the Profile to sync with them. Never makes
// Default ephemeral or omitted.
void RollBackInPlace(Profile* profile,std::optional<import_default::Step> last_done,base::OnceCallback<void(bool)> done) {
  const import_default::Rollback plan=import_default::RollbackAfter(last_done);
  auto* prefs=profile->GetPrefs();
  const auto record=prefs->GetDict(kImportInPlaceUndoPref).Clone();
  const auto before=BeforeOf(record);
  if(plan.restore_organization) {
    RestoreDict(prefs,kWorkspaceRegistryPref,before.registry,removals::Why::kImported);
    RestoreDict(prefs,kSidebarFoldersPref,before.folders,removals::Why::kImported);
    if(before.emoji.empty()) prefs->ClearPref(kProfileEmojiPref); else prefs->SetString(kProfileEmojiPref,before.emoji);
    prefs->SetString(prefs::kProfileName,before.name);
    prefs->SetBoolean(prefs::kProfileUsingDefaultName,before.name_was_default);
  }
  if(plan.drop_library) prefs->ClearPref(kImportedLibraryPref);
  if(plan.drop_journal_entry) {
    if(const auto* token=record.FindString("token")) {
      auto jobs=prefs->GetDict(kJobs).Clone();jobs.Remove(*token);prefs->SetDict(kJobs,std::move(jobs));
    }
  }
  prefs->CommitPendingWrite();
  std::set<std::string> bookmarks;
  if(plan.remove_bookmarks) for(const auto& id:StringsOf(record,"bookmarks_added")) bookmarks.insert(id);
  const base::FilePath path=profile->GetPath();
  InPlaceCleanup::Run(profile->GetWeakPtr(),std::move(bookmarks),{},base::BindOnce(
      [](base::WeakPtr<Profile> profile,base::FilePath path,import_default::Rollback plan,base::OnceCallback<void(bool)> done,bool cleaned) {
        // Not confirmed: the receipt stays (the record of what was added, and the reservation that holds the Profile back from sync), and this process lets go of its own memory of the import so that a retry may run.
        if(!cleaned || !profile) {
          SetImportInPlaceActive(path,false);
          std::move(done).Run(false);
          return;
        }
        auto* prefs=profile->GetPrefs();
        if(plan.state_none) {prefs->ClearPref(kImportInPlacePref);prefs->ClearPref(kImportInPlaceUndoPref);}
        prefs->CommitPendingWrite();
        if(plan.open_gate) SetImportInPlaceActive(path,false);
        std::move(done).Run(true);
      },profile->GetWeakPtr(),path,plan,std::move(done)));
}

// What a Profile that starts finds: a reservation that never committed (the browser quit or crashed in the middle of an import into it) is rolled back before anything reads the Profile
// (import_in_place_gate.h holds it back from sync until then). Without the undo record nothing was written: the reservation alone goes. The Profile is held back until the bookmarks the attempt added
// are confirmed gone; while they are not, this tries again every few seconds, and at the next start.
std::set<base::FilePath>& RecoveriesUnderWay() {
  static base::NoDestructor<std::set<base::FilePath>> under_way;
  return *under_way;
}
void RecoverInPlaceImportAttempt(base::WeakPtr<Profile> profile,int attempts_left) {
  if(!profile) return;
  const auto state=ReadInPlaceState(profile->GetPrefs());
  if(!import_default::NeedsRecovery(state.phase,ImportInPlaceRunning(profile.get()))) return;
  if(!RecoveriesUnderWay().insert(profile->GetPath()).second) return;  // one at a time
  const bool captured=!profile->GetPrefs()->GetDict(kImportInPlaceUndoPref).empty();
  RollBackInPlace(profile.get(),captured?std::optional<import_default::Step>(import_default::Step::kBookmarksStarted):std::nullopt,base::BindOnce(
      [](base::WeakPtr<Profile> profile,base::FilePath path,int attempts_left,bool restored) {
        RecoveriesUnderWay().erase(path);
        if(!profile) return;
        if(restored) {
          profile->GetPrefs()->ClearPref(kImportInPlacePref);
          profile->GetPrefs()->CommitPendingWrite();
          return;
        }
        if(attempts_left>0) {
          base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE,base::BindOnce(&RecoverInPlaceImportAttempt,profile,attempts_left-1),base::Seconds(15));
        }
      },profile->GetWeakPtr(),profile->GetPath(),attempts_left));
}
void RecoverInPlaceImportImpl(Profile* profile) {
  ScrubLegacyLoginFingerprints(profile);
  if(profile) RecoverInPlaceImportAttempt(profile->GetWeakPtr(),/*attempts_left=*/8);
}

// Undo of the import into Default: what it added goes (Spaces, folders, bookmarks, every page icon it stored that is still what it stored; saved passwords stay and are counted), what it renamed comes back where later edits
// allow, the starter organisation (Default's own Home Space, the Welcome folder in it with Welcome's references) is restored, and what the person made since stays: their own folders in imported Spaces are
// moved to the starter Space, never deleted (import_default_policy.h: PlanUndoLayout). The record of the import (the receipt) is cleared only after the bookmarks are confirmed gone from disk; if they could not
// be, Undo says so and can be run again. `done` gets the words for the status line.
void UndoInPlaceImport(Profile* profile,base::OnceCallback<void(std::u16string)> done) {
  ScrubLegacyLoginFingerprints(profile);
  auto* prefs=profile->GetPrefs();
  const auto record=prefs->GetDict(kImportInPlaceUndoPref).Clone();
  const auto* token=record.FindString("token");
  if(!token || ReadInPlaceState(prefs).phase!=import_default::Phase::kCommitted) {std::move(done).Run(u"There is no import into this Profile to undo.");return;}
  // The bookmarks are looked at only once the model is loaded: a model that has not loaded has none to show, and Undo would then leave them behind.
  WhenBookmarksLoaded(profile,base::BindOnce(
      [](base::WeakPtr<Profile> profile,base::OnceCallback<void(std::u16string)> done,bool loaded) {
        if(!profile) return;
        if(!loaded) {std::move(done).Run(u"The Profile's bookmarks have not loaded yet, so nothing was undone. Try Undo again in a moment.");return;}
        auto* prefs=profile->GetPrefs();
        const auto record=prefs->GetDict(kImportInPlaceUndoPref).Clone();
        const auto* token=record.FindString("token");
        if(!token || ReadInPlaceState(prefs).phase!=import_default::Phase::kCommitted) {std::move(done).Run(u"There is no import into this Profile to undo.");return;}
        import_default::UndoRecord undo;
        undo.token=*token;
        const auto before=BeforeOf(record);
        undo.name_before=before.name;undo.icon_before=before.emoji;
        if(const auto* value=record.FindString("name_imported")) undo.name_imported=*value;
        if(const auto* value=record.FindString("emoji_imported")) undo.icon_imported=*value;
        if(const auto* value=record.FindString("starter_space")) undo.starter_space=*value;
        undo.spaces_added=StringsOf(record,"spaces_added");undo.folders_added=StringsOf(record,"folders_added");
        undo.bookmarks_added=StringsOf(record,"bookmarks_added");undo.icon_pages=StringsOf(record,"icon_pages");undo.logins_added=static_cast<size_t>(std::max(0,record.FindInt(kLoginsAddedField).value_or(0)));
        import_default::NowFacts now;
        now.name=prefs->GetString(prefs::kProfileName);now.icon=prefs->GetString(kProfileEmojiPref);
        now.spaces=IdsOf(prefs->GetDict(kWorkspaceRegistryPref),"spaces");now.folders=IdsOf(prefs->GetDict(kSidebarFoldersPref),"folders");
        const std::set<std::string> wanted(undo.bookmarks_added.begin(),undo.bookmarks_added.end());
        for(const auto& id:PresentImportedBookmarks(profile.get(),wanted)) now.bookmarks.push_back(id);
        const import_default::UndoPlan plan=import_default::PlanUndo(undo,now);
        // The layout: Spaces, folders and Welcome's references.
        import_default::LayoutNow layout_now;
        layout_now.spaces=now.spaces;
        auto folders=prefs->GetDict(kSidebarFoldersPref).Clone();
        if(const auto* list=folders.FindList("folders")) for(const auto& value:*list) {
          const auto* folder=value.GetIfDict();if(!folder) continue;
          import_default::FolderRec rec;
          if(const auto* id=folder->FindString("id")) rec.id=*id;
          if(const auto* space=folder->FindString("space_id")) rec.space_id=*space;
          if(const auto* parent=folder->FindString("parent_id")) rec.parent_id=*parent;
          rec.welcome=folder->FindBool(kLocalWelcomeFolderKey).value_or(false);
          layout_now.folders.push_back(std::move(rec));
        }
        auto welcome=prefs->GetDict(kWelcomeLibraryPref).Clone();
        if(const auto* space=welcome.FindString("welcome_space")) layout_now.welcome_space=*space;
        const import_default::LayoutPlan layout=import_default::PlanUndoLayout(undo,layout_now);
        auto registry=prefs->GetDict(kWorkspaceRegistryPref).Clone();
        std::string home=layout.home;
        if(auto* spaces=registry.FindList("spaces")) {
          spaces->EraseIf([&](const base::Value& value) {
            const auto* id=value.is_dict()?value.GetDict().FindString("id"):nullptr;
            return id && import_default::Contains(layout.remove_spaces,*id);
          });
          if(layout.restore_starter) {
            // Default's own Home Space comes back at the front, as the browser made it.
            if(const auto* old=before.registry.FindList("spaces")) for(const auto& value:*old) {
              const auto* record_dict=value.GetIfDict();const auto* id=record_dict?record_dict->FindString("id"):nullptr;
              if(id && *id==layout.home) {spaces->Insert(spaces->begin(),value.Clone());break;}
            }
          }
          if(spaces->empty()) registry=base::DictValue();
        }
        if(registry.empty() || layout.new_home) {
          // Nothing of the person's is left and Default had no Space of its own: it gets its starter Home again.
          if(registry.empty()) InitializeWorkspaceRegistry(registry);
          if(home.empty()) home=StarterSpaceOf(registry);
        }
        if(auto* list=folders.FindList("folders")) {
          list->EraseIf([&](const base::Value& value) {
            const auto* folder=value.GetIfDict();const auto* id=folder?folder->FindString("id"):nullptr;
            return id && import_default::Contains(layout.remove_folders,*id);
          });
          std::string welcome_id;
          for(const auto& move:layout.moves) {
            for(auto& value:*list) {
              auto* folder=value.is_dict()?&value.GetDict():nullptr;const auto* id=folder?folder->FindString("id"):nullptr;
              if(!id || *id!=move.id) continue;
              folder->Set("space_id",move.space_id.empty()?home:move.space_id);
              folder->Set("parent_id",move.parent_id);
              if(folder->FindBool(kLocalWelcomeFolderKey).value_or(false)) welcome_id=*id;
            }
          }
          if(!welcome_id.empty()) {
            // The Welcome folder is back at the top of the starter Space.
            std::vector<import_default::FolderRef> refs;
            for(const auto& value:*list) {
              const auto* folder=value.GetIfDict();const auto* id=folder?folder->FindString("id"):nullptr;const auto* space=folder?folder->FindString("space_id"):nullptr;
              refs.push_back({id?*id:std::string(),space?*space:std::string()});
            }
            base::ListValue ordered;
            for(const auto& ref:import_default::WelcomeFolderFirst(refs,welcome_id)) for(auto& value:*list) {
              const auto* id=value.is_dict()?value.GetDict().FindString("id"):nullptr;
              if(id && *id==ref.id) {ordered.Append(std::move(value));break;}
            }
            if(ordered.size()==list->size()) *list=std::move(ordered);
          }
          if(list->empty()) folders=base::DictValue();
        }
        RestoreDict(prefs,kWorkspaceRegistryPref,registry,removals::Why::kPersonDeleted);
        RestoreDict(prefs,kSidebarFoldersPref,folders,removals::Why::kPersonDeleted);
        if(layout.rehome_welcome_refs && !home.empty()) {
          welcome.Set("welcome_space",home);
          if(auto* pending=welcome.FindList("pending_pins")) for(auto& pin:*pending) if(pin.is_dict()) pin.GetDict().Set("space",home);
          prefs->SetDict(kWelcomeLibraryPref,std::move(welcome));
        }
        if(plan.restore_name) {prefs->SetString(prefs::kProfileName,before.name);prefs->SetBoolean(prefs::kProfileUsingDefaultName,before.name_was_default);}
        if(plan.restore_icon) {if(before.emoji.empty()) prefs->ClearPref(kProfileEmojiPref); else prefs->SetString(kProfileEmojiPref,before.emoji);}
        prefs->CommitPendingWrite();
        // What the import stored outside the prefs goes next, each only if it is still what the import wrote, and the receipt is cleared after it is all confirmed.
        const std::string token_text=*token;
        const bool forget_library=plan.forget_library,forget_journal=plan.forget_journal,state_none=plan.state_none;
        const size_t logins_kept=plan.logins_kept;
        InPlaceCleanup::Run(profile,std::set<std::string>(plan.remove_bookmarks.begin(),plan.remove_bookmarks.end()),plan.remove_icon_pages,base::BindOnce(
            [](base::WeakPtr<Profile> profile,std::string token,bool forget_library,bool forget_journal,bool state_none,size_t logins_kept,base::OnceCallback<void(std::u16string)> done,bool cleaned) {
              if(!profile) return;
              if(!cleaned) {
                std::move(done).Run(u"Undo is not finished: some of what the import added (bookmarks or page icons) could not be taken out yet. What was undone stays undone; try Undo again.");
                return;
              }
              auto* prefs=profile->GetPrefs();
              if(forget_library) SetImportedLibrary(prefs,base::DictValue(),removals::Why::kPersonDeleted);  // (what it published unopened is deleted: a marker each)
              if(forget_journal) {auto jobs=prefs->GetDict(kJobs).Clone();jobs.Remove(token);prefs->SetDict(kJobs,std::move(jobs));}
              if(state_none) {prefs->ClearPref(kImportInPlacePref);prefs->ClearPref(kImportInPlaceUndoPref);}
              prefs->CommitPendingWrite();
              const std::string kept_note=import_default::KeptLoginsNote(logins_kept);
              std::move(done).Run(u"Import undone. This Profile is as it was before it. Pages, folders and page icons the import added were removed; what you made since stayed. Other Profiles and the source browser were not touched."+
                                  (kept_note.empty()?std::u16string():u" "+base::UTF8ToUTF16(kept_note)));
            },profile,token_text,forget_library,forget_journal,state_none,logins_kept,std::move(done)));
      },profile->GetWeakPtr(),std::move(done)));
}
class ImportView : public views::View, public ui::SelectFileDialog::Listener,
                   public ProfileAttributesStorageObserver {
  METADATA_HEADER(ImportView,views::View)
 public:
  ImportView(content::WebContents* contents, BrowserWindowInterface* browser)
      : origin_(Profile::FromBrowserContext(contents->GetBrowserContext())->GetWeakPtr()),
        host_(contents->GetWeakPtr()),
        window_(browser ? browser->GetWeakPtr() : nullptr) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (auto* account = cloud::CloudAccount::ForProfile(origin_.get())) account->Refresh();
#endif
    profile_observation_.Observe(&g_browser_process->profile_manager()->GetProfileAttributesStorage());
    // A first setup that was cut short in the middle of an import into Default is put back before anything else.
    RecoverInPlaceImportImpl(origin_.get());
    // As high as the screen has room for with the sheet's title and frame: at 150% on a laptop the button at the bottom would be below the screen. The list above it scrolls.
    const int room=display::Screen::Get()->GetDisplayNearestWindow(contents->GetTopLevelNativeWindow()).work_area().height();
    SetPreferredSize(gfx::Size(620,std::clamp(room-72,480,680)));
    auto* layout=SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,gfx::Insets(20),12));
#if BUILDFLAG(IS_WIN)
    // Windows keeps some of a running browser's files, its open tabs first, to itself.
    auto description=std::make_unique<views::Label>(u"Each source Profile becomes a Crescent Profile with its Spaces, icons, colours, folders, pinned pages and Favorites. The source browser is never changed; quit it first so that all of it can be read. Pages load when first opened.");
#else
    auto description=std::make_unique<views::Label>(u"Each source Profile becomes a Crescent Profile with its Spaces, icons, colours, folders, pinned pages and Favorites. The source browser can stay open and is never changed. Pages load when first opened.");
#endif
    description->SetMultiLine(true); description_=AddChildView(std::move(description));
    std::vector<ui::SimpleComboboxModel::Item> names;
    for(const auto& source:kImportSources) names.emplace_back(base::UTF8ToUTF16(source.name));
    source_=AddChildView(std::make_unique<views::Combobox>(std::make_unique<ui::SimpleComboboxModel>(std::move(names))));
    source_->GetViewAccessibility().SetName(u"Import from");
    source_->SetSelectedIndex(0);
    source_->SetCallback(base::BindRepeating(&ImportView::SourceChanged,weak_.GetWeakPtr()));
    limits_=AddChildView(std::make_unique<views::Label>());
    limits_->SetMultiLine(true);
    limits_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
#if BUILDFLAG(IS_WIN)
    constexpr char16_t kNever[]=u"Cookies, history and saved passwords are never read: Crescent doesn’t import another browser’s passwords on a PC. ";
#else
    constexpr char16_t kNever[]=u"Cookies and history are never read, and saved passwords only if you choose. ";
#endif
    auto never=std::make_unique<views::Label>(kNever+base::UTF8ToUTF16(kUnsupportedImportSources));
    never->SetMultiLine(true);never->SetHorizontalAlignment(gfx::ALIGN_LEFT);never_=AddChildView(std::move(never));
    path_=AddChildView(std::make_unique<views::Textfield>());
    path_->SetPlaceholderText(u"Browser data folder (absolute path)");
    path_->GetViewAccessibility().SetName(u"Browser data folder");
    path_changed_=path_->AddTextChangedCallback(base::BindRepeating(&ImportView::Reset,weak_.GetWeakPtr()));
    preview_=AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&ImportView::PreviewPath,weak_.GetWeakPtr()),u"Preview import"));
    choose_=AddChildView(std::make_unique<views::LabelButton>(base::BindRepeating(&ImportView::Choose,weak_.GetWeakPtr()),u"Choose browser data folder…"));
    status_=AddChildView(std::make_unique<views::Label>());
    status_->SetMultiLine(true);
    status_->GetViewAccessibility().SetDescription(u"Import status");
    bar_=AddChildView(std::make_unique<views::ProgressBar>());
    bar_->SetPreferredHeight(6);
    bar_->GetViewAccessibility().SetName(u"Import progress");
    bar_->SetVisible(false);
    auto scroll=std::make_unique<views::ScrollView>(); crescent::UseSubtleScrollBars(scroll.get(), ui::kColorLabelForeground); scroll->ClipHeightTo(0,420);
    auto list=std::make_unique<views::View>();
    list->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical,gfx::Insets(),8));
    rows_=scroll->SetContents(std::move(list));
    auto* scrolling=AddChildView(std::move(scroll));layout->SetFlexForView(scrolling,1);
    import_=AddChildView(std::make_unique<views::LabelButton>(base::BindRepeating(&ImportView::Start,weak_.GetWeakPtr()),u"Import selected Profiles"));
    import_->SetEnabled(false);
    Describe();
  }
  ~ImportView() override {
    if(picker_) picker_->ListenerDestroyed();
    // The sheet is gone, saved or not: the welcome page moves on only from a run that saved and then closed.
    if(auto* run=FindRun(run_)) run->closed=true;
  }
  // The welcome page's id for this sheet (new: ShowBrowserImportFor checked): from now on what becomes of it is
  // recorded under that id, whether the import starts by itself or the person chooses (and perhaps finds the
  // source folder) here.
  void TrackRun(const std::string& run) { if(AddRun(run)) run_=run; }
  // Onboarding hand-off: select a detected source folder and preview it. With `auto_run` the welcome page already
  // chose the Profiles and the passwords: the import starts when the preview is read and the sheet closes itself
  // when it is saved. Without it the person reviews and confirms the import here.
  void Preset(const std::string& browser,const base::FilePath& path,scoped_refptr<SourceSafeStorage> key,
              std::optional<ImportAutoRun> auto_run) {
    const auto* source=FindImportSource(browser);
    if(!source) return;
    // Only a source found in its usual folder, with Profiles the page chose, runs by itself: one the person must
    // find, or one with nothing chosen on the page, is chosen here.
    if(path.IsAbsolute() && auto_run && !auto_run->tokens.empty()) auto_run_=std::move(auto_run);
    size_t index=0;
    for(const auto& candidate:kImportSources) { if(&candidate==source) break; ++index; }
    source_->SetSelectedIndex(index);
    // The welcome page asked for this browser and counts the run as that browser's import: the person may find
    // its folder here, but not switch to another browser.
    if(!run_.empty()) { source_locked_=true; source_->SetEnabled(false); }
    Describe();
    // The welcome page's key, so macOS doesn't ask twice for one import.
    if(key && key->account()==source->safe_storage && !key->locked()) key_=std::move(key);
    // Not found in its usual folder: the person chooses it here.
    if(!path.IsAbsolute()) return;
    path_->SetText(path.AsUTF16Unsafe());
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&ImportView::PreviewPath,weak_.GetWeakPtr()));
  }
 private:
  void Status(std::u16string text) { status_->SetText(text); InvalidateLayout(); }
  void CloseSheet() { if(auto* widget=GetWidget()) widget->Close(); }
  const ImportSourceInfo& Source() const {
    return base::span(kImportSources)[std::min(source_->GetSelectedIndex().value_or(0),std::size(kImportSources)-1)];
  }
  // What the chosen browser brings, what stays behind, and where its folder is.
  void Describe() {
    const auto& source=Source();
    std::u16string text=base::UTF8ToUTF16(source.name)+u" brings "+base::UTF8ToUTF16(source.brings)+u".";
    if(!source.left_out.empty()) text+=u" "+base::UTF8ToUTF16(source.left_out);
    if(source.id=="chromium")
#if BUILDFLAG(IS_WIN)
      text+=u" Also use this for another Chromium-based browser that isn’t listed: choose its data folder.";
#else
      text+=u" Also use this for another Chromium-based browser that isn’t listed: choose its data folder. What that "
            u"browser keeps only encrypted, and its saved passwords, stay behind: its key has its own name.";
#endif
    limits_->SetText(text);
    // A Crescent export is one file; the others are a data folder.
    path_->SetPlaceholderText(source.file?u"Export file (absolute path)":u"Browser data folder (absolute path)");
    path_->GetViewAccessibility().SetName(source.file?u"Export file":u"Browser data folder");
    choose_->SetText(source.file?u"Choose export file…":u"Choose browser data folder…");
    InvalidateLayout();
    if(source.file) {
      Status(u"Choose the file Settings › Advanced › Export Data… wrote (Crescent Data.json).");
      return;
    }
    const auto usual=UsualSourceFolderWords(source);
    Status(u"Choose "+base::UTF8ToUTF16(source.name)+u"’s data folder"+
           (usual.empty()?u", the one that holds its “Local State” file":u", usually "+base::UTF8ToUTF16(usual))+u".");
  }
  void SourceChanged() { Reset(); Describe(); }
  void Reset() { showing_results_=false;document_.clear(); profile_choices_.clear(); reviews_.clear(); ++review_generation_; passwords_=nullptr; rows_->RemoveAllChildViews(); import_->SetEnabled(false); UpdateIntro(); }
  // The bar moves through each selected Profile's steps; `name` also goes to
  // the status line and to the onboarding page.
  void Step(size_t step,std::u16string name) {
    if(selected_.empty() || index_>=selected_.size()) return;
    const double fraction=static_cast<double>(step)/kImportSteps;
    bar_->SetVisible(true);
    bar_->SetValue((static_cast<double>(index_)+fraction)/static_cast<double>(selected_.size()));
    const std::u16string prefix=selected_.size()>1?u"Profile "+base::NumberToString16(index_+1)+u" of "+
        base::NumberToString16(selected_.size())+u" · ":u"";
    Status(prefix+name+u"…");
    Progress()[*CurrentLibrary().FindString("source_token")]={fraction,base::UTF16ToUTF8(name)};
  }
  // Reading and parsing have no known length: an animated bar.
  void Working(std::u16string text) { bar_->SetVisible(true); bar_->SetValue(-1); Status(std::move(text)); }
  void Busy(bool busy) {
    busy_=busy;
    if(!busy) { bar_->SetVisible(false); Progress().clear(); InvalidateLayout(); }
    source_->SetEnabled(!busy && !source_locked_);
    choose_->SetEnabled(!busy); path_->SetEnabled(!busy); preview_->SetEnabled(!busy); import_->SetEnabled(!busy&&!document_.empty());
    for(const auto& choice:profile_choices_) choice->SetEnabled(!busy);
    for(const auto& review:reviews_) { review.button->SetEnabled(!busy); if(review.panel) review.panel->SetControlsEnabled(!busy); }
    if(passwords_) passwords_->SetEnabled(!busy);
  }
  const base::DictValue& CurrentLibrary() const {return (*document_.FindList("profiles"))[selected_[index_]].GetDict();}
  void Choose() {
    if(!origin_ || picker_ || (!window_ && !host_)) return;
    Reset();
    picker_=ui::SelectFileDialog::Create(this,std::make_unique<ChromeSelectFilePolicy>(window_ ? window_->GetTabStripModel()->GetActiveWebContents() : host_.get()));
    if(Source().file) {
      // A Crescent export: one JSON file.
      ui::SelectFileDialog::FileTypeInfo types;
      types.extensions={{FILE_PATH_LITERAL("json")}};
      picker_->SelectFile(ui::SelectFileDialog::SELECT_OPEN_FILE,u"Choose a Crescent export",base::FilePath(),&types,1,
          FILE_PATH_LITERAL("json"),GetWidget()->GetNativeWindow());
      return;
    }
    // On a PC it opens where the browser keeps its data (hidden under AppData).
    picker_->SelectFile(ui::SelectFileDialog::SELECT_FOLDER,u"Choose source browser data folder",
        SourcePickerStart(Source(),SystemImportFolders()),nullptr,0,
        base::FilePath::StringType(),GetWidget()->GetNativeWindow());
  }
  void FileSelectionCanceled() override {
    picker_=nullptr; Status(Source().file?u"File selection canceled.":u"Folder selection canceled.");
  }
  void FileSelected(const ui::SelectedFileInfo& file,int) override {
    picker_=nullptr; path_->SetText(file.path().AsUTF16Unsafe()); PreviewPath();
  }
  void PreviewPath() {
    if(!origin_) return;
    std::u16string typed(path_->GetText());
#if BUILDFLAG(IS_WIN)
    // Explorer's "Copy as path" puts the path in quotes.
    base::TrimString(typed,u"\"",&typed);
#endif
    const auto path=base::FilePath::FromUTF16Unsafe(typed);
    Reset(); Busy(true); Working(Source().file?u"Reading the export…":u"Reading the browser’s saved files…");
    const std::string browser(Source().name);
    source_root_=path; source_browser_=browser;
    // First find out whether macOS will ask for the source's key, so the
    // sheet can say why before it does.
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE,{base::MayBlock(),base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&SourceNeedsKey,path,browser),
        base::BindOnce(&ImportView::ReadSnapshot,weak_.GetWeakPtr(),path,browser));
  }
  void ReadSnapshot(base::FilePath path,std::string browser,bool needs_key) {
    if(needs_key) Working(KeychainNote());
    // One key per source while the sheet is open, so macOS asks at most once
    // per import; after a refusal the next preview asks again.
    if(!key_ || key_->account()!=Source().safe_storage || key_->locked())
      key_=base::MakeRefCounted<SourceSafeStorage>(Source().safe_storage);
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE,{base::MayBlock(),base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&ReadBrowserImportSnapshot,path,browser,key_),
        base::BindOnce(&ImportView::SnapshotReady,weak_.GetWeakPtr()));
  }
  // What macOS's Keychain prompt is about, in the source's own words.
  std::u16string KeychainNote() const { return base::UTF8ToUTF16(crescent::KeychainNote(Source())); }
  void SnapshotReady(ImportSnapshotBytes bytes) {
    if(!bytes.error.empty()) { Status(base::UTF8ToUTF16(bytes.error)); Busy(false); return; }
    source_running_=bytes.source_running;
    Working(u"Reading "+base::NumberToString16(std::max<size_t>(1,bytes.json.size()/(1024*1024)))+
            u" MB of Spaces, folders and pages in the isolated parser…");
    parser_.reset();
    content::ServiceProcessHost::Launch(parser_.BindNewPipeAndPassReceiver(),
        content::ServiceProcessHost::Options().WithDisplayName("Crescent import parser").Pass());
    parser_.set_disconnect_handler(base::BindOnce(&ImportView::ParserFailed,weak_.GetWeakPtr()));
    // Parsing time grows with the snapshot: 30 s plus 1 s per 2 MB (about
    // 90 s at the 128 MB transport limit).
    const auto timeout=base::Seconds(30)+base::Seconds(static_cast<int64_t>(bytes.json.size()/(2*1024*1024)));
    parse_timeout_.Start(FROM_HERE,timeout,base::BindOnce(&ImportView::ParserFailed,weak_.GetWeakPtr()));
    parser_->NormalizeSnapshot(bytes.json,bytes.instance,base::BindOnce(&ImportView::Parsed,weak_.GetWeakPtr()));
  }
  void ParserFailed() {
    parse_timeout_.Stop();parser_.reset();
    Status(u"The isolated import parser stopped or timed out. Nothing was imported. You can retry.");Busy(false);
  }
  void Parsed(base::DictValue document,const std::string& error) {
    parse_timeout_.Stop();parser_.reset();
    const auto* profiles=document.FindList("profiles");
    if(error.empty()) {
      if(!profiles || profiles->empty() || profiles->size()>256) {ParserFailed();return;}
      size_t count=0;
      for(const auto& p:*profiles) {
        const auto* library=p.GetIfDict();
        if(!library || library->empty() || !IsValidImportedLibrary(*library) ||
            !library->FindString("name") || !library->FindString("source_token") ||
            !library->FindList("extensions") || !library->FindList("issues")) {ParserFailed();return;}
        count+=library->FindList("nodes")->size();
      }
      if(count>kImportMaxNodes) {ParserFailed();return;}
    }
    BrowserImportResult result;result.document=std::move(document);result.error=error;Decoded(std::move(result));
  }
  void Decoded(BrowserImportResult result) {
    if(!result.error.empty()) { Status(base::UTF8ToUTF16(result.error)); Busy(false); return; }
    document_=std::move(result.document);
    size_t nodes=0;
    EncryptedFiles encrypted;
    for(const auto& value:*document_.FindList("profiles")) {
      const auto& p=value.GetDict();
      const auto count=p.FindList("nodes")->size(); nodes+=count;
      const auto files=FindEncryptedFiles(p.FindList("issues"));
      encrypted.not_read|=files.not_read; encrypted.older_copy|=files.older_copy;
      auto line=std::make_unique<views::View>();
      line->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,gfx::Insets(),8));
      auto* choice=line->AddChildView(std::make_unique<views::Checkbox>(base::UTF8ToUTF16(*p.FindString("name"))+u" — "+
          base::NumberToString16(count)+u" items, "+base::NumberToString16(p.FindList("extensions")->size())+u" extensions pending"));
      choice->SetChecked(true);profile_choices_.push_back(choice);
      const size_t at=profile_choices_.size()-1;
      ProfileReview review;
      review.button=line->AddChildView(std::make_unique<views::LabelButton>(
          base::BindRepeating(&ImportView::ToggleReview,weak_.GetWeakPtr(),at),u"Review what comes…"));
      review.button->GetViewAccessibility().SetName(u"Review what comes from "+base::UTF8ToUTF16(*p.FindString("name")));
      rows_->AddChildView(std::move(line));
      auto slot=std::make_unique<views::View>();
      slot->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical));
      review.slot=rows_->AddChildView(std::move(slot));
      reviews_.push_back(std::move(review));
    }
#if !BUILDFLAG(IS_WIN)
    // Saved passwords come across only when asked for (owner decision
    // 2026-11-16). Firefox and Zen keep theirs in a format Crescent doesn't read.
    // A PC offers none (SourceSafeStorage::CanRead); never_ says so.
    if(!Source().safe_storage.empty()) {
      passwords_=rows_->AddChildView(std::make_unique<views::Checkbox>(u"Also import saved passwords. macOS will ask "
          u"to let Crescent use “"+base::UTF8ToUTF16(KeychainItem(Source()))+u"”."));
      passwords_->SetChecked(false);
    }
#endif
    if(const auto text=EncryptedFilesNote(Source(),key_?key_->state():SourceSafeStorage::State::kNotAsked,
                                          encrypted,"Choose Preview import again");!text.empty()) {
      auto note=std::make_unique<views::Label>(base::UTF8ToUTF16(text));
      note->SetMultiLine(true);note->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      rows_->AddChildView(std::move(note));
    }
    // What stays behind or changes, said in words (not as issue codes). With
    // several Profiles each line starts with the Profile it is about.
    {
      const bool several=document_.FindList("profiles")->size()>1;
      size_t shown=0,more=0;
      for(const auto& value:*document_.FindList("profiles")) {
        const auto& p=value.GetDict();
        for(const auto& sentence:ImportLeftOutSentences(*p.FindList("issues"))) {
          if(shown>=12) {++more;continue;}
          ++shown;
          auto note=std::make_unique<views::Label>((several?base::UTF8ToUTF16(*p.FindString("name"))+u": ":u"")+base::UTF8ToUTF16(sentence));
          note->SetMultiLine(true);note->SetHorizontalAlignment(gfx::ALIGN_LEFT);
          rows_->AddChildView(std::move(note));
        }
      }
      if(more) {
        auto note=std::make_unique<views::Label>(u"And "+base::NumberToString16(more)+u" more notes.");
        note->SetHorizontalAlignment(gfx::ALIGN_LEFT);rows_->AddChildView(std::move(note));
      }
    }
    bool held=false;
    for(const auto& value:*document_.FindList("profiles"))
      held|=ImportSourceHeldFiles(*value.GetDict().FindList("issues"));
    std::u16string open;
    if(held) open=u" The source browser is open and some of its files couldn’t be read (noted above). Quit it, then choose Preview import again.";
    else if(source_running_) open=u" The source browser is open: Crescent read its saved files without changing them, so pages opened in the last few seconds may be missing. Quit it first for a complete copy.";
    Status(base::NumberToString16(document_.FindList("profiles")->size())+u" Profiles, "+base::NumberToString16(nodes)+u" items. "+
        u"Unsupported items stay saved but cannot run. Extension installation requires a separate review."+open);
    Busy(false);
    StartChosenOnPage();
  }
  // The welcome page's choices, applied once to this preview: the Profiles it ticked (by source token; one it
  // did not list, such as one added since, stays unticked) and the passwords box, then the import starts.
  void StartChosenOnPage() {
    if(!auto_run_ || auto_started_ || document_.empty()) return;
    auto_started_=true;
    size_t found=0;
    for(size_t i=0;i<profile_choices_.size();++i) {
      const auto* token=LibraryAt(i).FindString("source_token");
      const bool chosen=token && std::ranges::contains(auto_run_->tokens,*token);
      profile_choices_[i]->SetChecked(chosen);
      found+=chosen;
    }
    if(passwords_) passwords_->SetChecked(auto_run_->passwords);
    // A Profile the page chose is not in this preview (the source changed in between): nothing starts by itself,
    // the person sees what is here now and chooses.
    if(found!=auto_run_->tokens.size()) {
      auto_run_.reset();
      Status(base::UTF8ToUTF16(Source().name)+u" changed since Welcome read it. Check the Profiles here, then import.");
      return;
    }
    Start();
    // Start refused (for example, this Mac may not import for its account): the sheet stays to say why.
    if(!busy_) auto_run_.reset();
  }
  // While a review is open the explanations above the list make room for it.
  void UpdateIntro() {
    bool reviewing=false;
    for(const auto& review:reviews_) reviewing|=review.panel && review.panel->GetVisible();
    description_->SetVisible(!reviewing);limits_->SetVisible(!reviewing);never_->SetVisible(!reviewing);
    InvalidateLayout();
  }
  const base::DictValue& LibraryAt(size_t i) const {return (*document_.FindList("profiles"))[i].GetDict();}
  // One source Profile's review: opened from its button, built against the
  // library an earlier import from the same source saved (what came, what was
  // left out), so the boxes start where the last import ended.
  void ToggleReview(size_t i) {
    if(i>=reviews_.size() || document_.empty()) return;
    auto& review=reviews_[i];
    if(review.panel) {
      const bool show=!review.panel->GetVisible();
      review.panel->SetVisible(show);
      review.button->SetText(show?u"Hide review":u"Review what comes…");
      UpdateIntro();
      return;
    }
    if(review.loading || !origin_ || !g_browser_process->profile_manager()) return;
    const auto token=*LibraryAt(i).FindString("source_token");
    const auto& jobs=origin_.get()->GetPrefs()->GetDict(kJobs);
    if(const auto* existing=jobs.FindString(token)) {
      const auto path=g_browser_process->profile_manager()->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(*existing));
      if(*existing==path.BaseName().AsUTF8Unsafe() &&
         g_browser_process->profile_manager()->GetProfileAttributesStorage().GetProfileAttributesWithPath(path)) {
        review.loading=true;
        review.button->SetText(u"Reading the earlier import…");
        profiles::LoadProfileAsync(path,base::BindOnce(&ImportView::ReviewStored,weak_.GetWeakPtr(),i,review_generation_,token));
        return;
      }
    }
    OpenReview(i,base::DictValue());
  }
  void ReviewStored(size_t i,size_t generation,std::string token,Profile* profile) {
    if(!origin_ || generation!=review_generation_ || i>=reviews_.size()) return;
    reviews_[i].loading=false;
    base::DictValue stored;
    if(profile) {
      const auto& library=profile->GetPrefs()->GetDict(kImportedLibraryPref);
      const auto* actual=library.FindString("source_token");
      if(actual && *actual==token) stored=library.Clone();
    }
    OpenReview(i,std::move(stored));
  }
  void OpenReview(size_t i,base::DictValue stored) {
    auto& review=reviews_[i];
    auto built=BuildImportReview(LibraryAt(i),stored);
    review.choices=review.edited?review.choices:DefaultImportChoices(built);
    auto panel=std::make_unique<ImportReviewPanel>(std::move(built),review.choices,
        base::BindRepeating(&ImportView::ReviewChanged,weak_.GetWeakPtr(),i));
    review.panel=review.slot->AddChildView(std::move(panel));
    if(busy_) review.panel->SetControlsEnabled(false);
    review.button->SetText(u"Hide review");
    UpdateIntro();
  }
  void ReviewChanged(size_t i,const ImportChoices& choices) {
    if(i>=reviews_.size()) return;
    reviews_[i].choices=choices;reviews_[i].edited=true;
  }
  // What the person leaves out of source Profile `i`: their ticks, or the
  // defaults (what an earlier import left out, and pages already there).
  ImportChoices ChoicesFor(size_t i,const base::DictValue& stored) const {
    if(i<reviews_.size() && reviews_[i].edited) return reviews_[i].choices;
    return DefaultImportChoices(BuildImportReview(LibraryAt(i),stored));
  }
  void Start() {
    if(!origin_ || document_.empty() || !g_browser_process->profile_manager()) return;
    if(origin_.get()->GetPrefs()->GetBoolean(prefs::kForceEphemeralProfiles)) { Status(u"Your administrator requires temporary Profiles; durable import is unavailable."); return; }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    auto* account = cloud::CloudAccount::ForProfile(origin_.get());
    if (!account || !account->MayImportHere()) {
      Status(u"Open Welcome to Crescent to check your account’s Hub. Run shared imports on the hosting " CRESCENT_PEER ".");
      return;
    }
#endif
    selected_.clear();
    for(size_t i=0;i<profile_choices_.size();++i) if(profile_choices_[i]->GetChecked()) selected_.push_back(i);
    if(selected_.empty()) {Status(u"Select at least one source Profile to import.");return;}
    import_passwords_=passwords_ && passwords_->GetChecked();
    passwords_added_=0; passwords_unreadable_=0; passwords_kept_=0; passwords_locked_=false; passwords_busy_=false;
    passwords_store_failed_=false;
    Busy(true); index_=0; created_=0; updated_=0; skipped_=0; bookmarks_failed_=false; new_bookmarks_.clear(); paths_.clear(); Next();
  }
  void Next() {
    if(!origin_) return;
    if(index_>=selected_.size()) {
      // Saved passwords alone count: a Profile imported before can come again for its passwords only.
      const bool saved=created_>0 || updated_>0 || (import_passwords_ && !passwords_locked_ && passwords_added_>0);
      std::u16string summary=saved?u"Import saved.":u"Nothing imported.";
      if(created_>0 || updated_>0) {
        summary=u"Import saved. "+base::NumberToString16(created_)+u" new Profiles";
        if(updated_) summary+=u", "+base::NumberToString16(updated_)+u" new items added to Profiles imported before";
        summary+=u".";
      }
      if(skipped_) summary+=u" "+base::NumberToString16(skipped_)+(skipped_==1?u" Profile was skipped: nothing in it was left to bring.":
                                                                      u" Profiles were skipped: nothing in them was left to bring.");
      if(bookmarks_failed_) summary+=u" Some new bookmarks couldn’t be added.";
      if(import_passwords_) {
        if(passwords_locked_)
          summary+=u" "+base::UTF8ToUTF16(PasswordsNotImportedNote(Source(),key_?key_->state():SourceSafeStorage::State::kDenied));
        else summary+=u" "+base::NumberToString16(passwords_added_)+(passwords_added_==1?u" saved password":u" saved passwords")+u" added.";
        if(passwords_kept_) summary+=u" "+base::NumberToString16(passwords_kept_)+
            (passwords_kept_==1?u" was already saved in Crescent and was left as it is.":u" were already saved in Crescent and were left as they are.");
        if(passwords_unreadable_) summary+=u" "+base::NumberToString16(passwords_unreadable_)+u" couldn’t be read and were left out.";
        if(passwords_busy_) summary+=u" "+base::UTF8ToUTF16(Source().name)+u" was saving passwords while Crescent read them, so "
            u"some were left out. Quit it and import again to include them.";
        if(passwords_store_failed_) summary+=u" Some saved passwords weren’t added: Crescent couldn’t read the new Profile’s passwords to check for ones already there.";
      }
      Status(paths_.empty()?summary:summary+u" Open one below to inspect its imported pages.");
      showing_results_=true;ShowResults();
      Busy(false); import_->SetEnabled(false);
      // The source marks a completed batch, including one that brought nothing.
      if(auto* run=FindRun(run_)) {
        run->saved=saved; run->source=std::string(Source().id); run->created=created_; run->updated=updated_;
      }
      // Welcome shows the outcome, so the sheet closes after a moment to read the summary. It stays when
      // something went wrong that only this summary explains.
      const bool explain=bookmarks_failed_ || (import_passwords_ && (passwords_locked_ || passwords_store_failed_ || passwords_busy_ ||
                                                                       passwords_unreadable_));
      if(auto_run_ && !explain) {
        auto_run_.reset();
        base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE,
            base::BindOnce(&ImportView::CloseSheet,weak_.GetWeakPtr()),base::Milliseconds(1500));
      }
      return;
    }
    const auto& library=CurrentLibrary();
    const auto token=*library.FindString("source_token");
    const auto& jobs=origin_.get()->GetPrefs()->GetDict(kJobs);
    if(const auto* existing=jobs.FindString(token)) {
      const auto path=g_browser_process->profile_manager()->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(*existing));
      if(*existing==path.BaseName().AsUTF8Unsafe() && g_browser_process->profile_manager()->GetProfileAttributesStorage().GetProfileAttributesWithPath(path)) {
        Step(0,u"Opening the Profile imported before");
        profiles::LoadProfileAsync(path,base::BindOnce(&ImportView::Existing,weak_.GetWeakPtr())); return;
      }
    }
    // A new Profile: what the person ticked, with every Space they left out gone.
    applied_=ApplyImportChoices(library,base::DictValue(),ChoicesFor(selected_[index_],base::DictValue()));
    if(applied_.empty()) {++skipped_;++index_;Next();return;}
    // First setup: the first source goes into the Profile Welcome runs in (Default) instead of a new one (import_default_policy.h).
    if(TakesDefault(token)) {Step(0,u"Opening your Profile");ImportIntoDefault(origin_.get());return;}
    Step(0,u"Creating the Profile");
    ProfileManager::CreateMultiProfileAsync(base::UTF8ToUTF16(*library.FindString("name")),profiles::GetPlaceholderAvatarIndex(),true,
        base::BindOnce(&ImportView::Created,weak_.GetWeakPtr()));
  }
  void ShowResults() {
    if(!origin_ || !showing_results_) return;
    profile_choices_.clear();reviews_.clear();++review_generation_;passwords_=nullptr;rows_->RemoveAllChildViews();UpdateIntro();
    const auto& jobs=origin_.get()->GetPrefs()->GetDict(kJobs);
    for(const auto& path:paths_) {
      auto* entry=g_browser_process->profile_manager()->GetProfileAttributesStorage().GetProfileAttributesWithPath(path);
      if(!entry || entry->IsOmitted()) continue;
      std::string token;
      for(const auto item:jobs) if(item.second.is_string() && item.second.GetString()==path.BaseName().AsUTF8Unsafe()) {
        token=item.first;break;
      }
      if(token.empty()) continue;
      const auto name=entry->GetLocalProfileName();
      // The Profile Welcome imported into is Default itself: it is undone, never removed.
      if(path==origin_.get()->GetPath()) {
        rows_->AddChildView(std::make_unique<views::LabelButton>(base::BindRepeating(&ImportView::UndoInPlace,weak_.GetWeakPtr()),u"Undo the import into this Profile: "+name));
        continue;
      }
      if (window_) rows_->AddChildView(std::make_unique<views::LabelButton>(base::BindRepeating(&ImportView::OpenOwnedProfile,weak_.GetWeakPtr(),path,token),u"Open imported Profile: "+name));
      rows_->AddChildView(std::make_unique<views::LabelButton>(base::BindRepeating(&ImportView::UndoProfile,weak_.GetWeakPtr(),path),u"Remove imported Profile: "+name));
    }
  }
  void OpenOwnedProfile(base::FilePath path,std::string token) {
    if(!origin_ || !g_browser_process->profile_manager()->GetProfileAttributesStorage().GetProfileAttributesWithPath(path)) return;
    profiles::LoadProfileAsync(path,base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window,base::FilePath path,std::string token,Profile* profile) {
      if(!window || !profile || profile->GetPath()!=path) return;
      const auto* actual=profile->GetPrefs()->GetDict(kImportedLibraryPref).FindString("source_token");
      // The imported Profile takes over this window (same-window switch).
      if(actual && *actual==token && g_browser_process->profile_manager()->GetProfileAttributesStorage().GetProfileAttributesWithPath(path))
        HandOffToProfile(window.get(),path,std::string());
    },window_,path,std::move(token)));
  }
  void OnProfileWasRemoved(const base::FilePath& path,const std::u16string&) override {
    if(!origin_) return;
    // Retire only receipts pointing at the removed directory. A later click
    // must not recreate a deleted Profile or authorize a reused directory.
    auto* prefs=origin_.get()->GetPrefs();auto jobs=prefs->GetDict(kJobs).Clone();
    std::vector<std::string> retired;
    for(const auto item:jobs) if(item.second.is_string() && item.second.GetString()==path.BaseName().AsUTF8Unsafe()) retired.emplace_back(item.first);
    for(const auto& token:retired) jobs.Remove(token);
    if(!retired.empty()) prefs->SetDict(kJobs,std::move(jobs));
    const auto count=std::erase(paths_,path);
    if(count && showing_results_) {
      Status(u"Imported Profile removed. Other Profiles and the source browser remain available.");
      // The storage notification may be synchronous with a modal callback;
      // rebuild the result controls only after that callback has returned.
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
          base::BindOnce(&ImportView::ShowResults,weak_.GetWeakPtr()));
    }
  }
  void UndoProfile(base::FilePath path) {
    if(!origin_ || path==origin_.get()->GetPath()) return;
    profiles::LoadProfileAsync(path,base::BindOnce(&ImportView::ConfirmUndo,weak_.GetWeakPtr(),path));
  }
  void ConfirmUndo(base::FilePath path,Profile* profile) {
    auto* manager=g_browser_process->profile_manager();
    if(!origin_ || !profile || !manager || manager->GetNumberOfProfiles()<=1) return;
    const auto* token=profile->GetPrefs()->GetDict(kImportedLibraryPref).FindString("source_token");
    bool owned=false;
    if(token) for(const auto& item:*document_.FindList("profiles"))
      owned|=item.GetDict().FindString("source_token") && *item.GetDict().FindString("source_token")==*token;
    if(!owned) {Status(u"This Profile no longer matches the import. It was not removed.");return;}
    // The same dialog as every other way of deleting a Profile (decision A1: the confirmation always): the typed name, what goes with it and what happens to Spaces added since the import.
    // The Profile is kept loaded until it has read what it holds (it loads it again itself).
    ShowDeleteProfileDialog(GetWidget()->GetNativeWindow(), path,
        u"This removes the entire Crescent Profile the import made, including tabs, bookmarks, history and extensions added or changed since the import. Other Profiles and the source browser stay intact.");
  }
  void Existing(Profile* profile) {
    if(!origin_) return;
    const auto token=*CurrentLibrary().FindString("source_token");
    if(profile && profile->GetPrefs()->GetDict(kImportedLibraryPref).FindString("source_token") &&
        *profile->GetPrefs()->GetDict(kImportedLibraryPref).FindString("source_token")==token) {
      const auto& stored_library=profile->GetPrefs()->GetDict(kImportedLibraryPref);
      // What the person ticks, on top of what this Profile already has.
      applied_=ApplyImportChoices(CurrentLibrary(),stored_library,ChoicesFor(selected_[index_],stored_library));
      // Nothing of this source's is left to bring (its Spaces are gone or left
      // out): the Profile stays as it is and the rest of the batch goes on.
      if(applied_.empty()) {++skipped_;Progress().erase(token);++index_;Next();return;}
      // Bookmarks an earlier update couldn't save are written again, whether
      // or not the source changed since.
      new_bookmarks_=PendingImportedBookmarks(stored_library);
      const auto* stored=stored_library.FindString("snapshot_digest");
      const auto* incoming=CurrentLibrary().FindString("snapshot_digest");
      const size_t previously_updated=updated_;
      if(!stored || !incoming || *stored!=*incoming || ImportLeftOutChanged(stored_library,applied_)) {
        // The source changed since its import (a running browser always
        // does): update that Profile by identity instead of refusing.
        Step(1,u"Adding what is new since the last import");
        if(!UpdateExisting(profile)) {
          Status(u"This source Profile changed in a way Crescent cannot merge into its previous import. The existing Profile was kept untouched.");
          Busy(false);return;
        }
      }
      auto* entry=g_browser_process->profile_manager()->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath());
      if(entry && entry->IsOmitted()) {
        keep_alive_=ScopedProfileKeepAlive::TryAcquire(profile,ProfileKeepAliveOrigin::kProfileCreationFlow);
        if(keep_alive_) SaveJournal(profile->GetWeakPtr());
        else {Status(u"Profile is shutting down. Retry after restart.");Busy(false);}
        return;
      }
      if(updated_>previously_updated) ImportedSources()[origin_->GetPath()].insert(std::string(Source().id));
      // Bookmarks this update brought (the Profile is published, so the first
      // import's bookmark step isn't run again), then icons for pages the
      // earlier import had no icon for.
      auto icons=base::BindOnce(&ImportView::AddIconsToExisting,weak_.GetWeakPtr(),profile->GetWeakPtr(),profile->GetPath(),token);
      if(new_bookmarks_.empty()) {std::move(icons).Run(true);return;}
      Step(3,u"Adding bookmarks");
      ApplyImportedBookmarks(profile,std::move(new_bookmarks_),std::move(icons));
      new_bookmarks_.clear();
      return;
    }
    // A directory/name can be reused after deletion. A mismatched token never
    // authorizes overwriting or removing that replacement Profile.
    auto jobs=origin_.get()->GetPrefs()->GetDict(kJobs).Clone(); jobs.Remove(token);
    origin_.get()->GetPrefs()->SetDict(kJobs,std::move(jobs)); Next();
  }
  void AddIconsToExisting(base::WeakPtr<Profile> profile,base::FilePath path,std::string token,bool bookmarks_added) {
    if(!origin_ || !profile) return;
    if(!bookmarks_added) {
      bookmarks_failed_=true;  // Still listed: the next import writes them.
    } else {
      auto library=profile->GetPrefs()->GetDict(kImportedLibraryPref).Clone();
      if(library.Find(kPendingBookmarksKey)) {
        SetPendingImportedBookmarks(library,{});
        profile->GetPrefs()->SetDict(kImportedLibraryPref,std::move(library));
      }
    }
    AddPageIconsAndPasswords(profile,base::BindOnce([](base::WeakPtr<ImportView> self,base::FilePath path,std::string token) {
      if(!self) return;
      Progress().erase(token);
      self->paths_.push_back(path); ++self->index_; self->Next();
    },weak_.GetWeakPtr(),path,token));
  }
  // Merges the current source snapshot into a Profile imported from it
  // before: new Spaces and folders are added, new pages become pending pins
  // (the Profile's windows create them), and what was already created or
  // edited is kept.
  bool UpdateExisting(Profile* profile) {
    auto* prefs=profile->GetPrefs();
    size_t added=0;
    auto merged=MergeImportedLibrary(prefs->GetDict(kImportedLibraryPref),applied_,&added);
    if(merged.empty()) return false;
    // The bookmarks that are new to this Profile, for a published one, with any
    // an earlier update couldn't save.
    std::set<std::string> new_bookmarks=PendingImportedBookmarks(prefs->GetDict(kImportedLibraryPref));
    {
      std::set<std::string> known;
      for(const auto& value:*prefs->GetDict(kImportedLibraryPref).FindList("nodes")) known.insert(*value.GetDict().FindString("id"));
      for(const auto& value:*merged.FindList("nodes")) {
        const auto& n=value.GetDict();
        if(*n.FindString("category")=="bookmark" && !n.FindBool("removed").value_or(false) && !known.contains(*n.FindString("id")))
          new_bookmarks.insert(*n.FindString("id"));
      }
    }
    auto organization=BuildImportedOrganization(merged);
    if(organization.registry.empty()) return false;
    auto registry=prefs->GetDict(kWorkspaceRegistryPref).Clone();
    if(!IsValidWorkspaceRegistry(registry)) return false;
    std::set<std::string> spaces;
    for(const auto& value:*registry.FindList("spaces")) spaces.insert(*value.GetDict().FindString("id"));
    for(const auto& value:*organization.registry.FindList("spaces")) {
      if(registry.FindList("spaces")->size()>=kMaxSpaces) break;
      if(spaces.insert(*value.GetDict().FindString("id")).second) registry.FindList("spaces")->Append(value.Clone());
    }
    if(!IsValidWorkspaceRegistry(registry)) return false;
    auto folders=prefs->GetDict(kSidebarFoldersPref).Clone();
    // Folders an import wrote: one the person has removed since stays
    // removed. (An import from before this was recorded: what it would have
    // written.)
    std::set<std::string> made_before;
    const auto& stored=prefs->GetDict(kImportedLibraryPref);
    if(const auto* made=stored.FindList(kMadeFoldersKey)) {
      for(const auto& value:*made) if(value.is_string()) made_before.insert(value.GetString());
    } else if(const auto earlier=BuildImportedOrganization(stored);const auto* list=earlier.folders.FindList("folders")) {
      for(const auto& value:*list) made_before.insert(*value.GetDict().FindString("id"));
    }
    std::set<std::string> made=made_before;
    if(const auto* incoming_folders=organization.folders.FindList("folders")) {
      if(folders.empty()) {folders.Set("version",1);folders.Set("folders",base::ListValue());}
      auto known=IndexSidebarFolders(folders);
      std::set<std::string> ids;
      for(const auto& [id,record]:known) ids.insert(id);
      for(const auto& value:*incoming_folders) {
        const auto& folder=value.GetDict();
        const auto& id=*folder.FindString("id");
        const auto* parent=folder.FindString("parent_id");
        if(ids.contains(id) || made_before.contains(id) || folders.FindList("folders")->size()>=kMaxSidebarFolders) continue;
        // Folders come parent first; one whose parent the user removed waits.
        if(parent && !parent->empty() && !ids.contains(*parent)) continue;
        folders.FindList("folders")->Append(folder.Clone());
        ids.insert(id);
        made.insert(id);
      }
      if(!IsValidSidebarFolders(folders,registry)) {
        folders=prefs->GetDict(kSidebarFoldersPref).Clone();
        made=made_before;
      }
    }
    SetSpaceRegistry(prefs,std::move(registry),removals::Why::kImported);
    if(!folders.empty()) SetSidebarFolders(prefs,std::move(folders),removals::Why::kImported);
    // A newer export's Archive adds to this Profile's (its look and settings are the Profile's own by now).
    if(const auto* source=merged.FindDict("crescent_profile"))
      if(const auto* archive=source->FindList("archive")) ImportArchive(prefs,*archive);
    merged.Remove("crescent_profile");
    // What the person leaves out now, for the next import.
    if(const auto* left_out=applied_.FindDict(kImportLeftOutKey)) merged.Set(kImportLeftOutKey,left_out->Clone());
    base::ListValue made_list;
    for(const auto& id:made) made_list.Append(id);
    merged.Set(kMadeFoldersKey,std::move(made_list));
    SetPendingImportedBookmarks(merged,new_bookmarks);
    new_bookmarks_=PendingImportedBookmarks(merged);
    prefs->SetDict(kImportedLibraryPref,std::move(merged));
    updated_+=added;
    return true;
  }
  // ---- The first source of a first setup goes into Default itself (import_default_policy.h) ----
  // Only in genuine first setup (the sheet is Welcome's, setup is not finished) and only while Default is untouched; the source that holds Default keeps it for a retry or a later update. Recoverable: the
  // transaction (InPlaceImport) is NOT owned by this sheet: it rolls back when a step fails, is rolled back at the Profile's next start when the browser quit in the middle, and Undo (below) takes the
  // import out later. Default keeps its sign-in, Hub id, import journal and Welcome prefs and is never made ephemeral or omitted.
  bool TakesDefault(const std::string& token) {
    Profile* origin=origin_.get();
    if(!origin || !origin->IsRegularProfile()) return false;
    import_default::Setup setup;
    setup.welcome_run=!run_.empty();
    setup.onboarding_completed=origin->GetPrefs()->GetBoolean(kOnboardingCompletedPref);
    import_default::Candidate candidate;
    candidate.token=token;
    candidate.eligible=!applied_.empty();
    const import_default::Decision decision=import_default::Decide(ReadInPlaceState(origin->GetPrefs()),setup,import_default::IsPristine(DefaultFacts(origin)),candidate);
    if(decision.target!=import_default::Target::kDefaultInPlace) return false;
    WriteInPlaceState(origin->GetPrefs(),decision.next);
    return true;
  }
  void ImportIntoDefault(Profile* profile) {
    if(!origin_ || !profile) return;
    const auto token=*CurrentLibrary().FindString("source_token");
    InPlaceImport::Begin(profile->GetWeakPtr(),applied_.Clone(),token,
        base::BindRepeating([](base::WeakPtr<ImportView> self,size_t step,std::u16string message) {if(self) self->Step(step,std::move(message));},weak_.GetWeakPtr()),
        base::BindOnce(&ImportView::InPlaceFinished,weak_.GetWeakPtr(),profile->GetWeakPtr()));
  }
  // The transaction ended (it ends whether or not this sheet is still open: a closed sheet gets no call). Saved: the sheet goes on to the icons and passwords; not saved: Default was put back.
  void InPlaceFinished(base::WeakPtr<Profile> profile,bool saved,std::u16string why) {
    if(!saved || !profile) {Status(std::move(why));Busy(false);return;}
    ImportedSources()[origin_->GetPath()].insert(std::string(Source().id));
    // The Welcome page leaves Favorites alone when the import brought its own (kept, so that a restart still knows): from what was imported, not from what the source supports.
    if(HasImportedFavorites(applied_)) NoteImportBroughtFavorites(profile.get());
    AddPageIconsAndPasswords(profile,base::BindOnce([](base::WeakPtr<ImportView> self,base::FilePath path) {
      if(!self) return;
      Progress().erase(*self->CurrentLibrary().FindString("source_token"));
      self->paths_.push_back(path);++self->index_;++self->created_;self->Next();
    },weak_.GetWeakPtr(),profile->GetPath()));
  }
  // Undo of that source (see UndoInPlaceImport).
  void UndoInPlace() {
    Profile* profile=origin_.get();
    if(!profile) return;
    Busy(true);
    UndoInPlaceImport(profile,base::BindOnce(&ImportView::UndoneInPlace,weak_.GetWeakPtr()));
  }
  void UndoneInPlace(std::u16string note) {
    paths_.clear();
    Status(std::move(note));
    Busy(false);
    ShowResults();
  }
  void Created(Profile* profile) {
    if(!origin_ || !profile) { Status(u"Profile creation failed. Previously imported Profiles remain available."); Busy(false);return; }
    keep_alive_=ScopedProfileKeepAlive::TryAcquire(profile,ProfileKeepAliveOrigin::kProfileCreationFlow);
    if(!keep_alive_) { Status(u"Profile is shutting down. Retry after restart."); Busy(false);return; }
    Step(1,u"Adding Spaces, folders and pages");
    const auto& library=applied_;
    // Native organization: Spaces with icon and colour, folders (splits
    // become folders), the Profile's emoji and colour. The pins themselves
    // are created as unloaded native pins when the Profile's window opens.
    auto organization=BuildImportedOrganization(library);
    if(organization.registry.empty()) { Status(u"Source exceeds destination Space limits. Nothing published for this Profile."); keep_alive_.reset(); Busy(false);return; }
    auto* prefs=profile->GetPrefs();
    SetSpaceRegistry(prefs,std::move(organization.registry),removals::Why::kImported);
    base::ListValue made;  // The folders this import writes (UpdateExisting).
    if(const auto* list=organization.folders.FindList("folders"))
      for(const auto& value:*list) made.Append(*value.GetDict().FindString("id"));
    if(!organization.folders.empty()) SetSidebarFolders(prefs,std::move(organization.folders),removals::Why::kImported);
    if(!organization.profile_icon.empty()) prefs->SetString(kProfileEmojiPref,organization.profile_icon);
    // A Crescent export brings its Profile's theme and settings; another
    // browser's Spaces colour Afterglow.
    if(const auto* crescent_profile=library.FindDict("crescent_profile")) {
      ApplyImportedProfile(prefs,*crescent_profile);
    } else if(organization.profile_color.size()==7) {
      uint32_t rgb=0;
      if(base::HexStringToUInt(organization.profile_color.substr(1),&rgb)) {
        ThemeSettings theme=ReadThemeSettings(prefs,Theme::kAfterglow);
        theme.theme=Theme::kAfterglow;theme.custom1=0xFF000000u|rgb;
        WriteThemeSettings(prefs,theme);
      }
    }
    auto stored=library.Clone();
    stored.Remove("crescent_profile");  // Applied above; not kept.
    stored.Set(kMadeFoldersKey,std::move(made));
    prefs->SetDict(kImportedLibraryPref,std::move(stored));
    auto jobs=origin_.get()->GetPrefs()->GetDict(kJobs).Clone();
    jobs.Set(*library.FindString("source_token"),profile->GetPath().BaseName().AsUTF8Unsafe());
    origin_.get()->GetPrefs()->SetDict(kJobs,std::move(jobs));
    SaveJournal(profile->GetWeakPtr());
  }
  void SaveFailed(base::WeakPtr<Profile> profile) {
    if(profile) {
      auto* entry=g_browser_process->profile_manager()->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath());
      if(entry) {entry->SetIsEphemeral(true);entry->SetIsOmitted(true);}
    }
    Status(u"Saving import data failed. The temporary Profile was not published; retry the import.");
    keep_alive_.reset();Busy(false);
  }
  void SaveJournal(base::WeakPtr<Profile> profile) {
    if(!origin_ || !profile) return;
    Step(2,u"Saving the import record");
    auto* origin=origin_.get();
    base::DictValue expected;expected.Set(kJobs,origin->GetPrefs()->GetDict(kJobs).Clone());
    CommitVerified(origin->GetPrefs(),origin->GetPath().Append(chrome::kPreferencesFilename),std::move(expected),
        base::BindOnce(&ImportView::Journaled,weak_.GetWeakPtr(),profile));
  }
  void Journaled(base::WeakPtr<Profile> profile,bool saved) {
    if(!saved) {SaveFailed(profile);return;}
    if(!profile) return;
    Step(3,u"Adding bookmarks");
    ApplyImportedBookmarks(profile.get(),base::BindOnce(&ImportView::BookmarksApplied,weak_.GetWeakPtr(),profile));
  }
  void BookmarksApplied(base::WeakPtr<Profile> profile,bool success) {
    if(!success || !profile) {Status(u"Bookmark storage failed. The temporary Profile was not published; retry the import.");keep_alive_.reset();Busy(false);return;}
    Step(4,u"Saving Spaces, folders and pages");
    base::DictValue expected;
    expected.Set(kImportedLibraryPref,profile->GetPrefs()->GetDict(kImportedLibraryPref).Clone());
    expected.Set(kWorkspaceRegistryPref,profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).Clone());
    // A Profile without imported folders never writes the folder pref.
    if(!profile->GetPrefs()->GetDict(kSidebarFoldersPref).empty())
      expected.Set(kSidebarFoldersPref,profile->GetPrefs()->GetDict(kSidebarFoldersPref).Clone());
    CommitVerified(profile->GetPrefs(),profile->GetPath().Append(chrome::kPreferencesFilename),std::move(expected),
        base::BindOnce(&ImportView::Publish,weak_.GetWeakPtr(),profile));
  }
  void Publish(base::WeakPtr<Profile> profile,bool saved) {
    if(!saved) {SaveFailed(profile);return;}
    if(!origin_ || !profile || !g_browser_process->profile_manager()) return;
    auto* entry=g_browser_process->profile_manager()->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath());
    if(!entry || profile->GetPrefs()->GetBoolean(prefs::kForceEphemeralProfiles)) { Status(u"Profile publication blocked by policy or shutdown.");keep_alive_.reset();Busy(false);return; }
    Step(5,u"Publishing the Profile");
    // Chromium requires visibility before making a Profile non-ephemeral. The journal,
    // bookmarks and organization are durable before this visibility transition;
    // Local State failure restores ephemeral/omitted state in that order.
    entry->SetIsOmitted(false);entry->SetIsEphemeral(false);
    base::DictValue expected;
    expected.Set("profile.info_cache."+profile->GetPath().BaseName().AsUTF8Unsafe()+".is_ephemeral",false);
    // The Profile stays once Local State has it, even if this sheet closes before the answer: the source is recorded then, not by the sheet.
    CommitVerified(g_browser_process->local_state(),g_browser_process->profile_manager()->user_data_dir().Append(chrome::kLocalStateFilename),
        std::move(expected),base::BindOnce([](base::FilePath origin,std::string source,base::WeakPtr<ImportView> self,
                                              base::WeakPtr<Profile> profile,bool saved) {
          if(saved) ImportedSources()[origin].insert(source);
          if(self) self->Published(profile,saved);
        },origin_->GetPath(),std::string(Source().id),weak_.GetWeakPtr(),profile));
  }
  void Published(base::WeakPtr<Profile> profile,bool saved) {
    if(!saved) {SaveFailed(profile);return;}
    if(!origin_ || !profile) return;
    auto* entry=g_browser_process->profile_manager()->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath());
    if(!entry) {SaveFailed(profile);return;}
    entry->SetIsOmitted(false);
    // This Profile is available even if optional imports or later Profiles fail.
    ImportedSources()[origin_->GetPath()].insert(std::string(Source().id));
    AddPageIconsAndPasswords(profile,base::BindOnce([](base::WeakPtr<ImportView> self,base::FilePath path) {
      if(!self) return;
      Progress().erase(*self->CurrentLibrary().FindString("source_token"));
      self->paths_.push_back(path); ++self->index_; ++self->created_; self->keep_alive_.reset(); self->Next();
    },weak_.GetWeakPtr(),profile->GetPath()));
  }
  void AddPageIconsAndPasswords(base::WeakPtr<Profile> profile,base::OnceClosure done) {
    AddPageIcons(profile,base::BindOnce(&ImportView::AddPasswords,weak_.GetWeakPtr(),profile,std::move(done)));
  }
  // Page icons, so a tab shows its site's icon before it is ever opened. From the source first: the picture Arc keeps for the item itself, then the source Profile's Favicons
  // database (the page's own icon, else one of the same site); then a picture of another imported page of the same site; and for the pages of the sidebar that still have none,
  // the site's own /favicon.ico (site_icon_fetch.h). Files are read without parsing and decoded in the sandboxed parser; the Profile stores the results. Best effort: a step that
  // fails leaves its pages to the next one.
  void AddPageIcons(base::WeakPtr<Profile> profile,base::OnceClosure done) {
    // Icons only for what comes: pages left out of the import aren't stored.
    const auto& library=applied_;
    const auto* key=library.FindString("source_profile");
    if(!profile || !key || source_root_.empty()) {std::move(done).Run();return;}
    Step(6,u"Adding page icons");
    icons_wanted_.clear();icons_in_sidebar_.clear();icons_found_.clear();
    std::vector<std::pair<std::string,std::string>> pages;
    if(const auto* nodes=library.FindList("nodes")) for(const auto& value:*nodes) {
      const auto& node=value.GetDict();
      const auto* kind=node.FindString("kind");const auto* url=node.FindString("url");
      if(!kind || !url || *kind!="tab") continue;
      const GURL page(*url);
      if(!page.is_valid() || !page.SchemeIsHTTPOrHTTPS()) continue;
      icons_wanted_.insert(page.spec());
      const auto* category=node.FindString("category");const auto* item=node.FindString("source_key");
      if(category && *category!="bookmark") icons_in_sidebar_.insert(page.spec());
      if(item) pages.emplace_back(*item,page.spec());
    }
    icons_done_=std::move(done);
    if(icons_wanted_.empty()) {IconsFinished();return;}
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE,{base::MayBlock(),base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&ReadSourcePageIcons,source_root_,source_browser_,*key,std::move(pages)),
        base::BindOnce(&ImportView::IconsRead,weak_.GetWeakPtr(),profile));
  }
  // One sandboxed parser for a Profile's page icons and then its passwords.
  mojom::BrowserImportParser* ProfileParser() {
    if(!profile_parser_.is_bound())
      content::ServiceProcessHost::Launch(profile_parser_.BindNewPipeAndPassReceiver(),
          content::ServiceProcessHost::Options().WithDisplayName("Crescent import parser").Pass());
    return profile_parser_.get();
  }
  // One step of the decoding that stopped (the parser went, or ran out of time): what was found so far is kept, the parser is not used again, and `next` goes on.
  void WatchIconParser(base::TimeDelta time,base::OnceClosure next) {
    auto [gone,late]=base::SplitOnceCallback(base::BindOnce([](base::WeakPtr<ImportView> self,base::OnceClosure next) {
      if(!self) return;
      self->icon_timeout_.Stop();self->profile_parser_.reset();  // (its answer, if it was still to come, goes with it)
      std::move(next).Run();
    },weak_.GetWeakPtr(),std::move(next)));
    profile_parser_.set_disconnect_handler(std::move(gone));
    icon_timeout_.Start(FROM_HERE,time,std::move(late));
  }
  void IconFound(const std::string& page,const std::string& icon,const SkBitmap& bitmap) {
    if(bitmap.isNull() || !GURL(icon).is_valid() || !icons_wanted_.erase(page)) return;
    icons_found_.push_back(mojom::ImportedFavicon::New(page,icon,bitmap));
  }
  void IconsRead(base::WeakPtr<Profile> profile,SourcePageIcons icons) {
    if(!profile) {IconsFinished();return;}
    icon_database_=std::move(icons.database);
    if(icons.pictures.empty()) {DecodeIconDatabase(profile);return;}
    std::vector<mojom::PageIconImagePtr> images;
    for(const auto& [id,bytes]:icons.pictures) {
      const auto span=base::as_byte_span(bytes);
      images.push_back(mojom::PageIconImage::New(id,std::vector<uint8_t>(span.begin(),span.end())));
    }
    auto* parser=ProfileParser();
    WatchIconParser(base::Seconds(30),base::BindOnce(&ImportView::DecodeIconDatabase,weak_.GetWeakPtr(),profile));
    parser->DecodePageIconImages(std::move(images),base::BindOnce(&ImportView::PicturesDecoded,weak_.GetWeakPtr(),profile,std::move(icons.picture_of)));
  }
  void PicturesDecoded(base::WeakPtr<Profile> profile,const std::map<std::string,std::string>& picture_of,std::vector<mojom::PageIconBitmapPtr> decoded) {
    icon_timeout_.Stop();
    std::map<std::string,SkBitmap> pictures;
    for(auto& picture:decoded) pictures.emplace(std::move(picture->id),std::move(picture->bitmap));
    for(const auto& [page,id]:picture_of)
      if(const auto picture=pictures.find(id);picture!=pictures.end()) IconFound(page,PictureIconAddress(GURL(page),id),picture->second);
    DecodeIconDatabase(profile);
  }
  void DecodeIconDatabase(base::WeakPtr<Profile> profile) {
    std::string database=std::exchange(icon_database_,{});
    if(!profile) {IconsFinished();return;}
    if(database.empty() || icons_wanted_.empty()) {FetchSiteIcons(profile);return;}
    auto* parser=ProfileParser();
    WatchIconParser(base::Seconds(30)+base::Seconds(static_cast<int64_t>(database.size()/(4*1024*1024))),
        base::BindOnce(&ImportView::FetchSiteIcons,weak_.GetWeakPtr(),profile));
    mojo_base::BigBuffer buffer(base::as_byte_span(database));
    database.clear();database.shrink_to_fit();
    parser->DecodeFavicons(std::move(buffer),std::vector<std::string>(icons_wanted_.begin(),icons_wanted_.end()),
        base::BindOnce(&ImportView::DatabaseDecoded,weak_.GetWeakPtr(),profile));
  }
  void DatabaseDecoded(base::WeakPtr<Profile> profile,std::vector<mojom::ImportedFaviconPtr> icons) {
    icon_timeout_.Stop();
    for(const auto& icon:icons) if(icon) IconFound(icon->page_url,icon->icon_url,icon->bitmap);
    FetchSiteIcons(profile);
  }
  // The pages of the sidebar that still have no icon: another page of the same site lends its own, then the site is asked.
  void FetchSiteIcons(base::WeakPtr<Profile> profile) {
    if(!profile) {IconsFinished();return;}
    if(profile_parser_.is_bound())  // (the passwords use it next; one that went meanwhile is started again)
      profile_parser_.set_disconnect_handler(base::BindOnce([](base::WeakPtr<ImportView> self) {if(self) self->profile_parser_.reset();},weak_.GetWeakPtr()));
    std::map<std::string,size_t> by_host;
    for(size_t i=0;i<icons_found_.size();++i) by_host.emplace(std::string(GURL(icons_found_[i]->page_url).host()),i);
    for(const auto& page:std::set<std::string>(icons_wanted_))
      if(const auto same=by_host.find(std::string(GURL(page).host()));same!=by_host.end())
        IconFound(page,std::string(icons_found_[same->second]->icon_url),SkBitmap(icons_found_[same->second]->bitmap));
    std::map<std::string,std::vector<std::string>> pages_of;  // by the address their icon is asked from
    std::set<std::string> addresses;
    for(const auto& page:icons_wanted_) {
      if(!icons_in_sidebar_.contains(page)) continue;
      if(auto address=SiteIconAddress(GURL(page));!address.empty()) {pages_of[address].push_back(page);addresses.insert(address);}
    }
    if(addresses.empty()) {IconsDecoded(profile,std::move(icons_found_));return;}
    site_icons_=std::make_unique<SiteIconFetch>(
        profile->GetDefaultStoragePartition()->GetURLLoaderFactoryForBrowserProcess(),addresses,
        base::BindOnce([](base::WeakPtr<ImportView> self,base::WeakPtr<Profile> profile,std::map<std::string,std::vector<std::string>> pages_of,
                          std::map<std::string,SkBitmap> icons) {
          if(!self) return;
          for(const auto& [address,bitmap]:icons) for(const auto& page:pages_of[address]) self->IconFound(page,address,bitmap);
          self->IconsDecoded(profile,std::move(self->icons_found_));
        },weak_.GetWeakPtr(),profile,std::move(pages_of)));
    site_icons_->Start();
  }
  void IconsDecoded(base::WeakPtr<Profile> profile,std::vector<mojom::ImportedFaviconPtr> icons) {
    auto* service=profile?FaviconServiceFactory::GetForProfile(profile.get(),ServiceAccessType::EXPLICIT_ACCESS):nullptr;
    if(!service) {IconsFinished();return;}
    if(ReadInPlaceState(profile->GetPrefs()).phase==import_default::Phase::kNone) {StoreIcons(profile,std::move(icons),{});return;}  // not an import into Default: stored as it always was
    // An import into Default stores an icon only for a page that has none: the previous value is then none, so Undo can tell what is the import's (the page's icon, if it is still the one written) from what
    // came later (a refresh, a visit), and never takes away an icon the Profile had before.
    checking_icons_=std::move(icons);
    icons_taken_.clear();
    std::set<std::string> pages;
    for(const auto& icon:checking_icons_) {
      const GURL page(icon->page_url),url(icon->icon_url);
      if(page.is_valid() && url.is_valid() && !icon->bitmap.isNull()) pages.insert(page.spec());
    }
    if(pages.empty()) {StoreIcons(profile,std::move(checking_icons_),{});return;}
    icon_checks_left_=pages.size();
    for(const auto& page:pages) {
      service->GetRawFaviconForPageURL(GURL(page),favicon_base::IconTypeSet({favicon_base::IconType::kFavicon}),0,/*fallback_to_host=*/false,
          base::BindOnce(&ImportView::IconChecked,weak_.GetWeakPtr(),profile,page),&icon_tracker_);
    }
  }
  void IconChecked(base::WeakPtr<Profile> profile,std::string page,const favicon_base::FaviconRawBitmapResult& current) {
    if(current.is_valid()) icons_taken_.insert(page);
    if(--icon_checks_left_>0) return;
    StoreIcons(profile,std::move(checking_icons_),std::move(icons_taken_));
    icons_taken_.clear();
  }
  // Stores the icons (but for the pages in `skip`). For an import into Default each page and the icon written for it are recorded first, so that Undo removes exactly those.
  void StoreIcons(base::WeakPtr<Profile> profile,std::vector<mojom::ImportedFaviconPtr> icons,const std::set<std::string>& skip) {
    auto* service=profile?FaviconServiceFactory::GetForProfile(profile.get(),ServiceAccessType::EXPLICIT_ACCESS):nullptr;
    if(service) {
      std::vector<const mojom::ImportedFavicon*> stored;
      std::set<std::string> done_pages;
      for(const auto& icon:icons) {
        const GURL page(icon->page_url),url(icon->icon_url);
        if(!page.is_valid() || !url.is_valid() || icon->bitmap.isNull() || skip.contains(page.spec()) || !done_pages.insert(page.spec()).second) continue;
        stored.push_back(icon.get());
      }
      // Re-encoded here from the sandbox's decoded pixels. What is recorded for Undo is the page, the icon's address and a hash of the bytes stored, written BEFORE they are stored.
      std::vector<std::pair<const mojom::ImportedFavicon*,std::vector<uint8_t>>> encoded;
      for(const auto* icon:stored) {
        auto png=gfx::PNGCodec::EncodeBGRASkBitmap(icon->bitmap,false);
        if(png) encoded.emplace_back(icon,std::move(*png));
      }
      {
        std::vector<std::string> recorded;
        for(const auto& [icon,png]:encoded) recorded.push_back(import_default::IconEntryText({icon->page_url,icon->icon_url,IconFingerprint(png)}));
        RecordInPlaceStore(profile.get(),"icon_pages",recorded);
      }
      for(auto& [icon,png]:encoded) {
        const GURL page(icon->page_url),url(icon->icon_url);
        service->MergeFavicon(page,url,favicon_base::IconType::kFavicon,
            base::MakeRefCounted<base::RefCountedBytes>(std::move(png)),
            gfx::Size(icon->bitmap.width(),icon->bitmap.height()));
      }
      // Pins already created (an earlier import) pick up their new icons.
      std::set<std::string> pages;
      for(const auto* icon:stored) pages.insert(icon->page_url);
      for(auto* browser:GetAllBrowserWindowInterfaces()) {
        if(browser->GetProfile()!=profile.get()) continue;
        for(auto* tab:*browser->GetTabStripModel()) {
          auto* contents=tab->GetContents();
          if(pages.contains(contents->GetVisibleURL().spec())) FetchStoredIcon(contents,contents->GetVisibleURL());
        }
        RefreshSpaces(browser,false);
      }
    }
    IconsFinished();
  }
  void IconsFinished() {
    icon_timeout_.Stop();
    if(icons_done_) std::move(icons_done_).Run();
  }
  // Saved passwords, only when the person ticked the box. The source's Login
  // Data files are read without parsing and parsed in the sandbox, where the
  // passwords stay encrypted; they are decrypted here with the source's key
  // (the one the preview may already have unlocked) and added to this
  // Profile's password store. Any failure leaves the Profile without them and
  // is said in the summary.
  void AddPasswords(base::WeakPtr<Profile> profile,base::OnceClosure done) {
    const auto* key=CurrentLibrary().FindString("source_profile");
    if(!import_passwords_ || !profile || !key || source_root_.empty() || !key_) {
      profile_parser_.reset();
      std::move(done).Run();return;
    }
    Step(7,u"Adding saved passwords");
    logins_done_=std::move(done);
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE,{base::MayBlock(),base::TaskPriority::USER_VISIBLE},
        base::BindOnce(&ReadSourceLoginData,source_root_,source_browser_,*key),
        base::BindOnce(&ImportView::LoginsRead,weak_.GetWeakPtr(),profile));
  }
  void LoginsRead(base::WeakPtr<Profile> profile,LoginDataFiles files) {
    passwords_busy_|=files.busy;
    if(!profile || files.databases.empty()) {LoginsFinished();return;}
    auto* parser=ProfileParser();
    profile_parser_.set_disconnect_handler(base::BindOnce(&ImportView::LoginsFinished,weak_.GetWeakPtr()));
    size_t total=0;
    std::vector<mojo_base::BigBuffer> buffers;
    for(auto& database:files.databases) {
      total+=database.size();buffers.emplace_back(base::as_byte_span(database));
      database.clear();database.shrink_to_fit();
    }
    login_timeout_.Start(FROM_HERE,base::Seconds(30)+base::Seconds(static_cast<int64_t>(total/(4*1024*1024))),
        base::BindOnce(&ImportView::LoginsFinished,weak_.GetWeakPtr()));
    parser->DecodeLogins(std::move(buffers),base::BindOnce(&ImportView::LoginsDecoded,weak_.GetWeakPtr(),profile));
  }
  void LoginsDecoded(base::WeakPtr<Profile> profile,std::vector<mojom::ImportedLoginPtr> decoded) {
    login_timeout_.Stop();profile_parser_.reset();
    if(!profile || decoded.empty()) {LoginsFinished();return;}
    // The parser's output is checked again here: the sandbox reads files
    // Crescent doesn't trust.
    std::vector<ImportedLogin> logins;
    for(auto& item:decoded) {
      if(logins.size()>=kMaxImportedLogins) break;
      ImportedLogin login;
      login.signon_realm=std::move(item->signon_realm);login.url=std::move(item->url);login.action=std::move(item->action);
      login.username_element=std::move(item->username_element);login.username_value=std::move(item->username_value);
      login.password_element=std::move(item->password_element);
      login.encrypted_password.assign(item->encrypted_password.begin(),item->encrypted_password.end());
      login.scheme=item->scheme;login.blocked_by_user=item->blocked_by_user;login.date_created=item->date_created;
      login.date_last_used=item->date_last_used;login.date_password_modified=item->date_password_modified;
      login.times_used=item->times_used;
      if(KeepImportedLogin(login)) logins.push_back(std::move(login));
    }
    // The first use of the key may show macOS's Keychain prompt, which blocks.
    Step(7,u"Adding saved passwords. When macOS asks, allow Crescent to use “"+
        base::UTF8ToUTF16(KeychainItem(Source()))+u"”");
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE,{base::MayBlock(),base::TaskPriority::USER_VISIBLE},
        base::BindOnce([](std::vector<ImportedLogin> logins,scoped_refptr<SourceSafeStorage> key) {
          return DecryptLogins(std::move(logins),*key);
        },std::move(logins),key_),
        base::BindOnce(&ImportView::LoginsDecrypted,weak_.GetWeakPtr(),profile));
  }
  void LoginsDecrypted(base::WeakPtr<Profile> profile,DecryptedLogins result) {
    passwords_unreadable_+=result.unreadable;passwords_locked_|=result.locked;
    auto store=profile?ProfilePasswordStoreFactory::GetForProfile(profile.get(),ServiceAccessType::EXPLICIT_ACCESS):nullptr;
    if(!store || result.logins.empty()) {LoginsFinished();return;}
    const auto time=[](int64_t microseconds) {
      return microseconds>0?base::Time::FromDeltaSinceWindowsEpoch(base::Microseconds(microseconds)):base::Time();
    };
    std::vector<password_manager::StoredCredential> forms;
    for(auto& item:result.logins) {
      const auto& login=item.login;
      const GURL url(login.url);
      if(!url.is_valid()) continue;
      password_manager::StoredCredential form;
      form.scheme=static_cast<password_manager::PasswordForm::Scheme>(login.scheme);
      form.signon_realm=login.signon_realm;form.url=url;form.action=GURL(login.action);
      form.username_element=base::UTF8ToUTF16(login.username_element);
      form.username_value=base::UTF8ToUTF16(login.username_value);
      form.password_element=base::UTF8ToUTF16(login.password_element);
      form.password_value=password_manager::PasswordString(std::move(item.password));
      form.blocked_by_user=login.blocked_by_user;
      form.date_created=login.date_created>0?time(login.date_created):base::Time::Now();
      form.date_last_used=time(login.date_last_used);
      form.date_password_modified=login.date_password_modified>0?time(login.date_password_modified):form.date_created;
      form.times_used_in_html_form=login.times_used;
      form.type=password_manager::PasswordForm::Type::kImported;
      form.in_store=password_manager::PasswordForm::Store::kProfileStore;
      forms.push_back(std::move(form));
    }
    // The store replaces a login with the same identity, so what is already
    // there (an earlier import, or a password changed in Crescent since) is
    // left alone.
    stored_logins_=std::make_unique<StoredLogins>(base::BindOnce(&ImportView::AddNewLogins,weak_.GetWeakPtr(),
        profile,std::move(forms)));
    store->GetAllLogins(stored_logins_->GetWeakPtr());
  }
  // A login's identity in Chromium's password store.
  static auto LoginKey(const password_manager::StoredCredential& form) {
    return std::make_tuple(form.signon_realm,form.url.spec(),form.username_element,form.username_value,form.password_element);
  }
  void AddNewLogins(base::WeakPtr<Profile> profile,std::vector<password_manager::StoredCredential> forms,
                    std::optional<std::vector<password_manager::StoredCredential>> existing) {
    auto store=profile?ProfilePasswordStoreFactory::GetForProfile(profile.get(),ServiceAccessType::EXPLICIT_ACCESS):nullptr;
    if(!store || !existing) {passwords_store_failed_=!existing;LoginsFinished();return;}
    std::set<decltype(LoginKey(forms.front()))> saved;
    for(const auto& form:*existing) saved.insert(LoginKey(form));
    std::vector<password_manager::StoredCredential> added;
    size_t new_passwords=0;
    for(auto& form:forms) {
      if(saved.contains(LoginKey(form))) {if(!form.blocked_by_user) ++passwords_kept_;continue;}
      if(!form.blocked_by_user) {++passwords_added_;++new_passwords;}
      added.push_back(std::move(form));
    }
    if(added.empty()) {LoginsFinished();return;}
    // Only how many saved passwords are added is recorded, first (a number, nothing derived from a login), for Undo of an import into Default: Undo keeps saved passwords and says how many.
    RecordImportedLogins(profile.get(),new_passwords);
    store->AddLogins(std::move(added),base::BindOnce(&ImportView::LoginsFinished,weak_.GetWeakPtr()));
  }
  void LoginsFinished() {
    login_timeout_.Stop();profile_parser_.reset();
    // May be running its own callback now: released after it returns.
    if(stored_logins_) base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE,std::move(stored_logins_));
    if(logins_done_) std::move(logins_done_).Run();
  }
  base::WeakPtr<Profile> origin_;
  base::WeakPtr<content::WebContents> host_;
  base::WeakPtr<BrowserWindowInterface> window_;
  raw_ptr<views::Combobox> source_;
  raw_ptr<views::Label> limits_,description_,never_;
  raw_ptr<views::LabelButton> choose_,import_,preview_;
  raw_ptr<views::Textfield> path_;
  raw_ptr<views::Label> status_;
  raw_ptr<views::ProgressBar> bar_;
  raw_ptr<views::View> rows_;
  scoped_refptr<ui::SelectFileDialog> picker_;
  base::DictValue document_;
  base::CallbackListSubscription path_changed_;
  size_t index_=0,created_=0,updated_=0,skipped_=0;
  bool busy_=false,bookmarks_failed_=false;
  // Bookmarks a re-import added to a published Profile, still to be written.
  std::set<std::string> new_bookmarks_;
  // One source Profile's review, by its place in the list.
  struct ProfileReview {
    raw_ptr<views::LabelButton> button;
    raw_ptr<views::View> slot;
    raw_ptr<ImportReviewPanel> panel=nullptr;
    bool loading=false;
    bool edited=false;  // the person changed a box
    ImportChoices choices;
  };
  std::vector<ProfileReview> reviews_;
  size_t review_generation_=0;
  // The selected Profile's library with what the person left out removed.
  base::DictValue applied_;
  std::vector<base::FilePath> paths_;
  std::vector<raw_ptr<views::Checkbox>> profile_choices_;
  std::vector<size_t> selected_;
  std::unique_ptr<ScopedProfileKeepAlive> keep_alive_;
  mojo::Remote<mojom::BrowserImportParser> parser_;
  mojo::Remote<mojom::BrowserImportParser> profile_parser_;
  base::OneShotTimer icon_timeout_;
  base::OnceClosure icons_done_;
  // Addresses of the pages that still have no icon; those of them that show in the sidebar (bookmarks do not); and the icons found so far.
  std::set<std::string> icons_wanted_,icons_in_sidebar_;
  std::vector<mojom::ImportedFaviconPtr> icons_found_;
  std::string icon_database_;
  std::unique_ptr<SiteIconFetch> site_icons_;
  // The decoded icons of an import into Default while each page is asked whether it has an icon already.
  std::vector<mojom::ImportedFaviconPtr> checking_icons_;
  std::set<std::string> icons_taken_;
  size_t icon_checks_left_=0;
  base::CancelableTaskTracker icon_tracker_;
  // The source's Safe Storage key, shared by the preview and the passwords.
  scoped_refptr<SourceSafeStorage> key_;
  raw_ptr<views::Checkbox> passwords_=nullptr;
  // The welcome page's choices (Preset), until they are applied and the import they started is saved.
  std::optional<ImportAutoRun> auto_run_;
  bool auto_started_=false;
  // The welcome page's id for this sheet (TrackRun); empty when it was opened some other way. A sheet with one
  // keeps the browser the page chose (Preset).
  std::string run_;
  bool source_locked_=false;
  bool import_passwords_=false,passwords_locked_=false,passwords_busy_=false,passwords_store_failed_=false;
  // Added; already in the Profile (left alone); couldn't be decrypted.
  size_t passwords_added_=0,passwords_kept_=0,passwords_unreadable_=0;
  std::unique_ptr<StoredLogins> stored_logins_;
  base::OneShotTimer login_timeout_;
  base::OnceClosure logins_done_;
  base::FilePath source_root_;
  std::string source_browser_;
  base::OneShotTimer parse_timeout_;
  bool showing_results_=false;
  bool source_running_=false;
  base::ScopedObservation<ProfileAttributesStorage,ProfileAttributesStorageObserver> profile_observation_{this};
  base::WeakPtrFactory<ImportView> weak_{this};
};
BEGIN_METADATA(ImportView)
END_METADATA
}
namespace {
// One controller owns Profile creation/publication across all windows.
base::WeakPtr<views::Widget>& ActiveImportSheet() {
  static base::NoDestructor<base::WeakPtr<views::Widget>> active;
  return *active;
}
ImportView* OpenImportSheet(content::WebContents* contents, BrowserWindowInterface* browser,bool* existing) {
  *existing=false;
  if(!base::FeatureList::IsEnabled(kBrowserImportPreview) || !contents || !Profile::FromBrowserContext(contents->GetBrowserContext())->IsRegularProfile() || !contents->GetTopLevelNativeWindow()) return nullptr;
  auto& active=ActiveImportSheet();
  if(active && !active->IsClosed()) {active->Show();*existing=true;return nullptr;}
  auto dialog=std::make_unique<views::DialogDelegate>(); dialog->SetTitle(u"Import into Crescent");
  dialog->SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
  dialog->SetShowCloseButton(true); dialog->SetModalType(ui::mojom::ModalType::kWindow);
  auto* view=dialog->SetContentsView(std::make_unique<ImportView>(contents, browser));
  auto* widget=constrained_window::CreateBrowserModalDialogViews(std::move(dialog),contents->GetTopLevelNativeWindow());
  active=widget->GetWeakPtr();widget->Show();
  return view;
}
}  // namespace
namespace {
std::set<base::FilePath>& ImportInPlaceProfiles() {
  static base::NoDestructor<std::set<base::FilePath>> profiles;
  return *profiles;
}
}  // namespace
void SetImportInPlaceActive(const base::FilePath& profile_path, bool active) {
  if(active) ImportInPlaceProfiles().insert(profile_path);
  else ImportInPlaceProfiles().erase(profile_path);
}
bool ImportInPlaceRunning(const Profile* profile) { return profile && ImportInPlaceProfiles().contains(profile->GetPath()); }
void RecoverInPlaceImport(Profile* profile) { RecoverInPlaceImportImpl(profile); }
void ShowBrowserImport(BrowserWindowInterface* browser) {
  bool existing=false;
  if (browser) OpenImportSheet(browser->GetTabStripModel()->GetActiveWebContents(), browser, &existing);
}
bool ImportSheetOpen() {
  const auto& active=ActiveImportSheet();
  return active && !active->IsClosed();
}
std::optional<ImportRunOutcome> ImportRunFor(const std::string& run) {
  if(const auto* found=FindRun(run)) return *found;
  return std::nullopt;
}
std::optional<ImportProgress> ImportProgressFor(const std::string& source_token) {
  const auto it=Progress().find(source_token);
  if(it==Progress().end()) return std::nullopt;
  return it->second;
}
std::vector<std::string> SourcesImportedThisSession(const Profile* profile) {
  if(!profile) return {};
  const auto it=ImportedSources().find(profile->GetPath());
  if(it==ImportedSources().end()) return {};
  return {it->second.begin(),it->second.end()};
}
ImportSheetResult ShowBrowserImportFor(content::WebContents* contents, BrowserWindowInterface* browser,const std::string& source,
                                       const base::FilePath& path,scoped_refptr<SourceSafeStorage> key,
                                       std::optional<ImportAutoRun> auto_run) {
  // A run id already used names another sheet's outcome: nothing opens, and the page asks again with a new one.
  if(auto_run && !auto_run->run.empty() && FindRun(auto_run->run)) return ImportSheetResult::kRunTaken;
  bool existing=false;
  auto* view=OpenImportSheet(contents,browser,&existing);
  if(existing) return ImportSheetResult::kAlreadyOpen;
  if(!view) return ImportSheetResult::kUnavailable;
  if(auto_run) view->TrackRun(auto_run->run);
  if(!source.empty()) view->Preset(source,path,std::move(key),std::move(auto_run));
  return ImportSheetResult::kOpened;
}
}
