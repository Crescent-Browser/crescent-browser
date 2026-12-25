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
#include "components/performance_manager/public/graph/page_node.h"
#include "components/performance_manager/public/performance_manager.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/download_item_utils.h"
#include "content/public/browser/download_manager.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/web_contents.h"
#include "crescent/archive_elsewhere_text.h"
#include "crescent/archive_export.h"
#include "crescent/notices.h"
#include "crescent/phone_sync.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/prefs_on_disk.h"
#include "crescent/profile_restoring.h"
#include "crescent/quick_window.h"
#include "crescent/residency.h"
#include "crescent/url_display.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "ui/base/base_window.h"
#include "ui/base/idle/idle.h"
#include "url/gurl.h"

#include <native/core/sync/archive_request.h>
#include <native/core/sync/providers/openssl_crypto.h>

#if BUILDFLAG(IS_MAC)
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
constexpr base::TimeDelta kPullAgain = base::Seconds(30);     // after a pull that did not reach the end of the journal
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
#if BUILDFLAG(IS_MAC)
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

// The sync core's answer, or "" when it could not be asked. Never inside this call. A joined computer's command is queued in its replica and sent at once. `pull`: only after a pull that
// reached the end of the journal, else ""; the Hub computer is always there.
void AskTheVault([[maybe_unused]] bool joined, const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done, [[maybe_unused]] bool pull = false) {
  base::OnceCallback<void(std::string)> reply = base::BindPostTaskToCurrentDefault(std::move(done));
#if BUILDFLAG(IS_MAC)
  if (joined) {
    auto split = base::SplitOnceCallback(std::move(reply));
    const bool posted = DesktopSyncJoin::Get()->PostToReplica<std::string>(
        base::BindOnce(
            [](std::string action, std::string args, bool pull, SyncReplicaService* replica, base::FilePath) {
              if (pull) {
                const std::optional<base::DictValue> pulled = base::JSONReader::ReadDict(replica->Pull(/*calls=*/8), base::JSON_PARSE_RFC);
                if (!pulled || !pulled->FindBool("ok").value_or(false) || !pulled->FindBool("complete").value_or(false)) return std::string();
              }
              std::string answer = replica->CallText(action, args);
              if (action == "command") replica->CallText("sync", "{}");
              return answer;
            },
            action, args, pull),
        std::move(split.first));
    if (!posted) std::move(split.second).Run(std::string());
    return;
  }
#endif
  phone_sync::PhoneSync::Get()->CallHub(action, args, std::move(reply));
}

bool Taken(const std::string& answer) {
  const std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(answer, base::JSON_PARSE_RFC);
  return parsed && parsed->FindBool("ok").value_or(false);
}

// A line in the trace of a test run (mac_sync.cc: nothing without its switches). Never an address or a title.
void Trace([[maybe_unused]] base::DictValue event) {
#if BUILDFLAG(IS_MAC)
  mac_sync::MacSync::Get()->TraceHub(std::move(event));
#endif
}

int64_t NowSinceEpoch() { return base::Time::Now().InMillisecondsSinceUnixEpoch(); }

// Test builds on a throwaway keychain only: a safety rule taken out, to show that a test needs it (--crescent-archive-elsewhere-qa-without=age,used), a shorter "used a moment ago"
// (--crescent-archive-elsewhere-qa-used-seconds=2), and how long nobody has touched the computer (--crescent-archive-elsewhere-qa-idle-seconds=0).
std::string QaValue([[maybe_unused]] const char* name) {
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  if (command_line->HasSwitch("use-mock-keychain")) return command_line->GetSwitchValueASCII(name);
#endif
  return std::string();
}
sync::ArchiveRules Rules() {
  sync::ArchiveRules rules;
  const std::map<std::string, bool*> names{{"member", &rules.member}, {"age", &rules.age},     {"handled", &rules.handled}, {"fresh", &rules.fresh}, {"ready", &rules.ready}, {"one", &rules.one},
                                           {"pin", &rules.pin},       {"split", &rules.split}, {"address", &rules.address}, {"lose", &rules.lose},   {"used", &rules.used}};
  for (const std::string& name : base::SplitString(QaValue("crescent-archive-elsewhere-qa-without"), ",", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    if (const auto rule = names.find(name); rule != names.end()) *rule->second = false;
  }
  return rules;
}
int64_t UsedMs() {
  int seconds = 0;
  return base::StringToInt(QaValue("crescent-archive-elsewhere-qa-used-seconds"), &seconds) && seconds >= 0 ? seconds * 1000LL : sync::kArchiveUsedMs;
}
int IdleSeconds() {
  int seconds = 0;
  return base::StringToInt(QaValue("crescent-archive-elsewhere-qa-idle-seconds"), &seconds) && seconds >= 0 ? seconds : ui::CalculateIdleTime();
}

// ---- The tab a request names ----

// What closing the page would lose, "" for nothing: what keeps the browser from unloading it on its own (crescent/residency.h, DiscardEligibilityPolicy), but for being on screen, and a download.
std::string WhatWouldBeLost(tabs::TabInterface* tab) {
  content::WebContents* contents = tab->GetContents();
  const ResidencyFacts facts = TabResidencyFacts(tab);
  content::DownloadManager::DownloadVector downloads;
  contents->GetBrowserContext()->GetDownloadManager()->GetAllDownloads(&downloads);
  for (download::DownloadItem* item : downloads) {
    if (item->GetState() == download::DownloadItem::IN_PROGRESS &&
        (content::DownloadItemUtils::GetWebContents(item) == contents || content::DownloadItemUtils::GetOriginalWebContents(item) == contents)) return "download";
  }
  if (!facts.loaded) return std::string();
  // On its way to another page. (A page that loads again, as every tab does after a start, is on its way to its own address.)
  if (const content::NavigationEntry* pending = contents->GetController().GetPendingEntry(); pending && pending->GetURL() != contents->GetLastCommittedURL()) return "leaving";
  if (facts.playing_media || facts.picture_in_picture || facts.capturing) return "media";
  if (facts.edited) return "edited";
  if (facts.beforeunload) return "asks";
  if (facts.kept_loaded || facts.owns_peek) return "kept";
  const auto page = performance_manager::PerformanceManager::GetPrimaryPageNodeForWebContents(contents);
  if (!page) return "unknown";  // (nothing is known of a page that is loaded)
  const auto audible = page->GetAudibleState();
  if (audible.last_change_time && base::TimeTicks::Now() - *audible.last_change_time < kSoundJustEnded) return "media";
  if (page->UsesWebRTC()) return "call";
  if (page->GetContentsMimeType() == "application/pdf") return "pdf";
  const auto* live = performance_manager::PageLiveStateDecorator::Data::FromPageNode(page.get());
  if (live && (live->IsConnectedToUSBDevice() || live->IsConnectedToBluetoothDevice())) return "device";
  if (live && (live->IsDevToolsOpen() || !live->IsAutoDiscardable())) return "protected";
  return std::string();
}

// When each page was last in front of a window on the screen with somebody at the computer, by the tab's identity. The times the browser keeps are of when a page was shown, which says nothing of
// one that was read for an hour and left just now; and a tab that comes back with its window is not in use.
class InFront {
 public:
  static InFront& Get() {
    static base::NoDestructor<InFront> in_front;
    return *in_front;
  }
  // Looks at the windows as they are now.
  void Note() {
    const int64_t now = NowSinceEpoch(), touched = now - IdleSeconds() * 1000LL;
    std::erase_if(last_, [&](const auto& entry) { return entry.second < now - UsedMs(); });
    if (touched < now - UsedMs()) return;
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
      const ui::BaseWindow* shown = window->GetWindow();
      tabs::TabInterface* tab = window->GetProfile()->IsRegularProfile() && shown && shown->IsVisible() && !shown->IsMinimized() ? window->GetActiveTabInterface() : nullptr;
      if (tab) last_[TabArchiveIdentity(tab->GetContents())] = touched;
      return true;
    });
  }
  int64_t Last(const std::string& identity) const {
    const auto entry = last_.find(identity);
    return entry == last_.end() ? 0 : entry->second;
  }

 private:
  friend class base::NoDestructor<InFront>;
  InFront() = default;
  std::map<std::string, int64_t> last_;
};

bool UsedLately(tabs::TabInterface* tab) {
  InFront::Get().Note();
  return std::max(TabViewedMs(tab->GetContents()).value_or(0), InFront::Get().Last(TabArchiveIdentity(tab->GetContents()))) > NowSinceEpoch() - UsedMs();
}

struct Found {
  base::WeakPtr<tabs::TabInterface> tab;  // the one that has the id, when just one has
  sync::ArchiveTab has;
  std::string lost;  // what closing it would lose
};

// `hub_profile`: the Profile the vault has the tab in, "" when it has none.
Found LookFor(const Place& place, const std::string& id, std::string hub_profile) {
  Found found;
  std::set<std::string> folders;
  const phone_sync::NodeIds* ids = nullptr;
#if BUILDFLAG(IS_MAC)
  if (place.joined) {
    folders = mac_sync::MacSync::Get()->SourceFolders();
    ids = &mac_sync::MacSync::Get()->node_ids();
  }
#endif
  if (!place.joined) {
    folders = phone_sync::PhoneSync::Get()->FoldersNotToRead();
    ids = &phone_sync::PhoneSync::Get()->node_ids();
  }
  const auto shared = [&](const Profile* profile) { return folders.contains(profile->GetPath().BaseName().AsUTF8Unsafe()) == place.joined; };
  tabs::TabInterface* tab = nullptr;
  std::map<std::string, int> identities;  // every tab's own identity -> how many tabs have it, in whatever Profile: a copy of a Profile's folder has the same ones
  bool unsettled = false;                 // a tab of a Profile that has no id yet may be the one
  std::map<Profile*, bool> windows;  // Profile -> all its windows are there to be looked at
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    Profile* profile = window->GetProfile();
    TabStripModel* model = window->GetTabStripModel();
    if (!profile->IsRegularProfile() || !model) return true;
    if (window->GetType() == BrowserWindowInterface::TYPE_NORMAL) {
      const auto [seen, first] = windows.emplace(profile, true);
      seen->second = seen->second && !window->IsDeleteScheduled() && !model->closing_all();
    }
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
  Profile* profile = tab ? tab->GetBrowserWindowInterface()->GetProfile() : nullptr;
  if (!profile) {
    // Not open. Its Profile may only have no window now: the vault says which it is, or the id does ("<Profile>_<tab>").
    if (hub_profile.empty() && id.rfind('_') != std::string::npos) hub_profile = id.substr(0, id.rfind('_'));
    for (const auto& [one, whole] : windows) {
      if (shared(one) && phone_sync::ProfileSyncIdOf(one->GetPrefs()) == hub_profile) profile = one;
    }
  }
  const auto whole = windows.find(profile);
  found.has.ready = profile && whole != windows.end() && whole->second && !unsettled && !ProfileIsRestoring(profile);
  if (found.has.count != 1) return found;
  BrowserWindowInterface* window = tab->GetBrowserWindowInterface();
  content::WebContents* contents = tab->GetContents();
  found.tab = tab->GetWeakPtr();
  found.has.pinned = tab->IsPinned();
  found.has.split = tab->IsSplit();
  found.has.today = !tab->IsPinned() && window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !IsQuickWindow(window) && shared(profile);
  found.has.url = DisplaySpec(contents->GetLastCommittedURL());  // (as phone_sync_collector.cc publishes it)
  found.has.archivable = ArchiveIsUsable(window) && TabsNotArchivable({contents->GetWeakPtr()}) == 0;
  found.lost = WhatWouldBeLost(tab);
  found.has.to_lose = !found.lost.empty();
  found.has.used_lately = UsedLately(tab);
  return found;
}

BrowserWindowInterface* WindowToTellIn() {
  BrowserWindowInterface* found = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (window->GetType() == BrowserWindowInterface::TYPE_NORMAL && window->GetProfile()->IsRegularProfile() && !window->IsDeleteScheduled() && window->GetWindow() && window->GetWindow()->IsVisible()) found = window;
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
    if (timer_.IsRunning() || finished_) return;
    phone_sync::ShareStore::Get()->EnsureLoaded();
    timer_.Start(FROM_HERE, kLookEvery, base::BindRepeating(&ArchiveElsewhere::Look, base::Unretained(this)));
  }
  void RoundApplied() {
    if (!timer_.IsRunning()) return;
    news_ = true;
    Soon(base::Milliseconds(100));
  }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure changed) { return changed_.Add(std::move(changed)); }

  ArchiveElsewhereRow RowOf(const std::string& device, const std::string& tab, bool silent) const {
    ArchiveElsewhereRow row;
    if (!Enabled() || !known_) return row;
    const sync::ArchiveOffer offer = sync::ArchiveOfferOf(records_, memory_, device, tab, silent, NowSinceEpoch());
    row.state = offer == sync::ArchiveOffer::kAsk ? ArchiveElsewhereRow::State::kMayAsk : offer == sync::ArchiveOffer::kWaiting ? ArchiveElsewhereRow::State::kWaiting : ArchiveElsewhereRow::State::kPlain;
    if (const auto note = notes_.find(tab); note != notes_.end() && row.state != ArchiveElsewhereRow::State::kWaiting) {
      row.note = note->second.text;
      if (note->second.going) row.state = ArchiveElsewhereRow::State::kPlain;  // (nothing is asked of a row that is about to go)
    }
    return row;
  }

  void Ask(const ArchiveElsewhereAsk& ask) {
    const Place place = WhereThisComputerStands();
    const int64_t now = NowSinceEpoch();
    const bool ready = Enabled() && known_ && place.available && !place.moving && place.library == library_;
    const sync::ArchiveOffer offer = ready ? sync::ArchiveOfferOf(records_, memory_, ask.device, ask.tab, /*silent=*/false, now) : sync::ArchiveOffer::kNone;
    if (offer == sync::ArchiveOffer::kNone) Tell(archive_elsewhere::NotSentText(ask.title));
    if (offer != sync::ArchiveOffer::kAsk) return;
    const sync::ArchiveRequest request = sync::MakeArchiveRequest(crypto_, ask.tab, ask.device, ask.url, records_.self, now);
    memory_.asked[request.key] = {request, ask.title, ask.url, ask.name, ask.folder, ask.space, false};
    sending_.insert(request.key);
    notes_.erase(ask.tab);
    Save();
    Changed();
    AskTheVault(place.joined, "command", sync::ArchivePutCommand({request}, now), base::BindOnce(&ArchiveElsewhere::OnAsked, weak_.GetWeakPtr(), place.library, request.key));
  }

  void Undo(const std::string& tab) {
    const Place place = WhereThisComputerStands();
    if (!known_ || !place.available || place.moving || place.library != library_) return;
    const std::vector<std::string> keys = sync::OpenArchiveRequests(records_, memory_, tab, NowSinceEpoch());
    if (keys.empty()) return;
    for (const std::string& key : keys) {
      if (const auto asked = memory_.asked.find(key); asked != memory_.asked.end()) asked->second.undone = true;
      records_.requests.erase(key);  // (so the row changes now; the next read has what the vault says)
    }
    Save();
    Changed();
    AskTheVault(place.joined, "command", sync::ArchiveDeleteCommand(keys), base::BindOnce(&ArchiveElsewhere::OnUndone, weak_.GetWeakPtr(), place.library, keys));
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
  void Load(const std::string& library) {
    library_ = library;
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

  // What a look can move on with no word from the vault: a tab being closed, an answer to send, a request that waits for a window.
  bool Pending() const {
    if (memory_.damaged) return true;
    for (const auto& [key, handled] : memory_.handled) {
      if (handled.request.answer.empty() || !handled.sent) return true;
    }
    for (const auto& [key, request] : records_.requests) {
      if (request.holder == records_.self && request.answer.empty()) return true;
    }
    return false;
  }

  void Look() {
    if (!g_browser_process || g_browser_process->IsShuttingDown() || committing_ || !phone_sync::ShareStore::Get()->loaded()) return;
    if (asking_) {
      if (base::TimeTicks::Now() - asked_at_ < kAnswerWithin) return;
      ++run_;  // (an answer that never came: a later one is not this pass's any more)
      asking_ = false;
    }
    InFront::Get().Note();
    const base::Time now = base::Time::Now();
    if (std::erase_if(notes_, [now](const auto& note) { return now - note.second.said >= (note.second.going ? kGoingShown : kNoteShown); }) > 0) Changed();
    const Place place = WhereThisComputerStands();
    if (!place.available) {
      if (known_) {
        known_ = false;
        records_ = {};
        Changed();
      }
      return;
    }
    if (place.moving) return;
    if (known_ && place.library == library_ && !news_ && !Pending() && base::TimeTicks::Now() - asked_at_ < kAskAgain) return;
    news_ = false;
    Read(place, /*pull=*/false);
  }

  void Read(const Place& place, bool pull) {
    asking_ = true;
    asked_at_ = base::TimeTicks::Now();
    if (pull) pulled_at_ = asked_at_;
    AskTheVault(place.joined, "archiveRecords", "{}", base::BindOnce(&ArchiveElsewhere::OnRecords, weak_.GetWeakPtr(), ++run_, place, pull || !place.joined), pull);
  }

  // `fresh`: read right after a pull that reached the end of the journal. A computer that wakes up acts on no request that was taken back while it slept.
  void OnRecords(uint64_t run, Place asked, bool fresh, std::string answer) {
    if (run != run_) return;
    asking_ = false;
    sync::ArchiveRecords read;
    const Place place = WhereThisComputerStands();
    if (committing_ || !place.available || place.moving || place.library != asked.library || place.joined != asked.joined || !sync::ReadArchiveRecords(crypto_, answer, &read)) return;
    if (!known_ || library_ != place.library) Load(place.library);
    const bool changed = !known_ || read.requests != records_.requests || read.can != records_.can || read.members != records_.members;
    records_ = std::move(read);
    known_ = true;
    if (fresh) pulled_at_ = {};
    SayWhetherItCan(place);
    if (!Enabled()) {
      finished_ = true;  // (a build that does not do this looks once, to take back what an earlier start said)
      timer_.Stop();
      return;
    }
    HearAnswers(place);
    if (changed) Changed();
    ActOnRequests(place, fresh);  // (last: it may close the last tab of a window)
  }

  // ---- This computer has the tab ----

  void SayWhetherItCan(const Place& place) {
    const std::string key = sync::ArchiveCanKey(records_.self);
    if (records_.queued.contains(key)) return;
    const auto said = records_.can.find(records_.self);
    const int64_t now = NowSinceEpoch();
    if (!Can()) {
      if (said != records_.can.end()) AskTheVault(place.joined, "command", sync::ArchiveDeleteCommand({key}), base::DoNothing());
    } else if (said == records_.can.end() || said->second < now - sync::kArchiveRenewMs || said->second > now + sync::kArchiveSkewMs) {
      AskTheVault(place.joined, "command", sync::ArchiveCanCommand(records_.self, now), base::DoNothing());
    }
  }

  std::string ProfileOf(const std::string& tab) const {
    const auto profile = records_.profiles.find(tab);
    return profile == records_.profiles.end() ? std::string() : profile->second;
  }

  void ActOnRequests(const Place& place, bool fresh) {
    if (!Can()) return;
    const sync::ArchiveRules rules = Rules();
    fresh = fresh || !rules.fresh;
    const int64_t now = NowSinceEpoch();
    if (memory_.damaged) {
      if (!fresh) return ReadAgain(place);
      const auto asked = std::move(memory_.asked);
      memory_ = sync::RecoverArchiveMemory(records_, now);
      memory_.asked = asked;
      Save();
    }
    const sync::ArchiveHolderPlan plan = sync::PlanArchiveHolder(records_, memory_, now, rules);
    for (const std::string& key : plan.forget) memory_.handled.erase(key);
    for (const sync::ArchiveRequest& request : plan.unfinished) {
      sync::ArchiveHandled& handled = memory_.handled[request.key];
      handled.request.answer = sync::ArchiveOutcome(LookFor(place, request.tab, ProfileOf(request.tab)).has, handled.began, now);
    }
    std::vector<sync::ArchiveRequest> close;
    for (const sync::ArchiveRequest& request : plan.look) {
      const Found found = LookFor(place, request.tab, ProfileOf(request.tab));
      const sync::ArchiveTab& has = found.has;
      const std::string step = sync::ArchiveHolderStep(crypto_, request, records_, now, memory_.handled.contains(request.key), /*fresh=*/true, has, rules);
      Trace(base::DictValue().Set("event", "archive-request").Set("step", step).Set("fresh", fresh).Set("ready", has.ready).Set("count", has.count).Set("today", has.today).Set("archivable", has.archivable)
                .Set("lost", found.lost).Set("used", has.used_lately));
      if (step.empty() || step == "wait") continue;
      if (!fresh) return ReadAgain(place);
      sync::ArchiveHandled handled{request, now, false};
      if (step == "archive") close.push_back(request);
      else handled.request.answer = step;
      memory_.handled[request.key] = std::move(handled);
    }
    Save();
    if (close.empty()) {
      SendAnswers(place);
      return;
    }
    // The keys are on the disk before a tab is touched: neither a crash nor a restored tab closes a page twice.
    committing_ = true;
    CommitAndCheckOnDisk({{LocalState(), g_browser_process->profile_manager()->user_data_dir().Append(chrome::kLocalStateFilename)}}, {kArchiveRequestsPref},
                         base::BindOnce(&ArchiveElsewhere::CloseNow, weak_.GetWeakPtr(), place, std::move(close)));
  }

  // Only a request read right after a pull is acted on.
  void ReadAgain(const Place& place) {
    if (!pulled_at_.is_null() && base::TimeTicks::Now() - pulled_at_ < kPullAgain) return;
    Read(place, /*pull=*/true);
  }

  void CloseNow(Place place, std::vector<sync::ArchiveRequest> close, std::set<base::FilePath> missing) {
    committing_ = false;
    Trace(base::DictValue().Set("event", "archive-close").Set("requests", static_cast<int>(close.size())).Set("written", missing.empty()));
    const sync::ArchiveRules rules = Rules();
    const Place now_at = WhereThisComputerStands();
    for (const sync::ArchiveRequest& request : close) {
      if (!missing.empty() || now_at.library != place.library || now_at.moving || !Can()) {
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
      AskTheVault(place.joined, "command", args, base::BindOnce(&ArchiveElsewhere::OnAnswered, weak_.GetWeakPtr(), place.library, std::move(keys)));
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

  // ---- This computer asked ----

  void OnAsked(std::string library, std::string key, std::string answer) {
    if (library != library_) return;
    sending_.erase(key);
    news_ = true;
    if (Taken(answer)) return;
    const auto asked = memory_.asked.find(key);
    if (asked == memory_.asked.end()) return;
    Tell(archive_elsewhere::NotSentText(asked->second.title));
    memory_.asked.erase(asked);
    Save();
    Changed();
  }

  void OnUndone(std::string library, std::vector<std::string> keys, std::string answer) {
    news_ = true;
    if (library != library_ || Taken(answer)) return;
    // It could not be taken back: the row says that it waits, as it does.
    for (const std::string& key : keys) {
      if (const auto asked = memory_.asked.find(key); asked != memory_.asked.end()) asked->second.undone = false;
    }
    Save();
    Changed();
  }

  void HearAnswers(const Place& place) {
    const sync::ArchiveAskerPlan plan = sync::PlanArchiveAsker(records_, memory_, sending_, NowSinceEpoch());
    std::vector<std::string> remove = plan.remove;
    for (const sync::ArchiveRequest& request : plan.told) {
      memory_.asked[request.key].request.answer = request.answer;
      remove.push_back(request.key);
    }
    for (const std::string& key : plan.forget) memory_.asked.erase(key);
    Save();
    if (const std::string args = sync::ArchiveDeleteCommand(remove); !args.empty()) AskTheVault(place.joined, "command", args, base::DoNothing());
    for (const sync::ArchiveRequest& request : plan.told) {
      const sync::ArchiveAsked& asked = memory_.asked[request.key];
      Tell(archive_elsewhere::AnswerText(request.answer, archive_elsewhere::Quoted(asked.title), asked.name));
      const bool going = !archive_elsewhere::StaysOpen(request.answer);
      notes_[request.tab] = {archive_elsewhere::AnswerText(request.answer, going ? "It" : "it", asked.name), base::Time::Now(), going};
    }
    // What is told is done with, once a page that was archived is in the Archive here too (its Profile may not be open now).
    std::erase_if(memory_.asked, [&](const auto& entry) { return !entry.second.request.answer.empty() && (entry.second.request.answer != "done" || ListInArchiveHere(entry.second)); });
    Save();
    if (!plan.told.empty() || !plan.forget.empty()) Changed();
  }

  // The page in the Archive of the Profile and Space the row was in, so that the person who archived it finds it. False when that Profile is not open now (one that is gone is waited for a month).
  static bool ListInArchiveHere(const sync::ArchiveAsked& asked) {
    auto* manager = g_browser_process->profile_manager();
    Profile* profile = manager ? manager->GetProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(asked.folder))) : nullptr;
    if (!profile) return asked.request.at < NowSinceEpoch() - 30 * sync::kArchiveDayMs;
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
    record.closed_ms = NowSinceEpoch();
    prefs->SetList(kImportedArchivePref, ArchiveListToValue(MergeArchive(ParseArchiveList(&prefs->GetList(kImportedArchivePref)), {record})));
    return true;
  }

  static void Tell(const std::string& text) {
    if (BrowserWindowInterface* window = WindowToTellIn()) ShowArchiveNotice(window, base::UTF8ToUTF16(text));
  }

  sync::providers::OpenSslCrypto provider_;
  const sync::Crypto crypto_;
  base::RepeatingTimer timer_;
  base::RepeatingClosureList changed_;
  bool finished_ = false, news_ = false, asking_ = false;
  bool committing_ = false;  // the keys of tabs about to be closed are being written
  uint64_t run_ = 0;
  base::TimeTicks asked_at_;
  base::TimeTicks pulled_at_;  // the last pull that has not reached the end of the journal
  bool known_ = false;  // the vault has been read, and `records_` is what it said
  std::string library_;
  sync::ArchiveRecords records_;
  sync::ArchiveMemory memory_;
  std::set<std::string> sending_;
  struct Note {
    std::string text;
    base::Time said;
    bool going = false;  // the page is closed there, or a pin: its row goes
  };
  std::map<std::string, Note> notes_;  // by tab: what its computer answered
  base::WeakPtrFactory<ArchiveElsewhere> weak_{this};
};

}  // namespace

void StartArchiveElsewhere() { ArchiveElsewhere::Get().Start(); }
void ArchiveElsewhereRoundApplied() { ArchiveElsewhere::Get().RoundApplied(); }
ArchiveElsewhereRow ArchiveElsewhereRowOf(const std::string& device, const std::string& tab, bool silent) { return ArchiveElsewhere::Get().RowOf(device, tab, silent); }
base::CallbackListSubscription SubscribeArchiveElsewhere(base::RepeatingClosure changed) { return ArchiveElsewhere::Get().Subscribe(std::move(changed)); }
void AskArchiveElsewhere(const ArchiveElsewhereAsk& ask) { ArchiveElsewhere::Get().Ask(ask); }
void UndoArchiveElsewhere(const std::string& tab) { ArchiveElsewhere::Get().Undo(tab); }

}  // namespace crescent
