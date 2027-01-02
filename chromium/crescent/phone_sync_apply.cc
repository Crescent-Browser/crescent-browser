// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/phone_sync_apply.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/pin_state.h"

#include "crescent/phone_sync_snooze.h"
#include "crescent/phone_sync_strip.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/memory/raw_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/sessions/session_restore.h"
#include "crescent/profile_restoring.h"
#include "chrome/browser/ui/browser_ui_controller/browser_ui_controller.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_change_type.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "crescent/browser_import.h"
#include "crescent/space_delete_policy.h"
#include "crescent/removal_prefs.h"
#include "crescent/folder_registry.h"
#include "crescent/imported_state.h"
#include "crescent/keyboard_parity.h"
#include "crescent/last_tab_navigation.h"
#include "crescent/sidebar_outline.h"
#include "crescent/sidebar_row_drop.h"
#include "crescent/space_create_policy.h"
#include "crescent/space_icon_policy.h"
#include "crescent/settings_actions.h"
#include "crescent/space_menu.h"
#include "crescent/window_pins.h"
#include "crescent/window_pins_policy.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "crescent/workspace_registry.h"
#include "url/gurl.h"
#if !BUILDFLAG(IS_MAC)
#include "ui/aura/window_occlusion_tracker.h"
#endif

namespace crescent::phone_sync {
namespace {

using crescent::sync::ApplyAction;
using crescent::sync::ApplyPlan;
using Kind = ApplyAction::Kind;

bool IsFavList(const std::string& key) {
  return key.rfind("fav:", 0) == 0;
}

// A Profile the plan may change: one with a normal window open that can use Spaces, not being restored. Its windows, the most recently used first.
struct Place {
  raw_ptr<Profile> profile = nullptr;
  std::vector<raw_ptr<BrowserWindowInterface>> windows;
};

// `excluded_folders`: the folders that hold a Hub Profile's id and are neither linked nor Hub-owned (mac_sync_policy.h: the invariant) are not in the map, so that nothing the Hub says is applied to
// them and no two Profiles hold one id here.
std::map<std::string, Place> Places(const std::set<std::string>* excluded_folders) {
  std::map<std::string, Place> out;
  std::set<std::string> shared;  // ids that two loaded Profiles hold for a moment (a copied folder): nothing is applied to either
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (window->GetType() != BrowserWindowInterface::TYPE_NORMAL || window->IsDeleteScheduled() || !window->GetTabStripModel()) {
      return true;
    }
    Profile* profile = window->GetProfile();
    if (!profile->IsRegularProfile() || crescent::ProfileIsRestoring(profile) || !CanUseSpaces(window)) {
      return true;
    }
    if (!FolderMayBeRead(nullptr, excluded_folders, profile->GetPath().BaseName().AsUTF8Unsafe())) {
      return true;  // an excluded folder (see above)
    }
    const std::string id = profile->GetPrefs()->GetString(kProfileSyncIdPref);
    if (!base::Uuid::ParseLowercase(id).is_valid()) {
      return true;  // not read for the Hub yet: nothing of it was published
    }
    if (shared.contains(id)) return true;
    Place& place = out[id];
    if (place.profile && place.profile != profile) {  // the windows of one Profile only; a second Profile with the id spoils it for both
      shared.insert(id);
      out.erase(id);
      return true;
    }
    place.profile = profile;
    place.windows.push_back(window);
    return true;
  });
  return out;
}

// Where a pin goes: its Space, its folder ("" for the top of the Space) and whether it is a Favorite.
struct PinPlace {
  std::string space, folder;
  bool favorite = false;
};

class Executor {
 public:
  Executor(const ApplyPlan& plan, NodeIds* ids, crescent::mass_removal::ArchivedSpaces* archived, const std::set<std::string>* excluded_folders, removals::Why why)
      : ids_(ids), archived_(archived), why_(why), places_(Places(excluded_folders)) {
    PauseSpaceRefresh(true);
    // A library that comes in is hundreds of pages, and with each of them the tab strip laid itself out and the windows were looked at again for what covers what: once for the whole batch now. (Not with a Space that
    // goes: its window may be handed to another Profile, which needs its views as they are.)
    if (std::ranges::none_of(plan.actions, [](const ApplyAction& a) { return a.type == "space" && (a.kind == Kind::kRemove || a.kind == Kind::kRemoveEmpty); })) {
      layouts_.emplace();
#if !BUILDFLAG(IS_MAC)
      occlusion_.emplace();
#endif
    }
    for (const ApplyAction& a : plan.actions) {
      if (a.kind != Kind::kMove || a.type != "pin") continue;
      if (const std::optional<std::string> raw = Raw(a, a.id)) going_[a.profile][*raw] = a.parent;
    }
  }
  ~Executor() {
    PauseSpaceRefresh(false);
    // Every window shows the Spaces of every Profile (its footer, the Library): all of them are refreshed. A window whose open page a phone moved to another Space follows it.
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([this](BrowserWindowInterface* window) {
      if (window->GetType() != BrowserWindowInterface::TYPE_NORMAL || window->IsDeleteScheduled()) {
        return true;
      }
      if (CanUseSpaces(window)) {
        RefreshSpaces(window, follow_.contains(window));
      }
      RefreshLibrarySpaces(window);
      RefreshSpaceSwitcher(window);
      return true;
    });
  }

  bool Run(const ApplyAction& a) {
    Place* place = PlaceOf(a.profile);
    if (!place || !HasWritableWorkspaceRegistry(place->profile->GetPrefs()) || !HasWritableSidebarFolders(place->profile->GetPrefs())) {
      return false;
    }
    switch (a.kind) {
      case Kind::kCreate:
        return a.type == "space" ? CreateSpace(*place, a) : a.type == "folder" ? CreateFolder(*place, a) : a.type == "pin" && CreatePin(*place, a);
      case Kind::kMove:
        return a.type == "pin" ? MovePin(*place, a) : a.type == "folder" && MoveFolder(*place, a);
      case Kind::kSetMeta:
        return a.type == "space" ? RenameSpace(*place, a) : a.type == "profile" ? RenameProfile(*place, a) : a.type == "folder" && RenameFolder(*place, a);
      case Kind::kSetContent:
        return a.type == "pin" && SetPinContent(*place, a);
      case Kind::kRemove:
        return a.type == "pin" ? RemovePin(*place, a) : a.type == "space" ? RemoveSpace(*place, a) : a.type == "folder" && RemoveFolder(*place, a);
      case Kind::kRemoveEmpty:  // a Space or folder the Hub has in the Trash with its own mark: removed only when, at the last moment before it goes (RemoveSpace, RemoveFolder), nothing is left in it (the plan's word is not trusted); else "not done", and the next round plans it again
        return a.type == "space" ? RemoveSpace(*place, a) : a.type == "folder" && RemoveFolder(*place, a);
      case Kind::kUnpin:
        return a.type == "pin" && UnpinPin(*place, a);
      case Kind::kOrder:
        return a.type == "profile" ? OrderSpaces(*place, a) : OrderList(*place, a);
    }
    return false;
  }

 private:
  Place* PlaceOf(const std::string& profile) {
    const auto found = places_.find(profile);
    return found != places_.end() ? &found->second : nullptr;
  }

  std::optional<std::string> Raw(const ApplyAction& a, const std::string& hub_id) const { return ids_->RawId(a.profile, hub_id); }

  // Every window's copy of the pin `identity`.
  static std::vector<tabs::TabInterface*> Copies(const Place& place, const std::string& identity) {
    std::vector<tabs::TabInterface*> out;
    for (BrowserWindowInterface* window : place.windows) {
      for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
        if (tab->IsPinned() && TabArchiveIdentity(tab->GetContents()) == identity && !IsPinClosing(tab->GetContents())) {
          out.push_back(tab);
        }
      }
    }
    return out;
  }

  // Whether the Profile uses `raw` already, for anything (a Space, a folder, a pin, one it keeps, an import's): the Hub's ids of all of them share one name space.
  static bool Used(const Place& place, const std::string& raw) {
    PrefService* prefs = place.profile->GetPrefs();
    if (HasSpaceID(prefs->GetDict(kWorkspaceRegistryPref), raw) || FindSidebarFolder(prefs->GetDict(kSidebarFoldersPref), raw)) {
      return true;
    }
    for (BrowserWindowInterface* window : place.windows) {
      for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
        if (TabArchiveIdentity(tab->GetContents()) == raw) return true;
      }
    }
    if (const std::optional<std::vector<RetainedPin>> kept = RetainedProfilePins(place.profile)) {
      for (const RetainedPin& pin : *kept) {
        if (pin.identity == raw) return true;
      }
    }
    if (const base::ListValue* nodes = prefs->GetDict(kImportedLibraryPref).FindList("nodes")) {
      for (const base::Value& node : *nodes) {
        const std::string* id = node.is_dict() ? node.GetDict().FindString("id") : nullptr;
        if (id && *id == raw) return true;
      }
    }
    return false;
  }

  std::string Adopt(const Place& place, const ApplyAction& a) {
    return ids_->Adopt(a.profile, a.id, [&place](const std::string& raw) { return Used(place, raw); });
  }

  std::optional<PinPlace> PinPlaceOf(const Place& place, const ApplyAction& a) const {
    PrefService* prefs = place.profile->GetPrefs();
    const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
    if (registry.empty() || !IsValidWorkspaceRegistry(registry)) {
      return std::nullopt;
    }
    PinPlace out;
    if (IsFavList(a.parent)) {
      out.favorite = true;
      out.space = *(*registry.FindList("spaces"))[0].GetDict().FindString("id");  // a Favorite is in every Space; it keeps one all the same
      return out;
    }
    const std::optional<std::string> raw = Raw(a, a.parent);
    if (!raw) {
      return std::nullopt;
    }
    if (HasSpaceID(registry, *raw)) {
      out.space = *raw;
      return out;
    }
    const base::DictValue* folder = FindSidebarFolder(prefs->GetDict(kSidebarFoldersPref), *raw);
    if (!folder || !HasSpaceID(registry, *folder->FindString("space_id"))) {
      return std::nullopt;
    }
    out.space = *folder->FindString("space_id");
    out.folder = *raw;
    return out;
  }

  // ---- The Profile ----

  // A Profile's name another device gave it (ApplyOptions::profile_names; docs/design/mac-to-mac-sync.md section 5): the browser's own Profile rename, which writes the pref the name is kept
  // in. Only a Profile that is open is renamed (Places(): its prefs are the name); its emoji and colour are never written. Renaming to the name it has is made.
  bool RenameProfile(const Place& place, const ApplyAction& a) {
    return SetProfileDisplayName(place.profile->GetPrefs(), ::prefs::kProfileName, ::prefs::kProfileUsingDefaultName, base::UTF8ToUTF16(a.name));
  }

  // ---- Spaces ----

  bool CreateSpace(const Place& place, const ApplyAction& a) {
    PrefService* prefs = place.profile->GetPrefs();
    const std::optional<std::u16string> name = NormalizeSpaceName(base::UTF8ToUTF16(a.name));
    base::DictValue draft = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    if (!name || draft.empty() || !IsValidWorkspaceRegistry(draft) || draft.FindList("spaces")->size() >= kMaxSpaces) {
      return false;
    }
    const std::string raw = Adopt(place, a);
    if (HasSpaceID(draft, raw)) {
      return true;  // made already
    }
    base::DictValue space;
    space.Set("id", raw);
    space.Set("name", base::UTF16ToUTF8(*name));
    draft.FindList("spaces")->Append(std::move(space));
    SetSpaceIcon(draft, raw, base::UTF8ToUTF16(a.icon));  // an icon the browser has no picture for is left out
    if (!IsValidWorkspaceRegistry(draft)) {
      return false;
    }
    prefs->SetDict(kWorkspaceRegistryPref, std::move(draft));
    return true;
  }

  bool RenameSpace(const Place& place, const ApplyAction& a) {
    PrefService* prefs = place.profile->GetPrefs();
    const std::optional<std::string> raw = Raw(a, a.id);
    base::DictValue draft = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    if (!raw || !crescent::RenameSpace(draft, *raw, base::UTF8ToUTF16(a.name))) {
      return false;
    }
    const std::u16string icon = base::UTF8ToUTF16(a.icon);
    if (icon.empty()) {
      for (base::Value& value : *draft.FindList("spaces")) {
        if (*value.GetDict().FindString("id") == *raw) value.GetDict().Remove("icon");
      }
    } else {
      SetSpaceIcon(draft, *raw, icon);
    }
    if (!IsValidWorkspaceRegistry(draft)) {
      return false;
    }
    prefs->SetDict(kWorkspaceRegistryPref, std::move(draft));
    return true;
  }

  // A Space another device deleted (ApplyOptions::spaces_follow_trash): the browser's own Delete Space, which closes its pages into the Archive under the Profile's main Space (nothing is
  // purged; when this pull also puts the Spaces in a new order, which is done after the removal, the first of that order: ArchiveSpaceOf)
  // and refuses to remove the Profile's last Space. The planner has already kept a Space this Mac changed, renamed, or put something in that the Hub was never told of. Any window of the Profile
  // that can use the Archive will do (the most recently used first); with none the Space is kept, never removed with its pages dropped.
  bool RemoveSpace(const Place& place, const ApplyAction& a) {
    const std::optional<std::string> raw = Raw(a, a.id);
    PrefService* prefs = place.profile->GetPrefs();
    if (!raw) {
      return false;
    }
    const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
    if (registry.empty() || !IsValidWorkspaceRegistry(registry)) {
      return false;
    }
    if (!HasSpaceID(registry, *raw)) {
      return true;  // gone already
    }
    if (place.windows.empty()) {
      return false;
    }
    const bool must_be_empty = a.kind == Kind::kRemoveEmpty;
    if (must_be_empty && SpaceHoldsSharedContent(place.profile, *raw)) {
      return false;  // (the deletion looks again, right before it closes anything)
    }
    if (RealSpaceCount(registry) < 2) {
      // The Profile's last Space is removed only when the plan says it may be (ApplyAction::may_be_last: it is in the Hub's Trash, and the Hub shows the Profile with no Space): the person deleted it elsewhere.
      // Delete Space moves the window to another Profile first, so the Space may still be there when this returns: the round says "not done" and the next one finds it gone.
      if (!a.may_be_last) {
        return false;
      }
      const auto from = std::find_if(place.windows.begin(), place.windows.end(), [](BrowserWindowInterface* candidate) { return CanUseArchive(candidate); });
      if (from == place.windows.end()) {
        return false;
      }
      // Looked at again right before the Space goes, after the window has moved: the Profile has to be read now and have the Space, as named; a pin or folder made in it meanwhile that this plan did not know of, or
      // a rename or a new icon, keeps it.
      // (A Space that has to be empty is looked at in the browser itself, the last thing before it goes: what the plan knew of it does not count.)
      auto unchanged = base::BindRepeating(
          [](base::WeakPtr<Profile> profile, NodeIds ids, std::set<std::string> known, std::string hub_profile, std::string space, std::string name, std::string icon, std::string raw, bool must_be_empty) {
            if (!profile) return false;
            if (must_be_empty && SpaceHoldsSharedContent(profile.get(), raw)) return false;
            const std::set<std::string> only = {profile->GetPath().BaseName().AsUTF8Unsafe()};
            return crescent::sync::SpaceHoldsOnlyWhatThePlanKnew(LookPublishSnapshot(nullptr, &ids, &only, nullptr), hub_profile, space, name, icon, known);
          },
          place.profile->GetWeakPtr(), *ids_, std::set<std::string>(a.covers.begin(), a.covers.end()), a.profile, a.id, a.name, a.icon, *raw, must_be_empty);
      return RemoveLastSpaceNow(*from, *raw, why_, must_be_empty, std::move(unchanged));
    }
    const auto window = std::find_if(place.windows.begin(), place.windows.end(), [](BrowserWindowInterface* candidate) { return CanUseArchive(candidate); });
    if (window == place.windows.end()) {
      return false;
    }
    const std::string keeper = crescent::sync::ArchiveSpaceOf(a, [this, &a, &registry](const std::string& id) {
      const std::optional<std::string> there = Raw(a, id);
      return there && HasRealSpaceID(registry, *there);  // never a draft
    });
    std::string into = keeper.empty() ? std::string() : Raw(a, keeper).value_or(std::string());
    if (into.empty()) {
      into = MainSpaceExcept(registry, *raw);  // the first real Space: never a draft
    }
    if (into.empty()) {
      return false;  // nothing real can receive the pages
    }
    std::string into_name;  // read before the removal, which replaces the registry
    for (const base::Value& value : *registry.FindList("spaces")) {
      if (*value.GetDict().FindString("id") == into) {
        into_name = *value.GetDict().FindString("name");
      }
    }
    // A Space another computer deleted goes only if every page of it can go into the Archive (the person's own Delete Space is theirs to decide).
    if (!SpaceMayBeDeletedBySync(*window, *raw)) {
      return false;
    }
    RemoveSpaceNow(*window, *raw, why_, must_be_empty, into);
    const bool gone = !HasSpaceID(prefs->GetDict(kWorkspaceRegistryPref), *raw);
    if (gone && archived_) {
      crescent::mass_removal::NoteArchived(archived_, a.id, *raw, {a.profile, into, into_name});
    }
    return gone;
  }

  bool OrderSpaces(const Place& place, const ApplyAction& a) {
    PrefService* prefs = place.profile->GetPrefs();
    base::DictValue draft = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    if (draft.empty() || !IsValidWorkspaceRegistry(draft)) {
      return false;
    }
    base::ListValue* spaces = draft.FindList("spaces");
    std::vector<std::optional<base::Value>> records;
    for (base::Value& value : *spaces) {
      records.push_back(std::move(value));
    }
    base::ListValue ordered;
    std::set<size_t> used;
    for (const std::string& id : a.order) {
      const std::optional<std::string> raw = Raw(a, id);
      bool found = false;
      for (size_t i = 0; raw && i < records.size(); ++i) {
        if (!used.contains(i) && *records[i]->GetDict().FindString("id") == *raw) {
          ordered.Append(std::move(*records[i]));
          used.insert(i);
          found = true;
          break;
        }
      }
      if (!found) {
        return false;
      }
    }
    for (size_t i = 0; i < records.size(); ++i) {
      if (!used.contains(i)) ordered.Append(std::move(*records[i]));  // a draft the person is still making: not published, kept after the others
    }
    *spaces = std::move(ordered);
    if (!IsValidWorkspaceRegistry(draft)) {
      return false;
    }
    prefs->SetDict(kWorkspaceRegistryPref, std::move(draft));
    return true;
  }

  // ---- Folders ----

  bool CreateFolder(const Place& place, const ApplyAction& a) {
    PrefService* prefs = place.profile->GetPrefs();
    const base::DictValue& spaces = prefs->GetDict(kWorkspaceRegistryPref);
    const std::optional<std::u16string> name = NormalizeSpaceName(base::UTF8ToUTF16(a.name));
    const std::optional<std::string> parent = Raw(a, a.parent);
    base::DictValue draft = prefs->GetDict(kSidebarFoldersPref).Clone();
    if (!name || !parent || !IsValidSidebarFolders(draft, spaces)) {
      return false;
    }
    if (draft.empty()) {
      draft.Set("version", 1);
      draft.Set("folders", base::ListValue());
    }
    std::string space_id, parent_id;
    if (HasSpaceID(spaces, *parent)) {
      space_id = *parent;
    } else if (const base::DictValue* holder = FindSidebarFolder(draft, *parent)) {
      space_id = *holder->FindString("space_id");
      parent_id = *parent;
    } else {
      return false;
    }
    if (draft.FindList("folders")->size() >= kMaxSidebarFolders) {
      return false;
    }
    const std::string raw = Adopt(place, a);
    if (FindSidebarFolder(draft, raw)) {
      return true;  // made already
    }
    // Starts shut (NewSyncedSidebarFolder): whether a folder is open is this computer's own, not carried by sync, and a rename, move or reorder later never changes it.
    base::DictValue folder = NewSyncedSidebarFolder(raw, base::UTF16ToUTF8(*name), space_id, parent_id);
    draft.FindList("folders")->Append(std::move(folder));
    if (!IsValidSidebarFolders(draft, spaces)) {
      return false;
    }
    prefs->SetDict(kSidebarFoldersPref, std::move(draft));
    return true;
  }

  bool RenameFolder(const Place& place, const ApplyAction& a) {
    PrefService* prefs = place.profile->GetPrefs();
    const std::optional<std::string> raw = Raw(a, a.id);
    base::DictValue draft = prefs->GetDict(kSidebarFoldersPref).Clone();
    if (!raw || !RenameSidebarFolder(draft, prefs->GetDict(kWorkspaceRegistryPref), *raw, base::UTF8ToUTF16(a.name))) {
      return false;
    }
    prefs->SetDict(kSidebarFoldersPref, std::move(draft));
    return true;
  }

  // Into another folder of its Space, or to the top of it (the plan never moves a folder to another Space).
  bool MoveFolder(const Place& place, const ApplyAction& a) {
    PrefService* prefs = place.profile->GetPrefs();
    const base::DictValue& spaces = prefs->GetDict(kWorkspaceRegistryPref);
    const std::optional<std::string> raw = Raw(a, a.id);
    const std::optional<std::string> parent = Raw(a, a.parent);
    base::DictValue draft = prefs->GetDict(kSidebarFoldersPref).Clone();
    const base::DictValue* folder = raw ? FindSidebarFolder(draft, *raw) : nullptr;
    if (!folder || !parent) {
      return false;
    }
    const std::string to = HasSpaceID(spaces, *parent) ? std::string() : *parent;
    if (to.empty() && *parent != *folder->FindString("space_id")) {
      return false;
    }
    if (!MoveSidebarFolder(draft, spaces, *raw, to)) {
      return false;
    }
    prefs->SetDict(kSidebarFoldersPref, std::move(draft));
    return true;
  }

  bool RemoveFolder(const Place& place, const ApplyAction& a) {
    const std::optional<std::string> raw = Raw(a, a.id);
    PrefService* prefs = place.profile->GetPrefs();
    if (!raw) {
      return false;
    }
    if (!FindSidebarFolder(prefs->GetDict(kSidebarFoldersPref), *raw)) {
      return true;  // gone already
    }
    const bool must_be_empty = a.kind == Kind::kRemoveEmpty;
    if (must_be_empty && FolderHoldsSharedContent(place.profile, *raw)) {
      return false;
    }
    base::DictValue probe = prefs->GetDict(kSidebarFoldersPref).Clone();
    const std::optional<std::set<std::string>> folders = DeleteSidebarFolder(probe, prefs->GetDict(kWorkspaceRegistryPref), *raw);
    if (!folders) {
      return false;
    }
    // A window is never left with no tab, and its Space with one when others have some.
    for (BrowserWindowInterface* window : place.windows) {
      std::vector<tabs::TabInterface*> closing;
      for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
        if (tab->IsPinned() && folders->contains(TabFolder(tab->GetContents()))) closing.push_back(tab);
      }
      KeepATab(window, closing);
    }
    return DeleteFolderNow(place.profile, *raw, why_, must_be_empty);
  }

  // ---- Pins ----

  bool CreatePin(const Place& place, const ApplyAction& a) {
    const std::optional<PinPlace> to = PinPlaceOf(place, a);
    // Without the user name and password a phone's pin may carry (crescent/pin_state.h InboundPinAddress).
    const GURL url = InboundPinAddress(a.url);
    if (!to || !url.is_valid()) {
      return false;
    }
    const std::string raw = Adopt(place, a);
    if (!Copies(place, raw).empty()) {
      return true;  // made already
    }
    // An ordinary tab with the pin's identity (a tab of an older session, whose pin was lost here and comes back now) goes on as a page of its own: sharing it, moving the tab to another Space
    // would read as unpinning the pin (window_pins.cc: BringBackKeptPins does the same at the start).
    for (BrowserWindowInterface* window : place.windows) {
      for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
        if (!tab->IsPinned() && TabArchiveIdentity(tab->GetContents()) == raw) RenewIdentity(tab->GetContents());
      }
    }
    SpaceTabSpec spec;
    spec.identity = raw;
    spec.url = url.spec();
    spec.title = a.title;
    if (a.named) spec.name = base::UTF8ToUTF16(a.title);
    spec.folder = to->folder;
    spec.pinned = true;
    spec.favorite = to->favorite;
    spec.snooze_until_ms = to->favorite ? 0 : a.snooze;  // a pin a phone made asleep is asleep here (a Favorite never is)
    spec.added_ms = to->folder.empty() ? 0 : base::Time::Now().InMillisecondsSinceUnixEpoch();
    // In every window at once, as Live Folders do: the copies are then in step, and each window can be put in order now.
    for (BrowserWindowInterface* window : place.windows) {
      AddUnloadedSpaceTabs(window, {spec}, to->space);
    }
    return Copies(place, raw).size() == place.windows.size();
  }

  bool MovePin(const Place& place, const ApplyAction& a) {
    const std::optional<std::string> raw = Raw(a, a.id);
    const std::optional<PinPlace> to = PinPlaceOf(place, a);
    const std::vector<tabs::TabInterface*> copies = raw ? Copies(place, *raw) : std::vector<tabs::TabInterface*>();
    if (!to || copies.empty()) {
      return false;  // a pin no window holds (an import's that has not been made yet) is not moved
    }
    const auto stands_there = [&to](content::WebContents* contents) {
      return IsFavorite(contents) == to->favorite && (to->favorite || (TabSpace(contents) == to->space && TabFolder(contents) == to->folder));
    };
    // The pages of a split view that all go there move together, and it stays a split (the others' own actions then find them there already). A page that goes alone leaves its split first: the others stay
    // where they are, as a smaller split or a pin of its own (SplitMovesWhole). The page beside it stays in front when the page that goes was.
    std::vector<tabs::TabInterface*> pages;
    for (tabs::TabInterface* copy : copies) {
      if (copy->IsSplit()) {
        BrowserWindowInterface* window = copy->GetBrowserWindowInterface();
        TabStripModel* model = window ? window->GetTabStripModel() : nullptr;
        if (!model || !model->ContainsSplit(*copy->GetSplit())) return false;
        std::vector<tabs::TabInterface*> others = model->GetSplitData(*copy->GetSplit())->ListTabs();
        std::erase(others, copy);
        std::vector<std::pair<std::string, bool>> facts;
        for (tabs::TabInterface* page : others) facts.push_back({TabArchiveIdentity(page->GetContents()), stands_there(page->GetContents())});
        if (SplitMovesWhole(facts, going_[a.profile], a.parent)) {
          pages.insert(pages.end(), others.begin(), others.end());
        } else {
          if (model->GetActiveTab() == copy) model->ActivateTabAt(model->GetIndexOfTab(others.front()));
          TakeOutOfSplit(window, copy);
        }
      }
      pages.push_back(copy);
    }
    std::vector<tabs::TabHandle> handles;
    for (tabs::TabInterface* copy : pages) handles.push_back(copy->GetHandle());
    for (tabs::TabInterface* copy : pages) {
      content::WebContents* contents = copy->GetContents();
      BrowserWindowInterface* window = copy->GetBrowserWindowInterface();
      // The page the window shows, moved to a Space the window does not show: the window goes with it, so the person keeps the page they were on.
      if (window->GetTabStripModel()->GetActiveTab() == copy && !to->favorite && to->space != ActiveSpace(window)) {
        follow_.insert(window);
      }
      if (to->favorite && !TabFolder(contents).empty()) {
        SetTabFolder(contents, "");
      }
      if (IsFavorite(contents) != to->favorite) {
        SetFavorite(contents, to->favorite);
      }
      if (!to->favorite) {
        if (TabSpace(contents) != to->space) {
          SetTabSpace(contents, to->space);  // (which also takes it out of its folder)
        }
        if (TabFolder(contents) != to->folder) {
          SetTabFolder(contents, to->folder);
        }
      }
    }
    // Done only when every page stands where it was meant to (the browser may have refused a step); else the next round plans the move again.
    for (const tabs::TabHandle& handle : handles) {
      tabs::TabInterface* copy = handle.Get();
      if (!copy) return false;
      if (!stands_there(copy->GetContents())) return false;
    }
    return true;
  }

  bool SetPinContent(const Place& place, const ApplyAction& a) {
    const std::optional<std::string> raw = Raw(a, a.id);
    const std::vector<tabs::TabInterface*> copies = raw ? Copies(place, *raw) : std::vector<tabs::TabInterface*>();
    if (copies.empty()) {
      return false;
    }
    if (a.url_changed) {
      const GURL url = InboundPinAddress(a.url);
      if (!url.is_valid()) {
        return false;
      }
      // A new saved address, as the pin's menu would set it, without loading anything: a copy that is open stays on its page (now away from its saved one), an unloaded one opens the new one.
      for (tabs::TabInterface* copy : copies) {
        PinFields fields = GetPinFields(copy->GetContents());
        fields.saved_url = url;
        ApplyPinFields(copy->GetContents(), fields);
      }
      NotifyPinChanged(copies.front()->GetContents(), PinChangeKind::kEdit);
    }
    if (a.title_changed) {
      // What the phone calls it is the pin's name, unless that is the page's own title (then the pin keeps following its page). A name is at most 256 characters.
      // The page's own title is that of its saved address: a pin that has gone on to another page, loaded or closed since, shows that one's.
      const std::u16string name = NameFromTitle(base::UTF8ToUTF16(a.title), OwnTitle(copies.front()->GetContents()));
      // Every copy at once, so that each window shows it now (the pin sync would bring the others in step only a moment later). A copy that is a page of a split view takes it too:
      // refused, the name the browser still had would be sent back over the phone's.
      for (tabs::TabInterface* copy : copies) {
        if (!SetPinNameFromPhone(copy, name)) {
          return false;
        }
      }
    }
    if (a.snooze_changed) {
      // The phone's snooze (0: it woke the pin; a time that has passed: the pin is due), on every copy with the setter, which takes any time (SnoozeTab refuses one that has passed). A
      // copy that cannot sleep (a page of a split view, a Favorite) keeps what it has and the action still counts as done, so that the core leaves the phone's snooze alone and the
      // browser's awake is not sent over it.
      for (tabs::TabInterface* copy : copies) {
        if (!CopyCanHoldSnooze(copy->IsPinned(), copy->IsSplit(), IsFavorite(copy->GetContents()), a.snooze)) continue;
        if (!SetSnoozeUntil(copy, a.snooze)) return false;
      }
      // A pin that is now asleep leaves the front of its window and unloads; anything else is left (it acts only on one that sleeps).
      for (tabs::TabInterface* copy : copies) SettleSnoozedTab(copy);
    }
    // Each window's row and tab show the new name and address, as the pin's menu has them do.
    for (tabs::TabInterface* copy : copies) {
      if (BrowserUiController* ui = BrowserUiController::From(copy->GetBrowserWindowInterface())) {
        ui->NotifyTabUIChanged(copy, TabChangeType::kAll);
      }
    }
    return true;
  }

  bool RemovePin(const Place& place, const ApplyAction& a) {
    const std::optional<std::string> raw = Raw(a, a.id);
    if (!raw) {
      return false;
    }
    bool removed = true;  // every copy is gone
    for (BrowserWindowInterface* window : place.windows) {
      std::vector<tabs::TabInterface*> closing;
      for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
        if (tab->IsPinned() && TabArchiveIdentity(tab->GetContents()) == *raw) closing.push_back(tab);
      }
      if (closing.empty()) {
        continue;
      }
      KeepATab(window, closing);
      TabStripModel* model = window->GetTabStripModel();
      std::vector<tabs::TabHandle> asked;
      for (tabs::TabInterface* tab : closing) {
        const int index = model->GetIndexOfTab(tab);
        if (index == TabStripModel::kNoTab) continue;
        asked.push_back(tab->GetHandle());
        if (IsPinClosing(tab->GetContents())) continue;  // asked before: its page has not answered, and is not asked again every round
        // Closed on purpose: the Profile stops keeping it, also while its page asks whether to leave (window_pins.h).
        ForgetPinWhenClosed(tab->GetContents(), why_);
        model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
      }
      // A page that asks whether to leave is still open (and may stay): the pin is not removed yet.
      for (const tabs::TabHandle& handle : asked) removed = removed && !handle.Get();
    }
    ForgetRetainedPin(place.profile, *raw, why_);
    PrefService* prefs = place.profile->GetPrefs();
    base::DictValue library = prefs->GetDict(kImportedLibraryPref).Clone();
    if (!library.empty() && IsValidImportedLibrary(library) && TombstoneImportedNodes(library, {*raw})) {
      SetImportedLibrary(prefs, std::move(library), why_);  // an import's pin not made yet (no marker: another computer removed it)
    }
    return removed;
  }

  // Another computer made this pin (or this page, which this computer has open) its open tab (SPEC 6.10; owner decisions 2026-12-09 and 2026-12-10, "Only where it's open"): the Hub's row of that id is
  // now the other computer's. A computer keeps the pin as an ordinary Today tab only if it has the pin's page: a loaded copy, or an ordinary tab under its identity. Then it is done as the person's
  // own Unpin is (#334 round 11): one window's copy is unpinned with TabStripModel::SetTabPinned(.., false), the call the sidebar's Unpin makes, and window_pins' pass then closes the placeholders of
  // the pin in the other windows (and leaves a loaded copy there open as an ordinary tab: window_pins.cc, PinSyncAction::kUnpin). The copy chosen is the only one that is given a fresh identity
  // here, since the Hub's id is the other computer's row now and a tab under it would never be published as this computer's (HELD_BY_OTHER); the pass reads the pin by the identity it had when it
  // was unpinned. No closing of a loaded page, no question to the page, no memory between tries.
  // A computer that has only placeholders of the pin (never loaded, or unloaded) just loses the pin, as a pin removed by another computer goes (RemovePin): every placeholder closes (a placeholder has
  // never loaded, so no page is asked whether to leave), the Profile stops keeping the pin, and nothing opens. A placeholder that is its window's only tab leaves the window with the Space's empty
  // page (KeepATab), the way the window looks after the person closes its last tab. With no copy at all there is nothing to do. Either way the action is done once the Profile has forgotten the pin.
  bool UnpinPin(const Place& place, const ApplyAction& a) {
    const std::optional<std::string> raw = Raw(a, a.id);
    if (!raw || place.windows.empty()) {
      return false;
    }
    struct Copy {
      tabs::TabHandle tab;  // a handle, not a pointer: it reads as gone once its tab has closed
      size_t window;        // the index in place.windows
    };
    std::vector<Copy> copies;
    std::vector<RemoteUnpinCopy> facts;
    for (size_t w = 0; w < place.windows.size(); ++w) {
      BrowserWindowInterface* window = place.windows[w];
      TabStripModel* model = window->GetTabStripModel();
      const std::string active_space = ActiveSpace(window);
      for (tabs::TabInterface* tab : *model) {
        content::WebContents* contents = tab->GetContents();
        if (TabArchiveIdentity(contents) != *raw || IsPinClosing(contents)) continue;  // (one the person is closing is going: window_pins leaves it alone too)
        copies.push_back({tab->GetHandle(), w});
        facts.push_back({tab->IsPinned(), !IsStashed(contents) || contents->IsLoading(), !active_space.empty() && SpaceForTab(window, tab) == active_space, model->GetActiveTab() == tab});
      }
    }
    const RemoteUnpinPlan plan = PlanRemoteUnpin(facts);
    if (plan.kind == RemoteUnpinPlan::Kind::kClosePlaceholders) {
      // Only placeholders here: the pin goes away. Each window keeps a tab first (the Space's empty page when this is its last), as the pin's removal does.
      for (size_t w = 0; w < place.windows.size(); ++w) {
        BrowserWindowInterface* window = place.windows[w];
        std::vector<tabs::TabInterface*> closing;
        for (const Copy& copy : copies) {
          if (copy.window == w && copy.tab.Get()) closing.push_back(copy.tab.Get());
        }
        if (closing.empty()) continue;
        KeepATab(window, closing);
        TabStripModel* model = window->GetTabStripModel();
        for (tabs::TabInterface* tab : closing) {
          const int index = model->GetIndexOfTab(tab);
          if (index == TabStripModel::kNoTab) continue;
          ForgetPinWhenClosed(tab->GetContents(), why_);  // closed on purpose: the Profile stops keeping it
          model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
        }
      }
    } else if (plan.kind == RemoteUnpinPlan::Kind::kUnpinCopy) {
      tabs::TabInterface* tab = copies[plan.copy].tab.Get();
      BrowserWindowInterface* window = place.windows[copies[plan.copy].window];
      TabStripModel* model = window->GetTabStripModel();
      const int index = tab ? model->GetIndexOfTab(tab) : TabStripModel::kNoTab;
      if (index == TabStripModel::kNoTab) return false;
      if (tab->IsPinned()) {
        const ScopedPinReason reason(why_);  // (the other windows' copies follow under this reason, not the person's; the other pages of a split view stay pins)
        model->SetTabPinned(index, false);  // as the person's Unpin (the sidebar's, archive_views.cc): the other windows' copies follow in window_pins' pass
        tab = copies[plan.copy].tab.Get();  // (the call may have moved it)
        if (!tab || tab->IsPinned()) return false;  // refused (or gone): not done
      } else {
        // Already an ordinary page under the pin's identity (the person unpinned it a moment ago, or an extension moved it out of the Pinned part): the pass is told of the unpin by that identity,
        // so the placeholders of the pin in other windows close. The page's stored pin state is cleared first, as the person's Unpin does (it reports as it clears): a page moved by an
        // extension still says it is a pin, and the report would otherwise name the old identity as pinned (#334 round 13).
        const ScopedPinReason reason(why_);
        crescent::SetPinned(tab->GetContents(), false);
      }
      // After the unpin, not before: the pass above names the pin by the identity it had when it was reported, and renewing first would leave the other windows' copies alone.
      RenewIdentity(tab->GetContents());
    }
    // Nothing to unpin (no copy here), or the placeholders are closed: the Profile stops keeping the pin, and that is done.
    ForgetRetainedPin(place.profile, *raw, why_);
    ForgetQueuedPinReports(place.profile, *raw);  // (an edit queued just before its window closed would otherwise make the pin the Profile's again)
    PrefService* prefs = place.profile->GetPrefs();
    base::DictValue library = prefs->GetDict(kImportedLibraryPref).Clone();
    if (!library.empty() && IsValidImportedLibrary(library) && TombstoneImportedNodes(library, {*raw})) {
      SetImportedLibrary(prefs, std::move(library), why_);  // an import's pin not made yet (no marker: another computer removed it)
    }
    return true;
  }

  // Closing `closing` must not close the window (its last tabs) or leave its Space empty when other Spaces have tabs: a new tab is opened first.
  static void KeepATab(BrowserWindowInterface* window, const std::vector<tabs::TabInterface*>& closing) {
    if (closing.empty()) {
      return;
    }
    if (static_cast<int>(closing.size()) >= window->GetTabStripModel()->count()) {
      ShowBlankAfterTabClose(window);
      return;
    }
    EnsureSpaceSurvivor(window, closing);
  }

  // ---- The order of a list ----

  // The list's members as the browser has them in `window`: its pins in the tab strip's order (each page of a split view, as phone sync publishes them) and its folders where their places
  // put them.
  static std::vector<SourceItem> ShownOrder(BrowserWindowInterface* window, const base::DictValue& folders, const std::string& space, const std::string& folder, bool favorites) {
    std::vector<std::string> identities;
    for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
      content::WebContents* contents = tab->GetContents();
      if (!tab->IsPinned() || IsPinClosing(contents) || IsFavorite(contents) != favorites) continue;
      if (!favorites && (SpaceForTab(window, tab) != space || TabFolder(contents) != folder)) continue;
      identities.push_back(TabArchiveIdentity(contents));
    }
    std::vector<std::string> folder_ids;
    std::vector<OutlinePlacement> placements;
    if (!favorites) {
      const auto children = IndexSidebarFolderChildren(folders, space);
      if (const auto it = children.find(folder); it != children.end()) {
        for (const base::DictValue* record : it->second) {
          folder_ids.push_back(*record->FindString("id"));
          placements.push_back(ReadOutlinePlacement(*record));
        }
      }
    }
    std::vector<SourceItem> order;
    for (const OutlineItem& item : OrderOutlineList(identities, placements, /*unplaced_first=*/folder.empty())) {
      order.push_back(item.folder ? SourceItem{folder_ids[item.index], true} : SourceItem{identities[item.index], false});
    }
    return order;
  }

  bool OrderList(const Place& place, const ApplyAction& a) {
    PrefService* prefs = place.profile->GetPrefs();
    const base::DictValue& spaces = prefs->GetDict(kWorkspaceRegistryPref);
    base::DictValue draft = prefs->GetDict(kSidebarFoldersPref).Clone();
    if (!IsValidSidebarFolders(draft, spaces) || place.windows.empty()) {
      return false;
    }
    const bool favorites = a.type == "fav";
    std::string space, folder;
    if (!favorites) {
      const std::optional<std::string> raw = Raw(a, a.parent);
      if (!raw) return false;
      if (a.type == "space" && HasSpaceID(spaces, *raw)) {
        space = *raw;
      } else if (const base::DictValue* record = a.type == "folder" ? FindSidebarFolder(draft, *raw) : nullptr) {
        space = *record->FindString("space_id");
        folder = *raw;
      } else {
        return false;
      }
    }
    // What the list is to be: the plan's members, and after the member before them those of the browser's it does not name (a pin whose address cannot be published).
    std::vector<SourceItem> wanted;
    std::set<std::string> named;
    for (const std::string& id : a.order) {
      const std::optional<std::string> raw = Raw(a, id);
      if (!raw) return false;
      wanted.push_back({*raw, !favorites && FindSidebarFolder(draft, *raw) != nullptr});
      named.insert(*raw);
    }
    const std::vector<SourceItem> shown = ShownOrder(place.windows.front(), draft, space, folder, favorites);
    std::string before;
    for (const SourceItem& item : shown) {
      if (named.contains(item.id)) {
        before = item.id;
        continue;
      }
      auto at = before.empty() ? wanted.begin() : std::find_if(wanted.begin(), wanted.end(), [&](const SourceItem& w) { return w.id == before; }) + 1;
      before = wanted.insert(at, item)->id;
    }
    // The moves for every window first: a page of a split view keeps its place (the split moves as a whole, or not at all), and an order that would need one moved is not made at
    // all, nothing changed for it, so that the browser's list is not left half in the new order (the publisher would send that back as the browser's own).
    std::vector<std::string> pin_order;
    for (const SourceItem& item : wanted) {
      if (!item.folder) pin_order.push_back(item.id);
    }
    std::vector<std::pair<TabStripModel*, std::vector<std::pair<int, int>>>> plans;
    for (BrowserWindowInterface* window : place.windows) {
      TabStripModel* model = window->GetTabStripModel();
      std::vector<StripTab> strip;
      std::vector<split_tabs::SplitTabId> splits;
      for (tabs::TabInterface* tab : *model) {
        StripTab entry;
        entry.id = tab->IsPinned() && !IsPinClosing(tab->GetContents()) ? TabArchiveIdentity(tab->GetContents()) : std::string();
        entry.favorite = tab->IsPinned() && IsFavorite(tab->GetContents());
        if (const auto split = tab->GetSplit()) {
          const auto known = std::find(splits.begin(), splits.end(), *split);
          entry.split = static_cast<int>(known - splits.begin());
          if (known == splits.end()) splits.push_back(*split);
        }
        strip.push_back(std::move(entry));
      }
      const int count = static_cast<int>(strip.size());
      std::optional<std::vector<std::pair<int, int>>> moves = StripMoves(std::move(strip), pin_order, favorites);
      if (!moves || std::any_of(moves->begin(), moves->end(), [count](const std::pair<int, int>& m) { return m.first < 0 || m.second < 0 || m.first >= count || m.second >= count; })) {
        return false;  // checked before anything is changed: an order is made whole or not at all
      }
      plans.push_back({model, std::move(*moves)});
    }
    // The folders' places among the pins, and their order where several share a place.
    if (!favorites && std::any_of(wanted.begin(), wanted.end(), [](const SourceItem& item) { return item.folder; })) {
      for (const auto& [id, placement] : PlacementsForOrder(wanted)) {
        for (base::Value& value : *draft.FindList("folders")) {
          if (*value.GetDict().FindString("id") == id) WriteOutlinePlacement(value.GetDict(), placement);
        }
      }
      OrderFolderRecords(draft, wanted);
      if (!IsValidSidebarFolders(draft, spaces)) {
        return false;
      }
      prefs->SetDict(kSidebarFoldersPref, std::move(draft));
    }
    // The pins follow each other in every window's tab strip (pin order is per window), move by move as planned.
    for (const auto& [model, moves] : plans) {
      for (const auto& [from, to] : moves) {
        model->MoveWebContentsAt(from, to, /*select_after_move=*/false);  // (in range: checked above, and nothing has changed the strip since)
      }
    }
    // Made when every window shows the members it holds in that order (a copy a window lacks is added by the pin sync later, as for any new pin).
    for (BrowserWindowInterface* window : place.windows) {
      std::vector<std::string> got, want;
      for (const SourceItem& item : ShownOrder(window, prefs->GetDict(kSidebarFoldersPref), space, folder, favorites)) {
        if (std::any_of(wanted.begin(), wanted.end(), [&](const SourceItem& w) { return w.id == item.id; })) got.push_back(item.id);  // (another window's own unpublished pins aside)
      }
      for (const SourceItem& item : wanted) {
        if (std::find(got.begin(), got.end(), item.id) != got.end()) want.push_back(item.id);
      }
      if (got != want) {
        return false;
      }
    }
    return true;
  }

#if !BUILDFLAG(IS_MAC)
  std::optional<aura::WindowOcclusionTracker::ScopedPause> occlusion_;
#endif
  std::optional<TabLayoutBatch> layouts_;
  raw_ptr<NodeIds> ids_;
  raw_ptr<crescent::mass_removal::ArchivedSpaces> archived_;
  const removals::Why why_;  // whose removals these are: the apply round's (kApplied: no marker), or, for the QA edits that stand for the person, the person's
  std::map<std::string, Place> places_;
  std::map<std::string, std::map<std::string, std::string>> going_;  // by Profile: the pins this round moves, by identity, and where to (their new parents on the Hub)
  std::set<raw_ptr<BrowserWindowInterface>> follow_;
};

}  // namespace

std::vector<bool> ApplyToBrowser(const ApplyPlan& plan, const crescent::sync::PublishSnapshot& snapshot, NodeIds* ids, const std::set<std::string>* excluded_folders, size_t* refused,
                                 crescent::mass_removal::ArchivedSpaces* archived, size_t limit, removals::Why why) {
  if (plan.actions.empty()) {
    return {};
  }
  Executor executor(plan, ids, archived, excluded_folders, why);
  return RunApplyActions(plan, snapshot, [&executor](const ApplyAction& action) { return executor.Run(action); }, refused, limit);
}

bool QaMoveSpace(const base::DictValue& edit, const NodeIds& ids, const std::map<std::string, std::string>& folders) {
  const std::string* space = edit.FindString("id");
  const std::string* from = edit.FindString("profile");
  const std::string* to = edit.FindString("to");
  auto* manager = g_browser_process->profile_manager();
  if (!space || !from || !to || !folders.contains(*from) || !folders.contains(*to) || !manager) return false;
  const std::optional<std::string> raw = ids.RawId(*from, *space);
  const base::FilePath source = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folders.at(*from)));
  BrowserWindowInterface* window = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* candidate) {
    if (candidate->GetType() == BrowserWindowInterface::TYPE_NORMAL && !candidate->IsDeleteScheduled() && candidate->GetProfile()->GetPath() == source) window = candidate;
    return !window;
  });
  if (!raw || !window) return false;
  MoveSpaceToProfile(window, *raw, manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folders.at(*to))), base::DoNothing());
  return true;
}

crescent::sync::ApplyAction QaEditAction(const base::DictValue& edit) {
  const auto text = [&edit](const char* key) {
    const std::string* value = edit.FindString(key);
    return value ? *value : std::string();
  };
  const std::string op = text("op");
  crescent::sync::ApplyAction action;
  action.id = text("id");
  action.type = text("type");
  action.profile = text("profile");
  action.parent = text("parent");
  action.name = text("name");
  action.url = text("url");
  action.title = text("title");
  action.url_changed = !action.url.empty();
  action.title_changed = !action.title.empty();
  if (const base::ListValue* order = edit.FindList("order")) {
    for (const base::Value& id : *order) {
      if (id.is_string()) action.order.push_back(id.GetString());
    }
  }
  action.kind = op == "create" ? Kind::kCreate : op == "remove" ? Kind::kRemove : op == "move" ? Kind::kMove : op == "order" ? Kind::kOrder : action.type == "pin" ? Kind::kSetContent : Kind::kSetMeta;
  return action;
}

}  // namespace crescent::phone_sync
