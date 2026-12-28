// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mac_sync.h"
#include "crescent/space_menu.h"
#include "crescent/archive_elsewhere.h"
#include "crescent/look_sync_browser.h"
#include "crescent/site_icon_sync.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

#include "base/barrier_closure.h"
#include "base/command_line.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/power_monitor/power_monitor.h"
#include "base/process/process.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/path_service.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "chrome/common/chrome_paths.h"
#include "base/time/time.h"
#include "base/strings/stringprintf.h"
#include "base/uuid.h"
#include "build/build_config.h"
#if BUILDFLAG(IS_WIN)
#include <windows.h>
#else
#include <sys/stat.h>
#endif
#include "chrome/browser/browser_process.h"
#if BUILDFLAG(IS_WIN)
#include "chrome/browser/net/system_network_context_manager.h"
#endif
#include "chrome/browser/profiles/nuke_profile_directory_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "ui/base/base_window.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_avatar_icon_util.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/common/pref_names.h"
#include "crescent/settings_actions.h"
#include "chrome/browser/profiles/profile_window.h"
#include "chrome/browser/sessions/session_restore.h"
#include "crescent/profile_restoring.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/profiles/profile_attributes_init_params.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/profiles/profile_picker.h"
#include "chrome/common/chrome_constants.h"
#include "crescent/import_persistence.h"
#include "crescent/prefs_on_disk.h"
#include "crescent/profile_delete.h"
#include "crescent/removal_ledger.h"
#include "crescent/removal_prefs.h"
#include "chrome/browser/ui/browser_commands.h"
#include "crescent/replica_slots_prefs.h"
#include "crescent/synced_accounts.h"
#include "chrome/browser/ui/chrome_pages.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/startup/startup_tab.h"
#include "chrome/browser/ui/startup/startup_tab_provider.h"
#include "components/content_settings/core/common/content_settings_types.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "components/prefs/pref_service.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tabs/public/tab_interface.h"
#include "net/base/network_change_notifier.h"
#include "url/gurl.h"
#include "crescent/change_origin.h"
#include "crescent/cloud_account.h"
#include "crescent/computer_word.h"
#include "crescent/cloud_account_policy.h"
#include "crescent/cloud_endpoints.h"
#include "crescent/appearance.h"
#include "crescent/crescent_export_writer.h"
#include "crescent/desktop_sync_join.h"
#include "crescent/hosted_follow.h"
#include "crescent/hub_rediscovery.h"
#include "crescent/first_pull_gate.h"
#include "crescent/first_pull_policy.h"
#include "crescent/folder_registry.h"
#include "crescent/mass_removal_policy.h"
#include "crescent/onboarding.h"
#include "crescent/other_computers.h"
#include "crescent/phone_sync.h"
#include "crescent/phone_sync_apply.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/phone_sync_files.h"
#include "crescent/phone_sync_qa.h"
#include "crescent/profile_handoff.h"
#include "crescent/profile_id_file.h"
#include "crescent/profile_id_service.h"
#include "crescent/quick_window.h"
#include "crescent/sync_qa_folder.h"
#include "crescent/sync_qa_run.h"
#include "crescent/sync_replica_service.h"
#include "crescent/window_pins.h"
#include "crescent/workspace_prefs.h"
#include "crescent/workspace_registry.h"
#include <native/core/sync/apply.h>
#include <native/core/sync/hub_client.h>
#include <native/core/sync/publisher.h>

namespace crescent::mac_sync {

namespace {
std::string& PrefsCheckWhy();  // (defined with CommitProfilesVerified)
}  // namespace
namespace {

constexpr char kPublishedFile[] = "published.json";   // what the Hub was last told (native/core/sync/publisher.h: Published), in this pairing's client folder
constexpr char kIdsFile[] = "ids.json";               // the Hub's ids of what another device made (phone_sync_collect.h: NodeIds)
// (kPendingFile and kKeptFile, the lists of Profiles made for the Hub's library that are not linked yet and of the ones kept on this Mac only, are in mac_sync_policy.h: the Hub keeps the same files.)
constexpr char kNoticesFile[] = "notices.json";       // {"notices":[{"id","text"}]}: what the person is told and keeps until they dismiss it (mac_sync_policy.h: Notice)
constexpr char kFirstJoinFile[] = "first-join.json";  // exists once the Hub's other Profiles were made for this Mac (it happens once, at the first link)
constexpr int kMaxOwnIdLoadFailures = 3;  // ReleaseGone: tries to open a Profile the Hub deleted, to give it an id of its own, before it is let go of as it is
constexpr char kQaSwitch[] = "crescent-mac-sync-qa";
constexpr char kQaEditsSwitch[] = "crescent-mac-sync-qa-edits";

std::string Json(base::DictValue dict) {
  return base::WriteJson(dict).value_or("{}");
}
std::optional<base::DictValue> ParseDict(const std::string& text) {
  return base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
}
bool AnswerOk(const std::optional<base::DictValue>& answer) {
  return answer && answer->FindBool("ok").value_or(false);
}
std::string StringOf(const base::DictValue& dict, const char* key) {
  const std::string* value = dict.FindString(key);
  return value ? *value : std::string();
}
int64_t NowMs() {
  return (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds();
}

bool QaOn() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  return SyncQaRun(kQaSwitch);
#else
  return false;
#endif
}

// Asked each time, also when the edits arrive: the pairing may be another one by then (mac_sync_policy.h: MayEditForTest).
bool QaLibraryOpen() {
  std::string run_origin;
#if BUILDFLAG(IS_WIN) && !defined(OFFICIAL_BUILD)
  constexpr char kSyncOriginSwitch[] = "crescent-sync-origin-qa";
  if (SyncQaRun(kSyncOriginSwitch)) {
    const GURL test(base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(kSyncOriginSwitch));
    if (cloud::IsTestSyncEndpoint(test)) run_origin = test.spec();
  }
#endif
  return MayEditForTest(DesktopSyncJoin::Get()->QaTestHub(), DesktopSyncJoin::Get()->hosted_origin().possibly_invalid_spec(), run_origin);
}

// The window that was most recently in front among the normal windows of regular Profiles (not private, not Guest), for a new Profile to take; null when there is none.
base::WeakPtr<BrowserWindowInterface> MostRecentNormalWindow() {
  base::WeakPtr<BrowserWindowInterface> window;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* candidate) {
    if (candidate->GetType() != BrowserWindowInterface::TYPE_NORMAL || candidate->IsDeleteScheduled() || !candidate->GetProfile()->IsRegularProfile()) return true;
    window = candidate->GetWeakPtr();
    return false;
  });
  return window;
}

// What the Space `space` of the Profile whose sync id is `profile` is called now, "" when it is not there (mass_removal_policy.h: SpacesGone::NameNow).
std::string SpaceNameNow(const std::string& profile, const std::string& space) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return std::string();
  for (Profile* loaded : manager->GetLoadedProfiles()) {
    if (loaded->GetPrefs()->GetString(kProfileSyncIdPref) != profile) continue;
    const base::DictValue& registry = loaded->GetPrefs()->GetDict(kWorkspaceRegistryPref);
    if (!HasSpaceID(registry, space)) continue;
    for (const base::Value& value : *registry.FindList("spaces")) {
      if (StringOf(value.GetDict(), "id") == space) return StringOf(value.GetDict(), "name");
    }
  }
  return std::string();
}

// What a worker writes whole and never empty (phone_sync::ReadSyncFile reads "" for a file that is not there and nullopt for one that cannot be read).
bool WriteWhole(const base::FilePath& file, const std::string& text) {
  base::CreateDirectory(file.DirName());
  return base::ImportantFileWriter::WriteFileAtomically(file, text, "CrescentMacSync");
}

// The marker a reserved Profile folder carries (first_pull_policy.h: ReservationMarker, profile_id_file.h: kReservationFile): written when the folder is claimed, read when a retry decides whether the folder is ours.
// Makes `path` and fails when it already exists: the directory is created by mkdir (Windows: CreateDirectoryW) itself, which fails for one that is there, never by "check, then create", so that two claims of the same name (this
// browser's other task, another install's) cannot both win.
bool MakeNewDirectory(const base::FilePath& path) {
  if (!base::CreateDirectory(path.DirName())) return false;
#if BUILDFLAG(IS_WIN)
  return ::CreateDirectoryW(path.value().c_str(), nullptr) != 0;  // (the rights of a Profile folder are those it inherits, as for any Profile)
#else
  return ::mkdir(path.value().c_str(), 0700) == 0;
#endif
}
// The Hub Profile id the reservation marker in `path` names, nullopt when there is none or it is not ours (blocking).
std::optional<std::string> ReservationOwnerOf(const base::FilePath& path) {
  std::string text;
  if (!base::ReadFileToStringWithMaxSize(path.AppendASCII(kReservationFile), &text, 4096)) return std::nullopt;
  return first_pull::ReservationOwner(text);
}
// Claims `path` for `remote` (blocking). A new reservation takes only a folder that this very call creates (an exclusive mkdir: one that exists, whatever the Profile Attributes say, is foreign); a retry adopts a
// folder whose marker names the same Hub Profile and nothing else (first_pull_policy.h: ClaimOf). A folder claimed here that cannot get its marker is removed again: a directory with no marker is nobody's.
bool ClaimFolder(base::FilePath path, std::string remote, bool exclusive) {
  const bool exists = base::PathExists(path);
  std::optional<std::string> marker;
  if (exists) {
    std::string text;
    if (base::ReadFileToStringWithMaxSize(path.AppendASCII(kReservationFile), &text, 4096)) marker = text;
  }
  switch (first_pull::ClaimOf(exists, marker, remote, exclusive)) {
    case first_pull::Claim::kOwned: return true;
    case first_pull::Claim::kForeign: return false;
    case first_pull::Claim::kTake: break;
  }
  if (!MakeNewDirectory(path)) return false;  // lost the race: somebody else's directory now
  if (!WriteWhole(path.AppendASCII(kReservationFile), first_pull::ReservationMarker(remote))) {
    base::DeletePathRecursively(path);  // (the directory this call just made, with nothing in it)
    return false;
  }
  return true;
}
// What the folders' own files say, read off the UI thread: first, folder -> the Hub Profile id its reservation marker names (each folder with a valid marker of this build); second, folder -> the id its
// Preferences file holds as crescent.profile_id (each folder that has one). A Profile that is not loaded has only the file: a rejoin's old Profile is the Hub Profile's own BY THAT ID (first_pull::OwnedById).
std::pair<std::map<std::string, std::string>, std::map<std::string, std::string>> ReadReservationOwners(base::FilePath user_data_dir, std::set<std::string> folders) {
  std::map<std::string, std::string> owners, ids;
  for (const std::string& folder : folders) {
    const base::FilePath path = user_data_dir.Append(base::FilePath::FromUTF8Unsafe(folder));
    if (const auto owner = ReservationOwnerOf(path)) owners[folder] = *owner;
    std::string text;
    if (!base::ReadFileToString(path.AppendASCII("Preferences"), &text)) continue;
    const std::optional<base::DictValue> prefs = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
    if (const std::string* id = prefs ? prefs->FindStringByDottedPath(kProfileSyncIdPref) : nullptr; id && !id->empty()) ids[folder] = *id;
  }
  return {std::move(owners), std::move(ids)};
}

// Chromium's first-run flag (patch 0004): set while Welcome is to be shown, cleared when first run finishes. With it clear, no first-run flow will open.
constexpr char kFirstRunPendingPref[] = "crescent.first_run_pending";
// A first-run flow (the picker's Welcome window) is open: the only thing that can finish the pull screen and reveal its windows.
bool FirstRunFlowLive() { return ProfilePicker::IsFirstRunOpen(); }

// A Profile's facts for the link decision (mac_sync_policy.h). What it has of its own is what sync would publish of it (the collector's reading: Welcome's own folder and its guide pins are not the
// person's library, a draft Space is not a Space, a Profile with no Space yet has a made-up Home that is not one): a Profile that cannot be read now (no window, restoring, a registry that does not
// read) has `pins_known` and `folders_known` false.
ProfileFacts FactsOf(Profile* profile) {
  ProfileFacts facts;
  auto* manager = g_browser_process->profile_manager();
  auto* entry = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath()) : nullptr;
  facts.may_be_published = entry && phone_sync::ProfileMayBePublished(profile->IsRegularProfile(), crescent::ProfileIsRestoring(profile),
                                                                       IsProfileDirectoryMarkedForDeletion(profile->GetPath()), entry->IsEphemeral());
  if (!facts.may_be_published) return facts;
  PrefService* prefs = profile->GetPrefs();
  const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
  facts.registry_valid = registry.empty() || IsValidWorkspaceRegistry(registry);
  facts.has_import_library = !prefs->GetDict(kImportedLibraryPref).empty();
  // A Space the person renamed or gave an icon or a look is theirs: joining asks before the Hub's Space can take its place (and backs the Profile up).
  if (const base::ListValue* spaces = facts.registry_valid ? registry.FindList("spaces") : nullptr) {
    for (const base::Value& space : *spaces) {
      const base::DictValue& record = space.GetDict();
      if (!IsDraftSpaceRecord(record) && !IsUntouchedSpaceRecord(record)) facts.space_customized = true;
    }
  }
  const std::set<std::string> only = {profile->GetPath().BaseName().AsUTF8Unsafe()};
  const sync::PublishSnapshot snapshot = phone_sync::CollectPublishSnapshot(nullptr, nullptr, &only, nullptr);
  std::string id;
  for (const sync::PublishNode& node : snapshot.nodes) {
    if (node.type == "profile") id = node.id;
  }
  if (id.empty() || !snapshot.covered.contains(id)) return facts;
  facts.pins_known = true;
  facts.folders_known = true;
  for (const sync::PublishNode& node : snapshot.nodes) {
    // (A made-up Home or a stand-in is not a Space of the Profile; a real Space bound to the Hub's "home-<profile>" is.)
    if (phone_sync::IsRealSpace(snapshot, node)) ++facts.spaces;
    else if (node.type == "folder") ++facts.folders;
    else if (node.type == "pin") ++(node.parent.rfind("fav:", 0) == 0 ? facts.favorites : facts.pins);
  }
  return facts;
}

// A Profile with no Space yet (an empty registry: the sidebar gives it its first one only when something needs it) gets its first Space now, as the sidebar does, because the planners cannot make a
// Space in a Profile that has none (apply.h: a Profile with no Space of its own yet); that Space then becomes the Hub Profile's first.
bool GiveFirstSpace(Profile* profile, bool stand_in) { return !GiveProfileItsFirstSpace(profile, "link", stand_in).empty(); }

// The starter Profile's one Space is only a place to open pages in (kSpaceStandInKey): not sent until it is the person's.
void MarkStarterSpaceStandIn(Profile* profile) {
  PrefService* prefs = profile->GetPrefs();
  if (!prefs->IsUserModifiablePreference(kWorkspaceRegistryPref)) return;
  base::DictValue registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  if (registry.empty() || !IsValidWorkspaceRegistry(registry) || registry.FindList("spaces")->size() != 1) return;
  registry.FindList("spaces")->front().GetDict().Set(kSpaceStandInKey, true);
  prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
}

// A Profile whose last Space was deleted (here, or on another computer): it has none on purpose, and a window made for it would give it a new one (space_menu.cc: GiveProfileItsFirstSpace).
bool IsEmptied(Profile* profile) {
  PrefService* prefs = profile->GetPrefs();
  return prefs->GetBoolean(kProfileSpacesRemovedPref) && prefs->GetDict(kWorkspaceRegistryPref).empty();
}

std::string FolderOf(Profile* profile) {
  return profile->GetPath().BaseName().AsUTF8Unsafe();
}

// The Profile in `folder` syncs the library of the account whose pairing is open: written down for the next account that signs in here (kSyncedAccountsPref).
void NoteSynced(const std::string& folder) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  const std::string& account = DesktopSyncJoin::Get()->account_owner();
  if (!local || account.empty() || folder.empty()) return;
  MacSync::Get()->WriteSyncedAccounts({{folder, account}}, /*linked=*/true);
}

bool SyncedFor(const std::string& folder) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  return local && local->GetDict(kSyncedAccountsPref).FindString(folder);
}

void ForgetSynced(const std::string& folder) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local) return;
  base::DictValue all = local->GetDict(kSyncedAccountsPref).Clone();
  if (all.Remove(folder)) local->SetDict(kSyncedAccountsPref, std::move(all));
}

bool HoldsAnotherAccounts(const std::string& folder) {
  return HoldsAnotherAccountsLibrary(MacSync::Get()->SyncedAccountOf(folder), DesktopSyncJoin::Get()->account_owner());
}

// Whether a regular Profile of this browser other than the one in `folder` already holds `id` as its Hub id (as its pref says: nothing is made). Two Profiles here never hold one id.
bool OtherProfileHoldsId(const std::string& id, const std::string& folder) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return true;  // (cannot tell: nothing is set)
  for (Profile* loaded : manager->GetLoadedProfiles()) {
    if (!loaded || loaded->IsOffTheRecord() || FolderOf(loaded) == folder) continue;
    if (phone_sync::ProfileSyncIdOf(loaded->GetPrefs()) == id) return true;
  }
  return false;
}

// Gives a Profile that was made for the Hub Profile `remote` (and is not linked yet) that Hub Profile's id, now, when it has no id of its own and no other Profile here holds it. A Profile made for a Hub
// Profile that carries another id (a random one an earlier build made up) is left as it is. When another Profile here holds `remote` the Profile is not given it: it stays without an id, is not readable
// (ProfileReadable), and waits in the list of waiting Profiles (DoLinkStep) until that is settled (a later piece of work); that is logged, once for each folder, so that it does not wait unexplained.
void GiveHubIdToPending(Profile* profile, const std::string& remote) {
  PrefService* prefs = profile->GetPrefs();
  const std::string current = phone_sync::ProfileSyncIdOf(prefs);
  const bool taken = current.empty() && IsStorableProfileId(remote) && OtherProfileHoldsId(remote, FolderOf(profile));
  if (const std::optional<std::string> id = IdForPendingProfile(current, remote, taken)) {
    prefs->SetString(kProfileSyncIdPref, *id);
    return;
  }
  static base::NoDestructor<std::set<std::string>> told;
  if (taken && told->insert(FolderOf(profile)).second) {
    LOG(WARNING) << "mac sync: another Profile here already holds the Hub Profile's id, so the Profile in folder \"" << FolderOf(profile) << "\" made for it waits without one";
  }
}

BrowserWindowInterface* WindowOfProfile(Profile* profile) {
  BrowserWindowInterface* found = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (window->GetProfile() == profile && window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !window->IsDeleteScheduled()) {
      found = window;
      return false;
    }
    return true;
  });
  return found;
}

// "Crescent Data before joining your Hub 2026-12-06 153012.json" (hours, minutes and seconds), in the Profile's own folder: a second link of the same Profile writes a new file.
base::FilePath ExportFileFor(Profile* profile) {
  base::Time::Exploded now;
  base::Time::Now().LocalExplode(&now);
  return profile->GetPath().AppendASCII(base::StringPrintf("Crescent Data before joining your Hub %04d-%02d-%02d %02d%02d%02d.json", now.year, now.month, now.day_of_month, now.hour, now.minute, now.second));
}

}  // namespace

// ---------------------------------------------------------------- what the worker reads and sends --

struct MacSync::ReadResult {
  bool ran = false;     // the task ran (the pairing was open)
  bool pulled = false;  // a pull was asked for and it completed (the Hub answered and its journal is applied up to its head)
  std::string pull_error;
  bool pull_answered = false;  // the Hub answered (a pull that ends short because its budget ran out is still an answer)
  std::string tree;     // the answer of "tree": the replica's view (confirmed state with this Mac's own waiting commands)
  // The other devices' open tabs in that tree, and the active members they may be shown for (the verified chain's, from the replica's own status): read on the replica's sequence, in the same
  // task as the tree, so that they are one moment's view. nullopt: the membership could not be read (nothing is then shown). `vault` is the vault they belong to.
  std::vector<sync::OtherSpaceTabs> other_tabs;
  std::optional<std::set<std::string>> other_members;
  std::string vault;
  base::FilePath dir;  // this pairing's client folder: the sync data, removals.json among it
  std::optional<std::string> record, ids;  // published.json, ids.json: "" when not there yet, nullopt when they cannot be read
  std::string device;                      // this computer's own device id on the Hub (the replica's "status")
  bool hub_mac = false;
  std::string hub_profile, hub_name;
  std::vector<std::pair<std::string, std::string>> links, pending;  // (folder, remote Profile id)
  std::vector<std::string> kept;
  std::vector<Notice> notices;
  std::vector<RelinkEntry> relink;  // the links an earlier pairing of this account held (a rejoin keeps them, desktop_sync_join.cc: SetAsideRevoked), with how often each was looked at
  bool first_join_done = false;
  int unsent = 0;
  int64_t cursor = -1;  // the replica's journal cursor (status.core.cursor): how far this Mac has the Hub's journal; -1 when it cannot be read
  bool revoked = false;
};

struct MacSync::SendResult {
  size_t markers_open = 0;  // the markers of what was sent that have not ended (not carried out, not kept): the gate sends again, later
  bool ran = false;
  bool left_out = false;  // a Profile whose files could not be written was not sent: another round, after the wait of a failed one
  std::string error;
  size_t ops = 0;
  size_t tabs = 0;       // the open tabs the snapshot of this send held (a count, for the trace)
  bool sharing = false;  // the send spoke for this computer's open tabs
  bool apply_owed = false;
  std::set<std::string> spoken_for;  // the Profiles this send spoke for
  std::set<std::string> waiting;     // Profiles with no window where something here waits to be brought up to date first (PublishResult::waiting)
  std::map<std::string, std::string> made_with;  // the marks of the record as it is written now (NoteRecordWritten)
  std::vector<std::string> purged_profiles, purged_ids;
  std::map<std::string, std::string> marker_refused;  // marker id -> why the plan left it (PublishResult::refused): it stays and is tried again; BAD_MARKER is a fault of ours
  std::set<std::string> carried_out;     // the markers this send's deletions came to (the Hub has the thing in the Trash or purged), and the ones the Hub kept: both end (crescent/removal_prefs.h)
  std::vector<std::pair<std::string, std::string>> refused;  // (Hub Profile id, name) of the Profiles whose own send was refused: they rest, the others went
};

struct MacSync::Round {
  using Kind = RoundReason;
  uint64_t id = 0;
  uint64_t moves_begun = 0;  // PhoneSync::SpaceMovesBegun when it began
  uint64_t pairing = 0;   // the pairing this round was asked under (MacSync::pairing_generation_): a reply of any other is not taken
  Kind kind = Kind::kPull;
  bool pull = true;       // this round asks the Hub for what is new first
  bool reached = false;   // that pull reached the Hub in this round
  bool gate_pending = false;  // this round holds the publish gate (it was started by a look that said send)
  std::map<std::string, uint64_t> library_keys;  // the libraries this round sends (LibraryKeys)
  std::map<std::string, sync::HubNode> hub;
  sync::RemovalEvidence evidence;  // what the confirmed state shows of removals (from the same tree)
  // The one way the round takes a tree it has read: the nodes and the evidence come from the same answer, so that a removal is never judged against the evidence of another tree.
  void TakeTree(const std::string& tree) {
    mass_removal::TakeTree(&hub, &evidence, tree);
  }
  std::string record;
  phone_sync::NodeIds ids;
  uint64_t ids_revision = 0;
  // (ids.json could not be read, or is not there, while the record has things: ids.lost(). Nothing is sent until RecoverLostIds has matched them, docs/plans/removals-without-questions.md, 7.8.)
  std::string hub_profile, hub_name;
  std::string device;  // this computer's own device id on the Hub
  std::vector<std::pair<std::string, std::string>> pending;
  std::vector<std::string> kept;
  size_t actions_left = 0;
  bool send_owed = false;
  int applies = 0;
  mass_removal::SpacesGone spaces_gone;  // the Spaces this round removed; told when the round is destroyed, however it ends
  std::vector<std::pair<std::string, std::string>> relink_pairs;  // (folder, Hub Profile id) of the pairs a rejoin keeps in relink-profiles.json: still listed when DoLinkStep runs, so not due (the Hub Profile is not live, or its folder is gone)
  std::string pending_link_folder;  // a link made from the pending list: it comes off the list once it is made
  // The link under way: what to put back if it does not complete (the Profile's own sync id, which the link replaces with the Hub Profile's before anything is committed).
  std::string link_folder, link_old_id, link_remote;
  bool link_noted = false;  // this link is the first thing written down of whose library the folder holds
  bool link_task_asked = false;  // the replica's link task was posted (it may be running, or have run)
  bool link_settled = false;     // the link's task answered (FinishLink): the id stays or went back, and nothing of this round is left to undo
  bool first_join_done = false;
  bool export_done = false;  // the Profile's own library was saved to a file before it is merged into the Hub's (B5)
  int64_t cursor = -1;       // how far this round's read had the Hub's journal (the first pull's snapshot is measured against it)
  // What this round's apply could read and what it left of its plan, for the first pull (first_pull_policy.h: NoteApplied): per Hub Profile, items brought in and items on the Hub.
  std::set<std::string> apply_covered;
  std::map<std::string, int> apply_have, apply_total;
  size_t planned = 0, made = 0;          // this round's plan, and how many of its actions were made
  first_pull::Outstanding outstanding;   // what the round left of its plan that can still be applied (unrun by the limit, or failed): first_pull::OutstandingAfter
};

namespace {

// The active members the replica's status gives (nullopt when it cannot be read), and the vault they belong to.
void ReadMembers(const std::string& status_text, MacSync::ReadResult* read) {
  std::string self;
  read->other_members = sync::OtherWritersOfStatus(status_text, &self);
  if (const auto status = ParseDict(status_text); AnswerOk(status)) read->vault = StringOf(*status, "vault");
}

MacSync::ReadResult ReadTask(bool pull, SyncReplicaService* service, base::FilePath dir) {
  MacSync::ReadResult read;
  read.ran = true;
  read.dir = dir;
  if (pull) {
    const auto answer = ParseDict(service->Pull(6));
    read.pull_answered = AnswerOk(answer);  // (the Hub answered, whether or not this pull reached its head)
    read.pulled = read.pull_answered && answer->FindBool("complete").value_or(false);
    if (answer) read.pull_error = StringOf(*answer, "error");
    read.revoked = read.pull_error == "DEVICE_REVOKED";
    if (!read.pulled) {
      // A pull that ends short (a journal entry that cannot be read, a Hub that stops answering) may still have applied a revocation before the entry it stopped at, and the replica's status says
      // who the active members of its verified chain are whether or not the pull was complete: read it, so that the sidebar stops showing a revoked computer's tabs (OnRead applies it).
      if (other_computers::MembersReadAfterPull(read.revoked)) ReadMembers(service->CallText("status", "{}"), &read);
      return read;
    }
  }
  read.tree = service->CallText("tree", "{}");
  const std::string status_text = service->CallText("status", "{}");
  {
    std::string self;
    read.other_members = sync::OtherWritersOfStatus(status_text, &self);
    read.other_tabs = sync::OtherTabsOfAnswer(read.tree, self);
  }
  read.record = phone_sync::ReadSyncFile(dir.AppendASCII(kPublishedFile));
  read.ids = phone_sync::ReadIdsFile(dir.AppendASCII(kIdsFile));
  if (const auto mac = ParseDict(service->HubMac()); AnswerOk(mac) && mac->FindBool("present").value_or(false)) {
    read.hub_mac = true;
    read.hub_profile = StringOf(*mac, "profile");
    read.hub_name = StringOf(*mac, "name");
  }
  if (const auto links = ParseDict(service->Links()); AnswerOk(links)) {
    if (const base::ListValue* list = links->FindList("links")) {
      for (const base::Value& value : *list) {
        const base::DictValue* one = value.GetIfDict();
        if (!one) continue;
        read.links.push_back({StringOf(*one, "local"), StringOf(*one, "remote")});
        // A Profile that was put in the library here as a new one (CloudAccount::AddHostedProfile): its own entry goes in the record, so that it is sent for with no window too. Here, where no other write of
        // the record is under way; the link keeps the mark until it is written.
        const std::string mark = StringOf(*one, "mark");
        if (mark.empty() || !read.record) continue;
        const sync::LinkResult noted = sync::NoteNewProfile(*read.record, read.links.back().second, mark, sync::HubNodesOfAnswer(read.tree));
        if (!noted.error.empty() || (noted.changed && !WriteWhole(dir.AppendASCII(kPublishedFile), noted.record))) continue;
        read.record = noted.record;
        if (sync::Published::Parse(noted.record).entries.contains(read.links.back().second)) service->LinkNoted(read.links.back().second);
      }
    }
  }
  if (const auto text = phone_sync::ReadSyncFile(dir.AppendASCII(kPendingFile)); text && !text->empty()) {
    if (const auto parsed = ParseDict(*text)) {
      if (const base::ListValue* list = parsed->FindList("links")) {
        for (const base::Value& value : *list) {
          if (const base::DictValue* one = value.GetIfDict()) read.pending.push_back({StringOf(*one, "folder"), StringOf(*one, "remote")});
        }
      }
    }
  }
  if (const auto text = phone_sync::ReadSyncFile(dir.AppendASCII(kKeptFile)); text && !text->empty()) {
    if (const auto parsed = ParseDict(*text)) {
      if (const base::ListValue* list = parsed->FindList("folders")) {
        for (const base::Value& value : *list) {
          if (value.is_string()) read.kept.push_back(value.GetString());
        }
      }
    }
  }
  if (const auto text = phone_sync::ReadSyncFile(dir.AppendASCII(kNoticesFile)); text && !text->empty()) {
    if (const auto parsed = ParseDict(*text)) {
      if (const base::ListValue* list = parsed->FindList("notices")) {
        for (const base::Value& value : *list) {
          if (const base::DictValue* one = value.GetIfDict()) read.notices.push_back({StringOf(*one, "id"), StringOf(*one, "text")});
        }
      }
    }
  }
  if (const auto text = phone_sync::ReadSyncFile(dir.AppendASCII(kRelinkFile)); text && !text->empty()) {
    if (const auto parsed = ParseDict(*text)) {
      if (const base::ListValue* list = parsed->FindList("links")) {
        for (const base::Value& value : *list) {
          if (const base::DictValue* one = value.GetIfDict()) {
            RelinkEntry entry;
            entry.pair = {StringOf(*one, "folder"), StringOf(*one, "remote")};
            entry.reads = one->FindInt("reads").value_or(0);
            entry.first_seen_ms = static_cast<int64_t>(one->FindDouble("first_seen").value_or(0));
            entry.last_read_ms = static_cast<int64_t>(one->FindDouble("last_read").value_or(0));
            read.relink.push_back(std::move(entry));
          }
        }
      }
    }
  }
  if (const auto text = phone_sync::ReadSyncFile(dir.AppendASCII(kFirstJoinFile)); text && !text->empty()) read.first_join_done = true;
  if (const auto status = ParseDict(status_text); AnswerOk(status)) {
    if (const base::DictValue* core = status->FindDict("core")) {
      read.unsent = core->FindInt("pending").value_or(0);
      read.cursor = core->FindInt("cursor").value_or(-1);
    }
    read.device = StringOf(*status, "device");
    read.vault = StringOf(*status, "vault");
  }
  return read;
}

// The ids file, then nothing else: the first of the three writes of an apply round (mac_sync_policy.h: kWriteOrder).
bool WriteIdsTask(std::string text, SyncReplicaService*, base::FilePath dir) {
  return phone_sync::WriteIdsFile(dir.AppendASCII(kIdsFile), text);
}
bool WriteRecordTask(std::string text, SyncReplicaService*, base::FilePath dir) {
  return WriteWhole(dir.AppendASCII(kPublishedFile), text);
}

// What a link writes on the worker: the record (the baseline), the pending list without this Profile, and the replica's own link, in this order.
bool LinkTask(std::string record, std::string folder, std::string remote, std::string pending_folder, SyncReplicaService* service, base::FilePath dir) {
  if (!record.empty() && !WriteWhole(dir.AppendASCII(kPublishedFile), record)) return false;
  const auto answer = ParseDict(service->LinkProfile(folder, remote));
  if (!AnswerOk(answer)) return false;
  if (!pending_folder.empty()) {
    // A pending list that cannot be read is left as it is (rewriting it would drop the other Profiles waiting in it); the link is made either way.
    const auto text = phone_sync::ReadSyncFile(dir.AppendASCII(kPendingFile));
    const auto parsed = text && !text->empty() ? ParseDict(*text) : std::nullopt;
    if (text && (text->empty() || parsed)) {
      base::ListValue kept;
      if (const base::ListValue* list = parsed ? parsed->FindList("links") : nullptr) {
        for (const base::Value& value : *list) {
          const base::DictValue* one = value.GetIfDict();
          if (one && StringOf(*one, "folder") != pending_folder) kept.Append(one->Clone());
        }
      }
      WriteWhole(dir.AppendASCII(kPendingFile), Json(base::DictValue().Set("links", std::move(kept))));
    }
  }
  return true;
}

// Takes ONE entry off the replica's pending list and reads the file back: true only when the list was read, was written without it, and the file now does not hold it (a list that cannot be read is left alone).
bool DropPendingTask(std::string folder, std::string remote, SyncReplicaService*, base::FilePath dir) {
  const base::FilePath file = dir.AppendASCII(kPendingFile);
  const auto text = phone_sync::ReadSyncFile(file);
  if (!text) return false;
  if (text->empty()) return true;  // (no list: nothing to drop)
  const auto parsed = ParseDict(*text);
  if (!parsed) return false;
  base::ListValue kept;
  bool held = false;
  if (const base::ListValue* list = parsed->FindList("links")) {
    for (const base::Value& value : *list) {
      const base::DictValue* one = value.GetIfDict();
      if (one && StringOf(*one, "folder") == folder && StringOf(*one, "remote") == remote) {
        held = true;
        continue;
      }
      kept.Append(value.Clone());
    }
  }
  if (!held) return true;
  if (!WriteWhole(file, Json(base::DictValue().Set("links", std::move(kept))))) return false;
  const auto after = phone_sync::ReadSyncFile(file);
  const auto reread = after && !after->empty() ? ParseDict(*after) : std::nullopt;
  if (!reread) return false;
  if (const base::ListValue* list = reread->FindList("links")) {
    for (const base::Value& value : *list) {
      const base::DictValue* one = value.GetIfDict();
      if (one && StringOf(*one, "folder") == folder && StringOf(*one, "remote") == remote) return false;
    }
  }
  return true;
}

// Notes a Profile for a later link (the Keep choice made one for the Hub's library) or one the person keeps apart.
bool NoteTask(bool pending, std::string folder, std::string remote, SyncReplicaService*, base::FilePath dir) {
  const char* file = pending ? kPendingFile : kKeptFile;
  const char* key = pending ? "links" : "folders";
  base::ListValue list;
  // A list that cannot be read is not rewritten with only this entry: the others in it would be lost.
  const auto text = phone_sync::ReadSyncFile(dir.AppendASCII(file));
  if (!text) return false;
  if (!text->empty()) {
    const auto parsed = ParseDict(*text);
    if (!parsed) return false;
    if (const base::ListValue* old = parsed->FindList(key)) list = old->Clone();
  }
  // Idempotent: a retry after a crash (the first pull's reconciliation) never lists the same Profile twice.
  for (const base::Value& value : list) {
    if (pending) {
      const base::DictValue* one = value.GetIfDict();
      if (one && StringOf(*one, "folder") == folder && StringOf(*one, "remote") == remote) return true;
    } else if (value.is_string() && value.GetString() == folder) {
      return true;
    }
  }
  if (pending) list.Append(base::DictValue().Set("folder", folder).Set("remote", remote));
  else list.Append(folder);
  return WriteWhole(dir.AppendASCII(file), Json(base::DictValue().Set(key, std::move(list))));
}

// A rejoin keeps the old Profile links in the new pairing's folder (kRelinkFile). Those that can be made again (`due`: decided on the UI thread, from the Profiles that exist and the Hub's tree) are put on the
// pending list, which links them with the Hub's version winning and nothing removed (DoLinkStep). A pair whose Hub Profile is not live yet is not thrown away: it stays in the file, with how often it
// was looked at (`keep`, mac_sync_policy.h: JudgeRelinks), and goes after about ten looks or a week. The pending list is written first and the file after, so that a crash repeats this and never loses the pairs.
bool RelinkTask(std::vector<LinkPair> due, std::vector<RelinkEntry> keep, SyncReplicaService*, base::FilePath dir) {
  base::ListValue list;
  const auto text = phone_sync::ReadSyncFile(dir.AppendASCII(kPendingFile));
  if (!text) return false;  // not readable: not rewritten with only these entries
  if (!text->empty()) {
    const auto parsed = ParseDict(*text);
    if (!parsed) return false;
    if (const base::ListValue* old = parsed->FindList("links")) list = old->Clone();
  }
  for (const LinkPair& pair : due) list.Append(base::DictValue().Set("folder", pair.folder).Set("remote", pair.remote));
  if (!due.empty() && !WriteWhole(dir.AppendASCII(kPendingFile), Json(base::DictValue().Set("links", std::move(list))))) return false;
  if (keep.empty()) {
    base::DeleteFile(dir.AppendASCII(kRelinkFile));
    return true;
  }
  base::ListValue kept;
  for (const RelinkEntry& entry : keep) {
    kept.Append(base::DictValue().Set("folder", entry.pair.folder).Set("remote", entry.pair.remote).Set("reads", entry.reads)
                    .Set("first_seen", static_cast<double>(entry.first_seen_ms)).Set("last_read", static_cast<double>(entry.last_read_ms)));
  }
  return WriteWhole(dir.AppendASCII(kRelinkFile), Json(base::DictValue().Set("links", std::move(kept))));
}

// Writes the notices (what the person keeps until they dismiss it).
bool NoticesTask(std::vector<Notice> notices, SyncReplicaService*, base::FilePath dir) {
  base::ListValue list;
  for (const Notice& notice : notices) list.Append(base::DictValue().Set("id", notice.id).Set("text", notice.text));
  return WriteWhole(dir.AppendASCII(kNoticesFile), Json(base::DictValue().Set("notices", std::move(list))));
}
bool FirstJoinTask(SyncReplicaService*, base::FilePath dir) {
  return WriteWhole(dir.AppendASCII(kFirstJoinFile), "{\"done\":true}");
}

// A long poll of the Hub's journal (replica_service.h: Watch): the answer's text.
std::string WatchTask(SyncReplicaService* service, base::FilePath) {
  return service->Watch(3);
}

// One look at Crescent Cloud's sweep of unused saved pages, and this Mac's report when one is due (sweep_report.h): the answer's text.
std::string SweepTask(SyncReplicaService* service, base::FilePath) {
  return service->Hosted("sweep", "{}");
}

// Lets go of a linked Profile (the person deleted it here, or the Hub no longer has it): what waits in the outbox goes first (a Profile cannot be let go of with commands waiting, and they are
// the person's own edits), then the record forgets it, then the link goes, in this order, so that a crash repeats the release and never half-makes it. Nothing is sent for the Profile
// itself: its Trash is never made (a joined Mac may not).
struct ReleaseOutcome {
  bool ran = false, ok = false;
};
ReleaseOutcome ReleaseTask(std::string folder, std::string remote, bool keep_apart, SyncReplicaService* service, base::FilePath dir) {
  ReleaseOutcome out;
  out.ran = true;
  if (const auto status = ParseDict(service->CallText("status", "{}")); AnswerOk(status)) {
    const base::DictValue* core = status->FindDict("core");
    if (core && core->FindInt("pending").value_or(0) > 0) {
      service->CallText("sync", "{}");
      const auto again = ParseDict(service->CallText("status", "{}"));
      const base::DictValue* after = again ? again->FindDict("core") : nullptr;
      if (!after || after->FindInt("pending").value_or(1) > 0) return out;  // the Hub cannot be reached with them: not now
    }
  } else {
    return out;
  }
  const auto file = dir.AppendASCII(kPublishedFile);
  const std::optional<std::string> record = phone_sync::ReadSyncFile(file);
  if (!record) return out;
  // This computer's open tabs of the Profile are closed on the Hub, and the Hub is read to confirm it, before the record forgets the Profile and the link goes: a Profile no longer linked would
  // leave them on the other devices' lists for good, and rows held for it would keep a purge of it waiting.
  const sync::HubCall call = [service](const std::string& action, const std::string& args) { return service->CallText(action, args); };
  const sync::TabsResult closed = sync::CloseProfileTabs(*record, remote, call, NowMs());
  if (!closed.error.empty()) return out;
  const std::string after_close = closed.changed ? closed.record : *record;
  if (closed.changed && !WriteWhole(file, closed.record)) return out;
  const sync::ReleaseResult released = sync::ReleaseProfile(after_close, remote);
  if (!released.error.empty()) return out;
  if (released.changed && !WriteWhole(file, released.record)) return out;
  if (keep_apart) {
    // A Profile the Hub deleted stays on this Mac for good: it is never asked to merge into whatever the Hub Mac names next (kept-apart.json, the file "Keep them on this Mac only" writes).
    base::ListValue folders;
    bool listed = false;
    const auto text = phone_sync::ReadSyncFile(dir.AppendASCII(kKeptFile));
    if (!text) return out;  // not readable: not rewritten with only this folder (the release is made again by a later round)
    if (!text->empty()) {
      const auto parsed = ParseDict(*text);
      if (!parsed) return out;
      if (const base::ListValue* old = parsed->FindList("folders")) {
        for (const base::Value& value : *old) {
          if (value.is_string() && value.GetString() == folder) listed = true;
          folders.Append(value.Clone());
        }
      }
    }
    if (!listed) {
      folders.Append(folder);
      if (!WriteWhole(dir.AppendASCII(kKeptFile), Json(base::DictValue().Set("folders", std::move(folders))))) return out;
    }
  }
  const auto unlinked = ParseDict(service->UnlinkProfile(folder));
  out.ok = unlinked && (AnswerOk(unlinked) || StringOf(*unlinked, "error") == "NOT_LINKED");
  return out;
}

MacSync::SendResult SendTask(sync::PublishSnapshot snapshot, bool merge, SyncReplicaService* service, base::FilePath dir) {
  MacSync::SendResult out;
  out.ran = true;
  out.sharing = snapshot.open_tabs;
  out.tabs = static_cast<size_t>(std::count_if(snapshot.nodes.begin(), snapshot.nodes.end(), [](const sync::PublishNode& n) { return n.type == "tab"; }));
  const auto file = dir.AppendASCII(kPublishedFile);
  const std::optional<std::string> record = phone_sync::ReadSyncFile(file);
  if (!record) {
    out.error = "RECORD_UNREADABLE";  // sent without it, the browser's state would undo what the Hub has changed
    return out;
  }
  // (What the person deleted here goes at once, of any size: it has a marker. What is merely missing is brought back, and asks nothing.)
  const std::string record_text = *record;
  const sync::HubCall call = [service](const std::string& action, const std::string& args) { return service->CallText(action, args); };
  const sync::PublishActor merge_actor{"sync", "mac-link"};
  // One Profile whose command is refused must not stop the others: each is then sent alone, and the refused one is named.
  std::vector<std::string> refused;
  const std::set<std::string> spoken_for = snapshot.covered;
  const sync::PublishResult result = sync::PublishNowIsolated(snapshot, record_text, std::string(), call, merge ? &merge_actor : nullptr, &refused, base::Time::Now().InMillisecondsSinceUnixEpoch());
  for (const std::string& profile : refused) out.refused.push_back({profile, mass_removal::NameIn(snapshot, profile)});
  if (result.changed && !WriteWhole(file, result.record)) {
    out.error = "RECORD_NOT_SAVED";  // the Hub has it; the next round finds it already there and sets what stands
  } else {
    out.error = result.error;
    out.made_with = phone_sync::RecordMarks(result.record);
  }
  out.ops = result.ops;
  out.apply_owed = result.apply_owed;
  for (const std::string& profile : spoken_for) {
    if (std::find(refused.begin(), refused.end(), profile) == refused.end()) out.spoken_for.insert(profile);
  }
  out.waiting = result.waiting;
  out.purged_profiles = result.purged_profiles;
  out.purged_ids = result.purged_ids;
  out.carried_out = result.carried_out;
  out.carried_out.insert(result.kept.begin(), result.kept.end());
  out.marker_refused = result.refused;
  for (const auto& [thing, removal] : snapshot.removals) out.markers_open += out.carried_out.contains(removal.marker) || result.held_back.contains(removal.marker) ? 0 : 1;
  return out;
}

}  // namespace

// ---------------------------------------------------------------- the object --

// static
MacSync* MacSync::Get() {
  static base::NoDestructor<MacSync> instance;
  return instance.get();
}

MacSync::MacSync()
    : other_feed_(std::make_unique<OtherComputersFeed>(OtherComputersSource::kJoined, base::BindRepeating(
                                                                                      [](MacSync* self) {
                                                                                        OtherComputersMapping mapping;
                                                                                        mapping.ids = self->ids_cache_;
                                                                                        mapping.links.emplace();
                                                                                        for (const auto& [folder, remote] : self->links_) (*mapping.links)[remote].insert(folder);  // only what is linked here, in the folder it is linked in
                                                                                        return mapping;
                                                                                      },
                                                                                      base::Unretained(this)))) {}
MacSync::~MacSync() = default;

// The kept rows, through the ids as they are now and the Profiles linked now.
void MacSync::ProjectOtherComputers() {
  other_feed_->Project();
}

// The membership of a read that completed its attempt, whatever else it holds (a pull that stopped short, a follow-up read that does not read the tabs again). A read of a pairing that has closed
// since is not taken; a membership that could not be read (nullopt) hides the rows; a read of another vault says nothing of the one the rows came from, and replaces them with none.
void MacSync::TakeOtherMembers(uint64_t asked_under, ReadResult& read) {
  if (!read.ran || other_computers::FeedUpdateOf(other_computers::ReadIsCurrent(asked_under, pairing_generation_), /*tree_read=*/false, /*rows_may_change=*/false) !=
                       other_computers::FeedUpdate::kMembersOnly) {
    return;
  }
  if (!read.vault.empty() && read.vault != other_vault_) {
    other_feed_->Clear();
    other_vault_ = read.vault;
  } else {
    other_feed_->SetMembers(std::move(read.other_members));
  }
}

void MacSync::Start() {
  if (started_) return;
  started_ = true;
  LearnSyncedAccounts();
  timer_.Start(FROM_HERE, base::Milliseconds(kLookEveryMs), base::BindRepeating(&MacSync::Tick, base::Unretained(this)));
  sweep_due_ms_ = base::Time::Now().InMillisecondsSinceUnixEpoch() + kSweepAfterStartMs;
  share_subscription_ = phone_sync::ShareStore::Get()->Subscribe(base::BindRepeating(&MacSync::OnShareChanged, base::Unretained(this)));
  phone_sync::ShareStore::Get()->EnsureLoaded();
  // Whether this computer syncs at all: no pairing of any account on disk (none set aside or signed out either) and no Hub of its own. Known only when the disk has been looked at; until then the deletion markers
  // are written, and what was written is cleared when it turns out there is no Hub to read it (removal_prefs.h).
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT},
      base::BindOnce([] { return DesktopSyncJoin::BlocksHosting() || DesktopSyncJoin::HasHostDataOnDisk(); }),
      base::BindOnce([](bool any_sync_on_disk) { if (!any_sync_on_disk) NoteThisComputerDoesNotSync(); }));
  phone_sync::PhoneSync::Get()->SetSpaceMovesEnded(base::BindRepeating([](base::WeakPtr<MacSync> self) {
    if (self) base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&MacSync::Tick, self));  // (the move is over: look again at once)
  }, weak_.GetWeakPtr()));
  // Wake sources besides the interval and the Hub's long poll: the network changed (Wi-Fi to a tailnet, a cable), and the Mac woke from sleep.
  net::NetworkChangeNotifier::AddNetworkChangeObserver(this);
  base::PowerMonitor::GetInstance()->AddPowerSuspendObserver(this);
}

// Which account's library each Profile synced, from what is on this computer (synced_accounts.h): once a start. Until it is written down no round runs and no Profile is added
// to a library, so that nothing is linked without knowing whose pages a Profile holds. The saved pairings' replicas are asked for their links first: a link may be in no file.
// What a look could not read is held (never written down: synced_accounts.h) and looked at again a little later; after the last look what is held stays held until the browser quits.
void MacSync::LearnSyncedAccounts() {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  base::FilePath user_data;
  if (synced_accounts_known_ || learning_synced_accounts_ || !local || !base::PathService::Get(chrome::DIR_USER_DATA, &user_data)) return;
  learning_synced_accounts_ = true;
  SavedPairings pairings = PairingsIn(local->GetDict(kAccountReplicasPref), cloud::ReadLegacy(local), local->GetString(kHubOwnerPref));
  // (a saved pairing that is found set aside is asked for its links like the others)
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(&WithSetAsidePairings, user_data, std::move(pairings)), base::BindOnce(&MacSync::ReadLinksForScan, weak_.GetWeakPtr(), user_data));
}

void MacSync::ReadLinksForScan(base::FilePath user_data, SavedPairings pairings) {
  std::vector<std::string> folders;
  for (const auto& [folder, account] : pairings.clients) folders.push_back(folder);
  if (folders.empty()) {
    ScanSyncedAccountsNow(std::move(user_data), std::move(pairings), SavedLinks());
    return;
  }
  DesktopSyncJoin::Get()->ReadSavedLinks(std::move(folders), base::BindOnce(&MacSync::ScanSyncedAccountsNow, weak_.GetWeakPtr(), std::move(user_data), std::move(pairings)));
}

void MacSync::ScanSyncedAccountsNow(base::FilePath user_data, SavedPairings pairings, SavedLinks links) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(&ScanSyncedAccounts, std::move(user_data), std::move(pairings), std::move(links)), base::BindOnce(&MacSync::OnSyncedAccountsRead, weak_.GetWeakPtr()));
}

void MacSync::OnSyncedAccountsRead(SyncedScan scan) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local) {
    learning_synced_accounts_ = false;
    return;
  }
  unsettled_accounts_ = std::move(scan.unsettled);
  if (WriteSyncedAccounts(scan.found, /*linked=*/false)) local->CommitPendingWrite();
  if (!scan.complete && synced_account_looks_ < 2) {
    // (a file held open by another program, or a replica still being closed: a moment later)
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce([](base::WeakPtr<MacSync> self) {
      if (!self) return;
      self->learning_synced_accounts_ = false;
      self->LearnSyncedAccounts();
    }, weak_.GetWeakPtr()), base::Seconds(++synced_account_looks_ == 1 ? 2 : 8));
    return;
  }
  if (!scan.complete) LOG(WARNING) << "mac sync: not every sync file here can be read; Profiles they might name are kept apart from other accounts";
  learning_synced_accounts_ = false;
  synced_accounts_known_ = true;
}

std::set<std::string> MacSync::FoldersKeptFromHub(const std::set<std::string>& published) const {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local) return {};
  return mac_sync::FoldersKeptFromHub(local->GetDict(kSyncedAccountsPref), unsettled_accounts_, local->GetString(kHubOwnerPref), published);
}

void MacSync::NoteHubRead(const std::map<std::string, std::string>& id_folders) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  const std::string owner = local ? local->GetString(kHubOwnerPref) : std::string();
  if (owner.empty() || !synced_accounts_known_) return;
  std::map<std::string, std::string> read;
  for (const auto& [id, folder] : id_folders) read[folder] = owner;
  WriteSyncedAccounts(read, /*linked=*/false);  // (an owner already named stays)
}

bool MacSync::WriteSyncedAccounts(const std::map<std::string, std::string>& found, bool linked) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local) return false;
  base::DictValue all = local->GetDict(kSyncedAccountsPref).Clone();
  if (!FillSyncedAccounts(&all, found, unsettled_accounts_, linked)) return false;
  local->SetDict(kSyncedAccountsPref, std::move(all));
  return true;
}

std::string MacSync::SyncedAccountOf(const std::string& folder) const {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (const std::string* synced = local ? local->GetDict(kSyncedAccountsPref).FindString(folder) : nullptr) return *synced;
  const auto held = unsettled_accounts_.find(folder);
  return held == unsettled_accounts_.end() ? std::string() : held->second;
}

void MacSync::OnNetworkChanged(net::NetworkChangeNotifier::ConnectionType type) {
  // The Hub may have another address on the network this Mac is on now: a look for it is decided after the pull this wakes (a network that has gone looks for nothing).
  HubRediscovery::Get()->NetworkChanged();
  if (type != net::NetworkChangeNotifier::CONNECTION_NONE) HostedFollow::Get()->Asked();
  if (type == net::NetworkChangeNotifier::CONNECTION_NONE) {
    if (hosted_watch_) RetryHostedWatch(hosted_watch_generation_);
    return;  // nothing to reach yet: the change that brings a network back is the one that wakes
  }
  WakeFor(Wake::kNetworkChange);
}

void MacSync::OnResume() {
  HostedFollow::Get()->Asked();
  WakeFor(Wake::kResume);
}

void MacSync::WakeFor(Wake wake) {
  const WakeEffect effect = EffectOf(wake);
  if (effect.clear_backoff) {
    failures_ = 0;
    not_before_ms_ = 0;
  }
  if (effect.pull_now) last_pull_ms_ = -1;
  Qa(base::DictValue().Set("event", "wake").Set("why", wake == Wake::kLongPoll ? "long-poll" : wake == Wake::kNetworkChange ? "network" : "resume"));
  // A short moment later: the network that just came back needs a second before the first request goes through.
  if (wake != Wake::kLongPoll) {
    StopHostedWatch();  // a socket from before the sleep or the network change is not trusted to be alive
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&MacSync::Tick, weak_.GetWeakPtr()), base::Seconds(2));
  } else {
    Tick();
  }
}

// A long poll (hub_client.h: Watch) takes the place of waiting out the 10 s interval: it ends the moment something lands in the Hub's journal, and starts again at once. It holds the replica's
// sequence for at most three seconds, so a send waits at most that long behind it.
void MacSync::StartWatch() {
  if (watching_) return;
  watching_ = true;
  if (!DesktopSyncJoin::Get()->PostToReplica<std::string>(base::BindOnce(&WatchTask), base::BindOnce(&MacSync::OnWatched, weak_.GetWeakPtr()))) watching_ = false;
}

void MacSync::OnWatched(std::string answer) {
  watching_ = false;
  const auto parsed = ParseDict(answer);
  if (AnswerOk(parsed)) {
    if (parsed->FindBool("changed").value_or(false)) {
      WakeFor(Wake::kLongPoll);
    } else {
      // Nothing yet: the next poll starts at once. A Hub that answered in no time (one that does not park the request) is not asked again for two seconds, so this never spins.
      if (NowMs() - watch_started_ms_ < 500) watch_not_before_ms_ = NowMs() + 2000;
      Tick();
    }
    return;
  }
  // The Hub did not answer: the poll is not tried again before the back-off, and an ordinary round says what is wrong.
  ++failures_;
  not_before_ms_ = NowMs() + first_pull::PullBackoffMs(pull_.state, links_.empty(), failures_);
}

void MacSync::StopHostedWatch() {
  ++hosted_watch_generation_;
  hosted_watch_.reset();
  hosted_watch_key_.clear();
  hosted_watch_timer_.Stop();
  hosted_tick_.Stop();
  hosted_watch_starting_ = hosted_watch_open_ = hosted_pull_pending_ = false;
  hosted_watch_failures_ = 0;
  hosted_watch_not_before_ms_ = 0;
}

bool MacSync::MaintainHostedWatch() {
  auto* join = DesktopSyncJoin::Get();
  const auto replica = join->view();
  if (move_paused_ || !replica.hosted || join->hosted_origin().is_empty()) {
    if (!hosted_watch_key_.empty()) StopHostedWatch();
    return replica.hosted;
  }

  const std::string key = replica.vault + ":" + replica.hub_public_key;
  if (hosted_watch_key_ != key) {
    StopHostedWatch();
    hosted_watch_key_ = key;
  }
  if (round_ || hosted_watch_ || hosted_watch_starting_ ||
      NowMs() < hosted_watch_not_before_ms_) return true;

  const uint64_t generation = ++hosted_watch_generation_;
  hosted_watch_starting_ = true;
  hosted_watch_timer_.Start(FROM_HERE, base::Seconds(10),
      base::BindOnce(&MacSync::RetryHostedWatch, weak_.GetWeakPtr(), generation));
  const bool posted = join->PostToReplica<std::unique_ptr<sync::HostedWatchRequest>>(
      base::BindOnce([](SyncReplicaService* service, base::FilePath) {
        return service->PrepareHostedWatch();
      }),
      base::BindOnce(&MacSync::OnHostedWatchPrepared, weak_.GetWeakPtr(), generation));
  if (!posted) RetryHostedWatch(generation);
  return true;
}

void MacSync::OnHostedWatchPrepared(
    uint64_t generation,
    std::unique_ptr<sync::HostedWatchRequest> request) {
  if (generation != hosted_watch_generation_) return;
  hosted_watch_starting_ = false;
  auto* join = DesktopSyncJoin::Get();
  const GURL origin = join->hosted_origin();
  const auto replica = join->view();
  if (!Eligible(nullptr) || move_paused_ || !replica.hosted ||
      hosted_watch_key_ != replica.vault + ":" + replica.hub_public_key) {
    StopHostedWatch();
    return;
  }
#if BUILDFLAG(IS_MAC)
  // (A test browser opens no watch, and pulls by the clock: its connection does not follow Chromium's host rules, so it would leave the computer. On Windows it is Chromium's own, which does.)
  if (QaOn()) {
    RetryHostedWatch(generation);
    return;
  }
#endif
  if (!request || origin.is_empty()) {
    RetryHostedWatch(generation);
    return;
  }
  hosted_watch_ = std::make_unique<HostedWatchSocket>(
      origin, std::move(*request),
      base::BindRepeating(&MacSync::OnHostedWatchEvent, weak_.GetWeakPtr(), generation)
#if BUILDFLAG(IS_WIN)
      , g_browser_process->system_network_context_manager()->GetContext()
#endif
  );
  hosted_watch_timer_.Start(FROM_HERE, base::Seconds(10),
      base::BindOnce(&MacSync::RetryHostedWatch, weak_.GetWeakPtr(), generation));
}

void MacSync::OnHostedWatchEvent(uint64_t generation, HostedWatchSocket::Event event) {
  if (generation != hosted_watch_generation_) return;
  switch (event) {
    case HostedWatchSocket::Event::kOpened:
      hosted_watch_open_ = true;
      ArmHostedPing(generation);
      // A pull after subscription closes the race between the last verified
      // cursor and the upgrade. It also catches up after a disconnected period.
      break;
    case HostedWatchSocket::Event::kChanged:
      break;
    case HostedWatchSocket::Event::kJoining:
      // Nothing of the library changed: a device asks to join, and this Mac may be the one that lets it in.
      Qa(base::DictValue().Set("event", "hosted-watch").Set("state", "joining"));
      cloud::CloudAccount::LookForJoiningDevices();
      return;
    case HostedWatchSocket::Event::kRevoked:
      // Only a signed HTTP answer can change membership.
      [[fallthrough]];
    case HostedWatchSocket::Event::kClosed:
      RetryHostedWatch(generation);
      return;
  }
  Qa(base::DictValue().Set("event", "hosted-watch")
                      .Set("state", event == HostedWatchSocket::Event::kOpened ? "opened" : "changed"));
  hosted_pull_pending_ = true;
  QueueHostedTick();
}

void MacSync::ArmHostedPing(uint64_t generation) {
  hosted_watch_timer_.Start(FROM_HERE, base::Seconds(45),
      base::BindOnce(&MacSync::PingHostedWatch, weak_.GetWeakPtr(), generation));
}

void MacSync::PingHostedWatch(uint64_t generation) {
  if (generation != hosted_watch_generation_ || !hosted_watch_open_) return;
  hosted_watch_timer_.Start(FROM_HERE, base::Seconds(10),
      base::BindOnce(&MacSync::RetryHostedWatch, weak_.GetWeakPtr(), generation));
  hosted_watch_->Ping(base::BindOnce([](base::WeakPtr<MacSync> self,
                                       uint64_t generation, bool ok) {
    if (!self || generation != self->hosted_watch_generation_) return;
    if (ok) {
      self->hosted_watch_failures_ = 0;
      self->ArmHostedPing(generation);
    } else {
      self->RetryHostedWatch(generation);
    }
  }, weak_.GetWeakPtr(), generation));
}

void MacSync::RetryHostedWatch(uint64_t generation) {
  if (generation != hosted_watch_generation_) return;
  ++hosted_watch_generation_;
  hosted_watch_timer_.Stop();
  hosted_watch_.reset();
  hosted_watch_starting_ = false;
  hosted_watch_not_before_ms_ = NowMs() + BackoffMs(++hosted_watch_failures_);
  if (hosted_watch_open_) {
    hosted_watch_open_ = false;
    hosted_pull_pending_ = true;
    QueueHostedTick();
    Qa(base::DictValue().Set("event", "hosted-watch").Set("state", "closed"));
  }
}

void MacSync::QueueHostedTick() {
  if (!hosted_tick_.IsRunning()) {
    hosted_tick_.Start(FROM_HERE, base::Milliseconds(250),
                       base::BindOnce(&MacSync::Tick, weak_.GetWeakPtr()));
  }
}

bool MacSync::RecordsCurrent() const {
  if (move_paused_ || view_.last_synced.is_null()) return false;
  if (!hosted_watch_key_.empty() && (hosted_pull_pending_ || round_ || failures_ != 0)) return false;
  // A joined computer plans from what it last pulled, so only while that is recent (a Hub is asked every 10 seconds while it answers; Crescent
  // Cloud says over its socket when to ask).
  const auto maximum_age = hosted_watch_open_ ? base::Milliseconds(kHostedReconcileMs) : base::Seconds(60);
  return base::Time::Now() - view_.last_synced <= maximum_age;
}

void MacSync::SyncNow() {
  requested_ = true;
  not_before_ms_ = 0;
  Tick();
}

void MacSync::SyncNowAsked() {
  HubRediscovery::Get()->SyncNowAsked();
  HostedFollow::Get()->Asked();
  SyncNow();
}

void MacSync::SetFindingHub(bool finding) {
  if (view_.finding_hub == finding) return;
  view_.finding_hub = finding;
  Notify();
}

void MacSync::SetLocalNetworkDenied(bool denied) {
  if (view_.local_network_denied == denied) return;
  view_.local_network_denied = denied;
  Notify();
}

void MacSync::HubFoundAgain() {
  // The Hub answered at a new address and DesktopSyncJoin saved it, or this Mac followed its library to another place: whatever the back-off had reached, the next round is now.
  failures_ = 0;
  not_before_ms_ = 0;
  last_pull_ms_ = -1;
  Qa(base::DictValue().Set("event", "wake").Set("why", "hub-found"));
  SyncNow();
}

// ---- Sharing this computer's open tabs (docs/device-open-tabs.md) ----
// One choice and one name for the computer (phone_sync::ShareStore), whichever of a Hub Mac and a joined computer it is: it is read once, and the person's choices after that are what counts, so a
// round can never undo one. Nothing is sent until it has been read: a send that took sharing for off would take this computer's tabs off the Hub, and one that took it for on would publish them.
void MacSync::OnShareChanged(phone_sync::ShareStore::Change change) {
  const phone_sync::ShareSettings share = phone_sync::ShareStore::Get()->settings();
  switch (change) {
    case phone_sync::ShareStore::Change::kLoaded:
      Qa(base::DictValue().Set("event", "share-read").Set("sharing", share.open_tabs));
      Notify();
      SyncNow();
      break;
    case phone_sync::ShareStore::Change::kChosen:
      forget_done_ = false;  // what the Hub holds of this computer is looked at again
      close_done_.clear();
      Qa(base::DictValue().Set("event", "share").Set("sharing", share.open_tabs));
      Notify();
      SyncNow();  // what that means (this computer's tabs, or the one forget) goes at once
      break;
    case phone_sync::ShareStore::Change::kSaved:
      Notify();
      break;
  }
}

// No Profile to send a snapshot for (none linked, or none with a window): what this computer's open tabs on the Hub still need is not a send (a send speaks for the browser's state, which is not
// known), it is the two things that are: the forget, and the rows of a Profile whose last window was closed.
namespace {
struct ForgetOutcome {
  bool ran = false;
  std::string error;
  size_t found = 0;  // rows and label the Hub held
};
ForgetOutcome OwnTabsTask(phone_sync::OwnTabsAction action, std::set<std::string> profiles, SyncReplicaService* service, base::FilePath dir) {
  ForgetOutcome out;
  out.ran = true;
  const auto file = dir.AppendASCII(kPublishedFile);
  const std::optional<std::string> record = phone_sync::ReadSyncFile(file);
  if (!record) {
    out.error = "RECORD_UNREADABLE";
    return out;
  }
  // (An empty record is not "nothing on the Hub": a first send can reach the Hub and the browser quit before the record was saved. ForgetThisDevice and CloseProfileTabs take an empty record and ask the Hub.)
  const sync::HubCall call = [service](const std::string& a, const std::string& b) { return service->CallText(a, b); };
  const int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
  std::string text = *record;
  bool changed = false;
  if (action == phone_sync::OwnTabsAction::kForget) {
    const sync::TabsResult result = sync::ForgetThisDevice(text, call, now);
    out.error = result.error;
    out.found = result.closed;
    if (result.error.empty() && result.changed) {
      text = result.record;
      changed = true;
    }
  } else {
    for (const std::string& profile : profiles) {
      const sync::TabsResult result = sync::CloseProfileTabs(text, profile, call, now);
      if (!result.error.empty()) {
        out.error = result.error;
        break;
      }
      out.found += result.closed;
      if (result.changed) {
        text = result.record;
        changed = true;
      }
    }
  }
  if (changed && !WriteWhole(file, text) && out.error.empty()) out.error = "RECORD_NOT_SAVED";
  return out;
}
}  // namespace

void MacSync::StopForSignOut() {
  if (round_) EndRound(round_->id, false);
  StopHostedWatch();  // (after the round: ending it must not queue a tick for the socket that goes)
}

void MacSync::ForgetBeforeSignOut(base::OnceClosure done) {
  // (Whether or not sharing is on: a computer that is signed out is not there for the others to look at.)
  auto [for_reply, for_failure] = base::SplitOnceCallback(std::move(done));
  if (!DesktopSyncJoin::Get()->PostToReplica<ForgetOutcome>(
          base::BindOnce(&OwnTabsTask, phone_sync::OwnTabsAction::kForget, std::set<std::string>()),
          base::BindOnce([](base::OnceClosure done, ForgetOutcome) { std::move(done).Run(); }, std::move(for_reply)))) {
    std::move(for_failure).Run();
  }
}

bool MacSync::OwnTabsOwed(uint64_t id, const std::set<std::string>& closed_profiles) {
  phone_sync::ShareStore* share = phone_sync::ShareStore::Get();
  std::set<std::string> closed;
  for (const std::string& profile : closed_profiles) {
    if (!close_done_.contains(profile)) closed.insert(profile);
  }
  const phone_sync::OwnTabsAction action = phone_sync::OwnTabsWithoutCoverage(share->loaded(), share->settings().open_tabs, !closed.empty(), phone_sync::BrowserIsQuitting(), phone_sync::AnyProfileRestoring());
  if (action == phone_sync::OwnTabsAction::kNone || (action == phone_sync::OwnTabsAction::kForget && forget_done_)) return false;
  auto task = base::BindOnce(&OwnTabsTask, action, closed);  // before the reply takes the set away: a call's arguments are made in any order
  const bool queued = DesktopSyncJoin::Get()->PostToReplica<ForgetOutcome>(
      std::move(task),
      base::BindOnce([](base::WeakPtr<MacSync> self, uint64_t id, phone_sync::OwnTabsAction action, std::set<std::string> closed, ForgetOutcome out) {
        if (!self || !self->round_ || self->round_->id != id) return;
        const bool failed = !out.ran || !out.error.empty();
        if (!failed) {
          if (action == phone_sync::OwnTabsAction::kForget) self->forget_done_ = !phone_sync::ShareStore::Get()->settings().open_tabs;
          else self->close_done_.insert(closed.begin(), closed.end());
        }
        self->Qa(base::DictValue().Set("event", "own-tabs").Set("action", action == phone_sync::OwnTabsAction::kForget ? "forget" : "close").Set("found", static_cast<int>(out.found)).Set("error", out.error));
        self->EndRound(id, failed);
      }, weak_.GetWeakPtr(), id, action, std::move(closed)));
  if (!queued) EndRound(id, true);
  return true;
}

void MacSync::SetPhase(View::Phase phase, const std::string& error) {
  if (view_.phase == phase && view_.error == error) return;
  view_.phase = phase;
  view_.error = error;
  Qa(base::DictValue().Set("event", "phase").Set("error", error));
  Notify();
}

Profile* MacSync::ProfileOfFolder(const std::string& folder) const {
  auto* manager = g_browser_process->profile_manager();
  return manager ? manager->GetProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder))) : nullptr;
}

std::set<std::string> MacSync::LinkedFolders() const {
  std::set<std::string> folders;
  for (const auto& [folder, remote] : links_) folders.insert(folder);
  return folders;
}

std::vector<MacSync::ProfileLine> MacSync::ProfileLines(bool host) const {
  std::vector<ProfileLine> lines;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return lines;
  const std::set<std::string> linked = LinkedFolders();
  const std::set<std::string> not_read = host ? phone_sync::PhoneSync::Get()->FoldersNotToRead() : std::set<std::string>();
  const std::set<std::string> refused_names(view_.refused.begin(), view_.refused.end());
  const phone_sync::ProfileClaims claims = phone_sync::ProfileIdClaims();
  const std::set<std::string> elsewhere = cloud::CloudAccount::FoldersSignedInElsewhere(host);
  // (The Hub computer goes on for its owner's Profiles, whoever else signs in here.)
  const bool accounts_differ = !host && !AccountsDiffer().empty();
  const std::set<std::string> other_accounts = cloud::CloudAccount::FoldersOfOtherAccountsNow(host);
  std::set<std::string> not_all_here;
  for (const View::Unplaced& unplaced : view_.unplaced) not_all_here.insert(unplaced.name);
  const std::string library = DesktopSyncJoin::Get()->view().hosted ? "Crescent Cloud" : host ? "This computer" : "your Hub";
  for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
    if (entry->IsOmitted() || IsProfileDirectoryMarkedForDeletion(entry->GetPath())) continue;
    const std::string folder = entry->GetPath().BaseName().AsUTF8Unsafe();
    const std::string name = base::UTF16ToUTF8(entry->GetLocalProfileName());
    ProfileSyncFacts facts;
    facts.temporary = entry->IsEphemeral();
    facts.managed = entry->UserAcceptedAccountManagement() || entry->GetIsManaged() == signin::Tribool::kTrue;
    facts.linked = host ? !not_read.contains(folder) : linked.contains(folder);
    facts.kept_apart = kept_folders_.contains(folder);
    Profile* profile = ProfileOfFolder(folder);
    facts.has_window = profile && WindowOfProfile(profile);
    facts.read_without_window = !facts.has_window && phone_sync::WindowlessReadable(folder, profile);
    facts.refused = refused_names.contains(name);
    facts.not_all_here = not_all_here.contains(name);
    facts.stopped = !host && (view_.phase == View::Phase::kHubSilent || view_.phase == View::Phase::kError);
    facts.accounts_differ = accounts_differ;
    facts.was_elsewhere = elsewhere.contains(folder);
    // (The Hub computer reads and sends itself: what its Settings can prove is what it reads. It has no links: its Profile's id is the one the folder holds.)
    std::string remote;
    for (const auto& [id, folders] : claims.ids) {
      if (folders.contains(folder)) remote = id;
    }
    for (const auto& [linked_folder, linked_remote] : links_) {
      if (linked_folder == folder) remote = linked_remote;
    }
    phone_sync::PhoneSync* hub = phone_sync::PhoneSync::Get();
    facts.sent = (host ? hub->SentProfiles() : sent_profiles_).contains(remote);
    facts.held = (host ? hub->HeldProfiles() : held_profiles_).contains(remote);
    facts.change_pending = (host ? hub->UnsentProfiles() : phone_sync::UnsentLibraries(library_keys_, sent_library_keys_)).contains(remote) || (!host && view_.unsent > 0);
    facts.cannot_save = RemovalLedger::Get()->write_failed();
    facts.other_account = !accounts_differ && other_accounts.contains(folder);  // (it is not the library's)
    const ProfileSyncLine line = ProfileSyncLineOf(facts, library);
    // (On a joined computer the Hub's Profile is offered to be added by its id, once the link is gone: AddHubProfile finds the folder that holds it.)
    const bool offered = host || std::ranges::any_of(view_.addable, [&](const View::HubProfile& one) { return one.id == remote; });
    lines.push_back({folder, name, line, facts.was_elsewhere && line.state == ProfileSyncState::kOnlyHere && offered, remote});
  }
  std::sort(lines.begin(), lines.end(), [](const ProfileLine& a, const ProfileLine& b) { return a.folder.size() != b.folder.size() ? a.folder.size() < b.folder.size() : a.folder < b.folder; });
  return lines;
}

std::string MacSync::AccountsDiffer() const {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  const bool joined = local && local->GetString(kHubOwnerPref).empty() && (!local->GetDict(kAccountReplicasPref).empty() || !local->GetString(kAccountReplicaPref).empty());
  if (!joined || cloud::CloudAccount::Candidates().empty() || !cloud::CloudAccount::AccountProfileFolderNow().empty()) return std::string();
  std::vector<std::pair<std::string, std::string>> signed_in;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  for (const cloud::AccountCandidate& one : cloud::CloudAccount::Candidates()) {
    const auto* entry = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(one.folder))) : nullptr;
    auto* account = ProfileOfFolder(one.folder) ? cloud::CloudAccount::ForProfile(ProfileOfFolder(one.folder)) : nullptr;
    signed_in.emplace_back(entry ? base::UTF16ToUTF8(entry->GetLocalProfileName()) : one.folder, account ? base::UTF16ToUTF8(account->View().email) : std::string());
  }
  return AccountsDifferText(signed_in);
}

std::optional<base::DictValue> MacSync::QaProfileLines(bool host) {
  base::ListValue lines;
  std::string text = AccountsDiffer();
  for (const ProfileLine& one : ProfileLines(host)) {
    lines.Append(base::DictValue().Set("folder", one.folder).Set("name", host ? std::string() : one.name).Set("summary", one.line.summary).Set("detail", one.line.detail).Set("add", one.may_add));
    text += "|" + one.folder + "|" + one.name + "|" + one.line.summary + "|" + one.line.detail + (one.may_add ? "|add" : "");
  }
  // (Whether the Profile the account is signed in on may sign out: on the Hub's computer only beside another one.)
  Profile* signed_in = SignedInProfile();
  auto* account = signed_in ? cloud::CloudAccount::ForProfile(signed_in) : nullptr;
  const bool may_sign_out = account && account->SignOutBlockedText().empty();
  text += may_sign_out ? "|out" : "";
  const int notices = static_cast<int>(host ? HostNotices().size() : view_.notices.size());
  text += "|" + base::NumberToString(notices);
  if (text == qa_lines_) return std::nullopt;
  qa_lines_ = text;
  return base::DictValue().Set("event", "profiles").Set("differ", AccountsDiffer()).Set("maySignOut", may_sign_out).Set("notices", notices).Set("lines", std::move(lines));
}

std::vector<Notice> MacSync::HostNotices() const {
  std::vector<Notice> out;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return out;
  for (const std::string& folder : cloud::CloudAccount::FoldersSignedInElsewhere(/*host=*/true)) {
    const auto* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder)));
    if (!entry || ProfileDeleted(folder) || g_browser_process->local_state()->GetDict(kSignedInElsewhereSeenPref).contains(folder)) continue;
    out.push_back(SyncEndedByAnotherAccount(folder, base::UTF16ToUTF8(entry->GetLocalProfileName())));
  }
  return out;
}

void MacSync::DismissHostNotice(const std::string& id) {
  auto* local = g_browser_process->local_state();
  for (const std::string& folder : cloud::CloudAccount::FoldersSignedInElsewhere(/*host=*/true)) {
    if (SyncEndedByAnotherAccount(folder, std::string()).id != id) continue;
    base::DictValue seen = local->GetDict(kSignedInElsewhereSeenPref).Clone();
    seen.Set(folder, true);
    local->SetDict(kSignedInElsewhereSeenPref, std::move(seen));
  }
  Notify();
}

void MacSync::AddProfileBack(const std::string& folder, bool host, base::WeakPtr<BrowserWindowInterface> window) {
  for (const ProfileLine& one : ProfileLines(host)) {
    if (one.folder != folder || !one.may_add) continue;
    if (host) {
      cloud::CloudAccount::TakenIntoLibrary(folder);  // (the Hub computer reads it again at its next look)
      return;
    }
    AddHubProfile(one.id, window);
    return;
  }
}

// The linked folders that sync reads and sends just now: not one that is managed by an organization, or signed in to another account now or since it was linked (cloud_account.h: FoldersNeverSynced).
std::set<std::string> MacSync::SourceFolders() const {
  std::set<std::string> folders = LinkedFolders();
  for (const std::string& folder : cloud::CloudAccount::FoldersNeverSynced(/*host=*/false)) folders.erase(folder);
  return folders;
}

Profile* MacSync::SignedInProfile() const {
  auto* manager = g_browser_process->profile_manager();
  if (!manager) return nullptr;
  if (DesktopSyncJoin::QaEnabled()) {
    // The manual QA enrollment has no account: the Profile the browser opened on.
    Profile* first = nullptr;
    for (Profile* profile : manager->GetLoadedProfiles()) {
      if (!profile->IsRegularProfile()) continue;
      if (profile->GetPath().BaseName().AsUTF8Unsafe() == "Default") return profile;
      if (!first) first = profile;
    }
    return first;
  }
  // One Profile is the account's (cloud_account_policy.h: AccountProfileFolder), whichever others are signed in to the same account too; several accounts: none is chosen for the person.
  const base::FilePath path = cloud::CloudAccount::AccountProfilePath();
  return path.empty() ? nullptr : manager->GetProfileByPath(path);
}

bool MacSync::Eligible(Profile** candidate) const {
  auto* join = DesktopSyncJoin::Get();
  if (join->publishing_held()) return false;  // a sign-out is under way
  const auto replica = join->view();
  Eligibility e;
  e.qa = DesktopSyncJoin::QaEnabled();
  e.replica_past_first_pull = cloud::ReplicaFirstPullDone(replica.phase, !replica.vault.empty());
  e.revoked = replica.phase == "revoked";
  e.shut_down = join->shut_down();
  e.forgetting = join->forgetting();
  Profile* profile = SignedInProfile();
  if (!e.qa) {
    auto* account = profile ? cloud::CloudAccount::ForProfile(profile) : nullptr;
    if (!account) return false;
    e.joined = account->ReplicaJoined();
    e.saved_replica_is_this_accounts = account->SavedReplicaOwner() == cloud::ReplicaOwner::kThisAccount;
  } else {
    e.join_paused = qa_stopped_;
  }
  if (candidate) *candidate = profile;
  return MayRun(e);
}

// ---------------------------------------------------------------- looking at the browser --

void MacSync::WindowClosed() {
  if (links_.empty() || !timer_.IsRunning()) return;
  requested_ = true;
  not_before_ms_ = 0;
  next_look_ms_ = 0;
  Tick();
}

// The linked Profiles that are not loaded are read from their Preferences files (a stamp is checked first, a file read only when it changed), so that what was changed in one before its last window closed is
// sent without a window. The host does the same at every look (PhoneSync::RefreshWindowless).
void MacSync::RefreshWindowlessLinked() {
  if (refreshing_windowless_ || links_.empty()) return;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return;
  refreshing_windowless_ = true;
  phone_sync::RefreshWindowlessProfiles(base::BindOnce([](base::WeakPtr<MacSync> self) {
    if (!self) return;
    self->refreshing_windowless_ = false;
    self->windowless_scanned_ = true;
    if (const uint64_t round = std::exchange(self->round_after_scan_, 0); self->round_ && self->round_->id == round) self->ApplyStep(round);
  }, weak_.GetWeakPtr()));
}

void MacSync::Tick() {
  DeliverWaiting();  // (requests that named a Profile with no prepared window at the reveal)
  ReleaseOrphanedPull();
  Profile* candidate = nullptr;
  ineligible_ = !Eligible(&candidate);
  if (QaOn()) if (std::optional<base::DictValue> lines = QaProfileLines(/*host=*/false)) Qa(std::move(*lines));
  if (ineligible_) {
    if (!hosted_watch_key_.empty()) StopHostedWatch();
    if (view_.phase != View::Phase::kOff && !round_) SetPhase(View::Phase::kOff);
    if (qa_stopped_ || (QaOn() && DesktopSyncJoin::Get()->view().phase == "revoked")) {  // (the QA enrollment's Stop, or a pairing the Hub ended: only its own "connect" / "rejoin" is looked for in the edits file meanwhile)
      RunQaEdits();
      if (!qa_edits_text_.empty()) ProcessQaEdits(std::string());
    }
    return;
  }
  NoteSyncInUse();  // (this computer takes part in sync: deletions are errands for the Hub)
  if (view_.phase == View::Phase::kOff) SetPhase(View::Phase::kWaiting);
  EnsurePullWindows();
  EvaluatePull();
  const bool hosted = MaintainHostedWatch();
  if (round_) return;
  RunQaEdits();
  if (!qa_edits_text_.empty()) ProcessQaEdits(std::string());
  const int64_t now = NowMs();
  bool coverage_due = false;
  // The look reads the whole of every linked Profile on the UI thread, so how often it is made follows what it costs (mac_sync_policy.h: LookGapMs): a big library is read less often, never more
  // than 1% of the thread. The cost is in the QA trace (lookMicros).
  if (!links_.empty() && now >= not_before_ms_ && now >= next_look_ms_) {
    const base::ThreadTicks began = base::ThreadTicks::Now();
    const std::set<std::string> folders = SourceFolders();
    RefreshWindowlessLinked();
    // (With the ids as the last round left them: the saved pages are keyed by the Hub's id of a row, and a tab whose id was remapped must be looked at under that id, as the send names it.)
    sync::PublishSnapshot snapshot = phone_sync::LookPublishSnapshot(nullptr, &ids_cache_, &folders, nullptr, /*windowless=*/true);
    if (phone_sync::ShareStore::Get()->loaded()) phone_sync::SetOpenTabFields(phone_sync::ShareStore::Get()->settings(), &snapshot, &open_tab_saved_);  // (this computer's tabs and name are part of what a look compares, a row's saved page in its size)
    coverage_due = coverage_.Due(phone_sync::WindowedCovered(snapshot));  // (a Profile read with no window is sent for; what arrives is applied when a window opens, which is a new coverage then)
    library_keys_ = phone_sync::LibraryKeys(snapshot);
    const char* observed = "skipped";
    uint64_t look_key = 0;
    if (!requested_ && !local_change_ready_ && !gate_.in_flight() && !snapshot.covered.empty()) {
      const uint64_t key = phone_sync::SnapshotKey(snapshot);
      const uint64_t structure = phone_sync::SnapshotKey(snapshot, /*with_pin_titles=*/false);
      look_key = key;
      observed = "nothing";
      const uint64_t library = phone_sync::SnapshotKey(snapshot, /*with_pin_titles=*/false, /*with_open_tabs=*/false);
      if (RemovalLedger::Get()->TakeBound()) gate_.Urge();  // (a deletion in a Profile that is not loaded has just been bound to its id: it goes now)
      if (gate_.Observe(key, structure, library, now) == phone_sync::PublishGate::Look::kSend) {
        local_change_ready_ = true;
        observed = "send";
      }
    }
    const int64_t micros = (base::ThreadTicks::Now() - began).InMicroseconds();
    // The timer is the 5 s cadence; a look that was cheap holds the next back by half of it (so that a Tick the long poll asks for does not look again at once, and no tick of the timer is skipped), a dear one by its gap.
    const int64_t gap = LookGapMs((micros + 999) / 1000);
    next_look_ms_ = now + gap - kLookEveryMs / 2;  // at least 2.5 s: a Tick that a long poll's end asks for does not look again at once, and the 5 s timer's own tick always may
    if (QaOn()) Qa(base::DictValue().Set("event", "look").Set("lookMicros", static_cast<double>(micros)).Set("nodes", static_cast<int>(snapshot.nodes.size())).Set("nextLookMs", static_cast<double>(gap))
                           .Set("gate", observed).Set("key", static_cast<double>(look_key % 1000000)).Set("sentKey", static_cast<double>(gate_.sent_key() % 1000000)).Set("backoff", gate_.backoff()).Set("stable", gate_.stable_looks())
                           .Set("sinceSendMs", static_cast<double>(gate_.last_send_ms() < 0 ? -1 : now - gate_.last_send_ms())).Set("requested", requested_).Set("ready", local_change_ready_).Set("inFlight", gate_.in_flight()));
  }
  RoundFacts facts;
  facts.busy = false;
  facts.now_ms = now;
  facts.last_pull_ms = last_pull_ms_;
  if (hosted) {
    facts.pull_every_ms = HostedPullEveryMs(hosted_watch_open_);
    facts.pull_pending = hosted_pull_pending_;
  }
  facts.not_before_ms = not_before_ms_;
  facts.requested = requested_;
  if (!send_owed_) owed_again_ms_ = 0;
  facts.send_owed = send_owed_ && now >= owed_again_ms_;  // (a round that was owed and ended without a send is not made again at every tick)
  facts.local_change_ready = local_change_ready_;
  facts.coverage_due = coverage_due;
  facts.paused = move_paused_ || phone_sync::PhoneSync::Get()->SpaceMoveUnderWay();  // (a Space or row move to another Profile holds sync still on this role too: nothing is sent or applied while the pages are in both Profiles)
  const RoundReason reason = NextRound(facts);
  if (reason != RoundReason::kNone) {
    StartRound(reason);
    return;
  }
  KeepLibraryWhole();
  MaybeSweep(hosted);
  WatchFacts watch;
  watch.busy = round_ != nullptr || move_paused_;  // (a long poll holds the replica's sequence; none starts while it must hold still)
  watch.watching = watching_;
  watch.hosted = hosted;
  watch.linked = !links_.empty();
  watch.pulled_once = last_pull_ms_ >= 0;
  watch.now_ms = now;
  watch.not_before_ms = std::max(not_before_ms_, watch_not_before_ms_);
  if (MayWatch(watch)) {
    watch_started_ms_ = now;
    StartWatch();
  }
}

void MacSync::MaybeSweep(bool hosted) {
  SweepFacts facts;
  facts.busy = sweeping_ || move_paused_;
  facts.hosted = hosted && !DesktopSyncJoin::Get()->hosted_origin().is_empty();
  facts.up_to_date = view_.phase == View::Phase::kUpToDate && failures_ == 0;
  facts.now_ms = base::Time::Now().InMillisecondsSinceUnixEpoch();
  facts.due_ms = sweep_due_ms_;
  if (!MaySweep(facts)) return;
  sweeping_ = DesktopSyncJoin::Get()->PostToReplica<std::string>(base::BindOnce(&SweepTask), base::BindOnce(&MacSync::OnSwept, weak_.GetWeakPtr()));
}

// Nothing of it is shown, and nothing about sync changes with what was answered.
void MacSync::OnSwept(std::string answer) {
  sweeping_ = false;
  const auto parsed = ParseDict(answer);
  const bool answered = AnswerOk(parsed);
  sweep_due_ms_ = base::Time::Now().InMillisecondsSinceUnixEpoch() + SweepNextMs(answered, answered ? parsed->FindInt("againInMs").value_or(0) : 0);
  if (QaOn() && answered) {
    const std::string* reason = parsed->FindString("reason");
    Qa(base::DictValue().Set("event", "sweep").Set("reported", parsed->FindBool("reported").value_or(false)).Set("reason", reason ? *reason : std::string()));
  }
}

void MacSync::StartRound(RoundReason kind) {
  if (round_ || !synced_accounts_known_) return;  // (LearnSyncedAccounts: a few files read at the start)
  round_ = std::make_unique<Round>();
  round_->id = ++round_counter_;
  round_->pairing = pairing_generation_;
  round_->moves_begun = phone_sync::PhoneSync::Get()->SpaceMovesBegun();
  round_->spaces_gone.at_end = [this](const mass_removal::SpacesGone& gone) { TellSpacesGone(gone); };
  round_->kind = kind;
  if (kind == RoundReason::kOwed) owed_again_ms_ = NowMs() + kOwedAgainMs;
  hosted_pull_pending_ = false;
  round_->pull = true;
  round_->gate_pending = local_change_ready_;  // a look said "send": this round owns the gate until it has sent (or given up)
  requested_ = false;
  local_change_ready_ = false;
  const uint64_t id = round_->id;
  round_watchdog_.Start(FROM_HERE, base::Minutes(5), base::BindOnce([](base::WeakPtr<MacSync> self, uint64_t id) {
    if (self && self->round_ && self->round_->id == id) self->EndRound(id, true);
  }, weak_.GetWeakPtr(), id));
  if (!DesktopSyncJoin::Get()->PostToReplica<ReadResult>(base::BindOnce(&ReadTask, true), base::BindOnce(&MacSync::OnRead, weak_.GetWeakPtr(), id))) {
    EndRound(id, true);
  }
}

void MacSync::RescueAfterRound() {
  if (rescue_running_ || links_.empty() || NowMs() - rescue_last_ms_ < 10000) return;  // (not after every look: the orphans wait a minute anyway)
  rescue_last_ms_ = NowMs();
  std::set<std::string> profiles;
  for (const auto& [folder, remote] : links_) profiles.insert(remote);
  rescue_running_ = true;
  const bool queued = DesktopSyncJoin::Get()->PostToReplica<phone_sync::RescueRun>(
      base::BindOnce(
          [](std::set<std::string> profiles, sync::RescueState state, SyncReplicaService* service, base::FilePath dir) {
            phone_sync::RescueRun run;
            run.state = std::move(state);
            const std::optional<std::string> record = phone_sync::ReadSyncFile(dir.AppendASCII(kPublishedFile));
            if (!service || !record) {
              run.error = !service ? "NOT_RUNNING" : "RECORD_UNREADABLE";  // (told, and tried again)
              return run;
            }
            return phone_sync::RescueOrphansNow([service](const std::string& action, const std::string& args) { return service->CallText(action, args); }, *record, profiles, std::move(run.state));
          },
          std::move(profiles), rescue_state_),
      base::BindOnce(
          [](base::WeakPtr<MacSync> self, phone_sync::RescueRun run) {
            if (!self) return;
            self->rescue_running_ = false;
            self->rescue_state_ = std::move(run.state);
            if (run.commands > 0) self->Qa(base::DictValue().Set("event", "orphans-moved").Set("count", static_cast<int>(run.commands)));
            if (!run.error.empty()) self->Qa(base::DictValue().Set("event", "orphans-refused").Set("error", run.error));
            if (const int again = mass_removal::RescueAgainInSeconds(run.commands, run.waiting, !run.error.empty())) {  // (a refusal or a sync that did not go through is tried again: nothing else would ask)
              base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce([](base::WeakPtr<MacSync> self) {
                if (!self) return;
                self->requested_ = true;  // look again: what moved is the browser's to take, and what is waiting is seen a minute
                self->not_before_ms_ = 0;
                self->Tick();
              }, self), base::Seconds(mass_removal::RescueDelaySeconds(again)));
            }
          },
          weak_.GetWeakPtr()));
  if (!queued) rescue_running_ = false;
}

void MacSync::EndRound(uint64_t id, bool failed) {
  if (!round_ || round_->id != id) return;
  if (round_->gate_pending) gate_.Done(/*failed=*/true, 0, /*markers_open=*/false);  // the send this look asked for did not happen: the gate backs off and asks again
  if (failed) {
    // A round that was to send something and did not (the Hub does not answer, the computer is offline) is owed: the next one that reaches the Hub sends, whatever the open tabs are doing meanwhile.
    send_owed_ = send_owed_ || round_->send_owed || SendsWhatIsHere(round_->kind);
    ++failures_;
    not_before_ms_ = NowMs() + first_pull::PullBackoffMs(pull_.state, links_.empty(), failures_);
    if (!hosted_watch_key_.empty()) hosted_pull_pending_ = true;
  }
  round_watchdog_.Stop();
  CutLinkShort();  // a link that never completed must not leave the Hub Profile's id on this Profile
  round_.reset();  // (this tells the Spaces the round removed: Round::spaces_gone)
  if (!failed) RescueAfterRound();
  if (!failed && hosted_pull_pending_) QueueHostedTick();  // (something changed while the round ran)
  Notify();
  RunBetweenRounds();
}

// ---------------------------------------------------------------- Spaces moved to another Profile --

void MacSync::BetweenRounds(base::OnceClosure then, int tries) {
  // At the start whose folder it is, is not known yet. A pairing nobody is signed in to is never opened: that is waited for only then, and for less than the move waits (kMoveIdsWait).
  if (!DesktopSyncJoin::Get()->launched() && tries < 16 && base::Time::Now() - base::Process::Current().CreationTime() < base::Seconds(30)) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&MacSync::BetweenRounds, weak_.GetWeakPtr(), std::move(then), tries + 1), base::Milliseconds(500));
    return;
  }
  between_rounds_.push_back(std::move(then));
  RunBetweenRounds();
}

void MacSync::RunBetweenRounds() {
  if (round_) return;
  for (base::OnceClosure& then : std::exchange(between_rounds_, {})) std::move(then).Run();  // (each only posts a task)
}

namespace {
// The pairing in use on this computer, as its folder's name: the open one, else (it opens only once the account service has answered) the one saved for the account that is signed in. nullopt: none is known, or
// several Profiles are signed in, and none of theirs is synced (SignedInProfile).
std::optional<std::string> PairingInUse() {
  auto* join = DesktopSyncJoin::Get();
  if (join->launched()) return join->ClientDirectory().BaseName().MaybeAsASCII();
  auto* manager = g_browser_process->profile_manager();
  const std::vector<base::FilePath> paths = cloud::CloudAccount::SignedInPaths();
  Profile* profile = manager && paths.size() == 1 ? manager->GetProfileByPath(paths[0]) : nullptr;
  auto* account = profile ? cloud::CloudAccount::ForProfile(profile) : nullptr;
  if (!account) return std::nullopt;
  const cloud::SlotRef saved = cloud::AccountSlot(g_browser_process->local_state(), account->AccountId(), {}, {});
  return cloud::IsMine(saved.kind) ? std::make_optional(saved.slot.folder) : std::nullopt;
}

// What is known on the UI sequence of whose ids a move is about.
struct PairingKnown {
  base::FilePath user_data;
  std::optional<std::string> in_use = PairingInUse();
  bool signed_in = !cloud::CloudAccount::SignedInPaths().empty();
};
// phone_sync::PairingOfAMove with what is on disk. Blocks.
std::optional<std::string> PairingOf(const std::string& recorded, const PairingKnown& known) {
  std::vector<std::string> with_ids;
  if (recorded.empty() && !known.in_use && !known.signed_in) {
    base::FileEnumerator folders(known.user_data, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
    for (base::FilePath folder = folders.Next(); !folder.empty(); folder = folders.Next()) {
      const std::string name = folder.BaseName().MaybeAsASCII();
      if (cloud::IsClientFolderName(name) && (base::PathExists(folder.AppendASCII(kIdsFile)) || base::PathExists(folder.AppendASCII(kPublishedFile)))) with_ids.push_back(name);
    }
  }
  // (a name that is no pairing folder's is not one this wrote: nothing outside those folders is looked at)
  const bool there = cloud::IsClientFolderName(recorded) && base::DirectoryExists(known.user_data.AppendASCII(recorded));
  return phone_sync::PairingOfAMove(recorded, there, known.in_use, known.signed_in, with_ids);
}
// The Hub the pairing in `dir` is with (DesktopSyncJoin writes it there), "" for one without an account. Blocks.
std::string HubOfPairing(const base::FilePath& dir) {
  std::string hub;
  return base::ReadFileToStringWithMaxSize(dir.AppendASCII("account"), &hub, 64) ? hub : std::string();
}
struct KeptIn {
  phone_sync::KeptMoves kept = phone_sync::KeptMoves::kLost;
  bool given_up = false;
  bool other_hub = false;  // the pairing is with another Hub than when the move began
  std::string pairing;
};
}  // namespace

void MacSync::ResolveMovedSpace(phone_sync::MovedSpace moved, base::OnceCallback<void(phone_sync::MovedSpace)> then) {
  BetweenRounds(base::BindOnce(
      [](phone_sync::MovedSpace moved, base::OnceCallback<void(phone_sync::MovedSpace)> then) {
        const base::FilePath open = DesktopSyncJoin::Get()->ClientDirectory();
        DesktopSyncJoin::Get()->RunBeside<phone_sync::MovedSpace>(
            open, base::BindOnce([](PairingKnown known, phone_sync::MovedSpace moved, SyncReplicaService*) {
              const std::optional<std::string> pairing = PairingOf(std::string(), known);
              if (!pairing || pairing->empty()) return moved;
              const base::FilePath dir = known.user_data.AppendASCII(*pairing);
              moved.pairing = *pairing;  // (also when its ids cannot be read now: the transfer looks at them there)
              moved.pairing_hub = HubOfPairing(dir);
              phone_sync::ResolveMovedHubsIn(dir.AppendASCII(kIdsFile), dir.AppendASCII(kPublishedFile), &moved);
              return moved;
            }, PairingKnown{.user_data = open.DirName()}, std::move(moved)), std::move(then));
      }, std::move(moved), std::move(then)));
}

void MacSync::NoteMovedSpace(phone_sync::MovedSpace moved, base::OnceCallback<void(IdsTransfer)> done, std::shared_ptr<phone_sync::MoveClaim> claim) {
  BetweenRounds(base::BindOnce(
      [](base::WeakPtr<MacSync> self, phone_sync::MovedSpace moved, base::OnceCallback<void(IdsTransfer)> done, std::shared_ptr<phone_sync::MoveClaim> claim) {
        const base::FilePath open = DesktopSyncJoin::Get()->ClientDirectory();
        DesktopSyncJoin::Get()->RunBeside<KeptIn>(
            open, base::BindOnce([](PairingKnown known, phone_sync::MovedSpace moved, std::shared_ptr<phone_sync::MoveClaim> claim, SyncReplicaService*) {
              KeptIn out;
              if (claim && !claim->Begin()) {  // (given up while this waited: its entry stays)
                out.given_up = true;
                return out;
              }
              const std::optional<std::string> pairing = PairingOf(moved.pairing, known);
              if (!pairing) {
                // Nothing says whose ids they are: the move goes on without them. At worst the Hub's copy comes back in the old Profile once somebody signs in, and nothing is lost.
                out.kept = phone_sync::KeptMoves::kUnreadable;
              } else if (pairing->empty()) {
                out.kept = phone_sync::KeptMoves::kKept;  // (nothing of this computer was ever sent: there are no ids to keep)
              } else {
                const base::FilePath dir = known.user_data.AppendASCII(*pairing);
                out.pairing = *pairing;
                // The same folder, paired with another Hub since: the ids looked up then may be the other Hub's. What the ids say now is asked instead, as for a move that began without them.
                out.other_hub = !moved.pairing.empty() && moved.pairing_hub != HubOfPairing(dir);
                if (out.other_hub) moved.hubs.clear();
                out.kept = phone_sync::KeepMovedSpacesIn(dir.AppendASCII(kIdsFile), dir.AppendASCII(kPublishedFile), {moved});
              }
              return out;
            }, PairingKnown{.user_data = open.DirName()}, moved, std::move(claim)),
            base::BindOnce([](base::WeakPtr<MacSync> self, phone_sync::MovedSpace moved, base::OnceCallback<void(IdsTransfer)> done, KeptIn out) {
              const bool in_use = !out.pairing.empty() && PairingInUse() == out.pairing;
              if (self && out.kept == phone_sync::KeptMoves::kKept && in_use && !out.other_hub) phone_sync::KeepMovedSpace(moved, &self->ids_cache_);  // (what looks at the browser before the next round)
              if (!done) return;
              if (out.given_up) return std::move(done).Run(IdsTransfer::kNoAnswer);
              switch (out.kept) {
                case phone_sync::KeptMoves::kKept: return std::move(done).Run(IdsTransfer::kSaved);
                case phone_sync::KeptMoves::kNotKept: return std::move(done).Run(IdsTransfer::kNotSaved);
                // The next round makes them again, and the next start finishes the move. A pairing nobody is signed in to has no rounds: waiting for one could hold the Space for good, so it goes on without them.
                case phone_sync::KeptMoves::kLost: return std::move(done).Run(in_use ? IdsTransfer::kNoAnswer : IdsTransfer::kUnreadable);
                case phone_sync::KeptMoves::kUnreadable: return std::move(done).Run(IdsTransfer::kUnreadable);
              }
            }, self, moved, std::move(done)));
      }, weak_.GetWeakPtr(), std::move(moved), std::move(done), std::move(claim)));
}

// ---------------------------------------------------------------- the pull is in --

void MacSync::OnRead(uint64_t id, ReadResult read) {
  if (!round_ || round_->id != id) return;
  Round& r = *round_;
  if (!other_computers::ReadIsCurrent(r.pairing, pairing_generation_)) {
    // The pairing this was read under has closed (the account signed out, was forgotten, the Hub removed this computer and it joined again): nothing of it is shown, applied or sent.
    EndRound(id, false);
    return;
  }
  if (!read.ran) {
    EndRound(id, true);
    return;
  }
  if (read.revoked) {
    StopHostedWatch();
    other_feed_->Clear();  // this computer was removed from the Hub: it has no business with the others' tabs
    SetPhase(View::Phase::kError, "DEVICE_REVOKED");
    // The join's own view learns it now (its phase becomes "revoked"): Settings and Welcome show the removed Mac's words and **Join your Hub again** from it, and this loop rests (MayRun).
    DesktopSyncJoin::Get()->SyncNow();
    EndRound(id, false);
    return;
  }
  DesktopSyncJoin::Get()->RecordHostedPull(read.pulled);
  if (!read.pulled) {
    // What the pull applied before it stopped may have been a revocation: the members the replica now has are applied (the rows are not read again: the tree was not read).
    TakeOtherMembers(r.pairing, read);
    // The Hub did not answer (or answered with something this Mac cannot use): nothing is sent, nothing is queued, and the next try waits.
    if (view_.phase != View::Phase::kChoose && view_.phase != View::Phase::kUpdateHub) SetPhase(View::Phase::kHubSilent, read.pull_error);
    Qa(base::DictValue().Set("event", "pull").Set("ok", false).Set("error", read.pull_error));
    HubRediscovery::Get()->PullDone(read.pull_answered, read.pull_error);  // (a Hub that did not answer may have moved: it is looked for on the local network)
    HostedFollow::Get()->PullDone(false, read.pull_error);  // (or the library may have moved to another computer or to Crescent Cloud)
    EndRound(id, true);
    return;
  }
  r.reached = true;
  r.device = read.device;
  failures_ = 0;
  HubRediscovery::Get()->PullDone(true, std::string());
  HostedFollow::Get()->PullDone(true, std::string());
  last_pull_ms_ = NowMs();
  view_.last_synced = base::Time::Now();
  if (view_.phase == View::Phase::kHubSilent || view_.phase == View::Phase::kWaiting || view_.phase == View::Phase::kError) SetPhase(View::Phase::kSyncing);
  r.TakeTree(read.tree);
  // removals.json, beside the sync data of this pairing, is read for the vault before anything is sent or applied (docs/plans/removals-without-questions.md, 7.2); the same call again changes nothing.
  if (!read.vault.empty()) RemovalLedger::Get()->Bind(read.dir.AppendASCII(kRemovalsFile), read.vault);
  live_hub_profiles_.clear();
  for (const sync::HubProfileInfo& info : sync::LiveHubProfiles(r.hub)) live_hub_profiles_.insert(info.id);
  links_ = read.links;
  NoteLinksToIdService();
  view_.linked = !links_.empty();
  for (const auto& [folder, remote] : links_) NoteSynced(folder);
  // The other computers' open tabs: kept as read, a read of another vault replaces them, and they are shown through the ids as they are now (the ones of the last round; a Space this round
  // adopts is mapped, and shown, when the round has installed its ids: SendStep).
  if (!read.vault.empty() && read.vault != other_vault_) {
    other_feed_->Clear();
    other_vault_ = read.vault;
  }
  other_feed_->Read(std::move(read.other_tabs), std::move(read.other_members));
  ProjectOtherComputers();
  view_.unsent = read.unsent;
  // (Crescent Cloud is asked seldom: what could not be sent is owed, or it would wait for the next pull)
  if (!hosted_watch_key_.empty() && read.unsent > 0) r.send_owed = true;
  r.kept = read.kept;
  kept_folders_.clear();
  kept_folders_.insert(read.kept.begin(), read.kept.end());
  r.pending = read.pending;
  pull_pending_links_ = read.pending;
  relink_pairs_.clear();
  for (const RelinkEntry& entry : read.relink) relink_pairs_.push_back({entry.pair.folder, entry.pair.remote});
  lists_known_ = true;
  r.hub_profile = read.hub_profile;
  r.hub_name = read.hub_name;
  if (read.hub_mac) view_.hub_name = read.hub_name;
  hub_mac_known_absent_ = !read.hub_mac;
  if (!read.record || !sync::Published::Readable(*read.record)) {
    SetPhase(View::Phase::kError, "RECORD_UNREADABLE");  // nothing is sent or brought in against a record that cannot be read
    EndRound(id, false);
    return;
  }
  std::optional<phone_sync::NodeIds> ids = read.ids ? phone_sync::NodeIds::Read(*read.ids) : std::nullopt;
  // Neither copy of ids.json is there, or neither can be read, or it is an old one: the ids are lost, and are made again from the Hub and the record before anything is sent (RecoverLostIds). The first time, with
  // no Profile linked, there is nothing to lose, and a file that cannot be read stays an error.
  if (phone_sync::IdsAreLost(ids ? &*ids : nullptr, read.ids && read.ids->empty(), *read.record, !read.links.empty())) {
    Qa(base::DictValue().Set("event", "ids-lost").Set("unreadable", !ids).Set("old", ids && !read.ids->empty()));
    if (!ids) ids = phone_sync::NodeIds();
    ids->set_lost(true);
  }
  if (!ids) {
    SetPhase(View::Phase::kError, "IDS_UNREADABLE");
    EndRound(id, false);
    return;
  }
  r.record = *read.record;
  if (!r.hub.empty()) open_tab_saved_ = sync::OpenTabSavedRows(sync::Published::Parse(r.record), r.hub, read.device);  // (what the Hub shows now, and the record it was read against)
  r.ids = std::move(*ids);
  // (With no ids.json this round writes one, also with nothing in it, so that one that is not there was lost.)
  r.ids_revision = r.ids.revision() - (read.ids && read.ids->empty() ? 1 : 0);
  r.first_join_done = read.first_join_done;
  r.cursor = read.cursor;
  UpdatePullNames(r.hub);
  // A rejoin: the links the old pairing held are made again by ID before anything is asked (mac_sync_policy.h: "Joining again by ID"). Each old pair whose local Profile still exists and whose Hub
  // Profile is still a live Profile of the Hub goes on the pending list, which DoLinkStep links first, seeded like a first link. Never matched by name. The file is looked at once.
  for (const RelinkEntry& entry : read.relink) r.relink_pairs.push_back({entry.pair.folder, entry.pair.remote});
  if (!read.relink.empty()) {
    std::set<std::string> present, live, linked_folders = LinkedFolders(), taken;
    if (auto* manager = g_browser_process->profile_manager()) {
      for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
        if (!IsProfileDirectoryMarkedForDeletion(entry->GetPath())) present.insert(entry->GetPath().BaseName().AsUTF8Unsafe());
      }
    }
    for (const sync::HubProfileInfo& info : sync::LiveHubProfiles(r.hub)) live.insert(info.id);
    for (const auto& [folder, remote] : links_) taken.insert(remote);
    for (const auto& [folder, remote] : read.pending) {
      linked_folders.insert(folder);
      taken.insert(remote);
    }
    // (A Hub whose tree could not be read is not judged: the file stays for the next round.)
    if (!r.hub.empty()) {
      // (Only a Hub whose tree has Profiles in it is judged: a read of an empty tree says nothing of whether a Hub Profile is live.)
      RelinkVerdict verdict = JudgeRelinks(read.relink, present, live, linked_folders, taken, base::Time::Now().InMillisecondsSinceUnixEpoch());
      Qa(base::DictValue().Set("event", "relink").Set("old", static_cast<int>(read.relink.size())).Set("due", static_cast<int>(verdict.due.size())).Set("kept", static_cast<int>(verdict.keep.size())));
      // A file that stays as it is (pairs waiting for their Hub Profile to be live, no look counted yet) is not written again, and the round goes on.
      if (!verdict.due.empty() || verdict.keep != read.relink) {
        const bool queued = DesktopSyncJoin::Get()->PostToReplica<bool>(
            base::BindOnce(&RelinkTask, std::move(verdict.due), std::move(verdict.keep)),
            base::BindOnce([](base::WeakPtr<MacSync> self, uint64_t id, bool ok) {
              if (!self || !self->round_ || self->round_->id != id) return;
              self->EndRound(id, !ok);
              if (ok) {
                // A written file (pairs made due, or counts changed) is not the end of the round: start again from a fresh read, which sees the pending list and the counts as they are now.
                self->requested_ = true;
                self->not_before_ms_ = 0;
              }
            }, weak_.GetWeakPtr(), id));
        if (!queued) EndRound(id, true);
        return;
      }
    }
  }
  notices_loaded_ = true;
  if (view_.notices != read.notices) view_.notices = read.notices;
  // The Hub's Profiles that nothing here is linked to, and none is being made for: each is an "Add" row. (Before the first link nothing is offered: that Profile is the one being linked.)
  {
    std::set<std::string> taken;
    for (const auto& [folder, remote] : links_) taken.insert(remote);
    for (const auto& [folder, remote] : read.pending) taken.insert(remote);
    std::erase_if(pending_remotes_, [&](const std::string& remote) { return taken.contains(remote); });  // (its mapping is on disk: that speaks for it from here on)
    for (const std::string& remote : pending_remotes_) taken.insert(remote);
    std::vector<View::HubProfile> addable;
    if (!links_.empty()) {
      for (const sync::HubProfileInfo& info : sync::LiveHubProfiles(r.hub)) {
        if (!taken.contains(info.id)) addable.push_back({info.id, info.name});
      }
    }
    bool same = addable.size() == view_.addable.size();
    for (size_t i = 0; same && i < addable.size(); ++i) same = addable[i].id == view_.addable[i].id && addable[i].name == view_.addable[i].name;
    if (!same) {
      view_.addable = std::move(addable);
      Notify();
    }
  }
  Qa(base::DictValue().Set("event", "pull").Set("ok", true).Set("nodes", static_cast<int>(r.hub.size())).Set("links", static_cast<int>(links_.size()))
         .Set("addable", static_cast<int>(view_.addable.size())).Set("notices", static_cast<int>(view_.notices.size())).Set("pending", static_cast<int>(read.pending.size())));
  // The first pull: a Hub Profile that was meant to be made as a Profile here and has none (its creation failed, or the browser quit before it was made) is made now, once.
  reconcile_blocked_round_ = false;
  if (!ReconcilePull()) {
    // The record or the reservation markers are still being read: nothing is linked until they are (a pending entry is judged against the markers). The round is asked for again when they are.
    reconcile_blocked_round_ = true;
    EndRound(id, false);
    return;
  }
  // A linked Profile that was deleted here, or that the Hub no longer has, is let go of before anything is planned against it (a Profile in the Hub's Trash would read as "the Hub removed its pages").
  if (links_.empty() && OwnTabsOwed(id, {})) return;  // (no Profile linked, so no send will ever take this computer's tabs off the Hub)
  if (ReleaseGone(id)) return;
  DoLinkStep(id);
}

bool MacSync::ProfileDeleted(const std::string& folder) const {
  auto* manager = g_browser_process->profile_manager();
  if (!manager || folder.empty()) return false;
  const base::FilePath path = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder));
  if (IsProfileDirectoryMarkedForDeletion(path)) return true;
  return !manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path) && !manager->GetProfileByPath(path);
}

bool MacSync::ProfileReadable(Profile* profile) {
  // The id is read as it is: a Profile with none is not readable yet, and no id is made up for it here, nor by the collector below: a Profile made for a Hub Profile holds that Profile's id from the
  // moment it is made (OnNewProfile, DoLinkStep), and profile_id_service.h leaves it alone.
  const std::string id = phone_sync::ProfileSyncIdOf(profile->GetPrefs());
  if (id.empty()) return false;
  const std::set<std::string> only = {FolderOf(profile)};
  const sync::PublishSnapshot dry = phone_sync::CollectPublishSnapshot(nullptr, nullptr, &only, nullptr);  // (this folder is named on purpose: it is the pending one that is being looked at)
  return dry.covered.contains(id);
}

// One linked Profile at a time: the person deleted it on this Mac (only this Mac's copy goes, never the Hub's), or the Hub deleted it (this Mac keeps its copy, gives it an id of its own so that it
// can never be taken for the Hub's again, and says so). The record forgets it and the link goes, in that order (ReleaseTask); nothing is sent for it.
bool MacSync::ReleaseGone(uint64_t id) {
  Round& r = *round_;
  std::set<std::string> remotes;
  for (const auto& [folder, remote] : links_) remotes.insert(remote);
  const std::set<std::string> hub_gone = sync::ProfilesGoneFromHub(remotes, r.hub, &r.evidence);
  // A Profile that was signed in to another account since it was linked is let go of too, as one deleted here is: nothing is removed anywhere, it stays on this computer, and the person can add it again.
  const std::set<std::string> elsewhere = cloud::CloudAccount::FoldersSignedInElsewhere(/*host=*/false);
  for (const auto& [folder, remote] : links_) {
    const bool local_deleted = ProfileDeleted(folder);
    const bool hub_deleted = hub_gone.contains(remote);
    if (!local_deleted && !hub_deleted && !elsewhere.contains(folder)) continue;
    std::string name;
    if (const auto node = r.hub.find(remote); node != r.hub.end()) {
      if (const auto meta = ParseDict(node->second.meta)) name = StringOf(*meta, "name");
    }
    Profile* profile = ProfileOfFolder(folder);
    if (name.empty() && profile) {
      auto* manager = g_browser_process->profile_manager();
      if (auto* entry = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath()) : nullptr) name = base::UTF16ToUTF8(entry->GetLocalProfileName());
    }
    auto post = [](base::WeakPtr<MacSync> self, uint64_t id, std::string folder, std::string remote, bool hub_deleted, std::string name) {
      if (!self || !self->round_ || self->round_->id != id) return;
      const bool queued = DesktopSyncJoin::Get()->PostToReplica<ReleaseOutcome>(
          base::BindOnce(&ReleaseTask, folder, remote, hub_deleted),
          base::BindOnce([](base::WeakPtr<MacSync> self, uint64_t id, std::string folder, std::string remote, bool hub_deleted, std::string name, ReleaseOutcome out) {
            if (self) self->OnReleased(id, folder, remote, hub_deleted, name, out.ran && out.ok);
          }, self, id, folder, remote, hub_deleted, name));
      if (!queued) self->EndRound(id, true);
    };
    SetPhase(View::Phase::kSyncing);
    // The Profile the Hub deleted is kept apart, so its folder gets an id of its own BEFORE the kept-apart note is written (ReleaseTask), and the id is on disk before the note: a folder kept apart
    // with the Hub's old id would be published under it by the Hub this Mac may become (kept-apart folders are collected: owner decision D4), and would undo the deletion.
    auto give_own_id = [](decltype(post) post, base::WeakPtr<MacSync> self, uint64_t id, std::string folder, std::string remote, bool hub_deleted, std::string name, Profile* loaded) {
      if (!self || !self->round_ || self->round_->id != id) return;
      if (!loaded) {
        // The Profile could not be opened: nothing was let go of, and the next round tries again. After kMaxOwnIdLoadFailures failures for the same folder it is let go of as it is (the plain release,
        // no new id), so that a Profile that never opens cannot stall every round of this Mac for good. That is safe: the Hub keeps out of its collection any folder that holds an id on its deleted
        // list (FoldersHoldingDeletedIds), so the folder is never published under the deleted id.
        const int failures = ++self->own_id_load_failures_[folder];
        if (failures < kMaxOwnIdLoadFailures) {
          self->EndRound(id, true);
          return;
        }
        if (failures == kMaxOwnIdLoadFailures) {
          LOG(WARNING) << "mac sync: a Profile the Hub deleted could not be opened to give it an id of its own after " << failures << " tries; it is let go of as it is (the Hub keeps its folder out of its collection)";
        }
        post(self, id, folder, remote, hub_deleted, name);
        return;
      }
      PrefService* prefs = loaded->GetPrefs();
      if (phone_sync::ProfileSyncIdOf(prefs) == remote) prefs->SetString(kProfileSyncIdPref, base::Uuid::GenerateRandomV4().AsLowercaseString());
      prefs->CommitPendingWrite(base::BindOnce(post, self, id, folder, remote, hub_deleted, name));
    };
    if (hub_deleted && !local_deleted && profile) {
      give_own_id(post, weak_.GetWeakPtr(), id, folder, remote, hub_deleted, name, profile);
    } else if (hub_deleted && !local_deleted) {
      // A Profile that is not open is opened (no window) to give it the id: released as it is, it would keep the deleted id for good.
      auto* manager = g_browser_process->profile_manager();
      if (!manager) {
        EndRound(id, true);
        return true;
      }
      manager->LoadProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder)), /*incognito=*/false,
                                 base::BindOnce(give_own_id, post, weak_.GetWeakPtr(), id, folder, remote, hub_deleted, name));
    } else if (!hub_deleted) {
      // The person deleted it on this computer, or signed it in to another account: the library's Profile stays away from here, and "Add" in Settings brings it back. On disk before the link is let go of, so that a crash between the two cannot make it again.
      LibraryMemory memory = ReadLibraryMemory();
      memory.let_go.insert(remote);
      WriteLibraryMemory(memory);
      g_browser_process->local_state()->CommitPendingWrite(base::BindOnce(post, weak_.GetWeakPtr(), id, folder, remote, hub_deleted, name));
    } else {
      post(weak_.GetWeakPtr(), id, folder, remote, hub_deleted, name);
    }
    return true;
  }
  return false;
}

void MacSync::OnReleased(uint64_t id, std::string folder, std::string remote, bool hub_deleted, std::string name, bool ok) {
  if (!round_ || round_->id != id) return;
  if (!ok) {
    // What waits to be sent could not be sent (the Hub is not answering): nothing was let go of, and the next round tries again.
    EndRound(id, true);
    return;
  }
  Qa(base::DictValue().Set("event", "released").Set("hubDeleted", hub_deleted));
  own_id_load_failures_.erase(folder);
  links_.erase(std::remove_if(links_.begin(), links_.end(), [&](const std::pair<std::string, std::string>& link) { return link.first == folder && link.second == remote; }), links_.end());
  NoteLinksToIdService();
  view_.linked = !links_.empty();
  ProjectOtherComputers();  // an unlinked Profile shows no rows
  coverage_.Reset();
  if (hub_deleted) {
    AddNotice(ProfileDeletedOnHub(remote, name));
  } else if (!ProfileDeleted(folder) && cloud::CloudAccount::FoldersSignedInElsewhere(/*host=*/false).contains(folder)) {
    auto* manager = g_browser_process->profile_manager();
    const auto* entry = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder))) : nullptr;
    AddNotice(SyncEndedByAnotherAccount(remote, entry ? base::UTF16ToUTF8(entry->GetLocalProfileName()) : name));
  }
  requested_ = true;  // look again from the Hub as it is now
  not_before_ms_ = 0;
  EndRound(id, false);
}

// The person keeps being told until they dismiss it which Spaces went, and where their pages are (the Archive of the Profile's main Space: owner decision 2026-12-06).
void MacSync::TellSpacesGone(const mass_removal::SpacesGone& gone) {
  AddNotice(SpacesRemoved(gone.Text(view_.hub_name.empty() ? std::string("your " CRESCENT_HUB_COMPUTER) : view_.hub_name, &SpaceNameNow)));
}

void MacSync::AddNotice(Notice notice) {
  if (DesktopSyncJoin::Get()->view().hosted) {
    // The notices are written for a Hub; on Crescent Cloud the library is there.
    base::ReplaceSubstringsAfterOffset(&notice.text, 0, "your " CRESCENT_HUB_COMPUTER, "your first " CRESCENT_PEER);
    base::ReplaceSubstringsAfterOffset(&notice.text, 0, "your Hub", "Crescent Cloud");
  }
  view_.notices = ::crescent::mac_sync::AddNotice(view_.notices, std::move(notice));
  SaveNotices();
  Notify();
}

void MacSync::SaveNotices() {
  DesktopSyncJoin::Get()->PostToReplica<bool>(base::BindOnce(&NoticesTask, view_.notices), base::BindOnce([](bool) {}));
}

void MacSync::DismissNotice(const std::string& id) {
  view_.notices = DropNotice(view_.notices, id);
  SaveNotices();
  Notify();
}

void MacSync::AnswerHeld(mass_removal::Held shown, bool remove) {  // (by value: it may be one of view_.held)
  mass_removal::Answer(&answers_, shown, remove);
  view_.held.erase(std::remove_if(view_.held.begin(), view_.held.end(), [&](const mass_removal::Held& held) { return held.profile == shown.profile; }), view_.held.end());
  requested_ = true;  // a round that uses the answer, at once
  not_before_ms_ = 0;
  Notify();
  Tick();
}

void MacSync::AddHubProfile(const std::string& remote, base::WeakPtr<BrowserWindowInterface> window, bool own_window) {
  const auto offered = std::find_if(view_.addable.begin(), view_.addable.end(), [&](const View::HubProfile& p) { return p.id == remote; });
  if (offered == view_.addable.end() || std::find(pending_remotes_.begin(), pending_remotes_.end(), remote) != pending_remotes_.end()) return;
  if (LibraryMemory memory = ReadLibraryMemory(); memory.let_go.erase(remote) > 0) WriteLibraryMemory(memory);
  if (own_window && !window) own_window_remotes_.insert(remote);
  const std::string name = offered->name.empty() ? std::string("Hub Profile") : offered->name;
  pending_remotes_.push_back(remote);
  view_.addable.erase(offered);
  Notify();
  MakeProfileFor(remote, base::UTF8ToUTF16(name), window);
}

// ---------------------------------------------------------------- the whole library on every Mac --

LibraryMemory MacSync::ReadLibraryMemory() const {
  LibraryMemory memory;
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  const std::string vault = DesktopSyncJoin::Get()->view().vault;
  const base::DictValue* saved = local && !vault.empty() ? local->GetDict(kLibraryProfilesPref).FindDict(vault) : nullptr;
  if (!saved) return memory;
  const auto read = [saved](const char* key, std::set<std::string>* out) {
    const base::ListValue* list = saved->FindList(key);
    if (!list) return false;
    for (const base::Value& value : *list) {
      if (value.is_string()) out->insert(value.GetString());
    }
    return true;
  };
  memory.known = read("local", &memory.local_only);
  read("gone", &memory.let_go);
  return memory;
}

void MacSync::WriteLibraryMemory(const LibraryMemory& memory) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  const std::string vault = DesktopSyncJoin::Get()->view().vault;
  if (!local || vault.empty()) return;
  const auto list = [](const std::set<std::string>& values) {
    base::ListValue out;
    for (const std::string& value : values) out.Append(value);
    return out;
  };
  base::DictValue saved;
  if (memory.known) saved.Set("local", list(memory.local_only));
  if (!memory.let_go.empty()) saved.Set("gone", list(memory.let_go));
  base::DictValue all = local->GetDict(kLibraryProfilesPref).Clone();
  all.Set(vault, std::move(saved));
  local->SetDict(kLibraryProfilesPref, std::move(all));
}

MacSync::LibraryWork MacSync::LibraryWorkNow() {
  LibraryWork work;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager || !synced_accounts_known_) return work;
  const auto replica = DesktopSyncJoin::Get()->view();
  const int64_t now = NowMs();
  const auto rests = [&](const std::string& key) {
    const auto it = library_rests_.find(key);
    return it != library_rests_.end() && now < it->second.second;
  };
  // The Profiles of this browser that are the person's (an import's unfinished one is omitted and ephemeral), oldest first.
  std::vector<std::string> folders;
  std::set<std::string> managed;  // an organization's: never put in the person's library by itself
  for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
    if (entry->IsOmitted() || entry->IsEphemeral() || IsProfileDirectoryMarkedForDeletion(entry->GetPath())) continue;
    folders.push_back(entry->GetPath().BaseName().AsUTF8Unsafe());
    // (One that was just made may be about to get its window: it is looked at a little later.)
    if (library_seen_.insert(folders.back()).second && !library_rests_.contains(folders.back())) library_rests_[folders.back()] = {0, now + 5000};
    if (entry->UserAcceptedAccountManagement() || entry->GetIsManaged() == signin::Tribool::kTrue) managed.insert(folders.back());
  }
  std::sort(folders.begin(), folders.end(), [](const std::string& a, const std::string& b) { return a.size() != b.size() ? a.size() < b.size() : a < b; });
  const std::set<std::string> existing(folders.begin(), folders.end());
  std::set<std::string> ours, remotes;  // linked or waiting to be: the folders, and the Profiles of the library
  for (const auto& [folder, remote] : links_) {
    ours.insert(folder);
    remotes.insert(remote);
  }
  for (const auto& [folder, remote] : pull_pending_links_) {
    if (!existing.contains(folder)) continue;
    ours.insert(folder);
    remotes.insert(remote);
  }
  remotes.insert(pending_remotes_.begin(), pending_remotes_.end());
  std::set<std::string> held = ours;
  Profile* account_profile = SignedInProfile();
  cloud::CloudAccount* signed_in_account = account_profile ? cloud::CloudAccount::ForProfile(account_profile) : nullptr;
  held.insert(kept_folders_.begin(), kept_folders_.end());
  held.insert(pull_.kept_apart);
  held.merge(cloud::CloudAccount::FoldersSignedInElsewhere(/*host=*/false));  // (what was added there under another account goes nowhere by itself)
  for (const auto& [folder, remote] : relink_pairs_) held.insert(folder);
  for (const base::FilePath& path : cloud::CloudAccount::SignedInPaths()) {
    // (A Profile signed in to the account's own account is an ordinary Profile of the library, whichever the account's Profile is; one of another account is not the library's. The account's Profile itself is
    // linked by the first link: once another Profile is linked, it is an ordinary one too.)
    auto* account = ProfileOfFolder(path.BaseName().AsUTF8Unsafe()) ? cloud::CloudAccount::ForProfile(ProfileOfFolder(path.BaseName().AsUTF8Unsafe())) : nullptr;
    const bool same_account = account && signed_in_account && account->AccountId() == signed_in_account->AccountId();
    if (!same_account || (links_.empty() && account == signed_in_account)) held.insert(path.BaseName().AsUTF8Unsafe());
  }
  LibraryMemory memory = ReadLibraryMemory();
  if (replica.hosted && !memory.known) {
    std::set<std::string> unlinked;
    for (const std::string& folder : folders) {
      if (!held.contains(folder)) unlinked.insert(folder);
    }
    memory.known = true;
    memory.local_only = KeptToItself(replica.hosted_founder, unlinked);
    WriteLibraryMemory(memory);
  }
  held.merge(managed);
  for (const std::string& folder : folders) {
    if (HoldsAnotherAccounts(folder)) held.insert(folder);  // (never put into this account's library by itself)
  }
  for (const std::string& folder : folders) {
    if (rests(folder)) held.insert(folder);
  }
  std::vector<std::string> addable;
  std::set<std::string> remotes_held = pull_in_flight_;
  for (const View::HubProfile& profile : view_.addable) {
    addable.push_back(profile.id);
    if (rests(profile.id)) remotes_held.insert(profile.id);
  }
  for (const auto& [folder, remote] : relink_pairs_) remotes_held.insert(remote);
  if (first_pull::Running(pull_.state)) remotes_held.insert(pull_.expected.begin(), pull_.expected.end());  // (the first pull makes those itself)
  work.bring = ProfilesToBringIn(addable, remotes_held, memory, remotes.size());
  work.sync = ProfilesToSync(replica.hosted, folders, held, memory);
  for (const std::string& folder : folders) {
    if (rests(folder)) continue;
    Profile* profile = ProfileOfFolder(folder);
    if (WantsNeverShownWindow(ours.contains(folder), profile && (WindowOfProfile(profile) || IsEmptied(profile)), library_opened_.contains(folder))) work.window.push_back(folder);
  }
  return work;
}

void MacSync::KeepLibraryWhole() {
  EnsurePullLoaded();
  // What this Mac keeps to itself is decided at the first look after it is linked, not once it may act: a Profile made meanwhile is the library's.
  if (!library_decided_ && !links_.empty() && lists_known_ && !DesktopSyncJoin::Get()->view().vault.empty()) {
    LibraryWorkNow();
    library_decided_ = true;
  }
  LibraryMoment moment;
  moment.linked = !links_.empty();
  moment.lists_known = lists_known_;
  moment.up_to_date = view_.phase == View::Phase::kUpToDate;
  moment.round = round_ != nullptr || requested_;
  moment.paused = move_paused_;
  moment.pull_running = pull_.state == first_pull::State::kPending || holding_for_reveal_;  // (one that goes on in the background waits for windows itself: this makes them)
  moment.welcome_open = FirstRunFlowLive();
  moment.working = library_working_ && NowMs() - library_began_ms_ < 5 * 60 * 1000;  // (an answer that never comes holds this back for five minutes, not for good)
  if (!MayKeepLibraryWhole(moment) || DesktopSyncJoin::Get()->view().vault.empty()) return;
  if (LibraryWorkNow().empty()) return;
  library_working_ = true;
  library_began_ms_ = NowMs();
  // The folders' own files say which of them had a window before.
  std::set<std::string> folders;
  auto* manager = g_browser_process->profile_manager();
  for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) folders.insert(entry->GetPath().BaseName().AsUTF8Unsafe());
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
      base::BindOnce(
          [](base::FilePath user_data_dir, std::set<std::string> folders) {
            std::set<std::string> opened;
            for (const std::string& folder : folders) {
              if (HadAWindowOnDisk(user_data_dir.Append(base::FilePath::FromUTF8Unsafe(folder)))) opened.insert(folder);
            }
            return opened;
          },
          manager->user_data_dir(), std::move(folders)),
      base::BindOnce(&MacSync::OnLibraryLook, weak_.GetWeakPtr(), pairing_generation_));
}

void MacSync::LoadForLibrary(const std::string& folder, base::OnceCallback<void(Profile*)> then) {
  auto* manager = g_browser_process->profile_manager();
  manager->LoadProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder)), /*incognito=*/false, std::move(then));  // (answers null itself for one that is gone)
}

// A window that nobody sees, through which the Profile is read and filled.
bool MacSync::PrepareLibraryWindow(Profile* profile) {
  if (WindowOfProfile(profile)) return true;
  if (crescent::ProfileIsRestoring(profile) || !NeverShownWindowAllowed(profile) || !CreateNeverShownWindow(profile)) return false;
  Qa(base::DictValue().Set("event", "library-window").Set("folder", FolderOf(profile)));
  return true;
}

void MacSync::OnLibraryLook(uint64_t pairing, std::set<std::string> opened) {
  if (pairing != pairing_generation_) return;  // (PairingClosed ended the step)
  library_opened_.merge(opened);
  const LibraryWork work = LibraryWorkNow();
  if (work.empty() || !g_browser_process || !g_browser_process->profile_manager()) {
    library_working_ = false;
    return;
  }
  if (!work.bring.empty()) {
    const std::string remote = work.bring.front();
    Qa(base::DictValue().Set("event", "library-bring").Set("profile", remote));
    AddHubProfile(remote, nullptr);
    LibraryStepDone(remote, true);
    return;
  }
  const bool sync_it = work.window.empty();
  const std::string folder = sync_it ? work.sync.front() : work.window.front();
  LoadForLibrary(folder, base::BindOnce(
      [](base::WeakPtr<MacSync> self, uint64_t pairing, std::string folder, bool sync_it, Profile* profile) {
        if (!self || self->pairing_generation_ != pairing) return;
        const bool ready = profile && (self->library_opened_.contains(folder) || self->PrepareLibraryWindow(profile));
        Profile* signed_in = self->SignedInProfile();
        auto* account = ready && sync_it && signed_in ? cloud::CloudAccount::ForProfile(signed_in) : nullptr;
        if (!sync_it || !account) {
          self->LibraryStepDone(folder, ready && !sync_it);
          return;
        }
        if (auto* own = cloud::CloudAccount::ForProfile(profile); own && own->View().kind == cloud::AccountView::Kind::kLoading) {
          // Just opened: whether it is signed in to an account of its own is still being read (asked for here: with no window nobody else does). Again in a moment, and no failure.
          own->Refresh();
          self->library_working_ = false;
          self->library_rests_[folder] = {0, NowMs() + 1000};
          return;
        }
        account->AddHostedProfile(profile, base::BindOnce(
            [](base::WeakPtr<MacSync> self, uint64_t pairing, std::string folder, std::string answer) {
              if (!self || self->pairing_generation_ != pairing) return;
              self->Qa(base::DictValue().Set("event", "library-sync").Set("folder", folder).Set("answer", answer));
              self->LibraryStepDone(folder, answer == "profileLinked" || answer == "profileQueued");
            },
            self, pairing, folder));
      },
      weak_.GetWeakPtr(), pairing, folder, sync_it));
}

void MacSync::LibraryStepDone(const std::string& key, bool ok) {
  library_working_ = false;
  if (ok) {
    library_rests_[key] = {0, NowMs() + LibraryRestMs(0)};  // (the round shows it as done; one that does not is asked for again later, not at once)
    requested_ = true;  // what it holds is read and sent, or brought in, and the next step follows that round
    not_before_ms_ = 0;
    Tick();
    return;
  }
  auto& [failures, until] = library_rests_[key];
  until = NowMs() + LibraryRestMs(++failures);
}

// The folder of this browser that is the Hub Profile `remote`'s already, "" when none is (blocking): one that holds its id (left unlinked, e.g. by a move of the Hub before #274's fix; found on two real Macs,
// 2026-12-08: "Created later" was made twice on the Mac that had it), or one that was claimed for it just before a crash (its marker) and has no other id.
static std::string FolderHolding(base::FilePath user_data_dir, std::set<std::string> folders, std::string remote) {
  const auto [owners, ids] = ReadReservationOwners(user_data_dir, folders);
  for (const auto& [folder, id] : ids) {
    if (id == remote) return folder;
  }
  for (const auto& [folder, owner] : owners) {
    if (owner == remote && !ids.contains(folder)) return folder;
  }
  return std::string();
}

void MacSync::MakeProfileFor(const std::string& remote, const std::u16string& name, base::WeakPtr<BrowserWindowInterface> window) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return;
  adding_[remote] = pairing_generation_;
  pull_in_flight_.insert(remote);  // until its mapping is saved (OnNewProfile): the first pull never makes a Hub Profile's Profile twice
  std::set<std::string> folders;
  for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
    const std::string folder = entry->GetPath().BaseName().AsUTF8Unsafe();
    if (!entry->IsOmitted() && !entry->IsEphemeral() && !IsProfileDirectoryMarkedForDeletion(entry->GetPath()) && !LinkedFolders().contains(folder)) folders.insert(folder);
  }
  // What this pairing asked for is not finished under another one: its replica would take a link to a Profile of the library that was left.
  base::OnceCallback<void(Profile*)> made = base::BindOnce(
      [](base::WeakPtr<MacSync> self, uint64_t pairing, std::string remote, std::u16string name, base::WeakPtr<BrowserWindowInterface> window, Profile* profile) {
        if (!self) return;
        if (self->pairing_generation_ == pairing) self->OnNewProfile(remote, name, window, /*open_window_if_none=*/false, profile);
        else self->Dropped(remote, pairing);
      },
      weak_.GetWeakPtr(), pairing_generation_, remote, name, window);
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE}, base::BindOnce(&FolderHolding, manager->user_data_dir(), std::move(folders), remote),
                                               base::BindOnce(&MacSync::OnFolderHolding, weak_.GetWeakPtr(), pairing_generation_, remote, name, std::move(made)));
}

void MacSync::OnFolderHolding(uint64_t pairing, std::string remote, std::u16string name, base::OnceCallback<void(Profile*)> made, std::string folder) {
  if (pairing != pairing_generation_) {
    Dropped(remote, pairing);
    return;
  }
  if (!folder.empty()) {
    cloud::CloudAccount::TakenIntoLibrary(folder);  // (it is put in the library now, by the person or by the first pull: what it was signed in to before counts no more)
    LoadForLibrary(folder, std::move(made));  // it IS that Profile: linked as a first link is (a union), and no second one is made beside it
    return;
  }
  // In a folder claimed for it first (its marker names the Hub Profile), so that a crash before its mapping is saved leaves a Profile that is found again, not one nobody knows.
  ReserveFolder(remote, first_pull::kReserveAttempts, base::BindOnce([](base::WeakPtr<MacSync> self, uint64_t pairing, std::u16string name, base::OnceCallback<void(Profile*)> made, base::FilePath path) {
    if (!self) return;
    if (path.empty() || self->pairing_generation_ != pairing) std::move(made).Run(nullptr);
    else self->CreateInFolder(path, name, std::move(made));
  }, weak_.GetWeakPtr(), pairing, name, std::move(made)));
}

// As ProfileManager::CreateMultiProfileAsync makes one, in the folder that was reserved: its storage entry first, then the Profile.
void MacSync::CreateInFolder(const base::FilePath& path, const std::u16string& name, base::OnceCallback<void(Profile*)> done) {
  auto* manager = g_browser_process->profile_manager();
  ProfileAttributesInitParams init;
  init.profile_path = path;
  init.profile_name = name;
  init.icon_index = profiles::GetPlaceholderAvatarIndex();
  init.is_ephemeral = false;
  init.is_omitted = false;
  manager->GetProfileAttributesStorage().AddProfile(std::move(init));
  manager->CreateProfileAsync(path, std::move(done));
}

// What an earlier pairing asked for ended with nothing made. Not when this pairing has asked for the same Profile since: that request is its own.
void MacSync::Dropped(const std::string& remote, uint64_t pairing) {
  if (const auto asked = adding_.find(remote); asked == adding_.end() || asked->second != pairing) return;
  adding_.erase(remote);
  pull_in_flight_.erase(remote);
  NotMade(remote);
}

// No Profile was made or mapped for `remote`: it is offered again. (A Profile the first pull is to make stays with it while it runs: its own record says what is still to be made.)
void MacSync::NotMade(const std::string& remote) {
  if (!first_pull::Running(pull_.state) || !std::ranges::contains(pull_.expected, remote)) std::erase(pending_remotes_, remote);
}

void MacSync::QaStop() {
  // The manual QA enrollment's own Stop (it has no account). A signed-in Mac cannot stop (mac_sync_policy.h: "Leaving the Hub"): its way out is signing out of the account.
  if (!DesktopSyncJoin::QaEnabled()) return;
  Qa(base::DictValue().Set("event", "stop").Set("stopped", true));
  qa_stopped_ = true;
  other_feed_->Clear();
  // A round that was under way ends here: what it was about to apply or send does not happen, and its late answers find no round to belong to.
  if (round_) EndRound(round_->id, false);
  view_.unplaced.clear();
  unplaced_rounds_.clear();
  SetPhase(View::Phase::kOff);
}

void MacSync::PauseForMove(bool pause) {
  if (move_paused_ == pause) return;
  move_paused_ = pause;
  if (!pause) {
    requested_ = true;  // a round at once: what the person did while it rested goes out
    not_before_ms_ = 0;
  }
  Notify();
}

void MacSync::NoteLinksToIdService() {
  phone_sync::NoteHubLinks(std::map<std::string, std::string>(links_.begin(), links_.end()));
}

void MacSync::PairingClosed() {
  library_working_ = false;
  library_decided_ = false;
  library_rests_.clear();
  sent_profiles_.clear();
  held_profiles_.clear();
  library_keys_.clear();
  sent_library_keys_.clear();
  ++pairing_generation_;  // a read still under way was asked of the pairing that is gone: OnRead refuses it
  RemovalLedger::Get()->Unbind();  // (removals.json is of that pairing's vault)
  HubRediscovery::Get()->PairingClosed();  // (a look for the Hub of the pairing that closed ends with it)
  other_feed_->Clear();   // the others' tabs of a pairing that is closed are never shown, opened or copied
  other_vault_.clear();
  if (round_) EndRound(round_->id, false);
  StopHostedWatch();  // (after the round: ending it must not queue a tick for the socket that goes)
}

void MacSync::PairingRetired() {
  PairingClosed();
  links_.clear();
  phone_sync::NoteHubLinks(std::nullopt);  // (no pairing: what was linked is not known)
  ids_cache_ = phone_sync::NodeIds();
  ids_read_ = false;
  other_feed_->Clear();
  other_vault_.clear();
  choice_ = Choice::kNone;
  choice_window_.reset();
  gate_ = phone_sync::PublishGate();
  coverage_.Reset();
  local_change_ready_ = send_owed_ = requested_ = merge_actor_pending_ = false;
  hub_mac_known_absent_ = false;
  forget_done_ = false;
  close_done_.clear();
  unplaced_rounds_.clear();
  answers_ = mass_removal::Answers();
  refused_until_.clear();
  refused_name_.clear();
  pending_remotes_.clear();
  kept_folders_.clear();
  // The first pull belonged to the pairing that ended: the next one begins its own. (A person who signs in again after being removed gets a new snapshot and the pull screen again.)
  pull_ = first_pull::Record();
  pull_loaded_ = true;
  pull_dismissed_ = false;
  startup_owed_ = false;
  pull_verified_.clear();
  marker_post_ = first_pull::MarkerPost();
  kept_noted_ = kept_noting_ = prefs_unverified_ = done_unsaved_ = done_saving_ = false;
  pull_saves_ = 0;
  window_blocked_.clear();
  reveal_owed_ = false;
  pull_progress_ = first_pull::Progress();
  holding_for_reveal_ = false;
  queue_ = first_pull::Queue();
  waiting_.clear();
  waiting_loading_.clear();
  pull_marker_read_.clear();
  pull_marker_owner_.clear();
  pull_folder_id_.clear();
  live_hub_profiles_.clear();
  lists_known_ = false;
  relink_pairs_.clear();
  pull_marker_reading_ = false;
  pull_loading_.clear();
  pull_pending_links_.clear();
  pull_in_flight_.clear();
  pull_names_.clear();
  pull_covered_.clear();
  pull_have_.clear();
  pull_total_.clear();
  pull_actions_left_ = 0;
  pull_dropping_.clear();
  reveal_refused_ = false;
  queue_saved_ = 0;
  // The deferred launches belonged to the pairing that ended too: gone from memory (above) AND from Local State, so that a later start does not open pages that were asked for before the sign-out.
  if (auto* local = g_browser_process ? g_browser_process->local_state() : nullptr) {
    local->ClearPref(kFirstPullPref);
    local->ClearPref(kFirstPullWaitingPref);
  }
  notices_loaded_ = false;  // (the notices are read again from the next pairing's own folder)
  failures_ = 0;
  not_before_ms_ = 0;
  last_pull_ms_ = -1;
  view_ = View();
  Notify();
}

void MacSync::QaConnect() {
  if (!DesktopSyncJoin::QaEnabled()) return;
  qa_stopped_ = false;
  requested_ = true;
  not_before_ms_ = 0;
  Tick();
}

ProfileAccountLine MacSync::AccountLineFor(Profile* profile) const {
  if (!profile) return ProfileAccountLine::kOwn;
  // (The manual QA enrollment has no account: a linked Profile is the only one that is not on its own.)
  if (DesktopSyncJoin::QaEnabled()) return IsLinkedProfile(profile) ? ProfileAccountLine::kThroughMacAccount : ProfileAccountLine::kOwn;
  Profile* signed_in = SignedInProfile();
  auto* account = signed_in && signed_in != profile ? cloud::CloudAccount::ForProfile(signed_in) : nullptr;
  if (!account || account->View().kind != cloud::AccountView::Kind::kSignedIn) return ProfileAccountLine::kOwn;
  SignedOutProfileFacts facts;
  facts.regular = profile->IsRegularProfile();
  facts.another_profile_signed_in = true;
  facts.hub_mac = account->IsOnboardingHost();
  facts.joined_mac = !facts.hub_mac && (account->HasAccountReplica() || account->SavedReplicaOwner() == cloud::ReplicaOwner::kThisAccount);
  facts.linked = IsLinkedProfile(profile);
  facts.kept_from_hub = facts.hub_mac && phone_sync::PhoneSync::Get()->KeptFromHub(FolderOf(profile));
  return AccountLineOf(facts);
}

bool MacSync::IsLinkedProfile(Profile* profile) const {
  return profile && LinkedFolders().contains(FolderOf(profile));
}

// ---------------------------------------------------------------- linking --

void MacSync::DoLinkStep(uint64_t id) {
  if (EndForSpaceMove(id)) return;  // (a link gives the Profile another id, and the move has written down the one it has)
  Round& r = *round_;
  const std::set<std::string> linked = LinkedFolders();
  Profile* profile = nullptr;
  std::string remote;
  // A Profile made for the Hub's library comes first, once it can be read; else the Profile the account is signed in on, which is linked to the Hub Mac's own Profile.
  std::vector<std::string> waiting, waiting_folders;
  // A pending entry for a Hub Profile the first pull claims is linked (an approved merge) only when its folder is ours by the reservation marker that was read; a stale or foreign one is skipped.
  const first_pull::CreationFacts pull_facts = CreationFactsNow();
  const std::set<std::string> elsewhere = cloud::CloudAccount::FoldersSignedInElsewhere(/*host=*/false);  // (these are linked only when the person says so)
  decltype(r.pending) pending;
  for (const auto& link : r.pending) {
    if (elsewhere.contains(link.first)) continue;
    if (first_pull::PendingLinkMayRun(pull_, pull_facts, link.second, link.first)) pending.push_back(link);
  }
  for (const auto& [folder, hub_profile] : pending) {
    if (linked.contains(folder)) continue;
    // Deleted on the Hub before it was linked: it waits, in case that is taken back, and never holds back what is linked.
    if (const auto node = r.hub.find(hub_profile); !linked.empty() && (node == r.hub.end() || node->second.parent != "root")) continue;
    Profile* made = ProfileOfFolder(folder);
    // A Profile on the pending list that has no id of its own (made by a build that did not give it one, or its id was not written before a quit) gets the Hub Profile's now, before it is read.
    if (made) GiveHubIdToPending(made, hub_profile);
    if (!made) {
      // A Profile that exists but is not open (a rejoin's old Profile, or one made earlier): it is linked when a window of it can be read, and says so meanwhile. One that was deleted is skipped.
      auto* manager = g_browser_process->profile_manager();
      const base::FilePath path = manager ? manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder)) : base::FilePath();
      auto* entry = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path) : nullptr;
      if (entry && !IsProfileDirectoryMarkedForDeletion(path)) {
        waiting.push_back(base::UTF16ToUTF8(entry->GetLocalProfileName()));
        waiting_folders.push_back(folder);
      }
      continue;
    }
    if (!ProfileReadable(made)) {
      // No window of it is open yet: it waits ("Opens with your Hub's library") and never holds back what is already linked.
      auto* manager = g_browser_process->profile_manager();
      if (auto* entry = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(made->GetPath()) : nullptr) {
        waiting.push_back(base::UTF16ToUTF8(entry->GetLocalProfileName()));
        waiting_folders.push_back(folder);
      }
      continue;
    }
    profile = made;
    remote = hub_profile;
    r.pending_link_folder = folder;
    break;
  }
  if (waiting != view_.waiting_profiles || waiting_folders != view_.waiting_folders) {
    view_.waiting_profiles = std::move(waiting);
    view_.waiting_folders = std::move(waiting_folders);
    Notify();
  }
  bool via_pending = profile != nullptr;
  if (!profile) {
    Profile* signed_in = SignedInProfile();
    // A Hub Profile that another Profile is waiting to be linked to (a rejoin's old pair) is spoken for: this one is not asked about it, so that two Profiles never take the same Hub Profile.
    bool spoken_for = false;
    for (const auto& [pending_folder, pending_remote] : pending) spoken_for = spoken_for || (pending_remote == r.hub_profile && signed_in && pending_folder != FolderOf(signed_in) && !linked.contains(pending_folder));
    // One that was signed in to another account since it was in a library here is asked about, as one with a library of its own is, and only while nothing else is linked (else it has its row in Settings).
    const bool ask = signed_in && elsewhere.contains(FolderOf(signed_in));
    if (signed_in && !spoken_for && !(ask && !linked.empty()) && !linked.contains(FolderOf(signed_in)) && std::find(r.kept.begin(), r.kept.end(), FolderOf(signed_in)) == r.kept.end() && pull_.kept_apart != FolderOf(signed_in)) {
      // A rejoin's signed-in Profile belongs to the Hub Profile its own id names (or its pair is on a list that links it): it is never offered a merge into the Hub Mac's own Profile.
      const std::string folder = FolderOf(signed_in);
      // The Hub Profiles that another folder has or waits for (linked, or on its pending pair or rejoin pair) are not taken by this one; its own rejoin pairs hold it back only while their Hub Profile is live.
      bool on_pending = false;
      std::set<std::string> taken_remotes, own_rejoin_remotes;
      for (const auto& [linked_folder, linked_remote] : links_) taken_remotes.insert(linked_remote);
      for (const auto& [pending_folder, pending_remote] : r.pending) on_pending = on_pending || pending_folder == folder;
      // (Only pairs whose folder still exists take a Hub Profile: a pair whose folder is gone is never linked.)
      taken_remotes.merge(RemotesTakenByPairs(r.pending, folder, pull_facts.existing_folders));
      taken_remotes.merge(RemotesTakenByPairs(r.relink_pairs, folder, pull_facts.existing_folders));
      // (The pull's own claim on the Hub Mac's own Profile: a Profile being made, reserved or mapped for it is a Profile that will be linked to it.)
      if (pull_.mapped.contains(r.hub_profile) || pull_.reserved.contains(r.hub_profile) || pull_in_flight_.contains(r.hub_profile)) taken_remotes.insert(r.hub_profile);
      for (const auto& [pair_folder, pair_remote] : r.relink_pairs) {
        if (pair_folder == folder) own_rejoin_remotes.insert(pair_remote);
      }
      const SignedInTarget target = SignedInTargetOf(phone_sync::ProfileSyncIdOf(signed_in->GetPrefs()), r.hub_profile, live_hub_profiles_, taken_remotes, on_pending, own_rejoin_remotes);
      if (target.kind != SignedInTarget::Kind::kWait) {
        profile = signed_in;
        remote = target.remote;
        via_pending = target.kind == SignedInTarget::Kind::kItsOwnId && !ask;
      }
    }
  }
  if (!profile) {
    if (linked.empty()) {
      view_.profile_name.clear();
      if (hub_mac_known_absent_ && pending.empty() && !SignedInProfile()) SetPhase(View::Phase::kWaiting);
      EndRound(id, false);
      return;
    }
    ApplyStep(id);
    return;
  }
  // The first pull of a Mac that joins a Hub begins HERE, before anything is linked or made: the relationship (which Profile is to be linked to the Hub's own) and the screen state are saved, the
  // Hub snapshot is taken, and the joining Profile gets its hidden window, because a Profile with no window cannot be read, and one that cannot be read cannot be linked (Welcome has no window).
  if (!BeginJoinBeforeLink(id, profile, remote)) return;
  const ProfileFacts facts = FactsOf(profile);
  const bool readable = facts.may_be_published && facts.registry_valid && facts.pins_known;
  auto* manager = g_browser_process->profile_manager();
  if (auto* entry = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath()) : nullptr) {
    view_.profile_name = base::UTF16ToUTF8(entry->GetLocalProfileName());
  }
  const bool starter = IsStarterProfile(facts);
  view_.own_spaces = static_cast<int>(facts.spaces);
  view_.own_pins = static_cast<int>(facts.pins + facts.favorites);
  // The Hub Profile it would be linked to must be live on the Hub.
  const bool hub_has_profile = IsLiveHubProfile(r.hub, remote);
  const bool another = !starter && profile == SignedInProfile() && HoldsAnotherAccounts(FolderOf(profile));
  const Choice choice = via_pending && !another ? Choice::kMerge : choice_;
  const LinkStep step = NextLinkStep(/*already_linked=*/false, hub_mac_known_absent_ && !via_pending, !remote.empty() && (via_pending || !hub_mac_known_absent_), readable, starter || (via_pending && !another),
                                     HasOwnLibrary(facts), choice, another);
  if (via_pending) {
    Qa(base::DictValue().Set("event", "link-decide").Set("step", static_cast<int>(step)).Set("starter", starter).Set("readable", readable).Set("spaces", static_cast<int>(facts.spaces))
           .Set("folders", static_cast<int>(facts.folders)).Set("pins", static_cast<int>(facts.pins)).Set("hubHasProfile", hub_has_profile));
  }
  // The Hub Profile this one would be linked to (or kept apart from) is not on the Hub (it was deleted there, or purged): there is nothing to merge into, so nothing is asked.
  if (!hub_has_profile && !remote.empty() && !via_pending && (step == LinkStep::kAsk || step == LinkStep::kKeepApart)) {
    SetPhase(View::Phase::kError, "PROFILE_MISSING");
    EndRound(id, false);
    return;
  }
  switch (step) {
    case LinkStep::kNothing:
      ApplyStep(id);
      return;
    case LinkStep::kWaitForHubMac:
      SetPhase(View::Phase::kWaiting);
      EndRound(id, false);
      return;
    case LinkStep::kUpdateHubMac:
      SetPhase(View::Phase::kUpdateHub);
      EndRound(id, false);
      return;
    case LinkStep::kWaitForProfile:
      SetPhase(View::Phase::kNeedsWindow);
      EndRound(id, false);
      return;
    case LinkStep::kAsk:
      SetPhase(View::Phase::kChoose);
      EndRound(id, false);
      return;
    case LinkStep::kKeepApart:
      KeepApart(id);
      return;
    case LinkStep::kLinkNow:
      break;
  }
  if (elsewhere.contains(FolderOf(profile))) cloud::CloudAccount::TakenIntoLibrary(FolderOf(profile));  // (the person chose to put it in the library, or there is nothing in it)
  if (!hub_has_profile) {
    SetPhase(View::Phase::kError, "PROFILE_MISSING");
    EndRound(id, false);
    return;
  }
  // The Profile must be readable now (a window open), or nothing of it can be told apart from what the Hub has.
  const std::string folder = FolderOf(profile);
  const std::set<std::string> only = {folder};
  PrefService* prefs = profile->GetPrefs();
  const std::string old_id = phone_sync::ProfileSyncIdOf(prefs);
  if (old_id.empty()) {
    // The Profile's id is not settled yet (profile_id_service.h): nothing is linked until it is, and the next round looks again.
    SetPhase(View::Phase::kLinking);
    EndRound(id, false);
    requested_ = true;
    not_before_ms_ = NowMs() + 1000;
    return;
  }
  {
    const sync::PublishSnapshot dry = phone_sync::LookPublishSnapshot(nullptr, &r.ids, &only, nullptr);
    if (!dry.covered.contains(old_id)) {
      SetPhase(View::Phase::kNeedsWindow);
      EndRound(id, false);
      return;
    }
  }
  // B5: a merge sets the names and addresses of what both Macs have under one id to the Hub's, so a Profile with a library of its own is saved to a file first, which the person can go back to.
  // Nothing is linked until that file is on disk.
  if (!starter && !r.export_done) {
    BrowserWindowInterface* window = WindowOfProfile(profile);
    if (!window) {
      SetPhase(View::Phase::kNeedsWindow);
      EndRound(id, false);
      return;
    }
    const ExportAttempt attempt = BuildCrescentExportText(window);
    if (!attempt.text) {
      if (attempt.archive_loading) {
        SetPhase(View::Phase::kLinking);
        EndRound(id, false);  // closed tabs are still loading: the next look tries again
        return;
      }
      SetPhase(View::Phase::kError, "EXPORT_FAILED:" + attempt.why);
      EndRound(id, false);
      return;
    }
    SetPhase(View::Phase::kLinking);
    const base::FilePath file = ExportFileFor(profile);
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
        base::BindOnce([](base::FilePath file, std::string text) { return base::ImportantFileWriter::WriteFileAtomically(file, text, "CrescentExportBeforeJoin"); }, file, *attempt.text),
        base::BindOnce(
            [](base::WeakPtr<MacSync> self, uint64_t id, std::string folder, std::string file, bool ok) {
              if (!self || !self->round_ || self->round_->id != id) return;
              if (!ok) {
                self->SetPhase(View::Phase::kError, "EXPORT_FAILED:NOT_SAVED");  // nothing is linked: the person has no file to go back to
                self->EndRound(id, true);
                return;
              }
              self->round_->export_done = true;
              self->AddNotice({"export-before-merge:" + folder,
                               "Before this " CRESCENT_COMPUTER " joined your Hub, its Spaces and pins were saved to " + file + ". To bring them back, use Settings > Profiles > Import from Browser, source Crescent."});
              self->DoLinkStep(id);
            },
            weak_.GetWeakPtr(), id, FolderOf(profile), file.AsUTF8Unsafe()));
    return;
  }
  SetPhase(View::Phase::kLinking);
  // The Profile takes the Hub Profile's id, so that both Macs name every Space, folder and pin the same way. What it had is kept: if the link does not complete the id goes back (RollBackLinkId),
  // so that two Profiles here never hold the Hub Profile's id.
  r.link_folder = FolderOf(profile);
  r.link_old_id = old_id;
  r.link_remote = remote;
  // Whose library is about to come into this Profile is written down first; it goes again if the link does not complete and nothing was written for the folder before.
  r.link_noted = !SyncedFor(r.link_folder);
  NoteSynced(r.link_folder);
  if (old_id != remote) prefs->SetString(kProfileSyncIdPref, remote);
  // A Hub Profile with no Space (its last one was deleted on another computer) stays with none: the starter's own first Space is a stand-in that is not sent (StarterSpaceIsStandIn).
  bool hub_has_a_space = false;
  // (a pristine Home an older build made up is not a Space: sync::IsHubSpaceOf is the applier's rule)
  for (const auto& [node_id, node] : r.hub) hub_has_a_space = hub_has_a_space || sync::IsHubSpaceOf(node_id, remote, r.hub);
  const bool stand_in = StarterSpaceIsStandIn(starter, hub_has_a_space, facts.spaces, facts.pins, facts.folders);
  if (starter && facts.spaces == 0) GiveFirstSpace(profile, stand_in);
  else if (stand_in) MarkStarterSpaceStandIn(profile);
  if (starter) {
    // The starter Space is the Hub Profile's first Space: the same node, so that the pages open in it stay where they are and the Hub gets no extra Space.
    // (never one the record has: see BindStandIns)
    const sync::Published published = sync::Published::Parse(r.record);
    const std::string first_hub_space = phone_sync::FirstHubSpace(remote, r.hub, [&](const std::string& space) { return phone_sync::HasLiveEntry(published, space) || HeldByAnother(r.ids, FolderOf(profile), space); });
    if (!first_hub_space.empty()) {
      const sync::PublishSnapshot with_new_id = phone_sync::LookPublishSnapshot(nullptr, &r.ids, &only, nullptr);
      for (const sync::PublishNode& node : with_new_id.nodes) {
        if (node.type == "space" && node.parent == remote && node.id.rfind(remote + "_", 0) == 0) {
          const std::string raw = node.id.substr(remote.size() + 1);
          r.ids.Keep(remote, raw, first_hub_space);
          base::DictValue stored = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).Clone();
          if (SetSpaceHubId(stored, raw, first_hub_space)) profile->GetPrefs()->SetDict(kWorkspaceRegistryPref, std::move(stored));  // (kept in the Space's own record too: ids.json lost does not double it)
          break;
        }
      }
    }
  }
  sync::PublishSnapshot snapshot = phone_sync::LookPublishSnapshot(nullptr, &r.ids, &only, nullptr);
  // What this Mac calls the Profile now, kept in the record: a rename made before the first round (an import into it) is then this Mac's own, and is sent (publisher.h: linked_name).
  std::string own_name;
  for (const sync::PublishNode& node : snapshot.nodes) if (node.type == "profile" && node.id == remote) own_name = node.name;
  sync::MatchProfileText(&snapshot, r.hub, {remote});
  const sync::LinkResult baseline = sync::LinkBaseline(r.record, remote, snapshot, r.hub, own_name.empty() ? nullptr : &own_name, &r.evidence);
  if (!baseline.error.empty()) {
    SetPhase(View::Phase::kError, baseline.error);
    EndRound(id, false);
    return;
  }
  Qa(base::DictValue().Set("event", "link").Set("starter", starter).Set("seeded", static_cast<int>(baseline.seeded)).Set("spaces", static_cast<int>(facts.spaces)));
  // ids, then the Profile's prefs, then the record and the link itself.
  const bool ids_changed = r.ids.revision() != r.ids_revision;
  auto after_ids = [](base::WeakPtr<MacSync> self, uint64_t id, std::string record, std::string folder, std::string remote, std::string pending_folder, base::WeakPtr<Profile> profile, bool ids_ok) {
    if (!self || !self->round_ || self->round_->id != id) return;
    if (!profile || !ids_ok) {
      self->RollBackLinkId();
      self->SetPhase(View::Phase::kError, "LINK_FAILED");
      self->EndRound(id, true);
      return;
    }
    base::WeakPtr<MacSync> weak = self;
    auto commit = base::BindOnce(
        [](base::WeakPtr<MacSync> self, uint64_t id, std::string record, std::string folder, std::string remote, std::string pending_folder) {
          if (!self || !self->round_ || self->round_->id != id) return;
          const bool queued = DesktopSyncJoin::Get()->PostToReplica<bool>(
              base::BindOnce(&LinkTask, std::move(record), std::move(folder), std::move(remote), std::move(pending_folder)),
              base::BindOnce(&MacSync::OnLinkTaskDone, self, id));
          if (!queued) self->FinishLink(id, false);
          else self->round_->link_task_asked = true;
        },
        weak, id, std::move(record), std::move(folder), std::move(remote), std::move(pending_folder));
    auto both = base::BarrierClosure(2, std::move(commit));  // the Profile's id, and whose library it takes
    profile->GetPrefs()->CommitPendingWrite(both);
    if (auto* local = g_browser_process ? g_browser_process->local_state() : nullptr) local->CommitPendingWrite(both);
    else both.Run();
  };
  auto next = base::BindOnce(after_ids, weak_.GetWeakPtr(), id, baseline.record, folder, remote, r.pending_link_folder, profile->GetWeakPtr());
  if (ids_changed) {
    const std::string ids_text = r.ids.Serialize();
    r.ids_revision = r.ids.revision();
    if (!DesktopSyncJoin::Get()->PostToReplica<bool>(base::BindOnce(&WriteIdsTask, ids_text), std::move(next))) EndRound(id, true);
  } else {
    std::move(next).Run(true);
  }
}

void MacSync::RollBackLinkId() {
  if (!round_ || round_->link_folder.empty()) return;
  Profile* profile = ProfileOfFolder(round_->link_folder);
  // (A Profile that held the Hub Profile's id before the link, a pending one, keeps it: RestoresLinkId.)
  if (profile && RestoresLinkId(phone_sync::ProfileSyncIdOf(profile->GetPrefs()), round_->link_old_id, round_->link_remote)) {
    profile->GetPrefs()->SetString(kProfileSyncIdPref, round_->link_old_id);
  }
  if (round_->link_noted) ForgetSynced(round_->link_folder);
}

// What the Profile's id is restored to for a link whose round is gone: only when it still holds the Hub Profile's id (a person's later change of it is theirs).
void MacSync::CutLinkShort() {
  if (!round_ || round_->link_folder.empty()) return;
  switch (LinkCutShort(round_->link_old_id != round_->link_remote, round_->link_settled, round_->link_task_asked)) {
    case LinkCancel::kNothingToUndo:
      return;
    case LinkCancel::kRestoreNow:
      RollBackLinkId();
      return;
    case LinkCancel::kRestoreByResult:
      cut_links_.push_back({round_->id, round_->link_folder, round_->link_old_id, round_->link_remote});
      return;
  }
}

// The replica's link task answered. A task cancelled with its pairing answers false and a finished one true; a round that is gone leaves the answer to decide the Profile's id.
void MacSync::OnLinkTaskDone(uint64_t id, bool made) {
  if (round_ && round_->id == id) {
    FinishLink(id, made);
    return;
  }
  const auto cut = std::find_if(cut_links_.begin(), cut_links_.end(), [&](const CutLink& link) { return link.round == id; });
  if (cut == cut_links_.end()) return;
  const CutLink link = *cut;
  cut_links_.erase(cut);
  if (!RestoreIdAfterLinkTask(made)) return;
  Profile* profile = ProfileOfFolder(link.folder);
  if (profile && RestoresLinkId(phone_sync::ProfileSyncIdOf(profile->GetPrefs()), link.old_id, link.remote)) profile->GetPrefs()->SetString(kProfileSyncIdPref, link.old_id);
}

void MacSync::FinishLink(uint64_t id, bool ok) {
  if (!round_ || round_->id != id) return;
  round_->link_settled = true;
  if (!ok) {
    RollBackLinkId();  // the link was not made: the Profile has its own id again, and a later Keep cannot leave two Profiles with the Hub's
    SetPhase(View::Phase::kError, "LINK_FAILED");
    EndRound(id, true);
    return;
  }
  NoteSynced(round_->link_folder);
  // (The Hub's other Profiles were planned when the pull began, before this link: ReconcilePull makes them once the Hub's own Profile is linked, one reserved folder each.)
  merge_actor_pending_ = true;  // the first send after a link is the link's merge
  coverage_.Reset();
  view_.linked = true;
  ids_cache_ = round_->ids;  // (this round ends before SendStep: what looks at the browser before the next one must know the ids the link just saved)
  EndRound(id, false);
  requested_ = true;  // start again from a fresh read: the Profile is linked now
  not_before_ms_ = 0;
}

// The first link of a Mac that has none: see DoLinkStep. True when this round may go on to link; false when the round ended (the pull was just begun, or there is no snapshot yet and the next round asks again).
bool MacSync::BeginJoinBeforeLink(uint64_t id, Profile* profile, const std::string& remote) {
  Round& r = *round_;
  EnsurePullLoaded();
  if (!links_.empty() || r.first_join_done || pull_.state != first_pull::State::kNone) return true;
  if (r.hub_profile.empty() || r.hub.empty()) return true;  // no Hub Profile to measure against: linked as always
  if (r.cursor < 0) {
    // The journal's cursor could not be read: there is no snapshot to measure the pull against. Nothing is begun, no Profile is made and no marker is written; the next round asks again.
    Qa(base::DictValue().Set("event", "pull-snapshot-retry"));
    requested_ = true;
    not_before_ms_ = NowMs() + 2000;
    EndRound(id, false);
    return false;
  }
  std::vector<sync::HubProfileInfo> others;
  for (const sync::HubProfileInfo& info : sync::LiveHubProfiles(r.hub)) {
    // (A Hub Profile that a local Profile is waiting to be linked to is not made a second time.)
    const bool spoken_for = std::any_of(r.pending.begin(), r.pending.end(), [&](const auto& link) { return link.second == info.id; });
    if (info.id != r.hub_profile && info.id != remote && !spoken_for && others.size() < kFirstJoinProfiles) others.push_back(info);
  }
  const std::string joining = remote == r.hub_profile ? FolderOf(profile) : std::string();
  if (!BeginPull(r.hub_profile, others, r.cursor, r.hub, joining)) return true;
  requested_ = true;  // a fresh round, once the record is saved and the joining Profile has its hidden window
  not_before_ms_ = 0;
  EndRound(id, false);
  return false;
}

void MacSync::KeepApart(uint64_t id) {
  Round& r = *round_;
  // No window is needed to ask for this: Welcome's own window (the first-run Profile picker, which has no tab strip) has none, and a keep that waited for one was lost there (J13). The new Profile
  // takes the window that asked when there is one, else the most recent normal window, else gets a window of its own (OnNewProfile).
  const std::string hub_profile = r.hub_profile;
  Qa(base::DictValue().Set("event", "keep-apart").Set("window", !!choice_window_));
  SetPhase(View::Phase::kLinking);
  // The Profile that is here stays exactly as it is and does not sync.
  Profile* signed_in = SignedInProfile();
  const std::string folder = signed_in ? FolderOf(signed_in) : std::string();
  // A link that was started and did not complete may have left the Hub Profile's id here: this Profile is kept apart for good, so it has one of its own.
  if (signed_in && phone_sync::ProfileSyncIdOf(signed_in->GetPrefs()) == hub_profile) {
    signed_in->GetPrefs()->SetString(kProfileSyncIdPref, base::Uuid::GenerateRandomV4().AsLowercaseString());
  }
  EndRound(id, false);
  if (folder.empty() || hub_profile.empty()) return;
  BeginKeepApart(hub_profile, folder);
}

// The decision and its destination are one saved record: a folder is reserved for the Hub's own Profile (claimed on disk), the record that holds BOTH is saved and read back, then the exclusion is noted in
// the replica's own list, then the Profile is made in the reserved folder. A crash anywhere in between leaves a record the next start finishes (ReconcilePull makes or adopts the destination before any other
// Profile), never a kept Profile with nowhere for the Hub's library to go.
void MacSync::BeginKeepApart(std::string hub_profile, std::string kept_folder) {
  EnsurePullLoaded();
  if (!pull_in_flight_.insert(hub_profile).second) return;  // already under way (a second Choose while it was)
  ReserveFolder(hub_profile, first_pull::kReserveAttempts, base::BindOnce(&MacSync::OnKeepFolderReserved, weak_.GetWeakPtr(), hub_profile, kept_folder));
}

void MacSync::OnKeepFolderReserved(std::string hub_profile, std::string kept_folder, base::FilePath path) {
  if (path.empty() || !first_pull::NoteKeepApart(&pull_, hub_profile, kept_folder, path.BaseName().AsUTF8Unsafe())) {
    pull_in_flight_.erase(hub_profile);
    SetPhase(View::Phase::kError, "PROFILE_NOT_MADE");
    requested_ = true;  // the choice stands: the next round asks again
    not_before_ms_ = NowMs() + 2000;
    return;
  }
  kept_noted_ = false;
  SavePull(base::BindOnce(&MacSync::OnKeepSaved, weak_.GetWeakPtr(), hub_profile, std::move(path)));
}

void MacSync::OnKeepSaved(std::string hub_profile, base::FilePath path, bool saved) {
  if (!saved) {
    // The record (the decision and its destination) is not confirmed on disk: nothing is noted and nothing is made. The decision stays in memory (the person is not asked again) and ReconcilePull saves it again
    // and then makes the Profile, in the folder that was reserved.
    pull_in_flight_.erase(hub_profile);
    requested_ = true;
    not_before_ms_ = NowMs() + 2000;
    return;
  }
  kept_noting_ = true;
  const std::string refused_profile = hub_profile;
  if (!DesktopSyncJoin::Get()->PostToReplica<bool>(
          base::BindOnce(&NoteTask, /*pending=*/false, pull_.kept_apart, std::string()),
          base::BindOnce(
              [](base::WeakPtr<MacSync> self, std::string hub_profile, base::FilePath path, bool ok) {
                if (!self) return;
                self->kept_noting_ = false;
                if (!ok) {
                  // The record has the decision: the next round notes it again and makes the Profile (ReconcilePull).
                  self->pull_in_flight_.erase(hub_profile);
                  return;
                }
                self->kept_noted_ = true;
                self->CreateProfileAt(hub_profile, path);
              },
              weak_.GetWeakPtr(), std::move(hub_profile), std::move(path)))) {
    kept_noting_ = false;  // the replica refused the task: no reply will come; the record has the decision and the next round notes it again
    pull_in_flight_.erase(refused_profile);
    requested_ = true;
    not_before_ms_ = NowMs() + 2000;
  }
}

// The Keep exclusion is in the replica's own list (idempotent): after a restart the record's copy of the decision is put there again, before the record lets go of it.
void MacSync::NoteKeptApart() {
  EnsurePullLoaded();
  if (pull_.kept_apart.empty() || kept_noted_ || kept_noting_) return;
  kept_noting_ = true;
  if (!DesktopSyncJoin::Get()->PostToReplica<bool>(base::BindOnce(&NoteTask, /*pending=*/false, pull_.kept_apart, std::string()),
                                                   base::BindOnce([](base::WeakPtr<MacSync> self, bool ok) {
                                                     if (!self) return;
                                                     self->kept_noting_ = false;
                                                     if (ok) self->kept_noted_ = true;
                                                   }, weak_.GetWeakPtr()))) {
    kept_noting_ = false;  // refused: no reply will come, and the next round asks again
  }
}

void MacSync::OnNewProfile(std::string remote, std::u16string, base::WeakPtr<BrowserWindowInterface> window, bool open_window_if_none, Profile* profile) {
  if (!profile) {
    pull_in_flight_.erase(remote);  // not made: it has no mapping, so the marker waits and the next round or start makes it again
    NotMade(remote);
    SetPhase(View::Phase::kError, "PROFILE_NOT_MADE");
    return;
  }
  const std::string folder = FolderOf(profile);
  base::FilePath path = profile->GetPath();
  if (!DesktopSyncJoin::Get()->PostToReplica<bool>(base::BindOnce(&NoteTask, /*pending=*/true, folder, remote),
                                                   base::BindOnce(&MacSync::AfterProfileNoted, weak_.GetWeakPtr(), remote, folder, window, open_window_if_none, std::move(path)))) {
    pull_in_flight_.erase(remote);  // refused: the Profile exists and is noted by the next round (adopted, never made twice)
    requested_ = true;
    not_before_ms_ = NowMs() + 2000;
  }
}

// The replica's pending list has the Profile made for `remote` (NoteTask, idempotent). The pull's record then saves the mapping; the marker follows once every Profile has its mapping.
void MacSync::AfterProfileNoted(std::string remote, std::string folder, base::WeakPtr<BrowserWindowInterface> window, bool open_window_if_none, base::FilePath path, bool ok) {
  pull_in_flight_.erase(remote);
  if (!ok) {
    NotMade(remote);
    return;
  }
  // The new Profile takes the Hub Profile's id only once the pending note is on disk (the order mac_sync_policy.h's invariant needs, see GiveHubIdToPending).
  if (Profile* made = ProfileOfFolder(folder)) GiveHubIdToPending(made, remote);
  EnsurePullLoaded();
  if (first_pull::Running(pull_.state) && first_pull::NoteMapped(&pull_, remote, folder)) {
    SavePull();  // (the marker follows once the record that holds every mapping is read back: SavePull)
  }
  if (pull_.state == first_pull::State::kPending) {
    // The pull screen is the only thing to show: this Profile gets a window that is never shown (EnsurePullWindows), whoever asked.
    EnsurePullWindows();
    requested_ = true;
    not_before_ms_ = 0;
    return;
  }
  // The new Profile takes this window, so that it has one and can be read: the Hub's library arrives in it.
  bool open_new = own_window_remotes_.erase(remote) > 0 && !window;
  if (open_window_if_none) {
    const base::WeakPtr<BrowserWindowInterface> recent = window ? base::WeakPtr<BrowserWindowInterface>() : MostRecentNormalWindow();
    switch (WindowForKeptLibrary(!!window, !!recent)) {
      case KeepWindow::kAsking: break;
      case KeepWindow::kMostRecent: window = recent; break;
      case KeepWindow::kOpenNew: open_new = true; break;
    }
  }
  if (window) {
    HandOffToProfile(window.get(), path, std::string());
  } else if (open_new) {
    // No window of any Profile (Welcome's picker window is the only one): the Profile gets a window of its own, so that it can be read and the Hub's library can arrive.
    auto* manager = g_browser_process->profile_manager();
    if (Profile* made = manager ? manager->GetProfileByPath(path) : nullptr) {
      profiles::OpenBrowserWindowForProfile(base::DoNothing(), /*always_create=*/false, /*is_new_profile=*/false, /*open_command_line_urls=*/false, made);
    }
  }
  requested_ = true;
  not_before_ms_ = 0;
}

void MacSync::Choose(Choice choice, base::WeakPtr<BrowserWindowInterface> window) {
  choice_ = choice;
  choice_window_ = window;
  requested_ = true;
  not_before_ms_ = 0;
  Qa(base::DictValue().Set("event", "choice").Set("choice", choice == Choice::kMerge ? "merge" : choice == Choice::kKeep ? "keep" : "none"));
  Tick();
}

// ---------------------------------------------------------------- applying the Hub's library --

// What the plan could not place in a linked Profile, round after round, is said in Settings: a Profile that is syncing but not getting everything is not "Up to date".
void MacSync::NoteUnplaced(const sync::ApplyPlan& plan, const sync::PublishSnapshot& snapshot, const std::map<std::string, sync::HubNode>& hub) {
  std::vector<SkippedThing> skipped;
  for (const sync::ApplySkip& skip : plan.skipped) {
    const auto node = hub.find(skip.id);
    if (node == hub.end()) continue;
    std::string at = skip.id, profile;
    for (size_t step = 0; step <= hub.size() + 2 && profile.empty(); ++step) {
      const auto here = hub.find(at);
      if (here == hub.end()) break;
      if (here->second.type == "profile") { profile = here->second.parent == "root" ? at : std::string(); break; }
      at = here->second.parent;
      for (const char* prefix : {"fav:", "today:", "archive:"}) {
        const std::string p(prefix);
        if (at.compare(0, p.size(), p) == 0) at = at.substr(p.size());
      }
    }
    if (!profile.empty()) skipped.push_back({profile, node->second.type, skip.reason});
  }
  const std::map<std::string, int> to_say = UpdateUnplaced(&unplaced_rounds_, CountUnplaced(skipped));
  std::vector<View::Unplaced> shown;
  for (const auto& [profile, count] : to_say) shown.push_back({profile, mass_removal::NameIn(snapshot, profile), count});
  const auto same = [](const std::vector<View::Unplaced>& a, const std::vector<View::Unplaced>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) if (a[i].profile != b[i].profile || a[i].count != b[i].count || a[i].name != b[i].name) return false;
    return true;
  };
  if (!same(shown, view_.unplaced)) {
    view_.unplaced = std::move(shown);
    Qa(base::DictValue().Set("event", "unplaced").Set("profiles", static_cast<int>(view_.unplaced.size())).Set("count", view_.unplaced.empty() ? 0 : view_.unplaced[0].count));
    Notify();
  }
}

// Whether a linked Profile here other than the one in `folder` still has the Hub's Space `space` (a Profile that is not open is taken to).
bool MacSync::HeldByAnother(const phone_sync::NodeIds& ids, const std::string& folder, const std::string& space) const {
  for (const auto& [other, remote] : links_) {
    const std::optional<std::string> raw = other == folder ? std::nullopt : ids.RawId(remote, space);
    if (!raw) continue;
    Profile* profile = ProfileOfFolder(other);
    if (!profile || HasSpaceID(profile->GetPrefs()->GetDict(kWorkspaceRegistryPref), *raw)) return true;
  }
  return false;
}

// A Profile linked while the Hub's had no Space keeps its own first one as a stand-in (StarterSpaceIsStandIn); a Profile that lost its Spaces has one too (GiveProfileItsFirstSpace). Once the Hub's Profile has a Space,
// the stand-in becomes that one (phone_sync::BindStandIns, the same on the computer that hosts the Hub): without it the planner has no Space of this Profile's to put the Hub's beside, and nothing the Hub's
// Profile gets from then on would ever arrive. True when one was bound: the round then saves the ids and the record and ends (SaveStandIns), with nothing changed in the browser and nothing sent.
bool MacSync::BindStandIns(Round& r) {
  std::vector<phone_sync::StandInProfile> profiles;
  for (const auto& [folder, remote] : links_) profiles.push_back({folder, remote});
  return phone_sync::BindStandIns(profiles, r.ids, r.hub, r.record, [this](base::DictValue event) { Qa(std::move(event)); });
}

// The ids, then the record; then a fresh round, which brings the Hub's library in. A save that fails leaves a stand-in (no ids) or one whose record is seeded again (BindStandIns).
void MacSync::SaveStandIns(uint64_t id) {
  Round& r = *round_;
  r.ids_revision = r.ids.revision();
  auto ended = [](base::WeakPtr<MacSync> self, uint64_t id, bool ok) {
    if (!self || !self->round_ || self->round_->id != id) return;
    if (!ok) self->SetPhase(View::Phase::kError, "RECORD_NOT_SAVED");
    else self->ids_cache_ = self->round_->ids;  // (as after a link: FinishLink)
    self->EndRound(id, !ok);
    if (!ok) return;
    self->requested_ = true;
    self->not_before_ms_ = 0;
  };
  auto record = [](base::WeakPtr<MacSync> self, uint64_t id, std::string text, base::OnceCallback<void(bool)> ended, bool ids_ok) {
    if (!self || !self->round_ || self->round_->id != id) return;
    if (!ids_ok) std::move(ended).Run(false);
    else if (!DesktopSyncJoin::Get()->PostToReplica<bool>(base::BindOnce(&WriteRecordTask, std::move(text)), std::move(ended))) self->EndRound(id, true);
  };
  if (!DesktopSyncJoin::Get()->PostToReplica<bool>(base::BindOnce(&WriteIdsTask, r.ids.Serialize()),
                                                   base::BindOnce(record, weak_.GetWeakPtr(), id, r.record, base::BindOnce(ended, weak_.GetWeakPtr(), id)))) EndRound(id, true);
}

// A Space or row is on its way to another Profile now, or went since the round began: a round that began before it neither applies nor sends any more (NextRound starts none meanwhile). It is made again when the move is over.
bool MacSync::EndedForAMove(uint64_t id) {
  const auto* moves = phone_sync::PhoneSync::Get();
  if (!moves->SpaceMoveUnderWay() && moves->SpaceMovesBegun() == round_->moves_begun) return false;
  requested_ = true;
  not_before_ms_ = 0;
  EndRound(id, false);
  return true;
}

void MacSync::ApplyStep(uint64_t id) {
  if (EndForSpaceMove(id)) return;
  Round& r = *round_;
  if (EndedForAMove(id)) return;
  const std::set<std::string> folders = SourceFolders();
  if (folders.empty()) {
    EndRound(id, false);
    return;
  }
  if (!windowless_scanned_) {
    // The first round of a run waits until the linked Profiles that are not loaded have been read. Before that nothing is applied and nothing sent: a Space that went to one of them would look gone, and the ids are
    // looked at over all of them.
    round_after_scan_ = id;
    RefreshWindowlessLinked();
    return;
  }
  std::set<std::string> remotes;
  for (const auto& [folder, remote] : links_) remotes.insert(remote);
  if (BindStandIns(r)) {
    SaveStandIns(id);
    return;
  }
  if (!RemovalLedger::Get()->ready()) {
    // What the person deleted here is not known yet (removals.json is being read): a round now could bring a deleted thing back. The next one asks again.
    requested_ = true;
    not_before_ms_ = 0;
    EndRound(id, false);
    return;
  }
  std::map<std::string, std::string> seen;
  sync::PublishSnapshot snapshot = phone_sync::CollectPublishSnapshot(&seen, &r.ids, &folders, nullptr);
  if (phone_sync::ShareStore::Get()->loaded()) phone_sync::SetOpenTabFields(phone_sync::ShareStore::Get()->settings(), &snapshot);  // (with the open tabs in it, the plan knows which of this computer's pages another computer holds as an open tab)
  const sync::Published record = sync::Published::Parse(r.record);
  // A Profile's name is this Mac's own once the record says so (native/core/sync/publisher.h: Published::Entry::name_synced); until then it reads as the Hub's (mac_sync_policy.h).
  sync::MatchProfileText(&snapshot, r.hub, remotes, &record);
  coverage_.Done(snapshot.covered);
  // Things the record says this computer has on the Hub, which the browser has under other ids (ids.json lost, or a day old): matched with the browser's own, the ids saved, and nothing sent in this round.
  const bool restored = r.ids.lost() && phone_sync::RestoreSpaceBindings(r.ids, r.hub);  // (a Space's own record names the Hub's Space it was bound to)
  // Over everything that can be read, with a window or not (a Profile with no window is sent too), while something is to be made again and once in each run: what cannot be read now waits for its own window.
  const bool everything = r.ids.lost() || !r.ids.unrecovered().empty() || !ids_checked_;
  const sync::PublishSnapshot all = everything ? phone_sync::LookPublishSnapshot(nullptr, &r.ids, &folders, nullptr, /*windowless=*/true) : sync::PublishSnapshot();
  ids_checked_ = true;
  if (phone_sync::RecoverIdsByProfile(everything ? all : snapshot, snapshot.covered, everything ? remotes : snapshot.covered, r.ids, r.hub, r.record, phone_sync::UnboundMarkedThings(), [this](base::DictValue event) { Qa(std::move(event)); }) || restored) {
    r.ids.set_lost(false);
    SaveStandIns(id);
    return;
  }
  r.ids.set_lost(false);
  if (!phone_sync::ApplyRoundMayRun(snapshot)) {
    // No window of a linked Profile is open: nothing can be brought in (a page made in a Profile with no window has nowhere to show; what arrives waits, and is applied before the first send of a Profile
    // that has a window again). A Profile read from its preferences is sent for all the same. The window that opens is a new look.
    SetPhase(View::Phase::kNeedsWindow);
    if (!phone_sync::LookPublishSnapshot(nullptr, &r.ids, &folders, nullptr, /*windowless=*/true).windowless.empty()) {
      SendStep(id);
      return;
    }
    EndRound(id, false);
    return;
  }
  // A Space another device deleted goes from here too (Delete Space: its pages are in the Archive of the Profile's main Space), and the removal of most of a Profile waits for the person (mass_removal_policy.h).
  sync::ApplyOptions options;
  options.spaces_follow_trash = true;
  // A linked Profile's name is synced both ways (owner decision 2026-12-07; mac_sync_policy.h): the Hub's is taken when this Mac has not renamed it, and a Profile not yet under the rule first takes the
  // Hub's name (a link, or one an earlier build made, never sends this Mac's own). Only a Profile that is open is renamed; a Profile kept on this Mac only is not linked.
  options.profile_names = true;
  options.adopt_profile_names = true;
  options.hold_mass_removals = true;
  options.device = r.device;  // a pin another computer or a phone unpinned is unpinned here too, and stays open (owner decision 2026-12-09)
  options.last_space_follows_trash = true;  // a Profile's last Space deleted on another computer is deleted here too (Delete Space, the pages in the Archive)
  options.evidence = r.evidence;  // a node is removed here only on evidence in the confirmed state; one that is merely absent is kept and sent again (7.7)
  options.confirmed_removals = answers_.apply_remove;
  options.keep_profiles = answers_.apply_keep;
  const sync::ApplyPlan plan = sync::PlanApply(snapshot, record, r.hub, options);
  {
    std::vector<mass_removal::Held> fresh;
    for (const auto& held : plan.held) fresh.push_back(mass_removal::HeldApply(snapshot, held));
    if (fresh != view_.held) {
      view_.held = std::move(fresh);
      Notify();
    }
    if (AnswersUsedBy(plan.error.empty(), plan.actions.size())) mass_removal::UseApplyAnswers(&answers_, plan.reached);
  }
  NoteUnplaced(plan, snapshot, r.hub);
  size_t refused = 0;
  std::vector<bool> done, made_in_run_order;  // (by the plan's indexes; by the order they were run in)
  {
    // Everything this makes in the browser is sync's (change_origin.h).
    ScopedChangeOrigin origin(ChangeActor::kSync, merge_actor_pending_ ? "mac-link" : "hub");
    // The round runs the plan in an order of its own (what the last round tried and could not make goes last, so that what is behind it is reached); the plan and its indexes stay as they are, and what was made
    // is put back at the plan's own places.
    const std::vector<size_t> order = mass_removal::ExecutionOrder(plan.actions, not_done_);
    sync::ApplyPlan run = plan;
    run.actions.clear();
    for (size_t index : order) run.actions.push_back(plan.actions[index]);
    made_in_run_order = phone_sync::ApplyToBrowser(run, snapshot, &r.ids, nullptr, &refused, &r.spaces_gone.archived, kActionsAtOnce, removals::Why::kApplied);
    done.assign(plan.actions.size(), false);
    for (size_t i = 0; i < order.size() && i < made_in_run_order.size(); ++i) done[order[i]] = made_in_run_order[i];
    // What was TRIED and failed goes last in the next rounds, until everything outstanding has had its turn (never what the limit left unreached).
    mass_removal::UpdateNotDone(plan.actions, order, made_in_run_order, kActionsAtOnce, &not_done_);
  }
  const size_t made = static_cast<size_t>(std::count(done.begin(), done.end(), true));
  const bool changed_browser = made > 0;
  if (changed_browser) {
    FlushPinSync();
    gate_.Invalidate();  // the Hub's changes are in the browser now: what the browser is later changed back to is not "what was sent"
  }
  // Spaces that went because another device deleted them are told once, when this round ends (mass_removal_policy.h: SpacesGone).
  r.spaces_gone.Add(plan, done, snapshot);
  sync::PublishSnapshot after = snapshot;
  const sync::Published after_record = sync::RecordAfterApply(plan, record, done);
  if (changed_browser) {
    after = phone_sync::CollectPublishSnapshot(nullptr, &r.ids, &folders, nullptr);
    if (phone_sync::ShareStore::Get()->loaded()) phone_sync::SetOpenTabFields(phone_sync::ShareStore::Get()->settings(), &after);
    // (With the record as the apply leaves it: a Profile just brought under the rule keeps the name the browser has now.)
    sync::MatchProfileText(&after, r.hub, remotes, &after_record);
  }
  // The browser's own form of what it took is read now, in the same task that made it, so that nothing the person does comes between.
  const std::string new_record = sync::RecordTextAfterApply(plan, r.record, done, after);
  r.actions_left = ActionsLeftAfter(plan.actions.size());  // not what was refused or failed (mac_sync_policy.h)
  // The first pull counts differently: an action that ran and was not made is retryable (the next plan has it again), and a round counts only when the plan after its last batch is empty.
  r.planned = plan.actions.size();
  r.made = made;
  r.outstanding = first_pull::OutstandingAfter(plan.actions.size(), made_in_run_order, kActionsAtOnce);  // (what was run, in the order it was run: the plan's own order is not that)
  r.send_owed = r.send_owed || plan.publish_owed;
  r.applies++;
  int have = 0;
  std::map<std::string, int> have_by_profile;  // the first pull shows each Hub Profile's own progress
  {
    const std::map<std::string, std::string> profile_of = phone_sync::ProfilesOfNodes(after);
    for (const sync::PublishNode& node : after.nodes) {
      if (node.type == "profile") continue;
      ++have;
      if (const auto owner = profile_of.find(node.id); owner != profile_of.end()) ++have_by_profile[owner->second];
    }
  }
  int total = 0;
  std::map<std::string, int> total_by_profile;
  for (const auto& [node_id, node] : r.hub) {
    if (node.type != "space" && node.type != "folder" && node.type != "pin") continue;
    std::string at = node.parent;
    for (size_t step = 0; step < r.hub.size() + 2 && at != "root" && at != "trash"; ++step) {
      const auto up = r.hub.find(at.rfind("fav:", 0) == 0 ? at.substr(4) : at);
      if (up == r.hub.end()) break;
      if (remotes.contains(up->first)) { ++total; ++total_by_profile[up->first]; break; }
      at = up->second.parent;
    }
  }
  view_.hub_nodes = total;
  view_.made_here = have;
  // What this round could read and what it left of its plan (the first pull is done only when every target was applied through its snapshot with nothing applicable left).
  r.apply_covered = snapshot.covered;
  r.apply_have = std::move(have_by_profile);
  r.apply_total = std::move(total_by_profile);
  Qa(base::DictValue().Set("event", "applied").Set("actions", static_cast<int>(plan.actions.size())).Set("made", static_cast<int>(made)).Set("refused", static_cast<int>(refused)).Set("skipped", static_cast<int>(plan.skipped.size()))
         .Set("held", static_cast<int>(plan.held.size())).Set("heldRemoved", static_cast<int>(plan.held.empty() ? 0 : plan.held[0].removed)));
  const bool ids_changed = r.ids.revision() != r.ids_revision;
  const bool record_changed = new_record != r.record;
  r.record = new_record;
  if (!ids_changed && !changed_browser && !record_changed && !prefs_unverified_) {
    NotePullApplied(r, first_pull::RoundWrites());  // nothing was left to write (and no earlier round's prefs are unconfirmed): what is applied is applied
    SendStep(id);
    return;
  }
  // The writes, in this order: ids.json, the Profiles' prefs, the record.
  // `verify_prefs`: the browser was changed by this round, or an earlier round's prefs were never confirmed on disk.
  auto prefs_and_record = [](base::WeakPtr<MacSync> self, uint64_t id, bool verify_prefs, bool record_changed, std::string record, bool ids_ok) {
    if (!self || !self->round_ || self->round_->id != id) return;
    if (!ids_ok) {
      // The ids file was not written: what was made in the browser is not tied to the Hub's ids. Nothing after it is written, nothing counts, and the cursor does not move; the next round plans again.
      self->SetPhase(View::Phase::kError, "IDS_NOT_SAVED");
      self->Qa(base::DictValue().Set("event", "ids-not-saved"));
      self->EndRound(id, true);
      return;
    }
    if (!verify_prefs) {
      self->WriteRoundRecord(id, record_changed, std::move(record));
      return;
    }
    // Every linked Profile's prefs reach the disk before the record says they hold what the record describes, and that is READ BACK: a commit's callback does not say whether the write worked. A round whose
    // prefs are not confirmed writes no record, counts for nothing, and leaves the next round to confirm them first.
    std::vector<Profile*> profiles;
    for (const auto& [folder, remote] : self->links_) {
      if (Profile* profile = self->ProfileOfFolder(folder)) profiles.push_back(profile);
    }
    if (profiles.empty()) {
      self->WriteRoundRecord(id, record_changed, std::move(record));
      return;
    }
    self->CommitProfilesVerified(id, std::move(profiles), base::BindOnce(
        [](base::WeakPtr<MacSync> self, uint64_t id, bool record_changed, std::string record, bool prefs_ok) {
          if (!self || !self->round_ || self->round_->id != id) return;
          if (!prefs_ok) {
            self->prefs_unverified_ = true;
            self->SetPhase(View::Phase::kError, "PREFS_NOT_SAVED");
            self->Qa(base::DictValue().Set("event", "prefs-not-saved").Set("why", PrefsCheckWhy()));
            first_pull::RoundWrites failed;
            failed.prefs_written = false;
            self->NotePullApplied(*self->round_, failed);  // (never counts)
            self->EndRound(id, true);
            return;
          }
          self->prefs_unverified_ = false;
          self->WriteRoundRecord(id, record_changed, std::move(record));
        },
        self, id, record_changed, std::move(record)));
  };
  auto next = base::BindOnce(prefs_and_record, weak_.GetWeakPtr(), id, changed_browser || prefs_unverified_ || !plan.settled.empty(), record_changed, r.record);
  if (ids_changed) {
    r.ids_revision = r.ids.revision();
    if (!DesktopSyncJoin::Get()->PostToReplica<bool>(base::BindOnce(&WriteIdsTask, r.ids.Serialize()), std::move(next))) EndRound(id, true);
  } else {
    std::move(next).Run(true);
  }
}

// The last write of an apply round: the record, after the ids and the Profiles' prefs are on disk. The round counts toward the first pull only when this one is written too.
void MacSync::WriteRoundRecord(uint64_t id, bool record_changed, std::string record) {
  if (!round_ || round_->id != id) return;
  if (!record_changed) {
    // ids and prefs are on disk, and the record is as it was: the apply is durable (the first pull counts it).
    NotePullApplied(*round_, first_pull::RoundWrites());
    SendStep(id);
    return;
  }
  const bool queued = DesktopSyncJoin::Get()->PostToReplica<bool>(
      base::BindOnce(&WriteRecordTask, std::move(record)),
      base::BindOnce([](base::WeakPtr<MacSync> self, uint64_t id, bool ok) {
        if (!self || !self->round_ || self->round_->id != id) return;
        if (!ok) {
          self->SetPhase(View::Phase::kError, "RECORD_NOT_SAVED");  // what was made is made; the next round plans the same and finds it done
          first_pull::RoundWrites failed;
          failed.record_written = false;
          self->NotePullApplied(*self->round_, failed);  // (never counts; the screen's numbers are still told)
          self->EndRound(id, true);
          return;
        }
        // ids, prefs and record are all written: durably applied.
        phone_sync::NoteRecordWritten(phone_sync::RecordMarks(self->round_->record));
        self->NotePullApplied(*self->round_, first_pull::RoundWrites());
        self->SendStep(id);
      }, weak_.GetWeakPtr(), id));
  if (!queued) EndRound(id, true);
}

namespace {

// What one Profile's files must hold after a commit.
struct ProfileOnDisk {
  base::FilePath file;
  base::DictValue present;
  std::vector<std::string> absent;
  std::string folder;
  std::string name;
  bool is_default = false;
  bool has_name = false;
};

// The first preference whose file does not hold what was expected, by its key ("name in Local State" for that copy of the name); empty when all are there.
std::string FirstNotOnDisk(const std::vector<ProfileOnDisk>& checks, const base::FilePath& local_state_file) {
  for (const ProfileOnDisk& check : checks) {
    if ((!check.present.empty() || !check.absent.empty()) && !VerifyPreferencesAndAbsent(check.file, check.present, check.absent)) {
      for (const auto [key, value] : check.present) {
        base::DictValue one;
        one.Set(key, value.Clone());
        if (!VerifyPreferencesAndAbsent(check.file, one, {})) return key;
      }
      return check.absent.empty() ? std::string("file") : "one of the cleared: " + base::JoinString(check.absent, ", ");
    }
    if (check.has_name && !VerifyProfileNameInLocalState(local_state_file, check.folder, check.name, check.is_default)) return "name in Local State";
  }
  return std::string();
}

}  // namespace

// Commits the prefs of `profiles` and READS THEM BACK (a commit's callback reports no result): everything an apply round changes in a Profile must be what the disk holds before the round counts: the Spaces,
// the folders and the stored library (or their absence, when the round cleared them), the Profile's name and its default-name flag in the Profile's own Preferences, AND the same name in Local State, where the
// Profile Attributes keep it (a rename that reached one file and not the other is not saved). `done` gets false when any of them is not there, or a Profile went away meanwhile.
namespace {
// What the last check of the Profiles' files found wrong (for the trace of PREFS_NOT_SAVED).
std::string& PrefsCheckWhy() {
  static base::NoDestructor<std::string> why;
  return *why;
}
}  // namespace

// What is expected is read BEFORE the commit: the windows note their pins a moment after a round made them, and a value read after the commit would then be one the file was never asked to hold. The same change
// can still be written over the file before it is read, and another program can hold the file open for a moment (a virus scanner on Windows), so a difference is looked at again, with a new commit, before it counts.
// All of it is `round`'s: when that has ended (a sign-out, the watchdog) nothing more is written and `done` does not run, and a browser that is quitting is not kept writing.
void MacSync::CommitProfilesVerified(uint64_t round, std::vector<Profile*> profiles, base::OnceCallback<void(bool)> done, int tries) {
  if (profiles.empty()) {
    std::move(done).Run(true);
    return;
  }
  std::vector<base::WeakPtr<Profile>> weak;
  std::vector<ProfileOnDisk> checks;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  base::FilePath local_state_file;
  if (manager) local_state_file = manager->user_data_dir().Append(chrome::kLocalStateFilename);
  for (Profile* profile : profiles) {
    weak.push_back(profile->GetWeakPtr());
    PrefService* prefs = profile->GetPrefs();
    for (const char* key : {kWorkspaceRegistryPref, kSidebarFoldersPref, kImportedLibraryPref, kKeptPinsPref, kRemovedPinsPref}) MarkForWriting(prefs, key);  // (a write that failed is made again)
    ProfileOnDisk check;
    check.file = profile->GetPath().Append(chrome::kPreferencesFilename);
    // Every preference an apply round can change: a value it set must be on disk, and one it cleared must be gone from the file (prefs_on_disk.h; the pins are lists).
    ExpectOnDisk(*prefs, {kWorkspaceRegistryPref, kSidebarFoldersPref, kImportedLibraryPref, kKeptPinsPref, kRemovedPinsPref, ::prefs::kProfileName, ::prefs::kProfileUsingDefaultName},
                 &check.present, &check.absent);
    // The Profile Attributes' own copy of the name (Local State, `profile.info_cache.<folder>.name`). The round WRITES the name pref, so the same stored name is what is verified: never the entry's display
    // name (GetLocalProfileName), which is an enterprise label for a managed Profile and then differs from `name` for good. Nothing was written when the pref holds its default.
    if (manager) {
      if (const PrefService::Preference* pref = prefs->FindPreference(::prefs::kProfileName); pref && !pref->IsDefaultValue()) {
        check.folder = profile->GetPath().BaseName().AsUTF8Unsafe();
        check.name = prefs->GetString(::prefs::kProfileName);
        check.is_default = prefs->GetBoolean(::prefs::kProfileUsingDefaultName);
        check.has_name = !check.is_default;  // (a name the Profile only has as its default is not what the Attributes keep: they make their own, so there is nothing to compare; the check was never satisfiable and held every round for good: PREFS_NOT_SAVED)
      }
    }
    checks.push_back(std::move(check));
  }
  auto judged = base::BindOnce(
      [](base::WeakPtr<MacSync> self, uint64_t round, std::vector<base::WeakPtr<Profile>> profiles, base::OnceCallback<void(bool)> done, int tries, std::string missing) {
        if (!self || !self->round_ || self->round_->id != round) return;
        if (missing.empty()) {
          std::move(done).Run(std::ranges::all_of(profiles, [](const base::WeakPtr<Profile>& profile) { return !!profile; }));  // (a Profile that went away: its prefs cannot be vouched for)
          return;
        }
        PrefsCheckWhy() = missing;
        LOG(WARNING) << "sync: not on disk as written: " << missing << (tries > 1 ? "; written again" : "");
        self->Qa(base::DictValue().Set("event", "prefs-differ").Set("what", missing).Set("tries", tries));
        if (tries <= 1 || phone_sync::BrowserIsQuitting()) {
          std::move(done).Run(false);
          return;
        }
        base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
            FROM_HERE,
            base::BindOnce(
                [](base::WeakPtr<MacSync> self, uint64_t round, std::vector<base::WeakPtr<Profile>> weak, base::OnceCallback<void(bool)> done, int tries) {
                  if (!self || !self->round_ || self->round_->id != round) return;
                  std::vector<Profile*> profiles;
                  for (const base::WeakPtr<Profile>& profile : weak) {
                    if (profile) profiles.push_back(profile.get());
                  }
                  if (profiles.size() != weak.size() || phone_sync::BrowserIsQuitting()) {
                    std::move(done).Run(false);
                    return;
                  }
                  if (PrefService* local_state = g_browser_process->local_state()) MarkForWriting(local_state, ::prefs::kProfileAttributes);  // (the names there: written again, as the Profiles' own)
                  self->CommitProfilesVerified(round, std::move(profiles), std::move(done), tries);
                },
                self, round, std::move(profiles), std::move(done), tries - 1),
            base::Milliseconds(250));
      },
      weak_.GetWeakPtr(), round, std::move(weak), std::move(done), tries);
  auto verify = base::BindOnce(
      [](std::vector<ProfileOnDisk> checks, base::FilePath local_state_file, base::OnceCallback<void(std::string)> judged) {
        base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
                                                     base::BindOnce(&FirstNotOnDisk, std::move(checks), std::move(local_state_file)), std::move(judged));
      },
      std::move(checks), std::move(local_state_file), std::move(judged));
  auto barrier = base::BarrierClosure(profiles.size() + 1, std::move(verify));
  for (Profile* profile : profiles) profile->GetPrefs()->CommitPendingWrite(barrier);
  if (g_browser_process && g_browser_process->local_state()) g_browser_process->local_state()->CommitPendingWrite(barrier);
  else barrier.Run();
}

// ---------------------------------------------------------------- sending the browser's state --

// A Space began to move while this round read or wrote: it is in two Profiles for a moment, so nothing is applied or sent now. The round after the move does it.
bool MacSync::EndForSpaceMove(uint64_t id) {
  if (!phone_sync::PhoneSync::Get()->SpaceMoveUnderWay()) return false;
  requested_ = true;
  EndRound(id, false);
  return true;
}

void MacSync::SendStep(uint64_t id) {
  if (EndForSpaceMove(id)) return;
  Round& r = *round_;
  if (r.ids.lost()) {  // (a round that never looked at what the lost ids were: the next one does)
    requested_ = true;
    EndRound(id, false);
    return;
  }
  ids_cache_ = r.ids;
  ids_read_ = true;
  ProjectOtherComputers();  // the round has made the Spaces the Hub has and installed their ids: the rows of a Space just adopted show now
  // What the Hub has that this browser has not made yet comes first: another go at applying, with what is left, before anything is sent (what the browser has not got yet must not read as deleted).
  // The first pull redoes the plan after each batch, until the plan is empty (first_pull::RedoPlan): what a batch made uncovers more (a Space's pins, a folder's children).
  const bool redo_plan = first_pull::Running(pull_.state) && first_pull::RedoPlan(r.planned, r.made, r.applies, 40);
  // A batch that made nothing of a plan that has more than a batch: the same first actions would be planned and refused again, the round after round. It ends here, with the wait of a failed round, and no round is asked for at once.
  const bool stalled = NoProgress(r.planned, r.made);
  if ((r.actions_left > 0 || redo_plan) && r.applies < 40 && !stalled) {
    DesktopSyncJoin::Get()->PostToReplica<ReadResult>(base::BindOnce(&ReadTask, /*pull=*/false), base::BindOnce(
        [](base::WeakPtr<MacSync> self, uint64_t id, ReadResult read) {
          if (!self || !self->round_ || self->round_->id != id) return;
          Round& r = *self->round_;
          // The membership of this read is applied whatever else it holds (a follow-up read of a multi-pass apply does not read the tabs again, but it says who the active members are, and one that
          // could not be read hides the rows).
          self->TakeOtherMembers(r.pairing, read);
          if (!read.ran || !read.record || !read.ids) {
            self->EndRound(id, true);
            return;
          }
          r.TakeTree(read.tree);
          r.record = *read.record;
          r.cursor = read.cursor;
          if (!r.hub.empty()) self->open_tab_saved_ = sync::OpenTabSavedRows(sync::Published::Parse(r.record), r.hub, read.device);
          if (auto ids = phone_sync::NodeIds::Read(*read.ids)) r.ids = std::move(*ids);
          r.ids_revision = r.ids.revision();
          self->ApplyStep(id);
        }, weak_.GetWeakPtr(), id));
    return;
  }
  if (r.actions_left > 0) {
    if (stalled) LOG(WARNING) << "sync: " << r.planned << " actions planned and none made; tried again after the wait of a failed round";
    requested_ = !stalled;  // a very large library: the rest is made by the next round (not when nothing of this one was made)
    EndRound(id, stalled);
    return;
  }
  const bool wanted = r.gate_pending || r.kind == RoundReason::kLocalChange || r.kind == RoundReason::kOwed || r.kind == RoundReason::kRequested || r.kind == RoundReason::kCoverage || r.send_owed || send_owed_ ||
                      merge_actor_pending_;
  const std::set<std::string> folders = SourceFolders();
  // Everything the Hub has is in the browser now (the last apply chunk of the round, also a round that brought only settings): site icon records the vault holds are given to pages that have
  // none, and icons this Mac has that the vault lacks are written (crescent/site_icon_sync.h). It looks later, on its own turn, so it does not hold this round.
  SiteIconSyncRoundApplied();
  LookSyncRoundApplied();
  ArchiveElsewhereRoundApplied();
  if (folders.empty() && r.reached && OwnTabsOwed(id, {})) return;
  if (!MaySend(r.reached, /*record_readable=*/true, /*ids_readable=*/true, r.actions_left > 0, wanted) || folders.empty()) {
    SetPhase(r.reached ? View::Phase::kUpToDate : view_.phase);
    Qa(base::DictValue().Set("event", "idle"));
    QaState(r.ids);
    EndRound(id, false);
    return;
  }
  std::set<std::string> remotes;
  for (const auto& [folder, remote] : links_) remotes.insert(remote);
  if (!phone_sync::ShareStore::Get()->loaded() || !RemovalLedger::Get()->ready()) {  // not known yet whether this computer shares its tabs (a send that took sharing for off would take them off the Hub, and one that took it for on would publish them), or what the person deleted here (removals.json)
    EndRound(id, false);
    return;
  }
  if (EndedForAMove(id)) return;
  sync::PublishSnapshot snapshot = phone_sync::CollectPublishSnapshot(nullptr, &r.ids, &folders, nullptr, /*windowless=*/true);
  phone_sync::ReadAsWithNoWindow(&snapshot, r.apply_covered);
  snapshot.library.insert(pending_remotes_.begin(), pending_remotes_.end());  // (a Profile that is being linked now: what was moved into it is told in a moment)
  phone_sync::SetOpenTabFields(phone_sync::ShareStore::Get()->settings(), &snapshot);
  const sync::Published sent_record = sync::Published::Parse(r.record);
  sync::MatchProfileText(&snapshot, r.hub, remotes, &sent_record);
  // A joined Mac never writes a Profile's place, emoji or colour (they are the Hub Mac's); the planner makes no op for one whatever order the browser lists its Profiles in. Its name is written only
  // for a Profile the record marks as synced (the Hub's name was made this Mac's first), and then only a changed name.
  snapshot.keep_profile_places = true;
  if (snapshot.covered.empty()) {
    if (OwnTabsOwed(id, snapshot.no_open_tabs)) return;  // (no linked Profile has a window: sharing off, or a last window closed, still takes this computer's tabs off the Hub)
    SetPhase(View::Phase::kNeedsWindow);
    EndRound(id, false);
    return;
  }
  close_done_.clear();  // a Profile has a window again: what it had closed is no longer settled
  r.library_keys = phone_sync::LibraryKeys(snapshot);
  // A Profile whose last send was refused rests a few minutes (mac_sync_policy.h: kRefusedRetryMs); the others are sent as usual.
  {
    const std::set<std::string> resting = RestingProfiles(&refused_until_, NowMs());
    for (auto it = refused_name_.begin(); it != refused_name_.end();) it = refused_until_.count(it->first) ? std::next(it) : refused_name_.erase(it);
    if (!mass_removal::LeaveOut(&snapshot, resting)) {
      // Everything this send would speak for is resting: nothing to send now, and no error (what is refused is said in Settings).
      SetPhase(View::Phase::kUpToDate);
      EndRound(id, false);
      return;
    }
  }
  SetPhase(View::Phase::kSyncing);
  const bool merge = merge_actor_pending_;
  auto send = base::BindOnce(
      [](base::WeakPtr<MacSync> self, uint64_t id, sync::PublishSnapshot snapshot, bool merge, std::set<std::string> unwritten) {
        if (!self || !self->round_ || self->round_->id != id) return;
        if (self->EndedForAMove(id)) return;  // (one that began while the files were written)
        if (!unwritten.empty()) LOG(WARNING) << "sync: " << unwritten.size() << " Profile(s) could not be written; nothing of theirs is sent";
        // Asked again now that the writes are done: whose a folder is may have changed.
        const std::set<std::string> never = cloud::CloudAccount::FoldersNeverSynced(/*host=*/false);
        for (const auto& [folder, remote] : self->links_) if (never.contains(folder)) unwritten.insert(remote);
        if (!mass_removal::LeaveOut(&snapshot, unwritten)) {
          self->EndRound(id, true);
          return;
        }
        if (!DesktopSyncJoin::Get()->PostToReplica<SendResult>(base::BindOnce(&SendTask, std::move(snapshot), merge),
                                                                base::BindOnce(
                                                                    [](base::WeakPtr<MacSync> self, uint64_t id, bool whole, SendResult sent) {
                                                                      sent.left_out = !whole;
                                                                      if (self) self->OnSent(id, std::move(sent));
                                                                    },
                                                                    self, id, unwritten.empty())))
          self->EndRound(id, true);
      },
      weak_.GetWeakPtr(), id, std::move(snapshot), merge);
  // What the record may say was sent is on disk first: a pin, Space or folder the record names and the next start lacks reads as removed
  // (native/core/sync/publisher.h: PublishSnapshot::pins_kept). A write that failed holds the send (crescent/prefs_on_disk.h).
  FlushPinSync();
  std::vector<StoredPrefs> stores;
  std::map<base::FilePath, std::string> profile_of;
  for (const auto& [folder, remote] : links_) {
    Profile* profile = ProfileOfFolder(folder);
    if (!profile) continue;
    stores.push_back({profile->GetPrefs(), profile->GetPath().Append(chrome::kPreferencesFilename)});
    profile_of[stores.back().file] = remote;
  }
  if (stores.empty()) {
    std::move(send).Run({});
    return;
  }
  CommitAndCheckOnDisk(stores, {kWorkspaceRegistryPref, kSidebarFoldersPref, kImportedLibraryPref, kKeptPinsPref, kRemovedPinsPref, kRemovalMarkersPref, kProfileTrashedSpacePref, kProfileSpacesRemovedPref, kProfileSyncIdPref}, base::BindOnce(
      [](std::map<base::FilePath, std::string> profile_of, base::OnceCallback<void(std::set<std::string>)> send, std::set<base::FilePath> missing) {
        std::set<std::string> unwritten;
        for (const base::FilePath& file : missing) unwritten.insert(profile_of[file]);
        std::move(send).Run(std::move(unwritten));
      },
      std::move(profile_of), std::move(send)));
}

void MacSync::OnSent(uint64_t id, SendResult sent) {
  if (!round_ || round_->id != id) return;
  Round& r = *round_;
  const bool failed = !sent.ran || !sent.error.empty();
  if (r.gate_pending) {
    gate_.Done(failed || sent.left_out, sent.ops, sent.markers_open > 0);
    r.gate_pending = false;
  } else if (!failed && sent.ops > 0) {
    // A send this look did not ask for: the browser may have more; the next look decides.
  }
  phone_sync::NoteRecordWritten(sent.made_with);
  Qa(base::DictValue().Set("event", "published").Set("ops", static_cast<int>(sent.ops)).Set("tabs", static_cast<int>(sent.tabs)).Set("sharing", sent.sharing).Set("error", sent.error).Set("ended", static_cast<int>(sent.carried_out.size())).Set("undeclared", UndeclaredDropCount())
         .Set("refused", static_cast<int>(sent.refused.size())));
  {
    // The Profiles whose own send was refused rest for a while; what is said in Settings is who rests.
    for (const auto& [profile, name] : sent.refused) {
      refused_until_[profile] = NowMs() + kRefusedRetryMs;
      refused_name_[profile] = name;
    }
    std::vector<std::string> names;
    for (const auto& entry : refused_until_) {
      const auto name = refused_name_.find(entry.first);
      names.push_back(name == refused_name_.end() || name->second.empty() ? std::string("A Profile") : name->second);
    }
    if (names != view_.refused) {
      view_.refused = std::move(names);
      Notify();
    }
  }
  // Whatever the record says the publisher still has to answer is owed until a send that went through: a send that failed (the Hub went quiet) must not forget it, or what an apply round put back
  // in the Hub's Trash would wait for the next change the person makes.
  send_owed_ = (failed || sent.left_out) && (r.send_owed || send_owed_);
  {
    // What the markers came to (the file first, then the preferences; 7.2).
    RemovalLedger* ledger = RemovalLedger::Get();
    ledger->Ended(sent.carried_out);
    for (const auto& [marker, why] : sent.marker_refused) {
      Qa(base::DictValue().Set("event", "marker-refused").Set("reason", why));
      if (why == "BAD_MARKER") LOG(ERROR) << "mac sync: a deletion marker is not valid (BAD_MARKER): it is kept";
    }
  }
  if (!failed) {
    merge_actor_pending_ = false;
    for (const std::string& profile : sent.spoken_for) {
      sent_profiles_.insert(profile);
      held_profiles_.erase(profile);
      if (const auto key = r.library_keys.find(profile); key != r.library_keys.end()) sent_library_keys_[profile] = key->second;
    }
    held_profiles_.insert(sent.waiting.begin(), sent.waiting.end());
    SetPhase(View::Phase::kUpToDate);
  } else {
    SetPhase(sent.error.rfind("SYNC_FAILED", 0) == 0 || sent.error == "HUB_UNREADABLE_TREE" ? View::Phase::kHubSilent : View::Phase::kError, sent.error);
  }
  if (!sent.purged_ids.empty()) {
    // An id the Hub has purged can never be used again: what had it gets another (the Profile's own, a purged Profile, is the Hub Mac's to settle: nothing is sent for it).
    std::map<std::string, std::string> profile_of;
    const std::set<std::string> folders = SourceFolders();
    const sync::PublishSnapshot snapshot = phone_sync::CollectPublishSnapshot(nullptr, &r.ids, &folders, nullptr);
    profile_of = phone_sync::ProfilesOfNodes(snapshot);
    const auto reissue = phone_sync::ReissuePurged({}, sent.purged_ids, profile_of, &r.ids, [] { return base::Uuid::GenerateRandomV4().AsLowercaseString(); });
    if (reissue.nodes > 0 && r.ids.revision() != r.ids_revision) {
      DesktopSyncJoin::Get()->PostToReplica<bool>(base::BindOnce(&WriteIdsTask, r.ids.Serialize()), base::BindOnce([](bool) {}));
      r.ids_revision = r.ids.revision();
      send_owed_ = true;  // (what could not be placed stays as it is: asking again would change nothing)
    }
  }
  ids_cache_ = r.ids;
  ProjectOtherComputers();
  if (sent.apply_owed) {
    requested_ = true;  // the Hub holds something the browser has not taken: a round now, without waiting for the next pull
    not_before_ms_ = 0;
  }
  if (!failed && sent.ops == 0 && !sent.apply_owed) {
    // Nothing was sent: the browser and the Hub agree.
  }
  QaState(r.ids);
  EndRound(id, failed || sent.left_out);
}

// ---------------------------------------------------------------- what Welcome and Settings show --

base::DictValue MacSync::WelcomeFacts() const {
  base::DictValue facts;
  const char* state = "off";
  switch (view_.phase) {
    case View::Phase::kOff: state = "off"; break;
    case View::Phase::kWaiting: state = "waiting"; break;
    case View::Phase::kUpdateHub: state = "updateHub"; break;
    case View::Phase::kChoose: state = "choose"; break;
    case View::Phase::kLinking: state = "linking"; break;
    case View::Phase::kSyncing: state = "syncing"; break;
    case View::Phase::kUpToDate: state = "upToDate"; break;
    case View::Phase::kHubSilent: state = "hubSilent"; break;
    case View::Phase::kNeedsWindow: state = "needsWindow"; break;
    case View::Phase::kError: state = "error"; break;
  }
  facts.Set("state", state);
  facts.Set("hubName", view_.hub_name);
  facts.Set("profile", view_.profile_name);
  facts.Set("linked", view_.linked);
  facts.Set("have", view_.made_here);
  facts.Set("total", view_.hub_nodes);
  facts.Set("ownSpaces", view_.own_spaces);
  facts.Set("ownPins", view_.own_pins);
  facts.Set("error", view_.error);
  return facts;
}

// ---------------------------------------------------------------- the first pull --
// first_pull_policy.h has every rule; this is where they meet the browser. The record is in Local State (kFirstPullPref) and is saved at every change.

void MacSync::EnsurePullLoaded() {
  if (pull_loaded_) return;
  pull_loaded_ = true;
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local) return;
  // A record that cannot be read is nothing: the start never traps the person on a screen that has nothing to show (first_pull::AtStart).
  if (const std::optional<first_pull::Record> record = first_pull::Parse(local->GetString(kFirstPullPref))) pull_ = *record;
  LoadWaiting();
}

// The record is set, committed and READ BACK from disk: a commit's callback does not say whether the write worked, and a pull that goes on (makes a Profile, writes a marker, counts a round, reveals a window)
// on a record that never reached the disk would find a different one after a quit. `then` is told whether Local State holds the record as it stands when the commit returns.
void MacSync::SavePull(base::OnceCallback<void(bool)> then) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!local || !manager) {
    if (then) std::move(then).Run(false);
    return;
  }
  local->SetString(kFirstPullPref, first_pull::Serialize(pull_));
  ++pull_saves_;
  Notify();
  local->CommitPendingWrite(base::BindOnce(
      [](base::WeakPtr<MacSync> self, base::OnceCallback<void(bool)> then, base::FilePath file) {
        if (!self) {
          if (then) std::move(then).Run(false);
          return;
        }
        const std::string text = first_pull::Serialize(self->pull_);
        base::DictValue expected;
        expected.Set(kFirstPullPref, text);
        base::ThreadPool::PostTaskAndReplyWithResult(
            FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
            base::BindOnce(&VerifyImportPreferences, std::move(file), std::move(expected)),
            base::BindOnce(
                [](base::WeakPtr<MacSync> self, std::string text, base::OnceCallback<void(bool)> then, bool ok) {
                  if (self) {
                    --self->pull_saves_;
                    if (ok) self->pull_verified_ = text;
                  }
                  if (then) std::move(then).Run(ok);
                  if (self && ok) self->MaybeWriteMarker();
                },
                self, text, std::move(then)));
      },
      weak_.GetWeakPtr(), std::move(then), manager->user_data_dir().Append(chrome::kLocalStateFilename)));
}

// What the file holds is what the record says now.
bool MacSync::PullDurable() const { return pull_verified_ == first_pull::Serialize(pull_); }

// A pending record with no first-run flow open, and none to come (Chromium's first-run flag is clear), has nobody to finish its screen: the pull goes on in the background, as after Open the browser now,
// and nothing is held (first_pull_policy.h: OrphanedPending). Without this a record left pending by a first run that ended some other way would keep every window of every Profile hidden.
void MacSync::ReleaseOrphanedPull() {
  EnsurePullLoaded();
  if (pull_.state != first_pull::State::kPending) return;
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local || !first_pull::OrphanedPending(pull_.state, FirstRunFlowLive(), local->GetBoolean(kFirstRunPendingPref))) return;
  first_pull::Escape(&pull_);
  holding_for_reveal_ = false;
  Qa(base::DictValue().Set("event", "pull-orphaned"));
  SavePull();
}

bool MacSync::PullPending() {
  EnsurePullLoaded();
  return pull_.state == first_pull::State::kPending;
}

// Welcome's first-run window is open for the signed-in Profile and has not been finished: the pull is a screen of it. A join made later (Settings > Connect to your Hub) has no screen.
bool MacSync::PullScreenWanted() const {
  Profile* profile = SignedInProfile();
  return profile && profile->IsRegularProfile() && !profile->GetPrefs()->GetBoolean(kOnboardingCompletedPref);
}

bool MacSync::BeginPull(const std::string& hub_profile, const std::vector<sync::HubProfileInfo>& others, int64_t cursor, const std::map<std::string, sync::HubNode>& hub, const std::string& joining_folder) {
  EnsurePullLoaded();
  std::vector<std::string> live;
  for (const sync::HubProfileInfo& info : others) live.push_back(info.id);
  if (!first_pull::Begin(&pull_, PullScreenWanted() && !pull_dismissed_, cursor, hub_profile, live, joining_folder)) return false;
  UpdatePullNames(hub);
  pull_progress_ = first_pull::Progress();
  Qa(base::DictValue().Set("event", "pull-begin").Set("screen", pull_.state == first_pull::State::kPending).Set("expected", static_cast<int>(pull_.expected.size())).Set("snapshot", static_cast<double>(pull_.snapshot_up_to)));
  // The record is on disk (read back) before any Profile is made, before anything is linked, before the joining Profile's window is made and before the first-join marker is written (MaybeWriteMarker,
  // after this save): a marker that outlived a snapshot that was never saved would tell the next start that the pull was begun.
  SavePull(base::BindOnce(&MacSync::AfterPullSaved, weak_.GetWeakPtr()));
  return true;
}

void MacSync::AfterPullSaved(bool saved) {
  if (!saved) {
    // Not on disk: no window, no Profile, no marker. The next pulled round saves it again (ReconcilePull).
    Qa(base::DictValue().Set("event", "pull-save-failed"));
    requested_ = true;
    not_before_ms_ = NowMs() + 2000;
    return;
  }
  EnsurePullWindows();
  ReconcilePull();
}

void MacSync::UpdatePullNames(const std::map<std::string, sync::HubNode>& hub) {
  for (const sync::HubProfileInfo& info : sync::LiveHubProfiles(hub)) {
    if (!info.name.empty()) pull_names_[info.id] = info.name;
    // The pull screen shows each Profile's first Space's icon (the first by position, as the starter Space is chosen).
    const sync::HubNode* first = nullptr;
    std::string first_id;
    for (const auto& [node_id, node] : hub) {
      if (node.type != "space" || node.parent != info.id) continue;
      if (!first || std::make_pair(node.pos, node_id) < std::make_pair(first->pos, first_id)) {
        first = &node;
        first_id = node_id;
      }
    }
    if (first) {
      if (const auto meta = ParseDict(first->meta)) pull_icons_[info.id] = StringOf(*meta, "icon");
    }
  }
}

// Reconciles the pull's two stores (its record and the replica's pending list) with the Profiles that exist (first_pull::PlanReconcile): a Profile that exists for a Hub Profile is adopted (its mapping and
// its pending link written again), never made twice; one that does not exist is made in the folder reserved for it. None is made before the Hub's own Profile is linked, except the Keep destination (the Hub's
// own, chosen by the person), which comes first and alone.
// What exists, what is linked, held, being made and pending, and which reservation markers were read (see first_pull::CreationFacts). Used by the reconcile and by the linker's check of a pending entry.
first_pull::CreationFacts MacSync::CreationFactsNow() {
  EnsurePullLoaded();
  first_pull::CreationFacts facts;
  for (const auto& [folder, remote] : links_) facts.linked_remotes.insert(remote);
  if (auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr) {
    for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
      if (!IsProfileDirectoryMarkedForDeletion(entry->GetPath())) facts.existing_folders.insert(entry->GetPath().BaseName().AsUTF8Unsafe());
    }
    for (Profile* loaded : manager->GetLoadedProfiles()) {
      if (!loaded || loaded->IsOffTheRecord()) continue;
      const std::string held = phone_sync::ProfileSyncIdOf(loaded->GetPrefs());
      if (!held.empty()) facts.held_remote_ids.insert(held);
    }
  }
  // The id each existing folder holds: what a loaded Profile holds now, else what its Preferences file said when it was read (a Profile that is not loaded: a rejoin's old one). A Profile that holds a Hub
  // Profile's id is never made again.
  for (const auto& [folder, held] : pull_folder_id_) {
    if (facts.existing_folders.contains(folder)) facts.folder_profile_id[folder] = held;
  }
  if (auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr) {
    for (Profile* loaded : manager->GetLoadedProfiles()) {
      if (!loaded || loaded->IsOffTheRecord()) continue;
      const std::string held = phone_sync::ProfileSyncIdOf(loaded->GetPrefs());
      if (held.empty()) facts.folder_profile_id.erase(FolderOf(loaded));
      else facts.folder_profile_id[FolderOf(loaded)] = held;
    }
  }
  for (const auto& [folder, held] : facts.folder_profile_id) facts.held_remote_ids.insert(held);
  facts.lists_known = lists_known_;
  facts.rejoin_pairs = relink_pairs_;
  if (Profile* signed_in = SignedInProfile()) {
    for (const auto& [linked_folder, linked_remote] : links_) {
      if (linked_folder == FolderOf(signed_in) && linked_remote != pull_.hub_profile) facts.signed_in_linked_elsewhere = true;
    }
  }
  facts.in_flight = pull_in_flight_;
  facts.pending_all = pull_pending_links_;
  for (const auto& [folder, remote] : pull_pending_links_) {
    const auto at = facts.pending.find(remote);
    if (at == facts.pending.end() || (facts.existing_folders.contains(folder) && !facts.existing_folders.contains(at->second))) facts.pending[remote] = folder;
  }
  facts.marker_of = pull_marker_owner_;
  return facts;
}

// Returns true when the reconcile is SETTLED: nothing it needed is still being waited for (the record on disk, the reservation markers). False means it saved the record or started reading markers, and
// will run again when that finishes; the caller must not link anything on this round (a pending entry can only be judged against the markers that were read).
bool MacSync::ReconcilePull() {
  EnsurePullLoaded();
  const bool running = first_pull::Running(pull_.state) || !pull_.kept_apart.empty();
  // A finished pull still judges the pending entries it created itself (a folder that was re-made as an unrelated Profile must never be linked): nothing else of it runs.
  if (!running && pull_.state != first_pull::State::kDone) return true;
  // Nothing is made on a record that is not on disk: it is saved (and read back) first, and this runs again then.
  if (running && !PullDurable()) {
    if (pull_saves_ == 0) SavePull(base::BindOnce(&MacSync::AfterPullSaved, weak_.GetWeakPtr()));
    return false;
  }
  first_pull::CreationFacts facts = CreationFactsNow();
  if (!running && first_pull::FoldersToVerify(pull_, facts).empty() && first_pull::RejectedPendingLinks(pull_, facts, pull_marker_read_).empty()) return true;
  // A rejoin: the Profile the record names as the one to be linked to the Hub's own Profile may hold another live Hub Profile's id, which is where it belongs: the record stops naming it.
  if (running && first_pull::ForgetStaleJoin(&pull_, facts.folder_profile_id, live_hub_profiles_)) SavePull();
  // The Keep decision lives in the replica's own list once it is noted there; the record lets go of it when the Hub's own Profile is linked.
  if (running) NoteKeptApart();
  if (running && first_pull::ClearKeepIfLinked(&pull_, facts.linked_remotes, kept_noted_)) SavePull();
  // A folder that exists is a Profile of ours only when its reservation marker names the Hub Profile (a directory name alone proves nothing): the markers of the folders the stores name are read first, off the
  // UI thread, and nothing is noted, linked or adopted until they are.
  std::set<std::string> unread;
  std::set<std::string> to_read = first_pull::FoldersToVerify(pull_, facts);
  for (const std::string& folder : first_pull::FoldersToReadIds(pull_, facts)) to_read.insert(folder);
  for (const std::string& folder : to_read) {
    if (!pull_marker_read_.contains(folder)) unread.insert(folder);
  }
  if (!unread.empty()) {
    if (!pull_marker_reading_ && g_browser_process && g_browser_process->profile_manager()) {
      pull_marker_reading_ = true;
      base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
                                                   base::BindOnce(&ReadReservationOwners, g_browser_process->profile_manager()->user_data_dir(), unread),
                                                   base::BindOnce(&MacSync::OnMarkersRead, weak_.GetWeakPtr(), unread));
    }
    return false;
  }
  // A pending entry that was rejected (a foreign folder for a Hub Profile this pull claims) comes off the replica's list and out of the record, verified, so that it can never become linkable after setup.
  DropRejectedPending(facts);
  if (running) {
    for (const first_pull::Reconcile& step : first_pull::PlanReconcile(pull_, facts)) {
      if (step.step == first_pull::Step::kNote) NoteProfileFor(step.remote, step.folder);
      else CreateForPull(step.remote, step.folder);
    }
    MaybeWriteMarker();
  }
  if (reconcile_blocked_round_) {
    // A round ended without linking because this was not settled: it is asked for again now, from a fresh read.
    reconcile_blocked_round_ = false;
    requested_ = true;
    not_before_ms_ = 0;
  }
  return true;
}

// The reservation markers of `folders` were read: each folder is now known to be ours (its marker names a Hub Profile) or not (no marker, or an unreadable one: foreign). The pull is reconciled again.
void MacSync::OnMarkersRead(std::set<std::string> folders, std::pair<std::map<std::string, std::string>, std::map<std::string, std::string>> read) {
  pull_marker_reading_ = false;
  for (const std::string& folder : folders) {
    pull_marker_read_.insert(folder);
    pull_marker_owner_.erase(folder);
    pull_folder_id_.erase(folder);
  }
  for (auto& [folder, owner] : read.first) pull_marker_owner_[folder] = std::move(owner);
  for (auto& [folder, held] : read.second) pull_folder_id_[folder] = std::move(held);
  ReconcilePull();
}

// Takes every rejected entry off the replica's list (one task each, read back on the replica's own thread) and out of the record. A refused or failed task is asked again by a later round; an entry whose
// removal is not confirmed stays judged by PendingLinkMayRun, which never links it.
void MacSync::DropRejectedPending(const first_pull::CreationFacts& facts) {
  for (const first_pull::PendingLink& link : first_pull::RejectedPendingLinks(pull_, facts, pull_marker_read_)) {
    if (pull_dropping_.contains(link)) continue;
    pull_dropping_.insert(link);
    if (!DesktopSyncJoin::Get()->PostToReplica<bool>(base::BindOnce(&DropPendingTask, link.first, link.second),
                                                     base::BindOnce(&MacSync::OnPendingDropped, weak_.GetWeakPtr(), link))) {
      pull_dropping_.erase(link);  // the replica refused the task: asked again by a later round
    }
  }
}

void MacSync::OnPendingDropped(first_pull::PendingLink link, bool ok) {
  pull_dropping_.erase(link);
  Qa(base::DictValue().Set("event", "pull-pending-dropped").Set("ok", ok));
  if (!ok) return;  // still on the list (or unreadable): the next round asks again; meanwhile it is never linked
  pull_pending_links_.erase(std::remove(pull_pending_links_.begin(), pull_pending_links_.end(), link), pull_pending_links_.end());
  if (first_pull::ForgetRejected(&pull_, link)) SavePull();  // (the record is read back from disk, as every change of it is)
  requested_ = true;
  not_before_ms_ = 0;
}

// A Profile exists for `remote` (made before a crash): the replica's pending list and the record are told, once each, and nothing is made.
void MacSync::NoteProfileFor(const std::string& remote, const std::string& folder) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager || folder.empty()) return;
  if (std::find(pending_remotes_.begin(), pending_remotes_.end(), remote) == pending_remotes_.end()) pending_remotes_.push_back(remote);
  pull_in_flight_.insert(remote);
  base::FilePath path = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder));
  if (!DesktopSyncJoin::Get()->PostToReplica<bool>(base::BindOnce(&NoteTask, /*pending=*/true, folder, remote),
                                                   base::BindOnce(&MacSync::AfterProfileNoted, weak_.GetWeakPtr(), remote, folder, base::WeakPtr<BrowserWindowInterface>(), false, std::move(path)))) {
    pull_in_flight_.erase(remote);  // the replica refused the task: no reply will come, and the Profile is noted again on a later round
    requested_ = true;
    not_before_ms_ = NowMs() + 2000;
  }
}

// Makes the Profile for `remote` in a folder reserved BEFORE it is made (claimed on disk, saved and read back first), so that a crash after its directory exists leaves a Profile the next start adopts, never
// an orphan.
void MacSync::CreateForPull(const std::string& remote, const std::string& reserved_folder) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return;
  if (std::find(pending_remotes_.begin(), pending_remotes_.end(), remote) == pending_remotes_.end()) pending_remotes_.push_back(remote);
  pull_in_flight_.insert(remote);  // until its mapping is saved (AfterProfileNoted): the first pull never makes a Hub Profile's Profile twice
  if (!reserved_folder.empty()) {
    CreateProfileAt(remote, manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(reserved_folder)));
    return;
  }
  ReserveFolder(remote, first_pull::kReserveAttempts, base::BindOnce(&MacSync::OnPullFolderReserved, weak_.GetWeakPtr(), remote));
}

// A new folder for `remote`: the browser's own counter proposes one (it may be stale), the Profile Attributes rule out the registered ones, and the disk rules out the rest (an unregistered `Profile N`): the
// claim creates the directory with its marker in a task that may block, and only a folder that was NOT there is taken.
void MacSync::ReserveFolder(const std::string& remote, int attempts_left, base::OnceCallback<void(base::FilePath)> done) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager || attempts_left <= 0) {
    std::move(done).Run(base::FilePath());
    return;
  }
  base::FilePath path;
  auto& storage = manager->GetProfileAttributesStorage();
  do {
    path = manager->GenerateNextProfileDirectoryPath();  // (the browser's own counter: it moves on each call)
  } while (storage.GetProfileAttributesWithPath(path) != nullptr || IsProfileDirectoryMarkedForDeletion(path));
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
                                               base::BindOnce(&ClaimFolder, path, remote, /*exclusive=*/true),
                                               base::BindOnce(&MacSync::OnFolderClaimed, weak_.GetWeakPtr(), remote, path, attempts_left, std::move(done)));
}

void MacSync::OnFolderClaimed(std::string remote, base::FilePath path, int attempts_left, base::OnceCallback<void(base::FilePath)> done, bool claimed) {
  if (!claimed) {
    ReserveFolder(remote, attempts_left - 1, std::move(done));  // that folder was occupied on disk: the next candidate
    return;
  }
  const std::string folder = path.BaseName().AsUTF8Unsafe();
  pull_marker_read_.erase(folder);  // (its marker was just written: read again, not remembered from before)
  pull_marker_owner_.erase(folder);
  std::move(done).Run(path);
}

void MacSync::OnPullFolderReserved(std::string remote, base::FilePath path) {
  if (path.empty() || !first_pull::NoteReserved(&pull_, remote, path.BaseName().AsUTF8Unsafe())) {
    pull_in_flight_.erase(remote);  // none could be reserved now: the next round tries again
    return;
  }
  SavePull(base::BindOnce(&MacSync::OnPullFolderSaved, weak_.GetWeakPtr(), remote, std::move(path)));
}

void MacSync::OnPullFolderSaved(std::string remote, base::FilePath path, bool saved) {
  if (!saved) {
    pull_in_flight_.erase(remote);  // the reservation is not on disk: nothing is made; the next round saves it again and makes the Profile
    return;
  }
  CreateProfileAt(remote, path);
}

// Makes (or adopts) the Profile for `remote` in `path`. The folder must be OURS: its marker names this Hub Profile (a retry), or it is not there yet. An unregistered folder that is not ours is never adopted:
// the reservation is dropped and a new folder is reserved.
void MacSync::CreateProfileAt(const std::string& remote, const base::FilePath& path) {
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
                                               base::BindOnce(&ClaimFolder, path, remote, /*exclusive=*/false),
                                               base::BindOnce(&MacSync::OnReservationChecked, weak_.GetWeakPtr(), remote, path));
}

void MacSync::OnReservationChecked(std::string remote, base::FilePath path, bool owned) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return;
  if (!owned) {
    // Not ours (an unregistered directory, or one reserved for another Hub Profile): the reservation is dropped, and a new folder is reserved.
    Qa(base::DictValue().Set("event", "pull-folder-foreign"));
    pull_.reserved.erase(remote);
    SavePull();
    ReserveFolder(remote, first_pull::kReserveAttempts, base::BindOnce(&MacSync::OnPullFolderReserved, weak_.GetWeakPtr(), remote));
    return;
  }
  const auto name = pull_names_.find(remote);
  const std::u16string name16 = base::UTF8ToUTF16(name == pull_names_.end() || name->second.empty() ? std::string("Hub Profile") : name->second);
  auto& storage = manager->GetProfileAttributesStorage();
  // The Keep destination takes the window that asked (else the most recent one, else a window of its own); every other Profile of the pull is prepared with a window of its own that is never shown.
  const bool keep = remote == pull_.hub_profile && !pull_.kept_apart.empty();
  auto done = base::BindOnce(&MacSync::OnNewProfile, weak_.GetWeakPtr(), remote, name16, keep ? choice_window_ : base::WeakPtr<BrowserWindowInterface>(), /*open_window_if_none=*/keep);
  if (storage.GetProfileAttributesWithPath(path)) {
    // A Profile already stands in the reserved folder (a retry after a crash; its marker is ours): it is adopted, never made again.
    if (Profile* loaded = manager->GetProfileByPath(path)) {
      std::move(done).Run(loaded);
      return;
    }
    if (!manager->LoadProfileByPath(path, /*incognito=*/false, std::move(done))) pull_in_flight_.erase(remote);
    return;
  }
  CreateInFolder(path, name16, std::move(done));
}

// The first-join marker, once every Profile that was to be made has its mapping saved (first_pull::MarkerReady) AND the record that holds them is confirmed on disk: the marker file is written, checked, and only
// then does the record say so (first_pull::NoteMarker). The old marker file is written with it, for what reads it.
void MacSync::MaybeWriteMarker() {
  if (!first_pull::MarkerBegin(&marker_post_, first_pull::MarkerReady(pull_) && PullDurable())) return;
  const bool accepted = DesktopSyncJoin::Get()->PostToReplica<bool>(base::BindOnce(&FirstJoinTask), base::BindOnce(&MacSync::OnMarkerWritten, weak_.GetWeakPtr()));
  if (!first_pull::MarkerSubmitted(&marker_post_, accepted)) {
    // The replica refused the task (it is shutting down or being replaced): no reply will come. The flag is cleared and the write is tried again on a later round.
    Qa(base::DictValue().Set("event", "pull-marker-refused"));
    requested_ = true;
    not_before_ms_ = NowMs() + 2000;
  }
}

void MacSync::OnMarkerWritten(bool ok) {
  first_pull::MarkerReplied(&marker_post_);
  if (!ok) {
    // The file was not written: the record does not say it was. The next round tries again.
    Qa(base::DictValue().Set("event", "pull-marker-failed"));
    requested_ = true;
    not_before_ms_ = NowMs() + 2000;
    return;
  }
  if (first_pull::NoteMarker(&pull_)) SavePull();
}

void MacSync::OnPullProfileLoaded(std::string folder, Profile* profile) {
  pull_loading_.erase(folder);
  // A Profile that could not be loaded (damaged prefs, a disk error) is tried again on the next Tick, not at once: an escaped pull can last the whole session.
  if (!profile) return;
  EnsurePullWindows();
}

// One regular browser window per target Profile, created and never shown, so that each can be read and filled while the pull screen is the only thing on screen. The Profiles are those that are
// linked, those that were made for the pull, and the one that is to be linked to the Hub's own Profile (its window is what lets it be read and linked at all). After a restart they exist on disk but
// are not loaded: GetProfileByPath only finds a loaded Profile, so each is loaded first (asynchronously) and its window made when it is.
void MacSync::EnsurePullWindows() {
  EnsurePullLoaded();
  const bool escaped = pull_.state == first_pull::State::kEscaped;
  if (pull_.state != first_pull::State::kPending && !escaped) return;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return;
  std::map<std::string, std::string> linked;
  for (const auto& [folder, remote] : links_) linked[remote] = folder;
  std::set<std::string> loaded, existing;
  for (Profile* profile : manager->GetLoadedProfiles()) {
    if (profile && !profile->IsOffTheRecord()) loaded.insert(FolderOf(profile));
  }
  for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
    if (!IsProfileDirectoryMarkedForDeletion(entry->GetPath())) existing.insert(entry->GetPath().BaseName().AsUTF8Unsafe());
  }
  // After "Open the browser now" the Profiles made for the Hub's library that are still waiting to be linked keep getting their never-shown windows (first_pull::AfterEscapeFolders): nobody opens them, and a
  // Profile with no window cannot be read, so its Spaces and pins would not arrive until the person did.
  const std::vector<std::string>& waiting_folders = view_.waiting_folders;
  for (const std::string& folder : escaped ? first_pull::AfterEscapeFoldersToLoad(pull_, linked, loaded, existing, waiting_folders) : first_pull::FoldersToLoad(pull_, linked, loaded, existing)) {
    if (!pull_loading_.insert(folder).second) continue;
    if (!manager->LoadProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder)), /*incognito=*/false, base::BindOnce(&MacSync::OnPullProfileLoaded, weak_.GetWeakPtr(), folder))) {
      pull_loading_.erase(folder);
    }
  }
  std::map<std::string, bool> has_window;
  for (const std::string& remote : pull_.expected) {
    const std::string folder = first_pull::FolderOfRemote(pull_, linked, remote);
    if (folder.empty() || !loaded.contains(folder)) continue;
    if (Profile* profile = ProfileOfFolder(folder)) has_window[folder] = WindowOfProfile(profile) != nullptr || IsEmptied(profile);
  }
  // A window the browser may not make for a Profile now (shutdown, forced private browsing, a policy that forbids browser windows, a Profile being deleted) is not asked for: it is said on the pull screen, and
  // looked at again each time (the factory itself ends the process when asked for one it may not make).
  std::set<std::string> blocked;
  bool made_after_escape = false;
  for (const std::string& folder : escaped ? first_pull::AfterEscapeWindowsToPrepare(pull_, has_window, linked, waiting_folders) : first_pull::WindowsToPrepare(pull_, has_window, linked)) {
    Profile* profile = ProfileOfFolder(folder);
    if (!profile) continue;
    if (escaped) {
      // Nothing is said on a screen that is gone, and a window the browser may not make now is simply looked at again (each Tick).
      if (NeverShownWindowAllowed(profile) && CreateNeverShownWindow(profile)) {
        made_after_escape = true;
        Qa(base::DictValue().Set("event", "pull-window-after-escape").Set("folder", folder));
      }
      continue;
    }
    if (!NeverShownWindowAllowed(profile) || !CreateNeverShownWindow(profile)) {
      auto* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath());
      blocked.insert(entry ? base::UTF16ToUTF8(entry->GetLocalProfileName()) : folder);
    }
  }
  if (made_after_escape) {
    // The Profile can be read now: the link step looks at it on the next round, not after the wait.
    requested_ = true;
    not_before_ms_ = 0;
  }
  if (!escaped && blocked != window_blocked_) {
    window_blocked_ = std::move(blocked);
    Notify();
  }
}

// An apply round ended. It counts toward the pull only when everything it made is durable (the ids, the Profiles' prefs and the record: `writes`) AND the plan made after its last batch was empty
// (first_pull::CountsAsApplied): the targets it could read are then applied through this round's cursor.
void MacSync::NotePullApplied(const Round& round, const first_pull::RoundWrites& writes) {
  EnsurePullLoaded();
  pull_covered_ = round.apply_covered;
  pull_actions_left_ = round.planned;  // (what the last plan still has: zero only when the plan after the last batch was empty)
  pull_have_ = round.apply_have;
  pull_total_ = round.apply_total;
  if (first_pull::Running(pull_.state) && round.cursor >= 0 && first_pull::CountsAsApplied(writes, round.planned, round.outstanding)) {
    const first_pull::Record before = pull_;
    // (A Profile the Hub emptied since has nothing left to bring in, and no window to be read through.)
    auto emptied = [this](const std::string& remote) { return std::ranges::any_of(links_, [&](const auto& link) { Profile* profile = link.second == remote ? ProfileOfFolder(link.first) : nullptr; return profile && IsEmptied(profile); }); };
    for (const std::string& remote : pull_.expected) {
      if (round.apply_covered.contains(remote) || emptied(remote)) first_pull::NoteApplied(&pull_, remote, round.cursor);
    }
    if (!(pull_ == before)) SavePull();
  }
  EvaluatePull();
}

// How far one Profile of the Hub's library is.
first_pull::TargetFacts MacSync::PullTarget(const std::string& remote) const {
  first_pull::TargetFacts target;
  const auto link = std::ranges::find_if(links_, [&](const auto& entry) { return entry.second == remote; });
  Profile* profile = link == links_.end() ? nullptr : ProfileOfFolder(link->first);
  target.linked = link != links_.end();
  target.covered = pull_covered_.contains(remote) || (profile && IsEmptied(profile));
  target.actions_left = pull_actions_left_;
  // Deleted on the Hub since the pull began, before it was linked here: nothing is waited for (its folder stays, and is linked if the Profile comes back). Never the Hub's own.
  target.gone = !target.linked && remote != pull_.hub_profile && !live_hub_profiles_.empty() && !live_hub_profiles_.contains(remote);
  return target;
}

void MacSync::EvaluatePull() {
  EnsurePullLoaded();
  if (done_unsaved_) {
    SaveDone();  // done, but not confirmed on disk yet: saved again until it is (nothing is revealed before)
    return;
  }
  if (!first_pull::Running(pull_.state)) return;
  std::map<std::string, first_pull::TargetFacts> targets;
  for (const std::string& remote : pull_.expected) {
    const first_pull::TargetFacts target = PullTarget(remote);
    targets[remote] = target;
  }
  if (!first_pull::IsDone(pull_, targets)) return;
  const bool had_screen = pull_.state == first_pull::State::kPending;
  first_pull::Finish(&pull_);
  if (had_screen) {
    holding_for_reveal_ = true;  // no window shows until the prepared one is revealed (PullReveal): nothing slips in between
    done_unsaved_ = true;        // and none is revealed before the record that says done is read back from disk (OnDoneSaved)
  }
  pull_in_flight_.clear();
  Qa(base::DictValue().Set("event", "pull-done").Set("screen", had_screen));
  SaveDone();
}

void MacSync::SaveDone() {
  if (done_saving_) return;
  done_saving_ = true;
  SavePull(base::BindOnce(&MacSync::OnDoneSaved, weak_.GetWeakPtr()));
}

void MacSync::OnDoneSaved(bool saved) {
  done_saving_ = false;
  if (!saved || !done_unsaved_) return;  // (EvaluatePull saves it again at the next tick)
  done_unsaved_ = false;
  reveal_owed_ = true;
}

// The clock of "Open the browser now": it starts when the person ENTERS the pull screen (the first time the screen asks for its facts), never while they are still on Mac settings, and only progress
// toward the saved snapshot restarts it (first_pull::SignatureOf: items brought in, never more than the Hub holds of a Profile, rows done, mappings, links, applied cursors).
void MacSync::UpdatePullProgress() {
  EnsurePullLoaded();
  const int64_t now = NowMs();
  std::set<std::string> linked_remotes;
  for (const auto& [folder, remote] : links_) linked_remotes.insert(remote);
  size_t rows_done = 0;
  int items = 0;
  for (const std::string& remote : pull_.expected) {
    const first_pull::TargetFacts target = PullTarget(remote);
    rows_done += first_pull::TargetDone(pull_, remote, target) ? 1 : 0;
    const auto have = pull_have_.find(remote);
    const auto total = pull_total_.find(remote);
    if (have != pull_have_.end()) items += total != pull_total_.end() && total->second > 0 ? std::min(have->second, total->second) : have->second;
  }
  const uint64_t signature = first_pull::SignatureOf(pull_, items, rows_done, linked_remotes.size());
  first_pull::StartClock(&pull_progress_, now, signature);
  first_pull::NoteProgress(&pull_progress_, now, signature);
}

first_pull::Block MacSync::PullBlock() const {
  switch (view_.phase) {
    case View::Phase::kChoose: return first_pull::Block::kChoose;
    case View::Phase::kUpdateHub: return first_pull::Block::kUpdateHub;
    case View::Phase::kHubSilent: return first_pull::Block::kOffline;
    case View::Phase::kOff: return ineligible_ && pull_.state == first_pull::State::kPending ? first_pull::Block::kSignedOut : first_pull::Block::kNone;  // the loop was found not to run: the account is signed out (or the pairing ended)
    case View::Phase::kError: return view_.error == "DEVICE_REVOKED" ? first_pull::Block::kSignedOut : first_pull::Block::kError;
    default: return window_blocked_.empty() && !reveal_refused_ ? first_pull::Block::kNone : first_pull::Block::kRestricted;  // a Profile whose window the browser may not make now: said, never a crash
  }
}

// The reveal is owed (the pull is done, or Open the browser now was pressed) but no window can be shown for it. A reveal that ended setup with no window would close first run for good and lose what was queued, so
// setup stays on the pull screen (which says what is restricted) until a window can be made, and the queue is kept in Local State meanwhile (it survives a quit).
bool MacSync::RevealPossible() {
  std::map<std::string, std::string> linked;
  for (const auto& [folder, remote] : links_) linked[remote] = folder;
  const first_pull::Reveal reveal = first_pull::PlanReveal(pull_, linked);
  Profile* primary = reveal.primary.empty() ? nullptr : ProfileOfFolder(reveal.primary);
  Profile* fallback = SignedInProfile();
  auto open = [](Profile* profile) { return profile && WindowOfProfile(profile) != nullptr; };
  auto may = [](Profile* profile) { return profile && NeverShownWindowAllowed(profile); };
  return first_pull::WindowPossible(open(primary), may(primary), open(fallback), may(fallback));
}

bool MacSync::RevealRestricted() {
  if (!reveal_owed_ && !reveal_refused_) return false;
  if (RevealPossible()) {
    reveal_refused_ = false;
    queue_saved_ = 0;
    return false;
  }
  reveal_refused_ = true;
  if (queue_.items.size() != queue_saved_) {
    queue_saved_ = queue_.items.size();
    SaveWaiting(/*with_queue=*/true);
  }
  return true;
}

bool MacSync::PullHoldsFinish(Profile* profile) {
  EnsurePullLoaded();
  if (RevealRestricted()) return true;
  if (pull_dismissed_) return false;
  if (pull_.state == first_pull::State::kPending || done_unsaved_) return true;
  if (pull_.state != first_pull::State::kNone) return false;
  // Not begun yet: a Mac that has joined a Hub and not linked waits for its first link in Welcome's own window. One that is linked already (an earlier build) has nothing to pull.
  if (!profile || profile->GetPrefs()->GetBoolean(kOnboardingCompletedPref) || !links_.empty() || view_.linked) return false;
  Profile* candidate = nullptr;
  return Eligible(&candidate) && candidate == profile;
}

// Closing the first-run window quits while the pull is pending, and also before it has begun on a Mac that has joined a Hub in Welcome (the record is saved by the first round, which may not have run yet):
// ending the flow then would open the browser on a library that was never pulled.
bool MacSync::PullHoldsClose() {
  return PullHoldsFinish(SignedInProfile());
}

void MacSync::PullTryAgain() {
  failures_ = 0;
  not_before_ms_ = 0;
  DesktopSyncJoin::Get()->SyncNow();
  SyncNow();
}

bool MacSync::PullOpenNow() {
  EnsurePullLoaded();
  if (pull_.state == first_pull::State::kPending) {
    // Open the browser now ends setup and shows a window: with none that can be shown it would end setup with an empty screen and lose what was queued, so nothing changes and the screen says why.
    if (!RevealPossible()) {
      reveal_refused_ = true;
      Qa(base::DictValue().Set("event", "pull-open-refused"));
      Notify();
      return false;
    }
    first_pull::Escape(&pull_);
    // The screen is gone, so nothing says that the Hub is still being waited for: the wait of a Hub that was off meanwhile ends here, and the next look (within seconds) asks again.
    failures_ = 0;
    not_before_ms_ = 0;
    reveal_owed_ = true;
    holding_for_reveal_ = true;  // until the prepared window is revealed
    Qa(base::DictValue().Set("event", "pull-escaped"));
    SavePull();
    return true;
  }
  if (pull_.state == first_pull::State::kNone) {
    pull_dismissed_ = true;  // nothing was begun: Welcome ends as it always did, and the pull (when it begins) is a background one
    return true;
  }
  return false;
}

// The flow is ending in a reveal: this pull owns the continuation that Chromium is about to drop (its original startup request), and that request is kept for the reveal (KeepStartup) by it alone.
bool MacSync::TakeRevealOwed() {
  const bool owed = std::exchange(reveal_owed_, false);
  if (owed && !RevealPossible()) {
    // The window that was to be revealed went away between the last check and now (PullHoldsFinish): the flow ends with Chromium's own continuation instead, which opens a window itself and runs the startup
    // request it owns (nothing of it is kept here). What was queued meanwhile is kept in Local State, whatever Profile it named, and opens in the Profile Welcome ran in as soon as it has a window.
    for (const first_pull::Request& request : first_pull::KeepWithoutWindow(&queue_)) first_pull::Defer(&waiting_, request);
    holding_for_reveal_ = false;
    reveal_refused_ = false;
    queue_saved_ = 0;
    SaveWaiting();
    Qa(base::DictValue().Set("event", "pull-reveal-no-window"));
    return false;
  }
  if (owed) startup_owed_ = true;
  return owed;
}

void MacSync::PullReveal() {
  EnsurePullLoaded();
  startup_owed_ = false;  // (the continuation has run, or never will)
  std::map<std::string, std::string> linked;
  for (const auto& [folder, remote] : links_) linked[remote] = folder;
  const first_pull::Reveal reveal = first_pull::PlanReveal(pull_, linked);
  BrowserWindowInterface* primary = nullptr;
  std::string primary_folder;  // the Profile the revealed window ACTUALLY belongs to: the planned one, or (when that could not be prepared) the Profile Welcome ran in
  Profile* primary_profile = reveal.primary.empty() ? nullptr : ProfileOfFolder(reveal.primary);
  if (primary_profile) {
    primary = WindowOfProfile(primary_profile);
    if (!primary) primary = CreateNeverShownWindow(primary_profile);  // none was prepared (it could not be): one is made now and shown below
    if (primary) primary_folder = FolderOf(primary_profile);
  }
  if (!primary) {
    // The planned window is not available: a window is made for the Profile Welcome ran in, and shown below. It is indexed under ITS folder, never under the planned Profile's: a request that named the planned
    // Profile has no window of that Profile here, and waits for it (first_pull::PlaceRequest).
    if (Profile* profile = SignedInProfile()) {
      primary = WindowOfProfile(profile) ? WindowOfProfile(profile) : CreateNeverShownWindow(profile);
      if (primary) primary_folder = FolderOf(profile);
    }
  }
  // The prepared windows, by the folder of the Profile each one actually belongs to: where a request that named a Profile is delivered.
  std::map<std::string, BrowserWindowInterface*> prepared;
  if (primary && !primary_folder.empty()) prepared[primary_folder] = primary;
  for (const std::string& folder : reveal.hidden) {
    if (folder == primary_folder) continue;  // (the revealed window is not hidden again)
    if (Profile* profile = ProfileOfFolder(folder)) {
      BrowserWindowInterface* window = WindowOfProfile(profile);
      KeepPreparedWindowHidden(window);
      if (window) prepared[FolderOf(profile)] = window;
    }
  }
  // The hold ends here, with the window that is shown: nothing could show a window before it, and what queued meanwhile is delivered into it now.
  holding_for_reveal_ = false;
  if (!primary) {
    // No window received the requests: none is dropped. The pages are kept (in Local State too), whatever Profile they named, and open in a window as soon as the browser may make one (DeliverWaiting).
    for (const first_pull::Request& request : first_pull::KeepWithoutWindow(&queue_)) first_pull::Defer(&waiting_, request);
    SaveWaiting();
    return;
  }
  RevealPreparedWindow(primary);
  // The window was made before setup ended: what setup left for it (the Welcome folder's pins, the guide, Favorites) is put in now, as a window made after setup would have it at birth.
  MaterializeCrescentWelcomeLibrary(primary);
  DeliverQueued(primary, prepared);
}

// What was asked of the browser while its windows were held (first_pull_policy.h: Queue), in order of asking, once: Chromium's original startup pages and files first, then links other apps opened, the menu's
// New Tab and New Window as one tab, and a notification's settings. Each is a tab in a PREPARED window (never a Quick Window, never a window of its own): in the Profile it named when that Profile has one (that
// window is then shown too), else, when it named none, in the revealed one. A request that named a Profile with no prepared window (the Profile the person kept apart) is NEVER opened in another Profile: it
// waits for that Profile's own ordinary window (first_pull::PlaceRequest, DeliverWaiting).
void MacSync::DeliverQueued(BrowserWindowInterface* primary, const std::map<std::string, BrowserWindowInterface*>& prepared) {
  std::set<std::string> prepared_folders;
  for (const auto& [folder, window] : prepared) prepared_folders.insert(folder);
  std::set<BrowserWindowInterface*> shown_too;
  for (const first_pull::Request& request : first_pull::Drain(&queue_)) {
    BrowserWindowInterface* window = primary;
    if (request.intent == first_pull::Intent::kUrl) {
      const first_pull::Placement placement = first_pull::PlaceRequest(request, prepared_folders);
      if (placement.where == first_pull::Where::kNamed) {
        first_pull::Defer(&waiting_, request);
        continue;
      }
      if (placement.where == first_pull::Where::kPrepared) {
        const auto found = prepared.find(placement.folder);
        if (found == prepared.end() || !found->second) {
          first_pull::Defer(&waiting_, request);
          continue;
        }
        window = found->second;
      }
    }
    switch (request.intent) {
      case first_pull::Intent::kUrl: {
        const GURL url(request.url);
        if (!url.is_valid()) break;
        chrome::AddTabAt(window, url, /*index=*/-1, /*foreground=*/true);
        if (window != primary) shown_too.insert(window);
        break;
      }
      case first_pull::Intent::kNewTab:
        chrome::AddTabAt(primary, GURL(), /*index=*/-1, /*foreground=*/true);
        break;
      case first_pull::Intent::kNotificationSettings:
        chrome::ShowContentSettingsExceptions(primary, ContentSettingsType::NOTIFICATIONS);
        break;
    }
  }
  for (BrowserWindowInterface* window : shown_too) RevealPreparedWindow(window);
  SaveWaiting();
  DeliverWaiting();
}

// Requests that named a Profile which had no prepared window at the reveal. Each is kept until that Profile's ordinary window is ready: the Profile is loaded when it is not, a window is made for it as soon as the
// browser may make one, the page is a tab in it and the window is shown. Looked at each Tick and when a Profile has loaded. A Profile that is gone from disk drops its requests (never another Profile's tab).
void MacSync::DeliverWaiting() {
  if (waiting_.empty() || PullHoldsWindows()) return;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return;
  // A request that named no Profile (it was kept because no window could be shown at the reveal) opens in the Profile Welcome ran in; without one it keeps waiting.
  const std::string fallback = SignedInProfile() ? FolderOf(SignedInProfile()) : std::string();
  auto folder_of = [&](const first_pull::Request& request) { return request.profile.empty() ? fallback : request.profile; };
  std::set<std::string> folders;
  for (const first_pull::Request& request : waiting_) {
    if (!folder_of(request).empty()) folders.insert(folder_of(request));
  }
  std::set<std::string> existing;
  for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
    if (!IsProfileDirectoryMarkedForDeletion(entry->GetPath())) existing.insert(entry->GetPath().BaseName().AsUTF8Unsafe());
  }
  std::map<std::string, BrowserWindowInterface*> ready;
  std::set<std::string> gone;
  for (const std::string& folder : folders) {
    Profile* profile = ProfileOfFolder(folder);
    BrowserWindowInterface* window = profile ? WindowOfProfile(profile) : nullptr;
    if (profile && !window && NeverShownWindowAllowed(profile)) window = CreateNeverShownWindow(profile);
    const first_pull::Fate fate = first_pull::FateOfWaiting(existing.contains(folder), window != nullptr);
    if (fate == first_pull::Fate::kDeliver) {
      ready[folder] = window;
    } else if (fate == first_pull::Fate::kDrop) {
      gone.insert(folder);
    } else if (!profile && !waiting_loading_.contains(folder)) {
      waiting_loading_.insert(folder);
      if (!manager->LoadProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder)), /*incognito=*/false, base::BindOnce(&MacSync::OnWaitingProfileLoaded, weak_.GetWeakPtr(), folder))) {
        waiting_loading_.erase(folder);
      }
    }
  }
  std::vector<first_pull::Request> still;
  std::set<BrowserWindowInterface*> shown;
  for (const first_pull::Request& request : waiting_) {
    if (gone.contains(folder_of(request))) continue;
    const auto found = ready.find(folder_of(request));
    if (found == ready.end()) {
      still.push_back(request);
      continue;
    }
    const GURL url(request.url);
    if (!url.is_valid()) continue;
    chrome::AddTabAt(found->second, url, /*index=*/-1, /*foreground=*/true);
    shown.insert(found->second);
  }
  const bool changed = still.size() != waiting_.size();
  waiting_ = std::move(still);
  if (changed) SaveWaiting();
  for (BrowserWindowInterface* window : shown) RevealPreparedWindow(window);
}

// A request that waits for a named Profile's window survives a quit: it is kept in Local State and delivered by the next start's DeliverWaiting (the same rules: its Profile's own window, never another's).
// `with_queue`: the requests still queued for a reveal that cannot happen yet are kept too (pages only, whatever Profile they named, "" when none), so that they survive a quit while setup waits for a window.
// Written without them once they are delivered, which is what keeps one copy of each.
void MacSync::SaveWaiting(bool with_queue) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local) return;
  std::vector<first_pull::Request> all = waiting_;
  if (with_queue) {
    for (const first_pull::Request& request : queue_.items) {
      if (request.intent == first_pull::Intent::kUrl && first_pull::UrlMayOpen(request.url, request.untrusted)) first_pull::Defer(&all, request);
    }
  }
  std::string text;
  if (!all.empty()) {
    base::ListValue list;
    for (const first_pull::Request& request : all) list.Append(base::DictValue().Set("url", request.url).Set("untrusted", request.untrusted).Set("profile", request.profile));
    if (!base::JSONWriter::Write(list, &text)) text.clear();
  }
  local->SetString(kFirstPullWaitingPref, text);
}

void MacSync::LoadWaiting() {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local || !waiting_.empty()) return;
  const std::optional<base::Value> parsed = base::JSONReader::Read(local->GetString(kFirstPullWaitingPref), base::JSON_PARSE_RFC);
  if (!parsed || !parsed->is_list()) return;
  for (const base::Value& value : parsed->GetList()) {
    const base::DictValue* one = value.GetIfDict();
    const std::string* url = one ? one->FindString("url") : nullptr;
    const std::string* profile = one ? one->FindString("profile") : nullptr;
    if (!url || !profile) continue;  // (a request that named no Profile is kept too: it opens in the Profile Welcome ran in, DeliverWaiting)
    const first_pull::Request request{first_pull::Intent::kUrl, *url, one->FindBool("untrusted").value_or(true), *profile};
    if (!first_pull::UrlMayOpen(request.url, request.untrusted)) continue;
    if (!first_pull::Defer(&waiting_, request)) break;
  }
}

void MacSync::OnWaitingProfileLoaded(std::string folder, Profile*) {
  waiting_loading_.erase(folder);
  DeliverWaiting();
}

// ---- Held-back windows: what the patches ask (first_pull_gate.h) ----
bool MacSync::PullHoldsWindows() {
  EnsurePullLoaded();
  return first_pull::HoldsWindows(pull_.state, holding_for_reveal_, FirstRunFlowLive());
}

// Whether a regular window of `profile` is one this pull holds: its folder is among the pull's target folders (first_pull::TargetFolders). A window of an unrelated Profile shows and activates as always.
bool MacSync::PullHoldsWindowOf(const Profile* profile) {
  if (!profile || !PullHoldsWindows()) return false;
  std::map<std::string, std::string> linked;
  for (const auto& [folder, remote] : links_) linked[remote] = folder;
  Profile* welcome = SignedInProfile();
  return first_pull::HoldsFolder(pull_, linked, welcome ? FolderOf(welcome) : std::string(), profile->GetPath().BaseName().AsUTF8Unsafe());
}

bool MacSync::QueueRequest(const first_pull::Request& request) {
  if (!PullHoldsWindows()) return false;
  return first_pull::Enqueue(&queue_, /*holding=*/true, request);
}

bool MacSync::SwallowCommand(int command) {
  if (!PullHoldsWindows()) return false;
  // Quit always works; the task manager shows no browser window.
  if (command == IDC_EXIT || command == IDC_TASK_MANAGER_MAIN_MENU) return false;
  if (command == IDC_NEW_TAB || command == IDC_NEW_WINDOW) QueueRequest({first_pull::Intent::kNewTab, std::string(), false, std::string()});
  return true;
}

// Chromium's original startup request, kept where the first-run flow drops it (a reveal ends the flow without its continuation): the command line's pages and files are read as Chromium reads them
// (StartupTabProviderImpl::GetCommandLineTabs), with the first-run pages, and put in FRONT of the queue for the reveal: the launch was asked before anything the person opened during setup. Only the pull that
// owns the continuation keeps it (TakeRevealOwed); any other flow that ends without one (a quit, a flow with no pull) keeps nothing. Opened for an untrusted launch only when they are web pages
// (first_pull::UrlMayOpen). Each keeps the Profile it was launched in.
void MacSync::KeepStartup(const base::CommandLine& command_line, const base::FilePath& cur_dir, Profile* profile, const std::vector<GURL>& first_run_urls) {
  if (!std::exchange(startup_owed_, false)) return;
  const std::string folder = profile ? FolderOf(profile) : std::string();
  std::vector<first_pull::Request> startup;
  StartupTabs tabs;
  if (profile) tabs = StartupTabProviderImpl().GetCommandLineTabs(command_line, cur_dir, profile);
  for (const StartupTab& tab : tabs) startup.push_back({first_pull::Intent::kUrl, tab.url.spec(), tab.is_untrusted_launch, folder});
  for (const StartupTab& tab : StartupTabProviderImpl::GetInitialPrefsTabsForState(/*is_first_run=*/true, first_run_urls)) {
    startup.push_back({first_pull::Intent::kUrl, tab.url.spec(), false, folder});
  }
  first_pull::PrependStartup(&queue_, startup);
}

// What the pull screen shows. Words are the page's; this gives states, counts, names and codes (never a secret or a page title).
base::DictValue MacSync::PullFacts() {
  EnsurePullLoaded();
  UpdatePullProgress();
  const bool restricted_reveal = RevealRestricted();  // (done or left, but no window can be shown: the screen stays and says what is restricted)
  base::DictValue facts;
  const base::DictValue welcome = WelcomeFacts();
  const std::string* phase = welcome.FindString("state");
  // A pull that is done but not yet confirmed on disk is still pending for the screen: it never finishes setup on a record that may not survive a quit.
  facts.Set("state", done_unsaved_ || restricted_reveal ? "pending" : first_pull::StateName(pull_.state));
  facts.Set("phase", phase ? *phase : std::string("off"));
  facts.Set("hubName", view_.hub_name);
  facts.Set("have", view_.made_here);
  facts.Set("total", view_.hub_nodes);
  {
    // How this Mac reaches the Hub: a VPN address this Mac verified (the provider's name when the Hub said it), else the same network.
    const auto join = DesktopSyncJoin::Get()->view();
    facts.Set("cloud", join.hosted);
    facts.Set("route", join.vpn_verified ? "vpn" : join.route_verified ? "network" : "");
    if (join.vpn_verified && !join.hub_vpn_provider.empty()) {
      const std::string& provider = join.hub_vpn_provider;
      facts.Set("routeName", provider == "tailscale" ? std::string("Tailscale") : provider);
    }
  }
  std::set<std::string> linked_remotes;
  for (const auto& [folder, remote] : links_) linked_remotes.insert(remote);
  base::ListValue rows;
  for (const std::string& remote : pull_.expected) {
    const first_pull::TargetFacts target = PullTarget(remote);
    const auto have = pull_have_.find(remote);
    const auto total = pull_total_.find(remote);
    const int have_n = have == pull_have_.end() ? 0 : have->second;
    const first_pull::RowState row_state = first_pull::StateOfRow(pull_, remote, target, have_n);
    const auto name = pull_names_.find(remote);
    rows.Append(base::DictValue()
                    .Set("name", name == pull_names_.end() || name->second.empty() ? std::string("Hub Profile") : name->second)
                    .Set("state", row_state == first_pull::RowState::kDone ? "done" : row_state == first_pull::RowState::kBringing ? "bringing" : "waiting")
                    .Set("have", have_n)
                    .Set("total", total == pull_total_.end() ? 0 : total->second)
                    .Set("icon", [&] {
                      const auto icon = pull_icons_.find(remote);
                      return icon == pull_icons_.end() ? std::string() : icon->second;
                    }())
                    .Set("hub", remote == pull_.hub_profile));
  }
  facts.Set("rows", std::move(rows));
  const first_pull::Block block = PullBlock();
  const first_pull::Screen screen = first_pull::DecideScreen(block, pull_progress_, NowMs());
  static constexpr std::array<const char*, 7> kBlocks = {"none", "choose", "updateHub", "offline", "signedOut", "error", "restricted"};
  static constexpr std::array<const char*, 5> kWays = {"none", "choose", "updateHubHowTo", "tryAgain", "signInAgain"};
  facts.Set("block", kBlocks.at(static_cast<size_t>(screen.block)));
  facts.Set("way", kWays.at(static_cast<size_t>(screen.way)));
  facts.Set("tryAgain", screen.try_again);
  facts.Set("diagnostics", screen.diagnostics);
  facts.Set("openNow", screen.open_now);
  facts.Set("done", pull_.state == first_pull::State::kDone && !done_unsaved_ && !restricted_reveal);
  facts.Set("pending", pull_.state == first_pull::State::kPending || done_unsaved_ || restricted_reveal);
  if (!window_blocked_.empty() || reveal_refused_) {
    base::ListValue blocked;
    for (const std::string& name : window_blocked_) blocked.Append(name);
    if (blocked.empty()) {
      // No window can be shown for the reveal: the Profile it would open is named.
      if (Profile* profile = SignedInProfile()) {
        auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
        auto* entry = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath()) : nullptr;
        if (entry) blocked.Append(base::UTF16ToUTF8(entry->GetLocalProfileName()));
      }
    }
    facts.Set("restricted", std::move(blocked));
  }
  facts.Set("ownSpaces", view_.own_spaces);
  facts.Set("ownPins", view_.own_pins);
  facts.Set("profile", view_.profile_name);
  // What was refused, could not be placed, or waits for the person: listed, never waited on.
  base::ListValue listed;
  for (const auto& item : view_.unplaced) listed.Append(base::DictValue().Set("profile", item.name).Set("kind", "unplaced").Set("count", item.count));
  for (const auto& held : view_.held) listed.Append(base::DictValue().Set("profile", held.profile_name).Set("kind", "held").Set("count", static_cast<int>(held.removed)));
  for (const std::string& name : view_.refused) listed.Append(base::DictValue().Set("profile", name).Set("kind", "refused").Set("count", 0));
  facts.Set("listed", std::move(listed));
  // For the diagnostics: codes and numbers only.
  facts.Set("details", base::DictValue()
                           .Set("phase", facts.FindString("phase") ? *facts.FindString("phase") : std::string())
                           .Set("error", view_.error)
                           .Set("snapshot", static_cast<double>(pull_.snapshot_up_to))
                           .Set("expected", static_cast<int>(pull_.expected.size()))
                           .Set("mapped", static_cast<int>(pull_.mapped.size()))
                           .Set("linked", static_cast<int>(linked_remotes.size()))
                           .Set("marker", pull_.marker)
                           .Set("actionsLeft", static_cast<int>(pull_actions_left_)));
  return facts;
}

// ---------------------------------------------------------------- QA --

// What the collector reads of the linked Profiles now (what sync sees of the browser): the nodes, with their ids as the Hub has them.
void MacSync::QaState(const phone_sync::NodeIds& ids) {
  if (!QaOn() || !QaLibraryOpen()) return;  // (names and addresses: of a test library only)
  const std::set<std::string> folders = SourceFolders();
  if (folders.empty()) return;
  const sync::PublishSnapshot snapshot = phone_sync::LookPublishSnapshot(nullptr, &ids, &folders, nullptr, /*windowless=*/true);  // (a Profile with no window is what sync sees of it)
  base::ListValue nodes;
  int tabs = 0;
  for (const sync::PublishNode& node : snapshot.nodes) {
    if (!phone_sync::IsQaTracedNode(node.type)) {  // (an open tab: its address and title are the person's, only the count is traced)
      ++tabs;
      continue;
    }
    nodes.Append(base::DictValue().Set("id", node.id).Set("type", node.type).Set("parent", node.parent).Set("name", node.name).Set("url", node.url).Set("title", node.title));
  }
  base::DictValue event = base::DictValue().Set("event", "state").Set("nodes", std::move(nodes)).Set("tabs", tabs);
  // The person's setting, as the publish path applies it (SetOpenTabFields); a fresh collector snapshot has none of it. Left out until the setting's file has been read.
  const phone_sync::ShareStore* share = phone_sync::ShareStore::Get();
  if (const std::optional<bool> sharing = phone_sync::QaSharing(share->loaded(), share->settings().open_tabs)) event.Set("sharing", *sharing);
  Qa(std::move(event));
}

void MacSync::Qa(base::DictValue event) {
  if (!QaOn()) return;
  const base::FilePath file = SyncQaFile(kQaSwitch, "client-trace.jsonl");
  if (file.empty()) return;
  event.Set("phase", static_cast<int>(view_.phase));
  base::FilePath user_data;
  if (!base::PathService::Get(chrome::DIR_USER_DATA, &user_data)) return;
  // The one writer of the trace, so this is where a data folder that was not made for a test is refused (sync_qa_folder.h).
  base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock(), base::TaskShutdownBehavior::BLOCK_SHUTDOWN},
                             base::BindOnce(&AddSyncQaTrace, user_data, file, Json(std::move(event))));
}

// Changes made in the linked Profile as if by the person, from a file the test writes (read once, then deleted): [{"op":"create","type":"pin","id","parent","url","title"|"name"},
// {"op":"rename","type","id","name"|"title"},{"op":"remove","type","id"}]. They go through the browser's own executor (ApplyToBrowser), so what is made is real; the record is not told, so the next
// look sees them as the browser's own changes and sends them.
void MacSync::RunQaEdits() {
  if (phone_sync::PhoneSync::Get()->SpaceMoveUnderWay()) return;  // (an edit writes the ids as they were before the move)
  if (!QaOn() || (links_.empty() && view_.phase != View::Phase::kChoose) || qa_edits_pending_) return;  // (before a link, only the answer to the choice can be made)
  const auto* command_line = base::CommandLine::ForCurrentProcess();
  if (!command_line->HasSwitch(kQaEditsSwitch) || !QaLibraryOpen()) return;
  qa_edits_pending_ = true;
  const base::FilePath file = SyncQaFile(kQaEditsSwitch, "client-edits.json");
  if (file.empty()) {
    qa_edits_pending_ = false;
    return;
  }
  base::FilePath user_data;
  if (!base::PathService::Get(chrome::DIR_USER_DATA, &user_data)) {
    qa_edits_pending_ = false;
    return;
  }
  // Read only in a data folder that was made for a test (sync_qa_folder.h): elsewhere no edit is made, whatever the switches say.
  const bool queued = DesktopSyncJoin::Get()->PostToReplica<std::string>(
      base::BindOnce([](base::FilePath user_data, base::FilePath file, SyncReplicaService*, base::FilePath) { return TakeSyncQaEdits(user_data, file); }, user_data, file),
      base::BindOnce(&MacSync::ProcessQaEdits, weak_.GetWeakPtr()));
  if (!queued) qa_edits_pending_ = false;
}

void MacSync::ProcessQaEdits(std::string text) {
  qa_edits_pending_ = false;
  if (!text.empty()) qa_edits_text_ += text;
  if (!QaLibraryOpen()) {
    qa_edits_text_.clear();  // (they were for a test library, and what is open now is not one)
    return;
  }
  if (qa_edits_text_.empty() || (links_.empty() && view_.phase != View::Phase::kChoose) || round_ || phone_sync::PhoneSync::Get()->SpaceMoveUnderWay()) return;  // a round or a Space's move is under way: the next look makes them
  if (!links_.empty() && !ids_read_) return;  // (the first pull failed: they would be made with no ids, and written over the ones on disk)
  text = std::move(qa_edits_text_);
  qa_edits_text_.clear();
  const auto parsed = base::JSONReader::Read(text, base::JSON_PARSE_RFC);
  if (!parsed || !parsed->is_list()) return;
  // Before the choice is answered nothing is linked: what is made then is the person's own, in the Profile the question is about.
  const bool own = links_.empty();
  std::set<std::string> folders = SourceFolders();
  if (Profile* asked = own ? SignedInProfile() : nullptr) folders.insert(FolderOf(asked));
  phone_sync::NodeIds own_ids;
  phone_sync::NodeIds& ids = own ? own_ids : ids_cache_;
  sync::PublishSnapshot snapshot = phone_sync::LookPublishSnapshot(nullptr, &ids, &folders, nullptr);
  sync::ApplyPlan plan;
  std::string profile = own ? std::string() : links_.front().second, first_space;
  for (const sync::PublishNode& node : snapshot.nodes) {
    if (own && profile.empty() && node.type == "profile") profile = node.id;
    if (own && first_space.empty() && node.type == "space") first_space = node.id;
  }
  for (const base::Value& value : parsed->GetList()) {
    const base::DictValue* edit = value.GetIfDict();
    if (!edit) continue;
    const std::string op = StringOf(*edit, "op");
    // What the person does in Settings (the answer to a held removal, an Add row): the same entry points the rows call.
    if (op == "answer") {
      const std::string asked = StringOf(*edit, "profile");
      for (const mass_removal::Held& held : view_.held) {  // the question as Settings would show it; none, nothing to answer
        if (held.profile != asked) continue;
        AnswerHeld(held, edit->FindBool("remove").value_or(false));
        break;  // (view_.held has changed)
      }
      continue;
    }
    if (op == "own-state") {
      // What the Profiles that are not linked have (after "keep", the person's own library stays in them).
      std::set<std::string> unlinked;
      for (Profile* one : g_browser_process->profile_manager()->GetLoadedProfiles()) {
        if (one->IsRegularProfile() && !IsLinkedProfile(one)) unlinked.insert(FolderOf(one));
      }
      phone_sync::NodeIds scratch;
      base::ListValue nodes;
      for (const sync::PublishNode& node : phone_sync::CollectPublishSnapshot(nullptr, &scratch, &unlinked, nullptr).nodes) {
        if (phone_sync::IsQaTracedNode(node.type)) nodes.Append(base::DictValue().Set("type", node.type).Set("name", node.name).Set("url", node.url));
      }
      Qa(base::DictValue().Set("event", "own-state").Set("nodes", std::move(nodes)));
      continue;
    }
    if (op == "stop") {
      QaStop();
      continue;
    }
    if (op == "choose") {
      // Welcome step 11 answered from a window that has no tab strip (the first-run Profile picker): the same entry point, with no window to give (J13).
      Choose(StringOf(*edit, "choice") == "keep" ? Choice::kKeep : Choice::kMerge, nullptr);
      continue;
    }
    if (op == "connect") {
      QaConnect();
      continue;
    }
    if (op == "rejoin") {
      // "Join your Hub again" for the QA enrollment (no account): the revoked pairing is set aside and a new one is paired with the next code. Answers in the trace; it may be asked again until the pairing is revoked.
      DesktopSyncJoin::Get()->RetireRevokedAccountReplica(std::string(), base::BindOnce([](base::WeakPtr<MacSync> self, bool retired) {
        if (!self) return;
        self->Qa(base::DictValue().Set("event", "rejoin").Set("retired", retired));
        if (retired) DesktopSyncJoin::Get()->StartIfEnabled();
      }, weak_.GetWeakPtr()));
      continue;
    }
    if (op == "add-profile") {
      AddHubProfile(StringOf(*edit, "remote"), nullptr);
      continue;
    }
    if (op == "add-profile-back") {  // Settings: Add beside a Profile that is only on this computer since it was signed in to another account
      AddProfileBack(StringOf(*edit, "profile"), /*host=*/false, nullptr);
      continue;
    }
    if (op == "sync-this-profile") {  // Settings > Account in a window of the Profile, in a Crescent Cloud library: Sync this Profile
      const std::string folder = StringOf(*edit, "profile");
      Profile* asked = ProfileOfFolder(folder);
      auto* account = SignedInProfile() ? cloud::CloudAccount::ForProfile(SignedInProfile()) : nullptr;
      const bool offered = asked && account && account->MayAddHostedProfile(asked);
      auto say = base::BindOnce([](base::WeakPtr<MacSync> self, std::string folder, bool offered, std::string result) {
        if (self) self->Qa(base::DictValue().Set("event", "sync-this-profile").Set("profile", folder).Set("offered", offered).Set("result", result));
      }, weak_.GetWeakPtr(), folder, offered);
      if (offered) account->AddHostedProfile(asked, std::move(say));
      else std::move(say).Run(std::string());
      continue;
    }
    if (op == "delete-profile") {  // as the person deletes it in Crescent's dialog, once they have confirmed
      if (auto* manager = g_browser_process->profile_manager()) crescent::DeleteProfileAfterConfirmation(gfx::NativeWindow(), manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(StringOf(*edit, "profile"))), base::DoNothing());
      continue;
    }
    if (op == "new-window" || op == "split-tabs") {
      // A second window of a Profile that has one (New Window), and a split view made of the first two tabs of its window, as the person makes them.
      const std::string folder = StringOf(*edit, "profile");
      BrowserWindowInterface* window = nullptr;
      int count = 0;
      ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* candidate) {
        if (candidate->GetType() != BrowserWindowInterface::TYPE_NORMAL || FolderOf(candidate->GetProfile()) != folder) return true;
        if (!window) window = candidate;
        ++count;
        return true;
      });
      if (window && op == "new-window") {
        chrome::NewEmptyWindow(window->GetProfile());
        ++count;
      }
      bool split = false;
      if (window && op == "split-tabs") {
        TabStripModel* model = window->GetTabStripModel();
        if (model->count() >= 2 && !model->GetTabAtIndex(0)->IsSplit() && !model->GetTabAtIndex(1)->IsSplit() && model->IsTabPinned(0) == model->IsTabPinned(1)) {
          model->ActivateTabAt(0);
          model->AddToNewSplit(std::vector<int>{1}, split_tabs::SplitTabVisualData(split_tabs::SplitTabLayout::kSideBySide), split_tabs::SplitTabCreatedSource::kKeyboardShortcut);
          split = model->GetTabAtIndex(0)->IsSplit();
        }
      }
      Qa(base::DictValue().Set("event", "qa-" + op).Set("folder", folder).Set("windows", count).Set("split", split));
      continue;
    }
    if (op == "close-windows" || op == "open-window") {
      // What the person does with a Profile's windows: closes them all (the last window of it), or opens it again, as the Profiles menu does (its Today tabs come back).
      const std::string folder = StringOf(*edit, "profile");
      if (op == "open-window") {
        if (auto* manager = g_browser_process->profile_manager()) profiles::SwitchToProfile(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder)), /*always_create=*/false);
        continue;
      }
      std::vector<base::WeakPtr<BrowserWindowInterface>> windows;
      ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
        if (window->GetType() == BrowserWindowInterface::TYPE_NORMAL && FolderOf(window->GetProfile()) == folder) windows.push_back(window->GetWeakPtr());
        return true;
      });
      if (edit->FindBool("one").value_or(false) && windows.size() > 1) windows.resize(1);
      for (const auto& window : windows) {
        if (window) window->GetWindow()->Close();
      }
      // Told a moment later, by what really closed: a page that asks "Leave site?" keeps its window.
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE,
          base::BindOnce(
              [](base::WeakPtr<MacSync> self, std::string folder, std::vector<base::WeakPtr<BrowserWindowInterface>> windows) {
                if (!self) return;
                const int closed = static_cast<int>(std::ranges::count_if(windows, [](const auto& window) { return !window || window->IsDeleteScheduled(); }));
                self->Qa(base::DictValue().Set("event", "qa-closed-windows").Set("folder", folder).Set("count", closed).Set("asked", static_cast<int>(windows.size())));
              },
              weak_.GetWeakPtr(), folder, windows),
          base::Seconds(3));
      continue;
    }
    if (op == "new-profile-window") {
      // As "Add Profile…" does it (a Profile made by the browser, a window of it shown): what its registry holds a moment later is told in the trace, so that the test can see that the first window gave it
      // its first Space (space_menu.cc: GiveProfileItsFirstSpace). Nothing here is linked.
      base::WeakPtr<BrowserWindowInterface> window;
      ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* candidate) {
        if (candidate->GetType() != BrowserWindowInterface::TYPE_NORMAL || candidate->IsDeleteScheduled() || !candidate->GetProfile()->IsRegularProfile()) return true;
        window = candidate->GetWeakPtr();
        return false;
      });
      ProfileManager::CreateMultiProfileAsync(
          u"QA new Profile", profiles::GetPlaceholderAvatarIndex(), /*is_hidden=*/false,
          base::BindOnce(
              [](base::WeakPtr<MacSync> self, base::WeakPtr<BrowserWindowInterface> window, Profile* profile) {
                if (!self || !profile) return;
                if (window) HandOffToProfile(window.get(), profile->GetPath(), std::string());
                base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
                    FROM_HERE,
                    base::BindOnce(
                        [](base::WeakPtr<MacSync> self, base::WeakPtr<Profile> profile) {
                          if (!self || !profile) return;
                          base::ListValue names;
                          if (const base::ListValue* spaces = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).FindList("spaces")) {
                            for (const base::Value& space : *spaces) {
                              if (const base::DictValue* one = space.GetIfDict()) if (const std::string* name = one->FindString("name")) names.Append(*name);
                            }
                          }
                          self->Qa(base::DictValue().Set("event", "new-profile").Set("folder", FolderOf(profile.get())).Set("spaces", std::move(names)));
                        },
                        self, profile->GetWeakPtr()),
                    base::Seconds(3));
              },
              weak_.GetWeakPtr(), window));
      continue;
    }
    if (op == "add-profile-window") {
      // As the person presses Add in Settings: the window that shows Settings takes the new Profile, which can then be read and linked.
      base::WeakPtr<BrowserWindowInterface> window;
      ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* candidate) {
        if (candidate->GetType() != BrowserWindowInterface::TYPE_NORMAL || candidate->IsDeleteScheduled() || !candidate->GetProfile()->IsRegularProfile()) return true;
        window = candidate->GetWeakPtr();
        return false;
      });
      AddHubProfile(StringOf(*edit, "remote"), window);
      continue;
    }
    if (op == "move-space") {
      std::map<std::string, std::string> folder_of;
      for (const auto& [folder, remote] : links_) folder_of[remote] = folder;
      Qa(base::DictValue().Set("event", "qa-move-space").Set("started", phone_sync::QaMoveSpace(*edit, ids, folder_of)));
      continue;
    }
    sync::ApplyAction action = phone_sync::QaEditAction(*edit);
    if (action.profile.empty()) action.profile = profile;
    if (own && action.parent.empty()) action.parent = first_space;
    plan.actions.push_back(std::move(action));
  }
  if (plan.actions.empty()) return;
  size_t refused = 0;
  const std::vector<bool> done = phone_sync::ApplyToBrowser(plan, snapshot, &ids, nullptr, &refused, nullptr, static_cast<size_t>(-1), removals::Why::kPersonDeleted);  // (the QA edits stand for the person: a removal is a deletion with a marker)
  if (std::find(done.begin(), done.end(), true) != done.end()) FlushPinSync();
  if (!own) DesktopSyncJoin::Get()->PostToReplica<bool>(base::BindOnce(&WriteIdsTask, ids_cache_.Serialize()), base::BindOnce([](bool) {}));
  Qa(base::DictValue().Set("event", "qa-edits").Set("edits", static_cast<int>(plan.actions.size())).Set("made", static_cast<int>(std::count(done.begin(), done.end(), true))));
}

}  // namespace crescent::mac_sync

namespace crescent {
bool FirstPullPending() { return mac_sync::MacSync::Get()->PullPending(); }
bool FirstPullHoldsClose() { return mac_sync::MacSync::Get()->PullHoldsClose(); }
bool FirstPullTakeRevealOwed() { return mac_sync::MacSync::Get()->TakeRevealOwed(); }
void FirstPullReveal() { mac_sync::MacSync::Get()->PullReveal(); }
bool FirstPullHoldsWindows() { return mac_sync::MacSync::Get()->PullHoldsWindows(); }
bool FirstPullHoldsWindow(const BrowserWindowInterface* browser) {
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL || !browser->GetProfile()->IsRegularProfile()) return false;
  if (!mac_sync::MacSync::Get()->PullHoldsWindowOf(browser->GetProfile())) return false;
  // A window the sign-in page opens (a Quick Window) is not held: the pull screen may ask the person to sign in again.
  return !IsQuickWindow(const_cast<BrowserWindowInterface*>(browser));
}
bool FirstPullQueueUrl(const GURL& url, bool untrusted_launch, Profile* profile) {
  // The Profile the request named (if any) is kept: its destination is that Profile's prepared window.
  return mac_sync::MacSync::Get()->QueueRequest({first_pull::Intent::kUrl, url.spec(), untrusted_launch, profile && !profile->IsOffTheRecord() ? mac_sync::FolderOf(profile) : std::string()});
}
bool FirstPullQueueNotificationSettings() {
  return mac_sync::MacSync::Get()->QueueRequest({first_pull::Intent::kNotificationSettings, std::string(), false, std::string()});
}
bool FirstPullSwallowActivation() { return mac_sync::MacSync::Get()->PullHoldsWindows(); }
bool FirstPullSwallowCommand(int command) { return mac_sync::MacSync::Get()->SwallowCommand(command); }
void FirstPullKeepStartup(const base::CommandLine& command_line, const base::FilePath& cur_dir, Profile* profile, const std::vector<GURL>& first_run_urls) {
  mac_sync::MacSync::Get()->KeepStartup(command_line, cur_dir, profile, first_run_urls);
}
}  // namespace crescent
