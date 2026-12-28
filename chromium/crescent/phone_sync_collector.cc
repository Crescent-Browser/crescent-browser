// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/phone_sync_collector.h"
#include "crescent/url_display.h"

#include "build/build_config.h"

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#elif BUILDFLAG(IS_WIN)
#include <windows.h>
#endif

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/json/json_reader.h"
#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/escape.h"
#include "base/strings/utf_string_conversions.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/lifetime/browser_shutdown.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/nuke_profile_directory_utils.h"
#include "base/scoped_multi_source_observation.h"
#include "base/scoped_observation.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_manager_observer.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/sessions/exit_type_service.h"
#include "chrome/browser/sessions/session_restore.h"
#include "crescent/profile_restoring.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "components/url_formatter/url_formatter.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "crescent/folder_registry.h"
#include "crescent/other_computers_rules.h"
#include "crescent/browser_import.h"
#include "crescent/command_bar.h"
#include "crescent/imported_state.h"
#include <native/core/sync/apply.h>
#include <native/core/sync/removals.h>
#include "base/command_line.h"
#include "crescent/mac_sync.h"
#include "crescent/phone_sync.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/profile_id_service.h"
#include "crescent/quick_window.h"
#include "crescent/removal_ledger.h"
#include "crescent/removal_prefs.h"
#include "crescent/sidebar_outline.h"
#include "crescent/space_icon_policy.h"
#include "crescent/window_pins.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "url/gurl.h"

namespace crescent::phone_sync {
namespace {

// A page's title as the page gave it, "" when it is not one: a page with no title of its own (one that has not loaded, or never had one) is shown with its address as the title, formatted
// the way the browser formats an address (without the scheme, a trailing slash or "www.", spaces unescaped, a host in its own script): that is not a title, and must not replace a real one.
std::string RealTitle(const std::string& title, const GURL& url) {
  if (title.empty() || !url.is_valid()) {
    return std::string();
  }
  // The same formatting as NavigationEntryImpl::GetTitleForDisplay (content/browser/renderer_host/navigation_entry_impl.cc) gives a page with no title.
  const std::u16string shown = url_formatter::FormatUrl(
      url, url_formatter::kFormatUrlOmitDefaults | url_formatter::kFormatUrlOmitTrivialSubdomains | url_formatter::kFormatUrlOmitHTTPS, base::UnescapeRule::SPACES, nullptr, nullptr,
      nullptr);
  return TitleUnlessAddress(title, base::UTF16ToUTF8(shown));
}

// The folder each tab of an import's library goes in. Working it out looks over the whole library for every split in it, which is slow for a big one, and the library only changes when an
// import or a materialization writes it, so it is kept until it does.
const std::map<std::string, std::string>& ImportedTabFolders(Profile* profile, const base::DictValue& library) {
  struct Kept {
    base::DictValue library;
    std::map<std::string, std::string> tab_folder;
  };
  static base::NoDestructor<std::map<base::FilePath, Kept>> kept;
  Kept& entry = (*kept)[profile->GetPath()];
  if (entry.library != library) {
    entry.tab_folder = BuildImportedOrganization(library).tab_folder;
    entry.library = library.Clone();
  }
  return entry.tab_folder;
}

// A pin as a tab holds it; nothing for a tab with no address or no identity.
std::optional<CollectedPin> PinOfTab(content::WebContents* contents) {
  const PinFields fields = GetPinFields(contents);
  const GURL url = fields.saved_url.is_valid() ? fields.saved_url : contents->GetLastCommittedURL();
  CollectedPin pin;
  pin.identity = TabArchiveIdentity(contents);
  if (!url.is_valid() || pin.identity.empty()) {
    return std::nullopt;
  }
  pin.url = DisplaySpec(url);
  pin.title = RealTitle(PinPageTitle(contents), url);
  pin.name = base::UTF16ToUTF8(fields.name);
  pin.space = fields.space;
  pin.folder = fields.folder;
  pin.favorite = fields.favorite;
  pin.snooze = SnoozeUntil(contents);  // 0 awake, else the wake time: a due pin keeps its time until it is opened, dismissed or woken
  return pin;
}

// A copy that has really loaded its page: not a placeholder (stashed), not one that was unloaded and must reload, not a discarded one. The title of any other is its address, or the
// title kept with the placeholder (a pin's, for one made from a pin).
bool IsLoadedCopy(content::WebContents* contents) {
  return !IsStashed(contents) && !contents->GetController().NeedsReload() && !contents->WasDiscarded();
}

// An open Today tab as the other computers are shown it: nothing for one that is not a page of the web (a settings page, the Start Page, a file, an extension's page, a blank one), one with no
// address committed yet, a Space's empty state, or a tab of a Quick Window (Little Crescent). A Peek is not here at all: it is not in the strip until it is made a tab. A discarded or
// unloaded tab is open, and is published with the address it holds and the title it kept, if that is a real one: a tab made from a pin (a computer that unpinned it with the page loaded) holds
// the pin's title until its page loads, and without it the planner, which has no record or Hub row for the tab's new identity, would call it by its address (#334 round 15).
std::optional<CollectedTab> TabOf(BrowserWindowInterface* window, tabs::TabInterface* tab) {
  content::WebContents* contents = tab->GetContents();
  if (!contents || crescent::IsSpaceFiller(tab)) {
    return std::nullopt;
  }
  const GURL url = contents->GetLastCommittedURL();
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) {
    return std::nullopt;
  }
  const std::string identity = TabArchiveIdentity(contents);
  const std::string address = DisplaySpec(url);
  if (identity.empty() || address.empty()) {
    return std::nullopt;
  }
  CollectedTab out;
  out.identity = identity;
  out.url = address;
  if (!ShowsErrorPage(contents)) out.title = RealTitle(base::UTF16ToUTF8(contents->GetTitle()), url);  // (else not known: the planner keeps the one the Hub has)
  out.space = crescent::SpaceForTab(window, tab);
  out.viewed_ms = TabViewedMs(contents).value_or(0);
  return out;
}

// The name the person gave the Profile (as the Library shows it), else the pref it falls back to.
std::string ProfileName(Profile* profile) {
  if (auto* manager = g_browser_process->profile_manager()) {
    if (auto* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath())) {
      return base::UTF16ToUTF8(entry->GetLocalProfileName());
    }
  }
  return profile->GetPrefs()->GetString(::prefs::kProfileName);
}

// Whether a Profile's saved value of a dictionary pref is what it says. A saved value of the wrong type (a string, a list) is dropped by the pref service and read as the registered
// default, an empty dictionary, which is not the same as having none: it would read as the person having no folders.
bool SavedValueIsReal(PrefService* prefs, const char* path) {
  const PrefService::Preference* pref = prefs->FindPreference(path);
  if (!pref) {
    return false;
  }
  if (!pref->HasUserSetting()) {
    return true;  // nothing saved: the default is the answer
  }
  const base::Value* effective = pref->GetValue();
  return effective != prefs->GetDefaultPrefValue(path) && effective != pref->GetRecommendedValue();
}

std::string Str(const base::DictValue& record, const char* key) {
  const std::string* value = record.FindString(key);
  return value ? *value : std::string();
}

// Lets go of the folder records that cannot be placed (SidebarFoldersWithoutLostSpaces).
void RepairFoldersWithoutSpaces(PrefService* prefs) {
  if (!prefs->IsUserModifiablePreference(kSidebarFoldersPref)) return;
  if (auto repaired = SidebarFoldersWithoutLostSpaces(prefs->GetDict(kSidebarFoldersPref), prefs->GetDict(kWorkspaceRegistryPref)))
    SetSidebarFolders(prefs, std::move(*repaired), removals::Why::kRepaired);
}

// nullopt when what the Profile has cannot be read as it is meant to be: a Space registry or a folder list that is there but not valid (damaged, or from a newer version) is not "no Spaces":
// leaving it out of the snapshot leaves what the Hub was told as it is, where an empty list would have the Hub's Spaces trashed.
// `read_only`: for a Profile with no window, nothing of it is written or repaired: lists that do not fit each other are not read at all.
std::optional<CollectedProfile> ReadProfile(Profile* profile, const std::vector<BrowserWindowInterface*>& windows, bool with_tabs = false, bool read_only = false) {
  PrefService* prefs = profile->GetPrefs();
  CollectedProfile out;
  out.id = ProfileSyncIdOf(prefs);
  if (out.id.empty()) return std::nullopt;  // (its id is not settled yet: profile_id_service.h; the next look)
  out.name = ProfileName(profile);
  out.emoji = prefs->GetString(kProfileEmojiPref);
  out.removed_space = prefs->GetString(kProfileTrashedSpacePref);

  if (!SavedValueIsReal(prefs, kWorkspaceRegistryPref) || !SavedValueIsReal(prefs, kSidebarFoldersPref) || !SavedValueIsReal(prefs, kImportedLibraryPref)) {
    return std::nullopt;
  }
  // An import library that is there and cannot be read leaves out the pins it holds that are not tabs yet: not "none".
  const base::DictValue& library = prefs->GetDict(kImportedLibraryPref);
  if (!library.empty() && !IsValidImportedLibrary(library)) {
    return std::nullopt;
  }
  const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
  if (!registry.empty() && !IsValidWorkspaceRegistry(registry)) {
    return std::nullopt;
  }
  const bool registry_ok = !registry.empty();
  if (registry_ok) {
    for (const base::Value& value : *registry.FindList("spaces")) {
      const base::DictValue* space = value.GetIfDict();
      if (!space) {
        continue;
      }
      if (space->FindBool("draft").value_or(false)) {
        out.unfinished_first = out.unfinished_first || out.spaces.empty();
        continue;  // a Space the person has not finished making
      }
      out.spaces.push_back(CollectedSpaceOf(*space));  // (the flag of a stand-in Space is read here too: the live path must not publish the untouched starter)
    }
  }
  // Folders whose Space is not in the registry (the registry was lost or put back older) are lost, not deleted: they are let go of here, which is no deletion (no marker), and the Hub, which still has them, brings
  // them back with their Space in an apply round. Left as they were, the Profile could not be read at all and nothing would ever come back (docs/plans/removals-without-questions.md, 7.9).
  if (!read_only) RepairFoldersWithoutSpaces(prefs);
  const base::DictValue& folders = prefs->GetDict(kSidebarFoldersPref);
  if (!folders.empty() && (!registry_ok || !IsValidSidebarFolders(folders, registry))) {
    return std::nullopt;
  }
  if (!folders.empty()) {
    for (const base::Value& value : *folders.FindList("folders")) {
      if (const base::DictValue* folder = value.GetIfDict()) {
        const OutlinePlacement placement = ReadOutlinePlacement(*folder);
        out.folders.push_back({Str(*folder, "id"), Str(*folder, "name"), Str(*folder, "space_id"), Str(*folder, "parent_id"), placement.before_pin, placement.slot,
                               folder->FindBool(kLocalWelcomeFolderKey).value_or(false)});
      }
    }
  }

  // The Profile's pins are what the Profile has pinned, which is not any one window's tab strip: a window that closes, or a Today tab torn off into a window of its own, would read as the
  // person having unpinned everything. window_pins.cc keeps the Profile's pins for exactly that (one pin at a time, never shrunk by a window that lacks some).
  // The kept pins have the titles they had when they were last changed, and a page's title changes without that: the title of a copy that is loaded (at its saved address; an unloaded
  // copy only shows its address) is the one to use.
  std::map<std::string, std::string> live_titles;
  std::map<std::string, CollectedPin> live_pins;  // the pins as the windows hold them, the most recently used window's first
  std::set<std::string> closing;                  // pins closed on purpose whose page still asks whether to leave (window_pins.h): left out even if kept
  BrowserWindowInterface* fullest = nullptr;
  int most = -1;
  for (BrowserWindowInterface* window : windows) {
    TabStripModel* model = window->GetTabStripModel();
    const int pins = model->IndexOfFirstNonPinnedTab();
    if (pins > most) {
      fullest = window;
      most = pins;
    }
    for (int i = 0; i < pins; ++i) {
      content::WebContents* contents = model->GetTabAtIndex(i)->GetContents();
      if (IsLeftoverOfAMovedSpace(contents)) continue;  // (a pin the Profile keeps under its identity is one all the same)
      if (IsPinClosing(contents)) {
        closing.insert(TabArchiveIdentity(contents));
        continue;  // closed on purpose, its page still asking whether to leave: no longer pinned
      }
      if (std::optional<CollectedPin> held = PinOfTab(contents)) {
        live_pins.emplace(held->identity, std::move(*held));
      }
      const PinFields fields = GetPinFields(contents);
      if (!fields.saved_url.is_valid() || contents->GetLastCommittedURL() != fields.saved_url || !IsLoadedCopy(contents)) {
        continue;
      }
      if (std::string title = RealTitle(LoadedPinTitle(contents), fields.saved_url); !title.empty()) {
        live_titles.emplace(TabArchiveIdentity(contents), std::move(title));
      }
    }
  }
  // What a loaded copy shows is the Profile's title for the pin from now on, so that it is not replaced by the older one the Profile kept when that window closes.
  for (const auto& [identity, title] : live_titles) {
    UpdateRetainedPinTitle(profile, identity, title);
  }
  out.removed_pins = RemovedProfilePins(profile);
  out.markers = ReadRemovalMarkers(prefs);
  for (removals::Marker& pending : PendingPinMarkers(profile)) out.markers.push_back(std::move(pending));  // (a pin removed this moment: its marker is written with the next pass of the kept pins)
  if (!read_only) CheckRemovals(prefs);
  // (A page of an import removed before it was ever a tab has its own marker, written with the removal: SetImportedLibrary. A tombstone alone is not the person's word: the apply round and the moves make them too.)
  std::set<std::string> have;  // the identities of the pins collected so far
  if (std::optional<std::vector<RetainedPin>> retained = RetainedProfilePins(profile)) {
    for (const RetainedPin& kept : *retained) {
      if (closing.contains(kept.identity)) {
        continue;
      }
      // The Profile keeps the address the page had (a pin with no saved address of its own keeps the one it showed): what is published
      // never carries a user name or password (crescent/url_display.h), and an address that is not valid is not published.
      const std::string kept_address = DisplaySpec(GURL(kept.url));
      if (kept_address.empty()) {
        continue;
      }
      CollectedPin pin;
      pin.identity = kept.identity;
      pin.url = kept_address;
      const auto live = live_titles.find(kept.identity);
      pin.title = live != live_titles.end() ? live->second : RealTitle(kept.title, GURL(kept.url));
      pin.name = base::UTF16ToUTF8(kept.name);
      pin.space = kept.space;
      pin.folder = kept.folder;
      pin.favorite = kept.favorite;
      pin.put_elsewhere = !kept.own_space.empty() || !kept.own_folder.empty();  // (the kept pin remembers where it belongs: its tab only stands elsewhere)
      // What a tab holds is the snooze; with no tab, what the Profile kept for the pin (RetainedPin: always the wake time it was kept with).
      {
        const auto held = live_pins.find(kept.identity);
        pin.snooze = PinSnooze(held != live_pins.end() ? held->second.snooze : std::nullopt, kept.snooze_until_ms);
      }
      // A Profile with no Space yet cannot keep a pin's changes up to date (a pin is kept under a Space), and windows that hold different pins do not replace the kept ones: what a window holds
      // of such a pin is the latest.
      if (kept.space.empty()) {
        if (const auto held = live_pins.find(kept.identity); held != live_pins.end()) {
          pin.url = held->second.url;
          pin.name = held->second.name;
          pin.space = held->second.space;
          pin.folder = held->second.folder;
          pin.favorite = held->second.favorite;
          pin.snooze = held->second.snooze;
        }
      }
      have.insert(pin.identity);
      out.pins.push_back(std::move(pin));
    }
  }
  // Pins a window holds that the Profile has not kept: none are kept yet (no window has held a pin since the browser started; the window with the most pins first), or one was never
  // recorded (a Profile with no Space yet has no Space to keep a pin under, and a window whose pins differ from the kept ones does not replace them), and it must not be left out
  // while it is plainly pinned. They follow the kept ones.
  std::vector<BrowserWindowInterface*> by_pins = windows;
  if (fullest) {
    std::stable_partition(by_pins.begin(), by_pins.end(), [&](BrowserWindowInterface* window) { return window == fullest; });
  }
  for (BrowserWindowInterface* window : by_pins) {
    TabStripModel* model = window->GetTabStripModel();
    for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) {
      content::WebContents* contents = model->GetTabAtIndex(i)->GetContents();
      if (have.contains(TabArchiveIdentity(contents)) || IsLeftoverOfAMovedSpace(contents) || IsPinClosing(contents) || closing.contains(TabArchiveIdentity(contents))) {
        continue;
      }
      if (std::optional<CollectedPin> pin = PinOfTab(contents)) {
        have.insert(pin->identity);
        // Closing the window that holds it is not unpinning it (the Profile's pins outlive their windows): the Profile keeps it too.
        RetainedPin keep;
        keep.identity = pin->identity;
        keep.space = pin->space;
        keep.folder = pin->folder;
        keep.url = pin->url;
        keep.title = pin->title;
        keep.name = base::UTF8ToUTF16(pin->name);
        keep.favorite = pin->favorite;
        keep.snooze_until_ms = pin->snooze.value_or(0);
        RetainPin(profile, keep);
        out.pins.push_back(std::move(*pin));
      }
    }
  }

  // An import writes its Spaces and folders at once and makes the pins only as each Space is opened and each folder expanded (import_materializer.cc): the pins it has recorded and not yet
  // made are the Profile's too, after the ones that exist, in the order they will be made.
  if (!library.empty()) {
    std::set<std::string> live;
    for (const CollectedPin& pin : out.pins) {
      live.insert(pin.identity);
    }
    // Most of the time every pin of the import has been made; the folders (slow to work out for a big library) are only needed while some are not.
    std::map<std::string, std::string> tab_folder;
    if (!PendingImportedPins(library, tab_folder, live).empty()) {
      tab_folder = ImportedTabFolders(profile, library);
      const SidebarFolderIndex index = IndexSidebarFolders(prefs->GetDict(kSidebarFoldersPref));
      std::erase_if(tab_folder, [&](const auto& entry) { return !index.contains(entry.second); });
    }
    for (const ImportedPin& pending : PendingImportedPins(library, tab_folder, live)) {
      // The address the browser will open (an import keeps the text it was given), as a pin that exists has it. Text the browser cannot read as an address is not a page a phone could
      // open, and is not looked into for a password the way the browser would read it: it is left out.
      const GURL pending_url(pending.url);
      if (!pending_url.is_valid()) {
        continue;
      }
      CollectedPin pin;
      pin.identity = pending.id;
      pin.url = DisplaySpec(pending_url);
      pin.title = pending.title;
      pin.name = pending.custom_name;
      pin.space = pending.space_id;
      pin.folder = pending.folder_id;
      pin.favorite = pending.favorite;
      // Its snooze is not known (no tab yet): left unset, never 0, which would wake it on every phone.
      out.pins.push_back(std::move(pin));
    }
  }
  MarkImportedPins(library, &out);
  // A stand-in Space that the person has put a pin or a folder in is theirs for good: the flag goes from the registry now, not only from this snapshot (a pin removed again later does not take the Space back from the Hub).
  for (CollectedSpace& space : out.spaces) {
    if (read_only || !space.stand_in || !StandInIsClaimed(out, space) || !prefs->IsUserModifiablePreference(kWorkspaceRegistryPref)) continue;
    {
      size_t pins_there = 0;
      for (const CollectedPin& one : out.pins) if (!one.favorite && one.space == space.id) ++pins_there;
      TraceHomeEvent(base::DictValue().Set("event", "stand-in-claimed").Set("space", space.id).Set("count", static_cast<int>(pins_there)));
    }
    base::DictValue registry_copy = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    for (base::Value& value : *registry_copy.FindList("spaces")) {
      if (base::DictValue* record = value.GetIfDict(); record && Str(*record, "id") == space.id) { record->Remove(kSpaceStandInKey); record->Remove(kSpaceStandInPinsKey); }
    }
    prefs->SetDict(kWorkspaceRegistryPref, std::move(registry_copy));
    space.stand_in = false;
  }

  // The open Today tabs: the unpinned tabs of the Profile's windows, the most recently used window first (`windows` is in that order), each window's in the order of its strip. A pin that a
  // window holds is a pin even when it has navigated away: the pinned tabs are not looked at here at all.
  if (with_tabs) {
    for (BrowserWindowInterface* window : windows) {
      if (crescent::IsQuickWindow(window)) {
        continue;
      }
      TabStripModel* model = window->GetTabStripModel();
      for (int i = model->IndexOfFirstNonPinnedTab(); i < model->count(); ++i) {
        if (std::optional<CollectedTab> tab = TabOf(window, model->GetTabAtIndex(i))) {
          out.tabs.push_back(std::move(*tab));
        }
      }
    }
  }
  return out;
}

// What was last read of the Profiles that are not loaded, by Profile directory: the stamp of their Preferences file (FileStamp: which file it was, with its modification time and size) and what it gave. Only the UI thread touches it; the reads are
// done by RefreshWindowlessProfiles, off it.
struct DiskRead {
  crescent::other_computers::FileStamp stamp;
  std::optional<CollectedProfile> profile;
  // The id its crescent.profile_id claims, whether or not the Spaces' registry beside it could be read (ReadProfileIdClaim): the claim is the folder's, not the registry's.
  std::string claimed_id;
  // What the read gave for the claim. A read that failed (the file exists and could not be opened, read or parsed) is kUnreadable, never "no claim", and is read again by every scan.
  crescent::other_computers::ClaimRead claim = crescent::other_computers::ClaimRead::kNotRead;
};
std::map<base::FilePath, DiskRead>& DiskReads() {
  static base::NoDestructor<std::map<base::FilePath, DiskRead>> reads;
  return *reads;
}
ReadGenerations& Generations() {
  static base::NoDestructor<ReadGenerations> generations;
  return *generations;
}
base::RepeatingClosure& ClosedProfileRead() {
  static base::NoDestructor<base::RepeatingClosure> told;
  return *told;
}
// Told of every Profile that loads and unloads, so that no read of a file from before is used (ReadGenerations), and so that a Profile is read again as soon as what it last wrote is on disk. UI thread only;
// never destroyed.
class ProfileReads : public ProfileManagerObserver, public ProfileObserver {
 public:
  static void Start() {
    static base::NoDestructor<ProfileReads> reads;
    reads->Observe();
  }
  void OnProfileAdded(Profile* profile) override {
    Generations().Loaded(profile->GetPath().AsUTF8Unsafe());
    DiskReads().erase(profile->GetPath());
    if (!profiles_.IsObservingSource(profile)) profiles_.AddObservation(profile);
  }
  void OnProfileManagerDestroying() override { manager_.Reset(); }
  void OnProfileWillBeDestroyed(Profile* profile) override {
    profiles_.RemoveObservation(profile);
    if (profile->IsOffTheRecord()) return;
    const base::FilePath path = profile->GetPath();
    Generations().Unloading(path.AsUTF8Unsafe());
    DiskReads().erase(path);
    profile->GetPrefs()->CommitPendingWrite(base::BindOnce(
        [](base::FilePath path) {
          Generations().Written(path.AsUTF8Unsafe());
          if (!ClosedProfileRead().is_null() && !browser_shutdown::HasShutdownStarted()) RefreshWindowlessProfiles(ClosedProfileRead());
        },
        path));
  }

 private:
  friend class base::NoDestructor<ProfileReads>;
  ProfileReads() = default;
  void Observe() {
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager || manager_.IsObserving()) return;
    manager_.Observe(manager);
    for (Profile* profile : manager->GetLoadedProfiles()) OnProfileAdded(profile);
  }
  base::ScopedObservation<ProfileManager, ProfileManagerObserver> manager_{this};
  base::ScopedMultiSourceObservation<Profile, ProfileObserver> profiles_{this};
};

// The Profiles (their ids) that had a window the browser read in this run. UI thread only.
std::set<std::string>& ProfilesThatHadAWindow() {
  static base::NoDestructor<std::set<std::string>> had;
  return *had;
}

// Reads the open file `file` from its start to its end into `text`. False when a read fails or the file is longer than `max_size` bytes (the same answer as base::ReadFileToStringWithMaxSize: the
// caller takes it for unreadable, which is retried). Reads through the handle it is given, so what it returns is the contents of the very file that handle was stamped from.
bool ReadOpenFileWithMaxSize(base::File& file, size_t max_size, std::string* text) {
  text->clear();
  uint8_t buffer[64 * 1024];
  int64_t offset = 0;
  while (true) {
    const std::optional<size_t> got = file.Read(offset, buffer);
    if (!got) {
      text->clear();
      return false;
    }
    if (*got == 0) {
      return true;  // end of file
    }
    if (*got > max_size || text->size() > max_size - *got) {
      text->clear();
      return false;
    }
    text->append(reinterpret_cast<const char*>(buffer), *got);
    offset += static_cast<int64_t>(*got);
  }
}

// The stamp of the open file `file`: its modification time and size (`info`), and which file it is. Reads it from the open handle, so it describes the file that is then read, not whatever is in the
// path by then. A system that gives no identity leaves has_identity false, and that stamp is never taken for unchanged (the file is then read by every scan: the cheap, safe side).
crescent::other_computers::FileStamp StampOf(const base::File& file, const base::File::Info& info) {
  crescent::other_computers::FileStamp stamp;
  stamp.valid = true;
  stamp.modified_us = info.last_modified.ToDeltaSinceWindowsEpoch().InMicroseconds();
  stamp.size = info.size;
#if BUILDFLAG(IS_POSIX)
  struct stat st;
  if (fstat(file.GetPlatformFile(), &st) == 0) {
    stamp.device = static_cast<uint64_t>(st.st_dev);
    stamp.file_number = static_cast<uint64_t>(st.st_ino);
    stamp.changed_s = static_cast<int64_t>(st.st_ctime);
    stamp.has_identity = true;
  }
#elif BUILDFLAG(IS_WIN)
  BY_HANDLE_FILE_INFORMATION handle_info;
  if (GetFileInformationByHandle(file.GetPlatformFile(), &handle_info)) {
    stamp.device = handle_info.dwVolumeSerialNumber;
    stamp.file_number = (static_cast<uint64_t>(handle_info.nFileIndexHigh) << 32) | handle_info.nFileIndexLow;
    stamp.has_identity = true;
  }
#endif
  return stamp;
}

}  // namespace

// Whether the Profile's saved windows are still to come by themselves (crash_recovery.h: a start after a crash before it has read them, one that waits because the last few stopped soon, or one whose window was
// closed first). A window it has meanwhile does not show its open tabs: until they are back it is read as a Profile with no window, which says nothing of them (else every other device would see them closed).
bool SavedTabsStillToCome(Profile* profile) {
  const ExitTypeService* service = ExitTypeService::GetInstanceForProfile(profile);
  return service && service->waiting_for_user_to_ack_crash() && (service->CrescentReopensAfterCrash() || service->CrescentReopensOnceLasted());
}

namespace {

// A Profile that is loaded but is not read for want of a usable window (none open, or its session still being restored): as its own prefs tell, nothing of its pages.
std::optional<CollectedProfile> ReadLoadedWithoutWindow(Profile* profile, const std::string& name) {
  PrefService* prefs = profile->GetPrefs();
  const std::string id = prefs->GetString(kProfileSyncIdPref);
  if (!base::Uuid::ParseLowercase(id).is_valid() || !SavedValueIsReal(prefs, kWorkspaceRegistryPref)) {
    return std::nullopt;  // never read for the Hub (its id is not settled yet), or its registry cannot be read
  }
  const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
  if (!registry.empty() && !IsValidWorkspaceRegistry(registry)) {
    return std::nullopt;
  }
  std::optional<CollectedProfile> listed = ProfileFromRegistry(id, name, prefs->GetString(kProfileEmojiPref), &registry);
  if (listed) {
    listed->emptied_on_purpose = prefs->GetBoolean(kProfileSpacesRemovedPref);
    listed->removed_space = prefs->GetString(kProfileTrashedSpacePref);
    listed->markers = ReadRemovalMarkers(prefs);
  }
  // A Profile that had a window in this run and has none now, while the browser goes on (not one whose session is still being put back, and not the windows closing at quit, which the next start
  // restores with the same tabs): the person closed its last window, so it has no open tabs, which the Hub's rows for it must say.
  const bool quitting = browser_shutdown::HasShutdownStarted() || browser_shutdown::IsTryingToQuit();
  if (listed && ProfilesThatHadAWindow().contains(id) && !crescent::ProfileIsRestoring(profile) && !SavedTabsStillToCome(profile) && !quitting) {
    listed->closed_all_windows = true;
  }
  return listed;
}

// What a Preferences file's kept list gave (ParseWindowlessProfile), as the pins ReadProfile makes of a loaded Profile's kept list: the address as it is published, the title it is known by, its snooze.
void FinishKeptPins(CollectedProfile* profile) {
  for (const KeptPinRead& kept : profile->kept_read) {
    const std::string address = DisplaySpec(GURL(kept.url));
    if (address.empty()) continue;  // (an address that is not published is no pin of the snapshot, as in ReadProfile)
    CollectedPin pin;
    pin.identity = kept.identity;
    pin.url = address;
    pin.title = RealTitle(kept.title, GURL(kept.url));
    pin.name = kept.name;
    pin.space = kept.space;
    pin.folder = kept.folder;
    pin.favorite = kept.favorite;
    pin.put_elsewhere = kept.put_elsewhere;
    pin.snooze = PinSnooze(std::nullopt, kept.snooze_until_ms);
    profile->pins.push_back(std::move(pin));
  }
  profile->kept_read.clear();
}

// A loaded Profile with no window that has its pins kept (a window of it was open in this run, or its list was read from the disk): its Spaces, folders and pins as the preferences have them, for a send
// to speak for (PublishSnapshot::windowless). Not one whose session is being put back (its pins are not all back), whose Space the person deleted last, or whose registry cannot be read: those are
// listed as before.
std::optional<CollectedProfile> ReadLoadedWithoutWindowForSend(Profile* profile) {
  PrefService* prefs = profile->GetPrefs();
  if (crescent::ProfileIsRestoring(profile) || prefs->GetBoolean(kProfileSpacesRemovedPref) || !RetainedProfilePins(profile)) return std::nullopt;
  std::optional<CollectedProfile> read = ReadProfile(profile, {}, /*with_tabs=*/false, /*read_only=*/true);
  if (!read || read->spaces.empty() || read->unfinished_first) return std::nullopt;
  const bool quitting = browser_shutdown::HasShutdownStarted() || browser_shutdown::IsTryingToQuit();
  read->windowless_read = true;
  read->closed_all_windows = ProfilesThatHadAWindow().contains(read->id) && !SavedTabsStillToCome(profile) && !quitting;
  return read;
}

// In an order that does not move with which window was used last: the Profiles are nodes under the root, and their order is part of what is sent.
bool FolderBefore(const std::string& x, const std::string& y) {
  const bool first_x = x == "Default", first_y = y == "Default";
  if (first_x != first_y) return first_x;  // the first Profile is Default
  return x.size() != y.size() ? x.size() < y.size() : x < y;  // Profile 2 before Profile 10
}

}  // namespace

bool BrowserIsQuitting() { return browser_shutdown::HasShutdownStarted() || browser_shutdown::IsTryingToQuit(); }

bool AnyProfileRestoring() {
  auto* manager = g_browser_process->profile_manager();
  if (!manager) return false;
  for (Profile* profile : manager->GetLoadedProfiles()) {
    if (profile->IsRegularProfile() && crescent::ProfileIsRestoring(profile)) return true;
  }
  return false;
}

void WhenClosedProfileIsRead(base::RepeatingClosure told) {
  ClosedProfileRead() = std::move(told);
}

void RefreshWindowlessProfiles(base::OnceClosure done) {
  ProfileReads::Start();
  auto* manager = g_browser_process->profile_manager();
  struct Job {
    base::FilePath path;
    crescent::other_computers::FileStamp known;  // the file as the last read of it saw it (an invalid stamp when it has none)
    crescent::other_computers::ClaimRead last_claim;  // what the last read of this folder gave (kNotRead when it has none)
    uint64_t begun;  // ReadGenerations: the read is thrown away if the Profile has been loaded since
  };
  std::vector<Job> jobs;
  std::set<base::FilePath> unloaded;
  if (manager) {
    for (ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
      const base::FilePath path = entry->GetPath();
      if (entry->IsOmitted() || entry->IsEphemeral() || IsProfileDirectoryMarkedForDeletion(path) || manager->GetProfileByPath(path)) {
        continue;
      }
      unloaded.insert(path);
      if (!Generations().MayRead(path.AsUTF8Unsafe())) continue;  // (what it wrote when it unloaded is still on its way to the disk)
      const auto known = DiskReads().find(path);
      jobs.push_back({path, known != DiskReads().end() ? known->second.stamp : crescent::other_computers::FileStamp(),
                      known != DiskReads().end() ? known->second.claim : crescent::other_computers::ClaimRead::kNotRead, Generations().Begin(path.AsUTF8Unsafe())});
    }
  }
  std::erase_if(DiskReads(), [&](const auto& entry) { return !unloaded.contains(entry.first); });
  if (jobs.empty()) {
    std::move(done).Run();
    return;
  }
  struct Result {
    base::FilePath path;
    DiskRead read;
    uint64_t begun = 0;
  };
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](std::vector<Job> jobs) {
            std::vector<Result> results;
            for (const Job& job : jobs) {
              using crescent::other_computers::ClaimRead;
              using crescent::other_computers::ReadClaimAgain;
              Result result{job.path, {}, job.begun};
              const base::FilePath file_path = job.path.AppendASCII("Preferences");
              // A file that is not there claims nothing (known); one that is there and cannot be opened, read or parsed is NOT known to claim nothing: it is retried by every scan, since giving the
              // read permission back, or finishing a copy, may leave the modification time as it was.
              // FLAG_WIN_SHARE_DELETE: the handle stays open for the stamp AND the read, and must not keep the browser (or a sync tool) from replacing or deleting the file meanwhile.
              base::File file(file_path, base::File::FLAG_OPEN | base::File::FLAG_READ | base::File::FLAG_WIN_SHARE_DELETE);
              base::File::Info info;
              if (!file.IsValid()) {
                result.read.claim = file.error_details() == base::File::FILE_ERROR_NOT_FOUND ? ClaimRead::kNoFile : ClaimRead::kUnreadable;
              } else if (!file.GetInfo(&info)) {
                result.read.claim = ClaimRead::kUnreadable;
              } else {
                // The same file, as it was: a file atomically put in the place of the one that was read can have the same modification time and size, so the file's identity is compared too.
                const crescent::other_computers::FileStamp stamp = StampOf(file, info);
                if (!ReadClaimAgain(job.last_claim, crescent::other_computers::FileUnchanged(job.known, stamp))) {
                  continue;  // a known answer for a file that has not changed since
                }
                result.read.stamp = stamp;
                std::string text;
                // The contents come from the SAME open handle the stamp was taken from (never by reopening the path: a file put in the path between the two would pair its claim with this stamp, and the
                // next scan would then skip it as unchanged). A finite allocation limit; the text is parsed and dropped, never kept or logged.
                if (ReadOpenFileWithMaxSize(file, 16 * 1024 * 1024, &text)) {
                  if (const std::optional<std::string> claimed = ReadProfileIdClaim(text)) {
                    result.read.profile = ParseWindowlessProfile(text, std::string());
                    result.read.claimed_id = *claimed;
                    result.read.claim = ClaimRead::kRead;
                  } else {
                    result.read.claim = ClaimRead::kUnreadable;  // not a Preferences document (cut short, empty or damaged): it may carry an id
                  }
                } else {
                  result.read.claim = ClaimRead::kUnreadable;
                }
              }
              results.push_back(std::move(result));
            }
            return results;
          },
          std::move(jobs)),
      base::BindOnce(
          [](base::OnceClosure done, std::vector<Result> results) {
            for (Result& result : results) {
              if (!Generations().MayKeep(result.path.AsUTF8Unsafe(), result.begun)) continue;  // (loaded since the read began)
              if (result.read.profile && result.read.profile->windowless_read) FinishKeptPins(&*result.read.profile);
              DiskReads()[result.path] = std::move(result.read);
            }
            std::move(done).Run();
          },
          std::move(done)));
}

bool WindowlessReadable(const std::string& folder, Profile* loaded) {
  if (loaded) return !crescent::ProfileIsRestoring(loaded) && !loaded->GetPrefs()->GetBoolean(kProfileSpacesRemovedPref) && RetainedProfilePins(loaded).has_value();
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return false;
  const auto read = DiskReads().find(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder)));
  return read != DiskReads().end() && read->second.profile && read->second.profile->windowless_read;
}

std::optional<PinCounts> CountProfilePins(Profile* profile) {
  std::vector<BrowserWindowInterface*> windows;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (window->GetProfile() == profile && window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !window->IsDeleteScheduled() && window->GetTabStripModel()) {
      windows.push_back(window);
    }
    return true;
  });
  // With no window open the pins are the ones the browser keeps for the Profile (and an import's not made yet); a Profile never opened since the browser started keeps none that are known.
  if (windows.empty() && !RetainedProfilePins(profile)) {
    return std::nullopt;
  }
  if (std::optional<CollectedProfile> collected = ReadProfile(profile, windows)) {
    return CountPins(collected->pins);
  }
  const std::optional<std::vector<RetainedPin>> kept = RetainedProfilePins(profile);
  if (!kept) {
    return std::nullopt;
  }
  PinCounts counts;
  for (const RetainedPin& pin : *kept) {
    ++(pin.favorite ? counts.favorites : counts.pins);
    if (!pin.favorite) counts.pin_ids.insert(pin.identity);
  }
  return counts;
}

std::string ProfileSyncIdOf(PrefService* prefs) {
  const std::string id = prefs->GetString(kProfileSyncIdPref);
  return base::Uuid::ParseLowercase(id).is_valid() ? id : std::string();
}

ProfileForm CollectedProfileForm(Profile* profile) {
  ProfileForm out;
  out.name = ProfileNodeName(ProfileName(profile));
  out.icon = profile->GetPrefs()->GetString(kProfileEmojiPref);
  return out;
}

ProfileClaims ProfileIdClaims() {
  ProfileClaims out;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return out;
  for (ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
    const base::FilePath path = entry->GetPath();
    if (entry->IsOmitted() || entry->IsEphemeral() || IsProfileDirectoryMarkedForDeletion(path)) continue;
    const std::string folder = path.BaseName().AsUTF8Unsafe();
    if (Profile* loaded = manager->GetProfileByPath(path)) {
      if (!loaded->IsRegularProfile()) continue;
      crescent::other_computers::AddFolderClaim(folder, crescent::other_computers::ClaimRead::kRead, loaded->GetPrefs()->GetString(kProfileSyncIdPref), &out.ids, &out.unknown);
    } else if (const auto cached = DiskReads().find(path); cached != DiskReads().end()) {
      // (a folder with a damaged registry still claims its id; one whose file could not be read is unknown)
      crescent::other_computers::AddFolderClaim(folder, cached->second.claim, cached->second.claimed_id, &out.ids, &out.unknown);
    } else {
      crescent::other_computers::AddFolderClaim(folder, crescent::other_computers::ClaimRead::kNotRead, std::string(), &out.ids, &out.unknown);  // not read yet
    }
  }
  return out;
}

bool RestoreSpaceBindings(NodeIds& ids, const std::map<std::string, crescent::sync::HubNode>& hub) {
  bool changed = false;
  auto* manager = g_browser_process->profile_manager();
  if (!manager) return false;
  std::vector<std::pair<std::string, std::vector<CollectedSpace>>> profiles;  // every Profile that is loaded, or was read from the disk
  for (Profile* profile : manager->GetLoadedProfiles()) {
    if (!profile->IsRegularProfile()) continue;
    std::vector<CollectedSpace> of;
    if (const base::ListValue* spaces = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).FindList("spaces")) {
      for (const base::Value& value : *spaces) if (value.is_dict()) of.push_back(CollectedSpaceOf(value.GetDict()));
    }
    profiles.emplace_back(profile->GetPrefs()->GetString(kProfileSyncIdPref), std::move(of));
  }
  for (const auto& [path, read] : DiskReads()) if (read.profile) profiles.emplace_back(read.profile->id, read.profile->spaces);
  for (const auto& [remote, spaces] : profiles) {
    if (remote.empty()) continue;
    for (const CollectedSpace& space : spaces) {
      if (space.id.empty() || space.hub_id.empty() || ids.HubId(remote, space.id) == space.hub_id) continue;
      const auto node = hub.find(space.hub_id);
      if (node == hub.end() || node->second.type != "space" || node->second.parent != remote) continue;  // the Hub's own Space of this Profile
      // ... and no other Space of the Profile has that Hub id (the id the browser would make from its own id is one: it counts too).
      if (std::ranges::any_of(spaces, [&](const CollectedSpace& other) { return other.id != space.id && ids.HubId(remote, other.id) == space.hub_id; })) continue;
      ids.Keep(remote, space.id, space.hub_id);
      changed = true;
    }
  }
  return changed;
}

std::map<std::string, std::set<std::string>> UnboundMarkedThings() {
  std::map<std::string, std::set<std::string>> out;
  auto* manager = g_browser_process->profile_manager();
  if (!manager) return out;
  const auto add = [&out](const std::string& profile, const std::vector<removals::Marker>& markers) {
    for (const removals::Marker& marker : markers) if (marker.hub.empty()) out[profile].insert(marker.thing);
  };
  for (Profile* profile : manager->GetLoadedProfiles()) {
    if (!profile->IsRegularProfile()) continue;
    std::vector<removals::Marker> markers = ReadRemovalMarkers(profile->GetPrefs());
    for (removals::Marker& pending : PendingPinMarkers(profile)) markers.push_back(std::move(pending));
    add(profile->GetPrefs()->GetString(kProfileSyncIdPref), markers);
  }
  for (const auto& [path, read] : DiskReads()) if (read.profile) add(read.profile->id, read.profile->markers);
  return out;
}

namespace {
crescent::sync::PublishSnapshot CollectSnapshot(std::map<std::string, std::string>* folders, const NodeIds* ids, const std::set<std::string>* only_folders, const std::set<std::string>* excluded_folders, bool binds, bool windowless);
}  // namespace

crescent::sync::PublishSnapshot CollectPublishSnapshot(std::map<std::string, std::string>* folders, const NodeIds* ids, const std::set<std::string>* only_folders,
                                                       const std::set<std::string>* excluded_folders, bool windowless) {
  if (ids) FlushPinSync();  // what the person did to the pins a moment ago is written first: its notes are in the preferences the snapshot is made from
  return CollectSnapshot(folders, ids, only_folders, excluded_folders, /*binds=*/true, windowless);
}

crescent::sync::PublishSnapshot LookPublishSnapshot(std::map<std::string, std::string>* folders, const NodeIds* ids, const std::set<std::string>* only_folders,
                                                    const std::set<std::string>* excluded_folders, bool windowless) {
  return CollectSnapshot(folders, ids, only_folders, excluded_folders, /*binds=*/false, windowless);
}

namespace {
crescent::sync::PublishSnapshot CollectSnapshot(std::map<std::string, std::string>* folders, const NodeIds* ids, const std::set<std::string>* only_folders, const std::set<std::string>* excluded_folders, bool binds, bool windowless) {
  static const bool source_set = [] {
    RemovalLedger::SetLoadedPrefsSource(base::BindRepeating([] {
      std::vector<PrefService*> out;
      if (auto* manager = g_browser_process->profile_manager()) {
        for (Profile* profile : manager->GetLoadedProfiles())
          if (profile->IsRegularProfile()) out.push_back(profile->GetPrefs());
      }
      return out;
    }));
    return true;
  }();
  (void)source_set;
  // Per Profile: its window with the most pins (the most recently used of equals).
  std::vector<Profile*> order;
  std::map<Profile*, std::vector<BrowserWindowInterface*>> windows_of;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (window->GetType() != BrowserWindowInterface::TYPE_NORMAL || window->IsDeleteScheduled() || !window->GetTabStripModel()) {
      return true;
    }
    Profile* profile = window->GetProfile();
    if (!FolderMayBeRead(only_folders, excluded_folders, profile->GetPath().BaseName().AsUTF8Unsafe())) {
      return true;  // not a linked Profile, or one that holds a Hub Profile's id and is not linked: not read, nothing of it is touched (no id is made, no Home is made up)
    }
    // A window still being restored does not have its pins yet: its Profile is not read (it is listed with its Spaces, below). One marked for deletion is not listed at all, whatever its
    // windows are doing: a snapshot that lists it says the deletion did not happen.
    // A temporary (ephemeral) Profile is never published: Chromium's own cleanup removes its folder after a crash without telling the host, so whatever the record held of it would stay.
    bool ephemeral = false;
    if (auto* manager = g_browser_process->profile_manager()) {
      if (ProfileAttributesEntry* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath())) ephemeral = entry->IsEphemeral();
    }
    if (!ProfileMayBePublished(profile->IsRegularProfile(), crescent::ProfileIsRestoring(profile) || SavedTabsStillToCome(profile), IsProfileDirectoryMarkedForDeletion(profile->GetPath()), ephemeral)) {
      return true;
    }
    if (!windows_of.contains(profile)) {
      order.push_back(profile);
    }
    windows_of[profile].push_back(window);
    return true;
  });
  struct Row {
    std::string folder;
    CollectedProfile profile;
    bool read;  // with a window: its pins are read and it is covered
    raw_ptr<PrefService> prefs;  // a loaded Profile's own preferences (null for one that is not loaded)
  };
  std::vector<Row> rows;
  std::set<std::string> ids_taken;
  std::set<base::FilePath> read_paths;
  for (Profile* profile : order) {
    if (std::optional<CollectedProfile> collected = ReadProfile(profile, windows_of[profile], /*with_tabs=*/true)) {
      ids_taken.insert(collected->id);
      ProfilesThatHadAWindow().insert(collected->id);
      read_paths.insert(profile->GetPath());
      if (folders) {
        (*folders)[collected->id] = profile->GetPath().BaseName().AsUTF8Unsafe();
      }
      rows.push_back({profile->GetPath().BaseName().AsUTF8Unsafe(), std::move(*collected), true, profile->GetPrefs()});
    }
  }
  // Every other Profile that exists is listed as well, with its Spaces and not read (no window, or one still restoring): a Space "Move its Spaces" took to it is then seen to have moved,
  // and a deletion called off finds it in the Hub. One not made known to the Hub yet (no id), whose registry cannot be read, or that is omitted, ephemeral or marked for deletion, is not.
  if (auto* manager = g_browser_process->profile_manager()) {
    for (ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
      const base::FilePath path = entry->GetPath();
      if (read_paths.contains(path) || entry->IsOmitted() || entry->IsEphemeral() || IsProfileDirectoryMarkedForDeletion(path)) {
        continue;
      }
      if (!FolderMayBeRead(only_folders, excluded_folders, path.BaseName().AsUTF8Unsafe())) {
        continue;  // not a linked Profile, or an excluded one: not listed, not read
      }
      std::optional<CollectedProfile> listed;
      PrefService* listed_prefs = nullptr;
      if (Profile* loaded = manager->GetProfileByPath(path)) {
        if (!loaded->IsRegularProfile()) continue;
        if (windowless) listed = ReadLoadedWithoutWindowForSend(loaded);
        if (!listed) listed = ReadLoadedWithoutWindow(loaded, ProfileName(loaded));
        listed_prefs = loaded->GetPrefs();
      } else if (const auto cached = DiskReads().find(path); cached != DiskReads().end() && cached->second.profile) {
        listed = *cached->second.profile;
        listed->name = base::UTF16ToUTF8(entry->GetLocalProfileName());
        // (Its last window was closed in this run and the Profile has been let go of since: the same as a loaded one with no window.)
        listed->closed_all_windows = ProfilesThatHadAWindow().contains(listed->id) && !browser_shutdown::HasShutdownStarted() && !browser_shutdown::IsTryingToQuit();
      }
      if (listed && ids_taken.insert(listed->id).second) {
        rows.push_back({path.BaseName().AsUTF8Unsafe(), std::move(*listed), false, listed_prefs});
      }
    }
  }
  std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return FolderBefore(a.folder, b.folder); });
  crescent::sync::PublishSnapshot snapshot;
  // The record of deletions (removal_prefs.h) is for a collection that has the ids: a look with none (a dry one) says nothing of what was deleted.
  RemovalLedger* ledger = RemovalLedger::Get();
  crescent::removals::Noted noted;
  noted.on = ids && ledger->ready();
  if (noted.on) {
    noted.vault = ledger->vault();
    noted.file = ledger->file();
  }
  // Every Profile of the library, listed or not (PublishSnapshot::library). One whose id cannot be told now may be any of those a moved page waits for.
  bool id_unknown = false, one_unread = false;
  if (auto* manager = g_browser_process->profile_manager(); manager && noted.on) {
    for (ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
      const base::FilePath path = entry->GetPath();
      if (entry->IsOmitted() || entry->IsEphemeral() || IsProfileDirectoryMarkedForDeletion(path) || !FolderMayBeRead(only_folders, excluded_folders, path.BaseName().AsUTF8Unsafe())) continue;
      Profile* loaded = manager->GetProfileByPath(path);
      const auto read = DiskReads().find(path);
      const std::string id = loaded ? ProfileSyncIdOf(loaded->GetPrefs()) : read != DiskReads().end() ? read->second.claimed_id : std::string();
      if (id.empty()) id_unknown = true;
      else snapshot.library.insert(id);
      one_unread = one_unread || std::ranges::none_of(rows, [&](const Row& row) { return row.folder == path.BaseName().AsUTF8Unsafe(); });
    }
  }
  for (Row& row : rows) {
    // The ids first, then the binding, then the snapshot (docs/plans/removals-without-questions.md, 7.2): the first round that reads a marker adds the vault and the Hub's id of the thing, which never
    // change after, and the preference is written before the snapshot uses the marker (the send's commit holds it). With ids that are being made again (their Hub ids are guesses), or a Profile whose
    // preferences cannot be written here, an unbound marker is not bound and not sent: it waits for the round that can.
    // Ids that are still to be made again after ids.json was lost are guesses. Of such a Profile a send lists only the Spaces whose ids are known (one that was moved into it), and binds none of its markers, until
    // a round with a window of it has made them again (RecoverIdsByProfile).
    const bool guessed = ids && (ids->unrecovered().contains(row.profile.id) || (binds && ids->lost())) && (!row.read || (binds && windowless));
    if (guessed) {
      row.read = row.profile.windowless_read = false;
      std::erase_if(row.profile.spaces, [&](const CollectedSpace& space) { return !ids->IsBound(row.profile.id, space.id); });
    }
    if (noted.on && ids) {
      const std::string made_up = MadeUpHomeId(row.profile.id);
      const auto hub_of = [&](const std::string&, const std::string& thing) { return thing == made_up ? thing : ids->HubId(row.profile.id, thing); };
      // A look binds nothing. A send binds when the ids are sound, in the copy it sends (a Profile that is not loaded has no preferences to write: the binding goes out all the same, and the preference follows when it can).
      const bool can_bind = binds && !ids->lost() && !ids->unrecovered().contains(row.profile.id);
      if (can_bind && row.prefs) {
        std::vector<crescent::removals::Marker> held = ReadRemovalMarkers(row.prefs.get());
        if (crescent::removals::BindMarkers(&held, noted.vault, hub_of) > 0) WriteRemovalMarkers(row.prefs.get(), held);
      }
      // A Profile that is not loaded has no preferences to write: its bindings are kept in removals.json, and a marker is used only once the file has it (so a crash between cannot leave a send whose binding
      // nobody kept). The first send asks for the write and leaves the marker out; the next one has it.
      if (!row.prefs) {
        std::map<std::string, std::string> keep;
        for (crescent::removals::Marker& marker : row.profile.markers) {
          if (!marker.hub.empty()) continue;
          if (const auto bound = noted.file.bound.find(marker.id); bound != noted.file.bound.end()) {
            marker.hub = bound->second;
            marker.vault = noted.vault;
          } else if (can_bind) {
            keep[marker.id] = hub_of(marker.type, marker.thing);
          }
        }
        if (!keep.empty()) ledger->KeepBindings(keep);
      }
      // What the snapshot is made of: the markers as bound now, the ones not written yet included (a pin removed this moment: its marker comes with the next pass of the kept pins, bound the same way); the rest waits.
      const std::vector<crescent::removals::Marker> all = row.profile.markers;
      crescent::removals::BindOrWait(&row.profile.markers, can_bind && row.prefs, noted.vault, hub_of);
      for (const crescent::removals::Marker& marker : all) {
        if (!noted.file.IsFinished(marker.id) && std::ranges::none_of(row.profile.markers, [&](const auto& used) { return used.id == marker.id; })) SetAside(marker, row.profile.id, ids, &snapshot);
      }
    }
    // (A Profile with no window whose last Space the person deleted is listed, not covered, and marked `emptied`: its Spaces go to the Trash, its Favorites stay: EmptiedOnPurpose.)
    if (!windowless) row.profile.windowless_read = false;
    AppendProfile(row.profile, &snapshot, ids, row.read || row.profile.windowless_read, &noted);
    snapshot.stamps[row.profile.id] = row.prefs ? StampFromPref(row.prefs->GetDict(kSyncMarksPref)) : row.profile.stamp;
    if (binds && row.prefs) MarkMayBeRecorded(row.prefs.get());
  }
  if (id_unknown)
    for (const auto& [thing, removal] : snapshot.removals)
      if (!removal.to_profile.empty()) snapshot.library.insert(removal.to_profile);
  // A Profile that is not listed (between its unloading and its next reading, or a file that is damaged) may have markers that point to any of these (PublishSnapshot::awaited).
  if (one_unread)
    for (const auto& [thing, removal] : snapshot.removals) snapshot.awaited.insert(thing);
  if (ids) snapshot.ids_number = ids->number();
  if (noted.on) {
    // Markers that are finished, or whose thing is here again, end (the file first). Those made for another vault (an earlier pairing) do nothing, and are dropped; one the ids contradict is never used.
    std::set<std::string> ended = noted.use.finished;
    ended.insert(noted.use.other_vault.begin(), noted.use.other_vault.end());
    ended.insert(noted.withdrawn.begin(), noted.withdrawn.end());
    ledger->Ended(ended);
    if (!noted.use.contradicted.empty()) LOG(WARNING) << "removals: " << noted.use.contradicted.size() << " marker(s) do not agree with the ids kept; they are not used";
  }
  return snapshot;
}
}  // namespace

void TraceHomeEvent(base::DictValue line) {
  const auto* command_line = base::CommandLine::ForCurrentProcess();
  if (command_line->HasSwitch("crescent-mac-sync-qa")) crescent::mac_sync::MacSync::Get()->TraceHub(line.Clone());
  if (command_line->HasSwitch("crescent-phone-sync-qa")) PhoneSync::Get()->Trace(std::move(line));
}

bool HasLiveEntry(const crescent::sync::Published& published, const std::string& id) {
  const auto entry = published.entries.find(id);
  return entry != published.entries.end() && entry->second.gone_at == 0;
}

std::string FirstHubSpace(const std::string& remote, const std::map<std::string, crescent::sync::HubNode>& hub, base::FunctionRef<bool(const std::string&)> held) {
  // The core's rule (apply.h: FirstLiveSpaceOf) over the Hub without the Spaces another Profile here still has.
  std::map<std::string, crescent::sync::HubNode> unheld;
  for (const auto& [id, node] : hub) {
    if (node.type == "space" && node.parent == remote && held(id)) continue;
    unheld.emplace(id, node);
  }
  return crescent::sync::FirstLiveSpaceOf(remote, unheld);
}

namespace {
Profile* LoadedProfileOfFolder(const std::string& folder) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  return manager ? manager->GetProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder))) : nullptr;
}
}  // namespace

bool BindStandIns(const std::vector<StandInProfile>& profiles, NodeIds& ids, const std::map<std::string, crescent::sync::HubNode>& hub, std::string& record, base::FunctionRef<void(base::DictValue)> trace) {
  static base::NoDestructor<std::map<std::string, std::string>> last_said;  // the reason each folder gave last: said again only when it changes
  bool bound = false;
  for (const StandInProfile& one : profiles) {
    const std::string& folder = one.folder;
    const std::string& remote = one.remote;
    const auto skip = [&](const char* why) {
      std::string& said = (*last_said)[folder];
      if (said == why) return;
      said = why;
      trace(base::DictValue().Set("event", "stand-in-skip").Set("folder", folder).Set("why", why));
    };
    Profile* profile = LoadedProfileOfFolder(folder);
    if (!profile || !profile->IsRegularProfile()) continue;
    const base::DictValue& registry = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref);
    const base::ListValue* spaces = registry.FindList("spaces");
    if (!spaces || spaces->empty()) { skip("no-spaces"); continue; }
    if (spaces->size() != 1 || !spaces->front().is_dict()) { skip("several-spaces"); continue; }
    if (!IsStandInSpaceRecord(spaces->front().GetDict())) { skip("not-a-stand-in"); continue; }
    const std::string* raw = spaces->front().GetDict().FindString("id");
    if (!raw) continue;
    // Bound already: done, unless the record was not saved after the ids (a quit between the two), in which case it is seeded now, before anything of this computer's could be sent for it.
    const std::string now_id = ids.IsBound(remote, *raw) ? ids.HubId(remote, *raw) : std::string();
    const crescent::sync::Published published = crescent::sync::Published::Parse(record);
    if (!now_id.empty() && published.entries.contains(now_id)) { skip("bound"); continue; }
    // A Space of another Profile here that still has it (moved on the Hub, not here yet) is never taken.
    const auto held_by_another = [&](const std::string& space) {
      for (const StandInProfile& other : profiles) {
        if (other.folder == folder) continue;
        const std::optional<std::string> there = ids.RawId(other.remote, space);
        if (!there) continue;
        Profile* other_profile = LoadedProfileOfFolder(other.folder);
        if (!other_profile || HasSpaceID(other_profile->GetPrefs()->GetDict(kWorkspaceRegistryPref), *there)) return true;
      }
      return false;
    };
    // Never a Space the record has as this computer's (one of another Profile here, deleted there but not yet sent, say; one whose deletion was sent can come back, moved, and is free): its entry would be taken as
    // the record of the stand-in, and the stand-in's name and icon sent over it as an edit.
    const std::string space = !now_id.empty() && crescent::sync::IsHubSpaceOf(now_id, remote, hub) ? now_id
        : FirstHubSpace(remote, hub, [&](const std::string& id) {
          // A Space the record has as this computer's and this Profile still has is taken; one the record has and the Profile lost (its registry was lost: nothing says it was deleted) is free for the Home to stand for.
          const std::optional<std::string> there = ids.RawId(remote, id);
          const bool here = there && HasSpaceID(registry, *there);
          return (HasLiveEntry(published, id) && here) || held_by_another(id);
        });
    if (space.empty()) {
      // A binding whose record was not saved, to a Space the Hub no longer has (it went to the Trash meanwhile): let go, so the stand-in is a stand-in again and never sent as that Space, out of the Trash.
      if (!now_id.empty()) {
        ids.Keep(remote, *raw, remote + "_" + *raw);
        bound = true;
        trace(base::DictValue().Set("event", "stand-in-released").Set("space", now_id));
      } else {
        skip("hub-has-no-space");
      }
      continue;
    }
    const std::set<std::string> only = {folder};
    const crescent::sync::PublishSnapshot before = LookPublishSnapshot(nullptr, &ids, &only, nullptr);
    // Not one that cannot be read now, not one the person has put something in (it is theirs, and is sent), and never for a Space they deleted here.
    if (!before.covered.contains(remote)) { skip("not-read"); continue; }
    if (before.removed_spaces.contains(space)) { skip("space-deleted-here"); continue; }
    if (std::ranges::any_of(before.nodes, [&](const crescent::sync::PublishNode& node) { return IsRealSpace(before, node) && node.id != now_id; })) { skip("home-is-the-persons"); continue; }
    ids.Keep(remote, *raw, space);
    {
      base::DictValue stored = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).Clone();
      if (SetSpaceHubId(stored, *raw, space)) profile->GetPrefs()->SetDict(kWorkspaceRegistryPref, std::move(stored));  // (the binding is kept in the Space's own record too)
    }
    crescent::sync::PublishSnapshot now = LookPublishSnapshot(nullptr, &ids, &only, nullptr);
    crescent::sync::MatchProfileText(&now, hub, {remote});
    const crescent::sync::LinkResult baseline = crescent::sync::LinkBaseline(record, remote, now, hub);
    if (!baseline.error.empty()) { skip("record-unreadable"); continue; }  // (the round says so and writes nothing)
    if (baseline.changed) record = baseline.record;  // (when the record has the Space's entry already, only the ids are new)
    bound = true;
    (*last_said).erase(folder);
    trace(base::DictValue().Set("event", "stand-in").Set("folder", folder).Set("space", space));
  }
  return bound;
}

RescueRun RescueOrphansNow(const crescent::sync::HubCall& call, const std::string& record_text, const std::set<std::string>& profiles, crescent::sync::RescueState state) {
  RescueRun run;
  run.state = std::move(state);
  if (profiles.empty() || !crescent::sync::Published::Readable(record_text)) return run;
  const crescent::sync::Published record = crescent::sync::Published::Parse(record_text);
  const std::string tree = call("tree", "{}");
  const std::map<std::string, crescent::sync::HubNode> optimistic = crescent::sync::HubNodesOfAnswer(tree);
  const std::map<std::string, crescent::sync::HubNode> confirmed = crescent::sync::HubNodesOfAnswer(call("confirmedTree", "{}"));
  if (confirmed.empty()) return run;  // a tree that cannot be read asks for nothing
  std::string device;
  crescent::sync::OtherWritersOfStatus(call("status", "{}"), &device);
  std::string suffix;
  for (char c : device) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z')) suffix += c;
    if (suffix.size() == 6) break;
  }
  while (suffix.size() < 4) suffix += '0';
  const crescent::sync::RescueResult found = crescent::sync::RescueOrphans(confirmed, optimistic, record, profiles, base::Time::Now().InMillisecondsSinceUnixEpoch(), &run.state, crescent::sync::RemovalEvidenceOfAnswer(tree), suffix);
  run.waiting = found.waiting;
  for (const crescent::sync::Json& command : found.commands) {
    crescent::sync::Json args = crescent::sync::Json::MakeObject();
    args.Set("command", command);
    const std::string text = call("command", crescent::sync::CanonicalJson(args));
    const std::optional<base::DictValue> answer = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
    if (!answer || !answer->FindBool("ok").value_or(false)) {
      run.error = "COMMAND_REFUSED";
      break;
    }
    ++run.commands;
  }
  if (run.commands > 0) {
    // The moves are only commands until the Hub has taken them: a sync that does not go through is told, and the round is tried again.
    const std::optional<base::DictValue> synced = base::JSONReader::ReadDict(call("sync", "{}"), base::JSON_PARSE_RFC);
    if (!synced || !synced->FindBool("ok").value_or(false)) run.error = "SYNC_FAILED";
  }
  return run;
}

}  // namespace crescent::phone_sync
