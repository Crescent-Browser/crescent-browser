// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/profile_delete_policy.h"
#include "base/trace_event/trace_event.h"
#include "crescent/window_pins.h"

#include <algorithm>
#include <deque>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/uuid.h"
#include "base/values.h"
#include "base/i18n/rtl.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/strings/escape.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "chrome/browser/lifetime/browser_shutdown.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/sessions/session_restore.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "crescent/profile_restoring.h"
#include "chrome/browser/sessions/tab_restore_service_factory.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/desktop_browser_window_capabilities.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/views/tabs/dragging/tab_drag_controller.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/sessions/core/session_id.h"
#include "components/sessions/core/tab_restore_service.h"
#include "components/sessions/core/tab_restore_types.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "components/url_formatter/url_formatter.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crescent/command_bar.h"
#include "crescent/crash_recovery.h"
#include "crescent/kept_pins.h"
#include "crescent/quick_window.h"
#include "crescent/space_menu.h"
#include "crescent/window_pins_policy.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "ui/base/base_window.h"
#include "url/gurl.h"

namespace crescent {
namespace {

// A request is for a window that opens within this long.
constexpr base::TimeDelta kRequestLifetime = base::Seconds(10);

// Open requests by Profile (compared, never dereferenced): when each was
// made, oldest first.
std::map<const Profile*, std::deque<base::TimeTicks>>& Requests() {
  static base::NoDestructor<std::map<const Profile*, std::deque<base::TimeTicks>>> requests;
  return *requests;
}

void DropOldRequests() {
  const base::TimeTicks now = base::TimeTicks::Now();
  for (auto it = Requests().begin(); it != Requests().end();) {
    while (!it->second.empty() && now - it->second.front() >= kRequestLifetime) it->second.pop_front();
    it = it->second.empty() ? Requests().erase(it) : std::next(it);
  }
}

// What a copy was made as, to tell whether the person has changed it.
struct MadeCopy {
  std::string space, folder;
  std::u16string name, emoji;
  GURL saved;
  bool favorite = false;
  int64_t snooze_until_ms = 0;

  bool operator==(const MadeCopy&) const = default;
};

MadeCopy CopyNow(BrowserWindowInterface* window, tabs::TabInterface* tab) {
  content::WebContents* contents = tab->GetContents();
  return {SpaceForTab(window, tab), TabFolder(contents), PinName(contents), PinEmoji(contents), SavedURL(contents),
          IsFavorite(contents), SnoozeUntil(contents)};
}

// A window filled with copies, for as long as it's open: whether the person
// has changed it since (opened, closed, moved or loaded a tab there, or made
// a split view), and what each copy was made as.
class CopiesWatch : public TabStripModelObserver {
 public:
  CopiesWatch(BrowserWindowInterface* window, SessionID id) : id_(id) {
    window->GetTabStripModel()->AddObserver(this);
  }

  bool untouched() const { return untouched_; }
  bool closing = false;  // CloseCopiesWindow closed it
  int adding = 0;        // > 0 while the fill adds copies
  std::map<std::string, MadeCopy> made;  // by identity

  // TabStripModelObserver:
  void OnTabStripModelChanged(TabStripModel*, const TabStripModelChange& change,
                              const TabStripSelectionChange& selection) override {
    if (adding) return;
    if (change.type() != TabStripModelChange::kSelectionOnly || selection.active_tab_changed()) untouched_ = false;
  }
  void OnSplitTabChanged(const SplitTabChange&) override {
    if (!adding) untouched_ = false;
  }
  void OnTabStripModelDestroyed(TabStripModel*) override;

 private:
  const SessionID id_;
  bool untouched_ = true;
};

std::map<SessionID, std::unique_ptr<CopiesWatch>>& Watches() {
  static base::NoDestructor<std::map<SessionID, std::unique_ptr<CopiesWatch>>> watches;
  return *watches;
}

void CopiesWatch::OnTabStripModelDestroyed(TabStripModel*) {
  // Already detached from the model; deleted once this call has returned.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce([](SessionID id) { Watches().erase(id); }, id_));
}

CopiesWatch* WatchFor(BrowserWindowInterface* window) {
  const auto it = Watches().find(window->GetSessionID());
  return it == Watches().end() ? nullptr : it->second.get();
}

bool IsNormalProfileWindow(BrowserWindowInterface* window, const Profile* profile) {
  return window && window->GetType() == BrowserWindowInterface::TYPE_NORMAL && window->GetProfile() == profile &&
         !window->IsDeleteScheduled() && window->GetTabStripModel();
}

int PinCount(BrowserWindowInterface* window) {
  return window->GetTabStripModel()->IndexOfFirstNonPinnedTab();
}

// Identities of the pins other normal windows of the Profile hold.
std::set<std::string> PinsElsewhere(BrowserWindowInterface* window) {
  std::set<std::string> identities;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* other) {
    if (other == window || !IsNormalProfileWindow(other, window->GetProfile())) return true;
    TabStripModel* model = other->GetTabStripModel();
    for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i)
      identities.insert(TabArchiveIdentity(model->GetTabAtIndex(i)->GetContents()));
    return true;
  });
  return identities;
}

// The pins of one window, ready to copy.
struct Collected {
  std::vector<PinCopy> unique;
  std::map<std::string, SpaceTabSpec> specs;                      // by identity
  std::map<std::string, split_tabs::SplitTabVisualData> layouts;  // by the source's split id
  std::map<std::string, std::string> split_of;                    // pane identity -> source split
};

Collected CollectPins(BrowserWindowInterface* source) {
  Collected out;
  TabStripModel* from = source->GetTabStripModel();
  std::vector<PinCopy> copies;
  for (int i = 0; i < from->IndexOfFirstNonPinnedTab(); ++i) {
    tabs::TabInterface* tab = from->GetTabAtIndex(i);
    content::WebContents* contents = tab->GetContents();
    const GURL saved = SavedURL(contents);
    const GURL url = saved.is_valid() ? saved : contents->GetLastCommittedURL();
    SpaceTabSpec spec;
    spec.identity = TabArchiveIdentity(contents);
    // A pin being closed on purpose, its page still asking whether to leave, is not one of the Profile's pins any more (ForgetPinWhenClosed).
    if (!url.is_valid() || spec.identity.empty() || IsPinClosing(contents)) continue;
    spec.url = url.spec();
    spec.title = PinPageTitle(contents);
    spec.folder = TabFolder(contents);
    spec.name = PinName(contents);
    spec.emoji = PinEmoji(contents);
    spec.pinned = true;
    spec.favorite = IsFavorite(contents);
    spec.snooze_until_ms = SnoozeUntil(contents);
    spec.added_ms = PinAddedMs(contents);
    PinCopy copy{spec.identity, SpaceForTab(source, tab), std::string()};
    if (const auto split = tab->GetSplit()) {
      copy.split = split->ToString();
      if (const auto* data = from->GetSplitData(*split)) out.layouts.emplace(copy.split, *data->visual_data());
    }
    copies.push_back(copy);
    out.specs.emplace(spec.identity, spec);
  }
  out.unique = UniquePins(copies);
  for (const auto& copy : out.unique)
    if (!copy.split.empty()) out.split_of[copy.identity] = copy.split;
  return out;
}

// What the last window of a Profile left behind, by Profile directory: the
// pins a new window copies when every window has been closed (a Mac app
// outlives its windows). Kept up to date as pins change while windows are
// open (SnapshotWatch, NotifyPinChanged); never rewritten by a closing window.
std::map<base::FilePath, Collected>& Snapshots() {
  static base::NoDestructor<std::map<base::FilePath, Collected>> snapshots;
  return *snapshots;
}

// The pins of the snapshot, in its order.
std::vector<RetainedPin> SnapshotPins(Profile* profile) {
  std::vector<RetainedPin> out;
  const auto it = Snapshots().find(profile->GetPath());
  if (it == Snapshots().end()) return out;
  for (const PinCopy& copy : it->second.unique) {
    const auto spec = it->second.specs.find(copy.identity);
    if (spec == it->second.specs.end() || copy.identity.empty()) continue;
    RetainedPin pin;
    pin.identity = copy.identity;
    pin.space = copy.space;
    pin.folder = spec->second.folder;
    pin.url = spec->second.url;
    pin.title = spec->second.title;
    pin.name = spec->second.name;
    pin.emoji = spec->second.emoji;
    pin.added_ms = spec->second.added_ms;
    pin.split = copy.split;
    pin.favorite = spec->second.favorite;
    pin.snooze_until_ms = spec->second.snooze_until_ms;
    out.push_back(std::move(pin));
  }
  return out;
}

// The pins each Profile had kept when the browser last ran (kKeptPinsPref), less any removed since, by Profile directory: read once, which is before anything is written over the preference.
// The snapshot has the newer data of those the windows brought back; the others stay the Profile's (crescent/kept_pins.h). A private window has none of its own.
std::vector<RetainedPin>& CarriedPins(Profile* profile) {
  static base::NoDestructor<std::map<base::FilePath, std::vector<RetainedPin>>> carried;
  static base::NoDestructor<std::vector<RetainedPin>> none;
  if (profile->IsOffTheRecord()) {  // (its directory is the Profile's own: it must not be noted as read, with nothing)
    none->clear();
    return *none;
  }
  const auto [it, first] = carried->try_emplace(profile->GetPath());
  if (first && profile->GetPrefs()->FindPreference(kKeptPinsPref)) it->second = DecodeKeptPins(profile->GetPrefs()->GetList(kKeptPinsPref));
  return it->second;
}

// The title the Profile keeps for the pin `identity` with the page `url`, also from before the browser started; "" when it keeps none.
std::string KeptTitle(Profile* profile, const std::string& identity, const GURL& url) {
  if (profile->IsOffTheRecord() || identity.empty()) return std::string();
  if (const auto it = Snapshots().find(profile->GetPath()); it != Snapshots().end()) {
    const auto spec = it->second.specs.find(identity);
    if (spec != it->second.specs.end() && !spec->second.title.empty() && GURL(spec->second.url) == url) return spec->second.title;
  }
  for (const RetainedPin& pin : CarriedPins(profile))
    if (pin.identity == identity && GURL(pin.url) == url) return pin.title;
  return std::string();
}

// The pins removed from each Profile (SnapshotRemove) since its preferences were last written, by Profile directory.
std::map<base::FilePath, std::set<std::string>>& RemovalsDue() {
  static base::NoDestructor<std::map<base::FilePath, std::set<std::string>>> due;
  return *due;
}
constexpr size_t kMaxRemovedPins = 4096;
static_assert(std::string_view(kSavedURLKey) == kRecoverySavedURLKey && std::string_view(kKeptPinKey) == kRecoveryKeptPinKey &&
              std::string_view(kStashedKey) == kRecoveryStashedKey && std::string_view(kFavoriteKey) == kRecoveryFavoriteKey &&
              std::string_view(kFolderIDKey) == kRecoveryFolderKey && std::string_view(kSnoozeUntilKey) == kRecoverySnoozeKey &&
              std::string_view(kPinAddedKey) == kRecoveryPinAddedKey && std::string_view(kPinOpenedKey) == kRecoveryPinOpenedKey);

// Pages an unpin left open (pin identity, session tab id), by Profile directory, since the preferences were last written.
using LeftOpen = std::vector<std::pair<std::string, int>>;
std::map<base::FilePath, LeftOpen>& LeftOpenDue() {
  static base::NoDestructor<std::map<base::FilePath, LeftOpen>> due;
  return *due;
}
void AddLeftOpen(LeftOpen& list, const std::string& identity, int tab) {
  if (std::ranges::find(list, std::pair(identity, tab)) == list.end()) list.emplace_back(identity, tab);
}
LeftOpen LeftOpenPref(PrefService* prefs) {
  LeftOpen out;
  if (!prefs->FindPreference(kUnpinnedTabsPref)) return out;
  for (const base::Value& entry : prefs->GetList(kUnpinnedTabsPref)) {
    const base::DictValue* dict = entry.GetIfDict();
    const std::string* identity = dict ? dict->FindString("pin") : nullptr;
    const std::optional<int> tab = dict ? dict->FindInt("tab") : std::nullopt;
    if (identity && tab) out.emplace_back(*identity, *tab);
  }
  return out;
}

// The tabs the pins-only start put back, by Profile directory: the id each has now -> what it was in the session it came from (NotePinRestored).
std::map<base::FilePath, std::map<int, SessionOrigin>>& RestoredFrom() {
  static base::NoDestructor<std::map<base::FilePath, std::map<int, SessionOrigin>>> from;
  return *from;
}
// The tab `tab`, which an unpin of `identity` leaves open, as each session may know it.
void NoteOpenTab(LeftOpen& list, const base::FilePath& profile, const std::string& identity, int tab) {
  for (const auto& [pin, id] : UnpinNotes(identity, tab, RestoredFrom()[profile])) AddLeftOpen(list, pin, id);
}

// Writes kUnpinnedTabsPref: what it holds, what has been noted since, and the ordinary tabs still going by a pin in `gone`, for the pins that `removed` still names.
// True when it changed.
bool SaveLeftOpen(Profile* profile, const std::set<std::string>& gone, const std::set<std::string>& removed) {
  PrefService* prefs = profile->GetPrefs();
  if (!prefs->FindPreference(kUnpinnedTabsPref)) return false;
  LeftOpen open = LeftOpenPref(prefs);
  const LeftOpen before = open;
  if (const auto due = LeftOpenDue().find(profile->GetPath()); due != LeftOpenDue().end()) {
    for (const auto& [identity, tab] : due->second) AddLeftOpen(open, identity, tab);
    LeftOpenDue().erase(due);
  }
  if (!gone.empty()) {
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
      if (window->GetProfile() != profile) return true;
      for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
        content::WebContents* contents = tab->GetContents();
        if (tab->IsPinned() || IsPinClosing(contents) || !gone.contains(TabArchiveIdentity(contents))) continue;
        const SessionID id = sessions::SessionTabHelper::IdForTab(contents);
        if (id.is_valid()) NoteOpenTab(open, profile->GetPath(), TabArchiveIdentity(contents), id.id());
      }
      return true;
    });
  }
  std::erase_if(open, [&](const auto& entry) { return !removed.contains(entry.first); });
  if (open.size() > kMaxRemovedPins) open.erase(open.begin(), open.end() - kMaxRemovedPins);
  if (open == before) return false;
  base::ListValue list;
  for (const auto& [identity, tab] : open) list.Append(base::DictValue().Set("pin", identity).Set("tab", tab));
  prefs->SetList(kUnpinnedTabsPref, std::move(list));
  return true;
}

// Whether a report still waiting for its pass says the pin was unpinned (defined with the reports).
bool UnpinReported(const Profile* profile, const std::string& identity);

// Writes what the Profile keeps to its preferences.
void SaveKeptPins(Profile* profile) {
  PrefService* prefs = profile->GetPrefs();
  if (!prefs->FindPreference(kKeptPinsPref)) return;
  std::vector<RetainedPin> pins = WithCarriedPins(SnapshotPins(profile), CarriedPins(profile), {});
  // An unpin just before the browser quits, its pass still to run, is kept too.
  std::erase_if(pins, [&](const RetainedPin& pin) { return UnpinReported(profile, pin.identity); });
  base::ListValue list = EncodeKeptPins(pins);
  const base::ListValue& saved = prefs->GetList(kKeptPinsPref);
  std::set<std::string> left;
  for (const RetainedPin& pin : pins) left.insert(pin.identity);
  // A renamed pin that is here is not gone under the identity the session to recover has it by either (unpinned and pinned again).
  const auto from = RestoredFrom().find(profile->GetPath());
  if (from != RestoredFrom().end()) AddFormerIdentities(left, from->second);
  std::set<std::string> gone;
  if (const auto due = RemovalsDue().find(profile->GetPath()); due != RemovalsDue().end()) {
    gone = std::move(due->second);
    RemovalsDue().erase(due);
  }
  for (const RetainedPin& pin : DecodeKeptPins(saved))
    if (!left.contains(pin.identity)) gone.insert(pin.identity);
  if (from != RestoredFrom().end()) AddFormerIdentities(gone, from->second);
  // The removals are noted beside the list (kRemovedPinsPref); a pin that is one of the Profile's again is taken off.
  bool removed = false;
  if (prefs->FindPreference(kRemovedPinsPref)) {
    base::ListValue noted;
    for (const base::Value& entry : prefs->GetList(kRemovedPinsPref))
      if (entry.is_string() && !left.contains(entry.GetString()) && !gone.contains(entry.GetString())) noted.Append(entry.GetString());
    for (const std::string& identity : gone)
      if (!left.contains(identity)) noted.Append(identity);
    while (noted.size() > kMaxRemovedPins) noted.erase(noted.begin());
    std::set<std::string> names;
    for (const base::Value& entry : noted) names.insert(entry.GetString());
    if (noted != prefs->GetList(kRemovedPinsPref)) {
      prefs->SetList(kRemovedPinsPref, std::move(noted));
      removed = !gone.empty();
    }
    // The page an unpin left open is written with the removal: a crash must not take the tab with the pin.
    removed = SaveLeftOpen(profile, gone, names) || removed;
  }
  if (list != saved) {
    removed = removed || !gone.empty();
    prefs->SetList(kKeptPinsPref, std::move(list));
  }
  // A removal is written now, not with the next lazy write: a crash in between would bring the pin back.
  if (removed) prefs->CommitPendingWrite();
}

std::vector<base::WeakPtr<Profile>>& KeptSavesDue() {
  static base::NoDestructor<std::vector<base::WeakPtr<Profile>>> due;
  return *due;
}
bool g_kept_save_posted = false;

void SaveDueKeptPins() {
  auto work = std::move(KeptSavesDue());
  KeptSavesDue().clear();
  for (const auto& due_profile : work)
    if (due_profile) SaveKeptPins(due_profile.get());
}

// At the next turn of the loop, so that a burst of changes is one write.
void ScheduleKeptSave(Profile* profile) {
  if (!profile || profile->IsOffTheRecord()) return;
  auto& due = KeptSavesDue();
  if (std::ranges::none_of(due, [&](const auto& other) { return other.get() == profile; })) due.push_back(profile->GetWeakPtr());
  if (g_kept_save_posted) return;
  g_kept_save_posted = true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce([] {
        g_kept_save_posted = false;
        SaveDueKeptPins();
      }));
}

// One drag of tabs out of a window (crescent/window_pins_policy.h DragSessionCapture): the source window's pins, their order, split views and
// layouts as they were when the FIRST tab left it. The snapshot above cannot say this: ordinary pin sync puts a returning pin back at the end of the
// source window and its panes back as loose pins, and the snapshot is read from that window again 250 ms later. The source window is repaired from
// it, the window the drag made is filled in its order, and the sync that gives the source its copy back inserts by it. It is only for those two
// windows, and goes when both are done: no other window and no later drag reads it.
struct TearOffSession {
  Collected before;
  DragSessionCapture capture;
  SessionID source = SessionID::InvalidValue();
  base::FilePath profile;
  bool drag_over = false;       // the drag has been seen to end
  bool source_done = false;     // the source window has been repaired
  bool destination_done = false;  // the window the drag made has read the order
};
std::shared_ptr<TearOffSession>& CurrentTearOff() {
  static base::NoDestructor<std::shared_ptr<TearOffSession>> session;
  return *session;
}
// Let go of the session once the source has been repaired and the window the drag made (when there was one) has read it.
void ReleaseTearOffIfDone(const std::shared_ptr<TearOffSession>& session) {
  if (session->source_done && (!session->capture.destination || session->destination_done) && CurrentTearOff() == session) CurrentTearOff().reset();
}
// The session for `window`, when it is one of the two windows the session is for (the source, or the one the drag made, which claims it here).
std::shared_ptr<TearOffSession> TearOffFor(BrowserWindowInterface* window, bool claim) {
  const std::shared_ptr<TearOffSession> session = CurrentTearOff();
  if (!session || !session->capture.captured || session->profile != window->GetProfile()->GetPath()) return nullptr;
  if (window->GetSessionID() == session->source) return session;
  if (!claim) return session->capture.destination == window->GetSessionID().id() ? session : nullptr;
  return ClaimDragSession(session->capture, window->GetSessionID().id()) ? session : nullptr;
}
std::vector<std::string> OrderOf(const Collected& pins) {
  std::vector<std::string> order;
  for (const PinCopy& copy : pins.unique) order.push_back(copy.identity);
  return order;
}

// What each Profile has said of the pins that fills still to run name (crescent/window_pins_policy.h FillLedger): one it has dropped (SnapshotRemove) and not had reported as a pin again
// (SnapshotUpsert) is not brought back by a fill planned earlier (AddBatch). Only pins an outstanding fill names are in it, and a fill's FillRefs takes them out when it is over.
std::map<base::FilePath, FillLedger>& FillLedgers() {
  static base::NoDestructor<std::map<base::FilePath, FillLedger>> ledgers;
  return *ledgers;
}
void ProfileDropsPin(const base::FilePath& profile, const std::string& identity) {
  const auto it = FillLedgers().find(profile);
  if (it != FillLedgers().end()) LedgerDropsPin(it->second, identity);
}
void ProfileKeepsPin(const base::FilePath& profile, const std::string& identity) {
  const auto it = FillLedgers().find(profile);
  if (it != FillLedgers().end()) LedgerKeepsPin(it->second, identity);
}
bool ProfileDroppedPin(const base::FilePath& profile, const std::string& identity) {
  const auto it = FillLedgers().find(profile);
  return it != FillLedgers().end() && LedgerHasDropped(it->second, identity);
}

// The pins one fill names, in the Profile's ledger for as long as the fill lives: its plan owns it, so it is released when the last batch has run, and when the fill is given up (its window is
// closing or gone) or its tasks are never run.
class FillRefs {
 public:
  explicit FillRefs(base::FilePath profile);
  FillRefs(const FillRefs&) = delete;
  FillRefs& operator=(const FillRefs&) = delete;
  ~FillRefs();
  void Name(const std::string& identity);

 private:
  base::FilePath profile_;
  std::vector<std::string> named_;
};
FillRefs::FillRefs(base::FilePath profile) : profile_(std::move(profile)) {}
FillRefs::~FillRefs() {
  const auto it = FillLedgers().find(profile_);
  if (it == FillLedgers().end()) return;
  for (const std::string& identity : named_) FillReleasesPin(it->second, identity);
  if (it->second.empty()) FillLedgers().erase(it);
}
void FillRefs::Name(const std::string& identity) {
  FillNamesPin(FillLedgers()[profile_], identity);
  named_.push_back(identity);
}

// The first snapshot is the fullest window's pins; a later one replaces it only
// when that window holds every pin the snapshot has (so the order and the split
// views are the present ones). Never from a window that lacks some: a Today tab
// torn off into a window of its own must not shrink what the Profile's pins are.
// A pin made, changed or removed updates it one pin at a time (SnapshotUpsert,
// SnapshotRemove), so removing pins is not a window lacking them.
void RefreshSnapshot(Profile* profile) {
  TRACE_EVENT0("views", "Crescent.WindowPins.RefreshSnapshot");
  std::vector<BrowserWindowInterface*> windows;
  std::vector<int> counts;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* other) {
    if (!IsNormalProfileWindow(other, profile) || other->GetTabStripModel()->closing_all()) return true;
    windows.push_back(other);
    counts.push_back(PinCount(other));
    return true;
  });
  const int pick = TemplateWindow(counts);
  if (pick < 0) return;  // keep what the last window left
  Collected fresh = CollectPins(windows[static_cast<size_t>(pick)]);
  const auto it = Snapshots().find(profile->GetPath());
  if (it != Snapshots().end()) {
    for (const PinCopy& copy : it->second.unique)
      if (!fresh.specs.contains(copy.identity)) return;
    it->second = std::move(fresh);
  } else {
    Snapshots()[profile->GetPath()] = std::move(fresh);
  }
  ScheduleKeptSave(profile);
}

void SnapshotUpsert(Profile* profile, const PinFacts& facts, const std::string& title) {
  const GURL url(facts.saved_url);
  if (!facts.identity.empty()) ProfileKeepsPin(profile->GetPath(), facts.identity);  // reported as a pin: the Profile has it
  if (facts.identity.empty() || !url.is_valid() || facts.space.empty()) return;
  Collected& snapshot = Snapshots()[profile->GetPath()];
  SpaceTabSpec& spec = snapshot.specs[facts.identity];
  if (spec.identity.empty()) {
    spec.identity = facts.identity;
    spec.title = title;
    snapshot.unique.push_back({facts.identity, facts.space, std::string()});
  } else if (spec.url != facts.saved_url) {
    spec.title = title;  // (the title of the page the pin had before is not this one's)
  }
  spec.url = facts.saved_url;
  spec.folder = facts.folder;
  spec.name = base::UTF8ToUTF16(facts.name);
  spec.emoji = base::UTF8ToUTF16(facts.emoji);
  spec.pinned = true;
  spec.favorite = facts.favorite;
  spec.snooze_until_ms = facts.snooze_until_ms;
  spec.added_ms = facts.added_ms;
  for (PinCopy& copy : snapshot.unique)
    if (copy.identity == facts.identity) copy.space = facts.space;
  ScheduleKeptSave(profile);
}

// The identities of the pins session restore has brought back in this run, by Profile directory (NotePinRestored).
std::map<base::FilePath, std::set<std::string>>& RestoredPins() {
  static base::NoDestructor<std::map<base::FilePath, std::set<std::string>>> pins;
  return *pins;
}

// What each of them whose identity the saved list does not have was when it came back: one that is unpinned or closed before the pass that finds the saved pin it is (PutBackKeptPins) is
// still that pin. (One the list has is itself, and closing it says nothing of another pin of the same page.)
std::map<base::FilePath, std::map<std::string, PinFacts>>& RestoredAs() {
  static base::NoDestructor<std::map<base::FilePath, std::map<std::string, PinFacts>>> pins;
  return *pins;
}

// Whether the Profile keeps the pin: by what its windows have built, by the list of the run before, or as one session restore has just brought back.
bool KeepsPin(Profile* profile, const std::string& identity) {
  if (const auto restored = RestoredPins().find(profile->GetPath()); restored != RestoredPins().end() && restored->second.contains(identity)) return true;
  if (std::ranges::any_of(CarriedPins(profile), [&](const RetainedPin& pin) { return pin.identity == identity; })) return true;
  const auto it = Snapshots().find(profile->GetPath());
  return it != Snapshots().end() && it->second.specs.contains(identity);
}

// The Profile keeps the pin no more. The removal is noted for sync (kRemovedPinsPref).
void SnapshotRemove(Profile* profile, const std::string& identity) {
  if (!identity.empty()) ProfileDropsPin(profile->GetPath(), identity);  // (remembered only while a fill names it)
  std::erase_if(CarriedPins(profile), [&](const RetainedPin& pin) { return pin.identity == identity; });
  if (!identity.empty() && !profile->IsOffTheRecord()) RemovalsDue()[profile->GetPath()].insert(identity);  // (a private window's directory is the Profile's own)
  ScheduleKeptSave(profile);
  const auto it = Snapshots().find(profile->GetPath());
  if (it == Snapshots().end()) return;
  Collected& snapshot = it->second;
  std::erase_if(snapshot.unique, [&](const PinCopy& copy) { return copy.identity == identity; });
  snapshot.specs.erase(identity);
  snapshot.split_of.erase(identity);
}

std::vector<base::WeakPtr<Profile>>& SnapshotsDue() {
  static base::NoDestructor<std::vector<base::WeakPtr<Profile>>> due;
  return *due;
}
bool g_snapshot_posted = false;

void RefreshDueSnapshots() {
  auto work = std::move(SnapshotsDue());
  SnapshotsDue().clear();
  for (const auto& profile : work)
    if (profile) RefreshSnapshot(profile.get());
}

// A moment later, so a burst of changes is one pass.
void ScheduleSnapshot(Profile* profile) {
  if (!profile || profile->IsOffTheRecord()) return;
  auto& due = SnapshotsDue();
  if (std::ranges::none_of(due, [&](const auto& other) { return other.get() == profile; })) due.push_back(profile->GetWeakPtr());
  if (g_snapshot_posted) return;
  g_snapshot_posted = true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce([] {
        g_snapshot_posted = false;
        RefreshDueSnapshots();
      }),
      base::Milliseconds(250));
}

// Bumped whenever a pin may have loaded, unloaded, moved or gone, so the
// index of loaded pins below is rebuilt (rows ask it for every placeholder).
uint64_t g_generation = 1;

// The windows holding each pin of a Profile loaded.
struct LoadedIndex {
  uint64_t generation = 0;
  std::map<std::string, std::set<const BrowserWindowInterface*>> windows;
};

const LoadedIndex& LoadedPins(Profile* profile) {
  static base::NoDestructor<std::map<const Profile*, LoadedIndex>> indexes;
  LoadedIndex& index = (*indexes)[profile];
  if (index.generation == g_generation) return index;
  index.generation = g_generation;
  index.windows.clear();
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (!IsNormalProfileWindow(window, profile)) return true;
    TabStripModel* model = window->GetTabStripModel();
    for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) {
      content::WebContents* contents = model->GetTabAtIndex(i)->GetContents();
      if (IsStashed(contents) || contents->GetController().NeedsReload() || contents->WasDiscarded()) continue;
      index.windows[TabArchiveIdentity(contents)].insert(window);
    }
    return true;
  });
  return index;
}

std::vector<base::WeakPtr<Profile>>& RowsDue() {
  static base::NoDestructor<std::vector<base::WeakPtr<Profile>>> due;
  return *due;
}
bool g_rows_posted = false;

// The rows of every placeholder say whether its page is open in another window
// (crescent/window_pins.h PinOpenElsewhere): when a window closes or a pin goes
// with its tab, they are read again.
void ScheduleRows(Profile* profile) {
  TRACE_EVENT0("views", "Crescent.WindowPins.ScheduleRows");
  if (!profile || profile->IsOffTheRecord()) return;
  ++g_generation;
  auto& due = RowsDue();
  if (std::ranges::none_of(due, [&](const auto& other) { return other.get() == profile; })) due.push_back(profile->GetWeakPtr());
  if (g_rows_posted) return;
  g_rows_posted = true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce([] {
        g_rows_posted = false;
        auto work = std::move(RowsDue());
        RowsDue().clear();
        for (const auto& weak : work) {
          Profile* profile = weak.get();
          if (!profile) continue;
          ++g_generation;
          ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
            if (!IsNormalProfileWindow(window, profile) || window->GetTabStripModel()->closing_all()) return true;
            TabStripModel* model = window->GetTabStripModel();
            bool any = false;
            for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) {
              tabs::TabInterface* tab = model->GetTabAtIndex(i);
              if (!IsStashed(tab->GetContents())) continue;
              model->NotifyTabChanged(tab, TabChangeType::kAll);
              any = true;
            }
            if (any && CanUseSpaces(window)) RefreshSpaces(window, false);
            return true;
          });
        }
      }),
      base::Milliseconds(150));
}

// A tab already open in a window was made a pin there (defined with the notes
// below).
void ReportPinnedHere(tabs::TabInterface* tab);

// A pin tab was moved out of `window` into another window: once the drag is over, the window gets its copy back if it lacks one
// (TearOffCopiesToRestore). Defined with the fill.
void ReconcileAfterTearOff(base::WeakPtr<BrowserWindowInterface> window, std::shared_ptr<TearOffSession> session, int polls, bool settled);

// Every normal window of a Profile with Spaces, for as long as it's open: a
// tab that goes (a window closing included) renews the rows of the copies that
// said their page was open here; a pin made, removed or moved renews the
// snapshot's order, and a tab pinned where it is is told apart from one that
// arrives as a pin.
class SnapshotWatch : public TabStripModelObserver {
 public:
  SnapshotWatch(BrowserWindowInterface* window, SessionID id)
      : id_(id), profile_(window->GetProfile()->GetWeakPtr()), window_(window->GetWeakPtr()) {
    window->GetTabStripModel()->AddObserver(this);
  }
  // TabStripModelObserver:
  // Before a tab goes out of a window during a tab drag: the window's pins as they are, once for the drag (a later detach of the same drag adds to
  // what moved and never takes this again). Closing a tab, or any removal outside a tab drag, takes nothing.
  void OnTabWillBeRemoved(tabs::TabHandle) override {
    if (!window_ || !profile_ || profile_->IsOffTheRecord() || !TabDragController::IsActive()) return;
    const std::shared_ptr<TearOffSession> current = CurrentTearOff();
    if (current && !current->drag_over && current->source == window_->GetSessionID()) return;  // this drag's, taken already
    auto session = std::make_shared<TearOffSession>();
    session->before = CollectPins(window_.get());
    session->source = window_->GetSessionID();
    session->profile = profile_->GetPath();
    session->capture.captured = true;
    session->capture.order = OrderOf(session->before);
    CurrentTearOff() = session;
    ReconcileAfterTearOff(window_, session, 0, /*settled=*/false);
  }
  void OnTabStripModelChanged(TabStripModel* model, const TabStripModelChange& change,
                              const TabStripSelectionChange&) override {
    if (change.type() == TabStripModelChange::kSelectionOnly) return;
    ++g_generation;
    if (change.type() == TabStripModelChange::kRemoved) {
      ScheduleRows(profile_.get());
      // Pins that went into another window (a tab dragged out, or into another window's strip) are added to what this drag moved.
      const std::shared_ptr<TearOffSession> session = CurrentTearOff();
      if (session && !session->drag_over && session->source == id_ && !model->closing_all()) {
        std::vector<std::string> removed;
        for (const auto& tab : change.GetRemove()->contents) {
          if (tab.tab_detach_reason != tabs::TabInterface::DetachReason::kInsertIntoOtherWindow || !tab.contents) continue;
          if (!GetPinFields(tab.contents).pinned) continue;
          if (const std::string identity = TabArchiveIdentity(tab.contents); !identity.empty()) removed.push_back(identity);
        }
        CaptureDetach(session->capture, session->capture.order, removed);
      }
    }
    if (!model->closing_all()) ScheduleSnapshot(profile_.get());
  }
  void OnSplitTabChanged(const SplitTabChange&) override { ScheduleSnapshot(profile_.get()); }
  // Only a tab already here changes its pinned state: one put into the window as a pin never does.
  void OnTabPinnedStateChanged(tabs::TabHandle handle) override {
    if (tabs::TabInterface* tab = handle.Get(); tab && tab->IsPinned()) ReportPinnedHere(tab);
  }
  void OnTabStripModelDestroyed(TabStripModel*) override;

 private:
  const SessionID id_;
  const base::WeakPtr<Profile> profile_;
  const base::WeakPtr<BrowserWindowInterface> window_;
};

std::map<SessionID, std::unique_ptr<SnapshotWatch>>& SnapshotWatches() {
  static base::NoDestructor<std::map<SessionID, std::unique_ptr<SnapshotWatch>>> watches;
  return *watches;
}

void SnapshotWatch::OnTabStripModelDestroyed(TabStripModel*) {
  ScheduleRows(profile_.get());
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce([](SessionID id) { SnapshotWatches().erase(id); }, id_));
}

void WatchForSnapshots(BrowserWindowInterface* window) {
  Profile* profile = window->GetProfile();
  if (profile->IsOffTheRecord() || !CanUseSpaces(window) || SnapshotWatches().contains(window->GetSessionID())) return;
  SnapshotWatches()[window->GetSessionID()] = std::make_unique<SnapshotWatch>(window, window->GetSessionID());
  ScheduleSnapshot(profile);
}

// The pins a new window copies: the window with the most pins, else the
// snapshot of the last window of the Profile.
std::optional<Collected> TemplateFor(BrowserWindowInterface* window, Profile* profile) {
  std::vector<BrowserWindowInterface*> windows;
  std::vector<int> counts;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* other) {
    if (other == window || !IsNormalProfileWindow(other, profile)) return true;
    windows.push_back(other);
    counts.push_back(PinCount(other));
    return true;
  });
  const int pick = TemplateWindow(counts);
  if (pick >= 0) return CollectPins(windows[static_cast<size_t>(pick)]);
  const auto snapshot = Snapshots().find(profile->GetPath());
  if (snapshot != Snapshots().end()) return snapshot->second;
  return std::nullopt;
}

// The copies to add, in the source's order: Space runs, cut into batches.
struct FillPlan {
  std::vector<std::pair<std::string, std::vector<SpaceTabSpec>>> batches;  // (Space, pins)
  std::vector<std::pair<std::vector<std::string>, split_tabs::SplitTabVisualData>> splits;
  std::shared_ptr<FillRefs> refs;  // the pins it names, in the Profile's ledger until it is over
  std::vector<std::string> order;  // the identities of the template's pins, in order: where a pin goes among those the window holds (PinInsertionIndices)
};

// The tab of the pin `identity` in a window's pinned part.
tabs::TabInterface* FindPin(BrowserWindowInterface* window, const std::string& identity) {
  TabStripModel* model = window->GetTabStripModel();
  for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) {
    tabs::TabInterface* tab = model->GetTabAtIndex(i);
    if (TabArchiveIdentity(tab->GetContents()) == identity) return tab;
  }
  return nullptr;
}

// Adds one batch, then the next a frame later (a large library would
// otherwise hold the window for seconds), then the split views. Stops when
// the window is closing. A pin the window holds by then (added meanwhile by
// another pass, or put there by the person) isn't added twice. A window filled
// with copies that the person hasn't touched stays that way (`watch`), and
// remembers what each copy was made as.
void AddBatch(base::WeakPtr<BrowserWindowInterface> window, std::shared_ptr<FillPlan> plan, size_t next) {
  if (!window || window->IsDeleteScheduled()) return;
  CopiesWatch* watch = WatchFor(window.get());
  TabStripModel* model = window->GetTabStripModel();
  if ((watch && watch->closing) || !model || model->closing_all()) return;
  if (watch) ++watch->adding;
  if (next < plan->batches.size()) {
    std::set<std::string> held;
    for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i)
      held.insert(TabArchiveIdentity(model->GetTabAtIndex(i)->GetContents()));
    // The pin's truth now, not when the fill was planned: one the Profile dropped since (unpinned, removed, deleted with its Space; also by another computer) is not added.
    const base::FilePath profile_path = window->GetProfile()->GetPath();
    std::vector<SpaceTabSpec> fresh;
    for (const SpaceTabSpec& spec : plan->batches[next].second)
      if (FillAddsPin(held.contains(spec.identity), ProfileDroppedPin(profile_path, spec.identity))) fresh.push_back(spec);
    // Each missing pin goes next to the pins before and after it in the template's order that this window holds (a dragged-out pin it holds is
    // kept where it is), not after them all.
    std::vector<std::string> window_pins, adding;
    for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) window_pins.push_back(TabArchiveIdentity(model->GetTabAtIndex(i)->GetContents()));
    for (const SpaceTabSpec& spec : fresh) adding.push_back(spec.identity);
    const std::vector<size_t> at = PinInsertionIndices(plan->order, window_pins, adding);
    for (size_t i = 0; i < fresh.size(); ++i) fresh[i].pinned_index = static_cast<int>(at[i]);
    AddUnloadedSpaceTabs(window.get(), fresh, plan->batches[next].first);
    if (watch) {
      for (const SpaceTabSpec& spec : fresh)
        if (tabs::TabInterface* tab = FindPin(window.get(), spec.identity))
          watch->made[spec.identity] = CopyNow(window.get(), tab);
      --watch->adding;
    }
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&AddBatch, window, plan, next + 1), base::Milliseconds(16));
    return;
  }
  for (const auto& [panes, layout] : plan->splits) {
    std::vector<int> indices;
    for (const auto& identity : panes) {
      for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) {
        tabs::TabInterface* tab = model->GetTabAtIndex(i);
        if (!tab->IsSplit() && TabArchiveIdentity(tab->GetContents()) == identity) {
          indices.push_back(i);
          break;
        }
      }
    }
    if (indices.size() == panes.size()) model->AddToNewSplit(indices, layout, split_tabs::SplitTabCreatedSource::kToolbarButton);
  }
  if (watch) --watch->adding;
}

void ReconcileAfterTearOff(base::WeakPtr<BrowserWindowInterface> window, std::shared_ptr<TearOffSession> session, int polls, bool settled) {
  if (!window || window->IsDeleteScheduled() || window->GetType() != BrowserWindowInterface::TYPE_NORMAL) {
    if (session) {
      session->source_done = true;
      ReleaseTearOffIfDone(session);
    }
    return;
  }
  // While the drag goes on the pin may still come back (into this window, or another). Then a moment for part 2's own pass over the pin that
  // arrived in its new window (it may add the copy itself, when no other window has one).
  if (TabDragController::IsActive() && polls < kDragFillMaxPolls) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&ReconcileAfterTearOff, window, session, polls + 1, false), base::Milliseconds(kDragFillPollMs));
    return;
  }
  session->drag_over = true;
  if (!settled) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&ReconcileAfterTearOff, window, session, polls, true), base::Seconds(1));
    return;
  }
  // However this ends, the source has had its turn.
  base::ScopedClosureRunner done(base::BindOnce([](std::shared_ptr<TearOffSession> session) {
    session->source_done = true;
    ReleaseTearOffIfDone(session);
  }, session));
  Profile* profile = window->GetProfile();
  TabStripModel* model = window->GetTabStripModel();
  if (profile->IsOffTheRecord() || !model || model->closing_all() || !CanUseSpaces(window.get())) return;
  if (crescent::ProfileIsRestoring(profile)) return;
  // What the window had before the detach (not the Profile's snapshot, which is read from this window again a moment after, when part 2 has
  // already put the pin back at the end of it and its split view's panes back as loose pins).
  const Collected& kept = session->before;
  const std::vector<std::string>& order = session->capture.order;
  const std::vector<std::string>& moved = session->capture.moved;
  if (moved.empty()) return;
  // What the Profile keeps NOW, not what it kept then: a pin unpinned anywhere since the detach stays unpinned.
  std::set<std::string> held, dropped;
  std::vector<std::string> in_snapshot, pinned_anywhere;
  if (const auto snapshot = Snapshots().find(profile->GetPath()); snapshot != Snapshots().end()) in_snapshot = OrderOf(snapshot->second);
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* other) {
    if (!IsNormalProfileWindow(other, profile)) return true;
    TabStripModel* other_model = other->GetTabStripModel();
    for (int i = 0; i < other_model->IndexOfFirstNonPinnedTab(); ++i) pinned_anywhere.push_back(TabArchiveIdentity(other_model->GetTabAtIndex(i)->GetContents()));
    return true;
  });
  for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) held.insert(TabArchiveIdentity(model->GetTabAtIndex(i)->GetContents()));
  for (const std::string& identity : moved)
    if (ProfileDroppedPin(profile->GetPath(), identity)) dropped.insert(identity);
  const std::set<std::string> kept_ids = PinsKeptNow(in_snapshot, pinned_anywhere, dropped);
  const std::vector<std::string> restore = TearOffCopiesToRestore(moved, held, kept_ids, dropped);
  CopiesWatch* watch = WatchFor(window.get());
  if (watch) ++watch->adding;
  auto refs = std::make_shared<FillRefs>(profile->GetPath());
  for (const std::string& identity : restore) {
    const auto spec = kept.specs.find(identity);
    const auto copy = std::ranges::find(kept.unique, identity, &PinCopy::identity);
    if (spec == kept.specs.end() || copy == kept.unique.end()) continue;
    refs->Name(identity);
    std::vector<std::string> window_pins;
    for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) window_pins.push_back(TabArchiveIdentity(model->GetTabAtIndex(i)->GetContents()));
    SpaceTabSpec one = spec->second;
    one.pinned_index = static_cast<int>(PinInsertionIndices(order, window_pins, {identity}).front());
    AddUnloadedSpaceTabs(window.get(), {one}, copy->space);
  }
  // A split view that was dragged out is joined again here, as it was (its panes were next to each other): whichever of its panes needed a copy,
  // the ones part 2's pass has put back already included, so that the whole of what moved is looked at.
  std::vector<PinCopy> moved_copies;
  for (const std::string& identity : moved) {
    if (!kept_ids.contains(identity)) continue;  // unpinned since: not joined again
    const auto copy = std::ranges::find(kept.unique, identity, &PinCopy::identity);
    if (copy != kept.unique.end()) moved_copies.push_back(*copy);
  }
  for (auto& panes : SplitPanes(UniquePins(moved_copies))) {
    const auto layout = kept.layouts.find(kept.split_of.at(panes.front()));
    if (layout == kept.layouts.end()) continue;
    std::vector<int> indices;
    for (const auto& identity : panes) {
      for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) {
        tabs::TabInterface* tab = model->GetTabAtIndex(i);
        if (!tab->IsSplit() && TabArchiveIdentity(tab->GetContents()) == identity) {
          indices.push_back(i);
          break;
        }
      }
    }
    if (indices.size() == panes.size()) model->AddToNewSplit(indices, layout->second, split_tabs::SplitTabCreatedSource::kToolbarButton);
  }
  if (watch) --watch->adding;
}

// ---------------------------------------------------------------- part 2 --

// A copy's facts as the sync compares them: its Space as the sidebar resolves
// it (a pin whose Space was never set belongs to the window's Space).
PinFacts FactsOf(content::WebContents* contents, const std::string& identity) {
  PinFields fields = GetPinFields(contents);
  if (auto* tab = tabs::TabInterface::MaybeGetFromContents(contents)) {
    if (auto* window = tab->GetBrowserWindowInterface()) {
      const std::string space = SpaceForTab(window, tab);
      if (!space.empty()) fields.space = space;
    }
  }
  return {identity,
          fields.space,
          fields.folder,
          base::UTF16ToUTF8(fields.name),
          base::UTF16ToUTF8(fields.emoji),
          fields.saved_url.spec(),
          fields.pinned,
          fields.favorite,
          fields.snooze_until_ms,
          fields.added_ms};
}

PinFields FieldsOf(const PinFacts& facts) {
  return {facts.space,
          facts.folder,
          base::UTF8ToUTF16(facts.name),
          base::UTF8ToUTF16(facts.emoji),
          GURL(facts.saved_url),
          facts.pinned,
          facts.favorite,
          facts.snooze_until_ms,
          facts.added_ms};
}

// A pin that changed, waiting for its pass. One per Profile and pin; of two
// reports the one that decides more stays (PinReportReplaces).
struct PinNote {
  base::WeakPtr<Profile> profile;
  base::WeakPtr<content::WebContents> source;
  PinFacts facts;  // as told, for when the page has gone by the pass
  PinChangeKind kind = PinChangeKind::kEdit;
  int retries = 0;  // passes it waited out a session restore
};

std::vector<PinNote>& Notes() {
  static base::NoDestructor<std::vector<PinNote>> notes;
  return *notes;
}
bool g_notes_posted = false;

void PostFlush(base::TimeDelta delay);

bool UnpinReported(const Profile* profile, const std::string& identity) {
  return std::ranges::any_of(Notes(), [&](const PinNote& note) {
    return note.profile.get() == profile && note.facts.identity == identity && !note.facts.pinned && note.kind != PinChangeKind::kLoad;
  });
}

// The pins removed from the Profile, those whose unpin is still waiting for its pass included.
std::set<std::string> PinsRemovedHere(Profile* profile) {
  std::set<std::string> removed = RemovedProfilePins(profile);
  for (const PinNote& note : Notes())
    if (note.profile.get() == profile && !note.facts.pinned && note.kind != PinChangeKind::kLoad) removed.insert(note.facts.identity);
  return removed;
}

void ReportPinnedHere(tabs::TabInterface* tab) {
  TRACE_EVENT0("views", "Crescent.WindowPins.ReportPinnedHere");
  // Pinning the tab reported it already (crescent_stash.cc SetPinned); the report now says how it came to be a pin.
  NotifyPinChanged(tab->GetContents(), PinChangeKind::kPinnedHere);
}

// One tab of the pin being reported, as a window holds it.
struct Holder {
  raw_ptr<tabs::TabInterface> tab;
  PinFacts facts;
  bool placeholder = false;
};

// One pass: for each pin that changed, what the rules say of the Profile's
// windows (crescent/window_pins_policy.h PlanPinSync) is done.
//  - kEdit, or a pin removed: the person's word, for every window.
//  - A pin made when no other tab holds it: new, added to every window.
//  - A pin put into a window while another window holds a copy of it (a
//    restored window, a tab dragged in, a copy made by Part 1 or by a pass): the
//    tab catches up with that copy, which has the newer data; only a
//    placeholder beside it goes.
//  - A load or unload: the rows of the other copies are read again.
void FlushNotes() {
  TRACE_EVENT0("views", "Crescent.WindowPins.FlushNotes");
  g_notes_posted = false;
  ++g_generation;
  std::vector<PinNote> notes = std::move(Notes());
  Notes().clear();
  // Pins to add, by window, then Space, in the order they came.
  std::map<BrowserWindowInterface*, std::vector<std::pair<std::string, SpaceTabSpec>>> adds;
  std::set<BrowserWindowInterface*> changed;
  // The pins each window's fill names, from the moment they are queued: a later note of this pass that drops one is seen by the fill (AddBatch).
  std::map<BrowserWindowInterface*, std::shared_ptr<FillRefs>> fill_refs;
  std::map<Profile*, std::set<std::string>> touched;
  bool waiting = false;
  for (PinNote& note : notes) {
    Profile* profile = note.profile.get();
    if (!profile) continue;
    // Windows being brought back are in step when they are done; a copy added
    // now would be a second one. Wait (a minute at most).
    if (crescent::ProfileIsRestoring(profile) && note.retries < 60) {
      ++note.retries;
      Notes().push_back(std::move(note));
      waiting = true;
      continue;
    }
    content::WebContents* source = note.source.get();
    PinFacts facts = source ? FactsOf(source, note.facts.identity) : note.facts;
    touched[profile].insert(facts.identity);
    if (note.kind == PinChangeKind::kLoad) continue;  // nothing changed but the rows
    const bool made_pin = note.kind == PinChangeKind::kPin || note.kind == PinChangeKind::kPinnedHere;
    if (made_pin && facts.pinned && !source) continue;  // gone before it was seen

    std::vector<BrowserWindowInterface*> windows;
    std::vector<WindowHolds> holds;
    std::vector<std::vector<tabs::TabInterface*>> copies;
    std::vector<Holder> elsewhere;       // the other tabs holding the pin, in any window
    size_t source_window = static_cast<size_t>(-1);  // the window holding the changed tab, once found
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
      if (!IsNormalProfileWindow(window, profile) || !CanUseSpaces(window) ||
          window->GetTabStripModel()->closing_all()) {
        return true;
      }
      WindowHolds hold;
      std::vector<tabs::TabInterface*> mine;
      int others = 0;
      for (auto* tab : *window->GetTabStripModel()) {
        content::WebContents* contents = tab->GetContents();
        if (contents == source) {
          hold.holds_source = true;
          continue;
        }
        if (TabArchiveIdentity(contents) != facts.identity) {
          ++others;
          continue;
        }
        // A placeholder: stashed, so it has never loaded or was unloaded again.
        Holder holder{tab, FactsOf(contents, facts.identity), IsStashed(contents)};
        elsewhere.push_back(holder);
        if (tab->IsPinned()) {
          hold.held.push_back({holder.facts, holder.placeholder});
          mine.push_back(tab);
        } else {
          ++others;
        }
      }
      // The source stays in its window, so closing copies leaves a tab.
      hold.has_other_tabs = others > 0 || hold.holds_source;
      if (hold.holds_source) source_window = windows.size();
      windows.push_back(window);
      holds.push_back(std::move(hold));
      copies.push_back(std::move(mine));
      return true;
    });

    // A pin closed on purpose whose page still asks whether to leave (ForgetPinWhenClosed): no copy of it is made, updated or kept, in this window or another
    // (a copy made in another window would carry no closing mark and keep the pin again); choosing to stay sends a note again.
    if ((source && IsPinClosing(source)) ||
        std::ranges::any_of(elsewhere, [](const Holder& holder) { return IsPinClosing(holder.tab->GetContents()); })) {
      continue;
    }

    std::vector<PinSyncStep> steps;
    PinFacts truth = facts;  // what the windows agree with
    if (PinCopyCatchesUp(note.kind, facts.pinned, !elsewhere.empty())) {
      // A copy catching up: with a pinned copy elsewhere, that one's data; with
      // none (the pin was removed while this window was away) it is left alone.
      const auto live = std::ranges::find_if(elsewhere, [](const Holder& holder) { return holder.tab->IsPinned(); });
      if (live == elsewhere.end() || source_window >= windows.size()) continue;
      truth = live->facts;
      CopiesWatch* watch = WatchFor(windows[source_window]);
      if (watch) ++watch->adding;
      ApplyPinFields(source, FieldsOf(truth));
      if (watch) --watch->adding;
      changed.insert(windows[source_window]);
      for (const PinSyncStep& step : PlanPinSync(truth, holds))
        if (step.window == source_window) steps.push_back(step);  // its placeholders only
    } else {
      steps = PlanPinSync(facts, holds);
      // A pin made where the tab was is the Profile's pin now: an import's record of it says so too.
      if (note.kind == PinChangeKind::kPinnedHere && source && facts.pinned) RecordPinInImport(source);
    }
    if (truth.pinned) {
      SnapshotUpsert(profile, truth, source ? PinPageTitle(source) : std::string());
    } else if (KeepsPin(profile, truth.identity)) {
      SnapshotRemove(profile, truth.identity);
    } else {
      ProfileDropsPin(profile->GetPath(), truth.identity);  // an ordinary tab, moved or renamed: no pin was removed
    }
    ScheduleSnapshot(profile);

    for (const PinSyncStep& step : steps) {
      BrowserWindowInterface* window = windows[step.window];
      TabStripModel* model = window->GetTabStripModel();
      CopiesWatch* watch = WatchFor(window);  // a filled window the person hasn't touched stays that
      switch (step.action) {
        case PinSyncAction::kAdd: {
          const GURL url(truth.saved_url);
          if (!url.is_valid() || !base::Uuid::ParseLowercase(truth.space).is_valid()) break;
          SpaceTabSpec spec;
          spec.identity = truth.identity;
          spec.url = truth.saved_url;
          if (source && SavedURL(source) == url)
            spec.title = PinPageTitle(source);
          spec.folder = truth.folder;
          spec.name = base::UTF8ToUTF16(truth.name);
          spec.emoji = base::UTF8ToUTF16(truth.emoji);
          spec.pinned = true;
          spec.favorite = truth.favorite;
          spec.snooze_until_ms = truth.snooze_until_ms;
          spec.added_ms = truth.added_ms;
          adds[window].emplace_back(truth.space, std::move(spec));
          std::shared_ptr<FillRefs>& refs = fill_refs[window];
          if (!refs) refs = std::make_shared<FillRefs>(profile->GetPath());
          refs->Name(truth.identity);
          break;
        }
        case PinSyncAction::kUpdate: {
          tabs::TabInterface* tab = copies[step.window][step.held];
          if (watch) ++watch->adding;
          ApplyPinFields(tab->GetContents(), FieldsOf(truth));
          // Snoozed in another window: this copy leaves the front and unloads, after the sync has finished.
          if (IsTabAsleep(tab))
            base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
                FROM_HERE, base::BindOnce([](base::WeakPtr<tabs::TabInterface> tab) { SettleSnoozedTab(tab.get()); },
                                          tab->GetWeakPtr()));
          if (watch) {
            --watch->adding;
            const auto made = watch->made.find(truth.identity);
            if (made != watch->made.end()) made->second = CopyNow(window, tab);
          }
          changed.insert(window);
          break;
        }
        case PinSyncAction::kClose: {
          const int index = model->GetIndexOfTab(copies[step.window][step.held]);
          if (index == TabStripModel::kNoTab) break;
          if (watch) {
            ++watch->adding;
            if (!truth.pinned) watch->made.erase(truth.identity);
          }
          model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
          if (watch) --watch->adding;
          changed.insert(window);
          break;
        }
        case PinSyncAction::kUnpin: {
          tabs::TabInterface* tab = copies[step.window][step.held];
          const int index = model->GetIndexOfTab(tab);
          if (index == TabStripModel::kNoTab) break;
          if (watch) {
            ++watch->adding;
            watch->made.erase(truth.identity);
          }
          // It stays open as an ordinary tab, not as a second holder of the
          // pin's identity.
          NotePinLeftOpen(tab->GetContents(), truth.identity);
          RenewIdentity(tab->GetContents());
          model->SetTabPinned(index, false);
          if (watch) --watch->adding;
          changed.insert(window);
          break;
        }
      }
    }
  }

  // The pins to add, a batch of 25 a frame as Part 1 does (an import makes a
  // great many): one chain per window.
  constexpr size_t kBatch = 25;
  for (auto& [window, list] : adds) {
    auto plan = std::make_shared<FillPlan>();
    plan->refs = fill_refs[window];
    // A pin that came back to the window it was torn out of goes where it was (not at the end), by what the window had before the detach.
    if (const auto session = TearOffFor(window, /*claim=*/false)) plan->order = session->capture.order;
    std::vector<std::string> order;
    std::map<std::string, std::vector<SpaceTabSpec>> by_space;
    for (auto& [space, spec] : list) {
      if (!by_space.contains(space)) order.push_back(space);
      by_space[space].push_back(std::move(spec));
    }
    for (const std::string& space : order) {
      const auto& specs = by_space[space];
      for (size_t start = 0; start < specs.size(); start += kBatch) {
        plan->batches.emplace_back(space, std::vector<SpaceTabSpec>(specs.begin() + start,
                                                                    specs.begin() + std::min(specs.size(), start + kBatch)));
      }
    }
    AddBatch(window->GetWeakPtr(), plan, 0);
  }
  for (BrowserWindowInterface* window : changed)
    if (CanUseSpaces(window)) RefreshSpaces(window, false);

  // Every copy's row says whether its page is open in another window.
  ++g_generation;
  std::set<BrowserWindowInterface*> rows;
  for (const auto& [profile, identities] : touched) {
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
      if (!IsNormalProfileWindow(window, profile)) return true;
      TabStripModel* model = window->GetTabStripModel();
      for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) {
        tabs::TabInterface* tab = model->GetTabAtIndex(i);
        if (!identities.contains(TabArchiveIdentity(tab->GetContents()))) continue;
        model->NotifyTabChanged(tab, TabChangeType::kAll);
        rows.insert(window);
      }
      return true;
    });
  }
  for (BrowserWindowInterface* window : rows)
    if (!changed.contains(window) && CanUseSpaces(window)) RefreshSpaces(window, false);
  if (waiting) PostFlush(base::Seconds(1));
}

void PostFlush(base::TimeDelta delay) {
  if (g_notes_posted) return;
  g_notes_posted = true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&FlushNotes), delay);
}

}  // namespace

void RequestWindowPins(Profile* profile) {
  DropOldRequests();
  // A private window never gets copies.
  if (profile && !profile->IsOffTheRecord()) Requests()[profile].push_back(base::TimeTicks::Now());
}

namespace {
// Windows NoteReopenedWindows named whose fill has not run yet.
std::set<SessionID>& ReopenedWindows() {
  static base::NoDestructor<std::set<SessionID>> windows;
  return *windows;
}
}  // namespace

void NoteReopenedWindows(Profile* profile) {
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (IsNormalProfileWindow(window, profile)) ReopenedWindows().insert(window->GetSessionID());
    return true;
  });
}

bool KeepTodayTabsOfClosingWindow(BrowserWindowInterface* window) {
  // Quitting and restarting close every window, and each keeps its own tabs. So does whatever closes all of a Profile's windows
  // (deleting or locking it): that shuts the session service down first.
  if (browser_shutdown::IsTryingToQuit() || browser_shutdown::HasShutdownStarted()) return false;
  Profile* profile = window->GetProfile();
  if (profile->IsOffTheRecord() || profile->IsGuestSession() || !SessionServiceFactory::GetForProfileIfExisting(profile)) return false;
  if (window->GetType() != BrowserWindowInterface::TYPE_NORMAL || window->IsDeleteScheduled() || IsQuickWindow(window)) return false;
  TabStripModel* model = window->GetTabStripModel();
  if (!model || model->closing_all()) return false;
  // A lone blank page is nothing to keep.
  std::vector<int> today;
  for (int i = model->IndexOfFirstNonPinnedTab(); i < model->count(); ++i) {
    const tabs::TabInterface* tab = model->GetTabAtIndex(i);
    if (tab->GetGroup() || !IsSpaceFiller(tab)) today.push_back(i);
  }
  if (today.empty()) return false;

  std::vector<BrowserWindowInterface*> others;
  std::vector<TodayTargetFacts> facts;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* other) {
    if (other == window || !IsNormalProfileWindow(other, profile) || IsQuickWindow(other)) return true;
    TabStripModel* other_model = other->GetTabStripModel();
    others.push_back(other);
    facts.push_back({.closing = other_model->closing_all() || other_model->empty() || other->capabilities()->IsAttemptingToCloseBrowser(),
                     .hidden = IsHiddenByHandOff(other)});
    return true;
  });
  const int pick = TodayTabsTarget(facts);
  if (pick < 0) return false;
  BrowserWindowInterface* target = others[static_cast<size_t>(pick)];
  TabStripModel* to = target->GetTabStripModel();
  // Taking the last tab out closes `window` at once (Browser::TabStripEmpty); it and its strip are deleted only later.
  for (auto& moved : model->DetachTabsAndCollectionsForInsertion(today)) {
    if (auto* tab = std::get_if<std::unique_ptr<DetachedTab>>(&moved)) {
      to->InsertDetachedTabAt(to->count(), std::move((*tab)->tab), AddTabTypes::ADD_NONE);
      continue;
    }
    auto& collection = std::get<std::unique_ptr<DetachedTabCollection>>(moved);
    // An active tab among them would be brought to the front of the other window.
    collection->active_index_.reset();
    if (std::holds_alternative<std::unique_ptr<tabs::TabGroupTabCollection>>(collection->collection_))
      to->InsertDetachedTabGroupAt(std::move(collection), to->count());
    else
      to->InsertDetachedSplitTabAt(std::move(collection), to->count(), /*pinned=*/false);
  }
  if (CanUseSpaces(target)) RefreshSpaces(target, /*follow_active=*/false);
  return model->empty();
}

namespace {

// A session restore may bring back fewer pins than the Profile keeps (a window left out, a session file cut short): they stay saved, and sync reports them as the Profile's,
// but no window shows them and no new one copies them. So when the windows of a Profile are back, each saved pin that none holds is put into each of them, unloaded, in its
// Space, folder and place (crescent/kept_pins.h: PinsToPutBack). That pass runs when the Profile's first window is there, and again when a window closes (it may have held the
// only tab of a saved pin: a popup's, Little Crescent's), a session restore makes one (the crash bubble's, after the pass: it lacks what the session never had) or brings back
// a pin the saved list does not have (NotePinRestored).
constexpr base::TimeDelta kPutBackDelay = base::Seconds(3);

// By Profile directory: those whose first window has asked, those with a pass waiting to run (one at a time), and what the passes of this run have put back.
std::set<base::FilePath>& PutBackAsked() {
  static base::NoDestructor<std::set<base::FilePath>> asked;
  return *asked;
}
std::set<base::FilePath>& PutBackPending() {
  static base::NoDestructor<std::set<base::FilePath>> pending;
  return *pending;
}
std::map<base::FilePath, std::set<std::string>>& PutBackPins() {
  static base::NoDestructor<std::map<base::FilePath, std::set<std::string>>> pins;
  return *pins;
}

// A restored pin that stands for a saved one (kept_pins.h) is that pin: every copy of it takes the saved identity, so the Profile has one pin, now and at the next start.
// What the copy shows is kept, as of any pin a window holds, and the identity it came back under is let go.
void TakeSavedIdentity(Profile* profile, const std::vector<BrowserWindowInterface*>& windows, const std::string& held, const std::string& saved) {
  std::set<std::string>& restored = RestoredPins()[profile->GetPath()];
  restored.erase(held);
  restored.insert(saved);
  for (auto& [tab, from] : RestoredFrom()[profile->GetPath()])
    if (from.pin == held) from.pin = saved;
  if (const auto it = Snapshots().find(profile->GetPath()); it != Snapshots().end()) {
    Collected& snapshot = it->second;
    const bool there = snapshot.specs.contains(saved);
    std::erase_if(snapshot.unique, [&](const PinCopy& copy) { return there && copy.identity == held; });
    for (PinCopy& copy : snapshot.unique)
      if (copy.identity == held) copy.identity = saved;
    if (auto node = snapshot.specs.extract(held); !node.empty() && !there) {
      node.key() = saved;
      node.mapped().identity = saved;
      snapshot.specs.insert(std::move(node));
    }
    if (auto node = snapshot.split_of.extract(held); !node.empty() && !there) {
      node.key() = saved;
      snapshot.split_of.insert(std::move(node));
    }
  }
  ProfileDropsPin(profile->GetPath(), held);
  for (BrowserWindowInterface* window : windows) {
    for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
      content::WebContents* contents = tab->GetContents();
      if (!tab->IsPinned() || TabArchiveIdentity(contents) != held) continue;
      std::map<std::string, std::string> data;
      PopulateStash(contents, &data);
      data[kArchiveTabIdentityKey] = saved;
      RestoreStash(contents, data);
      SetPinned(contents, true);  // written to the session, and told to the other windows
    }
  }
  ScheduleKeptSave(profile);
}

void PutBackKeptPins(base::WeakPtr<Profile> profile, const base::FilePath& path);

void SchedulePutBack(Profile* profile) {
  if (!PutBackPending().insert(profile->GetPath()).second) return;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&PutBackKeptPins, profile->GetWeakPtr(), profile->GetPath()), kPutBackDelay);
}

class PutBackOnClose : public BrowserCollectionObserver {
 public:
  PutBackOnClose() { browsers_.Observe(GlobalBrowserCollection::GetInstance()); }
  void OnBrowserClosed(BrowserWindowInterface* window) override {
    Profile* profile = window->GetProfile();
    if (!profile->IsOffTheRecord() && PutBackAsked().contains(profile->GetPath())) SchedulePutBack(profile);
  }

 private:
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> browsers_{this};
};

void WatchClosingWindows() { static base::NoDestructor<PutBackOnClose> watch; }

// The fill of one window with the pins it is to get, `order` being the Profile's pins in their order.
void AddPinsBack(BrowserWindowInterface* window, const std::vector<RetainedPin>& order, const std::vector<RetainedPin>& pins) {
  auto plan = std::make_shared<FillPlan>();
  plan->refs = std::make_shared<FillRefs>(window->GetProfile()->GetPath());
  for (const RetainedPin& pin : order) plan->order.push_back(pin.identity);
  constexpr size_t kBatch = 25;
  for (const RetainedPin& pin : pins) {
    plan->refs->Name(pin.identity);
    SpaceTabSpec spec;
    spec.identity = pin.identity;
    spec.url = pin.url;
    spec.title = pin.title;
    spec.folder = pin.folder;
    spec.name = pin.name;
    spec.emoji = pin.emoji;
    spec.pinned = true;
    spec.favorite = pin.favorite;
    spec.snooze_until_ms = pin.snooze_until_ms;
    spec.added_ms = pin.added_ms;
    if (plan->batches.empty() || plan->batches.back().first != pin.space || plan->batches.back().second.size() == kBatch) plan->batches.push_back({pin.space, {}});
    plan->batches.back().second.push_back(std::move(spec));
  }
  AddBatch(window->GetWeakPtr(), plan, 0);
}

void PutBackKeptPins(base::WeakPtr<Profile> profile, const base::FilePath& path) {
  PutBackPending().erase(path);
  if (!profile || browser_shutdown::IsTryingToQuit() || browser_shutdown::HasShutdownStarted()) return;
  // (also while a tab is dragged: its pin may be between two windows)
  if (ProfileIsRestoring(profile.get()) || TabDragController::IsActive()) {
    SchedulePutBack(profile.get());
    return;
  }
  std::vector<BrowserWindowInterface*> windows;
  std::vector<PinsHeld> held;           // of each of `windows`
  std::set<std::string> elsewhere;      // the tabs of the Profile's other windows
  std::set<std::string> pinned;         // the pins of `windows`
  std::vector<std::pair<size_t, tabs::TabInterface*>> ordinary;  // their other tabs, by the window's place in `windows`
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (window->GetProfile() != profile.get() || !window->GetTabStripModel()) return true;
    const bool normal = IsNormalProfileWindow(window, profile.get()) && !IsQuickWindow(window) && CanUseSpaces(window) && !window->GetTabStripModel()->closing_all();
    PinsHeld own;
    for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
      content::WebContents* contents = tab->GetContents();
      if (normal && !tab->IsPinned()) {
        ordinary.emplace_back(windows.size(), tab);
        continue;
      }
      own.identities.insert(TabArchiveIdentity(contents));
      if (!normal) continue;
      pinned.insert(TabArchiveIdentity(contents));
      const GURL saved = SavedURL(contents);
      own.pins[TabArchiveIdentity(contents)] = {SpaceForTab(window, tab), (saved.is_empty() ? contents->GetURL() : saved).spec()};
      if (RestoredPins()[path].contains(TabArchiveIdentity(contents))) own.restored[TabArchiveIdentity(contents)] = {TabFolder(contents), IsFavorite(contents)};
    }
    if (normal) {
      windows.push_back(window);
      held.push_back(std::move(own));
    } else {
      elsewhere.insert(own.identities.begin(), own.identities.end());
    }
    return true;
  });
  if (windows.empty()) {  // (the next window asks again)
    PutBackAsked().erase(path);
    return;
  }
  std::vector<std::string> spaces, drafts;
  if (const base::ListValue* list = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).FindList("spaces")) {
    for (const base::Value& space : *list)
      if (const std::string* id = space.is_dict() ? space.GetDict().FindString("id") : nullptr) (IsDraftSpaceRecord(space.GetDict()) ? drafts : spaces).push_back(*id);
  }
  spaces.insert(spaces.end(), drafts.begin(), drafts.end());  // (a pin whose Space was lost takes the first: not one still being made)
  std::map<std::string, std::string> folders;
  if (const base::ListValue* list = profile->GetPrefs()->GetDict(kSidebarFoldersPref).FindList("folders")) {
    for (const base::Value& folder : *list) {
      const std::string* id = folder.is_dict() ? folder.GetDict().FindString("id") : nullptr;
      const std::string* space = folder.is_dict() ? folder.GetDict().FindString("space_id") : nullptr;
      if (id && space) folders[*id] = *space;
    }
  }
  const std::vector<RetainedPin>& carried = CarriedPins(profile.get());
  const std::set<std::string> removed = PinsRemovedHere(profile.get());
  // An ordinary tab of an older session may have a pin's identity (the page was pinned after that session was written). It goes on as a page of its own, and the pin is put back beside
  // it: with the pin's identity, moving it to another Space would read as unpinning the pin. The page of a pin the person unpinned keeps it, and so holds it.
  for (const auto& [window, tab] : ordinary) {
    const std::string identity = TabArchiveIdentity(tab->GetContents());
    const bool kept = pinned.contains(identity) || std::ranges::find(carried, identity, &RetainedPin::identity) != carried.end();
    if (kept && !removed.contains(identity)) RenewIdentity(tab->GetContents());
    else held[window].identities.insert(identity);
  }
  // A restored pin that was unpinned or closed before this pass stands for a saved one too, and takes it along: without this the saved one would be put back.
  std::map<std::string, PinFacts>& restored_as = RestoredAs()[path];
  for (const auto& [identity, facts] : restored_as) {
    if (!removed.contains(identity) || pinned.contains(identity)) continue;
    held.front().identities.insert(identity);
    held.front().pins[identity] = {facts.space, facts.saved_url};
    held.front().restored[identity] = {facts.folder, facts.favorite};
  }
  const std::vector<RetainedPin> order = WithCarriedPins(SnapshotPins(profile.get()), carried, {});
  std::map<std::string, std::string> stands;
  const std::vector<std::vector<RetainedPin>> back =
      PinsToPutBack(order, carried, held, elsewhere, removed, spaces, folders, &PutBackPins()[path], &stands);
  for (const auto& [restored, saved] : stands) {
    if (removed.contains(restored) && !pinned.contains(restored)) SnapshotRemove(profile.get(), saved);
    else TakeSavedIdentity(profile.get(), windows, restored, saved);
  }
  // Each is asked about once: later the page pinned at the same address is another pin.
  for (const auto& [identity, facts] : restored_as)
    if (removed.contains(identity) && !pinned.contains(identity)) RestoredPins()[path].erase(identity);
  restored_as.clear();
  for (size_t i = 0; i < windows.size(); ++i)
    if (!back[i].empty()) AddPinsBack(windows[i], order, back[i]);
}

}  // namespace

static void FillNewWindowPinsAfter(BrowserWindowInterface* window, int polls);

void FillNewWindowPins(BrowserWindowInterface* window) {
  if (window && window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !window->GetProfile()->IsOffTheRecord()) {
    WatchClosingWindows();
    const BrowserInitState* init = BrowserInitState::From(window);
    const bool restored = !init || init->is_session_restore();  // it may lack what a pass put back before it was made
    if (PutBackAsked().insert(window->GetProfile()->GetPath()).second || restored) SchedulePutBack(window->GetProfile());
  }
  FillNewWindowPinsAfter(window, 0);
}

static void FillNewWindowPinsAfter(BrowserWindowInterface* window, int polls) {
  if (!window || window->IsDeleteScheduled() || window->GetType() != BrowserWindowInterface::TYPE_NORMAL) return;
  Profile* profile = window->GetProfile();
  WatchForSnapshots(window);
  // A window the person asked for, a moment ago, or one made by dragging a tab out of a window (once the drag is over). A window that can't
  // take copies (a restored one, an extension's) leaves the request for the window that was asked for.
  DropOldRequests();
  const auto request = Requests().find(profile);
  const BrowserInitState* init = BrowserInitState::From(window);
  TabStripModel* model = window->GetTabStripModel();
  NewWindowFacts facts;
  facts.private_window = profile->IsOffTheRecord();
  facts.spaces = CanUseSpaces(window);
  facts.restoring = !init || init->is_session_restore();
  facts.dragged_out = init && init->create_params().in_tab_dragging;
  facts.drag_active = TabDragController::IsActive();
  facts.tabs_held = model && model->count() > 0;
  facts.requested = request != Requests().end();
  facts.own_pins = model && model->IndexOfFirstNonPinnedTab() > 0;  // it has pins of its own
  facts.reopening = ReopenedWindows().erase(window->GetSessionID()) > 0;
  const NewWindowFillPlan plan_for_window = PlanNewWindowFill(facts);
  if (plan_for_window.fill == NewWindowFill::kWaitForDrag) {
    // The new window is part of the drag until it is dropped: a drag that goes on into another window's tab strip closes it.
    if (polls < kDragFillMaxPolls)
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE,
          base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window, int polls) {
            if (window) FillNewWindowPinsAfter(window.get(), polls);
          }, window->GetWeakPtr(), polls + 1),
          base::Milliseconds(kDragFillPollMs));
    return;
  }
  if (plan_for_window.fill != NewWindowFill::kFill || !model) return;
  if (plan_for_window.takes_request) {
    request->second.pop_front();
    if (request->second.empty()) Requests().erase(request);
  }

  // The window with the most pins (a window holding one moved pin isn't the
  // template); the most recently used of equals. With every other window
  // closed, the pins the last one left.
  const std::optional<Collected> collected = TemplateFor(window, profile);
  if (!collected || collected->unique.empty()) return;
  const std::vector<PinCopy>& unique = collected->unique;
  const auto& specs = collected->specs;
  const auto& layouts = collected->layouts;

  constexpr size_t kBatch = 25;
  auto plan = std::make_shared<FillPlan>();
  plan->refs = std::make_shared<FillRefs>(profile->GetPath());
  for (const PinCopy& copy : unique) {
    plan->refs->Name(copy.identity);
    plan->order.push_back(copy.identity);
  }
  // A template window that has already lost the pin that was dragged out of it has no place for it: the order is the source window's from before
  // the detach (the record the detach made), not the snapshot, which ordinary sync may have changed since; the snapshot only when there is no record.
  if (facts.dragged_out) {
    // This drag's own session, claimed by the first window that asks (the one the drag made), or none: never "the latest one for the Profile".
    std::vector<std::string> captured;
    if (const auto session = TearOffFor(window, /*claim=*/true)) {
      captured = session->capture.order;
      session->destination_done = true;
      ReleaseTearOffIfDone(session);
    }
    plan->order = PinOrderForFill(captured, {}, plan->order);
  }
  for (const auto& [begin, end] : SpaceRuns(unique)) {
    for (size_t start = begin; start < end; start += kBatch) {
      std::vector<SpaceTabSpec> batch;
      for (size_t i = start; i < std::min(end, start + kBatch); ++i) batch.push_back(specs.at(unique[i].identity));
      plan->batches.emplace_back(unique[begin].space, std::move(batch));
    }
  }
  for (auto& panes : SplitPanes(unique)) {
    const auto layout = layouts.find(collected->split_of.at(panes.front()));
    if (layout != layouts.end()) plan->splits.emplace_back(std::move(panes), layout->second);
  }
  // A window the person dragged a tab out into is not watched: it holds a page of the person's own, so no close of "only copies" is ever
  // right for it (HoldsOnlyPinCopies is false for a window with no watch).
  if (plan_for_window.watch_copies) {
    auto watch = std::make_unique<CopiesWatch>(window, window->GetSessionID());
    for (const auto& copy : unique) {
      const SpaceTabSpec& spec = specs.at(copy.identity);
      watch->made.emplace(copy.identity, MadeCopy{copy.space, spec.folder, spec.name, spec.emoji, GURL(spec.url),
                                                  spec.favorite, spec.snooze_until_ms});
    }
    Watches()[window->GetSessionID()] = std::move(watch);
  }
  AddBatch(window->GetWeakPtr(), plan, 0);
}

bool HoldsOnlyPinCopies(BrowserWindowInterface* window, const tabs::TabInterface* except) {
  CopiesWatch* watch = window ? WatchFor(window) : nullptr;
  if (!watch || !watch->untouched() || watch->closing) return false;
  const std::set<std::string> elsewhere = PinsElsewhere(window);
  bool any_pin = false;
  for (auto* tab : *window->GetTabStripModel()) {
    if (tab == except) continue;
    if (!tab->IsPinned() || !IsStashed(tab->GetContents())) return false;
    const std::string identity = TabArchiveIdentity(tab->GetContents());
    const auto made = watch->made.find(identity);
    if (made == watch->made.end() || !(made->second == CopyNow(window, tab)) || !elsewhere.contains(identity))
      return false;
    any_pin = true;
  }
  return any_pin;
}

void CloseCopiesWindow(BrowserWindowInterface* window) {
  if (!window || !window->GetWindow()) return;
  if (CopiesWatch* watch = WatchFor(window)) watch->closing = true;
  const SessionID::id_type id = window->GetSessionID().id();
  Profile* profile = window->GetProfile();
  // Recently Closed's entries now: only the one this close writes goes.
  std::set<SessionID::id_type> before;
  if (auto* service = TabRestoreServiceFactory::GetForProfile(profile))
    for (const auto& entry : service->entries()) before.insert(entry->id.id());
  window->GetWindow()->Close();
  // The entry is written as the window closes (a moment later on some
  // paths); reopening it would only bring back the copies.
  auto forget = [](base::WeakPtr<Profile> profile, SessionID::id_type id, std::set<SessionID::id_type> before) {
    auto* service = profile ? TabRestoreServiceFactory::GetForProfileIfExisting(profile.get()) : nullptr;
    if (!service) return;
    std::vector<SessionID> drop;
    for (const auto& entry : service->entries()) {
      if (before.contains(entry->id.id())) continue;
      if (entry->type == sessions::tab_restore::Type::WINDOW) {
        const auto& closed = static_cast<const sessions::tab_restore::Window&>(*entry);
        if (std::ranges::any_of(closed.tabs, [id](const auto& tab) { return tab->browser_id == id; }))
          drop.push_back(entry->id);
      } else if (entry->type == sessions::tab_restore::Type::TAB &&
                 static_cast<const sessions::tab_restore::Tab&>(*entry).browser_id == id) {
        drop.push_back(entry->id);
      }
    }
    for (const SessionID entry : drop) service->RemoveEntryById(entry);
  };
  for (const base::TimeDelta delay : {base::Milliseconds(500), base::Seconds(3)}) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(forget, profile->GetWeakPtr(), id, before), delay);
  }
}

namespace {

// Another window's copy of the unloaded pin `tab`: one that has loaded first
// (the most recently used window's first); with `loaded_only` false, then one
// restored with its window that hasn't loaded yet.
tabs::TabInterface* FindTwin(BrowserWindowInterface* window, tabs::TabInterface* tab, bool loaded_only) {
  if (!window || !tab || !tab->IsPinned() || !IsStashed(tab->GetContents())) return nullptr;
  const std::string identity = TabArchiveIdentity(tab->GetContents());
  if (identity.empty()) return nullptr;
  // A page that has loaded comes first; then one restored with its window
  // that hasn't loaded yet (it isn't a second copy either).
  tabs::TabInterface* waiting = nullptr;
  tabs::TabInterface* open = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* other) {
    if (other == window || !IsNormalProfileWindow(other, window->GetProfile())) return true;
    TabStripModel* model = other->GetTabStripModel();
    for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) {
      tabs::TabInterface* candidate = model->GetTabAtIndex(i);
      content::WebContents* contents = candidate->GetContents();
      if (IsStashed(contents) || TabArchiveIdentity(contents) != identity) continue;
      if (!contents->GetController().NeedsReload() && !contents->WasDiscarded()) {
        open = candidate;
        return false;
      }
      if (!waiting && !loaded_only) waiting = candidate;
    }
    return true;
  });
  return open ? open : waiting;
}

}  // namespace

tabs::TabInterface* LoadedTwinElsewhere(BrowserWindowInterface* window, tabs::TabInterface* tab) {
  return FindTwin(window, tab, /*loaded_only=*/false);
}

std::optional<std::vector<RetainedPin>> RetainedProfilePins(Profile* profile) {
  const std::vector<RetainedPin>& carried = CarriedPins(profile);
  std::vector<RetainedPin> pins = SnapshotPins(profile);
  std::set<std::string> in_snapshot;
  for (const RetainedPin& pin : pins) in_snapshot.insert(pin.identity);
  if (std::ranges::any_of(carried, [&](const RetainedPin& pin) { return !in_snapshot.contains(pin.identity); })) {
    // One a window holds and the snapshot has not taken yet is read from the window by whoever reads this.
    std::set<std::string> held;
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
      if (!IsNormalProfileWindow(window, profile)) return true;
      TabStripModel* model = window->GetTabStripModel();
      for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) held.insert(TabArchiveIdentity(model->GetTabAtIndex(i)->GetContents()));
      return true;
    });
    pins = WithCarriedPins(std::move(pins), carried, held);
  }
  if (pins.empty() && !Snapshots().contains(profile->GetPath())) return std::nullopt;
  return pins;
}

std::vector<RetainedPin> SavedProfilePins(Profile* profile) {
  return WithCarriedPins(SnapshotPins(profile), CarriedPins(profile), {});
}

std::optional<split_tabs::SplitTabVisualData> RetainedSplitLayout(Profile* profile, const std::string& split) {
  const auto it = Snapshots().find(profile->GetPath());
  if (it == Snapshots().end() || split.empty()) return std::nullopt;
  const auto layout = it->second.layouts.find(split);
  if (layout == it->second.layouts.end()) return std::nullopt;
  return layout->second;
}

bool ShowsErrorPage(content::WebContents* contents) {
  return contents->GetPrimaryMainFrame()->IsErrorDocument();
}

namespace {
// The address a pin's title is for.
GURL PinPageURL(content::WebContents* contents) {
  const GURL saved = SavedURL(contents);
  return saved.is_valid() ? saved : contents->GetLastCommittedURL();
}
// The title the tab's page has; "" for a page with none (WebContents::GetTitle gives such a page its address).
std::u16string EntryTitle(content::WebContents* contents) {
  auto* entry = contents->GetController().GetLastCommittedEntry();
  return entry ? entry->GetTitle() : std::u16string();
}
// Whether `title` is what an error page for `url` is titled (components/error_page/common/localized_error.cc). After a restart nothing else tells: the session brings the title back.
bool IsErrorPageTitle(const std::u16string& title, const GURL& url) {
  // (An address is wrapped in direction marks in a right-to-left language.)
  return base::i18n::StripWrappingBidiControlCharacters(title) == (url.SchemeIsHTTPOrHTTPS() ? url_formatter::IDNToUnicode(url.GetHost())
                                             : url_formatter::FormatUrl(url, url_formatter::kFormatUrlOmitNothing, base::UnescapeRule::NORMAL, nullptr, nullptr, nullptr));
}
}  // namespace

std::string LoadedPinTitle(content::WebContents* contents) {
  const GURL url = PinPageURL(contents);
  // (A tab that is still loading what the session brought back has the page's entry, and its frame has no address yet.)
  if (IsStashed(contents) || contents->WasDiscarded() || ShowsErrorPage(contents) || contents->GetLastCommittedURL() != url ||
      contents->GetPrimaryMainFrame()->GetLastCommittedURL() != url) {
    return std::string();
  }
  // The page that just took an error page's place gives its own title a moment later, and shows that one's until then. (A page may be titled with its host itself.)
  const std::u16string title = EntryTitle(contents);
  if (IsErrorPageTitle(title, url) && !contents->IsDocumentOnLoadCompletedInPrimaryMainFrame()) return std::string();
  return base::UTF16ToUTF8(title);
}

std::string PinPageTitle(content::WebContents* contents) {
  if (std::string title = LoadedPinTitle(contents); !title.empty()) return title;
  const GURL url = PinPageURL(contents);
  // A tab that is not loaded holds the title its page had. An error page's is not one.
  if (!ShowsErrorPage(contents) && contents->GetLastCommittedURL() == url) {
    const std::u16string title = EntryTitle(contents);
    if (!title.empty() && !IsErrorPageTitle(title, url)) return base::UTF16ToUTF8(title);
  }
  return KeptTitle(Profile::FromBrowserContext(contents->GetBrowserContext()), TabArchiveIdentity(contents), url);
}

void UpdateRetainedPinTitle(Profile* profile, const std::string& identity, const std::string& title) {
  if (title.empty()) return;
  const auto it = Snapshots().find(profile->GetPath());
  if (it == Snapshots().end()) return;
  const auto spec = it->second.specs.find(identity);
  if (spec == it->second.specs.end() || spec->second.title == title) return;
  spec->second.title = title;
  ScheduleKeptSave(profile);
}

void RetainPin(Profile* profile, const RetainedPin& pin) {
  if (pin.identity.empty() || !GURL(pin.url).is_valid()) return;
  Collected& snapshot = Snapshots()[profile->GetPath()];
  if (snapshot.specs.contains(pin.identity)) return;
  SpaceTabSpec spec;
  spec.identity = pin.identity;
  spec.url = pin.url;
  spec.title = pin.title;
  spec.folder = pin.folder;
  spec.name = pin.name;
  spec.emoji = pin.emoji;
  spec.added_ms = pin.added_ms;
  spec.pinned = true;
  spec.favorite = pin.favorite;
  spec.snooze_until_ms = pin.snooze_until_ms;  // a tab made from it again is asleep as it was
  snapshot.specs[pin.identity] = std::move(spec);
  snapshot.unique.push_back({pin.identity, pin.space, std::string()});
  ScheduleKeptSave(profile);
}

void RehomeRetainedPins(Profile* profile, std::string_view from, std::string_view to, const std::set<std::string>& moved_identities) {
  for (RetainedPin& pin : CarriedPins(profile)) {
    if (!RehomeKeptPin(pin.identity, pin.space, from, moved_identities)) continue;
    pin.space = std::string(to);
    pin.folder.clear();
  }
  ScheduleKeptSave(profile);
  const auto it = Snapshots().find(profile->GetPath());
  if (it == Snapshots().end()) return;
  for (PinCopy& copy : it->second.unique) {
    if (!RehomeKeptPin(copy.identity, copy.space, from, moved_identities)) continue;
    copy.space = std::string(to);
    if (const auto spec = it->second.specs.find(copy.identity); spec != it->second.specs.end()) spec->second.folder.clear();
  }
}

void ForgetRetainedPin(Profile* profile, const std::string& identity) {
  if (profile && !identity.empty()) SnapshotRemove(profile, identity);
}

void ForgetQueuedPinReports(Profile* profile, const std::string& identity) {
  if (!profile || identity.empty()) return;
  std::erase_if(Notes(), [&](const PinNote& note) {
    return QueuedReportDiesWithRemoteUnpin(note.profile.get() == profile && note.facts.identity == identity, note.facts.pinned, note.kind == PinChangeKind::kLoad);
  });
}

namespace {

// A pinned tab being closed on purpose (ForgetPinWhenClosed). It lives as long as the page: when the page is gone the Profile forgets the pin again (it may have been kept again while the
// page was waiting for an answer), and when the page is kept the mark stays but no longer counts.
class PinClosing : public content::WebContentsObserver, public content::WebContentsUserData<PinClosing> {
 public:
  ~PinClosing() override = default;

  void Closing() { kept_ = false; }
  bool closing() const { return !kept_; }

  // The page answered "stay" (or the person did): the close is off, and it is an ordinary pin again. The Profile forgot it, and nothing kept it while it was
  // closing: a note brings the Profile and its other windows back in step (FlushNotes).
  void BeforeUnloadFired(bool proceed) override {
    if (!proceed) Kept();
  }
  void BeforeUnloadDialogCancelled() override { Kept(); }
  void WebContentsDestroyed() override {
    if (!kept_ && profile_) ForgetRetainedPin(profile_.get(), identity_);
  }

 private:
  friend class content::WebContentsUserData<PinClosing>;
  PinClosing(content::WebContents* contents, base::WeakPtr<Profile> profile, std::string identity)
      : content::WebContentsObserver(contents),
        content::WebContentsUserData<PinClosing>(*contents),
        profile_(std::move(profile)),
        identity_(std::move(identity)) {}

  void Kept() {
    if (kept_) return;
    kept_ = true;
    NotifyPinChanged(web_contents(), PinChangeKind::kEdit);
  }

  base::WeakPtr<Profile> profile_;
  std::string identity_;
  bool kept_ = false;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(PinClosing);

}  // namespace

void ForgetPinWhenClosed(content::WebContents* contents) {
  if (!contents) return;
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  const std::string identity = TabArchiveIdentity(contents);
  if (!profile || identity.empty()) return;
  ForgetRetainedPin(profile, identity);
  PinClosing::CreateForWebContents(contents, profile->GetWeakPtr(), identity);  // nothing when it is there already
  PinClosing::FromWebContents(contents)->Closing();
}

bool IsPinClosing(content::WebContents* contents) {
  const PinClosing* mark = contents ? PinClosing::FromWebContents(contents) : nullptr;
  return mark && mark->closing();
}

void ForgetRetainedPins(Profile* profile, std::string_view space, const std::set<std::string>& folders) {
  std::vector<PinPlace> places;
  for (const RetainedPin& pin : WithCarriedPins(SnapshotPins(profile), CarriedPins(profile), {})) places.push_back({pin.identity, pin.space, pin.folder, pin.favorite});
  for (const std::string& identity : PinsGoneWith(places, space, folders)) SnapshotRemove(profile, identity);
}

bool PinOpenElsewhere(const tabs::TabInterface* tab) {
  if (!tab || !tab->IsPinned()) return false;
  auto* mutable_tab = const_cast<tabs::TabInterface*>(tab);
  BrowserWindowInterface* window = mutable_tab->GetBrowserWindowInterface();
  content::WebContents* contents = mutable_tab->GetContents();
  if (!window || !contents || !IsStashed(contents)) return false;
  const LoadedIndex& index = LoadedPins(window->GetProfile());
  const auto holders = index.windows.find(TabArchiveIdentity(contents));
  if (holders == index.windows.end()) return false;
  return std::ranges::any_of(holders->second,
                             [&](const BrowserWindowInterface* other) { return other != window; });
}

bool PinLoadedElsewhereCached(const tabs::TabInterface* tab) {
  if (!tab || !tab->IsPinned()) return false;
  auto* mutable_tab = const_cast<tabs::TabInterface*>(tab);
  BrowserWindowInterface* window = mutable_tab->GetBrowserWindowInterface();
  content::WebContents* contents = mutable_tab->GetContents();
  if (!window || !contents) return false;
  const LoadedIndex& index = LoadedPins(window->GetProfile());
  const auto holders = index.windows.find(TabArchiveIdentity(contents));
  if (holders == index.windows.end()) return false;
  return std::ranges::any_of(holders->second,
                             [&](const BrowserWindowInterface* other) { return other != window; });
}

bool PinLoadedElsewhere(const tabs::TabInterface* tab) {
  if (!tab || !tab->IsPinned()) return false;
  auto* mutable_tab = const_cast<tabs::TabInterface*>(tab);
  BrowserWindowInterface* window = mutable_tab->GetBrowserWindowInterface();
  content::WebContents* contents = mutable_tab->GetContents();
  if (!window || !contents) return false;
  const std::string identity = TabArchiveIdentity(contents);
  if (identity.empty()) return false;
  // The windows' tab strips as they are now, not the index of loaded pins (which a restored page that finished loading
  // has not told): this decides whether a pin may be removed from under another window.
  bool loaded = false;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* other) {
    if (other == window || !IsNormalProfileWindow(other, window->GetProfile())) return true;
    TabStripModel* model = other->GetTabStripModel();
    for (int i = 0; i < model->IndexOfFirstNonPinnedTab() && !loaded; ++i) {
      content::WebContents* copy = model->GetTabAtIndex(i)->GetContents();
      loaded = copy && TabArchiveIdentity(copy) == identity && !IsStashed(copy) && !copy->WasDiscarded() &&
               !copy->GetController().NeedsReload();
    }
    return !loaded;
  });
  return loaded;
}

bool PinShownElsewhere(const tabs::TabInterface* tab) {
  if (!tab || !tab->IsPinned()) return false;
  auto* mutable_tab = const_cast<tabs::TabInterface*>(tab);
  BrowserWindowInterface* window = mutable_tab->GetBrowserWindowInterface();
  content::WebContents* contents = mutable_tab->GetContents();
  if (!window || !contents) return false;
  const std::string identity = TabArchiveIdentity(contents);
  bool shown = false;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* other) {
    if (other == window || !IsNormalProfileWindow(other, window->GetProfile())) return true;
    TabStripModel* model = other->GetTabStripModel();
    // What is in front is the active tab and, in a split view, every page of that split (up to four): only those are
    // looked at, so that drawing every row of a long sidebar does not walk every other window's pins.
    tabs::TabInterface* active = model->GetActiveTab();
    if (!active || !active->IsPinned()) return true;
    std::vector<tabs::TabInterface*> front{active};
    if (const auto split = active->GetSplit()) front = model->GetSplitData(*split)->ListTabs();
    for (tabs::TabInterface* page : front)
      shown |= page && page->IsPinned() && page->GetContents() && TabArchiveIdentity(page->GetContents()) == identity;
    return !shown;
  });
  return shown;
}

void FlushPinSync() {
  FlushNotes();  // (the task already posted for these finds nothing left to do)
  RefreshDueSnapshots();
  SaveDueKeptPins();
}

void NotePinLeftOpen(content::WebContents* contents, const std::string& identity) {
  Profile* profile = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
  if (!profile || profile->IsOffTheRecord() || identity.empty()) return;
  const SessionID tab = sessions::SessionTabHelper::IdForTab(contents);
  if (!tab.is_valid()) return;
  NoteOpenTab(LeftOpenDue()[profile->GetPath()], profile->GetPath(), identity, tab.id());
  ScheduleKeptSave(profile);
}

void NotePinRestored(content::WebContents* contents, int pins_only_from) {
  Profile* profile = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
  if (!profile || profile->IsOffTheRecord()) return;
  const std::string identity = TabArchiveIdentity(contents);
  RestoredPins()[profile->GetPath()].insert(identity);
  // (under an identity the saved list does not have: a pass is to see it, also in a window that was there before)
  const std::vector<RetainedPin>& carried = CarriedPins(profile);
  const bool other = std::ranges::find(carried, identity, &RetainedPin::identity) == carried.end();
  if (other) {
    SchedulePutBack(profile);
    PinFacts facts = FactsOf(contents, identity);
    if (facts.saved_url.empty()) facts.saved_url = contents->GetURL().spec();
    RestoredAs()[profile->GetPath()][identity] = std::move(facts);
  }
  const SessionID tab = sessions::SessionTabHelper::IdForTab(contents);
  if (pins_only_from > 0 && tab.is_valid()) RestoredFrom()[profile->GetPath()][tab.id()] = {pins_only_from, identity, identity};
}

void NoteTabRestored(content::WebContents* contents) {
  Profile* profile = contents ? Profile::FromBrowserContext(contents->GetBrowserContext()) : nullptr;
  if (!profile || profile->IsOffTheRecord()) return;
  const std::string identity = TabArchiveIdentity(contents);
  if (std::ranges::find(CarriedPins(profile), identity, &RetainedPin::identity) != CarriedPins(profile).end() && !PinsRemovedHere(profile).contains(identity)) RenewIdentity(contents);
}

void AddRemovedPins(Profile* profile, PresentPins* present) {
  for (const std::string& identity : PinsRemovedHere(profile)) present->Removed(identity);
  if (profile->IsOffTheRecord()) return;
  if (const auto from = RestoredFrom().find(profile->GetPath()); from != RestoredFrom().end()) AddPutBack(*present, from->second);
  for (const auto& [identity, tab] : LeftOpenPref(profile->GetPrefs())) present->Unpinned(identity, tab);
  if (const auto due = LeftOpenDue().find(profile->GetPath()); due != LeftOpenDue().end())
    for (const auto& [identity, tab] : due->second) present->Unpinned(identity, tab);
}

bool RestoredPinsAwaitPutBack(Profile* profile) {
  return !profile->IsOffTheRecord() && PutBackPending().contains(profile->GetPath()) && PutBackMayRename(CarriedPins(profile), RestoredPins()[profile->GetPath()]);
}

std::set<std::string> RemovedProfilePins(Profile* profile) {
  std::set<std::string> out;
  if (profile->IsOffTheRecord()) return out;
  if (profile->GetPrefs()->FindPreference(kRemovedPinsPref)) {
    for (const base::Value& entry : profile->GetPrefs()->GetList(kRemovedPinsPref))
      if (entry.is_string()) out.insert(entry.GetString());
  }
  if (const auto due = RemovalsDue().find(profile->GetPath()); due != RemovalsDue().end()) out.insert(due->second.begin(), due->second.end());
  return out;
}

void NotifyPinChanged(content::WebContents* contents, PinChangeKind kind) {
  if (!contents) return;
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!profile || profile->IsOffTheRecord()) return;
  ++g_generation;
  const std::string identity = TabArchiveIdentity(contents);
  if (identity.empty()) return;
  PinNote note{profile->GetWeakPtr(), contents->GetWeakPtr(), FactsOf(contents, identity), kind};
  // An unpin is written at once, not with the pass: the browser may quit before it.
  if (!note.facts.pinned && kind != PinChangeKind::kLoad) ScheduleKeptSave(profile);
  auto& notes = Notes();
  const auto same = std::ranges::find_if(
      notes, [&](const PinNote& other) { return other.profile.get() == profile && other.facts.identity == identity; });
  if (same == notes.end()) {
    notes.push_back(std::move(note));
  } else if (PinReportReplaces(same->kind, same->facts.pinned, kind, note.facts.pinned)) {
    *same = std::move(note);
  }
  // A moment later: the tab strip has settled (a tab made a pin is moved into
  // the pinned part after the stash is written), and a burst is one pass.
  PostFlush(base::Milliseconds(150));
  // The Snoozed entry of the tab strip (tabs on top) follows the pins: a pin snoozed, woken, unpinned or moved to another Space, in this window or another. A burst (a session coming back)
  // is one look.
  static bool looking_soon = false;
  if (!looking_soon) {
    looking_soon = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce([] {
          looking_soon = false;
          RefreshSnoozedTabs();
          // The Library's Spaces page lists each Space's snoozed pins on its card.
          RefreshSpacesSnoozed();
        }),
        base::Milliseconds(250));
  }
}

}  // namespace crescent
