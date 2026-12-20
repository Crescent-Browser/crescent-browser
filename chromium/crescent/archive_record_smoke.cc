// Copyright 2026 Crescent Authors. MIT License.
// The Archive's record of a split view of two to four pages, through
// Chromium's closed-tab history (components/sessions, patched): what is
// written as its pages close, what is read back, records written before there
// were larger split views, restoring one page or the whole split view from it,
// where its pages go back, a page that stayed without the history being told,
// and the mark on a closed window that is back. Runs without a browser: a fake
// window gives the pages. Synthetic addresses only. Many orders of closing,
// keeping and bringing back are in archive_sequence_smoke.
#include <algorithm>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/at_exit.h"
#include "base/check_op.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/debug/stack_trace.h"
#include "base/files/scoped_temp_dir.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/path_service.h"
#include "base/pickle.h"
#include "base/strings/utf_string_conversions.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "base/token.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/browser/test_utils.h"
#include "components/sessions/core/command_storage_manager.h"
#include "components/sessions/core/command_storage_manager_delegate.h"
#include "components/sessions/core/live_tab.h"
#include "components/sessions/core/live_tab_context.h"
#include "components/sessions/core/serialized_navigation_entry.h"
#include "components/sessions/core/serialized_user_agent_override.h"
#include "components/sessions/core/session_command.h"
#include "components/sessions/core/session_types.h"
#include "components/sessions/core/tab_restore_service_client.h"
#include "components/sessions/core/tab_restore_service_impl.h"
#include "components/sessions/core/tab_restore_types.h"
#include "components/split_tabs/split_tab_id.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tab_groups/tab_group_visual_data.h"
#include "crescent/archive_expiry_history.h"
#include "crescent/archive_keys.h"
#include "crescent/archive_policy.h"
#include "crescent/split_rejoin.h"
#include "crescent/start_page_urls.h"
#include "ui/base/mojom/window_show_state.mojom.h"
#include "ui/base/mojom/window_open_disposition.mojom.h"
#include "ui/base/resource/resource_bundle.h"
#include "ui/gfx/geometry/rect.h"
#include "url/gurl.h"

namespace {

using sessions::LiveTab;
using sessions::LiveTabContext;
using sessions::SerializedNavigationEntry;
namespace tab_restore = sessions::tab_restore;

SerializedNavigationEntry Visit(const GURL& url, int index) {
  SerializedNavigationEntry entry;
  entry.set_virtual_url(url);
  entry.set_original_request_url(url);
  entry.set_title(base::UTF8ToUTF16("Title of " + url.spec()));
  entry.set_index(index);
  entry.set_timestamp(base::Time::Now());
  return entry;
}

// A page of the fake window, with a selected visit in its history.
class Page : public LiveTab {
 public:
  explicit Page(GURL url) : visits_{std::move(url)} {}
  const GURL& url() const { return visits_.at(selected_); }
  void Go(const char* url) { visits_.at(selected_) = GURL(url); }
  void AddVisit(const char* url, int selected) {
    visits_.emplace_back(url);
    selected_ = selected;
  }
  SessionID GetSessionID() const override { return id_; }
  bool IsInitialBlankNavigation() override { return false; }
  int GetCurrentEntryIndex() override { return selected_; }
  int GetPendingEntryIndex() override { return -1; }
  SerializedNavigationEntry GetEntryAtIndex(int index) override { return Visit(visits_.at(index), index); }
  SerializedNavigationEntry GetPendingEntry() override { return SerializedNavigationEntry(); }
  int GetEntryCount() override { return static_cast<int>(visits_.size()); }
  sessions::SerializedUserAgentOverride GetUserAgentOverride() override { return {}; }
  base::WeakPtr<LiveTab> GetWeakPtr() override { return weak_.GetWeakPtr(); }

 private:
  const SessionID id_ = SessionID::NewUnique();
  std::vector<GURL> visits_;
  int selected_ = 0;
  base::WeakPtrFactory<Page> weak_{this};
};

// The fake window: its pages, which split view each is in, and what a restore
// asked of it.
class Window : public LiveTabContext {
 public:
  struct Slot {
    std::unique_ptr<Page> page;
    std::optional<split_tabs::SplitTabId> split;
    std::map<std::string, std::string> extra;
    bool pinned = false;
    std::optional<tab_groups::TabGroupId> group;
  };

  Page* Add(const char* url, std::optional<split_tabs::SplitTabId> split = std::nullopt,
            std::map<std::string, std::string> extra = {}) {
    slots_.push_back({std::make_unique<Page>(GURL(url)), split, std::move(extra)});
    return slots_.back().page.get();
  }
  void Clear() { slots_.clear(); }
  void Remove(size_t at) { slots_.erase(slots_.begin() + at); }
  void Pin(size_t at, bool pinned = true) { slots_.at(at).pinned = pinned; }
  void Group(size_t at, std::optional<tab_groups::TabGroupId> group) { slots_.at(at).group = group; }
  // The pin address of a page given to the Archive: set, or cleared again.
  void SetExtra(size_t at, std::map<std::string, std::string> extra) { slots_.at(at).extra = std::move(extra); }
  int IndexOf(const Page* page) const {
    for (size_t i = 0; i < slots_.size(); ++i)
      if (slots_[i].page.get() == page) return static_cast<int>(i);
    return -1;
  }
  std::unique_ptr<Page> Take(size_t at) {
    std::unique_ptr<Page> page = std::move(slots_.at(at).page);
    slots_.erase(slots_.begin() + at);
    return page;
  }
  std::vector<Page*> PagesOf(split_tabs::SplitTabId split) const {
    std::vector<Page*> pages;
    for (const Slot& slot : slots_)
      if (slot.split == split) pages.push_back(slot.page.get());
    return pages;
  }
  // The split view is gone, as when its other pages have closed.
  void Unsplit() {
    for (Slot& slot : slots_) slot.split.reset();
  }

  std::vector<std::string> restored;  // the addresses a restore added
  std::vector<size_t> splits_made;    // the pages of each split view it rebuilt
  std::vector<std::pair<int, int>> places;  // each restored page's place, in the window and in its group

  void ShowBrowserWindow() override {}
  SessionID GetSessionID() const override { return id_; }
  sessions::SessionWindow::WindowType GetWindowType() const override {
    return sessions::SessionWindow::TYPE_NORMAL;
  }
  int GetTabCount() const override { return static_cast<int>(slots_.size()); }
  int selected = 0;
  int GetSelectedIndex() const override { return selected; }
  std::string GetAppName() const override { return {}; }
  std::string GetUserTitle() const override { return {}; }
  LiveTab* GetLiveTabAt(int index) const override { return slots_.at(index).page.get(); }
  LiveTab* GetActiveLiveTab() const override { return slots_.empty() ? nullptr : slots_.front().page.get(); }
  std::map<std::string, std::string> GetExtraDataForTab(int index) const override { return slots_.at(index).extra; }
  std::map<std::string, std::string> GetExtraDataForWindow() const override { return {}; }
  std::optional<tab_groups::TabGroupId> GetTabGroupForTab(int index) const override {
    return slots_.at(index).group;
  }
  std::optional<split_tabs::SplitTabId> GetSplitForTab(int index) const override { return slots_.at(index).split; }
  const tab_groups::TabGroupVisualData* GetVisualDataForGroup(const tab_groups::TabGroupId&) const override {
    return &group_visual_;
  }
  const split_tabs::SplitTabVisualData* GetVisualDataForSplit(const split_tabs::SplitTabId&) const override {
    return &visual_;
  }
  const std::optional<base::Uuid> GetSavedTabGroupIdForGroup(const tab_groups::TabGroupId&) const override {
    return std::nullopt;
  }
  const std::optional<tab_groups::TabGroupId> GetGroupIdForSavedGroup(const base::Uuid&) const override {
    return std::nullopt;
  }
  std::optional<tab_groups::TabGroupId> ephemeral_group;
  bool IsEphemeralTabGroup(const tab_groups::TabGroupId& id) const override { return ephemeral_group == id; }
  bool IsTabPinned(int index) const override { return slots_.at(index).pinned; }
  void SetVisualDataForGroup(const tab_groups::TabGroupId&, const tab_groups::TabGroupVisualData&) override {}
  const std::optional<tab_groups::TabGroupId> GetInitialFocusedTabGroup() const override { return std::nullopt; }
  void SetFocusedTabGroup(const tab_groups::TabGroupId&) override {}
  const gfx::Rect GetRestoredBounds() const override { return gfx::Rect(); }
  ui::mojom::WindowShowState GetRestoredState() const override { return ui::mojom::WindowShowState::kNormal; }
  std::string GetWorkspace() const override { return {}; }
  LiveTab* AddRestoredTab(const tab_restore::Tab& tab, int, bool, bool, tab_restore::Type) override {
    return Restored(tab);
  }
  LiveTab* ReplaceRestoredTab(const tab_restore::Tab& tab) override { return Restored(tab); }
  void ReconstructSplit(LiveTab*, LiveTab*, split_tabs::SplitTabId,
                        const split_tabs::SplitTabVisualData&) override {
    splits_made.push_back(2);
  }
  void ReconstructLargerSplit(const std::vector<LiveTab*>& tabs, split_tabs::SplitTabId,
                              const split_tabs::SplitTabVisualData&) override {
    splits_made.push_back(tabs.size());
  }
  void CloseTab() override {}

 private:
  LiveTab* Restored(const tab_restore::Tab& tab) {
    places.emplace_back(tab.tabstrip_index, tab.index_in_group);
    const GURL url = tab.navigations.at(tab.normalized_navigation_index()).virtual_url();
    restored.push_back(url.spec());
    restored_pages_.push_back(std::make_unique<Page>(url));
    return restored_pages_.back().get();
  }

  const SessionID id_ = SessionID::NewUnique();
  const split_tabs::SplitTabVisualData visual_{split_tabs::SplitTabLayout::kStacked, 0.25};
  const tab_groups::TabGroupVisualData group_visual_;
  std::vector<Slot> slots_;
  std::vector<std::unique_ptr<Page>> restored_pages_;
};

using SavedWindows = std::vector<std::unique_ptr<sessions::SessionWindow>>;

class Client : public sessions::TabRestoreServiceClient {
 public:
  Client(Window* window, base::FilePath path, SavedWindows saved)
      : window_(window), path_(std::move(path)), saved_(std::move(saved)) {}
  LiveTabContext* CreateLiveTabContext(LiveTabContext*, sessions::SessionWindow::WindowType, const std::string&,
                                       const gfx::Rect&, ui::mojom::WindowShowState, const std::string&,
                                       const std::string&, const std::map<std::string, std::string>&) override {
    return window_;
  }
  LiveTabContext* FindLiveTabContextForTab(const LiveTab*) override { return window_; }
  LiveTabContext* FindLiveTabContextWithID(SessionID) override { return window_; }
  LiveTabContext* FindLiveTabContextWithGroup(tab_groups::TabGroupId) override { return nullptr; }
  bool ShouldTrackURLForRestore(const GURL& url) override { return url.is_valid(); }
  std::string GetExtensionAppIDForTab(LiveTab*) override { return {}; }
  base::FilePath GetPathToSaveTo() override { return path_; }
  GURL GetNewTabURL() override { return GURL("chrome://newtab/"); }
  bool HasLastSession() override { return !saved_.empty(); }
  void GetLastSession(sessions::GetLastSessionCallback callback) override {
    std::move(callback).Run(std::move(saved_), SessionID::InvalidValue(), false);
  }

 private:
  const raw_ptr<Window> window_;
  const base::FilePath path_;
  SavedWindows saved_;
};

// One run of the closed-tab history over a directory, as one browser session.
class History {
 public:
  History(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt, Window* window,
          const base::FilePath& path, SavedWindows saved = {})
      : tasks_(tasks),
        service_(std::make_unique<sessions::TabRestoreServiceImpl>(std::make_unique<Client>(window, path, std::move(saved)),
                                                                   /*pref_service=*/nullptr,
                                                                   /*time_factory=*/nullptr, crypt)) {}
  ~History() {
    // What a closing Profile does: the pending records are written.
    service_->Shutdown();
    tasks_->RunUntilIdle();
    service_.reset();
    tasks_->RunUntilIdle();
  }
  // Reads what the session before this one left.
  void Load() {
    service_->LoadTabsFromLastSession();
    tasks_->RunUntilIdle();
    CHECK(service_->IsLoaded());
  }
  sessions::TabRestoreServiceImpl* operator->() { return service_.get(); }
  // The page closes, as the tab strip closes it: recorded, then gone. What the
  // history returns: the new record's id, none for a page of a split view.
  std::optional<SessionID> Close(Window& window, Page* page) {
    const int at = window.IndexOf(page);
    CHECK_GE(at, 0);
    const auto id = service_->CreateHistoricalTab(page, at);
    // The page is kept until the case ends: its id is still asked about.
    closed_.push_back(window.Take(at));
    return id;
  }
  // The split view closes as one: asked, then each page in turn.
  void CloseSplit(Window& window, split_tabs::SplitTabId split) {
    service_->CreateHistoricalSplit(&window, split);
    for (Page* page : window.PagesOf(split)) Close(window, page);
  }
  const tab_restore::Entry& entry(size_t at) {
    CHECK_LT(at, service_->entries().size());
    return **std::next(service_->entries().begin(), at);
  }

 private:
  const raw_ref<base::test::TaskEnvironment> tasks_;
  std::unique_ptr<sessions::TabRestoreServiceImpl> service_;
  std::vector<std::unique_ptr<Page>> closed_;
};

const tab_restore::Split& AsSplit(const tab_restore::Entry& entry) {
  CHECK(entry.type == tab_restore::Type::SPLIT);
  return static_cast<const tab_restore::Split&>(entry);
}
std::string Address(const tab_restore::Tab& tab) {
  return tab.navigations.at(tab.normalized_navigation_index()).virtual_url().spec();
}
std::vector<std::string> Addresses(const tab_restore::Entry& entry) {
  std::vector<std::string> addresses;
  if (entry.type == tab_restore::Type::TAB) {
    addresses.push_back(Address(static_cast<const tab_restore::Tab&>(entry)));
    return addresses;
  }
  for (const auto& tab : AsSplit(entry).tabs) addresses.push_back(Address(*tab));
  return addresses;
}
using Pages = std::vector<std::string>;

void LastTabBlankHistory(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  base::ScopedTempDir directory;
  CHECK(directory.CreateUniqueTempDir());
  Window window;
  {
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    Page* page = window.Add("https://page.test/");
    Page* filler = window.Add(crescent::kStartPageBlankURL);
    CHECK(history.Close(window, page));
    CHECK(!history.Close(window, filler));
    CHECK_EQ(history->entries().size(), 1u);
    CHECK_EQ(Address(static_cast<const tab_restore::Tab&>(history.entry(0))), "https://page.test/");

    window.Add(crescent::kStartPageBlankURL);
    CHECK(!history->BrowserClosing(&window));
    history->BrowserClosed(&window);
    CHECK_EQ(history->entries().size(), 1u);

    window.Clear();
    for (const char* blank : {crescent::kStartPageBlankURL, "chrome://newtab/"}) {
      Page* home = window.Add("https://before-home.test/");
      home->AddVisit(blank, 1);
      CHECK(history.Close(window, home)) << "Home must keep the Back entry";
      Page* legacy = window.Add(blank);
      legacy->AddVisit("https://forward.test/", 0);
      CHECK(history.Close(window, legacy)) << "Back must keep the forward entry";
    }
    window.Add(crescent::kStartPageBlankURL);
    window.Add("https://selected.test/");
    window.Add("https://other.test/");
    window.selected = 1;
    CHECK(history->BrowserClosing(&window));
    history->BrowserClosed(&window);
    CHECK_EQ(history.entry(0).type, tab_restore::Type::WINDOW);
    const auto& closed = static_cast<const tab_restore::Window&>(history.entry(0));
    CHECK_EQ(closed.tabs.size(), 2u);
    CHECK_EQ(closed.tabs.at(closed.selected_tab_index)->tabstrip_index, closed.selected_tab_index);
    CHECK_EQ(Address(*closed.tabs.at(closed.selected_tab_index)), "https://selected.test/");

    window.Clear();
    auto* pin = window.Add(crescent::kStartPageBlankURL);
    window.Pin(0);
    CHECK(history.Close(window, pin));
  }
  History reread(tasks, crypt, &window, directory.GetPath());
  reread.Load();
  CHECK_EQ(reread->entries().size(), 7u);
  CHECK_EQ(reread.entry(1).type, tab_restore::Type::WINDOW);
  const auto& mixed = static_cast<const tab_restore::Window&>(reread.entry(1));
  CHECK_EQ(mixed.tabs.at(mixed.selected_tab_index)->tabstrip_index, mixed.selected_tab_index);
  CHECK_EQ(Address(*mixed.tabs.at(mixed.selected_tab_index)), "https://selected.test/");
  for (size_t index : {2u, 3u, 4u, 5u}) {
    CHECK_EQ(reread.entry(index).type, tab_restore::Type::TAB);
    const auto& tab = static_cast<const tab_restore::Tab&>(reread.entry(index));
    const bool back = index % 2 == 0;
    CHECK_EQ(tab.navigations.size(), 2u);
    CHECK_EQ(tab.current_navigation_index, back ? 0 : 1);
    CHECK_EQ(Address(tab), index < 4 ? "chrome://newtab/" : crescent::kStartPageBlankURL);
    CHECK_EQ(tab.navigations[1 - tab.current_navigation_index].virtual_url().spec(),
             back ? "https://forward.test/" : "https://before-home.test/");
  }
  window.Clear();
  auto* grouped = window.Add(crescent::kStartPageBlankURL);
  window.ephemeral_group = tab_groups::TabGroupId::GenerateNew();
  window.Group(0, window.ephemeral_group);
  CHECK(reread.Close(window, grouped)) << "individual close keeps an ephemeral group member";
  CHECK(static_cast<const tab_restore::Tab&>(reread.entry(0)).ephemeral_group == window.ephemeral_group);
  std::cout << "LAST_TAB_BLANK_HISTORY_PASS" << std::endl;
}

// A crash can supply whole windows directly from the unrestored session.
void LastTabRecoveredWindow(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  base::ScopedTempDir directory;
  CHECK(directory.CreateUniqueTempDir());
  SavedWindows saved;
  auto add_window = [&](std::vector<const char*> urls, int selected) {
    auto window = std::make_unique<sessions::SessionWindow>();
    window->selected_tab_index = selected;
    for (const char* url : urls) {
      auto tab = std::make_unique<sessions::SessionTab>();
      tab->navigations.push_back(Visit(GURL(url), 0));
      tab->current_navigation_index = 0;
      window->tabs.push_back(std::move(tab));
    }
    saved.push_back(std::move(window));
  };
  add_window({crescent::kStartPageBlankURL}, 0);
  add_window({"https://first.test/", crescent::kStartPageBlankURL, "https://selected.test/"}, 2);
  // Home in a saved group is an ordinary second visit.
  auto& group_window = *saved.back();
  auto& home = *group_window.tabs.back();
  home.navigations.push_back(Visit(GURL("chrome://newtab/"), 1));
  home.current_navigation_index = 1;
  auto group = std::make_unique<sessions::SessionTabGroup>(tab_groups::TabGroupId::GenerateNew());
  home.group = group->id;
  group->saved_guid = "00000000-0000-4000-8000-000000000001";
  group_window.tab_groups.push_back(std::move(group));
  Window window;
  History history(tasks, crypt, &window, directory.GetPath(), std::move(saved));
  history.Load();
  CHECK_EQ(history->entries().size(), 1u);
  CHECK_EQ(history.entry(0).type, tab_restore::Type::WINDOW);
  const auto& record = static_cast<const tab_restore::Window&>(history.entry(0));
  CHECK_EQ(record.tabs.size(), 2u);
  CHECK_EQ(record.selected_tab_index, 1);
  CHECK_EQ(record.tabs.at(1)->tabstrip_index, 1);
  CHECK(record.tabs.at(1)->group.has_value());
  CHECK_EQ(Address(*record.tabs.at(1)), "chrome://newtab/");
  CHECK_EQ(record.tabs.at(1)->navigations.at(0).virtual_url().spec(), "https://selected.test/");
  std::cout << "LAST_TAB_RECOVERED_WINDOW_PASS" << std::endl;
}

void WriteAndReadBack(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  base::ScopedTempDir directory;
  CHECK(directory.CreateUniqueTempDir());
  Window window;
  const auto three = split_tabs::SplitTabId::GenerateNew();
  const auto four = split_tabs::SplitTabId::GenerateNew();
  const auto lone = split_tabs::SplitTabId::GenerateNew();
  const Pages first = {"https://a.test/", "https://b.test/", "https://c.test/saved"};
  const Pages second = {"https://d.test/", "https://e.test/", "https://f.test/", "file:///tmp/synthetic.html"};
  {
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    // A page given to the Archive is recorded at its pin's saved address, which
    // the history reads when the split view is asked to close.
    window.Add("https://a.test/", three);
    window.Add("https://b.test/", three);
    window.Add("https://c.test/elsewhere", three, {{crescent::kArchiveAtKey, "https://c.test/saved"}});
    history->CreateHistoricalSplit(&window, three);
    // Nothing is listed before a page closes.
    CHECK(history->entries().empty());
    window.SetExtra(2, {});
    // The pages close in any order, and are listed in the split view's.
    const std::vector<Page*> pages = window.PagesOf(three);
    for (const size_t at : {1u, 2u, 0u}) {
      CHECK(!history.Close(window, pages[at]));
      CHECK_EQ(history->entries().size(), 1u);
      // Each page reaches the file before the next closes.
      tasks.FastForwardBy(base::Seconds(30));
    }
    CHECK(Addresses(history.entry(0)) == first);
    CHECK(AsSplit(history.entry(0)).visual_data.split_layout() == split_tabs::SplitTabLayout::kStacked);
    for (const std::string& url : second) window.Add(url.c_str(), four);
    history.CloseSplit(window, four);
    CHECK_EQ(history->entries().size(), 2u);
    CHECK(Addresses(history.entry(0)) == second);
    // A New Tab page does not make the entry; the one page left is that tab.
    window.Add("chrome://newtab/", lone);
    window.Add("https://g.test/", lone);
    history.CloseSplit(window, lone);
    CHECK_EQ(history->entries().size(), 3u);
    CHECK(history.entry(0).type == tab_restore::Type::TAB);
    CHECK(Addresses(history.entry(0)) == Pages{"https://g.test/"});
    CHECK(!static_cast<const tab_restore::Tab&>(history.entry(0)).split_id);
  }
  std::cout << "ARCHIVE_SPLIT_WRITE_PASS\n";

  // The next session reads every page of each.
  SessionID second_page = SessionID::InvalidValue();
  SessionID first_page = SessionID::InvalidValue();
  {
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    CHECK_EQ(history->entries().size(), 3u);
    CHECK(Addresses(history.entry(0)) == Pages{"https://g.test/"});
    CHECK(Addresses(history.entry(1)) == second);
    CHECK(Addresses(history.entry(2)) == first);
    CHECK(AsSplit(history.entry(2)).visual_data.split_layout() == split_tabs::SplitTabLayout::kStacked);
    std::cout << "ARCHIVE_SPLIT_READ_PASS\n";

    // One page out of the split view of three: the other two stay a split view.
    first_page = AsSplit(history.entry(2)).tabs[0]->id;
    second_page = AsSplit(history.entry(2)).tabs[1]->id;
    history->RestoreEntryById(&window, second_page, ui::mojom::WindowOpenDisposition::kNewForegroundTab);
    CHECK(window.restored == Pages{"https://b.test/"});
    CHECK(window.splits_made.empty());
    CHECK_EQ(history->entries().size(), 3u);
    CHECK(Addresses(history.entry(2)) == (Pages{first[0], first[2]}));
    // A page read from the file has no place, and keeps none.
    for (const auto& tab : AsSplit(history.entry(2)).tabs)
      CHECK(std::pair(tab->tabstrip_index, tab->index_in_group) == std::pair(-1, -1));
  }
  window.restored.clear();
  {
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    CHECK_EQ(history->entries().size(), 3u);
    CHECK(Addresses(history.entry(2)) == (Pages{first[0], first[2]}));
    // Another page out of it: the last one is a tab of its own.
    history->RestoreEntryById(&window, AsSplit(history.entry(2)).tabs[0]->id,
                              ui::mojom::WindowOpenDisposition::kNewForegroundTab);
    CHECK(window.restored == Pages{first[0]});
    CHECK(history.entry(2).type == tab_restore::Type::TAB);
    CHECK(Addresses(history.entry(2)) == Pages{first[2]});
  }
  window.restored.clear();
  {
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    CHECK_EQ(history->entries().size(), 3u);
    CHECK(history.entry(2).type == tab_restore::Type::TAB);
    CHECK(Addresses(history.entry(2)) == Pages{first[2]});
    CHECK(Addresses(history.entry(1)) == second);
    // The whole split view of four comes back as one.
    history->RestoreEntryById(&window, history.entry(1).id, ui::mojom::WindowOpenDisposition::kNewForegroundTab);
    CHECK(window.restored == second);
    CHECK(window.splits_made == std::vector<size_t>{4});
    CHECK_EQ(history->entries().size(), 2u);
  }
  std::cout << "ARCHIVE_SPLIT_PARTIAL_RESTORE_PASS\n";
}

// A page restored from a split view before the split view's record has reached
// the file: the pages left are still recorded for the next session.
void RestoreBeforeWritten(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  for (const size_t restored_at : {0u, 1u}) {
    base::ScopedTempDir directory;
    CHECK(directory.CreateUniqueTempDir());
    Window window;
    const auto split = split_tabs::SplitTabId::GenerateNew();
    const Pages pages = {"https://h.test/", "https://i.test/", "https://j.test/"};
    Pages left = pages;
    left.erase(left.begin() + restored_at);
    {
      History history(tasks, crypt, &window, directory.GetPath());
      history.Load();
      history->CreateHistoricalTab(window.Add("https://earlier.test/"), 0);
      window.Clear();
      // The earlier record reaches the file, so that the next save adds to it
      // rather than writing it all anew.
      tasks.FastForwardBy(base::Seconds(30));
      for (const std::string& url : pages) window.Add(url.c_str(), split);
      history.CloseSplit(window, split);
      // At once: nothing has been written yet.
      history->RestoreEntryById(&window, AsSplit(history.entry(0)).tabs[restored_at]->id,
                                ui::mojom::WindowOpenDisposition::kNewForegroundTab);
      CHECK(window.restored == Pages{pages[restored_at]});
      CHECK(Addresses(history.entry(0)) == left);
      window.Clear();
    }
    window.restored.clear();
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    CHECK_EQ(history->entries().size(), 2u);
    CHECK(Addresses(history.entry(0)) == left);
    CHECK(Addresses(history.entry(1)) == Pages{"https://earlier.test/"});
  }
  std::cout << "ARCHIVE_SPLIT_RESTORE_BEFORE_WRITE_PASS\n";
}

// A page restored out of a closed window before the window's record has reached
// the file: the other pages are still recorded for the next session.
void RestoreFromWindowBeforeWritten(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  const Pages pages = {"https://w1.test/", "https://w2.test/", "https://w3.test/"};
  for (const size_t restored_at : {0u, 1u, 2u}) {
    base::ScopedTempDir directory;
    CHECK(directory.CreateUniqueTempDir());
    Window window;
    Pages left = pages;
    left.erase(left.begin() + restored_at);
    const auto of_window = [](const tab_restore::Entry& entry) {
      CHECK(entry.type == tab_restore::Type::WINDOW);
      Pages addresses;
      for (const auto& tab : static_cast<const tab_restore::Window&>(entry).tabs)
        addresses.push_back(Address(*tab));
      return addresses;
    };
    {
      History history(tasks, crypt, &window, directory.GetPath());
      history.Load();
      history->CreateHistoricalTab(window.Add("https://earlier-window.test/"), 0);
      window.Clear();
      // As above: the next save adds to the file rather than writing it anew.
      tasks.FastForwardBy(base::Seconds(30));
      for (const std::string& url : pages) window.Add(url.c_str());
      history->BrowserClosing(&window);
      history->BrowserClosed(&window);
      CHECK_EQ(history->entries().size(), 2u);
      CHECK(of_window(history.entry(0)) == pages);
      const SessionID one =
          static_cast<const tab_restore::Window&>(history.entry(0)).tabs[restored_at]->id;
      window.Clear();
      history->RestoreEntryById(&window, one, ui::mojom::WindowOpenDisposition::kNewForegroundTab);
      CHECK(window.restored == Pages{pages[restored_at]});
      CHECK(of_window(history.entry(0)) == left);
    }
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    CHECK_EQ(history->entries().size(), 2u) << restored_at;
    CHECK(of_window(history.entry(0)) == left) << restored_at;
    CHECK(Addresses(history.entry(1)) == Pages{"https://earlier-window.test/"});
  }
  std::cout << "ARCHIVE_WINDOW_RESTORE_BEFORE_WRITE_PASS\n";
}

// A split view is recorded as its pages close. One that stays ("Leave site?"
// answered "stay") is not listed, the others make the record, and its next close
// is recorded on its own (TabCloseStopped, which the browser calls;
// chromium-split-close-smoke.mjs tests those calls).
void RefusedClose(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  const Pages pages = {"https://k.test/", "https://l.test/", "https://m.test/"};
  for (const size_t size : {2u, 3u}) {
    for (size_t stays = 0; stays < size; ++stays) {
      // The answer comes before the others close, or after.
      for (const bool first : {true, false}) {
        base::ScopedTempDir directory;
        CHECK(directory.CreateUniqueTempDir());
        Window window;
        const auto split = split_tabs::SplitTabId::GenerateNew();
        const Pages these(pages.begin(), pages.begin() + size);
        Pages left = these;
        left.erase(left.begin() + stays);
        {
          History history(tasks, crypt, &window, directory.GetPath());
          history.Load();
          for (const std::string& url : these) window.Add(url.c_str(), split);
          const std::vector<Page*> open = window.PagesOf(split);
          history->CreateHistoricalSplit(&window, split);
          if (first) history->TabCloseStopped(open[stays]->GetSessionID());
          for (size_t i = 0; i < size; ++i)
            if (i != stays) CHECK(!history.Close(window, open[i]));
          // The record reaches the file before the answer.
          tasks.FastForwardBy(base::Seconds(30));
          if (!first) history->TabCloseStopped(open[stays]->GetSessionID());
          // Said again, or of a tab that was never part of one, it changes nothing.
          history->TabCloseStopped(open[stays]->GetSessionID());
          history->TabCloseStopped(SessionID::NewUnique());
          CHECK_EQ(history->entries().size(), 1u);
          CHECK(Addresses(history.entry(0)) == left);
          CHECK(history.entry(0).type == (left.size() == 1 ? tab_restore::Type::TAB : tab_restore::Type::SPLIT));
          // Closed later, on its own: recorded, once.
          window.Unsplit();
          CHECK(history.Close(window, open[stays]));
          CHECK_EQ(history->entries().size(), 2u);
          CHECK(Addresses(history.entry(0)) == Pages{these[stays]});
          CHECK(Addresses(history.entry(1)) == left);
        }
        History history(tasks, crypt, &window, directory.GetPath());
        history.Load();
        CHECK_EQ(history->entries().size(), 2u);
        CHECK(Addresses(history.entry(0)) == Pages{these[stays]});
        CHECK(Addresses(history.entry(1)) == left);
      }
    }
  }
  std::cout << "ARCHIVE_SPLIT_REFUSED_CLOSE_PASS\n";
}

// What is recorded with what: a split view asked twice, pins, a page restored
// while the rest are asked, and a split view the browser says is not closing.
void RecordedAsClosed(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  const Pages pages = {"https://n.test/", "https://o.test/", "https://p.test/"};
  base::ScopedTempDir directory;
  CHECK(directory.CreateUniqueTempDir());
  Window window;
  History history(tasks, crypt, &window, directory.GetPath());
  history.Load();
  const auto fill = [&](split_tabs::SplitTabId split) {
    window.Clear();
    for (const std::string& url : pages) window.Add(url.c_str(), split);
    return window.PagesOf(split);
  };
  // Asked again, before any page closes and after one has: one record, whole.
  auto split = split_tabs::SplitTabId::GenerateNew();
  std::vector<Page*> open = fill(split);
  history->CreateHistoricalSplit(&window, split);
  history->CreateHistoricalSplit(&window, split);
  CHECK(history->entries().empty());
  history.Close(window, open[1]);
  history->CreateHistoricalSplit(&window, split);
  history.Close(window, open[0]);
  history.Close(window, open[2]);
  CHECK_EQ(history->entries().size(), 1u);
  CHECK(Addresses(history.entry(0)) == pages);
  history->ClearEntries();
  // Every page stays: nothing is listed, and each is recorded when it does close.
  open = fill(split);
  history->CreateHistoricalSplit(&window, split);
  for (Page* page : open) history->TabCloseStopped(page->GetSessionID());
  CHECK(history->entries().empty());
  window.Unsplit();
  for (Page* page : open) CHECK(history.Close(window, page));
  CHECK_EQ(history->entries().size(), 3u);
  history->ClearEntries();
  // One stays and the split view is asked again: all of it is one record.
  open = fill(split);
  history->CreateHistoricalSplit(&window, split);
  history->TabCloseStopped(open[0]->GetSessionID());
  history.CloseSplit(window, split);
  CHECK_EQ(history->entries().size(), 1u);
  CHECK(Addresses(history.entry(0)) == pages);
  history->ClearEntries();
  // The split view is said not to be closing: its pages are recorded alone.
  for (const bool done : {true, false}) {
    open = fill(split);
    history->CreateHistoricalSplit(&window, split);
    if (done) history->SplitClosed(split);
    else history->SplitCloseStopped(split);
    window.Unsplit();
    CHECK(history.Close(window, open[0]));
    CHECK(history.Close(window, open[1]));
    CHECK_EQ(history->entries().size(), 2u);
    history->ClearEntries();
  }
  // A browser page of a split view is recorded on its own: the web pages make
  // the record without it, which would otherwise keep them out of the Archive.
  window.Clear();
  for (const char* url : {"https://n.test/", "chrome://settings/", "https://p.test/"}) window.Add(url, split);
  history.CloseSplit(window, split);
  CHECK_EQ(history->entries().size(), 2u);
  CHECK(Addresses(history.entry(0)) == (Pages{"https://n.test/", "https://p.test/"}));
  CHECK(history.entry(1).type == tab_restore::Type::TAB);
  CHECK(Addresses(history.entry(1)) == Pages{"chrome://settings/"});
  history->ClearEntries();
  // A pinned split view closes to stay pinned: asking records nothing of it, a
  // pin that does close is recorded on its own, as a pin, and pins moved to
  // Today afterwards are tabs on their own.
  open = fill(split);
  for (size_t i = 0; i < open.size(); ++i) window.Pin(i);
  history->CreateHistoricalSplit(&window, split);
  CHECK(history->entries().empty());
  CHECK(history.Close(window, open[0]));
  CHECK(static_cast<const tab_restore::Tab&>(history.entry(0)).pinned);
  for (size_t i = 0; i < 2; ++i) window.Pin(i, false);
  CHECK(history.Close(window, open[1]));
  CHECK(history.Close(window, open[2]));
  CHECK_EQ(history->entries().size(), 3u);
  history->ClearEntries();
  // A page pinned while its split view was closing is a pin when it closes.
  open = fill(split);
  history->CreateHistoricalSplit(&window, split);
  history.Close(window, open[0]);
  window.Pin(0);
  CHECK(history.Close(window, open[1]));
  CHECK_EQ(history->entries().size(), 2u);
  CHECK(static_cast<const tab_restore::Tab&>(history.entry(0)).pinned);
  CHECK(Addresses(history.entry(1)) == Pages{pages[0]});
  history->ClearEntries();
  // Asked again with a pin's saved address: the page is recorded there.
  open = fill(split);
  history->CreateHistoricalSplit(&window, split);
  // Browsed on in between: it is the second asking the address goes with.
  open[1]->Go("https://o.test/later");
  window.SetExtra(1, {{crescent::kArchiveAtKey, "https://o.test/saved"}});
  history->CreateHistoricalSplit(&window, split);
  window.SetExtra(1, {});
  history.Close(window, open[1]);
  CHECK(Addresses(history.entry(0)) == Pages{"https://o.test/saved"});
  history->ClearEntries();
  // A page restored while the others are asked is not listed again, and the
  // ones that then close make a record without it.
  open = fill(split);
  history->CreateHistoricalSplit(&window, split);
  history.Close(window, open[0]);
  window.restored.clear();
  history->RestoreEntryById(&window, history.entry(0).id, ui::mojom::WindowOpenDisposition::kNewForegroundTab);
  CHECK(window.restored == Pages{pages[0]});
  CHECK(history->entries().empty());
  history.Close(window, open[1]);
  history.Close(window, open[2]);
  CHECK_EQ(history->entries().size(), 1u);
  CHECK(Addresses(history.entry(0)) == (Pages{pages[1], pages[2]}));
  // ... and when one of two recorded is restored, the next joins the other.
  history->ClearEntries();
  open = fill(split);
  history->CreateHistoricalSplit(&window, split);
  history.Close(window, open[0]);
  history.Close(window, open[1]);
  history->RestoreEntryById(&window, AsSplit(history.entry(0)).tabs[0]->id,
                            ui::mojom::WindowOpenDisposition::kNewForegroundTab);
  history.Close(window, open[2]);
  CHECK_EQ(history->entries().size(), 1u);
  CHECK(Addresses(history.entry(0)) == (Pages{pages[1], pages[2]}));
  // A record made between two of its pages stays between: the split view is
  // the newest again when its next page closes.
  history->ClearEntries();
  open = fill(split);
  Page* other = window.Add("https://other.test/");
  history->CreateHistoricalSplit(&window, split);
  history.Close(window, open[0]);
  history.Close(window, other);
  history.Close(window, open[1]);
  CHECK_EQ(history->entries().size(), 2u);
  CHECK(Addresses(history.entry(0)) == (Pages{pages[0], pages[1]}));
  CHECK(Addresses(history.entry(1)) == Pages{"https://other.test/"});
  std::cout << "ARCHIVE_SPLIT_RECORDED_AS_CLOSED_PASS\n";
}

// Each page's place, in the window and in its tab group, is counted as it
// closes, after those before it have left. A split view's record gives its pages
// one place, the one the first back goes to, whatever order they closed in and
// also with one of them staying; the pages after one that is back go one further
// along, so that they come back in the split view's order, all at once or one by
// one in any order.
void SideBySide(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  const Pages pages = {"https://s.test/", "https://t.test/", "https://u.test/"};
  const std::vector<std::vector<size_t>> closing = {{0, 1, 2}, {2, 1, 0}, {1, 0, 2}, {0, 2, 1}, {0, 2}, {2, 1}};
  for (const bool grouped : {true, false}) {
    for (const std::vector<size_t>& order : closing) {
      // Brought back whole (-1), or one page first and then another.
      for (int back = -1; back < static_cast<int>(order.size()); ++back) {
        base::ScopedTempDir directory;
        CHECK(directory.CreateUniqueTempDir());
        Window window;
        const auto split = split_tabs::SplitTabId::GenerateNew();
        const auto group = tab_groups::TabGroupId::GenerateNew();
        History history(tasks, crypt, &window, directory.GetPath());
        history.Load();
        window.Add("https://before.test/");
        for (const std::string& url : pages) window.Add(url.c_str(), split);
        window.Add("https://after.test/");
        if (grouped)
          for (size_t i = 0; i < pages.size() + 2; ++i) window.Group(i, group);
        const std::vector<Page*> open = window.PagesOf(split);
        history->CreateHistoricalSplit(&window, split);
        for (size_t i = 0; i < pages.size(); ++i)
          if (!std::ranges::contains(order, i)) history->TabCloseStopped(open[i]->GetSessionID());
        for (const size_t at : order) history.Close(window, open[at]);
        CHECK_EQ(history->entries().size(), 1u);
        // Where the first recorded page was: after "before", and after the page
        // that stays when that one is before it.
        const int first = std::ranges::contains(order, size_t{0}) ? 1 : 2;
        const auto place = [&](int along) { return std::pair(first + along, grouped ? first + along : -1); };
        std::vector<SessionID> ids;
        for (const auto& tab : AsSplit(history.entry(0)).tabs) {
          ids.push_back(tab->id);
          CHECK(std::pair(tab->tabstrip_index, tab->index_in_group) == place(0));
          CHECK(tab->group == (grouped ? std::optional(group) : std::nullopt));
        }
        CHECK_EQ(ids.size(), order.size());
        const auto restore = [&](SessionID id) {
          window.places.clear();
          history->RestoreEntryById(&window, id, ui::mojom::WindowOpenDisposition::kUnknown);
        };
        if (back < 0) {
          restore(history.entry(0).id);
          CHECK_EQ(window.places.size(), order.size());
          for (size_t i = 0; i < order.size(); ++i) CHECK(window.places[i] == place(i));
          continue;
        }
        restore(ids[back]);
        CHECK(window.places == (std::vector{place(0)}));
        // The pages before it go where they would have; those after it, past it.
        std::vector<std::pair<int, int>> left;
        const auto read = [&] {
          left.clear();
          if (history.entry(0).type == tab_restore::Type::TAB) {
            const auto& tab = static_cast<const tab_restore::Tab&>(history.entry(0));
            left.emplace_back(tab.tabstrip_index, tab.index_in_group);
          } else {
            for (const auto& tab : AsSplit(history.entry(0)).tabs)
              left.emplace_back(tab->tabstrip_index, tab->index_in_group);
          }
        };
        read();
        CHECK_EQ(left.size(), order.size() - 1);
        for (size_t i = 0; i < left.size(); ++i)
          CHECK(left[i] == place(static_cast<int>(i) >= back ? 1 : 0));
      }
    }
  }
  // A tab before the split view closes between its two pages: their place is
  // the one without it, and it goes back before them when it comes back.
  {
    base::ScopedTempDir directory;
    CHECK(directory.CreateUniqueTempDir());
    Window window;
    const auto split = split_tabs::SplitTabId::GenerateNew();
    const auto group = tab_groups::TabGroupId::GenerateNew();
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    Page* before = window.Add("https://before.test/");
    window.Add(pages[0].c_str(), split);
    window.Add(pages[1].c_str(), split);
    window.Add("https://after.test/");
    for (size_t i = 0; i < 4; ++i) window.Group(i, group);
    const std::vector<Page*> open = window.PagesOf(split);
    history->CreateHistoricalSplit(&window, split);
    history.Close(window, open[0]);
    history.Close(window, before);
    history.Close(window, open[1]);
    CHECK_EQ(history->entries().size(), 2u);
    window.places.clear();
    history->RestoreEntryById(&window, history.entry(0).id, ui::mojom::WindowOpenDisposition::kUnknown);
    CHECK(window.places == (std::vector{std::pair(0, 0), std::pair(1, 1)}));
  }
  std::cout << "ARCHIVE_SPLIT_SIDE_BY_SIDE_PASS\n";
}

// A page that stayed without the history being told, and closes later: it joins
// the record its split view's other page made only while it is still in that
// one's Space and tab group, and a pin's saved address goes with it only while
// it also shows what it showed then.
void StayedUntold(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  constexpr char kSpace[] = "crescent.space_id.v1";
  const auto group = tab_groups::TabGroupId::GenerateNew();
  enum class Since { kNothing, kBrowsed, kOtherSpace, kGroup, kOutOfGroup };
  for (const Since since :
       {Since::kNothing, Since::kBrowsed, Since::kOtherSpace, Since::kGroup, Since::kOutOfGroup}) {
    base::ScopedTempDir directory;
    CHECK(directory.CreateUniqueTempDir());
    Window window;
    const auto split = split_tabs::SplitTabId::GenerateNew();
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    const std::map<std::string, std::string> home = {{kSpace, "home"}};
    window.Add("https://v.test/", split, home);
    window.Add("https://w.test/", split, {{kSpace, "home"}, {crescent::kArchiveAtKey, "https://w.test/saved"}});
    if (since == Since::kOutOfGroup)
      for (size_t i = 0; i < 2; ++i) window.Group(i, group);
    const std::vector<Page*> open = window.PagesOf(split);
    history->CreateHistoricalSplit(&window, split);
    // The pin address is cleared again (split_close.cc Archive).
    window.SetExtra(1, home);
    history.Close(window, open[0]);
    window.Unsplit();
    if (since == Since::kBrowsed) open[1]->Go("https://w.test/browsed");
    if (since == Since::kOtherSpace) window.SetExtra(0, {{kSpace, "work"}});
    if (since == Since::kGroup) window.Group(0, group);
    if (since == Since::kOutOfGroup) window.Group(0, std::nullopt);
    history.Close(window, open[1]);
    const bool moved = since == Since::kOtherSpace || since == Since::kGroup || since == Since::kOutOfGroup;
    const char* address = since == Since::kNothing   ? "https://w.test/saved"
                          : since == Since::kBrowsed ? "https://w.test/browsed"
                                                     : "https://w.test/";
    CHECK_EQ(history->entries().size(), moved ? 2u : 1u) << static_cast<int>(since);
    CHECK(Addresses(history.entry(0)) == (moved ? Pages{address} : Pages{"https://v.test/", address}))
        << static_cast<int>(since) << " " << Addresses(history.entry(0)).back();
    if (moved) {
      CHECK(history.entry(0).type == tab_restore::Type::TAB);
      CHECK(Addresses(history.entry(1)) == Pages{"https://v.test/"});
    }
  }
  std::cout << "ARCHIVE_SPLIT_STAYED_UNTOLD_PASS\n";
}

// The mark on the tabs of a closed window that is back is saved with it.
void CameBackWindow(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  base::ScopedTempDir directory;
  CHECK(directory.CreateUniqueTempDir());
  Window window;
  const auto marked = [](const tab_restore::Entry& entry) {
    CHECK(entry.type == tab_restore::Type::WINDOW);
    size_t count = 0;
    for (const auto& tab : static_cast<const tab_restore::Window&>(entry).tabs)
      count += tab->extra_data.contains(crescent::kWindowCameBackKey);
    return count;
  };
  {
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    Page* alone = window.Add("https://alone.test/");
    history.Close(window, alone);
    for (const char* url : {"https://q.test/", "https://r.test/"}) window.Add(url);
    for (int closed = 0; closed < 2; ++closed) {
      history->BrowserClosing(&window);
      history->BrowserClosed(&window);
    }
    CHECK_EQ(history->entries().size(), 3u);
    // The record reaches the file before it is marked.
    tasks.FastForwardBy(base::Seconds(30));
    // The newer window only.
    history->SetClosedTabData({history.entry(0).id}, crescent::kWindowCameBackKey, "1");
    CHECK_EQ(marked(history.entry(0)), 2u);
    CHECK_EQ(marked(history.entry(1)), 0u);
    CHECK(!static_cast<const tab_restore::Tab&>(history.entry(2))
               .extra_data.contains(crescent::kWindowCameBackKey));
  }
  History history(tasks, crypt, &window, directory.GetPath());
  history.Load();
  CHECK_EQ(history->entries().size(), 3u);
  CHECK_EQ(marked(history.entry(0)), 2u);
  CHECK_EQ(marked(history.entry(1)), 0u);
  std::cout << "ARCHIVE_CAME_BACK_WINDOW_PASS\n";
}

// A Space that is deleted (crescent/workspace_commands.h): a pin recorded on its
// own is recorded at its saved address, and every closed page of the Space,
// alone, in a split view or in a closed window, is of the other Space from then
// on, also after a restart.
void SpaceDeleted(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  static constexpr char kSpace[] = "crescent.space_id.v1";
  base::ScopedTempDir directory;
  CHECK(directory.CreateUniqueTempDir());
  Window window;
  const auto spaces = [](const tab_restore::Entry& entry) {
    std::vector<const tab_restore::Tab*> tabs;
    if (entry.type == tab_restore::Type::TAB) tabs.push_back(&static_cast<const tab_restore::Tab&>(entry));
    if (entry.type == tab_restore::Type::SPLIT)
      for (const auto& tab : static_cast<const tab_restore::Split&>(entry).tabs) tabs.push_back(tab.get());
    if (entry.type == tab_restore::Type::WINDOW)
      for (const auto& tab : static_cast<const tab_restore::Window&>(entry).tabs) tabs.push_back(tab.get());
    Pages found;
    for (const auto* tab : tabs) found.push_back(tab->extra_data.contains(kSpace) ? tab->extra_data.at(kSpace) : "");
    return found;
  };
  {
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    window.Add("https://other.test/", std::nullopt, {{kSpace, "other"}});
    window.Add("https://kept.test/", std::nullopt, {{kSpace, "gone"}});
    history->BrowserClosing(&window);
    history->BrowserClosed(&window);
    window.Clear();
    const auto split = split_tabs::SplitTabId::GenerateNew();
    window.Add("https://x.test/", split, {{kSpace, "gone"}});
    window.Add("https://y.test/", split, {{kSpace, "gone"}});
    history.CloseSplit(window, split);
    Page* pin = window.Add("https://pin.test/elsewhere", std::nullopt,
                           {{kSpace, "gone"}, {crescent::kArchiveAtKey, "https://pin.test/saved"}});
    CHECK(history.Close(window, pin));
    CHECK_EQ(history->entries().size(), 3u);
    CHECK(Addresses(history.entry(0)) == Pages{"https://pin.test/saved"});
    // All of it reaches the file before the Space goes.
    tasks.FastForwardBy(base::Seconds(30));
    history->ReplaceTabData(kSpace, "gone", "stays");
    CHECK(spaces(history.entry(0)) == Pages{"stays"});
    CHECK(spaces(history.entry(1)) == (Pages{"stays", "stays"}));
    CHECK(spaces(history.entry(2)) == (Pages{"other", "stays"}));
  }
  History history(tasks, crypt, &window, directory.GetPath());
  history.Load();
  CHECK_EQ(history->entries().size(), 3u);
  CHECK(Addresses(history.entry(0)) == Pages{"https://pin.test/saved"});
  CHECK(spaces(history.entry(0)) == Pages{"stays"});
  CHECK(spaces(history.entry(1)) == (Pages{"stays", "stays"}));
  CHECK(spaces(history.entry(2)) == (Pages{"other", "stays"}));
  std::cout << "ARCHIVE_SPACE_DELETED_PASS\n";
}

// The Archive's 60 days (crescent/archive_expiry_history.h) on a real closed-tab history: what has expired is removed and
// stays removed after a restart, and what has not is kept, in its order. The entries are a tab closed on day 0, one on
// day 25, one on day 50 and a split view of two on day 55; the days then pass, with the history closed and read again.
void ExpiredEntries(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  static constexpr char kSpace[] = "crescent.space_id.v1";
  const auto now_ms = [] { return base::Time::Now().InMillisecondsSinceUnixEpoch(); };
  base::ScopedTempDir directory;
  CHECK(directory.CreateUniqueTempDir());
  Window window;
  const Pages b = {"https://b.example/"}, c = {"https://c.example/"};
  const Pages split_pages = {"https://d.example/", "https://e.example/"};
  {
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    // Nothing is in it: nothing goes, whatever the clock says.
    CHECK_EQ(crescent::ExpireClosedTabHistory(history.operator->(), now_ms() + 1000 * crescent::kMillisecondsPerDay), 0u);
    history.Close(window, window.Add("https://a.example/", std::nullopt, {{kSpace, "s"}}));
    tasks.FastForwardBy(base::Days(25));
    history.Close(window, window.Add("https://b.example/", std::nullopt, {{kSpace, "s"}}));
    tasks.FastForwardBy(base::Days(25));
    history.Close(window, window.Add("https://c.example/", std::nullopt, {{kSpace, "s"}}));
    tasks.FastForwardBy(base::Days(5));
    const auto split = split_tabs::SplitTabId::GenerateNew();
    window.Add("https://d.example/", split, {{kSpace, "s"}});
    window.Add("https://e.example/", split, {{kSpace, "s"}});
    history.CloseSplit(window, split);
    CHECK_EQ(history->entries().size(), 4u);
    // Day 59 for the oldest: nothing goes.
    tasks.FastForwardBy(base::Days(4));
    CHECK_EQ(crescent::ExpireClosedTabHistory(history.operator->(), now_ms()), 0u);
    CHECK_EQ(history->entries().size(), 4u);
    // Day 61: the oldest goes, the others stay in their order (the newest first).
    tasks.FastForwardBy(base::Days(2));
    CHECK_EQ(crescent::ExpireClosedTabHistory(history.operator->(), now_ms()), 1u);
    CHECK_EQ(history->entries().size(), 3u);
    CHECK(Addresses(history.entry(0)) == split_pages);
    CHECK(Addresses(history.entry(1)) == c);
    CHECK(Addresses(history.entry(2)) == b);
    // Asked again, nothing more.
    CHECK_EQ(crescent::ExpireClosedTabHistory(history.operator->(), now_ms()), 0u);
    tasks.FastForwardBy(base::Seconds(30));
  }
  // The next session reads it without the removed entry: the removal reached the file.
  {
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    CHECK_EQ(history->entries().size(), 3u);
    CHECK(Addresses(history.entry(0)) == split_pages);
    CHECK(Addresses(history.entry(1)) == c);
    CHECK(Addresses(history.entry(2)) == b);
    // Read back from the file, the entries have kept their times.
    tasks.FastForwardBy(base::Days(36));  // day 97: b is 72 days old, c 47, the split view 42
    CHECK_EQ(crescent::ExpireClosedTabHistory(history.operator->(), now_ms()), 1u);
    tasks.FastForwardBy(base::Seconds(30));
  }
  {
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    CHECK_EQ(history->entries().size(), 2u);
    CHECK(Addresses(history.entry(0)) == split_pages);
    CHECK(Addresses(history.entry(1)) == c);
    // Long after (day 297): all of it goes, and the history is read back empty.
    tasks.FastForwardBy(base::Days(200));
    CHECK_EQ(crescent::ExpireClosedTabHistory(history.operator->(), now_ms()), 2u);
    CHECK(history->entries().empty());
    tasks.FastForwardBy(base::Seconds(30));
  }
  {
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    CHECK(history->entries().empty());
    CHECK_EQ(crescent::ExpireClosedTabHistory(history.operator->(), now_ms()), 0u);
  }
  std::cout << "ARCHIVE_EXPIRY_HISTORY_PASS\n";
}

// A Space that is exported into a folder of another (crescent/space_menu.cc ExportSpace): the Space is removed, so its closed tabs keep a Space the Archive
// does not know and are listed by none, not even All Spaces, unless they go to the Space it was exported into, as when a Space is deleted.
void SpaceExported(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  static constexpr char kSpace[] = "crescent.space_id.v1";
  base::ScopedTempDir directory;
  CHECK(directory.CreateUniqueTempDir());
  Window window;
  const auto listed_under = [](const tab_restore::Entry& entry, const std::set<std::string>& spaces) {
    return crescent::ArchiveSpaceOfEntry(entry, kSpace, [&spaces](const std::string& space) { return spaces.contains(space); });
  };
  {
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    Page* closed = window.Add("https://closed.test/", std::nullopt, {{kSpace, "work"}, {crescent::kArchiveTabIdentityKey, "00000000-0000-4000-8000-0000000000a1"}});
    Page* elsewhere = window.Add("https://elsewhere.test/", std::nullopt, {{kSpace, "home"}, {crescent::kArchiveTabIdentityKey, "00000000-0000-4000-8000-0000000000a2"}});
    CHECK(history.Close(window, closed));
    CHECK(history.Close(window, elsewhere));
    CHECK_EQ(history->entries().size(), 2u);
    // Work was exported into Home: only Home is a Space now.
    const std::set<std::string> after_export = {"home"};
    int unlisted = 0;
    for (size_t i = 0; i < 2; ++i) unlisted += listed_under(history.entry(i), after_export).empty();
    CHECK_EQ(unlisted, 1);  // the closed tab of Work is listed by no Space
    tasks.FastForwardBy(base::Seconds(30));
    history->ReplaceTabData(kSpace, "work", "home");
    for (size_t i = 0; i < 2; ++i) CHECK_EQ(listed_under(history.entry(i), after_export), "home");
  }
  History history(tasks, crypt, &window, directory.GetPath());
  history.Load();
  CHECK_EQ(history->entries().size(), 2u);
  for (size_t i = 0; i < 2; ++i) CHECK_EQ(listed_under(history.entry(i), {"home"}), "home");  // also after a restart
  std::cout << "ARCHIVE_SPACE_EXPORTED_PASS\n";
}

// The record's command numbers and layout, as tab_restore_service_impl.cc
// writes them.
constexpr sessions::SessionCommand::id_type kUpdateTabNavigation = 1;
constexpr sessions::SessionCommand::id_type kSelectedNavigationInTab = 4;
constexpr sessions::SessionCommand::id_type kCreateSplit = 15;
constexpr sessions::SessionCommand::id_type kSetTabSplitData = 16;

class Writer : public sessions::CommandStorageManagerDelegate {
 public:
  bool ShouldUseDelayedSave() override { return false; }
  void OnErrorWritingSessionCommands() override { CHECK(false); }
};

void WriteOldTab(sessions::CommandStorageManager& storage, const char* url,
                 std::optional<split_tabs::SplitTabId> split) {
  const SessionID tab = SessionID::NewUnique();
  struct {
    SessionID::id_type id;
    int32_t index;
    int64_t timestamp;
  } selected = {tab.id(), 0, base::Time::Now().ToDeltaSinceWindowsEpoch().InMicroseconds()};
  auto command = std::make_unique<sessions::SessionCommand>(kSelectedNavigationInTab, sizeof(selected));
  command->contents().copy_from(base::byte_span_from_ref(selected));
  storage.ScheduleCommand(std::move(command));
  if (split) {
    base::Pickle pickle;
    base::WriteTokenToPickle(&pickle, split->token());
    pickle.WriteDouble(0.5);
    pickle.WriteInt(0);
    storage.ScheduleCommand(std::make_unique<sessions::SessionCommand>(kSetTabSplitData, pickle));
  }
  base::Pickle navigation;
  navigation.WriteInt(tab.id());
  Visit(GURL(url), 0).WriteToPickle(32 * 1024, &navigation);
  storage.ScheduleCommand(std::make_unique<sessions::SessionCommand>(kUpdateTabNavigation, navigation));
}

void ReadOldRecords(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  base::ScopedTempDir directory;
  CHECK(directory.CreateUniqueTempDir());
  {
    // A split view record from before there were larger ones ends after the
    // layout, with no page count; a single tab's record follows it.
    Writer writer;
    sessions::CommandStorageManager storage(sessions::CommandStorageManager::SessionType::kTabRestore,
                                            directory.GetPath(), &writer, crypt,
                                            sessions::CommandStorageManager::CreateDefaultBackendTaskRunner());
    tasks.RunUntilIdle();
    const auto split = split_tabs::SplitTabId::GenerateNew();
    base::Pickle pickle;
    base::WriteTokenToPickle(&pickle, split.token());
    pickle.WriteInt(SessionID::NewUnique().id());
    pickle.WriteInt64(base::Time::Now().ToDeltaSinceWindowsEpoch().InMicroseconds());
    pickle.WriteDouble(0.5);
    pickle.WriteInt(0);
    storage.ScheduleCommand(std::make_unique<sessions::SessionCommand>(kCreateSplit, pickle));
    WriteOldTab(storage, "https://old-a.test/", split);
    WriteOldTab(storage, "https://old-b.test/", split);
    WriteOldTab(storage, "https://old-single.test/", std::nullopt);
    storage.Save();
    tasks.RunUntilIdle();
  }
  tasks.RunUntilIdle();
  Window window;
  History history(tasks, crypt, &window, directory.GetPath());
  history.Load();
  CHECK_EQ(history->entries().size(), 2u);
  CHECK(history.entry(0).type == tab_restore::Type::TAB);
  CHECK(Addresses(history.entry(0)) == Pages{"https://old-single.test/"});
  CHECK(Addresses(history.entry(1)) == (Pages{"https://old-a.test/", "https://old-b.test/"}));
  std::cout << "ARCHIVE_SPLIT_OLD_RECORD_PASS\n";
}

}  // namespace

// A page restored alone out of a closed tab group, window or split view, or one
// marked as back with its group, is not listed again after a restart.
void RestoreAloneIsRemembered(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  const Pages pages = {"https://a1.test/", "https://a2.test/", "https://a3.test/", "https://a4.test/"};
  const auto tabs_of = [](const tab_restore::Entry& entry) {
    std::vector<const tab_restore::Tab*> tabs;
    // (A window or split view read back with one page left is that tab.)
    if (entry.type == tab_restore::Type::TAB) tabs.push_back(&static_cast<const tab_restore::Tab&>(entry));
    if (entry.type == tab_restore::Type::GROUP)
      for (const auto& tab : static_cast<const tab_restore::Group&>(entry).tabs) tabs.push_back(tab.get());
    if (entry.type == tab_restore::Type::WINDOW)
      for (const auto& tab : static_cast<const tab_restore::Window&>(entry).tabs) tabs.push_back(tab.get());
    if (entry.type == tab_restore::Type::SPLIT)
      for (const auto& tab : AsSplit(entry).tabs) tabs.push_back(tab.get());
    return tabs;
  };
  const auto listed = [&](const tab_restore::Entry& entry) {
    Pages addresses;
    for (const auto* tab : tabs_of(entry)) addresses.push_back(Address(*tab));
    return addresses;
  };
  for (const auto type : {tab_restore::Type::GROUP, tab_restore::Type::WINDOW, tab_restore::Type::SPLIT}) {
    base::ScopedTempDir directory;
    CHECK(directory.CreateUniqueTempDir());
    Window window;
    const auto record = [&](History& history) {
      if (type == tab_restore::Type::WINDOW) {
        for (const std::string& url : pages) window.Add(url.c_str());
        history->BrowserClosing(&window);
        history->BrowserClosed(&window);
        window.Clear();
        return;
      }
      if (type == tab_restore::Type::SPLIT) {
        const auto split = split_tabs::SplitTabId::GenerateNew();
        for (const std::string& url : pages) window.Add(url.c_str(), split);
        history.CloseSplit(window, split);
        return;
      }
      const auto group = tab_groups::TabGroupId::GenerateNew();
      std::vector<Page*> added;
      for (const std::string& url : pages) {
        added.push_back(window.Add(url.c_str()));
        window.Group(window.GetTabCount() - 1, group);
      }
      history->CreateHistoricalGroup(&window, group);
      for (Page* page : added) history.Close(window, page);
      history->GroupClosed(group);
    };
    const auto restore = [&](History& history, size_t at) {
      window.restored.clear();
      const SessionID id = tabs_of(history.entry(0)).at(at)->id;
      history->RestoreEntryById(&window, id, ui::mojom::WindowOpenDisposition::kNewForegroundTab);
      CHECK_EQ(window.restored.size(), 1u);
      window.Clear();
    };
    {
      History history(tasks, crypt, &window, directory.GetPath());
      history.Load();
      record(history);
      CHECK_EQ(history->entries().size(), 1u);
      CHECK(history.entry(0).type == type);
      tasks.FastForwardBy(base::Seconds(30));  // The record reaches the file.
      restore(history, 1);
      CHECK(listed(history.entry(0)) == (Pages{pages[0], pages[2], pages[3]}));
    }
    {
      History history(tasks, crypt, &window, directory.GetPath());
      history.Load();
      CHECK(listed(history.entry(0)) == (Pages{pages[0], pages[2], pages[3]}))
          << static_cast<int>(type) << ": restored in the session that recorded it";
      tasks.FastForwardBy(base::Seconds(30));
      restore(history, 0);
    }
    {
      History history(tasks, crypt, &window, directory.GetPath());
      history.Load();
      CHECK(listed(history.entry(0)) == (Pages{pages[2], pages[3]}))
          << static_cast<int>(type) << ": restored in a later session";
      // This session's records reach its file; then, as an earlier build left
      // it, the file is told of a restore and not written anew.
      history->SetClosedTabData({tabs_of(history.entry(0)).at(1)->id}, "written", "1");
      tasks.FastForwardBy(base::Seconds(30));
      history->CreateRestoredEntryCommandForTest(tabs_of(history.entry(0)).at(0)->id);
    }
    {
      History history(tasks, crypt, &window, directory.GetPath());
      history.Load();
      CHECK(listed(history.entry(0)) == Pages{pages[3]}) << static_cast<int>(type) << ": from an earlier build";
      tasks.FastForwardBy(base::Seconds(30));
      history->SetClosedTabData({tabs_of(history.entry(0)).at(0)->id}, crescent::kBackWithGroupKey, "1");
    }
    History history(tasks, crypt, &window, directory.GetPath());
    history.Load();
    CHECK_EQ(history->entries().size(), 1u);
    CHECK(tabs_of(history.entry(0)).at(0)->extra_data.contains(crescent::kBackWithGroupKey))
        << static_cast<int>(type);
  }
  std::cout << "ARCHIVE_RESTORED_ALONE_REMEMBERED_PASS\n";
}

// A split view of three closes with its pages recorded one at a time, in every order. Each page notes the pages its split view has as it closes
// (crescent/archive_keys.h kSplitPagesKey; a page that closes after the others have left is in no split view, and notes none, as in the browser).
// Whichever page is brought back alone, every record left must still name it, or Reopen Closed Tab cannot find it to rejoin the pair
// (crescent/split_rejoin.h SplitLineup, which the browser reads a record's pages by).
void NotesOfThree(base::test::TaskEnvironment& tasks, os_crypt_async::OSCryptAsync* crypt) {
  const std::vector<std::vector<size_t>> orders = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
  int cases = 0;
  for (const auto& order : orders) {
    for (size_t brought_back = 0; brought_back < 3; ++brought_back) {
      base::ScopedTempDir directory;
      CHECK(directory.CreateUniqueTempDir());
      Window window;
      const auto split = split_tabs::SplitTabId::GenerateNew();
      std::vector<std::string> ids;
      std::vector<Page*> pages;
      for (const char* url : {"https://a.test/", "https://b.test/", "https://c.test/"}) {
        ids.push_back(base::Uuid::GenerateRandomV4().AsLowercaseString());
        pages.push_back(window.Add(url, split, {{crescent::kArchiveTabIdentityKey, ids.back()}}));
      }
      const std::string trace = "closed in order " + std::to_string(order[0]) + std::to_string(order[1]) + std::to_string(order[2]) +
                                ", page " + std::to_string(brought_back) + " brought back alone";
      History history(tasks, crypt, &window, directory.GetPath());
      history.Load();
      history->CreateHistoricalSplit(&window, split);
      for (const size_t closing : order) {
        std::vector<std::string> in_split;
        for (Page* page : window.PagesOf(split)) in_split.push_back(ids[std::find(pages.begin(), pages.end(), page) - pages.begin()]);
        std::map<std::string, std::string> note = {{crescent::kArchiveTabIdentityKey, ids[closing]}};
        if (const std::string value = crescent::WriteSplitPages(in_split); !value.empty()) note[crescent::kSplitPagesKey] = value;
        window.SetExtra(window.IndexOf(pages[closing]), note);
        history.Close(window, pages[closing]);
        if (window.PagesOf(split).size() < 2) window.Unsplit();
      }
      // The pages are one record of three, in the split view's order.
      CHECK_EQ(history->entries().size(), 1u) << trace;
      CHECK(history.entry(0).type == tab_restore::Type::SPLIT) << trace;
      const auto& recorded = AsSplit(history.entry(0));
      CHECK_EQ(recorded.tabs.size(), 3u) << trace;
      const auto with_id = std::ranges::find_if(recorded.tabs, [&](const auto& tab) {
        return tab->extra_data.at(crescent::kArchiveTabIdentityKey) == ids[brought_back];
      });
      CHECK(with_id != recorded.tabs.end()) << trace;
      history->RestoreEntryById(&window, (*with_id)->id, ui::mojom::WindowOpenDisposition::kNewForegroundTab);
      // Each record left (of two pages, or of one) names the page that came back.
      for (const auto& entry : history->entries()) {
        std::vector<std::string> record;
        std::vector<std::vector<std::string>> kept;
        std::vector<const tab_restore::Tab*> tabs;
        if (entry->type == tab_restore::Type::TAB) tabs.push_back(static_cast<const tab_restore::Tab*>(entry.get()));
        if (entry->type == tab_restore::Type::SPLIT)
          for (const auto& tab : static_cast<const tab_restore::Split&>(*entry).tabs) tabs.push_back(tab.get());
        for (const auto* tab : tabs) {
          record.push_back(tab->extra_data.at(crescent::kArchiveTabIdentityKey));
          if (const auto note = tab->extra_data.find(crescent::kSplitPagesKey); note != tab->extra_data.end())
            kept.push_back(crescent::ReadSplitPages(note->second));
        }
        const std::vector<std::string> lineup = crescent::SplitLineup(record, kept);
        CHECK(std::ranges::find(lineup, ids[brought_back]) != lineup.end())
            << trace << ": a record of " << record.size() << " page(s) no longer names the page that came back";
      }
      ++cases;
    }
  }
  CHECK_EQ(cases, 18);
  std::cout << "ARCHIVE_SPLIT_NOTES_OF_THREE_PASS " << cases << " cases (every order of closing, every page brought back alone)\n";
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
  // Mock time, so that a case can let the delayed save of the record happen.
  base::test::TaskEnvironment tasks(base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  const std::unique_ptr<os_crypt_async::OSCryptAsync> crypt =
      os_crypt_async::GetTestOSCryptAsyncForTesting(/*is_sync_for_unittests=*/true);
  LastTabBlankHistory(tasks, crypt.get());
  LastTabRecoveredWindow(tasks, crypt.get());
  WriteAndReadBack(tasks, crypt.get());
  RestoreBeforeWritten(tasks, crypt.get());
  RestoreFromWindowBeforeWritten(tasks, crypt.get());
  RefusedClose(tasks, crypt.get());
  RecordedAsClosed(tasks, crypt.get());
  SideBySide(tasks, crypt.get());
  StayedUntold(tasks, crypt.get());
  CameBackWindow(tasks, crypt.get());
  SpaceDeleted(tasks, crypt.get());
  SpaceExported(tasks, crypt.get());
  ExpiredEntries(tasks, crypt.get());
  RestoreAloneIsRemembered(tasks, crypt.get());
  ReadOldRecords(tasks, crypt.get());
  NotesOfThree(tasks, crypt.get());
  // Who the Archive names (archive_keys.h): the mark is written as an attempt to close begins with none under way. Nothing is cleared when an attempt is
  // called off, refused or ignored, so each case below leaves a mark behind and then asks what a later close records.
  {
    const std::string script = "script:cli", other = "agent:other", nobody;
    // A script closes a tab and the close goes no further (its page said no, or nothing closed it): the person's close writes over it.
    crescent::ArchiveClosers tab;
    CHECK(tab.Recorded().empty());
    tab.TabCloses(script, /*joins=*/false);
    CHECK(tab.Recorded() == script);
    tab.TabCloses(nobody, false);
    CHECK(tab.Recorded().empty());
    // The same before the person closes the window.
    tab.TabCloses(script, false);
    tab.WindowCloses(nobody, /*tab_waits=*/false);
    CHECK(tab.Recorded().empty());
    // A script's close of a window is refused; the person closes the tab, wherever it has moved to, or the window.
    crescent::ArchiveClosers window;
    window.WindowCloses(script, false);
    CHECK(window.Recorded() == script);
    window.TabCloses(nobody, false);
    CHECK(window.Recorded().empty());
    window.WindowCloses(script, false);
    window.WindowCloses(nobody, false);
    CHECK(window.Recorded().empty());

    // A request that joins a close already waiting for the page changes nothing, whoever's it is and whatever was waiting.
    crescent::ArchiveClosers joined;
    joined.WindowCloses(nobody, false);
    joined.TabCloses(script, /*joins=*/true);
    CHECK(joined.Recorded().empty());
    joined.WindowCloses(script, false);
    joined.TabCloses(nobody, true);
    CHECK(joined.Recorded() == script);
    joined.TabCloses(script, false);
    joined.TabCloses(other, true);
    CHECK(joined.Recorded() == script);
    // The same of a window: a close asked for while one is under way begins none.
    crescent::ArchiveWindowClose closing;
    CHECK(closing.Begins(nobody, /*under_way=*/false));
    CHECK(!closing.Begins(script, /*under_way=*/true));
    CHECK(closing.actor.empty());
    CHECK(closing.Begins(script, false));
    CHECK(!closing.Begins(nobody, true));
    CHECK(closing.actor == script);

    // A tab that comes into a window is not being closed by anyone: a mark it brought is gone.
    crescent::ArchiveClosers moved;
    moved.TabCloses(script, false);
    moved.EntersWindow(closing.Closing(/*under_way=*/false), /*tab_waits=*/false);
    CHECK(moved.Recorded().empty());
    moved.WindowCloses(script, false);
    moved.EntersWindow(closing.Closing(false), false);
    CHECK(moved.Recorded().empty());
    // Into a window whose close waits, it is part of that close: the window's actor, not one it brought.
    crescent::ArchiveClosers added;
    added.EntersWindow(closing.Closing(/*under_way=*/true), false);
    CHECK(added.Recorded() == script);
    crescent::ArchiveClosers brought;
    brought.TabCloses(other, false);
    brought.EntersWindow(closing.Closing(true), false);
    CHECK(brought.Recorded() == script);
    // A close of its own that still waits for its page goes with it.
    crescent::ArchiveClosers asked;
    asked.TabCloses(other, false);
    asked.EntersWindow(nobody, /*tab_waits=*/true);
    CHECK(asked.Recorded() == other);

    // Two panes of one split view, each closed by its own request: one is declined, the other accepted after its prompt. The accepted one is still the
    // script's (an answered prompt begins no attempt), and the declined one is the person's once the person closes it.
    crescent::ArchiveClosers left, right;
    left.TabCloses(script, false);
    right.TabCloses(script, false);
    CHECK(right.Recorded() == script);
    left.TabCloses(nobody, false);
    CHECK(left.Recorded().empty());
    CHECK(right.Recorded() == script);
    // A tab's own close that still waits for its page keeps its mark through a close of the window, and counts over it.
    crescent::ArchiveClosers waiting;
    waiting.TabCloses(script, false);
    waiting.WindowCloses(nobody, /*tab_waits=*/true);
    CHECK(waiting.Recorded() == script);
    waiting.WindowCloses(other, true);
    CHECK(waiting.Recorded() == script);
    // Until the window's close takes the answer it waited for: the close is the window's from then on.
    waiting.WindowCloses(nobody, true);
    waiting.TabCloseOver();
    CHECK(waiting.Recorded().empty());
    // The person's own close names nobody, and that is a mark too. A script's close of the window, begun while the page is asked and then called off before it
    // reaches the page (a download warning), leaves the answer to the person's close: its record names nobody.
    crescent::ArchiveClosers person;
    person.TabCloses(nobody, false);
    person.WindowCloses(script, /*tab_waits=*/true);
    CHECK(person.Recorded().empty());
    // With no close of the tab noted, the window's mark is the record's.
    crescent::ArchiveClosers unasked;
    unasked.WindowCloses(script, true);
    CHECK(unasked.Recorded() == script);
  }
  return 0;
}
