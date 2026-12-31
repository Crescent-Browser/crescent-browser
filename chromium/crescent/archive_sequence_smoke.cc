// Copyright 2026 Crescent Authors. MIT License.
// The Archive's record under many orders of what closes a page, keeps it and
// brings it back, through Chromium's closed-tab history (components/sessions,
// patched). A model of one browser window makes the calls the browser makes
// (each named where it is made) in every order of up to three of the events
// below, and in longer random ones, and after every event reads the history for:
//   I1  every page that really closed, by a close that records, is listed once,
//       at the address it had when it closed (a pin given to the Archive at its
//       saved one), and the Archive of its Space offers it unless it closed as a
//       pin or out of a saved tab group (those are offered only with the group,
//       which is not checked);
//   I2  a page that is open is not listed as closed (and I1 holds for it when
//       it does close);
//   I3  nothing is restored twice and nothing becomes unreachable: each case
//       ends with a restart and every record restored.
// Each order runs twice: with the browser saying that a page stayed after all,
// and with it saying nothing, so that the three rules do not depend on that.
// Where it says so, a split view archived whole must also be one record, and a
// page that stayed must be recorded on its own when it closes.
// The model window places tabs as the browser does (BrowserLiveTabContext,
// chrome::AddRestoredTab, TabStripModel): at the index asked, outside another
// split view, a tab of a group by the place it closed from, and every tab group
// saved, so that one closed whole is kept and opens whole again. The pages of a
// split view that comes back must be handed over in the order its record lists
// them: the browser would move them, but a page restored on its own has only its
// recorded place.
// A closed tab group that is open again is not counted as listed: the Archive
// does not offer it.
// Covered: split views of two and three pages, in Today or pinned (loaded or
// not), one that is a whole tab group, one among other tabs of a tab group, one
// with a New Tab page, and a tab beside them; each set of pages that ask "Leave
// site?" that a layout names; and the events listed in Event, among them a page
// left over from a split view going to a second Space.
// Not covered: which call the browser makes when (the browser's own, tested live
// in tools/chromium-split-close-smoke.mjs); a close that comes after a pin's
// saved address is cleared (archive_record_smoke); more than one window, private
// windows, the History menu's windows, a saved tab group changed elsewhere, and
// a crash before the history was written. Synthetic addresses only.
//   archive_sequence_smoke [--only=named|orders|walks|groups] [--stay-only] [--at-rest]
// --stay-only and --at-rest show the faults of a build from before these rules.
#include <algorithm>
#include <array>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/debug/stack_trace.h"
#include "base/files/file_path.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ref.h"
#include "base/memory/weak_ptr.h"
#include "base/path_service.h"
#include "base/notreached.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/browser/test_utils.h"
#include "components/sessions/core/live_tab.h"
#include "components/sessions/core/live_tab_context.h"
#include "components/sessions/core/serialized_navigation_entry.h"
#include "components/sessions/core/serialized_user_agent_override.h"
#include "components/sessions/core/session_types.h"
#include "components/sessions/core/tab_restore_service_client.h"
#include "components/sessions/core/tab_restore_service_impl.h"
#include "components/sessions/core/tab_restore_types.h"
#include "components/split_tabs/split_tab_id.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tab_groups/tab_group_visual_data.h"
#include "crescent/archive_keys.h"
#include "crescent/archive_export.h"
#include "crescent/archive_policy.h"
#include "crescent/split_row.h"
#include "ui/base/mojom/window_open_disposition.mojom.h"
#include "ui/base/mojom/window_show_state.mojom.h"
#include "ui/base/resource/resource_bundle.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"

namespace {

using sessions::LiveTab;
using sessions::LiveTabContext;
using sessions::SerializedNavigationEntry;
namespace tab_restore = sessions::tab_restore;

// chrome/browser/ui/tabs/crescent_stash.h kSpaceIDKey, which the history reads.
constexpr char kSpaceKey[] = "crescent.space_id.v1";
constexpr char kSpace[] = "home";
constexpr char kOtherSpace[] = "work";

// What the person, a page or the browser does.
enum class Event {
  kRowArchive,   // the split view's "×", "Archive Item", Close Other Tabs, a middle click (split_close.cc)
  kRowClose,     // a pinned split view's "−" (split_close.cc)
  kClearToday,   // browser_command_controller.cc ClearCrescentToday
  kCloseBelow,   // "Archive Tabs Below" on the first tab (TabStripModel::ExecuteCloseTabsCommand)
  kTabSearch,    // Tab Search "×" on the split view: WillCloseSplit, then each page (tab_search_page_handler.cc)
  kCloseFirst,   // ⌘W or a page's own "×" on the first page
  kScriptClose,  // the second page closes itself: window.close()
  kAutoArchive,  // the tab beside the split view is archived by itself (settings_services.cc)
  kStay,         // "Leave site?": stay, to the oldest question
  kLeave,        // "Leave site?": leave, to the oldest question
  kConfirm,      // the tab group deletion prompt: delete
  kCancel,       // the tab group deletion prompt: cancel
  kCancelQuit,   // a quit or window close is cancelled, pages asked having agreed to leave
  kBrowse,       // every open page goes to another address
  kSave,         // the history writes what it holds to its file
  kReopen,       // Reopen Closed Tab: the newest record
  kRestorePage,  // the Archive panel or chrome.sessions: the last page of the newest split view record
  kRestoreFirst,  // ... its first page
  kRestoreOld,   // the History menu: the oldest record
  kMove,         // a page left over from the split view goes to another Space
  kRestart,      // quit, and start again
  kCrash,        // a crash once the history was written, and start again
};
constexpr auto kEventNames = std::to_array<const char*>(
    {"archive-row", "row-minus", "clear-today", "close-below", "tab-search", "close-first", "script-close",
     "auto-archive", "stay", "leave", "confirm", "cancel", "cancel-quit", "browse", "save", "reopen", "restore-page",
     "restore-first", "restore-old", "move", "restart", "crash"});
constexpr int kEvents = static_cast<int>(Event::kCrash) + 1;
static_assert(kEventNames.size() == kEvents);

// What the browser tells the history about a page that stayed.
enum class Calls {
  kAll,   // every place the browser says so
  kStay,  // only the "stay" answer to "Leave site?"
  kNone,  // nothing: the three rules still hold
};

struct Variant {
  const char* name;
  int pages = 2;            // of the split view
  bool pinned = false;
  bool unloaded = false;    // ... as after a restart
  bool grouped = false;     // the split view is all of a tab group
  bool among = false;       // ... or is in one between the tabs "x" and "y"
  bool new_tab = false;     // its second page is a New Tab page
  unsigned prompts = 0;     // bit per page: it asks "Leave site?"
  bool other_asks = false;  // "x" asks it
};

std::vector<Variant> Variants() {
  std::vector<Variant> all;
  for (const unsigned prompts : {0u, 1u, 2u, 3u}) all.push_back({.name = "Today pair", .prompts = prompts});
  for (const unsigned prompts : {0u, 2u, 7u}) all.push_back({.name = "Today three", .pages = 3, .prompts = prompts});
  for (const unsigned prompts : {0u, 1u, 2u, 3u})
    all.push_back({.name = "pinned pair", .pinned = true, .prompts = prompts});
  all.push_back({.name = "pinned pair not loaded", .pinned = true, .unloaded = true, .prompts = 3});
  for (const unsigned prompts : {0u, 1u, 2u, 3u})
    all.push_back({.name = "pair that is a tab group", .grouped = true, .prompts = prompts});
  for (const unsigned prompts : {0u, 1u})
    all.push_back({.name = "pair with a New Tab page", .new_tab = true, .prompts = prompts});
  for (const unsigned prompts : {0u, 2u}) {
    for (const bool other_asks : {false, true})
      all.push_back({.name = "pair in a tab group", .among = true, .prompts = prompts, .other_asks = other_asks});
  }
  all.push_back({.name = "three in a tab group", .pages = 3, .among = true});
  all.push_back({.name = "three in a tab group", .pages = 3, .among = true, .other_asks = true});
  return all;
}

// A page of the model window: one address in its history.
class Page : public LiveTab {
 public:
  explicit Page(std::string url) : url_(std::move(url)) {}
  void Go(std::string url) { url_ = std::move(url); }
  const std::string& url() const { return url_; }
  SessionID GetSessionID() const override { return id_; }
  bool IsInitialBlankNavigation() override { return false; }
  int GetCurrentEntryIndex() override { return 0; }
  int GetPendingEntryIndex() override { return -1; }
  SerializedNavigationEntry GetEntryAtIndex(int index) override {
    SerializedNavigationEntry entry;
    entry.set_virtual_url(GURL(url_));
    entry.set_original_request_url(GURL(url_));
    entry.set_title(base::UTF8ToUTF16("Title of " + url_));
    entry.set_index(index);
    entry.set_timestamp(base::Time::Now());
    return entry;
  }
  SerializedNavigationEntry GetPendingEntry() override { return SerializedNavigationEntry(); }
  int GetEntryCount() override { return 1; }
  sessions::SerializedUserAgentOverride GetUserAgentOverride() override { return {}; }
  base::WeakPtr<LiveTab> GetWeakPtr() override { return weak_.GetWeakPtr(); }

 private:
  const SessionID id_ = SessionID::NewUnique();
  std::string url_;
  base::WeakPtrFactory<Page> weak_{this};
};

struct Tab {
  std::string identity;  // stays through restores and restarts
  std::unique_ptr<Page> live;
  bool pinned = false;
  bool loaded = true;
  bool prompts = false;
  std::string saved;        // a pin's saved address
  bool archive_at = false;  // being given to the Archive as a pin (ArchiveAtSavedURL)
  std::optional<split_tabs::SplitTabId> split;
  std::optional<tab_groups::TabGroupId> group;
};
bool Listable(const std::string& url) { return GURL(url).SchemeIsHTTPOrHTTPS(); }

// A tab group as saved (every one is): its id there, its id in the window while
// it is open (a new one each time it opens), and the tabs it keeps while closed.
struct SavedGroup {
  base::Uuid id;
  std::optional<tab_groups::TabGroupId> local;
  std::vector<std::pair<std::string, std::string>> kept;  // identity, address
};

class Window : public LiveTabContext {
 public:
  std::vector<std::unique_ptr<Tab>> tabs;
  std::vector<SavedGroup> saved;
  std::map<std::string, std::string> spaces;  // by identity; kSpace for the rest
  std::vector<raw_ptr<Tab>> added;                    // what the restore under way added
  bool misordered = false;                    // a split view's pages came in another order than listed
  // Set for the saved tab group sequences: a tab of a group that opens again has
  // a new identity (named here for the one it had), and the browser hears of the
  // opening with the addresses the group holds (TabGroupSyncDelegateDesktop,
  // crescent::NoteSavedGroupOpened).
  base::RepeatingCallback<std::string(const std::string&)> reopened_as;
  base::RepeatingCallback<void(const base::Uuid&, crescent::ArchiveSavedGroupState)> group_opened;
  // ... and with each tab of a saved group's own id there, by identity, where a
  // record names it (crescent/archive_keys.h kSavedTabKey); an earlier build's
  // records name none.
  bool names_saved_tabs = false;
  std::map<std::string, std::string> saved_tab_ids;

  int IndexOf(const std::string& identity) const {
    for (size_t i = 0; i < tabs.size(); ++i)
      if (tabs[i]->identity == identity) return static_cast<int>(i);
    return -1;
  }
  Tab* Find(const std::string& identity) {
    const int at = IndexOf(identity);
    return at < 0 ? nullptr : tabs[at].get();
  }
  std::string SpaceOf(const std::string& identity) const {
    const auto space = spaces.find(identity);
    return space == spaces.end() ? kSpace : space->second;
  }
  int GroupSize(const tab_groups::TabGroupId& group) const {
    return static_cast<int>(std::ranges::count_if(tabs, [&](const auto& tab) { return tab->group == group; }));
  }
  // The groups saved and open now.
  std::set<base::Uuid> OpenGroups() const {
    std::set<base::Uuid> open;
    for (const SavedGroup& group : saved)
      if (group.local && GroupSize(*group.local)) open.insert(group.id);
    return open;
  }
  void Save(const tab_groups::TabGroupId& group) {
    saved.push_back({base::Uuid::GenerateRandomV4(), group, {}});
  }

  void ShowBrowserWindow() override {}
  SessionID GetSessionID() const override { return id_; }
  sessions::SessionWindow::WindowType GetWindowType() const override {
    return sessions::SessionWindow::TYPE_NORMAL;
  }
  int GetTabCount() const override { return static_cast<int>(tabs.size()); }
  int GetSelectedIndex() const override { return 0; }
  std::string GetAppName() const override { return {}; }
  std::string GetUserTitle() const override { return {}; }
  LiveTab* GetLiveTabAt(int index) const override { return tabs.at(index)->live.get(); }
  LiveTab* GetActiveLiveTab() const override { return tabs.empty() ? nullptr : tabs.front()->live.get(); }
  std::map<std::string, std::string> GetExtraDataForTab(int index) const override {
    const Tab& tab = *tabs.at(index);
    std::map<std::string, std::string> extra = {{crescent::kArchiveTabIdentityKey, tab.identity},
                                                {kSpaceKey, SpaceOf(tab.identity)},
                                                {crescent::kArchiveReasonKey, "manual"}};
    if (tab.archive_at) extra[crescent::kArchiveAtKey] = tab.saved;
    if (const auto id = saved_tab_ids.find(tab.identity); tab.group && id != saved_tab_ids.end())
      extra[crescent::kSavedTabKey] = id->second;
    return extra;
  }
  std::map<std::string, std::string> GetExtraDataForWindow() const override { return {}; }
  std::optional<tab_groups::TabGroupId> GetTabGroupForTab(int index) const override { return tabs.at(index)->group; }
  std::optional<split_tabs::SplitTabId> GetSplitForTab(int index) const override { return tabs.at(index)->split; }
  const tab_groups::TabGroupVisualData* GetVisualDataForGroup(const tab_groups::TabGroupId&) const override {
    return &group_visual_;
  }
  const split_tabs::SplitTabVisualData* GetVisualDataForSplit(const split_tabs::SplitTabId&) const override {
    return &visual_;
  }
  const std::optional<base::Uuid> GetSavedTabGroupIdForGroup(const tab_groups::TabGroupId& local) const override {
    for (const SavedGroup& group : saved)
      if (group.local == local) return group.id;
    return std::nullopt;
  }
  const std::optional<tab_groups::TabGroupId> GetGroupIdForSavedGroup(const base::Uuid& id) const override {
    for (const SavedGroup& group : saved)
      if (group.id == id && group.local && GroupSize(*group.local)) return group.local;
    return std::nullopt;
  }
  bool IsEphemeralTabGroup(const tab_groups::TabGroupId&) const override { return false; }
  bool IsTabPinned(int index) const override { return tabs.at(index)->pinned; }
  void SetVisualDataForGroup(const tab_groups::TabGroupId&, const tab_groups::TabGroupVisualData&) override {}
  const std::optional<tab_groups::TabGroupId> GetInitialFocusedTabGroup() const override { return std::nullopt; }
  void SetFocusedTabGroup(const tab_groups::TabGroupId&) override {}
  const gfx::Rect GetRestoredBounds() const override { return gfx::Rect(); }
  ui::mojom::WindowShowState GetRestoredState() const override { return ui::mojom::WindowShowState::kNormal; }
  std::string GetWorkspace() const override { return {}; }
  // BrowserLiveTabContext::AddRestoredTab.
  LiveTab* AddRestoredTab(const tab_restore::Tab& record, int index, bool, bool restoring_group_or_window,
                          tab_restore::Type type) override {
    const auto saved_group = std::ranges::find_if(saved, [&](const SavedGroup& group) {
      return record.saved_group_id && group.id == *record.saved_group_id;
    });
    index = OutsideSplits(index);
    if (!record.group || saved_group == saved.end()) {
      LiveTab* live = Insert(Restored(record), index, record.group);
      // A tab of a group that is saved no longer saves it again.
      if (record.group && !GetSavedTabGroupIdForGroup(*record.group)) Save(*record.group);
      return live;
    }
    const crescent::ArchiveSavedGroupState held = State(*saved_group);
    if (!saved_group->local) Open(*saved_group);
    const tab_groups::TabGroupId group = *saved_group->local;
    if (restoring_group_or_window &&
        (type != tab_restore::Type::GROUP || !crescent::ComesBackIntoSavedGroup(record, held)))
      return nullptr;
    return Insert(Restored(record), OutsideSplits(IndexInGroup(group, record.index_in_group)), group);
  }
  // A restore into the tab in front, which the browser does not ask for here.
  LiveTab* ReplaceRestoredTab(const tab_restore::Tab&) override { NOTREACHED(); }
  // BrowserLiveTabContext::ReconstructSplit and ReconstructLargerSplit.
  void ReconstructSplit(LiveTab* one, LiveTab* two, split_tabs::SplitTabId id,
                        const split_tabs::SplitTabVisualData& visual) override {
    ReconstructLargerSplit({one, two}, id, visual);
  }
  void ReconstructLargerSplit(const std::vector<LiveTab*>& pages, split_tabs::SplitTabId id,
                              const split_tabs::SplitTabVisualData&) override {
    for (LiveTab* page : pages) {
      const int at = IndexOfLive(page);
      if (at < 0 || tabs[at]->split) return;
    }
    for (size_t i = 1; i < pages.size(); ++i) {
      if (IndexOfLive(pages[i]) < IndexOfLive(pages[i - 1])) misordered = true;
      // Each goes right after the one it follows (TabStripModel::RestoreSplit
      // puts them side by side).
      const int at = IndexOfLive(pages[i]);
      auto tab = std::move(tabs[at]);
      tabs.erase(tabs.begin() + at);
      tabs.insert(tabs.begin() + IndexOfLive(pages[i - 1]) + 1, std::move(tab));
    }
    for (LiveTab* page : pages) tabs[IndexOfLive(page)]->split = id;
  }
  void CloseTab() override {}

  // The saved group as it is: open, its tabs in the window; closed, those it kept.
  crescent::ArchiveSavedGroupState State(const SavedGroup& group) const {
    crescent::ArchiveSavedGroupState state;
    state.open = group.local && GroupSize(*group.local);
    const auto add = [&](const std::string& identity, const std::string& address) {
      state.urls.emplace_back(address);
      if (const auto id = saved_tab_ids.find(identity); id != saved_tab_ids.end()) state.ids.push_back(id->second);
    };
    if (state.open) {
      for (const auto& tab : tabs)
        if (tab->group == group.local) add(tab->identity, tab->live->url());
    } else {
      for (const auto& [identity, address] : group.kept) add(identity, address);
    }
    return state;
  }
  // The saved group opens with the tabs it kept, at the end.
  void Open(SavedGroup& saved_group) {
    saved_group.local = tab_groups::TabGroupId::GenerateNew();
    crescent::ArchiveSavedGroupState held{true};
    for (const auto& [identity, address] : std::exchange(saved_group.kept, {})) {
      auto tab = std::make_unique<Tab>();
      tab->identity = reopened_as ? reopened_as.Run(identity) : identity;
      tab->live = std::make_unique<Page>(address);
      tab->saved = address;
      held.urls.emplace_back(address);
      // The tab is the same one in the group.
      if (names_saved_tabs) held.ids.push_back(saved_tab_ids[tab->identity] = saved_tab_ids[identity]);
      added.push_back(tab.get());
      Insert(std::move(tab), GetTabCount(), *saved_group.local);
    }
    if (group_opened) group_opened.Run(saved_group.id, std::move(held));
  }

 private:
  int IndexOfLive(const LiveTab* page) const {
    for (size_t i = 0; i < tabs.size(); ++i)
      if (tabs[i]->live.get() == page) return static_cast<int>(i);
    return -1;
  }
  int OutsideSplits(int index) const {
    std::vector<std::string> splits;
    for (const auto& tab : tabs) splits.push_back(tab->split ? tab->split->ToString() : std::string());
    return crescent::PlaceOutsideSplits(splits, index);
  }
  // Where the group's tabs start, and the place after the last.
  std::pair<int, int> RangeOf(const tab_groups::TabGroupId& group) const {
    int start = 0;
    while (start < GetTabCount() && tabs[start]->group != group) ++start;
    return {start, start + GroupSize(group)};
  }
  // GetInsertionIndexInGroup.
  int IndexInGroup(const tab_groups::TabGroupId& group, int index_in_group) const {
    if (!GroupSize(group)) return GetTabCount();
    const auto [start, end] = RangeOf(group);
    return index_in_group < 0 ? end : std::min(start + index_in_group, end);
  }
  // chrome::AddRestoredTab: pins among the pins, never inside another group, and
  // a group's tabs side by side.
  LiveTab* Insert(std::unique_ptr<Tab> tab, int index, std::optional<tab_groups::TabGroupId> group) {
    const int pins = static_cast<int>(std::ranges::count_if(tabs, [](const auto& other) { return other->pinned; }));
    index = tab->pinned ? std::min(index, pins) : std::clamp(index, pins, GetTabCount());
    if (index > 0 && index < GetTabCount() && tabs[index]->group && tabs[index - 1]->group == tabs[index]->group &&
        tabs[index]->group != group) {
      index = RangeOf(*tabs[index]->group).second;
    }
    if (group && GroupSize(*group)) {
      const auto [start, end] = RangeOf(*group);
      index = std::clamp(index, start, end);
    }
    tab->group = group;
    LiveTab* live = tab->live.get();
    tabs.insert(tabs.begin() + index, std::move(tab));
    return live;
  }
  std::unique_ptr<Tab> Restored(const tab_restore::Tab& record) {
    auto tab = std::make_unique<Tab>();
    const auto identity = record.extra_data.find(crescent::kArchiveTabIdentityKey);
    if (identity != record.extra_data.end()) tab->identity = identity->second;
    const auto space = record.extra_data.find(kSpaceKey);
    if (space != record.extra_data.end()) spaces[tab->identity] = space->second;
    tab->live = std::make_unique<Page>(
        record.navigations.at(record.normalized_navigation_index()).virtual_url().spec());
    tab->pinned = record.pinned;
    tab->saved = tab->live->url();
    // Restored into a saved group it is a new tab there.
    if (names_saved_tabs) saved_tab_ids[tab->identity] = base::Uuid::GenerateRandomV4().AsLowercaseString();
    added.push_back(tab.get());
    return tab;
  }

  const SessionID id_ = SessionID::NewUnique();
  const split_tabs::SplitTabVisualData visual_{split_tabs::SplitTabLayout::kStacked, 0.25};
  const tab_groups::TabGroupVisualData group_visual_;
};

class Client : public sessions::TabRestoreServiceClient {
 public:
  Client(Window* window, base::FilePath path) : window_(window), path_(std::move(path)) {}
  LiveTabContext* CreateLiveTabContext(LiveTabContext*, sessions::SessionWindow::WindowType, const std::string&,
                                       const gfx::Rect&, ui::mojom::WindowShowState, const std::string&,
                                       const std::string&, const std::map<std::string, std::string>&) override {
    return window_;
  }
  LiveTabContext* FindLiveTabContextForTab(const LiveTab*) override { return window_; }
  LiveTabContext* FindLiveTabContextWithID(SessionID) override { return window_; }
  LiveTabContext* FindLiveTabContextWithGroup(tab_groups::TabGroupId group) override {
    return window_->GroupSize(group) ? window_.get() : nullptr;
  }
  bool ShouldTrackURLForRestore(const GURL& url) override { return url.is_valid(); }
  std::string GetExtensionAppIDForTab(LiveTab*) override { return {}; }
  base::FilePath GetPathToSaveTo() override { return path_; }
  GURL GetNewTabURL() override { return GURL("chrome://newtab/"); }
  bool HasLastSession() override { return false; }
  void GetLastSession(sessions::GetLastSessionCallback) override {}

 private:
  const raw_ptr<Window> window_;
  const base::FilePath path_;
};

// What went wrong, over every case: how often each rule, and the first cases.
struct Report {
  std::map<std::string, int> rules;
  std::vector<std::string> first;
  int failing_cases = 0;
  int cases = 0;
};

// The model browser: one window and its closed-tab history.
class Browser {
 public:
  Browser(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt, const Variant& variant,
          Calls calls)
      : tasks_(tasks), crypt_(crypt), variant_(variant), calls_(calls) {
    CHECK(directory_.CreateUniqueTempDir());
    Start();
    const auto split = split_tabs::SplitTabId::GenerateNew();
    const auto group = tab_groups::TabGroupId::GenerateNew();
    std::vector<std::string> layout;
    if (variant.among) layout.push_back("x");
    for (int i = 0; i < variant.pages; ++i) layout.push_back(std::string(1, static_cast<char>('a' + i)));
    if (variant.among) layout.push_back("y");
    layout.push_back("s");
    if (variant.grouped || variant.among) window_.Save(group);
    for (const std::string& name : layout) {
      const bool beside = name == "s";
      const bool other = beside || name == "x" || name == "y";
      const int i = other ? 0 : name[0] - 'a';
      auto tab = std::make_unique<Tab>();
      tab->identity = base::Uuid::GenerateRandomV4().AsLowercaseString();
      tab->saved = "https://" + name + ".test/saved";
      tab->live = std::make_unique<Page>(variant.new_tab && name == "b" ? "chrome://newtab/"
                                                                       : "https://" + name + ".test/1");
      if (!other) {
        tab->split = split;
        tab->pinned = variant.pinned;
        tab->loaded = !variant.unloaded;
        tab->prompts = (variant.prompts >> i) & 1;
      }
      if (!beside && (variant.grouped || variant.among)) tab->group = group;
      if (name == "x") tab->prompts = variant.other_asks;
      names_[tab->identity] = name;
      window_.tabs.push_back(std::move(tab));
    }
  }
  ~Browser() { Stop(/*crash=*/false); }

  const std::vector<std::string>& failures() const { return failures_; }

  // The window's tabs, in order.
  void CheckStrip(const std::string& wanted) {
    std::vector<std::string> names;
    for (const auto& tab : window_.tabs) names.push_back(Name(tab->identity));
    if (base::JoinString(names, " ") != wanted)
      Fail("order", "the tabs are " + base::JoinString(names, " ") + ", not " + wanted);
  }

  // False: the event cannot happen now.
  bool Do(Event event) {
    // (A second save in a row would write nothing new.)
    if (event != Event::kSave) just_saved_ = false;
    switch (event) {
      case Event::kRowArchive:
      case Event::kRowClose: {
        const std::vector<std::string> pages = SplitPages();
        if (pages.empty() || closing_) return false;
        const bool archive = event == Event::kRowArchive;
        if (!archive && (!window_.Find(pages.front())->pinned || !AnyLoaded(pages))) return false;
        StartSplitClose(pages, archive);
        return true;
      }
      case Event::kClearToday:
        return ClearToday();
      case Event::kCloseBelow:
        return CloseBelow();
      case Event::kTabSearch: {
        std::vector<std::string> pages = SplitPages();
        if (pages.empty()) return false;
        // WillCloseSplit, before any page is asked.
        Record(*window_.Find(pages.front())->split);
        // TabStripService closes from the last tab to the first.
        std::ranges::reverse(pages);
        for (const std::string& page : pages) CloseAsked(page, /*asks_group=*/true);
        return true;
      }
      case Event::kCloseFirst:
      case Event::kScriptClose: {
        const std::string page = Named(event == Event::kCloseFirst ? "a" : "b");
        if (page.empty()) return false;
        if (event == Event::kCloseFirst) {
          if (closing_ && std::ranges::contains(closing_->pages, page)) return false;
          CloseAsked(page, /*asks_group=*/false);
          return true;
        }
        ScriptClose(page);
        return true;
      }
      case Event::kAutoArchive: {
        const std::string page = Named("s");
        Tab* tab = page.empty() ? nullptr : window_.Find(page);
        if (!tab || tab->pinned || tab->split || tab->group) return false;
        RealClose(page);
        return true;
      }
      case Event::kStay:
      case Event::kLeave: {
        if (prompts_.empty()) return false;
        const std::string page = prompts_.front();
        prompts_.erase(prompts_.begin());
        const bool for_split = closing_ && closing_->asked == page;
        if (event == Event::kStay) {
          // UnloadController::BeforeUnloadFired(false).
          if (calls_ != Calls::kNone) Stayed(page);
          alone_.insert(page);
          if (for_split) CallOff();
        } else if (for_split) {
          // Held until every page has agreed.
          closing_->asked.clear();
          AskNext();
        } else {
          RealClose(page);
        }
        return true;
      }
      case Event::kConfirm:
      case Event::kCancel: {
        if (dialog_.empty()) return false;
        const std::string page = std::exchange(dialog_, std::string());
        if (event == Event::kCancel) {
          // BrowserTabStripModelDelegate::CloseTab: the close is dropped.
          if (calls_ == Calls::kAll) Stayed(page);
          alone_.insert(page);
          return true;
        }
        // The tab is closed, still in its group, which goes with it.
        CloseAsked(page, /*asks_group=*/false);
        return true;
      }
      case Event::kCancelQuit: {
        if (just_cancelled_) return false;
        // UnloadController::CancelWindowClose: whatever was about to close stays.
        for (const auto& tab : window_.tabs) {
          if (calls_ == Calls::kAll) Stayed(tab->identity);
          alone_.insert(tab->identity);
        }
        std::erase_if(prompts_, [this](const std::string& page) { return !closing_ || closing_->asked != page; });
        just_cancelled_ = true;
        return true;
      }
      case Event::kBrowse: {
        ++visit_;
        bool any = false;
        for (const auto& tab : window_.tabs) {
          if (!Listable(tab->live->url())) continue;
          GURL::Replacements path;
          const std::string next = "/" + base::NumberToString(visit_);
          path.SetPathStr(next);
          tab->live->Go(GURL(tab->live->url()).ReplaceComponents(path).spec());
          any = true;
        }
        return any;
      }
      case Event::kSave:
        if (just_saved_) return false;
        tasks_->FastForwardBy(base::Seconds(30));
        just_saved_ = true;
        return true;
      case Event::kReopen:
      case Event::kRestorePage:
      case Event::kRestoreFirst:
      case Event::kRestoreOld: {
        std::vector<const tab_restore::Entry*> records = Records();
        using Disposition = ui::mojom::WindowOpenDisposition;
        if (event == Event::kRestorePage || event == Event::kRestoreFirst) {
          for (const auto* entry : records) {
            if (entry->type != tab_restore::Type::SPLIT) continue;
            const auto& pages = static_cast<const tab_restore::Split&>(*entry).tabs;
            Restore((event == Event::kRestorePage ? pages.back() : pages.front())->id,
                    Disposition::kNewForegroundTab);
            return true;
          }
          return false;
        }
        if (records.empty() || (event == Event::kRestoreOld && records.size() < 2)) return false;
        // Reopen Closed Tab asks for no place; the History menu for a new tab.
        if (event == Event::kReopen) Restore(records.front()->id, Disposition::kUnknown);
        else Restore(records.back()->id, Disposition::kNewForegroundTab);
        return true;
      }
      case Event::kMove: {
        // "Move to Space", which takes a tab out of its group.
        for (const auto& tab : window_.tabs) {
          const std::string name = Name(tab->identity);
          if (tab->split || name.size() != 1 || name[0] > 'c' || window_.SpaceOf(tab->identity) != kSpace ||
              tab->pinned || std::ranges::contains(prompts_, tab->identity) || closing_) {
            continue;
          }
          window_.spaces[tab->identity] = kOtherSpace;
          Ungroup(*tab);
          return true;
        }
        return false;
      }
      case Event::kRestart:
      case Event::kCrash:
        Restart(event == Event::kCrash);
        return true;
    }
    NOTREACHED();
  }

  // Whether a question is open: a page asked, a prompt up, or a split view's
  // close waiting.
  bool Waiting() const { return !prompts_.empty() || !dialog_.empty() || closing_; }

  // After an event: the three rules.
  void Check(const std::string& when) {
    std::map<std::string, int> times;
    std::set<std::string> open;
    for (const auto& tab : window_.tabs) open.insert(tab->identity);
    if (open.size() != window_.tabs.size()) Fail("I3", when + ": a page is open twice");
    for (const auto* entry : Records()) {
      if (entry->type == tab_restore::Type::SPLIT) {
        std::vector<std::string> order;
        for (const auto* tab : crescent::ArchiveEntryTabs(*entry))
          order.push_back(Name(tab->extra_data.at(crescent::kArchiveTabIdentityKey)));
        if (!std::ranges::is_sorted(order))
          Fail("order", when + ": a split view's record lists " + base::JoinString(order, " "));
      }
      for (const auto* tab : crescent::ArchiveEntryTabs(*entry)) {
        const std::string identity = tab->extra_data.at(crescent::kArchiveTabIdentityKey);
        ++times[identity];
        const auto closed = closed_.find(identity);
        if (closed == closed_.end()) continue;
        const std::string address = tab->navigations[tab->normalized_navigation_index()].virtual_url().spec();
        if (address != closed->second.address)
          Fail("I1", when + ": " + Name(identity) + " listed at " + address + ", closed at " + closed->second.address);
        // The panel of the page's Space. A page of a saved tab group is listed
        // only with the whole group (a known limit, not checked here).
        if (!closed->second.pinned && !closed->second.grouped &&
            !std::ranges::contains(crescent::ArchiveOfferedPages(*entry, kSpaceKey, closed->second.space, open,
                                                                 window_.OpenGroups()),
                                   tab))
          Fail("I1", when + ": " + Name(identity) + " is listed but the Archive does not offer it");
      }
    }
    for (const auto& [identity, closed] : closed_) {
      if (times[identity] != 1)
        Fail("I1", when + ": closed " + Name(identity) + " listed " + base::NumberToString(times[identity]) + " times");
    }
    for (const auto& [identity, count] : times) {
      if (!count) continue;
      if (open.contains(identity)) Fail("I2", when + ": open " + Name(identity) + " listed as closed");
      else if (!closed_.contains(identity)) Fail("I3", when + ": " + Name(identity) + " listed but never closed");
    }
  }

  // The case's end: a restart, then every record restored.
  void Finish() {
    Restart(/*crash=*/false);
    Check("after the last restart");
    for (int round = 0; round < 32; ++round) {
      const auto records = Records();
      if (records.empty()) break;
      Restore(records.front()->id);
      Check("restoring everything");
      if (!failures_.empty()) return;
    }
    if (!closed_.empty()) Fail("I3", "never came back: " + Name(closed_.begin()->first));
  }

 private:
  struct Closed {
    std::string address;
    bool pinned = false;
    std::string space;
    bool grouped = false;
  };
  struct SplitClose {
    bool archive = false;
    std::vector<std::string> pages, ask;
    std::string asked;
  };

  void Start() {
    history_ = std::make_unique<sessions::TabRestoreServiceImpl>(
        std::make_unique<Client>(&window_, directory_.GetPath()), /*pref_service=*/nullptr,
        /*time_factory=*/nullptr, crypt_);
  }
  void Stop(bool crash) {
    if (crash) {
      // The delayed save has happened; nothing else is written.
      tasks_->FastForwardBy(base::Seconds(30));
    } else {
      history_->Shutdown();
    }
    tasks_->RunUntilIdle();
    history_.reset();
    tasks_->RunUntilIdle();
  }
  void Restart(bool crash) {
    if (!crash) {
      // UnloadController::OnWindowClosing, then the tab strip closing all.
      history_->BrowserClosing(&window_);
      for (int i = 0; i < window_.GetTabCount(); ++i) history_->CreateHistoricalTab(window_.GetLiveTabAt(i), i);
      history_->BrowserClosed(&window_);
    }
    Stop(crash);
    // The session restores the pages under new ids; pins come back unloaded.
    for (auto& tab : window_.tabs) {
      tab->live = std::make_unique<Page>(tab->live->url());
      tab->loaded = !tab->pinned;
      alone_.insert(tab->identity);
    }
    prompts_.clear();
    closing_.reset();
    dialog_.clear();
    just_cancelled_ = false;
    Start();
    history_->LoadTabsFromLastSession();
    tasks_->RunUntilIdle();
    CHECK(history_->IsLoaded());
  }

  // Every record but the windows quits leave, newest first. A closed tab group
  // that is open again is not one: the Archive does not offer it.
  std::vector<const tab_restore::Entry*> Records() {
    std::vector<const tab_restore::Entry*> records;
    const std::set<base::Uuid> open = window_.OpenGroups();
    for (const auto& entry : history_->entries()) {
      if (entry->type == tab_restore::Type::WINDOW) continue;
      if (entry->type == tab_restore::Type::GROUP) {
        const auto& saved = static_cast<const tab_restore::Group&>(*entry).saved_group_id;
        if (saved && open.contains(*saved)) continue;
      }
      records.push_back(entry.get());
    }
    return records;
  }
  void Restore(SessionID id,
               ui::mojom::WindowOpenDisposition disposition = ui::mojom::WindowOpenDisposition::kUnknown) {
    window_.added.clear();
    std::set<std::string> open;
    for (const auto& tab : window_.tabs) open.insert(tab->identity);
    history_->RestoreEntryById(&window_, id, disposition);
    if (window_.added.empty()) Fail("I3", "a record restored nothing");
    if (std::exchange(window_.misordered, false))
      Fail("order", "a split view's pages came back in another order than its record lists them");
    std::vector<Tab*> twice;
    for (Tab* tab : window_.added) {
      const auto closed = closed_.find(tab->identity);
      if (!open.insert(tab->identity).second) {
        Fail("I3", "restored " + Name(tab->identity) + " while it was open");
        twice.push_back(tab);
      } else if (closed == closed_.end()) {
        Fail("I3", "restored " + Name(tab->identity) + ", which had not closed");
      } else {
        if (closed->second.address != tab->live->url())
          Fail("I1", "restored " + Name(tab->identity) + " at " + tab->live->url());
        closed_.erase(closed);
      }
      alone_.insert(tab->identity);
    }
    // The model keeps one of each.
    window_.added.clear();
    std::erase_if(window_.tabs, [&](const auto& tab) { return std::ranges::contains(twice, tab.get()); });
    just_cancelled_ = false;
  }

  std::string Name(const std::string& identity) { return names_[identity]; }
  std::string Named(const std::string& name) {
    for (const auto& tab : window_.tabs)
      if (names_[tab->identity] == name) return tab->identity;
    return std::string();
  }
  // The pages of the first split view in the window.
  std::vector<std::string> SplitPages() {
    std::vector<std::string> pages;
    std::optional<split_tabs::SplitTabId> split;
    for (const auto& tab : window_.tabs) {
      if (!tab->split || (split && tab->split != split)) continue;
      split = tab->split;
      pages.push_back(tab->identity);
    }
    return pages;
  }
  bool AnyLoaded(const std::vector<std::string>& pages) {
    return std::ranges::any_of(pages, [this](const std::string& page) { return window_.Find(page)->loaded; });
  }
  bool Asks(const Tab& tab) { return tab.prompts && tab.loaded; }
  bool Asked(const std::string& page) { return std::ranges::contains(prompts_, page); }

  // TabRestoreService::CreateHistoricalSplit.
  void Record(split_tabs::SplitTabId split) {
    for (const auto& tab : window_.tabs)
      if (tab->split == split && !tab->pinned) alone_.erase(tab->identity);
    history_->CreateHistoricalSplit(&window_, split);
  }
  void Stayed(const std::string& page) {
    if (Tab* tab = window_.Find(page)) history_->TabCloseStopped(tab->live->GetSessionID());
  }

  // The page is closed: TabStripModel::DetachTabImpl records it, then takes it
  // out; a split view left with two or more pages is made anew.
  void RealClose(const std::string& page) {
    const int at = window_.IndexOf(page);
    if (at < 0) return;
    Tab& tab = *window_.tabs[at];
    history_->CreateHistoricalTab(tab.live.get(), at);
    const bool listable = Listable(tab.live->url());
    if (listable) {
      closed_[page] = {tab.archive_at ? tab.saved : tab.live->url(), tab.pinned, window_.SpaceOf(page),
                       tab.group.has_value()};
    }
    const auto group = tab.group;
    const bool stayed = alone_.contains(page);
    const auto split = tab.split;
    std::erase(prompts_, page);
    if (dialog_ == page) dialog_.clear();
    window_.tabs.erase(window_.tabs.begin() + at);
    if (group && !window_.GroupSize(*group)) GroupGone(*group);
    if (split) {
      std::vector<Tab*> rest;
      for (auto& other : window_.tabs)
        if (other->split == split) rest.push_back(other.get());
      const auto next = split_tabs::SplitTabId::GenerateNew();
      for (Tab* other : rest) {
        if (rest.size() < 2) other->split.reset();
        else other->split = next;
      }
    }
    just_cancelled_ = false;
    // A page that stayed, closing after: a record of its own.
    if (calls_ == Calls::kAll && listable && stayed) {
      for (const auto* entry : Records()) {
        for (const auto* record : crescent::ArchiveEntryTabs(*entry)) {
          if (record->extra_data.at(crescent::kArchiveTabIdentityKey) == page &&
              entry->type != tab_restore::Type::TAB)
            Fail("alone", Name(page) + " stayed, then closed, and is recorded with others");
        }
      }
    }
  }
  // `pages` closed together as one: one record, in their order.
  void CheckOneRecord(const std::vector<std::string>& pages) {
    std::vector<std::string> wanted;
    for (const std::string& page : pages)
      if (closed_.contains(page)) wanted.push_back(page);
    if (calls_ != Calls::kAll || wanted.size() < 2) return;
    for (const auto* entry : Records()) {
      std::vector<std::string> found;
      for (const auto* tab : crescent::ArchiveEntryTabs(*entry))
        found.push_back(tab->extra_data.at(crescent::kArchiveTabIdentityKey));
      if (found == wanted) return;
    }
    Fail("together", "a split view closed as one is not one record in its order");
  }

  // The group's last tab has left it: the saved group goes too, unless the group
  // was closed whole, which keeps it.
  void GroupGone(const tab_groups::TabGroupId& group) {
    if (keeping_ == group) {
      for (SavedGroup& saved : window_.saved)
        if (saved.local == group) saved.local.reset();
    } else {
      std::erase_if(window_.saved, [&](const SavedGroup& saved) { return saved.local == group; });
    }
    history_->GroupClosed(group);
  }
  void Ungroup(Tab& tab) {
    const auto group = std::exchange(tab.group, std::nullopt);
    if (group && !window_.GroupSize(*group)) GroupGone(*group);
  }
  // TabStripModel::CloseAllTabsInGroup, with the saved group kept: one record.
  void CloseWholeGroup(const tab_groups::TabGroupId& group) {
    history_->CreateHistoricalGroup(&window_, group);
    std::vector<std::string> pages;
    for (const auto& tab : window_.tabs) {
      if (tab->group != group) continue;
      pages.push_back(tab->identity);
      alone_.erase(tab->identity);
    }
    for (SavedGroup& saved : window_.saved) {
      if (saved.local != group) continue;
      saved.kept.clear();
      for (const std::string& page : pages) saved.kept.push_back({page, window_.Find(page)->live->url()});
    }
    keeping_ = group;
    for (const std::string& page : pages) RealClose(page);
    keeping_.reset();
  }

  // The first tab's "Archive Tabs Below" (TabStripModel::ExecuteCloseTabsCommand).
  bool CloseBelow() {
    std::vector<std::string> targets;
    for (size_t i = 1; i < window_.tabs.size(); ++i) targets.push_back(window_.tabs[i]->identity);
    if (targets.empty()) return false;
    // crescent/split_row.h PlanClosingTabs: a pinned split view unloads, and a
    // split view named whole, with nothing else, is archived as one.
    const size_t named = targets.size();
    std::erase_if(targets, [&](const std::string& id) {
      const Tab& tab = *window_.Find(id);
      return tab.pinned && tab.split;
    });
    if (targets.size() != named && !closing_) StartSplitClose(SplitPages(), /*archive=*/false);
    if (targets.empty()) return true;
    const std::vector<std::string> split = SplitPages();
    if (!split.empty() && targets == split) {
      if (!closing_) StartSplitClose(split, /*archive=*/true);
      return true;
    }
    // Groups named whole close first, and stay saved.
    std::set<tab_groups::TabGroupId> whole;
    for (const std::string& id : targets) {
      const auto group = window_.Find(id)->group;
      if (group && std::ranges::count_if(targets, [&](const std::string& other) {
            return window_.Find(other)->group == group;
          }) == window_.GroupSize(*group)) {
        whole.insert(*group);
      }
    }
    for (const auto& group : whole) {
      std::erase_if(targets, [&](const std::string& id) { return window_.Find(id)->group == group; });
      CloseWholeGroup(group);
    }
    CloseTogether(targets, /*records_each=*/false);
    return true;
  }

  // TabStripModel::CloseWebContentsAt for the person or a command.
  void CloseAsked(const std::string& page, bool asks_group) {
    Tab* tab = window_.Find(page);
    if (!tab) return;
    if (closing_ && std::ranges::contains(closing_->pages, page)) return;  // SplitCloseUnderWay
    if (tab->pinned && tab->split) {
      // A pinned split view's page closes the whole split view, which stays pinned.
      if (!closing_) StartSplitClose(SplitPages(), /*archive=*/false);
      return;
    }
    if (asks_group && tab->group && window_.GroupSize(*tab->group) == 1) {
      if (dialog_.empty()) dialog_ = page;
      return;
    }
    if (Asks(*tab)) {
      if (!Asked(page)) prompts_.push_back(page);
      just_cancelled_ = false;
      return;
    }
    RealClose(page);
  }
  // window.close(): no question; a split view close waiting for the page is off,
  // and an archive goes on with the rest (split_close.cc Drop).
  void ScriptClose(const std::string& page) {
    std::optional<SplitClose> dropped;
    if (closing_ && std::ranges::contains(closing_->pages, page)) dropped = *closing_;
    RealClose(page);
    if (!dropped) return;
    CallOff();
    std::vector<std::string> rest = SplitPages();
    if (dropped->archive && rest.size() >= 2 && rest.size() + 1 == dropped->pages.size())
      StartSplitClose(rest, /*archive=*/true);
  }

  bool ClearToday() {
    std::vector<std::string> targets;
    for (const auto& tab : window_.tabs)
      if (!tab->pinned && window_.SpaceOf(tab->identity) == kSpace) targets.push_back(tab->identity);
    if (targets.empty()) return false;
    CloseTogether(targets, /*records_each=*/true);
    just_cancelled_ = false;
    return true;
  }
  // The tabs closed one after another, each split view named whole noted first:
  // all of them before any closes (TabStripModel::ExecuteCloseTabs), or each as
  // its first page's turn comes (`records_each`, ClearCrescentToday).
  void CloseTogether(const std::vector<std::string>& targets, bool records_each) {
    std::set<split_tabs::SplitTabId> recorded;
    std::vector<std::vector<std::string>> splits;
    const auto record = [&](const std::string& page) {
      Tab* tab = window_.Find(page);
      if (!tab || !tab->split || recorded.contains(*tab->split)) return;
      std::vector<std::string> members;
      for (const auto& other : window_.tabs)
        if (other->split == tab->split) members.push_back(other->identity);
      if (!std::ranges::all_of(members, [&](const std::string& id) { return std::ranges::contains(targets, id); }))
        return;
      recorded.insert(*tab->split);
      Record(*tab->split);
      // (What is left of a split view whose first page has just closed is
      // asked for again, and is not a split view of its own.)
      if (std::ranges::none_of(splits,
                               [&](const auto& earlier) { return std::ranges::contains(earlier, page); }))
        splits.push_back(members);
    };
    if (!records_each)
      for (const std::string& page : targets) record(page);
    for (const std::string& page : targets) {
      if (records_each) record(page);
      CloseAsked(page, /*asks_group=*/false);
    }
    for (const auto& pages : splits)
      if (std::ranges::none_of(pages, [this](const std::string& id) { return window_.Find(id) != nullptr; }))
        CheckOneRecord(pages);
  }

  // crescent/split_close.cc: the pages that ask are asked one at a time.
  void StartSplitClose(const std::vector<std::string>& pages, bool archive) {
    closing_ = SplitClose{archive, pages, {}, {}};
    for (const std::string& page : pages)
      if (Asks(*window_.Find(page))) closing_->ask.push_back(page);
    just_cancelled_ = false;
    AskNext();
  }
  void AskNext() {
    while (!closing_->ask.empty()) {
      const std::string page = closing_->ask.front();
      closing_->ask.erase(closing_->ask.begin());
      Tab* tab = window_.Find(page);
      if (!tab || !Asks(*tab)) continue;
      closing_->asked = page;
      if (!Asked(page)) prompts_.push_back(page);
      return;
    }
    const SplitClose closing = *std::exchange(closing_, std::nullopt);
    std::vector<std::string> pages;
    for (const std::string& page : closing.pages)
      if (window_.Find(page)) pages.push_back(page);
    if (pages.empty()) return;
    if (closing.archive) {
      Archive(pages);
    } else {
      for (const std::string& page : pages) window_.Find(page)->loaded = false;
    }
  }
  // split_close.cc CallOff.
  void CallOff() {
    if (!closing_) return;
    const SplitClose closing = *std::exchange(closing_, std::nullopt);
    for (const std::string& page : closing.pages) {
      if (calls_ == Calls::kAll) Stayed(page);
      alone_.insert(page);
    }
    std::erase(prompts_, closing.asked);
  }
  // split_close.cc Archive: a pinned split view leaves the pins first; one that
  // is a whole tab group closes as that group.
  void Archive(const std::vector<std::string>& pages) {
    Tab* first = window_.Find(pages.front());
    if (!first->split) return;
    if (first->pinned) {
      for (const std::string& page : pages) window_.Find(page)->archive_at = true;
      for (const std::string& page : pages) window_.Find(page)->pinned = false;
    }
    for (const std::string& page : pages) std::erase(prompts_, page);
    if (const auto group = first->group; group && window_.GroupSize(*group) == static_cast<int>(pages.size())) {
      CloseWholeGroup(*group);
    } else {
      for (const std::string& page : pages) Ungroup(*window_.Find(page));
      Record(*first->split);
      for (const std::string& page : pages) RealClose(page);
    }
    for (const std::string& page : pages)
      if (Tab* tab = window_.Find(page)) tab->archive_at = false;
    CheckOneRecord(pages);
  }

  void Fail(const std::string& rule, const std::string& what) { failures_.push_back(rule + " " + what); }

  const raw_ref<base::test::TaskEnvironment> tasks_;
  const raw_ptr<os_crypt_async::OSCryptAsync> crypt_;
  const Variant variant_;
  const Calls calls_;
  base::ScopedTempDir directory_;
  Window window_;
  std::unique_ptr<sessions::TabRestoreServiceImpl> history_;
  std::map<std::string, std::string> names_;
  std::map<std::string, Closed> closed_;  // closed and not restored since
  std::vector<std::string> prompts_;      // pages asked "Leave site?", oldest first
  std::optional<SplitClose> closing_;     // the split view close under way
  std::string dialog_;                    // the page the group deletion prompt is about
  std::set<std::string> alone_;           // pages no record under way holds
  std::optional<tab_groups::TabGroupId> keeping_;  // the group closing whole
  bool just_cancelled_ = false;
  bool just_saved_ = false;
  int visit_ = 1;
  std::vector<std::string> failures_;
};

// ------------------------------------- a saved tab group, record after record --
// One saved tab group closed whole, opened from its own interface or by a
// restore, a page of it closed, a link followed in it, and restarts. After each
// event the Archive's panel (crescent/archive_views.cc) offers each page that is
// not open exactly once and no page that is, and at the end restoring all it
// offers opens every page once.
enum class GroupEvent {
  kCloseGroup,        // "Close group": the saved group keeps its tabs
  kStaysFirst,        // ... and the first page asks to stay: the group stays open with it
  kStaysLast,         // ... or the last
  kOpen,              // the group opened from its own interface
  kCloseFirst,        // the open group's first tab closed
  kCloseLast,         // ... its last
  kFollow,            // a link followed in the open group's first tab
  kPanelNewest,       // the Archive's newest row restored
  kPanelOldest,       // ... its oldest
  kReopen,            // Reopen Closed Tab
  kSave,
  kRestart,
  kCrash,
  kRemovedElsewhere,  // the closed group's last tab removed from it (another device)
};
constexpr auto kGroupEventNames = std::to_array<const char*>(
    {"close-group", "stays-first", "stays-last", "open", "close-first", "close-last", "follow", "panel-newest",
     "panel-oldest", "reopen", "save", "restart", "crash", "removed-elsewhere"});
constexpr int kGroupEvents = static_cast<int>(GroupEvent::kRemovedElsewhere) + 1;
static_assert(kGroupEventNames.size() == kGroupEvents);

class GroupBrowser {
 public:
  // `twins`: the group's two tabs show one address. `unnamed`: its records are
  // an earlier build's, which name no tab of the group.
  GroupBrowser(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt, bool twins, bool unnamed)
      : tasks_(tasks), crypt_(crypt), unnamed_(unnamed) {
    CHECK(directory_.CreateUniqueTempDir());
    window_.names_saved_tabs = !unnamed;
    window_.reopened_as = base::BindRepeating(&GroupBrowser::ReopenedAs, base::Unretained(this));
    window_.group_opened = base::BindRepeating(&GroupBrowser::GroupOpened, base::Unretained(this));
    Start();
    const auto group = tab_groups::TabGroupId::GenerateNew();
    window_.Save(group);
    for (const char* name : {"x", "y", "s"}) {
      auto tab = std::make_unique<Tab>();
      tab->identity = base::Uuid::GenerateRandomV4().AsLowercaseString();
      tab->saved = std::string("https://") + (twins && name[0] == 'y' ? "x" : name) + ".test/1";
      tab->live = std::make_unique<Page>(tab->saved);
      if (name[0] != 's') tab->group = group;
      names_[tab->identity] = name;
      if (!unnamed) window_.saved_tab_ids[tab->identity] = base::Uuid::GenerateRandomV4().AsLowercaseString();
      window_.tabs.push_back(std::move(tab));
    }
  }
  ~GroupBrowser() { Stop(/*crash=*/false); }

  const std::vector<std::string>& failures() const { return failures_; }

  bool Do(GroupEvent event) {
    if (event != GroupEvent::kSave) just_saved_ = false;
    switch (event) {
      case GroupEvent::kCloseGroup: {
        if (!Local()) return false;
        const tab_groups::TabGroupId group = *Local();
        history_->CreateHistoricalGroup(&window_, group);
        std::vector<std::pair<std::string, std::string>> kept;
        for (const auto& tab : window_.tabs)
          if (tab->group == group) kept.push_back({tab->identity, tab->live->url()});
        for (const auto& [identity, address] : kept) Close(identity);
        window_.saved.front().kept = kept;
        window_.saved.front().local.reset();
        history_->GroupClosed(group);
        break;
      }
      case GroupEvent::kStaysFirst:
      case GroupEvent::kStaysLast: {
        // (An earlier build's records are not made this way.)
        if (!Local() || unnamed_) return false;
        const tab_groups::TabGroupId group = *Local();
        const std::vector<std::string> pages = InGroup();
        const std::string stays = event == GroupEvent::kStaysFirst ? pages.front() : pages.back();
        history_->CreateHistoricalGroup(&window_, group);
        for (const std::string& identity : pages)
          if (identity != stays) Close(identity);
        // UnloadController::BeforeUnloadFired(false), then
        // BrowserTabStripModelDelegate::GroupCloseStopped; the saved group is
        // taken up again with the tabs left (crescent::KeepStoppedGroup).
        history_->TabCloseStopped(window_.Find(stays)->live->GetSessionID());
        for (const std::string& identity : InGroup())
          history_->TabCloseStopped(window_.Find(identity)->live->GetSessionID());
        history_->GroupCloseStopped(group);
        break;
      }
      case GroupEvent::kOpen:
        if (window_.saved.empty() || window_.saved.front().local) return false;
        window_.Open(window_.saved.front());
        window_.added.clear();
        break;
      case GroupEvent::kCloseFirst:
      case GroupEvent::kCloseLast: {
        const std::vector<std::string> pages = InGroup();
        if (pages.empty()) return false;
        const tab_groups::TabGroupId group = *Local();
        const bool last = pages.size() == 1;
        Close(event == GroupEvent::kCloseFirst ? pages.front() : pages.back());
        if (last) {
          // The saved group goes with its last tab.
          window_.saved.clear();
          history_->GroupClosed(group);
        }
        break;
      }
      case GroupEvent::kFollow: {
        const std::vector<std::string> pages = InGroup();
        if (pages.empty()) return false;
        window_.Find(pages.front())->live->Go("https://followed.test/" + base::NumberToString(++visit_));
        break;
      }
      case GroupEvent::kRemovedElsewhere:
        if (unnamed_ || window_.saved.empty() || window_.saved.front().local || window_.saved.front().kept.size() < 2)
          return false;
        window_.saved.front().kept.pop_back();
        break;
      case GroupEvent::kPanelNewest:
      case GroupEvent::kPanelOldest: {
        const std::vector<Row> rows = Rows();
        if (rows.empty()) return false;
        Restore(event == GroupEvent::kPanelNewest ? rows.front() : rows.back());
        break;
      }
      case GroupEvent::kReopen:
        if (!Reopen()) return false;
        break;
      case GroupEvent::kSave:
        if (just_saved_) return false;
        tasks_->FastForwardBy(base::Seconds(30));
        just_saved_ = true;
        break;
      case GroupEvent::kRestart:
      case GroupEvent::kCrash:
        Restart(event == GroupEvent::kCrash);
        break;
    }
    Mark();
    return true;
  }

  // Each page not open is offered once, and no page that is.
  void Check(const std::string& when) {
    std::map<std::string, int> offered, open;
    for (const auto& tab : window_.tabs) ++open[names_[tab->identity]];
    for (const Row& row : Rows())
      for (const std::string& identity : row.pages) ++offered[names_[identity]];
    for (const char* name : {"x", "y", "s"}) {
      if (open[name] > 1) Fail("J1", when + ": " + name + " is open twice");
      const int wanted = open[name] ? 0 : 1;
      if (offered[name] != wanted) {
        Fail("J2", when + ": " + name + (open[name] ? ", open, is offered " : ", closed, is offered ") +
                       base::NumberToString(offered[name]) + " times");
      }
    }
  }

  // The case's end: a restart, then every row restored.
  void Finish() {
    Do(GroupEvent::kRestart);
    Check("after the last restart");
    for (int round = 0; round < 16 && failures_.empty(); ++round) {
      const std::vector<Row> rows = Rows();
      if (rows.empty()) break;
      Restore(rows.front());
      Mark();
      Check("restoring everything");
    }
  }

 private:
  // A row of the panel: a whole record, or one page of one.
  struct Row {
    SessionID entry = SessionID::InvalidValue();
    SessionID page = SessionID::InvalidValue();
    std::vector<std::string> pages;  // identities
  };

  void Start() {
    history_ = std::make_unique<sessions::TabRestoreServiceImpl>(
        std::make_unique<Client>(&window_, directory_.GetPath()), /*pref_service=*/nullptr,
        /*time_factory=*/nullptr, crypt_);
  }
  void Stop(bool crash) {
    if (crash) tasks_->FastForwardBy(base::Seconds(30));
    else history_->Shutdown();
    tasks_->RunUntilIdle();
    history_.reset();
    tasks_->RunUntilIdle();
  }
  void Restart(bool crash) {
    tasks_->FastForwardBy(base::Seconds(1));
    if (!crash) {
      history_->BrowserClosing(&window_);
      for (int i = 0; i < window_.GetTabCount(); ++i) history_->CreateHistoricalTab(window_.GetLiveTabAt(i), i);
      history_->BrowserClosed(&window_);
    }
    Stop(crash);
    for (auto& tab : window_.tabs) tab->live = std::make_unique<Page>(tab->live->url());
    Start();
    history_->LoadTabsFromLastSession();
    tasks_->RunUntilIdle();
    CHECK(history_->IsLoaded());
    tasks_->FastForwardBy(base::Seconds(1));
    // Session restore connects the saved group that was open.
    if (Local()) {
      GroupOpened(window_.saved.front().id, Backing().at(window_.saved.front().id));
    }
  }

  std::optional<tab_groups::TabGroupId> Local() const {
    if (window_.saved.empty()) return std::nullopt;
    const auto local = window_.saved.front().local;
    return local && window_.GroupSize(*local) ? local : std::nullopt;
  }
  std::vector<std::string> InGroup() const {
    std::vector<std::string> pages;
    for (const auto& tab : window_.tabs)
      if (Local() && tab->group == Local()) pages.push_back(tab->identity);
    return pages;
  }
  void Close(const std::string& identity) {
    const int at = window_.IndexOf(identity);
    tasks_->FastForwardBy(base::Seconds(1));
    history_->CreateHistoricalTab(window_.tabs[at]->live.get(), at);
    window_.tabs.erase(window_.tabs.begin() + at);
  }

  std::string ReopenedAs(const std::string& identity) {
    const std::string next = base::Uuid::GenerateRandomV4().AsLowercaseString();
    names_[next] = names_[identity];
    return next;
  }
  // crescent::NoteSavedGroupOpened: read now, written once the event is over.
  void GroupOpened(const base::Uuid& group, crescent::ArchiveSavedGroupState held) {
    tasks_->FastForwardBy(base::Seconds(1));
    const std::set<SessionID> back =
        crescent::PagesBackWithGroup(history_->entries(), group, held, base::Time::Now());
    back_.insert(back.begin(), back.end());
  }
  void Mark() {
    if (!back_.empty())
      history_->SetClosedTabData(std::exchange(back_, {}), crescent::kBackWithGroupKey, "1");
    tasks_->FastForwardBy(base::Seconds(1));
  }

  // ArchiveBackingGroups.
  crescent::ArchiveSavedGroups Backing() const {
    crescent::ArchiveSavedGroups backing;
    for (const SavedGroup& group : window_.saved) backing.emplace(group.id, window_.State(group));
    return backing;
  }
  std::set<std::string> OpenIdentities() const {
    std::set<std::string> open;
    for (const auto& tab : window_.tabs) open.insert(tab->identity);
    return open;
  }
  // The panel's rows, newest first.
  std::vector<Row> Rows() const {
    std::vector<Row> rows;
    const auto open = OpenIdentities();
    const auto groups = window_.OpenGroups();
    const auto backing = Backing();
    for (const auto& entry : history_->entries()) {
      const bool whole =
          crescent::IsRestorableArchiveEntry(*entry, kSpaceKey, kSpace, open, groups, backing);
      const auto pages = whole ? crescent::ArchiveEntryTabs(*entry)
                               : crescent::ListedArchivePages(*entry, kSpaceKey, kSpace, open, groups, backing);
      if (whole) rows.push_back({entry->id, SessionID::InvalidValue(), {}});
      for (const auto* tab : pages) {
        if (!whole) rows.push_back({entry->id, tab->id, {}});
        rows.back().pages.push_back(tab->extra_data.at(crescent::kArchiveTabIdentityKey));
      }
    }
    return rows;
  }
  // RestoreArchived and RestoreArchivedPage.
  void Restore(const Row& row) {
    tasks_->FastForwardBy(base::Seconds(1));
    const auto backing = Backing();
    if (row.page.is_valid()) {
      for (const auto& entry : history_->entries()) {
        if (entry->id != row.entry) continue;
        for (const auto* tab : crescent::ArchiveEntryTabs(*entry)) {
          if (tab->id != row.page || !tab->saved_group_id) continue;
          const auto group = backing.find(*tab->saved_group_id);
          if (group != backing.end() && !group->second.open &&
              crescent::PagesBackWithGroup(history_->entries(), group->first, group->second, base::Time::Now())
                  .contains(row.page)) {
            window_.Open(window_.saved.front());
            window_.added.clear();
            return;
          }
        }
        break;
      }
    }
    history_->RestoreEntryById(&window_, row.page.is_valid() ? row.page : row.entry,
                               ui::mojom::WindowOpenDisposition::kNewForegroundTab);
    window_.added.clear();
  }
  // ReopenClosedHere.
  bool Reopen() {
    tasks_->FastForwardBy(base::Seconds(1));
    const auto open = OpenIdentities();
    const auto groups = window_.OpenGroups();
    const auto backing = Backing();
    for (const auto& entry : history_->entries()) {
      if (entry->type == tab_restore::Type::WINDOW) continue;
      const std::string from = crescent::ArchiveSpaceOfEntry(
          *entry, kSpaceKey, [](const std::string& id) { return id == kSpace; });
      const auto tabs = crescent::ArchiveEntryTabs(*entry);
      const auto choice = crescent::ReopenChoiceFor(from, kSpace, tabs.size(),
                                                    crescent::OpenArchivePages(*entry, open, groups, backing));
      if (choice == crescent::ReopenChoice::kPass) continue;
      if (choice == crescent::ReopenChoice::kRestHere) {
        std::vector<SessionID> rest;
        for (const auto* tab : tabs)
          if (!crescent::ArchivePageIsOpen(*entry, *tab, open, groups, backing)) rest.push_back(tab->id);
        for (const SessionID id : rest) history_->RestoreEntryById(&window_, id, ui::mojom::WindowOpenDisposition::kNewForegroundTab);
      } else {
        history_->RestoreEntryById(&window_, entry->id, ui::mojom::WindowOpenDisposition::kUnknown);
      }
      window_.added.clear();
      return true;
    }
    return false;
  }

  void Fail(const std::string& rule, const std::string& what) { failures_.push_back(rule + " " + what); }

  const raw_ref<base::test::TaskEnvironment> tasks_;
  const raw_ptr<os_crypt_async::OSCryptAsync> crypt_;
  const bool unnamed_;
  base::ScopedTempDir directory_;
  Window window_;
  std::unique_ptr<sessions::TabRestoreServiceImpl> history_;
  std::map<std::string, std::string> names_;  // by identity
  std::set<SessionID> back_;                  // pages to mark
  bool just_saved_ = false;
  int visit_ = 1;
  std::vector<std::string> failures_;
};

struct GroupRunner {
  const raw_ref<base::test::TaskEnvironment> tasks;
  const raw_ptr<os_crypt_async::OSCryptAsync> crypt;
  int cases = 0;
  int failing_cases = 0;
  std::vector<std::string> first;

  // The group's two tabs at two addresses or one, and records that name no tab
  // of it (told apart by address only, so with two addresses).
  enum Kind { kTwo, kTwins, kUnnamed, kKinds };
  // False: one of the events cannot happen, and nothing is counted.
  bool Run(int kind, const std::vector<GroupEvent>& events, bool skip_impossible = false) {
    GroupBrowser browser(*tasks, crypt, kind == kTwins, kind == kUnnamed);
    std::string order;
    for (const GroupEvent event : events) {
      if (!browser.Do(event)) {
        if (skip_impossible) continue;
        return false;
      }
      order += (order.empty() ? "" : " ") + std::string(kGroupEventNames[static_cast<int>(event)]);
      browser.Check("after " + order);
      if (!browser.failures().empty()) break;
    }
    if (browser.failures().empty()) browser.Finish();
    ++cases;
    if (browser.failures().empty()) return true;
    ++failing_cases;
    if (first.size() < 8)
      first.push_back(std::string(kind == kTwins ? "twins" : kind == kUnnamed ? "unnamed" : "x y") + " [" + order +
                      "]: " + browser.failures().front());
    return true;
  }
  void EveryOrder(int kind, std::vector<GroupEvent>& events, int depth) {
    for (int next = 0; next < kGroupEvents; ++next) {
      events.push_back(static_cast<GroupEvent>(next));
      if (Run(kind, events) && static_cast<int>(events.size()) < depth) EveryOrder(kind, events, depth);
      events.pop_back();
    }
  }
};

struct Runner {
  const raw_ref<base::test::TaskEnvironment> tasks;
  const raw_ptr<os_crypt_async::OSCryptAsync> crypt;
  // Looks only while no question is open, and past a case's first failure: how
  // an earlier build's faults are shown (--at-rest).
  bool at_rest = false;
  Report report;

  // One case: the events in order, checked after each, then the end. False: one
  // of the events cannot happen, and nothing is counted.
  bool Run(const Variant& variant, Calls calls, const std::vector<Event>& events, bool skip_impossible = false,
           const char* strip = nullptr) {
    Browser browser(*tasks, crypt, variant, calls);
    std::string order;
    for (const Event event : events) {
      if (!browser.Do(event)) {
        if (skip_impossible) continue;
        return false;
      }
      order += (order.empty() ? "" : " ") + std::string(kEventNames[static_cast<int>(event)]);
      if (!at_rest || !browser.Waiting()) browser.Check("after " + order);
      if (!at_rest && !browser.failures().empty()) break;
    }
    if (strip && (at_rest || browser.failures().empty())) browser.CheckStrip(strip);
    if (at_rest || browser.failures().empty()) browser.Finish();
    ++report.cases;
    if (browser.failures().empty()) return true;
    ++report.failing_cases;
    const std::string& failure = browser.failures().front();
    const std::string rule = failure.substr(0, failure.find(' '));
    if (++report.rules[rule] <= 4) {
      report.first.push_back(std::string(variant.name) + ", prompts " + base::NumberToString(variant.prompts) +
                             (variant.other_asks ? ", x asks" : "") +
                             (calls == Calls::kAll ? ", all calls" : calls == Calls::kStay ? ", stay only" : ", no calls") +
                             " [" + order + "]: " +
                             (at_rest ? base::JoinString(browser.failures(), "\n      ") : failure));
    }
    return true;
  }
  // Every order of `depth` events that can happen, and every shorter one.
  void EveryOrder(const Variant& variant, Calls calls, std::vector<Event>& events, int depth) {
    for (int next = 0; next < kEvents; ++next) {
      events.push_back(static_cast<Event>(next));
      if (Run(variant, calls, events) && static_cast<int>(events.size()) < depth)
        EveryOrder(variant, calls, events, depth);
      events.pop_back();
    }
  }
};

}  // namespace

// A pin of an internal page given to the Archive (Delete Space and Delete Folder do it): the Archive lists it at its
// saved address (crescent/archive_policy.h ArchivableAddress), and lists no other internal page.
// A Space exported into a folder of another, or deleted: the imported Archive's records of it go to the destination (crescent/archive_export.h RepointArchiveRecords),
// or they are listed by no Space (their Space is gone) and a later Crescent export leaves them out.
void CheckArchiveRecordsOfAGoneSpace() {
  const auto record = [](const char* id, const char* space) {
    crescent::ArchiveRecord r;
    r.id = id;
    r.url = "https://a.test/";
    r.space = space;
    return r;
  };
  std::vector<crescent::ArchiveRecord> records = {record("00000000-0000-4000-8000-000000000001", "work"), record("00000000-0000-4000-8000-000000000002", "home"),
                                                  record("00000000-0000-4000-8000-000000000003", "work")};
  CHECK(crescent::RepointArchiveRecords(records, "work", "home"));
  for (const auto& r : records) CHECK_EQ(r.space, "home");
  CHECK(!crescent::RepointArchiveRecords(records, "work", "home"));  // nothing of it left: nothing changes
  std::vector<crescent::ArchiveRecord> other = {record("00000000-0000-4000-8000-000000000004", "other")};
  CHECK(!crescent::RepointArchiveRecords(other, "work", "home") && other[0].space == "other");
  std::cout << "ARCHIVE_RECORDS_REPOINTED_PASS\n";
}

// The Archived Tabs filter panel (crescent/archive_policy.h ArchiveFilter): chips of one section are alternatives, the two
// sections both have to match, and a section with nothing on filters nothing. A page a Quick Window closed is recorded as
// one (crescent/archive_export.h) and still belongs to the Space it was filed under.
void CheckArchiveFilter() {
  using crescent::ArchiveFilter;
  using crescent::ArchiveReason;
  const auto keeps = [](const ArchiveFilter& f, ArchiveReason r, const char* space, bool quick = false) {
    return crescent::ArchiveFilterKeeps(f, r, space, quick);
  };
  const ArchiveReason kAuto = ArchiveReason::kAutomatic, kManual = ArchiveReason::kManual, kNone = ArchiveReason::kUnknown;
  // Nothing on: every page, a record with no reason too.
  ArchiveFilter none;
  CHECK(!none.reason_on() && !none.place_on() && none.count() == 0);
  for (ArchiveReason r : {kAuto, kManual, kNone})
    for (const char* space : {"work", "home", ""})
      CHECK(keeps(none, r, space) && keeps(none, r, space, true));
  // One reason chip: that reason only; both chips: either, but still not a record with no reason.
  ArchiveFilter auto_only;
  auto_only.auto_closed = true;
  CHECK(keeps(auto_only, kAuto, "work") && !keeps(auto_only, kManual, "work") && !keeps(auto_only, kNone, "work"));
  ArchiveFilter manual_only;
  manual_only.manually_closed = true;
  CHECK(!keeps(manual_only, kAuto, "work") && keeps(manual_only, kManual, "work") && !keeps(manual_only, kNone, "work"));
  ArchiveFilter both_reasons;
  both_reasons.auto_closed = both_reasons.manually_closed = true;
  CHECK(keeps(both_reasons, kAuto, "x") && keeps(both_reasons, kManual, "x") && !keeps(both_reasons, kNone, "x"));
  CHECK(both_reasons.count() == 2);
  // Space chips: any of them; the reasons do not matter.
  ArchiveFilter spaces;
  spaces.spaces = {"work", "home"};
  CHECK(keeps(spaces, kAuto, "work") && keeps(spaces, kNone, "home") && !keeps(spaces, kAuto, "school") && !keeps(spaces, kManual, ""));
  // The Quick Window chip alone: only those pages; with a Space chip: those or that Space's.
  ArchiveFilter quick;
  quick.quick_window = true;
  CHECK(keeps(quick, kAuto, "work", true) && !keeps(quick, kAuto, "work", false) && !keeps(quick, kAuto, "work"));
  ArchiveFilter quick_or_home = quick;
  quick_or_home.spaces = {"home"};
  CHECK(keeps(quick_or_home, kAuto, "work", true) && keeps(quick_or_home, kManual, "home", false) && keeps(quick_or_home, kAuto, "home", true));
  CHECK(!keeps(quick_or_home, kAuto, "work", false));
  // A page a Quick Window closed matches its Space's chip too.
  ArchiveFilter work;
  work.spaces = {"work"};
  CHECK(keeps(work, kAuto, "work", true) && !keeps(work, kAuto, "home", true));
  // Across sections: both must match.
  ArchiveFilter manual_in_home = manual_only;
  manual_in_home.spaces = {"home"};
  CHECK(keeps(manual_in_home, kManual, "home") && !keeps(manual_in_home, kAuto, "home") && !keeps(manual_in_home, kManual, "work"));
  ArchiveFilter auto_quick = auto_only;
  auto_quick.quick_window = true;
  CHECK(keeps(auto_quick, kAuto, "work", true) && !keeps(auto_quick, kManual, "work", true) && !keeps(auto_quick, kAuto, "work", false));
  CHECK(auto_quick.count() == 2 && manual_in_home.count() == 2 && spaces.count() == 2 && quick_or_home.count() == 2);
  // A Space that is gone leaves the filter (no chip would show it).
  ArchiveFilter stale;
  stale.spaces = {"work", "gone"};
  crescent::PruneArchiveFilterSpaces(stale, [](const std::string& id) { return id == "work"; });
  CHECK(stale.spaces == std::set<std::string>{"work"});
  // The Filter button says how many chips are on.
  CHECK(crescent::ArchiveFilterButtonText(0) == u"Filter" && crescent::ArchiveFilterButtonText(3) == u"Filter · 3");
  // A record of a page a Quick Window closed keeps that through its dictionary; one that was not says nothing.
  crescent::ArchiveRecord record;
  record.id = "00000000-0000-4000-8000-000000000009";
  record.url = "https://a.test/";
  record.space = "work";
  record.reason = "auto";
  CHECK(!record.quick_window && !crescent::ArchiveRecordToDict(record).Find("quickWindow"));
  CHECK(!crescent::ArchiveRecordFromDict(crescent::ArchiveRecordToDict(record))->quick_window);
  record.quick_window = true;
  const auto kept = crescent::ArchiveRecordFromDict(crescent::ArchiveRecordToDict(record));
  CHECK(kept && kept->quick_window && *kept == record);
  base::DictValue odd = crescent::ArchiveRecordToDict(record);
  odd.Set("quickWindow", "yes");  // not a boolean: not a Quick Window page
  CHECK(!crescent::ArchiveRecordFromDict(odd)->quick_window);
  std::cout << "ARCHIVE_FILTER_PASS\n";
}

void CheckInternalPinsInTheArchive() {
  using sessions::tab_restore::Tab;
  const std::string identity = "11111111-1111-4111-8111-111111111111";
  const auto closed = [&](const std::string& url, bool archived_as_pin, const std::string& at) {
    auto tab = std::make_unique<Tab>();
    sessions::SerializedNavigationEntry entry;
    entry.set_virtual_url(GURL(url));
    entry.set_original_request_url(GURL(url));
    entry.set_title(u"Downloads");
    tab->navigations.push_back(entry);
    tab->current_navigation_index = 0;
    tab->extra_data = {{kSpaceKey, kSpace}, {crescent::kArchiveTabIdentityKey, identity},
                       {crescent::kPinNameKey, "Downloads folder"}};
    if (archived_as_pin) tab->extra_data[crescent::kArchiveAtKey] = at;
    return tab;
  };
  const auto offered = [&](const Tab& tab) {
    return !crescent::ListedArchivePages(tab, kSpaceKey, kSpace, {}).empty() &&
           crescent::IsRestorableArchiveEntry(tab, kSpaceKey, kSpace, {});
  };
  // The named pin of an internal page, recorded at its saved address: listed, and brought back whole.
  const std::string downloads = GURL("chrome://settings/downloads").spec();
  CHECK(offered(*closed("chrome://settings/downloads", true, downloads)));
  CHECK(offered(*closed("chrome-extension://aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/page.html", true,
                        GURL("chrome-extension://aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/page.html").spec())));
  // The same page closed any other way (no saved address recorded, or another one) is still no Archive page.
  CHECK(!offered(*closed("chrome://settings/downloads", false, "")));
  CHECK(!offered(*closed("chrome://settings/downloads", true, GURL("chrome://settings/privacy").spec())));
  // A page with nothing behind it, and a sign-in, are never kept.
  CHECK(!offered(*closed("chrome://newtab/", true, GURL("chrome://newtab/").spec())));
  CHECK(!offered(*closed("chrome://crescent-start/", true, GURL("chrome://crescent-start/").spec())));
  CHECK(!offered(*closed("chrome://user:pw@settings/", true, GURL("chrome://user:pw@settings/").spec())));
  // Web pages and files are listed as ever; scripts and data never.
  CHECK(offered(*closed("https://a.example/", false, "")));
  CHECK(offered(*closed("file:///tmp/a.html", false, "")));
  CHECK(!offered(*closed("javascript:alert(1)", true, GURL("javascript:alert(1)").spec())));
  CHECK(!offered(*closed("data:text/html,x", true, GURL("data:text/html,x").spec())));
  CHECK(crescent::IsInternalPinAddress(GURL("chrome://settings")) && !crescent::IsInternalPinAddress(GURL("https://a.example")));
  // The Archive's search reads the address as its row shows it (crescent/url_display.h): the secret of a page's user:password@ is not
  // found, the page is, by what the row shows.
  {
    const auto signed_in = closed("https://user:secret@a.example/page", false, "");
    const auto never = [](const std::string&, const std::string&) { return false; };
    CHECK(!crescent::ArchiveMatchesSearch(*signed_in, u"secret", never));
    CHECK(!crescent::ArchiveMatchesSearch(*signed_in, u"user:", never));
    CHECK(!crescent::ArchiveMatchesSearch(*signed_in, u"secret@a.example", never));
    CHECK(crescent::ArchiveMatchesSearch(*signed_in, u"a.example/page", never));
    CHECK(crescent::ArchiveMatchesSearch(*signed_in, u"https://a.example", never));
  }
  std::cout << "ARCHIVE_INTERNAL_PIN_PASS\n";

  // The pages the panel lists beside a row that comes back whole: all of a split view's; of a closed tab group, those
  // that were in a split view (a split view that filled a saved group closes as that group); no page of a lone tab.
  using sessions::tab_restore::Group;
  using sessions::tab_restore::Split;
  const split_tabs::SplitTabId split = split_tabs::SplitTabId::GenerateNew();
  const auto page = [&](bool in_split) {
    auto tab = std::make_unique<Tab>();
    if (in_split) tab->split_id = split;
    return tab;
  };
  Group group;
  group.tabs.push_back(page(true));
  group.tabs.push_back(page(true));
  group.tabs.push_back(page(false));
  CHECK(crescent::ArchiveListsPageOf(group, *group.tabs[0]) && crescent::ArchiveListsPageOf(group, *group.tabs[1]));
  CHECK(!crescent::ArchiveListsPageOf(group, *group.tabs[2]));
  Split closed_split;
  closed_split.tabs.push_back(page(false));
  CHECK(crescent::ArchiveListsPageOf(closed_split, *closed_split.tabs[0]));
  const auto alone = page(true);
  CHECK(!crescent::ArchiveListsPageOf(*alone, *alone));
  std::cout << "ARCHIVE_SPLIT_IN_GROUP_PAGES_PASS\n";
}

int main(int argc, char** argv) {
  const base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  CHECK(base::debug::EnableInProcessStackDumping());
  TestTimeouts::Initialize();
  // A tab group read back from the file names its colour.
  base::FilePath generated;
  CHECK(base::PathService::Get(base::DIR_GEN_TEST_DATA_ROOT, &generated));
  ui::ResourceBundle::InitSharedInstanceWithPakPath(
      generated.AppendASCII("components/strings/components_strings_en-US.pak"));
  CheckInternalPinsInTheArchive();
  CheckArchiveRecordsOfAGoneSpace();
  CheckArchiveFilter();
  base::test::TaskEnvironment tasks(base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  const std::unique_ptr<os_crypt_async::OSCryptAsync> crypt =
      os_crypt_async::GetTestOSCryptAsyncForTesting(/*is_sync_for_unittests=*/true);
  const auto* command = base::CommandLine::ForCurrentProcess();
  Runner runner{raw_ref(tasks), crypt.get(), command->HasSwitch("at-rest")};
  const std::vector<Variant> variants = Variants();
  // Only the browser's own "stay": what a build before these rules made.
  const std::vector<Calls> modes = command->HasSwitch("stay-only")
                                       ? std::vector<Calls>{Calls::kStay}
                                       : std::vector<Calls>{Calls::kAll, Calls::kNone};

  // Orders that failed before, each named.
  struct Named {
    const char* line;
    const char* variant;
    unsigned prompts;
    std::vector<Event> events;
    // Where a record that was wrong to make is not there to be reopened.
    bool may_skip = false;
    bool other_asks = false;
    // The window's tabs after the events, in order.
    const char* strip = nullptr;
  };
  using enum Event;
  const Named named[] = {
      {"PINNED_TAB_SEARCH_THEN_ARCHIVE", "pinned pair not loaded", 3, {kTabSearch, kRowArchive}},
      {"PINNED_TAB_SEARCH_REOPEN_ARCHIVE", "pinned pair not loaded", 3, {kTabSearch, kReopen, kRowArchive}, true},
      {"CANCELLED_QUIT_THEN_ARCHIVE", "Today pair", 3,
       {kClearToday, kCancelQuit, kBrowse, kRowArchive, kLeave, kLeave}},
      {"CLEAR_TODAY_WHILE_ASKING", "Today pair", 2, {kRowArchive, kClearToday, kStay, kBrowse, kCloseFirst}},
      {"GROUP_PROMPT_CANCELLED", "pair that is a tab group", 0, {kTabSearch, kCancel, kBrowse, kCloseFirst}},
      {"STAY_THEN_CLOSED_ALONE", "Today three", 2, {kClearToday, kStay, kBrowse, kClearToday, kLeave}},
      {"RESTORED_WHILE_ASKED", "Today pair", 2, {kClearToday, kReopen, kReopen, kLeave}},
      {"CRASH_WHILE_ASKED", "Today three", 2, {kClearToday, kCrash, kBrowse, kClearToday, kLeave}},
      {"SAVED_BETWEEN_TWO_PAGES", "Today pair", 2, {kClearToday, kSave, kLeave}},
      // A page that stayed, moved to another Space, then closed: not with the
      // page that closed before it.
      {"STAYED_THEN_MOVED", "pair that is a tab group", 0, {kTabSearch, kMove, kCloseFirst}},
      {"STAYED_THEN_MOVED_IN_TODAY", "Today pair", 2, {kClearToday, kStay, kMove, kScriptClose}},
      // Split view pages closed out of a tab group that stays, then brought back.
      {.line = "GROUP_STAYS_CLEAR_TODAY", .variant = "pair in a tab group", .prompts = 0,
       .events = {kClearToday, kStay, kReopen, kReopen, kReopen}, .other_asks = true, .strip = "x a b y s"},
      {.line = "GROUP_STAYS_CLOSE_BELOW", .variant = "pair in a tab group", .prompts = 0,
       .events = {kCloseBelow, kReopen, kReopen, kReopen}, .strip = "x a b y s"},
      {.line = "GROUP_STAYS_TAB_SEARCH_ONE_WAITS", .variant = "pair in a tab group", .prompts = 2,
       .events = {kTabSearch, kLeave, kReopen}, .strip = "x a b y s"},
      {.line = "GROUP_STAYS_THREE_PAGES", .variant = "three in a tab group", .prompts = 0,
       .events = {kCloseBelow, kReopen, kReopen, kReopen}, .strip = "x a b c y s"},
      {.line = "GROUP_STAYS_RESTORED_FROM_FIRST", .variant = "three in a tab group", .prompts = 0,
       .events = {kCloseBelow, kReopen, kReopen, kRestoreFirst, kRestoreFirst, kReopen}, .strip = "x a b c y s"},
      {.line = "GROUP_STAYS_RESTORED_FROM_LAST", .variant = "three in a tab group", .prompts = 0,
       .events = {kCloseBelow, kReopen, kReopen, kRestorePage, kRestorePage, kReopen}, .strip = "x a b c y s"},
  };
  const std::string only = command->GetSwitchValueASCII("only");
  for (const Named& one : named) {
    if (!only.empty() && only != "named") break;
    const auto variant = std::ranges::find_if(variants, [&](const Variant& each) {
      return std::string_view(each.name) == one.variant && each.prompts == one.prompts &&
             each.other_asks == one.other_asks;
    });
    CHECK(variant != variants.end()) << one.line;
    const int before = runner.report.failing_cases;
    for (const Calls calls : modes)
      CHECK(runner.Run(*variant, calls, one.events, one.may_skip, one.strip)) << one.line << " cannot happen";
    std::cout << "ARCHIVE_SEQUENCE_" << one.line << (runner.report.failing_cases == before ? "_PASS" : "_FAIL") << "\n";
  }
  const auto summary = [&](const char* line, int cases, int failing) {
    std::cout << line << (runner.report.failing_cases == failing ? "_PASS " : "_FAIL ")
              << runner.report.cases - cases << " cases, " << runner.report.failing_cases - failing << " failing\n";
  };
  if (only.empty() || only == "orders") {
    const int cases = runner.report.cases, failing = runner.report.failing_cases;
    for (const Variant& variant : variants) {
      for (const Calls calls : modes) {
        std::vector<Event> events;
        runner.EveryOrder(variant, calls, events, 3);
      }
    }
    summary("ARCHIVE_SEQUENCE_EVERY_ORDER_OF_THREE", cases, failing);
  }
  if (only.empty() || only == "walks") {
    const int cases = runner.report.cases, failing = runner.report.failing_cases;
    std::mt19937 random(20261130);  // the same walks every run
    for (const Variant& variant : variants) {
      for (const Calls calls : modes) {
        for (int walk = 0; walk < 150; ++walk) {
          std::vector<Event> events;
          for (int step = 0; step < 14; ++step) events.push_back(static_cast<Event>(random() % kEvents));
          runner.Run(variant, calls, events, /*skip_impossible=*/true);
        }
      }
    }
    summary("ARCHIVE_SEQUENCE_RANDOM_ORDERS", cases, failing);
  }
  // Several records of one saved tab group.
  GroupRunner groups{raw_ref(tasks), crypt.get()};
  if (only.empty() || only == "groups") {
    using enum GroupEvent;
    const std::pair<const char*, std::vector<GroupEvent>> named_groups[] = {
        {"REOPENED_ITS_OWN_WAY", {kCloseGroup, kOpen, kCloseFirst, kCloseGroup}},
        {"LINK_FOLLOWED", {kCloseGroup, kOpen, kFollow, kRestart, kCloseGroup}},
        {"ONE_RESTORED_FROM_THE_ARCHIVE", {kCloseGroup, kPanelOldest, kRestart, kCloseGroup}},
        {"ONE_CLOSED_THEN_THE_REST", {kCloseFirst, kCloseGroup, kPanelOldest, kCloseGroup}},
        {"REOPEN_AFTER_OPENING", {kCloseGroup, kOpen, kCloseFirst, kReopen, kCloseGroup, kReopen}},
        {"OPENED_AFTER_A_CRASH", {kCloseGroup, kCrash, kOpen, kCrash, kCloseLast, kCloseGroup}},
        {"REMOVED_ELSEWHERE", {kCloseGroup, kRemovedElsewhere, kOpen, kRestart}},
        {"REMOVED_ELSEWHERE_THEN_CLOSED", {kCloseGroup, kRemovedElsewhere, kOpen, kCloseGroup}},
        {"REMOVED_ELSEWHERE_THEN_REOPEN", {kCloseGroup, kRemovedElsewhere, kReopen}},
        {"CLOSE_STOPPED_THEN_REOPEN", {kStaysFirst, kReopen, kCloseGroup}},
        {"CLOSE_STOPPED_THEN_RESTART", {kStaysLast, kRestart, kPanelOldest, kCloseGroup}},
        {"CLOSE_STOPPED_THEN_CLOSED", {kStaysFirst, kCloseGroup, kReopen, kReopen}},
    };
    for (const auto& [line, events] : named_groups) {
      const int before = groups.failing_cases;
      for (int kind = 0; kind < GroupRunner::kKinds; ++kind) {
        const bool needs_names = std::ranges::any_of(events, [](GroupEvent event) {
          return event == kStaysFirst || event == kStaysLast || event == kRemovedElsewhere;
        });
        if (needs_names && kind == GroupRunner::kUnnamed) continue;
        CHECK(groups.Run(kind, events)) << line << " cannot happen";
      }
      std::cout << "ARCHIVE_GROUP_SEQUENCE_" << line << (groups.failing_cases == before ? "_PASS" : "_FAIL") << "\n";
    }
    const int cases = groups.cases, failing = groups.failing_cases;
    for (int kind = 0; kind < GroupRunner::kKinds; ++kind) {
      std::vector<GroupEvent> events;
      groups.EveryOrder(kind, events, kind == GroupRunner::kUnnamed ? 3 : 4);
    }
    std::mt19937 random(20261201);
    for (int kind = 0; kind < GroupRunner::kKinds; ++kind) {
      for (int walk = 0; walk < 600; ++walk) {
        std::vector<GroupEvent> events;
        for (int step = 0; step < 12; ++step) events.push_back(static_cast<GroupEvent>(random() % kGroupEvents));
        groups.Run(kind, events, /*skip_impossible=*/true);
      }
    }
    std::cout << "ARCHIVE_GROUP_SEQUENCE_ORDERS" << (groups.failing_cases == failing ? "_PASS " : "_FAIL ")
              << groups.cases - cases << " cases, " << groups.failing_cases - failing << " failing\n";
    for (const std::string& line : groups.first) std::cout << "  " << line << "\n";
  }
  for (const std::string& line : runner.report.first) std::cout << "  " << line << "\n";
  for (const auto& [rule, count] : runner.report.rules) std::cout << "  " << rule << ": " << count << " cases\n";
  std::cout << runner.report.cases + groups.cases << " cases, "
            << runner.report.failing_cases + groups.failing_cases << " failing\n";
  return runner.report.failing_cases || groups.failing_cases ? 1 : 0;
}
