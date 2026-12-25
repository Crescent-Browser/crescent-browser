// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/prism_views.h"
#include "crescent/profile_delete_policy.h"
#include "base/trace_event/trace_event.h"
#include "crescent/safe_mode.h"
#include "crescent/window_pins.h"

#include <algorithm>
#include <deque>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/uuid.h"
#include "base/values.h"
#include "base/no_destructor.h"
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
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/desktop_browser_window_capabilities.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/views/tabs/dragging/tab_drag_controller.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/core/session_id.h"
#include "components/sessions/core/tab_restore_service.h"
#include "components/sessions/core/tab_restore_types.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "crescent/change_origin.h"
#include "crescent/command_bar.h"
#include "crescent/folder_registry.h"
#include "crescent/kept_pins.h"
#include "crescent/live_folder_engine.h"
#include "crescent/removal_prefs.h"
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
    // A pin that has navigated away shows another page's title; its copy
    // takes the title its saved page gives when it loads.
    if (!saved.is_valid() || contents->GetLastCommittedURL() == saved)
      spec.title = base::UTF16ToUTF8(contents->GetTitle());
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

// The pins whose tab stands where the start put it because its own place was gone, by identity: its own place, and the place it stands in. Seeded from what the Profile kept (CarriedPins), so that it outlives restarts.
struct PutElsewhere {
  std::string own_space, own_folder, space, folder;
};
std::vector<RetainedPin>& CarriedPins(Profile* profile);
std::map<std::string, PutElsewhere>& PinsPutElsewhere(Profile* profile) {
  static base::NoDestructor<std::map<base::FilePath, std::map<std::string, PutElsewhere>>> all;
  const auto [it, first] = all->try_emplace(profile->GetPath());
  if (first) {
    for (const RetainedPin& pin : CarriedPins(profile))
      if (!pin.own_space.empty() || !pin.own_folder.empty()) it->second[pin.identity] = {pin.own_space, pin.own_folder, pin.space, pin.folder};
  }
  return it->second;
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
    // Its own place, while its tab stands where the start put it (PinsPutElsewhere); once it stands anywhere else the memory ends.
    auto& put = PinsPutElsewhere(profile);
    if (const auto own = put.find(pin.identity); own != put.end()) {
      if (!pin.favorite && own->second.space == pin.space && own->second.folder == pin.folder) {  // (a move to the Favorites ends it too)
        pin.own_space = own->second.own_space;
        pin.own_folder = own->second.own_folder;
      } else {
        put.erase(own);
      }
    }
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

// The pins removed from each Profile (SnapshotRemove) since its preferences were last written, by Profile directory: the marker each will have (docs/plans/removals-without-questions.md, 7.1).
std::map<base::FilePath, std::map<std::string, removals::Marker>>& RemovalsDue() {
  static base::NoDestructor<std::map<base::FilePath, std::map<std::string, removals::Marker>>> due;
  return *due;
}
// The older notes of removed pins (kRemovedPinsPref) are no longer written: a marker is (removal_prefs.h). The list is still read, and a pin that is one of the Profile's again is taken off it.

// Whether a report still waiting for its pass says the pin was unpinned (defined with the reports).
bool UnpinReported(const Profile* profile, const std::string& identity);
// The reason a report still waiting for its pass gives for the unpin (the one it was made under: ScopedPinReason; an unpin nobody gave a reason for is the person's own, in a window), nullopt when none says it was unpinned.
std::optional<removals::Why> UnpinReason(const Profile* profile, const std::string& identity);

// Writes what the Profile keeps to its preferences.
void SaveKeptPins(Profile* profile) {
  PrefService* prefs = profile->GetPrefs();
  if (!prefs->FindPreference(kKeptPinsPref)) return;
  std::vector<RetainedPin> pins = WithCarriedPins(SnapshotPins(profile), CarriedPins(profile), {});
  // An unpin just before the browser quits, its pass still to run, is kept too (and is the person's: it gets its marker).
  std::set<std::string> unpinned;
  std::erase_if(pins, [&](const RetainedPin& pin) {
    const std::optional<removals::Why> reason = UnpinReason(profile, pin.identity);
    if (!reason) return false;
    if (removals::WritesMarker(*reason)) unpinned.insert(pin.identity);  // (another computer's removal, a move: no marker of this computer's)
    return true;
  });
  base::ListValue list = EncodeKeptPins(pins);
  const base::ListValue& saved = prefs->GetList(kKeptPinsPref);
  std::set<std::string> left;
  for (const RetainedPin& pin : pins) left.insert(pin.identity);
  // The deletions made since the last pass: a marker each, in the same change of preferences as the list. A pin that is one of the Profile's again has none.
  std::vector<removals::Marker> due;
  if (const auto found = RemovalsDue().find(profile->GetPath()); found != RemovalsDue().end()) {
    for (auto& [identity, marker] : found->second)
      if (!left.contains(identity)) due.push_back(std::move(marker));
    RemovalsDue().erase(found);
  }
  for (const std::string& identity : unpinned) due.push_back(NewMarker(removals::kPin, identity));
  std::set<std::string> dropped;  // the pins that left the list since it was last written
  for (const RetainedPin& pin : DecodeKeptPins(saved))
    if (!left.contains(pin.identity)) dropped.insert(pin.identity);
  const bool removed = !due.empty();
  if (removed) AddMarkers(prefs, due);
  if (CheckingRemovals()) {
    std::set<std::string> marked;
    for (const removals::Marker& marker : ReadRemovalMarkers(prefs)) marked.insert(marker.thing);
    CheckDropped(prefs, dropped, marked);
  }
  // A pin that is one of the Profile's again: its marker ends, and so does an older note of it.
  if (!left.empty()) {
    std::vector<removals::Marker> markers = ReadRemovalMarkers(prefs);
    removals::Present present;
    present.pins = left;
    std::set<std::string> withdrawn;
    removals::DropPresent(&markers, present, true, false, false, &withdrawn);
    if (!withdrawn.empty()) EndMarkers(withdrawn);
  }
  if (prefs->FindPreference(kRemovedPinsPref)) {
    base::ListValue noted;
    for (const base::Value& entry : prefs->GetList(kRemovedPinsPref))
      if (entry.is_string() && !left.contains(entry.GetString())) noted.Append(entry.GetString());
    if (noted != prefs->GetList(kRemovedPinsPref)) prefs->SetList(kRemovedPinsPref, std::move(noted));
  }
  if (list != saved) prefs->SetList(kKeptPinsPref, std::move(list));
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

// Whether the Profile keeps the pin: by what its windows have built, or by the list of the run before.
bool KeepsPin(Profile* profile, const std::string& identity) {
  if (std::ranges::any_of(CarriedPins(profile), [&](const RetainedPin& pin) { return pin.identity == identity; })) return true;
  const auto it = Snapshots().find(profile->GetPath());
  return it != Snapshots().end() && it->second.specs.contains(identity);
}

// The Profile keeps the pin no more. When `why` is the person's own deletion the removal is noted for sync with a marker (removal_prefs.h); any other reason is named and writes none.
void SnapshotRemove(Profile* profile, const std::string& identity, removals::Why why) {
  PinsPutElsewhere(profile).erase(identity);  // (removed: a pin made again under the same identity starts with nothing remembered)
  if (!identity.empty()) ProfileDropsPin(profile->GetPath(), identity);  // (remembered only while a fill names it)
  std::erase_if(CarriedPins(profile), [&](const RetainedPin& pin) { return pin.identity == identity; });
  if (!identity.empty() && !profile->IsOffTheRecord()) {  // (a private window's directory is the Profile's own)
    if (removals::WritesMarker(why)) {
      RemovalsDue()[profile->GetPath()].emplace(identity, NewMarker(removals::kPin, identity));
    } else {
      DeclareDropped(profile->GetPrefs(), {identity});
    }
  }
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

// Makes the kept pins no window shows into tabs again, after a start (defined with the fills).
void BringBackKeptPins(Profile* profile);

void RefreshDueSnapshots() {
  auto work = std::move(SnapshotsDue());
  SnapshotsDue().clear();
  for (const auto& profile : work) {
    if (!profile) continue;
    RefreshSnapshot(profile.get());
    BringBackKeptPins(profile.get());
  }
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
  // Safe mode's dialog comes first and needs no Spaces: a Profile whose registry is invalid or cannot be written is one the person may need it for most. It shows
  // once per run, from the first ordinary window that is up.
  if (!profile->IsOffTheRecord()) MaybeShowSafeModeDialog(window);
  if (profile->IsOffTheRecord() || !CanUseSpaces(window) || SnapshotWatches().contains(window->GetSessionID())) return;
  SnapshotWatches()[window->GetSessionID()] = std::make_unique<SnapshotWatch>(window, window->GetSessionID());
  ScheduleSnapshot(profile);
}

// The window of the Profile with the most pins, other than `but`; null with none.
BrowserWindowInterface* FullestWindow(const BrowserWindowInterface* but, const Profile* profile) {
  std::vector<BrowserWindowInterface*> windows;
  std::vector<int> counts;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* other) {
    if (other == but || !IsNormalProfileWindow(other, profile)) return true;
    windows.push_back(other);
    counts.push_back(PinCount(other));
    return true;
  });
  const int pick = TemplateWindow(counts);
  return pick < 0 ? nullptr : windows[static_cast<size_t>(pick)];
}

// The pins a new window copies: the window with the most pins, else the
// snapshot of the last window of the Profile.
std::optional<Collected> TemplateFor(BrowserWindowInterface* window, Profile* profile) {
  if (BrowserWindowInterface* from = FullestWindow(window, profile)) return CollectPins(from);
  const auto snapshot = Snapshots().find(profile->GetPath());
  if (snapshot != Snapshots().end()) return snapshot->second;
  return std::nullopt;
}

// Who is making the change now, when it is a script or an agent.
std::optional<ChangeOrigin> ScriptOriginNow() {
  if (CurrentScriptActor().empty()) return std::nullopt;
  return CurrentChangeOrigin();
}

// The copies to add, in the source's order: Space runs, cut into batches.
struct FillPlan {
  // Whose changes the batches are. Those after the first run in tasks of their own, after a script's call is over: they are still its changes.
  std::optional<ChangeOrigin> origin = ScriptOriginNow();
  std::vector<std::pair<std::string, std::vector<SpaceTabSpec>>> batches;  // (Space, pins)
  std::vector<std::vector<std::string>> splits;  // the panes of each split view among them
  base::WeakPtr<BrowserWindowInterface> from;    // the window they were read from, if any
  std::shared_ptr<FillRefs> refs;  // the pins it names, in the Profile's ledger until it is over
  std::vector<std::string> order;  // the identities of the template's pins, in order: where a pin goes among those the window holds (PinInsertionIndices)
  bool keeps_order = false;        // `order` is a window's from before a tab was dragged out of it: later batches keep it too
};

// A pin of a later batch as the Profile keeps it now (every pass writes that: SnapshotUpsert), and its Space. The fill read it when it was
// planned: it may have been moved or renamed since, and this window had no copy for that pass to change.
std::string ReadPinAgain(const base::FilePath& profile, const std::string& planned_space, SpaceTabSpec& spec) {
  const auto snapshot = Snapshots().find(profile);
  if (snapshot == Snapshots().end()) return planned_space;
  const auto kept = snapshot->second.specs.find(spec.identity);
  if (kept == snapshot->second.specs.end()) return planned_space;
  const std::string title = kept->second.url == spec.url ? spec.title : std::string();  // another page gives its title when it loads
  spec = kept->second;
  spec.title = title;
  const auto copy = std::ranges::find(snapshot->second.unique, spec.identity, &PinCopy::identity);
  return copy == snapshot->second.unique.end() ? planned_space : copy->space;
}

// The order a later batch puts its pins in: the one they are in now, unless the fill keeps its own.
std::vector<std::string> LaterBatchOrder(BrowserWindowInterface* window, const FillPlan& plan) {
  BrowserWindowInterface* from = plan.keeps_order ? nullptr : FullestWindow(window, window->GetProfile());
  if (!from) return plan.order;
  std::vector<std::string> order;
  TabStripModel* model = from->GetTabStripModel();
  for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) order.push_back(TabArchiveIdentity(model->GetTabAtIndex(i)->GetContents()));
  return order;
}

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
  std::optional<ScopedChangeOrigin> origin;
  if (plan->origin) origin.emplace(plan->origin->actor, plan->origin->name);
  if (watch) ++watch->adding;
  if (next < plan->batches.size()) {
    std::set<std::string> held;
    for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i)
      held.insert(TabArchiveIdentity(model->GetTabAtIndex(i)->GetContents()));
    // The pin's truth now, not when the fill was planned: one the Profile dropped since (unpinned, removed, deleted with its Space; also by another computer) is not added.
    const base::FilePath profile_path = window->GetProfile()->GetPath();
    // The first batch runs as soon as the fill is planned; the later ones in tasks of their own, by when a pin may have been moved or renamed.
    const bool later = next > 0;
    std::vector<SpaceTabSpec> fresh;
    std::vector<PinCopy> places;  // the Space of each
    for (SpaceTabSpec spec : plan->batches[next].second) {
      if (!FillAddsPin(held.contains(spec.identity), ProfileDroppedPin(profile_path, spec.identity))) continue;
      std::string space = plan->batches[next].first;
      if (later) space = ReadPinAgain(profile_path, space, spec);
      places.push_back({spec.identity, space, std::string()});
      fresh.push_back(std::move(spec));
    }
    // Each missing pin goes next to the pins before and after it in the template's order that this window holds (a dragged-out pin it holds is
    // kept where it is), not after them all.
    std::vector<std::string> window_pins, adding;
    for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) window_pins.push_back(TabArchiveIdentity(model->GetTabAtIndex(i)->GetContents()));
    for (const SpaceTabSpec& spec : fresh) adding.push_back(spec.identity);
    const std::vector<size_t> at = PinInsertionIndices(later ? LaterBatchOrder(window.get(), *plan) : plan->order, window_pins, adding);
    for (size_t i = 0; i < fresh.size(); ++i) fresh[i].pinned_index = static_cast<int>(at[i]);
    for (const auto& [begin, end] : SpaceRuns(places))
      AddUnloadedSpaceTabs(window.get(), std::vector<SpaceTabSpec>(fresh.begin() + begin, fresh.begin() + end), places[begin].space);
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
  // A split view is joined as it is now, not as it was noted: it may have been taken apart since, or its panes moved.
  std::optional<Collected> now;
  if (!plan->splits.empty()) {
    if (plan->from && !plan->from->GetTabStripModel()->closing_all()) now = CollectPins(plan->from.get());
    else now = TemplateFor(window.get(), window->GetProfile());
  }
  if (now) {
    for (const std::vector<std::string>& noted : plan->splits) {
      std::map<std::string, std::string> held;  // the Space of each pin here that is in no split view
      for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) {
        tabs::TabInterface* tab = model->GetTabAtIndex(i);
        if (!tab->IsSplit()) held.emplace(TabArchiveIdentity(tab->GetContents()), SpaceForTab(window.get(), tab));
      }
      const std::vector<std::string> panes = SplitStillJoined(noted, now->unique, held);
      if (panes.empty()) continue;
      const auto layout = now->layouts.find(now->split_of.at(panes.front()));
      if (layout == now->layouts.end()) continue;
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
  // Who made the change (the person, sync, a script). The pass runs after they are done, perhaps inside another's change.
  ChangeOrigin origin = CurrentChangeOrigin();
  bool held = false;  // passed once already, waiting for a window's question (MoveMustWait)
  std::optional<removals::Why> why;  // the reason it was reported under (ScopedPinReason); none: the person's own unpin in a window
};

// A copy a pass moved to another Space: who moved it, and the pin it is a copy of.
struct PinMove {
  ChangeOrigin origin;
  PinFacts pin;
};

// Whether a copy's move to another Space has to wait: the copy is a pane of a split view, which the move takes apart (hiding the page beside it), and
// its window has a question open. The report waits for a later pass, which moves it once the question is answered.
bool MoveMustWait(BrowserWindowInterface* window, tabs::TabInterface* tab, const PinFacts& pin) {
  return tab && tab->IsSplit() && pin.space != SpaceForTab(window, tab) && WindowAwaitsAnswer(window);
}

// A copy snoozed in another window leaves the front and unloads, after the sync has finished.
void SettleSnoozedCopyLater(tabs::TabInterface* tab) {
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce([](base::WeakPtr<tabs::TabInterface> tab) {
        // Asked here, when it runs: a window with a question open keeps its front tab.
        BrowserWindowInterface* const front = tab ? tab->GetBrowserWindowInterface() : nullptr;
        if (front && front->GetTabStripModel()->GetActiveTab() == tab.get() && WindowAwaitsAnswer(front)) return;
        SettleSnoozedTab(tab.get());
      }, tab->GetWeakPtr()));
}

// The pins a pass gives one window, by one maker: each maker's get a fill of their own, so that the person's stay the person's beside a script's or sync's.
struct PinAdds {
  ChangeOrigin origin;
  std::vector<std::pair<std::string, SpaceTabSpec>> pins;  // (Space, pin), in the order they came
  std::shared_ptr<FillRefs> refs;  // named from the moment they are queued: a later note of this pass that drops one is seen by the fill (AddBatch)
};

std::optional<removals::Why> g_pin_reason;

std::vector<PinNote>& Notes() {
  static base::NoDestructor<std::vector<PinNote>> notes;
  return *notes;
}
bool g_notes_posted = false;

void PostFlush(base::TimeDelta delay);

// A session restore that brought back only part of the windows leaves kept pins (kept_pins.h) that no window shows: sync is told the Profile has them, and the person would see them on every
// device but this one. Looked at again a few seconds after each go (a window may close in the middle of one), and done for the run once every kept pin is in a window: from there on the windows
// and the list change together.
void BringBackKeptPins(Profile* profile) {
  constexpr int kGoes = 5;
  static base::NoDestructor<std::map<base::FilePath, int>> goes;
  static base::NoDestructor<std::set<base::FilePath>> waiting;
  if (profile->IsOffTheRecord() || waiting->contains(profile->GetPath())) return;
  int& made = (*goes)[profile->GetPath()];
  if (made >= kGoes) return;
  const auto again = [profile](base::TimeDelta delay) {
    waiting->insert(profile->GetPath());
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce([](base::FilePath path, base::WeakPtr<Profile> profile) {
          waiting->erase(path);
          if (profile) BringBackKeptPins(profile.get());
        }, profile->GetPath(), profile->GetWeakPtr()), delay);
  };
  if (ProfileIsRestoring(profile)) {
    again(base::Seconds(1));
    return;
  }
  std::vector<BrowserWindowInterface*> windows;
  std::map<std::string, std::vector<tabs::TabHandle>> ordinary;  // the tabs that are not pinned, by identity
  std::set<std::string> pinned;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (!IsNormalProfileWindow(window, profile)) return true;
    TabStripModel* model = window->GetTabStripModel();
    for (int i = 0; i < model->count(); ++i) {
      tabs::TabInterface* tab = model->GetTabAtIndex(i);
      const std::string identity = TabArchiveIdentity(tab->GetContents());
      if (tab->IsPinned()) pinned.insert(identity);
      else ordinary[identity].push_back(tab->GetHandle());
    }
    if (CanUseSpaces(window) && !IsQuickWindow(window) && !model->closing_all()) windows.push_back(window);
    return true;
  });
  if (windows.empty()) return;  // (the next window asks again)

  const base::DictValue& registry = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref);
  const base::DictValue& folders = profile->GetPrefs()->GetDict(kSidebarFoldersPref);
  std::vector<std::string> spaces;
  if (!registry.empty() && IsValidWorkspaceRegistry(registry)) {
    for (const base::Value& space : *registry.FindList("spaces"))
      if (!IsDraftSpaceRecord(space.GetDict())) spaces.push_back(*space.GetDict().FindString("id"));
  }
  std::map<std::string, std::string> folder_space;
  if (!folders.empty() && !spaces.empty() && IsValidSidebarFolders(folders, registry)) {
    for (const base::Value& folder : *folders.FindList("folders")) folder_space.emplace(*folder.GetDict().FindString("id"), *folder.GetDict().FindString("space_id"));
  }
  const std::vector<RetainedPin> carried = CarriedPins(profile);
  std::vector<RetainedPin> missing = PinsToBringBack(carried, pinned, spaces, folder_space);
  std::erase_if(missing, [&](const RetainedPin& pin) { return UnpinReported(profile, pin.identity) || !GURL(pin.url).is_valid(); });
  // A pin put in another place than its own (its folder or Space is gone) is remembered as put there, until it stands anywhere else: sync tells the Hub it is displaced, and sends no move.
  for (const RetainedPin& pin : missing) {
    const auto was = std::ranges::find(carried, pin.identity, &RetainedPin::identity);
    if (was != carried.end() && !pin.favorite && (was->space != pin.space || was->folder != pin.folder)) NotePinPutElsewhere(profile, pin.identity, was->space, was->folder, pin.space, pin.folder);
  }
  // A pin whose Space was lost goes to the first Space. When that Space is a stand-in (a Home made for a Profile that lost its Spaces: workspace_registry.h) the pin is not the person's pin in it, and does not
  // make the Home theirs: it would be sent as a new Space of the Hub, with the pins moved into it.
  if (!spaces.empty() && !missing.empty() && profile->GetPrefs()->IsUserModifiablePreference(kWorkspaceRegistryPref)) {
    const std::set<std::string> real(spaces.begin(), spaces.end());
    std::map<std::string, std::string> was;
    for (const RetainedPin& pin : carried) was[pin.identity] = pin.space;
    std::set<std::string> inherited;
    for (const RetainedPin& pin : missing) if (!pin.favorite && !real.contains(was[pin.identity])) inherited.insert(pin.identity);
    base::DictValue noted = registry.Clone();
    if (!inherited.empty() && NoteStandInInheritedPins(noted, spaces.front(), inherited)) profile->GetPrefs()->SetDict(kWorkspaceRegistryPref, std::move(noted));
  }
  // An ordinary tab of an older session may have a pin's identity (it was pinned after that session was written): a kept pin that comes back beside it now, or one another window shows. The tab
  // goes on as a page of its own; with the pin's identity, moving it to another Space would read as unpinning the pin. One the person unpinned a moment ago is left to its pass.
  std::set<std::string> pins = pinned;
  for (const RetainedPin& pin : missing) pins.insert(pin.identity);
  for (const auto& [identity, twins] : ordinary) {
    if (!pins.contains(identity) || UnpinReported(profile, identity)) continue;
    for (const tabs::TabHandle& twin : twins)
      if (tabs::TabInterface* tab = twin.Get()) RenewIdentity(tab->GetContents());
  }
  if (missing.empty()) {
    made = kGoes;
    return;
  }
  ++made;
  VLOG(1) << "pins: " << missing.size() << " kept pin(s) no window brought back";

  auto plan = std::make_shared<FillPlan>();
  plan->refs = std::make_shared<FillRefs>(profile->GetPath());
  for (const RetainedPin& pin : WithCarriedPins(SnapshotPins(profile), CarriedPins(profile), {})) plan->order.push_back(pin.identity);
  constexpr size_t kBatch = 25;
  for (const RetainedPin& pin : missing) {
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
    if (plan->batches.empty() || plan->batches.back().first != pin.space || plan->batches.back().second.size() >= kBatch) plan->batches.push_back({pin.space, {}});
    plan->batches.back().second.push_back(std::move(spec));
  }
  for (BrowserWindowInterface* window : windows) AddBatch(window->GetWeakPtr(), plan, 0);
  again(base::Seconds(5));
}

std::optional<removals::Why> UnpinReason(const Profile* profile, const std::string& identity) {
  for (const PinNote& note : Notes())
    if (note.profile.get() == profile && note.facts.identity == identity && !note.facts.pinned && note.kind != PinChangeKind::kLoad) return note.why.value_or(removals::Why::kPersonDeleted);
  return std::nullopt;
}
bool UnpinReported(const Profile* profile, const std::string& identity) { return UnpinReason(profile, identity).has_value(); }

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

// One copy of the pin `identity` leaves a window, as PlanPinSync says: closed, or (`keep_page`) left open as an ordinary tab under an identity of its own, not as a
// second holder of the pin's. A filled window the person hasn't touched stays that; with the pin gone (`gone`) its record of the copy goes too. False when the tab
// is not in the window's strip.
bool LetCopyGo(BrowserWindowInterface* window, tabs::TabInterface* tab, const std::string& identity, bool keep_page, bool gone) {
  TabStripModel* model = window->GetTabStripModel();
  const int index = model->GetIndexOfTab(tab);
  if (index == TabStripModel::kNoTab) return false;
  CopiesWatch* watch = WatchFor(window);
  if (watch) {
    ++watch->adding;
    if (gone) watch->made.erase(identity);
  }
  if (keep_page) {
    RenewIdentity(tab->GetContents());
    model->SetTabPinned(index, false);
  } else {
    model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
  }
  if (watch) --watch->adding;
  return true;
}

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
  // Pins to add, by window and by maker.
  std::map<std::tuple<BrowserWindowInterface*, ChangeActor, std::string>, PinAdds> adds;
  std::set<BrowserWindowInterface*> changed;
  // The copies this pass moved to another Space, by window, and each one's move.
  std::map<BrowserWindowInterface*, std::vector<tabs::TabInterface*>> moved;
  std::map<const tabs::TabInterface*, PinMove> movers;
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
    // What the pass does for a note is its maker's change.
    const ScopedChangeOrigin as_made(note.origin.actor, note.origin.name);
    content::WebContents* source = note.source.get();
    PinFacts facts = source ? FactsOf(source, note.facts.identity) : note.facts;
    // A held report's rows were drawn when it was first passed: not again each time it is looked at.
    if (!note.held) touched[profile].insert(facts.identity);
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
      tabs::TabInterface* const arrived = tabs::TabInterface::MaybeGetFromContents(source);
      const std::string was = SpaceForTab(windows[source_window], arrived);
      if (MoveMustWait(windows[source_window], arrived, truth)) {
        note.facts = facts;
        note.held = true;
        Notes().push_back(std::move(note));
        waiting = true;
        continue;
      }
      if (watch) ++watch->adding;
      ApplyPinFields(source, FieldsOf(truth));
      if (watch) --watch->adding;
      if (SpaceForTab(windows[source_window], arrived) != was) {
        moved[windows[source_window]].push_back(arrived);
        movers.insert_or_assign(arrived, PinMove{note.origin, truth});
      }
      changed.insert(windows[source_window]);
      for (const PinSyncStep& step : PlanPinSync(truth, holds))
        if (step.window == source_window) steps.push_back(step);  // its placeholders only
    } else {
      steps = PlanPinSync(facts, holds);
      // A pin made where the tab was is the Profile's pin now: an import's record of it says so too.
      if (note.kind == PinChangeKind::kPinnedHere && source && facts.pinned) RecordPinInImport(source);
    }
    if (truth.pinned) {
      SnapshotUpsert(profile, truth, source ? base::UTF16ToUTF8(source->GetTitle()) : std::string());
    } else if (KeepsPin(profile, truth.identity)) {
      SnapshotRemove(profile, truth.identity, note.why.value_or(removals::Why::kPersonDeleted));  // (unpinned in a window: the person's, unless the report was made under another reason, as the apply round's unpin or a Space's deletion)
      // The person unpinned it: a Live Folder that holds it as an item does not give it back (crescent/live_folder_engine.h).
      NoteLiveItemRemoved(profile->GetPrefs(), truth.identity);
    } else {
      ProfileDropsPin(profile->GetPath(), truth.identity);  // an ordinary tab, moved or renamed: no pin was removed
    }
    ScheduleSnapshot(profile);

    bool held_back = false;  // a copy's move waits for its window's question (MoveMustWait)
    for (const PinSyncStep& step : steps) {
      BrowserWindowInterface* window = windows[step.window];
      CopiesWatch* watch = WatchFor(window);  // a filled window the person hasn't touched stays that
      switch (step.action) {
        case PinSyncAction::kAdd: {
          const GURL url(truth.saved_url);
          if (!url.is_valid() || !base::Uuid::ParseLowercase(truth.space).is_valid()) break;
          SpaceTabSpec spec;
          spec.identity = truth.identity;
          spec.url = truth.saved_url;
          if (source && SavedURL(source) == url && source->GetLastCommittedURL() == url)
            spec.title = base::UTF16ToUTF8(source->GetTitle());
          spec.folder = truth.folder;
          spec.name = base::UTF8ToUTF16(truth.name);
          spec.emoji = base::UTF8ToUTF16(truth.emoji);
          spec.pinned = true;
          spec.favorite = truth.favorite;
          spec.snooze_until_ms = truth.snooze_until_ms;
          spec.added_ms = truth.added_ms;
          PinAdds& add = adds[{window, note.origin.actor, note.origin.name}];
          add.origin = note.origin;
          add.pins.emplace_back(truth.space, std::move(spec));
          if (!add.refs) add.refs = std::make_shared<FillRefs>(profile->GetPath());
          add.refs->Name(truth.identity);
          break;
        }
        case PinSyncAction::kUpdate: {
          tabs::TabInterface* tab = copies[step.window][step.held];
          const std::string was = SpaceForTab(window, tab);
          if (MoveMustWait(window, tab, truth)) {
            held_back = true;
            break;
          }
          if (watch) ++watch->adding;
          ApplyPinFields(tab->GetContents(), FieldsOf(truth));
          if (SpaceForTab(window, tab) != was) {
            moved[window].push_back(tab);
            movers.insert_or_assign(tab, PinMove{note.origin, truth});
          }
          if (IsTabAsleep(tab)) SettleSnoozedCopyLater(tab);
          if (watch) {
            --watch->adding;
            const auto made = watch->made.find(truth.identity);
            if (made != watch->made.end()) made->second = CopyNow(window, tab);
          }
          changed.insert(window);
          break;
        }
        case PinSyncAction::kClose:
          if (LetCopyGo(window, copies[step.window][step.held], truth.identity, /*keep_page=*/false, !truth.pinned)) changed.insert(window);
          break;
        case PinSyncAction::kUnpin:
          if (LetCopyGo(window, copies[step.window][step.held], truth.identity, /*keep_page=*/true, /*gone=*/true)) changed.insert(window);
          break;
      }
    }
    if (held_back) {
      note.facts = facts;
      note.held = true;
      Notes().push_back(std::move(note));
      waiting = true;
    }
  }

  // The pins to add, a batch of 25 a frame as Part 1 does (an import makes a
  // great many): one chain per window and maker.
  constexpr size_t kBatch = 25;
  for (auto& [key, add] : adds) {
    BrowserWindowInterface* const window = std::get<0>(key);
    auto plan = std::make_shared<FillPlan>();
    plan->refs = add.refs;
    plan->origin = add.origin;
    // A pin that came back to the window it was torn out of goes where it was (not at the end), by what the window had before the detach.
    if (const auto session = TearOffFor(window, /*claim=*/false)) {
      plan->order = session->capture.order;
      plan->keeps_order = true;
    }
    std::vector<std::string> order;
    std::map<std::string, std::vector<SpaceTabSpec>> by_space;
    for (auto& [space, spec] : add.pins) {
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
  // A split view is one row of one Space. Where a copy was moved away from a pane beside it, this window's split view is taken apart first (Move To
  // moves no pane either). Asked once all are moved, so that a split view moved whole stays one.
  for (const auto& [window, left] : moved) {
    TabStripModel* model = window->GetTabStripModel();
    CopiesWatch* watch = WatchFor(window);
    for (tabs::TabInterface* tab : left) {
      const std::optional<split_tabs::SplitTabId> split = tab->GetSplit();
      if (!split) continue;
      const std::string space = SpaceForTab(window, tab);
      const auto panes = model->GetSplitData(*split)->ListTabs();
      if (std::ranges::all_of(panes, [&](tabs::TabInterface* pane) { return SpaceForTab(window, pane) == space; })) continue;
      const ChangeOrigin& mover = movers.at(tab).origin;
      const ScopedChangeOrigin as_moved(mover.actor, mover.name);
      if (watch) ++watch->adding;
      model->RemoveSplit(*split);
      // A split pane can't sleep, so a copy moved with a snooze takes it now that it stands alone.
      for (tabs::TabInterface* pane : panes) {
        const auto move = movers.find(pane);
        if (move == movers.end() || !move->second.pin.snooze_until_ms) continue;
        ApplyPinFields(pane->GetContents(), FieldsOf(move->second.pin));
        if (IsTabAsleep(pane)) SettleSnoozedCopyLater(pane);
        if (!watch) continue;
        const auto made = watch->made.find(move->second.pin.identity);
        if (made != watch->made.end()) made->second = CopyNow(window, pane);
      }
      if (watch) --watch->adding;
    }
  }
  // A window with one of the moved copies in front shows another tab of the Space it shows, as the window the move was made in does
  // (MovePinToSpaceAt). Asked once all are moved, so that none of them is the other tab.
  for (const auto& [window, left] : moved) {
    // Only a moved copy in front is left: showing another tab is part of the change of whoever moved that one.
    const auto mover = movers.find(window->GetTabStripModel()->GetActiveTab());
    if (mover == movers.end()) continue;
    const ScopedChangeOrigin origin(mover->second.origin.actor, mover->second.origin.name);
    CopiesWatch* watch = WatchFor(window);  // a filled window the person hasn't touched stays that
    if (watch) ++watch->adding;
    KeepSpaceTabInFront(window, left);
    if (watch) --watch->adding;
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

namespace {
// Windows made to be given the pins (RequestWindowPinsFor) whose fill has not run yet, each watched so that one that goes away first leaves nothing here.
std::map<SessionID, base::CallbackListSubscription>& RequestedWindows() {
  static base::NoDestructor<std::map<SessionID, base::CallbackListSubscription>> windows;
  return *windows;
}
}  // namespace

void RequestWindowPinsFor(BrowserWindowInterface* window) {
  if (!window || window->GetProfile()->IsOffTheRecord()) return;
  RequestedWindows()[window->GetSessionID()] = window->RegisterBrowserDidClose(
      base::BindRepeating([](BrowserWindowInterface* closed) { RequestedWindows().erase(closed->GetSessionID()); }));
}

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

static void FillNewWindowPinsAfter(BrowserWindowInterface* window, int polls);

void FillNewWindowPins(BrowserWindowInterface* window) { FillNewWindowPinsAfter(window, 0); }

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
  // A request that names this window is its own: no other window's fill takes it.
  const bool named = RequestedWindows().erase(window->GetSessionID()) > 0;
  facts.requested = named || request != Requests().end();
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
  if (plan_for_window.takes_request && !named) {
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
    plan->keeps_order = true;
  }
  for (const auto& [begin, end] : SpaceRuns(unique)) {
    for (size_t start = begin; start < end; start += kBatch) {
      std::vector<SpaceTabSpec> batch;
      for (size_t i = start; i < std::min(end, start + kBatch); ++i) batch.push_back(specs.at(unique[i].identity));
      plan->batches.emplace_back(unique[begin].space, std::move(batch));
    }
  }
  plan->splits = SplitPanes(unique);
  if (BrowserWindowInterface* from = FullestWindow(window, profile)) plan->from = from->GetWeakPtr();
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

void AddPinToWindows(Profile* profile, std::string_view space, const SpaceTabSpec& spec) {
  std::vector<BrowserWindowInterface*> windows;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&windows, profile](BrowserWindowInterface* window) {
    if (IsNormalProfileWindow(window, profile) && CanUseSpaces(window) && !window->GetTabStripModel()->closing_all()) windows.push_back(window);
    return true;
  });
  for (BrowserWindowInterface* window : windows) {
    auto plan = std::make_shared<FillPlan>();
    plan->refs = std::make_shared<FillRefs>(profile->GetPath());
    plan->refs->Name(spec.identity);
    if (spec.favorite) {
      // After the window's last Favorite, else ahead of its first pin.
      TabStripModel* model = window->GetTabStripModel();
      std::string first_other;
      for (int i = 0; i < model->IndexOfFirstNonPinnedTab(); ++i) {
        content::WebContents* contents = model->GetTabAtIndex(i)->GetContents();
        if (IsFavorite(contents)) {
          plan->order.push_back(TabArchiveIdentity(contents));
        } else if (first_other.empty()) {
          first_other = TabArchiveIdentity(contents);
        }
      }
      plan->order.push_back(spec.identity);
      if (!first_other.empty()) plan->order.push_back(first_other);
    }
    plan->batches.emplace_back(std::string(space), std::vector<SpaceTabSpec>{spec});
    AddBatch(window->GetWeakPtr(), plan, 0);
  }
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

std::optional<split_tabs::SplitTabVisualData> RetainedSplitLayout(Profile* profile, const std::string& split) {
  const auto it = Snapshots().find(profile->GetPath());
  if (it == Snapshots().end() || split.empty()) return std::nullopt;
  const auto layout = it->second.layouts.find(split);
  if (layout == it->second.layouts.end()) return std::nullopt;
  return layout->second;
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

void NotePinPutElsewhere(Profile* profile, const std::string& identity, const std::string& own_space, const std::string& own_folder, const std::string& space, const std::string& folder) {
  if (!profile || identity.empty()) return;
  PutElsewhere& put = PinsPutElsewhere(profile)[identity];
  if (put.own_space.empty() && put.own_folder.empty()) put = {own_space, own_folder, space, folder};
  else { put.space = space; put.folder = folder; }  // (a second fallback: the place it belongs stays the first one, only where it stands now changes)
}

void ForgetRetainedPin(Profile* profile, const std::string& identity, removals::Why why) {
  if (profile && !identity.empty()) SnapshotRemove(profile, identity, why);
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

  // Every attempt to close names its own pin and reason: the newest counts (PinClosingState).
  void Closing(base::WeakPtr<Profile> profile, std::string identity, removals::Why why) {
    profile_ = std::move(profile);
    state_.Begin(std::move(identity), why);
  }
  bool closing() const { return state_.closing; }

  // The page answered "stay" (or the person did): the close is off, and it is an ordinary pin again. The Profile forgot it, and nothing kept it while it was
  // closing: a note brings the Profile and its other windows back in step (FlushNotes).
  void BeforeUnloadFired(bool proceed) override {
    if (!proceed) Kept();
  }
  void BeforeUnloadDialogCancelled() override { Kept(); }
  void WebContentsDestroyed() override {
    if (const auto gone = state_.Gone(); gone && profile_) ForgetRetainedPin(profile_.get(), gone->first, gone->second);
  }

 private:
  friend class content::WebContentsUserData<PinClosing>;
  explicit PinClosing(content::WebContents* contents)
      : content::WebContentsObserver(contents),
        content::WebContentsUserData<PinClosing>(*contents) {}

  void Kept() {
    if (!state_.closing) return;
    state_.Cancel();
    NotifyPinChanged(web_contents(), PinChangeKind::kEdit);
  }

  base::WeakPtr<Profile> profile_;
  PinClosingState state_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

WEB_CONTENTS_USER_DATA_KEY_IMPL(PinClosing);

}  // namespace

ScopedPinReason::ScopedPinReason(removals::Why why) : previous_(g_pin_reason) { g_pin_reason = why; }
ScopedPinReason::~ScopedPinReason() { g_pin_reason = previous_; }

void ForgetPinWhenClosed(content::WebContents* contents, removals::Why why) {
  if (!contents) return;
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  const std::string identity = TabArchiveIdentity(contents);
  if (!profile || identity.empty()) return;
  ForgetRetainedPin(profile, identity, why);
  PinClosing::CreateForWebContents(contents);  // nothing when it is there already
  PinClosing::FromWebContents(contents)->Closing(profile->GetWeakPtr(), identity, why);  // (the newest attempt's own pin and reason)
}

bool IsPinClosing(content::WebContents* contents) {
  const PinClosing* mark = contents ? PinClosing::FromWebContents(contents) : nullptr;
  return mark && mark->closing();
}

void ForgetRetainedPins(Profile* profile, std::string_view space, const std::set<std::string>& folders, removals::Why why) {
  std::vector<PinPlace> places;
  for (const RetainedPin& pin : WithCarriedPins(SnapshotPins(profile), CarriedPins(profile), {})) places.push_back({pin.identity, pin.space, pin.folder, pin.favorite});
  for (const std::string& identity : PinsGoneWith(places, space, folders)) SnapshotRemove(profile, identity, why);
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

void NotifyPinGone(Profile* profile, const std::string& identity) {
  if (!profile || profile->IsOffTheRecord() || identity.empty()) return;
  ++g_generation;
  PinFacts facts;
  facts.identity = identity;  // not a pin, and nothing else: the pass reads no page for it
  auto& notes = Notes();
  std::erase_if(notes, [&](const PinNote& note) { return note.profile.get() == profile && note.facts.identity == identity; });
  notes.push_back({profile->GetWeakPtr(), nullptr, std::move(facts), PinChangeKind::kGone});
  PostFlush(base::Milliseconds(150));
}

void LetGoOfPinCopy(content::WebContents* contents, bool keep_page) {
  auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
  BrowserWindowInterface* window = tab ? tab->GetBrowserWindowInterface() : nullptr;
  if (!window) return;
  LetCopyGo(window, tab, TabArchiveIdentity(contents), keep_page, /*gone=*/true);
}

void FlushPinSync() {
  FlushNotes();  // (the task already posted for these finds nothing left to do)
  RefreshDueSnapshots();
  SaveDueKeptPins();
}

std::set<std::string> RemovedProfilePins(Profile* profile) {
  std::set<std::string> out;
  if (profile->IsOffTheRecord()) return out;
  if (profile->GetPrefs()->FindPreference(kRemovedPinsPref)) {
    for (const base::Value& entry : profile->GetPrefs()->GetList(kRemovedPinsPref))
      if (entry.is_string()) out.insert(entry.GetString());
  }
  return out;
}

std::vector<removals::Marker> PendingPinMarkers(Profile* profile) {
  std::vector<removals::Marker> out;
  if (profile->IsOffTheRecord()) return out;
  if (const auto due = RemovalsDue().find(profile->GetPath()); due != RemovalsDue().end()) {
    for (const auto& [identity, marker] : due->second) out.push_back(marker);
  }
  return out;
}

namespace {
// A pin made or removed is in the session file within a moment, not after the session's 2.5 s save timer: a browser killed in between
// (a crash, a power cut, a force quit) must not lose it. After the movement has started: this is not on the way to the first frame.
// One request per Profile at a time, and a Profile is written early at most once a second however many pins change (a sync round or an
// import of 500 pins writes about once a second while it lasts; each write appends only the commands since the last).
struct EarlySave {
  base::TimeTicks last;
  bool queued = false;
};
std::map<const Profile*, EarlySave>& EarlySaves() {
  static base::NoDestructor<std::map<const Profile*, EarlySave>> saves;
  return *saves;
}
void SaveSessionSoon(Profile* profile) {
  EarlySave& save = EarlySaves()[profile];
  if (save.queued) return;
  save.queued = true;
  const base::TimeDelta delay = std::max(base::Milliseconds(100), base::Seconds(1) - (base::TimeTicks::Now() - save.last));
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(
          [](const Profile* key, base::WeakPtr<Profile> profile) {
            if (!profile) {
              EarlySaves().erase(key);
              return;
            }
            EarlySave& save = EarlySaves()[key];
            save.queued = false;
            save.last = base::TimeTicks::Now();
            if (auto* service = SessionServiceFactory::GetForProfileIfExisting(profile.get()))
              service->SaveNowAndReply(base::DoNothing());
          },
          profile, profile->GetWeakPtr()),
      delay);
}
}  // namespace

void NotifyPinChanged(content::WebContents* contents, PinChangeKind kind) {
  if (!contents) return;
  Profile* profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  if (!profile || profile->IsOffTheRecord()) return;
  ++g_generation;
  // A tab given another Space by SetTabSpace ends here: the pages that show their Space's look look again (crescent/prism_views.h).
  if (kind == PinChangeKind::kEdit) NotifyTabSpacesMayHaveChanged(profile->GetOriginalProfile()->GetPath());
  const std::string identity = TabArchiveIdentity(contents);
  if (identity.empty()) return;
  PinNote note{profile->GetWeakPtr(), contents->GetWeakPtr(), FactsOf(contents, identity), kind};
  note.why = g_pin_reason;
  // An unpin is written at once, not with the pass: the browser may quit before it.
  if (!note.facts.pinned && kind != PinChangeKind::kLoad) ScheduleKeptSave(profile);
  QueuePinReport(Notes(), std::move(note), [&](const PinNote& other) { return other.profile.get() == profile && other.facts.identity == identity; });
  if (kind == PinChangeKind::kPin || kind == PinChangeKind::kPinnedHere) SaveSessionSoon(profile);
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
