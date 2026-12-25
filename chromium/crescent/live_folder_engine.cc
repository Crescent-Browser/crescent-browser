// Copyright 2026 Crescent Authors. MIT License.
// What the browser does with its Live Folders: see live_folder_engine.h.
#include "crescent/live_folder_engine.h"

#include <algorithm>
#include <functional>
#include <utility>

#include <native/core/config/program_queue.h>

#include "base/functional/bind.h"
#include "base/i18n/time_formatting.h"
#include "base/json/values_util.h"
#include "base/logging.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "components/prefs/pref_service.h"
#include "crescent/folder_registry.h"
#include "crescent/live_folder_file_entries.h"
#include "crescent/window_pins_policy.h"
#include "crescent/workspace_registry.h"
#include "url/gurl.h"

namespace crescent {
namespace {

// The folder's name as the person sees it, and when it last took an answer (null: never).
struct FolderFacts {
  std::string name;
  base::Time updated;
};
FolderFacts FactsOf(PrefService* prefs, const std::string& folder_id) {
  FolderFacts facts;
  if (const base::DictValue* record = FindSidebarFolder(prefs->GetDict(kSidebarFoldersPref), folder_id)) {
    if (const std::string* name = record->FindString("name")) facts.name = *name;
    if (const base::Value* updated = record->Find(kLiveUpdatedKey)) facts.updated = base::ValueToTime(*updated).value_or(base::Time());
  }
  return facts;
}

// Whether the tab is a pin in the folder `folder_id`. Only such a pin is the fill's to close or retitle: one that was unpinned, or moved out of the folder, is the person's.
bool IsPinIn(const LiveTab& tab, const std::string& folder_id) { return tab.pinned && tab.folder == folder_id; }

bool IsLiveRowIn(const base::DictValue& folders, const std::string& folder_id, const std::string& identity) {
  const std::vector<std::string> rows = LiveRowsOfFolder(folders, folder_id);
  return std::ranges::find(rows, identity) != rows.end();
}

// Closes or unpins the window's pinned copies of `identity`, which names no pin any more, by the pin-sync pass's own rules (PlanPinSync): an unloaded copy closes,
// a page that is open stays as an ordinary tab, and so does a copy that is the window's only tab.
void LetGoOfCopies(LiveFolderWindow& window, const std::string& identity) {
  const std::vector<LiveTab> tabs = window.Tabs();
  WindowHolds holds;
  std::vector<size_t> at;  // where each held copy is in `tabs`
  for (size_t i = 0; i < tabs.size(); ++i) {
    if (!tabs[i].pinned || tabs[i].identity != identity) continue;
    holds.held.push_back({PinFacts(), tabs[i].unloaded});
    at.push_back(i);
  }
  holds.has_other_tabs = tabs.size() > at.size();
  PinFacts gone;
  gone.identity = identity;
  for (const PinSyncStep& step : PlanPinSync(gone, {holds})) window.LetGoOfCopy(at[step.held], step.action == PinSyncAction::kUnpin);
}

std::set<std::string> IdentitiesIn(LiveFolderWindow& window) {
  std::set<std::string> identities;
  for (const LiveTab& tab : window.Tabs()) identities.insert(tab.identity);
  return identities;
}

// Gives `window` the items it does not have yet. Every window of a Profile keeps its own unloaded copy of each Live Folder (the items come from the feed or the program, not
// from the person), so a second window shows them too.
void FillWindow(LiveFolderWindow& window, const std::string& folder_id, const std::string& space_id, const std::vector<config::LiveStoredItem>& items) {
  const std::set<std::string> present = IdentitiesIn(window);
  std::vector<LivePin> missing;
  for (const config::LiveStoredItem& item : items) {
    const GURL url(item.url);
    if (item.identity.empty() || present.contains(item.identity) || !url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) continue;
    missing.push_back({item.identity, item.url, item.title, folder_id});
  }
  if (!missing.empty()) window.AddPins(missing, space_id);
}

// What config-status.json says of this Profile's script folders, and of the entries that have no folder and say why: one item for each entry that is for the Profile.
std::vector<config::LiveFolderStatus> StatusesOf(LiveFolderProfile& profile, const std::string& refusal) {
  std::vector<config::LiveFolderStatus> out;
  PrefService* prefs = profile.Prefs();
  const config::LiveFoldersResolved& resolved = LiveFolderFileEntries::Get().resolved();
  const std::string profile_name = profile.Name();
  const base::ListValue& dismissed = prefs->GetList(kLiveScriptDismissedPref);
  base::DictValue probe = prefs->GetDict(kSidebarFoldersPref).Clone();
  const LiveFoldersEnsured missing = EnsureLiveScriptFolders(resolved.entries, profile_name, dismissed, prefs->GetDict(kWorkspaceRegistryPref), probe, nullptr);
  const auto iso = [](base::Time time) { return time.is_null() ? std::string() : base::TimeFormatAsIso8601(time); };
  const auto fill = [&](const std::string& id, const std::string& folder_id, const base::DictValue* record) {
    config::LiveFolderStatus status;
    status.id = id;
    status.profile = profile_name;
    if (record) {
      if (const LiveRunState* state = FindLiveRunState(folder_id)) {
        status.last_run = iso(state->ran);
        status.last_ok = iso(state->ok);
        status.skipped = state->skipped;
      }
      if (const base::Value* updated = record->Find(kLiveUpdatedKey); updated && status.last_ok.empty()) status.last_ok = iso(base::ValueToTime(*updated).value_or(base::Time()));
      // What the folder shows: an item the person took out stays stored and closed, and is not counted.
      status.items = static_cast<int>(config::LiveItemsNotClosed(LiveStoredItemsOf(*record), LiveClosedOf(*record)).size());
      status.problem = LiveNotUpdatingText(*record, resolved.Find(id), profile_name, refusal);
      if (const std::string prefix = "Not updating: "; status.problem.starts_with(prefix)) status.problem.erase(0, prefix.size());
    }
    return status;
  };
  std::set<std::string> listed;
  if (const base::ListValue* list = prefs->GetDict(kSidebarFoldersPref).FindList("folders")) {
    for (const base::Value& value : *list) {
      const base::DictValue* record = value.GetIfDict();
      const std::string* script = record ? LiveScriptIdOf(*record) : nullptr;
      const std::string* folder = record ? record->FindString("id") : nullptr;
      if (!script || !folder || !listed.insert(*script).second) continue;
      out.push_back(fill(*script, *folder, record));
    }
  }
  for (const auto& [id, problem] : missing.problems) {
    if (listed.contains(id)) continue;
    config::LiveFolderStatus status = fill(id, std::string(), nullptr);
    status.problem = problem.starts_with("live." + id + ": ") ? problem.substr(("live." + id + ": ").size()) : problem;
    out.push_back(std::move(status));
  }
  // The entries whose folder the person deleted.
  for (const config::LiveFolderEntry& entry : resolved.entries) {
    if (listed.contains(entry.id) || !LiveEntryIsForProfile(entry, profile_name) || !IsLiveScriptDismissed(dismissed, entry.id)) continue;
    config::LiveFolderStatus status = fill(entry.id, std::string(), nullptr);
    status.problem = config::kLiveDismissedReason;
    out.push_back(std::move(status));
  }
  return out;
}

}  // namespace

bool IsLiveFeedAddress(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.has_username() || url.has_password()) return false;
  // A real host: a domain name with a dot, an IP address, or localhost.
  const std::string host(url.host());
  return url.HostIsIPAddress() || host == "localhost" || (host.find('.') != std::string::npos && host.find('%') == std::string::npos);
}

void NoteLiveItemRemoved(PrefService* prefs, const std::string& identity) {
  if (!prefs || identity.empty() || !prefs->FindPreference(kSidebarFoldersPref) || !HasWritableSidebarFolders(prefs)) return;
  base::DictValue folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  if (CloseLiveItem(folders, identity)) prefs->SetDict(kSidebarFoldersPref, std::move(folders));
}

LiveFolderEngine::LiveFolderEngine(LiveFolderHost* host) : host_(host) {}
LiveFolderEngine::~LiveFolderEngine() = default;

bool LiveFolderEngine::KeepAsPin(LiveFolderProfile& profile, LiveFolderWindow& window, size_t tab) {
  PrefService* prefs = profile.Prefs();
  if (!HasWritableSidebarFolders(prefs)) return false;
  const std::vector<LiveTab> tabs = window.Tabs();
  if (tab >= tabs.size() || !tabs[tab].pinned || !IsLiveRowIn(prefs->GetDict(kSidebarFoldersPref), tabs[tab].folder, tabs[tab].identity)) return false;
  const std::string identity = tabs[tab].identity;
  if (window.MakeOwnPin(tab).empty()) return false;
  // Read after the pin moved: making it the person's writes the folder's order.
  base::DictValue folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  if (CloseLiveItem(folders, identity)) prefs->SetDict(kSidebarFoldersPref, std::move(folders));
  profile.DropPin(identity);
  // Now, not at the next pass: until then another window's copy would be a pin under a closed identity, drawn and synced as the person's own.
  for (const auto& each : profile.Windows()) LetGoOfCopies(*each, identity);
  Publish(profile);  // one item fewer
  RedrawAll(profile);
  return true;
}

bool LiveFolderEngine::RemoveRow(LiveFolderProfile& profile, const std::string& folder_id, const std::string& identity) {
  PrefService* prefs = profile.Prefs();
  if (!HasWritableSidebarFolders(prefs)) return false;
  base::DictValue folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  if (!IsLiveRowIn(folders, folder_id, identity) || !CloseLiveItem(folders, identity)) return false;
  // Closed in the record first: nothing that looks at the folder while its tabs close finds the row live.
  prefs->SetDict(kSidebarFoldersPref, std::move(folders));
  profile.ForgetPin(identity);
  for (const auto& window : profile.Windows()) {
    const std::vector<LiveTab> tabs = window->Tabs();
    std::vector<size_t> closing;
    for (size_t i = 0; i < tabs.size(); ++i) {
      if (IsPinIn(tabs[i], folder_id) && tabs[i].identity == identity) closing.push_back(i);
    }
    if (closing.empty()) continue;
    window->MakeRoomFor(closing);  // only here: a Remove that does nothing opens nothing
    for (size_t i : closing) window->ClosePin(i);
  }
  Publish(profile);
  RedrawAll(profile);
  return true;
}

void LiveFolderEngine::Refresh(LiveFolderProfile& profile) {
  if (profile.IsPrivate() || profile.Windows().empty()) return;
  last_full_[profile.Key()] = host_->Ticks();
  if (MakeMissingFolders(profile)) RedrawAll(profile);
  RunDue(profile);
  Publish(profile);
  RedrawIfNoticesChanged(profile);
}

void LiveFolderEngine::Tick(LiveFolderProfile& profile) {
  if (profile.IsPrivate()) return;
  const auto full = last_full_.find(profile.Key());
  if (full == last_full_.end() || host_->Ticks() - full->second >= kLiveFullPassEvery) {
    Refresh(profile);
    return;
  }
  if (RunDue(profile)) RedrawIfNoticesChanged(profile);
}

void LiveFolderEngine::RefreshNow(LiveFolderProfile& profile, const std::string& folder_id) {
  if (profile.IsPrivate()) return;
  const base::DictValue* record = FindSidebarFolder(profile.Prefs()->GetDict(kSidebarFoldersPref), folder_id);
  if (!record) return;
  if (const std::string* feed = record->FindString(kLiveFeedKey)) {
    const GURL address(*feed);
    if (IsLiveFeedAddress(address)) RunFeed(profile, folder_id, address, /*force=*/true);
    return;
  }
  const std::string* script = LiveScriptIdOf(*record);
  if (!script) return;
  const config::LiveFolderEntry* entry = LiveFolderFileEntries::Get().Find(*script);
  if (entry && LiveEntryIsForProfile(*entry, profile.Name())) RunScript(profile, folder_id, *entry, /*force=*/true);
  RedrawIfNoticesChanged(profile);
}

void LiveFolderEngine::MakeScriptFolder(LiveFolderProfile& profile, const std::string& entry_id) {
  if (profile.IsPrivate()) return;
  PrefService* prefs = profile.Prefs();
  base::ListValue dismissed = prefs->GetList(kLiveScriptDismissedPref).Clone();
  if (UndismissLiveScript(dismissed, entry_id)) prefs->SetList(kLiveScriptDismissedPref, std::move(dismissed));
  Refresh(profile);  // the new folder is made, and is due at once
}

void LiveFolderEngine::Fill(LiveFolderProfile& profile, LiveFolderWindow& window) {
  if (profile.IsPrivate()) return;
  PrefService* prefs = profile.Prefs();
  const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
  const base::ListValue* list = prefs->GetDict(kSidebarFoldersPref).FindList("folders");
  if (!list) return;
  struct Folder {
    std::string id, space;
    std::vector<config::LiveStoredItem> items;
  };
  std::vector<Folder> folders;  // read whole before the window changes
  for (const base::Value& value : *list) {
    const base::DictValue* record = value.GetIfDict();
    if (!record || (!record->FindString(kLiveFeedKey) && !record->FindString(kLiveScriptKey))) continue;
    const std::string* id = record->FindString("id");
    const std::string* space = record->FindString("space_id");
    if (!id || !space || !HasSpaceID(registry, *space)) continue;
    folders.push_back({*id, *space, config::LiveItemsNotClosed(LiveStoredItemsOf(*record), LiveClosedOf(*record))});
  }
  for (const Folder& folder : folders) {
    // A window restored with some of the items is left as it was restored.
    const std::set<std::string> present = IdentitiesIn(window);
    if (std::ranges::any_of(folder.items, [&present](const config::LiveStoredItem& item) { return present.contains(item.identity); })) continue;
    FillWindow(window, folder.id, folder.space, folder.items);
  }
}

void LiveFolderEngine::SwitchChanged() {
  const bool allowed = host_->ProgramsRefusal().empty();
  const std::optional<bool> before = programs_allowed_;
  programs_allowed_ = allowed;
  if (before && *before == allowed) return;  // no change
  // Before live-folders.toml has been read, the first look refreshes nothing: a refresh now would say that every folder's entry is missing, and the file's
  // notice refreshes every window once it is read.
  if (!before && !LiveFolderFileEntries::Get().loaded()) return;
  // The first look can come after a window's folders were looked at while the switch was not yet read: a folder that was due then runs now, and the
  // programs' status loses the switch's sentence. Only a real turn-on makes every script folder due.
  for (const std::string& key : host_->ProfileKeys()) {
    const std::unique_ptr<LiveFolderProfile> profile = host_->FindProfile(key);
    if (!profile || profile->IsPrivate()) continue;
    if (allowed && before) {
      if (const base::ListValue* list = profile->Prefs()->GetDict(kSidebarFoldersPref).FindList("folders")) {
        for (const base::Value& value : *list) {
          const base::DictValue* record = value.GetIfDict();
          const std::string* id = record ? record->FindString("id") : nullptr;
          if (id && LiveScriptIdOf(*record)) MakeLiveRunDue(*id);
        }
      }
    }
    Refresh(*profile);
  }
  LiveFolderFileEntries::Get().DeclarePrograms();
}

void LiveFolderEngine::LastWindowClosed(const std::string& profile_key) {
  std::vector<std::pair<uint64_t, std::string>> programs;  // (the runner's number, the folder)
  for (const auto& [folder_id, run] : runs_) {
    if (run.program && run.profile == profile_key) programs.emplace_back(run.program_run, folder_id);
  }
  // The newest first: the ones that wait go before the one that runs, so that none of them starts in its place.
  std::ranges::sort(programs, std::ranges::greater());
  for (const auto& [program_run, folder_id] : programs) {
    runs_.erase(folder_id);
    AbandonLiveRun(folder_id);
    host_->CancelProgram(program_run);
  }
  last_full_.erase(profile_key);
}

LiveFolderNotice LiveFolderEngine::Notice(LiveFolderProfile& profile, const std::string& folder_id) {
  LiveFolderNotice out;
  const base::DictValue* record = FindSidebarFolder(profile.Prefs()->GetDict(kSidebarFoldersPref), folder_id);
  const std::string* script = record ? LiveScriptIdOf(*record) : nullptr;
  if (!script) return out;
  const LiveNotice notice = NoticeOfLiveFolder(*record, LiveFolderFileEntries::Get().Find(*script), profile.Name(), FindLiveRunState(folder_id), host_->ProgramsRefusal());
  out.mark = notice.mark;
  out.tooltip = base::UTF8ToUTF16(notice.tooltip);
  return out;
}

bool LiveFolderEngine::MakeMissingFolders(LiveFolderProfile& profile) {
  PrefService* prefs = profile.Prefs();
  if (!HasWritableSidebarFolders(prefs)) return false;
  const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
  if (registry.empty()) return false;
  base::DictValue folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  bool changed = false;
  const LiveFoldersEnsured ensured = EnsureLiveScriptFolders(LiveFolderFileEntries::Get().resolved().entries, profile.Name(), prefs->GetList(kLiveScriptDismissedPref), registry,
                                                             folders, &changed);
  for (const auto& problem : ensured.problems) LOG(WARNING) << "Crescent live folders: " << problem.second;
  if (!changed || !IsValidSidebarFolders(folders, registry)) return false;
  prefs->SetDict(kSidebarFoldersPref, std::move(folders));
  return true;
}

bool LiveFolderEngine::RunDue(LiveFolderProfile& profile) {
  if (profile.IsPrivate() || profile.Windows().empty()) return false;
  struct Due {
    std::string folder;
    std::optional<GURL> feed;
    std::optional<config::LiveFolderEntry> entry;
  };
  std::vector<Due> due;
  const std::string profile_name = profile.Name();
  if (const base::ListValue* list = profile.Prefs()->GetDict(kSidebarFoldersPref).FindList("folders")) {
    for (const base::Value& value : *list) {
      const base::DictValue* record = value.GetIfDict();
      const std::string* id = record ? record->FindString("id") : nullptr;
      if (!id) continue;
      Due next;
      next.folder = *id;
      if (const std::string* feed = record->FindString(kLiveFeedKey)) {
        const GURL address(*feed);
        if (!IsLiveFeedAddress(address)) continue;
        next.feed = address;
      } else if (const std::string* script = LiveScriptIdOf(*record)) {
        const config::LiveFolderEntry* entry = LiveFolderFileEntries::Get().Find(*script);
        if (!entry || !LiveEntryIsForProfile(*entry, profile_name)) continue;  // not updating: the folder's tooltip says why
        next.entry = *entry;
      } else {
        continue;
      }
      due.push_back(std::move(next));
    }
  }
  // Nothing below changes the folders before every one has been looked at: a run's answer comes later.
  bool changed = false;
  for (const Due& next : due) {
    if (next.feed) {
      RunFeed(profile, next.folder, *next.feed, /*force=*/false);
    } else {
      changed = RunScript(profile, next.folder, *next.entry, /*force=*/false) || changed;
    }
  }
  return changed;
}

void LiveFolderEngine::RunFeed(LiveFolderProfile& profile, const std::string& folder_id, const GURL& address, bool force) {
  if (!BeginLiveRun(folder_id, force, host_->Ticks(), kLiveFeedEvery)) return;
  const uint64_t token = ++last_token_;
  runs_[folder_id] = Running{token, profile.Key(), 0, false};
  profile.FetchFeed(address, base::BindOnce(&LiveFolderEngine::FeedRead, weak_.GetWeakPtr(), folder_id, token));
}

// One run serves every window of the Profile (BeginLiveRun is by folder). True when the folder's entry changed, or a run began.
bool LiveFolderEngine::RunScript(LiveFolderProfile& profile, const std::string& folder_id, const config::LiveFolderEntry& entry, bool force) {
  const base::FilePath declared_in = host_->DeclaringFile(entry.file);
  if (declared_in.empty()) return false;
  // Recorded also while the entry waits for a place of this computer, so that the place being chosen, or moved, is a change.
  const std::string input = config::LiveRunInput(entry);
  const bool changed = SetLiveRunInput(folder_id, input);
  // The old program, if it still waits, does not start: its answer would be dropped.
  if (const auto found = runs_.find(folder_id); changed && found != runs_.end() && found->second.program) host_->CancelProgramUnlessStarted(found->second.program_run);
  if (entry.inert || entry.argv.empty()) return changed;
  // Run my programs is off (or this system runs none): no run, so no failure, and no longer wait when it can run again.
  if (!host_->ProgramsRefusal().empty()) return changed;
  const base::TimeDelta every = base::Seconds(entry.every_seconds);
  if (!BeginLiveRun(folder_id, force, host_->Ticks(), every)) return changed;
  const uint64_t token = ++last_token_;
  runs_[folder_id] = Running{token, profile.Key(), 0, true};
  ScriptRequest request;
  request.kind = ScriptKind::kLiveFolder;
  request.id = entry.id;
  request.declared_in = declared_in;
  request.argv = config::LiveRunArguments(entry);
  request.secrets = entry.secrets;
  const uint64_t program_run =
      host_->RunProgram(std::move(request), base::BindOnce(&LiveFolderEngine::ScriptRan, weak_.GetWeakPtr(), folder_id, entry.id, input, token));
  if (const auto found = runs_.find(folder_id); found != runs_.end() && found->second.token == token) found->second.program_run = program_run;
  return true;
}

std::optional<LiveFolderEngine::Running> LiveFolderEngine::Take(const std::string& folder_id, uint64_t token) {
  const auto found = runs_.find(folder_id);
  if (found == runs_.end() || found->second.token != token) return std::nullopt;
  Running run = found->second;
  runs_.erase(found);
  return run;
}

void LiveFolderEngine::ScriptRan(std::string folder_id, std::string entry_id, std::string input, uint64_t token, ScriptResult result) {
  LiveFolderFileEntries::Get().NoteProgramPath(entry_id, result.resolved);
  const std::optional<Running> run = Take(folder_id, token);
  if (!run) return;  // cancelled with its Profile's last window
  // The answer goes to the Profile's windows as they are now, whichever window asked.
  const std::unique_ptr<LiveFolderProfile> profile = host_->FindProfile(run->profile);
  if (!profile || config::LiveRunWasNotMade(result.skipped, result.cancelled)) {
    AbandonLiveRun(folder_id);
    // What it runs changed while it waited: the new program is due at once.
    if (const config::LiveFolderEntry* now = LiveFolderFileEntries::Get().Find(entry_id); profile && now && config::LiveRunInput(*now) != input) {
      Refresh(*profile);
      return;
    }
    // The runner's queue was full: what asked for the run still wants it, at the next tick.
    if (result.skipped == config::kTooManyRefreshesMessage) MakeLiveRunDue(folder_id);
    if (profile) RedrawIfNoticesChanged(*profile);
    return;
  }
  const config::LiveFolderEntry* entry = LiveFolderFileEntries::Get().Find(entry_id);
  if (!entry || !LiveEntryIsForProfile(*entry, profile->Name()) || config::LiveRunInput(*entry) != input) {
    // The file changed while the program ran: this is the old entry's answer. The new one is due at once.
    AbandonLiveRun(folder_id);
    Refresh(*profile);
    return;
  }
  const base::TimeDelta every = base::Seconds(entry->every_seconds);
  const size_t max_items = entry->max_items;
  const std::string program = entry->argv.front();
  const FolderFacts facts = FactsOf(profile->Prefs(), folder_id);
  const LiveTaken taken = TakeLiveRun(folder_id, facts.name, facts.updated, program, max_items, every, host_->Ticks(), host_->Now(), result,
                                      [this](base::Time time) { return host_->ClockText(time); });
  if (taken.ok) {
    Apply(*profile, folder_id, std::string(), taken.shown);
  } else {
    LOG(WARNING) << "Crescent live folders: " << taken.words;
  }
  Publish(*profile);
  RedrawIfNoticesChanged(*profile);
}

void LiveFolderEngine::FeedRead(std::string folder_id, uint64_t token, std::optional<LiveFeedAnswer> answer) {
  const std::optional<Running> run = Take(folder_id, token);
  if (!run) return;
  const std::unique_ptr<LiveFolderProfile> profile = host_->FindProfile(run->profile);
  if (!profile) {
    AbandonLiveRun(folder_id);
    return;
  }
  EndLiveRun(folder_id, answer.has_value(), host_->Ticks(), kLiveFeedEvery, host_->Now(), std::string());
  if (answer) Apply(*profile, folder_id, answer->title, answer->items);
}

// Brings the folder's pins in line with the answer in every window of the Profile: new items become unloaded pins, items that left the list close. The person's own pins stay,
// and so does whatever they unpinned or moved out of the folder.
// An answer is a feed's items (their addresses as the feed wrote them) or a program's (LiveItemsToShow). For a script folder an item whose address is one of the person's own
// pins in the folder is not added, and an item that is not open yet follows the program's latest title; a feed folder does neither.
void LiveFolderEngine::Apply(LiveFolderProfile& profile, const std::string& folder_id, const std::string& feed_title, const std::vector<config::LiveItem>& items) {
  PrefService* prefs = profile.Prefs();
  if (!HasWritableSidebarFolders(prefs)) return;
  // Read before the folders are copied: the browser brings its pins up to date to answer, and that can record what the person closed (NoteLiveItemRemoved).
  const std::vector<LiveKeptPin> kept = profile.KeptPins();
  base::DictValue folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
  const base::DictValue* record = FindSidebarFolder(folders, folder_id);
  if (!record || (!record->FindString(kLiveFeedKey) && !record->FindString(kLiveScriptKey))) return;
  const bool script = record->FindString(kLiveScriptKey) != nullptr;
  const std::string folder_name = *record->FindString("name");
  std::set<std::string> previous;
  for (const config::LiveStoredItem& item : LiveStoredItemsOf(*record)) previous.insert(item.identity);
  // What the person has: the tabs and pins that are not pinned items of this folder (unpinned, or moved out of it), and their own pins inside it.
  std::set<std::string> held;
  std::set<std::string> own;
  for (const LiveKeptPin& pin : kept) {
    if (pin.folder != folder_id) {
      held.insert(pin.identity);
    } else if (script && !previous.contains(pin.identity)) {
      if (const GURL url(pin.url); url.is_valid()) own.insert(url.spec());
    }
  }
  for (const auto& window : profile.Windows()) {
    for (const LiveTab& tab : window->Tabs()) {
      if (!IsPinIn(tab, folder_id)) held.insert(tab.identity);
    }
  }
  // An item already stored keeps its identity whatever the folder's id is now: Delete Space with Move gives a Live Folder a new id in the receiving Space, and an identity
  // derived from the new id would close every pin and make them again. A new item's identity is made from the folder and the address.
  const auto identity_for = [&profile, &folder_id](const std::string& url) { return profile.IdentityFor("live-folder/" + folder_id + "/" + url); };
  const std::optional<LiveApplied> applied = ApplyLiveItems(folders, folder_id, items, own, host_->Now(), identity_for, held);
  if (!applied) return;
  const config::LivePlan& plan = applied->plan;
  // Items that left the list close in every window. What the person had closed or unpinned, and what they hold elsewhere, is theirs: it is left as it is.
  // (A stored item they hold is still in the plan's items; `held` also covers a record from before that kept no address.)
  std::set<std::string> gone(plan.removed.begin(), plan.removed.end());
  for (const std::string& identity : applied->closed) gone.erase(identity);
  for (const std::string& identity : plan.held) gone.erase(identity);
  // A new feed folder takes the feed's name, and it is recorded that the name is the feed's: so is a folder already called that, which an earlier build named.
  if (!script) {
    if (const auto name = NormalizeSpaceName(base::UTF8ToUTF16(std::string(base::TruncateUTF8ToByteSize(feed_title, 200))))) {
      if (folder_name == kLiveFeedPlaceholderName) {
        base::DictValue renamed = folders.Clone();
        if (RenameSidebarFolder(renamed, registry, folder_id, *name)) folders = std::move(renamed);
      }
      NoteSidebarFolderNameFromFeed(folders, folder_id, base::UTF16ToUTF8(*name));
    }
  }
  if (!IsValidSidebarFolders(folders, registry)) return;
  prefs->SetDict(kSidebarFoldersPref, std::move(folders));
  // After the record is saved: it no longer holds them when their pins close. Only a pin that is still in this folder is the fill's: the Profile stops keeping it, whether
  // or not a window holds one (window_pins.h), and each window closes its copy.
  if (!gone.empty()) {
    for (const LiveKeptPin& pin : kept) {
      if (pin.folder == folder_id && gone.contains(pin.identity)) profile.ForgetPin(pin.identity);
    }
    for (const auto& window : profile.Windows()) {
      const std::vector<LiveTab> tabs = window->Tabs();
      for (size_t i = 0; i < tabs.size(); ++i) {
        if (IsPinIn(tabs[i], folder_id) && gone.contains(tabs[i].identity)) window->ClosePin(i);
      }
    }
  }
  if (script && !plan.retitled.empty()) {
    std::map<std::string, std::string> titles;
    for (const config::LiveStoredItem& item : plan.retitled) titles.emplace(item.identity, item.title);
    for (const std::string& identity : applied->closed) titles.erase(identity);  // one the person took out and put back is theirs: it keeps its title
    std::set<std::string> retitled;
    for (const auto& window : profile.Windows()) {
      const std::vector<LiveTab> tabs = window->Tabs();
      for (size_t i = 0; i < tabs.size(); ++i) {
        const auto title = titles.find(tabs[i].identity);
        if (IsPinIn(tabs[i], folder_id) && title != titles.end() && window->RetitleUnopened(i, title->second)) retitled.insert(title->first);
      }
    }
    for (const std::string& identity : retitled) profile.UpdatePinTitle(identity, titles.at(identity));
  }
  // Only items new to the list are added: one the person closed stays closed.
  const std::vector<config::LiveStoredItem> added = config::LiveItemsNotClosed(plan.added, applied->closed);
  for (const auto& window : profile.Windows()) FillWindow(*window, folder_id, applied->space_id, added);
}

void LiveFolderEngine::Publish(LiveFolderProfile& profile) {
  LiveFolderFileEntries::Get().ReportFolders(profile.Key(), StatusesOf(profile, host_->ProgramsRefusal()));
  LiveFolderFileEntries::Get().DeclarePrograms();
}

void LiveFolderEngine::RedrawAll(LiveFolderProfile& profile) {
  for (const auto& window : profile.Windows()) window->Redraw();
}

// The header says what the last run came to (the mark and its words) and why a folder does not update: every window of the Profile is drawn again when that is not what
// was drawn before.
void LiveFolderEngine::RedrawIfNoticesChanged(LiveFolderProfile& profile) {
  const base::ListValue* list = profile.Prefs()->GetDict(kSidebarFoldersPref).FindList("folders");
  if (!list) return;
  bool changed = false;
  for (const base::Value& value : *list) {
    const base::DictValue* record = value.GetIfDict();
    const std::string* id = record ? record->FindString("id") : nullptr;
    if (!id || !LiveScriptIdOf(*record)) continue;
    const LiveFolderNotice notice = Notice(profile, *id);
    std::u16string shown = notice.tooltip.empty() ? std::u16string() : (notice.mark ? u"!" : u"?") + notice.tooltip;
    std::u16string& drawn = drawn_[*id];
    if (drawn != shown) {
      drawn = std::move(shown);
      changed = true;
    }
  }
  if (changed) RedrawAll(profile);
}

}  // namespace crescent
