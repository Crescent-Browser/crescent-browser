// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/archive_elsewhere.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/common/chrome_constants.h"
#include "components/download/public/common/download_item.h"
#include "components/performance_manager/public/decorators/page_live_state_decorator.h"
#include "components/performance_manager/public/graph/frame_node.h"
#include "components/performance_manager/public/graph/page_node.h"
#include "components/performance_manager/public/performance_manager.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/download_item_utils.h"
#include "content/public/browser/download_manager.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "crescent/archive_elsewhere_text.h"
#include "crescent/archive_export.h"
#include "crescent/notices.h"
#include "crescent/other_computers_policy.h"
#include "crescent/phone_sync.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/prefs_on_disk.h"
#include "crescent/profile_restoring.h"
#include "crescent/quick_window.h"
#include "crescent/residency.h"
#include "crescent/tab_use.h"
#include "crescent/tab_use_policy.h"
#include "crescent/url_display.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "ui/base/base_window.h"
#include "third_party/blink/public/common/page_state/page_state.h"
#include "third_party/blink/public/common/page_state/page_state_serialization.h"
#include "url/gurl.h"

#include <native/core/sync/archive_request.h>
#include <native/core/sync/providers/openssl_crypto.h>

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "crescent/desktop_sync_join.h"
#include "crescent/mac_sync.h"
#include "crescent/sync_replica_service.h"
#endif

namespace crescent {

#if defined(OFFICIAL_BUILD)
BASE_FEATURE(kArchiveElsewhere, "CrescentArchiveElsewhere", base::FEATURE_DISABLED_BY_DEFAULT);
#else
BASE_FEATURE(kArchiveElsewhere, "CrescentArchiveElsewhere", base::FEATURE_ENABLED_BY_DEFAULT);
#endif

namespace {

constexpr base::TimeDelta kLookEvery = base::Seconds(5);
constexpr base::TimeDelta kAskAgain = base::Minutes(2);       // the vault is asked again without a reason
constexpr base::TimeDelta kAnswerWithin = base::Minutes(1);
constexpr base::TimeDelta kPullAgain = base::Seconds(30);     // after a pull that did not reach the end of the journal, doubling up to
constexpr base::TimeDelta kPullAgainAtMost = base::Minutes(10);
constexpr base::TimeDelta kCleanEvery = base::Days(1);         // what nobody is left to clean up is looked for
constexpr base::TimeDelta kPruneEvery = base::Hours(1);         // what is past its time is dropped from the disk
constexpr base::TimeDelta kLibraryGone = base::Minutes(10);   // a library that is not there for this long is gone
constexpr base::TimeDelta kTogether = base::Seconds(8);        // answers that come this close to each other are one notice
constexpr base::TimeDelta kNoteShown = base::Days(1);         // why a page was kept, on its row
constexpr base::TimeDelta kGoingShown = base::Minutes(1);    // that it was archived, until its row goes: the other computer tells of the closed tab a moment later
constexpr base::TimeDelta kSoundJustEnded = base::Minutes(1);

struct Place {
  bool available = false;
  bool joined = false;
  bool moving = false;  // the Hub is being moved: nothing is asked or answered
  std::string library;
};

Place WhereThisComputerStands() {
  Place place;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (mac_sync::MacSync::Get()->view().linked) {
    place.library = DesktopSyncJoin::Get()->view().vault;
    place.available = !place.library.empty();
    place.joined = true;
    place.moving = mac_sync::MacSync::Get()->move_paused();
    return place;
  }
#endif
  phone_sync::PhoneSync* hub = phone_sync::PhoneSync::Get();
  place.available = hub->view().kind == phone_sync::View::Kind::kOn;
  place.moving = hub->move_hold();
  place.library = "hub";
  return place;
}

// Whether a Profile is one this computer shares in that library now (never one of another account).
bool Shares(const Place& place, const Profile* profile) {
  std::set<std::string> folders;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (place.joined) folders = mac_sync::MacSync::Get()->SourceFolders();
#endif
  if (!place.joined) folders = phone_sync::PhoneSync::Get()->FoldersNotToRead();
  return folders.contains(profile->GetPath().BaseName().AsUTF8Unsafe()) == place.joined;
}

// The sync core's answer, or "" when it could not be asked. Never inside this call. A joined computer's commands are queued in its replica, and only then sent. `pull`: only after a pull that
// reached the end of the journal, else ""; the Hub computer is always there. With several `args`: one after the other, and the answer to the last.
void AskTheVault([[maybe_unused]] bool joined, const std::string& action, const std::vector<std::string>& args, base::OnceCallback<void(std::string)> done, [[maybe_unused]] bool pull = false) {
  base::OnceCallback<void(std::string)> reply = base::BindPostTaskToCurrentDefault(std::move(done));
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (joined) {
    auto split = base::SplitOnceCallback(std::move(reply));
    const bool posted = DesktopSyncJoin::Get()->PostToReplica<std::string>(
        base::BindOnce(
            [](std::string action, std::vector<std::string> args, bool pull, SyncReplicaService* replica, base::FilePath) {
              if (pull) {
                const std::optional<base::DictValue> pulled = base::JSONReader::ReadDict(replica->Pull(/*calls=*/8), base::JSON_PARSE_RFC);
                if (!pulled || !pulled->FindBool("ok").value_or(false) || !pulled->FindBool("complete").value_or(false)) return std::string();
              }
              std::string answer;
              for (const std::string& one : args) answer = replica->CallText(action, one);
              if (action == "command") replica->CallText("sync", "{}");
              return answer;
            },
            action, args, pull),
        std::move(split.first));
    if (!posted) std::move(split.second).Run(std::string());
    return;
  }
#endif
  for (size_t i = 0; i + 1 < args.size(); ++i) phone_sync::PhoneSync::Get()->CallHub(action, args[i], base::DoNothing());
  phone_sync::PhoneSync::Get()->CallHub(action, args.back(), std::move(reply));
}
void AskTheVault(bool joined, const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done, bool pull = false) {
  AskTheVault(joined, action, std::vector<std::string>{args}, std::move(done), pull);
}

bool Taken(const std::string& answer) {
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(answer, base::JSON_PARSE_RFC);
  return parsed && parsed->FindBool("ok").value_or(false);
}

// A line in the trace of a test run (mac_sync.cc: nothing without its switches). Never an address or a title.
void Trace([[maybe_unused]] base::DictValue event) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  mac_sync::MacSync::Get()->TraceHub(std::move(event));
#endif
}

int64_t NowSinceEpoch() { return base::Time::Now().InMillisecondsSinceUnixEpoch(); }

// Test builds on a throwaway keychain only: safety rules taken out, to show that a test needs them (--crescent-archive-elsewhere-qa-without=age,used).
sync::ArchiveRules Rules() {
  sync::ArchiveRules rules;
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  if (!command_line->HasSwitch("use-mock-keychain")) return rules;
  const std::map<std::string, bool*> names{{"member", &rules.member}, {"age", &rules.age},     {"handled", &rules.handled}, {"fresh", &rules.fresh}, {"ready", &rules.ready}, {"one", &rules.one},
                                           {"pin", &rules.pin},       {"split", &rules.split}, {"address", &rules.address}, {"lose", &rules.lose},   {"since", &rules.since}, {"used", &rules.used}};
  for (const std::string& name : base::SplitString(command_line->GetSwitchValueASCII("crescent-archive-elsewhere-qa-without"), ",", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    if (const auto rule = names.find(name); rule != names.end()) *rule->second = false;
  }
#endif
  return rules;
}

// ---- The tab a request names ----

// Whether text a person typed is kept with the page's entry in the tab's history: what a page that is not loaded, or that got its forms back after a start, holds. It may come back with the page
// from the Archive, and it may not (the page can have changed): such a tab is kept.
bool HoldsDraft(content::WebContents* contents) {
  const content::NavigationEntry* entry = contents->GetController().GetLastCommittedEntry();
  const std::string encoded = entry ? entry->GetPageState().ToEncodedData() : std::string();
  if (encoded.empty()) return false;
  blink::ExplodedPageState state;
  if (!blink::DecodePageState(encoded, &state)) return true;
  std::vector<const blink::ExplodedFrameState*> frames{&state.top};
  for (size_t i = 0; i < frames.size(); ++i) {
    if (FormStateHasText(frames[i]->document_state)) return true;
    for (const blink::ExplodedFrameState& child : frames[i]->children) frames.push_back(&child);
  }
  return false;
}

// Whether anybody pressed or typed in the page since it loaded.
bool WasTouched(content::WebContents* contents) {
  bool touched = false;
  contents->GetPrimaryMainFrame()->ForEachRenderFrameHost([&](content::RenderFrameHost* frame) {
    const auto node = performance_manager::PerformanceManager::GetFrameNodeForRenderFrameHost(frame);
    touched = touched || !node || node->HadUserActivation();
  });
  return touched;
}

// What closing the page would lose: the word of the answer (archive_request.h: ArchiveTab::lose) and what it was, for the trace. What keeps the browser from unloading a page on its own
// (crescent/residency.h, DiscardEligibilityPolicy), but for being on screen; a draft; and a download.
struct Loss {
  std::string word, why;
};
Loss WhatWouldBeLost(tabs::TabInterface* tab) {
  content::WebContents* contents = tab->GetContents();
  const ResidencyFacts facts = TabResidencyFacts(tab);
  if (facts.loaded && facts.edited) return {"unsaved", "edited"};
  if (facts.loaded && facts.beforeunload) return {"unsaved", "asks"};
  if (HoldsDraft(contents)) return {"unsaved", "draft"};
  if (facts.kept_loaded) return {"loaded", "kept"};
  content::DownloadManager::DownloadVector downloads;
  contents->GetBrowserContext()->GetDownloadManager()->GetAllDownloads(&downloads);
  for (download::DownloadItem* item : downloads) {
    if (item->GetState() == download::DownloadItem::IN_PROGRESS &&
        (content::DownloadItemUtils::GetWebContents(item) == contents || content::DownloadItemUtils::GetOriginalWebContents(item) == contents)) return {"busy", "download"};
  }
  if (!facts.loaded) return {};
  // On its way to another page. (A page that loads again, as every tab does after a start, is on its way to its own address.)
  if (const content::NavigationEntry* pending = contents->GetController().GetPendingEntry(); pending && pending->GetURL() != contents->GetLastCommittedURL()) return {"busy", "leaving"};
  if (facts.playing_media || facts.picture_in_picture || facts.capturing) return {"busy", "media"};
  if (facts.owns_peek) return {"busy", "peek"};
  const auto page = performance_manager::PerformanceManager::GetPrimaryPageNodeForWebContents(contents);
  if (!page) return {"busy", "unknown"};  // (nothing is known of a page that is loaded)
  // Chromium's viewer does not tell the browser that a form in a PDF was filled in or a note made: only one that nobody pressed or typed in surely holds nothing.
  if (page->GetContentsMimeType() == "application/pdf" && WasTouched(contents)) return {"unsaved", "pdf"};
  const auto audible = page->GetAudibleState();
  if (audible.last_change_time && base::TimeTicks::Now() - *audible.last_change_time < kSoundJustEnded) return {"busy", "media"};
  if (page->UsesWebRTC()) return {"busy", "call"};
  const auto* live = performance_manager::PageLiveStateDecorator::Data::FromPageNode(page.get());
  if (live && (live->IsConnectedToUSBDevice() || live->IsConnectedToBluetoothDevice())) return {"busy", "device"};
  if (live && (live->IsDevToolsOpen() || !live->IsAutoDiscardable())) return {"busy", "protected"};
  return {};
}

// Every regular Profile that has a window, and whether all its windows and their tabs are there to be looked at.
std::map<Profile*, bool> ProfilesWithWindows() {
  std::map<Profile*, bool> profiles;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    Profile* profile = window->GetProfile();
    TabStripModel* model = window->GetTabStripModel();
    if (!profile->IsRegularProfile() || !model || window->GetType() != BrowserWindowInterface::TYPE_NORMAL) return true;
    const auto [seen, first] = profiles.emplace(profile, !ProfileIsRestoring(profile) && !phone_sync::SavedTabsStillToCome(profile));
    seen->second = seen->second && !window->IsDeleteScheduled() && !model->closing_all();
    return true;
  });
  return profiles;
}
// The same as text: a request that waits for a window is looked at again when this changes.
std::string WindowsNow() {
  std::string out;
  for (const auto& [profile, whole] : ProfilesWithWindows()) out += profile->GetPath().BaseName().AsUTF8Unsafe() + (whole ? "+" : "-") + phone_sync::ProfileSyncIdOf(profile->GetPrefs()) + "\n";
  return out;
}

struct Found {
  base::WeakPtr<tabs::TabInterface> tab;  // the one that has the id, when just one has
  sync::ArchiveTab has;
  std::string lost;  // what closing it would lose, for the trace
};

// `hub_profile`: the Profile the vault has the tab in, "" when it has none.
Found LookFor(const Place& place, const std::string& id, std::string hub_profile) {
  Found found;
  const phone_sync::NodeIds* ids = nullptr;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (place.joined) ids = mac_sync::MacSync::Get()->known_node_ids();
#endif
  if (!place.joined) ids = phone_sync::PhoneSync::Get()->known_node_ids();
  if (!ids) return found;  // not read yet (the first round of a run does it), or lost: a tab with an id from elsewhere would look closed
  tabs::TabInterface* tab = nullptr;
  std::map<std::string, int> identities;  // every tab's own identity -> how many tabs have it, in whatever Profile: a copy of a Profile's folder has the same ones
  bool unsettled = false;                 // a tab of a Profile that has no id yet may be the one
  const std::map<Profile*, bool> windows = ProfilesWithWindows();
  // Its Profile: the vault says which it is, or the id does ("<Profile>_<tab>"). With no window of it here no tab is searched, and the request waits; also while a Profile with a window has no
  // id yet, which may be the one.
  if (hub_profile.empty() && id.rfind('_') != std::string::npos) hub_profile = id.substr(0, id.rfind('_'));
  if (ids->unrecovered().contains(hub_profile)) return found;
  Profile* home = nullptr;
  for (const auto& [one, whole] : windows) {
    if (IsHomeProfile(phone_sync::ProfileSyncIdOf(one->GetPrefs()), Shares(place, one), hub_profile)) home = one;
  }
  if (!home) return found;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    Profile* profile = window->GetProfile();
    TabStripModel* model = window->GetTabStripModel();
    if (!profile->IsRegularProfile() || !model) return true;
    const std::string profile_id = phone_sync::ProfileSyncIdOf(profile->GetPrefs());
    for (tabs::TabInterface* one : *model) {
      const std::string identity = TabArchiveIdentity(one->GetContents());
      if (identity.empty()) continue;
      ++identities[identity];
      if (profile_id.empty()) unsettled = unsettled || id.ends_with("_" + identity);
      else if (ids->HubId(profile_id, identity) == id) tab = one;
    }
    return true;
  });
  if (tab) found.has.count = identities[TabArchiveIdentity(tab->GetContents())];
  Profile* profile = tab ? tab->GetBrowserWindowInterface()->GetProfile() : home;
  const auto whole = windows.find(profile);
  found.has.ready = whole != windows.end() && whole->second && !unsettled;
  if (found.has.count != 1) return found;
  BrowserWindowInterface* window = tab->GetBrowserWindowInterface();
  content::WebContents* contents = tab->GetContents();
  found.tab = tab->GetWeakPtr();
  found.has.pinned = tab->IsPinned();
  found.has.split = tab->IsSplit();
  found.has.today = !tab->IsPinned() && window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !IsQuickWindow(window) && Shares(place, profile);
  found.has.url = DisplaySpec(contents->GetLastCommittedURL());  // (as phone_sync_collector.cc publishes it)
  found.has.archivable = ArchiveIsUsable(window) && TabsNotArchivable({contents->GetWeakPtr()}) == 0;
  const Loss loss = WhatWouldBeLost(tab);
  found.lost = loss.why;
  found.has.lose = loss.word;
  found.has.used_lately = TabUse::Get().InUse(tab);
  found.has.used_at = TabUse::Get().LastUse(tab);
  return found;
}

// (never one of a Profile that is not in the library: the titles are not that account's)
BrowserWindowInterface* WindowToTellIn() {
  const Place place = WhereThisComputerStands();
  BrowserWindowInterface* found = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (window->GetType() == BrowserWindowInterface::TYPE_NORMAL && window->GetProfile()->IsRegularProfile() && Shares(place, window->GetProfile()) && !window->IsDeleteScheduled() && window->GetWindow() && window->GetWindow()->IsVisible()) found = window;
    return !found;
  });
  return found;
}

class ArchiveElsewhere {
 public:
  static ArchiveElsewhere& Get() {
    static base::NoDestructor<ArchiveElsewhere> instance;
    return *instance;
  }

  void Start() {
    if (started_) return;
    started_ = true;
    if (!Enabled()) {
      // Nothing runs and nothing is kept. What an earlier start told the others is taken back with the next round of sync, once.
      take_back_ = LocalState()->GetBoolean(kArchiveCanSaidPref);
      TabUse::Get().Follow(false);
      if (!LocalState()->GetDict(kArchiveRequestsPref).empty()) LocalState()->ClearPref(kArchiveRequestsPref);
      return;
    }
    phone_sync::ShareStore::Get()->EnsureLoaded();
    timer_.Start(FROM_HERE, kLookEvery, base::BindRepeating(&ArchiveElsewhere::Look, base::Unretained(this)));
  }
  void RoundApplied() {
    if (take_back_ && !asking_) {
      const Place place = WhereThisComputerStands();
      if (place.available && !place.moving) Read(place, /*pull=*/false);
      return;
    }
    if (!timer_.IsRunning()) return;
    news_ = true;
    Soon(base::Milliseconds(100));
  }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure changed) { return changed_.Add(std::move(changed)); }

  ArchiveElsewhereRow RowOf(const std::string& device, const std::string& name, const std::string& tab, bool silent, int64_t heard) const {
    ArchiveElsewhereRow row;
    if (!Enabled() || !known_) return row;
    const int64_t now = NowSinceEpoch();
    const sync::ArchiveOffer offer = sync::ArchiveOfferOf(records_, memory_, device, tab, silent, now);
    if (offer == sync::ArchiveOffer::kWaiting) {
      row.state = ArchiveElsewhereRow::State::kWaiting;
      int64_t asked = now;
      bool queued = true;
      for (const std::string& key : sync::OpenArchiveRequests(records_, memory_, tab, now)) {
        const auto known = records_.requests.find(key);
        const auto mine = memory_.asked.find(key);
        asked = std::min(asked, known != records_.requests.end() ? known->second.at : mine != memory_.asked.end() ? mine->second.request.at : now);
        queued = queued && known == records_.requests.end();
      }
      row.note = archive_elsewhere::WaitingText(name, asked, now, queued, heard);
      return row;
    }
    if (offer == sync::ArchiveOffer::kAsk) row.state = ArchiveElsewhereRow::State::kMayAsk;
    if (const auto note = notes_.find(tab); note != notes_.end()) {
      row.note = note->second.text;
      if (note->second.going) row.state = ArchiveElsewhereRow::State::kPlain;  // (nothing is asked of a row that is about to go)
    }
    return row;
  }

  void Ask(const ArchiveElsewhereAsk& ask) {
    const Place place = WhereThisComputerStands();
    const int64_t now = NowSinceEpoch();
    const bool ready = Enabled() && known_ && place.available && !place.moving && place.library == stands_;
    const sync::ArchiveOffer offer = ready ? sync::ArchiveOfferOf(records_, memory_, ask.device, ask.tab, /*silent=*/false, now) : sync::ArchiveOffer::kNone;
    if (offer == sync::ArchiveOffer::kNone) Show(archive_elsewhere::NotSentText(ask.title));
    if (offer != sync::ArchiveOffer::kAsk) return;
    const sync::ArchiveRequest request = sync::MakeArchiveRequest(crypto_, ask.tab, ask.device, ask.url, records_.self, now);
    memory_.asked[request.key] = {request, ask.title, ask.url, ask.name, ask.folder, ask.space, false, false};
    sending_.insert(request.key);
    notes_.erase(ask.tab);
    SaveNow();
    Changed();
    AskTheVault(place.joined, "command", sync::ArchiveAskCommand(request), base::BindOnce(&ArchiveElsewhere::OnAsked, weak_.GetWeakPtr(), library_, request.key));
  }

  void Undo(const std::string& tab) {
    if (!known_) return;
    const std::vector<std::string> keys = sync::OpenArchiveRequests(records_, memory_, tab, NowSinceEpoch());
    if (keys.empty()) return;
    // Remembered first, also for another computer's request: the deletion is planned again (HearAnswers) until the record is gone, so neither a quit nor a lost connection brings the request back.
    std::vector<std::string> commands;
    for (const std::string& key : keys) {
      const auto asked = memory_.asked.find(key);
      if (asked != memory_.asked.end()) commands.push_back(sync::ArchiveNeverCommand(asked->second.request));
      else memory_.asked[key].request = records_.requests.at(key);
      memory_.asked[key].undone = true;
    }
    commands.push_back(sync::ArchiveDeleteCommand(keys));
    SaveNow();
    Changed();
    // While the Hub is being moved, or is not there for a moment, nothing can be sent: the deletion is planned at the first read after it.
    const Place place = WhereThisComputerStands();
    if (!place.available || place.moving || place.library != stands_) return;
    AskTheVault(place.joined, "command", commands, base::BindOnce(&ArchiveElsewhere::OnUndone, weak_.GetWeakPtr()));
  }

 private:
  friend class base::NoDestructor<ArchiveElsewhere>;
  ArchiveElsewhere() : crypto_(provider_.table()) {}

  static bool Enabled() { return base::FeatureList::IsEnabled(kArchiveElsewhere); }
  // This computer archives a tab when asked: the feature is on, and the person shares the open tabs.
  static bool Can() { return Enabled() && phone_sync::ShareStore::Get()->settings().open_tabs; }

  void Changed() { changed_.Notify(); }
  void Soon(base::TimeDelta delay) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&ArchiveElsewhere::Look, weak_.GetWeakPtr()), delay);
  }

  static PrefService* LocalState() { return g_browser_process->local_state(); }
  // What is remembered is kept by the library's own id, whichever computer hosts it: moving the Hub changes nothing. (The Hub's computer kept it as "hub" for a while: that is carried over.)
  void Load(const std::string& library, bool joined) {
    library_ = library;
    if (!joined && LocalState()->GetDict(kArchiveRequestsPref).contains("hub")) {
      base::DictValue all = LocalState()->GetDict(kArchiveRequestsPref).Clone();
      std::optional<base::Value> before = all.Extract("hub");
      if (!all.contains(library)) all.Set(library, std::move(*before));
      LocalState()->SetDict(kArchiveRequestsPref, std::move(all));
    }
    const std::string* text = LocalState()->GetDict(kArchiveRequestsPref).FindString(library);
    memory_ = sync::ReadArchiveMemory(crypto_, text ? *text : std::string());
    if (LocalState()->GetDict(kArchiveRequestsPref).contains(library) && !text) memory_.damaged = true;
    sending_.clear();
    notes_.clear();
  }
  void Save() {
    base::DictValue all = LocalState()->GetDict(kArchiveRequestsPref).Clone();
    const std::string text = sync::WriteArchiveMemory(memory_);
    if (text.empty()) all.Remove(library_);
    else all.Set(library_, text);
    if (all != LocalState()->GetDict(kArchiveRequestsPref)) LocalState()->SetDict(kArchiveRequestsPref, std::move(all));
  }

  // What a person just did is on the disk before anything can come of it, not within the ten seconds a preference may take.
  void SaveNow() {
    Save();
    LocalState()->CommitPendingWrite();
  }
  // Nothing is kept for longer than docs/privacy.md says, of whatever library, and also while there is none.
  void PruneKept() {
    const int64_t now = pruned_ = NowSinceEpoch();
    if (!library_.empty()) {
      memory_ = sync::PruneArchiveMemory(std::move(memory_), now);
      Save();
    }
    base::DictValue all = LocalState()->GetDict(kArchiveRequestsPref).Clone(), kept;
    for (const auto [library, text] : all) {
      const std::string left = library == library_ ? (text.is_string() ? text.GetString() : std::string("damaged"))
                                                   : sync::WriteArchiveMemory(sync::PruneArchiveMemory(sync::ReadArchiveMemory(crypto_, text.is_string() ? text.GetString() : std::string("damaged")), now));
      if (!left.empty()) kept.Set(library, left);
    }
    if (kept != all) LocalState()->SetDict(kArchiveRequestsPref, std::move(kept));
  }

  // Whether a look can move something on with no word from the vault: a tab is being closed, an answer is to be sent, a pull or a write is to be tried again, or a request waits for a window and the
  // windows are not what they were.
  bool Due() const {
    const base::TimeTicks now = base::TimeTicks::Now();
    if (pull_wanted_ && now >= pull_at_) return true;
    if (write_wanted_ && now >= write_at_) return true;
    if (waiting_ && WindowsNow() != waiting_windows_) return true;
    return Can() && std::ranges::any_of(memory_.handled, [](const auto& one) { return one.second.request.answer.empty() || !one.second.sent; });
  }

  void Look() {
    if (!g_browser_process || g_browser_process->IsShuttingDown() || !phone_sync::ShareStore::Get()->loaded()) return;
    // (by the clock on the wall: the other one may stand still while the computer sleeps)
    if (const int64_t since = NowSinceEpoch() - pruned_; since < 0 || since >= kPruneEvery.InMilliseconds()) PruneKept();
    const Place place = WhereThisComputerStands();
    // The times are for requests, which need a library. One that is not there yet, as right after a start, may be on its way; one that stays away is gone.
    if (place.available || had_library_.is_null()) had_library_ = base::TimeTicks::Now();
    TabUse::Get().Follow(Can() && (place.available || (TabUse::Get().Following() && base::TimeTicks::Now() - had_library_ < kLibraryGone)));
    TabUse::Get().Note();
    const base::Time now = base::Time::Now();
    bool changed = std::erase_if(notes_, [now](const auto& note) { return now - note.second.said >= (note.second.going ? kGoingShown : kNoteShown); }) > 0;
    // (what a waiting row says changes a little after it was asked)
    for (const auto& [key, asked] : memory_.asked) {
      const int64_t age = NowSinceEpoch() - asked.request.at - archive_elsewhere::kAskingMs;
      changed = changed || (age >= 0 && age < 2 * kLookEvery.InMilliseconds());
    }
    if (changed) Changed();
    if (committing_) return;
    if (asking_) {
      if (base::TimeTicks::Now() - asked_at_ < kAnswerWithin) return;
      ++run_;  // (an answer that never came: a later one is not this pass's any more)
      asking_ = false;
    }
    if (!place.available) {
      if (known_) {
        known_ = false;
        records_ = {};
        Changed();
      }
      return;
    }
    if (place.moving) {
      news_ = true;  // (what was taken back meanwhile goes as soon as it can)
      return;
    }
    if (known_ && place.library == stands_ && !news_ && !Due() && base::TimeTicks::Now() - asked_at_ < kAskAgain) return;
    news_ = false;
    Read(place, /*pull=*/false);
  }

  void Read(const Place& place, bool pull) {
    asking_ = true;
    asked_at_ = base::TimeTicks::Now();
    if (pull) {
      // Until one gets through.
      pull_wait_ = std::clamp(pull_wait_ * 2, kPullAgain, kPullAgainAtMost);
      pull_at_ = asked_at_ + pull_wait_;
    }
    AskTheVault(place.joined, "archiveRecords", "{}", base::BindOnce(&ArchiveElsewhere::OnRecords, weak_.GetWeakPtr(), ++run_, place, pull || !place.joined), pull);
  }

  // `fresh`: read right after a pull that reached the end of the journal. A computer that wakes up acts on no request that was taken back while it slept.
  void OnRecords(uint64_t run, Place asked, bool fresh, std::string answer) {
    if (run != run_) return;
    asking_ = false;
    sync::ArchiveRecords read;
    const Place place = WhereThisComputerStands();
    if (committing_ || !place.available || place.moving || place.library != asked.library || place.joined != asked.joined || !sync::ReadArchiveRecords(crypto_, answer, &read)) return;
    if (!Enabled()) {
      records_ = std::move(read);
      SayWhetherItCan(place);
      records_ = {};
      return;
    }
    if (read.vault.empty()) return;
    if (!known_ || library_ != read.vault) Load(read.vault, place.joined);
    stands_ = place.library;
    const bool changed = !known_ || read.requests != records_.requests || read.can != records_.can || read.members != records_.members || read.queued != records_.queued;
    records_ = std::move(read);
    known_ = true;
    if (fresh) {
      pull_wanted_ = false;
      pull_wait_ = base::TimeDelta();
      pull_at_ = {};
    }
    SayWhetherItCan(place);
    CleanUp(place);
    bool pull = HearAnswers(place, fresh);
    if (changed) Changed();
    pull = ActOnRequests(place, fresh) || pull;  // (last: it may close the last tab of a window)
    if (!pull || fresh) return;
    pull_wanted_ = true;
    if (base::TimeTicks::Now() >= pull_at_ && !asking_) Read(place, /*pull=*/true);
  }

  // ---- This computer has the tab ----

  void SayWhetherItCan(const Place& place) {
    const std::string key = sync::ArchiveCanKey(records_.self);
    if (records_.queued.contains(key)) return;
    const auto said = records_.can.find(records_.self);
    const int64_t now = NowSinceEpoch();
    if (!Can()) {
      if (said != records_.can.end()) {
        AskTheVault(place.joined, "command", sync::ArchiveDeleteCommand({key}), base::DoNothing());
      } else {
        LocalState()->ClearPref(kArchiveCanSaidPref);
        take_back_ = false;
      }
    } else if (said == records_.can.end() || said->second < now - sync::kArchiveRenewMs || said->second > now + sync::kArchiveSkewMs) {
      LocalState()->SetBoolean(kArchiveCanSaidPref, true);
      AskTheVault(place.joined, "command", sync::ArchiveCanCommand(records_.self, now), base::DoNothing());
    }
  }

  // What nobody is left to clean up (SPEC 6.14), once a day.
  void CleanUp(const Place& place) {
    if (memory_.damaged || (!cleaned_.is_null() && base::TimeTicks::Now() - cleaned_ < kCleanEvery)) return;
    cleaned_ = base::TimeTicks::Now();
    sync::ArchiveDeadPlan plan = sync::PlanArchiveDead(records_, memory_, NowSinceEpoch());
    memory_.broken = std::move(plan.broken);
    Save();
    if (const std::string args = sync::ArchiveDeleteCommand(plan.remove); !args.empty()) AskTheVault(place.joined, "command", args, base::DoNothing());
  }

  std::string ProfileOf(const std::string& tab) const {
    const auto row = records_.tabs.find(tab);
    return row == records_.tabs.end() ? std::string() : row->second.profile;
  }

  // Whether the Hub has to be asked first: only what was read right after a pull is acted on.
  bool ActOnRequests(const Place& place, bool fresh) {
    waiting_ = write_wanted_ = false;
    const sync::ArchiveRules rules = Rules();
    fresh = fresh || !rules.fresh;
    const int64_t now = NowSinceEpoch();
    if (memory_.damaged) {  // (also when this computer archives nothing: what the person asks here has to be remembered)
      if (!fresh) return true;
      auto asked = std::move(memory_.asked);
      memory_ = sync::RecoverArchiveMemory(records_, now);
      memory_.asked = std::move(asked);
      Save();
    }
    if (!Can()) return false;
    const sync::ArchiveHolderPlan plan = sync::PlanArchiveHolder(records_, memory_, now, rules);
    for (const std::string& key : plan.forget) memory_.handled.erase(key);
    for (const std::string& key : plan.settled) memory_.handled[key].sent = true;
    std::vector<archive_elsewhere::Taken> taken;
    for (const sync::ArchiveRequest& request : plan.unfinished) {
      sync::ArchiveHandled& handled = memory_.handled[request.key];
      handled.request.answer = sync::ArchiveOutcome(LookFor(place, request.tab, ProfileOf(request.tab)).has, handled.began, now);
      if (handled.request.answer.empty()) continue;
      const auto closed = closing_.find(request.key);
      if (handled.request.answer == "done" && closed != closing_.end()) {
        const std::string name = NameOf(request.asked_by);
        if (closed->second.profile) NoteArchivedFrom(closed->second.profile.get(), closed->second.identity, name);
        taken.push_back({closed->second.title, name});
      }
      closing_.erase(request.key);
    }
    SayTaken(std::move(taken));
    std::vector<sync::ArchiveRequest> close;
    bool pull = false;
    for (const sync::ArchiveRequest& request : plan.look) {
      const Found found = LookFor(place, request.tab, ProfileOf(request.tab));
      const sync::ArchiveTab& has = found.has;
      const std::string step = sync::ArchiveHolderStep(crypto_, request, records_, now, memory_.handled.contains(request.key), /*fresh=*/true, has, rules);
      Trace(base::DictValue().Set("event", "archive-request").Set("step", step).Set("fresh", fresh).Set("ready", has.ready).Set("count", has.count).Set("today", has.today).Set("archivable", has.archivable)
                .Set("lost", found.lost).Set("used", has.used_lately));
      if (step == "wait") waiting_ = true;
      if (step.empty() || step == "wait") continue;
      if (!fresh) {
        pull = true;
        continue;
      }
      if (step == "archive" && base::TimeTicks::Now() < write_at_) {
        write_wanted_ = true;  // the disk took nothing the last time: not yet
        continue;
      }
      sync::ArchiveHandled handled{request, now, false};
      if (step == "archive") close.push_back(request);
      else handled.request.answer = step;
      memory_.handled[request.key] = std::move(handled);
    }
    if (waiting_) waiting_windows_ = WindowsNow();
    Save();
    if (close.empty()) {
      SendAnswers(place);
      return pull;
    }
    // The keys are on the disk before a tab is touched: neither a crash nor a restored tab closes a page twice.
    committing_ = true;
    CommitAndCheckOnDisk({{LocalState(), g_browser_process->profile_manager()->user_data_dir().Append(chrome::kLocalStateFilename)}}, {kArchiveRequestsPref},
                         base::BindOnce(&ArchiveElsewhere::CloseNow, weak_.GetWeakPtr(), place, std::move(close)));
    return pull;
  }

  void CloseNow(Place place, std::vector<sync::ArchiveRequest> close, std::set<base::FilePath> missing) {
    committing_ = false;
    Trace(base::DictValue().Set("event", "archive-close").Set("requests", static_cast<int>(close.size())).Set("written", missing.empty()));
    if (!missing.empty()) {
      // Nothing was written (a full disk) and nothing touched: tried again after a while, longer each time.
      for (const sync::ArchiveRequest& request : close) memory_.handled.erase(request.key);
      write_wait_ms_ = NextRetryMs(write_wait_ms_);
      write_at_ = base::TimeTicks::Now() + base::Milliseconds(write_wait_ms_);
      write_wanted_ = true;
      Save();
      return;
    }
    write_wait_ms_ = 0;
    write_at_ = {};
    const sync::ArchiveRules rules = Rules();
    const Place now_at = WhereThisComputerStands();
    for (const sync::ArchiveRequest& request : close) {
      if (!now_at.available || now_at.library != place.library || now_at.moving || !Can()) {
        memory_.handled.erase(request.key);  // nothing was touched: looked at again
        continue;
      }
      // The tab as it is now: the person may have come back while the disk was written.
      const Found found = LookFor(place, request.tab, ProfileOf(request.tab));
      const int64_t now = NowSinceEpoch();
      const std::string step = sync::ArchiveHolderStep(crypto_, request, records_, now, /*handled=*/false, /*fresh=*/true, found.has, rules);
      if (step != "archive" || !found.tab) {
        if (step.empty() || step == "wait" || step == "archive") memory_.handled.erase(request.key);
        else memory_.handled[request.key].request.answer = step;
        continue;
      }
      memory_.handled[request.key].began = now;
      content::WebContents* contents = found.tab->GetContents();
      closing_[request.key] = {Profile::FromBrowserContext(contents->GetBrowserContext())->GetWeakPtr(), TabArchiveIdentity(contents),
                               other_computers::RowTitle(base::UTF16ToUTF8(contents->GetTitle()), found.has.url)};
      CloseTodayRow(found.tab.get());  // into the Archive, as the sidebar's own "×"; the window keeps a blank tab when this was its last one
    }
    Save();
    SendAnswers(place);
    news_ = true;
    Soon(base::Milliseconds(500));  // whether it is gone, and the answer
  }

  void SendAnswers(const Place& place) {
    const int64_t now = NowSinceEpoch();
    const sync::ArchiveHolderPlan plan = sync::PlanArchiveHolder(records_, memory_, now, Rules());
    if (const std::string args = sync::ArchivePutCommand(plan.answer, now); !args.empty()) {
      std::vector<std::string> keys;
      for (const sync::ArchiveRequest& request : plan.answer) keys.push_back(request.key);
      if (keys.size() > sync::kMaxArchiveCommandOps) keys.resize(sync::kMaxArchiveCommandOps);
      AskTheVault(place.joined, "command", args, base::BindOnce(&ArchiveElsewhere::OnAnswered, weak_.GetWeakPtr(), library_, std::move(keys)));
    }
    if (const std::string args = sync::ArchiveDeleteCommand(plan.remove); !args.empty()) AskTheVault(place.joined, "command", args, base::DoNothing());
  }
  void OnAnswered(std::string library, std::vector<std::string> keys, std::string answer) {
    if (library != library_ || !Taken(answer)) return;  // (sent again at the next look)
    for (const std::string& key : keys) {
      if (const auto handled = memory_.handled.find(key); handled != memory_.handled.end()) handled->second.sent = true;
    }
    Save();
    news_ = true;
  }

  // What the computer of that id is called, by the label it wrote for itself.
  std::string NameOf(const std::string& device) const {
    const auto name = records_.names.find(device);
    const std::string clean = name == records_.names.end() ? std::string() : other_computers::CleanLabel(name->second);
    return clean.empty() ? "another computer" : clean;
  }
  // One quiet notice on the computer that had the tabs.
  void SayTaken(std::vector<archive_elsewhere::Taken> taken) {
    if (taken.empty()) return;
    if (base::TimeTicks::Now() - taken_at_ > kTogether) taken_.clear();
    taken_at_ = base::TimeTicks::Now();
    for (archive_elsewhere::Taken& one : taken) taken_.push_back(std::move(one));
    Show(archive_elsewhere::TakenText(taken_));
  }

  // ---- This computer asked ----

  void OnAsked(std::string library, std::string key, std::string answer) {
    if (library != library_) return;
    sending_.erase(key);
    news_ = true;
    const auto asked = memory_.asked.find(key);
    if (asked == memory_.asked.end() || answer.empty()) return;  // (it was not even queued, as when the browser quits: made again at the next look or start)
    if (Taken(answer)) {
      asked->second.sent = true;
      Save();
      return;
    }
    Show(archive_elsewhere::NotSentText(asked->second.title));
    memory_.asked.erase(asked);
    Save();
    Changed();
  }

  void OnUndone(std::string answer) {
    if (Taken(answer)) news_ = true;  // (else it is tried again at a later look, not at once: the disk may be full)
  }

  // Whether the Hub has to be asked first.
  bool HearAnswers(const Place& place, bool fresh) {
    const sync::ArchiveAskerPlan plan = sync::PlanArchiveAsker(records_, memory_, sending_, fresh, NowSinceEpoch());
    std::vector<std::string> remove = plan.remove;
    memory_.missing = plan.missing;
    for (const std::string& key : plan.seen) memory_.asked[key].sent = true;
    std::vector<archive_elsewhere::Told> told;
    const auto tell = [&](const sync::ArchiveRequest& request, const sync::ArchiveAsked& asked) {
      const bool going = !archive_elsewhere::StaysOpen(request.answer);
      notes_[request.tab] = {archive_elsewhere::AnswerText(request.answer, going ? "It" : "it", asked.name), base::Time::Now(), going};
      told.push_back({request.key, request.answer, asked.title, asked.name});
      remove.push_back(request.key);
    };
    for (const sync::ArchiveRequest& request : plan.told) {
      sync::ArchiveAsked& asked = memory_.asked[request.key];
      asked.request.answer = request.answer;
      tell(request, asked);
    }
    for (const sync::ArchiveRequest& request : plan.withdraw) {
      // No row is left to take it back by. (Remembered as taken back: the other computer may have been quicker, and says so.)
      const auto asked = memory_.asked.find(request.key);
      if (asked == memory_.asked.end()) {
        remove.push_back(request.key);
        continue;
      }
      asked->second.undone = true;
      tell(request, asked->second);
    }
    for (const std::string& key : plan.taken_back) memory_.asked[key].undone = true;
    for (const std::string& key : plan.forget) memory_.asked.erase(key);
    for (const sync::ArchiveRequest& request : plan.resend) {
      sending_.insert(request.key);
      AskTheVault(place.joined, "command", sync::ArchiveAskCommand(request), base::BindOnce(&ArchiveElsewhere::OnAsked, weak_.GetWeakPtr(), library_, request.key));
    }
    Save();
    if (const std::string args = sync::ArchiveDeleteCommand(remove); !args.empty()) AskTheVault(place.joined, "command", args, base::DoNothing());
    // What is told is done with, once a page that was archived is in the Archive here too (its Profile may not be open now).
    std::erase_if(memory_.asked, [&](const auto& entry) { return !entry.second.request.answer.empty() && (entry.second.request.answer != "done" || ListInArchiveHere(entry.second)); });
    Save();
    if (!told.empty()) {
      if (base::TimeTicks::Now() - told_at_ > kTogether) told_.clear();
      told_at_ = base::TimeTicks::Now();
      for (archive_elsewhere::Told& one : told) archive_elsewhere::AddTold(&told_, std::move(one));
      Show(archive_elsewhere::SummaryText(told_));
    }
    if (!told.empty() || !plan.forget.empty() || !plan.taken_back.empty()) Changed();
    return plan.pull;
  }

  // The page in the Archive of the Profile and Space the row was in, so that the person who archived it finds it. False when that Profile is not open now, or not in the library (it is waited for as long as anything about
  // a request is kept: PruneKept; the page is in the other computer's Archive all the same).
  static bool ListInArchiveHere(const sync::ArchiveAsked& asked) {
    auto* manager = g_browser_process->profile_manager();
    Profile* profile = manager ? manager->GetProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(asked.folder))) : nullptr;
    if (!profile || !Shares(WhereThisComputerStands(), profile)) return false;
    PrefService* prefs = profile->GetPrefs();
    const auto* preference = prefs->FindPreference(kImportedArchivePref);
    if (!preference || !preference->IsUserModifiable()) return true;
    std::string id = asked.request.key.substr(sizeof(sync::kArchiveRequestPrefix) - 1);  // 32 hex digits, as a UUID: the same request makes one entry
    for (const size_t at : {8, 13, 18, 23}) id.insert(at, "-");
    ArchiveRecord record;
    record.id = id;
    record.url = asked.url;
    record.title = asked.title;
    record.space = asked.space;
    record.reason = "manual";
    record.archived_on = other_computers::CleanLabel(asked.name);
    record.closed_ms = NowSinceEpoch();
    prefs->SetList(kImportedArchivePref, ArchiveListToValue(MergeArchive(ParseArchiveList(&prefs->GetList(kImportedArchivePref)), {record})));
    return true;
  }

  static void Show(const std::string& text) {
    if (BrowserWindowInterface* window = WindowToTellIn()) ShowArchiveNotice(window, base::UTF8ToUTF16(text));
  }

  sync::providers::OpenSslCrypto provider_;
  const sync::Crypto crypto_;
  base::RepeatingTimer timer_;
  base::RepeatingClosureList changed_;
  bool started_ = false, news_ = false, asking_ = false;
  bool take_back_ = false;   // the feature is off, and the others were told that it is on
  bool committing_ = false;  // the keys of tabs about to be closed are being written
  uint64_t run_ = 0;
  base::TimeTicks asked_at_, cleaned_, had_library_;
  int64_t pruned_ = 0;
  // A pull, or a write to the disk, that did not get through is tried again after a while, longer each time.
  bool pull_wanted_ = false, write_wanted_ = false;
  base::TimeTicks pull_at_, write_at_;
  base::TimeDelta pull_wait_;
  int64_t write_wait_ms_ = 0;
  bool waiting_ = false;  // a request waits for a window of its Profile
  std::string waiting_windows_;
  bool known_ = false;  // the vault has been read, and `records_` is what it said
  std::string library_;  // its id: what the memory is kept by
  std::string stands_;   // what WhereThisComputerStands said of it at the last read
  sync::ArchiveRecords records_;
  sync::ArchiveMemory memory_;
  std::set<std::string> sending_;
  struct Note {
    std::string text;
    base::Time said;
    bool going = false;  // the page is closed there, or a pin: its row goes
  };
  std::map<std::string, Note> notes_;  // by tab: what its computer answered
  struct Closing {
    base::WeakPtr<Profile> profile;
    std::string identity, title;
  };
  std::map<std::string, Closing> closing_;  // by request: the tabs being closed here
  // What the last notices said, so that what follows at once is said with it.
  std::vector<archive_elsewhere::Told> told_;
  std::vector<archive_elsewhere::Taken> taken_;
  base::TimeTicks told_at_, taken_at_;
  base::WeakPtrFactory<ArchiveElsewhere> weak_{this};
};

}  // namespace

void StartArchiveElsewhere() { ArchiveElsewhere::Get().Start(); }
void ArchiveElsewhereRoundApplied() { ArchiveElsewhere::Get().RoundApplied(); }
ArchiveElsewhereRow ArchiveElsewhereRowOf(const std::string& device, const std::string& name, const std::string& tab, bool silent, int64_t heard) { return ArchiveElsewhere::Get().RowOf(device, name, tab, silent, heard); }
base::CallbackListSubscription SubscribeArchiveElsewhere(base::RepeatingClosure changed) { return ArchiveElsewhere::Get().Subscribe(std::move(changed)); }
void AskArchiveElsewhere(const ArchiveElsewhereAsk& ask) { ArchiveElsewhere::Get().Ask(ask); }
void UndoArchiveElsewhere(const std::string& tab) { ArchiveElsewhere::Get().Undo(tab); }

}  // namespace crescent
