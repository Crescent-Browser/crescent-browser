// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/subtle_scroll.h"
#include "crescent/tab_use.h"
#include "base/trace_event/trace_event.h"
#include "crescent/archive_elsewhere_text.h"
#include "crescent/archive_policy.h"
#include "crescent/archive_expiry_policy.h"
#include "crescent/archive_expiry_history.h"
#include "crescent/snapshot_cleanup_policy.h"
#include "crescent/snapshot_policy.h"
#include "crescent/snapshot_store.h"
#include "crescent/space_menu.h"
#include "crescent/all_snoozed_policy.h"
#include "crescent/spaces_board_policy.h"
#include "crescent/snoozed_tab_policy.h"
#include "crescent/closing_groups.h"
#include "chrome/common/webui_url_constants.h"
#include "crescent/folder_registry.h"
#include "crescent/library_profile_observer.h"
#include "crescent/profile_handoff.h"
#include "crescent/sidebar_keys.h"
#include "crescent/snooze_icon.h"
#include "crescent/snooze_row_indicator.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "base/timer/timer.h"
#include "base/power_monitor/power_monitor.h"
#include "base/power_monitor/power_observer.h"
#include "crescent/pin_state.h"
#include "ui/accessibility/ax_enums.mojom.h"
#include "ui/color/color_id.h"
#include "ui/views/context_menu_controller.h"
#include "crescent/archive_export.h"
#include "crescent/settings_profile_counts.h"
#include "crescent/space_delete_policy.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/profiles/profile_window.h"
#include "crescent/url_display.h"
#include "crescent/browser_import.h"
#include "crescent/imported_state.h"
#include "crescent/library_controls.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/favicon/favicon_service_factory.h"
#include "components/favicon/core/favicon_service.h"
#include "base/task/cancelable_task_tracker.h"
#include "components/vector_icons/vector_icons.h"
#include "ui/base/models/image_model.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "crescent/workspace_registry.h"
#include "components/prefs/pref_service.h"
#include "base/i18n/rtl.h"
#include "base/i18n/time_formatting.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "components/prefs/pref_change_registrar.h"
#include "ui/events/event.h"
#include "chrome/app/vector_icons/vector_icons.h"
#include "ui/gfx/color_utils.h"
#include "ui/views/style/platform_style.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "crescent/space_icon_policy.h"
#include "crescent/start_page.h"
#include "crescent/command_bar.h"
#include "crescent/workspace_commands.h"
#include "crescent/sidebar_commands.h"
#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/bookmarks/bookmark_model_factory.h"
#include "chrome/browser/sessions/session_restore.h"
#include "components/bookmarks/browser/bookmark_model.h"
#include "components/bookmarks/browser/url_and_title.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/web_contents.h"
#include "base/command_line.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "chrome/browser/sessions/tab_restore_service_factory.h"
#include "chrome/browser/tab_group_sync/tab_group_sync_service_factory.h"
#include "components/saved_tab_groups/public/tab_group_sync_service.h"
#include "components/saved_tab_groups/public/saved_tab_group.h"
#include "components/saved_tab_groups/public/utils.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/browser_live_tab_context.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/saved_tab_groups/saved_tab_group_utils.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "cc/paint/paint_flags.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "ui/gfx/canvas.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/sessions/core/tab_restore_service.h"
#include "components/sessions/core/tab_restore_service_observer.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "crescent/split_rejoin.h"
#include "crescent/window_pins.h"
#include "crescent/split_row.h"
#include "crescent/split_widths.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tabs/public/split_tab_data.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/mojom/dialog_button.mojom.h"
#include "ui/base/mojom/ui_base_types.mojom.h"
#include "ui/base/window_open_disposition.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/events/event_handler.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/window/dialog_delegate.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/focus/focus_manager.h"
namespace crescent {
bool CanUseArchive(BrowserWindowInterface* browser) {
  return browser && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
      !browser->GetProfile()->IsOffTheRecord() && CanUseSpaces(browser) &&
      (chrome::IsCommandEnabled(browser, kCreateSpaceCommand) || chrome::IsCommandEnabled(browser, kRenameSpaceCommand));
}
namespace {
// The time the Archive's 60 days and the snapshot cleanup's 30 are counted against. A test build (not an official one) can run
// it ahead with --crescent-qa-archive-clock-days=N (a whole number of days, -3650 to 3650), to see weeks pass in one run; the
// closing times recorded on entries stay the real ones.
int64_t ArchiveClockMs() {
  int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
#if !defined(OFFICIAL_BUILD)
  static const int64_t days = [] {
    int value = 0;
    const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
    if (command_line && command_line->HasSwitch("crescent-qa-archive-clock-days") &&
        base::StringToInt(command_line->GetSwitchValueASCII("crescent-qa-archive-clock-days"), &value))
      return int64_t{std::clamp(value, -3650, 3650)};
    return int64_t{0};
  }();
  now += days * kMillisecondsPerDay;
#endif
  return now;
}

// The Profile's Archive clock as its preferences hold it (crescent/archive_expiry_policy.h): a number that is missing, wrong
// or out of range reads as none yet, and the clock then starts over at the wall clock.
ArchiveClock ReadArchiveClock(const PrefService* prefs) {
  ArchiveClock clock;
  const base::DictValue& dict = prefs->GetDict(kArchiveClockPref);
  const auto number = [&dict](const char* key) -> int64_t {
    const std::optional<double> value = dict.FindDouble(key);
    return value && *value > 0 && *value < 1e15 ? static_cast<int64_t>(*value) : 0;
  };
  clock.effective_ms = number("effective");
  clock.wall_ms = number("wall");
  return clock;
}

// The time the Archive's 60 days are counted against for this Profile: its own clock, which goes forward only as fast as the
// wall clock is seen to (two days at most between ticks), so that one jump of the wall clock cannot wipe the Archive. `tick`
// steps the clock and saves it; without it the clock is only read (the panel and the export, which must not write). The test
// shift of ArchiveClockMs is applied first, so that --crescent-qa-archive-clock-days still moves "now".
int64_t ArchiveExpiryNowMs(Profile* profile, bool tick) {
  PrefService* prefs = profile ? profile->GetPrefs() : nullptr;
  if (!prefs) return 0;  // nothing is old
  const int64_t wall = ArchiveClockMs();
  ArchiveClock clock = ReadArchiveClock(prefs);
  if (tick) {
    const ArchiveClock next = StepArchiveClock(clock, wall);
    if (next.effective_ms != clock.effective_ms || next.wall_ms != clock.wall_ms) {
      base::DictValue dict;
      dict.Set("effective", static_cast<double>(next.effective_ms));
      dict.Set("wall", static_cast<double>(next.wall_ms));
      prefs->SetDict(kArchiveClockPref, std::move(dict));
    }
    clock = next;
  }
  return ArchiveExpiryNow(clock, wall);
}
struct OpenArchiveState { std::set<std::string> tabs; std::set<base::Uuid> groups; };
OpenArchiveState OpenArchiveIdentities(Profile* profile) {
  OpenArchiveState open;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* candidate) {
    auto* model = candidate->GetTabStripModel();
    if (candidate->GetProfile() == profile && model) {
      auto* context = BrowserLiveTabContext::From(candidate);
      for (auto* tab : *model) {
        open.tabs.insert(TabArchiveIdentity(tab->GetContents()));
        if (context && tab->GetGroup()) {
          const auto saved = context->GetSavedTabGroupIdForGroup(*tab->GetGroup());
          if (saved) open.groups.insert(*saved);
        }
      }
    }
    return true;
  });
  return open;
}
ArchiveSavedGroupState SavedGroupNow(const tab_groups::SavedTabGroup& group) {
  ArchiveSavedGroupState state;
  state.open = group.local_group_id().has_value();
  for (const auto& tab : group.saved_tabs()) {
    state.urls.push_back(tab.url());
    state.ids.push_back(tab.saved_tab_guid().AsLowercaseString());
  }
  return state;
}
ArchiveSavedGroups ArchiveBackingGroups(BrowserWindowInterface* browser, const sessions::tab_restore::Entry& entry) {
  ArchiveSavedGroups backing;
  auto* service = tab_groups::TabGroupSyncServiceFactory::GetForProfile(browser->GetProfile());
  if (!service) return backing;
  std::set<base::Uuid> ids;
  if (entry.type == sessions::tab_restore::GROUP) {
    const auto& group = static_cast<const sessions::tab_restore::Group&>(entry);
    if (group.saved_group_id) ids.insert(*group.saved_group_id);
  }
  for (const auto* tab : ArchiveEntryTabs(entry)) if (tab && tab->saved_group_id) ids.insert(*tab->saved_group_id);
  for (const auto& id : ids) if (const auto group = service->GetGroup(id)) {
    backing.emplace(id, SavedGroupNow(*group));
  }
  return backing;
}
// Marks the closed windows that are back, by the pages open in the Profile.
void MarkWindowsThatCameBack(sessions::TabRestoreService* service, const std::set<std::string>& opened) {
  std::set<SessionID> back;
  for (const auto& entry : service->entries())
    if (!WindowCameBack(*entry) && ClosedWindowIsBack(*entry, opened)) back.insert(entry->id);
  if (!back.empty()) service->SetClosedTabData(back, kWindowCameBackKey, "1");
}
// Gives what Recently Closed holds of Space `from` to Space `into`, once it has been read.
class MoveWhenRead : public sessions::TabRestoreServiceObserver {
 public:
  MoveWhenRead(sessions::TabRestoreService* service, std::string from, std::string into)
      : from_(std::move(from)), into_(std::move(into)) {
    service->AddObserver(this);
  }
  void TabRestoreServiceChanged(sessions::TabRestoreService*) override {}
  void TabRestoreServiceDestroyed(sessions::TabRestoreService* service) override {
    service->RemoveObserver(this);
    delete this;
  }
  void TabRestoreServiceLoaded(sessions::TabRestoreService* service) override {
    service->RemoveObserver(this);
    service->ReplaceTabData(kSpaceIDKey, from_, into_);
    delete this;
  }

 private:
  const std::string from_, into_;
};
// The pages an import brought, never opened, that `taken` picks, as Archive records of Space `into`.
struct ImportedPages {
  std::vector<ArchiveRecord> records;
  std::set<std::string> refused;  // pages it would have given the Archive, whose record the Archive's rules refuse (an address from an older build over its limit)
};
ImportedPages UnopenedImportedPages(Profile* profile, const std::string& into,
                                    base::FunctionRef<bool(const base::DictValue&)> taken) {
  ImportedPages pages;
  const auto& library = profile->GetPrefs()->GetDict(kImportedLibraryPref);
  if (library.empty() || !IsValidImportedLibrary(library)) return pages;
  const auto open = OpenArchiveIdentities(profile).tabs;
  const int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
  for (const auto& value : *library.FindList("nodes")) {
    const auto& node = value.GetDict();
    const auto text = [&node](const char* key) {
      const std::string* found = node.FindString(key);
      return found ? *found : std::string();
    };
    if (!taken(node) || text("kind") != "tab" || text("category") == "bookmark" ||
        node.FindBool("removed").value_or(false) || node.FindBool("materialized").value_or(false) ||
        !node.FindBool("openable").value_or(false) || open.contains(text("id")))
      continue;
    ArchiveRecord record{.id = text("id"), .url = text("url"),
                         .title = text("custom_name").empty() ? text("title") : text("custom_name"),
                         .space = into, .reason = "manual", .closed_ms = now};
    if (ArchiveRecordFromDict(ArchiveRecordToDict(record))) pages.records.push_back(std::move(record));
    else if (!IsBlankImportedPage(record.url)) pages.refused.insert(record.id);
  }
  return pages;
}
// The address a page of a tab goes to the Archive at: a pin's saved one, else the one it shows.
GURL ArchivedAddress(tabs::TabInterface* tab) {
  content::WebContents* contents = tab->GetContents();
  const GURL saved = SavedURL(contents);
  return tab->IsPinned() && saved.is_valid() ? saved : contents->GetVisibleURL();
}
// Whether the Archive can list the page: a web page or a file, or a pin of an internal page, which goes at its saved
// address (crescent/archive_policy.h ArchivableAddress).
bool Listable(tabs::TabInterface* tab) {
  const GURL url = ArchivedAddress(tab);
  return url.SchemeIsHTTPOrHTTPS() || url.SchemeIsFile() || (tab->IsPinned() && IsInternalPinAddress(url));
}
// ... once Recently Closed has been read. It goes with that, or with the history itself.
class MarkWhenRead : public sessions::TabRestoreServiceObserver {
 public:
  MarkWhenRead(sessions::TabRestoreService* service, std::set<std::string> opened) : opened_(std::move(opened)) {
    service->AddObserver(this);
  }
  void TabRestoreServiceChanged(sessions::TabRestoreService*) override {}
  void TabRestoreServiceDestroyed(sessions::TabRestoreService* service) override {
    service->RemoveObserver(this);
    delete this;
  }
  void TabRestoreServiceLoaded(sessions::TabRestoreService* service) override {
    service->RemoveObserver(this);
    MarkWindowsThatCameBack(service, opened_);
    delete this;
  }

 private:
  const std::set<std::string> opened_;
};
// The data of closed pages by the id of the saved tab each was.
using SavedTabData = std::map<std::string, std::map<std::string, std::string>>;
// What follows a saved group's opening, in a task of its own, since a restore of one of its records may be what opened
// it, and is still under way: `back` are marked, and the group's tabs take the names and emoji of the pages they were.
void BringBackWithGroup(base::WeakPtr<Profile> profile, const base::Uuid& group, const std::set<SessionID>& back,
                        const SavedTabData& pages) {
  if (!profile) return;
  if (auto* history = TabRestoreServiceFactory::GetForProfileIfExisting(profile.get()))
    history->SetClosedTabData(back, kBackWithGroupKey, "1");
  auto* groups = tab_groups::TabGroupSyncServiceFactory::GetForProfile(profile.get());
  const auto saved = groups ? groups->GetGroup(group) : std::nullopt;
  if (!saved) return;
  for (const auto& tab : saved->saved_tabs()) {
    const auto data = pages.find(tab.saved_tab_guid().AsLowercaseString());
    if (data == pages.end() || !tab.local_tab_id()) continue;
    if (tabs::TabInterface* local = tabs::TabHandle(*tab.local_tab_id()).Get())
      RestorePageLook(local->GetContents(), data->second);
  }
}
// The closed pages back with the saved tab group `group`, which held `held` when it opened at `opened`.
void MarkPagesBackWithGroup(Profile* profile, sessions::TabRestoreService* service, const base::Uuid& group,
                            const ArchiveSavedGroupState& held, base::Time opened) {
  std::set<SessionID> back = PagesBackWithGroup(service->entries(), group, held, opened);
  if (back.empty()) return;
  SavedTabData pages;
  for (const auto& entry : service->entries())
    for (const auto* tab : ArchiveEntryTabs(*entry))
      if (const auto named = tab->extra_data.find(kSavedTabKey);
          back.contains(tab->id) && named != tab->extra_data.end())
        pages.emplace(named->second, tab->extra_data);
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(&BringBackWithGroup, profile->GetWeakPtr(), group, std::move(back), std::move(pages)));
}
// ... once Recently Closed has been read, as the group was when it opened.
class MarkGroupWhenRead : public sessions::TabRestoreServiceObserver {
 public:
  MarkGroupWhenRead(Profile* profile, sessions::TabRestoreService* service, base::Uuid group,
                    ArchiveSavedGroupState held, base::Time opened)
      : profile_(profile->GetWeakPtr()), group_(std::move(group)), held_(std::move(held)), opened_(opened) {
    service->AddObserver(this);
  }
  void TabRestoreServiceChanged(sessions::TabRestoreService*) override {}
  void TabRestoreServiceDestroyed(sessions::TabRestoreService* service) override {
    service->RemoveObserver(this);
    delete this;
  }
  void TabRestoreServiceLoaded(sessions::TabRestoreService* service) override {
    service->RemoveObserver(this);
    if (profile_) MarkPagesBackWithGroup(profile_.get(), service, group_, held_, opened_);
    delete this;
  }

 private:
  const base::WeakPtr<Profile> profile_;
  const base::Uuid group_;
  const ArchiveSavedGroupState held_;
  const base::Time opened_;
};
// A saved tab group whose close is under way, as it was: which saved tab each tab of the window was.
struct ClosingSavedGroup {
  base::Uuid saved;
  std::vector<std::pair<base::Uuid, int>> tabs;
};
// Kept while a close is under way and no longer (crescent/closing_groups.h).
ClosingGroups<tab_groups::TabGroupId, ClosingSavedGroup>& ClosingSavedGroups() {
  static base::NoDestructor<ClosingGroups<tab_groups::TabGroupId, ClosingSavedGroup>> groups;
  return *groups;
}
// The saved groups being taken up again after a close that stopped.
std::set<base::Uuid>& ReconnectingGroups() {
  static base::NoDestructor<std::set<base::Uuid>> groups;
  return *groups;
}
}  // namespace

bool GroupRestoreAdds(const tab_groups::SavedTabGroup& group, const sessions::tab_restore::Tab& tab) {
  return ComesBackIntoSavedGroup(tab, SavedGroupNow(group));
}


void NoteSavedGroupClosing(BrowserWindowInterface* window, const tab_groups::TabGroupId& group) {
  if (!window || window->GetProfile()->IsOffTheRecord()) return;
  auto* groups = tab_groups::TabGroupSyncServiceFactory::GetForProfile(window->GetProfile());
  const auto saved = groups ? groups->GetGroup(group) : std::nullopt;
  if (!saved) {
    ClosingSavedGroups().Gone(group);
    return;
  }
  ClosingSavedGroup closing{saved->saved_guid(), {}};
  for (const auto& tab : saved->saved_tabs())
    if (const auto local = tab.local_tab_id()) closing.tabs.emplace_back(tab.saved_tab_guid(), *local);
  ClosingSavedGroups().Begin(group, std::move(closing));
}

// The group closed for good or left its window: the note of its close is of no more use (it stays only for a close that stops, KeepStoppedGroup).
void ForgetSavedGroupClosing(const tab_groups::TabGroupId& group) { ClosingSavedGroups().Gone(group); }

// Chromium lets a closing saved group go before it closes its tabs, so that the group keeps them, and would leave a tab
// that stays out of any group, held by the saved one all the same: open twice over. Instead the saved group is taken up
// again: the tabs that closed leave it, as tabs closed on their own do, and it holds those that stay.
bool KeepStoppedGroup(BrowserWindowInterface* window, const tab_groups::TabGroupId& group) {
  auto noted = ClosingSavedGroups().Stopped(group);
  if (!noted || !window) return false;
  const ClosingSavedGroup closing = std::move(*noted);
  TabStripModel* model = window->GetTabStripModel();
  auto* groups = tab_groups::TabGroupSyncServiceFactory::GetForProfile(window->GetProfile());
  if (!groups || !model->group_model() || !model->group_model()->ContainsTabGroup(group)) return false;
  const auto saved = groups->GetGroup(closing.saved);
  // Deleted meanwhile, or open again already.
  if (!saved || saved->local_group_id()) return false;
  std::vector<tabs::TabInterface*> staying;
  for (int i : model->group_model()->GetTabGroup(group)->ListTabs().ToIntVector())
    staying.push_back(model->GetTabAtIndex(i));
  if (staying.empty()) return false;
  model->group_model()->GetTabGroup(group)->SetGroupIsClosing(false);
  // Not an opening that brings closed pages back (NoteSavedGroupOpened).
  ReconnectingGroups().insert(closing.saved);
  using tab_groups::OpeningSource;
  groups->UpdateLocalTabGroupMapping(closing.saved, group, OpeningSource::kUnknown);
  std::set<int> here;
  for (tabs::TabInterface* tab : staying) here.insert(tab->GetHandle().raw_value());
  std::set<int> named;
  for (const auto& [id, local] : closing.tabs) {
    const auto now = groups->GetGroup(closing.saved);
    if (!now || !now->GetTab(id)) continue;
    groups->UpdateLocalTabId(group, id, local);
    if (here.contains(local)) named.insert(local);
    else groups->RemoveTab(group, local);
  }
  // As the window has them: in its order, each at its address; a tab that joined the group meanwhile joins the saved one.
  for (size_t i = 0; i < staying.size(); ++i) {
    content::WebContents* contents = staying[i]->GetContents();
    const int local = staying[i]->GetHandle().raw_value();
    const GURL url = contents->GetVisibleURL();
    const bool kept_as_is = tab_groups::IsURLValidForSavedTabGroups(url);
    if (!named.contains(local)) {
      // At its own address, as upstream saves a tab (CreateSavedTabGroupTabFromWebContents): one saved groups cannot sync is made an unsupported one only when sent. At the new tab
      // page instead, reconnecting would take the tab there (a second "Leave site?").
      groups->AddTab(group, local, contents->GetTitle(), StayingTabAddress(url, chrome::ChromeUINewTabURLAsGURL()), i);
    } else if (kept_as_is) {
      groups->NavigateTab(group, local, url, contents->GetTitle());
    }
    groups->MoveTab(group, local, static_cast<int>(i));
  }
  groups->ConnectLocalTabGroup(closing.saved, group, OpeningSource::kUnknown);
  ReconnectingGroups().erase(closing.saved);
  return true;
}

void NoteSavedGroupOpened(Profile* profile, const base::Uuid& group) {
  if (!profile || profile->IsOffTheRecord() || ReconnectingGroups().contains(group)) return;
  auto* groups = tab_groups::TabGroupSyncServiceFactory::GetForProfile(profile);
  auto* service = TabRestoreServiceFactory::GetForProfile(profile);
  if (!groups || !service) return;
  const auto saved = groups->GetGroup(group);
  if (!saved) return;
  // Read now: the pages may go elsewhere, and the group lose some, before the history is read.
  ArchiveSavedGroupState held = SavedGroupNow(*saved);
  const base::Time opened = base::Time::Now();
  if (service->IsLoaded()) {
    MarkPagesBackWithGroup(profile, service, group, held, opened);
    return;
  }
  new MarkGroupWhenRead(profile, service, group, std::move(held), opened);  // owns itself
  service->LoadTabsFromLastSession();
}

bool ArchiveIsUsable(BrowserWindowInterface* window) {
  return window && CanUseArchive(window) && TabRestoreServiceFactory::GetForProfile(window->GetProfile()) != nullptr;
}

void NoteArchivedFrom(Profile* profile, const std::string& identity, const std::string& from) {
  auto* service = profile && !profile->IsOffTheRecord() ? TabRestoreServiceFactory::GetForProfile(profile) : nullptr;
  if (!service || identity.empty()) return;
  for (const auto& entry : service->entries()) {  // (the newest first)
    for (const auto* tab : ArchiveEntryTabs(*entry)) {
      const auto id = tab->extra_data.find(kArchiveTabIdentityKey);
      if (id == tab->extra_data.end() || id->second != identity) continue;
      service->SetClosedTabData({tab->id}, kArchivedFromKey, from);
      return;
    }
  }
}

size_t TabsNotArchivable(const std::vector<base::WeakPtr<content::WebContents>>& tabs) {
  size_t count = 0;
  for (const auto& contents : tabs) {
    if (!contents) continue;
    auto* tab = tabs::TabInterface::MaybeGetFromContents(contents.get());
    if (!tab) {
      ++count;
      continue;
    }
    // The Archive's own predicate (Listable) decides what it records; whatever it would skip and that shows something blocks the deletion. "Shows nothing" is told by what the tab holds: a loaded tab by its
    // history and committed document (IsSpaceFiller), a tab that has not loaded (restored and never selected: no committed frame URL) by the controller's saved last entry, never by the address it would show.
    content::WebContents* page = tab->GetContents();
    auto& controller = page->GetController();
    const GURL& committed = page->GetPrimaryMainFrame()->GetLastCommittedURL();
    const size_t entries = static_cast<size_t>(controller.GetEntryCount());
    bool blank, filler = false;
    if (!committed.is_empty()) {
      filler = IsSpaceFiller(tab);
      blank = committed.IsAboutBlank() && !controller.GetPendingEntry();
    } else {
      const content::NavigationEntry* saved = controller.GetLastCommittedEntry();
      blank = UnloadedPageShowsNothing(saved != nullptr, saved && (saved->GetURL().is_empty() || saved->GetURL().IsAboutBlank()), controller.GetPendingEntry() != nullptr);
    }
    if (!Listable(tab) && !PageShowsNothing(filler, tab->IsPinned(), tab->IsSplit(), entries, blank)) ++count;
  }
  return count;
}

std::vector<base::WeakPtr<content::WebContents>> CloseTabsIntoArchive(
    BrowserWindowInterface* window, const std::vector<base::WeakPtr<content::WebContents>>& tabs,
    const std::string& into, removals::Why why) {
  if (!window || !CanUseArchive(window)) return tabs;
  Profile* profile = window->GetProfile();
  auto* service = TabRestoreServiceFactory::GetForProfile(profile);
  if (!service) return tabs;
  // A page goes to the Archive once, whichever windows show it (a pin's copies): a loaded copy stands for it.
  std::vector<base::WeakPtr<content::WebContents>> sorted = tabs;
  std::stable_partition(sorted.begin(), sorted.end(), [](const base::WeakPtr<content::WebContents>& contents) {
    return contents && !IsStashed(contents.get()) && !contents->WasDiscarded() &&
           !contents->GetController().NeedsReload();
  });
  // And a split view before a loose copy of one of its pages (a pin another window shows alone), which would otherwise
  // take that page out of the split view's record.
  std::stable_partition(sorted.begin(), sorted.end(), [](const base::WeakPtr<content::WebContents>& contents) {
    auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents.get()) : nullptr;
    return tab && tab->IsSplit();
  });
  std::set<std::string> taken;
  // The rows to record, each a tab or a split view's pages, and what closes without a record.
  std::vector<std::vector<base::WeakPtr<tabs::TabInterface>>> rows;
  std::vector<base::WeakPtr<content::WebContents>> rest;
  std::set<tabs::TabInterface*> seen;
  for (const auto& contents : sorted) {
    auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents.get()) : nullptr;
    if (!tab || seen.contains(tab) || !tab->GetBrowserWindowInterface()) continue;
    TabStripModel* model = tab->GetBrowserWindowInterface()->GetTabStripModel();
    std::vector<tabs::TabInterface*> pages{tab};
    if (const auto split = tab->GetSplit()) pages = model->GetSplitData(*split)->ListTabs();
    for (tabs::TabInterface* page : pages) seen.insert(page);
    // A split view is recorded as one when none of its pages is recorded yet and one of them can be listed.
    const bool together = pages.size() > 1 && std::ranges::none_of(pages, [&taken](tabs::TabInterface* page) {
                            return taken.contains(TabArchiveIdentity(page->GetContents()));
                          }) && std::ranges::any_of(pages, &Listable);
    std::vector<base::WeakPtr<tabs::TabInterface>> row;
    for (tabs::TabInterface* page : pages) {
      const std::string identity = TabArchiveIdentity(page->GetContents());
      if (together) {
        taken.insert(identity);
        row.push_back(page->GetWeakPtr());
      } else if (Listable(page) && taken.insert(identity).second) {
        rows.push_back({page->GetWeakPtr()});
      } else {
        rest.push_back(page->GetContents()->GetWeakPtr());
      }
    }
    if (together) rows.push_back(std::move(row));
  }
  const base::WeakPtr<BrowserWindowInterface> asking = window->GetWeakPtr();
  for (const auto& row : rows) {
    const auto here = [&row] {
      std::vector<tabs::TabInterface*> pages;
      for (const auto& page : row)
        if (page && page->GetBrowserWindowInterface() &&
            page->GetBrowserWindowInterface()->GetTabStripModel()->GetIndexOfTab(page.get()) != TabStripModel::kNoTab)
          pages.push_back(page.get());
      return pages;
    };
    std::vector<tabs::TabInterface*> pages = here();
    if (pages.empty()) continue;
    BrowserWindowInterface* browser = pages.front()->GetBrowserWindowInterface();
    TabStripModel* model = browser->GetTabStripModel();
    // A pin is recorded at its saved address and is no pin any more (as in crescent/split_close.cc).
    if (pages.front()->IsPinned()) {
      const ScopedPinReason reason(why);  // (every pane of a split view, and the reports that follow, are unpinned for this reason)
      for (tabs::TabInterface* page : pages) ArchiveAtSavedURL(page->GetContents());
      if (const auto split = pages.front()->GetSplit(); split && pages.size() > 1) {
        model->UnpinSplit(*split);
      } else {
        for (const auto& page : row)
          if (page && page->IsPinned()) model->SetTabPinned(model->GetIndexOfTab(page.get()), false);
      }
      for (tabs::TabInterface* page : here())
        if (!page->IsPinned()) ForgetRetainedPin(profile, TabArchiveIdentity(page->GetContents()), why);
    }
    // Its record is of the Space that stays; so is the page, should it ask to be kept.
    for (tabs::TabInterface* page : here()) SetTabSpace(page->GetContents(), into);
    pages = here();
    if (pages.empty()) continue;
    if (pages.size() > 1 && pages.front()->GetSplit() && model->ContainsSplit(*pages.front()->GetSplit())) {
      const split_tabs::SplitTabId split = *pages.front()->GetSplit();
      // (The record reads the addresses now, so none keeps one for a later close.)
      service->CreateHistoricalSplit(BrowserLiveTabContext::From(browser), split);
      model->CloseTabsAsOne(pages);
      for (const auto& page : row)
        if (page) ForgetArchiveAddress(page->GetContents());
    } else {
      for (const auto& page : row) {
        if (!page) continue;
        const int index = model->GetIndexOfTab(page.get());
        if (index != TabStripModel::kNoTab)
          model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
      }
    }
    if (!asking) break;
  }
  return rest;
}

std::set<std::string> MoveArchiveOfSpace(Profile* profile, const std::string& from, const std::string& into, bool take_unopened) {
  std::set<std::string> kept;
  // `from` == `into`: nothing moves, but with `take_unopened` the pages an import never opened are listed in the Archive under the Space's own id (Delete Space on a Profile's last Space: the Archive stays in its Profile).
  if (!profile || profile->IsOffTheRecord() || (from == into && !take_unopened)) return kept;
  auto* prefs = profile->GetPrefs();
  const auto* preference = prefs->FindPreference(kImportedArchivePref);
  // The pages an import brought to the Space that were never opened: the import forgets them with it, once the Archive holds them.
  // (An export keeps them as the Space's imported pages in the Space it goes into: take_unopened is false.)
  const auto left = take_unopened ? UnopenedImportedPages(profile, into, [&from](const base::DictValue& node) {
    const std::string* space = node.FindString("space_id");
    return space && *space == from;
  }) : ImportedPages{};
  kept = left.refused;
  if (preference && preference->IsUserModifiable()) {
    auto records = ParseArchiveList(&prefs->GetList(kImportedArchivePref));
    RepointArchiveRecords(records, from, into);
    const auto merged = MergeArchive(std::move(records), left.records);
    prefs->SetList(kImportedArchivePref, ArchiveListToValue(merged));
    for (const ArchiveRecord& page : left.records)
      if (!std::ranges::any_of(merged, [&page](const ArchiveRecord& held) { return held.id == page.id; })) kept.insert(page.id);
  } else {
    // A managed Archive takes nothing.
    for (const ArchiveRecord& page : left.records) kept.insert(page.id);
  }
  if (from == into) return kept;
  auto* service = TabRestoreServiceFactory::GetForProfile(profile);
  if (!service) return kept;
  service->ReplaceTabData(kSpaceIDKey, from, into);
  if (!service->IsLoaded()) {
    new MoveWhenRead(service, from, into);  // owns itself
    service->LoadTabsFromLastSession();
  }
  return kept;
}

std::set<std::string> ArchiveImportedPages(Profile* profile, const std::set<std::string>& ids,
                                           const std::string& space) {
  std::set<std::string> written;
  if (!profile || profile->IsOffTheRecord() || ids.empty()) return written;
  auto* prefs = profile->GetPrefs();
  const auto* preference = prefs->FindPreference(kImportedArchivePref);
  if (!preference || !preference->IsUserModifiable()) return written;
  const auto pages = UnopenedImportedPages(profile, space, [&ids](const base::DictValue& node) {
    const std::string* id = node.FindString("id");
    return id && ids.contains(*id);
  });
  if (pages.records.empty()) return written;
  const auto merged = MergeArchive(ParseArchiveList(&prefs->GetList(kImportedArchivePref)), pages.records);
  prefs->SetList(kImportedArchivePref, ArchiveListToValue(merged));
  // Only what the list now holds is written: the caller forgets an import record only for those.
  for (const ArchiveRecord& page : pages.records)
    if (std::ranges::any_of(merged, [&page](const ArchiveRecord& kept) { return kept.id == page.id; }))
      written.insert(page.id);
  return written;
}

void PopulateSavedTab(TabStripModel* model, int index, std::map<std::string, std::string>* data) {
  if (!model || !model->ContainsIndex(index)) return;
  const auto group = model->GetTabGroupForTab(index);
  auto* groups = group ? tab_groups::TabGroupSyncServiceFactory::GetForProfile(model->profile()) : nullptr;
  const auto saved = groups ? groups->GetGroup(*group) : std::nullopt;
  if (!saved) return;
  const int handle = model->GetTabAtIndex(index)->GetHandle().raw_value();
  for (const auto& tab : saved->saved_tabs()) {
    if (tab.local_tab_id() != handle) continue;
    (*data)[kSavedTabKey] = tab.saved_tab_guid().AsLowercaseString();
    return;
  }
}

void PopulateSplitPages(TabStripModel* model, int index, std::map<std::string, std::string>* data) {
  if (!model || !model->ContainsIndex(index)) return;
  const auto split = model->GetTabAtIndex(index)->GetSplit();
  if (!split) return;
  std::vector<std::string> pages;
  for (tabs::TabInterface* tab : model->GetSplitData(*split)->ListTabs())
    pages.push_back(TabArchiveIdentity(tab->GetContents()));
  if (const std::string value = WriteSplitPages(pages); !value.empty()) (*data)[kSplitPagesKey] = value;
  // Its layout too, kept by each page: Chromium's own record of it goes when one page of a split view of two is brought
  // back alone (RejoinSplit reads it when the page left over is reopened).
  if (const auto* visual = model->GetSplitData(*split)->visual_data()) {
    const std::string layout = WriteSplitLayout(
        {.stacked = visual->split_layout() == split_tabs::SplitTabLayout::kStacked, .ratio = visual->split_ratio()});
    if (!layout.empty()) (*data)[kSplitLayoutKey] = layout;
  }
}

void NoteRestoredWindows(Profile* profile) {
  if (!profile || profile->IsOffTheRecord()) return;
  auto* service = TabRestoreServiceFactory::GetForProfile(profile);
  if (!service) return;
  // Every page open in the Profile, in session restore's windows or any other. Read now: what the person closes
  // next must not count. (A window closed before the history has been read can still be marked: its pages are in
  // this list.)
  std::set<std::string> opened = OpenArchiveIdentities(profile).tabs;
  if (opened.empty()) return;
  if (service->IsLoaded()) {
    MarkWindowsThatCameBack(service, opened);
    return;
  }
  new MarkWhenRead(service, std::move(opened));  // owns itself
  service->LoadTabsFromLastSession();
}

const char16_t* ArchiveOthersTitle(BrowserWindowInterface* window, tabs::TabInterface* context, bool others,
                                   bool vertical_tabs) {
  if (!context || !CanUseArchive(window)) return nullptr;
  TabStripModel* model = window->GetTabStripModel();
  std::vector<TakenTab> taken;
  std::map<tab_groups::TabGroupId, int> groups;
  for (const tabs::TabHandle handle : model->GetTabsClosedByCommand(
           context->GetHandle(),
           others ? TabStripModel::CommandCloseOtherTabs : TabStripModel::CommandCloseTabsToRight)) {
    tabs::TabInterface* tab = handle.Get();
    if (!tab) continue;
    TakenTab one;
    const GURL& url = tab->GetContents()->GetLastCommittedURL();
    one.listable = url.SchemeIsHTTPOrHTTPS() || url.SchemeIsFile();
    if (const auto group = tab->GetGroup()) {
      one.group = groups.try_emplace(*group, static_cast<int>(groups.size()) + 1).first->second;
      one.group_size = model->group_model()->GetTabGroup(*group)->tab_count();
    }
    taken.push_back(one);
  }
  if (!CloseOthersArchives(/*has_archive=*/true, taken)) return nullptr;
  return ArchiveOthersWords(CloseOthersKind(others, vertical_tabs, base::i18n::IsRTL()));
}

// Whether the Archive's closed tabs have been read (Recently Closed loads its file when first asked): false while
// they are still loading, so an export doesn't silently leave them out; true when the Profile has no Archive.
bool ArchiveReady(BrowserWindowInterface* browser) {
  if (!CanUseArchive(browser)) return true;
  auto* service = TabRestoreServiceFactory::GetForProfile(browser->GetProfile());
  if (!service || service->IsLoaded()) return true;
  service->LoadTabsFromLastSession();
  return false;
}

std::vector<ArchiveRecord> ArchiveRecords(BrowserWindowInterface* browser) {
  std::vector<ArchiveRecord> records;
  if (!CanUseArchive(browser)) return records;
  Profile* profile = browser->GetProfile();
  auto* prefs = profile->GetPrefs();
  const auto& registry = prefs->GetDict(kWorkspaceRegistryPref);
  const auto open = OpenArchiveIdentities(browser->GetProfile());
  auto* service = TabRestoreServiceFactory::GetForProfileIfExisting(profile);
  // What the panel lists: an entry past its 60 days is not (it goes at the next tick), and so is not exported.
  const int64_t now_ms = ArchiveExpiryNowMs(profile, false);
  if (service && service->IsLoaded()) {
    for (const auto& entry : service->entries()) {
      if (IsArchiveEntryExpired(entry->timestamp.is_null() ? 0 : entry->timestamp.InMillisecondsSinceUnixEpoch(), now_ms)) continue;
      const auto tabs = ArchiveEntryTabs(*entry);
      if (tabs.empty() || !tabs.front()) continue;
      const auto space = tabs.front()->extra_data.find(kSpaceIDKey);
      if (space == tabs.front()->extra_data.end() || !HasSpaceID(registry, space->second)) continue;
      const auto reason = EntryArchiveReason(*entry);
      // What the panel would offer to restore, and no more.
      for (const auto* tab : ArchiveOfferedPages(*entry, kSpaceIDKey, space->second, open.tabs, open.groups,
                                                 ArchiveBackingGroups(browser, *entry))) {
        const auto& nav = tab->navigations[tab->normalized_navigation_index()];
        ArchiveRecord record;
        record.id = tab->extra_data.at(kArchiveTabIdentityKey);
        record.url = DisplaySpec(nav.virtual_url());
        // Its own name, where the person gave it one, as the panel lists it.
        const std::u16string name =
            ArchivedPageName(*tab, [prefs](const std::string& id, const std::string& value) {
              return IsImportTitleName(prefs->GetDict(kImportedLibraryPref), id, value);
            });
        record.title = base::UTF16ToUTF8(name.empty() ? nav.title() : name);
        record.space = space->second;
        record.reason = reason == ArchiveReason::kAutomatic ? "auto" : reason == ArchiveReason::kManual ? "manual" : "";
        record.closed_ms = entry->timestamp.is_null() ? 0 : entry->timestamp.InMillisecondsSinceUnixEpoch();
        records.push_back(std::move(record));
      }
    }
  }
  // An import's pages, until they are restored.
  std::vector<ArchiveRecord> imported;
  for (auto& record : ParseArchiveList(&prefs->GetList(kImportedArchivePref)))
    if (HasSpaceID(registry, record.space) && !open.tabs.contains(record.id) && !IsArchiveEntryExpired(record.closed_ms, now_ms))
      imported.push_back(std::move(record));
  // Only records the export format accepts (a title or address the format
  // refuses would otherwise be written and then dropped on import).
  std::erase_if(records, [](const ArchiveRecord& record) {
    return !ArchiveRecordFromDict(ArchiveRecordToDict(record));
  });
  return MergeArchive(std::move(records), imported);
}

namespace {
// Archived Tabs puts a page back without leaving the list: its tab goes to the end of its Space's Today, and the Space and the page in front stay. What opens a page all the same (a
// saved tab group, which opens with its first page in front) is undone by this, when it goes.
class FrontStays {
 public:
  explicit FrontStays(BrowserWindowInterface* window) : window_(window->GetWeakPtr()) {
    if (tabs::TabInterface* front = window->GetTabStripModel()->GetActiveTab()) front_ = front->GetWeakPtr();
  }
  ~FrontStays() {
    if (!window_) return;
    TabStripModel* model = window_->GetTabStripModel();
    if (front_ && model->GetActiveTab() != front_.get())
      if (const int at = model->GetIndexOfTab(front_.get()); at != TabStripModel::kNoTab) model->ActivateTabAt(at);
    if (window_) RefreshSpaces(window_.get());
  }

 private:
  const base::WeakPtr<BrowserWindowInterface> window_;
  base::WeakPtr<tabs::TabInterface> front_;
};

// The record's page, in its Space, as a new tab; the record goes (the page is
// open now, and closing it archives it again). `in_front`: the Library closes and
// the page is shown (Reopen Closed Tab); else the list stays (FrontStays).
void RestoreImportedArchive(base::WeakPtr<BrowserWindowInterface> window, std::string id, bool in_front) {
  if (!window || !CanUseArchive(window.get())) return;
  auto* prefs = window->GetProfile()->GetPrefs();
  const auto* preference = prefs->FindPreference(kImportedArchivePref);
  if (!preference || !preference->IsUserModifiable()) return;
  auto records = ParseArchiveList(&prefs->GetList(kImportedArchivePref));
  const auto found = std::ranges::find(records, id, &ArchiveRecord::id);
  if (found == records.end()) return;
  const ArchiveRecord record = *found;
  if (!HasSpaceID(prefs->GetDict(kWorkspaceRegistryPref), record.space) ||
      OpenArchiveIdentities(window->GetProfile()).tabs.contains(record.id)) {
    return;
  }
  std::optional<FrontStays> front;
  if (in_front) {
    if (ActiveSpace(window.get()) != record.space && !SwitchSpace(window.get(), record.space)) return;
    if (!window) return;
    CloseLibrary(window.get());
  } else {
    front.emplace(window.get());
  }
  // Before navigating: navigation observers can replace the Profile's prefs.
  RemoveArchiveRecord(records, record.id);
  prefs->SetList(kImportedArchivePref, ArchiveListToValue(records));
  NavigateParams params(window.get(), GURL(record.url), ui::PAGE_TRANSITION_AUTO_BOOKMARK);
  params.disposition = in_front ? WindowOpenDisposition::kNewForegroundTab : WindowOpenDisposition::kNewBackgroundTab;
  if (!in_front) {
    params.tabstrip_index = window->GetTabStripModel()->count();
    params.tabstrip_add_types = AddTabTypes::ADD_FORCE_INDEX;
  }
  Navigate(&params);
  if (!params.navigated_or_inserted_contents) {
    // Nothing opened: the record goes back, not lost (from whatever the list is now).
    auto* now = Profile::FromBrowserContext(window ? window->GetProfile() : nullptr);
    auto* now_prefs = now ? now->GetPrefs() : prefs;
    const auto current = ParseArchiveList(&now_prefs->GetList(kImportedArchivePref));
    now_prefs->SetList(kImportedArchivePref, ArchiveListToValue(MergeArchive(current, {record})));
    return;
  }
  if (!window) return;
  RestoreStash(params.navigated_or_inserted_contents.get(),
               {{kArchiveTabIdentityKey, record.id}, {kSpaceIDKey, record.space}});
  SetTabSpace(params.navigated_or_inserted_contents.get(), record.space);
  NoteTabTakenBack(params.navigated_or_inserted_contents.get());
  RefreshSpaces(window.get());
}
void RestoreArchived(base::WeakPtr<BrowserWindowInterface> window, std::string space, SessionID id) {
  if (!window || !CanUseArchive(window.get())) return;
  auto* service = TabRestoreServiceFactory::GetForProfile(window->GetProfile());
  auto* context = BrowserLiveTabContext::From(window.get());
  if (!service || !context || !service->IsLoaded()) return;
  const auto open = OpenArchiveIdentities(window->GetProfile());
  for (const auto& entry : service->entries()) if (entry->id == id) {
    if (!IsRestorableArchiveEntry(*entry, kSpaceIDKey, space, open.tabs, open.groups, ArchiveBackingGroups(window.get(), *entry))) return;
    const auto& registry = window->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref);
    if (!HasSpaceID(registry, space)) return;
    const FrontStays front(window.get());
    service->RestoreEntryById(context, id, WindowOpenDisposition::kNewBackgroundTab);
    return;
  }
}
// A page its closed saved tab group holds for its record (PagesBackWithGroup)
// comes back by opening that group, which is the page's place: a restore from
// the history would put a second copy in it. Opening marks it as back, with the
// others the group holds.
void OpenGroupHolding(BrowserWindowInterface* window, const sessions::tab_restore::Tab& page, const std::string& space) {
  const auto group = tab_groups::SavedTabGroupUtils::OpenSavedTabGroup(window, *page.saved_group_id,
                                                                       tab_groups::OpeningSource::kOpenedFromTabRestore);
  TabStripModel* model = window->GetTabStripModel();
  if (!group || !model->group_model()->ContainsTabGroup(*group)) return;
  for (int i : model->group_model()->GetTabGroup(*group)->ListTabs().ToIntVector()) {
    SetTabSpace(model->GetWebContentsAt(i), space);
  }
}
// One page of an entry, brought back alone: the others stay in the entry (a
// split view's still a split view while more than one is left).
void RestoreArchivedPage(base::WeakPtr<BrowserWindowInterface> window, std::string space, SessionID entry_id,
                         SessionID page) {
  if (!window || !CanUseArchive(window.get())) return;
  auto* service = TabRestoreServiceFactory::GetForProfile(window->GetProfile());
  auto* context = BrowserLiveTabContext::From(window.get());
  if (!service || !context || !service->IsLoaded()) return;
  const auto open = OpenArchiveIdentities(window->GetProfile());
  for (const auto& entry : service->entries()) if (entry->id == entry_id) {
    const auto backing = ArchiveBackingGroups(window.get(), *entry);
    const auto pages = ListedArchivePages(*entry, kSpaceIDKey, space, open.tabs, open.groups, backing);
    const auto found = std::ranges::find_if(pages, [page](const auto* tab) { return tab->id == page; });
    if (found == pages.end()) return;
    const auto& registry = window->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref);
    if (!HasSpaceID(registry, space)) return;
    const FrontStays front(window.get());
    bool held = false;
    if (const auto& saved = (*found)->saved_group_id) {
      const auto group = backing.find(*saved);
      held = group != backing.end() && !group->second.open &&
             PagesBackWithGroup(service->entries(), *saved, group->second, base::Time::Now()).contains(page);
    }
    if (held) {
      OpenGroupHolding(window.get(), **found, space);
    } else {
      service->RestoreEntryById(context, page, WindowOpenDisposition::kNewBackgroundTab);
    }
    return;
  }
}
// The imported page of `space` archived last, among those not open.
std::optional<ArchiveRecord> NewestImportedPage(BrowserWindowInterface* window, const std::string& space,
                                                const std::set<std::string>& open_tabs) {
  std::optional<ArchiveRecord> newest;
  const auto* prefs = window->GetProfile()->GetPrefs();
  const auto* preference = prefs->FindPreference(kImportedArchivePref);
  if (!preference || !preference->IsUserModifiable()) return newest;
  for (auto& record : ParseArchiveList(&prefs->GetList(kImportedArchivePref))) {
    if (record.space != space || open_tabs.contains(record.id)) continue;
    if (!newest || record.closed_ms > newest->closed_ms) newest = std::move(record);
  }
  return newest;
}
// ------------------------------------------- a split view that is partly open --
struct OpenSplitPage {
  RejoinOpenPage facts;
  int place = 0;  // In the tab strip of its window.
};
tabs::TabInterface* TabWithIdentity(TabStripModel* model, const std::string& identity) {
  for (tabs::TabInterface* tab : *model)
    if (TabArchiveIdentity(tab->GetContents()) == identity) return tab;
  return nullptr;
}
// The open pages among `lineup`, by identity, as `browser`, which shows `space`, sees them.
std::map<std::string, OpenSplitPage> OpenSplitPages(BrowserWindowInterface* browser, const std::string& space,
                                                    const std::vector<std::string>& lineup) {
  std::map<std::string, OpenSplitPage> open;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    TabStripModel* model = window->GetTabStripModel();
    if (window->GetProfile() != browser->GetProfile() || !model) return true;
    for (const std::string& identity : lineup) {
      tabs::TabInterface* tab = TabWithIdentity(model, identity);
      // A pin another window shows too is one open page: the one here counts.
      if (!tab || (open.contains(identity) && window != browser)) continue;
      OpenSplitPage page;
      page.place = model->GetIndexOfTab(tab);
      page.facts.here = window == browser && !tab->IsPinned() && SpaceForTab(browser, tab) == space;
      if (const auto split = tab->GetSplit()) {
        page.facts.split = split->ToString();
        page.facts.split_size = model->GetSplitData(*split)->ListTabs().size();
      }
      open[identity] = page;
    }
    return true;
  });
  return open;
}
// Puts the pages `order` of `browser` into one split view, in that order, where the page `anchor` of them stands.
void MakeSplitAgain(BrowserWindowInterface* browser, const std::vector<std::string>& order, size_t anchor,
                    split_tabs::SplitTabVisualData visual) {
  TabStripModel* model = browser->GetTabStripModel();
  const auto index = [&](size_t i) {
    tabs::TabInterface* tab = TabWithIdentity(model, order[i]);
    return tab ? model->GetIndexOfTab(tab) : TabStripModel::kNoTab;
  };
  for (size_t i = 0; i < order.size(); ++i) {
    const int at = index(i);
    if (at == TabStripModel::kNoTab || model->IsTabPinned(at) || model->GetTabAtIndex(at)->IsSplit()) return;
  }
  // Side by side, each beside the one that follows or goes before it.
  for (size_t i = anchor; i-- > 0;) {
    const int from = index(i), next = index(i + 1);
    model->MoveWebContentsAt(from, from < next ? next - 1 : next, /*select_after_move=*/false);
  }
  for (size_t i = anchor + 1; i < order.size(); ++i) {
    const int from = index(i), before = index(i - 1);
    model->MoveWebContentsAt(from, from < before ? before : before + 1, /*select_after_move=*/false);
  }
  // The anchor leads: the split view takes its tab group.
  std::vector<int> indices{index(anchor)};
  for (size_t i = 0; i < order.size(); ++i) {
    const int at = index(i);
    if (at == TabStripModel::kNoTab || model->GetTabAtIndex(at)->IsSplit()) return;
    if (i != anchor) indices.push_back(at);
  }
  model->AddToNewSplit(indices, visual, split_tabs::SplitTabCreatedSource::kTabContextMenu);
}
// Reopen Closed Tab on a split view of which pages are open (crescent/split_rejoin.h): brings back the pages `entry`
// records that are not, into that split view where the open pages can take them, else as one of their own. False,
// doing nothing, when the entry comes back as it is: nothing of its split view is open, or it comes back whole to the
// same end.
bool RejoinSplit(BrowserWindowInterface* browser, sessions::TabRestoreService* service,
                 const sessions::tab_restore::Entry& entry, const std::string& space,
                 const std::set<std::string>& open_tabs) {
  using namespace sessions::tab_restore;
  if (entry.type != TAB && entry.type != SPLIT) return false;
  std::vector<std::string> record;
  std::vector<std::vector<std::string>> kept;
  // The pages to bring back, and the id each is restored by.
  std::vector<std::pair<std::string, SessionID>> missing;
  std::set<SessionID> records{entry.id};
  std::optional<split_tabs::SplitTabVisualData> recorded_visual;
  if (entry.type == SPLIT) recorded_visual = static_cast<const Split&>(entry).visual_data;
  for (const Tab* tab : ArchiveEntryTabs(entry)) {
    const auto identity = tab->extra_data.find(kArchiveTabIdentityKey);
    if (identity == tab->extra_data.end()) return false;
    record.push_back(identity->second);
    const auto split_pages = tab->extra_data.find(kSplitPagesKey);
    if (split_pages != tab->extra_data.end()) kept.push_back(ReadSplitPages(split_pages->second));
    if (!recorded_visual) recorded_visual = tab->split_visual_data;
    // A page left over when the others were restored alone has no layout of Chromium's: its own note of it.
    if (!recorded_visual) {
      const auto layout = tab->extra_data.find(kSplitLayoutKey);
      if (const auto mark = layout != tab->extra_data.end() ? ReadSplitLayout(layout->second) : std::nullopt) {
        recorded_visual = split_tabs::SplitTabVisualData(
            mark->stacked ? split_tabs::SplitTabLayout::kStacked : split_tabs::SplitTabLayout::kSideBySide, mark->ratio);
      }
    }
    records.insert(tab->id);
    if (!open_tabs.contains(identity->second) && !IsBackWithGroup(*tab))
      missing.emplace_back(identity->second, entry.type == TAB ? entry.id : tab->id);
  }
  const std::vector<std::string> lineup = SplitLineup(record, kept);
  if (lineup.empty() || missing.empty()) return false;
  const auto open = OpenSplitPages(browser, space, lineup);
  std::vector<RejoinOpenPage> facts;
  std::vector<std::pair<int, std::string>> standing;
  for (const auto& [identity, page] : open) {
    facts.push_back(page.facts);
    standing.emplace_back(page.place, identity);
  }
  const RejoinAnswer answer = RejoinAnswerFor(facts);
  // With every page of the record to come back and none to join, the record itself does that.
  if (answer == RejoinAnswer::kNone || (answer == RejoinAnswer::kOwnSplit && missing.size() == record.size()))
    return false;
  std::sort(standing.begin(), standing.end());

  const base::WeakPtr<BrowserWindowInterface> window = browser->GetWeakPtr();
  std::set<std::string> back;
  for (const auto& [identity, id] : missing) {
    if (!window) return true;
    auto* context = BrowserLiveTabContext::From(window.get());
    if (!context) return true;
    // (A page restored from a record changes it: nothing of `entry` is read from here on.)
    service->RestoreEntryById(context, id, WindowOpenDisposition::kNewForegroundTab);
    if (window && TabWithIdentity(window->GetTabStripModel(), identity)) back.insert(identity);
  }
  if (!window || back.empty()) return true;
  // Nothing of a record whose pages are all open now stays behind, to be listed or brought back a second time.
  const std::set<std::string> now = OpenArchiveIdentities(window->GetProfile()).tabs;
  if (std::ranges::all_of(record, [&now](const std::string& page) { return now.contains(page); }))
    for (const SessionID id : records) service->RemoveEntryById(id);

  TabStripModel* model = window->GetTabStripModel();
  std::vector<std::string> order;
  if (answer == RejoinAnswer::kJoin) {
    for (const auto& [place, identity] : standing) order.push_back(identity);
    // Still as they were: restoring pages runs observers that can move or close one.
    const auto still = OpenSplitPages(window.get(), space, order);
    std::vector<RejoinOpenPage> again;
    for (const auto& [identity, page] : still) again.push_back(page.facts);
    if (again.size() != order.size() || RejoinAnswerFor(again) != RejoinAnswer::kJoin) order.clear();
  }
  const std::string anchor_page = order.empty() ? std::string() : order.front();
  order = RejoinedOrder(std::move(order), lineup, back);
  if (order.size() > 1) {
    split_tabs::SplitTabVisualData visual = recorded_visual.value_or(split_tabs::SplitTabVisualData());
    visual.set_split_ratio(RejoinedRatio(order, lineup, visual.split_ratio()));
    // The open split view is made again with the pages brought back.
    if (!anchor_page.empty())
      if (tabs::TabInterface* tab = TabWithIdentity(model, anchor_page); tab && tab->IsSplit())
        model->RemoveSplit(*tab->GetSplit());
    if (!window) return true;
    size_t anchor = 0;
    if (const auto at = std::ranges::find(order, anchor_page); at != order.end()) anchor = at - order.begin();
    MakeSplitAgain(window.get(), order, anchor, visual);
    if (!window) return true;
  }
  // A page that came back is in front, and what it shows with it loads.
  for (auto page = lineup.rbegin(); page != lineup.rend(); ++page) {
    if (!back.contains(*page)) continue;
    if (tabs::TabInterface* tab = TabWithIdentity(model, *page)) model->ActivateTabAt(model->GetIndexOfTab(tab));
    break;
  }
  if (!window) return true;
  if (tabs::TabInterface* front = model->GetActiveTab(); front && front->IsSplit())
    for (tabs::TabInterface* page : model->GetSplitData(*front->GetSplit())->ListTabs())
      LoadRestoredPage(page->GetContents());
  RefreshSpaces(window.get());
  return true;
}
// ---------------------------------------------- Archived Tabs of a Profile with no Spaces ("Not used") --
// Delete Space on a Profile's last Space closes the Space's pages into that Profile's own Archive and keeps the Profile with no Spaces. Nothing is copied: Library > Archived Tabs lists the Archive of each such Profile on this computer
// under "From <Profile>", and bringing an entry back opens its page, or its split view with the layout the entry has, in the Today of the Space the window shows. Only the addresses cross (no logins, cookies or site data), and the entry
// leaves that Profile's Archive, as any restored entry does.
Profile* LoadedProfileAt(const base::FilePath& path) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  return manager ? manager->GetProfileByPath(path) : nullptr;
}
// The id of the Space whose deletion left `profile` with none, when it still has none: its Archive's pages are under that id. Empty for a Profile that has Spaces (its own Archive lists them).
std::string NotUsedArchiveSpace(Profile* profile) {
  if (!profile || profile->IsOffTheRecord() || !profile->IsRegularProfile()) return std::string();
  auto* prefs = profile->GetPrefs();
  if (!prefs->GetDict(kWorkspaceRegistryPref).empty()) return std::string();
  return prefs->GetString(kProfileRemovedSpacePref);
}
// An address the Archive lists and a window can open.
bool OpenableArchivedAddress(const GURL& url) { return url.is_valid() && (url.SchemeIsHTTPOrHTTPS() || url.SchemeIsFile() || IsInternalPinAddress(url)); }
// The address a closed page of an entry comes back at, or none when it has none the Archive lists. (Used for the Archive of ANOTHER Profile: a saved page is a file in that Profile's own store, which this Profile cannot open, and
// restoring would remove the entry from where the file is. Such an entry is not listed there, and stays in the Archive of its own Profile.)
std::optional<GURL> ArchivedPageAddress(const sessions::tab_restore::Tab& tab) {
  const int index = tab.normalized_navigation_index();
  if (index < 0 || static_cast<size_t>(index) >= tab.navigations.size()) return std::nullopt;
  const GURL url = tab.navigations[static_cast<size_t>(index)].virtual_url();
  if (!OpenableArchivedAddress(url) || IsSnapshotURL(url)) return std::nullopt;
  return url;
}
// The Space an archived page was closed in, or none.
const std::string* ArchivedSpaceOf(const sessions::tab_restore::Tab* tab) {
  if (!tab) return nullptr;
  const auto of = tab->extra_data.find(kSpaceIDKey);
  return of == tab->extra_data.end() ? nullptr : &of->second;
}
// Opens `urls` in order as new tabs of `window` (its active Space's Today), each with an identity of its own; returns the identities of the pages that opened. With `visual` and more than one page they are one split view.
std::vector<std::string> OpenPagesHere(base::WeakPtr<BrowserWindowInterface> window, const std::vector<GURL>& urls, const std::string& space, std::optional<split_tabs::SplitTabVisualData> visual) {
  std::vector<std::string> opened;
  for (const GURL& url : urls) {
    if (!window) break;
    NavigateParams params(window.get(), url, ui::PAGE_TRANSITION_AUTO_BOOKMARK);
    params.disposition = WindowOpenDisposition::kNewBackgroundTab;
    params.tabstrip_index = window->GetTabStripModel()->count();
    params.tabstrip_add_types = AddTabTypes::ADD_FORCE_INDEX;
    Navigate(&params);
    if (!params.navigated_or_inserted_contents || !window) break;
    const std::string identity = base::Uuid::GenerateRandomV4().AsLowercaseString();
    RestoreStash(params.navigated_or_inserted_contents.get(), {{kArchiveTabIdentityKey, identity}, {kSpaceIDKey, space}});
    opened.push_back(identity);
  }
  if (window && visual && opened.size() > 1 && opened.size() == urls.size()) MakeSplitAgain(window.get(), opened, 0, *visual);
  return opened;
}
// An entry (or an imported page's record, `record_id`) of the Archive of the Profile at `path`, which has no Spaces, comes back in `window`: its page or split view opens in the Space the window shows, and it leaves that Archive.
void RestoreFromNotUsedProfile(base::WeakPtr<BrowserWindowInterface> window, base::FilePath path, SessionID entry_id, std::string record_id) {
  if (!window || !CanUseSpaces(window.get()) || window->GetProfile()->IsOffTheRecord()) return;
  Profile* other = LoadedProfileAt(path);
  if (!other || other == window->GetProfile()) return;
  const std::string archived_in = NotUsedArchiveSpace(other);
  const std::string here = ActiveSpace(window.get());
  if (archived_in.empty() || here.empty() || !HasSpaceID(window->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref), here)) return;
  auto* prefs = other->GetPrefs();
  if (!record_id.empty()) {
    const auto* preference = prefs->FindPreference(kImportedArchivePref);
    if (!preference || !preference->IsUserModifiable()) return;
    auto records = ParseArchiveList(&prefs->GetList(kImportedArchivePref));
    const auto found = std::ranges::find(records, record_id, &ArchiveRecord::id);
    if (found == records.end() || found->space != archived_in || !OpenableArchivedAddress(GURL(found->url))) return;
    const ArchiveRecord record = *found;
    const FrontStays front(window.get());
    RemoveArchiveRecord(records, record.id);  // before navigating: observers can replace the prefs
    prefs->SetList(kImportedArchivePref, ArchiveListToValue(records));
    if (OpenPagesHere(window, {WithoutUserInfo(GURL(record.url))}, here, std::nullopt).empty()) {  // (no user name or password crosses to another Profile)
      if (auto* now = LoadedProfileAt(path)) now->GetPrefs()->SetList(kImportedArchivePref, ArchiveListToValue(MergeArchive(ParseArchiveList(&now->GetPrefs()->GetList(kImportedArchivePref)), {record})));
    }
    return;
  }
  auto* service = TabRestoreServiceFactory::GetForProfile(other);
  if (!service || !service->IsLoaded()) return;
  for (const auto& entry : service->entries()) {
    if (entry->id != entry_id) continue;
    if (entry->type != sessions::tab_restore::TAB && entry->type != sessions::tab_restore::SPLIT) return;
    const auto tabs = ArchiveEntryTabs(*entry);
    std::vector<GURL> urls;
    for (const auto* tab : tabs) {
      const std::string* of = ArchivedSpaceOf(tab);
      const auto address = tab ? ArchivedPageAddress(*tab) : std::nullopt;
      if (!of || *of != archived_in || !address) return;
      urls.push_back(WithoutUserInfo(*address));  // (no user name or password crosses to another Profile)
    }
    if (urls.empty()) return;
    std::optional<split_tabs::SplitTabVisualData> visual;
    if (entry->type == sessions::tab_restore::SPLIT) visual = static_cast<const sessions::tab_restore::Split&>(*entry).visual_data;
    const FrontStays front(window.get());
    const size_t opened = OpenPagesHere(window, urls, here, visual).size();
    // Gone from that Archive only when every page of it came back here (the entry is read again: opening a page can change the history).
    if (opened == urls.size()) service->RemoveEntryById(entry_id);
    return;
  }
}
// The button at the right end of an archived page's row that puts the page back. It is drawn only while the row is pointed at or has the keyboard, and is there for the keyboard and
// a screen reader all the time.
class ArchiveRestoreButton : public views::ImageButton {
  METADATA_HEADER(ArchiveRestoreButton, views::ImageButton)
 public:
  ArchiveRestoreButton(PressedCallback press, base::RepeatingClosure changed) : views::ImageButton(std::move(press)), changed_(std::move(changed)) {
    const auto icon = ui::ImageModel::FromVectorIcon(vector_icons::kUndoOldIcon, kColorToolbarButtonIcon, 18);
    SetImageModel(STATE_NORMAL, icon);
    SetImageHorizontalAlignment(ALIGN_CENTER);
    SetImageVerticalAlignment(ALIGN_MIDDLE);
    SetPreferredSize(gfx::Size(32, 32));
    SetFocusBehavior(views::PlatformStyle::kDefaultFocusBehavior);
  }
  void SetDrawn(bool drawn) {
    if (drawn_ == drawn) return;
    drawn_ = drawn;
    SchedulePaint();
  }
  void PaintButtonContents(gfx::Canvas* canvas) override {
    if (!drawn_) return;
    const bool pressed = GetState() == STATE_PRESSED;
    if (pressed || GetState() == STATE_HOVERED || HasFocus()) {
      cc::PaintFlags disc;
      disc.setAntiAlias(true);
      disc.setColor(SkColorSetA(GetColorProvider()->GetColor(kColorToolbarButtonIcon), pressed ? 76 : 48));
      canvas->DrawCircle(gfx::PointF(GetLocalBounds().CenterPoint()), std::min(width(), height()) / 2.f, disc);
    }
    views::ImageButton::PaintButtonContents(canvas);
  }
  void StateChanged(ButtonState old_state) override {
    views::ImageButton::StateChanged(old_state);
    SchedulePaint();
  }
  void OnFocus() override {
    views::ImageButton::OnFocus();
    changed_.Run();
  }
  void OnBlur() override {
    views::ImageButton::OnBlur();
    changed_.Run();
  }

 private:
  bool drawn_ = false;
  const base::RepeatingClosure changed_;
};
BEGIN_METADATA(ArchiveRestoreButton)
END_METADATA

// One archived page. The row itself does nothing when it is clicked: only its button puts the page back, and the list stays for the next one.
class ArchiveEntryRow : public views::View {
  METADATA_HEADER(ArchiveEntryRow, views::View)
 public:
  // `into`: the name of the Space the page goes back to.
  ArchiveEntryRow(Profile* profile, base::RepeatingClosure restore, const std::u16string& title, const GURL& url, bool indented, const std::u16string& into,
                  const std::u16string& elsewhere = std::u16string()) {
    // Entered and left as a whole: the icon, the texts and the button are parts of it, and the highlight stays while the pointer goes from one to the next.
    SetNotifyEnterExitOnChild(true);
    // A split view's pages stand under its row.
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets::TLBR(8, indented ? 34 : 10, 8, 10), 12));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    layout->set_minimum_cross_axis_size(40);
    icon_ = AddChildView(std::make_unique<views::ImageView>());
    icon_->SetImage(ui::ImageModel::FromVectorIcon(vector_icons::kGlobeIcon, kColorToolbarButtonIcon, 20));
    icon_->SetPreferredSize(gfx::Size(24, 24));
    icon_->SetCanProcessEventsWithinSubtree(false);
    auto* labels = AddChildView(std::make_unique<views::View>());
    labels->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 3));
    labels->SetCanProcessEventsWithinSubtree(false);
    layout->SetFlexForView(labels, 1);
    auto* heading = labels->AddChildView(std::make_unique<views::Label>(title));
    heading->SetFontList(gfx::FontList().DeriveWithSizeDelta(2));
    heading->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    heading->SetSubpixelRenderingEnabled(false);
    heading->SetEnabledColor(kColorToolbarButtonIcon);
    // Shown without a user name or password (crescent/url_display.h): the address under the row, its tooltip. The favicon is asked of the page's own address.
    const GURL shown = WithoutUserInfo(url);
    std::string detail = shown.spec();
    if (const auto prefix = detail.find("://"); prefix != std::string::npos) detail.erase(0, prefix + 3);
    // `elsewhere`: that another computer had to do with it (crescent/archive_elsewhere.h), before the address.
    auto* subtitle = labels->AddChildView(std::make_unique<views::Label>((elsewhere.empty() ? std::u16string() : elsewhere + u" · ") + base::UTF8ToUTF16(detail)));
    subtitle->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    subtitle->SetSubpixelRenderingEnabled(false);
    subtitle->SetEnabledColor(kColorToolbarButtonIcon);
    restore_ = AddChildView(std::make_unique<ArchiveRestoreButton>(std::move(restore), base::BindRepeating(&ArchiveEntryRow::Update, base::Unretained(this))));
    restore_->SetTooltipText(into.empty() ? std::u16string(u"Restore") : u"Restore to " + into);
    restore_->GetViewAccessibility().SetName(u"Restore: " + title);
    SetTooltipText(base::UTF8ToUTF16(shown.spec()));
    GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    GetViewAccessibility().SetName(title);
    if (auto* service = FaviconServiceFactory::GetForProfile(profile, ServiceAccessType::EXPLICIT_ACCESS))
      service->GetFaviconImageForPageURL(url, base::BindOnce([](base::WeakPtr<ArchiveEntryRow> row, const favicon_base::FaviconImageResult& result) {
        if (row && !result.image.IsEmpty()) row->icon_->SetImage(ui::ImageModel::FromImage(result.image));
      }, weak_.GetWeakPtr()), &tasks_);
  }
  ArchiveRestoreButton* restore() { return restore_; }
  void OnMouseEntered(const ui::MouseEvent&) override { Point(true); }
  void OnMouseMoved(const ui::MouseEvent&) override { Point(true); }
  void OnMouseExited(const ui::MouseEvent&) override { Point(false); }
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    Update();
  }

 private:
  void Point(bool pointed) {
    if (pointed_ == pointed) return;
    pointed_ = pointed;
    Update();
  }
  void Update() {
    const bool lit = pointed_ || restore_->HasFocus();
    restore_->SetDrawn(lit);
    if (!GetColorProvider()) return;
    SetBackground(lit ? views::CreateRoundedRectBackground(SkColorSetA(GetColorProvider()->GetColor(kColorToolbarButtonIcon), 32), 10) : nullptr);
  }
  bool pointed_ = false;
  raw_ptr<views::ImageView> icon_;
  raw_ptr<ArchiveRestoreButton> restore_;
  base::CancelableTaskTracker tasks_;
  base::WeakPtrFactory<ArchiveEntryRow> weak_{this};
};
BEGIN_METADATA(ArchiveEntryRow)
END_METADATA
class ArchiveView;
// The Archived Tabs views alive now: a Library page that is built again in place (the page you are on, chosen again) makes
// the new view while the old one is still shown, and the new one starts with the filters the old one had.
std::vector<ArchiveView*>& LiveArchiveViews() {
  static base::NoDestructor<std::vector<ArchiveView*>> views;
  return *views;
}
class ArchiveView : public views::View, public sessions::TabRestoreServiceObserver, public views::TextfieldController {
  METADATA_HEADER(ArchiveView, views::View)
 public:
  explicit ArchiveView(BrowserWindowInterface* browser)
      : window_(browser->GetWeakPtr()),
        service_(TabRestoreServiceFactory::GetForProfile(browser->GetProfile())) {
    // The filters (and whether their panel is open) of the view this one replaces in place stay.
    for (ArchiveView* old : LiveArchiveViews()) {
      if (old->window_.get() != browser) continue;
      filter_ = old->filter_;
      filters_open_ = old->filters_open_;
    }
    LiveArchiveViews().push_back(this);
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(8, 8), 8));
    auto* header=AddChildView(std::make_unique<views::View>());
    auto* header_layout=header->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,gfx::Insets(),6));
    search_ = header->AddChildView(std::make_unique<LibrarySearchField>());
    search_->SetFontList(gfx::FontList().DeriveWithSizeDelta(2));
    header_layout->SetFlexForView(search_,1);
    filter_button_=header->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&ArchiveView::ToggleFilters,weak_.GetWeakPtr()),ArchiveFilterButtonText(0)));
    // Focusable even without full keyboard access (macOS): Esc and the return of focus from the panel need it.
    filter_button_->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
    UseLibraryRing(filter_button_, 10, keyboard_.GetWeakPtr());
    filter_button_->SetImageModel(views::Button::STATE_NORMAL,ui::ImageModel::FromVectorIcon(vector_icons::kFilterOldIcon,kColorToolbarButtonIcon,18));
    search_->SetPlaceholderText(u"Search Archive…");
    search_->GetViewAccessibility().SetName(u"Search Archive");
    search_->set_controller(this);
    auto scroll = std::make_unique<views::ScrollView>();
    crescent::UseSubtleScrollBars(scroll.get());
    scroll->SetBackgroundColor(std::nullopt);
    scroll->ClipHeightTo(0, 2000);
    // The filter panel and the rows share the one scroller, so many Space chips can never take the page from the results.
    auto content = std::make_unique<views::View>();
    content->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 8));
    BuildFilterPanel(content.get());
    auto rows = std::make_unique<views::View>();
    rows->SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(), 6));
    rows_ = content->AddChildView(std::move(rows));
    scroll->SetContents(std::move(content));
    layout->SetFlexForView(AddChildView(std::move(scroll)), 1);
    // The Spaces (renamed, added or deleted here or in another window) and the pages an import or a Quick Window filed
    // change what the chips and the list show: look again, after the change is over.
    if (auto* prefs = browser->GetProfile()->GetPrefs()) {
      prefs_.Init(prefs);
      if (prefs->FindPreference(kWorkspaceRegistryPref))
        prefs_.Add(kWorkspaceRegistryPref, base::BindRepeating(&ArchiveView::RegistryChanged, weak_.GetWeakPtr()));
      if (prefs->FindPreference(kImportedArchivePref))
        prefs_.Add(kImportedArchivePref, base::BindRepeating(&ArchiveView::Schedule, weak_.GetWeakPtr()));
    }
    if (service_) { service_->AddObserver(this); service_->LoadTabsFromLastSession(); }
    // Archived tabs are kept for 60 days: what has outlived that goes when the Archive opens (and is not listed meanwhile).
    ExpireArchive(browser->GetProfile());
    if (CanUseArchive(browser)) FindNotUsedProfiles();
    Rebuild();
  }
  ~ArchiveView() override {
    std::erase(LiveArchiveViews(), this);
    if (service_) service_->RemoveObserver(this);
    for (const NotUsedArchive& other : others_)
      if (other.service) other.service->RemoveObserver(this);
  }
  void ContentsChanged(views::Textfield*, const std::u16string&) override { Schedule(); }
  void TabRestoreServiceChanged(sessions::TabRestoreService*) override { Schedule(); }
  void TabRestoreServiceLoaded(sessions::TabRestoreService*) override {
    if (window_) ExpireArchive(window_->GetProfile());  // the 60 days, as soon as the history has been read
    Schedule();
  }
  void TabRestoreServiceDestroyed(sessions::TabRestoreService* service) override {
    if (service == service_) service_ = nullptr;
    std::erase_if(others_, [service](const NotUsedArchive& other) { return other.service == service; });
    Schedule();
  }
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    panel_->SetBackground(views::CreateRoundedRectBackground(SkColorSetA(GetColorProvider()->GetColor(kColorToolbarButtonIcon), 16), 12));
  }
  // Esc folds an open filter panel (before the Library sees it).
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    if (event.key_code() == ui::VKEY_ESCAPE && filters_open_) {
      SetFiltersOpen(false);
      return true;
    }
    return views::View::OnKeyPressed(event);
  }
 private:
  // A Profile with no Spaces whose Archive Archived Tabs also lists (see RestoreFromNotUsedProfile).
  struct NotUsedArchive {
    base::WeakPtr<Profile> profile;
    raw_ptr<sessions::TabRestoreService> service;
  };
  // The other Profiles on this computer that have no Spaces: a loaded one is looked at now; one that is not loaded is read from its Preferences file off the UI thread, and loaded (it gets no window) only when it has an Archive to show.
  void FindNotUsedProfiles() {
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager || !window_) return;
    const base::FilePath own = window_->GetProfile()->GetPath();
    for (auto* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributesSortedForDisplay()) {
      const base::FilePath path = entry->GetPath();
      if (entry->IsOmitted() || path == own) continue;
      if (Profile* loaded = manager->GetProfileByPath(path)) {
        AddNotUsed(loaded);
        continue;
      }
      base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
          base::BindOnce(&ReadRemovedSpaceOfEmptyProfile, path),
          base::BindOnce(&ArchiveView::LoadNotUsed, weak_.GetWeakPtr(), path));
    }
  }
  void LoadNotUsed(base::FilePath path, std::string removed_space) {
    if (removed_space.empty() || !window_ || LoadedProfileAt(path)) return;
    profiles::LoadProfileAsync(path, base::BindOnce([](base::WeakPtr<ArchiveView> view, Profile* profile) {
                                 if (view && profile) view->AddNotUsed(profile);
                               }, weak_.GetWeakPtr()));
  }
  void AddNotUsed(Profile* profile) {
    if (!window_ || profile == window_->GetProfile() || NotUsedArchiveSpace(profile).empty()) return;
    if (std::ranges::any_of(others_, [profile](const NotUsedArchive& other) { return other.profile.get() == profile; })) return;
    auto* service = TabRestoreServiceFactory::GetForProfile(profile);
    if (!service) return;
    service->AddObserver(this);
    service->LoadTabsFromLastSession();
    others_.push_back({profile->GetWeakPtr(), service});
    Schedule();
  }
  // One Space of the Profile as a chip of the filter panel shows it.
  struct SpaceChip {
    std::string id;
    std::u16string name, icon;
    bool operator==(const SpaceChip&) const = default;
  };
  // The Profile's Spaces, in the order of the Space bar (the registry's).
  std::vector<SpaceChip> ReadSpaceChips() const {
    std::vector<SpaceChip> spaces;
    if (!window_) return spaces;
    const auto& registry = window_->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref);
    if (!IsValidWorkspaceRegistry(registry) || !registry.FindList("spaces")) return spaces;
    for (const auto& value : *registry.FindList("spaces")) {
      const auto& record = value.GetDict();
      if (IsDraftSpaceRecord(record)) continue;  // a Space still being created (Create a Space, in any window) has no chip yet
      spaces.push_back({*record.FindString("id"), base::UTF8ToUTF16(*record.FindString("name")), SpaceIcon(record)});
    }
    return spaces;
  }
  // The panel that unfolds under the search field (Filter, Done, Esc): a title with Done, and a row of chips for each
  // question. The chips of "Where was the tab?" follow the Profile's Spaces (RefreshSpaceChips).
  void BuildFilterPanel(views::View* parent) {
    panel_ = parent->AddChildView(std::make_unique<views::View>());
    panel_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(10, 12), 8));
    panel_->GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    panel_->GetViewAccessibility().SetName(u"Filter Archived Tabs");
    AddLibraryFilterTitle(panel_, u"Filter Archived Tabs", base::BindRepeating(&ArchiveView::FoldFilters, weak_.GetWeakPtr()), keyboard_.GetWeakPtr());
    const auto section = [this](const std::u16string& question) { return AddLibraryFilterSection(panel_, question); };
    auto* reasons = section(u"How was the tab closed?");
    first_chip_ = reasons->AddChildView(std::make_unique<LibraryFilterChip>(keyboard_.GetWeakPtr(), u"Auto-Closed", u"Auto-Closed", filter_.auto_closed,
        base::BindRepeating(&ArchiveView::SetReasonChip, weak_.GetWeakPtr(), true)));
    reasons->AddChildView(std::make_unique<LibraryFilterChip>(keyboard_.GetWeakPtr(), u"Manually Closed", u"Manually Closed", filter_.manually_closed,
        base::BindRepeating(&ArchiveView::SetReasonChip, weak_.GetWeakPtr(), false)));
    places_ = section(u"Where was the tab?");
    RefreshSpaceChips();
    panel_->SetVisible(filters_open_);
    UpdateFilterButton();
  }
  // The chips of "Where was the tab?": a Space each (its icon, then its name), then Quick Window. A chip that stays keeps
  // its view (and the keyboard focus on it) while its name or icon change; a Space that came gets a chip, one that went
  // loses it and leaves the filter. Returns whether the Spaces the Archive lists changed (a Space came or went, or the
  // filter lost one): then the results must be built again; a renamed one changes nothing but its chip.
  bool RefreshSpaceChips() {
    if (!window_) return false;
    std::vector<SpaceChip> spaces = ReadSpaceChips();
    const bool first = !places_built_;
    places_built_ = true;
    if (!first && spaces == space_chips_) return false;
    // Which Spaces there are, not their order (that only moves the chips): a Space moved in the Space bar lists the same pages.
    const auto ids = [](const std::vector<SpaceChip>& list) {
      std::set<std::string> out;
      for (const SpaceChip& chip : list) out.insert(chip.id);
      return out;
    };
    bool listed_changed = first || ids(spaces) != ids(space_chips_);
    space_chips_ = std::move(spaces);
    const size_t before = filter_.spaces.size();
    PruneArchiveFilterSpaces(filter_, [this](const std::string& id) {
      return std::ranges::any_of(space_chips_, [&id](const SpaceChip& chip) { return chip.id == id; });
    });
    listed_changed = listed_changed || filter_.spaces.size() != before;
    // The chips of Spaces that are gone go; if one had the keyboard, a control that stays gets it.
    bool lost_focus = false;
    for (auto it = space_views_.begin(); it != space_views_.end();) {
      if (std::ranges::any_of(space_chips_, [&](const SpaceChip& chip) { return chip.id == it->first; })) {
        ++it;
        continue;
      }
      lost_focus = lost_focus || it->second->HasFocus();
      // The chip goes when this owner does, after the list stops pointing at it.
      std::unique_ptr<LibraryFilterChip> gone = places_->RemoveChildViewT(it->second.get());
      it = space_views_.erase(it);
    }
    for (size_t i = 0; i < space_chips_.size(); ++i) {
      const SpaceChip& space = space_chips_[i];
      const std::u16string text = space.icon.empty() ? space.name : space.icon + u" " + space.name;
      auto found = std::ranges::find(space_views_, space.id, &std::pair<std::string, raw_ptr<LibraryFilterChip>>::first);
      LibraryFilterChip* chip;
      if (found != space_views_.end()) {
        chip = found->second;
        chip->SetLook(text, space.name);
      } else {
        chip = places_->AddChildView(std::make_unique<LibraryFilterChip>(keyboard_.GetWeakPtr(), text, space.name, filter_.spaces.contains(space.id),
            base::BindRepeating(&ArchiveView::SetSpaceChip, weak_.GetWeakPtr(), space.id)));
        space_views_.emplace_back(space.id, chip);
      }
      places_->ReorderChildView(chip, i);
    }
    if (!quick_chip_) {
      // Pages a Quick Window archived on its own are recorded as such (crescent/archive_export.h ArchiveRecord).
      quick_chip_ = places_->AddChildView(std::make_unique<LibraryFilterChip>(keyboard_.GetWeakPtr(), u"Quick Window", u"Quick Window", filter_.quick_window,
          base::BindRepeating(&ArchiveView::SetQuickWindowChip, weak_.GetWeakPtr())));
    }
    places_->ReorderChildView(quick_chip_, space_chips_.size());
    if (lost_focus && first_chip_) first_chip_->RequestFocus();
    UpdateFilterButton();
    return listed_changed;
  }
  // The Profile's Spaces changed in preferences (any window, sync): the chips follow; the results are built again only
  // when the Spaces they list changed, not for a theme or another change of a Space.
  void RegistryChanged() {
    if (spaces_queued_) return;
    spaces_queued_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ArchiveView::RefreshSpaces, weak_.GetWeakPtr()));
  }
  void RefreshSpaces() {
    spaces_queued_ = false;
    if (RefreshSpaceChips()) Schedule();
  }
  void SetReasonChip(bool automatic, bool on) {
    (automatic ? filter_.auto_closed : filter_.manually_closed) = on;
    FilterChanged();
  }
  void SetSpaceChip(std::string id, bool on) {
    if (on) filter_.spaces.insert(id);
    else filter_.spaces.erase(id);
    FilterChanged();
  }
  void SetQuickWindowChip(bool on) {
    filter_.quick_window = on;
    FilterChanged();
  }
  void FilterChanged() {
    UpdateFilterButton();
    Schedule();
  }
  // The Filter button shows the panel (selected while it is open) and, folded, that chips are on (selected, with their number).
  void UpdateFilterButton() {
    const size_t on = filter_.count();
    filter_button_->SetText(ArchiveFilterButtonText(on));
    filter_button_->SetSelected(filters_open_ || on > 0);
    filter_button_->GetViewAccessibility().SetName(on ? u"Filter Archived Tabs, " + base::NumberToString16(on) + u" on" : u"Filter Archived Tabs");
    if (filters_open_) filter_button_->GetViewAccessibility().SetIsExpanded();
    else filter_button_->GetViewAccessibility().SetIsCollapsed();
  }
  void ToggleFilters() { SetFiltersOpen(!filters_open_); }
  void FoldFilters() { SetFiltersOpen(false); }
  void SetFiltersOpen(bool open) {
    if (open == filters_open_) return;
    filters_open_ = open;
    panel_->SetVisible(open);
    UpdateFilterButton();
    InvalidateLayout();
    // Opened, the keyboard goes into the panel (so Esc reaches this view, also after a click with the mouse); folded, back
    // to the Filter button.
    if (open) first_chip_->RequestFocus();
    else filter_button_->RequestFocus();
  }
  void Schedule() {
    if (queued_) return;
    queued_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&ArchiveView::Rebuild, weak_.GetWeakPtr()));
  }
  // One row of the panel: a closed tab Recently Closed still holds, or a page an
  // import brought (crescent/archive_export.h).
  struct Row {
    base::Time time;
    std::string space, imported_id;  // imported_id is empty for a live entry
    SessionID session = SessionID::InvalidValue();
    // One page of the split view `session`, brought back alone.
    SessionID page = SessionID::InvalidValue();
    bool split = false;  // The row of a whole split view.
    bool under_split = false;  // A page's row under its split view's row.
    bool of_split = false;     // A page's row that says it is part of a split view.
    bool indented = false;     // ... of a split view the Archive records as one, and stands in from the edge.
    bool quick = false;        // A page a Quick Window closed on its own (an imported record says so).
    std::u16string elsewhere;  // "Archived from Kitchen Mac", "Archived on Study Mac": a page another computer had to do with.
    std::u16string title;
    GURL url;
    ArchiveReason reason = ArchiveReason::kUnknown;
    base::FilePath other;  // the Profile with no Spaces the row is from (AddNotUsedSection); empty for this Profile's own
  };
  void Rebuild() {
    queued_ = false;
    RefreshSpaceChips();
    const std::optional<size_t> keyboard = RowWithKeyboard();
    rows_->RemoveAllChildViews();
    total_shown_ = 0;
    std::vector<Row> items;
    if (window_ && CanUseArchive(window_.get())) {
      auto* prefs = window_->GetProfile()->GetPrefs();
      const auto open = OpenArchiveIdentities(window_->GetProfile());
      const auto& registry = prefs->GetDict(kWorkspaceRegistryPref);
      // The filter panel's chips (crescent/archive_policy.h ArchiveFilterKeeps).
      const auto wanted = [this](ArchiveReason reason, const std::string& space, bool quick) {
        return ArchiveFilterKeeps(filter_, reason, space, quick);
      };
      const int64_t now_ms = ArchiveExpiryNowMs(window_->GetProfile(), false);
      if (service_ && service_->IsLoaded()) {
        for (const auto& entry : service_->entries()) {
          if (IsArchiveEntryExpired(entry->timestamp.is_null() ? 0 : entry->timestamp.InMillisecondsSinceUnixEpoch(), now_ms)) continue;
          const auto tabs = ArchiveEntryTabs(*entry);
          if (tabs.empty() || !tabs.front()) continue;
          const auto it = tabs.front()->extra_data.find(kSpaceIDKey);
          if (it == tabs.front()->extra_data.end() || !HasSpaceID(registry, it->second)) continue;
          const auto reason = EntryArchiveReason(*entry);
          if (!wanted(reason, it->second, /*quick=*/false)) continue;  // no live entry comes from a Quick Window
          const auto import_title = [prefs](const std::string& id, const std::string& name) {
            return IsImportTitleName(prefs->GetDict(kImportedLibraryPref), id, name);
          };
          const auto backing = ArchiveBackingGroups(window_.get(), *entry);
          const bool whole = IsRestorableArchiveEntry(*entry, kSpaceIDKey, it->second, open.tabs, open.groups, backing);
          // A split view's pages, each also on its own (so are the pages of a closed tab group that were in a split view,
          // such as one that filled it); of an entry that can't come back whole, the pages that can.
          auto pages = ListedArchivePages(*entry, kSpaceIDKey, it->second, open.tabs, open.groups, backing);
          if (whole)
            std::erase_if(pages, [&entry](const sessions::tab_restore::Tab* tab) { return !ArchiveListsPageOf(*entry, *tab); });
          if (!whole && pages.empty()) continue;
          bool listed_whole = false;
          const auto add = [&](std::u16string title, const sessions::tab_restore::Tab& tab, SessionID page) {
            Row row;
            row.under_split = page.is_valid() && listed_whole;
            row.indented = page.is_valid() && (entry->type == sessions::tab_restore::SPLIT || listed_whole);
            row.of_split = row.indented || (page.is_valid() && entry->type == sessions::tab_restore::GROUP &&
                                            tab.split_id.has_value());
            row.time = entry->timestamp;
            row.space = it->second;
            row.session = entry->id;
            row.page = page;
            row.split = !page.is_valid() && entry->type == sessions::tab_restore::SPLIT;
            row.title = std::move(title);
            row.url = tab.navigations[tab.normalized_navigation_index()].virtual_url();
            row.reason = reason;
            if (const auto from = tab.extra_data.find(kArchivedFromKey); from != tab.extra_data.end())
              row.elsewhere = base::UTF8ToUTF16(archive_elsewhere::ArchivedFromText(from->second));
            items.push_back(std::move(row));
          };
          if (whole && ArchiveMatchesSearch(*entry, search_->GetText(), import_title)) {
            add(ArchivedEntryTitle(*entry, import_title), *tabs.front(), SessionID::InvalidValue());
            listed_whole = true;
          }
          for (const auto* tab : pages) {
            if (ArchiveMatchesSearch(*tab, search_->GetText(), import_title))
              add(ArchivedPageTitle(*tab, import_title), *tab, tab->id);
          }
        }
      }
      // Pages an import brought, until they are restored.
      const auto needle = base::i18n::ToLower(search_->GetText());
      for (const auto& record : ParseArchiveList(&prefs->GetList(kImportedArchivePref))) {
        if (!HasSpaceID(registry, record.space) || open.tabs.contains(record.id) ||
            IsArchiveEntryExpired(record.closed_ms, now_ms)) continue;
        Row row;
        row.imported_id = record.id;
        row.space = record.space;
        row.time = record.closed_ms ? base::Time::FromMillisecondsSinceUnixEpoch(record.closed_ms) : base::Time();
        row.url = GURL(record.url);
        row.title = record.title.empty() ? base::UTF8ToUTF16(row.url.host()) : base::UTF8ToUTF16(record.title);
        row.reason = record.reason == "auto" ? ArchiveReason::kAutomatic
                     : record.reason == "manual" ? ArchiveReason::kManual : ArchiveReason::kUnknown;
        row.quick = record.quick_window;
        if (!record.archived_on.empty()) row.elsewhere = base::UTF8ToUTF16(archive_elsewhere::ArchivedOnText(record.archived_on));
        if (!wanted(row.reason, record.space, record.quick_window)) continue;
        if (!needle.empty() && base::i18n::ToLower(row.title).find(needle) == std::u16string::npos &&
            base::i18n::ToLower(base::UTF8ToUTF16(DisplaySpec(row.url))).find(needle) == std::u16string::npos) continue;
        items.push_back(std::move(row));
      }
      // Newest first; a record without a time goes last.
      std::stable_sort(items.begin(), items.end(), [](const Row& a, const Row& b) { return a.time > b.time; });
      std::u16string previous_day;
      const auto midnight = base::Time::Now().LocalMidnight();
      std::vector<bool> under_split;
      for (const auto& row : items) under_split.push_back(row.under_split);
      const ArchivePanelRows cut = ArchivePanelCut(under_split, kMaxArchivePanelRows);
      total_shown_ = cut.counted;
      items.resize(cut.shown);
      for (const auto& row : items) {
        const auto day = row.time.is_null() ? u"Earlier" :
            row.time >= midnight ? u"Today" :
            row.time >= midnight - base::Days(1) ? u"Yesterday" :
            base::TimeFormatShortDate(row.time);
        if (day != previous_day) {
          auto* heading = rows_->AddChildView(std::make_unique<views::Label>(day));
          heading->SetHorizontalAlignment(gfx::ALIGN_LEFT);
          heading->SetSubpixelRenderingEnabled(false);
          previous_day = day;
        }
        auto* line = rows_->AddChildView(std::make_unique<ArchiveEntryRow>(window_->GetProfile(),
            !row.imported_id.empty()
                ? base::BindRepeating(&ArchiveView::RestoreImported, weak_.GetWeakPtr(), row.imported_id)
            : row.page.is_valid()
                ? base::BindRepeating(&ArchiveView::RestorePage, weak_.GetWeakPtr(), row.space, row.session, row.page)
                : base::BindRepeating(&ArchiveView::Restore, weak_.GetWeakPtr(), row.space, row.session),
            row.title, row.url, row.indented, SpaceName(row.space), row.elsewhere));
        std::u16string description = row.reason == ArchiveReason::kAutomatic ? u"Auto-Closed" :
                  row.reason == ArchiveReason::kManual ? u"Manually Closed" : u"Earlier record";
        if (row.split) description = u"Split view · " + description;
        if (row.of_split) description = u"Part of a split view · " + description;
        if (row.quick) description += u" · Quick Window";
        else if (!row.elsewhere.empty()) description = row.elsewhere;
        // Kept in the same list as pages an import brought, so only a record no Quick Window made is said to be imported.
        else if (!row.imported_id.empty()) description += u" · Imported";
        line->restore()->GetViewAccessibility().SetDescription(description);
      }
    }
    // A Profile with no Spaces has no Space or Quick Window to choose by: its section is listed while no "Where" chip is on.
    if (window_ && CanUseArchive(window_.get()) && !filter_.place_on())
      for (const NotUsedArchive& other : others_) AddNotUsedSection(other);
    if (total_shown_ > kMaxArchivePanelRows) {
      auto* more = rows_->AddChildView(std::make_unique<views::Label>(
          u"Showing the newest " + base::NumberToString16(kMaxArchivePanelRows) + u" of " +
          base::NumberToString16(total_shown_) + u". Search or filter to find older ones."));
      more->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      more->SetSubpixelRenderingEnabled(false);
    }
    if (rows_->children().empty()) {
      auto* empty = rows_->AddChildView(std::make_unique<views::Label>(
          service_ && !service_->IsLoaded() ? u"Loading archived tabs…" : u"No matching archived tabs."));
      empty->SetSubpixelRenderingEnabled(false);
    }
    InvalidateLayout();
    // The next row takes the place of one that was put back: it has the keyboard, and the pointer that rests there is on it without being moved.
    if (keyboard) FocusRow(*keyboard);
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce([](base::WeakPtr<ArchiveView> view) {
      if (!view || !view->GetWidget()) return;
      view->GetWidget()->LayoutRootViewIfNecessary();
      view->GetWidget()->SynthesizeMouseMoveEvent();
    }, weak_.GetWeakPtr()));
  }
  // Which of the pages' rows, counted from the top, has the keyboard.
  std::optional<size_t> RowWithKeyboard() const {
    size_t at = 0;
    for (views::View* child : rows_->children()) {
      auto* row = views::AsViewClass<ArchiveEntryRow>(child);
      if (!row) continue;
      if (row->restore()->HasFocus()) return at;
      ++at;
    }
    return std::nullopt;
  }
  void FocusRow(size_t at) {
    ArchiveEntryRow* last = nullptr;
    for (views::View* child : rows_->children()) {
      auto* row = views::AsViewClass<ArchiveEntryRow>(child);
      if (!row) continue;
      last = row;
      if (at-- == 0) break;
    }
    if (last) last->restore()->RequestFocus();
    else search_->RequestFocus();
  }
  std::u16string SpaceName(const std::string& id) const {
    const auto chip = std::ranges::find(space_chips_, id, &SpaceChip::id);
    return chip == space_chips_.end() ? std::u16string() : chip->name;
  }
  // What the Archive of a Profile with no Spaces holds, under "From <Profile>": its closed pages and split views, and the pages an import left in it, newest first, as the search and "how was it closed" choices select them.
  void AddNotUsedSection(const NotUsedArchive& other) {
    Profile* profile = other.profile.get();
    const std::string space = NotUsedArchiveSpace(profile);
    if (space.empty() || !other.service || !other.service->IsLoaded()) return;
    auto* prefs = profile->GetPrefs();
    const auto wanted = [this](ArchiveReason reason) { return ArchiveFilterKeeps(filter_, reason, "", /*from_quick_window=*/false); };
    const auto import_title = [prefs](const std::string& id, const std::string& name) {
      return IsImportTitleName(prefs->GetDict(kImportedLibraryPref), id, name);
    };
    const int64_t now_ms = ArchiveExpiryNowMs(profile, false);
    std::vector<Row> items;
    for (const auto& entry : other.service->entries()) {
      if (entry->type != sessions::tab_restore::TAB && entry->type != sessions::tab_restore::SPLIT) continue;
      if (IsArchiveEntryExpired(entry->timestamp.is_null() ? 0 : entry->timestamp.InMillisecondsSinceUnixEpoch(), now_ms)) continue;
      const auto tabs = ArchiveEntryTabs(*entry);
      bool whole = !tabs.empty();
      for (const auto* tab : tabs) {
        const std::string* of = ArchivedSpaceOf(tab);
        if (!of || *of != space || !ArchivedPageAddress(*tab)) whole = false;
      }
      const auto reason = EntryArchiveReason(*entry);
      if (!whole || !wanted(reason) || !ArchiveMatchesSearch(*entry, search_->GetText(), import_title)) continue;
      Row row;
      row.time = entry->timestamp;
      row.space = space;
      row.session = entry->id;
      row.split = entry->type == sessions::tab_restore::SPLIT;
      row.title = ArchivedEntryTitle(*entry, import_title);
      row.url = *ArchivedPageAddress(*tabs.front());
      row.reason = reason;
      row.other = profile->GetPath();
      items.push_back(std::move(row));
    }
    const auto needle = base::i18n::ToLower(search_->GetText());
    const auto* preference = prefs->FindPreference(kImportedArchivePref);
    if (preference && preference->IsUserModifiable()) {
      for (const auto& record : ParseArchiveList(&prefs->GetList(kImportedArchivePref))) {
        if (record.space != space || IsArchiveEntryExpired(record.closed_ms, now_ms) || !OpenableArchivedAddress(GURL(record.url))) continue;
        Row row;
        row.imported_id = record.id;
        row.space = space;
        row.time = record.closed_ms ? base::Time::FromMillisecondsSinceUnixEpoch(record.closed_ms) : base::Time();
        row.url = GURL(record.url);
        row.title = record.title.empty() ? base::UTF8ToUTF16(row.url.host()) : base::UTF8ToUTF16(record.title);
        row.reason = record.reason == "auto" ? ArchiveReason::kAutomatic : record.reason == "manual" ? ArchiveReason::kManual : ArchiveReason::kUnknown;
        row.quick = record.quick_window;
        row.other = profile->GetPath();
        if (!wanted(row.reason)) continue;
        if (!needle.empty() && base::i18n::ToLower(row.title).find(needle) == std::u16string::npos &&
            base::i18n::ToLower(base::UTF8ToUTF16(DisplaySpec(row.url))).find(needle) == std::u16string::npos) continue;
        items.push_back(std::move(row));
      }
    }
    if (items.empty()) return;
    std::stable_sort(items.begin(), items.end(), [](const Row& a, const Row& b) { return a.time > b.time; });
    if (items.size() > kMaxArchivePanelRows) items.resize(kMaxArchivePanelRows);
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    auto* attributes = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath()) : nullptr;
    std::u16string name = attributes ? attributes->GetLocalProfileName() : std::u16string();
    if (name.empty()) name = u"Profile";
    auto* heading = rows_->AddChildView(std::make_unique<views::Label>(NotUsedArchiveHeader(name)));
    heading->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    heading->SetSubpixelRenderingEnabled(false);
    for (const Row& row : items) {
      auto* line = rows_->AddChildView(std::make_unique<ArchiveEntryRow>(window_->GetProfile(),
          !row.imported_id.empty() ? base::BindRepeating(&ArchiveView::RestoreFromOther, weak_.GetWeakPtr(), row.other, SessionID::InvalidValue(), row.imported_id)
                                   : base::BindRepeating(&ArchiveView::RestoreFromOther, weak_.GetWeakPtr(), row.other, row.session, std::string()),
          row.title, row.url, /*indented=*/false, SpaceName(ActiveSpace(window_.get()))));
      std::u16string description = row.reason == ArchiveReason::kAutomatic ? u"Auto-Closed" : row.reason == ArchiveReason::kManual ? u"Manually Closed" : u"Earlier record";
      if (row.split) description = u"Split view · " + description;
      if (row.quick) description += u" · Quick Window";
      line->restore()->GetViewAccessibility().SetDescription(description + u" · From " + name + u" · opens here without that Profile's site data");
    }
  }
  void RestoreFromOther(base::FilePath path, SessionID entry, std::string record) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&RestoreFromNotUsedProfile, window_, path, entry, record));
  }
  void RestoreImported(std::string id) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&RestoreImportedArchive, window_, id, /*in_front=*/false));
  }
  void Restore(std::string space, SessionID id) {
    // Revalidate by stable ID after the button callback has returned.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&RestoreArchived, window_, space, id));
  }
  void RestorePage(std::string space, SessionID entry, SessionID page) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&RestoreArchivedPage, window_, space, entry, page));
  }
  base::WeakPtr<BrowserWindowInterface> window_;
  raw_ptr<sessions::TabRestoreService> service_;
  raw_ptr<views::Textfield> search_;
  std::vector<NotUsedArchive> others_;
  // The filter panel: what is on, whether it is unfolded, and its views.
  ArchiveFilter filter_;
  bool filters_open_ = false;
  raw_ptr<LibraryTextButton> filter_button_;
  raw_ptr<views::View> panel_;
  raw_ptr<views::View> places_;  // the chips of "Where was the tab?"
  raw_ptr<views::View> first_chip_;
  PrefChangeRegistrar prefs_;
  std::vector<SpaceChip> space_chips_;
  std::vector<std::pair<std::string, raw_ptr<LibraryFilterChip>>> space_views_;  // the chip of each Space shown
  raw_ptr<LibraryFilterChip> quick_chip_;
  bool places_built_ = false;
  bool spaces_queued_ = false;
  raw_ptr<views::View> rows_;
  bool queued_ = false;
  size_t total_shown_ = 0;
  // Keys and clicks anywhere in the view: the rings of the filter panel's controls (LibraryKeyboardWatch).
  LibraryKeyboardWatch keyboard_{this};
  base::WeakPtrFactory<ArchiveView> weak_{this};
};
BEGIN_METADATA(ArchiveView)
END_METADATA
}
bool ReopenClosedHere(BrowserWindowInterface* browser) {
  // First, whatever the window can use the Archive for: when this returns false the browser's own reopen reads the same closed-tab
  // history, and an entry past its 60 days must not come back through it either.
  if (browser) ExpireArchive(browser->GetProfile());
  if (!CanUseArchive(browser)) return false;
  auto* service = TabRestoreServiceFactory::GetForProfile(browser->GetProfile());
  auto* context = BrowserLiveTabContext::From(browser);
  if (!service || !context || !service->IsLoaded()) return false;
  const std::string space = ActiveSpace(browser);
  const auto open = OpenArchiveIdentities(browser->GetProfile());
  const auto imported = NewestImportedPage(browser, space, open.tabs);
  const base::WeakPtr<BrowserWindowInterface> window = browser->GetWeakPtr();
  for (const auto& entry : service->entries()) {
    // Asked for each entry: restoring the last one may have changed the Spaces.
    const auto& registry = browser->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref);
    const auto backing = ArchiveBackingGroups(browser, *entry);
    const std::string from = ArchiveSpaceOfEntry(
        *entry, kSpaceIDKey, [&registry](const std::string& id) { return HasSpaceID(registry, id); });
    const auto tabs = ArchiveEntryTabs(*entry);
    const ReopenChoice choice = ReopenChoiceFor(from, space, tabs.size(),
                                                OpenArchivePages(*entry, open.tabs, open.groups, backing));
    if (choice == ReopenChoice::kPass || ClosedWindowIsBack(*entry, open.tabs)) continue;
    if (imported && ImportedReopensFirst(imported->closed_ms,
                                         entry->timestamp.is_null() ? 0
                                             : entry->timestamp.InMillisecondsSinceUnixEpoch(),
                                         entry->type == sessions::tab_restore::WINDOW)) {
      break;
    }
    // The entries change as one is restored: nothing of `entry` is read after.
    if (choice == ReopenChoice::kAsChromium) {
      service->RestoreEntryById(context, entry->id, WindowOpenDisposition::kUnknown);
      return true;
    }
    CloseLibrary(browser);
    // A split view of which pages are open takes the others back in.
    if (RejoinSplit(browser, service, *entry, space, open.tabs)) return true;
    if (choice == ReopenChoice::kHere) {
      // Back to its old place when it left this window; at the end of this one
      // otherwise, never in a window that happens to show another Space.
      const bool from_here = std::ranges::all_of(tabs, [&](const auto* tab) {
        return tab->browser_id == context->GetSessionID().id();
      });
      service->RestoreEntryById(context, entry->id, from_here ? WindowOpenDisposition::kUnknown
                                                              : WindowOpenDisposition::kNewForegroundTab);
    } else {
      std::vector<SessionID> rest;
      for (const auto* tab : tabs)
        if (!ArchivePageIsOpen(*entry, *tab, open.tabs, open.groups, backing)) rest.push_back(tab->id);
      for (const SessionID id : rest) {
        if (!window) break;
        service->RestoreEntryById(context, id, WindowOpenDisposition::kNewForegroundTab);
      }
    }
    if (window) RefreshSpaces(window.get());
    return true;
  }
  if (imported) RestoreImportedArchive(window, imported->id, /*in_front=*/true);
  // Nothing of this Space's is left: nothing happens.
  return true;
}
std::unique_ptr<views::View> CreateArchivePanel(BrowserWindowInterface* browser) {
  return std::make_unique<ArchiveView>(browser);
}
void ShowArchive(BrowserWindowInterface* browser) { ShowLibrary(browser); }

// ------------------------------------------------------ Keeping the Archive --
// Archived tabs are kept for 60 days (crescent/archive_expiry_policy.h), and a snapshot file nothing uses goes 30 days
// after nothing used it (crescent/snapshot_cleanup_policy.h): issue #345, owner decisions 2026-12-10. Both rules are pure
// and tested (archive_expiry_smoke, snapshot_cleanup_smoke); what is here only gathers what they need and acts.
size_t ExpireArchive(Profile* profile) {
  if (!profile || profile->IsOffTheRecord()) return 0;
  const int64_t now = ArchiveExpiryNowMs(profile, true);
  size_t removed = 0;
  // The pages an import brought.
  PrefService* prefs = profile->GetPrefs();
  const auto* preference = prefs ? prefs->FindPreference(kImportedArchivePref) : nullptr;
  if (preference && preference->IsUserModifiable()) {
    auto records = ParseArchiveList(&prefs->GetList(kImportedArchivePref));
    if (const size_t gone = DropExpiredArchiveRecords(records, now)) {
      prefs->SetList(kImportedArchivePref, ArchiveListToValue(records));
      removed += gone;
    }
  }
  // The closed-tab history. Not before it has been read: what is not read cannot be removed, or saved without.
  auto* service = TabRestoreServiceFactory::GetForProfileIfExisting(profile);
  if (!service || !service->IsLoaded()) return removed;
  return removed + ExpireClosedTabHistory(service, now);
}

namespace {

// What a tab's session data (a closed tab's `extra_data`, or what the browser writes for an open one) shows: its pin's saved
// address, the address a pin given to the Archive is recorded at, and the saved address a tab that left the pins waits with.
void AddTabData(SnapshotReferenceSources& sources, const std::map<std::string, std::string>& data) {
  AddTabDataSources(sources, data, kSavedURLKey, kKeptPinKey, kArchiveAtKey, [](const std::string& text) {
    const std::optional<KeptPin> kept = ReadKeptPin(text);
    return kept ? kept->saved_url.spec() : std::string();
  });
}

// Every saved page (snapshot) that anything shows or keeps. SnapshotIdsHeldBy counts the open tabs' own pages and saved
// addresses in the Profile's windows, the pins the Profile keeps with no window and the imported pins not made yet. Added to
// those here, by the sources of crescent/snapshot_cleanup_policy.h (SnapshotReferenceSources, each kind read by
// ReferencedSnapshotIds):
//   - each page the back button of an open tab reaches, in the Profile's windows and in its Incognito windows (an Incognito
//     window is served the folder of the Profile it was opened from);
//   - every tab's session data, open or closed (saved address, kept pin, the address an Archive entry is recorded at);
//   - every tab of every entry of the closed-tab history (Archive entries, closed windows, groups and split views);
//   - bookmarks.
// A file is deleted only when it is none of these. Saved tab groups are not read: they hold only http(s) addresses and the New
// Tab page (IsURLValidForSavedTabGroups), never a viewer address, and a closed tab is protected by its closed entry. (Not yet: a pin the Hub holds for a phone: nothing publishes a snapshot
// until the owner says so, docs/page-snapshots.md section 8, step 5; that step adds its pins here.)
std::set<std::string> ReferencedSnapshots(Profile* profile) {
  std::set<std::string> ids = SnapshotIdsHeldBy(profile);
  SnapshotReferenceSources sources;
  std::vector<const void*> incognito;
  for (Profile* other : profile->GetAllOffTheRecordProfiles()) incognito.push_back(other);
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    if (!WindowCountsForProfile(browser->GetProfile(), profile, incognito)) return true;
    if (TabStripModel* model = browser->GetTabStripModel()) {
      for (int i = 0; i < model->count(); ++i) {
        content::WebContents* contents = model->GetWebContentsAt(i);
        content::NavigationController& controller = contents->GetController();
        for (int entry = 0; entry < controller.GetEntryCount(); ++entry) {
          if (content::NavigationEntry* navigation = controller.GetEntryAtIndex(entry)) {
            sources.open_pages.push_back(navigation->GetVirtualURL().spec());
            sources.open_pages.push_back(navigation->GetURL().spec());
          }
        }
        sources.open_pages.push_back(contents->GetVisibleURL().spec());
        std::map<std::string, std::string> data;
        PopulateStash(contents, &data);
        AddTabData(sources, data);
      }
    }
    return true;
  });
  if (auto* history = TabRestoreServiceFactory::GetForProfileIfExisting(profile)) {
    for (const auto& entry : history->entries()) {
      for (const auto* tab : EveryTabOf(*entry)) {
        if (!tab) continue;
        for (const auto& navigation : tab->navigations) {
          sources.closed_pages.push_back(navigation.virtual_url().spec());
          sources.closed_pages.push_back(navigation.original_request_url().spec());
        }
        AddTabData(sources, tab->extra_data);
      }
    }
  }
  if (auto* bookmarks = BookmarkModelFactory::GetForBrowserContext(profile)) {
    for (const auto& bookmark : bookmarks->GetUniqueUrls()) sources.bookmarks.push_back(bookmark.url.spec());
  }
  const std::set<std::string> found = ReferencedSnapshotIds(sources);
  ids.insert(found.begin(), found.end());
  return ids;
}

// Whether everything that can show a snapshot is in place to be looked at: the session has been restored and a window
// holds its tabs, and the closed-tab history and the bookmarks are read. When it is not, no check is made, so nothing counts
// as unused on a half-started browser.
bool CanSeeEverything(Profile* profile) {
  if (!profile || profile->IsOffTheRecord() || SessionRestore::IsRestoring(profile)) return false;
  auto* history = TabRestoreServiceFactory::GetForProfileIfExisting(profile);
  if (!history || !history->IsLoaded()) return false;
  auto* bookmarks = BookmarkModelFactory::GetForBrowserContext(profile);
  if (bookmarks && !bookmarks->loaded()) return false;
  bool window = false;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    if (browser->GetProfile() == profile && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
        browser->GetTabStripModel() && browser->GetTabStripModel()->count() > 0)
      window = true;
    return true;
  });
  return window;
}

constexpr char kNoteLastCheck[] = "lastCheckMs";
constexpr char kNoteUnused[] = "unused";
constexpr char kNoteFirst[] = "first";
constexpr char kNoteSeen[] = "seen";

// The preference's dictionary as plain numbers (what it holds, wrong or not), then read under the rules of NoteFromPlain.
SnapshotCleanupNote ReadCleanupNote(const PrefService* prefs) {
  PlainNote plain;
  const base::DictValue& dict = prefs->GetDict(kSnapshotCleanupNotePref);
  plain.last_check = dict.FindDouble(kNoteLastCheck);
  if (const base::DictValue* unused = dict.FindDict(kNoteUnused)) {
    for (const auto [id, value] : *unused) {
      if (plain.items.size() >= 4 * kMaxSnapshotNotes) break;  // no more work than a note can hold, whatever the file says
      const base::DictValue* item = value.GetIfDict();
      if (!item) continue;
      plain.items.push_back({id, item->FindDouble(kNoteFirst), item->FindDouble(kNoteSeen)});
    }
  }
  return NoteFromPlain(plain);
}

void WriteCleanupNote(PrefService* prefs, const SnapshotCleanupNote& note) {
  const PlainNote plain = NoteToPlain(note);
  base::DictValue unused;
  for (const PlainNoteItem& one : plain.items) {
    base::DictValue item;
    item.Set(kNoteFirst, one.first.value_or(0));
    item.Set(kNoteSeen, one.seen.value_or(0));
    unused.Set(one.id, std::move(item));
  }
  base::DictValue dict;
  dict.Set(kNoteLastCheck, plain.last_check.value_or(0));
  dict.Set(kNoteUnused, std::move(unused));
  prefs->SetDict(kSnapshotCleanupNotePref, std::move(dict));
}

const char kArchiveKeeperKey[] = "crescent.archive_keeper";

// Once for each Profile: the first look a little after the browser has started and its session has been restored, then a
// watch every few minutes. Each tick of the watch removes from the Archive what has expired (cheap, so an expired entry is
// not restorable for long), and asks by the wall clock whether a day has passed since the last snapshot cleanup (a timer that
// counts only awake time would fire late after the computer has slept); the computer waking ticks at once. The closed-tab
// history being read also removes what has expired, ahead of the browser's own reopen that waits for it.
class ArchiveKeeper : public base::SupportsUserData::Data,
                      private base::PowerSuspendObserver,
                      private sessions::TabRestoreServiceObserver {
 public:
  static void Start(Profile* profile) {
    if (!profile || profile->IsOffTheRecord() || profile->GetUserData(kArchiveKeeperKey)) return;
    profile->SetUserData(kArchiveKeeperKey, std::make_unique<ArchiveKeeper>(profile));
  }

  explicit ArchiveKeeper(Profile* profile) : profile_(profile) {
    // Watching from the start: when Reopen Closed Tab comes before the history has been read, the browser restores the newest
    // entry as soon as it has, and this is told first.
    if (auto* history = TabRestoreServiceFactory::GetForProfile(profile_)) history_observation_.Observe(history);
    first_.Start(FROM_HERE, base::Seconds(45), base::BindOnce(&ArchiveKeeper::Begin, base::Unretained(this)));
    watch_.Start(FROM_HERE, base::Milliseconds(kArchiveWatchPeriodMs),
                 base::BindRepeating(&ArchiveKeeper::Watch, base::Unretained(this)));
    if (base::PowerMonitor::GetInstance()->IsInitialized()) {
      base::PowerMonitor::GetInstance()->AddPowerSuspendObserver(this);
      power_observed_ = true;
    }
  }
  ~ArchiveKeeper() override {
    if (power_observed_) base::PowerMonitor::GetInstance()->RemovePowerSuspendObserver(this);
  }

 private:
  // base::PowerSuspendObserver: the computer woke; a day may have passed while it slept. A short moment later, with the
  // network and the session settled.
  void OnResume() override {
    resume_.Start(FROM_HERE, base::Seconds(30), base::BindOnce(&ArchiveKeeper::Watch, base::Unretained(this)));
  }

  // sessions::TabRestoreServiceObserver: the closed-tab history has been read; what has expired goes before anything restores
  // from it.
  void TabRestoreServiceLoaded(sessions::TabRestoreService*) override { ExpireArchive(profile_); }
  void TabRestoreServiceChanged(sessions::TabRestoreService*) override {}
  void TabRestoreServiceDestroyed(sessions::TabRestoreService*) override { history_observation_.Reset(); }

  // A day's first look (the browser has started, or a new day is due): the 20 asks begin again.
  void Begin() {
    waits_ = 0;
    cycle_ms_ = ArchiveClockMs();
    Look();
  }

  void Watch() {
    ExpireArchive(profile_);
    const int64_t now = ArchiveClockMs();
    if (!ArchiveSweepIsDue(last_look_ms_, now)) return;
    // The asks of a day are not begun again until the next day is due: with no window open they would otherwise start 20
    // more at every watch. Until then a tick looks once, which is enough to clean up once a window is open.
    if (ArchiveSweepIsDue(cycle_ms_, now)) {
      Begin();
    } else {
      Look();
    }
  }

  void Look() {
    // The closed-tab history is read when first asked; the session may still be coming back. Ask again shortly.
    auto* history = TabRestoreServiceFactory::GetForProfile(profile_);
    if (history && !history->IsLoaded()) history->LoadTabsFromLastSession();
    const bool ready = history && history->IsLoaded() && !SessionRestore::IsRestoring(profile_);
    if (ready) ExpireArchive(profile_);
    if (ready && CleanSnapshots()) {
      waits_ = 0;
      last_look_ms_ = ArchiveClockMs();
      return;
    }
    // Not everything is in place yet (or no window is open): the next look is ours to ask for a while, then the watch's.
    if (history && ++waits_ <= 20)
      retry_.Start(FROM_HERE, base::Seconds(30), base::BindOnce(&ArchiveKeeper::Look, base::Unretained(this)));
  }

  // Whether the cleanup has been started (or is under way); false when it cannot see everything yet.
  bool CleanSnapshots() {
    if (listing_) return true;
    if (!CanSeeEverything(profile_)) return false;
    listing_ = true;
    ListSnapshotFiles(profile_, base::BindOnce(&ArchiveKeeper::Listed, weak_.GetWeakPtr()));
    return true;
  }

  void Listed(std::vector<SnapshotFileFact> files) {
    listing_ = false;
    // Looked at again now: what happened since the files were listed counts.
    if (!CanSeeEverything(profile_)) return;
    PrefService* prefs = profile_->GetPrefs();
    SnapshotCleanupNote note = ReadCleanupNote(prefs);
    std::vector<std::string> gone = SnapshotCleanupStep(note, files, ReferencedSnapshots(profile_), ArchiveClockMs());
    WriteCleanupNote(prefs, note);  // first: if the files then stay, they are watched from the start again
    if (!gone.empty()) DeleteSnapshots(profile_, std::move(gone), /*all=*/false, base::DoNothing());
  }

  raw_ptr<Profile> profile_;
  base::OneShotTimer first_, retry_, resume_;
  base::RepeatingTimer watch_;
  base::ScopedObservation<sessions::TabRestoreService, sessions::TabRestoreServiceObserver> history_observation_{this};
  int64_t last_look_ms_ = 0;  // the wall-clock time of the last look that reached the cleanup; 0 for none yet
  int64_t cycle_ms_ = 0;      // the wall-clock time the current day's asks began (Begin); 0 for none yet
  int waits_ = 0;
  bool listing_ = false;
  bool power_observed_ = false;
  base::WeakPtrFactory<ArchiveKeeper> weak_{this};
};

}  // namespace

void StartArchiveKeeping(Profile* profile) { ArchiveKeeper::Start(profile); }

// ------------------------------------------------------------ All Snoozed --
// The Library's page that lists every pin asleep now (crescent/all_snoozed_policy.h has its rules, all_snoozed_smoke tests them). It is the Archive's shell: the same body beside the
// Library's rail, scrolling and rows made as the Archive's are. Nothing here is saved or sent anywhere.
namespace {

using SnoozedWindow = base::WeakPtr<BrowserWindowInterface>;

// A pin asleep, with what the panel needs to act on it.
struct SleepingPin {
  AllSnoozedPin line;
  base::WeakPtr<tabs::TabInterface> tab;
  std::string space;
  GURL address;
  base::WeakPtr<Profile> profile;
};

struct SleepingPins {
  std::vector<SleepingPin> pins;
  std::vector<AllSnoozedPin> lines;  // what the policy was given (the pins' words), in the order of `pins`
  std::vector<AllSnoozedRow> rows;
  size_t profiles = 0;  // how many Profiles the person has
  size_t listed = 0;    // how many of them have a window the panel looked in
  // What the page's filter panel offers: a chip for each listed Profile and for each Space of those Profiles (the Space's icon and name as the Space bar shows them).
  std::vector<AllSnoozedChip> profile_chips;
  std::vector<AllSnoozedSpaceOption> space_options;
};

std::u16string SleepingTitle(tabs::TabInterface* tab) {
  content::WebContents* contents = tab->GetContents();
  std::u16string title = ShownTitle(contents);
  if (title.empty()) title = base::UTF8ToUTF16(SavedURL(contents).host());
  if (title.empty()) title = u"Saved tab";
  const std::u16string emoji = PinEmoji(contents);
  return emoji.empty() ? title : emoji + u" " + title;
}

// A Space's record in the registry, null for one the registry does not know.
const base::DictValue* SpaceRecordIn(const base::DictValue& registry, const std::string& id) {
  if (const auto* spaces = registry.FindList("spaces")) {
    for (const auto& value : *spaces) {
      const auto* record = value.GetIfDict();
      if (record && record->FindString("id") && *record->FindString("id") == id && record->FindString("name")) return record;
    }
  }
  return nullptr;
}

// How many Profiles the person has: the picker's list, less those that are being deleted or never kept.
size_t PersonProfileCount() {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return 0;
  size_t count = 0;
  for (auto* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributesSortedForDisplay())
    if (!entry->IsOmitted() && !entry->IsEphemeral()) ++count;
  return count;
}

// Every pin asleep now in every normal window that has Spaces, and the rows the policy makes of them.
SleepingPins GatherSleepingPins() {
  SleepingPins out;
  std::set<Profile*> looked_in;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (!window || window->GetType() != BrowserWindowInterface::TYPE_NORMAL || window->GetProfile()->IsOffTheRecord() ||
        !CanUseSpaces(window))
      return true;
    Profile* profile = window->GetProfile();
    const bool first_window = looked_in.insert(profile).second;
    const auto& prefs_dict = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref);
    // The Profile's chip and the chips of its Spaces, once for however many windows it has (a Space still being created has no chip yet).
    if (first_window) {
      const std::string key = profile->GetPath().BaseName().AsUTF8Unsafe();
      const std::u16string emoji = base::UTF8ToUTF16(profile->GetPrefs()->GetString(kProfileEmojiPref));
      const std::u16string name = LocalProfileDisplayName(profile);
      out.profile_chips.push_back({key, (emoji.empty() ? u"" : emoji + u" ") + ShortProfileName(name), name});
      if (IsValidWorkspaceRegistry(prefs_dict) && prefs_dict.FindList("spaces")) {
        for (const auto& value : *prefs_dict.FindList("spaces")) {
          const auto& record = value.GetDict();
          if (IsDraftSpaceRecord(record)) continue;
          out.space_options.push_back({key, *record.FindString("id"), name, base::UTF8ToUTF16(*record.FindString("name")), SpaceIcon(record)});
        }
      }
    }
    const auto folders = IndexSidebarFolders(profile->GetPrefs()->GetDict(kSidebarFoldersPref));
    for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
      if (!tab->IsPinned() || tab->IsSplit() || IsFavorite(tab->GetContents()) || !IsTabAsleep(tab)) continue;
      SleepingPin pin;
      pin.line.profile = profile->GetPath().BaseName().AsUTF8Unsafe();
      pin.line.profile_name = LocalProfileDisplayName(profile);
      pin.line.id = TabArchiveIdentity(tab->GetContents());
      pin.line.title = SleepingTitle(tab);
      pin.line.until_ms = SnoozeUntil(tab->GetContents());
      pin.space = SpaceForTab(window, tab);
      pin.line.space_id = pin.space;
      if (const base::DictValue* record = SpaceRecordIn(prefs_dict, pin.space)) {
        pin.line.space = base::UTF8ToUTF16(*record->FindString("name"));
        pin.line.space_icon = SpaceIcon(*record);
      }
      // The folders it is in, outermost first.
      std::vector<std::u16string> path;
      std::string folder = TabFolder(tab->GetContents());
      for (size_t depth = 0; !folder.empty() && depth <= kMaxSidebarFolderDepth; ++depth) {
        const auto found = folders.find(folder);
        if (found == folders.end() || !found->second->FindString("name") || !found->second->FindString("parent_id")) {
          path.clear();
          break;
        }
        path.insert(path.begin(), base::UTF8ToUTF16(*found->second->FindString("name")));
        folder = *found->second->FindString("parent_id");
      }
      pin.line.folders = std::move(path);
      pin.tab = tab->GetWeakPtr();
      const GURL saved = SavedURL(tab->GetContents());
      pin.address = saved.is_valid() && !saved.is_empty() ? saved : tab->GetContents()->GetVisibleURL();
      pin.profile = profile->GetWeakPtr();
      out.pins.push_back(std::move(pin));
    }
    return true;
  });
  out.profiles = std::max(PersonProfileCount(), looked_in.size());
  out.listed = looked_in.size();
  for (const auto& pin : out.pins) out.lines.push_back(pin.line);
  out.rows = AllSnoozedRows(out.lines, NowMs(), out.profiles);
  return out;
}

// What a pass would show, to tell whether it changed (crescent/all_snoozed_policy.h): not which window holds a pin.
std::string SleepingSignature(const SleepingPins& found) { return AllSnoozedSignature(found.lines, found.rows, found.profiles, found.listed); }

// Goes to the pin's Space (in the window that holds the pin: another Profile's takes over the frame), and opens the page when `open`, which wakes it, as a click on its row in the sidebar
// does. "Show in Space" does not open it. The Space is the pin's own when this runs, not the one it was in when the row was made: the pin may have been moved while a menu was open, and one that
// is gone, or in no Space, does nothing visible (crescent/snoozed_tab_policy.h SnoozedShowInSpaceTarget).
void GoToSleepingPin(SnoozedWindow source, base::WeakPtr<tabs::TabInterface> tab, bool open) {
  if (!tab) return;
  BrowserWindowInterface* target = tab->GetBrowserWindowInterface();
  if (!target) return;
  const std::optional<std::string> space = SnoozedShowInSpaceTarget(/*pin_exists=*/target->GetTabStripModel()->GetIndexOfTab(tab.get()) != TabStripModel::kNoTab, SpaceForTab(target, tab.get()));
  if (!space) return;
  if (source) CloseLibrary(source.get());
  CloseLibrary(target);
  if (!SwitchSpace(target, *space)) return;
  if (open) {
    auto* model = target->GetTabStripModel();
    const int index = model->GetIndexOfTab(tab.get());
    if (index == TabStripModel::kNoTab) return;
    if (SnoozeUntil(tab->GetContents()) != 0) SetSnoozeUntil(tab.get(), 0);
    LoadStashed(tab->GetContents());
    model->ActivateTabAt(model->GetIndexOfTab(tab.get()));
    RefreshSpaces(target);
  }
  if (source && source.get() != target) HandOffToWindow(source.get(), target);
  else if (target->GetWindow()) target->GetWindow()->Activate();
}

// The wake button at a row's right end: it tells its row when the keyboard comes to it and when it goes, for the row shows the slashed alarm clock while either has the keyboard, and must put the
// alarm clock and its time back when neither has (the row sees only its own focus).
class SleepingWakeButton : public views::ImageButton {
  METADATA_HEADER(SleepingWakeButton, views::ImageButton)
 public:
  SleepingWakeButton(PressedCallback press, base::RepeatingClosure focus_changed, SnoozeRowSurface surface)
      : views::ImageButton(std::move(press)), focus_changed_(std::move(focus_changed)), surface_(surface) {}
  KeyClickAction GetKeyClickActionForEvent(const ui::KeyEvent& event) override {
    const bool plain_return = event.key_code() == ui::VKEY_RETURN && !event.IsControlDown() &&
                              !event.IsAltDown() && !event.IsCommandDown() && !event.IsShiftDown();
    if (SnoozeWakeHandlesReturn(surface_, plain_return))
      return KeyClickAction::kOnKeyPress;
    return views::ImageButton::GetKeyClickActionForEvent(event);
  }
  void OnFocus() override {
    views::ImageButton::OnFocus();
    focus_changed_.Run();
  }
  void OnBlur() override {
    views::ImageButton::OnBlur();
    focus_changed_.Run();
  }

 private:
  base::RepeatingClosure focus_changed_;
  const SnoozeRowSurface surface_;
};
BEGIN_METADATA(SleepingWakeButton)
END_METADATA

}  // namespace

SnoozeRowIndicator::SnoozeRowIndicator(const std::u16string& text, base::RepeatingClosure wake,
                                       views::ContextMenuController* row_menu, SnoozeRowSurface surface) {
  const bool sidebar = surface == SnoozeRowSurface::kSidebarSection;
  const ui::ColorId accent = sidebar ? kSidebarSnoozeForeground : ui::kColorSysPrimary;
  const ui::ColorId button_ink = sidebar ? kSidebarSnoozeForeground : kColorToolbarButtonIcon;
  SetPreferredSize(gfx::Size(64, 28));
  auto* trailing_layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
  trailing_layout->set_main_axis_alignment(views::BoxLayout::MainAxisAlignment::kEnd);
  trailing_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  rest_ = AddChildView(std::make_unique<views::View>());
  auto* rest_layout = rest_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 4));
  rest_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
  auto* clock = rest_->AddChildView(std::make_unique<views::ImageView>());
  clock->SetImage(ui::ImageModel::FromVectorIcon(kAlarmClockIcon, accent, 16));
  clock->GetViewAccessibility().SetIsIgnored(true);
  label_ = rest_->AddChildView(std::make_unique<views::Label>(text));
  label_->SetFontList(sidebar ? gfx::FontList().DeriveWithSizeDelta(-1)
                              : gfx::FontList().DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
  label_->SetSubpixelRenderingEnabled(false);
  label_->SetEnabledColor(accent);
  label_->GetViewAccessibility().SetIsIgnored(true);
  rest_->SetCanProcessEventsWithinSubtree(false);
  label_->SetVisible(!text.empty());
  if (!wake) {
    // A due row keeps its text on hover, even over the stronger accessibility highlight.
    if (sidebar) {
      rest_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(2, 4)));
      rest_->SetBackground(views::CreateRoundedRectBackground(kSidebarDueBackground, 6));
    }
    SetCanProcessEventsWithinSubtree(false);
    return;
  }
  wake_ = AddChildView(std::make_unique<SleepingWakeButton>(std::move(wake), base::BindRepeating(&SnoozeRowIndicator::Update, base::Unretained(this)), surface));
  wake_->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(kAlarmClockOffIcon, button_ink, 18));
  wake_->SetImageModel(views::Button::STATE_HOVERED, ui::ImageModel::FromVectorIcon(kAlarmClockOffIcon, accent, 18));
  wake_->SetImageModel(views::Button::STATE_PRESSED, ui::ImageModel::FromVectorIcon(kAlarmClockOffIcon, accent, 18));
  wake_->SetImageHorizontalAlignment(views::ImageButton::ALIGN_CENTER);
  wake_->SetImageVerticalAlignment(views::ImageButton::ALIGN_MIDDLE);
  wake_->SetPreferredSize(gfx::Size(28, 28));
  wake_->SetTooltipText(AllSnoozedWakeName());
  wake_->GetViewAccessibility().SetName(AllSnoozedWakeName());
  // The button's focus behaviour is the platform's own (Chromium's buttons take the keyboard in the tab order where the platform's keyboard access has it so, and with Full Keyboard Access on this
  // computer): once it is shown (the row has the keyboard) the next Tab reaches it. A right click on it opens the row's menu, as one on the row does.
  wake_->set_context_menu_controller(row_menu);
  wake_->SetVisible(false);
}

void SnoozeRowIndicator::Update() {
  if (!parent()) return;
  const auto display = SnoozeRowDisplayFor(wake_ != nullptr, !label_->GetText().empty(),
                                           parent()->IsMouseHovered(), parent()->HasFocus(),
                                           wake_ && wake_->HasFocus());
  if (wake_) wake_->SetVisible(display == SnoozeRowDisplay::kWake);
  rest_->SetVisible(display != SnoozeRowDisplay::kWake);
  label_->SetVisible(display == SnoozeRowDisplay::kClockAndText);
}
void SnoozeRowIndicator::FocusWakeButton() {
  if (wake_ && wake_->GetVisible()) wake_->RequestFocus();
}

void SnoozeRowIndicator::OnBoundsChanged(const gfx::Rect& previous) {
  views::View::OnBoundsChanged(previous);
  // The sidebar can rebuild the row underneath a stationary pointer as the time changes.
  Update();
}
BEGIN_METADATA(SnoozeRowIndicator)
END_METADATA

namespace {
class SleepingRow : public LibraryTextButton, public views::ContextMenuController {
  METADATA_HEADER(SleepingRow, LibraryTextButton)
 public:
  using MenuCallback = base::RepeatingCallback<void(size_t, const gfx::Point&, ui::mojom::MenuSourceType)>;
  SleepingRow(Profile* profile, size_t index, base::RepeatingClosure press, MenuCallback menu, base::RepeatingClosure wake, const GURL& address,
              const std::u16string& title, const AllSnoozedRow& row)
      : LibraryTextButton(std::move(press), u""), index_(index), menu_(std::move(menu)) {
    label()->SetVisible(false);
    image_container_view()->SetVisible(false);
    SetBorder(views::CreateEmptyBorder(gfx::Insets()));
    SetMinSize(gfx::Size(0, 56));
    // Entered and left for the row as a whole, not for each part under the pointer (the wake button at its right is one).
    SetNotifyEnterExitOnChild(true);
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal,
                                                                       gfx::Insets::TLBR(8, 10, 8, 10), 12));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    icon_ = AddChildView(std::make_unique<views::ImageView>());
    icon_->SetImage(ui::ImageModel::FromVectorIcon(vector_icons::kGlobeIcon, kColorToolbarButtonIcon, 20));
    icon_->SetPreferredSize(gfx::Size(24, 24));
    auto* labels = AddChildView(std::make_unique<views::View>());
    labels->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 3));
    layout->SetFlexForView(labels, 1);
    auto* heading = labels->AddChildView(std::make_unique<views::Label>(title));
    heading->SetFontList(gfx::FontList().DeriveWithSizeDelta(2));
    heading->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    heading->SetSubpixelRenderingEnabled(false);
    heading->SetElideBehavior(gfx::ELIDE_TAIL);
    heading->SetEnabledColor(kColorToolbarButtonIcon);
    auto* place = labels->AddChildView(std::make_unique<views::Label>(row.place));
    place->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
    place->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    place->SetSubpixelRenderingEnabled(false);
    place->SetElideBehavior(gfx::ELIDE_TAIL);
    place->SetEnabledColor(kColorToolbarButtonIcon);
    // The right end: the alarm clock and the time left in the theme's accent, and, under the pointer or with the keyboard on the row, the alarm clock with a slash in their place: pressing it is Wake
    // Now. Lucide's icons (crescent/snooze_icon.h). The room is fixed, the two take turns in it.
    indicator_ = AddChildView(std::make_unique<SnoozeRowIndicator>(row.left, std::move(wake), this, SnoozeRowSurface::kCardOrPage));
    // The title is the row's label and what a screen reader says after it is its value, "snoozed, 45m left, in Home". The tooltip is the title as well, so that it is not also read as a description
    // (setting a tooltip after a description would drop the description).
    SetTooltipText(title);
    GetViewAccessibility().SetName(title);
    GetViewAccessibility().SetValue(row.value);
    set_context_menu_controller(this);
    // A row of the sidebar's lists the arrows leave alone (crescent/sidebar_keys.h): Down does not take the focus onto it.
    if (kAllSnoozedRowIsATabRow) MarkSidebarTabRow(this);
    if (auto* service = FaviconServiceFactory::GetForProfile(profile, ServiceAccessType::EXPLICIT_ACCESS); service && address.is_valid()) {
      service->GetFaviconImageForPageURL(
          address,
          base::BindOnce(
              [](base::WeakPtr<SleepingRow> row, const favicon_base::FaviconImageResult& result) {
                if (row && !result.image.IsEmpty()) row->icon_->SetImage(ui::ImageModel::FromImage(result.image));
              },
              weak_.GetWeakPtr()),
          &tasks_);
    }
  }
  // Return opens no row of the sidebar's lists (crescent/sidebar_keys.h); Space presses it, as any button, and a screen reader's own action does.
  KeyClickAction GetKeyClickActionForEvent(const ui::KeyEvent& event) override {
    const KeyClickAction action = LibraryTextButton::GetKeyClickActionForEvent(event);
    return SidebarRowKeyPresses(event.key_code() == ui::VKEY_RETURN, action != KeyClickAction::kNone) ? action : KeyClickAction::kNone;
  }
  void ShowContextMenuForViewImpl(views::View*, const gfx::Point& point, ui::mojom::MenuSourceType source) override {
    menu_.Run(index_, point, source);
  }
  // The pointer, the keyboard: which of the alarm clock with its time and the wake button shows (all_snoozed_policy.h SnoozeRowDisplayFor).
  void StateChanged(ButtonState old_state) override {
    LibraryTextButton::StateChanged(old_state);
    UpdateTrailing();
  }
  void OnMouseEntered(const ui::MouseEvent& event) override {
    LibraryTextButton::OnMouseEntered(event);
    UpdateTrailing();
  }
  void OnMouseExited(const ui::MouseEvent& event) override {
    LibraryTextButton::OnMouseExited(event);
    UpdateTrailing();
  }
  void OnFocus() override {
    LibraryTextButton::OnFocus();
    UpdateTrailing();
  }
  void OnBlur() override {
    LibraryTextButton::OnBlur();
    UpdateTrailing();
  }

 private:
  void UpdateTrailing() {
    if (indicator_) indicator_->Update();
  }

  const size_t index_;
  MenuCallback menu_;
  raw_ptr<views::ImageView> icon_;
  raw_ptr<SnoozeRowIndicator> indicator_ = nullptr;
  base::CancelableTaskTracker tasks_;
  base::WeakPtrFactory<SleepingRow> weak_{this};
};
BEGIN_METADATA(SleepingRow)
END_METADATA

class AllSnoozedView;
// The Snoozed pages alive now: a Library page that is built again in place (the page you are on, chosen again) makes the new view while the old one is still shown, and the new one starts with the
// filters the old one had, and its panel open or folded as it was.
std::vector<AllSnoozedView*>& LiveSnoozedPages() {
  static base::NoDestructor<std::vector<AllSnoozedView*>> pages;
  return *pages;
}

// The panel's list, as the Library's page (no hooks) or as the body of the tab strip's Snoozed card (hooks: the card closes on a row action and stays while a row's menu is open). The page has a
// search field and a filter panel at its top, as the Archived Tabs page has; the card has neither.
class AllSnoozedView : public views::View, public views::TextfieldController, public ui::SimpleMenuModel::Delegate, public BrowserCollectionObserver {
  METADATA_HEADER(AllSnoozedView, views::View)
 public:
  static constexpr int kCardWidth = 380;
  static constexpr int kCardMaxRows = 6;
  explicit AllSnoozedView(BrowserWindowInterface* browser, std::optional<SnoozedCardHooks> hooks = std::nullopt)
      : window_(browser->GetWeakPtr()), hooks_(std::move(hooks)), menu_(this), reminders_(this) {
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, hooks_ ? gfx::Insets::VH(2, 2) : gfx::Insets::VH(8, 8), 8));
    // The card's bubble carries the title; the page has its own.
    if (!hooks_) {
      auto* title = AddChildView(std::make_unique<views::Label>(AllSnoozedTitle()));
      title->SetFontList(gfx::FontList().DeriveWithSizeDelta(6).DeriveWithWeight(gfx::Font::Weight::BOLD));
      title->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      title->SetSubpixelRenderingEnabled(false);
      title->SetEnabledColor(kColorToolbarButtonIcon);
      title->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(6, 6, 2, 6)));
      title->GetViewAccessibility().SetRole(ax::mojom::Role::kHeading);
      // The filters (and whether their panel is open) of the view this one replaces in place stay.
      for (AllSnoozedView* old : LiveSnoozedPages()) {
        if (old->window_.get() != browser) continue;
        filter_ = old->filter_;
        filters_open_ = old->filters_open_;
      }
      LiveSnoozedPages().push_back(this);
      keyboard_ = std::make_unique<LibraryKeyboardWatch>(this);
      auto* header = AddChildView(std::make_unique<views::View>());
      auto* header_layout = header->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 6));
      search_ = header->AddChildView(std::make_unique<LibrarySearchField>());
      search_->SetFontList(gfx::FontList().DeriveWithSizeDelta(2));
      header_layout->SetFlexForView(search_, 1);
      filter_button_ = header->AddChildView(std::make_unique<LibraryTextButton>(base::BindRepeating(&AllSnoozedView::ToggleFilters, weak_.GetWeakPtr()), ArchiveFilterButtonText(0)));
      // Focusable even without full keyboard access (macOS): Esc and the return of focus from the panel need it.
      filter_button_->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
      UseLibraryRing(filter_button_, 10, keyboard_->GetWeakPtr());
      filter_button_->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(vector_icons::kFilterOldIcon, kColorToolbarButtonIcon, 18));
      search_->SetPlaceholderText(AllSnoozedSearchPlaceholder());
      search_->GetViewAccessibility().SetName(AllSnoozedSearchName());
      search_->set_controller(this);
    }
    auto scroll = std::make_unique<views::ScrollView>();
    crescent::UseSubtleScrollBars(scroll.get());
    scroll->SetBackgroundColor(std::nullopt);
    // The card is as tall as its rows, to a few of them (then it scrolls); the page fills its body.
    if (hooks_) scroll->ClipHeightTo(56, 56 * kCardMaxRows + 6 * (kCardMaxRows - 1));
    else scroll->ClipHeightTo(0, 2000);
    auto rows = std::make_unique<views::View>();
    rows->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 6));
    if (hooks_) {
      rows_ = scroll->SetContents(std::move(rows));
    } else {
      // The filter panel and the rows share the one scroller, so many Space chips can never take the page from the results.
      auto content = std::make_unique<views::View>();
      content->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(), 8));
      BuildFilterPanel(content.get());
      rows_ = content->AddChildView(std::move(rows));
      scroll->SetContents(std::move(content));
    }
    layout->SetFlexForView(AddChildView(std::move(scroll)), 1);
    // The times left count down and a pin comes due while the panel is open, and another window may have changed one.
    tick_.Start(FROM_HERE, base::Seconds(20), base::BindRepeating(&AllSnoozedView::Tick, base::Unretained(this)));
    // A window that closes takes its copies of the pins with it, and the copy that won the tie may be among them: the rows look again as soon as it is gone, not at the next tick.
    if (GlobalBrowserCollection* browsers = GlobalBrowserCollection::GetInstance()) browsers_observation_.Observe(browsers);
    Rebuild();
  }
  ~AllSnoozedView() override { std::erase(LiveSnoozedPages(), this); }
  // views::TextfieldController: what is typed in the search field is applied to the list found last.
  void ContentsChanged(views::Textfield*, const std::u16string&) override { Refilter(); }
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    if (panel_) panel_->SetBackground(views::CreateRoundedRectBackground(SkColorSetA(GetColorProvider()->GetColor(kColorToolbarButtonIcon), 16), 12));
  }
  // Esc folds an open filter panel (before the Library sees it).
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    if (event.key_code() == ui::VKEY_ESCAPE && filters_open_) {
      SetFiltersOpen(false);
      return true;
    }
    return views::View::OnKeyPressed(event);
  }
  // BrowserCollectionObserver
  void OnBrowserClosed(BrowserWindowInterface*) override { Schedule(); }
  // The sidebar's Snoozed section was rebuilt, or one of the panel's own actions changed a pin: look again, after the call that said so is over.
  void Schedule() {
    if (queued_) return;
    queued_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&AllSnoozedView::Rebuild, weak_.GetWeakPtr()));
  }
  gfx::Size CalculatePreferredSize(const views::SizeBounds& available) const override {
    gfx::Size size = views::View::CalculatePreferredSize(available);
    if (hooks_) size.set_width(kCardWidth);
    return size;
  }

  // ui::SimpleMenuModel::Delegate
  void MenuClosed(ui::SimpleMenuModel* source) override {
    if (source == &menu_ && hooks_ && hooks_->menu) hooks_->menu.Run(false);
  }
  bool IsCommandIdEnabled(int command) const override {
    const SleepingPin* pin = MenuPin();
    if (!pin || !pin->tab) return false;
    if (command == kUnpin) {
      auto* window = pin->tab->GetBrowserWindowInterface();
      return window && window->GetTabStripModel()->GetIndexOfTab(pin->tab.get()) != TabStripModel::kNoTab && pin->tab->IsPinned();
    }
    return true;
  }
  void ExecuteCommand(int command, int) override {
    const SleepingPin* pin = MenuPin();
    if (!pin || !pin->tab) return;
    base::WeakPtr<tabs::TabInterface> tab = pin->tab;
    // The card closes with the action (a row's menu is part of it).
    if (hooks_ && hooks_->acted) hooks_->acted.Run();
    if (command >= kPresetBase && command < kPresetBase + static_cast<int>(presets_.size())) {
      const int64_t until = presets_[static_cast<size_t>(command - kPresetBase)].until_ms;
      After(base::BindOnce([](base::WeakPtr<tabs::TabInterface> tab, int64_t until) { if (tab) SnoozeTab(tab.get(), until); }, tab, until));
      return;
    }
    switch (command) {
      case kWake:
        After(base::BindOnce([](base::WeakPtr<tabs::TabInterface> tab) { if (tab) WakeTab(tab.get()); }, tab));
        break;
      case kCustom:
        // After the menu has closed, as the tab menu's own Custom… is.
        base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
            FROM_HERE, base::BindOnce(
                           [](base::WeakPtr<AllSnoozedView> view, base::WeakPtr<tabs::TabInterface> tab) {
                             if (!tab || !tab->GetBrowserWindowInterface()) return;
                             ShowSnoozeCustom(tab->GetBrowserWindowInterface(),
                                              base::BindOnce(
                                                  [](base::WeakPtr<AllSnoozedView> view, base::WeakPtr<tabs::TabInterface> tab, int64_t until) {
                                                    if (tab) SnoozeTab(tab.get(), until);
                                                    if (view) view->Schedule();
                                                  },
                                                  view, tab));
                           },
                           weak_.GetWeakPtr(), tab));
        break;
      case kShow:
        base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&GoToSleepingPin, window_, tab, /*open=*/false));
        break;
      case kUnpin:
        After(base::BindOnce(
            [](base::WeakPtr<tabs::TabInterface> tab) {
              // This pin and no other: it no longer sleeps (a Today tab has no snooze) and is a Today tab. The tab menu's "Unpin" toggles the whole selection of tabs, which another action may have
              // added this pin to since the menu was opened, and pins a tab that is not pinned (all_snoozed_policy.h AllSnoozedUnpins).
              if (!tab || !tab->GetBrowserWindowInterface()) return;
              auto* model = tab->GetBrowserWindowInterface()->GetTabStripModel();
              if (model->GetIndexOfTab(tab.get()) == TabStripModel::kNoTab || !AllSnoozedUnpins(tab->IsPinned())) return;
              SetSnoozeUntil(tab.get(), 0);
              model->SetTabPinned(tab->GetHandle(), false);
              if (tab && !tab->IsPinned() && tab->GetBrowserWindowInterface())
                PlayInteractionFeedback(tab->GetBrowserWindowInterface()->GetProfile(), /*reorder=*/false);
            },
            tab));
        break;
      default:
        break;
    }
  }

 private:
  enum { kWake = 1, kShow, kUnpin, kCustom, kRemind, kPresetBase = 100 };

  // Wake Now for the row at `index`: what the row menu's item does, for the pin that row shows.
  void WakeRow(size_t index) {
    if (index >= shown_.found.rows.size()) return;
    menu_for_ = index;
    ExecuteCommand(kWake, 0);
  }
  const SleepingPin* MenuPin() const { return menu_for_ < shown_.found.rows.size() ? &shown_.found.pins[shown_.found.rows[menu_for_].pin] : nullptr; }
  // `action` runs once the menu is gone, then the rows are made again, so that the list is what the person's last action left.
  void After(base::OnceClosure action) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
                       [](base::WeakPtr<AllSnoozedView> view, base::OnceClosure action) {
                         std::move(action).Run();
                         if (!view) return;
                         view->Schedule();
                         // An action that finishes later (Unpin settles the tab strip) is looked at again a moment after.
                         base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
                             FROM_HERE, base::BindOnce(&AllSnoozedView::Rebuild, view->weak_.GetWeakPtr()), base::Milliseconds(800));
                       },
                       weak_.GetWeakPtr(), std::move(action)));
  }

  // Not while a row's menu is open: the rows would go with it, and the menu with them (crescent/snoozed_tab_policy.h SnoozedCardMayRebuild).
  bool MayRebuild() const {
    SnoozedCardState state;
    state.menu_open = runner_ && runner_->IsRunning();
    return SnoozedCardMayRebuild(state);
  }
  void Tick() {
    if (!MayRebuild()) return;  // the next tick looks again
    Look(GatherSleepingPins());
  }
  void Rebuild() {
    queued_ = false;
    if (!MayRebuild()) {
      // The menu is still open: look again a moment after.
      queued_ = true;
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce(&AllSnoozedView::Rebuild, weak_.GetWeakPtr()), base::Milliseconds(500));
      return;
    }
    Look(GatherSleepingPins());
  }
  // What a look at the pins does (crescent/all_snoozed_policy.h AllSnoozedLookFor): a list that is not the one shown is made again; a look that finds the same list leaves the rows as they are (a row
  // that has the keyboard keeps it) but takes the pins it found, for the copy of a pin that won the tie in the last pass may be in a window that has closed since: a row acts on the pin of the pass it
  // was last looked at. The rows hold only their index in the list, so the list is what is replaced.
  void Look(SleepingPins now) {
    if (!hooks_) RefreshChips(now);
    std::vector<bool> kept = KeptRows(now);
    std::string signature = SleepingSignature(now) + "\x1d" + AllSnoozedKeptSignature(kept);
    kept_ = std::move(kept);
    if (shown_.Look(std::move(now), std::move(signature))) BuildRows();
  }
  // Which of the rows of `found` the search and the chips of the filter panel keep (all of them on the card, which has neither). The Wakes chips are cut at the midnights of now.
  std::vector<bool> KeptRows(const SleepingPins& found) const {
    std::vector<bool> kept(found.rows.size(), true);
    if (hooks_) return kept;
    const int64_t now_ms = NowMs();
    const AllSnoozedDayEdges edges = AllSnoozedEdgesAt(now_ms);
    const std::u16string_view query = search_ ? search_->GetText() : std::u16string_view();
    for (size_t i = 0; i < found.rows.size(); ++i) {
      const SleepingPin& pin = found.pins[found.rows[i].pin];
      kept[i] = AllSnoozedFilterKeeps(filter_, pin.line, AllSnoozedWakeOf(pin.line.until_ms, now_ms, edges)) &&
                AllSnoozedSearchKeeps(query, pin.line.title, base::UTF8ToUTF16(DisplaySpec(pin.address)));
    }
    return kept;
  }
  // The search or a chip changed: the rows of the list found last are made again with what is kept now, and the list counts as shown with it (a look that finds the same list leaves them alone).
  void Refilter() {
    kept_ = KeptRows(shown_.found);
    shown_.signature = SleepingSignature(shown_.found) + "\x1d" + AllSnoozedKeptSignature(kept_);
    BuildRows();
  }
  // The rows of the list found last (shown_.found), made new.
  void BuildRows() {
    menu_for_ = static_cast<size_t>(-1);
    runner_.reset();
    rows_->RemoveAllChildViews();
    if (shown_.found.rows.empty()) {
      auto* empty = rows_->AddChildView(std::make_unique<views::View>());
      auto* layout = empty->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(48, 24), 8));
      layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
      auto* glyph = empty->AddChildView(std::make_unique<views::ImageView>());
      glyph->SetImage(ui::ImageModel::FromVectorIcon(kAlarmIcon, kColorToolbarButtonIcon, 34));
      auto* heading = empty->AddChildView(std::make_unique<views::Label>(AllSnoozedEmptyTitle()));
      heading->SetFontList(gfx::FontList().DeriveWithSizeDelta(3).DeriveWithWeight(gfx::Font::Weight::BOLD));
      heading->SetSubpixelRenderingEnabled(false);
      heading->SetEnabledColor(kColorToolbarButtonIcon);
      auto* detail = empty->AddChildView(std::make_unique<views::Label>(AllSnoozedEmptyDetail()));
      detail->SetMultiLine(true);
      detail->SetHorizontalAlignment(gfx::ALIGN_CENTER);
      detail->SetSubpixelRenderingEnabled(false);
      detail->SetEnabledColor(kColorToolbarButtonIcon);
      empty->GetViewAccessibility().SetName(AllSnoozedEmptyTitle() + u". " + AllSnoozedEmptyDetail());
    }
    // Pins are asleep but the search and the chips keep none of them.
    if (!shown_.found.rows.empty() && !std::ranges::any_of(kept_, [](bool one) { return one; })) {
      auto* none = rows_->AddChildView(std::make_unique<views::Label>(AllSnoozedNoMatch()));
      none->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      none->SetSubpixelRenderingEnabled(false);
      none->SetEnabledColor(kColorToolbarButtonIcon);
      none->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(8, 10, 8, 10)));
    }
    for (size_t i = 0; i < shown_.found.rows.size(); ++i) {
      const SleepingPin& pin = shown_.found.pins[shown_.found.rows[i].pin];
      if (!pin.profile || i >= kept_.size() || !kept_[i]) continue;
      rows_->AddChildView(std::make_unique<SleepingRow>(
          pin.profile.get(), i,
          base::BindRepeating(
              [](base::WeakPtr<AllSnoozedView> view, size_t index) {
                if (!view || index >= view->shown_.found.rows.size()) return;
                const SleepingPin& pin = view->shown_.found.pins[view->shown_.found.rows[index].pin];
                // After the button's callback has returned: the panel and its rows go with it.
                base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
                    FROM_HERE, base::BindOnce(&GoToSleepingPin, view->window_, pin.tab, /*open=*/true));
                if (view->hooks_ && view->hooks_->acted) view->hooks_->acted.Run();
              },
              weak_.GetWeakPtr(), i),
          base::BindRepeating(&AllSnoozedView::ShowMenu, base::Unretained(this)),
          // The wake button: the row menu's own Wake Now (after the button's callback has returned, as the menu's is).
          base::BindRepeating(&AllSnoozedView::WakeRow, weak_.GetWeakPtr(), i), pin.address, pin.line.title, shown_.found.rows[i]));
    }
    if (const std::u16string note = AllSnoozedNote(shown_.found.profiles, shown_.found.listed); !note.empty()) {
      auto* label = rows_->AddChildView(std::make_unique<views::Label>(note));
      label->SetMultiLine(true);
      label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
      label->SetSubpixelRenderingEnabled(false);
      label->SetEnabledColor(kColorToolbarButtonIcon);
      label->SetBorder(views::CreateEmptyBorder(gfx::Insets::TLBR(8, 10, 8, 10)));
    }
    InvalidateLayout();
    if (hooks_ && hooks_->resized) hooks_->resized.Run();
  }

  // ---- The page's filter panel (the Archived Tabs page's, with the rows Profiles, Spaces and Wakes) ----
  // The panel that unfolds under the search field (Filter, Done, Esc): a title with Done, and a row of chips for each question. The chips of Profiles and Spaces follow what the list found
  // (RefreshChips); the Wakes chips are always the same four.
  void BuildFilterPanel(views::View* parent) {
    panel_ = parent->AddChildView(std::make_unique<views::View>());
    panel_->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::VH(10, 12), 8));
    panel_->GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    panel_->GetViewAccessibility().SetName(AllSnoozedFilterName());
    AddLibraryFilterTitle(panel_, AllSnoozedFilterName(), base::BindRepeating(&AllSnoozedView::FoldFilters, weak_.GetWeakPtr()), keyboard_->GetWeakPtr());
    profile_row_ = AddLibraryFilterSection(panel_, u"Profiles");
    SetLibraryFilterSectionVisible(profile_row_, false);
    space_row_ = AddLibraryFilterSection(panel_, u"Spaces");
    SetLibraryFilterSectionVisible(space_row_, false);
    wake_row_ = AddLibraryFilterSection(panel_, u"Wakes");
    for (const AllSnoozedWake wake : kAllSnoozedWakes) {
      const std::u16string words = AllSnoozedWakeWords(wake);
      wake_row_->AddChildView(std::make_unique<LibraryFilterChip>(keyboard_->GetWeakPtr(), words, words, filter_.wakes.contains(wake),
          base::BindRepeating(&AllSnoozedView::SetWakeChip, weak_.GetWeakPtr(), wake)));
    }
    panel_->SetVisible(filters_open_);
    UpdateFilterButton();
  }
  // Makes the chips of `row` the `chips`, each on when the filter says so. The chips are made again only when what they say changed (a pass that finds the same Profiles and Spaces leaves them, and the
  // keyboard on one of them, alone); if one that had the keyboard is gone, the first chip of the panel gets it.
  void SetChips(LibraryChipWrap* row, std::vector<AllSnoozedChip>& shown, std::vector<AllSnoozedChip> chips, const std::set<std::string>& on, bool profiles) {
    if (chips == shown) return;
    bool had_focus = false;
    for (const auto& child : row->children()) had_focus = had_focus || child->HasFocus();
    row->RemoveAllChildViews();
    shown = std::move(chips);
    for (const AllSnoozedChip& chip : shown) {
      row->AddChildView(std::make_unique<LibraryFilterChip>(keyboard_->GetWeakPtr(), chip.text, chip.name, on.contains(chip.key),
          base::BindRepeating(profiles ? &AllSnoozedView::SetProfileChip : &AllSnoozedView::SetSpaceChip, weak_.GetWeakPtr(), chip.key)));
    }
    if (had_focus && FirstChip()) FirstChip()->RequestFocus();
  }
  // The chips of Profiles and Spaces for the list found: the Profiles row only when more than one Profile is listed. A chip that is no longer offered leaves the filter.
  void RefreshChips(const SleepingPins& found) {
    if (!panel_) return;
    std::vector<AllSnoozedChip> profiles = AllSnoozedShowsProfileRow(found.listed) ? found.profile_chips : std::vector<AllSnoozedChip>();
    std::vector<AllSnoozedChip> spaces = AllSnoozedSpaceChips(found.space_options, found.profiles);
    std::set<std::string> profile_keys, space_keys;
    for (const auto& chip : profiles) profile_keys.insert(chip.key);
    for (const auto& chip : spaces) space_keys.insert(chip.key);
    AllSnoozedPruneFilter(filter_, profile_keys, space_keys);
    SetChips(profile_row_, profile_chips_, std::move(profiles), filter_.profiles, /*profiles=*/true);
    SetChips(space_row_, space_chips_, std::move(spaces), filter_.spaces, /*profiles=*/false);
    SetLibraryFilterSectionVisible(profile_row_, !profile_chips_.empty());
    SetLibraryFilterSectionVisible(space_row_, !space_chips_.empty());
    UpdateFilterButton();
  }
  // The chip the keyboard goes to when the panel opens: the first of the rows shown.
  views::View* FirstChip() {
    for (LibraryChipWrap* row : {profile_row_.get(), space_row_.get(), wake_row_.get()})
      if (row && row->GetVisible() && !row->children().empty()) return row->children().front().get();
    return nullptr;
  }
  void SetProfileChip(std::string key, bool on) {
    if (on) filter_.profiles.insert(key);
    else filter_.profiles.erase(key);
    FilterChanged();
  }
  void SetSpaceChip(std::string key, bool on) {
    if (on) filter_.spaces.insert(key);
    else filter_.spaces.erase(key);
    FilterChanged();
  }
  void SetWakeChip(AllSnoozedWake wake, bool on) {
    if (on) filter_.wakes.insert(wake);
    else filter_.wakes.erase(wake);
    FilterChanged();
  }
  void FilterChanged() {
    UpdateFilterButton();
    Refilter();
  }
  // The Filter button shows the panel (selected while it is open) and, folded, that chips are on (selected, with their number).
  void UpdateFilterButton() {
    if (!filter_button_) return;
    const size_t on = filter_.count();
    filter_button_->SetText(ArchiveFilterButtonText(on));
    filter_button_->SetSelected(filters_open_ || on > 0);
    filter_button_->GetViewAccessibility().SetName(on ? AllSnoozedFilterName() + u", " + base::NumberToString16(on) + u" on" : AllSnoozedFilterName());
    if (filters_open_) filter_button_->GetViewAccessibility().SetIsExpanded();
    else filter_button_->GetViewAccessibility().SetIsCollapsed();
  }
  void ToggleFilters() { SetFiltersOpen(!filters_open_); }
  void FoldFilters() { SetFiltersOpen(false); }
  void SetFiltersOpen(bool open) {
    if (open == filters_open_) return;
    filters_open_ = open;
    panel_->SetVisible(open);
    UpdateFilterButton();
    InvalidateLayout();
    // Opened, the keyboard goes into the panel (so Esc reaches this view, also after a click with the mouse); folded, back to the Filter button.
    if (open) {
      if (views::View* first = FirstChip()) first->RequestFocus();
    } else {
      filter_button_->RequestFocus();
    }
  }

  void ShowMenu(size_t index, const gfx::Point& point, ui::mojom::MenuSourceType source) {
    if (!GetWidget() || index >= shown_.found.rows.size() || (runner_ && runner_->IsRunning())) return;
    menu_for_ = index;
    menu_.Clear();
    reminders_.Clear();
    presets_ = SnoozePresets(base::Time::Now());
    int command = kPresetBase;
    for (const auto& preset : presets_) {
      const base::Time at = base::Time::FromMillisecondsSinceUnixEpoch(preset.until_ms);
      std::u16string time = base::TimeFormatTimeOfDay(at);
      if (preset.weekday) {
        base::Time::Exploded local;
        at.LocalExplode(&local);
        time = SnoozeWeekday(local.day_of_week) + u" " + time;
      }
      reminders_.AddItem(command++, preset.title + u" (" + time + u")");
    }
    reminders_.AddSeparator(ui::NORMAL_SEPARATOR);
    reminders_.AddItem(kCustom, u"Custom…");
    menu_.AddItemWithIcon(kWake, u"Wake Now", ui::ImageModel::FromVectorIcon(kAlarmIcon, ui::kColorMenuIcon, 16));
    menu_.AddSubMenu(kRemind, u"Remind Me", &reminders_);
    menu_.AddItem(kShow, u"Show in Space");
    menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    menu_.AddItem(kUnpin, u"Unpin");
    runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::CONTEXT_MENU | views::MenuRunner::HAS_MNEMONICS);
    if (hooks_ && hooks_->menu) hooks_->menu.Run(true);
    runner_->RunMenuAt(GetWidget(), nullptr, gfx::Rect(point, gfx::Size()), views::MenuAnchorPosition::kTopLeft, source);
  }

  SnoozedWindow window_;
  std::optional<SnoozedCardHooks> hooks_;
  raw_ptr<views::View> rows_;
  AllSnoozedShown<SleepingPins> shown_;
  // Which rows of shown_.found the search and the chips keep (the page's; the card keeps all).
  std::vector<bool> kept_;
  // The page's search field and filter panel: what is on, whether it is unfolded, and its views. Keys and clicks anywhere in the page show or hide the rings of the panel's controls.
  AllSnoozedFilter filter_;
  bool filters_open_ = false;
  std::unique_ptr<LibraryKeyboardWatch> keyboard_;
  raw_ptr<LibrarySearchField> search_ = nullptr;
  raw_ptr<LibraryTextButton> filter_button_ = nullptr;
  raw_ptr<views::View> panel_ = nullptr;
  raw_ptr<LibraryChipWrap> profile_row_ = nullptr, space_row_ = nullptr, wake_row_ = nullptr;
  std::vector<AllSnoozedChip> profile_chips_, space_chips_;  // the chips the rows show
  base::RepeatingTimer tick_;
  bool queued_ = false;
  size_t menu_for_ = static_cast<size_t>(-1);
  std::vector<SnoozePreset> presets_;
  ui::SimpleMenuModel menu_, reminders_;
  std::unique_ptr<views::MenuRunner> runner_;
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> browsers_observation_{this};
  base::WeakPtrFactory<AllSnoozedView> weak_{this};
};
BEGIN_METADATA(AllSnoozedView)
END_METADATA

}  // namespace

std::unique_ptr<views::View> CreateAllSnoozedPanel(BrowserWindowInterface* browser) { return std::make_unique<AllSnoozedView>(browser); }
std::unique_ptr<views::View> CreateAllSnoozedCard(BrowserWindowInterface* browser, SnoozedCardHooks hooks) {
  return std::make_unique<AllSnoozedView>(browser, std::move(hooks));
}
namespace {
// What window the entry's rules (crescent/snoozed_tab_policy.h) are asked about: `strip_on_screen` is whether the horizontal strip is the one drawn.
SnoozedTabWindow SnoozedKindOf(BrowserWindowInterface* window, bool strip_on_screen) {
  return SnoozedTabWindow{.normal = window->GetType() == BrowserWindowInterface::TYPE_NORMAL,
                          .off_the_record = window->GetProfile()->IsOffTheRecord(),
                          .has_spaces = CanUseSpaces(window),
                          .tabs_on_top = strip_on_screen};
}

// Counts every pin asleep now in every normal window that has Spaces, as little as the strip's entry needs of it: the Profile, the identity and the wake time, fed to the counter one at a time. No
// titles, Spaces, folders, addresses or icons, no rows, no list of the pins: one pass over the tabs.
void CountSleepingPins(SnoozedTabCounter& counter) {
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (!window || window->GetType() != BrowserWindowInterface::TYPE_NORMAL || window->GetProfile()->IsOffTheRecord() || !CanUseSpaces(window)) return true;
    const std::string profile = window->GetProfile()->GetPath().BaseName().AsUTF8Unsafe();
    for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
      if (!tab->IsPinned() || tab->IsSplit() || IsFavorite(tab->GetContents()) || !IsTabAsleep(tab)) continue;
      counter.Add(profile, TabArchiveIdentity(tab->GetContents()), SnoozeUntil(tab->GetContents()));
    }
    return true;
  });
}
}  // namespace

bool CanHaveSnoozedTab(BrowserWindowInterface* window) {
  // The cheap refusals first: a private window, or one that is no normal window, is not asked about Spaces.
  if (!window || window->GetType() != BrowserWindowInterface::TYPE_NORMAL || window->GetProfile()->IsOffTheRecord()) return false;
  return SnoozedTabStaysArmed(SnoozedKindOf(window, /*strip_on_screen=*/false));
}

SnoozedSummary SummarizeSnoozed(BrowserWindowInterface* window) {
  SnoozedSummary summary;
  // A window that may not have the entry (a private one, one with no Spaces) is not looked into at all.
  if (!window || !CanHaveSnoozedTab(window)) return summary;
  SnoozedTabCounter counter(NowMs());
  CountSleepingPins(counter);
  const SnoozedTabSummary found = counter.Summary(SnoozedKindOf(window, /*strip_on_screen=*/true));
  summary.count = found.count;
  summary.soonest = found.soonest;
  // What the entry shows is the count and when the first wakes: it changes when either does (the time, once a minute).
  summary.signature = base::NumberToString(found.count) + "|" + base::UTF16ToUTF8(found.soonest);
  return summary;
}
// With tabs on top the panel has no sidebar to show in: the command, the Space menu's item and the sidebar's header all end here, and the strip's Snoozed entry opens its card instead.
void ShowAllSnoozed(BrowserWindowInterface* browser) {
  if (ShowSnoozedTabCard(browser)) return;
  ShowLibraryPage(browser, LibraryPage::kSnoozed);
}
void RefreshAllSnoozedCard(views::View* card) {
  if (auto* list = views::AsViewClass<AllSnoozedView>(card)) list->Schedule();
}
void RefreshAllSnoozedPanel(views::View* root) {
  TRACE_EVENT0("views", "Crescent.RefreshAllSnoozedPanel");
  if (auto* panel = FindLibraryControl<AllSnoozedView>(root)) panel->Schedule();
}
}
